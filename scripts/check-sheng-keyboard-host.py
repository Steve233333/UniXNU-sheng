#!/usr/bin/env python3
"""Build and audit the ported OPPO Pad Mini keyboard core for Sheng."""
import importlib.util
import plistlib
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KB = ROOT / "tools/tablet/ShengKeyboard"
BUILD = ROOT / "scripts/build-sheng-keyboard.py"
PLIST = KB / "org.unixnu.sheng-keyboard.plist"
CORE = Path("/Volumes/Untitled/sheng-local-build-20261222/src/UniXNU")


def run(command):
    result = subprocess.run([str(x) for x in command], text=True, capture_output=True)
    if result.returncode:
        raise SystemExit(
            f"FAIL: {' '.join(map(str, command))}\n{result.stdout}\n{result.stderr}"
        )
    return result.stdout


swift_files = [
    KB / "OPDInteractionCore.swift",
    KB / "ShengKeyboardMain.swift",
    *sorted((KB / "Keyboard").glob("*.swift")),
]
required_files = {
    "accel/hit test core": KB / "OPDInteractionCore.swift",
    "focus and AX monitor": KB / "Keyboard/OPDFocusMonitor.swift",
    "input source manager": KB / "Keyboard/OPDInputSourceManager.swift",
    "keyboard engine": KB / "Keyboard/OPDKeyboardEngine.swift",
    "keyboard IPC": KB / "Keyboard/OPDKeyboardIPC.swift",
    "keyboard layout": KB / "Keyboard/OPDKeyboardLayout.swift",
    "keyboard panel": KB / "Keyboard/OPDKeyboardPanel.swift",
    "lock-screen coordinator": KB / "Keyboard/OPDLockScreenCoordinator.swift",
    "lock-screen policy": KB / "Keyboard/OPDLockScreenCore.swift",
    "SkyLight lock-screen space": KB / "Keyboard/OPDLockScreenSpace.swift",
    "multi-touch key view": KB / "Keyboard/OPDMultiTouchKeyView.swift",
    "own-window key delivery": KB / "Keyboard/OPDOwnWindowKeys.swift",
    "quicktype engine": KB / "Keyboard/OPDQuickTypeEngine.swift",
    "top bar view": KB / "Keyboard/OPDTopBarView.swift",
    "Sheng ObjC++ bridge header": KB / "OPDTouchBridge.h",
    "Sheng ObjC++ HID bridge": KB / "OPDTouchBridge.mm",
    "Sheng Swift launch shell": KB / "ShengKeyboardMain.swift",
}
for label, path in required_files.items():
    if not path.is_file() or path.stat().st_size == 0:
        raise SystemExit(f"FAIL: missing {label}: {path}")
if (KB / "main.mm").exists():
    raise SystemExit("FAIL: old handwritten ObjC++ keyboard must be removed")

swift = "\n".join(path.read_text() for path in swift_files)
bridge = (KB / "OPDTouchBridge.mm").read_text()
header = (KB / "OPDTouchBridge.h").read_text()
main_swift = (KB / "ShengKeyboardMain.swift").read_text()

# The real OPPO core, including its direct-touch gesture recognizer, must be
# present and used. These are source-level contract checks rather than
# snapshots of the old handwritten implementation.
for marker in (
    "private final class OPDDirectTouchGestureRecognizer: NSGestureRecognizer",
    "allowedTouchTypes = [.direct]",
    "addGestureRecognizer(OPDDirectTouchGestureRecognizer",
    "final class OPDMultiTouchKeyView: NSView",
    "final class OPDTopBarView: NSView",
    "final class OPDKeyboardController: ObservableObject",
    "final class OPDLockScreenCoordinator",
    "final class OPDLockScreenSpace",
    "final class OPDKeyboardBackdropView: NSView",
    "final class OPDNonActivatingPanel: NSPanel",
    "enum OPDKeyboardLayoutBuilder",
    "class OPDKeyStrokeStateMachine",
    "struct OPDHidStateComposer",
    "enum OPDDynamicHitTester",
    "final class OPDQuickTypeEngine",
    "final class OPDInputSourceManager",
    "public struct OPDLockScreenKeyboardPolicy",
    "canBecomeVisibleWithoutLogin = true",
    "CGWindowLevelForKey(.assistiveTechHighWindow)",
    "SLSSpaceCreate",
    "kSLSSpaceAbsoluteLevelNotificationCenterAtScreenLock",
    "OPDDoubleTapDetector",
    "OPDLockScreenKeyboardPolicy(waitsForTouch: false)",
    "isSecureInput: true",
    "showEdgeCapsule: Bool = true",
    "lockScreenSpace.raise([cp])",
    "isLockScreenActive && silenceOnExternalKeyboard",
    "UserDefaults.standard.set(silenceOnExternalKeyboard, forKey: Self.prefKeyExtSilence)\n            updateEdgeCapsuleVisibility()",
    "role: .dictation",
    "sfSymbol: \"mic.fill\"",
    "dictation via HID globe double-tap",
    "sendConsumerTap(0x029D)",
):
    if marker not in swift:
        raise SystemExit(f"FAIL: OPPO keyboard core missing {marker!r}")

for forbidden in (
    "SKKeyboardView",
    "SKKeySpec",
    "SKSetFeatureReport",
    "kProductID = 0x6f02",
    "/private/var/ngpu/apps/",
):
    if forbidden in swift or forbidden in bridge or forbidden in main_swift:
        raise SystemExit(f"FAIL: old or unsupported keyboard marker remains: {forbidden!r}")

for marker in (
    "kKeyboardProductID = 0x0001",
    "kControlProductID = 0x6f02",
    "kFeatureReportID = 7",
    "kFeatureVersion = 1",
    "kOpSetKeyState = 1",
    "kOpClearAll = 2",
    "kOpConsumerTap = 3",
    "kPacketLength = 10",
    "IOHIDDeviceSetReport",
    "kIOHIDReportTypeFeature",
    "kPacketLength - 1",
    "0x5a",
    "sendKeyStateMods:",
    "sendConsumerTap:",
    "clearAllKeys",
    "hasExternalHardwareKeyboard",
    "logBridgeEvent(",
    "kKeyboardVendorID = 0x0627",
    "_diagOK",
    "diagnosticSummary",
):
    if marker not in bridge:
        raise SystemExit(f"FAIL: Sheng HID bridge missing {marker!r}")
for marker in (
    "@interface OPDTouchBridge : NSObject",
    "sendKeyStateMods:",
    "sendConsumerTap:",
    "clearAllKeys",
    "syncLogicalPanelFrame:",
    "setTouchMode:",
):
    if marker not in header:
        raise SystemExit(f"FAIL: Sheng bridge header missing {marker!r}")
for marker in (
    "let bridge = OPDTouchBridge()",
    "OPDKeyboardController(bridge: bridge)",
    "OPDFocusMonitor(keyboard: keyboard, bridge: bridge)",
    "OPDLockScreenCoordinator(",
    "isLoginWindow: isLoginWindowSession",
    "application.setActivationPolicy(.accessory)",
    "withExtendedLifetime(delegate)",
    "NSMenuDelegate",
    "OPDKeyboardPresentationMode.allCases",
    "selectPresentationMode",
    "OPDKeyboardThemeMode.allCases",
    "OPDLandscapeLayoutStyle.allCases",
    "cycleShortcutSlot",
    "NSStatusBar.system.statusItem",
):
    if marker not in main_swift:
        raise SystemExit(f"FAIL: Sheng launch shell missing {marker!r}")

launch = plistlib.loads(PLIST.read_bytes())
if launch["Label"] != "org.unixnu.sheng-keyboard":
    raise SystemExit("FAIL: wrong LaunchAgent label")
if launch["LimitLoadToSessionType"] != ["Aqua", "LoginWindow"]:
    raise SystemExit("FAIL: keyboard agent must load in Aqua and LoginWindow")
if not launch.get("RunAtLoad") or not launch.get("KeepAlive"):
    raise SystemExit("FAIL: keyboard agent must be resident")
if launch["ProgramArguments"] != [
    "/Applications/ShengKeyboard.app/Contents/MacOS/ShengKeyboard"
]:
    raise SystemExit("FAIL: LaunchAgent must execute the /Applications path")

build_source = BUILD.read_text()
for marker in (
    "OPDTouchBridge.mm",
    "swiftc",
    "-swift-version",
    "OPDMultiTouchKeyView.swift",
    "OPDKeyboardPanel.swift",
    "OPDLockScreenCoordinator.swift",
    "-import-objc-header",
    "__CGPreLoginApp",
):
    if marker not in build_source:
        raise SystemExit(f"FAIL: build script missing {marker!r}")

with tempfile.TemporaryDirectory(prefix="sheng-keyboard-check-") as temp:
    out = Path(temp) / "out"
    run(["python3", BUILD, "--out", out, "--core", CORE])
    app = out / "ShengKeyboard.app"
    binary = app / "Contents/MacOS/ShengKeyboard"
    info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    if (
        info.get("LSUIElement") is not True
        or info.get("CFBundleIdentifier") != "org.unixnu.sheng-keyboard"
    ):
        raise SystemExit("FAIL: app Info.plist identity")
    run(["codesign", "--verify", "--strict", app])
    file_output = run(["file", binary])
    if "arm64e" not in file_output:
        raise SystemExit(f"FAIL: app is not arm64e: {file_output.strip()}")
    sections = run(["otool", "-l", binary])
    if not re.search(
        r"segname __CGPreLoginApp.*?sectname __cgpreloginapp", sections, re.S
    ):
        raise SystemExit("FAIL: missing __CGPreLoginApp,__cgpreloginapp section")
    symbols = run(["nm", "-gU", binary])
    if "OBJC_CLASS_$_OPDTouchBridge" not in symbols:
        raise SystemExit("FAIL: bridge class was not linked")
    report_text = (out / "report.json").read_text()
    if '"prelogin_section": true' not in report_text:
        raise SystemExit("FAIL: build report did not record pre-login section")
    if '"cdhash"' not in report_text:
        raise SystemExit("FAIL: build report did not record the app CDHash")
    if binary.stat().st_mode & 0o777 != 0o755:
        raise SystemExit(
            f"FAIL: app executable mode is not 0755: {binary.stat().st_mode & 0o777:o}"
        )

    # Exercise the real addon merger: macOS writes Applications/ and Library/ to
    # the Data volume's /Applications and /Library (never /private/var/ngpu/apps).
    if (CORE / "scripts/addon-add-dir.py").is_file():
        spec = importlib.util.spec_from_file_location(
            "sheng_kbd_addon", CORE / "scripts/addon-add-dir.py"
        )
        addon_mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(addon_mod)
        base = Path(temp) / "base.bin"
        seed = Path(temp) / "seed"
        seed.mkdir()
        (seed / "GPUBundles.txt").write_text("base\n")
        addon_mod.write(base, [("GPUBundles/placeholder", 0o644, b"x")])
        merged = Path(temp) / "merged.bin"
        run([
            "python3", BUILD, "--out", Path(temp) / "merged-out", "--core", CORE,
            "--addon-in", base, "--addon-out", merged,
        ])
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

print(
    "PASS: OPPO Pad Mini Swift keyboard core, direct-touch gesture, "
    "Sheng 10-byte HID bridge, lock-screen session policy and addon"
)
