#!/usr/bin/env python3
"""Host tests of the battery manager codec, refresh cycle, AC sync/debounce, health metadata and charge limit."""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'kits/sheng' if (ROOT / 'kits/sheng').is_dir() else ROOT / 'package'

REQUIRED_BATTERY_TOKENS = (
    'kIOPMSetACAdaptorConnected',
    'kIOPMSetValue',
    'sheng_battmgr_root_ac_sync',
    'sheng_battmgr_ac_debounce',
    'sheng_battmgr_should_request_user_active',
    'SHENG_PM_BIT_WAKE_ON_AC',
    'SHENG_PM_BIT_AC_CONNECTED',
    'sheng_power_policy_set_ac',
    'sheng_battery_ac_connected',
    'sheng_power_read_charge_limit',
    'bm.suspend_in_flight >= 0',
    'setAtWarnLevel(',
    'setAdapterInfo(',
    'setSerial(',
    'class ShengBattery : public IOPMPowerSource',
    'kIOPMPSBatteryHealthKey',
    'kIOPMGoodValue',
    'kIOPMPoorValue',
    '"PermanentFailureStatus"',
    '"MaximumCapacityPercent"',
    '"HealthConfidence"',
    'class AppleSmartBatteryPack : public IOService',
    'class AppleSmartBatteryBank : public IOService',
    'OSDefineMetaClassAndStructors(AppleSmartBatteryPack, IOService)',
    'OSDefineMetaClassAndStructors(AppleSmartBatteryBank, IOService)',
    'class ShengNvramController : public IONVRAMController',
    'OSDefineMetaClassAndStructors(ShengNvramController, IONVRAMController)',
    'nvramController->registerService()',
    'publishBatteryPack(',
    'buildBatteryData(',
    'bank->attach(pack)',
    '"ID"',
    '"BankCount"',
    '"AppleRawMaxCapacity"',
    '"RemainingCapacity"',
    '"AverageCurrent"',
    '"FullyCharged"',
    '"AppleRawBatteryVoltage"',
    '"BootVoltage"',
    '"AvgTimeToEmpty"',
    '"AvgTimeToFull"',
    '"BestAdapterIndex"',
    '"UpdateTime"',
    '"VirtualTemperature"',
    '"BatteryData"',
    '"CycleCount"',
    '"DesignCapacity"',
    '"FullChargeCapacity"',
    '"MaxCapacity"',
    '"NominalChargeCapacity"',
    '"StateOfCharge"',
    '"Voltage"',
    '"Flags"',
    '"Serial"',
    '"ChargerData"',
    '"NotChargingReason"',
    '"SlowChargingReason"',
    '"AdapterPowerTier"',
    'sheng_battmgr_adapter_description',
    'sheng_battmgr_adapter_power_tier',
    'sheng_battmgr_max_capacity_percent',
    'clock_get_calendar_nanotime',
    'dictNumber(',
    'kBatterySeriesCells = 2',
    'packVoltageMv(',
    'signedMw(packMv, snap.current_ma)',
    'setVoltage((unsigned)packMv)',
    'dictNumber(bdata, "Voltage", packMv)',
    'number("AppleRawBatteryVoltage", packMv)',
    '0x400000u',
    'setExternalChargeCapable(s.external && !s.charge_inhibited)',
    'BmSmartChg',
    'bm.smart_chg_mode',
    'ShengChargePolicy.h',
    'sheng_charge_ucsi_plan_init',
    'sheng_charge_ucsi_remaining_ms',
    'sheng_charge_ucsi_should_reconnect',
    'maybeStartUcsi(true)',
    'const int auth_type = xm_pd ? real_type : (pd_sink ? 6 : (hvdcp ? 5 : 1));',
)

battery_src = (PACKAGE / 'ShengBattery.cpp').read_text()
missing = [tok for tok in REQUIRED_BATTERY_TOKENS if tok not in battery_src]
if missing:
    raise SystemExit(f'FAIL battery contract: missing {missing} in ShengBattery.cpp')
for stale in ('signedMw(snap.voltage_mv, snap.current_ma)', 'setVoltage((unsigned)(s.voltage_mv'):
    if stale in battery_src:
        raise SystemExit(f'FAIL battery contract: cell voltage leaked into pack reporting: {stale!r}')

battmgr_src = (PACKAGE / 'ShengBattmgr.c').read_text()
if 'put32(out + 16, SHENG_BATTMGR_INPUT_SUSPEND)' in battmgr_src or 'prop == SHENG_BATTMGR_INPUT_SUSPEND' in battmgr_src:
    raise SystemExit('FAIL battmgr contract: 0x2a (SHENG_BATTMGR_INPUT_SUSPEND) must be read-only, never written')
if 'put32(out + 16, SHENG_BATTMGR_SMART_CHG)' not in battmgr_src:
    raise SystemExit('FAIL battmgr contract: missing OP_BOARD_SET write to SHENG_BATTMGR_SMART_CHG (0x70)')

with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'battmgr-host'
    sanitize = [] if os.environ.get('SHENG_NO_SANITIZE') == '1' else ['-fsanitize=address,undefined']
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-g', *sanitize,
                    str(PACKAGE / 'tests/battmgr_host.c'), str(PACKAGE / 'ShengBattmgr.c'), '-o', str(exe)], check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.strip()
print(f'{out} (+ {len(REQUIRED_BATTERY_TOKENS)} ShengBattery.cpp contract checks)')
sys.exit(0 if out.startswith('PASS') else 1)
