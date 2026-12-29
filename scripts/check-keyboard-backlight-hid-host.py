#!/usr/bin/env python3
"""Exercise the native CoreBrightness keyboard-backlight IOHIDEventService with kernel-object stubs."""
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'kits/sheng' if (ROOT / 'kits/sheng').is_dir() else ROOT / 'package'

with tempfile.TemporaryDirectory() as temp:
    exe = Path(temp) / 'keyboard-backlight-hid-host'
    sanitize = [] if os.environ.get('SHENG_NO_SANITIZE') == '1' else ['-fsanitize=address,undefined']
    subprocess.run([
        'c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
        *sanitize,
        '-I', str(PACKAGE / 'tests/keyboard-backlight-hid'),
        '-I', str(PACKAGE),
        str(PACKAGE / 'tests/keyboard_backlight_hid_host.cpp'),
        '-o', str(exe),
    ], check=True)
    subprocess.run([str(exe)], check=True)
