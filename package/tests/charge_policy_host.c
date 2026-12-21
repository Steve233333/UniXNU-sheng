/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../ShengChargePolicy.h"

static void test_ucsi_plan_default(void) {
    ShengChargeUcsiPlan plan = {};
    sheng_charge_ucsi_plan_init(&plan, 0, 0);
    assert(plan.timer_ms == 1500u);
    assert(plan.release_on_cycle == 1u);
    assert(plan.explicit_arg == 0u);
    assert(sheng_charge_ucsi_remaining_ms(&plan, 0, 1000, 1000) == 1500u);
    assert(sheng_charge_ucsi_remaining_ms(&plan, 0, 1000, 2200) == 300u);
    assert(sheng_charge_ucsi_remaining_ms(&plan, 1, 1000, 1100) == 150u);
    assert(sheng_charge_ucsi_remaining_ms(&plan, 1, 1000, 1250) == 0u);
    assert(sheng_charge_ucsi_remaining_ms(&plan, 0, 1000, 2500) == 0u);
    assert(sheng_charge_ucsi_remaining_ms(&plan, 0, 2000, 1000) == 1500u);
}

static void test_ucsi_plan_explicit(void) {
    ShengChargeUcsiPlan plan = {};
    sheng_charge_ucsi_plan_init(&plan, 1, 0);
    assert(plan.timer_ms == 0u);
    assert(plan.release_on_cycle == 0u);
    assert(plan.explicit_arg == 1u);
    assert(sheng_charge_ucsi_remaining_ms(&plan, 0, 100, 100) == 0u);

    sheng_charge_ucsi_plan_init(&plan, 1, 2);
    assert(plan.timer_ms == 2000u);
    assert(sheng_charge_ucsi_remaining_ms(&plan, 1, 1000, 1200) == 1800u);

    sheng_charge_ucsi_plan_init(&plan, 1, 601);
    assert(plan.timer_ms == 600000u);
}

static void test_ucsi_reconnect_policy(void) {
    const uint32_t connected_sink = (1u << 19) | (3u << 16);
    const uint32_t connected_source = (1u << 19) | (1u << 20);
    const uint32_t disconnected = 0u;

    assert(sheng_charge_ucsi_should_reconnect(0, 0, 7, connected_sink, 1) == 0);
    assert(sheng_charge_ucsi_should_reconnect(0, 0, 7, connected_sink, 0) == 1);
    assert(sheng_charge_ucsi_should_reconnect(0, 0, 7, connected_source, 1) == 1);
    assert(sheng_charge_ucsi_should_reconnect(0, 0, 7, disconnected, 1) == 1);
    assert(sheng_charge_ucsi_should_reconnect(1, 7, 7, connected_sink, 1) == 0);
    assert(sheng_charge_ucsi_should_reconnect(1, 7, 8, connected_sink, 1) == 1);
}

int main(void) {
    test_ucsi_plan_default();
    test_ucsi_plan_explicit();
    test_ucsi_reconnect_policy();
    puts("PASS: UCSI settle plan and boot-cable reconnect policy");
    return 0;
}
