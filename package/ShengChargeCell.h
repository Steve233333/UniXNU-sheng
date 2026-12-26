/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Xiaomi sheng cell-side charging envelope and hard safety guards.
 *
 * Alongside the stock sheng DTBO xm_battmngr node values:
 *   xm,fcc-max-ua             = 12.3 A (ADSP ceiling; the AP official PID requests up to 22 A)
 *   xm,icl-max-ua             = 2.8 A
 *   xm,ffc_cv                 = 4.53 V
 *   xm,charger-jeita-fcc-ranges:
 *     -10..0 C  984 mA,   0.1..5 C  1968 mA,  5.1..10 C  4920 mA,
 *      10.1..15 C 7872 mA, 15.1..47.9 C 12100 mA, 48..58 C 4920 mA.
 *   xm,charger-jeita-fv-ranges: 4.48 V, dropping to 4.10 V in 48..58 C.
 *
 * The normal 15.1..47.9 C band uses the official Xiaomi charging-PID request
 * ceiling (22 A) so the AP no longer duplicates the ADSP's lower hardware
 * ceiling.  ADSP still enforces its own xm,fcc-max-ua / thermal limits and
 * reports the actual ACK.  Cold/hot JEITA regions, NTC guards, SoC/voltage
 * taper and full-charge latch remain hard AP-side safety bounds.
 * The system CPU/GPU thermal-pressure state is deliberately absent: it drives
 * ShengThermal performance limits only and never writes charging policy. */
#ifndef SHENG_CHARGE_CELL_H
#define SHENG_CHARGE_CELL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHENG_CC_TEMP_NONE             ((int32_t)-2147483647 - 1)
#define SHENG_CC_FCC_MAX_UA            22000000u
#define SHENG_CC_FCC_MIN_UA            300000u
#define SHENG_CC_FCC_FALLBACK_UA       500000u
#define SHENG_CC_ICL_HV_MAX_UA         2800000u
#define SHENG_CC_ICL_STEP_UA           400000u
#define SHENG_CC_FV_NORMAL_MV          4480u
#define SHENG_CC_FV_HOT_MV             4100u
#define SHENG_CC_FV_FFC_MV             4530u
#define SHENG_CC_ITERM_UA              200000u
#define SHENG_CC_NON_FFC_CC_UA         3000000u

enum {
    SHENG_CC_IN_BATT_TEMP = 1u << 0,
    SHENG_CC_IN_USB_TEMP  = 1u << 1,
    SHENG_CC_IN_QUIET     = 1u << 2,
    SHENG_CC_IN_CHARGER0  = 1u << 3,
    SHENG_CC_IN_VOLTAGE   = 1u << 4,
    SHENG_CC_IN_SOC       = 1u << 5,
    SHENG_CC_IN_CYCLES    = 1u << 6,
    SHENG_CC_IN_FULL      = 1u << 7
};

enum {
    SHENG_CC_REASON_NORMAL          = 0u,
    SHENG_CC_REASON_BATT_MISSING    = 1u << 0,
    SHENG_CC_REASON_BATT_COLD       = 1u << 1,
    SHENG_CC_REASON_BATT_HOT        = 1u << 2,
    SHENG_CC_REASON_USB_MISSING     = 1u << 3,
    SHENG_CC_REASON_USB_WARM        = 1u << 4,
    SHENG_CC_REASON_USB_HOT         = 1u << 5,
    SHENG_CC_REASON_SKIN_WARM       = 1u << 6,
    SHENG_CC_REASON_SKIN_HOT        = 1u << 7,
    SHENG_CC_REASON_CHARGER_WARM    = 1u << 8,
    SHENG_CC_REASON_CHARGER_HOT     = 1u << 9,
    SHENG_CC_REASON_FULL            = 1u << 10,
    SHENG_CC_REASON_SOC_TAPER       = 1u << 11,
    SHENG_CC_REASON_VOLT_TAPER      = 1u << 12,
    SHENG_CC_REASON_PUMP_BLOCKED    = 1u << 13,
    SHENG_CC_REASON_CYCLES_AGED     = 1u << 14,
    SHENG_CC_REASON_PUMP_UNVERIFIED = 1u << 15,
    SHENG_CC_REASON_STALE_OBSERVATION = 1u << 16,
    SHENG_CC_REASON_GAUGE_UNVERIFIED = 1u << 17
};

/* Temperature regions, in the same 0.1 C units as xm,charger-jeita-fcc-ranges. */
enum {
    SHENG_CC_REGION_TOO_COLD = 0,
    SHENG_CC_REGION_COLD_10  = 1,
    SHENG_CC_REGION_COLD_5   = 2,
    SHENG_CC_REGION_COLD_0   = 3,
    SHENG_CC_REGION_COOL_15  = 4,
    SHENG_CC_REGION_NORMAL   = 5,
    SHENG_CC_REGION_WARM     = 6,
    SHENG_CC_REGION_TOO_HOT  = 7
};

typedef struct {
    uint32_t flags;
    int32_t battery_mc;
    int32_t usb_mc;
    int32_t quiet_mc;
    int32_t charger0_mc;
    int32_t battery_mv;
    int32_t current_ma;
    int32_t soc_pct;
    uint32_t cycles;
} ShengChargeCellInput;

typedef struct {
    uint8_t initialized;
    uint8_t temp_region;
    uint8_t usb_guard;
    uint8_t skin_guard;
    uint8_t charger_guard;
    uint8_t full_latch;
} ShengChargeCellState;

typedef struct {
    uint32_t fcc_ua;
    uint32_t reason_mask;
    uint32_t fv_mv;
    uint32_t iterm_ua;
    uint8_t thermal_level;
    uint8_t temp_region;
    uint8_t allow_fast;
    uint8_t allow_pump;
    uint8_t allow_input_boost;
    uint8_t safety_fallback;
} ShengChargeCellOutput;

static inline void sheng_charge_cell_init(ShengChargeCellState *st)
{
    if (!st) return;
    for (unsigned i = 0; i < sizeof(*st); ++i) ((uint8_t *)st)[i] = 0u;
    st->temp_region = SHENG_CC_REGION_NORMAL;
}

static inline uint8_t sheng_charge_cell_region_from_mc(int32_t mc)
{
    if (mc < -10000) return SHENG_CC_REGION_TOO_COLD;
    if (mc <= 0) return SHENG_CC_REGION_COLD_10;
    if (mc <= 5000) return SHENG_CC_REGION_COLD_5;
    if (mc <= 10000) return SHENG_CC_REGION_COLD_0;
    if (mc <= 15000) return SHENG_CC_REGION_COOL_15;
    if (mc <= 47900) return SHENG_CC_REGION_NORMAL;
    if (mc <= 58000) return SHENG_CC_REGION_WARM;
    return SHENG_CC_REGION_TOO_HOT;
}

static inline int32_t sheng_charge_cell_region_floor_mc(uint8_t region)
{
    static const int32_t lower[8] = {
        SHENG_CC_TEMP_NONE, -10000, 1, 5001, 10001, 15001, 48001, 58001
    };
    return region < 8u ? lower[region] : SHENG_CC_TEMP_NONE;
}

static inline uint8_t sheng_charge_cell_region_step(uint8_t current, int32_t mc)
{
    const uint8_t raw = sheng_charge_cell_region_from_mc(mc);
    if (raw > current) return raw;
    while (current > 0u && mc < (sheng_charge_cell_region_floor_mc(current) - 2000)) {
        --current;
    }
    return current;
}

static inline uint8_t sheng_charge_cell_guard_step(uint8_t guard,
                                                   uint8_t valid,
                                                   int32_t mc,
                                                   int32_t warm_mc,
                                                   int32_t hot_mc,
                                                   int32_t clear_mc)
{
    if (!valid || mc == SHENG_CC_TEMP_NONE) return guard;
    if (guard >= 2u) return mc <= clear_mc ? 0u : 2u;
    if (guard == 1u) {
        if (mc >= hot_mc) return 2u;
        return mc <= clear_mc ? 0u : 1u;
    }
    if (mc >= hot_mc) return 2u;
    if (mc >= warm_mc) return 1u;
    return 0u;
}

static inline uint32_t sheng_charge_cell_region_fcc_ua(uint8_t region)
{
    static const uint32_t fcc[8] = {
        SHENG_CC_FCC_MIN_UA,
        984000u, 1968000u, 4920000u,
        7872000u, SHENG_CC_FCC_MAX_UA, 4920000u,
        SHENG_CC_FCC_MIN_UA
    };
    return region < 8u ? fcc[region] : SHENG_CC_FCC_MIN_UA;
}

static inline uint32_t sheng_charge_cell_apply_taper(uint32_t fcc_ua,
                                                     int32_t soc,
                                                     uint8_t soc_valid,
                                                     int32_t mv,
                                                     uint8_t voltage_valid,
                                                     uint32_t fv_mv,
                                                     uint32_t *reason)
{
    uint32_t cap = fcc_ua;
    if (soc_valid) {
        uint32_t soc_cap = 0u;
        if (soc >= 100) soc_cap = SHENG_CC_FCC_MIN_UA;
        else if (soc >= 98) soc_cap = 500000u;
        else if (soc >= 95) soc_cap = 1000000u;
        else if (soc >= 90) soc_cap = 2000000u;
        if (soc_cap && soc_cap < cap) {
            cap = soc_cap;
            if (reason) *reason |= SHENG_CC_REASON_SOC_TAPER;
        }
    }
    if (voltage_valid && mv > 0 && fv_mv > 0u) {
        uint32_t volt_cap = 0u;
        if ((int32_t)fv_mv <= mv) volt_cap = SHENG_CC_FCC_MIN_UA;
        else if (mv >= (int32_t)fv_mv - 20) volt_cap = 1000000u;
        else if (mv >= (int32_t)fv_mv - 40) volt_cap = 3000000u;
        else if (mv >= (int32_t)fv_mv - 60) volt_cap = 6000000u;
        else if (mv >= (int32_t)fv_mv - 80) volt_cap = 10000000u;
        if (volt_cap && volt_cap < cap) {
            cap = volt_cap;
            if (reason) *reason |= SHENG_CC_REASON_VOLT_TAPER;
        }
    }
    if (cap < SHENG_CC_FCC_MIN_UA) cap = SHENG_CC_FCC_MIN_UA;
    if (cap > SHENG_CC_FCC_MAX_UA) cap = SHENG_CC_FCC_MAX_UA;
    return cap;
}

static inline void sheng_charge_cell_step(ShengChargeCellState *st,
                                          const ShengChargeCellInput *in,
                                          ShengChargeCellOutput *out)
{
    if (!st || !in || !out) return;
    for (unsigned i = 0; i < sizeof(*out); ++i) ((uint8_t *)out)[i] = 0u;
    out->fcc_ua = SHENG_CC_FCC_MAX_UA;
    out->thermal_level = 0u;
    out->allow_fast = 1u;
    out->allow_pump = 1u;
    out->allow_input_boost = 1u;

    const uint8_t batt_valid = (in->flags & SHENG_CC_IN_BATT_TEMP) != 0u;
    const uint8_t usb_valid = (in->flags & SHENG_CC_IN_USB_TEMP) != 0u;
    const uint8_t quiet_valid = (in->flags & SHENG_CC_IN_QUIET) != 0u;
    const uint8_t chg_valid = (in->flags & SHENG_CC_IN_CHARGER0) != 0u;
    const uint8_t volt_valid = (in->flags & SHENG_CC_IN_VOLTAGE) != 0u;
    const uint8_t soc_valid = (in->flags & SHENG_CC_IN_SOC) != 0u;
    const uint8_t cycles_valid = (in->flags & SHENG_CC_IN_CYCLES) != 0u;
    const uint8_t full = (in->flags & SHENG_CC_IN_FULL) != 0u;

    if (!st->initialized) {
        st->initialized = 1u;
        st->temp_region = batt_valid
            ? sheng_charge_cell_region_from_mc(in->battery_mc)
            : SHENG_CC_REGION_TOO_COLD;
        st->usb_guard = usb_valid
            ? sheng_charge_cell_guard_step(0u, 1u, in->usb_mc, 55000, 60000, 50000)
            : 1u;
        st->skin_guard = sheng_charge_cell_guard_step(0u, quiet_valid, in->quiet_mc, 55000, 60000, 50000);
        st->charger_guard = sheng_charge_cell_guard_step(0u, chg_valid, in->charger0_mc, 60000, 65000, 55000);
    } else {
        if (batt_valid)
            st->temp_region = sheng_charge_cell_region_step(st->temp_region, in->battery_mc);
        else
            st->temp_region = SHENG_CC_REGION_TOO_COLD;
        st->usb_guard = sheng_charge_cell_guard_step(
            st->usb_guard, usb_valid, in->usb_mc, 55000, 60000, 50000);
        st->skin_guard = sheng_charge_cell_guard_step(
            st->skin_guard, quiet_valid, in->quiet_mc, 55000, 60000, 50000);
        st->charger_guard = sheng_charge_cell_guard_step(
            st->charger_guard, chg_valid, in->charger0_mc, 60000, 65000, 55000);
        if (!usb_valid) st->usb_guard = st->usb_guard < 1u ? 1u : st->usb_guard;
    }

    out->temp_region = st->temp_region;
    uint32_t reason = SHENG_CC_REASON_NORMAL;
    uint32_t fcc_ua = sheng_charge_cell_region_fcc_ua(st->temp_region);
    uint32_t fv_mv = st->temp_region == SHENG_CC_REGION_WARM
                         ? SHENG_CC_FV_HOT_MV : SHENG_CC_FV_NORMAL_MV;
    if (cycles_valid && in->cycles > 400u) {
        const uint32_t steps = (in->cycles - 1u) / 400u;
        const uint32_t reduced = steps >= 2u ? 40u : 20u;
        if (fv_mv > reduced) fv_mv -= reduced;
        reason |= SHENG_CC_REASON_CYCLES_AGED;
    }
    out->fv_mv = fv_mv;
    out->iterm_ua = SHENG_CC_ITERM_UA;

    if (!batt_valid || in->battery_mc == SHENG_CC_TEMP_NONE) {
        reason |= SHENG_CC_REASON_BATT_MISSING;
        fcc_ua = SHENG_CC_FCC_FALLBACK_UA;
        out->thermal_level = 15u;
        out->allow_fast = 0u;
        out->allow_pump = 0u;
        out->allow_input_boost = 0u;
        out->safety_fallback = 1u;
    } else if (st->temp_region == SHENG_CC_REGION_TOO_COLD ||
               st->temp_region == SHENG_CC_REGION_TOO_HOT) {
        reason |= st->temp_region == SHENG_CC_REGION_TOO_COLD
                      ? SHENG_CC_REASON_BATT_COLD : SHENG_CC_REASON_BATT_HOT;
        fcc_ua = SHENG_CC_FCC_MIN_UA;
        fv_mv = st->temp_region == SHENG_CC_REGION_WARM
                    ? SHENG_CC_FV_HOT_MV : SHENG_CC_FV_NORMAL_MV;
        out->thermal_level = 15u;
        out->allow_fast = 0u;
        out->allow_pump = 0u;
        out->allow_input_boost = 0u;
        out->safety_fallback = 1u;
    }

    if (!usb_valid) {
        reason |= SHENG_CC_REASON_USB_MISSING;
        out->allow_pump = 0u;
    }
    if (st->usb_guard == 1u) {
        reason |= SHENG_CC_REASON_USB_WARM;
        out->allow_pump = 0u;
        if (out->thermal_level < 7u) out->thermal_level = 7u;
        if (fcc_ua > 4920000u) fcc_ua = 4920000u;
    } else if (st->usb_guard >= 2u) {
        reason |= SHENG_CC_REASON_USB_HOT | SHENG_CC_REASON_PUMP_BLOCKED;
        out->allow_fast = 0u;
        out->allow_pump = 0u;
        out->allow_input_boost = 0u;
        out->safety_fallback = 1u;
        out->thermal_level = 15u;
        if (fcc_ua > SHENG_CC_FCC_MIN_UA) fcc_ua = SHENG_CC_FCC_MIN_UA;
    }

    if (st->skin_guard == 1u) {
        reason |= SHENG_CC_REASON_SKIN_WARM;
        out->allow_pump = 0u;
        if (out->thermal_level < 7u) out->thermal_level = 7u;
        if (fcc_ua > 4920000u) fcc_ua = 4920000u;
    } else if (st->skin_guard >= 2u) {
        reason |= SHENG_CC_REASON_SKIN_HOT | SHENG_CC_REASON_PUMP_BLOCKED;
        out->allow_fast = 0u;
        out->allow_pump = 0u;
        out->allow_input_boost = 0u;
        out->safety_fallback = 1u;
        out->thermal_level = 15u;
        if (fcc_ua > SHENG_CC_FCC_MIN_UA) fcc_ua = SHENG_CC_FCC_MIN_UA;
    }

    if (st->charger_guard == 1u) {
        reason |= SHENG_CC_REASON_CHARGER_WARM;
        out->allow_pump = 0u;
        if (out->thermal_level < 7u) out->thermal_level = 7u;
        if (fcc_ua > 4920000u) fcc_ua = 4920000u;
    } else if (st->charger_guard >= 2u) {
        reason |= SHENG_CC_REASON_CHARGER_HOT | SHENG_CC_REASON_PUMP_BLOCKED;
        out->allow_fast = 0u;
        out->allow_pump = 0u;
        out->allow_input_boost = 0u;
        out->safety_fallback = 1u;
        out->thermal_level = 15u;
        if (fcc_ua > SHENG_CC_FCC_MIN_UA) fcc_ua = SHENG_CC_FCC_MIN_UA;
    }

    if (st->temp_region != SHENG_CC_REGION_NORMAL) out->allow_pump = 0u;
    if (st->temp_region <= SHENG_CC_REGION_COOL_15 ||
        st->temp_region >= SHENG_CC_REGION_WARM) out->allow_input_boost = 0u;

    if (full || (soc_valid && in->soc_pct >= 100)) st->full_latch = 1u;
    else if (st->full_latch && ((soc_valid && in->soc_pct <= 98) ||
                                (volt_valid && in->battery_mv > 0 &&
                                 in->battery_mv < (int32_t)fv_mv - 150))) st->full_latch = 0u;
    if (st->full_latch) {
        reason |= SHENG_CC_REASON_FULL;
        fcc_ua = SHENG_CC_FCC_MIN_UA;
        out->allow_fast = 0u;
        out->allow_pump = 0u;
        out->allow_input_boost = 0u;
    } else {
        fcc_ua = sheng_charge_cell_apply_taper(
            fcc_ua, in->soc_pct, soc_valid, in->battery_mv, volt_valid, fv_mv, &reason);
        if (reason & SHENG_CC_REASON_SOC_TAPER)
            out->allow_pump = 0u;
        if ((reason & SHENG_CC_REASON_VOLT_TAPER) && fcc_ua <= 1000000u)
            out->allow_pump = 0u;
    }

    if (!soc_valid && !volt_valid) {
        if (fcc_ua > SHENG_CC_FCC_FALLBACK_UA) {
            fcc_ua = SHENG_CC_FCC_FALLBACK_UA;
            out->allow_fast = 0u;
            out->allow_pump = 0u;
            out->allow_input_boost = 0u;
            out->safety_fallback = 1u;
        }
    }
    if (!out->allow_pump) reason |= SHENG_CC_REASON_PUMP_BLOCKED;

    out->fcc_ua = fcc_ua;
    out->reason_mask = reason;
    if (out->thermal_level > 15u) out->thermal_level = 15u;
}

#ifdef __cplusplus
}
#endif
#endif
