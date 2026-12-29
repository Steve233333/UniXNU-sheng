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
    "powerResult(false, off);",
    "if (bt.sleep_powered_off) {",
    "int error = powerOn();",
    "powerResult(true, error);",
):
    if marker not in bt:
        errors.append(f"BluetoothProbe.cpp: missing sleep power-cycle contract {marker!r}")
if "sleep_gated_by_us" in bt:
    errors.append("BluetoothProbe.cpp: old clock-gated sleep resume path still present")
resume_start = bt.index("void sleepResumeOnWorker()")
resume_end = bt.index("void worker(", resume_start)
if "powerOn();" not in bt[resume_start:resume_end]:
    errors.append("BluetoothProbe.cpp: sleep resume does not restore controller power")
worker_start = bt.index("void worker(")
worker_end = bt.index("extern \"C\" void sheng_bt_sleep_quiesce", worker_start)
worker = bt[worker_start:worker_end]
for marker in (
    "const bool sleeping = __atomic_load_n(&bt.sleep_requested, __ATOMIC_ACQUIRE) != 0u;",
    "if (sleeping) sleepQuiesceOnWorker();",
    "if (!sleeping && bt.sleep_quiesced) sleepResumeOnWorker();",
    "uint32_t command=__atomic_exchange_n(&bt.power_request,0u,__ATOMIC_ACQ_REL);",
    "for(unsigned attempt=0;attempt<3u;++attempt)",
):
    if marker not in worker:
        errors.append(f"BluetoothProbe.cpp: missing sleep/DarkWake power request path {marker!r}")
if "waitUntil(nullptr, UINT64_MAX);\n            continue;" in worker:
    errors.append("BluetoothProbe.cpp: sleep worker still parks before servicing re-open power requests")

if errors:
    print("\n".join(f"FAIL: {e}" for e in errors), file=sys.stderr)
    raise SystemExit(1)
print("PASS: real-sleep notifications, display standby and UFS AH8 are configured")
