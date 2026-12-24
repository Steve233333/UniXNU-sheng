// SPDX-License-Identifier: BSD-2-Clause-Patent
// Native screen keyboard for sheng.  It draws a non-activating AppKit panel,
// promotes it above the stock macOS lock screen through SkyLight, and writes
// validated 6KRO Feature Report states to the ShengHidInput virtual keyboard.
// It does not read, store, or log passwords and needs no TCC permission.

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreGraphics/CGSession.h>
#import <IOKit/hid/IOHIDDevice.h>
#import <IOKit/hid/IOHIDManager.h>
#import <QuartzCore/QuartzCore.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <set>
#include <vector>

static NSString *const kBundleID = @"org.unixnu.sheng-keyboard";
static const uint16_t kVendorID = 0x2717;
static const uint16_t kProductID = 0x6f01;
static const uint8_t kFeatureReportID = 7;
static const uint8_t kFeatureVersion = 1;
static const uint8_t kOpSetKeyState = 1;
static const uint8_t kOpClearAll = 2;

typedef NS_ENUM(NSInteger, SKKeyType) {
    SKKeyCharacter = 0,
    SKKeyBackspace,
    SKKeyReturn,
    SKKeySpace,
    SKKeyShift,
    SKKeyCommand,
    SKKeyOption,
    SKKeyLayer,
    SKKeyHeaderFloating,
    SKKeyHeaderSplit,
    SKKeyHeaderDismiss,
};

@interface SKKeySpec : NSObject
@property(nonatomic, copy) NSString *label;
@property(nonatomic) uint8_t usage;
@property(nonatomic) BOOL needsShift;
@property(nonatomic) SKKeyType type;
@property(nonatomic) CGFloat weight;
@end
@implementation SKKeySpec
@end

@class SKKeyboardView;
@protocol SKKeyboardDelegate <NSObject>
- (void)keyboardView:(SKKeyboardView *)view keyDown:(uint8_t)usage modifiers:(uint8_t)mods;
- (void)keyboardViewKeyUp:(SKKeyboardView *)view;
- (void)keyboardViewDidRequestFloating:(SKKeyboardView *)view;
- (void)keyboardViewDidRequestSplit:(SKKeyboardView *)view;
- (void)keyboardViewDidRequestDismiss:(SKKeyboardView *)view;
@end

static SKKeySpec *SKKey(NSString *label, uint8_t usage, SKKeyType type, CGFloat weight, BOOL needsShift = NO)
{
    SKKeySpec *key = [[SKKeySpec alloc] init];
    key.label = label;
    key.usage = usage;
    key.type = type;
    key.weight = weight;
    key.needsShift = needsShift;
    return key;
}

static SKKeySpec *SKCharacter(NSString *label, uint8_t usage, BOOL needsShift = NO, CGFloat weight = 1.0)
{
    return SKKey(label, usage, SKKeyCharacter, weight, needsShift);
}

@interface SKKeyboardView : NSView
@property(nonatomic, weak) id<SKKeyboardDelegate> delegate;
@property(nonatomic) BOOL lockScreen;
@property(nonatomic) BOOL numberLayer;
@property(nonatomic) BOOL shifted;
@property(nonatomic) BOOL stickyCommand;
@property(nonatomic) BOOL stickyOption;
@property(nonatomic) BOOL split;
@property(nonatomic) BOOL floating;
- (void)setLayoutDirty;
@end

@implementation SKKeyboardView {
    NSMutableArray<NSArray<SKKeySpec *> *> *_rows;
    NSMutableArray<NSArray<NSValue *> *> *_rowFrames;
    NSArray<NSValue *> *_headerFrames;
    NSInteger _pressedRow, _pressedColumn, _pressedHeader;
}

- (instancetype)initWithFrame:(NSRect)frame
{
    self = [super initWithFrame:frame];
    if (!self) return nil;
    _pressedRow = _pressedColumn = _pressedHeader = -1;
    self.wantsLayer = YES;
    self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
    return self;
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (BOOL)acceptsFirstResponder { return NO; }

- (void)setLayoutDirty
{
    [self rebuildKeys];
    self.needsDisplay = YES;
}

- (void)setFrameSize:(NSSize)newSize
{
    [super setFrameSize:newSize];
    [self rebuildKeys];
}

- (void)rebuildKeys
{
    NSMutableArray<NSArray<SKKeySpec *> *> *rows = [NSMutableArray array];
    if (!self.numberLayer) {
        NSArray *row1 = @[
            SKCharacter(@"q", 0x14), SKCharacter(@"w", 0x1a), SKCharacter(@"e", 0x08),
            SKCharacter(@"r", 0x15), SKCharacter(@"t", 0x17), SKCharacter(@"y", 0x1c),
            SKCharacter(@"u", 0x18), SKCharacter(@"i", 0x0c), SKCharacter(@"o", 0x12),
            SKCharacter(@"p", 0x13),
            SKKey(@"⌫", 0x2a, SKKeyBackspace, 1.45),
        ];
        NSArray *row2 = @[
            SKCharacter(@"a", 0x04), SKCharacter(@"s", 0x16), SKCharacter(@"d", 0x07),
            SKCharacter(@"f", 0x09), SKCharacter(@"g", 0x0a), SKCharacter(@"h", 0x0b),
            SKCharacter(@"j", 0x0d), SKCharacter(@"k", 0x0e), SKCharacter(@"l", 0x0f),
            SKKey(@"return", 0x28, SKKeyReturn, 1.65),
        ];
        NSArray *row3 = @[
            SKKey(@"⇧", 0, SKKeyShift, 1.35),
            SKCharacter(@"z", 0x1d), SKCharacter(@"x", 0x1b), SKCharacter(@"c", 0x06),
            SKCharacter(@"v", 0x19), SKCharacter(@"b", 0x05), SKCharacter(@"n", 0x11),
            SKCharacter(@"m", 0x10), SKCharacter(@",", 0x36), SKCharacter(@".", 0x37),
            SKKey(@"⇧", 0, SKKeyShift, 1.35),
        ];
        NSMutableArray *row4 = [NSMutableArray arrayWithObjects:
            SKKey(@".?123", 0, SKKeyLayer, 1.35),
            SKKey(@"space", 0x2c, SKKeySpace, self.split ? 4.0 : 5.2),
            nil];
        if (!self.lockScreen) {
            [row4 insertObject:SKKey(@"⌥", 0, SKKeyOption, 1.0) atIndex:1];
            [row4 insertObject:SKKey(@"⌘", 0, SKKeyCommand, 1.0) atIndex:2];
        }
        [row4 addObject:SKKey(@"收起", 0, SKKeyHeaderDismiss, 1.25)];
        [rows addObjectsFromArray:@[row1, row2, row3, [row4 copy]]];
    } else {
        NSArray *row1 = @[
            SKCharacter(@"1", 0x1e), SKCharacter(@"2", 0x1f), SKCharacter(@"3", 0x20),
            SKCharacter(@"4", 0x21), SKCharacter(@"5", 0x22), SKCharacter(@"6", 0x23),
            SKCharacter(@"7", 0x24), SKCharacter(@"8", 0x25), SKCharacter(@"9", 0x26),
            SKCharacter(@"0", 0x27),
            SKKey(@"⌫", 0x2a, SKKeyBackspace, 1.45),
        ];
        NSArray *row2 = @[
            SKCharacter(@"-", 0x2d), SKCharacter(@"/", 0x38), SKCharacter(@":", 0x33, YES),
            SKCharacter(@";", 0x33), SKCharacter(@"(", 0x26, YES), SKCharacter(@")", 0x27, YES),
            SKCharacter(@"$", 0x21, YES), SKCharacter(@"&", 0x24, YES), SKCharacter(@"@", 0x1f, YES),
            SKCharacter(@"\"", 0x34, YES),
            SKKey(@"return", 0x28, SKKeyReturn, 1.65),
        ];
        NSArray *row3 = @[
            SKKey(@"ABC", 0, SKKeyLayer, 1.35),
            SKCharacter(@"!", 0x1e, YES), SKCharacter(@"?", 0x38, YES), SKCharacter(@",", 0x36),
            SKCharacter(@".", 0x37), SKCharacter(@"'", 0x34), SKCharacter(@"[", 0x2f),
            SKCharacter(@"]", 0x30), SKCharacter(@"{", 0x2f, YES), SKCharacter(@"}", 0x30, YES),
            SKCharacter(@"+", 0x2e, YES),
        ];
        NSMutableArray *row4 = [NSMutableArray arrayWithObjects:
            SKKey(@"ABC", 0, SKKeyLayer, 1.35),
            SKKey(@"space", 0x2c, SKKeySpace, 4.8),
            nil];
        if (!self.lockScreen) {
            [row4 insertObject:SKKey(@"⌥", 0, SKKeyOption, 1.0) atIndex:1];
            [row4 insertObject:SKKey(@"⌘", 0, SKKeyCommand, 1.0) atIndex:2];
        }
        [row4 addObject:SKKey(@"收起", 0, SKKeyHeaderDismiss, 1.25)];
        [rows addObjectsFromArray:@[row1, row2, row3, [row4 copy]]];
    }
    _rows = rows;
    [self layoutKeyFrames];
}

- (void)layoutKeyFrames
{
    NSMutableArray<NSArray<NSValue *> *> *all = [NSMutableArray array];
    const CGFloat width = self.bounds.size.width;
    const CGFloat height = self.bounds.size.height;
    const CGFloat headerH = 30.0;
    const CGFloat pad = 8.0;
    const CGFloat gap = 5.0;
    const CGFloat rowGap = 6.0;
    const CGFloat rowH = MAX(34.0, (height - headerH - pad * 2 - rowGap * 3) / 4.0);
    const CGFloat avail = MAX(80.0, width - pad * 2);
    CGFloat y = headerH + pad;
    for (NSArray<SKKeySpec *> *row in _rows) {
        NSMutableArray<NSValue *> *frames = [NSMutableArray array];
        if (!self.split) {
            CGFloat total = 0;
            for (SKKeySpec *key in row) total += key.weight;
            CGFloat usable = avail - gap * (CGFloat)(row.count - 1);
            CGFloat x = pad;
            for (SKKeySpec *key in row) {
                CGFloat w = usable * key.weight / MAX(0.01, total);
                [frames addObject:[NSValue valueWithRect:NSMakeRect(x, y, w, rowH)]];
                x += w + gap;
            }
        } else {
            NSInteger middle = ((NSInteger)row.count + 1) / 2;
            const CGFloat centerGap = 28.0;
            const CGFloat wing = (avail - centerGap) * 0.5;
            for (NSInteger part = 0; part < 2; ++part) {
                NSRange range = part == 0 ? NSMakeRange(0, (NSUInteger)middle)
                                          : NSMakeRange((NSUInteger)middle, row.count - (NSUInteger)middle);
                if (range.length == 0) continue;
                CGFloat total = 0;
                for (NSUInteger i = range.location; i < NSMaxRange(range); ++i) total += row[i].weight;
                CGFloat usable = wing - gap * (CGFloat)(range.length - 1);
                CGFloat x = part == 0 ? pad : pad + wing + centerGap;
                for (NSUInteger i = range.location; i < NSMaxRange(range); ++i) {
                    SKKeySpec *key = row[i];
                    CGFloat w = usable * key.weight / MAX(0.01, total);
                    [frames addObject:[NSValue valueWithRect:NSMakeRect(x, y, w, rowH)]];
                    x += w + gap;
                }
            }
        }
        [all addObject:frames];
        y += rowH + rowGap;
    }
    _rowFrames = all;

    const CGFloat bw = 58.0, bh = 22.0, right = width - pad;
    _headerFrames = @[
        [NSValue valueWithRect:NSMakeRect(right - bw * 3 - gap * 2, 4, bw, bh)],
        [NSValue valueWithRect:NSMakeRect(right - bw * 2 - gap, 4, bw, bh)],
        [NSValue valueWithRect:NSMakeRect(right - bw, 4, bw, bh)],
    ];
}

- (void)keyDown:(NSEvent *)event { (void)event; }
- (void)keyUp:(NSEvent *)event { (void)event; }

- (BOOL)keyUsesHID:(SKKeySpec *)key
{
    return key.type == SKKeyCharacter || key.type == SKKeyBackspace ||
           key.type == SKKeyReturn || key.type == SKKeySpace;
}

- (CGFloat)keyCornerRadius { return 10.0; }

- (void)drawRoundedRect:(NSRect)rect radius:(CGFloat)radius fill:(NSColor *)fill stroke:(NSColor *)stroke
{
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:rect xRadius:radius yRadius:radius];
    [fill setFill];
    [path fill];
    if (stroke) {
        [stroke setStroke];
        [path setLineWidth:0.75];
        [path stroke];
    }
}

- (void)drawCenteredText:(NSString *)text inRect:(NSRect)rect font:(NSFont *)font color:(NSColor *)color
{
    NSMutableParagraphStyle *style = [[NSMutableParagraphStyle alloc] init];
    style.alignment = NSTextAlignmentCenter;
    style.lineBreakMode = NSLineBreakByClipping;
    NSDictionary *attrs = @{
        NSFontAttributeName: font,
        NSForegroundColorAttributeName: color,
        NSParagraphStyleAttributeName: style,
    };
    NSSize size = [text sizeWithAttributes:attrs];
    NSPoint point = NSMakePoint(NSMidX(rect) - size.width * 0.5, NSMidY(rect) - size.height * 0.5);
    [text drawAtPoint:point withAttributes:attrs];
}

- (void)drawRect:(NSRect)dirtyRect
{
    (void)dirtyRect;
    const NSRect bounds = self.bounds;
    NSColor *panel = [NSColor colorWithSRGBRed:0.07 green:0.08 blue:0.11 alpha:0.94];
    NSColor *border = [NSColor colorWithWhite:1.0 alpha:0.18];
    [self drawRoundedRect:NSInsetRect(bounds, 1, 1) radius:22 fill:panel stroke:border];

    NSFont *headerFont = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
    NSArray<NSString *> *headerLabels = @[self.floating ? @"停靠" : @"浮窗", self.split ? @"合并" : @"分裂", @"收起"];
    for (NSUInteger i = 0; i < _headerFrames.count; ++i) {
        NSRect r = [_headerFrames[i] rectValue];
        BOOL pressed = _pressedHeader == (NSInteger)i;
        NSColor *fill = pressed ? [NSColor colorWithSRGBRed:0.04 green:0.52 blue:1.0 alpha:0.95]
                                : [NSColor colorWithWhite:0.17 alpha:0.92];
        [self drawRoundedRect:r radius:8 fill:fill stroke:[NSColor colorWithWhite:1 alpha:0.10]];
        [self drawCenteredText:headerLabels[i] inRect:r font:headerFont color:NSColor.whiteColor];
    }

    NSFont *keyFont = [NSFont systemFontOfSize:18 weight:NSFontWeightMedium];
    NSFont *smallFont = [NSFont systemFontOfSize:13.5 weight:NSFontWeightMedium];
    for (NSUInteger r = 0; r < _rows.count && r < _rowFrames.count; ++r) {
        NSArray<SKKeySpec *> *row = _rows[r];
        NSArray<NSValue *> *frames = _rowFrames[r];
        for (NSUInteger c = 0; c < row.count && c < frames.count; ++c) {
            SKKeySpec *key = row[c];
            NSRect rect = [frames[c] rectValue];
            BOOL pressed = _pressedRow == (NSInteger)r && _pressedColumn == (NSInteger)c;
            BOOL functionKey = key.type != SKKeyCharacter;
            BOOL accent = key.type == SKKeyReturn || key.type == SKKeyHeaderDismiss;
            NSColor *fill;
            if (pressed) fill = [NSColor colorWithSRGBRed:0.04 green:0.52 blue:1.0 alpha:0.98];
            else if (accent) fill = [NSColor colorWithSRGBRed:0.04 green:0.52 blue:1.0 alpha:0.78];
            else if (functionKey) fill = [NSColor colorWithWhite:0.19 alpha:0.96];
            else fill = [NSColor colorWithSRGBRed:0.26 green:0.28 blue:0.33 alpha:0.96];
            [self drawRoundedRect:rect radius:self.keyCornerRadius fill:fill
                           stroke:[NSColor colorWithWhite:1 alpha:0.12]];
            NSString *label = key.label;
            if (key.type == SKKeyCharacter && !self.numberLayer && key.usage >= 0x04 && key.usage <= 0x1d)
                label = self.shifted ? label.uppercaseString : label.lowercaseString;
            if (key.type == SKKeyShift && self.shifted) {
                [self drawRoundedRect:rect radius:self.keyCornerRadius fill:[NSColor colorWithSRGBRed:0.04 green:0.52 blue:1.0 alpha:0.95]
                               stroke:[NSColor colorWithWhite:1 alpha:0.30]];
            }
            BOOL symbolLike = label.length > 1 && key.type != SKKeySpace;
            [self drawCenteredText:label inRect:NSInsetRect(rect, 2, 1)
                              font:(symbolLike || key.type == SKKeySpace) ? smallFont : keyFont
                             color:NSColor.whiteColor];
        }
    }
}

- (NSInteger)headerAtPoint:(NSPoint)point
{
    for (NSUInteger i = 0; i < _headerFrames.count; ++i)
        if (NSPointInRect(point, [_headerFrames[i] rectValue])) return (NSInteger)i;
    return -1;
}

- (BOOL)keyAtPoint:(NSPoint)point row:(NSInteger *)row column:(NSInteger *)column
{
    for (NSUInteger r = 0; r < _rowFrames.count; ++r) {
        NSArray<NSValue *> *frames = _rowFrames[r];
        for (NSUInteger c = 0; c < frames.count; ++c) {
            if (NSPointInRect(point, [frames[c] rectValue])) {
                if (row) *row = (NSInteger)r;
                if (column) *column = (NSInteger)c;
                return YES;
            }
        }
    }
    return NO;
}

- (uint8_t)modifiersForKey:(SKKeySpec *)key
{
    uint8_t mods = 0;
    if (key.usage >= 0x04 && key.usage <= 0x1d && self.shifted) mods |= 0x02;
    if (key.needsShift) mods |= 0x02;
    if (self.stickyCommand) mods |= 0x08;
    if (self.stickyOption) mods |= 0x04;
    return mods;
}

- (void)mouseDown:(NSEvent *)event
{
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    NSInteger header = [self headerAtPoint:point];
    if (header >= 0) {
        _pressedHeader = header;
        self.needsDisplay = YES;
        return;
    }
    _pressedHeader = -1;
    NSInteger row = -1, column = -1;
    if (![self keyAtPoint:point row:&row column:&column]) return;
    _pressedRow = row;
    _pressedColumn = column;
    SKKeySpec *key = _rows[(NSUInteger)row][(NSUInteger)column];
    if ([self keyUsesHID:key])
        [self.delegate keyboardView:self keyDown:key.usage modifiers:[self modifiersForKey:key]];
    self.needsDisplay = YES;
}

- (void)mouseUp:(NSEvent *)event
{
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    NSInteger header = _pressedHeader;
    NSInteger row = _pressedRow, column = _pressedColumn;
    _pressedHeader = _pressedRow = _pressedColumn = -1;
    if (header >= 0) {
        if ([self headerAtPoint:point] == header) {
            if (header == 0) [self.delegate keyboardViewDidRequestFloating:self];
            else if (header == 1) [self.delegate keyboardViewDidRequestSplit:self];
            else [self.delegate keyboardViewDidRequestDismiss:self];
        }
        self.needsDisplay = YES;
        return;
    }
    if (row < 0 || column < 0) return;
    SKKeySpec *key = _rows[(NSUInteger)row][(NSUInteger)column];
    if ([self keyUsesHID:key]) [self.delegate keyboardViewKeyUp:self];
    NSInteger upRow = -1, upColumn = -1;
    BOOL same = [self keyAtPoint:point row:&upRow column:&upColumn] && upRow == row && upColumn == column;
    if (same) {
        switch (key.type) {
            case SKKeyShift:
                self.shifted = !self.shifted;
                break;
            case SKKeyCommand:
                self.stickyCommand = !self.stickyCommand;
                break;
            case SKKeyOption:
                self.stickyOption = !self.stickyOption;
                break;
            case SKKeyLayer:
                self.numberLayer = !self.numberLayer;
                [self rebuildKeys];
                break;
            default:
                break;
        }
        if (key.type == SKKeyCharacter || key.type == SKKeyBackspace || key.type == SKKeyReturn || key.type == SKKeySpace) {
            if (self.shifted) self.shifted = NO;
            self.stickyCommand = self.stickyOption = NO;
        }
    }
    self.needsDisplay = YES;
}

- (void)cancelOperation:(id)sender { (void)sender; }
@end

@interface SKKeyboardPanel : NSPanel
@end
@implementation SKKeyboardPanel
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
@end

// SkyLight places loginwindow above all normal desktop spaces.  Create a space
// at the same absolute level macOS uses for its own lock-screen notifications,
// then move only our keyboard panel into it.  All symbols are resolved lazily.
class SKLockScreenSpace {
public:
    bool raise(NSWindow *window) {
        if (!load() || !window) return false;
        if (!space) {
            space = create(connection, 1, nullptr);
            if (!space) return false;
            if (setLevel(connection, space, raisedLevel) != 0 ||
                getLevel(connection, space) != raisedLevel) {
                destroy(connection, space);
                space = 0;
                return false;
            }
            show(connection, (__bridge CFArrayRef)@[@(space)]);
        }
        const NSInteger number = window.windowNumber;
        if (number <= 0 || members.count(number)) return true;
        addWindows(connection, space, (__bridge CFArrayRef)@[@(number)], 7);
        members.insert(number);
        return true;
    }

    void lower() {
        if (!space || !connection) return;
        if (!members.empty()) {
            NSMutableArray *numbers = [NSMutableArray array];
            for (NSInteger n : members) [numbers addObject:@(n)];
            removeWindows(connection, (__bridge CFArrayRef)numbers, (__bridge CFArrayRef)@[@(space)]);
            members.clear();
        }
        hide(connection, (__bridge CFArrayRef)@[@(space)]);
        destroy(connection, space);
        space = 0;
    }

private:
    using MainFn = int32_t (*)(void);
    using CreateFn = uint64_t (*)(int32_t, int32_t, CFDictionaryRef);
    using DestroyFn = int32_t (*)(int32_t, uint64_t);
    using SetLevelFn = int32_t (*)(int32_t, uint64_t, int32_t);
    using GetLevelFn = int32_t (*)(int32_t, uint64_t);
    using ShowFn = void (*)(int32_t, CFArrayRef);
    using AddFn = void (*)(int32_t, uint64_t, CFArrayRef, int32_t);
    using RemoveFn = void (*)(int32_t, CFArrayRef, CFArrayRef);
    void *framework = nullptr;
    int32_t connection = 0;
    int32_t raisedLevel = 0;
    uint64_t space = 0;
    MainFn mainConnection = nullptr;
    CreateFn create = nullptr;
    DestroyFn destroy = nullptr;
    SetLevelFn setLevel = nullptr;
    GetLevelFn getLevel = nullptr;
    ShowFn show = nullptr, hide = nullptr;
    AddFn addWindows = nullptr;
    RemoveFn removeWindows = nullptr;
    bool loaded = false;
    std::set<NSInteger> members;

    bool load() {
        if (loaded) return connection != 0 && raisedLevel > 0;
        loaded = true;
        framework = dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight", RTLD_LAZY);
        if (!framework) return false;
        mainConnection = (MainFn)dlsym(framework, "SLSMainConnectionID");
        create = (CreateFn)dlsym(framework, "SLSSpaceCreate");
        destroy = (DestroyFn)dlsym(framework, "SLSSpaceDestroy");
        setLevel = (SetLevelFn)dlsym(framework, "SLSSpaceSetAbsoluteLevel");
        getLevel = (GetLevelFn)dlsym(framework, "SLSSpaceGetAbsoluteLevel");
        show = (ShowFn)dlsym(framework, "SLSShowSpaces");
        hide = (ShowFn)dlsym(framework, "SLSHideSpaces");
        addWindows = (AddFn)dlsym(framework, "SLSSpaceAddWindowsAndRemoveFromSpaces");
        removeWindows = (RemoveFn)dlsym(framework, "SLSRemoveWindowsFromSpaces");
        int32_t *level = (int32_t *)dlsym(framework, "kSLSSpaceAbsoluteLevelNotificationCenterAtScreenLock");
        if (!mainConnection || !create || !destroy || !setLevel || !getLevel || !show || !hide ||
            !addWindows || !removeWindows || !level) return false;
        connection = mainConnection();
        raisedLevel = *level;
        return connection != 0 && raisedLevel > 0;
    }
};

static BOOL SKBoolValue(CFDictionaryRef dict, CFStringRef key, BOOL fallback)
{
    if (!dict) return fallback;
    CFTypeRef value = CFDictionaryGetValue(dict, key);
    return value && CFGetTypeID(value) == CFBooleanGetTypeID() ? CFBooleanGetValue((CFBooleanRef)value) : fallback;
}

@interface SKAppDelegate : NSObject <NSApplicationDelegate, SKKeyboardDelegate>
@property(nonatomic, strong) SKKeyboardPanel *panel;
@property(nonatomic, strong) SKKeyboardView *keyboard;
@property(nonatomic, strong) NSStatusItem *statusItem;
@property(nonatomic, strong) NSTimer *lockTimer;
@end

@implementation SKAppDelegate {
    IOHIDManagerRef _hidManager;
    IOHIDDeviceRef _hidDevice;
    dispatch_queue_t _hidQueue;
    SKLockScreenSpace _lockSpace;
    BOOL _loginWindow;
    BOOL _wasLocked;
    BOOL _manualVisible;
    BOOL _manualSuppressed;
    BOOL _floating;
    NSPoint _floatingOrigin;
}

static void SKDeviceMatched(void *context, IOReturn result, void *sender, IOHIDDeviceRef device)
{
    (void)result; (void)sender;
    SKAppDelegate *self = (__bridge SKAppDelegate *)context;
    if (!self || !device) return;
    if (!self->_hidDevice) {
        self->_hidDevice = device;
        (void)IOHIDDeviceOpen(device, kIOHIDOptionsTypeNone);
    }
}

static void SKDeviceRemoved(void *context, IOReturn result, void *sender, IOHIDDeviceRef device)
{
    (void)result; (void)sender;
    SKAppDelegate *self = (__bridge SKAppDelegate *)context;
    if (self && device == self->_hidDevice) self->_hidDevice = nullptr;
}

- (BOOL)screenIsLocked:(BOOL *)loginWindow
{
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    BOOL onConsole = SKBoolValue(session, kCGSessionOnConsoleKey, TRUE);
    BOOL loginDone = SKBoolValue(session, kCGSessionLoginDoneKey, TRUE);
    BOOL locked = session ? SKBoolValue(session, CFSTR("CGSSessionScreenIsLocked"), FALSE) : TRUE;
    BOOL isLogin = !session || !onConsole || !loginDone;
    if (loginWindow) *loginWindow = isLogin;
    if (session) CFRelease(session);
    return isLogin || locked;
}

- (void)setupHID
{
    _hidQueue = dispatch_queue_create("org.unixnu.sheng-keyboard.hid", DISPATCH_QUEUE_SERIAL);
    _hidManager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!_hidManager) return;
    NSDictionary *matching = @{
        @kIOHIDVendorIDKey: @(kVendorID),
        @kIOHIDProductIDKey: @(kProductID),
    };
    IOHIDManagerSetDeviceMatching(_hidManager, (__bridge CFDictionaryRef)matching);
    IOHIDManagerRegisterDeviceMatchingCallback(_hidManager, SKDeviceMatched, (__bridge void *)self);
    IOHIDManagerRegisterDeviceRemovalCallback(_hidManager, SKDeviceRemoved, (__bridge void *)self);
    IOHIDManagerScheduleWithRunLoop(_hidManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
    (void)IOHIDManagerOpen(_hidManager, kIOHIDOptionsTypeNone);
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification
{
    (void)notification;
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [self setupHID];
    _wasLocked = [self screenIsLocked:&_loginWindow];

    const NSRect frame = NSMakeRect(0, 0, 820, 292);
    self.keyboard = [[SKKeyboardView alloc] initWithFrame:frame];
    self.keyboard.delegate = self;
    self.panel = [[SKKeyboardPanel alloc] initWithContentRect:frame
                                                    styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
    self.panel.opaque = NO;
    self.panel.backgroundColor = NSColor.clearColor;
    self.panel.hasShadow = YES;
    self.panel.hidesOnDeactivate = NO;
    self.panel.level = NSPopUpMenuWindowLevel;
    self.panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                    NSWindowCollectionBehaviorFullScreenAuxiliary |
                                    NSWindowCollectionBehaviorIgnoresCycle;
    self.panel.movableByWindowBackground = YES;
    self.panel.contentView = self.keyboard;
    self.panel.acceptsMouseMovedEvents = NO;

    if (!_loginWindow) {
        NSStatusItem *item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
        NSImage *image = [NSImage imageWithSystemSymbolName:@"keyboard" accessibilityDescription:@"Sheng Keyboard"];
        image.size = NSMakeSize(16, 16);
        item.button.image = image;
        item.button.toolTip = @"Sheng 屏幕键盘";
        item.button.target = self;
        item.button.action = @selector(toggleKeyboard:);
        self.statusItem = item;
    }

    NSNotificationCenter *workspace = [NSWorkspace sharedWorkspace].notificationCenter;
    [workspace addObserver:self selector:@selector(screenStateChanged:)
                      name:NSWorkspaceScreensDidSleepNotification object:nil];
    [workspace addObserver:self selector:@selector(screenStateChanged:)
                      name:NSWorkspaceScreensDidWakeNotification object:nil];
    NSDistributedNotificationCenter *distributed = [NSDistributedNotificationCenter defaultCenter];
    [distributed addObserver:self selector:@selector(lockStateChanged:)
                         name:@"com.apple.screenIsLocked" object:nil];
    [distributed addObserver:self selector:@selector(lockStateChanged:)
                         name:@"com.apple.screenIsUnlocked" object:nil];

    [self rebuildHeaderButtons];
    [self refreshState];
}

- (void)applicationWillTerminate:(NSNotification *)notification
{
    (void)notification;
    [self clearAllKeys];
    _lockSpace.lower();
    if (_hidManager) {
        IOHIDManagerUnscheduleFromRunLoop(_hidManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
        IOHIDManagerClose(_hidManager, kIOHIDOptionsTypeNone);
        CFRelease(_hidManager);
        _hidManager = nullptr;
    }
}

- (void)dealloc
{
    if (_hidManager) CFRelease(_hidManager);
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [[NSDistributedNotificationCenter defaultCenter] removeObserver:self];
}

- (NSRect)keyboardFrameForLocked:(BOOL)locked
{
    NSScreen *screen = NSScreen.mainScreen ?: NSScreen.screens.firstObject;
    NSRect visible = screen ? screen.frame : NSMakeRect(0, 0, 1520, 980);
    const BOOL portrait = visible.size.height > visible.size.width;
    CGFloat width = portrait ? MIN(visible.size.width - 12, 820) : MIN(visible.size.width - 28, _floating ? 760 : 930);
    CGFloat height = portrait ? 300 : 292;
    width = MAX(320, width);
    height = MAX(220, height);
    if (_floating) {
        if (NSEqualPoints(_floatingOrigin, NSZeroPoint))
            _floatingOrigin = NSMakePoint(NSMidX(visible) - width * 0.5, NSMidY(visible) - height * 0.5);
        _floatingOrigin.x = MIN(MAX(_floatingOrigin.x, visible.origin.x + 8), NSMaxX(visible) - width - 8);
        _floatingOrigin.y = MIN(MAX(_floatingOrigin.y, visible.origin.y + 8), NSMaxY(visible) - height - 8);
        return NSMakeRect(round(_floatingOrigin.x), round(_floatingOrigin.y), width, height);
    }
    const CGFloat bottom = locked ? 200.0 : 16.0;
    return NSMakeRect(round(NSMidX(visible) - width * 0.5), visible.origin.y + bottom, width, height);
}

- (void)showKeyboardLocked:(BOOL)locked
{
    self.keyboard.lockScreen = locked;
    self.keyboard.floating = _floating;
    [self rebuildHeaderButtons];
    [self.keyboard setLayoutDirty];
    NSRect frame = [self keyboardFrameForLocked:locked];
    if (!NSEqualRects(self.panel.frame, frame)) [self.panel setFrame:frame display:YES];
    [self.panel orderFrontRegardless];
    if (locked) (void)_lockSpace.raise(self.panel);
    else _lockSpace.lower();
}

- (void)hideKeyboard
{
    [self clearAllKeys];
    _lockSpace.lower();
    [self.panel orderOut:nil];
}

- (void)rebuildHeaderButtons
{
    [self.keyboard setLayoutDirty];
}

- (void)refreshState
{
    BOOL isLocked = NO;
    isLocked = [self screenIsLocked:&_loginWindow];
    if (isLocked && !_wasLocked) _manualSuppressed = NO;
    _wasLocked = isLocked;
    const BOOL awake = !CGDisplayIsAsleep(CGMainDisplayID());
    const BOOL shouldShow = awake && (isLocked ? !_manualSuppressed : _manualVisible);
    if (shouldShow) [self showKeyboardLocked:isLocked];
    else [self hideKeyboard];

    if (isLocked && awake && !self.lockTimer) {
        __weak SKAppDelegate *weakSelf = self;
        self.lockTimer = [NSTimer scheduledTimerWithTimeInterval:0.25 repeats:YES block:^(NSTimer *timer) {
            (void)timer;
            [weakSelf refreshState];
        }];
        self.lockTimer.tolerance = 0.04;
    } else if ((!isLocked || !awake) && self.lockTimer) {
        [self.lockTimer invalidate];
        self.lockTimer = nil;
    }
}

- (void)screenStateChanged:(NSNotification *)notification
{
    (void)notification;
    dispatch_async(dispatch_get_main_queue(), ^{ [self refreshState]; });
}

- (void)lockStateChanged:(NSNotification *)notification
{
    (void)notification;
    dispatch_async(dispatch_get_main_queue(), ^{
        self->_manualSuppressed = NO;
        [self refreshState];
    });
}

- (void)toggleKeyboard:(id)sender
{
    (void)sender;
    _manualVisible = !_manualVisible;
    if (!_manualVisible) _manualSuppressed = NO;
    [self refreshState];
}

- (uint8_t)checksumForPacket:(const uint8_t *)packet
{
    uint8_t sum = 0x5a;
    for (unsigned i = 1; i < 9; ++i) sum ^= packet[i];
    return sum;
}

- (void)writeOperation:(uint8_t)operation modifiers:(uint8_t)mods usage:(uint8_t)usage
{
    IOHIDDeviceRef device = _hidDevice;
    if (!device) return;
    CFRetain(device);
    dispatch_async(_hidQueue, ^{
        uint8_t packet[10] = {0};
        packet[0] = kFeatureReportID;
        packet[1] = (uint8_t)((kFeatureVersion << 4) | (operation & 0x0f));
        packet[2] = mods;
        packet[3] = usage;
        packet[9] = [self checksumForPacket:packet];
        IOReturn rc = IOHIDDeviceSetReport(device, kIOHIDReportTypeFeature, kFeatureReportID, packet, sizeof(packet));
        if (rc != kIOReturnSuccess)
            rc = IOHIDDeviceSetReport(device, kIOHIDReportTypeFeature, kFeatureReportID, packet + 1, sizeof(packet) - 1);
        (void)rc;
        CFRelease(device);
    });
}

- (void)clearAllKeys
{
    [self writeOperation:kOpClearAll modifiers:0 usage:0];
}

- (void)keyboardView:(SKKeyboardView *)view keyDown:(uint8_t)usage modifiers:(uint8_t)mods
{
    (void)view;
    [self writeOperation:kOpSetKeyState modifiers:mods usage:usage];
}

- (void)keyboardViewKeyUp:(SKKeyboardView *)view
{
    (void)view;
    [self writeOperation:kOpSetKeyState modifiers:0 usage:0];
}

- (void)keyboardViewDidRequestFloating:(SKKeyboardView *)view
{
    (void)view;
    _floating = !_floating;
    if (_floating) {
        const NSRect f = self.panel.frame;
        _floatingOrigin = f.origin;
    }
    [self refreshState];
}

- (void)keyboardViewDidRequestSplit:(SKKeyboardView *)view
{
    self.keyboard.split = !self.keyboard.split;
    [self.keyboard setLayoutDirty];
    (void)view;
}

- (void)keyboardViewDidRequestDismiss:(SKKeyboardView *)view
{
    (void)view;
    if (_wasLocked) _manualSuppressed = YES;
    else _manualVisible = NO;
    [self refreshState];
}
@end

int main(int argc, const char *argv[])
{
    (void)argc; (void)argv;
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        SKAppDelegate *delegate = [[SKAppDelegate alloc] init];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
