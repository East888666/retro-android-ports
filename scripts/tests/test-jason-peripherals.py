#!/usr/bin/env python3
"""Host-only peripheral checks; no Android build, ADB, real mounts or daemons."""
import argparse
import importlib.util
import json
import os
import re
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TREE = ROOT / 'devices/jason/kitkat'


def run(args, **kwargs):
    return subprocess.run(list(map(str, args)), check=True, capture_output=True,
                          text=True, **kwargs)


def native(aosp, temp):
    source = TREE / 'peripherals'
    run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
         '-fsanitize=undefined', '-I' + str(source),
         ROOT / 'scripts/tests/jason-peripheral-parser-test.c', source / 'ipc.c',
         '-o', temp / 'parsers'])
    print(run([temp / 'parsers']).stdout.strip())
    # Use this checkout's actual patched UAPI: a modern host Binder header
    # hides its pid_t/uid_t prerequisite and missed the target build failure.
    (temp / 'linux').mkdir()
    (temp / 'linux/binder.h').symlink_to(
        aosp / 'bionic/libc/kernel/common/linux/binder.h')
    # Only supply ioctl spellings missing from host Linux headers. Do not
    # include sys/types.h here: each device wrapper must provide its types.
    compat = temp / 'binder-ioctl-compat.h'
    compat.write_text('#include <linux/ioctl.h>\n'
                      '#ifndef _IOR_BAD\n#define _IOR_BAD(t,n,s) _IOR(t,n,s)\n#endif\n'
                      '#ifndef _IOW_BAD\n#define _IOW_BAD(t,n,s) _IOW(t,n,s)\n#endif\n'
                      '#ifndef _IOWR_BAD\n#define _IOWR_BAD(t,n,s) _IOWR(t,n,s)\n#endif\n')
    includes = ['-include', str(compat), '-I' + str(temp),
                '-I' + str(aosp / 'system/core/include'),
                '-I' + str(aosp / 'frameworks/native/cmds/servicemanager')]
    run(['gcc', '-std=gnu99', '-fsyntax-only'] + includes
        + [source / name for name in ['check.c', 'vnd_manager.c', 'vnd_binder.c']])
    # Removing the fix must reproduce the reported diagnostics, otherwise
    # this host/header combination no longer exercises that prerequisite.
    manager = (source / 'vnd_manager.c').read_text()
    assert '#include <sys/types.h>\n' in manager
    missing_types = temp / 'vnd_manager_missing_types.c'
    missing_types.write_text(manager.replace('#include <sys/types.h>\n', '', 1))
    failure = subprocess.run(['gcc', '-std=gnu99', '-fsyntax-only'] + includes
                             + [str(missing_types)], capture_output=True, text=True)
    assert failure.returncode and 'unknown type name' in failure.stderr, failure.stderr
    assert 'pid_t' in failure.stderr and 'uid_t' in failure.stderr, failure.stderr
    print('PASS actual Binder UAPI syntax and missing sys/types.h regression')
    # A host syntax check missed 4 bytes of padding after BC_TRANSACTION.
    # Capture bytes from the real transport, and prove the old layout fails.
    (temp / 'cutils').mkdir()
    (temp / 'cutils/log.h').write_text('#define ALOGE(...) ((void)0)\n')
    binder = aosp / 'frameworks/native/cmds/servicemanager/binder.c'
    wire_test = ROOT / 'scripts/tests/jason-binder-wire-test.c'
    def wire(source_path, output):
        run(['gcc', '-std=gnu99', '-w', '-include', compat,
             '-I' + str(temp),
             '-I' + str(binder.parent),
             '-DJASON_BINDER_SOURCE="' + str(source_path) + '"',
             wire_test, '-o', output])
    wire(binder, temp / 'binder-wire')
    print(run([temp / 'binder-wire']).stdout.strip())
    fixed = binder.read_text()
    assert '} __attribute__((packed)) writebuf;' in fixed
    old = temp / 'binder-call-unpacked.c'
    old.write_text(fixed.replace('} __attribute__((packed)) writebuf;',
                                 '} writebuf;', 1))
    wire(old, temp / 'binder-wire-old')
    failure = subprocess.run([str(temp / 'binder-wire-old')],
                             capture_output=True, text=True)
    assert failure.returncode != 0 and 'write_size' in failure.stderr, failure.stderr
    print('PASS unpatched Binder wire layout reproduces the regression')
    run(['gcc', '-std=gnu99', '-DHAVE_ANDROID_OS', '-Wall', '-Wextra', '-Werror', '-fsyntax-only']
        + includes + [source / 'logd_bridge.c', source / 'cnss_launch.c'])
    run(['gcc', '-std=gnu99', '-DHAVE_ANDROID_OS', '-DJASON_PM_SERVICE',
         '-Wall', '-Wextra', '-Werror', '-fsyntax-only']
        + includes + [source / 'cnss_launch.c'])
    print('PASS native host syntax (not ARM32 linking)')


def property_permissions(aosp, temp):
    # Execute the real check_perms body with deterministic MAC/UID stubs.
    source = (aosp / 'system/core/init/property_service.c').read_text()
    start = source.index('static int check_perms(')
    end = source.index('\nint __property_get(', start)
    body = source[start:end]
    fixture = r'''
#include <assert.h>
#include <string.h>
#define AID_SYSTEM 1000
#define AID_BLUETOOTH 1002
static unsigned multiuser_get_app_id(unsigned uid) { return uid % 100000; }
static int mac_allowed = 1;
static int check_mac_perms(const char *name, char *sctx) {
    (void)name; (void)sctx; return mac_allowed;
}
static const struct { const char *prefix; unsigned uid, gid; } property_perms[] = {
    { "sys.", AID_SYSTEM, 0 }, { 0, 0, 0 }
};
'''
    fixture += body + r'''
int main(void) {
    const char *key = "vendor.peripheral.modem.state";
    assert(check_perms(key, 1000, 1000, 0));
    assert(!check_perms(key, 1001, 1000, 0));
    assert(!check_perms(key, 101000, 1000, 0));
    assert(!check_perms("vendor.peripheral.modem.states", 1000, 1000, 0));
    assert(!check_perms("vendor.unrelated", 1000, 1000, 0));
    assert(!check_perms("ro.vendor.peripheral.modem.state", 1000, 1000, 0));
    mac_allowed = 0;
    assert(!check_perms(key, 1000, 1000, 0));
    return 0;
}
'''
    path = temp / 'property-permissions.c'
    path.write_text(fixture)
    run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', path,
         '-o', temp / 'property-permissions'])
    run([temp / 'property-permissions'])
    print('PASS exact PM property: system UID only, MAC retained, no vendor/ro/multiuser grant')


# This controller is invoked ONLY inside an isolated temporary directory.
# No real mount/chown/service/property operations are permitted by the test.
CONTROLLER = r'''
import json,os,pathlib,subprocess,sys
r=pathlib.Path(os.environ['FIXTURE_ROOT']);state=r/'state.json'
s=json.loads(state.read_text());name=pathlib.Path(sys.argv[0]).name;args=sys.argv[1:]
def save():state.write_text(json.dumps(s))
if name=='getprop':
 key=args[0]
 if key=='sys.jason.periph.enable':
  s['enable_reads']=s.get('enable_reads',0)+1
  print('0' if s.get('voted') and s['case']!='lost' else ('0' if s['case']=='disabled' else '1'))
 elif key=='sys.jason.ipc.ready':print('1' if s.get('ipc_ready') else '')
 elif key=='sys.jason.data.ready':print('1')
 elif key.startswith('init.svc.'):print('running' if key[9:] in s['started'] or key=='init.svc.jason-logbridge' else 'stopped')
 else:print('')
 save()
elif name=='setprop':
 key,value=args
 s['events'].append([key,value])
 if key=='ctl.start':s['started'].append(value)
 if key=='sys.jason.ipc.ready':s['ipc_ready']=value=='1'
 if key=='sys.jason.periph.state' and value=='voted':s['voted']=True
 save()
elif name=='irsc_util':
 assert args==['irsc_util',str(r/'system/etc/jason/sec_config')],args
 assert not s['started'],s
 s['security_runs']=s.get('security_runs',0)+1;save()
 sys.exit(s['case']=='security')
elif name=='jason-peripheral-check':
 mode=args[0];s['checks'].append(mode);save()
 if mode=='--paths':sys.exit(s['case']=='paths')
 if mode=='--storage':
  sys.exit(s['case']=='storage' or (s['case']=='lost' and s['checks'].count(mode)>=3))
 if mode=='--manager':sys.exit(s['case']=='manager')
 sys.exit(2)
elif name=='mount':
 source,target=args[-2:];s['mounts'].append(args)
 target=str(pathlib.Path(target).resolve())
 assert source.startswith(str(r)) or source=='debugfs'
 assert target.startswith(str(r))
 if target==str(r/'mnt/vendor/persist'):
  entry=f'{source} {target} ext4 rw,nosuid,nodev 0 0\n'
 elif target==str(r/'system/vendor/firmware/image'):
  entry=f'{r}/dev/block/platform/soc/by-name/modem {target} vfat ro 0 0\n'
 elif target==str(r/'system/vendor/rfs'):
  pathlib.Path(target).rmdir();pathlib.Path(target).symlink_to(source)
  entry=f'tmpfs {target} tmpfs rw 0 0\n'
 elif target==str(r/'sys/kernel/debug'):
  entry=f'debugfs {target} debugfs rw 0 0\n'
 else:raise ValueError(args)
 with (r/'proc/mounts').open('a') as f:f.write(entry.replace('\\n','\n'))
 save()
elif name=='chmod':
 mode,*targets=args
 for target in targets:
  assert target.startswith(str(r)+'/')
  os.chmod(target,int(mode,8))
elif name=='chown':
 owner,target=args
 assert target.startswith(str(r)+'/')
 s.setdefault('owners',[]).append([owner,target]);save()
elif name=='sleep':pass
else:raise ValueError(name)
'''


def supervisor(temp):
    original = (TREE / 'peripherals/supervisor.sh').read_text()
    run(['sh', '-n', TREE / 'peripherals/supervisor.sh'])
    run(['sh', '-n', TREE / 'peripherals/launch.sh'])
    for case in ['disabled', 'security-config', 'security', 'paths', 'firmware',
                 'persist', 'storage', 'manager', 'ok', 'security-ready', 'lost']:
        r = temp / ('gate-' + case)
        for p in ['system/bin', 'system/xbin', 'system/etc/jason', 'dev/block/platform/soc',
                  'proc', 'firmware/image', 'system/vendor/firmware/image', 'system/vendor/rfs',
                  'sys/kernel/debug/msm_ipc_router', 'mnt/vendor/persist']:
            (r / p).mkdir(parents=True, exist_ok=True)
        # Match init.rc: the kernel reports canonical /system/vendor mount
        # targets even when mount(2) was called through the /vendor alias.
        (r / 'vendor').symlink_to(r / 'system/vendor', target_is_directory=True)
        (r / 'mnt/vendor').chmod(0o700)
        text = original
        layout = (TREE / 'peripherals/rfs-layout.tsv').read_text()
        # Map *every* absolute Android path to the fixture root before execution.
        pattern = r'''(?<![A-Za-z0-9_./@])/(?:system|dev|proc|firmware|vendor|sys|mnt|data)(?=/|[:\s"']|$)'''
        text = re.sub(pattern, lambda m: str(r) + m[0], text)
        layout = re.sub(pattern, lambda m: str(r) + m[0], layout)
        # Host utilities are used only for file operations inside this fixture.
        text = text.replace('PATH=' + str(r) + '/system/bin:' + str(r) + '/system/xbin',
                            'PATH=' + str(r) + '/system/bin:/usr/bin:/bin')
        (r / 'supervisor.sh').write_text(text)
        (r / 'system/etc/jason/rfs-layout.tsv').write_text(layout)
        (r / 'system/bin/sh').symlink_to('/bin/sh')
        (r / 'system/etc/jason/peripheral-launch.sh').write_text(
            'exec ' + shlex.quote(str(r / 'system/bin/irsc_util')) + ' "$@"\n')
        if case != 'security-config':
            (r / 'system/etc/jason/sec_config').write_text('43:4294967295:1000:3004\n')
        for name in ['modemr.jsn', 'modemuw.jsn']:
            (r / 'firmware/image' / name).write_text('{}')
        (r / 'sys/kernel/debug/msm_ipc_router/dump_servers').write_text('fixture')
        mounts = '{} {} vfat ro 0 0\n'.format(r / 'dev/block/platform/soc/by-name/modem', r / 'firmware')
        if case == 'firmware':
            mounts = mounts.replace(' vfat ro ', ' vfat rw ')
        if case == 'persist':
            mounts += 'tmpfs {} tmpfs rw 0 0\n'.format(r / 'mnt/vendor/persist')
        (r / 'proc/mounts').write_text(mounts)
        state = dict(case=case, started=[], events=[], checks=[], mounts=[],
                     ipc_ready=case == 'security-ready')
        (r / 'state.json').write_text(json.dumps(state))
        for name in ['getprop', 'setprop', 'irsc_util', 'jason-peripheral-check',
                     'mount', 'chmod', 'chown', 'sleep']:
            p = r / 'system/bin' / name
            p.write_text('#!/usr/bin/python3\n' + CONTROLLER)
            p.chmod(0o755)
        env = dict(os.environ, FIXTURE_ROOT=str(r))
        result = subprocess.run(['/bin/sh', str(r / 'supervisor.sh')], env=env,
                                capture_output=True, text=True, timeout=20, umask=0o077)
        s = json.loads((r / 'state.json').read_text())
        if case in ['ok', 'security-ready', 'lost']:
            assert s['started'] == ['jason-rmt', 'jason-tftp', 'jason-pdmapper',
                                    'jason-vndmgr', 'jason-pmmgr', 'jason-pmproxy', 'jason-cnss'], (case, s, result.stderr)
        else:
            assert 'jason-cnss' not in s['started'] and 'jason-pmproxy' not in s['started'], (case, s)
        assert result.returncode == (0 if case in ['ok', 'security-ready'] else 1), (case, s, result.stderr)
        if case in ['disabled', 'security-config', 'security', 'paths', 'firmware', 'persist']:
            assert not s['started'], (case, s)
        if case in ['disabled', 'security-config', 'security-ready']:
            assert not s.get('security_runs'), (case, s)
        else:
            assert s['security_runs'] == 1, (case, s)
        if case == 'security':
            assert ['sys.jason.periph.error', 'ipc-security-init'] in s['events']
        if case == 'lost':
            assert ['sys.jason.periph.error', 'peripheral-registration-lost'] in s['events']
        if case == 'ok':
            assert ['sys.jason.periph.state', 'voted'] in s['events']
            for path, mode in [('mnt/vendor', 0o755), ('data/vendor', 0o711),
                               ('data/vendor/tombstones', 0o711),
                               ('data/vendor/tombstones/rfs', 0o770),
                               ('dev/jason-rfs', 0o755)]:
                assert (r / path).stat().st_mode & 0o777 == mode, path
            assert ['2903:2903', str(r / 'data/vendor/tombstones/rfs')] in s['owners']
            print('PASS canonical vendor bind targets and init-umask RFS access fixture')
        print('PASS opt-in supervisor fixture=' + case)


def product(aosp, temp):
    makefile = '''SRC_TARGET_DIR := build/target
SRC_TARGET_DEVICE_DIR := build/target/board
TARGET_ARCH := arm
TARGET_BUILD_VARIANT := eng
include build/core/node_fns.mk
include build/core/product.mk
$(call import-products,vendor/xiaomi/jason/full_jason.mk)
$(info PACKAGES=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_PACKAGES))
$(info COPIES=$(PRODUCTS.vendor/xiaomi/jason/full_jason.mk.PRODUCT_COPY_FILES))
.PHONY: verify
verify:
'''
    path = temp / 'product.mk'
    path.write_text(makefile)
    for mode in ['true', 'false']:
        p = run(['make', '--no-print-directory', '-f', path, 'JASON_BOOT_FRAMEWORK=' + mode, 'verify'], cwd=aosp)
        data = dict(x.split('=', 1) for x in p.stdout.splitlines() if '=' in x)
        copies = data['COPIES'].split()
        assert all((aosp / x.split(':')[0]).is_file() for x in copies)
        assert ('jason-logd-bridge' in data['PACKAGES'].split()) == (mode == 'true')
        assert ('jason-pm-launch' in data['PACKAGES'].split()) == (mode == 'true')
        assert not any('/qrtr-' in x or '/bin/vndservicemanager:' in x for x in copies)
        if mode == 'true':
            assert any(x.endswith(':system/bin/linker64') for x in copies)
            assert sum(':system/bin/jason-peripherals/' in x for x in copies) == 7
            assert any(x.endswith('/root/etc/sec_config:system/etc/jason/sec_config') for x in copies)
            assert any(x.endswith('/root/bin/irsc_util:system/bin/jason-peripherals/irsc_util') for x in copies)
            lock = json.loads((TREE / 'peripherals/stock-20.2.25.json').read_text())
            expected = {x['destination'][6:] for x in lock['files'] if x['destination'].startswith('lib64/')}
            actual = {x.split(':system/jason-peripherals/lib64/')[1] for x in copies if ':system/jason-peripherals/lib64/' in x}
            assert actual == expected
        print('PASS actual product peripheral copy/module selection mode=' + mode)
    missing = temp / 'stage'
    (missing / 'root/lib64/libc.so').unlink()
    p = subprocess.run(['make', '--no-print-directory', '-f', str(path),
                        'JASON_BOOT_FRAMEWORK=true', 'JASON_PERIPHERAL_DIR=' + str(missing), 'verify'],
                       cwd=aosp, capture_output=True, text=True)
    assert p.returncode and 'Incomplete Jason peripheral runtime' in p.stderr
    print('PASS product refuses a missing pinned runtime library')
    rc = (TREE / 'init.jason.peripherals.rc').read_text()
    services = {}
    for line in rc.splitlines():
        if line.startswith('service '):
            name = shlex.split(line)[1]
            assert len(name) <= 16
            services[name] = []
        elif line.startswith('    ') and services:
            services[name].append(line.strip())
    assert 'disabled' not in services['jason-logbridge']
    assert all('disabled' in lines and 'oneshot' in lines for name, lines in services.items() if name != 'jason-logbridge')
    stopped = rc.split('on property:init.svc.jason-periph=stopped\n', 1)[1].split('\nservice ', 1)[0]
    assert 'stop jason-cnss' in stopped and 'stop jason-pmproxy' in stopped
    assert 'stop jason-rmt' not in stopped and 'stop jason-tftp' not in stopped
    enable = rc.split('on property:sys.jason.periph.enable=1\n', 1)[1].split('\non ', 1)[0]
    for node in ['wake_lock', 'wake_unlock']:
        assert 'chown root 3010 /sys/power/' + node in enable
        assert 'chmod 0660 /sys/power/' + node in enable
    assert '/sys/power/state' not in enable and '/sys/power/autosleep' not in enable
    rules = {}
    for line in (TREE / 'ueventd.qcom.rc').read_text().splitlines():
        if line.strip() and not line.lstrip().startswith('#'):
            fields = line.split()
            rules[fields[0]] = fields[1:]
    for node, expected in {
            '/dev/msm_audio_cal': ['0660', 'system', 'audio'],
            '/dev/msm_rtac': ['0660', 'system', 'audio'],
            '/dev/qseecom': ['0660', 'system', 'drmrpc'],
            '/dev/goodix_fp': ['0600', 'system', 'system']}.items():
        assert rules[node] == expected, (node, rules.get(node))
    fs_config = (aosp / 'system/core/include/private/android_filesystem_config.h').read_text()
    assert '{ "drmrpc",' in fs_config and '{ "audio",' in fs_config
    assert '#define open jason_open_binder' in (TREE / 'peripherals/vnd_binder.c').read_text()
    ipc = (TREE / 'peripherals/ipc.c').read_text()
    assert 'socket(' not in ipc and 'ioctl(' not in ipc
    print('PASS disabled modem services, retained shutdown storage, no IPC socket/ioctl readiness')


def staged(aosp, temp):
    spec = importlib.util.spec_from_file_location('stager', ROOT / 'scripts/stage-jason-peripherals.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    source = aosp / 'vendor/xiaomi/jason-peripherals'
    module.verify_staged(source)
    out = temp / 'stage'
    shutil.copytree(source, out)
    manifest = out / 'manifest.json'
    original = manifest.read_text()
    bad = json.loads(original)
    bad['probe_interpreter'] = '/data/local/tmp/j64'
    manifest.write_text(json.dumps(bad))
    try:
        module.verify_staged(out)
        raise AssertionError('accepted probe')
    except ValueError:
        pass
    manifest.write_text(original)
    binary = out / 'root/bin/pd-mapper'
    data = binary.read_bytes()
    binary.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
    try:
        module.verify_staged(out)
        raise AssertionError('accepted drift')
    except ValueError:
        pass
    print('PASS staged closure drift/probe rejection')
    # The security policy is pinned data, not ELF. Probe staging must
    # preserve its bytes, and production verification must reject drift.
    entry = next(e for e in json.loads(module.LOCK.read_text())['files']
                 if e['destination'] == 'etc/sec_config')
    policy = source / 'root/etc/sec_config'
    data = policy.read_bytes()
    assert module.runtime_input(entry, data, '/data/local/tmp/j64') == data
    (out / 'root/etc/sec_config').write_bytes(data + b'\n')
    binary.write_bytes((source / 'root/bin/pd-mapper').read_bytes())
    try:
        module.verify_staged(out)
        raise AssertionError('accepted policy drift')
    except ValueError as error:
        assert 'etc/sec_config' in str(error), error
    print('PASS unchanged probe policy and pinned policy drift rejection')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--aosp', type=Path, required=True)
    aosp = p.parse_args().aosp.resolve()
    with tempfile.TemporaryDirectory(prefix='jason-peripheral-test-') as directory:
        temp = Path(directory)
        native(aosp, temp)
        property_permissions(aosp, temp)
        supervisor(temp)
        staged(aosp, temp)
        product(aosp, temp)


if __name__ == '__main__':
    main()
