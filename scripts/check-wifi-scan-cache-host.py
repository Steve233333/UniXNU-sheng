#!/usr/bin/env python3
"""Host tests of WifiNet.cpp's SCAN_CACHE_UPDATED (event 15) publication."""
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'kits/sheng' if (ROOT / 'kits/sheng').is_dir() else ROOT / 'package'
source = (PACKAGE / 'WifiNet.cpp').read_text()


def section(start, end):
    return source.split(start, 1)[1].split(end, 1)[0]


events = section('// events\n', 'using channel')
visible = 'void visible_status(' + section('void visible_status(', '// ---- published scan cache changes ----')
cache = '// ---- published scan cache changes ----' + section(
    '// ---- published scan cache changes ----', '// ---- what the module tells us ----')
done = 'void on_scan_done(' + section('void on_scan_done(', '// A scan answered from the cache')

prefix = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#include "WifiScan.h"
#include "WifiScanPolicy.h"

enum { NW_STA_OFF, NW_STA_IDLE, NW_STA_SCANNING, NW_STA_AUTH, NW_STA_ASSOC, NW_STA_KEYS, NW_STA_UP };
struct nw_bss_info {
    uint8_t bssid[6];
    uint8_t ssid_len;
    uint8_t ssid[32];
    uint32_t freq_mhz;
    int8_t signal_dbm;
    uint16_t caps, beacon_int;
    uint32_t age_ms;
    uint16_t ie_len;
    uint8_t ie[384];
};
struct nw_wifi_status {
    uint32_t state;
    int32_t result;
    uint8_t bssid[6];
    uint8_t ssid_len;
    uint8_t ssid[32];
    uint32_t freq_mhz;
    int8_t signal_dbm;
    uint8_t mac[6];
    uint32_t channels, tx_rate_100kbps;
    uint8_t phy_mode, mcs, nss, bw_code;
};

static bool gPower = true, gLinkSuppressed;
static unsigned gScanning = 1, gScanCursor;
static struct { uint32_t mhz[SHENG_WIFI_SCAN_FREQUENCIES]; uint32_t count; bool wildcard, success; unsigned active; } gScanPending;
static uint32_t gWifiSleeping;
static uint64_t gNowMs;
static sheng_wifi_air gAir;
static sheng_wifi_bss_snapshot gScanCacheBefore;
static nw_wifi_status gPhysical;
static nw_bss_info gBss[8];
static int gBssCount;
static std::vector<uint32_t> gEvents;
static uint32_t gScanDiag[8];

static void scanStat(unsigned i) { ++gScanDiag[i]; }
static uint64_t continuous_ms() { return gNowMs; }
static void nw_wifi_status_get(nw_wifi_status *st) { *st = gPhysical; }
static int nw_wifi_teardown_pending() { return 0; }
static int nw_wifi_bss_count() { return gBssCount; }
static int nw_wifi_bss_get(int i, nw_bss_info *out) {
    if (i < 0 || i >= gBssCount) return -1;
    *out = gBss[i];
    return 0;
}
static void post_event(uint32_t code, const void *, size_t) { gEvents.push_back(code); }

void on_scan_done(int success);
void on_scan_cache_updated();
static void finish_scan(bool success = true) {
    gScanPending.active = 1;
    gScanPending.success = false;
    gScanPending.wildcard = false;
    on_scan_done(success);
    on_scan_cache_updated();
}

static void reset(uint32_t state = NW_STA_IDLE) {
    gEvents.clear();
    gBssCount = 0;
    memset(gBss, 0, sizeof gBss);
    sheng_wifi_bss_snapshot_clear(&gScanCacheBefore);
    gPower = true;
    gLinkSuppressed = false;
    gScanning = 1;
    gScanCursor = 7;
    gWifiSleeping = 0;
    gNowMs = 100000;
    memset(&gPhysical, 0, sizeof gPhysical);
    gPhysical.state = state;
}

static void add_bss(uint8_t id, uint32_t freq_mhz, uint32_t age_ms) {
    nw_bss_info &b = gBss[gBssCount++];
    b = {};
    b.bssid[0] = 0x02;
    b.bssid[5] = id;
    b.freq_mhz = freq_mhz;
    b.age_ms = age_ms;
}
'''

body = r'''
int main() {
    assert(kEvScanDone == 10 && kEvScanCacheUpdated == 15);

    // A live scan with unchanged ages publishes only its completion.
    reset();
    add_bss(1, 2412, 5000);
    begin_scan_cache_snapshot();
    assert(gScanCacheBefore.active && gScanCacheBefore.count == 1);
    gNowMs += 2000;
    gBss[0].age_ms = 7000;
    finish_scan();
    assert((gEvents == std::vector<uint32_t>{kEvScanDone}));
    assert(gScanning == 0 && gScanCursor == 0 && !gScanCacheBefore.active);

    // A non-connected neighbour heard during the scan publishes 10 first, then 15.
    reset();
    add_bss(1, 2412, 5000);
    begin_scan_cache_snapshot();
    gNowMs += 2000;
    gBss[0].age_ms = 800;
    finish_scan();
    assert((gEvents == std::vector<uint32_t>{kEvScanDone, kEvScanCacheUpdated}));

    // A BSS absent from the before snapshot is a changed published list.
    reset();
    add_bss(1, 2412, 5000);
    begin_scan_cache_snapshot();
    gNowMs += 1000;
    add_bss(2, 5180, 50);
    finish_scan();
    assert((gEvents == std::vector<uint32_t>{kEvScanDone, kEvScanCacheUpdated}));

    // The joined network reads age zero by contract and must not count as refreshed.
    reset(NW_STA_UP);
    gPhysical.bssid[0] = 0x02;
    gPhysical.bssid[5] = 1;
    add_bss(1, 2412, 0);
    begin_scan_cache_snapshot();
    assert(gScanCacheBefore.count == 0);
    gNowMs += 5000;
    finish_scan();
    assert((gEvents == std::vector<uint32_t>{kEvScanDone}));

    // Power-off and sleep suppress the cache notification while keeping the scan completion.
    reset();
    add_bss(1, 2412, 5000);
    begin_scan_cache_snapshot();
    gNowMs += 1000;
    gBss[0].age_ms = 50;
    gPower = false;
    finish_scan();
    assert((gEvents == std::vector<uint32_t>{kEvScanDone}) && !gScanCacheBefore.active);

    reset();
    add_bss(1, 2412, 5000);
    begin_scan_cache_snapshot();
    gNowMs += 1000;
    gBss[0].age_ms = 50;
    gWifiSleeping = 1;
    finish_scan();
    assert((gEvents == std::vector<uint32_t>{kEvScanDone}));

    gScanCacheBefore.active = 0;
    gEvents.clear();
    finish_scan();
    finish_scan(false);
    assert((gEvents == std::vector<uint32_t>{kEvScanDone, kEvScanDone}));
}
'''

with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'wifi-scan-cache-host'
    unit = Path(tmp) / 'test.cpp'
    unit.write_text(prefix + events + visible + cache + done + body)
    sanitize = [] if os.environ.get('SHENG_NO_SANITIZE') == '1' else ['-fsanitize=address,undefined']
    build = subprocess.run([
        'clang++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
        *sanitize, '-I', str(ROOT / 'drivers/Ath12kWifi/include'),
        '-I', str(PACKAGE), str(unit), '-o', str(exe),
    ], capture_output=True, text=True)
    if build.returncode != 0:
        raise SystemExit(build.stderr)
    result = subprocess.run([str(exe)], capture_output=True, text=True)

if result.returncode != 0:
    raise SystemExit(result.stderr or result.stdout or 'FAIL: wifi scan cache host tests')
print('PASS: wifi scan cache event 15 host tests')
