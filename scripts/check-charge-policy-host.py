#!/usr/bin/env python3
"""Exercise the cold-start UCSI settle and boot-cable reconnect policy."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'kits/sheng' if (ROOT / 'kits/sheng').is_dir() else ROOT / 'package'
with tempfile.TemporaryDirectory() as directory:
    executable = Path(directory) / 'charge-policy'
    sanitize = [] if os.environ.get('SHENG_NO_SANITIZE') == '1' else ['-fsanitize=address,undefined']
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
                    *sanitize,
                    str(PACKAGE / 'tests/charge_policy_host.c'), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
