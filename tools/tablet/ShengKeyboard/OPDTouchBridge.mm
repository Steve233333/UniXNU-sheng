// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sheng HID bridge for the unmodified OPPO Pad Mini keyboard core.

#import "OPDTouchBridge.h"

#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/hid/IOHIDManager.h>

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <unistd.h>

static constexpr uint16_t kVendorID = 0x2717;
static constexpr uint16_t kKeyboardProductID = 0x6f01;
static constexpr uint16_t kControlProductID = 0x6f02;
static constexpr uint8_t kFeatureReportID = 7;
static constexpr uint8_t kFeatureVersion = 1;
static constexpr uint8_t kOpSetKeyState = 1;
static constexpr uint8_t kOpClearAll = 2;
static constexpr uint8_t kPacketLength = 10;

static void logBridgeEvent(const char *event, long value) {
    char path[128];
    snprintf(path, sizeof(path), "/tmp/sheng-keyboard-hid-%u.log", geteuid());
    FILE *file = fopen(path, "a");
    if (!file) return;
    fprintf(file, "%s=%ld\n", event, value);
    fclose(file);
}

static uint32_t deviceUInt32(IOHIDDeviceRef device, CFStringRef key) {
    if (!device) return 0;
    CFTypeRef value = IOHIDDeviceGetProperty(device, key);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID()) return 0;
    int32_t number = 0;
    return CFNumberGetValue((CFNumberRef)value, kCFNumberSInt32Type, &number)
        ? static_cast<uint32_t>(number)
        : 0;
}

static BOOL isShengVirtualDevice(IOHIDDeviceRef device) {
    if (!device) return NO;
    if (deviceUInt32(device, CFSTR(kIOHIDVendorIDKey)) != kVendorID) return NO;
    const uint32_t pid = deviceUInt32(device, CFSTR(kIOHIDProductIDKey));
    return pid == kKeyboardProductID || pid == kControlProductID;
}

static BOOL isKnownNonExternalDevice(IOHIDDeviceRef device) {
    if (!device || isShengVirtualDevice(device)) return YES;
    const uint32_t vid = deviceUInt32(device, CFSTR(kIOHIDVendorIDKey));
    const uint32_t pid = deviceUInt32(device, CFSTR(kIOHIDProductIDKey));
    if (vid == 0 && pid == 0) return YES;
    CFTypeRef productRef = IOHIDDeviceGetProperty(device, CFSTR(kIOHIDProductKey));
    if (productRef && CFGetTypeID(productRef) == CFStringGetTypeID()) {
        return CFStringCompare((CFStringRef)productRef,
                               CFSTR("Offline HID input probe"), 0) == kCFCompareEqualTo;
    }
    return NO;
}

static BOOL validUsage(uint8_t usage) {
    return usage == 0 || (usage >= 0x04 && usage <= 0xdf);
}

@interface OPDTouchBridge ()
- (void)attachControlDevice:(IOHIDDeviceRef)device;
- (void)detachControlDevice:(IOHIDDeviceRef)device;
- (void)attachDirectDevice:(IOHIDDeviceRef)device;
- (void)detachDirectDevice:(IOHIDDeviceRef)device;
- (void)addExternalKeyboard:(IOHIDDeviceRef)device;
- (void)removeExternalKeyboard:(IOHIDDeviceRef)device;
@end

static void controlDeviceMatched(void *context,
                                 IOReturn result,
                                 void *sender,
                                 IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    OPDTouchBridge *bridge = (__bridge OPDTouchBridge *)context;
    [bridge attachControlDevice:device];
}

static void controlDeviceRemoved(void *context,
                                 IOReturn result,
                                 void *sender,
                                 IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    OPDTouchBridge *bridge = (__bridge OPDTouchBridge *)context;
    [bridge detachControlDevice:device];
}

static void directDeviceMatched(void *context,
                                IOReturn result,
                                void *sender,
                                IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    OPDTouchBridge *bridge = (__bridge OPDTouchBridge *)context;
    [bridge attachDirectDevice:device];
}

static void directDeviceRemoved(void *context,
                                IOReturn result,
                                void *sender,
                                IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    OPDTouchBridge *bridge = (__bridge OPDTouchBridge *)context;
    [bridge detachDirectDevice:device];
}

static void keyboardDeviceMatched(void *context,
                                  IOReturn result,
                                  void *sender,
                                  IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    if (isKnownNonExternalDevice(device)) return;
    OPDTouchBridge *bridge = (__bridge OPDTouchBridge *)context;
    [bridge addExternalKeyboard:device];
}

static void keyboardDeviceRemoved(void *context,
                                  IOReturn result,
                                  void *sender,
                                  IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    OPDTouchBridge *bridge = (__bridge OPDTouchBridge *)context;
    [bridge removeExternalKeyboard:device];
}

@implementation OPDTouchBridge {
    IOHIDManagerRef _controlManager;
    IOHIDManagerRef _directManager;
    IOHIDManagerRef _keyboardManager;
    IOHIDDeviceRef _controlDevice;
    IOHIDDeviceRef _directDevice;
    dispatch_queue_t _reportQueue;
    NSLock *_diagLock;
    NSInteger _diagOpenControl;
    NSInteger _diagOpenDirect;
    NSInteger _diagSent;
    NSInteger _diagLastRC;
    NSInteger _diagUsedDirect;
    NSMutableSet<NSValue *> *_externalKeyboards;
    BOOL _hasExternalKeyboard;
}

@synthesize onTouchScreenEdge = _onTouchScreenEdge;

- (instancetype)init {
    self = [super init];
    if (!self) return nil;
    _reportQueue = dispatch_queue_create(
        "org.unixnu.sheng-keyboard.hid-report", DISPATCH_QUEUE_SERIAL);
    _diagLock = [[NSLock alloc] init];
    _diagOpenControl = NSNotFound;
    _diagOpenDirect = NSNotFound;
    _externalKeyboards = [NSMutableSet set];
    return self;
}

- (void)dealloc {
    [self stop];
}

// OPPO uses mode 1 (direct touch), 2 (mouse), and 4 (trackpad).  Sheng's
// screen keyboard always consumes the native digitizer directly.
- (uint32_t)mode {
    return 1u;
}

- (BOOL)hasExternalHardwareKeyboard {
    return _hasExternalKeyboard;
}

- (void)setTouchMode:(uint32_t)newMode {
    (void)newMode;
}

- (void)attachControlDevice:(IOHIDDeviceRef)device {
    if (!device) return;
    if (_controlDevice == device) return;
    if (_controlDevice) CFRelease(_controlDevice);
    CFRetain(device);
    _controlDevice = device;
    IOReturn rc = IOHIDDeviceOpen(_controlDevice, kIOHIDOptionsTypeNone);
    logBridgeEvent("hid-attached-open-rc", rc);
    [_diagLock lock];
    _diagOpenControl = rc;
    [_diagLock unlock];
}

- (void)detachControlDevice:(IOHIDDeviceRef)device {
    if (!_controlDevice || (_controlDevice != device && device)) return;
    CFRelease(_controlDevice);
    _controlDevice = NULL;
    [_diagLock lock];
    _diagOpenControl = NSNotFound;
    [_diagLock unlock];
}

- (void)attachDirectDevice:(IOHIDDeviceRef)device {
    if (!device) return;
    if (_directDevice == device) return;
    if (_directDevice) CFRelease(_directDevice);
    CFRetain(device);
    _directDevice = device;
    IOReturn rc = IOHIDDeviceOpen(_directDevice, kIOHIDOptionsTypeNone);
    logBridgeEvent("hid-direct-open-rc", rc);
    [_diagLock lock];
    _diagOpenDirect = rc;
    [_diagLock unlock];
}

- (void)detachDirectDevice:(IOHIDDeviceRef)device {
    if (!_directDevice || (_directDevice != device && device)) return;
    CFRelease(_directDevice);
    _directDevice = NULL;
    [_diagLock lock];
    _diagOpenDirect = NSNotFound;
    [_diagLock unlock];
}

- (void)reconnectControlDevice {
    if (!_controlManager || _controlDevice) return;
    CFSetRef devices = IOHIDManagerCopyDevices(_controlManager);
    if (!devices) return;
    const CFIndex count = CFSetGetCount(devices);
    if (count > 0) {
        std::vector<const void *> values(static_cast<size_t>(count), NULL);
        CFSetGetValues(devices, values.data());
        if (!values.empty() && values[0]) {
            [self attachControlDevice:(IOHIDDeviceRef)const_cast<void *>(values[0])];
        }
    }
    CFRelease(devices);
}

- (void)start {
    if (!_controlManager) {
        _controlManager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
        if (_controlManager) {
            NSDictionary *matching = @{
                @(kIOHIDVendorIDKey): @(kVendorID),
                @(kIOHIDProductIDKey): @(kControlProductID),
            };
            IOHIDManagerSetDeviceMatching(_controlManager,
                                          (__bridge CFDictionaryRef)matching);
            IOHIDManagerRegisterDeviceMatchingCallback(
                _controlManager, controlDeviceMatched, (__bridge void *)self);
            IOHIDManagerRegisterDeviceRemovalCallback(
                _controlManager, controlDeviceRemoved, (__bridge void *)self);
            IOHIDManagerScheduleWithRunLoop(
                _controlManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
            (void)IOHIDManagerOpen(_controlManager, kIOHIDOptionsTypeNone);
        }
    }

    if (!_directManager) {
        _directManager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
        if (_directManager) {
            NSDictionary *matching = @{
                @(kIOHIDProductKey): @"Offline HID input probe",
            };
            IOHIDManagerSetDeviceMatching(_directManager,
                                          (__bridge CFDictionaryRef)matching);
            IOHIDManagerRegisterDeviceMatchingCallback(
                _directManager, directDeviceMatched, (__bridge void *)self);
            IOHIDManagerRegisterDeviceRemovalCallback(
                _directManager, directDeviceRemoved, (__bridge void *)self);
            IOHIDManagerScheduleWithRunLoop(
                _directManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
            (void)IOHIDManagerOpen(_directManager, kIOHIDOptionsTypeNone);
        }
    }

    if (!_keyboardManager) {
        _keyboardManager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
        if (_keyboardManager) {
            NSDictionary *matching = @{
                @(kIOHIDDeviceUsagePageKey): @(0x01),
                @(kIOHIDDeviceUsageKey): @(0x06),
            };
            IOHIDManagerSetDeviceMatching(_keyboardManager,
                                          (__bridge CFDictionaryRef)matching);
            IOHIDManagerRegisterDeviceMatchingCallback(
                _keyboardManager, keyboardDeviceMatched, (__bridge void *)self);
            IOHIDManagerRegisterDeviceRemovalCallback(
                _keyboardManager, keyboardDeviceRemoved, (__bridge void *)self);
            IOHIDManagerScheduleWithRunLoop(
                _keyboardManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
            (void)IOHIDManagerOpen(_keyboardManager, kIOHIDOptionsTypeNone);
        }
    }
}

- (void)addExternalKeyboard:(IOHIDDeviceRef)device {
    if (!device) return;
    [_externalKeyboards addObject:[NSValue valueWithPointer:device]];
    _hasExternalKeyboard = _externalKeyboards.count > 0;
}

- (void)removeExternalKeyboard:(IOHIDDeviceRef)device {
    if (!device) return;
    NSValue *value = [NSValue valueWithPointer:device];
    [_externalKeyboards removeObject:value];
    _hasExternalKeyboard = _externalKeyboards.count > 0;
}

- (void)stop {
    if (_controlManager) {
        IOHIDManagerUnscheduleFromRunLoop(
            _controlManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
        IOHIDManagerClose(_controlManager, kIOHIDOptionsTypeNone);
        CFRelease(_controlManager);
        _controlManager = NULL;
    }
    if (_directManager) {
        IOHIDManagerUnscheduleFromRunLoop(
            _directManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
        IOHIDManagerClose(_directManager, kIOHIDOptionsTypeNone);
        CFRelease(_directManager);
        _directManager = NULL;
    }
    if (_keyboardManager) {
        IOHIDManagerUnscheduleFromRunLoop(
            _keyboardManager, CFRunLoopGetMain(), kCFRunLoopCommonModes);
        IOHIDManagerClose(_keyboardManager, kIOHIDOptionsTypeNone);
        CFRelease(_keyboardManager);
        _keyboardManager = NULL;
    }
    if (_controlDevice) {
        CFRelease(_controlDevice);
        _controlDevice = NULL;
    }
    if (_directDevice) {
        CFRelease(_directDevice);
        _directDevice = NULL;
    }
    [_externalKeyboards removeAllObjects];
    _hasExternalKeyboard = NO;
}

- (BOOL)sendPacket:(const uint8_t[kPacketLength])packet {
    if (!_controlDevice && !_directDevice) [self reconnectControlDevice];
    IOHIDDeviceRef primary = _directDevice ?: _controlDevice;
    if (!primary) return NO;
    IOHIDDeviceRef fallback =
        (_directDevice && _controlDevice && _directDevice != _controlDevice)
            ? _controlDevice
            : NULL;
    const NSInteger usedDirect = (_directDevice && primary == _directDevice) ? 1 : 0;
    CFRetain(primary);
    if (fallback) CFRetain(fallback);
    NSData *payload = [NSData dataWithBytes:packet length:kPacketLength];
    __weak OPDTouchBridge *weakSelf = self;
    dispatch_async(_reportQueue, ^{
        OPDTouchBridge *strongSelf = weakSelf;
        const uint8_t *bytes = static_cast<const uint8_t *>(payload.bytes);
        IOReturn rc = IOHIDDeviceSetReport(
            primary, kIOHIDReportTypeFeature, kFeatureReportID,
            bytes, kPacketLength);
        if (rc != kIOReturnSuccess) {
            rc = IOHIDDeviceSetReport(
                primary, kIOHIDReportTypeFeature, kFeatureReportID,
                bytes + 1, kPacketLength - 1);
        }
        NSInteger effectiveUsedDirect = usedDirect;
        if (rc != kIOReturnSuccess && fallback) {
            effectiveUsedDirect = 0;
            rc = IOHIDDeviceSetReport(
                fallback, kIOHIDReportTypeFeature, kFeatureReportID,
                bytes, kPacketLength);
            if (rc != kIOReturnSuccess) {
                rc = IOHIDDeviceSetReport(
                    fallback, kIOHIDReportTypeFeature, kFeatureReportID,
                    bytes + 1, kPacketLength - 1);
            }
        }
        if (rc != kIOReturnSuccess) logBridgeEvent("hid-set-report-rc", rc);
        if (strongSelf) {
            [strongSelf->_diagLock lock];
            strongSelf->_diagSent += 1;
            strongSelf->_diagLastRC = rc;
            strongSelf->_diagUsedDirect = effectiveUsedDirect;
            [strongSelf->_diagLock unlock];
        }
        if (fallback) CFRelease(fallback);
        CFRelease(primary);
    });
    return YES;
}

- (uint8_t)finishPacket:(uint8_t[kPacketLength])packet {
    uint8_t checksum = 0x5a;
    for (unsigned i = 1; i < kPacketLength - 1; ++i) checksum ^= packet[i];
    packet[kPacketLength - 1] = checksum;
    return checksum;
}

- (BOOL)sendKeyStateMods:(uint8_t)mods
                    keys:(nullable const uint8_t *)keys
                   count:(uint32_t)count {
    uint8_t packet[kPacketLength] = {0};
    packet[0] = kFeatureReportID;
    packet[1] = static_cast<uint8_t>((kFeatureVersion << 4) | kOpSetKeyState);
    packet[2] = mods;
    if (keys && count > 0) {
        uint32_t out = 0;
        for (uint32_t i = 0; i < count && out < 6; ++i) {
            const uint8_t usage = keys[i];
            if (!validUsage(usage)) return NO;
            if (usage != 0 &&
                std::find(packet + 3, packet + 3 + out, usage) != packet + 3 + out) {
                return NO;
            }
            packet[3 + out++] = usage;
        }
    }
    [self finishPacket:packet];
    return [self sendPacket:packet];
}

- (BOOL)clearAllKeys {
    uint8_t packet[kPacketLength] = {0};
    packet[0] = kFeatureReportID;
    packet[1] = static_cast<uint8_t>((kFeatureVersion << 4) | kOpClearAll);
    [self finishPacket:packet];
    return [self sendPacket:packet];
}

- (BOOL)sendConsumerTap:(uint16_t)usage {
    // The Sheng control report is a strict boot-keyboard 6KRO surface.  The
    // lock-screen keyboard does not need consumer usages; rejecting them here
    // keeps malformed packets out of the validated kernel parser.
    (void)usage;
    return YES;
}

- (BOOL)syncLogicalPanelFrame:(NSRect)panelFrame
                inScreenFrame:(NSRect)screenFrame
                  rotationDeg:(int32_t)rotationDeg {
    // Native direct touches already arrive in the NSView; there is no OPPO
    // sensor-rect to forward.
    (void)panelFrame;
    (void)screenFrame;
    (void)rotationDeg;
    return YES;
}

- (BOOL)syncSecondaryLogicalPanelFrame:(NSRect)panelFrame
                         inScreenFrame:(NSRect)screenFrame
                           rotationDeg:(int32_t)rotationDeg {
    (void)panelFrame;
    (void)screenFrame;
    (void)rotationDeg;
    return YES;
}

- (BOOL)clearDirectTouchRect {
    return YES;
}

- (NSString *)diagnosticSummary {
    long openControl = NSNotFound;
    long openDirect = NSNotFound;
    long sent = 0;
    long lastRC = 0;
    long usedDirect = 0;
    [_diagLock lock];
    openControl = _diagOpenControl;
    openDirect = _diagOpenDirect;
    sent = _diagSent;
    lastRC = _diagLastRC;
    usedDirect = _diagUsedDirect;
    [_diagLock unlock];
    NSString *controlState = _controlDevice
        ? [NSString stringWithFormat:@"Y(%ld)", openControl]
        : @"N";
    NSString *directState = _directDevice
        ? [NSString stringWithFormat:@"Y(%ld)", openDirect]
        : @"N";
    NSString *route = usedDirect == 1 ? @"direct" : @"control";
    return [NSString stringWithFormat:
        @"HID ctrl=%@ direct=%@ tx=%ld rc=%ld route=%@",
        controlState, directState, sent, lastRC, route];
}

@end
