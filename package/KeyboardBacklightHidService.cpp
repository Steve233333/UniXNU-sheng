// SPDX-License-Identifier: BSD-2-Clause-Patent
// Native CoreBrightness keyboard-backlight endpoint for the Xiaomi keyboard cover on macOS.
//
// KeyboardBacklightServiceFilter matches an IOHIDEventService with Built-In = true, ProductID != 0 and the standard keyboard
// usage pair (Generic Desktop 1:6). It rejects AppleUserHIDEventService wrappers, because those only describe external devices.
// This driver publishes a native event service for the cover, carries KeyboardBacklightParameters, and receives the system's
// {"command":"KeyboardBacklightBrightness","value":<0..512>,"rate":<fade>} property writes. The value maps to the existing
// WN8030 0..100 backlight path, whose display/lid/idle suppression remains the final authority.
#include <IOKit/hid/IOHIDEventService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include "Wn8030.h"

// [0] service started, [1] property dictionaries, [2] accepted brightness writes, [3] last raw value,
// [4] last WN8030 level, [5] rejected commands, [6] last fade rate, [7] reserved
extern "C" volatile int32_t native_keyboard_backlight_hid_stats[8] = {};

extern "C" uint32_t sheng_keyboard_backlight_get_level(void);
extern "C" void sheng_keyboard_backlight_apply_level(uint32_t level);

namespace {

constexpr uint32_t kKeyboardBacklightRawOnMin = 32u;
constexpr uint32_t kKeyboardBacklightRawMax = 512u;
constexpr uint64_t kKeyboardUniqueID = 0x5348454e474b4231ULL;

uint32_t rawFromLevel(uint32_t level) {
    if (!level) return 0u;
    if (level >= WN8030_BACKLIGHT_MAX) return kKeyboardBacklightRawMax;
    if (level == 1u) return kKeyboardBacklightRawOnMin;
    return kKeyboardBacklightRawOnMin +
        ((level - 1u) * (kKeyboardBacklightRawMax - kKeyboardBacklightRawOnMin) + 49u) / (WN8030_BACKLIGHT_MAX - 1u);
}

uint32_t levelFromRaw(uint32_t raw) {
    if (!raw) return 0u;
    if (raw <= kKeyboardBacklightRawOnMin) return 1u;
    if (raw >= kKeyboardBacklightRawMax) return WN8030_BACKLIGHT_MAX;
    return 1u + ((raw - kKeyboardBacklightRawOnMin) * (WN8030_BACKLIGHT_MAX - 1u) + 240u) /
        (kKeyboardBacklightRawMax - kKeyboardBacklightRawOnMin);
}

OSDictionary *makeBacklightParameters() {
    OSDictionary *params = OSDictionary::withCapacity(3);
    OSNumber *minOn = OSNumber::withNumber(kKeyboardBacklightRawOnMin, 32);
    OSNumber *maxOn = OSNumber::withNumber(kKeyboardBacklightRawMax, 32);
    OSNumber *off = OSNumber::withNumber(0ULL, 32);
    if (!params || !minOn || !maxOn || !off ||
        !params->setObject("KeyboardBacklightMinOn", minOn) ||
        !params->setObject("KeyboardBacklightMaxOn", maxOn) ||
        !params->setObject("KeyboardBacklightOff", off)) {
        OSSafeReleaseNULL(params);
    }
    OSSafeReleaseNULL(minOn);
    OSSafeReleaseNULL(maxOn);
    OSSafeReleaseNULL(off);
    return params;
}

}  // namespace

class ShengKeyboardBacklightService : public IOHIDEventService {
    OSDeclareDefaultStructors(ShengKeyboardBacklightService)

    IOWorkLoop *workLoop = nullptr;
    OSString *transportStr = nullptr;
    OSString *manufacturerStr = nullptr;
    OSString *productStr = nullptr;

    void applyRaw(uint32_t raw) {
        if (raw > kKeyboardBacklightRawMax) raw = kKeyboardBacklightRawMax;
        const uint32_t level = levelFromRaw(raw);
        native_keyboard_backlight_hid_stats[3] = static_cast<int32_t>(raw);
        native_keyboard_backlight_hid_stats[4] = static_cast<int32_t>(level);
        sheng_keyboard_backlight_apply_level(level);
    }

public:
    IOWorkLoop *getWorkLoop() const override {return workLoop;}

    bool handleStart(IOService *provider) override {
        if (!IOHIDEventService::handleStart(provider)) return false;
        workLoop = IOWorkLoop::workLoop();
        transportStr = OSString::withCString("I2C");
        manufacturerStr = OSString::withCString("Xiaomi");
        productStr = OSString::withCString("Xiaomi Keyboard Backlight");
        if (!workLoop || !transportStr || !manufacturerStr || !productStr) return false;

        if (!setProperty("Built-In", true) ||
            !setProperty("HIDServiceSupport", true) ||
            !setProperty("KeyboardUniqueID", kKeyboardUniqueID, 64) ||
            !setProperty("KeyboardBacklightParametersPresent", true) ||
            !setProperty("NativeSandboxGrantProcess", "WindowServer,corebrightnessd,backboardd,hidd"))
            return false;

        OSDictionary *parameters = makeBacklightParameters();
        if (!parameters) return false;
        const bool parametersSet = setProperty("KeyboardBacklightParameters", parameters);
        parameters->release();
        if (!parametersSet) return false;

        uint32_t level = sheng_keyboard_backlight_get_level();
        if (level > WN8030_BACKLIGHT_MAX) level = WN8030_BACKLIGHT_MAX;
        native_keyboard_backlight_hid_stats[3] = static_cast<int32_t>(rawFromLevel(level));
        native_keyboard_backlight_hid_stats[4] = static_cast<int32_t>(level);
        native_keyboard_backlight_hid_stats[0] = 1;
        return true;
    }

    void handleStop(IOService *provider) override {
        native_keyboard_backlight_hid_stats[0] = 0;
        IOHIDEventService::handleStop(provider);
    }

    void free() override {
        OSSafeReleaseNULL(workLoop);
        OSSafeReleaseNULL(transportStr);
        OSSafeReleaseNULL(manufacturerStr);
        OSSafeReleaseNULL(productStr);
        IOHIDEventService::free();
    }

    OSString *getTransport() override {return transportStr;}
    OSString *getManufacturer() override {return manufacturerStr;}
    OSString *getProduct() override {return productStr;}
    UInt32 getLocationID() override {return 0u;}
    UInt32 getVendorID() override {return 0x15d9u;}
    UInt32 getProductID() override {return 0x00a4u;}
    UInt32 getPrimaryUsagePage() override {return 0x01u;}
    UInt32 getPrimaryUsage() override {return 0x06u;}

    IOReturn setProperties(OSObject *properties) override {
        OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
        if (!dict) return IOHIDEventService::setProperties(properties);
        OSString *command = OSDynamicCast(OSString, dict->getObject("command"));
        if (!command || !command->isEqualTo("KeyboardBacklightBrightness"))
            return IOHIDEventService::setProperties(properties);

        OSNumber *value = OSDynamicCast(OSNumber, dict->getObject("value"));
        if (!value) {
            native_keyboard_backlight_hid_stats[5] = native_keyboard_backlight_hid_stats[5] + 1;
            return kIOReturnBadArgument;
        }
        if (OSNumber *rate = OSDynamicCast(OSNumber, dict->getObject("rate")))
            native_keyboard_backlight_hid_stats[6] = static_cast<int32_t>(rate->unsigned32BitValue());
        native_keyboard_backlight_hid_stats[1] = native_keyboard_backlight_hid_stats[1] + 1;
        native_keyboard_backlight_hid_stats[2] = native_keyboard_backlight_hid_stats[2] + 1;
        applyRaw(value->unsigned32BitValue());
        return kIOReturnSuccess;
    }
};

OSDefineMetaClassAndStructors(ShengKeyboardBacklightService, IOHIDEventService)

extern "C" IOService *sheng_keyboard_backlight_allocate(void) {
    return new ShengKeyboardBacklightService;
}
