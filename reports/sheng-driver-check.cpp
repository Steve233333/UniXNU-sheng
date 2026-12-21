// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only scenarios for sheng 4670f8f / 2798987. Run from the device tree:
// c++ -std=c++17 -O2 -Ipackage reports/sheng-driver-check.cpp -o sheng-check
// Optionally add -I/path/to/ArmCpu at revision 13a27d4 for the shared-IRQ check.
// All timings and events are synthetic. No hardware, images or user data needed.
#ifdef NDEBUG
#error Use a build with assertions enabled
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "ShengSleep.h"
#include "LidClamshell.h"
#include "WifiScanPolicy.h"
#include "ShengUvcProto.h"
#if __has_include("ArmCpuSleep.h")
#include "ArmCpuSleep.h"
#define TEST_ARMCPU 1
#endif

// Project ButtonProbe.cpp's consumer-key logic onto the power bit only.
// Times are in ms. Inputs are samples taken by the worker, not IRQ edges.
struct ButtonModel {
    bool last = false;
    int swallow = 0;
    unsigned until = 0, downs = 0, ups = 0;
    void sample(unsigned t, bool down) {
        if (swallow) {
            down = sheng_sleep_swallow(&swallow,down) != 0;
            until = 0;
        }
        if (!swallow) {
            if (down && !last) until = t + 420;
            else if (!down && last && until && t < until) down = true;
            else if (!down) until = 0;
        }
        if (down != last) { if (down) ++downs; else ++ups; last=down; }
    }
};
static void buttons() {
    ButtonModel ok;
    ok.swallow=1;
    ok.sample(0,true); ok.sample(45,false);
    ok.sample(250,true); ok.sample(310,false); ok.sample(670,false);
    assert(ok.downs==1 && ok.ups==1);
    ButtonModel missed;
    missed.swallow=1;
    missed.sample(0,true);
    // The release between two taps was never sampled.
    missed.sample(250,true); missed.sample(310,false);
    assert(missed.downs==0 && missed.ups==0 && !missed.swallow);
    ButtonModel fast;
    fast.sample(0,true); fast.sample(50,false);
    fast.sample(250,true); fast.sample(310,false); fast.sample(420,false);
    assert(fast.downs==1 && fast.ups==1);
    ButtonModel separate;
    separate.sample(0,true); separate.sample(50,false); separate.sample(420,false);
    separate.sample(500,true); separate.sample(560,false); separate.sample(920,false);
    assert(separate.downs==2 && separate.ups==2);
    std::puts("power: observed release -> 1 new press; missed release -> 0; HID taps 250/500 ms apart -> 1/2");
}
static void display() {
    assert(lid_backlight_wake_ready(true,100,102,40));
    assert(!lid_backlight_wake_ready(true,101,102,40));
    assert(!lid_backlight_wake_ready(true,101,102,1480));
    assert(lid_backlight_wake_ready(true,101,102,1500));
    assert(!lid_backlight_wake_ready(false,0,0,599));
    assert(lid_backlight_wake_ready(false,0,0,600));
    assert(lid_backlight_dark(false,false,true));
    assert(!lid_backlight_dark(false,false,false));
    std::puts("display: baseline change can turn 2 increments into 1; timeout is not display-on");
}
static void sources() {
#ifdef TEST_ARMCPU
    constexpr unsigned p=SHENG_SLEEP_POWER_INTID, l=SHENG_SLEEP_LID_INTID;
    uint32_t pending[ARMCPU_SLEEP_SPI_WORDS]={}, kept[ARMCPU_SLEEP_SPI_WORDS]={};
    pending[p/32] |= 1u << (p%32); pending[l/32] |= 1u << (l%32);
    const uint32_t ids[]={l,p};
    armcpu_sleep_keep(pending,ids,2,kept);
    assert(armcpu_sleep_pending_source(pending,kept)==l);
    assert(!sheng_sleep_lid_wakes(0));
    pending[l/32] &= ~(1u << (l%32));
    assert(armcpu_sleep_pending_source(pending,kept)==p);
    assert(sheng_sleep_power_wakes(0,0x80));
    std::puts("wake: first candidate 240; if rejected, 513 can still be pending");
#else
    std::puts("SKIP shared IRQ case: add ArmCpu header directory to include path");
#endif
}
static void wifi() {
    unsigned at60=0, after60=0;
    for(unsigned i=0;i<18;i++) {
        at60+=!sheng_wifi_held_stale(i?60000:0);
        after60+=!sheng_wifi_held_stale(i?60001:0);
    }
    assert(at60==18 && after60==1);
    std::puts("wifi: one joined, 17 unrefreshed; visible at 60000/60001 ms = 18/1");
}
static void cameras() {
    using namespace sheng_uvc;
    uint8_t rear[18]={}, front[18]={};
    assert(buildDeviceDesc(kCamRear,rear)==18 && buildDeviceDesc(kCamFront,front)==18);
    assert(std::memcmp(rear+10,front+10,2)!=0);
    assert(kFrameBytes==1280u*720u*2u);
    unsigned packets=0, ends=0;
    for(unsigned off=0;off<kFrameBytes;){
        bool eof=false;
        unsigned bytes=computeChunkSize(off,65536u,&eof);
        assert(bytes && bytes<=kFrameBytes-off && bytes+kHeaderBytes<=65536u);
        off+=bytes; ++packets; ends+=eof;
    }
    assert(ends==1 && packets==29);
    // Model the result contract in QcomCameraDarwin.cpp, not camera output.
    unsigned fresh=0, repeat=0, error=0, accepted=0;
    const int results[]={1,0,-2};
    for(int rc:results){fresh+=rc>0; repeat+=rc==0; error+=rc<0; accepted+=rc>=0;}
    assert(fresh==1 && repeat==1 && error==1 && accepted==2);
    std::puts("uvc: distinct PIDs, 29 chunks, 1 EOF; rc>=0 includes repeats");
}
int main() {
    buttons(); display(); sources(); wifi(); cameras();
    std::puts("PASS host scenarios only");
}
