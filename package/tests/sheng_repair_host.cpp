// SPDX-License-Identifier: BSD-2-Clause-Patent
// check-sheng-repairs.py supplies .inc files copied verbatim from the drivers.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../ShengSleep.h"
#include "../ShengKeyState.h"
#include "../ShengChargeFlow.h"
#include "../WifiScanPolicy.h"
#include "../LidClamshell.h"

static unsigned checks;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%d failed: %s\n", __LINE__, #x); std::exit(1); } ++checks; } while (0)
static uint64_t clockMs, gWakeAt;
static unsigned frames, gWaking, gWakeFrames, gPowerTransition;
static uint64_t mach_absolute_time() {return clockMs;}
static unsigned shownFrames(bool &available) {available = true; return frames;}
#include "display.inc"

static void keys() {
    ShengKeyState k{};
    auto key = [&](uint64_t ms, bool high, unsigned edges, bool wake=false, bool blank=false, bool valid=true, bool asleep=false) {
        return sheng_key_step(&k, ms, 420, valid, high, wake, blank, edges, asleep);
    };
    CHECK(key(0, true, 1, true).consumed);
    CHECK(!key(1, true, 0).down);
    CHECK(!key(30, false, 1).down);
    CHECK(key(42, true, 1).down);
    CHECK(key(60, false, 1).down);
    CHECK(key(461, false, 0).down);
    CHECK(!key(462, false, 0).poll);
    CHECK(key(500, true, 1, false, true).wake);
    CHECK(!key(501, true, 0, false, true).wake);
    CHECK(key(580, true, 2).down); // missed release after wake
    CHECK(key(600, false, 1).down);
    CHECK(key(640, true, 1).down);
    CHECK(key(685, false, 1).down);
    CHECK(!key(1000, false, 0).down && k.queued);
    CHECK(key(1012, false, 0).down);
    CHECK(!key(1432, false, 0).poll);
    CHECK(key(1500, false, 2).down); // complete tap between samples
    CHECK(!key(1920, false, 0).down);
    CHECK(key(2000, true, 1).down);
    CHECK(key(7000, true, 0).down);
    for (int i = 0; i < 4; ++i) CHECK(key(7001+i, false, 0, false, false, false).down);
    CHECK(!key(7005, false, 0, false, false, false).poll && !k.reported);
    CHECK(!key(7100, true, 0).down);
    CHECK(!key(7110, false, 1).poll);
    CHECK(key(7200, true, 1).down);
    CHECK(!key(7201, true, 0, false, false, true, true).down);
    CHECK(!key(7400, false, 1, true).down);
    CHECK(key(7450, true, 1).down);
    for (unsigned i=0; i<16; ++i) {
        const unsigned paths = sheng_sleep_paths(i&1,i&2,i&4,i&8);
        CHECK(paths == ((i&1) | ((i&14)==14 ? 2u : 0u)));
    }
    CHECK(!std::strcmp(sheng_sleep_woke_by(4, ShengWakeNone), "powerdown"));
    CHECK(!std::strcmp(sheng_sleep_woke_by(4, ShengWakePower), "power"));
    gPowerTransition=1; beginDisplayWake(); CHECK(!gWaking);
    gPowerTransition=0; frames=12; clockMs=20; beginDisplayWake();
    frames=13; clockMs=40; beginDisplayWake();
    CHECK(gWaking==1 && gWakeAt==20 && gWakeFrames==12);
    CHECK(!lid_backlight_wake_ready(true, gWakeFrames, frames, 20));
    CHECK(lid_backlight_wake_ready(true, gWakeFrames, ++frames, 40));
    gWaking=0; clockMs=100; beginDisplayWake();
    CHECK(gWakeAt==100 && gWakeFrames==14);
}

struct nw_wifi_status {unsigned state; unsigned char bssid[6];};
struct nw_bss_info {unsigned char bssid[6]; unsigned age_ms;};
constexpr unsigned NW_STA_UP=4, SHENG_PM_LOW_POWER=1, kEvScanDone=9;
static unsigned gScanning, gScanCursor, gWifiSleeping, gJoinPending, gLinkSuppressed, saving;
static unsigned gPower=1, stats[8], calls, wakes, events;
static uint64_t gNeighbourRefresh, gLastPsScanMs, gLinkUpMs=1;
static sheng_wifi_air gAir{};
static nw_bss_info nearby[2] = {{{1},0}, {{2},0}};
static int fail;
using thread_call_param_t = void *;
static unsigned effective_power_save() {return saving;}
static unsigned sheng_power_read_mode() {return 0;}
static uint64_t continuous_ms() {return clockMs;}
static int nw_wifi_bss_count() {return 2;}
static int nw_wifi_bss_get(int i, nw_bss_info *out) {*out=nearby[i]; return 0;}
static int nw_wifi_scan_frequencies(void *ssid, unsigned len, void *freq, unsigned count) {
    CHECK(!ssid && !len && !freq && !count); ++calls; return fail;
}
static void scanStat(unsigned i) {++stats[i];}
static void sheng_wifi_wake() {++wakes;}
static void post_event(unsigned ev, void *, int) {CHECK(ev==kEvScanDone); ++events;}
#include "neighbours.inc"
#include "cache.inc"
static void wifi() {
    nw_wifi_status st{NW_STA_UP, {1}};
    auto ask = [&](uint64_t now) { clockMs=now; refreshCachedNeighbours(st); };
    ask(60001); CHECK(!calls);
    nearby[1].age_ms=60001;
    ask(15000); CHECK(!calls);
    gJoinPending=1; ask(15001); gJoinPending=0;
    gWifiSleeping=1; ask(15001); gWifiSleeping=0;
    gPower=0; ask(15001); gPower=1;
    CHECK(!calls);
    ask(15001); CHECK(calls==1 && stats[2]==1 && wakes==1 && gScanning==1);
    cached_scan_done(nullptr,nullptr); CHECK(gScanning==1 && !events);
    ask(75001); CHECK(calls==1);
    gScanning=2; cached_scan_done(nullptr,nullptr); CHECK(!gScanning && events==1);
    ask(75000); CHECK(calls==1);
    fail=1; ask(75001); CHECK(calls==2 && !gScanning && stats[3]==1 && wakes==1);
    saving=1; fail=0; ask(195000); CHECK(calls==2);
    ask(195001); CHECK(calls==3 && wakes==2);
    CHECK(!sheng_wifi_refresh_due(10,11,0,0,false,false,false));
    CHECK(!sheng_wifi_refresh_due(20000,1,30000,0,false,false,false));
}
int main() {
    keys(); wifi();
    ShengChargeFlow flow{};
    CHECK(flow.inputMw(8596,587)==5046 && flow.inputMw(8399,1491)==12523);
    CHECK(flow.inputMw(5000,-1)==-1 && flow.inputMw(0,0)==-1 && flow.inputMw(5000,0)==0);
    CHECK(flow.inputMw(INT32_MAX, INT32_MAX)==-1);
    flow.update(0,true,7000);
    for (int i=1; i<=15; ++i) flow.update(i*60000ull,true,7000+i*10);
    CHECK(flow.elapsed==900 && flow.samples==16 && flow.deltaMah==150);
    flow.update(1080001,true,7300); CHECK(flow.samples==1 && !flow.deltaMah);
    flow.update(1081001,true,7290); CHECK(flow.deltaMah==-10);
    flow.update(1082001,false,0); CHECK(!flow.active && !flow.samples);
    flow.update(2000,true,1000); flow.update(1000,true,900);
    CHECK(flow.samples==1 && !flow.deltaMah);
    std::printf("PASS charging, key, sleep, display and Wi-Fi: %u checks\n", checks);
}
