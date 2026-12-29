// SPDX-License-Identifier: BSD-2-Clause-Patent
// The sheng keyboard cover HID devices, compiled against the selected IOHIDFamily source interface. KeyboardProbe.cpp creates the cover
// service when the cover attaches, terminates it when the cover detaches and hands it the controller's input reports; only the touchpad
// report is rewritten beforehand (Y from the other edge, palms lifted: wn8030_touchpad_report).
//
// On iPadOS, one device with Keyboard, Touch Pad and Finger collections is what SmartCoverServiceFilter matches (all three usage pairs
// on one service, a transport without "test"): it turns the touchpad's finger collections into pointer, scroll, scale, rotate and tap
// events and reads the surface size from SurfaceDimensions (9.35 x 5.55 cm in unit 0x11). Keyboard Power (keyboard page 0x66) as a
// feature and an input element drives KeyboardEnabled so the on-screen keyboard appears while the cover is folded or closed.
//
// On macOS, Keyboard Power is omitted (macOS treats usage 0x66 as the system power key), and the cover splits into two IOHIDDevice
// instances: ShengKeyboardCover stays a generic I2C HID keyboard + consumer device (VID 0x15d9, PID 0x00a3, HIDDefaultBehavior = true) so
// Apple's built-in TopCase keyboard mapper never alters Xiaomi's key layout, while ShengKeyboardCover owns a child ShengTrackpadCover
// (Transport = "FIFO", VID = 0, PID = 0, Built-In = true, no HIDDefaultBehavior) that matches AppleTopCaseDriverV2's Mac MTP MT
// personality, serves the 6 static Apple Multitouch device-property Feature Reports (Family ID 110, 93.50 x 55.50 mm surface), and
// emits MTCompactV7 (report 0x31) contact frames assembled by wn8030_mt_report.
//
// macOS CoreBrightness finds a built-in keyboard backlight as an Apple-vendor HID application (UsagePage 0xFF00, Usage 0x0F) with
// feature report 1 (32-bit level and level fade time) and report 3 (8-bit enable and enable fade time). ShengKeyboardBacklightCover is
// a separate child so the real keyboard stays non-built-in and Xiaomi's key layout is untouched. Its reports drive the WN8030 backlight
// through KeyboardProbe.cpp's existing atomic 0..100 path; the driver's display/lid/idle suppression remains the final authority.
#include <IOKit/hid/IOHIDDevice.h>
#include <kern/clock.h>
#include "Wn8030.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOCommandGate.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>

// 1: macOS dual-device keyboard + built-in Apple Multitouch trackpad; 0: iPadOS single SmartCover HID device.
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
#define NATIVE_COVER_POINTER 1
#else
#define NATIVE_COVER_POINTER 0
#endif

namespace {
#define FINGER \
    0x05, 0x0d, 0x09, 0x22, 0xa1, 0x00, \
    0x09, 0x42, 0x09, 0x32, 0x09, 0x47, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02, \
    0x95, 0x05, 0x81, 0x03, \
    0x09, 0x51, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, \
    0x05, 0x01, 0x65, 0x11, 0x55, 0x0e, 0x75, 0x10, \
    0x09, 0x30, 0x26, 0xe7, 0x0b, 0x46, 0xa7, 0x03, 0x81, 0x02, \
    0x09, 0x31, 0x26, 0xef, 0x07, 0x46, 0x2b, 0x02, 0x81, 0x02, \
    0x65, 0x00, 0x55, 0x00, 0x45, 0x00, \
    0xc0,
#if NATIVE_COVER_POINTER && defined(__APPLE__)
#define COVER_CONST __attribute__((section("__DATA_CONST,__const")))
#else
#define COVER_CONST
#endif
const uint8_t kDescriptor[] COVER_CONST = {
    // Keyboard: 8 modifiers, a reserved byte, 6 keys (usages 0 to 0xa4); Caps Lock LED output.
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x05,
    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x03,
    0x05, 0x08, 0x19, 0x02, 0x29, 0x02, 0x95, 0x01, 0x75, 0x01, 0x91, 0x02,
    0x75, 0x07, 0x91, 0x03,
    0x05, 0x07, 0x19, 0x00, 0x2a, 0xa4, 0x00, 0x15, 0x00, 0x26, 0xa4, 0x00, 0x95, 0x06, 0x75, 0x08, 0x81, 0x00,
#if !NATIVE_COVER_POINTER
    // Keyboard Power: input and feature.
    0x85, 0x07, 0x09, 0x66, 0x15, 0x00, 0x25, 0x01, 0x95, 0x01, 0x75, 0x01, 0x81, 0x02, 0x75, 0x07, 0x81, 0x03,
    0x09, 0x66, 0x75, 0x01, 0xb1, 0x02, 0x75, 0x07, 0xb1, 0x03,
#endif
    0xc0,
    // Consumer keys: one 16-bit usage, 0 to 0x2ff.
    0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x85, 0x06,
    0x19, 0x00, 0x2a, 0xff, 0x02, 0x15, 0x00, 0x26, 0xff, 0x02, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00,
    0xc0,
#if !NATIVE_COVER_POINTER
    // Touchpad: two buttons, three fingers (tip, in range, confidence, contact id, X 0..3047, Y 0..2031), contact count; the contact
    // count maximum as a feature.
    0x05, 0x0d, 0x09, 0x05, 0xa1, 0x01, 0x85, 0x19,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x95, 0x06, 0x81, 0x03,
    FINGER FINGER FINGER
    0x05, 0x0d, 0x09, 0x54, 0x15, 0x00, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x55, 0xb1, 0x02,
    0xc0,
#endif
};
#undef FINGER

#if NATIVE_COVER_POINTER
// Apple FIFO Multitouch trackpad descriptor: Mouse (0x01:0x02, matching Mac MTP MT's DeviceUsagePairs), Touch Pad (0x0d:0x05), and
// Apple Vendor Multitouch (0xff00:0x0c) carrying MTCompactV7 input report 0x31 (up to 144 bytes) and the 6 static device-property
// Feature Reports read by AppleMultitouchDevice::_cacheDeviceProperties.
const uint8_t kTrackpadDescriptor[] COVER_CONST = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01,
    0x85, 0x02, 0x09, 0x01, 0xa1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x01, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
    0x95, 0x07, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06,
    0xc0, 0xc0,

    0x05, 0x0d, 0x09, 0x05, 0xa1, 0x01,
    0x85, 0x3f, 0x09, 0x54, 0x15, 0x00, 0x25, 0x0f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0xc0,

    0x06, 0x00, 0xff, 0x09, 0x0c, 0xa1, 0x01,
    0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08,
    0x85, 0x31, 0x09, 0x01, 0x95, 0x8f, 0x81, 0x02,
    0x85, 0xd1, 0x09, 0x01, 0x95, 0x01, 0xb1, 0x02,
    0x85, 0xd3, 0x09, 0x01, 0x95, 0x0e, 0xb1, 0x02,
    0x85, 0xd9, 0x09, 0x01, 0x95, 0x10, 0xb1, 0x02,
    0x85, 0xd0, 0x09, 0x01, 0x95, 0x0f, 0xb1, 0x02,
    0x85, 0xa1, 0x09, 0x01, 0x95, 0x06, 0xb1, 0x02,
    0x85, 0x7f, 0x09, 0x01, 0x95, 0x02, 0xb1, 0x02,
    0xc0,
};

// Static Feature Reports (report ID byte + payload bytes).
const uint8_t kFeatureD1[] COVER_CONST = {0xd1, 0x6e};
const uint8_t kFeatureD3[] COVER_CONST = {
    0xd3, 0x01, 18, 26, 0x07, 0x95, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00
};
// Width = 9350 (93.50 mm), Height = 5550 (55.50 mm), minX = -4674, minY = 0, maxX = +4674, maxY = +5550.
const uint8_t kFeatureD9[] COVER_CONST = {
    0xd9,
    0x86, 0x24, 0x00, 0x00,
    0xae, 0x15, 0x00, 0x00,
    0xbe, 0xed,
    0x00, 0x00,
    0x42, 0x12,
    0xae, 0x15
};
const uint8_t kFeatureD0[] COVER_CONST = {
    0xd0, 0x02, 0x01, 0x00, 0x10, 0x01, 0x00, 0x1a, 0x00, 0x02, 0x10, 0x02, 0x01, 0x0c, 0x02, 0x00
};
const uint8_t kFeatureA1[] COVER_CONST = {0xa1, 0x00, 0x00, 0x04, 0x00, 0x00, 0x02};
const uint8_t kFeature7F[] COVER_CONST = {0x7f, 0x00, 0x00};
constexpr uint32_t kLongestTrackpadReport = WN8030_MT_MAX_REPORT;

// macOS native keyboard backlight report descriptor. Report 1 is 9 bytes on the wire (ID, level, level fade time); report 3 is
// 6 bytes (ID, enable, enable fade time). CoreBrightness matches usages 1..4 in report order and reads logical min/max as the level
// range. Logical max 512 matches Apple's built-in range, so the system's 16 brightness steps land on 32..512.
const uint8_t kBacklightDescriptor[] COVER_CONST = {
    0x06, 0x00, 0xff,              // Usage Page (Vendor-Defined 0xFF00)
    0x09, 0x0f,                    // Usage (Keyboard Backlight 0x0F)
    0xa1, 0x01,                    // Collection (Application)
    0x85, 0x01,                    //   Report ID 1
    0x09, 0x01,                    //   Usage 1: backlight level
    0x15, 0x00,                    //   Logical Minimum 0
    0x26, 0x00, 0x02,              //   Logical Maximum 512
    0x75, 0x20,                    //   Report Size 32
    0x95, 0x01,                    //   Report Count 1
    0xb1, 0x02,                    //   Feature (Data, Variable, Absolute)
    0x09, 0x02,                    //   Usage 2: level fade time
    0x15, 0x00,                    //   Logical Minimum 0
    0x27, 0xff, 0xff, 0xff, 0x00,  //   Logical Maximum 0x00FFFFFF
    0x75, 0x20,                    //   Report Size 32
    0x95, 0x01,                    //   Report Count 1
    0xb1, 0x02,                    //   Feature
    0x85, 0x03,                    //   Report ID 3
    0x09, 0x03,                    //   Usage 3: backlight enable
    0x15, 0x00,                    //   Logical Minimum 0
    0x25, 0x01,                    //   Logical Maximum 1
    0x75, 0x08,                    //   Report Size 8
    0x95, 0x01,                    //   Report Count 1
    0xb1, 0x02,                    //   Feature
    0x09, 0x04,                    //   Usage 4: enable fade time
    0x15, 0x00,                    //   Logical Minimum 0
    0x27, 0xff, 0xff, 0xff, 0x00,  //   Logical Maximum 0x00FFFFFF
    0x75, 0x20,                    //   Report Size 32
    0x95, 0x01,                    //   Report Count 1
    0xb1, 0x02,                    //   Feature
    0xc0,                          // End Collection
};
constexpr uint32_t kBacklightRawMax = 512u;
#endif

[[maybe_unused]] constexpr uint8_t kKeyboardId = 0x05, kPowerId = 0x07, kTouchpadId = 0x19, kMaxContacts = 3;
constexpr uint32_t kLongestReport = 21;

void (*volatile gOutputSink)(void *, uint8_t);
void *volatile gOutputContext;
#if NATIVE_COVER_POINTER
uint32_t (*volatile gBacklightGet)(void *);
void (*volatile gBacklightApply)(void *, uint32_t);
void *volatile gBacklightContext;

uint32_t get_le32(const uint8_t *bytes) {
    return uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) | (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
}
void put_le32(uint8_t *bytes, uint32_t value) {
    bytes[0] = static_cast<uint8_t>(value);
    bytes[1] = static_cast<uint8_t>(value >> 8);
    bytes[2] = static_cast<uint8_t>(value >> 16);
    bytes[3] = static_cast<uint8_t>(value >> 24);
}
uint32_t backlight_raw_from_level(uint32_t level) {
    if (!level) return 0;
    if (level >= WN8030_BACKLIGHT_MAX) return kBacklightRawMax;
    if (level == 1) return 32;
    return 32u + ((level - 1u) * (kBacklightRawMax - 32u) + 49u) / (WN8030_BACKLIGHT_MAX - 1u);
}
uint32_t backlight_level_from_raw(uint32_t raw) {
    if (!raw) return 0;
    if (raw <= 32) return 1;
    if (raw >= kBacklightRawMax) return WN8030_BACKLIGHT_MAX;
    return 1u + ((raw - 32u) * (WN8030_BACKLIGHT_MAX - 1u) + 240u) / (kBacklightRawMax - 32u);
}
#endif
}  // namespace

// [0] devices started, [1] input reports, [2] failed input reports, [3] output reports, [4] feature reads, [5] last failure
extern "C" {volatile int32_t native_keyboard_hid_stats[6];}
// The controller's counters (KeyboardProbe.cpp: stage, interrupts, frames read, I2C failures and the rest).
extern "C" volatile int32_t native_keyboard_stats[17];

#if NATIVE_COVER_POINTER
class ShengTrackpadCover : public IOHIDDevice {
    OSDeclareDefaultStructors(ShengTrackpadCover)
    IOWorkLoop *inputLoop = nullptr;
    IOCommandGate *gate = nullptr;
    IOBufferMemoryDescriptor *inputReport = nullptr;
    bool gateAdded = false, stopping = false, reporting = false;

    static IOReturn submitAction(OSObject *owner, void *bytes, void *length, void *, void *) {
        ShengTrackpadCover *self = OSDynamicCast(ShengTrackpadCover, owner);
        if (!self) return kIOReturnBadArgument;
        const uintptr_t count = reinterpret_cast<uintptr_t>(length);
        if (self->stopping || self->reporting) return kIOReturnNotReady;
        if (!self->inputReport || !count || count > kLongestTrackpadReport) return kIOReturnBadArgument;
        self->reporting = true;
        self->inputReport->setLength(count);
        const IOReturn result = self->inputReport->writeBytes(0, bytes, count) == count
            ? self->handleReport(self->inputReport, kIOHIDReportTypeInput, 0) : kIOReturnNoSpace;
        self->reporting = false;
        if (result) {native_keyboard_hid_stats[2] = native_keyboard_hid_stats[2] + 1; native_keyboard_hid_stats[5] = result;}
        else native_keyboard_hid_stats[1] = native_keyboard_hid_stats[1] + 1;
        return result;
    }

public:
    using IOHIDDevice::getReport;
    using IOHIDDevice::setReport;
    void deliver(const uint8_t *bytes, uint32_t length) {
        if (!gate || !bytes || !length || length > kLongestTrackpadReport) return;
        uint8_t copy[kLongestTrackpadReport];
        memcpy(copy, bytes, length);
        gate->runAction(&ShengTrackpadCover::submitAction, copy, reinterpret_cast<void *>(uintptr_t(length)));
    }

    IOWorkLoop *getWorkLoop() const override {return inputLoop;}
    OSString *newTransportString() const override {return OSString::withCString("FIFO");}
    OSString *newProductString() const override {return OSString::withCString("Apple Internal Keyboard / Trackpad");}
    OSNumber *newVendorIDNumber() const override {return OSNumber::withNumber(0ULL, 32);}
    OSNumber *newProductIDNumber() const override {return OSNumber::withNumber(0ULL, 32);}
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if (!out) return kIOReturnBadArgument;
        *out = IOBufferMemoryDescriptor::withBytes(kTrackpadDescriptor, sizeof kTrackpadDescriptor, kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    IOReturn getReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits options) override {
        if (!report || type != kIOHIDReportTypeFeature) return kIOReturnUnsupported;
        const uint8_t *bytes = nullptr;
        IOByteCount total = 0;
        switch (static_cast<uint8_t>(options & 0xff)) {
        case 0xd1: bytes = kFeatureD1; total = sizeof kFeatureD1; break;
        case 0xd3: bytes = kFeatureD3; total = sizeof kFeatureD3; break;
        case 0xd9: bytes = kFeatureD9; total = sizeof kFeatureD9; break;
        case 0xd0: bytes = kFeatureD0; total = sizeof kFeatureD0; break;
        case 0xa1: bytes = kFeatureA1; total = sizeof kFeatureA1; break;
        case 0x7f: bytes = kFeature7F; total = sizeof kFeature7F; break;
        default: return kIOReturnUnsupported;
        }
        if (IOBufferMemoryDescriptor *buf = OSDynamicCast(IOBufferMemoryDescriptor, report)) {
            if (buf->getCapacity() < total) return kIOReturnNoSpace;
            buf->setLength(total);
        } else if (report->getLength() < total) {
            return kIOReturnNoSpace;
        }
        native_keyboard_hid_stats[4] = native_keyboard_hid_stats[4] + 1;
        return report->writeBytes(0, bytes, total) == total ? kIOReturnSuccess : kIOReturnNoSpace;
    }
    IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits) override {
        if (!report || (type != kIOHIDReportTypeOutput && type != kIOHIDReportTypeFeature)) return kIOReturnUnsupported;
        return kIOReturnSuccess;
    }
    bool start(IOService *provider) override {
        inputLoop = IOWorkLoop::workLoop();
        if (!inputLoop) return false;
        gate = IOCommandGate::commandGate(this);
        if (!gate || inputLoop->addEventSource(gate) != kIOReturnSuccess) return false;
        gateAdded = true;
        inputReport = IOBufferMemoryDescriptor::withCapacity(kLongestTrackpadReport, kIODirectionNone);
        if (!inputReport) return false;
        if (!setProperty("Built-In", true)) return false;
        if (!IOHIDDevice::start(provider)) return false;
        native_keyboard_hid_stats[0] = native_keyboard_hid_stats[0] + 1;
        return true;
    }
    void stop(IOService *provider) override {
        if (gateAdded) gate->runAction([](OSObject *owner, void *, void *, void *, void *) -> IOReturn {
            static_cast<ShengTrackpadCover *>(owner)->stopping = true;
            return kIOReturnSuccess;
        });
        IOHIDDevice::stop(provider);
    }
    void free() override {
        if (gateAdded) inputLoop->removeEventSource(gate);
        OSSafeReleaseNULL(inputReport);
        OSSafeReleaseNULL(gate);
        OSSafeReleaseNULL(inputLoop);
        IOHIDDevice::free();
    }
};
OSDefineMetaClassAndStructors(ShengTrackpadCover, IOHIDDevice)

// CoreBrightness talks to the physical keyboard's backlight through this small Apple-vendor HID application. The virtual device
// lives under the cover and disappears with it. It implements the two feature reports itself and never enqueues input reports.
class ShengKeyboardBacklightCover : public IOHIDDevice {
    OSDeclareDefaultStructors(ShengKeyboardBacklightCover)
    IOWorkLoop *workLoop = nullptr;
    volatile uint32_t storedRaw = 0;
    volatile uint8_t enabled = 0;

public:
    IOWorkLoop *getWorkLoop() const override {return workLoop;}
    OSString *newTransportString() const override {return OSString::withCString("I2C");}
    OSString *newProductString() const override {return OSString::withCString("Keyboard Backlight");}
    OSNumber *newVendorIDNumber() const override {return OSNumber::withNumber(0x15d9ULL, 32);}
    OSNumber *newProductIDNumber() const override {return OSNumber::withNumber(0x00a4ULL, 32);}
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if (!out) return kIOReturnBadArgument;
        *out = IOBufferMemoryDescriptor::withBytes(kBacklightDescriptor, sizeof kBacklightDescriptor, kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    IOReturn getReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits options) override {
        if (!report || type != kIOHIDReportTypeFeature) return kIOReturnUnsupported;
        const uint8_t id = static_cast<uint8_t>(options & 0xff);
        uint8_t bytes[9] = {id, 0, 0, 0, 0, 0, 0, 0, 0};
        uint32_t total = 0;
        uint32_t (*get)(void *) = __atomic_load_n(&gBacklightGet, __ATOMIC_ACQUIRE);
        void *context = __atomic_load_n(&gBacklightContext, __ATOMIC_ACQUIRE);
        if (id == 1) {
            uint32_t raw = storedRaw;
            if (enabled && get) {
                raw = backlight_raw_from_level(get(context));
                storedRaw = raw;
            }
            put_le32(bytes + 1, raw);
            total = 9;
        } else if (id == 3) {
            bytes[1] = enabled ? 1 : 0;
            total = 6;
        } else {
            return kIOReturnUnsupported;
        }
        if (IOBufferMemoryDescriptor *buffer = OSDynamicCast(IOBufferMemoryDescriptor, report)) {
            if (buffer->getCapacity() < total) return kIOReturnNoSpace;
            buffer->setLength(total);
        } else if (report->getLength() < total) {
            return kIOReturnNoSpace;
        }
        native_keyboard_hid_stats[4] = native_keyboard_hid_stats[4] + 1;
        return report->writeBytes(0, bytes, total) == total ? kIOReturnSuccess : kIOReturnNoSpace;
    }
    IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits options) override {
        if (!report || type != kIOHIDReportTypeFeature) return kIOReturnUnsupported;
        uint8_t bytes[9] = {0};
        const IOByteCount length = report->readBytes(0, bytes, sizeof bytes);
        const uint8_t id = static_cast<uint8_t>(options & 0xff);
        const uint8_t *payload = bytes;
        IOByteCount count = length;
        if (!id) {
            if (length < 2 || (bytes[0] != 1 && bytes[0] != 3)) return kIOReturnUnsupported;
            payload = bytes + 1; count = length - 1;
        } else if (id == 1 && length >= 9 && bytes[0] == 1) {
            payload = bytes + 1; count = length - 1;
        } else if (id == 3 && length >= 6 && bytes[0] == 3) {
            payload = bytes + 1; count = length - 1;
        } else if ((id != 1 && id != 3) || (id == 1 && length < 8) || (id == 3 && length < 5)) {
            return kIOReturnUnsupported;
        }
        void (*apply)(void *, uint32_t) = __atomic_load_n(&gBacklightApply, __ATOMIC_ACQUIRE);
        void *context = __atomic_load_n(&gBacklightContext, __ATOMIC_ACQUIRE);
        if (id == 1 && count >= 8) {
            uint32_t raw = get_le32(payload);
            if (raw > kBacklightRawMax) raw = kBacklightRawMax;
            storedRaw = raw;
            if (enabled && apply) apply(context, backlight_level_from_raw(raw));
            return kIOReturnSuccess;
        }
        if (id == 3 && count >= 1) {
            enabled = payload[0] ? 1 : 0;
            if (apply) apply(context, enabled ? backlight_level_from_raw(storedRaw) : 0u);
            return kIOReturnSuccess;
        }
        return kIOReturnUnsupported;
    }
    bool start(IOService *provider) override {
        workLoop = IOWorkLoop::workLoop();
        if (!workLoop) return false;
        uint32_t (*get)(void *) = __atomic_load_n(&gBacklightGet, __ATOMIC_ACQUIRE);
        void *context = __atomic_load_n(&gBacklightContext, __ATOMIC_ACQUIRE);
        storedRaw = get ? backlight_raw_from_level(get(context)) : 0u;
        enabled = storedRaw ? 1 : 0;
        if (!setProperty("Built-In", true) ||
            !setProperty("PrimaryUsagePage", 0xff00ULL, 32) ||
            !setProperty("PrimaryUsage", 0x0fULL, 32) ||
            !setProperty("KeyboardUniqueID", 0x5348454e474b4231ULL, 64) ||
            !IOHIDDevice::start(provider)) {
            OSSafeReleaseNULL(workLoop);
            return false;
        }
        return true;
    }
    void free() override {
        OSSafeReleaseNULL(workLoop);
        IOHIDDevice::free();
    }
};
OSDefineMetaClassAndStructors(ShengKeyboardBacklightCover, IOHIDDevice)
#endif

class ShengKeyboardCover : public IOHIDDevice {
    OSDeclareDefaultStructors(ShengKeyboardCover)
    IOWorkLoop *inputLoop = nullptr;
    IOCommandGate *gate = nullptr;
    volatile uint8_t enabled = 1;
    IOBufferMemoryDescriptor *inputReport = nullptr;
    bool gateAdded = false, stopping = false, reporting = false;
#if NATIVE_COVER_POINTER
    ShengTrackpadCover *trackpad = nullptr;
    ShengKeyboardBacklightCover *backlight = nullptr;
    struct wn8030_mt mt = {};
    uint32_t timingAt = 0;
    bool timingSent = false;
    unsigned wideLogged = 0;
    const char *nextMark = nullptr;

    void logTouchpad(const uint8_t *bytes, const char *mark) {
        char hex[2 * WN8030_TOUCHPAD_REPORT + 1];
        for (unsigned i = 0; i < WN8030_TOUCHPAD_REPORT; ++i) snprintf(hex + 2 * i, 3, "%02x", bytes[i]);
        IOLog("sheng keyboard: touchpad report (processed) with %u contacts%s: %s\n", bytes[WN8030_TOUCHPAD_REPORT - 1], mark, hex);
    }

    // ShengTouchpadTiming, for `ioreg -r -c ShengKeyboardCover`: 32-bit little-endian words, layout 1, the touchpad reports, the
    // MTCompactV7 frames sent, the contacts the jump rule retired, the gap buckets (Wn8030.h wn8030_gap_bucket), then the controller's
    // 17 counters. Published at device start, at most once a second of report time, and with each keep-awake command (tick).
    void publishTiming(uint32_t now) {
        if (timingSent && now - timingAt < 1000) return;
        timingSent = true; timingAt = now;
        uint32_t words[4 + WN8030_GAP_BUCKETS + 17];
        words[0] = 1; words[1] = mt.reports; words[2] = mt.sent; words[3] = mt.restarts;
        for (unsigned i = 0; i < WN8030_GAP_BUCKETS; ++i) words[4 + i] = mt.gaps[i];
        for (unsigned i = 0; i < 17; ++i) words[4 + WN8030_GAP_BUCKETS + i] = static_cast<uint32_t>(native_keyboard_stats[i]);
        setProperty("ShengTouchpadTiming", words, sizeof words);
    }
#endif

    // Hands one report to the system; the report is copied before the gate runs.
    void deliver(const uint8_t *bytes, uint32_t length) {
        if (!length || length > kLongestReport) return;
        uint8_t copy[kLongestReport];
        memcpy(copy, bytes, length);
        gate->runAction(&ShengKeyboardCover::submitAction, copy, reinterpret_cast<void *>(uintptr_t(length)));
    }

    static IOReturn submitAction(OSObject *owner, void *bytes, void *length, void *, void *) {
        ShengKeyboardCover *self = OSDynamicCast(ShengKeyboardCover, owner);
        if (!self) return kIOReturnBadArgument;
        const uintptr_t count = reinterpret_cast<uintptr_t>(length);
        if (self->stopping || self->reporting) return kIOReturnNotReady;
        if (!self->inputReport || !count || count > kLongestReport) return kIOReturnBadArgument;
        // The gate serializes producers. handleReport and its interface callbacks consume/copy the bytes before returning.
        // A recursive callback must not overwrite a descriptor that is still being consumed.
        self->reporting = true;
        self->inputReport->setLength(count);
        const IOReturn result = self->inputReport->writeBytes(0, bytes, count) == count
            ? self->handleReport(self->inputReport, kIOHIDReportTypeInput, 0) : kIOReturnNoSpace;
        self->reporting = false;
        if (result) {native_keyboard_hid_stats[2] = native_keyboard_hid_stats[2] + 1; native_keyboard_hid_stats[5] = result;}
        else native_keyboard_hid_stats[1] = native_keyboard_hid_stats[1] + 1;
        return result;
    }

public:
    using IOHIDDevice::getReport;
    using IOHIDDevice::setReport;
#if NATIVE_COVER_POINTER
    ShengTrackpadCover *trackpadDevice() const {return trackpad;}
    ShengKeyboardBacklightCover *backlightDevice() const {return backlight;}
#endif
    void submit(const uint8_t *bytes, uint32_t length) {
        if (!gate || !bytes || !length || length > kLongestReport) return;
#if NATIVE_COVER_POINTER
        if (bytes[0] == kTouchpadId) {
            if (stopping || !trackpad || length != WN8030_TOUCHPAD_REPORT) return;
            uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
            const uint32_t now = static_cast<uint32_t>(ns / 1000000);
            const char *mark = nextMark;
            nextMark = nullptr;
            if (!mark && bytes[WN8030_TOUCHPAD_REPORT - 1] > kMaxContacts && wideLogged < 4) {
                ++wideLogged; mark = ""; nextMark = " (the one after)";
            }
            if (mark) logTouchpad(bytes, mark);
            struct wn8030_mt_batch batch;
            const unsigned count = wn8030_mt_report(&mt, bytes, now, &batch);
            publishTiming(now);
            for (unsigned i = 0; i < count; ++i) trackpad->deliver(batch.data[i], batch.length[i]);
            return;
        }
#endif
        deliver(bytes, length);
    }
    // The probe's thread, with each keep-awake command: the record follows the controller's counters while no touchpad report
    // arrives, so that `ioreg` tells an idle cover (frames and commands still counting) from one that stopped answering.
    void tick() {
#if NATIVE_COVER_POINTER
        uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        publishTiming(static_cast<uint32_t>(ns / 1000000));
#endif
    }
    void setEnabled(bool on) {
        enabled = on ? 1 : 0;
#if !NATIVE_COVER_POINTER
        const uint8_t report[2] = {kPowerId, enabled};
        submit(report, sizeof report);
#endif
    }

    IOWorkLoop *getWorkLoop() const override {return inputLoop;}
    OSString *newTransportString() const override {return OSString::withCString("I2C");}
    OSString *newProductString() const override {return OSString::withCString("Xiaomi Keyboard");}
    OSNumber *newVendorIDNumber() const override {return OSNumber::withNumber(0x15d9, 32);}
    OSNumber *newProductIDNumber() const override {return OSNumber::withNumber(0x00a3, 32);}
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if (!out) return kIOReturnBadArgument;
        *out = IOBufferMemoryDescriptor::withBytes(kDescriptor, sizeof kDescriptor, kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    // Feature reads: the keyboard power state and the contact count maximum.
    IOReturn getReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits options) override {
        if (!report || type != kIOHIDReportTypeFeature) return kIOReturnUnsupported;
        const uint8_t id = static_cast<uint8_t>(options & 0xff);
        uint8_t bytes[2] = {id, 0};
#if NATIVE_COVER_POINTER
        return kIOReturnUnsupported;   // this descriptor has no feature report
#else
        if (id == kPowerId) bytes[1] = enabled;
        else if (id == kTouchpadId) bytes[1] = kMaxContacts;
        else return kIOReturnUnsupported;
#endif
        native_keyboard_hid_stats[4] = native_keyboard_hid_stats[4] + 1;
        return report->writeBytes(0, bytes, sizeof bytes) == sizeof bytes ? kIOReturnSuccess : kIOReturnNoSpace;
    }
    // Output: the Caps Lock LED, passed to the probe's thread (the controller is only spoken to from there).
    IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits options) override {
        if (!report || type != kIOHIDReportTypeOutput) return kIOReturnUnsupported;
        uint8_t bytes[2] = {0, 0};
        const IOByteCount length = report->readBytes(0, bytes, sizeof bytes);
        // With report IDs the report starts with its ID; a report without one is the LED byte alone.
        uint8_t leds;
        if (length >= 2 && bytes[0] == kKeyboardId) leds = bytes[1];
        else if (length == 1 && (options & 0xff) == kKeyboardId) leds = bytes[0];
        else return kIOReturnUnsupported;
        native_keyboard_hid_stats[3] = native_keyboard_hid_stats[3] + 1;
        void (*sink)(void *, uint8_t) = __atomic_load_n(&gOutputSink, __ATOMIC_ACQUIRE);
        if (sink) sink(gOutputContext, leds & 1);
        return kIOReturnSuccess;
    }
    bool start(IOService *provider) override {
        inputLoop = IOWorkLoop::workLoop();
        if (!inputLoop) return false;
        gate = IOCommandGate::commandGate(this);
        if (!gate || inputLoop->addEventSource(gate) != kIOReturnSuccess) return false;
        gateAdded = true;
        inputReport = IOBufferMemoryDescriptor::withCapacity(kLongestReport, kIODirectionNone);
        if (!inputReport) return false;
        // The generic HID event personality, as for any keyboard; keep Built-In unset here so Apple's TopCase
        // keyboard mapper does not alter Xiaomi's key layout (ShengTrackpadCover sets Built-In = true instead, and
        // palm contacts without hardware confidence are lifted in wn8030_touchpad_report / KeyboardProbe.cpp).
        if (!setProperty("HIDDefaultBehavior", true)) return false;
#if NATIVE_COVER_POINTER
        // Child-before-parent startup: start both children before this->IOHIDDevice::start(provider) registers
        // ShengKeyboardCover, and terminate + release them if parent registration fails.
        trackpad = new ShengTrackpadCover;
        IOService *tpService = trackpad;
        bool tpAttached = false, tpStarted = false;
        if (tpService && tpService->init()) {
            tpAttached = tpService->attach(provider);
            tpStarted = tpAttached && tpService->start(provider);
        }
        if (!tpStarted) {
            // The keyboard (verified on hardware) does not depend on the trackpad: it starts without one.
            if (tpAttached) tpService->detach(provider);
            OSSafeReleaseNULL(trackpad);
            IOLog("sheng keyboard: cover touchpad did not start, keyboard only\n");
        }
        backlight = new ShengKeyboardBacklightCover;
        IOService *blService = backlight;
        bool blAttached = false, blStarted = false;
        if (blService && blService->init()) {
            blAttached = blService->attach(provider);
            blStarted = blAttached && blService->start(provider);
        }
        if (!blStarted) {
            // CoreBrightness support is independent of typing and pointer input.
            if (blAttached) blService->detach(provider);
            OSSafeReleaseNULL(backlight);
            IOLog("sheng keyboard: cover backlight HID did not start, keyboard stays available\n");
        }
#endif
        if (!IOHIDDevice::start(provider)) {
#if NATIVE_COVER_POINTER
            if (trackpad) {
                trackpad->terminate();
                OSSafeReleaseNULL(trackpad);
            }
            if (backlight) {
                backlight->terminate();
                OSSafeReleaseNULL(backlight);
            }
#endif
            return false;
        }
        native_keyboard_hid_stats[0] = native_keyboard_hid_stats[0] + 1;
#if NATIVE_COVER_POINTER
        uint64_t ns;
        absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        publishTiming(static_cast<uint32_t>(ns / 1000000));
#endif
        return true;
    }
    void stop(IOService *provider) override {
        if (gateAdded) gate->runAction([](OSObject *owner, void *, void *, void *, void *) -> IOReturn {
            static_cast<ShengKeyboardCover *>(owner)->stopping = true;
            return kIOReturnSuccess;
        });
#if NATIVE_COVER_POINTER
        if (trackpad) {
            trackpad->terminate();
            OSSafeReleaseNULL(trackpad);
        }
        if (backlight) {
            backlight->terminate();
            OSSafeReleaseNULL(backlight);
        }
#endif
        IOHIDDevice::stop(provider);
    }
    void free() override {
#if NATIVE_COVER_POINTER
        OSSafeReleaseNULL(trackpad);
        OSSafeReleaseNULL(backlight);
#endif
        if (gateAdded) inputLoop->removeEventSource(gate);
        OSSafeReleaseNULL(inputReport);
        OSSafeReleaseNULL(gate);
        OSSafeReleaseNULL(inputLoop);
        IOHIDDevice::free();
    }
};
OSDefineMetaClassAndStructors(ShengKeyboardCover, IOHIDDevice)

extern "C" IOService *sheng_keyboard_cover_allocate(void) {return new ShengKeyboardCover;}
extern "C" void sheng_keyboard_cover_input(IOService *device, const uint8_t *report, uint32_t length) {
    ShengKeyboardCover *cover = OSDynamicCast(ShengKeyboardCover, device);
    if (cover) cover->submit(report, length);
}
extern "C" void sheng_keyboard_cover_enable(IOService *device, bool enabled) {
    ShengKeyboardCover *cover = OSDynamicCast(ShengKeyboardCover, device);
    if (cover) cover->setEnabled(enabled);
}
extern "C" void sheng_keyboard_cover_tick(IOService *device) {
    ShengKeyboardCover *cover = OSDynamicCast(ShengKeyboardCover, device);
    if (cover) cover->tick();
}
extern "C" void sheng_keyboard_cover_output_sink(void (*sink)(void *, uint8_t), void *context) {
    gOutputContext = context;
    __atomic_store_n(&gOutputSink, sink, __ATOMIC_RELEASE);
}
extern "C" void sheng_keyboard_cover_backlight_sink(uint32_t (*get)(void *), void (*apply)(void *, uint32_t), void *context) {
#if NATIVE_COVER_POINTER
    __atomic_store_n(&gBacklightContext, context, __ATOMIC_RELEASE);
    __atomic_store_n(&gBacklightGet, get, __ATOMIC_RELEASE);
    __atomic_store_n(&gBacklightApply, apply, __ATOMIC_RELEASE);
#else
    (void)get; (void)apply; (void)context;
#endif
}
