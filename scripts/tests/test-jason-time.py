#!/usr/bin/env python3
"""Host-only tests of patched KitKat time functions, without clock changes.

The actual function bodies run against real host timerfds; only clock writes,
RTC/data paths and injected syscall errors are isolated. No Android build/ADB.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TREE = ROOT / 'devices/jason/kitkat'


def run(args, **kwargs):
    p = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=15, **kwargs)
    if p.returncode:
        raise RuntimeError(p.stdout + p.stderr)
    return p.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aosp', required=True, type=Path)
    parser.add_argument('--libc', type=Path, help='optional existing ARM libc for an export audit; never built here')
    parser.add_argument('--docker-container', help='optional existing JDK container for the Java-only fixture')
    parser.add_argument('--container-aosp', default='/srv/aosp-kitkat')
    args = parser.parse_args()
    aosp = args.aosp.resolve()
    base = aosp / 'frameworks/base'
    with tempfile.TemporaryDirectory(prefix='jason-time-test-') as temporary:
        temp = Path(temporary)
        clock = (base / 'core/jni/android_os_SystemClock.cpp').read_text()
        start = clock.index('// Save a signed offset')
        stop = clock.index('/*\n * native public static void setCurrentTimeMillis', start)
        (temp / 'clock-under-test.inc').write_text(clock[start:stop])
        alarm = (base / 'services/jni/com_android_server_AlarmManagerService.cpp').read_text()
        (temp / 'alarm-under-test.inc').write_text(alarm.split('namespace android {', 1)[1].split('static JNINativeMethod', 1)[0])
        run(['g++', '-std=gnu++98', '-Wall', '-Wextra', '-Werror',
             '-Wno-unused-parameter', '-Wno-unused-function', '-Wno-format-truncation',
             '-fsanitize=address,undefined', '-I' + str(temp),
             ROOT / 'scripts/tests/jason-time-test.cpp', '-lpthread', '-o', temp / 'time'])
        (temp / 'clock').mkdir()
        print(run([temp / 'time', temp / 'clock']).strip())
        run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-DHAVE_ANDROID_OS',
             '-fsanitize=address,undefined', '-I' + str(TREE / 'time'),
             '-isystem', aosp / 'system/core/include',
             ROOT / 'scripts/tests/jason-rtc-test.c', '-o', temp / 'restore'])
        (temp / 'restore-data').mkdir()
        print(run([temp / 'restore', temp / 'restore-data']).strip())
    zygote = (base / 'core/java/com/android/internal/os/ZygoteInit.java').read_text()
    assert 'OsConstants.CAP_WAKE_ALARM,' in zygote and '36 /* CAP_BLOCK_SUSPEND:' in zygote
    assert 'OsConstants.CAP_BLOCK_SUSPEND' not in zygote
    assert 'capability > OsConstants.CAP_LAST_CAP && capability != 36' in zygote
    # Execute the actual Java capability validator with KitKat's maximum
    # 35, rather than silently relying on a newer host's CAP_LAST_CAP.
    if args.docker_container or (shutil.which('javac') and shutil.which('java')):
        method = zygote.split('    private static long posixCapabilitiesAsBits', 1)[1].split('\n    public static void main', 1)[0]
        source = '''public class CapabilityTest {
            static class OsConstants { static final int CAP_LAST_CAP = 35; }
            private static long posixCapabilitiesAsBits''' + method + '''
            public static void main(String[] args) {
                if (posixCapabilitiesAsBits(25, 35, 36) != ((1L << 25) | (1L << 35) | (1L << 36))) throw new AssertionError();
                for (int bad : new int[] {-1, 37, 63}) {
                    try { posixCapabilitiesAsBits(bad); throw new AssertionError(); }
                    catch (IllegalArgumentException expected) {}
                }
            }
        }'''
        with tempfile.TemporaryDirectory(prefix='jason-capability-test-',
                                         dir=aosp if args.docker_container else None) as directory:
            path = Path(directory) / 'CapabilityTest.java'
            path.write_text(source)
            prefix = []
            execution = Path(directory)
            if args.docker_container:
                prefix = ['docker', 'exec', args.docker_container]
                execution = Path(args.container_aosp) / execution.relative_to(aosp)
            run(prefix + ['javac', str(execution / path.name)])
            run(prefix + ['java', '-cp', str(execution), 'CapabilityTest'])
        print('PASS actual Java capability validator: KitKat max35, bit36 admitted, high bits retained, invalid bits rejected')
    else:
        print('SKIP Java execution: use --docker-container or provide a host JDK; source checks still run')
    # Modern glibc/Java must not hide missing KitKat interfaces (as dprintf
    # did in the first speaker test). These checks do not build Android.
    headers = aosp / 'bionic/libc/include/sys'
    assert 'int epoll_create(int size);' in (headers / 'epoll.h').read_text()
    assert 'epoll_create1(' not in alarm
    if args.libc:
        exports = run(['readelf', '-Ws', args.libc.resolve()])
        for name in ['epoll_create', 'epoll_ctl', 'epoll_wait', 'timerfd_create',
                     'timerfd_settime', 'settimeofday', 'fsync', 'rename', 'pthread_mutex_lock']:
            assert any(line.split()[-1] == name for line in exports.splitlines() if line.split()), name
        print('PASS existing ARM libc export audit (no target compilation)')
    dalvik = (aosp / 'dalvik/vm/native/dalvik_system_Zygote.cpp').read_text()
    assert '_LINUX_CAPABILITY_VERSION_3' in dalvik and 'effective >> 32' in dalvik
    native = (aosp / 'system/core/libutils/SystemClock.cpp').read_text()
    boottime = native.index('result = clock_gettime(CLOCK_BOOTTIME')
    assert '#if 0' not in native[native.index('int64_t elapsedRealtimeNano()'):boottime]
    init = (TREE / 'init.rc').read_text()
    assert 'mkdir /data/system/time 0700 system system' in init
    gate = (TREE / 'storage/data-ready.sh').read_text()
    assert gate.index('/system/bin/jason-rtc-restore') < gate.index('if setprop sys.jason.data.ready 1')
    assert 'jason-rtc-restore' in (TREE / 'full_jason.mk').read_text()
    print('PASS source wiring: both high capabilities, capset-v3, elapsed BOOTTIME, private offset directory and synchronous restore before framework release')


if __name__ == '__main__':
    main()
