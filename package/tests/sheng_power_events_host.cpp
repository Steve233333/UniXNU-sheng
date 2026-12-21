// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compile actual PM callbacks and sensor probe against host substitutes for IOKit.
#include <cassert>
#include <cstdio>
#include "../ShengSleep.h"
#include "../LidClamshell.h"
using natural_t=unsigned;
using UInt32=unsigned;
using vm_size_t=size_t;
using IOReturn=int;
enum {kIOReturnSuccess, kIOMessageSystemWillSleep, kIOMessageSystemWillNotSleep,
      kIOMessageSystemWillPowerOn, kIOMessageSystemHasPoweredOn};
static void IOLog(const char *, ...) {}
static uint64_t nowMs;
static uint64_t mach_absolute_time() {return nowMs*1000000;}
static uint64_t now() {return mach_absolute_time();}
constexpr unsigned NSEC_PER_MSEC=1000000;
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *out) {*out=t;}
struct IOPMrootDomain {
    unsigned claims=0, requests=0;
    void claimSystemWakeEvent(void *, unsigned, const char *) {++claims;}
    void requestUserActive(void *, const char *) {++requests;}
};
static IOPMrootDomain rootDomain;
struct IOService {static IOPMrootDomain *getPMRootDomain() {return &rootDomain;}};
namespace board {
static int gSource, gLidClosedAtSleep, sheng_sleep_stats[8], radio;
static unsigned sheng_system_sleeping;
static bool lid, buttons, keyboard, allow;
static bool lidClosed() {return lid;}
static bool powerArmed() {return buttons;}
static bool lidArmed() {return keyboard;}
constexpr unsigned SHENG_PM_BIT_WAKE_ON_CLAMSHELL=1, kWakeEventSource=1;
static bool sheng_power_bit_enabled(unsigned) {return allow;}
static void sheng_wifi_sleep_radio(int state) {radio=state;}
static void (*sheng_audio_sleep_quiesce)(), (*sheng_bt_sleep_quiesce)(), (*sheng_gpu_sleep_quiesce)();
static void (*sheng_cpufreq_sleep_quiesce)(), (*sheng_wifi_awdl_sleep_quiesce)(), (*sheng_dp_sleep_quiesce)();
static void (*sheng_display_standby_sleep_quiesce)(), (*sheng_dp_sleep_wake)(), (*sheng_display_standby_wake_async)();
struct armcpu_sleep_board {int mask;};
static const armcpu_sleep_board gBoard{3}, gButtonBoard{1}, gLidBoard{2}, gNoBoardWake{0};
static int armed;
static int armcpu_sleep_register(const armcpu_sleep_board *b) {armed=b->mask; return 0;}
static struct armcpu_sleep_stats {
    unsigned last_reason,last_intid,asleep_ticks,entries,spurious,masked,ticks,unarmed,cpu_off_failures,phase;
} armcpu_sleep_stats;
static unsigned counterMs(unsigned value) {return value;}
#include "sleepevent.inc"
static void send(unsigned event) {sleepWake(nullptr,nullptr,event,nullptr,nullptr,0);}
static void test() {
    for (int m=0; m<16; ++m) {
        buttons=m&1; keyboard=m&2; allow=m&4; lid=m&8;
        gSource=ShengWakePower;
        send(kIOMessageSystemWillSleep);
        assert(gSource==ShengWakeNone && radio==1 && sheng_system_sleeping==1);
        assert(armed==((m&1) | ((m&14)==14 ? 2 : 0)));
        send(kIOMessageSystemWillNotSleep);
        assert(armed==3 && !radio && !sheng_system_sleeping && !rootDomain.requests);
    }
    send(kIOMessageSystemWillSleep); gSource=ShengWakePower;
    send(kIOMessageSystemWillPowerOn); send(kIOMessageSystemHasPoweredOn);
    assert(rootDomain.requests==1 && rootDomain.claims==1 && !radio && !sheng_system_sleeping);
    send(kIOMessageSystemHasPoweredOn);
    assert(rootDomain.requests==1);
}
}
namespace screen {
struct OSObject {};
struct IOTimerEventSource {
    void setTimeoutMS(unsigned) {}
    void setTimeoutUS(unsigned) {}
};
static IOTimerEventSource wakeTimer, lidTimer, *gWakeTimer=&wakeTimer, *gLidTimer=&lidTimer;
static unsigned gPowerTransition, gWaking, gWakeFrames, gSystemAsleep, gDisplayOn=1, gDisplayOff, gLidClosed, frames;
static uint64_t gWakeAt;
static unsigned shownFrames(bool &available) {available=true; return frames;}
static void sheng_als_notify_display(int) {}
#include "display.inc"
#include "screen.inc"
struct ShengBacklight : OSObject {
    bool published=true;
    unsigned level=1, calls=0;
    void setLevel(unsigned) {++calls;}
#include "screenpower.inc"
#include "lit.inc"
};
static void send(unsigned event) {ShengBacklight::sleepWake(nullptr,nullptr,event,nullptr,nullptr,0);}
static void test() {
    ShengBacklight bl;
    auto fire=[&]() {ShengBacklight::wakeFired(&bl,&wakeTimer);};
    sheng_backlight_display(false);
    send(kIOMessageSystemWillSleep);
    sheng_backlight_display(true); nowMs=1600; fire();
    assert(gSystemAsleep && gDisplayOff && !gWaking && !bl.calls);
    send(kIOMessageSystemWillNotSleep);
    assert(gWaking && !gSystemAsleep);
    frames=2; nowMs+=50; fire();
    assert(!gDisplayOff && !gWaking && bl.calls==1);
    sheng_backlight_display(false);
    send(kIOMessageSystemWillSleep);
    send(kIOMessageSystemHasPoweredOn);
    const auto start=gWakeAt;
    ++frames; nowMs+=20; sheng_backlight_display(true); fire();
    assert(gWaking && gWakeAt==start && gDisplayOff);
    ++frames; nowMs+=20; fire();
    assert(!gWaking && !gDisplayOff && !gSystemAsleep && bl.calls==2);
    sheng_backlight_display(false); sheng_backlight_display(true);
    sheng_backlight_display(false); nowMs+=1600; fire();
    assert(gDisplayOff && !gDisplayOn && bl.calls==2);
    sheng_backlight_display(true);
    ++frames; nowMs+=20; fire(); assert(gDisplayOff && gWaking);
    ++frames; nowMs+=20; fire(); assert(gDisplayOn && !gDisplayOff && bl.calls==3);
}
}
namespace probe {
using wait_result_t=int;
static int tries, stage, uvcs, slept;
static volatile int32_t native_camera_stats[16];
static int qcom_camera_probe() {
    ++tries;
    native_camera_stats[0]=stage;
    if (stage==-12) return -2;
    if (stage==-2 && tries==3) return 0;
    return stage;
}
static void sheng_uvc_start() {++uvcs;}
static void IOSleep(unsigned ms) {slept+=ms;}
static int current_thread() {return 0;}
static void thread_terminate(int) {}
#include "camera.inc"
static void test() {
    stage=-2; cameraWorker(nullptr,0); assert(tries==3 && uvcs==1 && slept==6750);
    tries=slept=uvcs=0;
    stage=-12; cameraWorker(nullptr,0); assert(tries==1 && uvcs==0 && slept==4500);
    tries=slept=0;
    stage=-3; cameraWorker(nullptr,0); assert(tries==3 && uvcs==0 && slept==6750);
}
}
int main() {
    board::test(); screen::test(); probe::test();
    std::puts("PASS sleep, power cancellation, late frames and camera probe retries");
}
