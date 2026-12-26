# Sheng charging final candidate (2026-12-26)

## Result from the previous candidate (`charge-pid3`, SHA-256 `0defa35c...`)

- 30 s: 60%, 32.8 C, 56.35 W battery / 78.56 W pump, `fcc=22000/22000`, `reason=0`.
- 2 min: 63%, 35.6 C, 51.51 W battery / 63.97 W pump, `fcc=21500/21500`, `reason=0`.
- 5 min: 69%, 35.9 C, 36.32 W battery / 47.54 W pump, `fcc=11000/11000`, `reason=0`.
- 10 min: 75%, 35.7 C, 26.46 W battery / 33.96 W pump, `fcc=6000/6000`.
- Max cell temperature 35.9 C; `charge-pid v` matched the cell temperature
  throughout; the 33 C ADSP `MONITOR-BAT` early cap was gone.

Remaining issues:

- `fcc_sets` grew 3 -> 9 -> 69 -> 114 in 10 min while the official PID hunted
  around its 36 C target with 100-200 mA per-tick changes.
- At 10 min the old AP voltage taper (`>= FV-120 mV` = 4360 mV) cut cell FCC
  from the PID's 15.7 A request to 6 A and blocked the pump
  (`reason=0x3000`: `VOLT_TAPER | PUMP_BLOCKED`).

## Final candidate changes

- `ShengBattery.cpp`: commit official PID FCC changes only after a 500 mA
  deadband and at least 10 s between normal commits. JEITA and USB NTC
  over-temperature changes still commit immediately; SoC/voltage safety still
  takes effect directly through `ShengChargeCell` min().
- `ShengChargeCell.h`: move voltage taper closer to the CV endpoint:
  `FV-80 mV` (4.40 V) -> 10 A, `FV-60` (4.42 V) -> 6 A,
  `FV-40` (4.44 V) -> 3 A, `FV-20` (4.46 V) -> 1 A, `FV` -> 0.3 A.
  Mild voltage taper (10/6/3 A) no longer blocks the charge pump; only
  <=1 A voltage taper, SoC taper, high-temperature guards, NTC guards, or full
  latch block it. ADSP CV and JEITA remain in force.
- `ShengBattery.cpp`: live board pump fields are now exported in the
  `charger-pumps` diagnostic line for MiPPS/PD/PPS as well as HVDCP; the
  diagnostic line no longer waits for the next authentication snapshot.
- Host tests updated for the new voltage-taper boundaries and pump behavior.

## Host verification

- `SHENG_NO_SANITIZE=1 python3 scripts/check-charge-thermal-host.py`
  - PASS: 132 charging architecture checks, C++17 header check, 26
    `ShengBattery.cpp` contract checks.
- `SHENG_NO_SANITIZE=1 python3 scripts/check-battery-host.py`
  - PASS: 21,742 battery-manager checks, 73 `ShengBattery.cpp` contract checks.
- `SHENG_NO_SANITIZE=1 python3 scripts/check-sheng-repairs.py` — PASS.
- `SHENG_NO_SANITIZE=1 python3 scripts/check-log-formats.py` — PASS.
- `python3 scripts/check-sleep-notifier-host.py` — PASS.

## Temporary image

- Image:
  `/Volumes/Untitled/sheng-local-build-20261222/artifacts/charge-final-20261226/boot-8gb-4k-charge-final.img`
- Bytes: 71,729,152
- SHA-256:
  `d0d91f757742a377b74159c074713ffad9738eb2cbcc61d39e50194ad4c501fe`
- Prelinked kernel SHA-256:
  `df65a45b61ad9f51cccc93e47b0152e05863d625e203a897cbba58fb77328dc6`
- Sealed embedded kernel SHA-256 (`boot.json`):
  `6cf7aa76d11b200617c09a3c53dfcd0c22c9a2e152f874d1a9de2e28f5fd4674`
- Payload SHA-256:
  `6712edc8c3db8fef76f431177b6a3d3b32381b4e178bf881e4320e06aa72d8a2`

## Persistence (2026-12-26 15:28-15:34 CST, explicit user request)

The user asked to stop the remaining 60-85% validation loop and persist the
current final candidate after a day of iterative testing.

- Backup of the previous `boot_b` (dictation image):
  `charge-final-20261226/backup-boot_b-before-charge-final.img`
  - SHA-256:
    `6786003059ccaf147d1faf61d6296cec05d88347fae6c97dda3426cbc86b07a6`
- `fastboot flash boot_b boot-8gb-4k-charge-final.img` completed `OKAY`.
  Before repair the bootloader reported `current-slot:b`,
  `slot-successful:b:no`, `slot-retry-count:b:6` (one retry consumed by the
  first test boot after flashing).
- The installed TWRP on A was booted with `fastboot set_active a` + reboot.
  From TWRP ADB, `ufs-bootlun --get` was 1 -> 2 verified, and
  `slotctl --activate-b-success /dev/block/sde` returned:
  - `boot_a`: priority 2, active 0, retry 6, success 0, unbootable 0
  - `boot_b`: priority 3, active 1, retry 7, success 1, unbootable 0
  - primary/backup GPT header CRCs `50cf3c25` / `05feb612`, entry-array CRC
    `41f85850`
  - `ufs-bootlun --get` = 2
- Before leaving TWRP, the first 71,729,152 bytes of `/dev/block/by-name/boot_b`
  were read back and hashed:
  `d0d91f757742a377b74159c074713ffad9738eb2cbcc61d39e50194ad4c501fe`
  (exact match to the flashed image).
- `adb reboot` was issued. TWRP/Fastboot disconnected and the installed macOS
  network address `192.168.31.108` responded again after reboot.
- `boot_a`, `vendor_boot_b`, `userdata`, GPT partition layout, and Data seed
  were not rewritten; only `boot_b` data and the A/B GPT attribute bits were
  updated to mark B active + successful and preserve retry=7.

Because `slot-successful:b=1` is set in both GPT copies, ABL stops decrementing
the seven-boot retry counter on cold boots.

Live validation note: the round-3 `charge-pid3` candidate had the full live
30 s / 2 min / 5 min / 10 min data (`60% -> 75%`, 56 W -> 26 W). This final
candidate carries two untested-at-60% incremental changes requested afterward:
the FCC write throttle and the late-CV voltage taper; it was booted on device
and then persisted at the user's explicit request without another 60-85% loop.
