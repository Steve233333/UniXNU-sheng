# Bluetooth long-sleep resume fix and battery power-scale correction (2026-12-26)

## Battery power scale: do not multiply by 2

An independent charging trace (11:33-12:15, 2% -> 40%, 42.4 minutes) closes the
question raised by the earlier DTBO reading:

- The pack is about 38 Wh (9800 mAh at the tablet's single-cell-equivalent
  nominal voltage).
- 38 percentage points of that pack is about 14 Wh.
- PowerLog's measured pack power integrates to 13.0 Wh in 38.5 sampled minutes,
  with 3.4 minutes missing; including that gap gives about 14 Wh, exactly the
  energy needed for 2% -> 40%.
- Multiplying the measured battery power by 2 would give 26-28 Wh, equivalent
  to about 70% of the pack, which contradicts the 40% endpoint.

The `xm,fv-max-design-uv = 9,000,000` DTBO field is parsed by
`xm_charger_core.c` but is not used in the battery-power calculation; it is
not evidence that `ShengChargeFlow::battery_mw` should double.  The earlier
2S multiplication change was therefore reverted.  `Voltage`,
`AppleRawBatteryVoltage`, `BatteryData.Voltage`, `native_battery_stats[2]`
and `battery_mw` remain on the measured scale.

This also means the 90-100 W number is the negotiated adapter contract ceiling,
not the measured input or battery power.  The trace's ~20 W average battery
power and 2% -> 40% in 42 minutes are internally consistent.

## Bluetooth long-lock recovery

`BluetoothProbe.cpp` now checks the return of `clockVote(true)` and the GENI
state when resuming from real system sleep.  If the UART/controller cannot be
restored after a long sleep (or GENI is failed), it clears `bt.service`, powers
the controller down, and calls `powerResult(false, resume)` so the native HCI
transport reports `ENETDOWN` and `bluetoothd` can re-open and reinitialize the
controller instead of leaving a cached "powered but dead" transport.

This is a recovery path, not an unconditional reset: normal short sleeps and
successful IBS resumes keep the existing fast-resume behavior.

## Verification

- `SHENG_NO_SANITIZE=1 python3 scripts/check-battery-host.py`: PASS
  (19,306 checks; battery reporting source restored)
- `python3 scripts/check-sleep-notifier-host.py`: PASS
- `SHENG_NO_SANITIZE=1 python3 scripts/check-charge-thermal-host.py`: PASS

The previously built `battery-2s-bt-resume-20261226` image is invalid for
testing because it contains the reverted 2x battery reporting change.  A new
image must be built from this corrected tree before hardware boot.  `boot_b`
still contains the previously persisted dictation image.
