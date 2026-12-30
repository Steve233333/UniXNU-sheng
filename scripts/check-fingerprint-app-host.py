#!/usr/bin/env python3
"""Host-only Touch ID policy/bio checks and sheng-biometricd build verification."""
from pathlib import Path
import subprocess, sys, tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'policy'
    subprocess.run([
        'clang', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
        '-fsanitize=address,undefined',
        str(root / 'package/tests/fingerprint_policy_host.c'), '-o', str(exe),
    ], check=True)
    subprocess.run([str(exe)], check=True)
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'bio'
    subprocess.run([
        'clang', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
        '-fsanitize=address,undefined', '-I' + str(root / 'package'),
        str(root / 'package/tests/fingerprint_bio_host.c'), '-o', str(exe),
    ], check=True)
    subprocess.run([str(exe)], check=True)
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp) / 'out'
    subprocess.run([sys.executable, str(root / 'scripts/build-fingerprint-app.py'), str(out)], check=True)
    assert (out / 'sheng-biometricd').is_file()
    assert (out / 'SHA256SUMS').is_file()
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'sheng-fp-cli'
    subprocess.run([
        'clang', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-O2',
        '-I' + str(root / 'package'),
        '-I' + str(root / 'drivers/NativeTouchID'),
        str(root / 'scripts/sheng-fp-cli.c'), '-o', str(exe),
    ], check=True)

bridge = (root / 'drivers/NativeTouchID/sheng_fpc_bridge.c').read_text()
identify = bridge.split('int sheng_fpc_identify(', 1)[1].split('int sheng_fpc_identify_update(', 1)[0]
assert 'decision == 1u' in identify
assert 'fpc_get_indices_raw' in identify
assert 'matched_fid = sheng_fp_get_le32(buf + 0x10)' not in bridge
daemon = (root / 'drivers/NativeTouchID/sheng_biometricd.m').read_text()
assert 'matched != 0' not in daemon
assert 'synchronizeCatalogWithFpcTemplatesForUser' in daemon
cli = (root / 'scripts/sheng-fp-cli.c').read_text()
assert 'ends every status-0 identify session' in cli
assert 'decision=%u score=%u' in cli
print('PASS NativeTouchID policy/bio host checks and sheng-biometricd build')
