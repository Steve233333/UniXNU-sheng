// SPDX-License-Identifier: BSD-2-Clause-Patent
// The battery as iOS reads it (boot argument battery=1, started by BatteryProbe.cpp; needs adsp=2): an IOPMPowerSource whose
// values come from the battery manager in the audio DSP over the PMIC GLINK channel (ShengBattmgr.c). powerd finds every IOPMPowerSource,
// reads CurrentCapacity/MaxCapacity, IsCharging, ExternalConnected, voltage, amperage and AdapterDetails and listens for the status change
// message updateStatus sends; the status bar, the lock screen's charging state and Settings > Battery follow from that.
//
// Design: everything runs on the service's work loop. The DSP thread's callbacks only copy a message into a small ring and signal an
// IOInterruptEventSource (no provider: a software event), so the DSP thread never waits for this driver. One request is in flight at a
// time; a 2 s timer gives up on an unanswered one. Battery notifications start a refresh at once, and a 60 s timer refreshes in any case
// (the fields that hardly change, every tenth time). Charging itself is the DSP firmware's; writes synchronize keyboard attachment and the input current
// limit on a computer's USB port (ShengBattmgr.c; boot argument usb-sdp-ma, 0 leaves the firmware's limit).
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <IOKit/nvram/IONVRAMController.h>
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
#include <IOKit/pwr_mgt/RootDomain.h>
#endif
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <libkern/crypto/sha2.h>
#include <sys/random.h>
extern "C" {
#include "ShengAdc5Gen3.h"
#include "ShengAdsp.h"
#include "ShengBattmgr.h"
#include "ShengChargeFlow.h"
#include "ShengChargeAuth.h"
#include "ShengChargeCell.h"
#include "ShengChargeController.h"
#include "ShengChargePump.h"
#include "ShengChargeThermal.h"
#include "ShengChargePolicy.h"
#include "ShengPowerPolicy.h"
#include "ThermalProbe.h"
#include "ThermalPolicy.h"
}

extern "C" bool sheng_thermal_boost_snapshot(ShengThermalBoostSnapshot *out) __attribute__((weak_import));
extern "C" volatile uint32_t native_legacy_panel_off __attribute__((weak_import));
extern "C" volatile uint32_t sheng_gpu_busy_pm __attribute__((weak_import));
extern "C" {volatile int32_t sheng_battery_ac_connected = -1;}

extern "C" void sheng_touch_charger_changed(int) __attribute__((weak_import));
extern "C" void qcom_dwc3_vbus(int) __attribute__((weak_import));
// The USB-C owner (32779) shares this channel: QcomDwc3 asks what is on the cable over UCSI.
extern "C" uint32_t qcom_ucsi_start(uint8_t *) __attribute__((weak_import));
extern "C" uint32_t qcom_ucsi_receive(const uint8_t *, uint32_t, uint8_t *) __attribute__((weak_import));
extern "C" uint32_t qcom_ucsi_tick(uint8_t *) __attribute__((weak_import));
extern "C" bool qcom_ucsi_polling(void) __attribute__((weak_import));
extern "C" uint32_t qcom_ucsi_request_data_host(uint8_t *) __attribute__((weak_import));
extern "C" int qcom_ucsi_data_host(void) __attribute__((weak_import));
extern "C" bool qcom_ucsi_connection(uint32_t *, uint32_t *) __attribute__((weak_import));
// The Type-C Alt-Mode owner (32780) shares PMIC_RTR_ADSP_APPS when DisplayPort bring-up is enabled (dp=1).
extern "C" uint32_t sheng_dp_altmode_start(uint8_t *) __attribute__((weak_import));
extern "C" uint32_t sheng_dp_altmode_receive(const uint8_t *, uint32_t, uint8_t *) __attribute__((weak_import));
extern "C" bool sheng_dp_altmode_is_acked(void) __attribute__((weak_import));
extern "C" void sheng_dp_altmode_note_sent(uint32_t) __attribute__((weak_import));
extern "C" void sheng_dp_altmode_reset_link(void) __attribute__((weak_import));
extern "C" bool sheng_dp_is_active(void) __attribute__((weak_import));
extern "C" ShengAdspChannel *sheng_adsp_channel(const char *, uint32_t, uint32_t, int, const ShengAdspClient *, void *) __attribute__((weak_import));
extern "C" int sheng_adsp_send(ShengAdspChannel *, const void *, uint32_t) __attribute__((weak_import));
// [0] stage (1 class up, 2 channel registered, 3 channel up, 4 published; negative: the step that failed), [1] percent, [2] mV,
// [3] mA, [4] temperature (raw), [5] flags (bit 0 present, 1 external, 2 charging, 3 full, 4 notifications enabled), [6] refresh
// cycles, [7] answers, [8] timeouts | errors << 16, [9] notifications, [10] USB type (raw), [11] full mAh, [12] design mAh,
// [13] cycles, [14] messages dropped (ring full) | ignored << 16, [15] send refusals
extern "C" {extern volatile int32_t native_battery_stats[16];}
// The raw readings behind the values: [0] capacity property (hundredths of a percent), [1] gauge 1 remaining, [2] gauge 1 full, [3] gauge 2
// remaining, [4] gauge 2 full, [5] temperature property, [6] current property (uA, discharge positive), [7] valid field bits, [8] the field
// the last timeout skipped (-1 none)
extern "C" {volatile int32_t native_battery_raw[10];}
// The charger as the firmware reports it (-1 no reading): [0] USB online, [1] USB type, [2] adapter type, [3] the board's adapter type,
// [4] input current limit mA, [5] the most the port offers mA, [6] USB mV, [7] USB mA, [8] battery status, [9] charge type, [10] thermal
// level, [11] charge current mA, [12] adapter watts, [13] flags: bits 0..4 (cell1 auth, cell2 auth, PD auth, input suspend, smart_chg != 0)
// with valid bits 8..12, bits 16..23 charge_limit_pct, bit 24 smart_chg active, bit 25 faulted, bits 26..27 smart_chg_mode, bits 28..31
// BmSmartChg read-back low nibble; [14] limit sets | tries << 8 | port type << 16, [15] last limit result
extern "C" {volatile int32_t native_charger_stats[16];}
extern "C" {volatile int32_t native_charger_auth_stats[32];}
// Read-only PD/PPS/VDM probe values from the battery-manager refresh, independent of
// authentication state: [0] adapter SVID, [1] PDO2, [2] adapter ID, [3] APDO max,
// [4] PPS PTF, [5] gauge fast-charge, [6] VDM version, [7] VDM voltage,
// [8] VDM temperature, [9] power max, [10] PD verified, [11] fast-charge mode,
// [12] quick-charge type, [13] pump1 ok, [14] pump2 ok, [15] pump1 bus current,
// [16] pump2 bus current, [17] pump bus voltage, [18] pump battery voltage,
// [19] high valid mask (fields 32..63), [20] cycles, [21] responses, [22] errors, [23] timeouts.
extern "C" {volatile int32_t native_charger_probe_stats[24];}
extern "C" {volatile int32_t native_hvdcp_stats[18];}
extern "C" {int32_t sheng_charge_flow[7];}
// Board ADC thermistors shared with the system thermal manager:
// [0] valid mask, [1] battery_mC, [2] quiet, [3] cpu_adc, [4] wifi, [5] charger0, [6] usb.
extern "C" {volatile int32_t sheng_thermal_board_stats[8];}
// Cell/charge-controller telemetry:
// [0] flags (bit 0 enabled, 1 adc5 ready, 2 active, 3 safety fallback, 4 allow fast, 5 allow pump,
//            bits 8..11 temp_region, 12..15 thermal_level, 16..19 adc5 probe, 20..27 adc5 valid mask),
// [1] battery_mc, [2] usb_mc, [3] quiet_mc, [4] charger0_mc, [5] cell_fcc_ma, [6] protocol_fcc_ma,
// [7] thermal_level | (acked_level & 0xff) << 8 | (max_level & 0xff) << 16,
// [8] final_fcc_ma, [9] acked_fcc_ma, [10] thermal_sets, [11] fcc_sets,
// [12] thermal_result, [13] fcc_result, [14] adc5_faults, [15] charge_ticks,
// [16] reason_mask, [17] pump flags, [18] route/backoff/noeffect, [19] icl target uA,
// [20] official PID virtual_mc, [21] cpu NTC mc, [22] wifi NTC mc,
// [23] profile | fallback << 8 | jeita << 16 | usb_hot << 24 | write_due << 25.
extern "C" {volatile int32_t native_charge_thermal_stats[24];}

#define SHENG_BAT_DC __attribute__((section("__DATA_CONST,__const")))

namespace {
// The keyboard thread only writes atomics. This service and its event source live for the platform lifetime.
volatile int gKeyboardAttached = -1;
IOInterruptEventSource *volatile gKeyboardInbox;
constexpr uint32_t kChargePollMs = 2000u, kChargeIdlePollMs = 10000u, kHvdcpMonitorMs = 10000;
volatile uint32_t gPanReenablePending = 0;
constexpr uint32_t kRequestMs = 2000, kRefreshMs = 60000, kRefreshChgMs = 10000, kRefreshChgLowSocMs = 8000,
                   kRefreshChgOffMs = 20000, kSlowEvery = 10, kRing = 16, kMessage = 560,
                   kPanInitialDelayMs = 20, kPanRetryDelayMs = 1000,
                   kPanMaxAttempts = 5, kDpRoleSwapDelayMs = 1500, kDpRoleSwapRetryMs = 500,
                   kDpRoleSwapMaxRetries = 16;
constexpr uint64_t kSpmiCore = 0xc400000, kSpmiObs = 0xc440000, kSpmiChn = 0xc500000, kSpmiCnfg = 0xc42d000;
void adc5DelayUs(void *, uint32_t us) { IODelay(us); }
uint64_t chargeNowMs() {uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time(), &ns); return ns / 1000000;}
void chargeRandom(void *bytes, uint32_t count) {read_random(bytes, count);}
void chargeHmac(const uint8_t *key, uint32_t keyBytes, const uint8_t *message, uint32_t bytes, uint8_t digest[32]) {
    uint8_t pad[64], inner[32];
    SHA256_CTX sha;
    for (unsigned i = 0; i < sizeof pad; ++i) pad[i] = (i < keyBytes ? key[i] : 0) ^ 0x36;
    SHA256_Init(&sha); SHA256_Update(&sha, pad, sizeof pad); SHA256_Update(&sha, message, bytes); SHA256_Final(inner, &sha);
    for (unsigned i = 0; i < sizeof pad; ++i) pad[i] ^= 0x36 ^ 0x5c;
    SHA256_Init(&sha); SHA256_Update(&sha, pad, sizeof pad); SHA256_Update(&sha, inner, sizeof inner); SHA256_Final(digest, &sha);
    bzero(pad, sizeof pad); bzero(inner, sizeof inner); bzero(&sha, sizeof sha);
}
const ShengChargeCrypto kChargeCrypto = {chargeRandom, chargeHmac};
}

/* powerd enumerates AppleSmartBatteryPack services by their "ID" property and
 * reads BatteryData to build the IOPS BatteryPacks/BatteryHealth description.
 * The original AppleSmartBatteryManager is not loaded in this kernel. */
class AppleSmartBatteryPack : public IOService {
    OSDeclareDefaultStructors(AppleSmartBatteryPack)
};

class AppleSmartBatteryBank : public IOService {
    OSDeclareDefaultStructors(AppleSmartBatteryBank)
};

class ShengNvramController : public IONVRAMController {
    OSDeclareDefaultStructors(ShengNvramController)
    uint8_t *store = nullptr;
    IOByteCount storeSize = 0x10000;
public:
    virtual bool init() APPLE_KEXT_OVERRIDE;
    virtual void free() APPLE_KEXT_OVERRIDE;
    virtual IOReturn read(IOByteCount offset, UInt8 *buffer, IOByteCount length) APPLE_KEXT_OVERRIDE;
    virtual IOReturn write(IOByteCount offset, UInt8 *buffer, IOByteCount length) APPLE_KEXT_OVERRIDE;
    virtual IOReturn select(uint32_t bank) APPLE_KEXT_OVERRIDE;
    virtual IOReturn eraseBank() APPLE_KEXT_OVERRIDE;
    virtual void sync() APPLE_KEXT_OVERRIDE;
};

bool ShengNvramController::init() {
    if (!IONVRAMController::init()) return false;
    store = static_cast<uint8_t *>(IOMalloc(storeSize));
    if (!store) return false;
    bzero(store, storeSize);
    return true;
}

void ShengNvramController::free() {
    if (store) {
        IOFree(store, (vm_size_t)storeSize);
        store = nullptr;
    }
    IONVRAMController::free();
}

IOReturn ShengNvramController::read(IOByteCount offset, UInt8 *buffer, IOByteCount length) {
    if (!store || !buffer || offset > storeSize || length > storeSize - offset) return kIOReturnBadArgument;
    memcpy(buffer, store + offset, (size_t)length);
    return kIOReturnSuccess;
}

IOReturn ShengNvramController::write(IOByteCount offset, UInt8 *buffer, IOByteCount length) {
    if (!store || !buffer || offset > storeSize || length > storeSize - offset) return kIOReturnBadArgument;
    memcpy(store + offset, buffer, (size_t)length);
    return kIOReturnSuccess;
}

IOReturn ShengNvramController::select(uint32_t bank) {
    return bank == 0u ? kIOReturnSuccess : kIOReturnBadArgument;
}

IOReturn ShengNvramController::eraseBank() {
    if (!store) return kIOReturnNotReady;
    bzero(store, storeSize);
    return kIOReturnSuccess;
}

void ShengNvramController::sync() {
}

class ShengBattery : public IOPMPowerSource {
    OSDeclareDefaultStructors(ShengBattery)
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *request = nullptr, *refresh = nullptr;
    IOInterruptEventSource *inbox = nullptr;
    IOSimpleLock *ringLock = nullptr;
    struct {uint32_t length; uint8_t data[kMessage];} ring[kRing];
    uint32_t ringHead = 0, ringCount = 0;
    volatile uint32_t channelUp = 0, channelChanged = 0, channelLost = 0;
    bool wasUp = false, published = false;
    AppleSmartBatteryPack *batteryPack = nullptr;
    AppleSmartBatteryBank *batteryBank = nullptr;
    ShengNvramController *nvramController = nullptr;
    int lastExternal = -1;  // the external power last published, -1 before a first reading
    uint32_t refreshes = 0;
    ShengBattmgr bm;
    ShengChargeFlow flow{};
    ShengAcDebounce acDebounce;
    IOTimerEventSource *acDebounceTimer = nullptr;
    bool acDebounceArmed = false;
    bool serialPublished = false, lastChargeFaulted = false;
    uint8_t lastSmartChgMode = 0, lastSmartChgPct = 0;
    bool chargeThermalEnabled = true, adc5Probed = false, chargeThermalArmed = false, systemSleeping = false;
    uint8_t adc5ProbeCode = 0;
    IOMemoryMap *adc5ObsMap = nullptr, *adc5WrMap = nullptr;
    struct sheng_adc5_dev adc5Dev = {};
    struct sheng_adc5_board_therms lastBoardTherms = {};
    ShengChargeCellState chargeCell = {};
    ShengChargeControllerState chargeCtrl = {};
    ShengChargePumpState chargePump = {};
    ShengChargeThermal chargeThermalState = {};
    ShengCtOutput lastChargeThermalOut = {};
    ShengChargeCellInput lastCellInput = {};
    ShengChargeControllerOutput lastChargeOut = {};
    ShengChargePumpOutput lastPumpOut = {};
    IOPMDriverAssertionID chargeAssertion = 0;
    bool chargeFresh = true;
    uint64_t lastBoardReadMs = 0;
    uint64_t lastChargeThermalMs = 0;
    IOTimerEventSource *chargeThermalTimer = nullptr;
    uint64_t lastChargeTickMs = 0;
    uint32_t adc5FaultTotal = 0, chargeTicks = 0;
    uint8_t lastChargeLevel = 0xffu, lastChargeRoute = 0xffu;
    uint32_t lastChargeFccMa = 0xffffffffu, lastChargeReason = 0xffffffffu;
    uint8_t lastPumpFlags = 0xffu;
    uint8_t lastCtProfile = 0xffu, lastCtLevel = 0xffu, lastCtJeita = 0xffu;
    uint8_t lastCtUsbHot = 0xffu, lastCtFallback = 0xffu;
    uint32_t lastCtFccMa = 0xffffffffu;
    uint32_t appliedThermalFccUa = SHENG_CT_FCC_DEFAULT_UA;
    uint64_t lastThermalFccCommitMs = 0;
    bool thermalFccValid = false;
    ShengChargeAuth auth;
    bool chargeAuthEnabled = true;
    bool cableKnown = false, usbDisconnected = false;
    uint32_t cableGeneration = 0;
    IOTimerEventSource *authTimer = nullptr;
    uint32_t sdpLimit = 0;
    int bootVoltageMv = 0;
    ShengAdspChannel *channel = nullptr;
    IOTimerEventSource *ucsiTimer = nullptr;
    IOTimerEventSource *panTimer = nullptr;
    IOTimerEventSource *dpSwapTimer = nullptr;
    uint8_t ucsiOut[kMessage];
    // Cold-start UCSI settle policy and boot-cable authentication handoff.
    bool ucsiPending = false;
    ShengChargeUcsiPlan ucsiPlan = {};
    uint64_t channelUpMs = 0;
    bool panAcked = false;
    uint32_t panAttempts = 0;
    // PD-Source single-cable USB-C DP monitors attach as Power Sink + Data UFP (partner=DFP).
    // Without DR_Swap (SET_UOR DFP, leaving power role as Sink), some monitors never enter DP
    // Alt Mode. Enabled by default when DP PAN is active; override with dp-uor=0.
    bool dpSwapEnabled = true, dpSwapArmed = false;
    uint32_t dpSwapSentGen = 0, dpSwapRetries = 0;
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
    int rootAcSent = -1;    // the AC state last sent to IOPMrootDomain, -1 until first known reading
    IONotifier *sleepNotifier = nullptr;
    volatile uint32_t wakePending = 0, sleepPending = 0;

    static IOReturn sleepWake(void *target, void *, natural_t message, IOService *, void *, vm_size_t) {
        ShengBattery *self = static_cast<ShengBattery *>(target);
        if (!self || !self->inbox) return kIOReturnSuccess;
        if (message == kIOMessageSystemWillSleep) {
            __atomic_store_n(&self->sleepPending, 1u, __ATOMIC_RELEASE);
            self->inbox->interruptOccurred(nullptr, nullptr, 0);
        } else if (message == kIOMessageSystemHasPoweredOn) {
            __atomic_store_n(&self->wakePending, 1u, __ATOMIC_RELEASE);
            self->inbox->interruptOccurred(nullptr, nullptr, 0);
        }
        return kIOReturnSuccess;
    }
    void ensureSleepInterest() {
        if (!sleepNotifier && IOService::getPMRootDomain())
            // Kernel priority clients receive SystemWillSleep only for a real system
            // sleep, not for the Full -> DarkWake transition while charging stays active.
            sleepNotifier = registerPrioritySleepWakeInterest(&ShengBattery::sleepWake, this, nullptr);
    }
#endif

    bool observeCable() {
        uint32_t generation = 0, status = 0;
        if (!qcom_ucsi_connection || !qcom_ucsi_connection(&generation, &status)) return false;
        const uint64_t now = chargeNowMs();
        if (!cableKnown || generation != cableGeneration) {
            if (cableKnown) {
                sheng_battmgr_cable_changed(&bm);
                flow.reset();
            }
            const int shouldReconnect = sheng_charge_ucsi_should_reconnect(
                cableKnown ? 1 : 0, cableGeneration, generation, status, auth.online);
            cableKnown = true; cableGeneration = generation; usbDisconnected = false;
            if (shouldReconnect) {
                sheng_charge_auth_reconnect(&auth, now);
                authTimer->cancelTimeout();
            }
            sheng_battmgr_refresh(&bm, 1);
        }
        const int bm_online = ((bm.valid >> BmUsbOnline) & 1u) &&
                              bm.value[BmUsbOnline] != 0;
        const int connected = ((((status >> 19) & 1) && !usbDisconnected) || bm_online);
        const int pd_sink = ((status >> 16) & 7) == 3 && !((status >> 20) & 1);
        /* Accept either UCSI PD sink OR firmware RealType PD/DRP/PPS for MiPPS auth. */
        const int real_type = ((bm.valid >> BmRealType) & 1u) ? bm.value[BmRealType] : 0;
        const int xm_pd = ((bm.valid >> BmUsbOnline) & 1u) && bm.value[BmUsbOnline] != 0 &&
                          real_type >= 6 && real_type <= 8;
        const int hvdcp = ((bm.valid >> BmUsbOnline) & 1u) &&
                          bm.value[BmUsbOnline] != 0 && real_type == 0x84;
        const int auth_type = xm_pd ? real_type : (pd_sink ? 6 : (hvdcp ? 5 : 1));
        sheng_charge_auth_observe(&auth, connected, auth_type, now);
        scheduleDpRoleSwap(generation, status);
        return true;
    }

    bool isUsbDeviceEnumerated() {
        OSDictionary *match = IOService::serviceMatching("QcomDwc3Xdci");
        OSIterator *it = match ? IOService::getMatchingServices(match) : nullptr;
        bool enumerated = false;
        while (!enumerated && it) {
            OSObject *obj = it->getNextObject();
            if (!obj) break;
            IORegistryEntry *entry = OSDynamicCast(IORegistryEntry, obj);
            OSObject *prop = entry ? entry->copyProperty("CurrentState") : nullptr;
            OSDictionary *st = OSDynamicCast(OSDictionary, prop);
            if (st) {
                OSNumber *addr = OSDynamicCast(OSNumber, st->getObject("DeviceAddress"));
                OSBoolean *onBus = OSDynamicCast(OSBoolean, st->getObject("OnBus"));
                OSString *devState = OSDynamicCast(OSString, st->getObject("DeviceState"));
                if ((addr && addr->unsigned32BitValue() != 0u) ||
                    (onBus && onBus->isTrue()) ||
                    (devState && !devState->isEqualTo("Disconnected"))) {
                    enumerated = true;
                }
            }
            OSSafeReleaseNULL(prop);
        }
        OSSafeReleaseNULL(it);
        OSSafeReleaseNULL(match);
        return enumerated;
    }
    void scheduleDpRoleSwap(uint32_t gen, uint32_t status) {
        if (!dpSwapEnabled || !dpSwapTimer || !qcom_ucsi_request_data_host || !panAcked) return;
        const bool connected = ((status >> 19) & 1u) != 0u;
        const uint32_t opmode = (status >> 16) & 7u;
        const bool altmode = ((status >> 22) & 1u) != 0u;
        const uint32_t partner = (status >> 29) & 7u;
        const bool dpActive = (&sheng_dp_is_active && sheng_dp_is_active());
        if (!connected || opmode != 3u || altmode || partner != 1u || dpActive) {
            if (dpSwapArmed) {
                dpSwapTimer->cancelTimeout();
                dpSwapArmed = false;
            }
            return;
        }
        if (gen == dpSwapSentGen || dpSwapArmed) return;
        dpSwapArmed = true;
        dpSwapRetries = 0;
        dpSwapTimer->setTimeoutMS(kDpRoleSwapDelayMs);
    }
    static void dpSwapAction(OSObject *owner, IOTimerEventSource *sender) {
        ShengBattery *self = OSDynamicCast(ShengBattery, owner);
        if (!self) return;
        self->dpSwapArmed = false;
        if (!self->dpSwapEnabled || !self->wasUp || !self->panAcked ||
            !qcom_ucsi_connection || !qcom_ucsi_request_data_host) return;
        if (&sheng_dp_is_active && sheng_dp_is_active()) return;
        uint32_t gen = 0, status = 0;
        if (!qcom_ucsi_connection(&gen, &status)) return;
        const bool connected = ((status >> 19) & 1u) != 0u;
        const uint32_t opmode = (status >> 16) & 7u;
        const bool altmode = ((status >> 22) & 1u) != 0u;
        const uint32_t partner = (status >> 29) & 7u;
        if (!connected || opmode != 3u || altmode || partner != 1u || gen == self->dpSwapSentGen) return;
        if (self->isUsbDeviceEnumerated()) {
            self->dpSwapSentGen = gen;
            return;
        }
        // Let MiPPS charger auth run first so it owns SET_UOR(DFP) for Xiaomi adapters.
        if (self->auth.online && self->auth.enabled &&
            self->auth.state != ChargeIdle && self->auth.state != ChargeDone && self->auth.state != ChargeFailed) {
            if (self->dpSwapRetries < kDpRoleSwapMaxRetries) {
                self->dpSwapRetries++;
                self->dpSwapArmed = true;
                sender->setTimeoutMS(kDpRoleSwapRetryMs);
            }
            return;
        }
        const uint32_t n = qcom_ucsi_request_data_host(self->ucsiOut);
        if (n) {
            self->dpSwapSentGen = gen;
            self->ucsiSend(n);
            IOLog("sheng battery: pd partner=dfp with no usb host -> UCSI SET_UOR(DFP) for DP (gen=%u)\n", gen);
        } else if (self->dpSwapRetries < kDpRoleSwapMaxRetries) {
            self->dpSwapRetries++;
            self->dpSwapArmed = true;
            sender->setTimeoutMS(kDpRoleSwapRetryMs);
        }
    }

    void ucsiSend(uint32_t n) {
        if (n) sheng_adsp_send(channel, ucsiOut, n);
        if (qcom_ucsi_polling && qcom_ucsi_polling()) ucsiTimer->setTimeoutMS(20);
    }
    void maybeStartUcsi(bool firstCycleDone) {
        if (!wasUp || !ucsiPending || !qcom_ucsi_start) return;
        const uint32_t remaining = sheng_charge_ucsi_remaining_ms(
            &ucsiPlan, firstCycleDone ? 1 : 0, channelUpMs, chargeNowMs());
        if (remaining == 0) {
            ucsiPending = false;
            ucsiTimer->cancelTimeout();
            ucsiSend(qcom_ucsi_start(ucsiOut));
        } else {
            ucsiTimer->setTimeoutMS(remaining);
        }
    }
    static void ucsiTick(OSObject *owner, IOTimerEventSource *) {
        ShengBattery *self = OSDynamicCast(ShengBattery, owner);
        if (self && self->wasUp && self->ucsiPending) {
            self->ucsiPending = false;
            if (qcom_ucsi_start) self->ucsiSend(qcom_ucsi_start(self->ucsiOut));
            return;
        }
        if (self && self->wasUp && qcom_ucsi_tick) self->ucsiSend(qcom_ucsi_tick(self->ucsiOut));
    }
    static void panAction(OSObject *owner, IOTimerEventSource *sender) {
        ShengBattery *self = OSDynamicCast(ShengBattery, owner);
        if (!self || !self->wasUp || !self->channel || !sheng_dp_altmode_start) return;
        if (self->panAttempts > 0 && sheng_dp_altmode_is_acked && sheng_dp_altmode_is_acked()) {
            self->panAcked = true;
            uint32_t gen = 0, status = 0;
            if (qcom_ucsi_connection && qcom_ucsi_connection(&gen, &status)) self->scheduleDpRoleSwap(gen, status);
            return;
        }
        if (self->panAttempts >= kPanMaxAttempts) return;
        const uint32_t n = sheng_dp_altmode_start(self->ucsiOut);
        if (!n || n > kMessage) return;
        if (sheng_adsp_send(self->channel, self->ucsiOut, n) == 0) {
            const uint32_t retries = self->panAttempts;
            self->panAttempts++;
            if (sheng_dp_altmode_note_sent) sheng_dp_altmode_note_sent(retries);
            if (self->panAttempts < kPanMaxAttempts) sender->setTimeoutMS(kPanRetryDelayMs);
        } else {
            sender->setTimeoutMS(500);
        }
    }

    static void dspState(void *context, int up) {
        ShengBattery *self = static_cast<ShengBattery *>(context);
        if (!up) __atomic_store_n(&self->channelLost, 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&self->channelUp, up ? 1u : 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&self->channelChanged, 1u, __ATOMIC_RELEASE);
        self->inbox->interruptOccurred(nullptr, nullptr, 0);
    }
    static void dspReceive(void *context, const uint8_t *data, uint32_t length) {
        ShengBattery *self = static_cast<ShengBattery *>(context);
        IOSimpleLockLock(self->ringLock);
        if (self->ringCount < kRing && length <= kMessage) {
            auto &slot = self->ring[(self->ringHead + self->ringCount) % kRing];
            memcpy(slot.data, data, length);
            slot.length = length;
            self->ringCount++;
        } else {
            native_battery_stats[14] = native_battery_stats[14] + 1;
        }
        IOSimpleLockUnlock(self->ringLock);
        self->inbox->interruptOccurred(nullptr, nullptr, 0);
    }

    bool ucsiExplicitlyDisconnected() {
        uint32_t generation = 0, status = 0;
        if (!qcom_ucsi_connection || !qcom_ucsi_connection(&generation, &status)) return false;
        return ((status >> 19) & 1u) == 0;
    }

    static void acDebounceAction(OSObject *owner, IOTimerEventSource *) {
        ShengBattery *self = OSDynamicCast(ShengBattery, owner);
        if (!self) return;
        self->acDebounceArmed = false;
        if (self->wasUp && self->acDebounce.drop_pending) {
            sheng_battmgr_refresh(&self->bm, 0);
            self->pump();
        }
    }

    static bool mapSpmiWindow(IOMemoryMap **mapOut, volatile uint32_t **vaOut, uint64_t base, uint64_t size) {
        IODeviceMemory *mem = IODeviceMemory::withRange(base, size);
        IOMemoryMap *m = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        if (mem) mem->release();
        if (!m) return false;
        *mapOut = m;
        *vaOut = reinterpret_cast<volatile uint32_t *>(m->getVirtualAddress());
        return *vaOut != nullptr;
    }

    void ensureAdc5() {
        if (adc5Probed || !chargeThermalEnabled) return;
        adc5Probed = true;
        IOMemoryMap *coreMap = nullptr, *cnfgMap = nullptr;
        volatile uint32_t *coreVa = nullptr, *cnfgVa = nullptr;
        if (!mapSpmiWindow(&coreMap, &coreVa, kSpmiCore, 0x3000) ||
            !mapSpmiWindow(&cnfgMap, &cnfgVa, kSpmiCnfg, 0x4000)) {
            adc5ProbeCode = 6u;
            if (coreMap) coreMap->release();
            if (cnfgMap) cnfgMap->release();
            IOLog("sheng battery: adc5 spmi map failed, using battery temp fallback\n");
            return;
        }
        struct br_arbiter arb = { coreVa, cnfgVa, 0u };
        struct sheng_adc5_found found = {};
        const int findRc = sheng_adc5_find(&arb, &found);
        coreMap->release();
        cnfgMap->release();
        if (findRc != 0) {
            adc5ProbeCode = (uint8_t)findRc;
            IOLog("sheng battery: adc5 find rc=%d apid=%d owner=%d, using battery temp fallback\n",
                  findRc, found.apid, found.owner);
            return;
        }
        const uint64_t obsBytes = ((uint64_t)BR_OBS_APID_STRIDE * found.apids + 0xfffu) & ~0xfffu;
        volatile uint32_t *obsBase = nullptr, *wrBase = nullptr;
        if (!mapSpmiWindow(&adc5ObsMap, &obsBase, kSpmiObs, obsBytes) ||
            !mapSpmiWindow(&adc5WrMap, &wrBase, kSpmiChn + (uint64_t)BR_CHNL_APID_STRIDE * (uint32_t)found.apid,
                           BR_CHNL_APID_STRIDE)) {
            adc5ProbeCode = 6u;
            OSSafeReleaseNULL(adc5ObsMap);
            OSSafeReleaseNULL(adc5WrMap);
            IOLog("sheng battery: adc5 channel map failed, using battery temp fallback\n");
            return;
        }
        adc5Dev.obs_ch = obsBase + (BR_OBS_APID_STRIDE * (uint32_t)found.apid) / 4u;
        adc5Dev.wr_ch = wrBase;
        adc5Dev.apid = found.apid;
        adc5Dev.owner = found.owner;
        adc5Dev.ready = 0u;
        const int probeRc = sheng_adc5_probe(&adc5Dev);
        if (probeRc != 0) {
            adc5ProbeCode = 5u;
            adc5Dev.obs_ch = nullptr;
            adc5Dev.wr_ch = nullptr;
            OSSafeReleaseNULL(adc5ObsMap);
            OSSafeReleaseNULL(adc5WrMap);
            IOLog("sheng battery: adc5 probe rc=%d type=0x%x, using battery temp fallback\n",
                  probeRc, (unsigned)adc5Dev.perph_type);
            return;
        }
        adc5ProbeCode = 0u;
        IOLog("sheng battery: adc5 ready apid=%d owner=%d type=0x%x\n",
              adc5Dev.apid, adc5Dev.owner, (unsigned)adc5Dev.perph_type);
    }

    uint32_t refreshIntervalMs() const {
        if (lastExternal != 1) return kRefreshMs;
        const bool panelOff = (&native_legacy_panel_off &&
                               __atomic_load_n(&native_legacy_panel_off, __ATOMIC_ACQUIRE) != 0);
        if (panelOff) return kRefreshChgOffMs;
        ShengBatterySnapshot s;
        sheng_battmgr_snapshot(&bm, &s);
        if (s.charge_known && s.percent < 15) return kRefreshChgLowSocMs;
        return kRefreshChgMs;
    }

    void recordChargeThermalStats() {
        uint32_t flags = 0u;
        if (chargeThermalEnabled) flags |= 1u << 0;
        if (adc5Dev.ready) flags |= 1u << 1;
        if (lastChargeOut.route != SHENG_CHARGE_ROUTE_NONE) flags |= 1u << 2;
        if (lastChargeOut.safety_fallback) flags |= 1u << 3;
        if (lastChargeOut.allow_fast) flags |= 1u << 4;
        if (lastChargeOut.allow_pump) flags |= 1u << 5;
        flags |= ((uint32_t)lastChargeOut.temp_region & 0xfu) << 8;
        flags |= ((uint32_t)lastChargeOut.thermal_level & 0xfu) << 12;
        flags |= ((uint32_t)adc5ProbeCode & 0xfu) << 16;
        flags |= (lastBoardTherms.valid_mask & 0xffu) << 20;
        native_charge_thermal_stats[0] = (int32_t)flags;
        native_charge_thermal_stats[1] = (lastCellInput.flags & SHENG_CC_IN_BATT_TEMP)
                                             ? lastCellInput.battery_mc : -999999;
        native_charge_thermal_stats[2] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_USB)
                                             ? lastBoardTherms.usb_mc : -999999;
        native_charge_thermal_stats[3] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_QUIET)
                                             ? lastBoardTherms.quiet_mc : -999999;
        native_charge_thermal_stats[4] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_CHG0)
                                             ? lastBoardTherms.charger0_mc : -999999;
        native_charge_thermal_stats[5] = (int32_t)(lastChargeOut.cell_fcc_ua / 1000u);
        native_charge_thermal_stats[6] = (int32_t)(lastChargeOut.protocol_fcc_ua / 1000u);
        const uint32_t ackLvl = bm.thermal_acked >= 0 ? (uint32_t)bm.thermal_acked : 0xffu;
        const uint32_t maxLvl = sheng_battmgr_thermal_level_max(&bm);
        native_charge_thermal_stats[7] = (int32_t)((uint32_t)lastChargeOut.thermal_level |
                                                   ((ackLvl & 0xffu) << 8) | ((maxLvl & 0xffu) << 16));
        native_charge_thermal_stats[8] = (int32_t)(lastChargeOut.fcc_ua / 1000u);
        native_charge_thermal_stats[9] = (int32_t)(bm.fcc_acked / 1000u);
        native_charge_thermal_stats[10] = (int32_t)bm.thermal_sets;
        native_charge_thermal_stats[11] = (int32_t)bm.fcc_sets;
        native_charge_thermal_stats[12] = bm.thermal_result;
        native_charge_thermal_stats[13] = bm.fcc_result;
        native_charge_thermal_stats[14] = (int32_t)adc5FaultTotal;
        native_charge_thermal_stats[15] = (int32_t)chargeTicks;
        native_charge_thermal_stats[16] = (int32_t)lastChargeOut.reason_mask;
        uint32_t pumpFlags = 0u;
        if (lastChargeOut.allow_pump) pumpFlags |= 1u << 0;
        if (lastPumpOut.active) pumpFlags |= 1u << 1;
        if (lastPumpOut.verified_delivery) pumpFlags |= 1u << 2;
        if (chargeAssertion != 0u) pumpFlags |= 1u << 3;
        if (chargeFresh) pumpFlags |= 1u << 4;
        if (systemSleeping) pumpFlags |= 1u << 5;
        native_charge_thermal_stats[17] = (int32_t)pumpFlags;
        native_charge_thermal_stats[18] = (int32_t)((uint32_t)lastChargeOut.route |
            ((uint32_t)lastChargeOut.hvdcp_backoff << 8) |
            ((uint32_t)lastChargeOut.hvdcp_no_effect << 16));
        native_charge_thermal_stats[19] = (int32_t)lastChargeOut.icl_target_ua;
        native_charge_thermal_stats[20] = (int32_t)lastChargeThermalOut.virtual_mc;
        native_charge_thermal_stats[21] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_CPU)
                                             ? lastBoardTherms.cpu_mc : -999999;
        native_charge_thermal_stats[22] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_WIFI)
                                             ? lastBoardTherms.wifi_mc : -999999;
        native_charge_thermal_stats[23] = (int32_t)(
            (uint32_t)lastChargeThermalOut.profile |
            ((uint32_t)lastChargeThermalOut.sensor_fallback << 8) |
            ((uint32_t)lastChargeThermalOut.jeita_tier << 16) |
            ((uint32_t)lastChargeThermalOut.usb_hot << 24) |
            ((uint32_t)lastChargeThermalOut.write_due << 25) |
            (((uint32_t)lastChargeThermalOut.thermal_level & 0xfu) << 26));
    }

    void updateChargeThermalTimer(bool externalConnected) {
        if (!chargeThermalTimer) return;
        const bool shouldRun = wasUp && chargeThermalEnabled && !systemSleeping;
        if (shouldRun) {
            if (!chargeThermalArmed) {
                chargeThermalArmed = true;
                chargeThermalTimer->setTimeoutMS(
                    externalConnected ? kChargePollMs : kChargeIdlePollMs);
            }
        } else if (chargeThermalArmed) {
            chargeThermalArmed = false;
            chargeThermalTimer->cancelTimeout();
        }
    }

    void syncChargePowerAssertion(bool want) {
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
        IOPMrootDomain *root = IOService::getPMRootDomain();
        if (!root) return;
        if (want && chargeAssertion == 0u) {
            chargeAssertion = root->createPMAssertion(
                kIOPMDriverAssertionCPUBit, kIOPMDriverAssertionLevelOn,
                this, "org.unixnu.driver.ShengBattery.charging");
            if (chargeAssertion != 0u)
                IOLog("sheng battery: charge power assertion on\n");
        } else if (!want && chargeAssertion != 0u) {
            root->releasePMAssertion(chargeAssertion);
            chargeAssertion = 0u;
            IOLog("sheng battery: charge power assertion off\n");
        }
#else
        (void)want;
#endif
    }

    uint32_t chargePumpTelemetry(uint32_t *voltageMv, bool *known) const {
        const bool p1 = ((bm.valid >> BmHvPump1Bus) & 1u) && bm.value[BmHvPump1Bus] >= 0;
        const bool p2 = ((bm.valid >> BmHvPump2Bus) & 1u) && bm.value[BmHvPump2Bus] >= 0;
        const bool mv = ((bm.valid >> BmHvBusMv) & 1u) && bm.value[BmHvBusMv] >= 4000 &&
                        bm.value[BmHvBusMv] <= 20000;
        if (!p1 || !p2 || !mv || bm.value[BmHvPump1Bus] > 20000 ||
            bm.value[BmHvPump2Bus] > 20000) {
            if (known) *known = false;
            if (voltageMv) *voltageMv = 0u;
            return 0u;
        }
        if (known) *known = true;
        if (voltageMv) *voltageMv = (uint32_t)bm.value[BmHvBusMv];
        const uint32_t sum = (uint32_t)bm.value[BmHvPump1Bus] + (uint32_t)bm.value[BmHvPump2Bus];
        return sum > 20000u ? 20000u : sum;
    }

    void resetChargeThermalState() {
        sheng_ct_init(&chargeThermalState);
        lastChargeThermalOut = {};
        lastChargeThermalOut.virtual_mc = SHENG_CT_TEMP_NONE;
        lastChargeThermalOut.fcc_ua = SHENG_CT_FCC_DEFAULT_UA;
        lastChargeThermalMs = 0;
        appliedThermalFccUa = SHENG_CT_FCC_DEFAULT_UA;
        lastThermalFccCommitMs = 0;
        thermalFccValid = false;
    }

    void stepChargeControl(bool externalConnected, bool stepThermalPid) {
        if (!chargeThermalEnabled || !wasUp) return;
        const uint64_t now = chargeNowMs();
        ensureAdc5();
        if (adc5Dev.ready &&
            (lastBoardReadMs == 0 || (now >= lastBoardReadMs && now - lastBoardReadMs >= 1000u))) {
            sheng_adc5_read_board_therms(&adc5Dev, &adc5DelayUs, nullptr, &lastBoardTherms);
            lastBoardReadMs = now;
            adc5FaultTotal += lastBoardTherms.faults;
        } else if (!adc5Dev.ready) {
            lastBoardTherms = {};
        }
        sheng_thermal_board_stats[0] = (int32_t)lastBoardTherms.valid_mask;
        sheng_thermal_board_stats[1] = -999999;
        sheng_thermal_board_stats[2] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_QUIET)
                                            ? lastBoardTherms.quiet_mc : -999999;
        sheng_thermal_board_stats[3] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_CPU)
                                            ? lastBoardTherms.cpu_mc : -999999;
        sheng_thermal_board_stats[4] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_WIFI)
                                            ? lastBoardTherms.wifi_mc : -999999;
        sheng_thermal_board_stats[5] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_CHG0)
                                            ? lastBoardTherms.charger0_mc : -999999;
        sheng_thermal_board_stats[6] = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_USB)
                                            ? lastBoardTherms.usb_mc : -999999;
        ShengBatterySnapshot s;
        sheng_battmgr_snapshot(&bm, &s);
        sheng_thermal_board_stats[1] = s.temperature_valid
                                            ? (int32_t)s.temperature * 10 : -999999;
        if (!externalConnected) {
            sheng_charge_cell_init(&chargeCell);
            sheng_charge_controller_init(&chargeCtrl);
            sheng_charge_pump_init(&chargePump);
            resetChargeThermalState();
            lastCellInput = {};
            lastChargeOut = {};
            lastPumpOut = {};
            lastChargeTickMs = 0;
            syncChargePowerAssertion(false);
            recordChargeThermalStats();
            return;
        }

        ShengChargeCellInput cellIn = {};
        cellIn.battery_mc = s.temperature_valid ? (int32_t)s.temperature * 10 : SHENG_CC_TEMP_NONE;
        cellIn.usb_mc = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_USB)
                            ? lastBoardTherms.usb_mc : SHENG_CC_TEMP_NONE;
        cellIn.quiet_mc = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_QUIET)
                              ? lastBoardTherms.quiet_mc : SHENG_CC_TEMP_NONE;
        cellIn.charger0_mc = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_CHG0)
                                 ? lastBoardTherms.charger0_mc : SHENG_CC_TEMP_NONE;
        cellIn.battery_mv = s.voltage_mv;
        cellIn.current_ma = s.current_ma;
        cellIn.soc_pct = s.percent;
        cellIn.cycles = s.cycles > 0 ? (uint32_t)s.cycles : 0u;
        if (s.temperature_valid) cellIn.flags |= SHENG_CC_IN_BATT_TEMP;
        if (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_USB) cellIn.flags |= SHENG_CC_IN_USB_TEMP;
        if (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_QUIET) cellIn.flags |= SHENG_CC_IN_QUIET;
        if (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_CHG0) cellIn.flags |= SHENG_CC_IN_CHARGER0;
        if (s.voltage_mv > 2500 && s.voltage_mv < 5500) cellIn.flags |= SHENG_CC_IN_VOLTAGE;
        if (s.charge_known) cellIn.flags |= SHENG_CC_IN_SOC;
        if (s.cycles > 0) cellIn.flags |= SHENG_CC_IN_CYCLES;
        if (s.fully_charged) cellIn.flags |= SHENG_CC_IN_FULL;
        lastCellInput = cellIn;

        /* Official Xiaomi SIC/JEITA tables driven only by cell temperature
         * and the USB NTC.  The stock VIRTUAL-SENSOR formula also includes
         * CPU/Wi-Fi/quiet/charger0 NTCs; those track system heat and made the
         * PID pin at 7.3 A while the cell was only 31 C.  They still feed
         * ShengThermal and ShengChargeCell's hard NTC guards, but not the
         * charging PID.  The PID advances once per 2-second charge timer,
         * never again on each battery-manager publish. */
        ShengCtOutput ctOut = lastChargeThermalOut;
        if (stepThermalPid || lastChargeThermalMs == 0u) {
            ShengCtInput ctIn = {};
            ctIn.battery_mc = s.temperature_valid ? (int32_t)s.temperature * 10 : SHENG_CT_TEMP_NONE;
            ctIn.usb_mc = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_USB)
                              ? lastBoardTherms.usb_mc : SHENG_CT_TEMP_NONE;
            ctIn.board_valid = 0u;  /* board_valid=0 => official fallback to battery_mc */
            ctIn.usb_valid = (lastBoardTherms.valid_mask & SHENG_ADC5_BIT_USB) ? 1u : 0u;
            ctIn.external = 1u;
            ctIn.panel_off = (&native_legacy_panel_off &&
                              __atomic_load_n(&native_legacy_panel_off, __ATOMIC_ACQUIRE) != 0) ? 1u : 0u;
            ctIn.gpu_busy_pm = 0u;
            ctIn.dt_ms = (lastChargeThermalMs != 0u && now >= lastChargeThermalMs)
                             ? (uint32_t)((now - lastChargeThermalMs) > 60000u
                                              ? 60000u : (now - lastChargeThermalMs))
                             : SHENG_CT_POLL_MS;
            ctIn.max_level = sheng_battmgr_thermal_level_max(&bm);
            lastChargeThermalMs = now;
            sheng_ct_step(&chargeThermalState, &ctIn, &ctOut);
            lastChargeThermalOut = ctOut;
            const uint32_t ctFccMa = ctOut.fcc_ua / 1000u;
            if (ctOut.profile != lastCtProfile || ctOut.thermal_level != lastCtLevel ||
                ctFccMa != lastCtFccMa || ctOut.jeita_tier != lastCtJeita ||
                ctOut.usb_hot != lastCtUsbHot || ctOut.sensor_fallback != lastCtFallback) {
                lastCtProfile = ctOut.profile;
                lastCtLevel = ctOut.thermal_level;
                lastCtFccMa = ctFccMa;
                lastCtJeita = ctOut.jeita_tier;
                lastCtUsbHot = ctOut.usb_hot;
                lastCtFallback = ctOut.sensor_fallback;
                IOLog("sheng battery: charge-thermal prof=%u v=%d lvl=%u fcc=%umA jeita=%u fb=%u\n",
                      (unsigned)ctOut.profile, (int)ctOut.virtual_mc,
                      (unsigned)ctOut.thermal_level, (unsigned)ctFccMa,
                      (unsigned)ctOut.jeita_tier, (unsigned)ctOut.sensor_fallback);
            }
            /* A 2-second PID loop can otherwise issue a 200 mA FCC write on
             * every tick while it hunts around the target.  Commit normal
             * changes only after a 500 mA deadband and a 10 s hold-off; JEITA
             * and USB over-temperature are immediate.  SoC/voltage safety
             * still act directly through ShengChargeCell's final min(). */
            const uint32_t pidFcc = ctOut.fcc_ua;
            const uint32_t fccDiff = pidFcc >= appliedThermalFccUa
                                         ? pidFcc - appliedThermalFccUa
                                         : appliedThermalFccUa - pidFcc;
            const bool thermalSafety = ctOut.jeita_tier != 0u || ctOut.usb_hot != 0u;
            const bool commitDue =
                lastThermalFccCommitMs == 0u ||
                (now >= lastThermalFccCommitMs &&
                 now - lastThermalFccCommitMs >= 10000u);
            if (!thermalFccValid || thermalSafety ||
                (fccDiff >= 500000u && commitDue)) {
                appliedThermalFccUa = pidFcc;
                lastThermalFccCommitMs = now;
                thermalFccValid = true;
            }
        }

        ShengChargeControllerInput in = {};
        in.thermal_fcc_ua = appliedThermalFccUa;
        /* The official MONITOR-BAT level is derived for the synthetic skin
         * sensor and caps ADSP at 5 A by only 33 C cell temperature.  The
         * charging path uses the SIC/JEITA FCC curve and the independent
         * ShengChargeCell NTC guards instead; keep BATT_CHG_CTRL_LIM at its
         * unthrottled value unless a real safety guard raises it. */
        in.thermal_level = 0u;
        in.thermal_policy_present = 1u;
        const bool onlineValid = ((bm.valid >> BmUsbOnline) & 1u) != 0u;
        const bool online = onlineValid && bm.value[BmUsbOnline] != 0;
        const bool statusValid = ((bm.valid >> BmStatus) & 1u) != 0u;
        const bool charging = online && statusValid && bm.value[BmStatus] == 1;
        const bool suspendedValid = ((bm.valid >> BmInputSuspend) & 1u) != 0u;
        const bool suspended = suspendedValid && bm.value[BmInputSuspend] != 0;
        if (online) in.flags |= SHENG_CHARGE_FACT_USB_ONLINE;
        if (charging) in.flags |= SHENG_CHARGE_FACT_CHARGING;
        if (suspended) in.flags |= SHENG_CHARGE_FACT_SUSPENDED;
        if (((bm.valid >> BmPdVerified) & 1u) && bm.value[BmPdVerified] != 0)
            in.flags |= SHENG_CHARGE_FACT_PD_VERIFIED;
        if (auth.adapter_verified) in.flags |= SHENG_CHARGE_FACT_AUTH_VERIFIED;
        const bool p1okValid = ((bm.valid >> BmHvPump1Ok) & 1u) != 0u;
        const bool p2okValid = ((bm.valid >> BmHvPump2Ok) & 1u) != 0u;
        if (p1okValid && p2okValid) {
            in.flags |= SHENG_CHARGE_FACT_PUMP_KNOWN;
            if (bm.value[BmHvPump1Ok] != 0) in.flags |= SHENG_CHARGE_FACT_PUMP1_OK;
            if (bm.value[BmHvPump2Ok] != 0) in.flags |= SHENG_CHARGE_FACT_PUMP2_OK;
        }
        if (((bm.valid >> BmUsbLimit) & 1u) && bm.value[BmUsbLimit] >= 0) {
            in.flags |= SHENG_CHARGE_FACT_ICL_KNOWN;
            in.icl_current_ua = bm.value[BmUsbLimit];
        }
        if (((bm.valid >> BmUsbMax) & 1u) && bm.value[BmUsbMax] >= 0) {
            in.flags |= SHENG_CHARGE_FACT_ICL_MAX_KNOWN;
            in.icl_max_ua = bm.value[BmUsbMax];
        }
        if (((bm.valid >> BmUsbVoltage) & 1u) && bm.value[BmUsbVoltage] >= 0) {
            in.flags |= SHENG_CHARGE_FACT_VBUS_KNOWN;
            in.vbus_mv = bm.value[BmUsbVoltage] / 1000;
        }
        in.usb_adapter = ((bm.valid >> BmUsbAdapter) & 1u) ? bm.value[BmUsbAdapter] : 0;
        if (!in.usb_adapter && ((bm.valid >> BmUsbType) & 1u)) in.usb_adapter = bm.value[BmUsbType];
        in.usb_real_type = ((bm.valid >> BmRealType) & 1u) ? bm.value[BmRealType] : 0;
        in.icl_sets = bm.limit_sets;
        in.icl_result = bm.limit_result;
        in.icl_result_valid = bm.limit_sets > 0u || bm.limit_result != 0;
        in.icl_in_flight = bm.limit_in_flight ? 1u : 0u;
        in.sdp_limit_ua = sdpLimit;
        in.now_ms = now;
        if (chargeFresh) in.flags |= SHENG_CHARGE_FACT_FRESH;
        if (chargePump.verification_failed) in.flags |= SHENG_CHARGE_FACT_PUMP_UNVERIFIED;
        if (auth.gauge_verified == 3u) in.flags |= SHENG_CHARGE_FACT_GAUGE_VERIFIED;
        bool pumpKnown = false;
        uint32_t pumpVoltageMv = 0;
        in.pump_bus_current_ma = chargePumpTelemetry(&pumpVoltageMv, &pumpKnown);
        in.pump_bus_known = pumpKnown ? 1u : 0u;

        ShengChargeControllerOutput out = {};
        sheng_charge_controller_step(&chargeCell, &chargeCtrl, &cellIn, &in, &out);
        lastChargeOut = out;
        if (out.control_flags & SHENG_CHARGE_CONTROL_WRITE) {
            sheng_battmgr_set_thermal_level(&bm, (int)out.thermal_level);
            sheng_battmgr_set_fcc_ua(&bm, out.fcc_ua);
            if (out.icl_due)
                sheng_battmgr_set_input_limit(&bm, out.icl_port, out.icl_target_ua);
        }

        const bool highPowerRoute =
            out.route == SHENG_CHARGE_ROUTE_HVDCP ||
            out.route == SHENG_CHARGE_ROUTE_PD ||
            out.route == SHENG_CHARGE_ROUTE_PD_DRP ||
            out.route == SHENG_CHARGE_ROUTE_PPS ||
            out.route == SHENG_CHARGE_ROUTE_MIPPS;
        ShengChargePumpInput pumpIn = {};
        pumpIn.external = 1u;
        pumpIn.online = online ? 1u : 0u;
        pumpIn.charging = charging ? 1u : 0u;
        pumpIn.full = s.fully_charged ? 1u : 0u;
        pumpIn.controller_allow = out.allow_pump ? 1u : 0u;
        pumpIn.driver_usable = 1u;
        pumpIn.fresh = chargeFresh ? 1u : 0u;
        pumpIn.deep_sleep = systemSleeping ? 1u : 0u;
        pumpIn.high_power_route = highPowerRoute ? 1u : 0u;
        pumpIn.pump_bus_current_ma = in.pump_bus_current_ma;
        pumpIn.pump_bus_known = in.pump_bus_known;
        pumpIn.pump_bus_voltage_mv = pumpVoltageMv;
        pumpIn.pump_bus_voltage_known = pumpKnown ? 1u : 0u;
        pumpIn.route = out.route;
        pumpIn.now_ms = now;
        ShengChargePumpOutput pumpOut = {};
        sheng_charge_pump_step(&chargePump, &pumpIn, &pumpOut);
        lastPumpOut = pumpOut;
        syncChargePowerAssertion(pumpOut.request_cpu_assertion != 0u);

        const uint32_t fccMa = out.fcc_ua / 1000u;
        uint8_t pumpFlags = 0u;
        if (pumpOut.active) pumpFlags |= 1u << 0;
        if (pumpOut.verified_delivery) pumpFlags |= 1u << 1;
        if (pumpOut.request_cpu_assertion) pumpFlags |= 1u << 2;
        if (pumpOut.blocked_by_freshness) pumpFlags |= 1u << 3;
        if (out.route != lastChargeRoute || out.thermal_level != lastChargeLevel ||
            fccMa != lastChargeFccMa || out.reason_mask != lastChargeReason ||
            pumpFlags != lastPumpFlags) {
            lastChargeRoute = out.route;
            lastChargeLevel = out.thermal_level;
            lastChargeFccMa = fccMa;
            lastChargeReason = out.reason_mask;
            lastPumpFlags = pumpFlags;
            IOLog("sheng battery: charge route=%u lvl=%u fcc=%umA reason=%x pump=%x icl=%u%umA hv_backoff=%u\n",
                  (unsigned)out.route, (unsigned)out.thermal_level, (unsigned)fccMa,
                  (unsigned)out.reason_mask, (unsigned)pumpFlags,
                  (unsigned)(out.icl_target_ua / 1000u), (unsigned)(out.icl_target_ua % 1000u),
                  (unsigned)out.hvdcp_backoff);
        }
        chargeTicks++;
        lastChargeTickMs = now;
        recordChargeThermalStats();
    }

    static void chargeThermalAction(OSObject *owner, IOTimerEventSource *sender) {
        ShengBattery *self = OSDynamicCast(ShengBattery, owner);
        if (!self) return;
        self->chargeThermalArmed = false;
        if (!self->wasUp || !self->chargeThermalEnabled || self->systemSleeping)
            return;
        const bool external = self->lastExternal == 1;
        self->stepChargeControl(external, true);
        if (external) self->syncChargeLimit();
        self->pump();
        if (self->wasUp && !self->systemSleeping) {
            self->chargeThermalArmed = true;
            sender->setTimeoutMS(external ? kChargePollMs : kChargeIdlePollMs);
        }
    }

    void syncChargeLimit() {
        static const char kModeOff[] SHENG_BAT_DC = "off";
        static const char kModeNav[] SHENG_BAT_DC = "nav";
        static const char kModeGlobal[] SHENG_BAT_DC = "global";
        const uint32_t userLimit = sheng_power_read_charge_limit();
        uint32_t limit = userLimit;
        sheng_battmgr_set_charge_limit(&bm, limit);
        const uint8_t activeMode = bm.charge_suspended_by_us ? (bm.smart_chg_mode ? bm.smart_chg_mode : 1u) : 0u;
        const uint8_t activePct = bm.charge_suspended_by_us ? bm.smart_chg_applied_pct : 0u;
        const uint32_t rb = ((bm.valid >> BmSmartChg) & 1u) ? (uint32_t)bm.value[BmSmartChg] : 0xffffffffu;
        if (activeMode != lastSmartChgMode || activePct != lastSmartChgPct) {
            lastSmartChgMode = activeMode;
            lastSmartChgPct = activePct;
            const char *mode = activeMode == 2 ? kModeGlobal : activeMode == 1 ? kModeNav : kModeOff;
            IOLog("sheng battery: smart_chg %s %u%% rb=0x%x\n", mode, (unsigned)activePct, rb);
        }
        const bool faulted = bm.charge_limit_faulted != 0;
        if (faulted && !lastChargeFaulted) {
            IOLog("sheng battery: smart_chg %u%% fault res=%d rb=0x%x\n",
                  (unsigned)bm.charge_limit_pct, (int)bm.suspend_result, rb);
        }
        lastChargeFaulted = faulted;
    }

    void pump() {
        if (!wasUp) return;
        if (auth.pending || bm.in_flight || bm.limit_in_flight || bm.keyboard_in_flight >= 0 ||
            bm.suspend_in_flight >= 0 || bm.thermal_in_flight >= 0 || bm.fcc_in_flight != 0u) return;
        uint8_t out[SHENG_CHARGE_REQUEST_BYTES];
        uint32_t n = sheng_battmgr_next(&bm, out);
        if (!n) {
            if (auth.state == ChargeHostRole) {
                // While DP Alt-Mode is active (e.g. PD pass-through charging on a C-to-DP hub),
                // skip MiPPS DR_Swap so ADSP does not disrupt the active DisplayPort Alt-Mode session.
                if (&sheng_dp_is_active && sheng_dp_is_active()) {
                    auth.host_ready = -16;
                } else {
                    auth.host_ready = qcom_ucsi_data_host ? qcom_ucsi_data_host() : -95;
                    if (!auth.host_ready && qcom_ucsi_request_data_host) ucsiSend(qcom_ucsi_request_data_host(ucsiOut));
                }
            }
            const uint32_t authBefore = auth.state;
            n = sheng_charge_auth_next(&auth, chargeNowMs(), out);
            if (!n && authBefore != auth.state &&
                (auth.state == ChargeDone || auth.state == ChargeFailed)) {
                /* Refresh the slow fields immediately so Authentic/SlaveAuthentic
                 * and HVDCP mode telemetry reflect the completed handshake. */
                sheng_battmgr_refresh(&bm, 1);
            }
        }
        if (!n) {
            const uint32_t delay = sheng_charge_auth_wait_ms(&auth, chargeNowMs());
            if (delay) authTimer->setTimeoutMS(delay);
        }
        if (!n) return;
        if (sheng_adsp_send(channel, out, n)) native_battery_stats[15] = native_battery_stats[15] + 1;  // the timer skips the field
        request->setTimeoutMS(kRequestMs);
    }
    void number(const char *key, int64_t value, unsigned bits = 32) {
        const OSSymbol *symbol = OSSymbol::withCString(key);
        OSNumber *n = OSNumber::withNumber((unsigned long long)value, bits);
        if (symbol && n) setPSProperty(symbol, n);
        OSSafeReleaseNULL(n); OSSafeReleaseNULL(symbol);
    }
    void flag(const char *key, bool value) {
        const OSSymbol *symbol = OSSymbol::withCString(key);
        if (symbol) setPSProperty(symbol, value ? kOSBooleanTrue : kOSBooleanFalse);
        OSSafeReleaseNULL(symbol);
    }
    void string(const char *key, const char *value) {
        const OSSymbol *symbol = OSSymbol::withCString(key);
        OSString *str = OSString::withCString(value);
        if (symbol && str) setPSProperty(symbol, str);
        OSSafeReleaseNULL(str); OSSafeReleaseNULL(symbol);
    }
    static void dictNumber(OSDictionary *dict, const char *key, int64_t value, unsigned bits = 32) {
        OSNumber *n = OSNumber::withNumber((unsigned long long)value, bits);
        if (n) {dict->setObject(key, n); n->release();}
    }
    void recordFlow() {
        const auto valid = [this](unsigned field) {return ((bm.valid >> field) & 1u) != 0;};
        const bool online = valid(BmUsbOnline) && bm.value[BmUsbOnline] == 1;
        const bool usb = online && valid(BmUsbVoltage) && valid(BmUsbCurrent) &&
                         bm.value[BmUsbVoltage] > 0 && bm.value[BmUsbCurrent] >= 0;
        const int mw = usb ? ShengChargeFlow::inputMw(bm.value[BmUsbVoltage] / 1000, bm.value[BmUsbCurrent] / 1000) : -1;
        ShengBatterySnapshot snap;
        sheng_battmgr_snapshot(&bm, &snap);
        const int batteryMw = snap.voltage_mv > 0 ? ShengChargeFlow::signedMw(snap.voltage_mv, snap.current_ma) : -1;
        int pumpMw = -1;
        /* The HVDCP board fields are refreshed every battery cycle. Prefer
         * them over the one-shot authentication diagnostic snapshot, which can
         * still contain 0/0 from before the pump started. */
        if (valid(BmHvPump1Bus) && valid(BmHvPump2Bus) && valid(BmHvBusMv)) {
            const int p1 = bm.value[BmHvPump1Bus];
            const int p2 = bm.value[BmHvPump2Bus];
            const int vbus = bm.value[BmHvBusMv];
            if (p1 >= 0 && p2 >= 0 && vbus > 0 && p1 <= 20000 && p2 <= 20000)
                pumpMw = ShengChargeFlow::signedMw(vbus, p1 + p2);
        }
        const uint32_t authPumpMask = (1u << ChargePump1Current) | (1u << ChargePump2Current) |
                                      (1u << ChargePumpVoltage);
        if (pumpMw < 0 && (auth.diagnostic_valid & authPumpMask) == authPumpMask) {
            const int p1 = auth.diagnostic[ChargePump1Current];
            const int p2 = auth.diagnostic[ChargePump2Current];
            const int vbus = auth.diagnostic[ChargePumpVoltage];
            if (p1 >= 0 && p2 >= 0 && vbus > 0 && p1 <= 20000 && p2 <= 20000)
                pumpMw = ShengChargeFlow::signedMw(vbus, p1 + p2);
        }
        const bool pair = online && valid(BmGauge1Remaining) && valid(BmGauge2Remaining) &&
                          valid(BmGauge1Full) && valid(BmGauge2Full) &&
                          bm.value[BmGauge1Full] > 100000 && bm.value[BmGauge2Full] > 100000 &&
                          bm.value[BmGauge1Remaining] >= 0 && bm.value[BmGauge2Remaining] >= 0;
        const int mah = pair ? (int)(((int64_t)bm.value[BmGauge1Remaining] + bm.value[BmGauge2Remaining]) / 1000) : 0;
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(mach_continuous_time(), &ns);
        flow.update(ns / 1000000ull, pair, mah);
        // One writer, sysctl readers discard an observation if publication overlaps.
        __atomic_fetch_add(&sheng_charge_flow[0], 1, __ATOMIC_ACQ_REL);
        __atomic_store_n(&sheng_charge_flow[1], mw, __ATOMIC_RELAXED);
        __atomic_store_n(&sheng_charge_flow[2], batteryMw, __ATOMIC_RELAXED);
        __atomic_store_n(&sheng_charge_flow[3], pumpMw, __ATOMIC_RELAXED);
        __atomic_store_n(&sheng_charge_flow[4], flow.elapsed, __ATOMIC_RELAXED);
        __atomic_store_n(&sheng_charge_flow[5], flow.deltaMah, __ATOMIC_RELAXED);
        __atomic_store_n(&sheng_charge_flow[6], flow.samples, __ATOMIC_RELAXED);
        __atomic_fetch_add(&sheng_charge_flow[0], 1, __ATOMIC_RELEASE);
    }
    void recordRaw() {
        static const int fields[8] = {BmCapacity, BmGauge1Remaining, BmGauge1Full, BmGauge2Remaining, BmGauge2Full, BmTemperature, BmCurrent, -1};
        for (unsigned i = 0; i < 7; ++i) native_battery_raw[i] = (bm.valid >> fields[i]) & 1u ? bm.value[fields[i]] : -999999;
        native_battery_raw[7] = (int32_t)(bm.valid & 0xffffffffu);
        native_battery_raw[8] = bm.last_timeout;
        native_battery_raw[9] = (int32_t)(bm.valid >> 32);
        static const int charger[13] = {BmUsbOnline, BmUsbType, BmUsbAdapter, BmRealType, BmUsbLimit, BmUsbMax, BmUsbVoltage, BmUsbCurrent,
                                        BmStatus, BmChargeType, BmThermalLevel, BmChargeCurrent, BmPowerMax};
        static const int milli[13] = {0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 1, 0};
        if ((bm.valid >> BmUsbOnline) & 1u) {
            if (qcom_dwc3_vbus) qcom_dwc3_vbus(bm.value[BmUsbOnline]);
            if (sheng_touch_charger_changed) sheng_touch_charger_changed(bm.value[BmUsbOnline]);
        }
        for (unsigned i = 0; i < 13; ++i)
            native_charger_stats[i] = (bm.valid >> charger[i]) & 1u ? (milli[i] ? bm.value[charger[i]] / 1000 : bm.value[charger[i]]) : -1;
        static const int bits[5] = {BmAuthentic, BmSlaveAuthentic, BmPdVerified, BmInputSuspend, BmSmartChg};
        uint32_t flags = 0;
        for (unsigned i = 0; i < 5; ++i)
            if ((bm.valid >> bits[i]) & 1u)
                flags |= ((bm.value[bits[i]] != 0) ? (1u << i) : 0u) | (1u << (i + 8));
        flags |= ((uint32_t)bm.charge_limit_pct & 0xffu) << 16;
        if (bm.charge_suspended_by_us) flags |= 1u << 24;
        if (bm.charge_limit_faulted) flags |= 1u << 25;
        flags |= ((uint32_t)bm.smart_chg_mode & 0x3u) << 26;
        if ((bm.valid >> BmSmartChg) & 1u) flags |= ((uint32_t)bm.value[BmSmartChg] & 0xfu) << 28;
        native_charger_stats[13] = (int32_t)flags;
        native_charger_stats[14] = (int32_t)(bm.limit_sets | bm.limit_tries << 8 | (uint32_t)(bm.limit_port & 0xff) << 16);
        native_charger_stats[15] = bm.limit_result;
        // Read-only PD/PPS/VDM probe. Unlike charger-auth diagnostics, these fields are
        // refreshed for every attachment, even when authentication has not started.
        static const int probeFields[] = {
            BmAdapterSvid, BmPdo2, BmAdapterId, BmApdoMax, BmPpsPtf, BmGaugeFast,
            BmVdmVersion, BmVdmVoltage, BmVdmTemperature, BmPowerMax, BmPdVerified,
            BmHvFast, BmHvQuick, BmHvPump1Ok, BmHvPump2Ok, BmHvPump1Bus, BmHvPump2Bus,
            BmHvBusMv, BmHvBatteryMv,
        };
        static_assert(sizeof(probeFields) / sizeof(probeFields[0]) == 19, "charger probe layout");
        for (unsigned i = 0; i < 19; ++i)
            native_charger_probe_stats[i] = ((bm.valid >> probeFields[i]) & 1u) ? bm.value[probeFields[i]] : -1;
        native_charger_probe_stats[19] = (int32_t)(bm.valid >> 32);
        native_charger_probe_stats[20] = (int32_t)bm.cycles_done;
        native_charger_probe_stats[21] = (int32_t)bm.responses;
        native_charger_probe_stats[22] = (int32_t)bm.errors;
        native_charger_probe_stats[23] = (int32_t)bm.timeouts;
        // Keep the non-PD snapshot separate from MiPPS. Never turn an unread field into a zero.
        static const int hvFields[] = {
            BmAuthentic, BmSlaveAuthentic, BmHvMatch, BmHvFast, BmHvQuick,
            BmHvPump1Ok, BmHvPump2Ok, BmHvPump1Bus, BmHvPump2Bus, BmHvBusMv, BmHvBatteryMv,
        };
        static_assert(sizeof(hvFields) / sizeof(hvFields[0]) == 11, "HVDCP diagnostic layout");
        native_hvdcp_stats[0] = 0;
        if (native_charger_stats[0] == 1 &&
            (native_charger_stats[3] == 0x84 ||
             (native_charger_stats[3] >= 6 && native_charger_stats[3] <= 8))) {
            for (unsigned i = 0; i < 11; ++i)
                native_hvdcp_stats[1+i] = ((bm.valid >> hvFields[i]) & 1u) ? bm.value[hvFields[i]] : -1;
            native_hvdcp_stats[12] = (int32_t)bm.limit_sets;
            native_hvdcp_stats[13] = (int32_t)bm.limit_tries;
            native_hvdcp_stats[14] = (int32_t)bm.cycles_done;
            native_hvdcp_stats[15] = (int32_t)(bm.limit_baseline_ua / 1000u);
            native_hvdcp_stats[16] = bm.limit_backoff;
            native_hvdcp_stats[17] = bm.limit_reply_bytes;
            native_hvdcp_stats[0] = 1;
        }
    }
    OSDictionary *buildBatteryData(const ShengBatterySnapshot &s, int maxCapPct) {
        OSDictionary *bdata = OSDictionary::withCapacity(18);
        if (!bdata) return nullptr;
        if (s.cycles > 0 || (s.cycles == 0 && ((bm.valid >> BmCycles) & 1u)))
            dictNumber(bdata, "CycleCount", s.cycles);
        if (s.design_mah > 0) dictNumber(bdata, "DesignCapacity", s.design_mah);
        if (s.full_mah > 0) {
            dictNumber(bdata, "FullChargeCapacity", s.full_mah);
            dictNumber(bdata, "MaxCapacity", s.full_mah);
            dictNumber(bdata, "NominalChargeCapacity", s.full_mah);
            dictNumber(bdata, "AppleRawMaxCapacity", s.full_mah);
        }
        if (s.raw_mah > 0) dictNumber(bdata, "RemainingCapacity", s.raw_mah);
        if (maxCapPct > 0) dictNumber(bdata, "MaximumCapacityPercent", maxCapPct);
        dictNumber(bdata, "PermanentFailureStatus", 0);
        dictNumber(bdata, "StateOfCharge", s.percent);
        if (s.voltage_mv > 0) dictNumber(bdata, "Voltage", s.voltage_mv);
        dictNumber(bdata, "AverageCurrent", s.current_ma);
        dictNumber(bdata, "FullyCharged", s.fully_charged ? 1 : 0);
        dictNumber(bdata, "Flags", s.charging ? 0 : 0x0080);
        if (OSString *ser = OSString::withCString("SHENG-BAT-0001"))
            {bdata->setObject("Serial", ser); ser->release();}
        return bdata;
    }
    void publishBatteryPack(const ShengBatterySnapshot &s, int maxCapPct) {
        AppleSmartBatteryPack *pack = batteryPack;
        AppleSmartBatteryBank *bank = batteryBank;
        const bool freshPack = pack == nullptr;
        const bool freshBank = bank == nullptr;
        if (freshPack) {
            pack = OSTypeAlloc(AppleSmartBatteryPack);
            if (!pack) return;
            if (!pack->init() || !pack->attach(this)) {
                pack->release();
                return;
            }
            if (OSNumber *id = OSNumber::withNumber((unsigned long long)0, 32)) {
                pack->setProperty("ID", id);
                id->release();
            }
            if (OSNumber *count = OSNumber::withNumber((unsigned long long)1, 32)) {
                pack->setProperty("BankCount", count);
                count->release();
            }
        }
        if (freshBank) {
            bank = OSTypeAlloc(AppleSmartBatteryBank);
            if (!bank) {
                if (freshPack) {
                    pack->detach(this);
                    pack->release();
                }
                return;
            }
            if (!bank->init() || !bank->attach(pack)) {
                bank->release();
                if (freshPack) {
                    pack->detach(this);
                    pack->release();
                }
                return;
            }
            if (OSNumber *id = OSNumber::withNumber((unsigned long long)0, 32)) {
                bank->setProperty("ID", id);
                id->release();
            }
        }
        if (OSDictionary *bdata = buildBatteryData(s, maxCapPct)) {
            pack->setProperty("BatteryData", bdata);
            bank->setProperty("BatteryData", bdata);
            bdata->release();
        }
        const auto packNumber = [pack, bank](const char *key, int64_t value) {
            if (OSNumber *n = OSNumber::withNumber((unsigned long long)value, 32)) {
                pack->setProperty(key, n);
                bank->setProperty(key, n);
                n->release();
            }
        };
        if (s.full_mah > 0) {
            packNumber("AppleRawMaxCapacity", s.full_mah);
            packNumber("NominalChargeCapacity", s.full_mah);
        }
        if (s.design_mah > 0) packNumber("DesignCapacity", s.design_mah);
        packNumber("CycleCount", s.cycles);
        if (maxCapPct > 0) packNumber("MaximumCapacityPercent", maxCapPct);
        if (freshPack) {
            pack->registerService();
            batteryPack = pack;
        }
        if (freshBank) {
            bank->registerService();
            batteryBank = bank;
        }
    }
    void publish() {
        syncChargeLimit();
        ShengBatterySnapshot s;
        sheng_battmgr_snapshot(&bm, &s);
        int debouncedExternal = s.external;
        const int debounceState = sheng_battmgr_ac_debounce(
            &acDebounce, s.external_known, s.external,
            ucsiExplicitlyDisconnected() ? 1 : 0, chargeNowMs(), &debouncedExternal);
        const bool acPendingDrop = debounceState == BmAcDebouncePending;
        if (acPendingDrop) {
            if (!acDebounceArmed && acDebounceTimer) {
                acDebounceArmed = true;
                acDebounceTimer->setTimeoutMS(SHENG_AC_DEBOUNCE_STEP_MS);
            }
            s.external = debouncedExternal;
            if (s.external) {
                s.warn = 0;
                s.critical = 0;
            }
        } else if (acDebounceArmed && acDebounceTimer) {
            acDebounceArmed = false;
            acDebounceTimer->cancelTimeout();
        }
        setBatteryInstalled(s.present);
        if (s.external_known) {
            setExternalConnected(s.external);
            if (!acPendingDrop) setExternalChargeCapable(s.external && !s.charge_inhibited);
            // macOS powerd reads AppleRawExternalConnected to decide whether displayed capacity may rise while charging.
            flag("AppleRawExternalConnected", s.external);
            __atomic_store_n(&sheng_battery_ac_connected, s.external ? 1 : 0, __ATOMIC_RELEASE);
            if (sheng_power_policy_set_ac) {
                sheng_power_policy_set_ac(s.external ? 1 : 0);
            } else if (&sheng_pm_settings_mask) {
                if (s.external)
                    __atomic_fetch_or(&sheng_pm_settings_mask, (uint32_t)SHENG_PM_BIT_AC_CONNECTED, __ATOMIC_RELEASE);
                else
                    __atomic_fetch_and(&sheng_pm_settings_mask, ~(uint32_t)SHENG_PM_BIT_AC_CONNECTED, __ATOMIC_RELEASE);
            }
        }
        if (s.external_known && !acPendingDrop) {
            const bool isCharging = s.status_known ? s.charging : (s.external && s.percent < 100);
            setIsCharging(isCharging);
            if (s.status_known) flag("FullyCharged", s.fully_charged);
        }
        setAtWarnLevel(s.warn);
        setAtCriticalLevel(s.critical);
        setCurrentCapacity((unsigned)s.percent);
        setMaxCapacity(100);
        setVoltage((unsigned)(s.voltage_mv > 0 ? s.voltage_mv : 0));
        setAmperage(s.current_ma);
        if (s.cycles > 0 || (s.cycles == 0 && ((bm.valid >> BmCycles) & 1u)))
            setCycleCount((unsigned)s.cycles);
        const int tte = s.time_to_empty_min >= 0 ? s.time_to_empty_min : 0xffff;
        const int ttf = s.time_to_full_min >= 0 ? s.time_to_full_min : 0xffff;
        if (!acPendingDrop) {
            setTimeRemaining(s.charging ? ttf : tte);
            setAdapterInfo(s.external ? (s.adapter_watts > 0 ? s.adapter_watts : 1) : 0);
        }
        const int maxCapPct = s.max_capacity_percent > 0
                              ? s.max_capacity_percent
                              : sheng_battmgr_max_capacity_percent(s.full_mah, s.design_mah);
        if (!serialPublished) {
            if (const OSSymbol *ser = OSSymbol::withCString("SHENG-BAT-0001")) {
                setSerial(const_cast<OSSymbol *>(ser));
                ser->release();
                serialPublished = true;
            }
        }
        string(kIOPMPSBatteryHealthKey, s.health_good ? "Good" : "Check Battery");
        number("HealthConfidence", s.health_good ? kIOPMGoodValue : kIOPMPoorValue);
        number("PermanentFailureStatus", 0);
        number("InstantAmperage", s.current_ma);
        if (s.voltage_mv > 0) {
            if (bootVoltageMv <= 0) bootVoltageMv = s.voltage_mv;
            number("AppleRawBatteryVoltage", s.voltage_mv);
            number("BootVoltage", bootVoltageMv);
        }
        number("AvgTimeToEmpty", tte);
        number("AvgTimeToFull", ttf);
        number("BestAdapterIndex", s.external ? 0 : -1);
        clock_sec_t wallSecs = 0;
        clock_nsec_t wallNsecs = 0;
        clock_get_calendar_nanotime(&wallSecs, &wallNsecs);
        if (wallSecs > 0) number("UpdateTime", (int64_t)wallSecs, 64);
        if (s.temperature_valid) {
            number("Temperature", s.temperature);
            number("VirtualTemperature", s.temperature);
        }
        if (s.raw_mah > 0) number("AppleRawCurrentCapacity", s.raw_mah);
        if (s.full_mah > 0) {number("AppleRawMaxCapacity", s.full_mah); number("NominalChargeCapacity", s.full_mah);}
        if (s.design_mah > 0) number("DesignCapacity", s.design_mah);
        if (maxCapPct > 0) number("MaximumCapacityPercent", maxCapPct);
        if (OSDictionary *bdata = buildBatteryData(s, maxCapPct)) {
            const OSSymbol *key = OSSymbol::withCString("BatteryData");
            if (key) setPSProperty(key, bdata);
            OSSafeReleaseNULL(key);
            bdata->release();
        }
        if (!acPendingDrop) {
            static const char kChargerData[] SHENG_BAT_DC = "ChargerData";
            static const char kIsCharging[] SHENG_BAT_DC = "IsCharging";
            static const char kNotChargingReason[] SHENG_BAT_DC = "NotChargingReason";
            static const char kSlowChargingReason[] SHENG_BAT_DC = "SlowChargingReason";
            if (OSDictionary *cdata = OSDictionary::withCapacity(4)) {
                const auto putNum = [&](const char *k, uint32_t v) {
                    OSNumber *n = OSNumber::withNumber((unsigned long long)v, 32);
                    if (n) {cdata->setObject(k, n); n->release();}
                };
                const uint32_t notChargingReason = (!s.external || s.charging) ? 0u : (s.charge_inhibited ? 0x400000u : 0x1u);
                putNum(kIsCharging, s.charging ? 1u : 0u);
                putNum(kNotChargingReason, notChargingReason);
                putNum(kSlowChargingReason, 0u);
                const OSSymbol *key = OSSymbol::withCString(kChargerData);
                if (key) setPSProperty(key, cdata);
                OSSafeReleaseNULL(key);
                cdata->release();
            }
        }
        if (!acPendingDrop) {
            OSDictionary *adapter = OSDictionary::withCapacity(7);
            if (adapter) {
                dictNumber(adapter, kIOPMPSAdapterDetailsFamilyKey, s.adapter_family);
                if (s.external) {
                    dictNumber(adapter, kIOPMPSAdapterDetailsWattsKey, s.adapter_watts);
                    dictNumber(adapter, kIOPMPSAdapterDetailsVoltage, s.adapter_mv);
                    dictNumber(adapter, kIOPMPSAdapterDetailsAmperageKey, s.adapter_ma);
                    dictNumber(adapter, "AdapterPowerTier", sheng_battmgr_adapter_power_tier(s.adapter_watts));
                    if (OSString *desc = OSString::withCString(sheng_battmgr_adapter_description(s.adapter_family))) {
                        adapter->setObject(kIOPMPSAdapterDetailsDescriptionKey, desc);
                        desc->release();
                    }
                }
                const OSSymbol *key = OSSymbol::withCString(kIOPMPSAdapterDetailsKey);
                if (key) setPSProperty(key, adapter);
                OSSafeReleaseNULL(key);
                adapter->release();
            }
        }
        native_battery_stats[1] = s.percent; native_battery_stats[2] = s.voltage_mv; native_battery_stats[3] = s.current_ma;
        native_battery_stats[4] = s.temperature;
        native_battery_stats[5] = s.present | s.external << 1 | s.charging << 2 | s.fully_charged << 3 | bm.enabled << 4;
        native_battery_stats[10] = (bm.valid >> BmUsbType) & 1u ? bm.value[BmUsbType] : -1;
        native_battery_stats[11] = s.full_mah; native_battery_stats[12] = s.design_mah; native_battery_stats[13] = s.cycles;
        recordRaw();
        recordFlow();
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
        // Synchronize IOPMrootDomain::acAdaptorConnected on the very first known reading (even when booting on battery!)
        // and on every confirmed AC edge; otherwise XNU leaves acAdaptorConnected stuck true from boot.
        if (IOPMrootDomain *root = IOService::getPMRootDomain()) {
            if (sheng_battmgr_root_ac_sync(&rootAcSent, s.external_known, s.external, 1)) {
                constexpr UInt32 kAcNotify = kIOPMSetACAdaptorConnected;
                constexpr UInt32 kSetValue = kIOPMSetValue;
                root->receivePowerNotification(s.external ? (kAcNotify | kSetValue) : kAcNotify);
                IOLog("sheng battery: root domain AC state synced to %d\n", rootAcSent);
            }
        }
#endif
        const int change = sheng_battmgr_power_change(&lastExternal, s.external_known, s.external);
        if (chargeThermalEnabled && s.external_known) {
            const bool ext = s.external != 0;
            stepChargeControl(ext, false);
            syncChargeLimit();
            updateChargeThermalTimer(ext);
            if (change != BmPowerSame && refresh) refresh->setTimeoutMS(refreshIntervalMs());
        }
        (void)change;
        if (!published && !s.charge_known) return;  // no charge reading yet: 0 % would read as an empty battery
        if (!published) {
            // The properties are in place before anyone finds the service.
            published = true;
            registerService();
            native_battery_stats[0] = 4;
        }
        publishBatteryPack(s, maxCapPct);
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
        // Plugging or unplugging power counts as a user action (ShengBattmgr.h). powerd gets the request before the source change,
        // so the battery's shorter display sleep does not dim a display whose cable the user just moved.
        if (change != BmPowerSame) {
            const int wakeOnAc = sheng_power_bit_enabled(SHENG_PM_BIT_WAKE_ON_AC) ? 1 : 0;
            const int panelOff = (&native_legacy_panel_off &&
                                  __atomic_load_n(&native_legacy_panel_off, __ATOMIC_ACQUIRE) != 0) ? 1 : 0;
            if (sheng_battmgr_should_request_user_active(change, wakeOnAc, panelOff)) {
                if (IOPMrootDomain *root = IOService::getPMRootDomain())
                    root->requestUserActive(this, change == BmPowerConnected ? "sheng power connected" : "sheng power disconnected");
                IOLog("sheng battery: power %s, user activity requested\n", change == BmPowerConnected ? "connected" : "disconnected");
            } else {
                IOLog("sheng battery: power %s, wake-on-ac disabled while panel off\n", change == BmPowerConnected ? "connected" : "disconnected");
            }
        }
#endif
        updateStatus();
    }
    void counters() {
        native_battery_stats[6] = (int32_t)bm.cycles_done;
        native_battery_stats[7] = (int32_t)bm.responses;
        native_battery_stats[8] = (int32_t)(bm.timeouts | bm.errors << 16);
        native_battery_stats[9] = (int32_t)bm.notifications;
        native_battery_stats[14] = (native_battery_stats[14] & 0xffff) | (int32_t)(bm.ignored << 16);
        native_charger_auth_stats[0] = (int32_t)auth.state;
        native_charger_auth_stats[1] = (int32_t)auth.generation;
        native_charger_auth_stats[2] = auth.result; native_charger_auth_stats[3] = auth.last_result;
        native_charger_auth_stats[4] = (int32_t)auth.gauge_verified; native_charger_auth_stats[5] = (int32_t)auth.adapter_verified;
        native_charger_auth_stats[6] = auth.pending ? (int32_t)(auth.opcode | auth.property << 8) : 0;
        native_charger_auth_stats[7] = (int32_t)auth.reads; native_charger_auth_stats[8] = (int32_t)auth.writes;
        native_charger_auth_stats[9] = (int32_t)auth.errors; native_charger_auth_stats[10] = (int32_t)auth.timeouts;
        native_charger_auth_stats[11] = (int32_t)auth.retries; native_charger_auth_stats[12] = auth.host_ready;
        native_charger_auth_stats[13] = (int32_t)auth.diagnostic_valid;
        for (unsigned i = 0; i < ChargeDiagnosticCount; ++i)
            native_charger_auth_stats[14+i] = (auth.diagnostic_valid >> i) & 1 ? auth.diagnostic[i] : -1;
        recordChargeThermalStats();
    }
    void handle(int result) {
        if (result == BmCycleDone) {
            chargeFresh = true;
            publish();
            maybeStartUcsi(true);
            if (!observeCable() && (bm.valid >> BmUsbOnline) & 1) {
                int type = (bm.valid >> BmUsbAdapter) & 1 ? bm.value[BmUsbAdapter] : 0;
                if (!type && (bm.valid >> BmUsbType) & 1) type = bm.value[BmUsbType];
                if (type < 6 && (bm.valid >> BmRealType) & 1) {
                    const int real = bm.value[BmRealType];
                    if (real == 0x84) type = 5;
                    else if (real >= 6 && real <= 8) type = real;
                }
                if (type <= 0) type = 1;
                sheng_charge_auth_observe(&auth, bm.value[BmUsbOnline], type, chargeNowMs());
            }
        }
        pump();
        counters();
    }

    static void inboxAction(OSObject *owner, IOInterruptEventSource *, int) {
        ShengBattery *self = OSDynamicCast(ShengBattery, owner);
        if (!self || !self->channel) return;
        if (__atomic_exchange_n(&self->channelChanged, 0u, __ATOMIC_ACQ_REL)) {
            const bool up = __atomic_load_n(&self->channelUp, __ATOMIC_ACQUIRE) != 0;
            // A down/up pair may coalesce into one event. Remember the loss so the latest cover state is always replayed.
            if (__atomic_exchange_n(&self->channelLost, 0u, __ATOMIC_ACQ_REL)) {
                self->request->cancelTimeout();
                self->authTimer->cancelTimeout();
                if (self->ucsiTimer) self->ucsiTimer->cancelTimeout();
                if (self->panTimer) self->panTimer->cancelTimeout();
                if (self->dpSwapTimer) self->dpSwapTimer->cancelTimeout();
                self->ucsiPending = false;
                self->panAcked = false;
                self->panAttempts = 0;
                self->dpSwapArmed = false;
                self->dpSwapSentGen = 0;
                self->dpSwapRetries = 0;
                if (sheng_dp_altmode_reset_link) sheng_dp_altmode_reset_link();
                if (self->acDebounceTimer) self->acDebounceTimer->cancelTimeout();
                self->acDebounceArmed = false;
                if (self->chargeThermalTimer) self->chargeThermalTimer->cancelTimeout();
                self->chargeThermalArmed = false;
                self->lastChargeTickMs = 0;
                sheng_charge_cell_init(&self->chargeCell);
                sheng_charge_controller_init(&self->chargeCtrl);
                sheng_charge_pump_init(&self->chargePump);
                self->resetChargeThermalState();
                self->chargeFresh = false;
                self->syncChargePowerAssertion(false);
                self->acDebounce.drop_pending = 0; self->acDebounce.confirms = 0;
                self->lastSmartChgMode = self->lastSmartChgPct = 0;
                self->lastChargeFaulted = false;
                sheng_battmgr_init(&self->bm);
                sheng_charge_auth_init(&self->auth, self->chargeAuthEnabled ? &kChargeCrypto : nullptr);
                self->cableKnown = self->usbDisconnected = false;
                self->bm.sdp_limit_ua = self->sdpLimit;
                self->wasUp = false;
            }
            const bool before = self->wasUp;
            self->wasUp = up;
            if (up && !before) {
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
                self->ensureSleepInterest();
#endif
                const int attached = __atomic_load_n(&gKeyboardAttached, __ATOMIC_ACQUIRE);
                if (attached >= 0) sheng_battmgr_keyboard(&self->bm, attached);
                self->syncChargeLimit();
                native_battery_stats[0] = self->published ? 4 : 3;
                uint8_t enable[SHENG_BATTMGR_ENABLE_BYTES];
                sheng_adsp_send(self->channel, enable, sheng_battmgr_enable_request(enable));
                self->channelUpMs = chargeNowMs();
                if (sheng_dp_altmode_start && self->panTimer) {
                    self->panAcked = false;
                    self->panAttempts = 0;
                    self->panTimer->setTimeoutMS(kPanInitialDelayMs);
                }
                if (qcom_ucsi_start && self->ucsiPlan.timer_ms) {
                    self->ucsiPending = true;
                    self->ucsiTimer->setTimeoutMS(self->ucsiPlan.timer_ms);
                }
                else if (qcom_ucsi_start) self->ucsiSend(qcom_ucsi_start(self->ucsiOut));
                sheng_battmgr_refresh(&self->bm, 1);
                self->pump();
                self->refresh->setTimeoutMS(kRefreshMs);
            }
            if (!up && before) {
                self->request->cancelTimeout(); self->authTimer->cancelTimeout();
                if (self->ucsiTimer) self->ucsiTimer->cancelTimeout();
                if (self->panTimer) self->panTimer->cancelTimeout();
                if (self->dpSwapTimer) self->dpSwapTimer->cancelTimeout();
                self->ucsiPending = false;
                self->panAcked = false;
                self->panAttempts = 0;
                self->dpSwapArmed = false;
                self->dpSwapSentGen = 0;
                self->dpSwapRetries = 0;
                if (sheng_dp_altmode_reset_link) sheng_dp_altmode_reset_link();
                if (self->acDebounceTimer) self->acDebounceTimer->cancelTimeout();
                self->acDebounceArmed = false;
                if (self->chargeThermalTimer) self->chargeThermalTimer->cancelTimeout();
                self->chargeThermalArmed = false;
                self->lastChargeTickMs = 0;
                sheng_charge_cell_init(&self->chargeCell);
                sheng_charge_controller_init(&self->chargeCtrl);
                sheng_charge_pump_init(&self->chargePump);
                self->resetChargeThermalState();
                self->chargeFresh = false;
                self->syncChargePowerAssertion(false);
                self->acDebounce.drop_pending = 0; self->acDebounce.confirms = 0;
                self->lastSmartChgMode = self->lastSmartChgPct = 0;
                self->lastChargeFaulted = false;
                sheng_battmgr_init(&self->bm); self->bm.sdp_limit_ua = self->sdpLimit;
                sheng_charge_auth_init(&self->auth, self->chargeAuthEnabled ? &kChargeCrypto : nullptr);
                self->cableKnown = self->usbDisconnected = false;
            }
        }
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
        if (__atomic_exchange_n(&self->sleepPending, 0u, __ATOMIC_ACQ_REL)) {
            self->systemSleeping = true;
            self->chargeFresh = false;
            self->syncChargePowerAssertion(false);
            self->updateChargeThermalTimer(false);
        }
        if (__atomic_exchange_n(&self->wakePending, 0u, __ATOMIC_ACQ_REL)) {
            self->systemSleeping = false;
            self->chargeFresh = false;
            self->lastChargeTickMs = 0;
            sheng_charge_controller_init(&self->chargeCtrl);
            sheng_charge_pump_init(&self->chargePump);
            self->resetChargeThermalState();
            self->syncChargePowerAssertion(false);
            if (self->wasUp) {
                if (self->auth.state == ChargeDone || self->auth.state == ChargeFailed)
                    self->auth.due_ms = chargeNowMs();
                if (sheng_dp_altmode_start && self->panTimer && !self->panAcked) {
                    self->panAttempts = 0;
                    self->panTimer->setTimeoutMS(kPanInitialDelayMs);
                }
                self->syncChargeLimit();
                sheng_battmgr_refresh(&self->bm, 1);
                self->observeCable();
                self->updateChargeThermalTimer(self->lastExternal == 1);
                self->pump();
                self->refresh->setTimeoutMS(self->refreshIntervalMs());
            }
        }
#endif
        if (__atomic_exchange_n(&gPanReenablePending, 0u, __ATOMIC_ACQ_REL)) {
            if (self->wasUp && sheng_dp_altmode_start && self->panTimer) {
                self->panAcked = false;
                self->panAttempts = 0;
                self->dpSwapSentGen = 0;
                self->dpSwapRetries = 0;
                self->panTimer->setTimeoutMS(20);
            }
        }
        const int attached = __atomic_load_n(&gKeyboardAttached, __ATOMIC_ACQUIRE);
        if (self->wasUp) {
            if (attached >= 0) sheng_battmgr_keyboard(&self->bm, attached);
            self->syncChargeLimit();
            self->pump();
        }
        for (;;) {
            uint8_t data[kMessage];
            uint32_t length = 0;
            IOSimpleLockLock(self->ringLock);
            if (self->ringCount) {
                auto &slot = self->ring[self->ringHead];
                length = slot.length;
                memcpy(data, slot.data, length);
                self->ringHead = (self->ringHead + 1) % kRing;
                self->ringCount--;
            }
            IOSimpleLockUnlock(self->ringLock);
            if (!length) break;
            if (qcom_ucsi_receive && length >= 4 && (data[0] | data[1] << 8 | data[2] << 16 | (uint32_t)data[3] << 24) == 32779u) {
                self->ucsiSend(qcom_ucsi_receive(data, length, self->ucsiOut));
                self->observeCable();
                self->pump();
                continue;
            }
            if (sheng_dp_altmode_receive && length >= 4 &&
                ((uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24)) == 32780u) {
                const uint32_t reply = sheng_dp_altmode_receive(data, length, self->ucsiOut);
                if (sheng_dp_altmode_is_acked && sheng_dp_altmode_is_acked()) {
                    self->panAcked = true;
                    if (self->panTimer) self->panTimer->cancelTimeout();
                    uint32_t gen = 0, status = 0;
                    if (qcom_ucsi_connection && qcom_ucsi_connection(&gen, &status)) self->scheduleDpRoleSwap(gen, status);
                }
                if (reply && reply <= kMessage && self->channel)
                    sheng_adsp_send(self->channel, self->ucsiOut, reply);
                continue;
            }
            if (sheng_charge_auth_receive(&self->auth, data, length, chargeNowMs())) {
                self->request->cancelTimeout();
                if (self->auth.state == ChargeDiagnostics && !self->auth.diagnostic_cursor)
                    sheng_battmgr_refresh(&self->bm, 1);
                self->handle(BmAnswer);
                continue;
            }
            const bool onlineReply = self->bm.in_flight && self->bm.cursor == BmUsbOnline;
            const int result = sheng_battmgr_receive(&self->bm, data, length);
            if (onlineReply && (result == BmAnswer || result == BmCycleDone) && (self->bm.valid >> BmUsbOnline) & 1) {
                self->usbDisconnected = self->bm.value[BmUsbOnline] == 0;
                if (self->usbDisconnected) {
                    sheng_charge_auth_observe(&self->auth, 0, 0, chargeNowMs());
                    self->authTimer->cancelTimeout();
                }
            }
            if (result == BmAnswer || result == BmCycleDone) self->request->cancelTimeout();
            self->handle(result);
        }
    }
    static void requestAction(OSObject *owner, IOTimerEventSource *) {
        ShengBattery *self = OSDynamicCast(ShengBattery, owner);
        if (!self || !self->wasUp) return;
        if (self->auth.pending) {
            sheng_charge_auth_timeout(&self->auth, chargeNowMs()); self->handle(BmAnswer); return;
        }
        const uint32_t before = self->bm.cycles_done;
        sheng_battmgr_timeout(&self->bm);
        self->handle(self->bm.cycles_done != before ? BmCycleDone : BmAnswer);
    }
    static void refreshAction(OSObject *owner, IOTimerEventSource *sender) {
        ShengBattery *self = OSDynamicCast(ShengBattery, owner);
        if (!self || !self->wasUp) return;
        self->syncChargeLimit();
        sheng_battmgr_refresh(&self->bm, ++self->refreshes % kSlowEvery == 0);
        self->handle(BmAnswer);
        const bool hvdcpRaised = self->lastChargeOut.route == SHENG_CHARGE_ROUTE_HVDCP &&
                                 self->lastChargeOut.allow_input_boost &&
                                 !self->lastChargeOut.hvdcp_backoff;
        const uint32_t interval = self->refreshIntervalMs();
        sender->setTimeoutMS(hvdcpRaised && interval > kHvdcpMonitorMs ? kHvdcpMonitorMs : interval);
    }
    static void authAction(OSObject *owner, IOTimerEventSource *) {
        ShengBattery *self = OSDynamicCast(ShengBattery, owner);
        if (self && self->wasUp) self->handle(BmAnswer);
    }

public:
    bool startBattery() {
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
        if (!nvramController) {
            nvramController = OSTypeAlloc(ShengNvramController);
            if (nvramController && nvramController->init() &&
                nvramController->attach(IOService::getPlatform())) {
                nvramController->registerService();
            } else if (nvramController) {
                nvramController->release();
                nvramController = nullptr;
            }
        }
#endif
        sheng_battmgr_init(&bm);
        sheng_battmgr_ac_debounce_init(&acDebounce);
        sheng_charge_cell_init(&chargeCell);
        sheng_charge_controller_init(&chargeCtrl);
        sheng_charge_pump_init(&chargePump);
        resetChargeThermalState();
        chargeFresh = false;
        uint32_t authentication = 1;
        PE_parse_boot_argn("charge-auth", &authentication, sizeof authentication);
        chargeAuthEnabled = authentication != 0;
        static const char kArgChargeThermal[] SHENG_BAT_DC = "charge-thermal";
        uint32_t chargeThermalArg = 1;
        PE_parse_boot_argn(kArgChargeThermal, &chargeThermalArg, sizeof chargeThermalArg);
        chargeThermalEnabled = chargeThermalArg != 0;
        sheng_charge_auth_init(&auth, chargeAuthEnabled ? &kChargeCrypto : nullptr);
        uint32_t ma = 0;
        if (PE_parse_boot_argn("usb-sdp-ma", &ma, sizeof ma)) bm.sdp_limit_ua = ma > 3000 ? 3000000u : ma * 1000u;
        sdpLimit = bm.sdp_limit_ua;
        uint32_t delay = 0;
        const bool explicitDelay = PE_parse_boot_argn("ucsi-delay", &delay, sizeof delay);
        sheng_charge_ucsi_plan_init(&ucsiPlan, explicitDelay ? 1 : 0, delay);
        static const char kArgDpUor[] SHENG_BAT_DC = "dp-uor";
        uint32_t dpUor = 1;
        PE_parse_boot_argn(kArgDpUor, &dpUor, sizeof dpUor);
        dpSwapEnabled = dpUor != 0;
        loop = IOWorkLoop::workLoop();
        ringLock = IOSimpleLockAlloc();
        inbox = IOInterruptEventSource::interruptEventSource(this, &ShengBattery::inboxAction);
        request = IOTimerEventSource::timerEventSource(this, &ShengBattery::requestAction);
        refresh = IOTimerEventSource::timerEventSource(this, &ShengBattery::refreshAction);
        ucsiTimer = IOTimerEventSource::timerEventSource(this, &ShengBattery::ucsiTick);
        panTimer = IOTimerEventSource::timerEventSource(this, &ShengBattery::panAction);
        dpSwapTimer = IOTimerEventSource::timerEventSource(this, &ShengBattery::dpSwapAction);
        authTimer = IOTimerEventSource::timerEventSource(this, &ShengBattery::authAction);
        acDebounceTimer = IOTimerEventSource::timerEventSource(this, &ShengBattery::acDebounceAction);
        chargeThermalTimer = IOTimerEventSource::timerEventSource(this, &ShengBattery::chargeThermalAction);
        if (!loop || !ringLock || !inbox || !request || !refresh || !ucsiTimer || !panTimer || !dpSwapTimer || !authTimer ||
            !acDebounceTimer || !chargeThermalTimer ||
            loop->addEventSource(inbox) != kIOReturnSuccess ||
            loop->addEventSource(request) != kIOReturnSuccess || loop->addEventSource(refresh) != kIOReturnSuccess ||
            loop->addEventSource(ucsiTimer) != kIOReturnSuccess || loop->addEventSource(panTimer) != kIOReturnSuccess ||
            loop->addEventSource(dpSwapTimer) != kIOReturnSuccess ||
            loop->addEventSource(authTimer) != kIOReturnSuccess ||
            loop->addEventSource(acDebounceTimer) != kIOReturnSuccess ||
            loop->addEventSource(chargeThermalTimer) != kIOReturnSuccess)
            return false;
        native_battery_stats[0] = 1;
        const ShengAdspClient client = {&ShengBattery::dspState, &ShengBattery::dspReceive};
        channel = sheng_adsp_channel ? sheng_adsp_channel("PMIC_RTR_ADSP_APPS", 1024, 4, 0, &client, this) : nullptr;
        if (!channel) return false;
        native_battery_stats[0] = 2;
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
        ensureSleepInterest();
#endif
        __atomic_store_n(&gKeyboardInbox, inbox, __ATOMIC_RELEASE);
        inbox->interruptOccurred(nullptr, nullptr, 0);  // replay a cover state received before this service started
        return true;
    }
};
OSDefineMetaClassAndStructors(AppleSmartBatteryPack, IOService)
OSDefineMetaClassAndStructors(AppleSmartBatteryBank, IOService)
OSDefineMetaClassAndStructors(ShengNvramController, IONVRAMController)
OSDefineMetaClassAndStructors(ShengBattery, IOPMPowerSource)

// Called by BatteryProbe.cpp once this file's classes are registered.
extern "C" void sheng_battery_start(void) {
    ShengBattery *battery = OSTypeAlloc(ShengBattery);
    if (!battery || !battery->init() || !battery->attach(IOService::getPlatform())) {
        if (battery) battery->release();
        native_battery_stats[0] = -1;
        return;
    }
    if (!battery->startBattery()) {
        native_battery_stats[0] = native_battery_stats[0] > 0 ? -native_battery_stats[0] - 1 : -1;
        battery->detach(IOService::getPlatform());
        battery->release();
        return;
    }
    battery->release();  // the platform's attachment keeps it
}

// Nonblocking handoff; PMIC requests stay on the battery work loop and share its one-request queue.
extern "C" void sheng_battery_keyboard_attached(int attached) {
    __atomic_store_n(&gKeyboardAttached, attached ? 1 : 0, __ATOMIC_RELEASE);
    IOInterruptEventSource *event = __atomic_load_n(&gKeyboardInbox, __ATOMIC_ACQUIRE);
    if (event) event->interruptOccurred(nullptr, nullptr, 0);
}

// Nonblocking poke when kern.unixnu_charge_limit changes at runtime so the work loop evaluates immediately.
extern "C" void sheng_battery_charge_limit_refresh(void) {
    IOInterruptEventSource *event = __atomic_load_n(&gKeyboardInbox, __ATOMIC_ACQUIRE);
    if (event) event->interruptOccurred(nullptr, nullptr, 0);
}

// Nonblocking poke from ShengDp (kern.unixnu_dp_ctrl=1) to re-send ALTMODE_PAN_EN over PMIC GLINK.
extern "C" void sheng_battery_pan_reenable(void) {
    __atomic_store_n(&gPanReenablePending, 1u, __ATOMIC_RELEASE);
    IOInterruptEventSource *event = __atomic_load_n(&gKeyboardInbox, __ATOMIC_ACQUIRE);
    if (event) event->interruptOccurred(nullptr, nullptr, 0);
}
