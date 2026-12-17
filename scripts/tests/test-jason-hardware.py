#!/usr/bin/env python3
"""Host-only tests for vibrator ownership and the non-voting version worker.

No Android build, ADB, modem query, real properties or sysfs writes occur.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
TREE = ROOT / 'devices/jason/kitkat'

CONTROLLER = '''#!/usr/bin/env python3
import json, pathlib, sys
r = pathlib.Path(__file__).resolve().parent
p = r / 'state.json'
s = json.loads(p.read_text())
name = pathlib.Path(sys.argv[0]).name
args = sys.argv[1:]
status = 0
if name == 'getprop':
    key, = args
    if key == 'sys.jason.periph.enable':
        print('0' if s['case'] == 'disabled' or (s['case'] == 'cancel' and s['sleeps']) else '1')
    elif key == 'sys.jason.ipc.ready': print('0' if s['case'] == 'no-irsc' else '1')
    elif key == 'sys.jason.periph.state': print('preparing' if s['case'] == 'not-voted' else 'voted')
    elif key == 'vendor.peripheral.modem.state':
        print('OFFLINE' if s['case'] in ('offline', 'cancel') or (s['case'] == 'late-online' and s['sleeps'] < 2) else 'ONLINE')
    else: raise AssertionError(key)
elif name == 'sleep':
    assert args == ['2']
    s['sleeps'] += 1
elif name == 'jason-radio-probe':
    assert args == ['--publish-baseband']
    s['queries'] += 1
    status = int(s['case'] == 'query-fails')
    if not status: s['property'] = 'REAL_REPLY_FIXTURE'
else: raise AssertionError(name)
p.write_text(json.dumps(s))
sys.exit(status)
'''

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aosp', required=True, type=Path)
    args = parser.parse_args()
    original = (TREE / 'peripherals/radio-version.sh').read_text()
    subprocess.run(['sh', '-n', str(TREE / 'peripherals/radio-version.sh')], check=True)
    with tempfile.TemporaryDirectory(prefix='jason-hardware-test-') as temporary:
        root = Path(temporary)
        controller = root / 'controller'
        controller.write_text(CONTROLLER.replace('#!/usr/bin/env python3', '#!' + sys.executable, 1))
        controller.chmod(0o755)
        for name in ['getprop', 'sleep', 'jason-radio-probe']:
            (root / name).symlink_to(controller)
        worker = root / 'worker.sh'
        worker.write_text(original.replace('/system/bin:/system/xbin', str(root))
                          .replace('/system/bin/jason-radio-probe', str(root / 'jason-radio-probe')))
        # Resolving __file__ in the mock intentionally locates state beside
        # the controller. Dispatch is based on argv[0], preserving symlinks.
        for case, queries, sleeps, success in [
            ('disabled', 0, 0, False), ('no-irsc', 0, 0, False),
            ('not-voted', 0, 0, False), ('offline', 0, 14, False),
            ('cancel', 0, 1, False), ('late-online', 1, 2, True),
            ('ok', 1, 0, True), ('query-fails', 15, 14, False),
        ]:
            state = root / 'state.json'
            state.write_text(json.dumps(dict(case=case, queries=0, sleeps=0, property='OLD_REVISION')))
            result = subprocess.run(['sh', str(worker)], capture_output=True, text=True, timeout=10)
            after = json.loads(state.read_text())
            assert result.returncode == (0 if success else 1), (case, result.stderr)
            assert (after['queries'], after['sleeps']) == (queries, sleeps), (case, after)
            assert after['property'] == ('REAL_REPLY_FIXTURE' if success else 'OLD_REVISION'), after
        print('PASS real version worker: no vote/start/property commands; disabled/IRSC/voted/ONLINE gates, late modem, cancellation, bounded retries, failure preserves revision')
    init = (TREE / 'init.rc').read_text()
    permission = 'chown system system /sys/class/timed_output/vibrator/enable'
    assert init.count(permission) == 1
    assert init.index('on boot\n') < init.index(permission) < init.index('start jason-data-ready')
    assert init.index(permission) < init.index('class_start core')
    assert '/sys/class/timed_output/vibrator/enable' in (args.aosp / 'hardware/libhardware_legacy/vibrator/vibrator.c').read_text()
    rc = (TREE / 'init.jason.peripherals.rc').read_text()
    assert 'on property:sys.jason.periph.state=voted\n    start jason-radio-ver' in rc
    assert rc.count('stop jason-radio-ver') == 2
    service = rc.split('service jason-radio-ver ', 1)[1].split('\nservice ', 1)[0]
    assert all(len(line.split()[1]) <= 16 for line in rc.splitlines() if line.startswith('service '))
    assert '\n    disabled\n    oneshot' in service and '\n    user root\n' in service
    product = (TREE / 'peripherals/product.mk').read_text()
    assert 'peripherals/radio-version.sh:system/etc/jason/radio-version.sh' in product
    print('PASS init: vibrator owner before framework; version worker disabled/oneshot, gated start and stop paths, installed script')
    settings = args.aosp / 'packages/apps/Settings'
    base = ET.parse(settings / 'res/values/config.xml').getroot()
    overlay = ET.parse(TREE / 'overlay/packages/apps/Settings/res/values/config.xml').getroot()
    key = "./bool[@name='config_show_baseband_version']"
    assert base.find(key).text == 'false' and overlay.find(key).text == 'true'
    java = (settings / 'src/com/android/settings/DeviceInfoSettings.java').read_text()
    assert '&& !getResources().getBoolean(R.bool.config_show_baseband_version)' in java
    assert 'setValueSummary(KEY_BASEBAND_VERSION, "gsm.version.baseband")' in java
    hooks = (TREE / 'hyb/hooks.c').read_text()
    for name in ['__recvfrom_chk', '__sendto_chk', '__pread_chk', 'fallocate64', 'sigfillset']:
        assert '{ "' + name + '",' in hooks, name
    print('PASS resource/source wiring: default Settings behavior retained, Jason overlay enables real property summary; five missing libhyb names registered (not target ABI validation)')

if __name__ == '__main__':
    main()
