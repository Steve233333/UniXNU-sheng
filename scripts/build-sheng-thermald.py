#!/usr/bin/env python3
"""Build the signed event-driven sheng-thermald daemon and optionally merge it into a runtime addon/trust bundle."""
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
        detail = "\n".join(x for x in (result.stdout.strip(), result.stderr.strip()) if x)
        raise SystemExit(f"command failed ({result.returncode}): {' '.join(map(str, command))}\n{detail}")
    return result


def cdhash(path):
    detail = run(["xcrun", "codesign", "--display", "--verbose=4", path]).stderr
    match = re.search(r"^CDHash=([0-9a-f]{40})$", detail, re.M)
    if not match:
        raise SystemExit(f"no CDHash for {path}")
    return match.group(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=ROOT / "build/sheng-thermald")
    parser.add_argument("--pagesize", type=int, choices=(4096, 16384), default=4096)
    parser.add_argument("--addon-in", type=Path)
    parser.add_argument("--addon-out", type=Path)
    parser.add_argument("--trust-in", type=Path)
    parser.add_argument("--trust-out", type=Path)
    parser.add_argument("--core", type=Path, default=ROOT.parent / "UniXNU")
    args = parser.parse_args()

    out = args.out.resolve()
    (out / "bin").mkdir(parents=True, exist_ok=True)
    (out / "daemons").mkdir(parents=True, exist_ok=True)
    sdk = run(["xcrun", "--sdk", "macosx", "--show-sdk-path"]).stdout.strip()
    binary = out / "bin/sheng-thermald"
    run([
        "xcrun", "clang", "-target", "arm64e-apple-macos27.0", "-isysroot", sdk,
        "-fobjc-arc", "-O2", "-Wall", "-Wextra", "-Werror",
        "-framework", "Foundation", "-framework", "IOKit",
        ROOT / "package/sheng-thermald/main.m", "-o", binary,
    ])
    binary.chmod(0o755)
    run([
        "codesign", "--force", "--sign", "-", "--pagesize", str(args.pagesize),
        "--identifier", "org.unixnu.sheng-thermald", binary,
    ])
    run(["codesign", "--verify", "--strict", binary])
    digest = cdhash(binary)

    plist = {
        "Label": "org.unixnu.sheng-thermald",
        "ProgramArguments": ["/private/var/ngpu/bin/sheng-thermald"],
        "RunAtLoad": True,
        "KeepAlive": True,
        "ThrottleInterval": 3,
        "UserName": "root",
        "ProcessType": "Interactive",
    }
    job = out / "daemons/org.unixnu.sheng-thermald.plist"
    job.write_bytes(plistlib.dumps(plist))
    job.chmod(0o644)
    files = {
        "bin/sheng-thermald": hashlib.sha256(binary.read_bytes()).hexdigest(),
        "daemons/org.unixnu.sheng-thermald.plist": hashlib.sha256(job.read_bytes()).hexdigest(),
    }

    report = {
        "target": "macos27",
        "pagesize": args.pagesize,
        "cdhash": digest,
        "files": files,
        "event_driven": True,
        "hardware_verified": False,
    }
    if bool(args.addon_in) != bool(args.addon_out):
        raise SystemExit("--addon-in and --addon-out must be supplied together")
    if args.addon_in:
        if not args.addon_out:
            raise SystemExit("--addon-out is required with --addon-in")
        args.addon_out.resolve().parent.mkdir(parents=True, exist_ok=True)
        helper = args.core / "scripts/addon-add-dir.py"
        if not helper.is_file():
            raise SystemExit(f"UniXNU addon helper not found: {helper}")
        # The external build volume reports every file as 0700. Stage the
        # payload on the local temporary filesystem so addon-add-dir.py records
        # the intended 0755 executable and 0644 plist modes.
        with tempfile.TemporaryDirectory(prefix="sheng-thermald-addon-", dir="/tmp") as stage:
            staged_bin = Path(stage) / "bin"
            staged_daemons = Path(stage) / "daemons"
            staged_bin.mkdir()
            staged_daemons.mkdir()
            shutil.copyfile(binary, staged_bin / binary.name)
            shutil.copyfile(job, staged_daemons / job.name)
            (staged_bin / binary.name).chmod(0o755)
            (staged_daemons / job.name).chmod(0o644)
            run([
                "python3", helper, args.addon_in, args.addon_out,
                "bin", staged_bin, "Library/LaunchDaemons", staged_daemons,
            ])
        report["addon_in_sha256"] = hashlib.sha256(args.addon_in.read_bytes()).hexdigest()
        report["addon_out_sha256"] = hashlib.sha256(args.addon_out.read_bytes()).hexdigest()
    if bool(args.trust_in) != bool(args.trust_out):
        raise SystemExit("--trust-in and --trust-out must be supplied together")
    if args.trust_in:
        if not args.trust_out:
            raise SystemExit("--trust-out is required with --trust-in")
        args.trust_out.resolve().parent.mkdir(parents=True, exist_ok=True)
        helper = args.core / "scripts/trust-append-module.py"
        if not helper.is_file():
            raise SystemExit(f"UniXNU trust helper not found: {helper}")
        run(["python3", helper, args.trust_in, args.trust_out, digest])
        report["trust_out_sha256"] = hashlib.sha256(args.trust_out.read_bytes()).hexdigest()
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"sheng-thermald: {binary} CDHash={digest}")


if __name__ == "__main__":
    main()
