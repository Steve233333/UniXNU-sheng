// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../KeyboardCover.cpp"
extern "C" {volatile int32_t native_keyboard_stats[17];}   // KeyboardProbe.cpp's controller counters
#include <cstdio>
#include <cstdlib>
#include <thread>
static unsigned checks;
#define CHECK(x) do {if (!(x)) {std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1);} ++checks;} while (0)
// Parse the actual descriptor globals, including push/pop.
static void checkDescriptor() {
    struct Globals {int32_t v[16] = {};};
    Globals g; std::vector<Globals> stack;
    uint32_t usage = 0;
    unsigned keyboard = 0, consumer = 0, power = 0, pointer = 0;
    for (size_t i = 0; i < sizeof kDescriptor;) {
        const uint8_t tag = kDescriptor[i++];
        const unsigned size = (tag & 3) == 3 ? 4 : tag & 3, type = (tag >> 2) & 3, key = tag >> 4;
        CHECK(i + size <= sizeof kDescriptor);
        uint32_t value = 0;
        for (unsigned j = 0; j < size; ++j) value |= uint32_t(kDescriptor[i++]) << (8 * j);
        if (type == 1) {
            if (key == 10) stack.push_back(g);
            else if (key == 11) {CHECK(!stack.empty()); g = stack.back(); stack.pop_back();}
            else {
                if ((key == 1 || key == 3) && size && size < 4 && (value & (1u << (size * 8 - 1)))) value |= ~((1u << (size * 8)) - 1);
                g.v[key] = static_cast<int32_t>(value);
            }
        } else if (type == 2 && key == 0) usage = value;
        else if (type == 0) {
            if (key == 10) {
                if (g.v[0] == 1 && usage == 6) ++keyboard;
                else if (g.v[0] == 12 && usage == 1) ++consumer;
                else if (g.v[0] == 1 && usage == 2) ++pointer;
            } else if (key == 8 && g.v[8] == 7) {
                ++power;
            }
            usage = 0;
        }
    }
    CHECK(stack.empty());
#if NATIVE_COVER_POINTER
    CHECK(keyboard == 1 && consumer == 1 && power == 0 && pointer == 0);
    // Validate ShengTrackpadCover's Apple Multitouch report descriptor as well.
    Globals tg; std::vector<Globals> tstack;
    uint32_t tusage = 0;
    bool sawMouse = false, sawTouchpad = false, sawVendor = false, sawMtInput = false;
    unsigned featureMask = 0;
    for (size_t i = 0; i < sizeof kTrackpadDescriptor;) {
        const uint8_t tag = kTrackpadDescriptor[i++];
        const unsigned size = (tag & 3) == 3 ? 4 : tag & 3, type = (tag >> 2) & 3, key = tag >> 4;
        CHECK(i + size <= sizeof kTrackpadDescriptor);
        uint32_t value = 0;
        for (unsigned j = 0; j < size; ++j) value |= uint32_t(kTrackpadDescriptor[i++]) << (8 * j);
        if (type == 1) {
            if (key == 10) tstack.push_back(tg);
            else if (key == 11) {CHECK(!tstack.empty()); tg = tstack.back(); tstack.pop_back();}
            else tg.v[key] = static_cast<int32_t>(value);
        } else if (type == 2 && key == 0) tusage = value;
        else if (type == 0) {
            if (key == 10 && value == 1) {
                if (tg.v[0] == 0x01 && tusage == 0x02) sawMouse = true;
                else if (tg.v[0] == 0x0d && tusage == 0x05) sawTouchpad = true;
                else if (tg.v[0] == 0xff00 && tusage == 0x0c) sawVendor = true;
            } else if (key == 8 && tg.v[8] == WN8030_MT_ID) {
                CHECK(tg.v[7] == 8 && tg.v[9] == WN8030_MT_MAX_REPORT - 1);
                sawMtInput = true;
            } else if (key == 11) {
                switch (tg.v[8]) {
                case 0xd1: CHECK(tg.v[7] == 8 && tg.v[9] == 1); featureMask |= 1u << 0; break;
                case 0xd3: CHECK(tg.v[7] == 8 && tg.v[9] == 14); featureMask |= 1u << 1; break;
                case 0xd9: CHECK(tg.v[7] == 8 && tg.v[9] == 16); featureMask |= 1u << 2; break;
                case 0xd0: CHECK(tg.v[7] == 8 && tg.v[9] == 15); featureMask |= 1u << 3; break;
                case 0xa1: CHECK(tg.v[7] == 8 && tg.v[9] == 6); featureMask |= 1u << 4; break;
                case 0x7f: CHECK(tg.v[7] == 8 && tg.v[9] == 2); featureMask |= 1u << 5; break;
                }
            }
            tusage = 0;
        }
    }
    CHECK(tstack.empty() && sawMouse && sawTouchpad && sawVendor && sawMtInput && featureMask == 0x3fu);

    // Validate the separate CoreBrightness keyboard-backlight HID application and its four feature fields.
    Globals bg; std::vector<Globals> bstack;
    uint32_t busage = 0;
    bool sawBacklight = false, sawLevel = false, sawLevelFade = false, sawEnable = false, sawEnableFade = false;
    for (size_t i = 0; i < sizeof kBacklightDescriptor;) {
        const uint8_t tag = kBacklightDescriptor[i++];
        const unsigned size = (tag & 3) == 3 ? 4 : tag & 3, type = (tag >> 2) & 3, key = tag >> 4;
        CHECK(i + size <= sizeof kBacklightDescriptor);
        uint32_t value = 0;
        for (unsigned j = 0; j < size; ++j) value |= uint32_t(kBacklightDescriptor[i++]) << (8 * j);
        if (type == 1) {
            if (key == 10) bstack.push_back(bg);
            else if (key == 11) {CHECK(!bstack.empty()); bg = bstack.back(); bstack.pop_back();}
            else bg.v[key] = static_cast<int32_t>(value);
        } else if (type == 2 && key == 0) busage = value;
        else if (type == 0) {
            if (key == 10 && value == 1 && bg.v[0] == 0xff00 && busage == 0x0f) sawBacklight = true;
            else if (key == 11) {
                if (busage == 1 && bg.v[8] == 1) {CHECK(bg.v[7] == 32 && bg.v[9] == 1 && bg.v[1] == 0 && bg.v[2] == 512); sawLevel = true;}
                else if (busage == 2 && bg.v[8] == 1) {CHECK(bg.v[7] == 32 && bg.v[9] == 1 && bg.v[1] == 0); sawLevelFade = true;}
                else if (busage == 3 && bg.v[8] == 3) {CHECK(bg.v[7] == 8 && bg.v[9] == 1 && bg.v[1] == 0 && bg.v[2] == 1); sawEnable = true;}
                else if (busage == 4 && bg.v[8] == 3) {CHECK(bg.v[7] == 32 && bg.v[9] == 1 && bg.v[1] == 0); sawEnableFade = true;}
            }
            busage = 0;
        }
    }
    CHECK(bstack.empty() && sawBacklight && sawLevel && sawLevelFade && sawEnable && sawEnableFade);
#else
    CHECK(keyboard == 1 && consumer == 1 && power == 2 && pointer == 0);
#endif
}

#if NATIVE_COVER_POINTER
static uint32_t fakeBacklightLevel = 0, fakeBacklightSets = 0, fakeBacklightGets = 0;
static uint32_t fakeBacklightGet(void *) {++fakeBacklightGets; return fakeBacklightLevel;}
static void fakeBacklightSet(void *, uint32_t level) {++fakeBacklightSets; fakeBacklightLevel = level;}
#endif

int main() {
    checkDescriptor();
#if NATIVE_COVER_POINTER
    sheng_keyboard_cover_backlight_sink(fakeBacklightGet, fakeBacklightSet, nullptr);
#endif
    IOService provider;
    const unsigned baseline = liveObjects;
    // Cleanup includes partially started devices, including an installed gate but no report buffer.
    for (unsigned failure = 0; failure < 3; ++failure) {
        failCapacity = failure == 0; failGateAdd = failure == 1; failSuperStart = failure == 2;
        auto cover = new ShengKeyboardCover;
        CHECK(!cover->start(&provider)); cover->release(); CHECK(liveObjects == baseline);
    }
    failCapacity = failGateAdd = failSuperStart = false;
#if NATIVE_COVER_POINTER
    // ShengKeyboardCover first installs its own gate (call 0) and report buffer (call 0). Then ShengTrackpadCover uses gate 1,
    // capacity 1 and super start 0; ShengKeyboardBacklightCover uses super start 1; the parent uses super start 2. A failed child
    // is optional. A failed final parent registration rolls back both started children.
    const uint8_t typed[9] = {5, 2, 0, 4, 0, 0, 0, 0, 0};
    auto withoutTrackpad = [&](ShengKeyboardCover *c) {
        CHECK(c->start(&provider) && c->trackpadDevice() == nullptr && c->backlightDevice() != nullptr);
        const size_t before = reports.size();
        c->submit(typed, sizeof typed);
        CHECK(reports.size() == before + 1 && reports.back() == std::vector<uint8_t>(typed, typed + 9) && reportSenders.back() == c);
        c->stop(&provider); c->release(); CHECK(liveObjects == baseline);
    };
    // Parent setup failures happen before any child is created.
    resetFailureCounters(); terminatedServices = 0; failCapacityAt = 0;
    auto c = new ShengKeyboardCover; CHECK(!c->start(&provider) && terminatedServices == 0);
    c->release(); CHECK(liveObjects == baseline);
    resetFailureCounters(); terminatedServices = 0; failGateAddAt = 0;
    c = new ShengKeyboardCover; CHECK(!c->start(&provider) && terminatedServices == 0);
    c->release(); CHECK(liveObjects == baseline);
    // Parent registration fails after both children started: both are terminated.
    resetFailureCounters(); terminatedServices = 0; failSuperStartAt = 2;
    c = new ShengKeyboardCover; CHECK(!c->start(&provider) && terminatedServices == 2);
    c->release(); CHECK(liveObjects == baseline);
    // A failed backlight HID leaves typing and the trackpad running.
    resetFailureCounters(); terminatedServices = 0; failSuperStartAt = 1;
    c = new ShengKeyboardCover; CHECK(c->start(&provider) && c->trackpadDevice() != nullptr && c->backlightDevice() == nullptr);
    CHECK(terminatedServices == 0);
    c->stop(&provider); c->release(); CHECK(liveObjects == baseline);
    // A failed trackpad leaves typing and CoreBrightness backlight control running.
    resetFailureCounters(); failCapacityAt = 1; withoutTrackpad(new ShengKeyboardCover);
    resetFailureCounters(); failGateAddAt = 1; withoutTrackpad(new ShengKeyboardCover);
    resetFailureCounters(); failSuperStartAt = 0; withoutTrackpad(new ShengKeyboardCover);
    resetFailureCounters();
    reports.clear(); reportSenders.clear(); descriptors.clear();
#endif
    auto cover = new ShengKeyboardCover; CHECK(cover->start(&provider));
    unsigned allocated = allocations;
    const uint8_t key[9] = {5, 2, 0, 4, 0, 0, 0, 0, 0}, consumer[3] = {6, 0xe9, 0};
    for (unsigned i = 0; i < 1000; ++i) {cover->submit(key, sizeof key); cover->submit(consumer, sizeof consumer);}
    CHECK(allocations == allocated && reports.size() == 2000);
    for (unsigned i = 0; i < reports.size(); ++i) {
        CHECK(descriptors[i] == descriptors[0]);
        CHECK(reports[i] == (i & 1 ? std::vector<uint8_t>(consumer, consumer + 3) : std::vector<uint8_t>(key, key + 9)));
    }
    // Reentrant input cannot corrupt the report being read by an IOHID callback.
    reportCallback = [&] {cover->submit(consumer, sizeof consumer);};
    cover->submit(key, sizeof key); reportCallback = nullptr;
    CHECK(reports.size() == 2001 && reports.back() == std::vector<uint8_t>(key, key + 9));
    CHECK(native_keyboard_hid_stats[2] == 0);
    // Independent producer threads share one descriptor through the gate.
    std::thread first([&] {for (unsigned i = 0; i < 500; ++i) cover->submit(key, sizeof key);});
    std::thread second([&] {for (unsigned i = 0; i < 500; ++i) cover->submit(consumer, sizeof consumer);});
    first.join(); second.join();
    CHECK(reports.size() == 3001 && allocations == allocated);
    for (unsigned i = 2001; i < reports.size(); ++i) CHECK(reports[i].size() == (reports[i][0] == 5 ? 9 : 3));
#if NATIVE_COVER_POINTER
    for (size_t i = 0; i < reports.size(); ++i) CHECK(reportSenders[i] == cover);
    ShengTrackpadCover *trackpad = cover->trackpadDevice();
    ShengKeyboardBacklightCover *backlight = cover->backlightDevice();
    CHECK(trackpad != nullptr && !trackpad->terminated && backlight != nullptr && !backlight->terminated);

    // Property & identity isolation between I2C keyboard, built-in FIFO Apple trackpad and built-in backlight HID.
    CHECK(cover->boolProperties.count("HIDDefaultBehavior") == 1 && cover->boolProperties["HIDDefaultBehavior"]);
    CHECK(cover->boolProperties.count("Built-In") == 0);
    CHECK(trackpad->boolProperties.count("HIDDefaultBehavior") == 0);
    CHECK(trackpad->boolProperties.count("Built-In") == 1 && trackpad->boolProperties["Built-In"]);
    CHECK(backlight->boolProperties.count("HIDDefaultBehavior") == 0);
    CHECK(backlight->boolProperties.count("Built-In") == 1 && backlight->boolProperties["Built-In"]);
    CHECK(backlight->numberProperties.at("PrimaryUsagePage") == 0xff00 &&
          backlight->numberProperties.at("PrimaryUsage") == 0x0f &&
          backlight->numberProperties.at("KeyboardUniqueID") == 0x5348454e474b4231ULL);
    {
        OSString *kt = cover->newTransportString(), *tt = trackpad->newTransportString(), *tp = trackpad->newProductString();
        OSNumber *kv = cover->newVendorIDNumber(), *kp = cover->newProductIDNumber();
        OSNumber *tv = trackpad->newVendorIDNumber(), *tpid = trackpad->newProductIDNumber();
        OSString *bt = backlight->newTransportString(), *bp = backlight->newProductString();
        OSNumber *bv = backlight->newVendorIDNumber(), *bpid = backlight->newProductIDNumber();
        IOMemoryDescriptor *tdesc = nullptr;
        IOMemoryDescriptor *bdesc = nullptr;
        CHECK(trackpad->newReportDescriptor(&tdesc) == kIOReturnSuccess && tdesc != nullptr && tdesc->length == sizeof kTrackpadDescriptor);
        CHECK(backlight->newReportDescriptor(&bdesc) == kIOReturnSuccess && bdesc != nullptr && bdesc->length == sizeof kBacklightDescriptor);
        CHECK(kt->text == "I2C" && kv->value == 0x15d9 && kp->value == 0x00a3);
        CHECK(tt->text == "FIFO" && tp->text == "Apple Internal Keyboard / Trackpad" && tv->value == 0 && tpid->value == 0);
        CHECK(bt->text == "I2C" && bp->text == "Keyboard Backlight" && bv->value == 0x15d9 && bpid->value == 0x00a4);
        kt->release(); tt->release(); tp->release(); kv->release(); kp->release(); tv->release(); tpid->release(); tdesc->release();
        bt->release(); bp->release(); bv->release(); bpid->release(); bdesc->release();
        allocated = allocations;   // two newReportDescriptor calls incremented allocations twice
    }

    // CoreBrightness feature reports: 512..32 map to the WN8030 100..1 levels; report 3 preserves the level while disabling it.
    {
        auto feat = IOBufferMemoryDescriptor::withCapacity(1024, kIODirectionNone);
        auto tiny = IOBufferMemoryDescriptor::withCapacity(4, kIODirectionNone);
        const uint32_t setsBefore = fakeBacklightSets;
        const uint32_t getsBefore = fakeBacklightGets;

        feat->setLength(521);
        CHECK(backlight->getReport(feat, kIOHIDReportTypeFeature, 1) == kIOReturnSuccess);
        CHECK(feat->getLength() == 9 && feat->data[0] == 1 && feat->data[1] == 0 && feat->data[5] == 0);
        feat->setLength(521);
        CHECK(backlight->getReport(feat, kIOHIDReportTypeFeature, 3) == kIOReturnSuccess);
        CHECK(feat->getLength() == 6 && feat->data[0] == 3 && feat->data[1] == 0);
        CHECK(backlight->getReport(feat, kIOHIDReportTypeFeature, 2) == kIOReturnUnsupported);
        CHECK(fakeBacklightGets == getsBefore);   // disabled report 1 returns the remembered level

        // report 1 while disabled records 512 without touching hardware; enabling report 3 applies full brightness.
        const uint8_t levelMax[] = {1, 0x00, 0x02, 0x00, 0x00, 0xe8, 0x03, 0x00, 0x00};
        feat->setLength(sizeof levelMax); feat->writeBytes(0, levelMax, sizeof levelMax);
        CHECK(backlight->setReport(feat, kIOHIDReportTypeFeature, 1) == kIOReturnSuccess);
        CHECK(fakeBacklightLevel == 0 && fakeBacklightSets == setsBefore);
        const uint8_t enableOn[] = {3, 1, 0, 0, 0, 0};
        feat->setLength(sizeof enableOn); feat->writeBytes(0, enableOn, sizeof enableOn);
        CHECK(backlight->setReport(feat, kIOHIDReportTypeFeature, 3) == kIOReturnSuccess);
        CHECK(fakeBacklightLevel == 100 && fakeBacklightSets == setsBefore + 1);
        feat->setLength(521);
        CHECK(backlight->getReport(feat, kIOHIDReportTypeFeature, 1) == kIOReturnSuccess);
        CHECK(feat->getLength() == 9 && feat->data[1] == 0x00 && feat->data[2] == 0x02);
        CHECK(fakeBacklightGets == getsBefore + 1);   // enabled report 1 queries the live WN8030 level
        feat->setLength(521);
        CHECK(backlight->getReport(feat, kIOHIDReportTypeFeature, 3) == kIOReturnSuccess && feat->data[1] == 1);

        // External boot-arg/sysctl changes show through report 1, and an ID-less feature write is accepted.
        fakeBacklightLevel = 50;
        feat->setLength(521);
        CHECK(backlight->getReport(feat, kIOHIDReportTypeFeature, 1) == kIOReturnSuccess);
        CHECK(backlight_raw_from_level(50) == get_le32(feat->data.data() + 1));
        const uint8_t levelMinPayload[] = {0x20, 0x00, 0x00, 0x00, 0, 0, 0, 0};
        feat->setLength(sizeof levelMinPayload); feat->writeBytes(0, levelMinPayload, sizeof levelMinPayload);
        CHECK(backlight->setReport(feat, kIOHIDReportTypeFeature, 1) == kIOReturnSuccess);
        CHECK(fakeBacklightLevel == 1 && fakeBacklightSets == setsBefore + 2);
        const uint8_t disable[] = {3, 0, 0, 0, 0, 0};
        feat->setLength(sizeof disable); feat->writeBytes(0, disable, sizeof disable);
        CHECK(backlight->setReport(feat, kIOHIDReportTypeFeature, 3) == kIOReturnSuccess);
        CHECK(fakeBacklightLevel == 0 && fakeBacklightSets == setsBefore + 3);
        feat->setLength(521);
        CHECK(backlight->getReport(feat, kIOHIDReportTypeFeature, 1) == kIOReturnSuccess && get_le32(feat->data.data() + 1) == 32);
        feat->setLength(521);
        CHECK(backlight->getReport(feat, kIOHIDReportTypeFeature, 3) == kIOReturnSuccess && feat->data[1] == 0);
        const uint8_t enableAgain[] = {3, 1, 0, 0, 0, 0};
        feat->setLength(sizeof enableAgain); feat->writeBytes(0, enableAgain, sizeof enableAgain);
        CHECK(backlight->setReport(feat, kIOHIDReportTypeFeature, 3) == kIOReturnSuccess);
        CHECK(fakeBacklightLevel == 1 && fakeBacklightSets == setsBefore + 4);
        CHECK(backlight_level_from_raw(512) == 100 && backlight_level_from_raw(0) == 0 &&
              backlight_level_from_raw(32) == 1 && backlight_level_from_raw(1) == 1);
        CHECK(backlight_raw_from_level(0) == 0 && backlight_raw_from_level(1) == 32 && backlight_raw_from_level(100) == 512);

        // Wrong type, unknown ID and undersized buffers are rejected without changing hardware.
        const uint32_t staleSets = fakeBacklightSets;
        CHECK(backlight->setReport(feat, kIOHIDReportTypeOutput, 1) == kIOReturnUnsupported);
        CHECK(backlight->setReport(feat, kIOHIDReportTypeFeature, 9) == kIOReturnUnsupported);
        feat->setLength(sizeof disable); feat->writeBytes(0, disable, sizeof disable);
        CHECK(backlight->setReport(feat, kIOHIDReportTypeFeature, 9) == kIOReturnUnsupported);
        feat->setLength(7); feat->writeBytes(0, levelMinPayload, 7);
        CHECK(backlight->setReport(feat, kIOHIDReportTypeFeature, 1) == kIOReturnUnsupported);
        feat->setLength(521);
        CHECK(backlight->getReport(tiny, kIOHIDReportTypeFeature, 1) == kIOReturnNoSpace);
        CHECK(fakeBacklightSets == staleSets);

        // Restore an enabled, nonzero virtual state for later lifecycle checks.
        const uint8_t restore[] = {3, 1, 0, 0, 0, 0};
        feat->setLength(sizeof restore); feat->writeBytes(0, restore, sizeof restore);
        CHECK(backlight->setReport(feat, kIOHIDReportTypeFeature, 3) == kIOReturnSuccess);
        feat->release(); tiny->release();
        allocated = allocations;
    }

    // All 6 Feature Reports must shrink simpleGetReport's 521-byte descriptor length to (1 + payload_len).
    {
        auto feat = IOBufferMemoryDescriptor::withCapacity(1024, kIODirectionNone);
        auto tiny = IOBufferMemoryDescriptor::withCapacity(4, kIODirectionNone);
        allocated = allocations;

        feat->setLength(521);
        CHECK(trackpad->getReport(feat, kIOHIDReportTypeFeature, 0xdb) == kIOReturnUnsupported);

        feat->setLength(521);
        CHECK(trackpad->getReport(feat, kIOHIDReportTypeFeature, 0xd1) == kIOReturnSuccess);
        CHECK(feat->getLength() == 2 && feat->data[0] == 0xd1 && feat->data[1] == 0x6e);

        feat->setLength(521);
        CHECK(trackpad->getReport(feat, kIOHIDReportTypeFeature, 0xd3) == kIOReturnSuccess);
        CHECK(feat->getLength() == 15 && feat->data[0] == 0xd3 && feat->data[1] == 1 && feat->data[2] == 18 && feat->data[3] == 26);
        CHECK((uint32_t(feat->data[9]) | uint32_t(feat->data[10]) << 8 | uint32_t(feat->data[11]) << 16 | uint32_t(feat->data[12]) << 24) == 1024u);

        feat->setLength(521);
        CHECK(trackpad->getReport(feat, kIOHIDReportTypeFeature, 0xd9) == kIOReturnSuccess);
        CHECK(feat->getLength() == 17 && feat->data[0] == 0xd9);
        const uint8_t *s = feat->data.data() + 1;
        const uint32_t surfW = uint32_t(s[0]) | uint32_t(s[1]) << 8 | uint32_t(s[2]) << 16 | uint32_t(s[3]) << 24;
        const uint32_t surfH = uint32_t(s[4]) | uint32_t(s[5]) << 8 | uint32_t(s[6]) << 16 | uint32_t(s[7]) << 24;
        const int16_t minX = int16_t(s[8] | s[9] << 8), minY = int16_t(s[10] | s[11] << 8);
        const int16_t maxX = int16_t(s[12] | s[13] << 8), maxY = int16_t(s[14] | s[15] << 8);
        CHECK(surfW == 9350u && surfH == 5550u && minX == -4674 && minY == 0 && maxX == 4674 && maxY == 5550);

        feat->setLength(521);
        CHECK(trackpad->getReport(feat, kIOHIDReportTypeFeature, 0xd0) == kIOReturnSuccess && feat->getLength() == 16 && feat->data[0] == 0xd0);
        feat->setLength(521);
        CHECK(trackpad->getReport(feat, kIOHIDReportTypeFeature, 0xa1) == kIOReturnSuccess && feat->getLength() == 7 && feat->data[0] == 0xa1);
        feat->setLength(521);
        CHECK(trackpad->getReport(feat, kIOHIDReportTypeFeature, 0x7f) == kIOReturnSuccess && feat->getLength() == 3 &&
              feat->data[0] == 0x7f && feat->data[1] == 0 && feat->data[2] == 0);
        CHECK(trackpad->getReport(tiny, kIOHIDReportTypeFeature, 0xd9) == kIOReturnNoSpace);
        CHECK(trackpad->setReport(feat, kIOHIDReportTypeFeature, 0xa1) == kIOReturnSuccess);
        feat->release(); tiny->release();
    }

    // Touchpad 0x19 reports route exclusively through trackpad as 0x31 MTCompactV7 frames; ShengTouchpadTiming stays on cover.
    auto submitPad = [&](uint64_t ms, uint8_t count, uint8_t n, uint16_t x, uint16_t y) {
        uint8_t pad[WN8030_TOUCHPAD_REPORT] = {WN8030_TOUCHPAD_ID, 0};
        for (uint8_t f = 0; f < n; ++f) {
            uint8_t *p = pad + 2 + 6 * f;
            const uint16_t fx = uint16_t(x + 100 * f);
            p[0] = 7; p[1] = uint8_t(f + 1); p[2] = uint8_t(fx); p[3] = uint8_t(fx >> 8); p[4] = uint8_t(y); p[5] = uint8_t(y >> 8);
        }
        pad[WN8030_TOUCHPAD_REPORT - 1] = count;
        hostClockNs = ms * 1000000;
        cover->submit(pad, sizeof pad);
    };
    const size_t beforeMt = reports.size();
    submitPad(1000, 1, 1, 1000, 1000);
    CHECK(reports.size() == beforeMt + 1 && reportSenders.back() == trackpad && reports.back()[0] == WN8030_MT_ID && reports.back().size() == 13);
    submitPad(1013, 1, 1, 1020, 1000);
    CHECK(reports.size() == beforeMt + 2 && reportSenders.back() == trackpad && reports.back().size() == 13);
    // 150 ms later, 1480 counts away (> 300): retires old slot (state=7) and lands new slot (state=3) -> 22 bytes in one report, restarts == 1.
    submitPad(1163, 1, 1, 2500, 1000);
    CHECK(reports.size() == beforeMt + 3 && reportSenders.back() == trackpad && reports.back().size() == 4 + 2 * 9);
    // Liftoff emits state=7 (13B) + 4B empty convergence frame in the same call.
    submitPad(1176, 1, 0, 0, 0);
    CHECK(reports.size() == beforeMt + 5 && reports[beforeMt + 3].size() == 13 && reports[beforeMt + 4].size() == 4);
    CHECK(reportSenders[beforeMt + 3] == trackpad && reportSenders[beforeMt + 4] == trackpad);

    auto record = [&] {
        const auto &bytes = cover->dataProperties.at("ShengTouchpadTiming");
        std::vector<uint32_t> words(bytes.size() / 4);
        std::memcpy(words.data(), bytes.data(), words.size() * 4);
        return words;
    };
    native_keyboard_stats[6] = 1234;
    submitPad(2200, 1, 1, 1200, 1000);
    auto words = record();
    CHECK(words.size() == 4 + WN8030_GAP_BUCKETS + 17 && words[0] == 1);
    CHECK(words[1] == 5 && words[2] == 6 && words[3] == 1);
    CHECK(words[4 + WN8030_GAP_BUCKETS + 6] == 1234);
    native_keyboard_stats[6] = 4321; hostClockNs = 14213ull * 1000000;
    const size_t beforeTick = reports.size();
    sheng_keyboard_cover_tick(cover);
    words = record();
    CHECK(words[4 + WN8030_GAP_BUCKETS + 6] == 4321 && reports.size() == beforeTick);

    // First 4 wide reports (count > 3) and the report immediately after each are still logged in hex.
    const size_t loggedBefore = logLines.size();
    for (unsigned i = 0; i < 6; ++i) {
        submitPad(20000 + 20 * i, 4, 3, 1000, 1000);
        submitPad(20002 + 20 * i, 0, 1, 1500, 1000);
    }
    unsigned wideLogs = 0, afterLogs = 0;
    for (size_t i = loggedBefore; i < logLines.size(); ++i) {
        if (logLines[i].find(" contacts: ") != std::string::npos) ++wideLogs;
        if (logLines[i].find(" (the one after): ") != std::string::npos) ++afterLogs;
    }
    CHECK(wideLogs == 4 && afterLogs == 4);

    const uint8_t released[9] = {5, 0, 0, 0, 0, 0, 0, 0, 0};
    cover->submit(released, sizeof released);
    CHECK(reportSenders.back() == cover);
    const size_t stamped = reports.size();
#else
    sheng_keyboard_cover_tick(cover);   // nothing to send without the pointer record
    const size_t stamped = 3001;
    CHECK(reports.size() == stamped);
#endif
    cover->stop(&provider); cover->submit(key, sizeof key);
#if NATIVE_COVER_POINTER
    submitPad(30000, 1, 1, 1000, 1000);
#endif
    CHECK(reports.size() == stamped && allocations == allocated);
    cover->release(); CHECK(liveObjects == baseline);
    std::printf("PASS keyboard HID (%s): %u checks\n", NATIVE_COVER_POINTER ? "macOS" : "iPadOS", checks);
}
