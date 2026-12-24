#!/usr/bin/env python3
"""Build the signed arm64e ShengKeyboard app and optionally merge it into a runtime addon/trust bundle."""
import argparse
import hashlib
import json
import plistlib
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def run(command):
    result = subprocess.run([str(x) for x in command], text=True, capture_output=True)
    if result.returncode:
        raise SystemExit(f"command failed ({result.returncode}): {' '.join(map(str, command))}\n{result.stdout}\n{result.stderr}")
    return result


def cdhash(path):
    detail = run(["xcrun", "codesign", "--display", "--verbose=4", path]).stderr
    match = re.search(r"^CDHash=([0-9a-f]{40})$", detail, re.M)
    if not match:
        raise SystemExit(f"no CDHash for {path}")
    return match.group(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=ROOT / "build/sheng-keyboard")
    parser.add_argument("--pagesize", type=int, choices=(4096, 16384), default=4096)
    parser.add_argument("--addon-in", type=Path)
    parser.add_argument("--addon-out", type=Path)
    parser.add_argument("--trust-in", type=Path)
    parser.add_argument("--trust-out", type=Path)
    parser.add_argument("--core", type=Path, default=ROOT.parent / "UniXNU")
    args = parser.parse_args()

    out = args.out.resolve()
    if out.exists():
        shutil.rmtree(out)
    app = out / "ShengKeyboard.app"
    (app / "Contents/MacOS").mkdir(parents=True)
    (app / "Contents/Resources").mkdir(parents=True)
    sdk = run(["xcrun", "--sdk", "macosx", "--show-sdk-path"]).stdout.strip()
    binary = app / "Contents/MacOS/ShengKeyboard"
    source_dir = ROOT / "tools/tablet/ShengKeyboard"
    object_dir = out / ".build"
    object_dir.mkdir(parents=True)
    bridge_object = object_dir / "OPDTouchBridge.o"
    run([
        "xcrun", "clang++", "-target", "arm64e-apple-macos26.0", "-isysroot", sdk,
        "-std=c++17", "-fobjc-arc", "-O2", "-Wall", "-Wextra", "-Werror",
        "-I", source_dir, "-c", source_dir / "OPDTouchBridge.mm", "-o", bridge_object,
    ])
    swift_sources = [
        source_dir / "OPDInteractionCore.swift",
        source_dir / "Keyboard/OPDInputSourceManager.swift",
        source_dir / "Keyboard/OPDKeyboardEngine.swift",
        source_dir / "Keyboard/OPDKeyboardIPC.swift",
        source_dir / "Keyboard/OPDQuickTypeEngine.swift",
        source_dir / "Keyboard/OPDKeyboardLayout.swift",
        source_dir / "Keyboard/OPDTopBarView.swift",
        source_dir / "Keyboard/OPDMultiTouchKeyView.swift",
        source_dir / "Keyboard/OPDLockScreenCore.swift",
        source_dir / "Keyboard/OPDLockScreenSpace.swift",
        source_dir / "Keyboard/OPDOwnWindowKeys.swift",
        source_dir / "Keyboard/OPDLockScreenCoordinator.swift",
        source_dir / "Keyboard/OPDKeyboardPanel.swift",
        source_dir / "Keyboard/OPDFocusMonitor.swift",
        source_dir / "ShengKeyboardMain.swift",
    ]
    run([
        "xcrun", "swiftc", "-parse-as-library", "-swift-version", "5",
        "-target", "arm64e-apple-macos26.0", "-sdk", sdk, "-O",
        "-import-objc-header", source_dir / "OPDTouchBridge.h",
        *[str(path) for path in swift_sources],
        bridge_object,
        "-framework", "AppKit",
        "-framework", "SwiftUI",
        "-framework", "Combine",
        "-framework", "QuartzCore",
        "-framework", "CoreText",
        "-framework", "CoreGraphics",
        "-framework", "IOKit",
        "-framework", "CoreFoundation",
        "-framework", "Carbon",
        "-framework", "ApplicationServices",
        "-framework", "AVFoundation",
        "-lc++",
        "-Xlinker", "-sectcreate",
        "-Xlinker", "__CGPreLoginApp",
        "-Xlinker", "__cgpreloginapp",
        "-Xlinker", "/dev/null",
        "-o", binary,
    ])
    info = {
        "CFBundleDevelopmentRegion": "zh_CN",
        "CFBundleExecutable": "ShengKeyboard",
        "CFBundleIdentifier": "org.unixnu.sheng-keyboard",
        "CFBundleInfoDictionaryVersion": "6.0",
        "CFBundleName": "Sheng Keyboard",
        "CFBundlePackageType": "APPL",
        "CFBundleShortVersionString": "1.0",
        "CFBundleSupportedPlatforms": ["MacOSX"],
        "CFBundleVersion": "1",
        "LSMinimumSystemVersion": "26.0",
        "LSUIElement": True,
        "NSHighResolutionCapable": True,
    }
    (app / "Contents/Info.plist").write_bytes(plistlib.dumps(info))
    run(["codesign", "--force", "--sign", "-", "--pagesize", str(args.pagesize),
         "--identifier", "org.unixnu.sheng-keyboard", app])
    run(["codesign", "--verify", "--strict", app])
    digest = cdhash(app)

    job = out / "Library/LaunchAgents/org.unixnu.sheng-keyboard.plist"
    job.parent.mkdir(parents=True)
    shutil.copyfile(ROOT / "tools/tablet/ShengKeyboard/org.unixnu.sheng-keyboard.plist", job)
    job.chmod(0o644)
    files = {
        "Applications/ShengKeyboard.app/Contents/Info.plist": hashlib.sha256((app / "Contents/Info.plist").read_bytes()).hexdigest(),
        "Applications/ShengKeyboard.app/Contents/MacOS/ShengKeyboard": hashlib.sha256(binary.read_bytes()).hexdigest(),
        "Library/LaunchAgents/org.unixnu.sheng-keyboard.plist": hashlib.sha256(job.read_bytes()).hexdigest(),
    }
    report = {"target": "macos27", "pagesize": args.pagesize, "cdhash": digest,
              "files": files, "prelogin_section": True, "hardware_verified": False}

    if bool(args.addon_in) != bool(args.addon_out):
        raise SystemExit("--addon-in and --addon-out must be supplied together")
    if args.addon_in:
        args.addon_out.resolve().parent.mkdir(parents=True, exist_ok=True)
        helper = args.core / "scripts/addon-add-dir.py"
        if not helper.is_file():
            raise SystemExit(f"UniXNU addon helper not found: {helper}")
        with tempfile.TemporaryDirectory(prefix="sheng-keyboard-addon-", dir="/tmp") as stage:
            staged_app = Path(stage) / "Applications/ShengKeyboard.app"
            shutil.copytree(app, staged_app)
            (staged_app / "Contents/MacOS/ShengKeyboard").chmod(0o755)
            (staged_app / "Contents/Info.plist").chmod(0o644)
            staged_agent = Path(stage) / "Library/LaunchAgents/org.unixnu.sheng-keyboard.plist"
            staged_agent.parent.mkdir(parents=True)
            shutil.copyfile(job, staged_agent)
            staged_agent.chmod(0o644)
            staged_apps = Path(stage) / "Applications"
            staged_agents = Path(stage) / "Library/LaunchAgents"
            run(["python3", helper, args.addon_in, args.addon_out,
                 "Applications", staged_apps, "Library/LaunchAgents", staged_agents])
        report["addon_in_sha256"] = hashlib.sha256(args.addon_in.read_bytes()).hexdigest()
        report["addon_out_sha256"] = hashlib.sha256(args.addon_out.read_bytes()).hexdigest()
    if bool(args.trust_in) != bool(args.trust_out):
        raise SystemExit("--trust-in and --trust-out must be supplied together")
    if args.trust_in:
        args.trust_out.resolve().parent.mkdir(parents=True, exist_ok=True)
        helper = args.core / "scripts/trust-append-module.py"
        if not helper.is_file():
            raise SystemExit(f"UniXNU trust helper not found: {helper}")
        run(["python3", helper, args.trust_in, args.trust_out, digest])
        report["trust_out_sha256"] = hashlib.sha256(args.trust_out.read_bytes()).hexdigest()
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"ShengKeyboard: {app} CDHash={digest}")


if __name__ == "__main__":
    main()
