#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline host checks. Use actual driver methods with host-only I/O adapters."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

PKG = Path(__file__).resolve().parents[1] / "package"
TESTS = PKG / "tests"
ROOT = Path(__file__).resolve().parents[1]

def extract(out, filename, start, indent=""):
    src = (PKG / filename).read_text(encoding="utf-8")
    if src.count(start) != 1:
        raise RuntimeError(f"ambiguous driver function {start}")
    pos = src.index(start)
    stop = src.index("\n" + indent + "}\n", pos) + len(indent) + 2
    out.write_text(src[pos:stop] + "\n", encoding="utf-8")

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--debug", action="store_true", help="use -O0 instead of -O2")
    args = parser.parse_args()
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc")
    cxx = os.environ.get("CXX") or shutil.which("c++") or shutil.which("g++")
    if not cc or not cxx:
        raise SystemExit("C11 and C++17 compilers required")
    board = (ROOT / "board.toml").read_text(encoding="utf-8")
    location_fixup = "locationd,a99070,80e26b39,20008052"
    if location_fixup not in board:
        raise RuntimeError(f"board.toml is missing the verified {location_fixup} text fixup")
    suites = ["battmgr_host.c", "sheng_sleep_host.c", "lid_clamshell_host.c",
              "wifi_scan_policy_host.c", "sheng_uvc_host.cpp", "sheng_repair_host.cpp",
              "sheng_uvc_worker_host.cpp", "sheng_power_events_host.cpp"]
    with tempfile.TemporaryDirectory(prefix="sheng-check-") as temp:
        tmp = Path(temp)
        extract(tmp / "display.inc", "AppleARMBacklight.cpp", "void beginDisplayWake() {")
        extract(tmp / "neighbours.inc", "WifiNet.cpp", "void refreshCachedNeighbours(")
        extract(tmp / "cache.inc", "WifiNet.cpp", "void cached_scan_done(")
        extract(tmp / "worker.inc", "ShengVirtualUvc.cpp", "    void bulkStreamerLoop() {", "    ")
        extract(tmp / "neutral.inc", "ShengVirtualUvc.cpp", "static void fillNeutralBlackYuy2(")
        extract(tmp / "failure.inc", "ShengVirtualUvc.cpp", "    void failBulkQueue() {", "    ")
        extract(tmp / "routing.inc", "ShengVirtualUvc.cpp", "    uint32_t camForDevice(", "    ")
        extract(tmp / "sleepevent.inc", "ShengSleep.cpp", "IOReturn sleepWake(")
        extract(tmp / "screenpower.inc", "AppleARMBacklight.cpp", "    static IOReturn sleepWake(", "    ")
        extract(tmp / "screen.inc", "AppleARMBacklight.cpp", 'extern "C" void sheng_backlight_display(')
        extract(tmp / "lit.inc", "AppleARMBacklight.cpp", "    static void wakeFired(", "    ")
        extract(tmp / "camera.inc", "CameraProbe.cpp", "static void cameraWorker(")
        for name in suites:
            cpp = name.endswith(".cpp")
            binary = tmp / (Path(name).stem + (".exe" if os.name == "nt" else ""))
            command = [cxx if cpp else cc, "-std=c++17" if cpp else "-std=c11",
                       "-Wall", "-Wextra", "-Werror", "-Wno-attributes", "-O0" if args.debug else "-O2",
                       "-I", str(tmp), str(TESTS / name)]
            if name == "battmgr_host.c":
                command.append(str(PKG / "ShengBattmgr.c"))
            if name == "sheng_power_events_host.cpp":
                command.append("-Wno-address")  # weak imports are defined by the test
            subprocess.run(command + ["-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=30)
    print(f"PASS {len(suites)} host suites")

if __name__ == "__main__":
    main()
