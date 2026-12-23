// SPDX-License-Identifier: BSD-2-Clause-Patent
// The independent ShengThermal policy as macOS's thermal pressure level, off by default. `thermal-level=1` publishes the
// AppleSMCSensorDispatcher mTPL service thermalmonitord reads and a ShengThermal IORegistry service that sheng-thermald
// mirrors to the public notify key. It needs the TSENS probe (`thermal=1` in ThermalProbe.cpp); otherwise st=-1.
//
// macOS has no thermal input on this board without it: the level is never written and stays nominal while the firmware lowers the
// CPU clusters. thermalmonitord does not compute a level; it copies the value of the SMC key mTPL into the notification
// com.apple.system.thermalpressurelevel. It does not read that key from AppleSMC but from a second service of the same kext,
// AppleSMCSensorDispatcher, which it polls once a second (ThermalLevel.h has the protocol, the addresses it was read from, the
// mapping and why). This file is that service: an IOService and a user client with Apple's class names, because the daemon matches
// the service by class and its sandbox entitlement names the user client class. The original kext is not part of the image
// (the profile's roots leave com.apple.driver.AppleSMC out), and the classes here register only with the boot argument.
//
// Only thermalmonitord uses this service: the name is in no other binary of the system volume or the shared cache, and on a Mac the
// user client's only creator is thermalmonitord. AppleSMC itself, which powerd and many others open, is not published: thermalmonitord
// keeps logging "Couldn't connect to smc!" for its sensor exchange and goes on.
//
// What a client gets: selector 0 the number of keys (1), selector 1 their codes (mTPL), selector 2 their values (the level, computed
// at that moment, at most twice a second), selector 3 accepts a write request and does nothing with it. Any other key is simply not in
// the list, which the daemon reads as "no such key" (-1). Selectors 4 to 6 of the original (three more SMC keys) and anything above
// are unsupported. A caller must hold the entitlement the original requires, com.apple.private.smcsensor.user-access.
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOPlatformExpert.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/clock.h>
#include <mach/kmod.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#endif
#include "ThermalLevel.h"
#include "ShengAdc5Gen3.h"

extern kmod_info_t g_kernel_kmod_info;
extern "C" {
// ThermalProbe.cpp: [0] stage (2: sampled), [1] samples; the hottest sensor of each group at the last sample.
extern volatile uint32_t native_thermal_info[9] __attribute__((weak_import));
extern volatile int32_t native_thermal_now[THERMAL_GROUPS] __attribute__((weak_import));
extern volatile int32_t native_thermal_mc[THERMAL_CONTROLLERS][THERMAL_SENSORS] __attribute__((weak_import));
extern volatile int32_t sheng_thermal_board_stats[8] __attribute__((weak_import));
extern volatile uint32_t native_legacy_panel_off __attribute__((weak_import));
// Weak default (0) so static kernel linking succeeds when no sleep-state publisher is linked;
// overridden automatically by a strong definition (e.g. ShengSleep.cpp) when present.
volatile uint32_t sheng_system_sleeping __attribute__((weak)) = 0;
void sheng_thermal_sample(void) __attribute__((weak_import));
int proc_selfpid(void);
// This file's classes: the build takes the initializer out of __mod_init_func, the probe runs it.
void sheng_thermal_level_static_init(void) __asm__("__GLOBAL__sub_I_ThermalLevel.cpp");
// 0 off, otherwise the row's st (ThermalLevel.h thermal_level_row).
volatile int32_t native_thermal_level_state;
// Live system thermal state and the per-domain ceilings consumed by CpuFreqProbe/GpuPowerProbe.
volatile uint32_t sheng_thermal_pressure_level;
volatile uint32_t sheng_thermal_cpu_cap_khz[SHENG_THERMAL_CPU_DOMAINS];
volatile uint32_t sheng_thermal_cpu_safety_pct[SHENG_THERMAL_CPU_DOMAINS] = {100u, 100u, 100u};
volatile uint32_t sheng_thermal_gpu_max_level = 8u;
void sheng_thermal_level_probe(void);
void sheng_thermal_level_tick(void);
unsigned sheng_thermal_level_row(char *row, unsigned size);
}

class ShengThermal;
namespace {
constexpr uint64_t kMinIntervalNs = 500 * 1000 * 1000ull;   // the daemon asks once a second; nobody makes the sensors be read faster
IOLock *gLock;
ShengThermalState gThermal;
ShengThermalOutput gThermalOut;
thermal_level_use gUse;
uint64_t gLastAbs, gMinIntervalAbs;
ShengThermal *gThermalService;
volatile int32_t gPublishedThermalLevel = -1;
volatile uint32_t gPublishedCpuCap[SHENG_THERMAL_CPU_DOMAINS] = {
    UINT32_MAX, UINT32_MAX, UINT32_MAX
};
volatile uint32_t gPublishedCpuSafety[SHENG_THERMAL_CPU_DOMAINS] = {
    UINT32_MAX, UINT32_MAX, UINT32_MAX
};
volatile uint32_t gPublishedGpuMax = UINT32_MAX;
volatile uint32_t gPublishedReason = UINT32_MAX;
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
constexpr uint64_t kIopmClearHoldNs = 10ull * NSEC_PER_SEC;
int32_t gIopmNotifiedVal = -1;
bool gIopmClearPending = false;
uint64_t gIopmClearSinceNs = 0;
volatile uint32_t gOverTempSent = 0;
#endif

void notifyThermalRootDomain(unsigned level) {
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
    IOPMrootDomain *root = IOService::getPMRootDomain();
    if (!root || !gLock) return;
    const uint32_t rawIopm = thermal_level_iopm_warning(level);
    uint64_t nowNs = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);

    bool shouldNotify = false;
    uint32_t notifyVal = 0;
    int32_t prevVal = -1;
    IOLockLock(gLock);
    prevVal = gIopmNotifiedVal;
    uint32_t effectiveVal = rawIopm;
    if (rawIopm > 0u) {
        gIopmClearPending = false;
        gIopmClearSinceNs = 0;
    } else if (prevVal > 0) {
        if (!gIopmClearPending) {
            gIopmClearPending = true;
            gIopmClearSinceNs = nowNs;
            effectiveVal = static_cast<uint32_t>(prevVal);
        } else if (nowNs >= gIopmClearSinceNs && (nowNs - gIopmClearSinceNs) >= kIopmClearHoldNs) {
            gIopmClearPending = false;
            gIopmClearSinceNs = 0;
            effectiveVal = 0u;
        } else {
            effectiveVal = static_cast<uint32_t>(prevVal);
        }
    } else {
        gIopmClearPending = false;
        gIopmClearSinceNs = 0;
    }
    if (static_cast<int32_t>(effectiveVal) != prevVal) {
        shouldNotify = true;
        notifyVal = effectiveVal;
        gIopmNotifiedVal = static_cast<int32_t>(effectiveVal);
    }
    IOLockUnlock(gLock);

    if (shouldNotify) {
        const OSSymbol *event = OSSymbol::withCString(kIOPMThermalLevelWarningKey);
        if (event) {
            root->systemPowerEventOccurred(event, notifyVal);
            event->release();
            IOLog("sheng thermal: pressure level %u (%s) -> iopm %u\n", level,
                  level < 5 ? thermal_level_name[level] : "?", notifyVal);
        } else {
            IOLockLock(gLock);
            if (gIopmNotifiedVal == static_cast<int32_t>(notifyVal)) gIopmNotifiedVal = prevVal;
            IOLockUnlock(gLock);
        }
    }
    if (level == THERMAL_LEVEL_SLEEPING) {
        if (__atomic_exchange_n(&gOverTempSent, 1u, __ATOMIC_ACQ_REL) == 0u) {
            IOLog("sheng thermal: sustained critical overtemp, requesting kIOPMOverTemp\n");
            root->receivePowerNotification(kIOPMOverTemp);
        }
    } else {
        __atomic_store_n(&gOverTempSent, 0u, __ATOMIC_RELEASE);
    }
#else
    (void)level;
#endif
}

// The level now. Called with gLock held.
unsigned currentLevel(bool sampleProbe) {
    const uint64_t now = mach_absolute_time();
    if (gThermal.rounds && now - gLastAbs < gMinIntervalAbs) return gThermalOut.stage;
    gLastAbs = now;
    uint64_t nowNs = 0;
    absolutetime_to_nanoseconds(now, &nowNs);

    ShengThermalInput in = {};
    bool sampled = false;
    uint32_t samples = 0;
    if (&native_thermal_info[0] && &native_thermal_now[0]) {
        if (sampleProbe && sheng_thermal_sample) sheng_thermal_sample();
        sampled = native_thermal_info[0] == 2;
        samples = native_thermal_info[1];
        (void)samples;
        if (sampled) {
            in.flags |= SHENG_THERMAL_IN_TSENS;
            in.cpu_mc[0] = native_thermal_now[THERMAL_GROUP_CPU_D0];
            in.cpu_mc[1] = native_thermal_now[THERMAL_GROUP_CPU_D1];
            in.cpu_mc[2] = native_thermal_now[THERMAL_GROUP_CPU_D2];
            in.gpu_mc = native_thermal_now[THERMAL_GROUP_GPU];
            in.cpuss_mc = native_thermal_now[THERMAL_GROUP_CPUSS];
            in.other_mc = native_thermal_now[THERMAL_GROUP_OTHER];
            if (&native_thermal_mc[1][9]) in.ddr_mc = native_thermal_mc[1][9];
        }
    }
    if (&sheng_thermal_board_stats) {
        const int32_t *b = (const int32_t *)sheng_thermal_board_stats;
        const uint32_t valid = (uint32_t)b[0];
        if ((valid & SHENG_ADC5_MASK_VIRTUAL) == SHENG_ADC5_MASK_VIRTUAL &&
            b[1] != -999999) {
            in.flags |= SHENG_THERMAL_IN_BOARD;
            in.battery_mc = b[1];
            in.quiet_mc = b[2];
            in.cpu_adc_mc = b[3];
            in.wifi_mc = b[4];
            in.charger0_mc = b[5];
        }
    }
    if (&native_legacy_panel_off &&
        __atomic_load_n(&native_legacy_panel_off, __ATOMIC_ACQUIRE) != 0u)
        in.flags |= SHENG_THERMAL_IN_PANEL_OFF;
    if (__atomic_load_n(&sheng_system_sleeping, __ATOMIC_ACQUIRE) != 0u)
        in.flags |= SHENG_THERMAL_IN_SLEEPING;
    in.now_ms = nowNs / 1000000ull;
    ShengThermalOutput out = {};
    sheng_thermal_step(&gThermal, &in, &out);
    gThermalOut = out;
    for (unsigned d = 0; d < SHENG_THERMAL_CPU_DOMAINS; ++d) {
        __atomic_store_n(&sheng_thermal_cpu_cap_khz[d], out.cpu_cap_khz[d], __ATOMIC_RELEASE);
        __atomic_store_n(&sheng_thermal_cpu_safety_pct[d],
                         out.cpu_safety_pct[d], __ATOMIC_RELEASE);
    }
    __atomic_store_n(&sheng_thermal_gpu_max_level,
                     out.gpu_max_level ? out.gpu_max_level : 8u, __ATOMIC_RELEASE);
    __atomic_store_n(&sheng_thermal_pressure_level, out.stage, __ATOMIC_RELEASE);
    return out.stage;
}

void publishThermalDetails(const ShengThermalOutput *out);
}  // namespace

class AppleSMCSensorDispatcher : public IOService {
    OSDeclareDefaultStructors(AppleSMCSensorDispatcher)
public:
    bool publish() {
        setProperty("IOUserClientClass", "AppleSMCSensorDispatcherUserClient");
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(AppleSMCSensorDispatcher, IOService)

class ShengThermal : public IOService {
    OSDeclareDefaultStructors(ShengThermal)
public:
    bool publish() {
        setName("ShengThermal");
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(ShengThermal, IOService)

namespace {
void publishThermalDetails(const ShengThermalOutput *out) {
    if (!gThermalService || !out) return;
    static const char *const kCapNames[SHENG_THERMAL_CPU_DOMAINS] = {
        "cpu0-cap-khz", "cpu1-cap-khz", "cpu2-cap-khz"
    };
    static const char *const kSafetyNames[SHENG_THERMAL_CPU_DOMAINS] = {
        "cpu0-safety-pct", "cpu1-safety-pct", "cpu2-safety-pct"
    };
    for (unsigned d = 0; d < SHENG_THERMAL_CPU_DOMAINS; ++d) {
        const uint32_t cap = out->cpu_cap_khz[d];
        if (__atomic_exchange_n(&gPublishedCpuCap[d], cap, __ATOMIC_ACQ_REL) != cap)
            gThermalService->setProperty(kCapNames[d], (unsigned long long)cap, 32);
        const uint32_t safety = out->cpu_safety_pct[d];
        if (__atomic_exchange_n(&gPublishedCpuSafety[d], safety, __ATOMIC_ACQ_REL) != safety)
            gThermalService->setProperty(kSafetyNames[d], (unsigned long long)safety, 32);
    }
    const uint32_t gpu = out->gpu_max_level ? out->gpu_max_level : 8u;
    if (__atomic_exchange_n(&gPublishedGpuMax, gpu, __ATOMIC_ACQ_REL) != gpu)
        gThermalService->setProperty("gpu-max-level", (unsigned long long)gpu, 32);
    const uint32_t reason = out->reason_mask;
    if (__atomic_exchange_n(&gPublishedReason, reason, __ATOMIC_ACQ_REL) != reason)
        gThermalService->setProperty("thermal-reason", (unsigned long long)reason, 32);
}
}  // namespace

class AppleSMCSensorDispatcherUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AppleSMCSensorDispatcherUserClient)
    int32_t pid = 0;

    static IOReturn sCount(OSObject *, void *, IOExternalMethodArguments *args) {
        args->scalarOutput[0] = THERMAL_LEVEL_KEYS;
        IOLockLock(gLock);
        gUse.counts++;
        IOLockUnlock(gLock);
        return kIOReturnSuccess;
    }
    static IOReturn sKeys(OSObject *, void *, IOExternalMethodArguments *args) {
        if (!args->structureOutput) return kIOReturnBadArgument;
        uint32_t keys[THERMAL_LEVEL_SLOTS];
        thermal_level_fill_keys(keys);
        memcpy(args->structureOutput, keys, sizeof keys);
        IOLockLock(gLock);
        gUse.lists++;
        IOLockUnlock(gLock);
        return kIOReturnSuccess;
    }
    static IOReturn sValues(OSObject *target, void *, IOExternalMethodArguments *args) {
        if (!args->structureOutput) return kIOReturnBadArgument;
        uint32_t values[THERMAL_LEVEL_SLOTS];
        ShengThermalOutput snapshot;
        IOLockLock(gLock);
        const unsigned level = currentLevel(true);
        snapshot = gThermalOut;
        thermal_level_fill_values(values, level);
        thermal_level_use_read(&gUse, static_cast<AppleSMCSensorDispatcherUserClient *>(target)->pid);
        IOLockUnlock(gLock);
        if (gThermalService &&
            (int32_t)level != __atomic_load_n(&gPublishedThermalLevel, __ATOMIC_ACQUIRE)) {
            gThermalService->setProperty("thermal-state", (unsigned long long)level, 32);
            __atomic_store_n(&gPublishedThermalLevel, (int32_t)level, __ATOMIC_RELEASE);
        }
        publishThermalDetails(&snapshot);
        notifyThermalRootDomain(level);
        memcpy(args->structureOutput, values, sizeof values);
        return kIOReturnSuccess;
    }
    // The original writes the request's keys to the SMC. There is none: the request is checked, counted and dropped.
    static IOReturn sWrite(OSObject *, void *, IOExternalMethodArguments *args) {
        if (!args->structureInput) return kIOReturnBadArgument;
        IOLockLock(gLock);
        const int good = thermal_level_use_write(&gUse, static_cast<const uint8_t *>(args->structureInput));
        IOLockUnlock(gLock);
        return good ? kIOReturnSuccess : kIOReturnBadArgument;
    }

public:
    // The original's check (AppleSMCSensorDispatcherUserClient::initWithTask): the entitlement must be the boolean true.
    bool initWithTask(task_t task, void *security, UInt32 type) override {
        OSObject *entitlement = copyClientEntitlement(task, THERMAL_LEVEL_ENTITLEMENT);
        const bool entitled = entitlement == kOSBooleanTrue;
        OSSafeReleaseNULL(entitlement);
        if (!entitled) {
            IOLockLock(gLock);
            gUse.refused++;
            IOLockUnlock(gLock);
            return false;
        }
        if (!IOUserClient::initWithTask(task, security, type)) return false;
        pid = proc_selfpid();
        return true;
    }
    bool start(IOService *provider) override {
        if (!OSDynamicCast(AppleSMCSensorDispatcher, provider) || !IOUserClient::start(provider)) return false;
        setProperty(kIOUserClientDefaultLockingKey, kOSBooleanTrue);   // as the original: one external method at a time
        IOLockLock(gLock);
        gUse.opens++;
        IOLockUnlock(gLock);
        return true;
    }
    IOReturn clientClose() override {
        IOLockLock(gLock);
        gUse.closes++;
        IOLockUnlock(gLock);
        terminate();
        return kIOReturnSuccess;
    }
    // The original's table for selectors 0 to 3: the exact scalar counts and structure sizes, checked by IOUserClient::externalMethod.
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *, void *) override {
        static const IOExternalMethodDispatch methods[THERMAL_LEVEL_SELECTORS] = {
            {&AppleSMCSensorDispatcherUserClient::sCount, 0, 0, 1, 0},
            {&AppleSMCSensorDispatcherUserClient::sKeys, 0, 0, 0, THERMAL_LEVEL_ARRAY_BYTES},
            {&AppleSMCSensorDispatcherUserClient::sValues, 0, 0, 0, THERMAL_LEVEL_ARRAY_BYTES},
            {&AppleSMCSensorDispatcherUserClient::sWrite, 0, THERMAL_LEVEL_WRITE_BYTES, 0, 0},
        };
        if (selector >= THERMAL_LEVEL_SELECTORS) {
            IOLockLock(gLock);
            gUse.unsupported++;
            gUse.last_unsupported = selector;
            IOLockUnlock(gLock);
            return kIOReturnUnsupported;
        }
        return IOUserClient::externalMethod(selector, args, const_cast<IOExternalMethodDispatch *>(&methods[selector]), this, nullptr);
    }
};
OSDefineMetaClassAndStructors(AppleSMCSensorDispatcherUserClient, IOUserClient)

extern "C" void sheng_thermal_level_probe(void) {
    unsigned mode = 0;
    PE_parse_boot_argn("thermal-level", &mode, sizeof mode);
    if (mode != 1 || native_thermal_level_state) return;
    sheng_thermal_init(&gThermal);
    gThermalOut = {};
    gThermalOut.gpu_max_level = 8u;
    for (unsigned d = 0; d < SHENG_THERMAL_CPU_DOMAINS; ++d)
        gThermalOut.cpu_safety_pct[d] = 100u;
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
    gIopmNotifiedVal = -1;
    gIopmClearPending = false;
    gIopmClearSinceNs = 0;
    __atomic_store_n(&gOverTempSent, 0u, __ATOMIC_RELEASE);
#endif
    __atomic_store_n(&sheng_thermal_pressure_level, THERMAL_LEVEL_NOMINAL, __ATOMIC_RELEASE);
    // Without readings there is nothing to say: the level stays unwritten, as without this file.
    if (!sheng_thermal_sample || !&native_thermal_info[0] || !&native_thermal_now[0] || (native_thermal_info[0] != 1 && native_thermal_info[0] != 2)) {
        native_thermal_level_state = -1;
        return;
    }
    nanoseconds_to_absolutetime(kMinIntervalNs, &gMinIntervalAbs);
    gLock = IOLockAlloc();
    if (!gLock) {native_thermal_level_state = -2; return;}
    // The class names are Apple's. They must be free: the original kext is not in the image, and nothing ran the initializer before.
    static const char *const kClassNames[2] = {"AppleSMCSensorDispatcher", "AppleSMCSensorDispatcherUserClient"};
    for (const char *name : kClassNames) {
        const OSSymbol *symbol = OSSymbol::withCString(name);
        const bool taken = symbol && OSMetaClass::getMetaClassWithName(symbol);
        OSSafeReleaseNULL(symbol);
        if (taken) {native_thermal_level_state = -12; return;}
    }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {native_thermal_level_state = -10; return;}
    sheng_thermal_level_static_init();
    if (OSMetaClass::postModLoad(handle)) {native_thermal_level_state = -11; return;}
    IOLockLock(gLock);
    const unsigned initialLevel = currentLevel(true);
    IOLockUnlock(gLock);
    notifyThermalRootDomain(initialLevel);
    AppleSMCSensorDispatcher *service = OSTypeAlloc(AppleSMCSensorDispatcher);
    if (!service || !service->init()) {
        OSSafeReleaseNULL(service);
        native_thermal_level_state = -2;
        return;
    }
    if (!service->attach(IOService::getPlatform())) {
        service->release();
        native_thermal_level_state = -3;
        return;
    }
    if (!service->start(IOService::getPlatform()) || !service->publish()) {
        service->detach(IOService::getPlatform());
        service->release();
        native_thermal_level_state = -3;
        return;
    }
    ShengThermal *thermal = OSTypeAlloc(ShengThermal);
    if (!thermal || !thermal->init() || !thermal->attach(IOService::getPlatform()) ||
        !thermal->start(IOService::getPlatform()) || !thermal->publish()) {
        if (thermal) {
            thermal->detach(IOService::getPlatform());
            thermal->release();
        }
        service->release();
        native_thermal_level_state = -3;
        return;
    }
    thermal->setProperty("thermal-state", (unsigned long long)initialLevel, 32);
    __atomic_store_n(&gPublishedThermalLevel, (int32_t)initialLevel, __ATOMIC_RELEASE);
    gThermalService = thermal;
    publishThermalDetails(&gThermalOut);
    thermal->release();
    native_thermal_level_state = 1;
    service->release();   // the platform's attachment keeps it
}

extern "C" void sheng_thermal_level_tick(void) {
    if (native_thermal_level_state != 1 || !gLock) return;
    if (__atomic_load_n(&sheng_system_sleeping, __ATOMIC_ACQUIRE)) return;
    ShengThermalOutput snapshot;
    IOLockLock(gLock);
    const unsigned level = currentLevel(false);
    snapshot = gThermalOut;
    IOLockUnlock(gLock);
    if (gThermalService &&
        (int32_t)level != __atomic_load_n(&gPublishedThermalLevel, __ATOMIC_ACQUIRE)) {
        gThermalService->setProperty("thermal-state", (unsigned long long)level, 32);
        __atomic_store_n(&gPublishedThermalLevel, (int32_t)level, __ATOMIC_RELEASE);
    }
    publishThermalDetails(&snapshot);
    notifyThermalRootDomain(level);
}

// The boot log's row (ThermalLevel.h thermal_level_row). Returns its length, 0 while the feature is off. The row is read without
// the lock: a number may be one request behind.
extern "C" unsigned sheng_thermal_level_row(char *row, unsigned size) {
    if (!native_thermal_level_state || !row || size < 2) return 0;
    return thermal_level_row(row, size, native_thermal_level_state,
                             &gThermal, &gThermalOut, &gUse);
}
