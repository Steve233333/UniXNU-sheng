// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../KeyboardBacklightHidService.cpp"
#include <cstdio>
#include <cstdlib>

static uint32_t fakeLevel = 0, fakeApplies = 0;
extern "C" uint32_t sheng_keyboard_backlight_get_level(void) {return fakeLevel;}
extern "C" void sheng_keyboard_backlight_apply_level(uint32_t level) {
    fakeLevel = level;
    ++fakeApplies;
}

static unsigned checks = 0;
#define CHECK(condition) do { \
    if (!(condition)) { \
        std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        std::exit(1); \
    } \
    ++checks; \
} while (0)

static OSDictionary *brightnessCommand(const char *command, bool includeValue, uint32_t value, uint32_t rate) {
    OSDictionary *dict = OSDictionary::withCapacity(3);
    OSString *commandString = OSString::withCString(command);
    OSNumber *valueNumber = includeValue ? OSNumber::withNumber(value, 32) : nullptr;
    OSNumber *rateNumber = OSNumber::withNumber(rate, 32);
    CHECK(dict && commandString && (!includeValue || valueNumber) && rateNumber);
    CHECK(dict->setObject("command", commandString));
    if (valueNumber) CHECK(dict->setObject("value", valueNumber));
    CHECK(dict->setObject("rate", rateNumber));
    commandString->release();
    if (valueNumber) valueNumber->release();
    rateNumber->release();
    return dict;
}

int main() {
    // Raw 0 is off, 1..32 is the first lit level, and 512 is WN8030 level 100. The map is monotonic across the full range.
    CHECK(rawFromLevel(0) == 0 && rawFromLevel(1) == 32 && rawFromLevel(100) == 512);
    CHECK(levelFromRaw(0) == 0 && levelFromRaw(1) == 1 && levelFromRaw(34) == 1 &&
          levelFromRaw(35) == 2 && levelFromRaw(512) == 100 && levelFromRaw(9999) == 100);
    uint32_t previous = 0;
    for (uint32_t raw = 0; raw <= 512; ++raw) {
        const uint32_t level = levelFromRaw(raw);
        CHECK(level >= previous && level <= 100);
        previous = level;
    }
    CHECK(levelFromRaw(rawFromLevel(37)) >= 36 && levelFromRaw(rawFromLevel(37)) <= 38);

    IOService provider;
    const unsigned baseline = liveObjects;
    fakeLevel = 42;
    fakeApplies = 0;
    auto *service = new ShengKeyboardBacklightService;
    CHECK(service->start(&provider));
    CHECK(native_keyboard_backlight_hid_stats[0] == 1);
    CHECK(native_keyboard_backlight_hid_stats[4] == 42 && native_keyboard_backlight_hid_stats[3] == static_cast<int32_t>(rawFromLevel(42)));

    // Properties consumed by KeyboardBacklightServiceFilter and its HID driver.
    CHECK(service->boolProperties.at("Built-In"));
    CHECK(service->boolProperties.at("HIDServiceSupport"));
    CHECK(service->boolProperties.at("KeyboardBacklightParametersPresent"));
    CHECK(service->numberProperties.at("KeyboardUniqueID") == 0x5348454e474b4231ULL);
    CHECK(service->stringProperties.at("NativeSandboxGrantProcess") ==
          "WindowServer,corebrightnessd,backboardd,hidd");
    CHECK(service->getTransport() && service->getTransport()->value == "I2C");
    CHECK(service->getManufacturer() && service->getManufacturer()->value == "Xiaomi");
    CHECK(service->getProduct() && service->getProduct()->value == "Xiaomi Keyboard Backlight");
    CHECK(service->getVendorID() == 0x15d9 && service->getProductID() == 0x00a4);
    CHECK(service->getPrimaryUsagePage() == 1 && service->getPrimaryUsage() == 6);

    auto found = service->objectProperties.find("KeyboardBacklightParameters");
    CHECK(found != service->objectProperties.end());
    auto *parameters = dynamic_cast<OSDictionary *>(found->second);
    CHECK(parameters && parameters->getCount() == 3);
    auto *minOn = dynamic_cast<OSNumber *>(parameters->getObject("KeyboardBacklightMinOn"));
    auto *maxOn = dynamic_cast<OSNumber *>(parameters->getObject("KeyboardBacklightMaxOn"));
    auto *off = dynamic_cast<OSNumber *>(parameters->getObject("KeyboardBacklightOff"));
    CHECK(minOn && minOn->unsigned32BitValue() == 32);
    CHECK(maxOn && maxOn->unsigned32BitValue() == 512);
    CHECK(off && off->unsigned32BitValue() == 0);

    // The exact property dictionary written by KeyboardBacklightDriverHID.
    const struct {uint32_t raw, level;} cases[] = {
        {0, 0}, {1, 1}, {32, 1}, {42, 3}, {256, 47}, {511, 100}, {512, 100}, {9000, 100},
    };
    baseSetCalls = 0;
    for (const auto &entry : cases) {
        OSDictionary *command = brightnessCommand("KeyboardBacklightBrightness", true, entry.raw, 250);
        const uint32_t before = fakeApplies;
        CHECK(service->setProperties(command) == kIOReturnSuccess);
        CHECK(fakeApplies == before + 1 && fakeLevel == entry.level);
        CHECK(native_keyboard_backlight_hid_stats[3] == static_cast<int32_t>(entry.raw > 512 ? 512 : entry.raw));
        CHECK(native_keyboard_backlight_hid_stats[4] == static_cast<int32_t>(entry.level));
        CHECK(native_keyboard_backlight_hid_stats[6] == 250);
        command->release();
    }
    CHECK(baseSetCalls == 0 && native_keyboard_backlight_hid_stats[2] == static_cast<int32_t>(sizeof(cases) / sizeof(cases[0])));

    // Unknown or non-command property updates fall through to IOHIDEventService.
    baseSetResult = 77;
    OSDictionary *other = brightnessCommand("SomethingElse", true, 300, 1);
    const uint32_t levelBefore = fakeLevel;
    CHECK(service->setProperties(other) == 77);
    CHECK(fakeLevel == levelBefore && baseSetCalls == 1);
    other->release();
    OSString *plain = OSString::withCString("not a dictionary");
    CHECK(service->setProperties(plain) == 77 && baseSetCalls == 2);
    plain->release();
    baseSetResult = kIOReturnSuccess;

    // A recognized command missing value is rejected without changing the backlight.
    OSDictionary *malformed = brightnessCommand("KeyboardBacklightBrightness", false, 0, 0);
    const int32_t rejected = native_keyboard_backlight_hid_stats[5];
    CHECK(service->setProperties(malformed) == kIOReturnBadArgument);
    CHECK(native_keyboard_backlight_hid_stats[5] == rejected + 1 && fakeLevel == levelBefore);
    malformed->release();

    service->stop(&provider);
    CHECK(native_keyboard_backlight_hid_stats[0] == 0);
    service->release();
    CHECK(liveObjects == baseline);

    // A missing work loop fails the service cleanly and leaves no objects behind.
    failWorkLoop = true;
    auto *failed = new ShengKeyboardBacklightService;
    CHECK(!failed->start(&provider));
    CHECK(native_keyboard_backlight_hid_stats[0] == 0);
    failed->release();
    failWorkLoop = false;
    CHECK(liveObjects == baseline);

    std::printf("PASS keyboard backlight IOHIDEventService: %u checks\n", checks);
}
