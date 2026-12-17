#!/usr/bin/env python3
"""Check/apply the measured Jason KitKat platform patch set; never build/flash.

Run on the modern Linux host, not the Trusty build container. Only exact
pristine/intermediate/final patch states are accepted in affected files.
Other edits are never reset or overwritten. Read kitkat.md before packaging.
"""
import argparse
import hashlib
import importlib.util
from pathlib import Path
import subprocess
import tempfile


SERIES = (
    ('build', ('build-jdk-openjdk6.patch',)),
    ('bionic', ('bionic-binder-uapi-64bit.patch',)),
    ('frameworks/native', ('frameworks-native-binder-64bit.patch',
                           'frameworks-native-binder-call-wire.patch')),
    ('frameworks/base', ('frameworks-base-wifi-monitor-retry.patch',
                         'frameworks-base-jason-clock-timerfd.patch',
                         'frameworks-base-jason-ims-api.patch',
                         'frameworks-base-jason-ims-runtime-abi.patch',
                         'frameworks-base-jason-systemserver-wakelock-gid.patch',
                         'frameworks-base-jason-configfs-usb-state.patch')),
    ('frameworks/opt/telephony', ('frameworks-opt-telephony-jason-ims-models.patch',
                                  'frameworks-opt-telephony-jason-ims-api.patch',
                                  'frameworks-opt-telephony-jason-ims-runtime-abi.patch',
                                  'frameworks-opt-telephony-jason-ims-error-info.patch',
                                  'frameworks-opt-telephony-jason-ims-apn.patch',
                                  'frameworks-opt-telephony-jason-ims-preferred-apn.patch',
                                  'frameworks-opt-telephony-jason-ims-framework-bearer-gate.patch',
                                  'frameworks-opt-telephony-jason-network-mode.patch')),
    ('packages/services/Telephony',
     ('packages-services-telephony-jason-ims-bind.patch',
      'packages-services-telephony-jason-network-mode.patch')),
    ('dalvik', ('dalvik-zygote-capset-v3.patch',)),
    ('system/core', ('system-core-liblog-kmsg-fallback.patch',
                     'system-core-liblog-kmsg-terminator.patch',
                     'system-core-logcat-jason-kmsg-reader.patch',
                     'system-core-init-peripheral-property.patch',
                     'system-core-jason-elapsedrealtime.patch')),
    ('hardware/libhardware_legacy',
     ('hardware-libhardware-legacy-wifi-loader-status.patch',)),
    ('system/security', ('system-security-keystore-verify-response.patch',)),
    ('packages/apps/Settings', ('packages-apps-settings-baseband-overlay.patch',
                                'packages-apps-settings-jason-ims-apn.patch',
                                'packages-apps-settings-apn-noop-save.patch')),
)


def command(args, cwd):
    result = subprocess.run(args, cwd=str(cwd), stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE)
    if result.returncode:
        raise RuntimeError('{}\n{}'.format(' '.join(map(str, args)),
                           result.stderr.decode('utf-8', 'replace')))
    return result.stdout


def plan_project(aosp, patch_dir, project, names):
    directory = aosp / project
    paths = set()
    for name in names:
        for line in (patch_dir / name).read_text().splitlines():
            if line.startswith('+++ b/'):
                path = Path(line[6:].split('\t')[0])
                if path.is_absolute() or '..' in path.parts:
                    raise RuntimeError('unsafe patch path: {}'.format(path))
                paths.add(path)
    if not paths:
        raise RuntimeError('empty patch series for {}'.format(project))
    current = {p: (directory / p).read_bytes() for p in paths}
    with tempfile.TemporaryDirectory(prefix='jason-patch-check-') as temp:
        scratch = Path(temp)
        for p in paths:
            target = scratch / p
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(command(['git', 'show', 'HEAD:' + p.as_posix()], directory))
        states = [{p: (scratch / p).read_bytes() for p in paths}]
        for name in names:
            command(['git', 'apply', str(patch_dir / name)], scratch)
            states.append({p: (scratch / p).read_bytes() for p in paths})
    for index in range(len(states) - 1, -1, -1):
        if current == states[index]:
            return directory, names[index:], states[-1]
    raise RuntimeError('{}: affected files have unrecognized edits; inspect git diff. '
                       'No reset/overwrite attempted.'.format(project))


def check_inputs(aosp):
    kernel = aosp / 'vendor/xiaomi/jason/kernel'
    if not kernel.is_file() or not kernel.stat().st_size:
        raise RuntimeError('missing staged target kernel: {}'.format(kernel))
    radio_product = Path('radio/product.mk')
    radio_source = Path(__file__).resolve().parents[1] / 'devices/jason/kitkat' / radio_product
    radio_target = aosp / 'vendor/xiaomi/jason' / radio_product
    if not radio_target.is_file() or radio_target.read_bytes() != radio_source.read_bytes():
        raise RuntimeError('sync the updated Jason radio product before preparing patches: {}'.format(radio_target))
    root = aosp / 'vendor/xiaomi/jason-hyb/root'
    files = [
        'vendor/lib/hw/gralloc.sdm660.so',
        'vendor/lib/libqdMetaData.so', 'vendor/lib/libllvm-glnext.so',
        'vendor/lib/libgsl.so', 'vendor/lib/libadreno_utils.so',
        'vendor/lib/libgrallocutils.so',
        'vendor/lib/egl/eglSubDriverAndroid.so',
        'vendor/lib/egl/libEGL_adreno.so', 'vendor/lib/egl/libGLESv1_CM_adreno.so',
        'vendor/lib/egl/libGLESv2_adreno.so', 'vendor/lib/egl/libq3dtools_adreno.so',
        'system/lib/libhardware.so', 'system/lib/libsync.so', 'system/lib/libutils.so',
        'system/lib/libvndksupport.so', 'system/lib/libc++.so',
    ]
    files += ['vendor/firmware/' + name for name in (
        'a512_zap.b00', 'a512_zap.b01', 'a512_zap.b02', 'a512_zap.mdt',
        'a512_zap.elf', 'a530_gpmu.fw2', 'a540_gpmu.fw2',
        'a530_pfp.fw', 'a530_pm4.fw')]
    missing = [p for p in files if not (root / p).is_file() or not (root / p).stat().st_size]
    if missing:
        raise RuntimeError('incomplete staged GPU closure: ' + ', '.join(missing))
    print('PRESENT target kernel + 16 GPU libraries + 9 firmware files '
          '(presence only; retain the stage-jason.py hash manifest)')
    wifi = aosp / 'vendor/xiaomi/jason-wifi'
    for name, digest in (
        ('qca_cld3_wlan.ko', '8632fe06bc55671522c6c74de41c77a10f507ee084ee005ae416b87f29834682'),
        ('WCNSS_qcom_cfg.ini', '96e7e81ef125a99e920bf561d83b7dea6fe8d8de499899fdc70625932dba3879'),
    ):
        path = wifi / name
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise RuntimeError('stage audited WLAN inputs first: {}'.format(path))
    print('VERIFIED two stock WLAN input hashes (not firmware/QMI/RF readiness)')
    stager = Path(__file__).resolve().with_name('stage-jason-peripherals.py')
    spec = importlib.util.spec_from_file_location('jason_peripheral_stage', stager)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    module.verify_staged(aosp / 'vendor/xiaomi/jason-peripherals')
    audio = aosp / 'vendor/xiaomi/jason-audio'
    if audio.exists():
        audio_stager = Path(__file__).resolve().with_name('stage-jason-audio.py')
        spec = importlib.util.spec_from_file_location('jason_audio_stage', audio_stager)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        module.verify(audio, root)
    headers = aosp / 'vendor/xiaomi/jason/logcat'
    for name in ('kmsg_parser.h', 'jason_logcat_kmsg.h'):
        source = Path(__file__).resolve().parents[1] / 'devices/jason/kitkat/logcat' / name
        target = headers / name
        if not target.is_file() or target.read_bytes() != source.read_bytes():
            raise RuntimeError('sync the Jason device tree before applying logcat patches: {}'.format(target))
    for name in ('CallDetails.java', 'CallModify.java', 'ServiceStatus.java'):
        relative = Path('radio/donor/telephony/com/android/internal/telephony') / name
        source = Path(__file__).resolve().parents[1] / 'devices/jason/kitkat' / relative
        target = aosp / 'vendor/xiaomi/jason' / relative
        if not target.is_file() or target.read_bytes() != source.read_bytes():
            raise RuntimeError('sync the Jason device tree before applying IMS model patches: {}'.format(target))
    relative = Path('radio/donor/telephony/android/telephony/MSimTelephonyManager.java')
    source = Path(__file__).resolve().parents[1] / 'devices/jason/kitkat' / relative
    target = aosp / 'vendor/xiaomi/jason' / relative
    if not target.is_file() or target.read_bytes() != source.read_bytes():
        raise RuntimeError('sync the Jason device tree before applying the IMS API patch: {}'.format(target))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aosp', required=True, type=Path)
    parser.add_argument('--apply', action='store_true', help='apply missing patches after all preflights')
    args = parser.parse_args()
    aosp = args.aosp.resolve()
    patch_dir = Path(__file__).resolve().parents[1] / 'patches/kitkat'
    check_inputs(aosp)
    # Validate every group before the first write. No repo sync/reset/clean.
    plans = [plan_project(aosp, patch_dir, project, names) for project, names in SERIES]
    missing = False
    for directory, remaining, expected in plans:
        for name in remaining:
            missing = True
            print(('APPLY ' if args.apply else 'MISSING ') + name)
            if args.apply:
                command(['git', 'apply', '--check', str(patch_dir / name)], directory)
                command(['git', 'apply', str(patch_dir / name)], directory)
        if args.apply or not remaining:
            if any((directory / p).read_bytes() != data for p, data in expected.items()):
                raise RuntimeError('post-write readback failed: {}'.format(directory))
            print('READY ' + str(directory.relative_to(aosp)))
    if missing and not args.apply:
        print('Check only: use --apply to apply the missing patches; nothing compiled.')
        return 2
    print('Platform patch set ready. No compilation, image packaging, ADB or flashing performed.')
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (OSError, ValueError, RuntimeError) as error:
        raise SystemExit('ERROR: ' + str(error))
