#!/usr/bin/env python3
"""Build the arm64e ShengKeyboard app and audit its pre-login, input and package contracts."""
import importlib.util
import plistlib
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "tools/tablet/ShengKeyboard/main.mm").read_text()
BUILD = ROOT / "scripts/build-sheng-keyboard.py"
PLIST = ROOT / "tools/tablet/ShengKeyboard/org.unixnu.sheng-keyboard.plist"
CORE = Path("/Volumes/Untitled/sheng-local-build-20261222/src/UniXNU")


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
    "kProductID = 0x6f02",
    "kKeyboardProductID = 0x6f01",
    "SKSetFeatureReport",
    "kOpClearAll",
    "canBecomeVisibleWithoutLogin",
    "kCGAssistiveTechHighWindowLevelKey",
    "kCGSessionOnConsoleKey",
    "CGSSessionScreenIsLocked",
    "allowedTouchTypes",
    "NSTouchTypeMaskDirect",
    "touchesBeganWithEvent",
    "touchesMovedWithEvent",
    "touchesEndedWithEvent",
    "SKLayerLetters",
    "SKLayerNumbers",
    "SKLayerSymbols",
    "flickUsage",
    "kStickyShift",
    "SKDeviceIsBoardInputProbe",
    "__weak",
):
    if marker not in SOURCE:
        raise SystemExit(f"FAIL: ShengKeyboard source missing {marker!r}")
for forbidden in ("AXIsProcessTrusted", "CGEventPost", "CGEventCreate", "AXUIElement",
                  "NSLog", "std::cout", "fprintf(stdout"):
    if forbidden in SOURCE:
        raise SystemExit(f"FAIL: ShengKeyboard source must not use {forbidden!r}")
if "/private/var/ngpu/apps/" in SOURCE:
    raise SystemExit("FAIL: keyboard must not depend on the non-mounted ngpu/apps path")

launch = plistlib.loads(PLIST.read_bytes())
if launch["Label"] != "org.unixnu.sheng-keyboard":
    raise SystemExit("FAIL: wrong LaunchAgent label")
if launch["LimitLoadToSessionType"] != ["Aqua", "LoginWindow"]:
    raise SystemExit("FAIL: keyboard agent must load in Aqua and LoginWindow")
if not launch.get("RunAtLoad") or not launch.get("KeepAlive"):
    raise SystemExit("FAIL: keyboard agent must be resident")
if launch["ProgramArguments"] != ["/Applications/ShengKeyboard.app/Contents/MacOS/ShengKeyboard"]:
    raise SystemExit("FAIL: LaunchAgent must execute the /Applications path the macOS addon materializes")

with tempfile.TemporaryDirectory(prefix="sheng-keyboard-check-") as temp:
    out = Path(temp) / "out"
    run(["python3", BUILD, "--out", out, "--core", CORE])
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
    if '"cdhash"' not in report:
        raise SystemExit("FAIL: build report did not record the app CDHash")
    if binary.stat().st_mode & 0o111 == 0 or binary.stat().st_mode & 0o111 != 0o111:
        raise SystemExit(f"FAIL: app executable mode is not 0755: {binary.stat().st_mode & 0o777:o}")
    if not any("SKLayerSymbols" in line for line in SOURCE.splitlines()):
        raise SystemExit("FAIL: symbols layer missing")

    # Exercise the real addon merger: macOS writes Applications/ and Library/ to
    # the Data volume's /Applications and /Library (never /private/var/ngpu/apps).
    if (CORE / "scripts/addon-add-dir.py").is_file():
        spec = importlib.util.spec_from_file_location("sheng_kbd_addon", CORE / "scripts/addon-add-dir.py")
        addon_mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(addon_mod)
        base = Path(temp) / "base.bin"
        seed = Path(temp) / "seed"
        seed.mkdir()
        (seed / "GPUBundles.txt").write_text("base\n")
        addon_mod.write(base, [("GPUBundles/placeholder", 0o644, b"x")])
        merged = Path(temp) / "merged.bin"
        run(["python3", BUILD, "--out", Path(temp) / "merged-out", "--core", CORE,
             "--addon-in", base, "--addon-out", merged])
        names = {name for name, _, _ in addon_mod.read(merged)}
        if "Applications/ShengKeyboard.app/Contents/MacOS/ShengKeyboard" not in names:
            raise SystemExit("FAIL: addon lacks Applications/ShengKeyboard.app executable")
        if "Applications/ShengKeyboard.app/Contents/Info.plist" not in names:
            raise SystemExit("FAIL: addon lacks Applications/ShengKeyboard.app Info.plist")
        if "Library/LaunchAgents/org.unixnu.sheng-keyboard.plist" not in names:
            raise SystemExit("FAIL: addon lacks LaunchAgent plist")
        if any(n.startswith("apps/") for n in names):
            raise SystemExit("FAIL: addon still uses unmounted apps/ prefix")
        modes = {name: mode for name, mode, _ in addon_mod.read(merged)}
        if modes["Applications/ShengKeyboard.app/Contents/MacOS/ShengKeyboard"] != 0o755:
            raise SystemExit("FAIL: addon app mode is not 0755")
        if modes["Library/LaunchAgents/org.unixnu.sheng-keyboard.plist"] != 0o644:
            raise SystemExit("FAIL: addon agent mode is not 0644")

print("PASS: ShengKeyboard arm64e app, pre-login section, HID-only input and Applications addon paths")
