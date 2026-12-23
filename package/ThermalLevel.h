/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* macOS thermal pressure bridge and wire helpers for the independent ShengThermal
 * policy. The daemon/AppleSMCSensorDispatcher protocol stays unchanged:
 * selector 0 count, selector 1 key codes (mTPL), selector 2 values, selector 3 write. */
#ifndef SHENG_THERMAL_LEVEL_H
#define SHENG_THERMAL_LEVEL_H

#include "ThermalProbe.h"
#include "ShengThermal.h"

#ifndef SHENG_THERMAL_RO_CONST
#ifdef __APPLE__
#define SHENG_THERMAL_RO_CONST __attribute__((section("__DATA_CONST,__const")))
#else
#define SHENG_THERMAL_RO_CONST
#endif
#endif

enum {
    THERMAL_LEVEL_SEL_COUNT = 0,
    THERMAL_LEVEL_SEL_KEYS = 1,
    THERMAL_LEVEL_SEL_VALUES = 2,
    THERMAL_LEVEL_SEL_WRITE = 3,
    THERMAL_LEVEL_SELECTORS = 4,
    THERMAL_LEVEL_SLOTS = 15,
    THERMAL_LEVEL_ARRAY_BYTES = 4 * THERMAL_LEVEL_SLOTS,
    THERMAL_LEVEL_WRITE_BYTES = 88,
    THERMAL_LEVEL_WRITE_PAIRS = 5,
    THERMAL_LEVEL_KEYS = 1
};
#define THERMAL_LEVEL_KEY_MTPL 0x6d54504cu
#define THERMAL_LEVEL_ENTITLEMENT "com.apple.private.smcsensor.user-access"

enum {
    THERMAL_LEVEL_NOMINAL = SHENG_THERMAL_STAGE_NOMINAL,
    THERMAL_LEVEL_MODERATE = SHENG_THERMAL_STAGE_MODERATE,
    THERMAL_LEVEL_HEAVY = SHENG_THERMAL_STAGE_HEAVY,
    THERMAL_LEVEL_TRAPPING = SHENG_THERMAL_STAGE_TRAPPING,
    THERMAL_LEVEL_SLEEPING = SHENG_THERMAL_STAGE_SLEEPING
};
static const char *const thermal_level_name[5] = {
    "nominal", "moderate", "heavy", "trapping", "sleeping"
};

static inline void thermal_level_fill_keys(uint32_t out[THERMAL_LEVEL_SLOTS])
{
    for (unsigned i = 0; i < THERMAL_LEVEL_SLOTS; ++i) out[i] = 0u;
    out[0] = THERMAL_LEVEL_KEY_MTPL;
}

static inline void thermal_level_fill_values(uint32_t out[THERMAL_LEVEL_SLOTS], unsigned level)
{
    for (unsigned i = 0; i < THERMAL_LEVEL_SLOTS; ++i) out[i] = 0u;
    out[0] = level;
}

/* Only actual trapping/sleeping becomes an IOPM thermal warning. Nominal through
 * Heavy update the SMC/notify pressure level without ThermalTrap popups. */
static inline uint32_t thermal_level_iopm_warning(unsigned stage)
{
    switch (stage) {
    case SHENG_THERMAL_STAGE_TRAPPING: return 100u;
    case SHENG_THERMAL_STAGE_SLEEPING: return 110u;
    default: return 0u;
    }
}

enum {THERMAL_LEVEL_CLIENTS = 4, THERMAL_LEVEL_WRITTEN = 4};
struct thermal_level_use {
    uint32_t opens, refused, closes;
    struct {int32_t pid; uint32_t reads;} client[THERMAL_LEVEL_CLIENTS];
    uint32_t other_reads;
    uint32_t counts, lists;
    uint32_t writes, write_keys, bad_writes;
    uint32_t written[THERMAL_LEVEL_WRITTEN];
    uint32_t unsupported, last_unsupported;
};

static inline void thermal_level_use_read(struct thermal_level_use *u, int32_t pid)
{
    for (unsigned i = 0; i < THERMAL_LEVEL_CLIENTS; ++i) {
        if (u->client[i].reads && u->client[i].pid != pid) continue;
        u->client[i].pid = pid;
        u->client[i].reads++;
        return;
    }
    u->other_reads++;
}

static inline int thermal_level_use_write(struct thermal_level_use *u, const uint8_t *request)
{
    const unsigned pairs = request[0];
    u->writes++;
    if (pairs > THERMAL_LEVEL_WRITE_PAIRS) {
        u->bad_writes++;
        return 0;
    }
    for (unsigned p = 0; p < pairs; ++p) {
        const uint8_t *at = request + 8 + 16 * p;
        const uint32_t key = (uint32_t)at[0] | (uint32_t)at[1] << 8 |
                             (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
        unsigned known = 0;
        u->write_keys++;
        for (unsigned i = 0; i < THERMAL_LEVEL_WRITTEN; ++i) known |= u->written[i] == key;
        if (known) continue;
        for (unsigned i = THERMAL_LEVEL_WRITTEN - 1; i > 0; --i) u->written[i] = u->written[i - 1];
        u->written[0] = key;
    }
    return 1;
}

static inline unsigned thermal_level_put_key(char *row, unsigned n, unsigned size, uint32_t key)
{
    char text[5];
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned c = key >> (24 - 8 * i) & 0xff;
        text[i] = c > 0x20 && c < 0x7f ? (char)c : '?';
    }
    text[4] = 0;
    return thermal_put(row, n, size, "%s", text);
}

/* [thermal level] st=<service state> level=<0..4> <name> skin=<mC>
 * cpu=<step>/<cap_kHz> ... gpu=<monitor>/<maxLevel> phys=<cpu>/<gpu>/<ddr>/<cpuss>/<other>
 * then the persistent service usage counters. */
static inline unsigned thermal_level_row(char *row, unsigned size, int state,
                                         const ShengThermalState *st,
                                         const ShengThermalOutput *thermal,
                                         const struct thermal_level_use *u)
{
    static const char head[] SHENG_THERMAL_RO_CONST =
        "[thermal level] st=%d level=%u %s skin=%d cpu=%u/%u,%u/%u,%u/%u gpu=%u/%u phys=%u/%u/%u/%u/%u | n=%u | open %u/%u/%u | reads";
    static const char tail[] SHENG_THERMAL_RO_CONST =
        " +%u | count %u list %u | write %u/%u/%u | other %u/%u";
    const unsigned stage = thermal->stage < 5u ? thermal->stage : 0u;
    unsigned n = thermal_put(row, 0, size, head, state, stage,
                             thermal->stage < 5u ? thermal_level_name[stage] : "?",
                             thermal->skin_mc,
                             (unsigned)thermal->cpu_step[0], thermal->cpu_cap_khz[0],
                             (unsigned)thermal->cpu_step[1], thermal->cpu_cap_khz[1],
                             (unsigned)thermal->cpu_step[2], thermal->cpu_cap_khz[2],
                             (unsigned)thermal->gpu_monitor_state, (unsigned)thermal->gpu_max_level,
                             (unsigned)thermal->cpu_emergency_max,
                             (unsigned)thermal->gpu_emergency_state,
                             (unsigned)thermal->ddr_state,
                             (unsigned)thermal->cpuss_state,
                             (unsigned)thermal->other_state,
                             st->rounds,
                             u->opens, u->refused, u->closes);
    for (unsigned i = 0; i < THERMAL_LEVEL_CLIENTS; ++i)
        if (u->client[i].reads)
            n = thermal_put(row, n, size, " %d:%u", u->client[i].pid, u->client[i].reads);
    n = thermal_put(row, n, size, tail, u->other_reads, u->counts, u->lists,
                    u->writes, u->write_keys, u->bad_writes, u->unsupported, u->last_unsupported);
    for (unsigned i = 0; i < THERMAL_LEVEL_WRITTEN; ++i)
        if (u->written[i]) {
            n = thermal_put(row, n, size, " ");
            n = thermal_level_put_key(row, n, size, u->written[i]);
        }
    return n;
}

#endif
