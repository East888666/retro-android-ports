#!/usr/bin/env python3
"""Host regression of the real KitKat speaker HAL and pinned stock staging.

No Android target build, ADB, device calibration or playback is performed.
"""
import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import re
import runpy
import subprocess
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
TREE = ROOT / 'devices/jason/kitkat'


def run(args, **kwargs):
    result = subprocess.run(list(map(str, args)), capture_output=True, text=True, **kwargs)
    if result.returncode:
        raise RuntimeError(result.stdout + result.stderr)
    return result


def rejected(function, *args):
    try:
        function(*args)
    except (OSError, ValueError, RuntimeError):
        return
    raise AssertionError('invalid audio staging accepted')


def drain_contract(aosp, temp):
    # Compile the checkout's real bodies, not a rewritten model of its
    # retirement rule. Framework sources are read-only inputs to this test.
    tracks = (aosp / 'frameworks/av/services/audioflinger/Tracks.cpp').read_text()
    signature = 'bool AudioFlinger::PlaybackThread::Track::presentationComplete('
    start = tracks.index('{', tracks.index(signature))
    end = tracks.index('\n}\n', start) + 2
    (temp / 'jason-track-presentation.inc').write_text(tracks[start:end])
    threads = (aosp / 'frameworks/av/services/audioflinger/Threads.cpp').read_text()
    start = threads.index('ssize_t ret = threadLoop_write();')
    end = threads.index('\n                } else if', start)
    (temp / 'jason-mixer-write.inc').write_text(threads[start:end])
    run(['g++', '-std=c++11', '-Wall', '-Wextra', '-Werror',
         '-fsanitize=address,undefined', '-I' + str(temp),
         ROOT / 'scripts/tests/jason-audio-drain-test.cpp', '-o', temp / 'drain'])
    print(run([temp / 'drain']).stdout.strip())


def product(aosp, temp):
    path = temp / 'product.mk'
    path.write_text('''SRC_TARGET_DIR := build/target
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
''')
    # A caller's diagnostic exports must not hide the shipped defaults.
    env = dict(os.environ)
    for key in ('JASON_AUDIO_SPEAKER', 'JASON_DATA_MODE', 'JASON_BOOT_FRAMEWORK'):
        env.pop(key, None)
    for choice, policy in [(None, 'audio'), ('false', 'frameworktest'), ('true', 'audio')]:
        command = ['make', '--no-print-directory', '-f', path]
        if choice is not None:
            command.append('JASON_AUDIO_SPEAKER=' + choice)
        result = run(command + ['verify'], cwd=aosp, env=env)
        fields = dict(line.split('=', 1) for line in result.stdout.splitlines() if '=' in line)
        packages, copies = fields['PACKAGES'].split(), fields['COPIES'].split()
        assert ('audio.primary.qcom' in packages) == (choice != 'false')
        dsp = [x for x in copies if x.endswith(':system/bin/jason-audio/adsprpcd')]
        assert bool(dsp) == (choice != 'false')
        audio_init = [x for x in copies if x.endswith(':root/init.jason.audio.rc')]
        expected_init = 'init.disabled.rc' if choice == 'false' else 'init.speaker.rc'
        assert audio_init == ['vendor/xiaomi/jason/audio/' + expected_init + ':root/init.jason.audio.rc']
        storage = [x for x in copies if x.endswith(':root/init.jason.storage.rc')]
        assert storage == ['vendor/xiaomi/jason/init.jason.storage.userdata.rc:root/init.jason.storage.rc']
        assert 'jason-radio-probe' in packages
        policies = [x for x in copies if x.endswith(':system/etc/audio_policy.conf')]
        assert policies[0] == 'vendor/xiaomi/jason/' + policy + '/audio_policy.conf:system/etc/audio_policy.conf'
        codecs = [x for x in copies if x.endswith(':system/etc/media_codecs.xml')]
        assert codecs == ['device/generic/goldfish/camera/media_codecs.xml:system/etc/media_codecs.xml']
        registry = ET.parse(aosp / codecs[0].split(':')[0]).getroot()
        entries = registry.findall('./*/MediaCodec')
        assert entries and all(x.get('name', '').startswith('OMX.google.') for x in entries)
        assert any(x.get('name') == 'OMX.google.vorbis.decoder' for x in entries)
        assert all((aosp / x.split(':')[0]).is_file() for x in copies)
        print('PASS actual product: speaker=' + (choice or 'default(true)') + ', persistent userdata, pinned inputs, first policy and KitKat software codec registry')
    result = subprocess.run(['make', '--no-print-directory', '-f', str(path),
                             'JASON_AUDIO_SPEAKER=invalid', 'verify'], cwd=aosp,
                            capture_output=True, text=True, env=env)
    assert result.returncode and 'JASON_AUDIO_SPEAKER must be true or false' in result.stderr



def listener_contract(temp):
    # Execute the actual wrapper with file/process boundaries redirected
    # into a fixture. Missing or unsafe DSP mounts must never exec it.
    root = temp / 'listener-root'
    root.mkdir()
    script = (TREE / 'audio/adsp-listener.sh').read_text()
    # Rewrite path roots, not the /vendor component of /system/vendor.
    script = re.sub(r'(?<![A-Za-z0-9_./-])/(?:system|vendor|firmware|proc|dev)(?=/)',
                    lambda m: str(root) + m.group(0), script)
    (root / 'system/vendor').mkdir(parents=True)
    (root / 'vendor').symlink_to('system/vendor', target_is_directory=True)
    probe = root / 'probe.sh'
    probe.write_text(script)
    for name in ['system/bin/linker64', 'system/bin/jason-audio/adsprpcd',
                 'system/jason-audio/lib64/libadsprpc.so',
                 'system/jason-audio/lib64/libadsp_default_listener.so',
                 'vendor/lib/rfsa/adsp/libdirac-capiv2.so',
                 'vendor/lib/rfsa/adsp/dirac_resource.dar', 'proc/mounts']:
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('fixture')
    (root / 'vendor/dsp/adsp').mkdir(parents=True)
    executable = root / 'system/bin/jason-audio/adsprpcd'
    marker = root / 'executed'
    executable.write_text('#!/bin/sh\nprintf "%s\\n" "$1" "$LD_LIBRARY_PATH" "$ADSP_LIBRARY_PATH" > ' + str(marker) + '\n')
    executable.chmod(0o755)
    mounts = root / 'proc/mounts'
    def launch(value, success):
        mounts.write_text(value)
        marker.unlink(missing_ok=True)
        r = subprocess.run(['sh', str(probe)], capture_output=True, text=True)
        assert (r.returncode == 0) == success, (r.returncode, r.stderr, value)
        assert marker.exists() == success
    source = str(root) + '/dev/block/platform/soc/by-name/dsp '
    canonical = str(root) + '/system/vendor/dsp '
    alias = str(root) + '/vendor/dsp '
    for value in ['', source + canonical + 'ext4 rw,nosuid,nodev,norecovery 0 0\n',
                  source + canonical + 'ext4 ro,nodev,norecovery 0 0\n',
                  source + canonical + 'ext4 ro,nosuid,norecovery 0 0\n',
                  source + canonical + 'ext4 ro,nosuid,nodev 0 0\n',
                  source + canonical + 'vfat ro,nosuid,nodev,norecovery 0 0\n',
                  '/dev/block/wrong ' + canonical + 'ext4 ro,nosuid,nodev,norecovery 0 0\n']:
        launch(value, False)
    valid = source + canonical + 'ext4 ro,nosuid,nodev,relatime,norecovery 0 0\n'
    launch(valid, True)
    launch(source + alias + 'ext4 ro,nosuid,nodev,noload 0 0\n', True)
    launch(valid + valid, False)
    launch(valid, True)
    values = marker.read_text().splitlines()
    assert values == ['audiopd',
        str(root) + '/system/jason-audio/lib64:' + str(root) + '/system/jason-peripherals/lib64',
        str(root) + '/vendor/lib/rfsa/adsp;' + str(root) + '/vendor/dsp/adsp;' + str(root) + '/vendor/dsp;' + str(root) + '/firmware/image']
    (root / 'vendor/lib/rfsa/adsp/dirac_resource.dar').unlink()
    launch(valid, False)
    rc = (TREE / 'audio/init.speaker.rc').read_text()
    mount_line = next(x.strip() for x in rc.splitlines() if x.strip().startswith('mount ext4 '))
    assert mount_line == ('mount ext4 /dev/block/platform/soc/by-name/dsp '
                          '/system/vendor/dsp ro nosuid nodev wait noload')
    print('PASS actual DSP listener wrapper: canonical vendor symlink, early block path, read-only/no-replay source gates, missing inputs and native/DSP search paths')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aosp', type=Path, required=True)
    parser.add_argument('--system-root', type=Path, required=True)
    args = parser.parse_args()
    aosp, stock = args.aosp.resolve(), args.system_root.resolve()
    api = runpy.run_path(str(ROOT / 'scripts/stage-jason-audio.py'))
    with tempfile.TemporaryDirectory(prefix='jason-audio-test-') as temporary:
        temp = Path(temporary)
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-I' + str(TREE / 'hyb'),
             ROOT / 'scripts/tests/jason-hyb-io-test.c', '-o', temp / 'hyb-io'])
        print(run([temp / 'hyb-io']).stdout.strip())
        command = ['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
                   '-DHAVE_ANDROID_OS', '-fsanitize=address,undefined',
                   '-I' + str(TREE / 'audio'), '-I' + str(TREE / 'hyb')]
        # Keep the actual public ABI headers, marking only their legacy
        # compiler warnings as external; no re-created audio structs.
        for path in ['hardware/libhardware/include', 'system/media/audio/include',
                     'system/core/include', 'external/tinyalsa/include',
                     'frameworks/native/include']:
            command += ['-isystem', str(aosp / path)]
        run(command + [ROOT / 'scripts/tests/jason-audio-test.c', '-lpthread',
                       '-o', temp / 'hal'])
        print(run([temp / 'hal']).stdout.strip())
        drain_contract(aosp, temp)
        listener_contract(temp)
        stage, verify = api['stage'], api['verify']
        with contextlib.redirect_stdout(io.StringIO()):
            manifest = stage(stock, temp / 'audio', aosp / 'vendor/xiaomi/jason-hyb/root')
        assert len(manifest['files']) == 25
        assert (temp / 'audio/root/bin/adsprpcd').stat().st_mode & 0o111 == 0o111
        entries = json.loads(api['LOCK'].read_text())['files']
        for entry in entries:
            if entry['format'] == 'elf64-aarch64':
                rejected(api['validate'], dict(entry, format='elf32-arm'),
                         (stock / entry['source']).read_bytes())
            elif entry['format'] == 'elf32-hexagon':
                rejected(api['validate'], dict(entry, format='elf32-arm'),
                         (stock / entry['source']).read_bytes())
        rejected(stage, stock, temp / 'audio')
        rejected(stage, stock, stock / 'must-not-create-audio')
        (temp / 'stock-alias').symlink_to(stock, target_is_directory=True)
        rejected(stage, stock, temp / 'stock-alias/must-not-create-audio')
        (temp / 'dangling').symlink_to(temp / 'absent')
        rejected(stage, stock, temp / 'dangling')
        data = temp / 'audio' / manifest['files'][0]['destination']
        original = data.read_bytes()
        data.write_bytes(bytes([original[0] ^ 1]) + original[1:])
        rejected(verify, temp / 'audio')
        data.write_bytes(original)
        data.unlink()
        data.symlink_to(stock / manifest['files'][0]['source'])
        rejected(verify, temp / 'audio')
        data.unlink()
        data.write_bytes(original)
        extra = temp / 'audio/root/unpinned.so'
        extra.write_bytes(b'unpinned')
        rejected(verify, temp / 'audio')
        extra.unlink()
        manifest_path = temp / 'audio/manifest.json'
        recorded = manifest_path.read_text()
        manifest_path.write_text(json.dumps(dict(manifest, files=[])))
        rejected(verify, temp / 'audio')
        manifest_path.write_text(recorded)
        conflict = temp / 'gpu' / api['relative'](manifest['files'][0]['destination'][5:])
        conflict.parent.mkdir(parents=True)
        conflict.write_bytes(b'different GPU dependency')
        rejected(stage, stock, temp / 'conflicting', temp / 'gpu')
        assert not (temp / 'conflicting').exists()
        with contextlib.redirect_stdout(io.StringIO()):
            verify(temp / 'audio')
        print('PASS 25 pinned ARM32/ARM64/Hexagon audio inputs, GPU conflict detection, no overwrite, '
              'nested/dangling/symlink rejection, tamper/extra-file/manifest checks')
        (temp / 'sys').mkdir()
        (temp / 'sys/system_properties.h').symlink_to(
            aosp / 'bionic/libc/include/sys/system_properties.h')
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-DHAVE_ANDROID_OS', '-DHAVE_SYS_UIO_H', '-fsanitize=address,undefined',
             '-I' + str(temp), '-I' + str(TREE / 'peripherals'),
             '-isystem', aosp / 'system/core/include',
             ROOT / 'scripts/tests/jason-radio-test.c', '-o', temp / 'radio'])
        print(run([temp / 'radio']).stdout.strip())
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
             '-DHAVE_ANDROID_OS', '-DHAVE_SYS_UIO_H', '-I' + str(temp),
             '-isystem', aosp / 'system/core/include', '-fsyntax-only',
             TREE / 'peripherals/radio_probe.c', TREE / 'peripherals/ipc.c'])
        product(aosp, temp)


if __name__ == '__main__':
    main()
