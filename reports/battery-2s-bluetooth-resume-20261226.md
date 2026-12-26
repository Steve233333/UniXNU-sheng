# 2S battery reporting and Bluetooth long-sleep resume fix (2026-12-26)

## 2S battery pack correction

The stock `sheng` DTBO extracted from recovery (`dtbo_a_dts/48_00000000_rev0.dts`
and `dtbo_a_dts/49_00000000_rev0.dts`) and the MiCode `sheng-u-oss` kernel
establish that the pack is two cells in series:

- `xm,fv-max-uv = 0x451f50` = 4,530,000 uV (per-cell float voltage)
- `xm,fv-max-design-uv = 0x895440` = 9,000,000 uV (whole-pack design voltage)
- `xm,fcc-max-ua = 0xbbaee0` = 12,300,000 uA (pack current)
- `xm,charger-jeita-fcc-ranges` has the same 984 / 1968 / 4920 / 7872 /
  12100 / 4920 mA steps used by `ShengChargeCell`.

`ShengBattery.cpp` previously treated the battery manager's per-cell voltage
as the pack voltage.  That made `Voltage`, `AppleRawBatteryVoltage`,
`BatteryData.Voltage`, `native_battery_stats[2]` and `battery_mw` half of their
real values.  The fix keeps per-cell voltage for the internal JEITA/taper
policy, and reports whole-pack voltage and power (x2) to Apple power-source
consumers.  Example at 9% SoC: 3.96 V per cell -> 7.92 V pack; 8.1-9.4 A pack
current -> 64-74 W battery power (the earlier 32-38 W figure was the 1S
calculation error).  The negotiated 16.2 V x 6 A ~= 97 W input contract was
already near full 90-100 W class; the remaining difference is system load and
conversion loss.

## Bluetooth long-lock recovery

`BluetoothProbe.cpp` now checks the return of `clockVote(true)` and the GENI
state when resuming from real system sleep.  If the UART/controller cannot be
restored after a long sleep (or GENI is failed), it clears `bt.service`, powers
the controller down, and calls `powerResult(false, resume)` so the native HCI
transport reports `ENETDOWN` and `bluetoothd` can re-open and reinitialize the
controller instead of leaving a cached "powered but dead" transport.

This is a recovery path, not an unconditional reset: normal short sleeps and
successful IBS resumes keep the existing fast resume behavior.

## Off-mode charging boundary

Fast charging while the tablet is fully powered off is handled by the pre-OS
Qualcomm bootloader/charger path, before macOS or `ShengChargeController` runs.
The `uefi-sheng` tree only contains the `EFIChargerEx.h` protocol header and no
off-mode charger application.  Android's off-mode fast charging uses its own
charger kernel/ramdisk path, which the UEFI/macOS `boot_b` image does not
provide.  Fixing that safely would require ABL/bootloader or a two-stage
charge-only boot design, not a kernel charging-policy change.  A fake
"shutdown" that keeps macOS resident was intentionally not implemented.

## Artifact and verification

- Boot image:
  `/Volumes/Untitled/sheng-local-build-20261222/artifacts/battery-2s-bt-resume-20261226/boot-8gb-4k-battery-2s-bt.img`
  - bytes: 71,725,056
  - SHA-256:
    `7eed19b6d9d84320fbee20ece93d09cbbfb5381372d54a0036aa647e628b9412`
- Prelinked kernel SHA-256:
  `378f5fcb36f9b76ef3a45f2f35fbb0ce6d81dd26eb5fdc2be05fe0d96f53a216`
- Payload read-back:
  - `kernel.macho`: `0695bc28126714b60ef748053630a807617ca6e9fbe0336b62841aff16daa8d3`
  - `kernel.macho.adt`: `463121f2d010a9e5229cd14c51259107a2ac3b4c3d07cfe97b08a3878e196d1f`
  - `kernel.macho.gpuaddon`: `576d223dd1e9b124054f29c59283b64f5e7d111029fe96008e724e7c90f66869`
  - `kernel.macho.trustcache`: `1bf78bcb1cdb21bb6c4cf54f0dfb61e9e1ab28cd7ef4e95c2887c47855c84f78`
  - `scratch-data.img`: `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`
- Host tests:
  - `SHENG_NO_SANITIZE=1 python3 scripts/check-battery-host.py`: PASS
    (19,306 checks + 79 source contract checks)
  - `SHENG_NO_SANITIZE=1 python3 scripts/check-charge-thermal-host.py`: PASS
  - `python3 scripts/check-sleep-notifier-host.py`: PASS
  - `SHENG_NO_SANITIZE=1 python3 scripts/check-sheng-repairs.py`: PASS
  - `scripts/verify-sheng-boot.py`: PASS (locationd fixup present)
- Full 4 KiB macOS 27.3 `26C5035r` arm64e kernel compile and prelink: PASS.
- `build/native-legacy-display/build-report.json` records the rebuilt
  `ShengBattery.cpp` SHA-256
  `3a20679c4d745b00b98f432a224704b6669f267f3f15b194da2509c04eadb3f7`
  and `BluetoothProbe.cpp` SHA-256
  `2b3458cf4a48c1908bbc7dec6b4b26bc5a3692d6da84deb4bb047d8a912ff88e`.

The image is temporary-build validated only.  It has not been booted on
hardware in this round, and `boot_b` remains on the previously persisted
dictation image until hardware validation and explicit user confirmation.
