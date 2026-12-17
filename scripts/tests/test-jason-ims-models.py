#!/usr/bin/env python3
"""Check the actual donor-model sources with JDK6; never build Android or use ADB."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
MODELS = ROOT / 'devices/jason/kitkat/radio/donor/telephony'
NAMES = ('CallDetails', 'CallModify', 'ServiceStatus')


def run(args):
    result = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=45)
    if result.returncode:
        raise RuntimeError(result.stdout + result.stderr)
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aosp', required=True, type=Path)
    parser.add_argument('--docker-container')
    parser.add_argument('--container-aosp', default='/srv/aosp-kitkat')
    args = parser.parse_args()
    aosp = args.aosp.resolve()
    prefix = ['docker', 'exec', args.docker_container] if args.docker_container else []
    manifest = json.loads((ROOT / 'scripts/tests/data/jason-ims-models-abi.json').read_text())
    expected = set()
    for owner, record in manifest['classes'].items():
        for kind in ('fields', 'methods'):
            for name, signature, access in record[kind]:
                if name == '<clinit>':
                    continue
                expected.add('{}|{}|{}|{}|{}'.format(owner, 'F' if kind == 'fields' else 'M',
                                                    name, signature, access & 0xffff))
    with tempfile.TemporaryDirectory(prefix='.jason-ims-model-test-', dir=aosp) as temp:
        directory = Path(temp)
        package = directory / 'com/android/internal/telephony'
        package.mkdir(parents=True)
        for name in NAMES:
            shutil.copyfile(MODELS / 'com/android/internal/telephony' / (name + '.java'),
                            package / (name + '.java'))
        shutil.copyfile(ROOT / 'scripts/tests/JasonImsModelsTest.java', directory / 'JasonImsModelsTest.java')
        execution = (Path(args.container_aosp) / directory.relative_to(aosp)
                     if args.docker_container else directory)
        java_files = [execution / 'com/android/internal/telephony' / (name + '.java') for name in NAMES]
        run(prefix + ['javac', '-source', '1.6', '-target', '1.6', '-d', execution]
            + java_files + [execution / 'JasonImsModelsTest.java'])
        output = run(prefix + ['java', '-cp', execution, 'JasonImsModelsTest'])
        actual = set(line[4:] for line in output.splitlines() if line.startswith('ABI|'))
        if actual != expected:
            raise AssertionError('Donor ABI mismatch: missing={} extra={}'.format(
                sorted(expected-actual), sorted(actual-expected)))
        print('PASS exact donor model descriptors/modifiers: {} fields/methods/constructors'.format(len(actual)))
        print('\n'.join(line for line in output.splitlines() if not line.startswith('ABI|')))
    # Exercise the platform recipe itself for enabled/disabled and sibling products.
    recipe = (aosp / 'frameworks/opt/telephony/Android.mk').read_text()
    start = recipe.index('# RETRO-PORT: Connection now declares these types in its field ABI.')
    end = recipe.index('LOCAL_JAVA_LIBRARIES', start)
    with tempfile.TemporaryDirectory(prefix='jason-ims-model-make-') as temp:
        makefile = Path(temp) / 'models.mk'
        makefile.write_text(recipe[start:end] + '\nall:\n\t@echo $(LOCAL_SRC_FILES)\n')
        for device, enabled in [('jason', 'true'), ('jason', 'false'),
                                ('maple', 'true'), ('poplar', 'true')]:
            output = run(['make', '--no-print-directory', '-f', makefile,
                          'TARGET_DEVICE=' + device, 'JASON_IMS_DONOR=' + enabled]).split()
            if len(output) != 3:
                raise AssertionError((device, enabled, output))
            for relative in output:
                resolved = (aosp / 'frameworks/opt/telephony' / relative).resolve()
                if not resolved.is_file() or resolved.read_bytes() != (
                        MODELS / 'com/android/internal/telephony' / resolved.name).read_bytes():
                    raise AssertionError('Missing/changed staged model: ' + str(resolved))
    print('PASS telephony-common donor model source availability: all products and donor gate states')


if __name__ == '__main__':
    main()
