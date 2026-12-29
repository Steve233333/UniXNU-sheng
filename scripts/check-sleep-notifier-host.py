#!/usr/bin/env python3
"""Check that board drivers listen for real system sleep, not Full -> DarkWake transitions."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / "kits/sheng" if (ROOT / "kits/sheng").is_dir() else ROOT / "package"

# These in-kernel clients must not receive the legacy-app SystemWillSleep sent on a
# Full -> DarkWake capability transition.  The priority domain is delivered only
# when IOPMrootDomain actually enters system sleep.
CLIENTS = [
    "ShengBattery.cpp",
    "ShengSleep.cpp",
    "AppleARMBacklight.cpp",
    "AudioProbe.cpp",
    "BluetoothProbe.cpp",
    "WifiAwdl.cpp",
    "ShengLed.cpp",
]

errors = []
for name in CLIENTS:
    text = (PACKAGE / name).read_text()
    if "registerSleepWakeInterest(" in text:
        errors.append(f"{name}: still registers legacy sleep/wake interest")
    if "registerPrioritySleepWakeInterest(" not in text:
        errors.append(f"{name}: missing kernel-priority sleep/wake interest")

bootargs = (ROOT / "board.toml").read_text()
for value in ('"disp-standby=3"', '"native-ufs-ah8=10"', '"virtual-keyboard=1"'):
    if value not in bootargs:
        errors.append(f"board.toml: missing {value} in the macOS kernel arguments")

bt = (PACKAGE / "BluetoothProbe.cpp").read_text()
for marker in (
    "int powerOff(bool hard = false)",
    "if (!bt.gated) (void)clockVote(nullptr, false);",
    "bt.sleep_powered_off = true;",
    "const int off = powerOff(true);",
    "bt.sleep_power_error = off;",
    "powerResult(false, off);",
    "if (bt.sleep_powered_off) {",
    "powerResult(false, bt.sleep_power_error);",
):
    if marker not in bt:
        errors.append(f"BluetoothProbe.cpp: missing sleep power-cycle contract {marker!r}")
if "sleep_gated_by_us" in bt:
    errors.append("BluetoothProbe.cpp: old clock-gated sleep resume path still present")
resume_start = bt.index("void sleepResumeOnWorker()")
resume_end = bt.index("void worker(", resume_start)
if "powerOn();" in bt[resume_start:resume_end]:
    errors.append("BluetoothProbe.cpp: sleep resume powers on before bluetoothd can observe EIO")

if errors:
    print("\n".join(f"FAIL: {e}" for e in errors), file=sys.stderr)
    raise SystemExit(1)
print("PASS: real-sleep notifications, display standby and UFS AH8 are configured")
