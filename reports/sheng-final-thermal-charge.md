# Sheng final thermal and charging architecture

Date: 2026-12-23

Branch: `codex/sheng-final-thermal-charge`

Base: `346b3f18` (`codex/sheng-hvdcp-thermal-fix`)

## Result

This build separates system thermal policy from charging and makes the AP charging
controller the only owner of ADSP charging-envelope writes:

- `ShengThermal` reads SM8550 TSENS through `ThermalProbe.cpp` and PMK8550/PM8550
  ADC5 thermistors through the battery manager. It applies the stock
  `thermal-normal.conf` step tables, physical TSENS trips, hysteresis, and a
  three-second 125 C critical confirmation. It publishes independent CPU
  frequency ceilings, CPU safety percentages, GPU OPP ceilings, and the
  `thermal-state` property. It does not write charging FCC, ICL, or thermal level.
- `sheng-thermald` is event-driven and does not poll. It maps the
  `ShengThermal` IORegistry property to `com.apple.system.thermalpressurelevel`.
  macOS `powerd` consumes that pressure notification. The existing
  `unixnu-power-bridge` remains the sole writer of the board power-mode sysctl so
  the thermal daemon cannot create a permanent user Low Power Mode override.
- `ShengChargeCell` owns the stock DTBO JEITA FCC/FV tables, 2 C hysteresis,
  SoC/voltage taper, full-charge latch, cycle aging, and USB/quiet/charger0 NTC
  safety guards. System CPU, GPU, quiet-vs-SoC, and synthetic skin temperatures
  do not enter the charging policy.
- `ShengChargeController` is the sole charging policy owner and sole source of
  ADSP thermal-level, FCC, ICL, and pump-permission requests; `ShengBattery`
  only transports those decided outputs. It classifies SDP/CDP/DCP/QC/HVDCP/
  PD/PD-DRP/PPS/MiPPS, uses the stock 16-step mitigation tables and 12.3 A
  PD-CP cap, performs HVDCP read-back-verified step-up, falls back to the
  captured baseline on VBUS sag or failed writes, and refuses to act on a stale
  post-wake snapshot. A failed baseline downshift must land inside the requested
  current window and is retried at most twice, preventing repeated 1.6 A voter
  writes when firmware acknowledges a write without changing the read-back.
- `ShengChargePump` supervises the stock ADSP BQ2597x path. The stock ADSP
  firmware owns the actual BQ2597x register sequence; the AP layer holds the
  macOS power assertion only while fresh pump current and voltage telemetry
  prove delivery. If delivery is unproven for 15 seconds, it drops pump
  permission, caps the policy to a fixed safe path, releases the assertion, and
  retries after 120 seconds. Sleep releases the assertion, and wake requires a
  new ADSP cycle before writes resume.
- The previous automatic `battery-thermal-bypass` second charging owner was
  removed. Only an explicit user charge limit still reaches `XM_PROP_SMART_CHG`.

The legacy wake/backlight path, auto-login seed, Wi-Fi location, microphone,
dual-camera/UVC, DP, GPU, and Data layout are unchanged.

## Host validation

- `SHENG_NO_SANITIZE=1 python3 scripts/check-charge-thermal-host.py`
  - PASS, 112 charging architecture checks, C++17 header check, 22
    `ShengBattery.cpp` contract checks
- `SHENG_NO_SANITIZE=1 python3 scripts/check-thermal-level-host.py`
  - PASS, stock tables, physical trips, service bridge, and macOS host suite
- `python3 scripts/check-log-formats.py`
  - PASS, 162 `IOLog` calls
- `SHENG_NO_SANITIZE=1 python3 scripts/check-sheng-repairs.py`
  - PASS, battery manager 19,284 checks, 467 checks, 71 checks, Wi-Fi scan
    policy 110 checks, UVC, dual-camera recovery, and 6 host suites
- Full macOS 27.3 4 KiB kernel build and prelink: PASS
- `sheng-thermald` arm64e build, ad-hoc signature, CDHash, plist, addon mode,
  and trust bundle insertion: PASS
- Payload FAT read-back of kernel, addon, trust bundle, ADT, and Data seed: PASS

The build host's AddressSanitizer stalls in temporary subprocesses; the new
`SHENG_NO_SANITIZE=1` option is used for the large C host suites while
retaining `-Wall -Wextra -Werror`.

## Artifacts

Directory:
`/Volumes/Untitled/sheng-local-build-20261222/artifacts/final-thermal-charge-20261223`

- Boot image:
  `boot-8gb-4k-final-thermal-charge.img`
  - bytes: 71,114,752
  - SHA-256:
    `69660be2c8d4d0bd66b7d17b34e8ba7225bfadfd941b67e651cf199bb0d135c9`
- Prelinked kernel Mach-O:
  - SHA-256:
    `544423e4f194e72b2c9caa3c1725f041ddcc9353221e4aef00c3b53c2208af16`
- Embedded payload kernel (entry probe + source-crypto seal):
  - SHA-256:
    `0b7af7e5c0111330a09841b4365fa310cba6201062a4f4fc1699e9251c9976f1`
- Payload FAT image:
  - SHA-256:
    `ddaca197ae70ce1332aa2314cbe0332a842a8448dc2fb24dc6fa7950d708450e`
- Runtime addon:
  - SHA-256:
    `bd0fac51ab91f479ab43808bd184cfb2975a4c6c1ba23a742d8b9030ce491b39`
- Owner trust bundle:
  - SHA-256:
    `9e3ac93448455757fb5dd19b938b0747031f0950ba8239a227dd98c7cdebefad`
- `sheng-thermald` CDHash:
  - `997640e21a00d4b33a2e980041e6062dd5f1d458`
- Preserved Data seed:
  - SHA-256:
    `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`
- UEFI firmware volume:
  - SHA-256:
    `edac994e1edb1e682cf399c25adedbfa47ebc96af55950d169a5c68a6480013f`

## Hardware status and safety boundary

This image has not been booted or flashed. `boot_a`, `userdata`, GPT, and the
existing Data seed were not modified. The current persistent `boot_b` was not
replaced.

The next step is a temporary `fastboot boot` test:

1. Confirm auto-login as `Steve233` / `0000`.
2. Confirm the old wake/power key behavior, Wi-Fi location, microphone, audio,
   camera, DP, and sleep/wake.
3. Run `sysctl -n kern.unixnu_charger_diag` with the stable HVDCP A-to-C and PD
   C-to-C sources. Check `charger-cell:`, `charger-auth:`, `charger-pd:`,
   `charger-pumps:`, requested versus ACKed FCC/ICL, and pump bus voltage/current.
4. Run `ioreg -l -w0 -r -c ShengThermal`,
   `sysctl -n kern.unixnu_power_mode`, and
   `notifyutil -g com.apple.system.thermalpressurelevel`; check
   `log stream --predicate 'process == "sheng-thermald"'`.
5. Measure the 10-minute stable charge scenario before considering a `boot_b`
   write.

Hardware and charger/cable limits still apply. A plain HVDCP source cannot use
the Xiaomi 6 A MiPPS path, and unverified PPS remains limited by the stock ADSP
policy. No 40/65/120 W result is claimed without measurement.
