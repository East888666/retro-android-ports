#!/usr/bin/env python3
"""Host fixture tests of actual patched KitKat logcat; no Android build or ADB."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def run(args, **kw):
    return subprocess.run(list(map(str, args)), check=True, **kw)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aosp', required=True, type=Path)
    args = parser.parse_args()
    core = args.aosp.resolve() / 'system/core'
    includes = ['-I' + str(core / 'include'),
                '-I' + str(ROOT / 'devices/jason/kitkat/logcat')]
    with tempfile.TemporaryDirectory(prefix='jason-logcat-test-') as tmp:
        temp = Path(tmp)
        # Modern host libc exposes INT32_MAX even in C++98; KitKat bionic
        # does not without __STDC_LIMIT_MACROS. Exercise that absent-macro
        # state after stdint.h has already been included by platform headers.
        legacy_limits = temp / 'legacy-limits.h'
        legacy_limits.write_text('#include <stdint.h>\n#include <limits.h>\n#undef INT32_MAX\n')
        legacy_flags = ['-include', legacy_limits]
        run(['g++', '-std=gnu++98', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-fno-omit-frame-pointer', *legacy_flags, *includes,
             ROOT / 'scripts/tests/jason-kmsg-parser-test.cpp', '-o', temp / 'parser'])
        run([temp / 'parser'])
        # Test either an already patched checkout or a disposable patched copy.
        (temp / 'logcat').mkdir()
        for name in ['logcat.cpp', 'Android.mk']:
            (temp / 'logcat' / name).write_bytes((core / 'logcat' / name).read_bytes())
        if 'JASON_LOGCAT_KMSG' not in (temp / 'logcat/logcat.cpp').read_text():
            run(['git', 'apply', ROOT / 'patches/kitkat/system-core-logcat-jason-kmsg-reader.patch'], cwd=temp)
        for name in ['logprint', 'event_tag_map']:
            run(['gcc', '-std=gnu99', '-DHAVE_LOCALTIME_R', '-DHAVE_SYS_UIO_H', *includes, '-c',
                 core / ('liblog/' + name + '.c'), '-o', temp / (name + '.o')])
        common = ['g++', '-std=gnu++98', '-DHAVE_IOCTL', '-DHAVE_SYS_SOCKET_H=1', '-DHAVE_SYS_UIO_H',
                  *legacy_flags, *includes, temp / 'logcat/logcat.cpp', temp / 'logprint.o', temp / 'event_tag_map.o',
                  ROOT / 'scripts/tests/jason-logcat-io-fixture.cpp',
                  *['-Wl,--wrap=' + n for n in ['open', 'stat', 'read', 'close', 'lseek', 'poll']]]
        run([*common, '-DJASON_LOGCAT_KMSG', '-o', temp / 'logcat-test'])

        def cli(options, fault='', success=True):
            env = dict(os.environ, JASON_TEST_FAULT=fault)
            result = subprocess.run([str(temp / 'logcat-test'), *options], env=env,
                                    capture_output=True, text=True, timeout=5)
            assert (result.returncode == 0) == success, (options, fault, result)
            return result

        r = cli(['-d', '-v', 'threadtime'])
        assert all(s in r.stdout for s in ['loaded', 'scan warning', 'second line', 'last error'])
        assert 'should be skipped' not in r.stdout and r.stderr.count('TEST-OPEN-KMSG') == 1
        r = cli(['-d', '-b', 'main', '-b', 'system', '-b', 'radio'])
        assert r.stdout.count('loaded') == 1
        r = cli(['-t', '1'])
        assert r.stdout.count('padding') == 1 and 'loaded' not in r.stdout and 'scan warning' not in r.stdout
        r = cli(['-d', 'WifiHW:E', '*:S'])
        assert 'last error' in r.stdout and 'loaded' not in r.stdout and 'scan warning' not in r.stdout
        for options in [['-c'], ['-g'], ['-B'], ['-b', 'events'], ['-b', 'unknown'], ['-t', '-1']]:
            r = cli(options, success=False)
            assert 'TEST-OPEN-KMSG' not in r.stderr
        for fault in ['logger-denied', 'logger-exists']:
            r = cli(['-d'], fault, success=False)
            assert 'TEST-OPEN-KMSG' not in r.stderr
        cli(['-d'], 'open-denied', success=False)
        cli(['-d'], 'read-eio', success=False)
        r = cli(['-d'], 'overrun')
        assert 'records were lost' in r.stderr and 'last error' in r.stdout
        cli([], success=False)  # mock poll error after draining, no infinite loop
        target = temp / 'output.txt'
        cli(['-d', '-f', str(target)])
        assert 'last error' in target.read_text()
        cli(['-d', '-f', str(target), '-r1', '-n', '2'])
        assert (temp / 'output.txt.1').is_file() and (temp / 'output.txt.2').is_file()
        # With the device macro off, the original logger path must still fail.
        run([*common, '-o', temp / 'logcat-original'])
        r = subprocess.run([str(temp / 'logcat-original'), '-d'], capture_output=True, text=True)
        assert r.returncode != 0 and 'TEST-OPEN-KMSG' not in r.stderr
        print('PASS C++98 parser/actual logcat with INT32_MAX unavailable; '
              'host CLI: dump/tail/filter/multi-buffer/file/rotation options; '
              'unsupported operations, permission/I/O failures, overrun/follow and non-jason gate')


if __name__ == '__main__':
    main()
