/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host tests for the decoupled sheng charging architecture:
 *   ShengChargeCell       - stock DTBO JEITA/SoC/voltage envelope and absolute NTC guards
 *   ShengChargeController - route classification, xm_charger tables, HVDCP ICL state machine
 *   ShengChargePump       - fresh-observation and assertion gating
 *   ShengBattmgr          - low-level voter/USB_SET queueing without a second policy owner */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ShengBattmgr.h"
#include "../ShengChargeCell.h"
#include "../ShengChargeController.h"
#include "../ShengChargePump.h"
#include "../ShengChargeThermal.h"

static unsigned g_checks;
#define CHECK(expr) do { \
    ++g_checks; \
    if (!(expr)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

static ShengChargeCellInput normal_cell(void)
{
    ShengChargeCellInput in = {};
    in.flags = SHENG_CC_IN_BATT_TEMP | SHENG_CC_IN_USB_TEMP |
               SHENG_CC_IN_QUIET | SHENG_CC_IN_CHARGER0 |
               SHENG_CC_IN_VOLTAGE | SHENG_CC_IN_SOC | SHENG_CC_IN_CYCLES;
    in.battery_mc = 30500;
    in.usb_mc = 41000;
    in.quiet_mc = 35100;
    in.charger0_mc = 44100;
    in.battery_mv = 3850;
    in.current_ma = 500;
    in.soc_pct = 50;
    in.cycles = 120;
    return in;
}

static void test_cell_ignores_system_heat(void)
{
    ShengChargeCellState st;
    ShengChargeCellOutput out;
    ShengChargeCellInput in = normal_cell();
    sheng_charge_cell_init(&st);
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.temp_region == SHENG_CC_REGION_NORMAL);
    CHECK(out.fcc_ua == 22000000u);
    CHECK(out.thermal_level == 0u);
    CHECK(out.allow_fast == 1u);
    CHECK(out.allow_pump == 1u);
    CHECK(out.allow_input_boost == 1u);
    CHECK((out.reason_mask & (SHENG_CC_REASON_SKIN_WARM | SHENG_CC_REASON_SKIN_HOT)) == 0u);

    /* The day-time sample that falsely derated charging: battery 30.5 C,
     * quiet 35.1 C, charger0 44.1 C, and no CPU/Wi-Fi input at all. */
    in.quiet_mc = 35100;
    in.charger0_mc = 44100;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 22000000u && out.allow_pump && out.thermal_level == 0u);

    /* Even near the absolute skin guard, a normal cell temperature remains
     * eligible until the guard actually crosses its 55 C threshold. */
    in.quiet_mc = 54900;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.allow_pump && out.thermal_level == 0u && out.fcc_ua == 22000000u);

    in.quiet_mc = 55000;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(!out.allow_pump && out.thermal_level == 7u && out.fcc_ua == 4920000u);
    CHECK(out.reason_mask & SHENG_CC_REASON_SKIN_WARM);

    in.quiet_mc = 60000;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(!out.allow_fast && !out.allow_pump && out.thermal_level == 15u && out.fcc_ua == 300000u);

    in.quiet_mc = 50000;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.allow_fast && out.allow_pump && out.thermal_level == 0u && out.fcc_ua == 22000000u);
}

static ShengChargeCellOutput cell_at(int32_t mc)
{
    ShengChargeCellState st;
    ShengChargeCellOutput out;
    ShengChargeCellInput in = normal_cell();
    in.battery_mc = mc;
    sheng_charge_cell_init(&st);
    sheng_charge_cell_step(&st, &in, &out);
    return out;
}

static void test_stock_jeita_and_hysteresis(void)
{
    CHECK(cell_at(-10001).fcc_ua == 300000u && cell_at(-10001).safety_fallback);
    CHECK(cell_at(-5000).fcc_ua == 984000u);
    CHECK(cell_at(0).fcc_ua == 984000u);
    CHECK(cell_at(1000).fcc_ua == 1968000u);
    CHECK(cell_at(5000).fcc_ua == 1968000u);
    CHECK(cell_at(5001).fcc_ua == 4920000u);
    CHECK(cell_at(10000).fcc_ua == 4920000u);
    CHECK(cell_at(10001).fcc_ua == 7872000u);
    CHECK(cell_at(15000).fcc_ua == 7872000u);
    CHECK(cell_at(15001).fcc_ua == 22000000u && cell_at(15001).allow_pump);
    CHECK(cell_at(47900).fcc_ua == 22000000u && cell_at(47900).allow_pump);
    CHECK(cell_at(48000).fcc_ua == 4920000u && !cell_at(48000).allow_pump);
    CHECK(cell_at(58000).fcc_ua == 4920000u && !cell_at(58000).allow_pump);
    CHECK(cell_at(58001).fcc_ua == 300000u && !cell_at(58001).allow_fast);

    ShengChargeCellState st;
    ShengChargeCellOutput out;
    ShengChargeCellInput in = normal_cell();
    sheng_charge_cell_init(&st);
    in.battery_mc = 48100;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.temp_region == SHENG_CC_REGION_WARM);
    in.battery_mc = 46500; /* inside 2 C cooling hysteresis */
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.temp_region == SHENG_CC_REGION_WARM);
    in.battery_mc = 45900;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.temp_region == SHENG_CC_REGION_NORMAL && out.allow_pump);
}

static void test_safety_sensors_and_fallback(void)
{
    ShengChargeCellState st;
    ShengChargeCellOutput out;
    ShengChargeCellInput in = normal_cell();
    sheng_charge_cell_init(&st);
    sheng_charge_cell_step(&st, &in, &out);

    in.usb_mc = 55000;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(!out.allow_pump && out.thermal_level == 7u && out.fcc_ua == 4920000u);
    in.usb_mc = 60000;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(!out.allow_fast && out.thermal_level == 15u && out.fcc_ua == 300000u);
    in.usb_mc = 50000;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.allow_fast && out.allow_pump && out.thermal_level == 0u);

    in.charger0_mc = 60000;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(!out.allow_pump && out.thermal_level == 7u && out.fcc_ua == 4920000u);
    in.charger0_mc = 65000;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(!out.allow_fast && out.thermal_level == 15u);
    in.charger0_mc = 55000;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.allow_pump && out.thermal_level == 0u);

    sheng_charge_cell_init(&st);
    in = normal_cell();
    in.flags &= ~SHENG_CC_IN_USB_TEMP;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(!out.allow_pump && out.thermal_level == 7u && out.reason_mask & SHENG_CC_REASON_USB_MISSING);

    sheng_charge_cell_init(&st);
    in = normal_cell();
    in.flags &= ~SHENG_CC_IN_BATT_TEMP;
    in.battery_mc = SHENG_CC_TEMP_NONE;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(!out.allow_fast && !out.allow_pump && out.thermal_level == 15u &&
          out.fcc_ua == 500000u && out.safety_fallback);

    sheng_charge_cell_init(&st);
    in = normal_cell();
    in.flags &= ~(SHENG_CC_IN_SOC | SHENG_CC_IN_VOLTAGE);
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 500000u && !out.allow_pump && out.safety_fallback);
}

static void test_soc_voltage_full_and_cycles(void)
{
    ShengChargeCellState st;
    ShengChargeCellOutput out;
    ShengChargeCellInput in = normal_cell();
    sheng_charge_cell_init(&st);
    in.soc_pct = 90;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 2000000u && !out.allow_pump);
    in = normal_cell();
    in.soc_pct = 95;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 1000000u);
    in = normal_cell();
    in.soc_pct = 98;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 500000u);

    sheng_charge_cell_init(&st);
    in = normal_cell();
    in.battery_mv = 4361;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 22000000u && out.allow_pump);

    in.battery_mv = 4400;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 10000000u && out.allow_pump);
    in.battery_mv = 4420;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 6000000u && out.allow_pump);
    in.battery_mv = 4440;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 3000000u && out.allow_pump);
    in.battery_mv = 4460;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 1000000u && !out.allow_pump);
    in.battery_mv = 4480;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 300000u && !out.allow_pump);

    sheng_charge_cell_init(&st);
    in = normal_cell();
    in.flags |= SHENG_CC_IN_FULL;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 300000u && !out.allow_fast);
    in.flags &= ~SHENG_CC_IN_FULL;
    in.soc_pct = 99;
    in.battery_mv = 4350;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 300000u);
    in.soc_pct = 85;
    in.battery_mv = 4200;
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fcc_ua == 22000000u && out.allow_fast);

    in = normal_cell();
    in.cycles = 401;
    sheng_charge_cell_init(&st);
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fv_mv == 4460u);
    in.cycles = 801;
    sheng_charge_cell_init(&st);
    sheng_charge_cell_step(&st, &in, &out);
    CHECK(out.fv_mv == 4440u);
}

static ShengChargeControllerInput hv_input(void)
{
    ShengChargeControllerInput in = {};
    in.flags = SHENG_CHARGE_FACT_USB_ONLINE | SHENG_CHARGE_FACT_CHARGING |
               SHENG_CHARGE_FACT_PUMP_KNOWN | SHENG_CHARGE_FACT_PUMP1_OK |
               SHENG_CHARGE_FACT_PUMP2_OK | SHENG_CHARGE_FACT_ICL_KNOWN |
               SHENG_CHARGE_FACT_ICL_MAX_KNOWN | SHENG_CHARGE_FACT_VBUS_KNOWN |
               SHENG_CHARGE_FACT_FRESH | SHENG_CHARGE_FACT_GAUGE_VERIFIED;
    in.usb_adapter = 2;
    in.usb_real_type = 0x84;
    in.icl_current_ua = 1600000;
    in.icl_max_ua = 2700000;
    in.vbus_mv = 8400;
    in.pump_bus_current_ma = 2078;
    in.pump_bus_known = 1;
    in.sdp_limit_ua = 900000;
    return in;
}

static void test_routes_tables_and_pump_gate(void)
{
    ShengChargeCellState cell;
    ShengChargeControllerState ctrl;
    ShengChargeControllerOutput out;
    ShengChargeCellInput cellIn = normal_cell();
    ShengChargeControllerInput in = hv_input();
    sheng_charge_cell_init(&cell);
    sheng_charge_controller_init(&ctrl);
    in.now_ms = 0;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.route == SHENG_CHARGE_ROUTE_HVDCP);
    CHECK(out.control_flags == (SHENG_CHARGE_CONTROL_FRESH | SHENG_CHARGE_CONTROL_WRITE));
    CHECK(out.cell_fcc_ua == 22000000u && out.protocol_fcc_ua == 12300000u);
    CHECK(out.fcc_ua == 12300000u && out.allow_pump && out.pump_verified);
    CHECK(out.icl_due && out.icl_port == 0x84 && out.icl_target_ua == 2000000u);

    in.icl_in_flight = 1u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(!out.icl_due);

    in.icl_in_flight = 0u;
    in.icl_sets = 1u;
    in.icl_result = 0;
    in.icl_result_valid = 1u;
    in.icl_current_ua = 2000000;
    in.now_ms = 1000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(!out.icl_due && ctrl.last_success_ms == 1000u && ctrl.no_effect == 0u);

    in.now_ms = 6000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.icl_due && out.icl_target_ua == 2400000u);

    in.icl_sets = 2u;
    in.icl_current_ua = 2400000;
    in.now_ms = 6500u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    in.now_ms = 11500u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.icl_due && out.icl_target_ua == 2700000u);

    in.icl_sets = 3u;
    in.icl_current_ua = 2700000;
    in.now_ms = 12000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    in.now_ms = 17000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(!out.icl_due);

    /* A VBUS sag after a raise returns to the captured host baseline. */
    in.vbus_mv = 6800;
    in.now_ms = 22000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.hvdcp_backoff && out.icl_due && out.icl_target_ua == 1600000u);

    /* Two verified unanswered raises latch backoff instead of hammering the charger. */
    sheng_charge_cell_init(&cell);
    sheng_charge_controller_init(&ctrl);
    in = hv_input();
    in.now_ms = 100u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.icl_due && out.icl_target_ua == 2000000u);
    in.icl_sets = 1u;
    in.now_ms = 1000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    in.now_ms = 6001u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(ctrl.no_effect == 1u && out.hvdcp_no_effect == 1u && out.icl_due);
    in.icl_sets = 2u;
    in.now_ms = 7000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    in.now_ms = 12001u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(ctrl.no_effect == 2u && ctrl.hvdcp_backoff && out.hvdcp_backoff && !out.icl_due);

    /* No raw cell temperature disables input boost and final FCC. */
    sheng_charge_cell_init(&cell);
    sheng_charge_controller_init(&ctrl);
    cellIn = normal_cell();
    cellIn.flags &= ~SHENG_CC_IN_BATT_TEMP;
    cellIn.battery_mc = SHENG_CC_TEMP_NONE;
    in = hv_input();
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(!out.allow_input_boost && !out.icl_due && out.fcc_ua == 300000u);

    /* Per-route stock tables. */
    sheng_charge_cell_init(&cell);
    sheng_charge_controller_init(&ctrl);
    cellIn = normal_cell();
    in = hv_input();
    in.usb_adapter = 6;
    in.usb_real_type = 0;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.route == SHENG_CHARGE_ROUTE_PD && out.fcc_ua == 6000000u && out.allow_pump);

    sheng_charge_controller_init(&ctrl);
    in = hv_input();
    in.usb_adapter = 8;
    in.usb_real_type = 8;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.route == SHENG_CHARGE_ROUTE_PPS && out.allow_pump && out.pump_verified);

    sheng_charge_controller_init(&ctrl);
    in.flags |= SHENG_CHARGE_FACT_AUTH_VERIFIED;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.route == SHENG_CHARGE_ROUTE_MIPPS && out.allow_pump);

    /* On MiPPS, the official Xiaomi PID supplies the FCC request (up to
     * 22 A) and thermal level; ADSP remains the final ceiling. */
    sheng_charge_cell_init(&cell);
    sheng_charge_controller_init(&ctrl);
    in = hv_input();
    in.usb_adapter = 8;
    in.usb_real_type = 8;
    in.flags |= SHENG_CHARGE_FACT_AUTH_VERIFIED;
    in.thermal_policy_present = 1u;
    in.thermal_fcc_ua = 22000000u;
    in.thermal_level = 3u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.route == SHENG_CHARGE_ROUTE_MIPPS);
    CHECK(out.cell_fcc_ua == 22000000u && out.protocol_fcc_ua == 22000000u);
    CHECK(out.fcc_ua == 22000000u && out.thermal_level == 3u && out.allow_pump);

    /* Validation can never exceed the official 22 A request ceiling. */
    in.thermal_fcc_ua = 30000000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.protocol_fcc_ua == 22000000u && out.fcc_ua == 22000000u);

    sheng_charge_controller_init(&ctrl);
    in = hv_input();
    in.usb_adapter = 2;
    in.usb_real_type = 0;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.route == SHENG_CHARGE_ROUTE_DCP && out.fcc_ua == 3000000u && !out.allow_pump);

    sheng_charge_controller_init(&ctrl);
    in = hv_input();
    in.usb_adapter = 1;
    in.usb_real_type = 0;
    in.icl_current_ua = 100000;
    in.icl_max_ua = 900000;
    in.vbus_mv = 5000;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.route == SHENG_CHARGE_ROUTE_SDP && out.icl_due &&
          out.icl_port == 1 && out.icl_target_ua == 900000u && !out.allow_pump);

    /* A stale post-wake snapshot must not produce any firmware write. */
    sheng_charge_cell_init(&cell);
    sheng_charge_controller_init(&ctrl);
    in = hv_input();
    in.flags &= ~SHENG_CHARGE_FACT_FRESH;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.control_flags == 0u && !out.allow_fast && !out.allow_pump &&
          !out.icl_due && (out.reason_mask & SHENG_CC_REASON_STALE_OBSERVATION));

    /* HVDCP must not boost or claim pump permission before both gauges verify. */
    sheng_charge_cell_init(&cell);
    sheng_charge_controller_init(&ctrl);
    in = hv_input();
    in.flags &= ~SHENG_CHARGE_FACT_GAUGE_VERIFIED;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(!out.allow_pump && !out.allow_input_boost && !out.icl_due &&
          out.fcc_ua <= 4920000u &&
          (out.reason_mask & SHENG_CC_REASON_GAUGE_UNVERIFIED));

    /* A pump that never reports measured delivery gets a safe fixed-path cap. */
    sheng_charge_cell_init(&cell);
    sheng_charge_controller_init(&ctrl);
    in = hv_input();
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.icl_due && out.icl_target_ua == 2000000u && ctrl.baseline_ua == 1600000u);
    in.icl_in_flight = 0u;
    in.icl_sets = 1u;
    in.icl_result = 0;
    in.icl_result_valid = 1u;
    in.icl_current_ua = 2000000;
    in.now_ms = 1000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    in.now_ms = 6000u;
    in.flags |= SHENG_CHARGE_FACT_PUMP_UNVERIFIED;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(!out.allow_pump && !out.allow_fast && !out.allow_input_boost &&
          out.thermal_level >= 7u && out.fcc_ua <= 4920000u &&
          out.hvdcp_backoff && out.icl_due && out.icl_target_ua == 1600000u &&
          (out.reason_mask & SHENG_CC_REASON_PUMP_UNVERIFIED));

    /* The pump policy requires a fresh observation and releases on deep sleep. */
    ShengChargePumpState pump;
    ShengChargePumpInput pin = {};
    ShengChargePumpOutput pout = {};
    sheng_charge_pump_init(&pump);
    pin.external = pin.online = pin.charging = pin.controller_allow = 1u;
    pin.driver_usable = pin.high_power_route = 1u;
    pin.fresh = 0u;
    pin.pump_bus_known = 1u;
    pin.pump_bus_current_ma = 0u;
    pin.pump_bus_voltage_known = 1u;
    pin.pump_bus_voltage_mv = 8600u;
    pin.route = SHENG_CHARGE_ROUTE_HVDCP;
    pin.now_ms = 1000u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(!pout.active && pout.blocked_by_freshness && !pout.request_cpu_assertion);
    pin.fresh = 1u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(pout.active && pout.request_cpu_assertion && !pout.verified_delivery &&
          pump.pending_verification);
    pin.now_ms = 31000u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(pump.verification_failed && pump.verification_failures == 1u &&
          pout.blocked_by_verification && !pout.active && !pout.request_cpu_assertion);

    /* A later fresh observation may confirm the failure was false: one sample
     * is not enough, two consecutive samples restore the verified path. */
    pin.pump_bus_current_ma = 2100u;
    pin.now_ms = 100000u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(pump.verification_failed && pump.recovery_streak == 1u &&
          pout.blocked_by_verification && !pout.active);
    pin.now_ms = 102000u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(!pump.verification_failed && pump.verification_recoveries == 1u &&
          pump.recovery_streak == 0u && pout.active && pout.verified_delivery &&
          pout.request_cpu_assertion);

    /* Re-arm the timer with absent delivery, confirm a second failure, then
     * show that a new route/cable generation still clears the latch. */
    pin.pump_bus_current_ma = 20u;
    pin.now_ms = 150000u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(!pump.verification_failed && !pout.verified_delivery && pump.pending_verification);
    pin.now_ms = 180000u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(pump.verification_failed && pump.verification_failures == 2u &&
          pout.blocked_by_verification && !pout.active);
    pin.route = SHENG_CHARGE_ROUTE_PD;
    pin.pump_bus_current_ma = 2100u;
    pin.now_ms = 200000u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(!pump.verification_failed && pout.active && pout.request_cpu_assertion &&
          pout.verified_delivery);
    pin.deep_sleep = 1u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(!pout.active && pout.blocked_by_sleep && !pout.request_cpu_assertion);
    pin.deep_sleep = 0u;
    pin.pump_bus_current_ma = 20u;
    sheng_charge_pump_step(&pump, &pin, &pout);
    CHECK(pout.active && !pout.verified_delivery && pump.pending_verification);
}

static void test_official_charging_pid(void)
{
    ShengChargeThermal st;
    ShengCtInput in = {};
    ShengCtOutput out = {};
    sheng_ct_init(&st);
    in.battery_mc = 26400;
    in.quiet_mc = 29116;
    in.cpu_mc = 30000;
    in.wifi_mc = 30000;
    in.charger0_mc = 36800;
    in.usb_mc = 24844;
    in.board_valid = 1u;
    in.usb_valid = 1u;
    in.external = 1u;
    in.panel_off = 0u;
    in.gpu_busy_pm = 0u;
    in.dt_ms = SHENG_CT_POLL_MS;
    in.max_level = 15u;
    sheng_ct_step(&st, &in, &out);
    CHECK(out.fcc_ua == SHENG_CT_FCC_DEFAULT_UA);
    CHECK(out.thermal_level == 0u && out.jeita_tier == 0u && !out.usb_hot);
    CHECK(out.virtual_mc == 28217);

    /* Charging policy runs the stock PID from cell temperature only: board
     * NTCs and GPU load must not pull the virtual input into thermal derating. */
    sheng_ct_init(&st);
    in.battery_mc = 31300;
    in.quiet_mc = 40000; in.cpu_mc = 60000; in.wifi_mc = 50000; in.charger0_mc = 50000;
    in.board_valid = 0u;
    in.gpu_busy_pm = 1000u;
    sheng_ct_step(&st, &in, &out);
    CHECK(out.virtual_mc == 31300);
    CHECK(out.fcc_ua == SHENG_CT_FCC_DEFAULT_UA);
    CHECK(out.profile == SHENG_CT_PROFILE_NORMAL);

    /* JEITA remains a hard safety backstop even when PID requests 22 A. */
    sheng_ct_init(&st);
    in.battery_mc = 45000;
    sheng_ct_step(&st, &in, &out);
    CHECK(out.jeita_tier == 1u && out.fcc_ua <= 1000000u && out.thermal_level >= 14u);

    sheng_ct_init(&st);
    in.battery_mc = 46000;
    sheng_ct_step(&st, &in, &out);
    CHECK(out.jeita_tier == 2u && out.fcc_ua <= 500000u && out.thermal_level == 15u);
    sheng_ct_init(&st);
    in.battery_mc = 47000;
    sheng_ct_step(&st, &in, &out);
    CHECK(out.jeita_tier == 3u && out.fcc_ua <= 300000u);
}

static void test_hvdcp_restore_does_not_loop(void)
{
    ShengChargeCellState cell;
    ShengChargeControllerState ctrl;
    ShengChargeControllerOutput out;
    ShengChargeCellInput cellIn = normal_cell();
    ShengChargeControllerInput in = hv_input();
    sheng_charge_cell_init(&cell);
    sheng_charge_controller_init(&ctrl);

    /* Successful 1.6 A -> 2.0 A step. */
    in.now_ms = 0;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.icl_due && out.icl_target_ua == 2000000u);
    in.icl_sets = 1u;
    in.icl_result = 0;
    in.icl_result_valid = 1u;
    in.icl_current_ua = 2000000;
    in.now_ms = 1000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(!out.icl_due && !ctrl.verify_pending);

    /* A sag requests restoration to 1.6 A. */
    in.vbus_mv = 6800;
    in.now_ms = 6001u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(out.hvdcp_backoff && out.icl_due && out.icl_target_ua == 1600000u);

    /* The firmware ACKs the write but still reports 2.0 A: that is not a
     * successful downshift and must not be reclassified as "2.0 >= 1.6". */
    in.icl_sets = 2u;
    in.icl_current_ua = 2000000;
    in.now_ms = 6500u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(ctrl.verify_pending);
    in.now_ms = 11500u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(ctrl.no_effect == 1u && out.icl_due && out.icl_target_ua == 1600000u);

    /* A second no-effect reply exhausts the retry budget and latches backoff. */
    in.icl_sets = 3u;
    in.now_ms = 12000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(ctrl.verify_pending);
    in.now_ms = 17000u;
    sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
    CHECK(ctrl.no_effect == 2u && ctrl.hvdcp_backoff && !out.icl_due);

    for (unsigned i = 0; i < 20; ++i) {
        in.now_ms += 1000u;
        sheng_charge_controller_step(&cell, &ctrl, &cellIn, &in, &out);
        CHECK(!out.icl_due);
    }
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void test_battmgr_low_level_input_limit(void)
{
    ShengBattmgr b;
    uint8_t req[SHENG_BATTMGR_VOTER_BYTES] = {};
    uint8_t reply[SHENG_BATTMGR_VOTER_BYTES] = {};
    sheng_battmgr_init(&b);
    sheng_battmgr_set_input_limit(&b, 0x84, 2000000u);
    CHECK(sheng_battmgr_next(&b, req) == SHENG_BATTMGR_VOTER_BYTES);
    put32(reply, SHENG_BATTMGR_OWNER);
    put32(reply + 4, SHENG_BATTMGR_TYPE_REQUEST);
    put32(reply + 8, SHENG_BATTMGR_OP_BOARD_SET);
    put32(reply + 12, SHENG_BATTMGR_VOTER_PROP);
    put32(reply + 16, 2000000u);
    put32(reply + 20, SHENG_BATTMGR_VOTER_ICL);
    put32(reply + 24, 1u);
    CHECK(sheng_battmgr_receive(&b, reply, sizeof reply) == BmAnswer);
    CHECK(b.limit_sets == 1u && b.limit_result == 0 && !b.limit_backoff);

    sheng_battmgr_init(&b);
    sheng_battmgr_set_input_limit(&b, 1, 900000u);
    CHECK(sheng_battmgr_next(&b, req) == SHENG_BATTMGR_REQUEST_BYTES);
    sheng_battmgr_timeout(&b);
    CHECK(b.limit_result == -60 && b.limit_due == 0u);
}

int main(void)
{
    test_cell_ignores_system_heat();
    test_stock_jeita_and_hysteresis();
    test_safety_sensors_and_fallback();
    test_soc_voltage_full_and_cycles();
    test_routes_tables_and_pump_gate();
    test_official_charging_pid();
    test_hvdcp_restore_does_not_loop();
    test_battmgr_low_level_input_limit();
    printf("PASS %u charging architecture checks\n", g_checks);
    return 0;
}
