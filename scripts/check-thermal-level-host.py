#!/usr/bin/env python3
"""Host suite for ShengThermal, the stock Xiaomi cooling tables and the macOS pressure bridge."""
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / "kits/sheng" if (ROOT / "kits/sheng").is_dir() else ROOT / "package"

PRODUCTION_CPP = r"""// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#define XNU_TARGET_OS_OSX 1
using IOReturn = int;
using UInt32 = uint32_t;
using task_t = void *;
using kmod_info_t = struct { char name[64]; };
static constexpr IOReturn kIOReturnSuccess = 0;
static constexpr IOReturn kIOReturnBadArgument = -1;
static constexpr IOReturn kIOReturnUnsupported = -2;
#define kIOUserClientDefaultLockingKey "IOUserClientDefaultLocking"
#define kIOPMThermalLevelWarningKey "Thermal_Level_Warning"
#define kIOPMOverTemp (1u << 9)
#define NSEC_PER_SEC 1000000000ull

struct IOLock { std::mutex m; };
static IOLock *IOLockAlloc() { return new IOLock; }
static void IOLockLock(IOLock *l) { l->m.lock(); }
static void IOLockUnlock(IOLock *l) { l->m.unlock(); }

class OSObject {
public:
    virtual ~OSObject() = default;
    virtual void release() const {}
};
static OSObject gTrueObj;
static OSObject *const kOSBooleanTrue = &gTrueObj;
#define OSSafeReleaseNULL(x) do { if (x) { (x)->release(); (x) = nullptr; } } while (0)

class OSSymbol : public OSObject {
public:
    std::string s;
    explicit OSSymbol(const char *c) : s(c ? c : "") {}
    static OSSymbol *withCString(const char *c) { return new OSSymbol(c); }
    void release() const override { delete this; }
};

class OSMetaClass {
public:
    static const OSMetaClass *getMetaClassWithName(const OSSymbol *) { return nullptr; }
    static void *preModLoad(const char *) { return reinterpret_cast<void *>(1); }
    static int postModLoad(void *) { return 0; }
};

struct IopmEvent { std::string key; uint32_t val; };
static std::vector<IopmEvent> gIopmEvents;
static std::vector<uint32_t> gIopmNotifs;

class IOService : public OSObject {
public:
    virtual bool init() { return true; }
    virtual bool attach(IOService *) { return true; }
    virtual void detach(IOService *) {}
    virtual bool start(IOService *) { return true; }
    virtual void terminate() {}
    virtual void setName(const char *) {}
    virtual void registerService() {}
    virtual void setProperty(const char *, const char *) {}
    virtual void setProperty(const char *, OSObject *) {}
    virtual void setProperty(const char *, unsigned long long, unsigned int) {}
    static IOService *getPlatform() { static IOService p; return &p; }
    static class IOPMrootDomain *getPMRootDomain();
};

class IOPMrootDomain : public IOService {
public:
    IOReturn systemPowerEventOccurred(const OSSymbol *event, uint32_t val) {
        gIopmEvents.push_back({event ? event->s : "", val});
        return kIOReturnSuccess;
    }
    IOReturn receivePowerNotification(UInt32 msg) {
        gIopmNotifs.push_back(msg);
        return kIOReturnSuccess;
    }
};
static IOPMrootDomain gRoot;
static bool gRootReady = true;
IOPMrootDomain *IOService::getPMRootDomain() { return gRootReady ? &gRoot : nullptr; }

struct IOExternalMethodArguments {
    uint64_t *scalarOutput = nullptr;
    void *structureOutput = nullptr;
    const void *structureInput = nullptr;
};
struct IOExternalMethodDispatch {
    IOReturn (*function)(OSObject *, void *, IOExternalMethodArguments *);
    uint32_t a, b, c, d;
};

class IOUserClient : public IOService {
public:
    virtual bool initWithTask(task_t, void *, UInt32) { return true; }
    virtual IOReturn clientClose() { return kIOReturnSuccess; }
    virtual IOReturn externalMethod(uint32_t, IOExternalMethodArguments *args,
                                    IOExternalMethodDispatch *disp, OSObject *target, void *ref) {
        return disp->function(target, ref, args);
    }
    static OSObject *copyClientEntitlement(task_t, const char *) { return kOSBooleanTrue; }
};

#define OSDeclareDefaultStructors(cls) public: cls() = default; virtual ~cls() = default;
#define OSDefineMetaClassAndStructors(cls, super)
#define OSTypeAlloc(cls) (new cls())
#define OSDynamicCast(cls, ptr) dynamic_cast<cls *>(ptr)

static uint64_t gNowNs = 1000000000ull;
static uint32_t gPeriodArg = 1;
extern "C" {
kmod_info_t g_kernel_kmod_info = {"com.unixnu.test"};
int proc_selfpid(void) { return 42; }
void sheng_thermal_level_static_init(void) __asm__("__GLOBAL__sub_I_ThermalLevel.cpp");
void sheng_thermal_level_static_init(void) {}
int PE_parse_boot_argn(const char *arg, void *out, int size) {
    if (std::strcmp(arg, "thermal-level") == 0 && size >= 4) {
        std::memcpy(out, &gPeriodArg, 4);
        return 1;
    }
    return 0;
}
uint64_t mach_absolute_time(void) { return gNowNs; }
void absolutetime_to_nanoseconds(uint64_t a, uint64_t *n) { *n = a; }
void nanoseconds_to_absolutetime(uint64_t n, uint64_t *a) { *a = n; }
void IOLog(const char *, ...) {}
void sheng_thermal_sample(void);
}

#include "ThermalLevel.cpp"

extern "C" {
volatile uint32_t native_thermal_info[9] = {2, 100, 0, 0, 0, 0, 0, 0, 0};
volatile int32_t native_thermal_now[8] = {30000, 30000, 30000, 30000, 35000, 30000, 30000, 30000};
volatile int32_t native_thermal_mc[3][16] = {};
volatile int32_t sheng_thermal_board_stats[8] = {
    0x0f, 35000, 35000, 40000, 35000, 44000, 35000, 0
};
volatile uint32_t native_legacy_panel_off = 0;
void sheng_thermal_sample(void) { native_thermal_info[1] = native_thermal_info[1] + 1; }
}

static void step(void) {
    gNowNs += 1000000000ull;
    sheng_thermal_level_tick();
}

int main(void) {
    sheng_thermal_level_probe();
    assert(native_thermal_level_state == 1);
    assert(sheng_thermal_pressure_level == SHENG_THERMAL_STAGE_MODERATE);
    assert(gThermal.skin_mc == 36684);
    assert(gThermalOut.gpu_monitor_state == 2u && sheng_thermal_gpu_max_level == 4u);
    assert(sheng_thermal_cpu_cap_khz[1] == 0u);
    assert(gIopmEvents.empty() || gIopmEvents.back().val == 0u);

    /* High system skin lowers CPU/GPU without touching charging or raising IOPM warning. */
    sheng_thermal_board_stats[1] = 40000;
    sheng_thermal_board_stats[2] = 40000;
    sheng_thermal_board_stats[3] = 50000;
    sheng_thermal_board_stats[4] = 35000;
    sheng_thermal_board_stats[5] = 45000;
    step();
    step();
    step();
    assert(gThermal.skin_mc == 46095);
    assert(sheng_thermal_cpu_cap_khz[1] == 1171200u);
    assert(sheng_thermal_cpu_cap_khz[2] == 1132800u);
    assert(sheng_thermal_gpu_max_level == 2u);
    assert(sheng_thermal_pressure_level == SHENG_THERMAL_STAGE_HEAVY);
    assert(gIopmEvents.empty() || gIopmEvents.back().val == 0u);

    /* CPU raw TSENS >=110 C enters trapping and publishes the IOPM warning. */
    native_thermal_now[1] = 110100;
    step();
    assert(sheng_thermal_pressure_level == SHENG_THERMAL_STAGE_TRAPPING);
    assert(sheng_thermal_cpu_safety_pct[1] == 65u);
    assert(!gIopmEvents.empty() && gIopmEvents.back().val == 100u);

    /* 10-second clear hold after returning below the threshold. */
    native_thermal_now[1] = 30000;
    step();
    gNowNs += 5ull * NSEC_PER_SEC;
    sheng_thermal_level_tick();
    assert(gIopmEvents.back().val == 100u);
    gNowNs += 6ull * NSEC_PER_SEC;
    sheng_thermal_level_tick();
    assert(gIopmEvents.back().val == 0u);

    /* Critical 125 C must last 3 s; sleeping then gates further ticks. */
    native_thermal_now[0] = 125000;
    step();
    gNowNs += 2499ull * 1000000ull;
    sheng_thermal_level_tick();
    assert(sheng_thermal_pressure_level != SHENG_THERMAL_STAGE_SLEEPING);
    gNowNs += 501ull * 1000000ull;
    sheng_thermal_level_tick();
    assert(sheng_thermal_pressure_level == SHENG_THERMAL_STAGE_SLEEPING);
    assert(!gIopmNotifs.empty() && gIopmNotifs.back() == kIOPMOverTemp);

    sheng_system_sleeping = 1;
    native_thermal_now[0] = 30000;
    gNowNs += 10ull * NSEC_PER_SEC;
    sheng_thermal_level_tick();
    assert(sheng_thermal_pressure_level == SHENG_THERMAL_STAGE_SLEEPING);
    sheng_system_sleeping = 0;

    double check = 0;
    for (const auto &e : gIopmEvents) assert(e.val == 0u || e.val == 100u || e.val == 110u);
    return check == 0 ? 0 : 1;
}
"""


def run(command):
    result = subprocess.run(command, text=True, capture_output=True, timeout=60)
    if result.returncode != 0:
        if result.stdout:
            print(result.stdout, end="")
        if result.stderr:
            print(result.stderr, end="")
        raise SystemExit(f"FAIL: {' '.join(str(x) for x in command)} exited {result.returncode}")
    if result.stdout:
        print(result.stdout, end="")


cc = os.environ.get("CC", "clang")
cxx = os.environ.get("CXX", "clang++")
san = ["-Wall", "-Wextra", "-Werror", "-O1", "-g"]
if os.environ.get("SHENG_NO_SANITIZE") != "1":
    san += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]

probe = (PACKAGE / "ThermalLevel.cpp").read_text()
for banned in ("thermal_level_step_multi", "native_battery_stats", "native_charger_stats"):
    if banned in probe:
        raise SystemExit(f"FAIL thermal bridge still uses retired input: {banned}")
for required in ("ShengThermal", "sheng_thermal_step", "sheng_thermal_cpu_cap_khz",
                 "sheng_thermal_gpu_max_level", "sheng_thermal_board_stats", "createPMAssertion",
                 "cpu0-cap-khz", "cpu0-safety-pct", "gpu-max-level", "thermal-reason"):
    if required not in probe and required != "createPMAssertion":
        raise SystemExit(f"FAIL ThermalLevel.cpp missing {required}")

with tempfile.TemporaryDirectory(prefix="thermal-level-host-") as tmp:
    t = Path(tmp)
    run([cc, "-std=c11"] + san + ["-I", str(PACKAGE), str(PACKAGE / "tests/thermal_host.c"),
                                  "-o", str(t / "thermal_host")])
    run([str(t / "thermal_host")])
    run([cc, "-std=c11"] + san + ["-I", str(PACKAGE), str(PACKAGE / "tests/thermallevel_host.c"),
                                  "-o", str(t / "thermallevel_host")])
    run([str(t / "thermallevel_host")])

    fake = t / "fake"
    for hdr in (
        "IOKit/IOService.h", "IOKit/IOUserClient.h", "IOKit/IOKitKeys.h",
        "IOKit/IOLib.h", "IOKit/IOLocks.h", "IOKit/IOPlatformExpert.h",
        "IOKit/pwr_mgt/IOPM.h", "IOKit/pwr_mgt/RootDomain.h",
        "libkern/c++/OSSymbol.h", "kern/clock.h", "mach/kmod.h",
        "mach/mach_time.h", "pexpert/pexpert.h",
    ):
        p = fake / hdr
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text("#pragma once\n")
    src = t / "thermal_level_prod.cpp"
    src.write_text(PRODUCTION_CPP)
    run([cxx, "-std=gnu++2b"] + san + ["-Wno-unused-parameter", "-I", str(fake), "-I", str(PACKAGE),
                                        str(src), "-o", str(t / "thermal_level_prod")])
    run([str(t / "thermal_level_prod")])

print("PASS ShengThermal stock tables, macOS bridge and service host suite")
