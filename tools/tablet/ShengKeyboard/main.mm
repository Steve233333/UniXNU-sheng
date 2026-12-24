// SPDX-License-Identifier: BSD-2-Clause-Patent
// Native screen keyboard for sheng.  It draws a non-activating AppKit panel,
// lifts it above the stock macOS lock screen through SkyLight, and writes
// validated 6KRO Feature Report states to ShengHidInput's vendor control
// surface, which forwards them to the in-kernel virtual boot keyboard.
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
#include <unistd.h>
#include <vector>

static NSString *const kBundleID = @"org.unixnu.sheng-keyboard";
static const uint16_t kVendorID = 0x2717;
static const uint16_t kProductID = 0x6f02;       // TCC-free vendor control surface
static const uint16_t kKeyboardProductID = 0x6f01; // in-kernel virtual boot keyboard
static const uint8_t kFeatureReportID = 7;
static const uint8_t kFeatureVersion = 1;
static const uint8_t kOpSetKeyState = 1;
static const uint8_t kOpClearAll = 2;

// HID modifier bits are 0x01 Control, 0x02 Shift, 0x04 Option, 0x08 Command.
// Keep the board protocol separate from the USB modifier bit positions above.
static const uint8_t kStickyCtrl = 0x01u;
static const uint8_t kStickyShift = 0x02u;
static const uint8_t kStickyOption = 0x04u;
static const uint8_t kStickyCommand = 0x08u;
static const uint8_t kModShift = kStickyShift;

typedef NS_ENUM(NSInteger, SKLayer) {
    SKLayerLetters = 0,
    SKLayerNumbers,
    SKLayerSymbols,
};

typedef NS_ENUM(NSInteger, SKKeyType) {
    SKKeyCharacter = 0,
    SKKeyBackspace,
    SKKeyReturn,
    SKKeySpace,
    SKKeyShift,
    SKKeyCommand,
    SKKeyOption,
    SKKeyControl,
    SKKeyLayerNumbers,
    SKKeyLayerSymbols,
    SKKeyLayerLetters,
    SKKeyDismiss,
};

typedef NS_ENUM(NSInteger, SKHeaderAction) {
    SKHeaderClear = 0,
    SKHeaderFloat,
    SKHeaderSplit,
    SKHeaderDismiss,
};

@interface SKKeySpec : NSObject
@property(nonatomic, copy) NSString *label;
@property(nonatomic, copy) NSString *flickLabel;
@property(nonatomic) uint8_t usage;
@property(nonatomic) uint8_t flickUsage;
@property(nonatomic) uint8_t mods;
@property(nonatomic) uint8_t flickMods;
@property(nonatomic) SKKeyType type;
@property(nonatomic) CGFloat weight;
@end
@implementation SKKeySpec
@end

static SKKeySpec *SKMakeKey(NSString *label, uint8_t usage, SKKeyType type, CGFloat weight,
                            uint8_t mods = 0, NSString *flickLabel = nil,
                            uint8_t flickUsage = 0, uint8_t flickMods = 0)
{
    SKKeySpec *key = [[SKKeySpec alloc] init];
    key.label = label ?: @"";
    key.flickLabel = flickLabel ?: @"";
    key.usage = usage;
    key.flickUsage = flickUsage;
    key.mods = mods;
    key.flickMods = flickMods;
    key.type = type;
    key.weight = weight;
    return key;
}

static SKKeySpec *SKChar(NSString *label, uint8_t usage, uint8_t mods = 0, CGFloat weight = 1.0,
                         NSString *flickLabel = nil, uint8_t flickUsage = 0, uint8_t flickMods = 0)
{
    return SKMakeKey(label, usage, SKKeyCharacter, weight, mods, flickLabel, flickUsage, flickMods);
}

static SKKeySpec *SKFn(NSString *label, uint8_t usage, SKKeyType type, CGFloat weight)
{
    return SKMakeKey(label, usage, type, weight);
}

static NSArray<NSArray<SKKeySpec *> *> *SKRowsForLayer(SKLayer layer, BOOL lockScreen)
{
    NSMutableArray<NSArray<SKKeySpec *> *> *rows = [NSMutableArray array];
    if (layer == SKLayerLetters) {
        [rows addObject:@[
            SKChar(@"q", 0x14, 0, 1.0, @"1", 0x1e), SKChar(@"w", 0x1a, 0, 1.0, @"2", 0x1f),
            SKChar(@"e", 0x08, 0, 1.0, @"3", 0x20), SKChar(@"r", 0x15, 0, 1.0, @"4", 0x21),
            SKChar(@"t", 0x17, 0, 1.0, @"5", 0x22), SKChar(@"y", 0x1c, 0, 1.0, @"6", 0x23),
            SKChar(@"u", 0x18, 0, 1.0, @"7", 0x24), SKChar(@"i", 0x0c, 0, 1.0, @"8", 0x25),
            SKChar(@"o", 0x12, 0, 1.0, @"9", 0x26), SKChar(@"p", 0x13, 0, 1.0, @"0", 0x27),
            SKFn(@"⌫", 0x2a, SKKeyBackspace, 1.45),
        ]];
        [rows addObject:@[
            SKChar(@"a", 0x04, 0, 1.0, @"@", 0x1f, kModShift),
            SKChar(@"s", 0x16, 0, 1.0, @"#", 0x20, kModShift),
            SKChar(@"d", 0x07, 0, 1.0, @"$", 0x21, kModShift),
            SKChar(@"f", 0x09, 0, 1.0, @"%", 0x22, kModShift),
            SKChar(@"g", 0x0a, 0, 1.0, @"&", 0x24, kModShift),
            SKChar(@"h", 0x0b, 0, 1.0, @"*", 0x25, kModShift),
            SKChar(@"j", 0x0d, 0, 1.0, @"(", 0x26, kModShift),
            SKChar(@"k", 0x0e, 0, 1.0, @")", 0x27, kModShift),
            SKChar(@"l", 0x0f, 0, 1.0, @"\"", 0x34, kModShift),
            SKFn(@"return", 0x28, SKKeyReturn, 1.65),
        ]];
        [rows addObject:@[
            SKFn(@"⇧", 0, SKKeyShift, 1.35),
            SKChar(@"z", 0x1d, 0, 1.0, @"'", 0x34),
            SKChar(@"x", 0x1b, 0, 1.0, @"-", 0x2d),
            SKChar(@"c", 0x06, 0, 1.0, @":", 0x33, kModShift),
            SKChar(@"v", 0x19, 0, 1.0, @";", 0x33),
            SKChar(@"b", 0x05, 0, 1.0, @"/", 0x38),
            SKChar(@"n", 0x11, 0, 1.0, @"?", 0x38, kModShift),
            SKChar(@"m", 0x10, 0, 1.0, @"!", 0x1e, kModShift),
            SKChar(@",", 0x36, 0, 0.92, @"!", 0x1e, kModShift),
            SKChar(@".", 0x37, 0, 0.92, @"?", 0x38, kModShift),
            SKFn(@"⇧", 0, SKKeyShift, 1.35),
        ]];
    } else if (layer == SKLayerNumbers) {
        [rows addObject:@[
            SKChar(@"1", 0x1e), SKChar(@"2", 0x1f), SKChar(@"3", 0x20), SKChar(@"4", 0x21),
            SKChar(@"5", 0x22), SKChar(@"6", 0x23), SKChar(@"7", 0x24), SKChar(@"8", 0x25),
            SKChar(@"9", 0x26), SKChar(@"0", 0x27), SKFn(@"⌫", 0x2a, SKKeyBackspace, 1.45),
        ]];
        [rows addObject:@[
            SKChar(@"-", 0x2d), SKChar(@"/", 0x38), SKChar(@":", 0x33, kModShift),
            SKChar(@";", 0x33), SKChar(@"(", 0x26, kModShift), SKChar(@")", 0x27, kModShift),
            SKChar(@"$", 0x21, kModShift), SKChar(@"&", 0x24, kModShift),
            SKChar(@"@", 0x1f, kModShift), SKChar(@"\"", 0x34, kModShift),
            SKFn(@"return", 0x28, SKKeyReturn, 1.65),
        ]];
        [rows addObject:@[
            SKFn(@"#+=", 0, SKKeyLayerSymbols, 1.35),
            SKChar(@"!", 0x1e, kModShift), SKChar(@"?", 0x38, kModShift),
            SKChar(@",", 0x36), SKChar(@".", 0x37), SKChar(@"'", 0x34),
            SKChar(@"[", 0x2f), SKChar(@"]", 0x30), SKChar(@"{", 0x2f, kModShift),
            SKChar(@"}", 0x30, kModShift), SKChar(@"+", 0x2e, kModShift),
        ]];
    } else {
        [rows addObject:@[
            SKChar(@"[", 0x2f), SKChar(@"]", 0x30), SKChar(@"{", 0x2f, kModShift),
            SKChar(@"}", 0x30, kModShift), SKChar(@"#", 0x20, kModShift),
            SKChar(@"%", 0x22, kModShift), SKChar(@"^", 0x23, kModShift),
            SKChar(@"*", 0x25, kModShift), SKChar(@"+", 0x2e, kModShift),
            SKChar(@"=", 0x2e), SKFn(@"⌫", 0x2a, SKKeyBackspace, 1.45),
        ]];
        [rows addObject:@[
            SKChar(@"_", 0x2d, kModShift), SKChar(@"\\", 0x31),
            SKChar(@"|", 0x31, kModShift), SKChar(@"~", 0x35, kModShift),
            SKChar(@"<", 0x36, kModShift), SKChar(@">", 0x37, kModShift),
            SKChar(@"`", 0x35), SKChar(@".", 0x37), SKChar(@",", 0x36),
            SKFn(@"return", 0x28, SKKeyReturn, 1.65),
        ]];
        [rows addObject:@[
            SKFn(@"123", 0, SKKeyLayerNumbers, 1.35),
            SKChar(@"!", 0x1e, kModShift), SKChar(@"?", 0x38, kModShift),
            SKChar(@"@", 0x1f, kModShift), SKChar(@"$", 0x21, kModShift),
            SKChar(@"&", 0x24, kModShift), SKChar(@"'", 0x34),
            SKChar(@"\"", 0x34, kModShift), SKChar(@"/", 0x38),
            SKChar(@":", 0x33, kModShift),
        ]];
    }

    NSMutableArray<SKKeySpec *> *bottom = [NSMutableArray array];
    if (layer == SKLayerLetters) {
        [bottom addObject:SKFn(@".?123", 0, SKKeyLayerNumbers, 1.30)];
    } else if (layer == SKLayerNumbers) {
        [bottom addObject:SKFn(@"ABC", 0, SKKeyLayerLetters, 1.30)];
    } else {
        [bottom addObject:SKFn(@"123", 0, SKKeyLayerNumbers, 1.30)];
    }
    if (!lockScreen) {
        [bottom addObject:SKFn(@"⌃", 0, SKKeyControl, 0.80)];
        [bottom addObject:SKFn(@"⌥", 0, SKKeyOption, 0.80)];
        [bottom addObject:SKFn(@"⌘", 0, SKKeyCommand, 0.92)];
    }
    [bottom addObject:SKFn(@"空格", 0x2c, SKKeySpace, lockScreen ? 5.6 : 4.45)];
    [bottom addObject:SKFn(@"收起", 0, SKKeyDismiss, 1.15)];
    [rows addObject:[bottom copy]];
    return [rows copy];
}

@class SKKeyboardView;
@protocol SKKeyboardDelegate <NSObject>
- (void)keyboardView:(SKKeyboardView *)view typeUsage:(uint8_t)usage modifiers:(uint8_t)mods;
- (void)keyboardViewDidRequestClear:(SKKeyboardView *)view;
- (void)keyboardViewDidRequestFloating:(SKKeyboardView *)view;
- (void)keyboardViewDidRequestSplit:(SKKeyboardView *)view;
- (void)keyboardViewDidRequestDismiss:(SKKeyboardView *)view;
@end

@interface SKActivePress : NSObject
@property(nonatomic) NSInteger row;
@property(nonatomic) NSInteger column;
@property(nonatomic) NSInteger header;
@property(nonatomic, strong) SKKeySpec *key;
@property(nonatomic) NSPoint downPoint;
@property(nonatomic) NSPoint lastPoint;
@property(nonatomic) BOOL flicked;
@property(nonatomic) BOOL committed;
@property(nonatomic) BOOL modifierUsed;
@property(nonatomic) BOOL movedOff;
@property(nonatomic, strong) SKKeySpec *initialKey;
@end
@implementation SKActivePress
@end

@interface SKKeyboardView : NSView
@property(nonatomic, weak) id<SKKeyboardDelegate> delegate;
@property(nonatomic) BOOL lockScreen;
@property(nonatomic) BOOL floating;
@property(nonatomic) BOOL split;
@property(nonatomic) SKLayer currentLayer;
- (BOOL)isShiftActive;
- (void)setLayoutDirty;
- (void)clearState;
@end

@implementation SKKeyboardView {
    NSArray<NSArray<SKKeySpec *> *> *_rows;
    NSArray<NSArray<NSValue *> *> *_rowFrames;
    NSArray<NSValue *> *_headerFrames;
    NSMutableDictionary *_active;
    NSTimeInterval _lastShiftTapTime;
    uint8_t _stickyMods;
    SKLayer _keyLayer;
    BOOL _oneShotShift;
    BOOL _capsLock;
    BOOL _directTouchSeen;
    BOOL _mouseDraggingWindow;
    NSPoint _windowDragStart;
    NSPoint _windowOriginStart;
}

static NSString *const kMouseToken = @"org.unixnu.sheng-keyboard.mouse";

- (instancetype)initWithFrame:(NSRect)frame
{
    self = [super initWithFrame:frame];
    if (!self) return nil;
    _active = [NSMutableDictionary dictionary];
    _keyLayer = SKLayerLetters;
    self.wantsLayer = YES;
    self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
    self.allowedTouchTypes = NSTouchTypeMaskDirect;
    self.postsFrameChangedNotifications = YES;
    [self rebuildKeys];
    return self;
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (BOOL)acceptsFirstResponder { return NO; }

- (void)setLockScreen:(BOOL)lockScreen
{
    if (_lockScreen == lockScreen) return;
    _lockScreen = lockScreen;
    [self rebuildKeys];
}

- (void)setFloating:(BOOL)floating
{
    if (_floating == floating) return;
    _floating = floating;
    self.needsDisplay = YES;
}

- (void)setSplit:(BOOL)split
{
    if (_split == split) return;
    _split = split;
    [self layoutKeyFrames];
    self.needsDisplay = YES;
}

- (void)setCurrentLayer:(SKLayer)layer
{
    if (_keyLayer == layer) return;
    _keyLayer = layer;
    [self rebuildKeys];
}

- (SKLayer)currentLayer
{
    return _keyLayer;
}

- (void)setLayoutDirty
{
    [self rebuildKeys];
}

- (void)rebuildKeys
{
    _rows = SKRowsForLayer(_keyLayer, _lockScreen);
    [self layoutKeyFrames];
    self.needsDisplay = YES;
}

- (void)setFrameSize:(NSSize)newSize
{
    [super setFrameSize:newSize];
    [self layoutKeyFrames];
}

- (void)layoutKeyFrames
{
    NSMutableArray<NSArray<NSValue *> *> *allRows = [NSMutableArray array];
    const CGFloat width = self.bounds.size.width;
    const CGFloat height = self.bounds.size.height;
    const CGFloat headerH = 32.0;
    const CGFloat pad = 8.0;
    const CGFloat gap = 5.0;
    const CGFloat rowGap = 6.0;
    const CGFloat rowH = MAX(34.0, (height - headerH - pad * 2.0 - rowGap * 3.0) / 4.0);
    const CGFloat avail = MAX(80.0, width - pad * 2.0);
    CGFloat y = headerH + pad;

    for (NSArray<SKKeySpec *> *row in _rows) {
        NSMutableArray<NSValue *> *frames = [NSMutableArray arrayWithCapacity:row.count];
        if (!_split) {
            CGFloat total = 0.0;
            for (SKKeySpec *key in row) total += MAX(0.01, key.weight);
            const CGFloat usable = avail - gap * (CGFloat)(row.count - 1);
            CGFloat x = pad;
            for (SKKeySpec *key in row) {
                const CGFloat w = usable * MAX(0.01, key.weight) / MAX(0.01, total);
                [frames addObject:[NSValue valueWithRect:NSMakeRect(x, y, w, rowH)]];
                x += w + gap;
            }
        } else {
            const NSInteger middle = (NSInteger)((row.count + 1) / 2);
            const CGFloat centerGap = 26.0;
            const CGFloat wing = (avail - centerGap) * 0.5;
            for (NSInteger part = 0; part < 2; ++part) {
                NSRange range = part == 0
                    ? NSMakeRange(0, (NSUInteger)middle)
                    : NSMakeRange((NSUInteger)middle, row.count - (NSUInteger)middle);
                if (!range.length) continue;
                CGFloat total = 0.0;
                for (NSUInteger i = range.location; i < NSMaxRange(range); ++i)
                    total += MAX(0.01, row[i].weight);
                const CGFloat usable = wing - gap * (CGFloat)(range.length - 1);
                CGFloat x = part == 0 ? pad : pad + wing + centerGap;
                for (NSUInteger i = range.location; i < NSMaxRange(range); ++i) {
                    SKKeySpec *key = row[i];
                    const CGFloat w = usable * MAX(0.01, key.weight) / MAX(0.01, total);
                    [frames addObject:[NSValue valueWithRect:NSMakeRect(x, y, w, rowH)]];
                    x += w + gap;
                }
            }
        }
        [allRows addObject:frames];
        y += rowH + rowGap;
    }
    _rowFrames = allRows;

    const CGFloat headerW = 56.0;
    const CGFloat headerBH = 24.0;
    const CGFloat headerGap = 5.0;
    const CGFloat right = width - pad;
    NSMutableArray<NSValue *> *headers = [NSMutableArray arrayWithCapacity:4];
    for (NSInteger i = 3; i >= 0; --i) {
        const CGFloat x = right - (4 - i) * headerW - (3 - i) * headerGap;
        [headers addObject:[NSValue valueWithRect:NSMakeRect(x, 4.0, headerW, headerBH)]];
    }
    _headerFrames = [headers copy];
}

- (BOOL)isKey:(SKKeySpec *)key modifier:(uint8_t *)bit
{
    switch (key.type) {
        case SKKeyShift:   if (bit) *bit = kStickyShift; return YES;
        case SKKeyControl: if (bit) *bit = kStickyCtrl; return YES;
        case SKKeyOption:  if (bit) *bit = kStickyOption; return YES;
        case SKKeyCommand: if (bit) *bit = kStickyCommand; return YES;
        default: break;
    }
    return NO;
}

- (uint8_t)heldModifierBits
{
    uint8_t bits = 0;
    for (SKActivePress *press in _active.allValues) {
        uint8_t bit = 0;
        if (press.key && [self isKey:press.key modifier:&bit] && !press.committed)
            bits |= bit;
    }
    return bits;
}

- (BOOL)isShiftActive
{
    return _oneShotShift || _capsLock || (([self heldModifierBits] & kStickyShift) != 0);
}

- (uint8_t)baseModifiers
{
    uint8_t mods = _stickyMods | [self heldModifierBits];
    if (_oneShotShift || _capsLock) mods |= kStickyShift;
    return mods;
}

- (uint8_t)effectiveModifiersForKey:(SKKeySpec *)key
{
    uint8_t held = [self heldModifierBits];
    uint8_t mods = _stickyMods | (held & (kStickyCtrl | kStickyOption | kStickyCommand));
    if (key.type == SKKeyShift) return mods;
    if (_keyLayer == SKLayerLetters && key.type == SKKeyCharacter &&
        key.usage >= 0x04 && key.usage <= 0x1d) {
        if (_oneShotShift || _capsLock || (held & kStickyShift)) mods |= kStickyShift;
        return mods;
    }
    mods |= key.mods;
    return mods;
}

- (uint8_t)effectiveModifiersForFlick:(SKKeySpec *)key
{
    const uint8_t held = [self heldModifierBits];
    uint8_t mods = _stickyMods | (held & (kStickyCtrl | kStickyOption | kStickyCommand));
    mods |= key.flickMods;
    return mods;
}

- (void)clearOneShotModifiers
{
    _oneShotShift = NO;
    _stickyMods = 0;
}

- (void)markActiveModifiersUsed
{
    for (SKActivePress *press in _active.allValues) {
        uint8_t bit = 0;
        if (press.key && !press.committed && [self isKey:press.key modifier:&bit])
            press.modifierUsed = YES;
    }
}

- (NSInteger)headerAtPoint:(NSPoint)point
{
    for (NSUInteger i = 0; i < _headerFrames.count; ++i) {
        if (NSPointInRect(point, [_headerFrames[i] rectValue])) return (NSInteger)i;
    }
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

- (void)performTypeForPress:(SKActivePress *)press
{
    SKKeySpec *key = press.key;
    if (!key || press.committed) return;
    press.committed = YES;
    if ([self isKey:key modifier:nullptr]) return;

    uint8_t usage = key.usage;
    uint8_t mods = [self effectiveModifiersForKey:key];
    if (press.flicked && key.flickUsage) {
        usage = key.flickUsage;
        mods = [self effectiveModifiersForFlick:key];
    }
    if (!usage) return;
    [self markActiveModifiersUsed];
    [self.delegate keyboardView:self typeUsage:usage modifiers:mods];
    [self clearOneShotModifiers];
    if (_keyLayer != SKLayerLetters && key.type == SKKeyCharacter) {
        _keyLayer = SKLayerLetters;
        [self rebuildKeys];
    }
}

- (void)commitOtherUncommittedKeysExcept:(id)token
{
    NSArray *keys = [_active allKeys];
    for (id key in keys) {
        if ([key isEqual:token]) continue;
        SKActivePress *press = _active[key];
        if (!press || press.committed || press.header >= 0 || !press.key) continue;
        if ([self isKey:press.key modifier:nullptr]) continue;
        [self performTypeForPress:press];
    }
}

- (void)beginInteractionAtPoint:(NSPoint)point token:(id<NSCopying>)token
{
    if (!token || _active[token]) return;
    const NSInteger header = [self headerAtPoint:point];
    if (header >= 0) {
        SKActivePress *press = [[SKActivePress alloc] init];
        press.header = header;
        press.row = NSNotFound;
        press.column = NSNotFound;
        press.downPoint = point;
        press.lastPoint = point;
        _active[token] = press;
        self.needsDisplay = YES;
        return;
    }
    NSInteger row = -1, column = -1;
    if (![self keyAtPoint:point row:&row column:&column]) return;
    SKKeySpec *key = _rows[(NSUInteger)row][(NSUInteger)column];
    if (![self isKey:key modifier:nullptr]) [self commitOtherUncommittedKeysExcept:token];
    SKActivePress *press = [[SKActivePress alloc] init];
    press.header = -1;
    press.row = row;
    press.column = column;
    press.key = key;
    press.initialKey = key;
    press.downPoint = point;
    press.lastPoint = point;
    _active[token] = press;
    self.needsDisplay = YES;
}

- (void)moveInteractionToPoint:(NSPoint)point token:(id<NSCopying>)token
{
    SKActivePress *press = token ? _active[token] : nil;
    if (!press || press.committed) return;
    press.lastPoint = point;
    if (press.header >= 0) {
        press.movedOff = ([self headerAtPoint:point] != press.header);
        self.needsDisplay = YES;
        return;
    }
    SKKeySpec *key = press.key;
    if (!key) return;
    if ([self isKey:key modifier:nullptr]) {
        NSInteger row = -1, col = -1;
        press.movedOff = ![self keyAtPoint:point row:&row column:&col] || row != press.row || col != press.column;
        self.needsDisplay = YES;
        return;
    }
    if (key.flickUsage && key == press.initialKey) {
        const CGFloat dx = point.x - press.downPoint.x;
        const CGFloat dy = point.y - press.downPoint.y;
        if (dy > 15.0 && fabs(dx) < 38.0) {
            if (!press.flicked) {
                press.flicked = YES;
                self.needsDisplay = YES;
            }
            press.movedOff = NO;
            return;
        }
    }
    NSInteger row = -1, col = -1;
    if ([self keyAtPoint:point row:&row column:&col]) {
        SKKeySpec *next = _rows[(NSUInteger)row][(NSUInteger)col];
        if ([self isKey:next modifier:nullptr]) {
            press.key = next;
            press.row = row;
            press.column = col;
            press.initialKey = next;
            press.flicked = NO;
            press.movedOff = NO;
            self.needsDisplay = YES;
        } else if (next == key) {
            press.movedOff = NO;
        }
    } else {
        const CGFloat dx = point.x - press.downPoint.x;
        const CGFloat dy = point.y - press.downPoint.y;
        if (hypot(dx, dy) > 46.0) press.movedOff = YES;
        self.needsDisplay = YES;
    }
}

- (void)endInteractionForToken:(id<NSCopying>)token cancelled:(BOOL)cancelled
{
    SKActivePress *press = token ? _active[token] : nil;
    if (!press) return;
    [self commitOtherUncommittedKeysExcept:token];
    press = _active[token];
    if (!press) { self.needsDisplay = YES; return; }
    SKKeySpec *key = press.key;
    const NSInteger header = press.header;
    const BOOL movedOff = press.movedOff;
    const BOOL modifier = key && [self isKey:key modifier:nullptr];
    const BOOL modifierUsed = press.modifierUsed;
    const BOOL flicked = press.flicked;
    if (!cancelled && !movedOff && header < 0 && key) {
        if (modifier) {
            uint8_t bit = 0;
            [self isKey:key modifier:&bit];
            if (!modifierUsed) {
                if (bit == kStickyShift) {
                    const NSTimeInterval now = CACurrentMediaTime();
                    if (_capsLock) {
                        _capsLock = NO;
                        _oneShotShift = NO;
                        _lastShiftTapTime = now;
                    } else if (_lastShiftTapTime > 0.0 && now - _lastShiftTapTime < 0.34) {
                        _capsLock = YES;
                        _oneShotShift = NO;
                        _lastShiftTapTime = 0.0;
                    } else {
                        _oneShotShift = !_oneShotShift;
                        _lastShiftTapTime = now;
                    }
                } else {
                    _stickyMods ^= bit;
                }
            }
        } else if (key.type == SKKeyLayerNumbers) {
            _keyLayer = SKLayerNumbers;
            [self rebuildKeys];
        } else if (key.type == SKKeyLayerSymbols) {
            _keyLayer = SKLayerSymbols;
            [self rebuildKeys];
        } else if (key.type == SKKeyLayerLetters) {
            _keyLayer = SKLayerLetters;
            [self rebuildKeys];
        } else if (key.type == SKKeyDismiss) {
            [self.delegate keyboardViewDidRequestDismiss:self];
        } else if (!press.committed) {
            press.flicked = flicked;
            [self performTypeForPress:press];
        }
    }
    [_active removeObjectForKey:token];
    if (!cancelled && !movedOff && header >= 0) {
        const NSInteger up = [self headerAtPoint:press.lastPoint];
        if (up == header) {
            switch ((SKHeaderAction)header) {
                case SKHeaderClear:   [self.delegate keyboardViewDidRequestClear:self]; break;
                case SKHeaderFloat:   [self.delegate keyboardViewDidRequestFloating:self]; break;
                case SKHeaderSplit:   [self.delegate keyboardViewDidRequestSplit:self]; break;
                case SKHeaderDismiss: [self.delegate keyboardViewDidRequestDismiss:self]; break;
            }
        }
    }
    self.needsDisplay = YES;
}

- (void)clearState
{
    [_active removeAllObjects];
    _oneShotShift = NO;
    _capsLock = NO;
    _stickyMods = 0;
    _lastShiftTapTime = 0.0;
    self.needsDisplay = YES;
}

- (void)touchesBeganWithEvent:(NSEvent *)event
{
    _directTouchSeen = YES;
    [_active removeObjectForKey:kMouseToken];
    NSSet<NSTouch *> *touches = [event touchesMatchingPhase:NSTouchPhaseBegan inView:self];
    for (NSTouch *touch in touches) {
        NSPoint p = [touch locationInView:self];
        [self beginInteractionAtPoint:p token:touch.identity];
    }
    [self setNeedsDisplay:YES];
}

- (void)touchesMovedWithEvent:(NSEvent *)event
{
    _directTouchSeen = YES;
    NSSet<NSTouch *> *touches = [event touchesMatchingPhase:NSTouchPhaseMoved inView:self];
    for (NSTouch *touch in touches) {
        NSPoint p = [touch locationInView:self];
        [self moveInteractionToPoint:p token:touch.identity];
    }
}

- (void)touchesEndedWithEvent:(NSEvent *)event
{
    _directTouchSeen = YES;
    NSSet<NSTouch *> *touches = [event touchesMatchingPhase:NSTouchPhaseEnded inView:self];
    for (NSTouch *touch in touches)
        [self endInteractionForToken:touch.identity cancelled:NO];
}

- (void)touchesCancelledWithEvent:(NSEvent *)event
{
    _directTouchSeen = YES;
    NSSet<NSTouch *> *touches = [event touchesMatchingPhase:NSTouchPhaseCancelled inView:self];
    for (NSTouch *touch in touches)
        [self endInteractionForToken:touch.identity cancelled:YES];
    NSArray *keys = [_active allKeys];
    for (id token in keys) [self endInteractionForToken:token cancelled:YES];
}

- (void)mouseDown:(NSEvent *)event
{
    if (_directTouchSeen) return;
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    if (_floating && point.y < 32.0 && [self headerAtPoint:point] < 0) {
        _mouseDraggingWindow = YES;
        _windowDragStart = [NSEvent mouseLocation];
        _windowOriginStart = self.window.frame.origin;
        return;
    }
    [self beginInteractionAtPoint:point token:kMouseToken];
}

- (void)mouseDragged:(NSEvent *)event
{
    if (_directTouchSeen) return;
    if (_mouseDraggingWindow) {
        NSPoint now = [NSEvent mouseLocation];
        self.window.frameOrigin = NSMakePoint(
            round(_windowOriginStart.x + now.x - _windowDragStart.x),
            round(_windowOriginStart.y + now.y - _windowDragStart.y));
        return;
    }
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    [self moveInteractionToPoint:point token:kMouseToken];
}

- (void)mouseUp:(NSEvent *)event
{
    if (_directTouchSeen) return;
    if (_mouseDraggingWindow) {
        _mouseDraggingWindow = NO;
        return;
    }
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    [self moveInteractionToPoint:point token:kMouseToken];
    [self endInteractionForToken:kMouseToken cancelled:NO];
}

- (BOOL)hasActiveKeyAtRow:(NSUInteger)row column:(NSUInteger)column
{
    for (SKActivePress *press in _active.allValues) {
        if (!press.committed && press.header < 0 && press.row == (NSInteger)row &&
            press.column == (NSInteger)column) return YES;
    }
    return NO;
}

- (BOOL)activePressFlickedAtRow:(NSUInteger)row column:(NSUInteger)column
{
    for (SKActivePress *press in _active.allValues) {
        if (!press.committed && press.header < 0 && press.row == (NSInteger)row &&
            press.column == (NSInteger)column && press.flicked) return YES;
    }
    return NO;
}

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
    NSBezierPath *panelPath = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bounds, 1.0, 1.0)
                                                             xRadius:22.0 yRadius:22.0];
    NSGradient *panelGradient =
        [[NSGradient alloc] initWithStartingColor:[NSColor colorWithSRGBRed:0.10 green:0.11 blue:0.15 alpha:0.97]
                                      endingColor:[NSColor colorWithSRGBRed:0.045 green:0.05 blue:0.075 alpha:0.97]];
    [panelGradient drawInBezierPath:panelPath angle:-90.0];
    [[NSColor colorWithWhite:1.0 alpha:0.16] setStroke];
    panelPath.lineWidth = 1.0;
    [panelPath stroke];

    const NSArray<NSString *> *headerLabels = @[@"清空", _floating ? @"停靠" : @"浮窗",
                                                _split ? @"合并" : @"分裂", @"收起"];
    NSFont *headerFont = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
    for (NSUInteger i = 0; i < _headerFrames.count && i < headerLabels.count; ++i) {
        const NSRect rect = [_headerFrames[i] rectValue];
        BOOL pressed = NO;
        for (SKActivePress *press in _active.allValues) {
            if (press.header == (NSInteger)i && !press.movedOff) { pressed = YES; break; }
        }
        NSColor *fill = pressed
            ? [NSColor colorWithSRGBRed:0.04 green:0.50 blue:1.0 alpha:0.96]
            : [NSColor colorWithWhite:0.19 alpha:0.94];
        [self drawRoundedRect:rect radius:8.0 fill:fill
                       stroke:[NSColor colorWithWhite:1.0 alpha:0.10]];
        [self drawCenteredText:headerLabels[i] inRect:rect font:headerFont color:NSColor.whiteColor];
    }

    NSFont *keyFont = [NSFont systemFontOfSize:17.0 weight:NSFontWeightMedium];
    NSFont *smallFont = [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium];
    NSFont *hintFont = [NSFont systemFontOfSize:10.0 weight:NSFontWeightRegular];
    const BOOL shiftOn = [self isShiftActive];
    for (NSUInteger r = 0; r < _rows.count && r < _rowFrames.count; ++r) {
        NSArray<SKKeySpec *> *row = _rows[r];
        NSArray<NSValue *> *frames = _rowFrames[r];
        for (NSUInteger c = 0; c < row.count && c < frames.count; ++c) {
            SKKeySpec *key = row[c];
            const NSRect rect = [frames[c] rectValue];
            const BOOL pressed = [self hasActiveKeyAtRow:r column:c];
            const BOOL flicked = [self activePressFlickedAtRow:r column:c];
            const BOOL functionKey = key.type != SKKeyCharacter;
            const BOOL accent = key.type == SKKeyReturn || key.type == SKKeyDismiss;
            BOOL modifierOn = NO;
            if (key.type == SKKeyShift) modifierOn = shiftOn;
            if (key.type == SKKeyCommand) modifierOn = (_stickyMods & kStickyCommand) != 0;
            if (key.type == SKKeyOption) modifierOn = (_stickyMods & kStickyOption) != 0;
            if (key.type == SKKeyControl) modifierOn = (_stickyMods & kStickyCtrl) != 0;

            NSColor *fill;
            if (pressed || modifierOn)
                fill = [NSColor colorWithSRGBRed:0.04 green:0.50 blue:1.0 alpha:0.97];
            else if (accent)
                fill = [NSColor colorWithSRGBRed:0.04 green:0.42 blue:0.88 alpha:0.90];
            else if (functionKey)
                fill = [NSColor colorWithWhite:0.21 alpha:0.95];
            else
                fill = [NSColor colorWithSRGBRed:0.27 green:0.29 blue:0.35 alpha:0.95];
            [self drawRoundedRect:rect radius:10.0 fill:fill
                           stroke:[NSColor colorWithWhite:1.0 alpha:0.12]];

            NSString *label = key.label;
            if (flicked && key.flickLabel.length) label = key.flickLabel;
            else if (key.type == SKKeyShift) label = _capsLock ? @"⇪" : @"⇧";
            else if (key.type == SKKeyCharacter && _keyLayer == SKLayerLetters &&
                     shiftOn && key.usage >= 0x04 && key.usage <= 0x1d)
                label = label.uppercaseString;

            const BOOL multiChar = label.length > 1 && key.type != SKKeySpace;
            [self drawCenteredText:label inRect:NSInsetRect(rect, 2.0, 1.0)
                              font:(multiChar ? smallFont : keyFont)
                             color:NSColor.whiteColor];

            if (key.flickLabel.length && !flicked) {
                NSString *hint = key.flickLabel;
                if (_keyLayer == SKLayerLetters && shiftOn &&
                    key.flickMods == 0 && key.flickUsage >= 0x04 && key.flickUsage <= 0x1d)
                    hint = hint.uppercaseString;
                [hint drawAtPoint:NSMakePoint(NSMaxX(rect) - 12.0, NSMinY(rect) + 3.0)
                   withAttributes:@{
                       NSFontAttributeName: hintFont,
                       NSForegroundColorAttributeName: [NSColor colorWithWhite:1.0 alpha:0.58],
                   }];
            }
        }
    }
}
@end

@interface SKKeyboardPanel : NSPanel
@end
@implementation SKKeyboardPanel
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
@end

// SkyLight places loginwindow above all normal desktop spaces.  Create a space
// at the same absolute level macOS uses for its own lock-screen interactive
// content, then move only our keyboard panel into it.
class SKLockScreenSpace {
public:
    bool raise(NSWindow *window) {
        if (!load() || !window) return false;
        const NSInteger number = window.windowNumber;
        if (number <= 0) return false;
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
        if (!members.count(number)) {
            addWindows(connection, space, (__bridge CFArrayRef)@[@(number)], 7);
            members.insert(number);
        }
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
    if (!value) return fallback;
    if (CFGetTypeID(value) == CFBooleanGetTypeID())
        return CFBooleanGetValue((CFBooleanRef)value);
    if (CFGetTypeID(value) == CFNumberGetTypeID()) {
        int n = 0;
        if (CFNumberGetValue((CFNumberRef)value, kCFNumberIntType, &n)) return n != 0;
    }
    return fallback;
}

static uint32_t SKDeviceInteger(IOHIDDeviceRef device, CFStringRef key)
{
    CFTypeRef value = IOHIDDeviceGetProperty(device, key);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID()) return 0;
    int32_t n = 0;
    return CFNumberGetValue((CFNumberRef)value, kCFNumberSInt32Type, &n) ? (uint32_t)n : 0;
}

static BOOL SKDeviceIsOurVirtualKeyboard(IOHIDDeviceRef device)
{
    if (!device || SKDeviceInteger(device, CFSTR(kIOHIDVendorIDKey)) != kVendorID) return NO;
    const uint32_t pid = SKDeviceInteger(device, CFSTR(kIOHIDProductIDKey));
    return pid == kProductID || pid == kKeyboardProductID;
}

static BOOL SKDeviceIsBoardInputProbe(IOHIDDeviceRef device)
{
    if (!device) return YES;
    const uint32_t vid = SKDeviceInteger(device, CFSTR(kIOHIDVendorIDKey));
    const uint32_t pid = SKDeviceInteger(device, CFSTR(kIOHIDProductIDKey));
    if (vid == 0u && pid == 0u) return YES;
    CFTypeRef productRef = IOHIDDeviceGetProperty(device, CFSTR(kIOHIDProductKey));
    if (productRef && CFGetTypeID(productRef) == CFStringGetTypeID())
        return CFStringCompare((CFStringRef)productRef, CFSTR("Offline HID input probe"), 0) == kCFCompareEqualTo;
    return NO;
}

@interface SKAppDelegate : NSObject <NSApplicationDelegate, SKKeyboardDelegate>
@property(nonatomic, strong) SKKeyboardPanel *panel;
@property(nonatomic, strong) SKKeyboardView *keyboard;
@property(nonatomic, strong) NSStatusItem *statusItem;
@property(nonatomic, strong) NSTimer *lockTimer;
- (void)externalKeyboardDeviceChanged:(IOHIDDeviceRef)device connected:(BOOL)connected;
@end

@implementation SKAppDelegate {
    IOHIDManagerRef _hidManager;
    IOHIDDeviceRef _hidDevice;
    dispatch_queue_t _hidQueue;
    IOHIDManagerRef _externalKeyboardManager;
    NSMutableSet<NSNumber *> *_externalKeyboardDevices;
    SKLockScreenSpace _lockSpace;
    BOOL _loginWindow;
    BOOL _externalKeyboard;
    BOOL _manualVisible;
    BOOL _manualSuppressed;
    BOOL _floating;
    BOOL _wasLocked;
    BOOL _wasAwake;
    BOOL _shown;
    BOOL _shownLocked;
    NSPoint _floatingOrigin;
}

static void SKDeviceMatched(void *context, IOReturn result, void *sender, IOHIDDeviceRef device)
{
    (void)result; (void)sender;
    SKAppDelegate *self = (__bridge SKAppDelegate *)context;
    if (!self || !device) return;
    if (!self->_hidDevice) {
        CFRetain(device);
        self->_hidDevice = device;
        (void)IOHIDDeviceOpen(device, kIOHIDOptionsTypeNone);
    }
}

static void SKDeviceRemoved(void *context, IOReturn result, void *sender, IOHIDDeviceRef device)
{
    (void)result; (void)sender;
    SKAppDelegate *self = (__bridge SKAppDelegate *)context;
    if (self && device && device == self->_hidDevice) {
        self->_hidDevice = nullptr;
        CFRelease(device);
    }
}

static void SKExternalKeyboardMatched(void *context, IOReturn result, void *sender, IOHIDDeviceRef device)
{
    (void)result; (void)sender;
    SKAppDelegate *self = (__bridge SKAppDelegate *)context;
    if (!self || !device || SKDeviceIsOurVirtualKeyboard(device) || SKDeviceIsBoardInputProbe(device)) return;
    [self externalKeyboardDeviceChanged:device connected:YES];
}

static void SKExternalKeyboardRemoved(void *context, IOReturn result, void *sender, IOHIDDeviceRef device)
{
    (void)result; (void)sender;
    SKAppDelegate *self = (__bridge SKAppDelegate *)context;
    if (!self || !device || SKDeviceIsOurVirtualKeyboard(device) || SKDeviceIsBoardInputProbe(device)) return;
    [self externalKeyboardDeviceChanged:device connected:NO];
}

static void SKDisplayReconfigured(CGDirectDisplayID display, CGDisplayChangeSummaryFlags flags, void *context)
{
    (void)display; (void)flags;
    SKAppDelegate *self = (__bridge SKAppDelegate *)context;
    if (!self) return;
    dispatch_async(dispatch_get_main_queue(), ^{ [self refreshState]; });
}

- (BOOL)screenIsLocked
{
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    const BOOL onConsole = SKBoolValue(session, kCGSessionOnConsoleKey, YES);
    BOOL locked = NO;
    if (_loginWindow) {
        // The LoginWindow-domain copy serves the boot/login window.  It stays hidden
        // behind an active Aqua user; when loginwindow owns the console it is visible.
        locked = onConsole;
    } else if (onConsole && session) {
        locked = SKBoolValue(session, CFSTR("CGSSessionScreenIsLocked"), NO);
    }
    if (session) CFRelease(session);
    return locked;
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

- (void)setupExternalKeyboardMonitor
{
    _externalKeyboardDevices = [NSMutableSet set];
    _externalKeyboardManager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!_externalKeyboardManager) return;
    NSDictionary *keyboard = @{
        @kIOHIDDeviceUsagePageKey: @(0x01),
        @kIOHIDDeviceUsageKey: @(0x06),
    };
    IOHIDManagerSetDeviceMatchingMultiple(_externalKeyboardManager,
                                           (__bridge CFArrayRef)@[keyboard]);
    IOHIDManagerRegisterDeviceMatchingCallback(_externalKeyboardManager,
                                               SKExternalKeyboardMatched, (__bridge void *)self);
    IOHIDManagerRegisterDeviceRemovalCallback(_externalKeyboardManager,
                                              SKExternalKeyboardRemoved, (__bridge void *)self);
    IOHIDManagerScheduleWithRunLoop(_externalKeyboardManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
    (void)IOHIDManagerOpen(_externalKeyboardManager, kIOHIDOptionsTypeNone);
}

- (void)externalKeyboardDeviceChanged:(IOHIDDeviceRef)device connected:(BOOL)connected
{
    NSNumber *key = @((uintptr_t)device);
    const BOOL before = _externalKeyboard;
    if (connected) [_externalKeyboardDevices addObject:key];
    else [_externalKeyboardDevices removeObject:key];
    _externalKeyboard = _externalKeyboardDevices.count > 0;
    if (before != _externalKeyboard) {
        if (_externalKeyboard) _manualSuppressed = NO;
        [self refreshState];
    }
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification
{
    (void)notification;
    _loginWindow = geteuid() < 500;
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [self setupHID];
    [self setupExternalKeyboardMonitor];

    const NSRect frame = NSMakeRect(0, 0, 960, 314);
    self.keyboard = [[SKKeyboardView alloc] initWithFrame:frame];
    self.keyboard.delegate = self;
    self.keyboard.lockScreen = _loginWindow;

    self.panel = [[SKKeyboardPanel alloc] initWithContentRect:frame
                                                    styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
    self.panel.opaque = NO;
    self.panel.backgroundColor = NSColor.clearColor;
    self.panel.hasShadow = NO;
    self.panel.hidesOnDeactivate = NO;
    self.panel.floatingPanel = YES;
    self.panel.canBecomeVisibleWithoutLogin = YES;
    self.panel.level = (NSWindowLevel)CGWindowLevelForKey(kCGAssistiveTechHighWindowLevelKey);
    self.panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                    NSWindowCollectionBehaviorFullScreenAuxiliary |
                                    NSWindowCollectionBehaviorIgnoresCycle;
    self.panel.contentView = self.keyboard;
    self.panel.acceptsMouseMovedEvents = NO;
    [self.panel invalidateShadow];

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
    [workspace addObserver:self selector:@selector(workspaceScreenChanged:)
                      name:NSWorkspaceScreensDidSleepNotification object:nil];
    [workspace addObserver:self selector:@selector(workspaceScreenChanged:)
                      name:NSWorkspaceScreensDidWakeNotification object:nil];
    [workspace addObserver:self selector:@selector(workspaceScreenChanged:)
                      name:NSWorkspaceSessionDidBecomeActiveNotification object:nil];
    [workspace addObserver:self selector:@selector(workspaceScreenChanged:)
                      name:NSWorkspaceSessionDidResignActiveNotification object:nil];

    NSDistributedNotificationCenter *distributed = [NSDistributedNotificationCenter defaultCenter];
    for (NSString *name in @[@"com.apple.screenIsLocked", @"com.apple.screenIsUnlocked",
                              @"com.apple.sessionDidBecomeActive", @"com.apple.sessionDidResignActive"]) {
        [distributed addObserver:self selector:@selector(lockStateChanged:) name:name object:nil];
    }
    CGDisplayRegisterReconfigurationCallback(SKDisplayReconfigured, (__bridge void *)self);

    _wasAwake = !CGDisplayIsAsleep(CGMainDisplayID());
    _wasLocked = [self screenIsLocked];
    [self refreshState];
}

- (void)applicationWillTerminate:(NSNotification *)notification
{
    (void)notification;
    self.lockTimer = nil;
    [self.keyboard clearState];
    [self sendClearSynchronously];
    _lockSpace.lower();
    CGDisplayRemoveReconfigurationCallback(SKDisplayReconfigured, (__bridge void *)self);
    [[NSWorkspace sharedWorkspace].notificationCenter removeObserver:self];
    [[NSDistributedNotificationCenter defaultCenter] removeObserver:self];
    if (_externalKeyboardManager) {
        IOHIDManagerUnscheduleFromRunLoop(_externalKeyboardManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
        IOHIDManagerClose(_externalKeyboardManager, kIOHIDOptionsTypeNone);
        CFRelease(_externalKeyboardManager);
        _externalKeyboardManager = nullptr;
    }
    if (_hidManager) {
        IOHIDManagerUnscheduleFromRunLoop(_hidManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
        IOHIDManagerClose(_hidManager, kIOHIDOptionsTypeNone);
        CFRelease(_hidManager);
        _hidManager = nullptr;
    }
    if (_hidDevice) {
        CFRelease(_hidDevice);
        _hidDevice = nullptr;
    }
}

- (NSRect)keyboardFrameForLocked:(BOOL)locked
{
    NSScreen *screen = NSScreen.mainScreen ?: NSScreen.screens.firstObject;
    NSRect visible = screen ? screen.frame : NSMakeRect(0, 0, 1524, 1016);
    const BOOL portrait = visible.size.height > visible.size.width;
    const CGFloat width = MAX(340.0, MIN(visible.size.width - (portrait ? 16.0 : 28.0),
                                         _floating ? (portrait ? 780.0 : 790.0) : (portrait ? 850.0 : 1080.0)));
    const CGFloat height = _floating ? 296.0 : (portrait ? 330.0 : 318.0);
    if (_floating) {
        if (NSEqualPoints(_floatingOrigin, NSZeroPoint))
            _floatingOrigin = NSMakePoint(NSMidX(visible) - width * 0.5,
                                          NSMidY(visible) - height * 0.5);
        _floatingOrigin.x = MIN(MAX(_floatingOrigin.x, visible.origin.x + 8.0),
                                NSMaxX(visible) - width - 8.0);
        _floatingOrigin.y = MIN(MAX(_floatingOrigin.y, visible.origin.y + 8.0),
                                NSMaxY(visible) - height - 8.0);
        return NSMakeRect(round(_floatingOrigin.x), round(_floatingOrigin.y), width, height);
    }
    // loginwindow puts the password field low on the display.  Keep the keyboard
    // above it, matching the proven OPPO Pad Mini lock-screen placement.
    const CGFloat bottom = locked ? 190.0 : 20.0;
    return NSMakeRect(round(NSMidX(visible) - width * 0.5),
                      visible.origin.y + bottom, width, height);
}

- (void)showKeyboardLocked:(BOOL)locked
{
    if (!_shown || _shownLocked != locked) {
        self.keyboard.lockScreen = locked;
        [self.keyboard setLayoutDirty];
    }
    const NSRect frame = [self keyboardFrameForLocked:locked];
    if (!NSEqualRects(self.panel.frame, frame))
        [self.panel setFrame:frame display:YES];
    if (locked) (void)_lockSpace.raise(self.panel);
    else _lockSpace.lower();
    if (!self.panel.isVisible) [self.panel orderFrontRegardless];
    _shown = YES;
    _shownLocked = locked;
}

- (void)hideKeyboard
{
    if (!_shown && !self.panel.isVisible) return;
    [self.keyboard clearState];
    _lockSpace.lower();
    [self.panel orderOut:nil];
    _shown = NO;
    _shownLocked = NO;
}

- (void)updateLockTimerForLocked:(BOOL)locked awake:(BOOL)awake
{
    const BOOL needed = locked && awake;
    if (needed && !self.lockTimer) {
        __weak SKAppDelegate *weakSelf = self;
        self.lockTimer = [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer *timer) {
            (void)timer;
            [weakSelf refreshState];
        }];
        self.lockTimer.tolerance = 0.2;
    } else if (!needed && self.lockTimer) {
        [self.lockTimer invalidate];
        self.lockTimer = nil;
    }
}

- (void)refreshState
{
    const BOOL awake = !CGDisplayIsAsleep(CGMainDisplayID());
    const BOOL locked = [self screenIsLocked];
    if (locked && !_wasLocked) _manualSuppressed = NO;
    if (awake && !_wasAwake && locked) _manualSuppressed = NO;
    _wasLocked = locked;
    _wasAwake = awake;

    const BOOL shouldShow = awake && !_externalKeyboard &&
                            (locked ? !_manualSuppressed : _manualVisible);
    if (shouldShow) [self showKeyboardLocked:locked];
    else [self hideKeyboard];
    [self updateLockTimerForLocked:locked awake:awake];
}

- (void)workspaceScreenChanged:(NSNotification *)notification
{
    (void)notification;
    dispatch_async(dispatch_get_main_queue(), ^{ [self refreshState]; });
}

- (void)lockStateChanged:(NSNotification *)notification
{
    dispatch_async(dispatch_get_main_queue(), ^{
        NSString *name = notification.name;
        if ([name isEqualToString:@"com.apple.screenIsLocked"] ||
            [name isEqualToString:@"com.apple.screenIsUnlocked"])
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

static IOReturn SKSetFeatureReport(IOHIDDeviceRef device, uint8_t operation,
                                   uint8_t mods, uint8_t usage)
{
    if (!device) return kIOReturnNotReady;
    uint8_t packet[10] = {0};
    packet[0] = kFeatureReportID;
    packet[1] = (uint8_t)((kFeatureVersion << 4) | (operation & 0x0f));
    packet[2] = mods;
    packet[3] = usage;
    packet[9] = 0x5a;
    for (unsigned i = 1; i < 9; ++i) packet[9] ^= packet[i];
    IOReturn rc = IOHIDDeviceSetReport(device, kIOHIDReportTypeFeature,
                                       kFeatureReportID, packet, sizeof(packet));
    if (rc != kIOReturnSuccess) {
        // Some IOUserClient ABI paths expect report data without the leading
        // Report ID even though reportID is supplied separately.
        rc = IOHIDDeviceSetReport(device, kIOHIDReportTypeFeature,
                                  kFeatureReportID, packet + 1, sizeof(packet) - 1);
    }
    return rc;
}

- (void)tapUsageAsync:(uint8_t)usage modifiers:(uint8_t)mods
{
    if (!usage) return;
    IOHIDDeviceRef device = _hidDevice;
    if (!device) return;
    CFRetain(device);
    dispatch_async(_hidQueue, ^{
        (void)SKSetFeatureReport(device, kOpSetKeyState, mods, usage);
        usleep(16000);
        (void)SKSetFeatureReport(device, kOpClearAll, 0, 0);
        CFRelease(device);
    });
}

- (void)clearFieldAsync
{
    IOHIDDeviceRef device = _hidDevice;
    if (!device) return;
    CFRetain(device);
    dispatch_async(_hidQueue, ^{
        // Cmd+A then Backspace: standard editable-field selection, no AX/TCC.
        (void)SKSetFeatureReport(device, kOpSetKeyState, kStickyCommand, 0x04);
        usleep(26000);
        (void)SKSetFeatureReport(device, kOpClearAll, 0, 0);
        usleep(26000);
        (void)SKSetFeatureReport(device, kOpSetKeyState, 0, 0x2a);
        usleep(18000);
        (void)SKSetFeatureReport(device, kOpClearAll, 0, 0);
        CFRelease(device);
    });
}

- (void)sendClearSynchronously
{
    IOHIDDeviceRef device = _hidDevice;
    if (!device || !_hidQueue) return;
    CFRetain(device);
    dispatch_sync(_hidQueue, ^{
        (void)SKSetFeatureReport(device, kOpClearAll, 0, 0);
        CFRelease(device);
    });
}

- (void)keyboardView:(SKKeyboardView *)view typeUsage:(uint8_t)usage modifiers:(uint8_t)mods
{
    (void)view;
    [self tapUsageAsync:usage modifiers:mods];
}

- (void)keyboardViewDidRequestClear:(SKKeyboardView *)view
{
    (void)view;
    [self clearFieldAsync];
}

- (void)keyboardViewDidRequestFloating:(SKKeyboardView *)view
{
    (void)view;
    _floating = !_floating;
    if (_floating) {
        const NSRect f = self.panel.frame;
        _floatingOrigin = f.origin;
        [self.keyboard setFloating:YES];
    } else {
        _floatingOrigin = NSZeroPoint;
        [self.keyboard setFloating:NO];
    }
    [self refreshState];
}

- (void)keyboardViewDidRequestSplit:(SKKeyboardView *)view
{
    (void)view;
    self.keyboard.split = !self.keyboard.split;
    [self.keyboard setLayoutDirty];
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
