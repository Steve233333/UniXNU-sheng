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
  `thermal-state` property. Read-only IORegistry properties expose
  `cpu{0,1,2}-cap-khz`, `cpu{0,1,2}-safety-pct`, `gpu-max-level`, and
  `thermal-reason`, updated only when their values change. It does not write
  charging FCC, ICL, or thermal level.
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
  Fuel-gauge authentication starts as soon as external power is present; HVDCP
  completes only the two cell gauges and never enters PD/VDM, while PD/PPS
  continues into adapter authentication. High-power current and pump permission
  stay gated until both gauges verify.
- `ShengChargePump` supervises the stock ADSP BQ2597x path. The stock ADSP
  firmware owns the actual BQ2597x register sequence; the AP layer holds the
  macOS power assertion only while fresh pump current and voltage telemetry
  prove delivery. Its 30-second verification window starts only after the gauge
  gate permits the high-power route. A verified failure latches for that
  attachment, drops pump permission, caps the policy to a fixed safe path, and
  releases the assertion; a new cable generation or route change clears the
  latch. Sleep releases the assertion, and wake requires a new ADSP cycle before
  writes resume.
- `charge-flow pump_mw` and `charger-pumps` prefer the live HVDCP board
  telemetry over the one-shot authentication diagnostic snapshot, so a pump
  that started after authentication is reported with its real voltage/current.
- The previous automatic `battery-thermal-bypass` second charging owner was
  removed. Only an explicit user charge limit still reaches `XM_PROP_SMART_CHG`.

The legacy wake/backlight path, auto-login seed, Wi-Fi location, microphone,
dual-camera/UVC, DP, GPU, and Data layout are unchanged.

## Host validation

- `SHENG_NO_SANITIZE=1 python3 scripts/check-charge-thermal-host.py`
  - PASS, 114 charging architecture checks, C++17 header check, 22
    `ShengBattery.cpp` contract checks
- `SHENG_NO_SANITIZE=1 python3 scripts/check-charger-auth-host.py`
  - PASS, including 5 V-to-HVDCP gauge-only authentication, PD/PPS adapter
    authentication, delayed retry, replacement sources, and direct-VDM fallback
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
    `07c392adc3cd90391702a73d1b1e8fc983d43b182ff87164f82e4a38f65a2328`
- Prelinked kernel Mach-O:
  - SHA-256:
    `abfbf8d1688f6742bbc40f27b5eed50f361219af40d1748db6cd9bf433edd97b`
- Embedded payload kernel (entry probe + source-crypto seal):
  - SHA-256:
    `57795788a7a8de5ffedd6fba3dd43d41c5abcc943962a2c673348eb49c941219`
- Payload FAT image:
  - SHA-256:
    `27ee8b56307c8bc0b6ab9ae06307380a52af917d592d72061ad821fde8d2ef4d`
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

The charging-behavior image with SHA-256
`6829468700f5743ca8ab1591d01601acf3c2f2294057f607df4fae06257efd63` was
written to `boot_b` on 2026-12-23 at 17:29 CST after explicit user instruction.
The active slot remained `b`; `boot_a`, `userdata`, GPT, and the existing Data
seed were not modified. The device rebooted and left Fastboot. The device does
not support `fastboot fetch`, so an online copy of the previous `boot_b` could
not be extracted; the original recovery dump at
`/Volumes/Untitled/sheng-recovery-dump-20261223/boot_b.img` remains preserved.

Hardware validation at 17:38:45 and 17:40:15 CST passed the charging target:
`hvdcp cells=1/1`, `pumps=1/1`, live HVDCP bus 23.06 W then 22.11 W, battery
net 16.27 W then 15.86 W, `fcc=12100/12100`, `reason=0`, `lvl=f0000`,
`icl_sets_total=5/2` unchanged, and `charger-cell sets=3/5` unchanged. The
diagnostic-only rebuild `07c392ad...` fixes the stale `pump_mw=0` display and
has not yet been flashed.

The next step is validation of the persistent `boot_b` image:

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

## Lock-screen keyboard and deep-sleep charging follow-up

Date: 2026-12-24

Branch: `codex/sheng-final-thermal-charge`

### Changes

- `ShengSleep` now keeps the ADSP IPCC charger doorbell (SPI 229, INTID 261)
  armed as a deep-platform-sleep wake source alongside the lid and power key.
  A cable event can therefore wake the AP for an ADSP refresh and gauge/contract
  authentication instead of remaining stuck with the pre-sleep charger state.
  The ADSP wake does not itself claim user activity; configured Wake On AC still
  applies once `ShengBattery` confirms the power change.
- `ShengKeyboard` is now a signed arm64e `__CGPreLoginApp` app installed at
  `/Applications/ShengKeyboard.app`, with a resident LaunchAgent for both
  `Aqua` and `LoginWindow` sessions. The earlier `apps/` addon prefix was wrong:
  the macOS addon writer materializes `Applications/` and `Library/` directly
  onto the Data volume, so the old image could never have launched the app.
- The keyboard provides separate letters, numbers and symbols layers, Shift
  with double-tap Caps Lock, held/sticky Ctrl/Option/Command modifiers, key
  flicks, touch-up rollover via direct touches, backspace/return/space, clear
  field (`Cmd+A`, Backspace), and responsive floating/split layouts. It uses a
  SkyLight space at the loginwindow notification-center absolute level and a
  1500-level non-activating panel with `canBecomeVisibleWithoutLogin`, so the
  stock password sheet cannot cover it.
- A `LoginWindow`-domain launchd instance and an Aqua user instance are
  distinguished by EUID and console session state. The loginwindow copy stays
  hidden behind an active Aqua user and returns when loginwindow owns the
  console. An external hardware keyboard hides the on-screen panel; the board's
  own Offline HID input probe is excluded from that detection.
- Control input is isolated from the keyboard HID device:
  - `2717:6f01` is the kernel virtual boot keyboard.
  - `2717:6f02` is a vendor Usage Page `0xFF00` Feature Report 7 device.
  - The app talks only to `6f02`, so neither `loginwindow` nor an Aqua process
    needs Input Monitoring, Accessibility, or root TCC approval. The driver
    validates checksum, version, opcode, usages, duplicate keys and zeroes, then
    drives the `6f01` boot keyboard on its own work loop. Its 3-second watchdog
    releases stuck keys.
- `ShengBattery` still holds the `org.unixnu.driver.ShengBattery.charging`
  assertion only after live pump telemetry proves delivery, and
  `registerPrioritySleepWakeInterest` remains the only sleep notifier for the
  board clients so Full-to-DarkWake cannot be mistaken for deep sleep.

### Host and package verification

- `python3 scripts/check-sheng-keyboard-host.py`: PASS (arm64e app, signed
  pre-login section, `Applications/` + `Library/LaunchAgents/` addon entries and
  modes).
- `python3 drivers/ShengHidInput/test_virtual_keyboard.py`: PASS (boot keyboard
  and vendor control descriptors, validation, forwarding and watchdog).
- `python3 drivers/ShengHidInput/test_touch_send.py`: PASS.
- `cc -std=c11 -Wall -Wextra -Werror -O1 package/tests/sheng_sleep_host.c`:
  PASS, 468 checks (the ASan invocation hung on the build host, matching the
  existing host-ASan limitation noted above; the non-ASan binary passed).
- `SHENG_NO_SANITIZE=1 python3 scripts/check-charge-thermal-host.py`: PASS, 114
  charging architecture checks, C++17 header check, 22 `ShengBattery.cpp`
  contract checks.
- `python3 scripts/check-sheng-repairs.py`: PASS, battery manager 19,284 checks,
  468 sleep checks, 71 lid/clamshell checks, 110 Wi-Fi scan-policy checks, UVC,
  dual-camera worker and 6 host suites.
- `python3 scripts/check-sleep-notifier-host.py`: PASS.
- Full macOS 27.3 `26C5035r`, 4 KiB CPU / 8 GiB kernel compile and prelink:
  PASS.
- Payload FAT built and internally round-tripped by `unixnu bootimg`: PASS.
  Direct read-back from the payload FAT confirmed:
  - `kernel.macho` SHA-256:
    `4bcf1c14e8ee5e8f662c00efae5e8577c6138ab8838671c5024770e9fa6ab364`
  - embedded (entry-probed + sealed) kernel SHA-256:
    `9a45574849fe7500cbf17c966a6e49b914590f5f6ded7367860d2dca4c4a13aa`
  - payload FAT SHA-256:
    `edf816749c81b8de2b0b7b2290064594bf802da4219556bbb751d55334c820fb`
  - runtime addon SHA-256:
    `975cc8b833ff8baca5cf6cfcee6ca668be23c6e7d09ca3486d3bc8e6bf045876`
  - owner trust bundle SHA-256:
    `3217c62eb0c70a280486a7e027f3d9e170f0c1867b230457dff60cc30085b33d`
  - preserved Data seed SHA-256:
    `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`
  - `ShengKeyboard` CDHash:
    `a2c4177339c200ce198d2578709e8251e4048b33`

### Artifacts

Directory:
`/Volumes/Untitled/sheng-local-build-20261222/artifacts/lock-screen-keyboard-sleep-20261224`

- Boot image: `boot-8gb-4k-keyboard-sleep.img`
  - bytes: 71,163,904
  - SHA-256:
    `4ac258b6424f62655d16a912b2e7ddfe4c2f4d468c2251956b28c247633e0033`
- `boot.json`: present, header v4, 256 MiB decoded payload, UEFI FD SHA-256
  `edac994e1edb1e682cf399c25adedbfa47ebc96af55950d169a5c68a6480013f`
- Runtime addon:
  `runtime/sheng-keyboard-addon.bin`
- Trust bundle:
  `runtime/sheng-keyboard-trust.bundle`
- Keyboard build report and app:
  `keyboard-app/report.json`, `keyboard-app/ShengKeyboard.app`

### Hardware status

No `fastboot` or `adb` device was connected at build completion, so the image
has **not** been booted on hardware and `boot_b` has **not** been written in
this round. The existing `boot_b` remains the last known-good image from
2026-12-23. Do not treat this package as persistent until the following are
tested via `fastboot boot boot-8gb-4k-keyboard-sleep.img`:

1. Cold boot to `LoginWindow`: the keyboard appears above the password sheet;
   touch every layer, Shift/Caps, clear, dismiss, floating and split controls;
   type the `Steve233` password and confirm auto-login still works.
2. Aqua status item and external-keyboard auto-hide; screen lock/unlock cycle
   rebinds the panel without duplicate windows.
3. With charger connected: lock the screen and verify charging continues;
   press power to blank, wait in DarkWake, and verify charging stays alive.
4. Sleep with no charger, plug the stable charger, wait for ADSP wake, and check
   `sysctl -n kern.unixnu_charger_diag` for updated contract, `cells=1/1`,
   `pumps=1/1`, and the expected net battery power.
5. Run the 10-minute stable charge matrix, then and only then back up `boot_b`,
   flash `boot_b` with this exact image and verify the post-reboot SHA-256 and
   the same tests.

The keyboard intentionally does not embed OPPO's separate Rime Chinese input
method, candidate extension, dictation, or third-party emoji panel. It covers
the password/login screen and native typing surface without adding another
failing IME process to `LoginWindow`.

## 2026-12-24 lock-screen capsule and persistent B-slot update

This update keeps the previously verified 4 KiB / 8 GiB macOS 27.3
`26C5035r` kernel and charging stack, and adds the lock-screen edge capsule
behaviour to the OPPO-derived keyboard addon:

- the capsule is hidden while the lock-screen keyboard is visible;
- after the user dismisses the keyboard, the capsule remains above the stock
  lock screen;
- tapping the capsule requests the lock-screen keyboard again;
- dragging snaps to the left or right edge and persists through the existing
  `customCapsuleOrigin` preference;
- the capsule is hidden on the lock screen only when an external hardware
  keyboard is connected **and** `silenceOnExternalKeyboard` is enabled;
- changing that setting refreshes capsule visibility immediately.

Commits:

- `3cb2533e` — keep the edge capsule available on the lock screen
- `3b234aa3` — merge the Qualcomm A/B slot-success helper
- HID submodule `ef675f5` — OPPO-style USB boot keyboard report layout

Host verification:

- `python3 scripts/check-sheng-keyboard-host.py` — PASS
- `python3 drivers/ShengHidInput/test_virtual_keyboard.py` — PASS
- `python3 drivers/ShengHidInput/test_touch_send.py` — PASS
- `python3 scripts/check-sleep-notifier-host.py` — PASS
- `SHENG_NO_SANITIZE=1 python3 scripts/check-charge-thermal-host.py` — PASS
- `python3 scripts/check-sheng-repairs.py` — PASS
- `python3 package/linux-log/check-slotctl-host.py` — PASS

Artifact directory:
`/Volumes/Untitled/sheng-local-build-20261222/artifacts/lock-screen-keyboard-capsule-20261224`

- Persisted boot image: `boot-8gb-4k-keyboard-capsule.img`
  - bytes: 71,671,808
  - SHA-256:
    `0dc0930b471151f93a2c2225d2d23cefa65c095209e2206579de33d40ed0f974`
- Pre-flash `boot_b` backup:
  `preflash-backup/boot_b-before-capsule.img`
  - SHA-256:
    `bf9faac2670f5224c1a2fb8b223fb4b9aa5d1e8e5ecd7f9eb7224fe581b395b9`
- Source kernel SHA-256:
  `4b10076b0b6d5b8ebb5697632a1cd20c91a4a8394ab1f931feed0198e0035070`
- Payload FAT `kernel.macho` read-back SHA-256:
  `b30e777c19ce4fbc5ea8494bc5ad283931c52e9165c579c814dd237f12fdd274`
- Payload FAT keyboard addon SHA-256:
  `d624eacb084236827a8917619d1df6a4b0beef5e8b7ae853278c859f2f736774`
- Payload FAT trust cache SHA-256:
  `98a97a0dbbcc0aa518884edaad94f0e27383d904fa7eae47a668d26e20a0d95f`
- Payload FAT preserved Data seed SHA-256:
  `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`
- UEFI FD SHA-256:
  `edac994e1edb1e682cf399c25adedbfa47ebc96af55950d169a5c68a6480013f`
- Payload main boot args include `offline-key-events=1`,
  `offline-hid-input=1`, and `virtual-keyboard=1`; the default boot entry
  does not contain `data-reset`.

The new image was first booted temporarily with `fastboot boot`; the user
confirmed all four lock-screen capsule behaviours before persistence. It was
then written only to `boot_b`. `fastboot flash boot_b` reset the Qualcomm A/B
metadata to `slot-successful:b=no` and `slot-retry-count:b=7`, reproducing the
seven-reboot Fastboot failure mode. With the tablet temporarily on slot A's
installed TWRP, the static helpers in `slot-helpers/` were run:

```text
ufs-bootlun 1 -> 2 verified
slotctl --activate-b-success /dev/block/sde
boot_a attrs=0x0032000000000000 priority=2 active=0 retry=6 success=0 unbootable=0
boot_b attrs=0x007f000000000000 priority=3 active=1 retry=7 success=1 unbootable=0
primary and backup GPT verified
```

Both GPT entry-array CRCs were `0x41f85850`; the post-write primary/backup
header CRCs were `0x50cf3c25` / `0x05feb612`. Returning to Fastboot and querying
the bootloader directly reported:

```text
current-slot: b
slot-successful:b: yes
slot-unbootable:b: no
slot-retry-count:b: 7
```

The tablet was then booted from `boot_b`; Fastboot and TWRP ADB both
disconnected normally. The Qualcomm success bit is now set in both GPT copies,
so ABL must stop decrementing the B-slot retry counter and select B on
subsequent cold boots. Repeated cold-boot acceptance remains to be confirmed
after the user performs the final reboot cycle.

## 2026-12-25 merged upstream baseline and persistent B-slot update

This image merges upstream `UniXNU-sheng` main at `a9c02a6c` into
`codex/sheng-final-thermal-charge` (`c4277423`) and keeps the fork's charging,
thermal, keyboard, sleep, location, UVC, and A/B repair work. The paired
UniXNU core is `3f02e345`, which adds the SecureToken workaround for existing
macOS Data volumes.

Artifact directory:
`/Volumes/Untitled/sheng-local-build-20261222/artifacts/merged-final-20261225`

- Boot image: `boot-8gb-4k-merged-final.img`
  - bytes: 71,589,888
  - SHA-256:
    `91e0e939a19914274eb7ff6057f9ae0c463aa6bd5137c4bd0135af91dd0889aa`
  - header: Android boot v4; decoded payload 268,435,456 bytes
- Source kernel SHA-256:
  `b17c30001d19454c085782d3206dde6804776e3e13c9f63c8337e80211fe3d95`
- Payload image SHA-256:
  `213ac7ddf640efabef47cd61a7ae908dbf024d76fa715fde3284cd6c47c054ef`
- UEFI FD SHA-256:
  `edac994e1edb1e682cf399c25adedbfa47ebc96af55950d169a5c68a6480013f`

Direct boot -> `UNXNFAT1` -> FAT32 read-back:

- `EFI/UniXNU/Payloads/kernel.macho`:
  `cce7256ff625a6bf94f58345cbfdfec24ad7d160ab89fd76c0911f04a6bc79dd`
- `EFI/UniXNU/Payloads/kernel.macho.adt`:
  `6d3f719f3b96d67ef7f0a8681c37e0d40680cfdecb9dbe78cbc1293b935deb96`
- `EFI/UniXNU/Payloads/kernel.macho.gpuaddon`:
  `a512414eeb05f5e12c9ec32adcb961006c1b3ce086e32586d54829ae68bd53b3`
- `EFI/UniXNU/Payloads/kernel.macho.trustcache`:
  `d2bec1adb8a6a20ef01d57f497d7dacd9bb954049adb59d61a3d00dde321bd9b`
- `EFI/UniXNU/Payloads/scratch-data.img`:
  `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`

The merged runtime addon retains the user-validated components and replaces
only `bootshim/apfs_boot_util` with the `3f02e345` SecureToken migration:
36,176 bytes, verified ad-hoc signature, CDHash
`10c365c5c34ca7046b7687a97a13dcaba76fe3f8`. The trust bundle carries that
CDHash and the rebuilt keyboard's CDHash
`748f5c5251dd41cecc379604212d6a165b8eec56`.
`scripts/verify-sheng-boot.py` also passed and confirmed the locationd text
fixup in `kernel.macho.adt`.

The image was first started temporarily with `fastboot boot`; the user
confirmed normal startup before flashing. It was then written only to
`boot_b`. The actual first 71,589,888 bytes read from
`/dev/block/by-name/boot_b` in TWRP again produced the exact boot-image
SHA-256 above. `fastboot flash boot_b` reset `slot-successful:b` to `no`, as
expected; the TWRP helpers then restored the slot:

```text
ufs-bootlun 1 -> 2 verified
slotctl --activate-b-success /dev/block/sde
boot_a: priority=2 active=0 retry=6 success=0 unbootable=0
boot_b: priority=3 active=1 retry=7 success=1 unbootable=0
primary and backup GPT verified
```

Both GPT copies now have entry-array CRC `0x41f85850` and header CRCs
`0x50cf3c25` / `0x05feb612`. Bootloader read-back returned:

```text
current-slot: b
slot-successful:b: yes
slot-unbootable:b: no
slot-retry-count:b: 7
```

After a normal `fastboot reboot`, Fastboot disconnected, the installed macOS
network came back at `192.168.31.108`, and ICMP responded. Therefore the image
is persistently booting from `boot_b`; because `slot-successful:b` is set,
ABL will not consume the retry counter on subsequent cold boots. The old known
good capsule image remains backed up beside the final artifact as
`backup/boot_b-current-capsule.img`.

## 2026-12-25 standard battery interface bridge (candidate, not flashed)

Commit `5731bf50` publishes the missing native battery properties:

- real cell health is published as both top-level `MaximumCapacityPercent`
  and `BatteryData.MaximumCapacityPercent`; with the device's measured
  `9058/9800 mAh` cells the rounded value is **92%**, not 0%;
- `BatteryData` now carries `CycleCount`, `DesignCapacity`,
  `FullChargeCapacity`, `MaxCapacity`, `NominalChargeCapacity`,
  `MaximumCapacityPercent`, `StateOfCharge`, `Voltage`, `Flags`,
  `PermanentFailureStatus`, and `Serial`;
- `ChargerData`, `AdapterDetails` (`Description`, `AdapterPowerTier`,
  `FamilyCode`, Watts, voltage and current), `HealthConfidence`,
  `AppleRawBatteryVoltage`, `BootVoltage`, `AvgTimeToEmpty`, `AvgTimeToFull`,
  `BestAdapterIndex`, `UpdateTime`, `Temperature`, and `VirtualTemperature`
  are published with unavailable values omitted rather than fabricated;
- missing or invalid `BmSoh` falls back to rounded `full_mah / design_mah`,
  and invalid capacity inputs remain unknown (0) rather than reporting 100%.

The first attempt (`5731bf50` + `5e228f5d`, artifact
`battery-bridge-20261225`, boot SHA-256 `2e01512b…`) also renamed the
`IOPMPowerSource` subclass to `AppleSmartBattery` and derived a serial from
`/chosen/unique-chip-id`. Temporary `fastboot boot` of that image reached a
black screen; the previously built display+sleep-only image booted normally
and came back on the network, isolating the regression to the battery change.
The candidate was therefore corrected to keep the proven `ShengBattery`
class and fixed `SHENG-BAT-0001` serial while retaining every property fix.

Host coverage: `19306` battery-manager checks plus `57` source contract
checks, including `9058/9800 -> 92`, clamping, and adapter
description/power-tier mappings. The full 4 KiB kernel, package, payload and
boot image were rebuilt against macOS 27.3 `26C5035r`; the image also contains
the merged single-layer display and stale-lid-summary sleep fixes.

Artifact directory:
`/Volumes/Untitled/sheng-local-build-20261222/artifacts/battery-bridge-safe-20261225`

- Boot image: `boot-8gb-4k-battery-bridge-safe.img`
  - bytes: 71,581,696
  - SHA-256:
    `388c1a85c71b871db8c51a54c0e1725cdce33504935a6c134f33c28ad3c1185b`
- Kernel Mach-O SHA-256:
  `4dbbf5b881c77b65576933e9de47ab5f56178e42df88254b0b5d97a813f6152b`
- Payload image SHA-256:
  `f19ebb1dfb0c473bcfb3ae3999de935b867507987de03db4773b7d940a53a4d9`
- Data seed SHA-256 unchanged:
  `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`
- `verify-sheng-boot.py`: PASS, including
  `locationd,a99070,80e26b39,20008052` in `kernel.macho.adt`.

The safe candidate has not yet been started with `fastboot boot` or written
to `boot_b`; `boot_b` still contains the earlier persistent image
`91e0e939…`.
