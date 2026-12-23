/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host tests for ShengThermal and the macOS pressure bridge wire helpers. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../ThermalLevel.h"

static ShengThermalInput board_input(void)
{
    ShengThermalInput in = {};
    in.flags = SHENG_THERMAL_IN_TSENS | SHENG_THERMAL_IN_BOARD;
    in.cpu_mc[0] = 45000;
    in.cpu_mc[1] = 48000;
    in.cpu_mc[2] = 50000;
    in.gpu_mc = 45000;
    in.cpuss_mc = 45000;
    in.other_mc = 45000;
    in.ddr_mc = 45000;
    in.battery_mc = 35000;
    in.quiet_mc = 35000;
    in.cpu_adc_mc = 40000;
    in.wifi_mc = 35000;
    in.charger0_mc = 44000;
    return in;
}

static void test_stock_xiaomi_cooling_tables(void)
{
    ShengThermalState st;
    ShengThermalOutput out;
    ShengThermalInput in = board_input();
    sheng_thermal_init(&st);
    sheng_thermal_step(&st, &in, &out);
    assert(out.skin_mc == 36684);
    assert(out.cpu_step[0] == 0u && out.cpu_cap_khz[0] == 0u);
    assert(out.cpu_step[1] == 0u && out.cpu_cap_khz[1] == 0u);
    assert(out.cpu_step[2] == 0u && out.cpu_cap_khz[2] == 0u);
    assert(out.gpu_monitor_state == 2u && out.gpu_max_level == 4u);
    assert(out.stage == SHENG_THERMAL_STAGE_MODERATE);

    /* Virtual skin 46.095 C reaches SS-CPU3/CPU7 steps 6 and GPU state 4. */
    in.battery_mc = 40000;
    in.quiet_mc = 40000;
    in.cpu_adc_mc = 50000;
    in.charger0_mc = 45000;
    in.wifi_mc = 35000;
    in.now_ms = 1000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.skin_mc == 46095);
    assert(out.cpu_step[0] == 0u && out.cpu_cap_khz[0] == 0u);
    assert(out.cpu_step[1] == 7u && out.cpu_cap_khz[1] == 1171200u);
    assert(out.cpu_step[2] == 7u && out.cpu_cap_khz[2] == 1132800u);
    assert(out.gpu_monitor_state == 4u && out.gpu_max_level == 2u);
    assert(out.stage == SHENG_THERMAL_STAGE_HEAVY);
    assert(out.reason_mask & SHENG_THERMAL_REASON_CPU3_STEP);
    assert(out.reason_mask & SHENG_THERMAL_REASON_CPU7_STEP);
    assert(out.reason_mask & SHENG_THERMAL_REASON_GPU_MONITOR);

    /* Virtual skin 57.780 C crosses SS-CPU0 and saturates the big-core tables. */
    in.battery_mc = 45000;
    in.quiet_mc = 45000;
    in.cpu_adc_mc = 55000;
    in.charger0_mc = 45000;
    in.wifi_mc = 30000;
    in.now_ms = 2000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.skin_mc == 46095 && st.skin_glitch_streak == 1u);
    in.now_ms = 3000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.skin_mc == 46095 && st.skin_glitch_streak == 2u);
    in.now_ms = 4000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.skin_mc == 57780);
    assert(out.cpu_step[0] == 1u && out.cpu_cap_khz[0] == 1017600u);
    assert(out.cpu_step[1] == 9u && out.cpu_cap_khz[1] == 614400u);
    assert(out.cpu_step[2] == 9u && out.cpu_cap_khz[2] == 729600u);
    assert(out.stage == SHENG_THERMAL_STAGE_HEAVY);

    /* Cooling uses the stock clear thresholds: CPU3 must pass 37 C before step 1 clears. */
    in.battery_mc = 20000;
    in.quiet_mc = 20000;
    in.cpu_adc_mc = 30000;
    in.wifi_mc = 30000;
    in.charger0_mc = 30000;
    in.now_ms = 5000;
    sheng_thermal_step(&st, &in, &out);
    in.now_ms = 6000;
    sheng_thermal_step(&st, &in, &out);
    in.now_ms = 7000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.skin_mc == 16265);
    assert(out.cpu_step[1] == 0u && out.cpu_cap_khz[1] == 0u);
    assert(out.cpu_step[2] == 0u && out.cpu_cap_khz[2] == 0u);
    assert(out.cpu_step[0] == 0u);
    assert(out.gpu_monitor_state == 0u && out.gpu_max_level == 8u);
    assert(out.stage == SHENG_THERMAL_STAGE_NOMINAL);
}

static void test_physical_trips_and_critical(void)
{
    ShengThermalState st;
    ShengThermalOutput out;
    ShengThermalInput in = {};
    in.flags = SHENG_THERMAL_IN_TSENS;
    in.cpu_mc[0] = in.cpu_mc[1] = in.cpu_mc[2] = 30000;
    in.gpu_mc = 35000;
    in.cpuss_mc = 30000;
    in.other_mc = 30000;
    in.ddr_mc = 30000;
    in.now_ms = 1000;
    sheng_thermal_init(&st);
    sheng_thermal_step(&st, &in, &out);
    /* No board ADC: TSENS fallback is used, never stale virtual skin. */
    assert(out.skin_mc == 35000);
    assert(out.reason_mask & SHENG_THERMAL_REASON_SKIN_FALLBACK);
    assert(out.stage == SHENG_THERMAL_STAGE_MODERATE);

    in.cpu_mc[1] = 108100;
    in.now_ms = 2000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.cpu_emergency_max == 1u && out.cpu_safety_pct[1] == 85u);
    assert(out.stage == SHENG_THERMAL_STAGE_HEAVY);
    assert(out.reason_mask & SHENG_THERMAL_REASON_CPU_PHYS);

    in.cpu_mc[1] = 110100;
    in.now_ms = 3000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.cpu_emergency_max == 2u && out.cpu_safety_pct[1] == 65u);
    assert(out.stage == SHENG_THERMAL_STAGE_TRAPPING);
    in.cpu_mc[1] = 100500;
    in.now_ms = 4000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.cpu_emergency_max == 2u); /* hysteresis still holds above 100 C */
    in.cpu_mc[1] = 100000;
    in.now_ms = 5000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.cpu_emergency_max == 0u && out.cpu_safety_pct[1] == 100u);

    /* GPU 95 C forces the emergency OPP ceiling (L1 = 220 MHz). */
    in.gpu_mc = 95000;
    in.now_ms = 6000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.gpu_emergency_state == 1u && out.gpu_max_level == 1u);
    assert(out.stage == SHENG_THERMAL_STAGE_TRAPPING);
    in.gpu_mc = 90000;
    in.now_ms = 7000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.gpu_emergency_state == 0u);

    /* DDR 90/115 C and CPUSS 115 C follow their stock DTB trips. */
    in.ddr_mc = 90000;
    in.now_ms = 8000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.ddr_state == 1u);
    in.ddr_mc = 115000;
    in.now_ms = 9000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.ddr_state == 2u && out.stage == SHENG_THERMAL_STAGE_TRAPPING);
    in.ddr_mc = 110000;
    in.cpuss_mc = 115000;
    in.now_ms = 10000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.ddr_state == 1u && out.cpuss_state == 1u);

    /* Critical 125 C must be sustained for 3 seconds before Sleeping. */
    in.cpu_mc[0] = 125000;
    in.now_ms = 20000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.stage == SHENG_THERMAL_STAGE_TRAPPING);
    in.now_ms = 22999;
    sheng_thermal_step(&st, &in, &out);
    assert(out.stage == SHENG_THERMAL_STAGE_TRAPPING);
    in.now_ms = 23000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.stage == SHENG_THERMAL_STAGE_SLEEPING);
    assert(out.reason_mask & SHENG_THERMAL_REASON_CRITICAL);
    in.cpu_mc[0] = 119000;
    in.now_ms = 24000;
    sheng_thermal_step(&st, &in, &out);
    assert(out.stage != SHENG_THERMAL_STAGE_SLEEPING);
}

static void test_service_wire_helpers(void)
{
    uint32_t keys[THERMAL_LEVEL_SLOTS];
    uint32_t values[THERMAL_LEVEL_SLOTS];
    thermal_level_fill_keys(keys);
    assert(keys[0] == THERMAL_LEVEL_KEY_MTPL);
    for (unsigned i = 1; i < THERMAL_LEVEL_SLOTS; ++i) assert(keys[i] == 0u);
    thermal_level_fill_values(values, 3u);
    assert(values[0] == 3u);
    for (unsigned i = 1; i < THERMAL_LEVEL_SLOTS; ++i) assert(values[i] == 0u);
    assert(thermal_level_iopm_warning(SHENG_THERMAL_STAGE_NOMINAL) == 0u);
    assert(thermal_level_iopm_warning(SHENG_THERMAL_STAGE_HEAVY) == 0u);
    assert(thermal_level_iopm_warning(SHENG_THERMAL_STAGE_TRAPPING) == 100u);
    assert(thermal_level_iopm_warning(SHENG_THERMAL_STAGE_SLEEPING) == 110u);

    struct thermal_level_use use = {};
    thermal_level_use_read(&use, 42);
    thermal_level_use_read(&use, 42);
    assert(use.client[0].pid == 42 && use.client[0].reads == 2u);
    uint8_t write[THERMAL_LEVEL_WRITE_BYTES] = {};
    write[0] = 2u;
    write[8] = 'm'; write[9] = 'T'; write[10] = 'P'; write[11] = 'L';
    assert(thermal_level_use_write(&use, write) == 1);
    assert(use.writes == 1u && use.write_keys == 2u);
}

int main(void)
{
    test_stock_xiaomi_cooling_tables();
    test_physical_trips_and_critical();
    test_service_wire_helpers();
    puts("PASS ShengThermal stock tables, physical trips and service helpers");
    return 0;
}
