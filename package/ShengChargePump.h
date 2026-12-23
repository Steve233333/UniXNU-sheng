/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Charge-pump and power-tree supervision for sheng.
 *
 * The ADSP firmware owns the two BQ2597x switches and their exact voltage/current
 * sequence. This policy layer is the AP-side owner: it gates pump permission,
 * requires fresh post-wake telemetry, and holds the macOS CPU power assertion
 * only while an AP-supervised charge is active. */
#ifndef SHENG_CHARGE_PUMP_H
#define SHENG_CHARGE_PUMP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SHENG_CHARGE_PUMP_MIN_CURRENT_MA = 100u,
    SHENG_CHARGE_PUMP_MIN_VOLTAGE_MV = 4500u
};

#define SHENG_CHARGE_PUMP_VERIFY_MS 15000ull
#define SHENG_CHARGE_PUMP_RETRY_MS  120000ull

typedef struct {
    uint8_t initialized;
    uint8_t active;
    uint8_t cpu_assertion;
    uint8_t deep_sleep;
    uint8_t pending_verification;
    uint8_t verification_failed;
    uint32_t sessions;
    uint32_t verification_failures;
    uint64_t pending_since_ms;
    uint64_t retry_at_ms;
} ShengChargePumpState;

typedef struct {
    uint8_t external;
    uint8_t online;
    uint8_t charging;
    uint8_t full;
    uint8_t controller_allow;
    uint8_t driver_usable;
    uint8_t fresh;
    uint8_t deep_sleep;
    uint8_t high_power_route;
    uint32_t pump_bus_current_ma;
    uint8_t pump_bus_known;
    uint32_t pump_bus_voltage_mv;
    uint8_t pump_bus_voltage_known;
    uint64_t now_ms;
} ShengChargePumpInput;

typedef struct {
    uint8_t active;
    uint8_t request_cpu_assertion;
    uint8_t verified_delivery;
    uint8_t blocked_by_sleep;
    uint8_t blocked_by_freshness;
    uint8_t blocked_by_verification;
} ShengChargePumpOutput;

static inline void sheng_charge_pump_init(ShengChargePumpState *st)
{
    if (!st) return;
    for (unsigned i = 0; i < sizeof(*st); ++i) ((uint8_t *)st)[i] = 0u;
}

static inline void sheng_charge_pump_clear_verification(ShengChargePumpState *st)
{
    st->active = 0u;
    st->cpu_assertion = 0u;
    st->deep_sleep = 0u;
    st->pending_verification = 0u;
    st->verification_failed = 0u;
    st->pending_since_ms = 0u;
    st->retry_at_ms = 0u;
}

static inline void sheng_charge_pump_step(ShengChargePumpState *st,
                                          const ShengChargePumpInput *in,
                                          ShengChargePumpOutput *out)
{
    if (!st || !in || !out) return;
    if (!st->initialized) st->initialized = 1u;
    for (unsigned i = 0; i < sizeof(*out); ++i) ((uint8_t *)out)[i] = 0u;

    const uint8_t eligible = in->external && in->online && in->charging && !in->full &&
                             in->driver_usable && in->high_power_route;
    if (!eligible) {
        sheng_charge_pump_clear_verification(st);
        return;
    }
    if (in->deep_sleep) {
        st->active = 0u;
        st->cpu_assertion = 0u;
        st->deep_sleep = 1u;
        st->pending_verification = 0u;
        out->blocked_by_sleep = 1u;
        return;
    }
    if (!in->fresh) {
        st->active = 0u;
        st->cpu_assertion = 0u;
        st->deep_sleep = 0u;
        st->pending_verification = 0u;
        out->blocked_by_freshness = 1u;
        return;
    }

    if (st->verification_failed) {
        if (in->now_ms < st->retry_at_ms) {
            st->active = 0u;
            st->cpu_assertion = 0u;
            out->blocked_by_verification = 1u;
            return;
        }
        st->verification_failed = 0u;
        st->pending_verification = 0u;
        st->retry_at_ms = 0u;
    }

    if (!in->controller_allow) {
        st->active = 0u;
        st->cpu_assertion = 0u;
        st->pending_verification = 0u;
        return;
    }

    const uint8_t measured =
        in->pump_bus_known && in->pump_bus_current_ma >= SHENG_CHARGE_PUMP_MIN_CURRENT_MA &&
        in->pump_bus_voltage_known &&
        in->pump_bus_voltage_mv >= SHENG_CHARGE_PUMP_MIN_VOLTAGE_MV;
    if (measured) {
        if (!st->active) ++st->sessions;
        st->active = 1u;
        st->cpu_assertion = 1u;
        st->deep_sleep = 0u;
        st->pending_verification = 0u;
        st->verification_failed = 0u;
        st->retry_at_ms = 0u;
        out->active = 1u;
        out->request_cpu_assertion = 1u;
        out->verified_delivery = 1u;
        return;
    }

    if (!st->pending_verification) {
        st->pending_verification = 1u;
        st->pending_since_ms = in->now_ms;
    }
    if (in->now_ms >= st->pending_since_ms &&
        in->now_ms - st->pending_since_ms >= SHENG_CHARGE_PUMP_VERIFY_MS) {
        st->active = 0u;
        st->cpu_assertion = 0u;
        st->pending_verification = 0u;
        st->verification_failed = 1u;
        st->retry_at_ms = in->now_ms + SHENG_CHARGE_PUMP_RETRY_MS;
        ++st->verification_failures;
        out->blocked_by_verification = 1u;
        return;
    }

    if (!st->active) ++st->sessions;
    st->active = 1u;
    st->cpu_assertion = 1u;
    st->deep_sleep = 0u;
    out->active = 1u;
    out->request_cpu_assertion = 1u;
    out->verified_delivery = 0u;
}

#ifdef __cplusplus
}
#endif
#endif
