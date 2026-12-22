# Xiaomi Pad 6S Pro (sheng) stock charging firmware audit

Date: 2026-12-23 (Asia/Shanghai)

## Scope and safety

- Device: Xiaomi Pad 6S Pro 12.4, `sheng`, model `24018RPAC`, SM8550.
- Connection: TWRP Recovery over ADB, root shell.
- Current slot: `_b`.
- TWRP cmdline facts: `androidboot.hwversion=8.9.0`, `androidboot.hwc=CN`,
  `androidboot.ori=01`, `androidboot.dtbo_idx=48`, `androidboot.dtb_idx=6`.
- All operations were read-only. No partition was written, formatted, erased,
  or relocked. `vendor_a` was mounted read-only only to inspect its firmware
  fstab and was unmounted again.
- Local dump directory:
  `/Volumes/Untitled/sheng-recovery-dump-20261223`.
- No vendor binaries or proprietary modules are committed to this repository.

## Pulled images

| Image | Size (bytes) | SHA-256 |
|---|---:|---|
| `boot_a.img` | 201326592 | `7e5d5ab610c412587e52e76216d05b8af9bee3bedd82dac52de224d58f03b8f0` |
| `boot_b.img` | 201326592 | `bf9faac2670f5224c1a2fb8b223fb4b9aa5d1e8e5ecd7f9eb7224fe581b395b9` |
| `vendor_boot_a.img` | 100663296 | `8afe4e3ed39ba1fe33e3171b3b035f40410902bd5eba478b94d0e1da40bbcb3c` |
| `vendor_boot_b.img` | 100663296 | `2f30ea2ca6ea3752924f0c1e27c0ba74d0256de1bfc90cc4f6df6e5eaf1a6c98` |
| `dtbo_a.img` | 25165824 | `bd06ce1a243ef75ba6bcd969849190dcc0ff6097ff82124f8f0bfa1585c123dc` |
| `dtbo_b.img` | 25165824 | `6b7a56240077b9ee443fd0a40965008dfb8c5b2935a69e4a8334e59dc0f06b75` |
| `init_boot_a.img` | 8388608 | `42d8e0b0c7a5df6984cde8841231b6ddf1a21d4226d7c097e98c5baa27924059` |
| `init_boot_b.img` | 8388608 | `42d8e0b0c7a5df6984cde8841231b6ddf1a21d4226d7c097e98c5baa27924059` |
| `vendor_dlkm_a.img` | 41033728 | `d8d3a70be22ed50c170e38c0729c36ff86f801df1b2ad275de2319fdb986c6d8` |
| `dsp_a.img` | 67108864 | `9aa0d30446c3650b69bd70edadc01a9db54b50fd48b1ea8b8d6410d80f436bdd` |
| `dsp_b.img` | 67108864 | `c0ed1d8a0459a07f1f729ebdc12011011097c02234a9a0afc079a55a8126acf8` |
| `modem_a.img` | 192937984 | `75d27826d1342a05a0d7eb54eafde90f5fde0f597c3e164b0f1592b0c2453b98` |

## Slot and partition layout

- `super` uses virtual A/B. Only the A dynamic partitions have extents:
  `vendor_dlkm_a` is `dm-7`, 80,144 sectors, super extents
  `17000448..17080592`; `vendor_a` is `dm-6`. The B dynamic partitions are
  empty.
- `boot_a` is TWRP recovery, not a stock Android boot image. Its kernel is
  `5.15.211-peiyuesheng-sm8550-kernel-android13+`, and its ramdisk contains
  `init.recovery.sheng.rc` and the TWRP build fingerprint.
- `boot_b` is the macOS/UniXNU image: 71,093,151-byte compressed kernel and no
  ramdisk. Its strings include the UniXNU build path and `xiaomi,sheng`.
- The original Android boot kernel is therefore not present in either boot
  slot. The original AP-side charging modules and DTBO configuration are still
  present in the A-slot vendor images.
- `dsp_a` and `dsp_b` are ext4 filesystems containing DSP dynamic libraries
  (`/adsp`, `/cdsp`), not the ADSP firmware image.
- `modem_a` is a vfat filesystem. Its `/image` directory contains `adsp.mdt`,
  `adsp.b00` through `adsp.b58`, `adsp_dtb.*`, and `battmgr.jsn`.
  `vendor_a/etc/charger_fw_fstab.qti` mounts `modem` at
  `/vendor/firmware_mnt` read-only.

## vendor_boot and DTBO

- `vendor_boot_a/dtb.img` and `vendor_boot_b/dtb.img` each contain eight
  concatenated FDTs. Index 6 (`androidboot.dtb_idx=6`) is the base
  `Qualcomm Technologies, Inc. KalamaP v2 SoC` tree (`qcom,kalamap`), not the
  board tree.
- `dtbo_a` has 57 entries. Entry 48 (`androidboot.dtbo_idx=48`) is the active
  board overlay:
  `model = "Qualcomm Technologies, Inc. 8550 sheng"`,
  `xiaomi,miboard-id = <0x08 0x00>`.
- Entries 47, 48, and 49 all identify as `8550 sheng` and carry the same
  charging properties; their differences are outside the charging node.
- Active charging node (`xm_battmngr`, compatible `xiaomi,battmngr`):
  - `xm,fv-max-uv = 0x451f50` (4.53 V)
  - `xm,fcc-max-ua = 0xbbaee0` (12.3 A)
  - `xm,icl-max-ua = 0x2ab980` (2.8 A)
  - `xm,non_ffc_cc = 0x2dc6c0` (3.0 A)
  - `xm,charger-jeita-too-hot = 0x244` (58.0 C)
  - `xm,charger-jeita-too-cold = -100` (-10.0 C)
  - `xm,thermal-mitigation-icl` starts at 2.8 A and steps down through 16
    levels.
  - `xm,thermal-mitigation-pd-cp` starts at 12.3 A and steps down through 16
    levels.
  - `xm_main_charge` uses compatible `xiaomi,pogocharge`.

## AP-side charging modules

`vendor_dlkm_a` is an EROFS image with 323 files. Relevant modules:

- `qti_battery_charger.ko`
- `xm_charger.ko`
- `xm_battmngr_init.ko`
- `charger-ulog-glink.ko`
- `pmic_glink.ko`
- `nanosic_driver.ko`
- `nanosic_platform.ko`
- `mi_thermal_interface.ko`

Module metadata:

- `vendor_dlkm_a` charging modules: `vermagic=5.15.78 ... aarch64`,
  `scmversion=g0436609d5582`.
- `vendor_boot_a` ramdisk charging modules: same vermagic,
  `scmversion=gfa60b5747195`.
- `vendor_boot_b` ramdisk charging modules: same vermagic,
  `scmversion=g0436609d5582`.
- The TWRP `boot_a` kernel is 5.15.211, so the 5.15.78 module mismatch is
  expected for a TWRP recovery boot and does not by itself identify the
  original Android ROM version.

`qti_battery_charger.ko` exposes the BQ2597x telemetry and control surface:

- `bq2597x_chip_ok`, `bq2597x_slave_chip_ok`
- `bq2597x_bus_current`, `bq2597x_slave_bus_current`
- `bq2597x_bus_voltage`, `bq2597x_battery_voltage`
- `request_vdm_cmd`, `authentic`, `slave_authentic`
- `power_max`, `apdo_max`
- `pmic_glink` registration and ADSP battery-authentication calls

`xm_charger.ko` contains:

- `BQ_FCC_VOTER`, `BQ_ICL_VOTER`
- `fcc_votable`, `usb_icl_votable`
- `Nanosic_ADSP_Control_Charge_Power`,
  `Nanosic_ADSP_Read_Charge_Status`,
  `Nanosic_ADSP_Set_Charge_Status_Single`
- `Nanosic_FCC`, `Nanosic_FV`, `Nanosic_ICL`

There is no standalone `bq2597x.ko` in the AP-side vendor modules. The BQ2597x
power path is owned by the ADSP charging firmware and exposed through
PMIC-GLINK; the AP modules vote limits, select paths, run thermal/JEITA policy,
and collect telemetry.

## ADSP charging firmware

`modem_a:/image/battmgr.jsn` declares:

- `soc = "msm"`
- `domain = "adsp"`
- `subdomain = "charger_pd"`
- `qmi_instance_id = 74`

`adsp.b08` contains `battmngr_pd` and `pd_battmngr_init`. The main charging
logic is in `adsp.b18` and `adsp.b21`, which contain:

- `BattMngrDevice`, `battmngr_platform`, `battmngr_plat_scpqchg_exfg_r1`,
  `battmngr_plat_scpqchg_qbg_r1`, `BattMngrTech_Jeita_R1`
- `BattMngrTech_BQG_Sha256_Auth_Start` and
  `BattMngrTech_BQG_Sha256_Auth_Check`
- `cp_charger.c` with `BQ2597x Is Not Initialized` and
  `FG BQ2597x Is Not Initialized`
- `icm_mcp_bq_cv.c`, `icm_mcp_cv.c`, `icm_mcp_dx.c`,
  `icm_mcp_wls_bq_cv.c`, `icm_scp_inov.c`, `icm_scp_svs.c`
- `SC85XX_FORWARD_1_1_CHARGER_MODE`,
  `SC85XX_FORWARD_2_1_CHARGER_MODE`,
  `SC85XX_FORWARD_4_1_CHARGER_MODE`
- `charge pump fast_chg mode`, `charge pump taper charging done`,
  `shutdown chargerpump`
- `cp_enabled`, `cp_slave_enabled`, `bq_fault`, `die_temp`,
  `slave_die_temp`, `ibus_bq_ma`, `ibus_slave_bq_ma`, `vbus_bq_mv`,
  `vbat_bq_mv`

PD/PPS and Xiaomi authentication strings in the same firmware:

- `dpm_get_pps_capabilities`, `dpm_get_pps_status`,
  `dpm_request_pd_contract_update`
- `ssdev_typec_set_pps_requirement`, `maxium_pps_adv_current_ma`
- `pe_vdm_cust_cmd_ss_and_auth_request`,
  `pe_vdm_cust_cmd_verified_request`, `xm_uvdm_cmd`
- `ZMI_CYPRESS_PPS DETECTION`, `VENDORID_CYPRESS DETECTION`
- `pd_verifed`, `PD_VERIFED`, `power_max`, `apdo_max`, `fcc_result`,
  `fastchgmode`, `pps_ptf`, `fake_pps_ptf`, `PdAuth_Voter`

Two strings are especially important:

1. `Weak pps power and pd_verified is false, set current to 1500ma`
   The ADSP firmware itself clamps PPS current to 1.5 A until PD verification
   succeeds. This matches the macOS telemetry showing 1.5-1.6 A input current.
2. `third-party pps,switch to pmic`
   A non-Xiaomi PPS source is deliberately routed to the PMIC path instead of
   the BQ2597x charge-pump path. Xiaomi/ZMI PPS with the expected VDM/auth
   exchange is the path that enters the charge-pump state machine.

## macOS driver comparison

The current macOS tree already contains `ShengChargeAuth.c`, which implements
the Xiaomi PMIC-GLINK authentication protocol:

- gauge SHA-256 challenge/response for both gauges
- PDO2/SVID discovery, host-role request, VDM commands 1-5, digest, adapter ID,
  HMAC verification, reverse/compensation, and `pd_verified` marking
- diagnostics for `apdo_max`, `power_max`, `fastchg_mode`, `pps_ptf`,
  BQ2597x pump status, and VDM version/voltage/temperature

However, `ShengBattery.cpp` only starts this state machine when the port is
reported as PD/DRP/PPS (`usb_type` 6, 7, or 8) or as a UCSI PD sink. The
current A-to-C charger reports HVDCP Class B (`adap=2`, `real=132`), so the
authentication state machine stays idle:

```text
charger-auth: state=0 attach=0 result=0 last=0 gauges=0 adapter=0 ...
charger-pd: svid=ffffffff pdo2=ffffffff id=ffffffff apdo=-1 watts=-1 ...
```

That is expected for an HVDCP-only attachment, not a crash in the auth code.
The HVDCP path is separate and is the one addressed by the existing
`codex/sheng-hvdcp-thermal-fix` branch.

## Current HVDCP fix and test image

Commit `35e718f4` changes `ShengBattmgr.c` so normal charge-thermal levels
(for example 7/8 around 36 C) no longer count as an HVDCP fault. It backs off
only at the reported maximum thermal level, while keeping the battery
temperature and VBUS guards.

The built test image is:

- `/Volumes/Untitled/sheng-local-build-20261222/artifacts/hvdcp-fix-20261222/boot-8gb-4k-hvdcp-fix.img`
- Size: 71,102,464 bytes
- SHA-256:
  `ddf02cf70c794f7515dab0b3de2d0ba34bdabaff1e5f07a259beea223609933a`

It has not yet been booted on the device and has not been written to any
partition.

## Conclusions and next steps

1. The original charging stack is split across AP modules, DTBO, and ADSP
   firmware. The BQ2597x charge-pump logic is already present in the stock ADSP
   firmware; we do not need to write a new BQ2597x register driver from scratch.
2. With the current HVDCP Class B A-to-C setup, the immediate path to at least
   20 W is to boot the HVDCP thermal-fix image temporarily and verify whether
   ICL steps from 1.6 A to 2.0/2.4/2.7 A and input power reaches 20 W or more.
3. To approach OnePlus-level charging, the macOS AP-side driver must drive the
   existing ADSP PD/PPS/VDM authentication contract and let the firmware enter
   the BQ2597x charge-pump state machine. A charger/cable that actually
   presents PD/PPS or Xiaomi 6 A MiPPS is required for that path; a plain
   HVDCP-only cable cannot exercise it.
4. Do not write `boot_b` until a temporary `fastboot boot` test passes. Keep
   `boot_a`, `vendor_boot_b`, `userdata`, GPT, and the existing Data seed
   untouched.
