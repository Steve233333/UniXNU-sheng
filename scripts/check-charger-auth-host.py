#!/usr/bin/env python3
"""Exercise charger challenge responses with macOS CommonCrypto as the peer."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'kits/sheng' if (ROOT / 'kits/sheng').is_dir() else ROOT / 'package'
with tempfile.TemporaryDirectory() as directory:
    executable = Path(directory) / 'charge-auth'
    sanitize = [] if os.environ.get('SHENG_NO_SANITIZE') == '1' else ['-fsanitize=address,undefined']
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
                    *sanitize, str(PACKAGE / 'tests/charge_auth_host.c'),
                    str(PACKAGE / 'ShengChargeAuth.c'), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
