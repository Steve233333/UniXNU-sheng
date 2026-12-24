#!/usr/bin/env python3
"""Build the arm64e ShengKeyboard app and audit its pre-login and HID contracts."""
import plistlib
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "tools/tablet/ShengKeyboard/main.mm").read_text()
BUILD = ROOT / "scripts/build-sheng-keyboard.py"
PLIST = ROOT / "tools/tablet/ShengKeyboard/org.unixnu.sheng-keyboard.plist"


def run(command):
    result = subprocess.run([str(x) for x in command], text=True, capture_output=True)
    if result.returncode:
        raise SystemExit(f"FAIL: {' '.join(map(str, command))}\n{result.stdout}\n{result.stderr}")
    return result.stdout


for marker in (
    "CGSessionCopyCurrentDictionary",
    "CGSSessionScreenIsLocked",
    "CGDisplayIsAsleep",
    "SLSMainConnectionID",
    "kSLSSpaceAbsoluteLevelNotificationCenterAtScreenLock",
    "SLSSpaceAddWindowsAndRemoveFromSpaces",
    "IOHIDDeviceSetReport",
    "kFeatureReportID = 7",
    "packet[9] = [self checksumForPacket:packet]",
    "kOpClearAll",
    "__weak",
):
    if marker not in SOURCE:
        raise SystemExit(f"FAIL: ShengKeyboard source missing {marker!r}")
for forbidden in ("AXIsProcessTrusted", "CGEventPost", "AXUIElement"):
    if forbidden in SOURCE:
        raise SystemExit(f"FAIL: ShengKeyboard source must not use {forbidden!r}")

launch = plistlib.loads(PLIST.read_bytes())
if launch["Label"] != "org.unixnu.sheng-keyboard":
    raise SystemExit("FAIL: wrong LaunchAgent label")
if launch["LimitLoadToSessionType"] != ["Aqua", "LoginWindow"]:
    raise SystemExit("FAIL: keyboard agent must load in Aqua and LoginWindow")
if not launch.get("RunAtLoad") or not launch.get("KeepAlive"):
    raise SystemExit("FAIL: keyboard agent must be resident")

with tempfile.TemporaryDirectory(prefix="sheng-keyboard-check-") as temp:
    out = Path(temp) / "out"
    run(["python3", BUILD, "--out", out])
    app = out / "ShengKeyboard.app"
    binary = app / "Contents/MacOS/ShengKeyboard"
    info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    if info.get("LSUIElement") is not True or info.get("CFBundleIdentifier") != "org.unixnu.sheng-keyboard":
        raise SystemExit("FAIL: app Info.plist identity")
    run(["codesign", "--verify", "--strict", app])
    file_output = run(["file", binary])
    if "arm64e" not in file_output:
        raise SystemExit(f"FAIL: app is not arm64e: {file_output.strip()}")
    sections = run(["otool", "-l", binary])
    if not re.search(r"segname __CGPreLoginApp.*?sectname __cgpreloginapp", sections, re.S):
        raise SystemExit("FAIL: missing __CGPreLoginApp,__cgpreloginapp section")
    report = (out / "report.json").read_text()
    if '"prelogin_section": true' not in report:
        raise SystemExit("FAIL: build report did not record pre-login section")

print("PASS: ShengKeyboard arm64e app, pre-login section, LaunchAgent and HID-only input")
