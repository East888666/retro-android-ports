#!/usr/bin/env python3
"""Host checks for the actual QMI parser, ARM32 ABI and product gates.

Never runs Android builds, ADB, RF changes or subscriber operations.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TREE = ROOT / 'devices/jason/kitkat'


def run(args, **kw):
    r = subprocess.run(list(map(str, args)), capture_output=True, text=True, **kw)
    if r.returncode:
        raise RuntimeError(r.stdout + r.stderr)
    return r.stdout


def main(aosp):
    with tempfile.TemporaryDirectory(prefix='jason-radio-test-') as scratch:
        scratch = Path(scratch)
        executable = scratch / 'protocol'
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-I', TREE / 'radio',
             ROOT / 'scripts/tests/jason-qmi-test.c', TREE / 'radio/qmi_protocol.c',
             '-o', executable])
        print(run([executable]).strip())
        qmuxd = scratch / 'qmuxd-protocol'
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-I', ROOT / 'scripts/tests/jason-qmuxd-stubs',
             '-I', TREE / 'radio', ROOT / 'scripts/tests/test-jason-qmuxd-protocol.c',
             '-o', qmuxd])
        print(run([qmuxd]).strip() or 'PASS QMUX adapter listener startup and protocol fixtures')
        pdc = scratch / 'pdc'
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-I', TREE / 'radio',
             ROOT / 'scripts/tests/jason-pdc-test.c', TREE / 'radio/pdc.c',
             TREE / 'radio/qmi_protocol.c', '-o', pdc])
        print(run([pdc]).strip())
        nas_pref = scratch / 'nas-pref'
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-I', TREE / 'radio',
             ROOT / 'scripts/tests/jason-nas-pref-test.c',
             TREE / 'radio/nas.c', TREE / 'radio/qmi_protocol.c', '-o', nas_pref])
        print(run([nas_pref]).strip())
        donor_protocol = scratch / 'donor-protocol'
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-I', TREE / 'radio',
             ROOT / 'scripts/tests/jason-ims-donor-protocol-test.c',
             TREE / 'radio/ims_donor_protocol.c', '-o', donor_protocol])
        print(run([donor_protocol]).strip())
        donor_config = scratch / 'donor-config.mk'
        donor_config.write_text('''SRC_TARGET_DIR := build/target
SRC_TARGET_DEVICE_DIR := build/target/board
TARGET_ARCH := arm
TARGET_PRODUCT := full_jason
TARGET_BUILD_VARIANT := eng
include build/core/node_fns.mk
include build/core/product.mk
$(call import-products,vendor/xiaomi/jason/full_jason.mk)
$(info PACKAGES=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_PACKAGES))
.PHONY: verify
verify:
''')
        for donor_enabled in [None, 'true', 'false']:
            config_args = ['make', '--no-print-directory', '-f', donor_config]
            if donor_enabled is not None:
                config_args.append('JASON_IMS_DONOR=' + donor_enabled)
            config_output = run([*config_args, 'verify'], cwd=aosp)
            packages = next(line.split('=', 1)[1] for line in config_output.splitlines()
                            if line.startswith('PACKAGES='))
            expected = donor_enabled != 'false'
            assert ('JasonMiuiIms' in packages.split()) == expected
        donor_endpoint = scratch / 'donor-endpoint'
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-pthread', '-DHAVE_SYS_SOCKET_H',
             '-DIMSD_STATUS_POLL_MS=50',
             '-I', aosp / 'system/core/include', '-I', TREE / 'radio',
             ROOT / 'scripts/tests/jason-ims-donor-endpoint-test.c',
             TREE / 'radio/ims_donor.c', TREE / 'radio/ims_donor_protocol.c',
             '-o', donor_endpoint])
        print(run([donor_endpoint]).strip())
        callback = scratch / 'callbacks'
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-DRIL_SHLIB',
             '-fsanitize=address,undefined', '-pthread', '-I', aosp / 'hardware/ril/include',
             '-I', TREE / 'radio', ROOT / 'scripts/tests/jason-ril-test.c',
             TREE / 'radio/nas.c', TREE / 'radio/qmi_protocol.c', '-o', callback])
        print(run([callback]).strip())
        stub = scratch / 'cutils'
        stub.mkdir()
        (stub / 'properties.h').write_text('''#define PROPERTY_VALUE_MAX 92
int property_get(const char *, char *, const char *);
int property_set(const char *, const char *);
''')
        android = scratch / 'android'
        android.mkdir()
        (android / 'log.h').write_text('''#include <stdarg.h>
#define ANDROID_LOG_INFO 4
#define ANDROID_LOG_ERROR 6
int __android_log_vprint(int, const char *, const char *, va_list);
int __android_log_print(int, const char *, const char *, ...);
''')
        ipa = scratch / 'ipa'
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-I', scratch, '-I', TREE / 'radio',
             ROOT / 'scripts/tests/jason-ims-ipa-test.c', '-o', ipa])
        print(run([ipa]).strip())
        datad = scratch / 'datad'
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-pthread', '-I', scratch,
             '-I', aosp / 'hardware/ril/include', '-I', TREE / 'radio',
             ROOT / 'scripts/tests/jason-ims-datad-protocol-test.c',
             TREE / 'radio/ims_datad.c', '-o', datad])
        print(run([datad]).strip())
        for name in ['sim', 'sms', 'voice', 'ims', 'imss', 'ims-control', 'wds', 'data-port', 'dcm', 'dcm-runtime', 'rmnet', 'data', 'data-linux']:
            binary = scratch / name
            run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-DRIL_SHLIB',
                 '-fsanitize=address,undefined', '-pthread',
                 '-I', scratch, '-I', aosp / 'hardware/ril/include', '-I', TREE / 'radio',
                 ROOT / ('scripts/tests/jason-' + name + '-test.c'),
                 *([TREE / 'radio/sim.c'] if name == 'sim' else []),
                 *([TREE / 'radio/dcm.c'] if name in ['dcm', 'dcm-runtime'] else []),
                 *([TREE / 'radio/rmnet.c'] if name == 'rmnet' else []),
                 TREE / 'radio/qmi_protocol.c', '-o', binary])
            print(run([binary]).strip())
        # Check against the actual release's public RIL ABI, not a mock header.
        for source in ['ril.c', 'daemon.c', 'voice.c', 'ims.c', 'imss.c', 'ims_control.c', 'ims_probe.c', 'wds.c', 'ims_bearer.c', 'data_port.c', 'dcm.c', 'dcm_runtime.c', 'data.c', 'data_linux.c', 'rmnet.c', 'rmnet_netlink.c', 'rmnet_address.c', 'ims_ipa.c', 'ims_donor.c', 'ims_donor_protocol.c', 'ims_datad.c']:
            run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-DRIL_SHLIB',
                 '-I', scratch, '-I', aosp / 'hardware/ril/include', '-I', TREE / 'radio',
             '-I', aosp / 'system/core/include',
                 '-c', TREE / 'radio' / source, '-o', scratch / (source + '.o')])
        recipe = scratch / 'product.mk'
        recipe.write_text('''SRC_TARGET_DIR := build/target
SRC_TARGET_DEVICE_DIR := build/target/board
TARGET_ARCH := arm
TARGET_PRODUCT := full_jason
TARGET_BUILD_VARIANT := eng
include build/core/node_fns.mk
include build/core/product.mk
$(call import-products,vendor/xiaomi/jason/full_jason.mk)
$(info PACKAGES=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_PACKAGES))
$(info OVERLAYS=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_PACKAGE_OVERLAYS))
$(info COPIES=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_COPY_FILES))
$(info PROPS=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_PROPERTY_OVERRIDES))
$(info DEFAULT_PROPS=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_DEFAULT_PROPERTY_OVERRIDES))
$(info DEFAULTS=$(JASON_BOOT_FRAMEWORK) $(JASON_ENABLE_GRAPHICS) $(JASON_STAGE_GRAPHICS_CANDIDATES) $(JASON_DATA_MODE) $(JASON_AUDIO_SPEAKER) $(JASON_HOME_ENABLED) $(JASON_RADIO_QMI) $(JASON_IMS_QMID) $(JASON_IMS_DATAD) $(JASON_IMS_RTPD) $(JASON_INCLUDE_FBPRESENTD) $(OUT_DIR))
.PHONY: verify
verify:
''')
        env = dict(os.environ)
        for key in ['JASON_RADIO_QMI', 'JASON_IMS_DONOR', 'JASON_IMS_QMID',
                    'JASON_IMS_FRAMEWORK_BEARER', 'JASON_IMS_DATAD', 'JASON_IMS_RTPD', 'JASON_HOME_ENABLED', 'JASON_BOOT_FRAMEWORK',
                    'JASON_DATA_MODE', 'JASON_AUDIO_SPEAKER', 'JASON_ENABLE_GRAPHICS',
                    'JASON_STAGE_GRAPHICS_CANDIDATES', 'JASON_INCLUDE_FBPRESENTD',
                    'JASON_IMS_RTPD_DPL_CONFIG_MODE0', 'OUT_DIR', 'OUT_DIR_COMMON_BASE']:
            env.pop(key, None)
        cases = [
            (None, None, None, None, None, None, None),
            ('false', 'false', 'true', None, None, None, None),
            ('true', None, 'true', 'false', None, None, None),
            ('true', None, 'true', None, 'false', None, None),
            ('true', 'true', 'true', 'true', None, 'true', 'true'),
            ('false', 'false', 'false', 'false', 'false', 'false', 'false'),
        ]
        for radio, donor, home, qmid, bearer, datad, rtpd in cases:
            args = ['make', '--no-print-directory', '-f', recipe]
            if radio is not None:
                args.append('JASON_RADIO_QMI=' + radio)
            if donor is not None:
                args.append('JASON_IMS_DONOR=' + donor)
            if home is not None:
                args.append('JASON_HOME_ENABLED=' + home)
            if qmid is not None:
                args.append('JASON_IMS_QMID=' + qmid)
            if bearer is not None:
                args.append('JASON_IMS_FRAMEWORK_BEARER=' + bearer)
            if datad is not None:
                args.append('JASON_IMS_DATAD=' + datad)
            if rtpd is not None:
                args.append('JASON_IMS_RTPD=' + rtpd)
            args.append('verify')
            output = run(args, cwd=aosp, env=env)
            fields = dict(x.split('=', 1) for x in output.splitlines() if '=' in x)
            if radio is None:
                assert fields['DEFAULTS'].split() == [
                    'true', 'true', 'true', 'userdata', 'true', 'true', 'true', 'true',
                    'true', 'true', 'false', 'out-jason-full-integrated']
            enabled = radio != 'false'
            donor_enabled = donor != 'false'
            assert ('vendor/xiaomi/jason/overlay-radio' in fields['OVERLAYS'].split()) == enabled
            for prop in ('ro.telephony.default_network=9', 'ro.jason.radio.network_modes=true'):
                assert (prop in fields['PROPS'].split()) == enabled
            assert ('jason-qmi-ril' in fields['PACKAGES'].split()) == enabled
            assert ('JasonMiuiIms' in fields['PACKAGES'].split()) == (enabled and donor_enabled)
            assert ('JasonQComQmiPermissions' in fields['PACKAGES'].split()) == (enabled and donor_enabled)
            donor_copies = [x for x in fields['COPIES'].split()
                            if x.endswith(':system/framework/imslibrary.jar') or
                            x.endswith(':system/etc/permissions/ims.xml')]
            assert len(donor_copies) == (2 if enabled and donor_enabled else 0)
            for package in ['Dialer', 'Mms', 'jason-ims-probe', 'jason-ims-bearer', 'jason-ims-dcm']:
                assert (package in fields['PACKAGES'].split()) == enabled
            assert 'rild' not in fields['PACKAGES'].split()
            flags = [x for x in fields['PROPS'].split() if x.startswith('ro.radio.noril=')]
            assert flags == ['ro.radio.noril=' + ('false' if enabled else 'true')]
            donor_props = [x for x in fields['PROPS'].split()
                           if x.startswith('ro.jason.ims.donor=')]
            donor_defaults = [x for x in fields['DEFAULT_PROPS'].split()
                              if x.startswith('ro.jason.ims.donor=')]
            expected_donor = enabled and donor_enabled
            expected_donor_value = 'true' if expected_donor else 'false'
            assert donor_props == ['ro.jason.ims.donor=' + expected_donor_value]
            assert donor_defaults == ['ro.jason.ims.donor=' + expected_donor_value]
            qmid_props = [x for x in fields['PROPS'].split() if x.startswith('ro.jason.ims.qmid=')]
            qmid_defaults = [x for x in fields['DEFAULT_PROPS'].split()
                             if x.startswith('ro.jason.ims.qmid=')]
            qmid_enabled = enabled and donor_enabled and qmid != 'false'
            expected_qmid_value = 'true' if qmid_enabled else 'false'
            assert qmid_props == ['ro.jason.ims.qmid=' + expected_qmid_value]
            assert qmid_defaults == ['ro.jason.ims.qmid=' + expected_qmid_value]
            assert ('jason-qmuxd' in fields['PACKAGES'].split()) == qmid_enabled
            expected_bearer = 'true' if qmid_enabled and bearer == 'true' else 'false'
            for key in ('PROPS', 'DEFAULT_PROPS'):
                bearer_props = [x for x in fields[key].split()
                                if x.startswith('ro.jason.ims.framework_bearer=')]
                assert bearer_props == ['ro.jason.ims.framework_bearer=' + expected_bearer]
            datad_props = [x for x in fields['PROPS'].split() if x.startswith('ro.jason.ims.datad=')]
            datad_defaults = [x for x in fields['DEFAULT_PROPS'].split()
                              if x.startswith('ro.jason.ims.datad=')]
            datad_enabled = enabled and donor_enabled and datad != 'false'
            expected_datad_value = 'true' if datad_enabled else 'false'
            assert datad_props == ['ro.jason.ims.datad=' + expected_datad_value]
            assert datad_defaults == ['ro.jason.ims.datad=' + expected_datad_value]
            rtpd_props = [x for x in fields['PROPS'].split() if x.startswith('ro.jason.ims.rtpd=')]
            rtpd_defaults = [x for x in fields['DEFAULT_PROPS'].split()
                             if x.startswith('ro.jason.ims.rtpd=')]
            rtpd_enabled = datad_enabled and qmid_enabled and rtpd != 'false'
            expected_rtpd_value = 'true' if rtpd_enabled else 'false'
            assert rtpd_props == ['ro.jason.ims.rtpd=' + expected_rtpd_value]
            assert rtpd_defaults == ['ro.jason.ims.rtpd=' + expected_rtpd_value]
            copies = fields['COPIES'].split()
            home_rc = [x for x in copies if x.endswith(':root/init.jason.home.rc')]
            assert len(home_rc) == 1 and ('init.disabled.rc' in home_rc[0]) == (home == 'false')
            radio_rc = [x for x in copies if x.endswith(':root/init.jason.radio.rc')]
            assert len(radio_rc) == 1 and ('init.disabled.rc' in radio_rc[0]) == (not enabled)
            rtpd_rc = [x for x in copies if x.endswith(':root/init.jason.ims-rtpd.rc')]
            assert len(rtpd_rc) == 1 and ('init.rtpd.disabled.rc' in rtpd_rc[0]) == (not rtpd_enabled)
            assert bool([x for x in copies if x.endswith(':system/bin/jason-goodix-home64')]) == (home != 'false')
            assert all((aosp / x.split(':')[0]).is_file() for x in copies)
            destinations = [x.split(':')[1] for x in copies]
            qmid_copies = [x for x in copies if x.startswith('vendor/xiaomi/jason-ims-v5/qmi/')
                           and x.split(':')[1].startswith('system/') ]
            assert len(qmid_copies) == (9 if qmid_enabled else 0)
            rtpd_copies = [x for x in copies if x.startswith('vendor/xiaomi/jason-ims-v5/rtp/')
                            and x.split(':')[1].startswith('system/')]
            assert len(rtpd_copies) == (18 if rtpd_enabled else 0)
            assert len({x.split(':')[1] for x in rtpd_copies}) == len(rtpd_copies)
            vendor_dlopen = [x for x in rtpd_copies
                             if x.split(':')[1].startswith('system/vendor/lib/')]
            assert len(vendor_dlopen) == (4 if rtpd_enabled else 0)
            assert all(x.split(':')[1].startswith('system/vendor/lib/')
                       for x in vendor_dlopen)
            # Existing audio policy destinations deliberately use KitKat's
            # first-source override. Only new Home/radio outputs are scoped here.
            for destination in ['root/init.jason.home.rc', 'root/init.jason.radio.rc',
                                'system/bin/jason-goodix-home64']:
                assert destinations.count(destination) <= 1
        staged = aosp / 'vendor/xiaomi/jason-home'
        manifest = json.loads((staged / 'manifest.json').read_text())
        sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
        assert manifest['source_sha256'] == sha(TREE / 'home/goodix_home.c')
        assert manifest['binary_sha256'] == sha(staged / 'bin/jason-goodix-home64')
        assert manifest['lock_sha256'] == sha(TREE / 'home/stock-20.2.25.json')
        for item in manifest['files']:
            assert sha(staged / item['destination']) == item['sha256']
        donor_mk = (TREE / 'radio/donor/Android.mk').read_text()
        assert 'LOCAL_MODULE_STEM := ims\n' in donor_mk
        assert 'LOCAL_MODULE_STEM := QComQMIPermissions\n' in donor_mk
        assert 'LOCAL_MODULE_STEM := ims.apk' not in donor_mk
        assert 'LOCAL_MODULE_STEM := QComQMIPermissions.apk' not in donor_mk
        radio_init = (TREE / 'radio/init.rc').read_text()
        rtpd_init = (TREE / 'radio/init.rtpd.rc').read_text()
        datad_source = (TREE / 'radio/ims_datad.c').read_text()
        assert 'property_set("sys.jason.ims.datad.ready", "1")' in datad_source
        assert 'on property:sys.jason.ims.datad.ready=1' in rtpd_init
        assert 'start jason-ims-rtpd' in rtpd_init
        assert 'imsdatadaemon' in rtpd_init and 'service imsdatadaemon' not in rtpd_init
        assert 'jason-ims-qmuxd' not in radio_init
        assert 'start jason-ims-qmid' in radio_init
        qmuxd_source = (TREE / 'radio/jason_qmuxd.c').read_text()
        assert 'if (listen(listener, SOMAXCONN) < 0)' in qmuxd_source
        assert qmuxd_source.index('start_qmux_listener(listener)') < qmuxd_source.index(
            'property_set("sys.jason.ims.qmuxd.ready", "1")')
        init_source = (TREE / 'init.rc').read_text()
        assert 'chown system system /sys/power/autosleep' in init_source
        assert 'chown system system /sys/power/state' in init_source
        assert 'chown system system /sys/power/wakeup_count' in init_source
        assert 'chmod 0660 /sys/power/autosleep' in init_source
        assert 'chmod 0660 /sys/power/state' in init_source
        assert 'chmod 0660 /sys/power/wakeup_count' in init_source
        assert 'chown root 3010 /sys/power/wake_lock' in init_source
        assert 'chown root 3010 /sys/power/wake_unlock' in init_source
        assert 'chmod 0660 /sys/power/wake_lock' in init_source
        assert 'chmod 0660 /sys/power/wake_unlock' in init_source
        zygote_init = (aosp / 'frameworks/base/core/java/com/android/internal/os/ZygoteInit.java').read_text()
        assert '"--setgroups=1001,1002,1003,1004,1005,1006,1007,1008,1009,1010,1018,1032,3001,3002,3003,3006,3007,3010"' in zygote_init
        assert 'qmi/bin/qmuxd' not in (TREE / 'radio/product.mk').read_text()
        assert 'JASON_IMS_RTPD=true requires JASON_IMS_QMID=true' in (TREE / 'radio/product.mk').read_text()
        assert 'JASON_IMS_RTPD=true requires JASON_IMS_DATAD=true' in (TREE / 'radio/product.mk').read_text()
        radio_files = [
            'Android.mk', 'apns-conf.xml', 'daemon.c', 'data.c', 'data.h',
            'data_linux.c', 'data_port.c', 'data_port.h', 'dcm.c', 'dcm.h', 'dcm_runtime.c', 'dcm_runtime.h',
            'donor/Android.mk', 'ims-data-sources.json', 'ims.c', 'ims.h',
            'ims_bearer.c', 'ims_control.c', 'ims_control.h', 'ims_dcm.c', 'ims_datad.c', 'ims_datad.h',
            'ims_donor.c', 'ims_donor_protocol.c', 'ims_donor_protocol.h',
            'ims_ipa.c', 'ims_ipa.h', 'ims_probe.c', 'imss.c', 'imss.h', 'nas.c', 'nas.h', 'pdc.c', 'pdc.h',
            'init.disabled.rc', 'init.rc', 'jason_qmuxd.c', 'product.mk', 'qmi.h',
            'qmi_protocol.c', 'qmi_transport.c', 'ril.c', 'rmnet.c',
            'rmnet.h', 'rmnet_address.c', 'rmnet_netlink.c', 'sim.c',
            'sim.h', 'sms.c', 'sms.h', 'voice.c', 'voice.h', 'wds.c', 'wds.h'
        ]
        for script in ['overlay-radio/packages/services/Telephony/res/values/config.xml',
                       'init.rc', 'home/launch.sh', 'radio/init.rc', 'radio/init.rtpd.rc', 'radio/init.rtpd.disabled.rc', 'home/init.rc',
                       *['radio/' + name for name in radio_files]]:
            if (aosp / 'vendor/xiaomi/jason' / script).read_bytes() != (TREE / script).read_bytes():
                raise AssertionError(f"AOSP Jason tree is out of sync: {script}")
        print('PASS actual KitKat RIL headers, Home/radio/QMID/IMS bearer product switches, unique properties/destinations, no legacy qmuxd on sdm and pinned companion source/binary/library readback')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--aosp', type=Path, required=True)
    main(p.parse_args().aosp.resolve())
