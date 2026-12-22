# Xiaomi Pad 6S Pro (sheng) AP-side charging stack map

Date: 2026-12-23 (Asia/Shanghai)

## Purpose

This is the working map for porting the stock Android AP-side charging logic
to the macOS/XNU driver. The stock ADSP firmware already contains the
BQ2597x charge-pump state machine; the missing part is the AP-side charger
classification, event dispatch, authentication trigger, FCC/ICL voting, and
thermal/JEITA policy.

The stock modules are not stripped, so function names, strings, relocation
targets, and BTF are available for read-only analysis.

## Source modules

From `vendor_dlkm_a/lib/modules`:

- `qti_battery_charger.ko` (360 KiB)
- `xm_charger.ko` (92 KiB)
- `xm_battmngr_init.ko` (25 KiB)

All three are AArch64 Linux kernel modules with `vermagic=5.15.78` and
`scmversion=g0436609d5582`. They cannot be loaded into XNU; their logic must be
reimplemented in the macOS driver.

## Recovered USB type table

`qti_battery_charger.ko` contains the `power_supply_usb_type_text` pointer
array. Resolving its `.rodata` relocations gives the exact enum order:

| Value | Name |
|---:|---|
| 0 | `Unknown` |
| 1 | `SDP` |
| 2 | `DCP` |
| 3 | `CDP` |
| 4 | `ACA` |
| 5 | `C` |
| 6 | `PD` |
| 7 | `PD_DRP` |
| 8 | `PD_PPS` |
| 9 | `BrickID` |

`qc_power_supply_usb_type_text` gives the Xiaomi/QC-side type names:

| Index | Name |
|---:|---|
| 0 | `HVDCP` |
| 1 | `HVDCP_3` |
| 2 | `HVDCP_3P5` |
| 3 | `USB_FLOAT` |
| 4 | `HVDCP_3` |

The current macOS telemetry `adap=2 real=132` is not one of the standard
`power_supply_usb_type_text` values; it is the firmware/QTI real-type encoding
used by the Xiaomi stack. The exact mapping between `real_type` and the
`XM_VBUS_USB_*` names still needs to be completed from the event/state-machine
disassembly.

## Key symbols in qti_battery_charger.ko

Charger and USB property path:

- `qti_battery_charger_get_prop`
- `usb_psy_get_prop`, `usb_psy_set_prop`, `usb_psy_set_icl`
- `battery_chg_update_usb_type_work`
- `xm_batt_update_work`
- `xm_charger_debug_info_print_work`
- `get_batt_authentication`

Debugfs / property nodes:

- `authentic_show`, `authentic_store`
- `slave_authentic_show`, `slave_authentic_store`
- `pd_verifed_show`, `pd_verifed_store`
- `pdo2_show`
- `apdo_max_show`
- `power_max_show`
- `pps_ptf_show`, `pps_ptf_store`
- `quick_charge_type_show`
- `real_type_show`
- `usb_real_type_show`
- `bq2597x_chip_ok_show`, `bq2597x_slave_chip_ok_show`
- `bq2597x_bus_current_show`, `bq2597x_slave_bus_current_show`
- `bq2597x_bus_voltage_show`, `bq2597x_battery_voltage_show`
- `bq2597x_battery_present_show`, `bq2597x_slave_battery_present_show`
- `bq2597x_bus_delta_show`

The module also exposes the Xiaomi property names:

- `XM_PROP_REAL_TYPE`
- `XM_PROP_PD_VERIFED`
- `XM_PROP_PDO2`
- `XM_PROP_APDO_MAX`
- `XM_PROP_POWER_MAX`
- `XM_PROP_FASTCHGMODE`
- `XM_PROP_QUICK_CHARGE_TYPE`
- `XM_PROP_PPS_PTF`
- `XM_PROP_AUTHENTIC`, `XM_PROP_SLAVE_AUTHENTIC`
- `XM_PROP_BQ2597X_CHIP_OK`, `XM_PROP_BQ2597X_SLAVE_CHIP_OK`
- `XM_PROP_BQ2597X_BUS_CURRENT`, `XM_PROP_BQ2597X_SLAVE_BUS_CURRENT`
- `XM_PROP_BQ2597X_BUS_VOLTAGE`, `XM_PROP_BQ2597X_BATTERY_VOLTAGE`
- `XM_PROP_VDM_CMD_AUTHENTICATION`
- `XM_PROP_VDM_CMD_CHARGER_VERSION`
- `XM_PROP_VDM_CMD_CHARGER_VOLTAGE`
- `XM_PROP_VDM_CMD_CHARGER_TEMP`
- `XM_PROP_VDM_CMD_REVERSE_AUTHEN`

## Key symbols in xm_charger.ko

Charger event handlers:

- `charger_process_event_pd`
- `charger_process_event_cp`
- `charger_process_event_mainchg`
- `charger_process_event_mcu`
- `charger_process_event_irq`
- `xm_handler_adsp_workfunc`
- `xm_charger_irq_workfunc`

Charger policy and voting:

- `xm_get_chg_usb_type`
- `xm_charger_set_fastcharge_mode`
- `xm_charger_get_fastcharge_mode`
- `xm_charger_thermal`
- `xm_charger_parse_dt_therm`
- `xm_charger_create_votable`
- `xm_charger_fcc_vote_callback`
- `xm_charger_fv_vote_callback`
- `xm_charger_icl_vote_callback`
- `xm_charger_input_suspend_vote_callback`
- `xm_charger_smart_batt_vote_callback`
- `xm_charger_awake_vote_callback`
- `bq_check_vote`
- `charger_jeita_init`, `charger_jeita_start_stop`, `charger_jeita_deinit`
- `xm_enable_charger`, `xm_disable_charger`

Event and message names recovered from strings:

- `BATTMNGR_EVENT_PD`
- `BATTMNGR_EVENT_CP`
- `BATTMNGR_EVENT_THERMAL`
- `BATTMNGR_MSG_PD_ACTIVE`
- `BATTMNGR_MSG_PD_VERIFED`
- `BATTMNGR_MSG_CP_MASTER`
- `BATTMNGR_MSG_CP_SLAVE`
- `BATTMNGR_MSG_MAINCHG_TYPE`
- `BATTMNGR_MSG_MCU_TYPE`
- `BATTMNGR_MSG_PD_AUDIO`

Voter names:

- `BQ_FCC_VOTER`, `BQ_FV_VOTER`, `BQ_ICL_VOTER`
- `JEITA_VOTER`
- `THERMAL_DAEMON_VOTER`
- `CHG_AWAKE_VOTER`, `CHG_INIT_VOTER`
- `Nanosic_FCC`, `Nanosic_FV`, `Nanosic_ICL`

`xm_get_chg_usb_type` disassembly confirms that it reads fields from
`g_battmngr_noti` and writes the resulting `real_type`/`usb_type` back into
the charger state. The exact field-to-name mapping still needs to be
completed from `xm_battmngr_init.ko` and `qti_battery_charger.ko` write sites.

`battmngr_notifier_call` in `xm_battmngr_init.ko` has an eight-entry jump
table at `.rodata+0`. Decoding it gives the event dispatch:

| Event | Handler |
|---:|---|
| 1 | `battery_process_event_fg` |
| 2 | no-op |
| 3 | `charger_process_event_mainchg` |
| 4 | no-op |
| 5 | `charger_process_event_mcu` |
| 6 | `charger_process_event_irq` |
| 7 | no-op |
| 8 | `xm_charger_thermal` |

`xm_get_chg_usb_type` has two special cases visible in the disassembly:
`0x38` (56) with the `0x04`/`0x80` capability bits sets the
`g_battmngr_noti+0x30` flag, and `0x3b` (59) maps to `usb_type = 6` (PD)
when that flag is set. The normal path copies `g_battmngr_noti+0x22` into
the charger's `real_type` field.

## Voter write protocol

`write_voter_prop_id` in `qti_battery_charger.ko` builds a 28-byte PMIC-GLINK
request. The disassembly fixes the layout:

| Offset | Field |
|---:|---|
| 0 | owner `32778` |
| 4 | type `1` (request) |
| 8 | opcode `0x51` |
| 12 | property ID `0xE5` |
| 16 | value (µA for ICL) |
| 20 | voter type (u8: `0` FCC, `1` FV, `2` ICL) |
| 24 | write flag `1` |

`xm_charger_icl_vote_callback` calls `write_voter_prop_id(2, value)`, so the
stock AP-side ICL adjustment is the 28-byte voter request above, not the
24-byte USB_SET property 5 request. The first diagnostic boot confirmed this
distinction on hardware:

```text
charger: ... real=132 icl=1600 max=2700 ... fcc=2000 ...
charger-probe: svid=0 pdo2=0 id=0 apdo=33 pps_ptf=0 fg_fast=0
               vdm=0/0/0 power_max=33 pd_verified=0 fast=0 quick=0
               pumps=1/1 bus=0/0 vbus=8462 vbat=4096 valid=3fffff err=0 to=0
```

The probe read every field without error, proving the ADSP service is alive
and exposing the properties. The attachment is a pure HVDCP Class-B source
with a 33 W reported maximum, no PD/PPS/MiPPS authentication, and both BQ2597x
chips present but not delivering bus current. The earlier 24-byte USB_SET
writes returned result 0 but left ICL at 1.6 A; `ShengBattmgr.c` now uses the
28-byte `0x51/0xE5/voter=2` form for the HVDCP step-up path.

## Second hardware run: 65 W PD/PPS and 120 W HVDCP

After the 28-byte voter reply fix, the device was tested with a 65 W
Thunderbolt 4/5 C-to-C adapter and a 120 W A-to-C adapter.

| Attachment | Detection | Limits | Pump telemetry | Actual battery net |
|---|---|---|---|---:|
| 65 W C-to-C, stable sample | `adap=8 real=8` (PD_PPS) | `icl=3000 max=3000 fcc=5000` | `ok=1/1 bus_current=1481/1273 mA bus_voltage=8625 mV` | `4.875 A × 4.241 V ≈ 20.7 W` |
| 120 W A-to-C, stable sample | `adap=2 real=132` (HVDCP Class B) | `icl=2700 max=2700 fcc=5000 backoff=0` | `ok=1/1 bus_current=2465/0 mA bus_voltage=8681 mV` | `4.418 A × 4.236 V ≈ 18.7 W` |

The 65 W PD/PPS path activates both BQ2597x pumps and reaches about 24 W at
the pump bus and about 21 W at the battery. The generic PD/PPS adapter fails
Xiaomi adapter authentication as expected (`charger-auth result=-60`,
`adapter=0`), but the ADSP still allows the charge-pump path.

The 120 W A-to-C path now reports `icl=2700`, `backoff=0`, `reply=24` and
`res=0`, with pump 1 carrying about 2.4-2.55 A. It reaches about 21-22 W at
the pump bus and about 19 W at the battery. The remaining limit is the
single-pump HVDCP Class-B path; the current A-to-C cable does not show
Xiaomi MiPPS auth (`svid=0`, `pdo2=0`, `pd_verified=0`, `fast=0`).

One diagnostic caveat: `charge-flow usb_mw` still reads only a few hundred mW
because `BmUsbCurrent` is reported as 69 mA in these charge-pump modes. Use
battery current × battery voltage and pump bus current × bus voltage for the
actual power calculation; the USB-current telemetry path needs a separate fix.

## Key symbols in xm_battmngr_init.ko

- `xm_battmngr_probe`
- `battmngr_notifier_call`
- `xm_battmngr_remove`
- `xm_battmngr_shutdown`
- `battery_process_event_fg`
- `xm_charger_init`, `xm_charger_deinit`, `xm_charger_thermal`

The module exports `g_battmngr` and registers `g_battmngr_noti`. Its strings
list the full battery-manager property surface, including:

- `real_type`, `pd_active`, `pd_verified`, `power_max`, `protocol_curr`,
  `protocol_volt`, `typec_curr`, `typec_state`
- `thermal_level`, `thermal_levels`, `thermal_mitigation`,
  `thermal_mitigation_icl`, `thermal_mitigation_pd`,
  `thermal_mitigation_pd_cp`, `thermal_mitigation_qc2`,
  `thermal_mitigation_dcp`
- `fcc_votable`, `fv_votable`, `usb_icl_votable`, `input_suspend_votable`,
  `smart_batt_votable`, `awake_votable`
- `ffc_cv`, `non_ffc_cc`, `non_ffc_cv`, `non_ffc_ieoc`, `ffc_ieoc_h`,
  `ffc_ieoc_l`, `ffc_term_curr`
- `jeita_fcc_cfg`, `jeita_fv_cfg`, `jeita_fcc_config`, `jeita_fv_config`,
  `jeita_fcc_index`, `jeita_fv_index`, `jeita_hot_th`, `jeita_cold_th`
- `fg1_*`, `fg2_*`, `batt_*`, `chg_*`, `cp_msg`, `pd_msg`, `mainchg_msg`,
  `mcu_msg`, `fg_msg`, `irq_msg`

This is the AP-side glue that the macOS driver currently lacks.

## ADSP firmware boundary

The stock ADSP firmware in `modem_a:/image/adsp.mdt` + `adsp.b*` already
contains:

- `battmngr_pd` / `pd_battmngr_init`
- `BattMngrDevice`, `battmngr_platform`, `battmngr_plat_scpqchg_exfg_r1`,
  `battmngr_plat_scpqchg_qbg_r1`
- `BattMngrTech_Jeita_R1`
- `BattMngrTech_BQG_Sha256_Auth_Start/Check`
- `cp_charger.c` BQ2597x handling
- `icm_mcp_bq_cv.c`, `icm_mcp_cv.c`, `icm_mcp_dx.c`,
  `icm_mcp_wls_bq_cv.c`, `icm_scp_inov.c`, `icm_scp_svs.c`
- PD/PPS contract and Xiaomi VDM authentication strings

The ADSP firmware is therefore the lower half. The AP-side modules above are
the upper half that must be ported into `ShengBattery.cpp`,
`ShengBattmgr.c`, and `ShengChargeAuth.c`.

## Read-only probe implementation

The first macOS-side probe is now wired into the normal battery-manager
refresh cycle in `ShengBattmgr.c`. These board properties are read on every
attachment, independent of charger type and before authentication starts:

- `0x17` adapter SVID
- `0x19` PDO2
- `0x16` adapter ID
- `0x32` APDO max
- `0xe7` PPS PTF
- `0x8f` gauge fast-charge
- `0x0d` VDM version
- `0x0e` VDM voltage
- `0x0f` VDM temperature

The existing `0x33` power max, `0x18` PD verified, `0x2b` fast-charge mode,
`0x31` quick-charge type, and BQ2597x pump telemetry remain in the same
refresh. `ShengBattery.cpp` publishes the combined snapshot as
`native_charger_probe_stats`, and `BootDiagExport.c` prints it as:

```text
charger-probe: svid=... pdo2=... id=... apdo=... pps_ptf=... fg_fast=...
               vdm=... power_max=... pd_verified=... fast=... quick=...
               pumps=... bus=... vbus=... vbat=... valid=... cycles=... err=... to=...
```

This probe is read-only. It does not start authentication, change limits, or
enable the charge pump. Its purpose is to show what the ADSP exposes on the
current attachment before the classifier/dispatch code is implemented.

Host validation without the local ASan runtime (which hangs on this machine):

- `battmgr_host`: PASS, 27,019 checks
- `charge_thermal_host`: PASS, 227 checks
- `charge_policy_host`: PASS
- `charge_auth_host`: PASS
- C++17 header check: PASS
- `ShengBattery.cpp` / `ShengBattmgr.c` / `BootDiagExport.c` contract checks: PASS

## Next steps

1. Finish the event-number and property-ID mapping from the jump tables and
   debugfs/property tables in the three modules.
2. Boot a temporary diagnostic image and read `charger-probe:` on the current
   attachment to confirm which ADSP properties are actually exposed.
3. Implement the classifier/dispatch in `ShengBattery.cpp` and
   `ShengBattmgr.c` using the stock mapping, not a cable-specific branch.
4. Port the FCC/ICL/thermal/JEITA voting policy and pump enable/disable path.
5. Build a temporary test image and validate with `fastboot boot` before
   writing any partition.
