/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Single charging decision owner for sheng.
 *
 * The controller combines ShengChargeCell's cell envelope with the stock xm_charger
 * mitigation tables and decides the three ADSP values that affect charging:
 *   - BATT_CHG_CTRL_LIM  (thermal_level)
 *   - BATT_CONSTANT_CURRENT (fcc_ua)
 *   - input current limit (ICL)
 * It also tells ShengChargePump whether a high-power route is allowed.
 *
 * No other driver or state machine may edit those values. */
#ifndef SHENG_CHARGE_CONTROLLER_H
#define SHENG_CHARGE_CONTROLLER_H

#include <stdint.h>
#include "ShengChargeCell.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SHENG_CHARGE_ROUTE_NONE = 0,
    SHENG_CHARGE_ROUTE_SDP,
    SHENG_CHARGE_ROUTE_CDP,
    SHENG_CHARGE_ROUTE_DCP,
    SHENG_CHARGE_ROUTE_QC,
    SHENG_CHARGE_ROUTE_HVDCP,
    SHENG_CHARGE_ROUTE_PD,
    SHENG_CHARGE_ROUTE_PD_DRP,
    SHENG_CHARGE_ROUTE_PPS,
    SHENG_CHARGE_ROUTE_MIPPS,
    SHENG_CHARGE_ROUTE_UNKNOWN
};

enum {
    SHENG_CHARGE_FACT_USB_ONLINE     = 1u << 0,
    SHENG_CHARGE_FACT_CHARGING       = 1u << 1,
    SHENG_CHARGE_FACT_SUSPENDED      = 1u << 2,
    SHENG_CHARGE_FACT_PD_VERIFIED    = 1u << 3,
    SHENG_CHARGE_FACT_AUTH_VERIFIED  = 1u << 4,
    SHENG_CHARGE_FACT_PUMP_KNOWN     = 1u << 5,
    SHENG_CHARGE_FACT_PUMP1_OK       = 1u << 6,
    SHENG_CHARGE_FACT_PUMP2_OK       = 1u << 7,
    SHENG_CHARGE_FACT_ICL_KNOWN      = 1u << 8,
    SHENG_CHARGE_FACT_ICL_MAX_KNOWN  = 1u << 9,
    SHENG_CHARGE_FACT_VBUS_KNOWN     = 1u << 10,
    SHENG_CHARGE_FACT_FRESH          = 1u << 11,
    SHENG_CHARGE_FACT_PUMP_UNVERIFIED = 1u << 12,
    SHENG_CHARGE_FACT_GAUGE_VERIFIED = 1u << 13
};

enum {
    SHENG_CHARGE_CONTROL_FRESH = 1u << 0,
    SHENG_CHARGE_CONTROL_WRITE = 1u << 1
};

typedef struct {
    uint32_t flags;
    int32_t usb_adapter;
    int32_t usb_real_type;
    int32_t icl_current_ua;
    int32_t icl_max_ua;
    int32_t vbus_mv;
    uint32_t icl_sets;
    int32_t icl_result;
    uint8_t icl_in_flight;
    uint8_t icl_result_valid;
    uint32_t pump_bus_current_ma;
    uint8_t pump_bus_known;
    uint32_t sdp_limit_ua;
    /* Official Xiaomi charging PID output (ShengChargeThermal), applied to
     * PD/PPS/MiPPS routes so the AP asks up to 22 A and lets ADSP arbitrate. */
    uint32_t thermal_fcc_ua;
    uint8_t thermal_level;
    uint8_t thermal_policy_present;
    uint64_t now_ms;
} ShengChargeControllerInput;

typedef struct {
    uint8_t initialized;
    uint8_t route;
    uint8_t hvdcp_backoff;
    uint8_t no_effect;
    uint8_t request_pending;
    uint8_t verify_pending;
    uint8_t standard_requested;
    uint32_t baseline_ua;
    uint32_t requested_ua;
    uint32_t seen_icl_sets;
    int32_t seen_icl_result;
    uint64_t request_ms;
    uint64_t verify_ms;
    uint64_t last_success_ms;
} ShengChargeControllerState;

typedef struct {
    uint32_t fcc_ua;
    uint32_t cell_fcc_ua;
    uint32_t protocol_fcc_ua;
    uint32_t fv_mv;
    uint32_t reason_mask;
    uint32_t icl_target_ua;
    int32_t icl_port;
    uint8_t thermal_level;
    uint8_t route;
    uint8_t temp_region;
    uint8_t allow_fast;
    uint8_t allow_pump;
    uint8_t allow_input_boost;
    uint8_t safety_fallback;
    uint8_t icl_due;
    uint8_t pump_verified;
    uint8_t hvdcp_backoff;
    uint8_t hvdcp_no_effect;
    uint8_t control_flags;
} ShengChargeControllerOutput;

/* Stock DTBO xm_charger tables. Values are uA. */
static const uint32_t kShengChargePdCpFcc[16] = {
    12300000u, 9900000u, 8700000u, 7900000u,
    6500000u, 5900000u, 5450000u, 4950000u,
    3950000u, 2970000u, 2570000u, 2110000u,
    1880000u, 1480000u, 490000u, 290000u
};
static const uint32_t kShengChargePdFcc[16] = {
    6000000u, 5500000u, 5000000u, 4500000u,
    4000000u, 3500000u, 3000000u, 2500000u,
    2000000u, 1500000u, 1200000u, 1200000u,
    1200000u, 1200000u, 1000000u, 500000u
};
static const uint32_t kShengChargeGenericFcc[16] = {
    3000000u, 2800000u, 2600000u, 2400000u,
    2200000u, 2100000u, 2000000u, 1800000u,
    1600000u, 1500000u, 1400000u, 1200000u,
    1000000u, 900000u, 800000u, 500000u
};

static inline void sheng_charge_controller_init(ShengChargeControllerState *st)
{
    if (!st) return;
    for (unsigned i = 0; i < sizeof(*st); ++i) ((uint8_t *)st)[i] = 0u;
    st->seen_icl_result = -1;
}

static inline uint8_t sheng_charge_controller_route(uint32_t flags,
                                                    int32_t adapter,
                                                    int32_t real_type)
{
    if ((flags & SHENG_CHARGE_FACT_USB_ONLINE) == 0u) return SHENG_CHARGE_ROUTE_NONE;
    if (adapter == 2 && real_type == 0x84) return SHENG_CHARGE_ROUTE_HVDCP;
    if (real_type == 8) {
        return (flags & SHENG_CHARGE_FACT_AUTH_VERIFIED)
                   ? SHENG_CHARGE_ROUTE_MIPPS : SHENG_CHARGE_ROUTE_PPS;
    }
    if (real_type == 7) return SHENG_CHARGE_ROUTE_PD_DRP;
    if (real_type == 6) return SHENG_CHARGE_ROUTE_PD;
    if (adapter == 1) return SHENG_CHARGE_ROUTE_SDP;
    if (adapter == 3) return SHENG_CHARGE_ROUTE_CDP;
    if (adapter == 2) return SHENG_CHARGE_ROUTE_DCP;
    if (adapter == 6) return SHENG_CHARGE_ROUTE_PD;
    if (adapter == 7) return SHENG_CHARGE_ROUTE_PD_DRP;
    if (adapter == 8) {
        return (flags & SHENG_CHARGE_FACT_AUTH_VERIFIED)
                   ? SHENG_CHARGE_ROUTE_MIPPS : SHENG_CHARGE_ROUTE_PPS;
    }
    return SHENG_CHARGE_ROUTE_UNKNOWN;
}

static inline uint32_t sheng_charge_controller_protocol_fcc(uint8_t route, uint8_t level)
{
    if (level > 15u) level = 15u;
    if (route == SHENG_CHARGE_ROUTE_HVDCP ||
        route == SHENG_CHARGE_ROUTE_PPS ||
        route == SHENG_CHARGE_ROUTE_MIPPS)
        return kShengChargePdCpFcc[level];
    if (route == SHENG_CHARGE_ROUTE_PD ||
        route == SHENG_CHARGE_ROUTE_PD_DRP)
        return kShengChargePdFcc[level];
    if (route == SHENG_CHARGE_ROUTE_DCP ||
        route == SHENG_CHARGE_ROUTE_QC)
        return kShengChargeGenericFcc[level];
    return SHENG_CC_FCC_MAX_UA;
}

static inline void sheng_charge_controller_reset_route(ShengChargeControllerState *st)
{
    st->hvdcp_backoff = 0u;
    st->no_effect = 0u;
    st->request_pending = 0u;
    st->verify_pending = 0u;
    st->standard_requested = 0u;
    st->baseline_ua = 0u;
    st->requested_ua = 0u;
    st->request_ms = 0u;
    st->verify_ms = 0u;
    st->last_success_ms = 0u;
}

static inline void sheng_charge_controller_queue_icl(ShengChargeControllerState *st,
                                                     ShengChargeControllerOutput *out,
                                                     int32_t port,
                                                     uint32_t target,
                                                     uint64_t now_ms)
{
    st->request_pending = 1u;
    st->requested_ua = target;
    st->request_ms = now_ms;
    st->verify_pending = 0u;
    out->icl_due = 1u;
    out->icl_port = port;
    out->icl_target_ua = target;
}

static inline void sheng_charge_controller_step(ShengChargeCellState *cellState,
                                                ShengChargeControllerState *st,
                                                const ShengChargeCellInput *cellIn,
                                                const ShengChargeControllerInput *in,
                                                ShengChargeControllerOutput *out)
{
    if (!cellState || !st || !cellIn || !in || !out) return;
    for (unsigned i = 0; i < sizeof(*out); ++i) ((uint8_t *)out)[i] = 0u;

    const uint8_t route = sheng_charge_controller_route(in->flags, in->usb_adapter, in->usb_real_type);
    const uint8_t highPowerRoute = route == SHENG_CHARGE_ROUTE_HVDCP ||
                                   route == SHENG_CHARGE_ROUTE_PD ||
                                   route == SHENG_CHARGE_ROUTE_PD_DRP ||
                                   route == SHENG_CHARGE_ROUTE_PPS ||
                                   route == SHENG_CHARGE_ROUTE_MIPPS;
    if ((in->flags & SHENG_CHARGE_FACT_FRESH) == 0u) {
        out->route = route;
        out->fcc_ua = SHENG_CC_FCC_MIN_UA;
        out->thermal_level = 15u;
        out->reason_mask = SHENG_CC_REASON_STALE_OBSERVATION;
        out->safety_fallback = 1u;
        return;
    }

    ShengChargeCellOutput cell;
    sheng_charge_cell_step(cellState, cellIn, &cell);
    if (!st->initialized) {
        st->initialized = 1u;
        st->route = route;
        st->seen_icl_sets = in->icl_sets;
        st->seen_icl_result = in->icl_result;
    } else if (route != st->route) {
        st->route = route;
        sheng_charge_controller_reset_route(st);
        st->seen_icl_sets = in->icl_sets;
        st->seen_icl_result = in->icl_result;
    }

    const uint8_t pumpUnverified =
        (in->flags & SHENG_CHARGE_FACT_PUMP_UNVERIFIED) != 0u;
    const uint8_t gaugeVerified =
        (in->flags & SHENG_CHARGE_FACT_GAUGE_VERIFIED) != 0u;
    const uint8_t officialThermalRoute =
        route == SHENG_CHARGE_ROUTE_PD || route == SHENG_CHARGE_ROUTE_PD_DRP ||
        route == SHENG_CHARGE_ROUTE_PPS || route == SHENG_CHARGE_ROUTE_MIPPS;
    uint8_t level = cell.thermal_level > 15u ? 15u : cell.thermal_level;
    if (officialThermalRoute && in->thermal_policy_present &&
        in->thermal_level > level)
        level = in->thermal_level > 15u ? 15u : in->thermal_level;
    if (pumpUnverified && level < 7u) level = 7u;
    uint32_t protocolFcc = officialThermalRoute && in->thermal_policy_present
                               ? in->thermal_fcc_ua
                               : sheng_charge_controller_protocol_fcc(route, level);
    if (protocolFcc < SHENG_CC_FCC_MIN_UA) protocolFcc = SHENG_CC_FCC_MIN_UA;
    if (protocolFcc > SHENG_CC_FCC_MAX_UA) protocolFcc = SHENG_CC_FCC_MAX_UA;
    uint32_t fcc = cell.fcc_ua < protocolFcc ? cell.fcc_ua : protocolFcc;
    if (!gaugeVerified && highPowerRoute && fcc > 4920000u)
        fcc = 4920000u;
    if (pumpUnverified && fcc > 4920000u) fcc = 4920000u;
    if (fcc > SHENG_CC_FCC_MAX_UA) fcc = SHENG_CC_FCC_MAX_UA;
    if (fcc < SHENG_CC_FCC_MIN_UA) fcc = SHENG_CC_FCC_MIN_UA;

    uint8_t pumpAllowed = cell.allow_pump;
    if (!highPowerRoute) pumpAllowed = 0u;
    if (route == SHENG_CHARGE_ROUTE_MIPPS) {
        if ((in->flags & (SHENG_CHARGE_FACT_AUTH_VERIFIED |
                          SHENG_CHARGE_FACT_PD_VERIFIED)) == 0u)
            pumpAllowed = 0u;
    }
    if (!gaugeVerified) pumpAllowed = 0u;
    if (pumpUnverified) pumpAllowed = 0u;
    if ((in->flags & SHENG_CHARGE_FACT_PUMP_KNOWN) != 0u &&
        (in->flags & (SHENG_CHARGE_FACT_PUMP1_OK | SHENG_CHARGE_FACT_PUMP2_OK)) !=
            (SHENG_CHARGE_FACT_PUMP1_OK | SHENG_CHARGE_FACT_PUMP2_OK))
        pumpAllowed = 0u;

    uint8_t allowBoost = cell.allow_input_boost;
    if (!gaugeVerified) allowBoost = 0u;
    if ((in->flags & SHENG_CHARGE_FACT_USB_ONLINE) == 0u ||
        (in->flags & SHENG_CHARGE_FACT_CHARGING) == 0u ||
        (in->flags & SHENG_CHARGE_FACT_SUSPENDED) != 0u)
        allowBoost = 0u;

    const int32_t current = (in->flags & SHENG_CHARGE_FACT_ICL_KNOWN) ? in->icl_current_ua : 0;
    const int32_t maximum = (in->flags & SHENG_CHARGE_FACT_ICL_MAX_KNOWN) ? in->icl_max_ua : 0;
    const int32_t vbus = (in->flags & SHENG_CHARGE_FACT_VBUS_KNOWN) ? in->vbus_mv : 0;
    const uint8_t hv = route == SHENG_CHARGE_ROUTE_HVDCP;
    const uint8_t stdPort = route == SHENG_CHARGE_ROUTE_SDP || route == SHENG_CHARGE_ROUTE_CDP;
    if (pumpUnverified && hv) st->hvdcp_backoff = 1u;

    if (!in->icl_in_flight) {
        const uint8_t setsChanged = in->icl_sets != st->seen_icl_sets;
        const uint8_t resultChanged = in->icl_result_valid && in->icl_result != st->seen_icl_result;
        if (st->request_pending) {
            if (setsChanged) st->seen_icl_sets = in->icl_sets;
            if (resultChanged) st->seen_icl_result = in->icl_result;
            if (setsChanged && in->icl_result == 0) {
                st->request_pending = 0u;
                st->verify_pending = 1u;
                st->verify_ms = in->now_ms;
            } else if (resultChanged && in->icl_result != 0) {
                st->request_pending = 0u;
                if (hv && st->baseline_ua) {
                    st->hvdcp_backoff = 1u;
                    sheng_charge_controller_queue_icl(st, out, 0x84, st->baseline_ua, in->now_ms);
                } else {
                    st->standard_requested = 1u;
                }
            } else if (in->now_ms >= st->request_ms && in->now_ms - st->request_ms >= 4000u) {
                st->request_pending = 0u;
                if (hv && st->baseline_ua) {
                    st->hvdcp_backoff = 1u;
                    sheng_charge_controller_queue_icl(st, out, 0x84, st->baseline_ua, in->now_ms);
                } else {
                    st->standard_requested = 1u;
                }
            }
        }
    }

    if (hv && st->baseline_ua == 0u && current >= 1000000 && current <= 3200000)
        st->baseline_ua = (uint32_t)current;

    if (st->verify_pending && !out->icl_due) {
        const int32_t requested = (int32_t)st->requested_ua;
        const uint8_t matches = requested > 0 &&
            current >= requested - 50000 &&
            current <= requested + 100000;
        if (matches) {
            st->verify_pending = 0u;
            st->last_success_ms = in->now_ms;
            st->no_effect = 0u;
        } else if (in->now_ms >= st->verify_ms && in->now_ms - st->verify_ms >= 5000u) {
            st->verify_pending = 0u;
            if (hv) {
                if (st->no_effect < 2u) ++st->no_effect;
                if (st->no_effect >= 2u) st->hvdcp_backoff = 1u;
            } else {
                st->standard_requested = 1u;
            }
        }
    }

    if (hv && !in->icl_in_flight && !out->icl_due &&
        !st->request_pending && !st->verify_pending) {
        const uint8_t vbusBad = vbus <= 0 || vbus < 7000 || vbus > 10000;
        if (st->hvdcp_backoff) {
            if (st->baseline_ua && current > (int32_t)st->baseline_ua + 100000 &&
                st->no_effect < 2u)
                sheng_charge_controller_queue_icl(st, out, 0x84, st->baseline_ua, in->now_ms);
        } else if (!allowBoost || vbusBad) {
            if (st->baseline_ua && current > (int32_t)st->baseline_ua + 100000) {
                st->hvdcp_backoff = 1u;
                sheng_charge_controller_queue_icl(st, out, 0x84, st->baseline_ua, in->now_ms);
            }
        } else if (maximum >= 1800000 && current >= 1000000) {
            const uint32_t goal = (uint32_t)maximum < SHENG_CC_ICL_HV_MAX_UA
                                      ? (uint32_t)maximum : SHENG_CC_ICL_HV_MAX_UA;
            if ((uint32_t)current + 100000u < goal &&
                (st->last_success_ms == 0u ||
                 (in->now_ms >= st->last_success_ms &&
                  in->now_ms - st->last_success_ms >= 5000u))) {
                uint32_t next = (uint32_t)current + SHENG_CC_ICL_STEP_UA;
                if (next > goal) next = goal;
                sheng_charge_controller_queue_icl(st, out, 0x84, next, in->now_ms);
            }
        }
    } else if (stdPort && !in->icl_in_flight && !out->icl_due && !st->request_pending &&
               !st->verify_pending && !st->standard_requested) {
        const uint32_t want = route == SHENG_CHARGE_ROUTE_SDP ? in->sdp_limit_ua : 1500000u;
        if (want && current >= 0 && (uint32_t)current + 100000u < want &&
            vbus > 4500 && vbus < 5500) {
            const int32_t port = route == SHENG_CHARGE_ROUTE_SDP ? 1 : 3;
            sheng_charge_controller_queue_icl(st, out, port, want, in->now_ms);
        }
    }

    out->cell_fcc_ua = cell.fcc_ua;
    out->protocol_fcc_ua = protocolFcc;
    out->fcc_ua = fcc;
    out->fv_mv = cell.fv_mv;
    out->reason_mask = cell.reason_mask;
    if (pumpUnverified) out->reason_mask |= SHENG_CC_REASON_PUMP_UNVERIFIED;
    if (!gaugeVerified && highPowerRoute)
        out->reason_mask |= SHENG_CC_REASON_GAUGE_UNVERIFIED;
    out->thermal_level = level;
    out->route = route;
    out->temp_region = cell.temp_region;
    out->allow_fast = pumpUnverified ? 0u : cell.allow_fast;
    out->allow_pump = pumpAllowed;
    out->allow_input_boost = pumpUnverified ? 0u : (allowBoost && cell.allow_input_boost);
    out->safety_fallback = cell.safety_fallback;
    out->pump_verified = pumpAllowed && !pumpUnverified &&
                             in->pump_bus_known && in->pump_bus_current_ma >= 100u;
    out->hvdcp_backoff = st->hvdcp_backoff;
    out->hvdcp_no_effect = st->no_effect;
    out->control_flags = SHENG_CHARGE_CONTROL_FRESH | SHENG_CHARGE_CONTROL_WRITE;
}

#ifdef __cplusplus
}
#endif
#endif
