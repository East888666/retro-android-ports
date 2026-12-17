#!/usr/bin/env python3
"""Host-only KitKat WLAN source/config tests; never builds Android or uses ADB."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TREE = ROOT / 'devices/jason/kitkat'


def run(args, **kwargs):
    return subprocess.run(list(map(str, args)), check=True, capture_output=True, text=True, **kwargs)


def test_loader(aosp, temp):
    source = (aosp / 'hardware/libhardware_legacy/wifi/wifi.c').read_text()
    begin = source.index('int wifi_load_driver()')
    end = source.index('\nint wifi_unload_driver()', begin)
    fixture = r'''
#include <assert.h>
#include <errno.h>
#include <string.h>
#define WIFI_DRIVER_MODULE_PATH 1
#define PROPERTY_VALUE_MAX 92
#define ALOGE(...) ((void)0)
static const char *DRIVER_PROP_NAME="wlan.driver.status";
static const char *DRIVER_MODULE_PATH="/system/lib/modules/qca_cld3_wlan.ko";
static const char *DRIVER_MODULE_ARG="", *FIRMWARE_LOADER="jason-wifi-ready";
static char state[92];
static int scenario, inserts, loads, unloads, gets;
static int property_set(const char *key, const char *value) {
    if (!strcmp(key, DRIVER_PROP_NAME)) strcpy(state,value);
    else { assert(!strcmp(key,"ctl.start")); assert(!strcmp(value,FIRMWARE_LOADER)); ++loads; }
    return 0;
}
static int property_get(const char *key, char *value, const char *def) {
    (void)def; assert(!strcmp(key,DRIVER_PROP_NAME)); ++gets;
    if (scenario==0) strcpy(state,"ok");
    if (scenario==1) strcpy(state,"failed");
    strcpy(value,state); return strlen(value);
}
static int is_wifi_driver_loaded(void) { return scenario==3; }
static int insmod(const char *path, const char *args) {
    (void)args; ++inserts; assert(!strcmp(path,DRIVER_MODULE_PATH));
    assert(!strcmp(state,"loading")); errno=ENOEXEC; return scenario==2 ? -1 : 0;
}
static int wifi_unload_driver(void) { ++unloads; return 0; }
static void sched_yield(void) {}
static void usleep(int value) { (void)value; }
'''
    fixture += source[begin:end]
    fixture += r'''
int main(void) {
    for(scenario=0;scenario<5;++scenario) {
        inserts=loads=unloads=gets=0;
        strcpy(state,scenario==3 ? "ok" : "failed");
        int result=wifi_load_driver();
        if(scenario==0) assert(!result && inserts==1 && loads==1 && gets==1);
        if(scenario==1) assert(result==-1 && unloads==1 && gets==1 && !strcmp(state,"failed"));
        if(scenario==2) assert(result==-1 && !loads && !gets && !strcmp(state,"failed"));
        if(scenario==3) assert(!result && !inserts && !loads && !gets);
        if(scenario==4) assert(result==-1 && gets==100 && unloads==1 && !strcmp(state,"timeout"));
    }
    return 0;
}
'''
    (temp / 'loader.c').write_text(fixture)
    run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', temp / 'loader.c', '-o', temp / 'loader'])
    run([temp / 'loader'])


def test_ready(temp):
    original = (TREE / 'wifi/ready.sh').read_text()
    run(['sh', '-n', TREE / 'wifi/ready.sh'])
    bin_dir = temp / 'bin'
    bin_dir.mkdir()
    for name, contents in {
        'setprop': '#!/bin/sh\nprintf "%s=%s\\n" "$1" "$2" >> "$RESULT"\n',
        'sleep': '#!/bin/sh\necho sleep >> "$SLEEPS"\n',
    }.items():
        p = bin_dir / name
        p.write_text(contents)
        p.chmod(0o755)
    module, interface = temp / 'module', temp / 'wlan0'
    script = original.replace('/sys/module/wlan', str(module)).replace(
        '/sys/class/net/wlan0', str(interface)).replace('/dev/kmsg', str(temp / 'kmsg'))
    (temp / 'ready.sh').write_text(script)
    for present, expected in [(False, 'failed'), (True, 'ok')]:
        if present:
            module.mkdir()
            interface.mkdir()
        result_file = temp / ('status-' + expected)
        sleeps = temp / ('sleeps-' + expected)
        env = dict(os.environ, PATH=str(bin_dir) + ':' + os.environ['PATH'],
                   RESULT=str(result_file), SLEEPS=str(sleeps))
        p = subprocess.run(['sh', str(temp / 'ready.sh')], env=env, timeout=5)
        assert p.returncode == (0 if present else 1)
        assert result_file.read_text().strip() == 'wlan.driver.status=' + expected
        if not present:
            assert len(sleeps.read_text().splitlines()) == 15
            assert 'wlan0 did not appear' in (temp / 'kmsg').read_text()


def test_product(aosp, temp):
    makefile = '''SRC_TARGET_DIR := build/target
SRC_TARGET_DEVICE_DIR := build/target/board
TARGET_ARCH := arm
TARGET_BUILD_VARIANT := eng
include build/core/node_fns.mk
include build/core/product.mk
$(call import-products,vendor/xiaomi/jason/full_jason.mk)
include vendor/xiaomi/jason/BoardConfig.mk
$(info PACKAGES=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_PACKAGES))
$(info COPIES=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_COPY_FILES))
$(info OVERLAYS=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_PACKAGE_OVERLAYS))
$(info WLAN=$(BOARD_WLAN_DEVICE) $(WPA_SUPPLICANT_VERSION) $(BOARD_WPA_SUPPLICANT_DRIVER) $(BOARD_WPA_SUPPLICANT_PRIVATE_LIB) $(WIFI_DRIVER_MODULE_NAME) $(WIFI_FIRMWARE_LOADER) $(BOARD_HOSTAPD_PRIVATE_LIB))
$(info WLAN_FW_PATHS=$(WIFI_DRIVER_FW_PATH_STA) $(WIFI_DRIVER_FW_PATH_AP) $(WIFI_DRIVER_FW_PATH_P2P))
.PHONY: verify
verify:
'''
    (temp / 'product.mk').write_text(makefile)
    for mode in ('true', 'false'):
        result = run(['make', '--no-print-directory', '-f', temp / 'product.mk',
                      'JASON_BOOT_FRAMEWORK=' + mode, 'verify'], cwd=aosp)
        data = dict(line.split('=', 1) for line in result.stdout.splitlines() if '=' in line)
        copies = data['COPIES'].split()
        assert all((aosp / f.split(':')[0]).is_file() for f in copies)
        assert data['OVERLAYS'].split().count('frameworks/webview/chromium/overlay') == 1
        # full_base already selects the generated configuration module. Copying
        # a second source to its destination would cause duplicate build rules.
        assert not any(f.endswith(':system/etc/wifi/wpa_supplicant.conf') for f in copies)
        assert ('wpa_supplicant.conf' in data['PACKAGES'].split()) == (mode == 'true')
        assert any(f.endswith(':system/lib/modules/qca_cld3_wlan.ko') for f in copies) == (mode == 'true')
        assert data['WLAN'].split() == ['qcwcn', 'VER_0_8_X', 'NL80211', 'lib_driver_cmd_qcwcn', 'wlan', 'jason-wifi-ready', 'lib_driver_cmd_qcwcn']
        assert [v.strip(chr(34)) for v in data['WLAN_FW_PATHS'].split()] == ['sta', 'ap', 'p2p']
        print('PASS actual AOSP product import mode=' + mode + ', source paths and WLAN board settings')
    rc = (TREE / 'init.jason.wifi.rc').read_text()
    service = next(l for l in rc.splitlines() if l.startswith('service wpa_supplicant '))
    args = shlex.split(service)
    assert args[args.index('-O') + 1] == 'DIR=/data/misc/wifi/interfaces GROUP=wifi'
    assert '-g/data/system/wpa_supplicant/wlan0' in args and '-Gwifi' in args
    assert '-g/data/misc/wifi/sockets/wlan0' not in args
    assert 'mkdir /data/misc/wifi/interfaces 0770 wifi wifi' in rc
    trigger = rc.split('on property:wlan.driver.status=loading\n', 1)[1].split('\n\n', 1)[0]
    assert trigger.strip() == 'setprop sys.jason.periph.enable 1'
    assert 'mount vfat /dev/block/platform/soc/by-name/modem /firmware ro nosuid nodev noexec' in rc
    assert not any(l.strip().startswith('mount ') and '/persist' in l for l in rc.splitlines())
    assert not any('android.hardware.wifi.direct.xml' in f for f in copies)
    assert 'WIFI_DRIVER_SOCKET_IFACE := wlan0' in (aosp / 'hardware/qcom/wlan/qcwcn/config/Android.mk').read_text()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--aosp', type=Path, required=True)
    aosp = p.parse_args().aosp.resolve()
    with tempfile.TemporaryDirectory(prefix='jason-wifi-source-test-') as temp:
        temp = Path(temp)
        test_loader(aosp, temp)
        test_ready(temp)
        test_product(aosp, temp)
    print('PASS actual wifi_load_driver body: ready/failure/stale-status retry/insmod error/timeout; '
          'ready.sh success/failure fixtures; STA control socket and read-only firmware configuration')


if __name__ == '__main__':
    main()
