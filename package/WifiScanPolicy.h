// SPDX-License-Identifier: BSD-2-Clause-Patent
// What WifiNet.cpp does with the networks the Wi-Fi module holds and with a scan request while a network is joined. Host-tested by
// tests/wifi_scan_policy_host.c.
// - The module holds the networks of its last scan, each with the time since it was last heard (nw_wifi_bss_get). The system's list
//   of networks shows what a scan hands it, of any age, so a held network not heard for SHENG_WIFI_HELD_MS is not handed out: one
//   whose access point went out of range leaves the list. The joined network reads an age of 0 while its link is up.
// - While a join is under way, and for SHENG_WIFI_LINK_SETTLE_MS after the link came up, a scan is answered from the held networks:
//   off the channel the access point's handshake frames and the DHCP answers are missed.
// - On a settled link a scan goes on the air; the firmware returns to the access point's channel between the channels it visits.
//   The system asks for the channels in batches and several of its clients ask in turn, about every 7 s in all, so a request whose
//   channels were all on the air within SHENG_WIFI_RESCAN_MS is answered from the held networks.
#ifndef SHENG_WIFI_SCAN_POLICY_H
#define SHENG_WIFI_SCAN_POLICY_H
#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#define SHENG_WIFI_HELD_MS 60000u
#define SHENG_WIFI_LINK_SETTLE_MS 15000u
#define SHENG_WIFI_RESCAN_MS 20000u
#define SHENG_WIFI_AIR_CHANNELS 64u
#define SHENG_WIFI_SCAN_SNAPSHOT_MAX 128u
#define SHENG_WIFI_SCAN_AGE_SLACK_MS 5u

// When each channel was last scanned on the air, in ms of a clock that starts above 0; 0: not yet. Zero-initialised.
struct sheng_wifi_air {
    uint64_t every_ms;                           // a scan that named no channel: every channel
    uint32_t mhz[SHENG_WIFI_AIR_CHANNELS];
    uint64_t at_ms[SHENG_WIFI_AIR_CHANNELS];
};
// The BSS entries visible before a live scan, without the joined network. Ages are stamped at the
// call and compared with the list published when the scan completes; the limit matches the module's
// UI snapshot capacity.
struct sheng_wifi_bss_stamp {
    uint8_t bssid[6];
    uint16_t unused;
    uint32_t freq_mhz;
    uint32_t age_ms;
};
struct sheng_wifi_bss_snapshot {
    uint64_t started_ms;
    uint32_t count;
    uint32_t active;
    struct sheng_wifi_bss_stamp entry[SHENG_WIFI_SCAN_SNAPSHOT_MAX];
};
enum sheng_wifi_link {ShengWifiLinkNone, ShengWifiLinkJoining, ShengWifiLinkUp};

static inline bool sheng_wifi_held_stale(uint32_t age_ms) {return age_ms > SHENG_WIFI_HELD_MS;}

static inline void sheng_wifi_bss_snapshot_prepare(struct sheng_wifi_bss_snapshot *snapshot)
{
    snapshot->started_ms = 0;
    snapshot->count = 0;
    snapshot->active = 0;
}

static inline void sheng_wifi_bss_snapshot_note(struct sheng_wifi_bss_snapshot *snapshot, const uint8_t bssid[6],
                                                uint32_t freq_mhz, uint32_t age_ms)
{
    if (snapshot->count >= SHENG_WIFI_SCAN_SNAPSHOT_MAX) return;
    struct sheng_wifi_bss_stamp *entry = &snapshot->entry[snapshot->count++];
    for (unsigned i = 0; i < 6; ++i) entry->bssid[i] = bssid[i];
    entry->unused = 0;
    entry->freq_mhz = freq_mhz;
    entry->age_ms = age_ms;
}

static inline void sheng_wifi_bss_snapshot_begin(struct sheng_wifi_bss_snapshot *snapshot, uint64_t now_ms)
{
    snapshot->started_ms = now_ms;
    snapshot->active = 1;
}

static inline void sheng_wifi_bss_snapshot_clear(struct sheng_wifi_bss_snapshot *snapshot)
{
    sheng_wifi_bss_snapshot_prepare(snapshot);
}

// A new BSS, or one whose age shows it was heard during this scan. WifiScanPolicy.h is also
// compiled for the host, so keep this independent of WifiNet.cpp's logging and clocks.
static inline bool sheng_wifi_scan_cache_entry_changed(const struct sheng_wifi_bss_snapshot *snapshot,
                                                        const uint8_t bssid[6], uint32_t freq_mhz,
                                                        uint32_t age_ms, uint64_t now_ms)
{
    if (!snapshot->active) return false;
    const uint64_t elapsed_ms = now_ms >= snapshot->started_ms ? now_ms - snapshot->started_ms : 0;
    for (uint32_t i = 0; i < snapshot->count; ++i) {
        const struct sheng_wifi_bss_stamp *entry = &snapshot->entry[i];
        bool same = entry->freq_mhz == freq_mhz;
        for (unsigned j = 0; same && j < 6; ++j) same = entry->bssid[j] == bssid[j];
        if (!same) continue;
        const uint64_t now_age = age_ms;
        return now_age + SHENG_WIFI_SCAN_AGE_SLACK_MS < entry->age_ms ||
               now_age + SHENG_WIFI_SCAN_AGE_SLACK_MS < elapsed_ms;
    }
    return true;
}

// Cached requests must still complete synchronously. Permit one background
// refresh on demand when all visible neighbours have aged out, never a poll.
static inline bool sheng_wifi_refresh_due(uint64_t now, uint64_t link_up, uint64_t last_scan,
                                          uint64_t last_attempt, bool saving, bool busy, bool sleeping)
{
    const uint64_t interval = saving ? 120000u : 60000u;
    if (busy || sleeping || !link_up || now < link_up || now - link_up < SHENG_WIFI_LINK_SETTLE_MS) return false;
    if (last_scan && (now < last_scan || now - last_scan < interval)) return false;
    if (last_attempt && (now < last_attempt || now - last_attempt < interval)) return false;
    return true;
}

// A scan of these channels (count 0: of every channel) went on the air at now_ms. A channel beyond the places takes the oldest one.
static inline void sheng_wifi_air_mark(struct sheng_wifi_air *air, const uint32_t *mhz, size_t count, uint64_t now_ms)
{
    if (!count) {
        air->every_ms = now_ms;
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        size_t place = 0;
        for (size_t slot = 0; slot < SHENG_WIFI_AIR_CHANNELS; ++slot) {
            if (air->mhz[slot] == mhz[i]) {
                place = slot;
                break;
            }
            if (air->at_ms[slot] < air->at_ms[place]) place = slot;   // an empty place is the oldest
        }
        air->mhz[place] = mhz[i];
        air->at_ms[place] = now_ms;
    }
}

static inline bool sheng_wifi_air_recent(uint64_t at_ms, uint64_t now_ms)
{
    return at_ms && now_ms >= at_ms && now_ms - at_ms < SHENG_WIFI_RESCAN_MS;
}

// Whether a scan request goes on the air. link_ms: how long the link has been up; held: there are held networks to answer with;
// mhz, count: the channels asked for (count 0: every channel).
static inline bool sheng_wifi_scan_on_air(const struct sheng_wifi_air *air, enum sheng_wifi_link link, uint64_t link_ms, bool held,
                                          const uint32_t *mhz, size_t count, uint64_t now_ms)
{
    if (link == ShengWifiLinkNone || !held) return true;
    if (link == ShengWifiLinkJoining || link_ms < SHENG_WIFI_LINK_SETTLE_MS) return false;
    if (sheng_wifi_air_recent(air->every_ms, now_ms)) return false;
    if (!count) return true;
    for (size_t i = 0; i < count; ++i) {
        size_t slot = 0;
        while (slot < SHENG_WIFI_AIR_CHANNELS && air->mhz[slot] != mhz[i]) ++slot;
        if (slot == SHENG_WIFI_AIR_CHANNELS || !sheng_wifi_air_recent(air->at_ms[slot], now_ms)) return true;
    }
    return false;
}
#endif
