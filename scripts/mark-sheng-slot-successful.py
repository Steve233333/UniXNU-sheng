#!/usr/bin/env python3
"""One-shot permanentisation for the active sheng B slot.

Boots the existing fastboot-only Linux reader in RAM, uploads package/linux-log/slotctl.c
(built as a static aarch64 program) over the USB CDC ACM shell, marks the active boot_b
GPT partition successful, returns to fastboot, and verifies slot-successful:b=yes.

The helper only changes the boot_b success bit (and clears its unbootable bit if set),
in both primary and backup GPTs. It does not touch slot A, bootloaders, partition data,
userdata, or the retry counter. Default mode is read-only; pass --write once after the
flashed B image has actually booted macOS.

usage:
  mark-sheng-slot-successful.py --reader sheng-linux-log.img
  mark-sheng-slot-successful.py --reader sheng-linux-log.img --write
"""
import argparse
import base64
import hashlib
import importlib.util
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'package/linux-log/slotctl.c'


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def tools():
    llvm = Path('/opt/homebrew/opt/llvm/bin')
    clang = llvm / 'clang'
    if not clang.is_file():
        found = shutil.which('clang')
        if not found:
            raise SystemExit('clang is required')
        clang = Path(found)
    lld = Path('/opt/homebrew/opt/lld/bin/ld.lld')
    if not lld.is_file():
        found = shutil.which('ld.lld')
        if not found:
            raise SystemExit('ld.lld is required')
        lld = Path(found)
    return clang, lld


def build(out):
    clang, lld = tools()
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='sheng-slotctl-') as directory:
        obj = Path(directory) / 'slotctl.o'
        subprocess.run([str(clang), '--target=aarch64-linux-gnu', '-ffreestanding', '-fno-builtin',
                        '-fno-stack-protector', '-fno-pic', '-nostdlib', '-static', '-O2',
                        '-Wall', '-Wextra', '-Werror', '-c', str(SOURCE), '-o', str(obj)], check=True)
        subprocess.run([str(lld), '-static', '-e', '_start', str(obj), '-o', str(out)], check=True)
    out.chmod(0o755)
    return out.read_bytes()


def fastboot_devices(fastboot):
    result = subprocess.run([fastboot, 'devices'], capture_output=True, text=True)
    return [line.split()[0] for line in result.stdout.splitlines() if line.strip()]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--reader', required=True, type=Path, help='fastboot-only sheng-linux-log.img')
    ap.add_argument('--serial', help='fastboot serial (required when more than one device is visible)')
    ap.add_argument('--fastboot', default=shutil.which('fastboot') or 'fastboot')
    ap.add_argument('--out', type=Path, default=ROOT / 'build/slot-success')
    ap.add_argument('--write', action='store_true', help='mark boot_b successful; without this only report status')
    ap.add_argument('--wait', type=int, default=120)
    a = ap.parse_args()
    if not a.reader.is_file():
        ap.error(f'reader image not found: {a.reader}')
    devices = fastboot_devices(a.fastboot)
    serial = a.serial
    if serial is None:
        if len(devices) != 1:
            ap.error(f'need exactly one fastboot device, saw {devices}; pass --serial')
        serial = devices[0]
    elif serial not in devices:
        ap.error(f'{serial} is not in fastboot; saw {devices}')

    rsl = load_module('read_sheng_log', ROOT / 'scripts/read-sheng-log.py')
    binary = build(a.out / 'slotctl')
    digest = hashlib.md5(binary).hexdigest()
    print(f'slotctl: {len(binary)} bytes md5={digest}')
    subprocess.run([a.fastboot, '-s', serial, 'boot', str(a.reader)], check=True)
    print('reader booted; waiting for its USB serial shell')
    shell = rsl.Shell(rsl.find_port(a.wait))

    def run(command, timeout=120, quiet=False):
        raw = shell.run(command, timeout)
        text = raw.decode(errors='replace').strip()
        if not quiet:
            print(f'$ {command}\n{text}')
        return text

    try:
        discovered = run("P=$(basename $(readlink -f /dev/disk/by-partlabel/boot_b)); "
                         "D=$(basename $(readlink -f /sys/class/block/$P/..)); "
                         "echo $P $D") .split()
        if len(discovered) != 2 or not discovered[0].startswith('sd') or not discovered[1].startswith('sd'):
            raise SystemExit(f'could not resolve boot_b disk: {discovered!r}')
        part, disk = discovered
        print(f'boot_b partition: /dev/{part}; UFS disk: /dev/{disk}')

        text = base64.b64encode(binary).decode()
        run('rm -f /run/slotctl.b64')
        for i in range(0, len(text), 900):
            run(f"echo '{text[i:i + 900]}' >> /run/slotctl.b64", 30, quiet=True)
        got = run('base64 -d /run/slotctl.b64 > /run/slotctl && chmod 755 /run/slotctl && md5sum /run/slotctl')
        if digest not in got:
            raise SystemExit(f'upload verification failed: {got}')

        status = run('/run/slotctl --status /dev/' + disk)
        if a.write:
            result = run('/run/slotctl --mark-b-success /dev/' + disk)
            if 'boot_b marked successful' not in result or 'primary and backup GPT verified' not in result:
                raise SystemExit('slotctl did not confirm the GPT update')
            status = run('/run/slotctl --status /dev/' + disk)
            if 'success=1' not in status or 'unbootable=0' not in status:
                raise SystemExit('read-back status does not show boot_b successful')
        else:
            print('[dry-run] no GPT bytes were written; pass --write to mark boot_b successful')
    finally:
        try:
            shell.port.send('/bin/rebootbl\n')
            print('sent rebootbl; waiting for fastboot')
        finally:
            shell.close()

    deadline = time.time() + a.wait
    while time.time() < deadline:
        if serial in fastboot_devices(a.fastboot):
            break
        time.sleep(2)
    else:
        raise SystemExit('tablet did not return to fastboot')
    values = {}
    for key in ('slot-successful:b', 'slot-unbootable:b', 'slot-retry-count:b', 'current-slot'):
        result = subprocess.run([a.fastboot, '-s', serial, 'getvar', key],
                                capture_output=True, text=True)
        values[key] = (result.stdout + result.stderr).strip()
        print(values[key])
    if a.write:
        if 'slot-successful:b: yes' not in values['slot-successful:b']:
            raise SystemExit('fastboot does not report slot-successful:b=yes')
        if 'slot-unbootable:b: no' not in values['slot-unbootable:b']:
            raise SystemExit('fastboot does not report slot-unbootable:b=no')
        print('PASS: boot_b is marked successful in the bootloader-visible GPT')


if __name__ == '__main__':
    main()
