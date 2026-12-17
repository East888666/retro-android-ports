#!/usr/bin/env python3
"""Host-only Jason /data gate and product parsing; no build, ADB or mounts."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
TREE = ROOT / 'devices/jason/kitkat'


def run(args, **kwargs):
    return subprocess.run(list(map(str, args)), check=True, capture_output=True,
                          text=True, **kwargs)


def test_gate(temp):
    original = (TREE / 'storage/data-ready.sh').read_text()
    run(['sh', '-n', TREE / 'storage/data-ready.sh'])
    mounts, kmsg, result = (temp / n for n in ('mounts', 'kmsg', 'properties'))
    script = (original.replace('/proc/mounts', str(mounts)).replace('/dev/kmsg', str(kmsg))
              .replace('/system/bin/jason-rtc-restore', 'jason-rtc-restore'))
    script_path = temp / 'data-ready.sh'
    script_path.write_text(script)
    bin_dir = temp / 'bin'
    bin_dir.mkdir()
    setter = bin_dir / 'setprop'
    setter.write_text('#!/bin/sh\nprintf "%s=%s\\n" "$1" "$2" >> "$RESULT"\n'
                      '[ "$2" != 1 ] || [ "$FAIL_READY" != 1 ]\n')
    setter.chmod(0o755)
    restore = bin_dir / 'jason-rtc-restore'
    restore.write_text('#!/bin/sh\necho restore >> "$ORDER"\nexit "${FAIL_RESTORE:-0}"\n')
    restore.chmod(0o755)
    setter.write_text(setter.read_text().replace('printf ', 'echo ready >> "$ORDER"\nprintf ', 1))
    order = temp / 'order'
    cases = [
        ('alias', 'userdata', '/dev/block/platform/soc/by-name/userdata /data ext4 rw,nosuid,nodev 0 0\n', True),
        ('canonical', 'userdata', '/dev/block/mmcblk0p70 /data ext4 rw,noatime 0 0\n', True),
        ('ram', 'tmpfs', 'tmpfs /data tmpfs rw,nosuid,nodev 0 0\n', True),
        ('missing', 'userdata', 'rootfs / rootfs rw 0 0\n', False),
        ('wrong-device', 'userdata', '/dev/block/mmcblk0p69 /data ext4 rw 0 0\n', False),
        ('read-only', 'userdata', '/dev/block/mmcblk0p70 /data ext4 ro 0 0\n', False),
        ('wrong-mode', 'userdata', 'tmpfs /data tmpfs rw 0 0\n', False),
        ('rootfs-dir', 'userdata', 'rootfs /data rootfs rw 0 0\n', False),
        ('invalid', 'invalid', 'tmpfs /data tmpfs rw 0 0\n', False),
        ('stacked', 'userdata', '/dev/block/mmcblk0p70 /data ext4 rw 0 0\ntmpfs /data tmpfs rw 0 0\n', False),
    ]
    for name, mode, content, success in cases:
        mounts.write_text(content)
        result.unlink(missing_ok=True)
        order.unlink(missing_ok=True)
        env = dict(os.environ, PATH=str(bin_dir) + ':' + os.environ['PATH'],
                   RESULT=str(result), FAIL_READY='0', ORDER=str(order), FAIL_RESTORE='0')
        p = subprocess.run(['sh', script_path, mode], env=env, timeout=5)
        assert p.returncode == (0 if success else 1), name
        assert result.read_text().strip() == 'sys.jason.data.ready=' + ('1' if success else 'failed'), name
        assert order.read_text().splitlines() == (['restore', 'ready'] if success else ['ready']), name
    mounts.write_text('/dev/block/mmcblk0p70 /data ext4 rw 0 0\n')
    env['FAIL_RESTORE'] = '1'
    p = subprocess.run(['sh', script_path, 'userdata'], env=env, timeout=5)
    assert p.returncode == 0, 'RTC failure must not prevent framework boot'
    env['FAIL_RESTORE'] = '0'
    env['FAIL_READY'] = '1'
    result.unlink()
    p = subprocess.run(['sh', script_path, 'userdata'], env=env, timeout=5)
    assert p.returncode == 1
    assert result.read_text().splitlines()[-1] == 'sys.jason.data.ready=failed'
    print('PASS writable /data gate: disk/RAM, missing/RO/wrong/stacked mount and property failure')


def test_sources(aosp):
    rc = (TREE / 'init.rc').read_text()
    assert 'import /init.jason.storage.rc' in rc
    assert 'export EMULATED_STORAGE_SOURCE /mnt/shell/emulated' in rc
    assert 'export EMULATED_STORAGE_TARGET /storage/emulated' in rc
    assert 'mkdir /data/media 0770 media_rw media_rw' in rc
    assert 'mount tmpfs tmpfs /data ' not in rc
    boot = rc.split('\non boot\n', 1)[1].split('\non property:', 1)[0]
    assert 'start adbd' in boot and 'start jason-data-ready' in boot
    assert 'class_start ' not in boot
    gated = rc.split('on property:sys.jason.data.ready=1\n', 1)[1].split('\non ', 1)[0]
    for cls in ('core', 'main', 'late_start'):
        assert 'class_start ' + cls in gated
    sdcard = next(x for x in rc.splitlines() if x.startswith('service sdcard '))
    assert shlex.split(sdcard)[2:] == ['/system/bin/sdcard', '-u', '1023', '-g', '1023', '-l', '/data/media', '/mnt/shell/emulated']
    disk = (TREE / 'init.jason.storage.userdata.rc').read_text()
    assert 'mount ext4 /dev/block/platform/soc/by-name/userdata /data nosuid nodev noatime wait' in disk
    for line in disk.splitlines():
        if not line.lstrip().startswith('#'):
            assert not any(word in line for word in ('format', 'fsck', 'resize', 'forceencrypt'))
    xml = ET.parse(TREE / 'overlay/frameworks/base/core/res/res/xml/storage_list.xml').getroot()
    volumes = xml.findall('storage')
    assert len(volumes) == 1
    ns = '{http://schemas.android.com/apk/res/android}'
    assert volumes[0].get(ns + 'emulated') == 'true'
    assert volumes[0].get(ns + 'mountPoint') is None
    navigation = ET.parse(TREE / 'overlay/frameworks/base/core/res/res/values/config.xml').getroot()
    assert navigation.find("bool[@name='config_showNavigationBar']").text == 'false'
    assert 'device.internal = 1' in (TREE / 'keylayout/uinput-goodix.idc').read_text()
    wifi = (TREE / 'init.jason.wifi.rc').read_text()
    early = wifi.split('on early-boot\n', 1)[1].split('\non ', 1)[0]
    assert 'write /sys/kernel/boot_adsp/boot 1' in early
    assert 'write /sys/kernel/boot_cdsp/boot 1' in early
    assert 'action_for_each_trigger("early-boot", action_add_queue_tail)' in (aosp / 'system/core/init/init.c').read_text()
    print('PASS framework mount gate, emulated storage, no-format disk init and stock DSP event ordering')


def test_product(aosp, temp):
    makefile = '''SRC_TARGET_DIR := build/target
SRC_TARGET_DEVICE_DIR := build/target/board
TARGET_ARCH := arm
TARGET_BUILD_VARIANT := eng
include build/core/node_fns.mk
include build/core/product.mk
$(call import-products,vendor/xiaomi/jason/full_jason.mk)
$(info PACKAGES=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_PACKAGES))
$(info COPIES=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_COPY_FILES))
$(info OVERLAYS=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_PACKAGE_OVERLAYS))
.PHONY: verify
verify:
'''
    path = temp / 'product.mk'
    path.write_text(makefile)
    env = dict(os.environ)
    for key in ('JASON_AUDIO_SPEAKER', 'JASON_DATA_MODE', 'JASON_BOOT_FRAMEWORK'):
        env.pop(key, None)
    for framework, mode in [('true', None), ('true', 'tmpfs'), ('false', None)]:
        args = ['make', '--no-print-directory', '-f', path, 'JASON_BOOT_FRAMEWORK=' + framework]
        if mode:
            args.append('JASON_DATA_MODE=' + mode)
        p = run(args + ['verify'], cwd=aosp, env=env)
        data = dict(x.split('=', 1) for x in p.stdout.splitlines() if '=' in x)
        copies = data['COPIES'].split()
        assert all((aosp / x.split(':')[0]).is_file() for x in copies)
        storage = [x for x in copies if x.endswith(':root/init.jason.storage.rc')]
        overlays = data['OVERLAYS'].split()
        assert overlays.count('frameworks/webview/chromium/overlay') == 1
        if framework == 'true':
            chosen = mode or 'userdata'
            assert storage == ['vendor/xiaomi/jason/init.jason.storage.' + chosen + '.rc:root/init.jason.storage.rc']
            assert 'sdcard' in data['PACKAGES'].split()
            assert 'audio.primary.qcom' in data['PACKAGES'].split()
            policies = [x for x in copies if x.endswith(':system/etc/audio_policy.conf')]
            assert policies[0] == 'vendor/xiaomi/jason/audio/audio_policy.conf:system/etc/audio_policy.conf'
            assert overlays[0] == 'vendor/xiaomi/jason/overlay'
        else:
            assert not storage and 'vendor/xiaomi/jason/overlay' not in overlays
        print('PASS actual product import: framework=' + framework + ', data=' + str(mode or 'default'))
    p = subprocess.run(['make', '--no-print-directory', '-f', path,
                        'JASON_BOOT_FRAMEWORK=true', 'JASON_DATA_MODE=invalid', 'verify'],
                       cwd=aosp, capture_output=True, text=True, env=env)
    assert p.returncode and 'JASON_DATA_MODE must be userdata or tmpfs' in p.stderr


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aosp', type=Path, required=True)
    aosp = parser.parse_args().aosp.resolve()
    with tempfile.TemporaryDirectory(prefix='jason-storage-test-') as temp:
        temp = Path(temp)
        test_gate(temp)
        test_sources(aosp)
        test_product(aosp, temp)


if __name__ == '__main__':
    main()
