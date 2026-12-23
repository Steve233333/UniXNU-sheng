/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Independent system thermal manager for the sheng board (SM8550).
 *
 * Physical inputs are the three SM8550 TSENS controllers plus the PMK8550
 * ADC thermistors.  Two stock Xiaomi profiles are combined here, never in the
 * charging policy:
 *
 *   thermal-normal.conf:
 *     VIRTUAL-SENSOR = (373*battery + 1000*quiet + 66*charger0
 *                       - 716*wifi + 248*cpu_adc)/1000 + 865
 *     SS-CPU0, SS-CPU3, SS-CPU7, MONITOR-GPU cooling tables.
 *
 *   vendor_boot DTB:
 *     CPU emergency trips 108/8 C, 110/10 C, reset monitor 115/5 C;
 *     GPU 95/5 C and reset 115/5 C; DDR 90/5 C and reset 115/5 C;
 *     CPUSS/AOSS reset 115/5 C; critical 125 C.
 *
 * Battery temperature is included only as one term of the system skin model.
 * The charge controller does not consume any output from this file. */
#ifndef SHENG_THERMAL_H
#define SHENG_THERMAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHENG_THERMAL_TEMP_NONE ((int32_t)-2147483647 - 1)

enum {
    SHENG_THERMAL_IN_TSENS = 1u << 0,
    SHENG_THERMAL_IN_BOARD = 1u << 1,
    SHENG_THERMAL_IN_PANEL_OFF = 1u << 2,
    SHENG_THERMAL_IN_SLEEPING = 1u << 3
};

enum {
    SHENG_THERMAL_STAGE_NOMINAL = 0,
    SHENG_THERMAL_STAGE_MODERATE = 1,
    SHENG_THERMAL_STAGE_HEAVY = 2,
    SHENG_THERMAL_STAGE_TRAPPING = 3,
    SHENG_THERMAL_STAGE_SLEEPING = 4
};

enum {
    SHENG_THERMAL_CPU_DOMAIN_D0 = 0,
    SHENG_THERMAL_CPU_DOMAIN_D1 = 1,
    SHENG_THERMAL_CPU_DOMAIN_D2 = 2,
    SHENG_THERMAL_CPU_DOMAINS = 3
};

enum {
    SHENG_THERMAL_REASON_CPU3_STEP = 1u << 0,
    SHENG_THERMAL_REASON_CPU7_STEP = 1u << 1,
    SHENG_THERMAL_REASON_GPU_MONITOR = 1u << 2,
    SHENG_THERMAL_REASON_CPU_PHYS = 1u << 3,
    SHENG_THERMAL_REASON_GPU_PHYS = 1u << 4,
    SHENG_THERMAL_REASON_DDR_PHYS = 1u << 5,
    SHENG_THERMAL_REASON_CPUSS_PHYS = 1u << 6,
    SHENG_THERMAL_REASON_OTHER_PHYS = 1u << 7,
    SHENG_THERMAL_REASON_CRITICAL = 1u << 8,
    SHENG_THERMAL_REASON_SKIN_FALLBACK = 1u << 9
};

typedef struct {
    uint32_t flags;
    int32_t cpu_mc[SHENG_THERMAL_CPU_DOMAINS];
    int32_t gpu_mc;
    int32_t cpuss_mc;
    int32_t other_mc;
    int32_t ddr_mc;
    int32_t battery_mc;
    int32_t quiet_mc;
    int32_t cpu_adc_mc;
    int32_t wifi_mc;
    int32_t charger0_mc;
    uint64_t now_ms;
} ShengThermalInput;

typedef struct {
    int32_t skin_mc;
    uint32_t cpu_cap_khz[SHENG_THERMAL_CPU_DOMAINS]; /* 0 = no stock table cap */
    uint8_t cpu_step[SHENG_THERMAL_CPU_DOMAINS];
    uint8_t gpu_monitor_state; /* stock cooling state: 0, 1, 2 or 4 */
    uint8_t gpu_max_level;     /* Adreno OPP ceiling: 8, 6, 4 or 2; emergency 1 */
    uint8_t cpu_safety_pct[SHENG_THERMAL_CPU_DOMAINS];
    uint8_t cpu_emergency_max;
    uint8_t gpu_emergency_state;
    uint8_t ddr_state;
    uint8_t cpuss_state;
    uint8_t other_state;
    uint8_t stage;
    uint16_t reason_mask;
} ShengThermalOutput;

typedef struct {
    uint8_t initialized;
    uint8_t cpu0_step;
    uint8_t cpu3_step;
    uint8_t cpu7_step;
    uint8_t gpu_monitor_step;
    uint8_t cpu_phys_step[SHENG_THERMAL_CPU_DOMAINS];
    uint8_t gpu_phys_step;
    uint8_t ddr_step;
    uint8_t cpuss_step;
    uint8_t other_step;
    uint8_t critical_active;
    uint8_t critical_sustained;
    uint8_t skin_glitch_streak;
    uint8_t last_stage;
    uint32_t rounds;
    uint32_t changes;
    int32_t skin_mc;
    uint64_t critical_since_ms;
} ShengThermalState;

/* Stock thermal-normal.conf tables. */
static const int32_t kShengThermalCpu3Trig[9] = {
    39000, 39500, 41000, 43000, 44000, 45000, 46000, 47000, 48000
};
static const int32_t kShengThermalCpu3Clr[9] = {
    37000, 39000, 40000, 41000, 43000, 44000, 45000, 46000, 47000
};
static const uint32_t kShengThermalCpu3TargetKhz[9] = {
    2188800u, 1651200u, 1651200u, 1536000u, 1401600u,
    1286400u, 1171200u, 844800u, 614400u
};
static const int32_t kShengThermalCpu7Trig[9] = {
    39000, 39500, 41000, 43000, 44000, 45000, 46000, 47000, 48000
};
static const int32_t kShengThermalCpu7Clr[9] = {
    37000, 39000, 40000, 41000, 43000, 44000, 45000, 46000, 47000
};
static const uint32_t kShengThermalCpu7TargetKhz[9] = {
    2092800u, 1593600u, 1593600u, 1478400u, 1363200u,
    1248000u, 1132800u, 998400u, 729600u
};
static const int32_t kShengThermalGpuMonTrig[3] = {25000, 35000, 45000};
static const int32_t kShengThermalGpuMonClr[3] = {22000, 32000, 42000};
static const uint8_t kShengThermalGpuMonState[3] = {1, 2, 4};
static const uint8_t kShengThermalGpuMonMaxLevel[4] = {8, 6, 4, 2};

typedef struct {
    int32_t trig_mc;
    int32_t hysteresis_mc;
} ShengThermalTrip;

/* Stock vendor_boot DTB trips. */
static const ShengThermalTrip kShengThermalCpuTrips[3] = {
    {108000, 8000}, {110000, 10000}, {115000, 5000}
};
static const ShengThermalTrip kShengThermalGpuTrips[2] = {
    {95000, 5000}, {115000, 5000}
};
static const ShengThermalTrip kShengThermalDdrTrips[2] = {
    {90000, 5000}, {115000, 5000}
};
static const ShengThermalTrip kShengThermalCpussTrips[1] = {{115000, 5000}};
static const ShengThermalTrip kShengThermalOtherTrips[1] = {{115000, 5000}};

static inline void sheng_thermal_init(ShengThermalState *st)
{
    if (!st) return;
    for (unsigned i = 0; i < sizeof(*st); ++i) ((uint8_t *)st)[i] = 0u;
    st->skin_mc = SHENG_THERMAL_TEMP_NONE;
}

static inline uint8_t sheng_thermal_step_table(uint8_t step,
                                                const int32_t *trig,
                                                const int32_t *clr,
                                                unsigned count,
                                                int32_t mc)
{
    if (mc == SHENG_THERMAL_TEMP_NONE) return step;
    while (step < count && mc >= trig[step]) ++step;
    while (step > 0u && mc <= clr[step - 1u]) --step;
    return step;
}

static inline uint8_t sheng_thermal_trip_flags(uint16_t *flags,
                                               const ShengThermalTrip *trips,
                                               unsigned count,
                                               int32_t mc)
{
    if (mc == SHENG_THERMAL_TEMP_NONE) {
        uint16_t f = *flags;
        for (int i = (int)count - 1; i >= 0; --i) if (f & (uint16_t)(1u << (unsigned)i)) return (uint8_t)(i + 1);
        return 0u;
    }
    uint16_t f = *flags;
    for (unsigned i = 0; i < count; ++i) {
        if (mc >= trips[i].trig_mc)
            f |= (uint16_t)(1u << i);
        else if (mc <= trips[i].trig_mc - trips[i].hysteresis_mc)
            f &= (uint16_t)~(1u << i);
    }
    *flags = f;
    for (int i = (int)count - 1; i >= 0; --i)
        if (f & (uint16_t)(1u << (unsigned)i)) return (uint8_t)(i + 1);
    return 0u;
}

static inline int32_t sheng_thermal_max3(int32_t a, int32_t b, int32_t c)
{
    int32_t m = SHENG_THERMAL_TEMP_NONE;
    if (a != SHENG_THERMAL_TEMP_NONE && (m == SHENG_THERMAL_TEMP_NONE || a > m)) m = a;
    if (b != SHENG_THERMAL_TEMP_NONE && (m == SHENG_THERMAL_TEMP_NONE || b > m)) m = b;
    if (c != SHENG_THERMAL_TEMP_NONE && (m == SHENG_THERMAL_TEMP_NONE || c > m)) m = c;
    return m;
}

static inline int32_t sheng_thermal_system_skin(const ShengThermalInput *in,
                                                uint8_t *fallback)
{
    if ((in->flags & SHENG_THERMAL_IN_BOARD) != 0u) {
        const int64_t weighted =
            373ll  * (int64_t)in->battery_mc +
            1000ll * (int64_t)in->quiet_mc +
            66ll   * (int64_t)in->charger0_mc -
            716ll  * (int64_t)in->wifi_mc +
            248ll  * (int64_t)in->cpu_adc_mc;
        if (fallback) *fallback = 0u;
        return (int32_t)(weighted / 1000ll + 865ll);
    }
    int32_t hot = sheng_thermal_max3(in->cpu_mc[0], in->cpu_mc[1], in->cpu_mc[2]);
    hot = sheng_thermal_max3(hot, in->gpu_mc, in->cpuss_mc);
    hot = sheng_thermal_max3(hot, in->other_mc, SHENG_THERMAL_TEMP_NONE);
    if (fallback) *fallback = hot != SHENG_THERMAL_TEMP_NONE ? 1u : 0u;
    return hot;
}

static inline void sheng_thermal_step(ShengThermalState *st,
                                      const ShengThermalInput *in,
                                      ShengThermalOutput *out)
{
    if (!st || !in || !out) return;
    for (unsigned i = 0; i < sizeof(*out); ++i) ((uint8_t *)out)[i] = 0u;
    if (!st->initialized) {
        st->initialized = 1u;
        st->skin_mc = SHENG_THERMAL_TEMP_NONE;
    }

    uint8_t fallback = 0u;
    int32_t rawSkin = sheng_thermal_system_skin(in, &fallback);
    if (rawSkin == SHENG_THERMAL_TEMP_NONE) {
        rawSkin = st->skin_mc;
    } else if (st->skin_mc != SHENG_THERMAL_TEMP_NONE) {
        int32_t diff = rawSkin - st->skin_mc;
        if (diff < 0) diff = -diff;
        if (diff >= 10001 && st->skin_glitch_streak < 2u) {
            ++st->skin_glitch_streak;
            rawSkin = st->skin_mc;
        } else {
            st->skin_glitch_streak = 0u;
        }
    }
    st->skin_mc = rawSkin;
    out->skin_mc = rawSkin;

    /* thermal-normal.conf SS-CPU0 / SS-CPU3 / SS-CPU7. */
    if (rawSkin != SHENG_THERMAL_TEMP_NONE) {
        if (st->cpu0_step == 0u) {
            if (rawSkin >= 48000) st->cpu0_step = 1u;
        } else if (rawSkin <= 45000) {
            st->cpu0_step = 0u;
        }
        const uint8_t cpu3 = sheng_thermal_step_table(
            st->cpu3_step, kShengThermalCpu3Trig, kShengThermalCpu3Clr, 9u, rawSkin);
        const uint8_t cpu7 = sheng_thermal_step_table(
            st->cpu7_step, kShengThermalCpu7Trig, kShengThermalCpu7Clr, 9u, rawSkin);
        if (cpu3 != st->cpu3_step) {
            st->cpu3_step = cpu3;
            out->reason_mask |= SHENG_THERMAL_REASON_CPU3_STEP;
        }
        if (cpu7 != st->cpu7_step) {
            st->cpu7_step = cpu7;
            out->reason_mask |= SHENG_THERMAL_REASON_CPU7_STEP;
        }
        const uint8_t gm = sheng_thermal_step_table(
            st->gpu_monitor_step, kShengThermalGpuMonTrig, kShengThermalGpuMonClr, 3u, rawSkin);
        if (gm != st->gpu_monitor_step) {
            st->gpu_monitor_step = gm;
            out->reason_mask |= SHENG_THERMAL_REASON_GPU_MONITOR;
        }
    }
    out->cpu_step[0] = st->cpu0_step;
    out->cpu_step[1] = st->cpu3_step;
    out->cpu_step[2] = st->cpu7_step;
    out->cpu_cap_khz[0] = st->cpu0_step ? 1017600u : 0u;
    out->cpu_cap_khz[1] = st->cpu3_step ? kShengThermalCpu3TargetKhz[st->cpu3_step - 1u] : 0u;
    out->cpu_cap_khz[2] = st->cpu7_step ? kShengThermalCpu7TargetKhz[st->cpu7_step - 1u] : 0u;
    out->gpu_monitor_state = st->gpu_monitor_step
        ? kShengThermalGpuMonState[st->gpu_monitor_step - 1u] : 0u;
    out->gpu_max_level = st->gpu_monitor_step
        ? kShengThermalGpuMonMaxLevel[st->gpu_monitor_step] : 8u;

    /* Physical TSENS emergency trips from the stock DTB. */
    static const uint8_t kSafetyPct[4] = {100u, 85u, 65u, 50u};
    uint16_t flags = 0u;
    uint8_t cpuEmergencyMax = 0u;
    for (unsigned d = 0; d < SHENG_THERMAL_CPU_DOMAINS; ++d) {
        flags = 0u;
        for (unsigned b = 0; b < st->cpu_phys_step[d] && b < 3u; ++b) flags |= (uint16_t)(1u << b);
        st->cpu_phys_step[d] = sheng_thermal_trip_flags(
            &flags, kShengThermalCpuTrips, 3u, in->cpu_mc[d]);
        out->cpu_safety_pct[d] = kSafetyPct[st->cpu_phys_step[d] > 3u ? 3u : st->cpu_phys_step[d]];
        if (st->cpu_phys_step[d] > cpuEmergencyMax) cpuEmergencyMax = st->cpu_phys_step[d];
        if (st->cpu_phys_step[d]) out->reason_mask |= SHENG_THERMAL_REASON_CPU_PHYS;
    }
    out->cpu_emergency_max = cpuEmergencyMax;
    flags = 0u;
    for (unsigned b = 0; b < st->gpu_phys_step && b < 2u; ++b) flags |= (uint16_t)(1u << b);
    st->gpu_phys_step = sheng_thermal_trip_flags(&flags, kShengThermalGpuTrips, 2u, in->gpu_mc);
    out->gpu_emergency_state = st->gpu_phys_step;
    if (st->gpu_phys_step) {
        out->reason_mask |= SHENG_THERMAL_REASON_GPU_PHYS;
        if (out->gpu_max_level > 1u) out->gpu_max_level = 1u;
    }
    flags = 0u;
    for (unsigned b = 0; b < st->ddr_step && b < 2u; ++b) flags |= (uint16_t)(1u << b);
    st->ddr_step = sheng_thermal_trip_flags(&flags, kShengThermalDdrTrips, 2u, in->ddr_mc);
    out->ddr_state = st->ddr_step;
    if (st->ddr_step) out->reason_mask |= SHENG_THERMAL_REASON_DDR_PHYS;
    flags = 0u;
    for (unsigned b = 0; b < st->cpuss_step && b < 1u; ++b) flags |= (uint16_t)(1u << b);
    st->cpuss_step = sheng_thermal_trip_flags(&flags, kShengThermalCpussTrips, 1u, in->cpuss_mc);
    out->cpuss_state = st->cpuss_step;
    if (st->cpuss_step) out->reason_mask |= SHENG_THERMAL_REASON_CPUSS_PHYS;
    flags = 0u;
    for (unsigned b = 0; b < st->other_step && b < 1u; ++b) flags |= (uint16_t)(1u << b);
    st->other_step = sheng_thermal_trip_flags(&flags, kShengThermalOtherTrips, 1u, in->other_mc);
    out->other_state = st->other_step;
    if (st->other_step) out->reason_mask |= SHENG_THERMAL_REASON_OTHER_PHYS;

    const int32_t soc_max = sheng_thermal_max3(
        sheng_thermal_max3(in->cpu_mc[0], in->cpu_mc[1], in->cpu_mc[2]),
        sheng_thermal_max3(in->gpu_mc, in->cpuss_mc, in->other_mc),
        in->ddr_mc);
    if (soc_max != SHENG_THERMAL_TEMP_NONE && soc_max >= 125000) {
        if (!st->critical_active) {
            st->critical_active = 1u;
            st->critical_since_ms = in->now_ms;
        } else if (in->now_ms >= st->critical_since_ms &&
                   in->now_ms - st->critical_since_ms >= 3000u) {
            st->critical_sustained = 1u;
        }
    } else if (soc_max == SHENG_THERMAL_TEMP_NONE || soc_max <= 120000) {
        st->critical_active = 0u;
        st->critical_since_ms = 0u;
        if (soc_max != SHENG_THERMAL_TEMP_NONE) st->critical_sustained = 0u;
    }
    if (st->critical_sustained) out->reason_mask |= SHENG_THERMAL_REASON_CRITICAL;
    if (fallback) out->reason_mask |= SHENG_THERMAL_REASON_SKIN_FALLBACK;

    if (st->critical_sustained) {
        out->stage = SHENG_THERMAL_STAGE_SLEEPING;
    } else if (st->cpu_phys_step[0] >= 2u || st->cpu_phys_step[1] >= 2u ||
               st->cpu_phys_step[2] >= 2u || st->gpu_phys_step >= 1u ||
               st->cpuss_step >= 1u || st->ddr_step >= 2u) {
        out->stage = SHENG_THERMAL_STAGE_TRAPPING;
    } else if (st->cpu3_step >= 3u || st->gpu_monitor_step >= 3u ||
               st->cpu_phys_step[0] >= 1u || st->cpu_phys_step[1] >= 1u ||
               st->cpu_phys_step[2] >= 1u || st->ddr_step >= 1u ||
               st->other_step >= 1u) {
        out->stage = SHENG_THERMAL_STAGE_HEAVY;
    } else if (st->cpu0_step || st->cpu3_step || st->cpu7_step ||
               st->gpu_monitor_step >= 2u || out->cpu_safety_pct[0] < 100u ||
               out->cpu_safety_pct[1] < 100u || out->cpu_safety_pct[2] < 100u) {
        out->stage = SHENG_THERMAL_STAGE_MODERATE;
    } else {
        out->stage = SHENG_THERMAL_STAGE_NOMINAL;
    }
    if (st->rounds && out->stage != st->last_stage) ++st->changes;
    st->last_stage = out->stage;
    ++st->rounds;
}

#ifdef __cplusplus
}
#endif
#endif
