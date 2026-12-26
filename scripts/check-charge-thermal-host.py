#!/usr/bin/env python3
"""Host test suite for PMK8550 ADC5_GEN3, decoupled sheng charging policy, and ADSP OP_BATTERY_SET.

Set SHENG_NO_SANITIZE=1 on hosts whose ASan static initializer stalls in temporary subprocesses.
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'kits/sheng' if (ROOT / 'kits/sheng').is_dir() else ROOT / 'package'

REQUIRED_BATTERY_TOKENS = (
    'ShengAdc5Gen3.h',
    'ShengChargeCell.h',
    'ShengChargeController.h',
    'ShengChargePump.h',
    'ShengChargeThermal.h',
    'sheng_ct_step',
    'native_charge_thermal_stats',
    'sheng_adc5_find',
    'sheng_adc5_probe',
    'sheng_adc5_read_board_therms',
    'sheng_charge_controller_step',
    'sheng_charge_pump_step',
    'appliedThermalFccUa',
    'lastThermalFccCommitMs',
    'SHENG_CHARGE_FACT_FRESH',
    'SHENG_CHARGE_FACT_PUMP_UNVERIFIED',
    'SHENG_CHARGE_CONTROL_WRITE',
    'chargePumpTelemetry',
    'pump_bus_voltage_mv',
    'sheng_battmgr_set_thermal_level',
    'sheng_battmgr_set_fcc_ua',
    'sheng_battmgr_set_input_limit',
    'createPMAssertion',
    'charge-thermal',
    'chargeThermalTimer',
    'kIOMessageSystemWillSleep',
)

battery_src = (PACKAGE / 'ShengBattery.cpp').read_text()
missing = [tok for tok in REQUIRED_BATTERY_TOKENS if tok not in battery_src]
if missing:
    raise SystemExit(f'FAIL charge-thermal contract: missing {missing} in ShengBattery.cpp')
for forbidden in ('sheng_battery_thermal_bypass_step_v2', 'thermal_level_step_multi'):
    if forbidden in battery_src:
        raise SystemExit(f'FAIL charge-thermal contract: banned second policy owner {forbidden!r} in ShengBattery.cpp')

diag_src = (PACKAGE / 'BootDiagExport.c').read_text()
if 'native_charge_thermal_stats' not in diag_src or 'charger-cell:' not in diag_src or 'charge-pid:' not in diag_src:
    raise SystemExit('FAIL charge-thermal contract: missing charger-cell/charge-pid export in BootDiagExport.c')

with tempfile.TemporaryDirectory() as tmp:
    exe_c = Path(tmp) / 'charge-thermal-host-c'
    exe_cpp = Path(tmp) / 'charge-thermal-host-cpp'
    sanitize = [] if os.environ.get('SHENG_NO_SANITIZE') == '1' else ['-fsanitize=address,undefined']
    subprocess.run([
        'cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-g', *sanitize,
        str(PACKAGE / 'tests/charge_thermal_host.c'), str(PACKAGE / 'ShengBattmgr.c'), '-o', str(exe_c)
    ], check=True)
    out_c = subprocess.run([str(exe_c)], check=True, capture_output=True, text=True).stdout.strip()

    # Also verify header C++17 cleanliness with -Wall -Wextra -Werror (matching kernel C++ flags).
    cpp_check = Path(tmp) / 'headers_check.cpp'
    cpp_check.write_text(
        '#include "ShengAdc5Gen3.h"\n'
        '#include "ShengChargeCell.h"\n'
        '#include "ShengChargeController.h"\n'
        '#include "ShengChargePump.h"\n'
        '#include "ShengChargeThermal.h"\n'
        '#include "ShengBattmgr.h"\n'
        '#include "ThermalPolicy.h"\n'
        'int main() {\n'
        '    ShengChargeCellState cell{}; ShengChargeControllerState ctrl{}; ShengChargePumpState pump{};\n'
        '    ShengChargeCellInput ci{}; ShengChargeCellOutput co{}; ShengChargeControllerInput in{}; ShengChargeControllerOutput out{};\n'
        '    ShengChargePumpInput pi{}; ShengChargePumpOutput po{};\n'
        '    ShengChargeThermal ct{}; ShengCtInput cti{}; ShengCtOutput cto{};\n'
        '    sheng_charge_cell_step(&cell, &ci, &co); sheng_charge_controller_step(&cell, &ctrl, &ci, &in, &out);\n'
        '    sheng_charge_pump_step(&pump, &pi, &po);\n'
        '    sheng_ct_init(&ct); sheng_ct_step(&ct, &cti, &cto);\n'
        '    int32_t mc = 0; return sheng_adc5_code_to_temp_mc(8192u, &mc) == 0 && mc == 25600 ? 0 : 1;\n'
        '}\n'
    )
    subprocess.run([
        'c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', str(PACKAGE),
        str(cpp_check), '-o', str(exe_cpp)
    ], check=True)
    subprocess.run([str(exe_cpp)], check=True)

print(f'{out_c} (+ C++17 header check + {len(REQUIRED_BATTERY_TOKENS)} ShengBattery.cpp contract checks)')
sys.exit(0 if out_c.startswith('PASS') else 1)
