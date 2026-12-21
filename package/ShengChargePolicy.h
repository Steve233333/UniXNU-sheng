/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Cold-start UCSI settle policy and boot-cable authentication handoff.
 * Pure integer C11/C++17, no floating point, allocation or MMIO. */
#ifndef SHENG_CHARGE_POLICY_H
#define SHENG_CHARGE_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SHENG_CHARGE_UCSI_DEFAULT_SETTLE_MS = 1500u,
    SHENG_CHARGE_UCSI_MIN_CYCLE_SETTLE_MS = 250u,
    SHENG_CHARGE_UCSI_MAX_DELAY_SEC = 600u
};

typedef struct {
    uint32_t timer_ms;
    uint8_t release_on_cycle;
    uint8_t explicit_arg;
    uint16_t reserved;
} ShengChargeUcsiPlan;

/* Without ucsi-delay, defer UCSI_PPM_RESET (owner 32779) until the first
 * undisturbed battery-manager cycle completes (>=250 ms, bounded at 1500 ms).
 * An explicit ucsi-delay keeps its existing seconds-based meaning. */
static inline void sheng_charge_ucsi_plan_init(ShengChargeUcsiPlan *plan,
                                               int has_explicit_delay,
                                               uint32_t delay_sec) {
    if (!plan) return;
    plan->reserved = 0;
    if (has_explicit_delay) {
        const uint32_t clamped = delay_sec > (uint32_t)SHENG_CHARGE_UCSI_MAX_DELAY_SEC
                                     ? (uint32_t)SHENG_CHARGE_UCSI_MAX_DELAY_SEC
                                     : delay_sec;
        plan->timer_ms = clamped * 1000u;
        plan->release_on_cycle = 0;
        plan->explicit_arg = 1;
    } else {
        plan->timer_ms = (uint32_t)SHENG_CHARGE_UCSI_DEFAULT_SETTLE_MS;
        plan->release_on_cycle = 1;
        plan->explicit_arg = 0;
    }
}

/* Returns 0 when UCSI may start immediately after the first battery-manager
 * cycle, or the remaining milliseconds to keep deferring UCSI_PPM_RESET. */
static inline uint32_t sheng_charge_ucsi_remaining_ms(const ShengChargeUcsiPlan *plan,
                                                      int first_cycle_done,
                                                      uint64_t up_since_ms,
                                                      uint64_t now_ms) {
    if (!plan || plan->timer_ms == 0) return 0;
    const uint64_t elapsed = now_ms >= up_since_ms ? (now_ms - up_since_ms) : 0;
    if (elapsed >= (uint64_t)plan->timer_ms) return 0;
    if (plan->release_on_cycle && first_cycle_done) {
        if (elapsed >= (uint64_t)SHENG_CHARGE_UCSI_MIN_CYCLE_SETTLE_MS) return 0;
        return (uint32_t)((uint64_t)SHENG_CHARGE_UCSI_MIN_CYCLE_SETTLE_MS - elapsed);
    }
    return (uint32_t)((uint64_t)plan->timer_ms - elapsed);
}

/* Preserve an already-running boot-cable authentication across UCSI's initial
 * !cable_known -> true status handoff when the connector is attached as a sink.
 * Later connector generation changes always reconnect so PD swaps re-authenticate. */
static inline int sheng_charge_ucsi_should_reconnect(int cable_known,
                                                     uint32_t prev_gen,
                                                     uint32_t new_gen,
                                                     uint32_t ucsi_status,
                                                     int auth_online) {
    const int connected = (int)((ucsi_status >> 19) & 1u);
    const int otg_source = (int)((ucsi_status >> 20) & 1u);
    if (!cable_known) {
        if (auth_online && connected && !otg_source) return 0;
        return 1;
    }
    return new_gen != prev_gen ? 1 : 0;
}

#ifdef __cplusplus
}
#endif

#endif
