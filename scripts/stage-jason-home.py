#!/usr/bin/env python3
"""Build the ARM64 navigation companion and stage pinned stock dependencies.

This never builds Android, connects to ADB or changes an existing output.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TREE = ROOT / 'devices/jason/kitkat/home'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def stage(system, out, cc):
    system = system.resolve()
    out = out.absolute()
    if out.exists() or out.is_symlink():
        raise ValueError('output exists; choose a new directory')
    out = out.parent.resolve() / out.name
    if out == system or system in out.parents:
        raise ValueError('output must be outside the stock system')
    lock = json.loads((TREE / 'stock-20.2.25.json').read_text())
    if digest((system / 'build.prop').read_bytes()) != lock['build_prop_sha256']:
        raise ValueError('requires audited Jason 20.2.25 system')
    shared = json.loads((TREE.parent / 'peripherals/stock-20.2.25.json').read_text())
    shared = {Path(e['destination']).name: e for e in shared['files']
              if e['destination'].startswith('lib64/')}
    names = {Path(e['destination']).name for e in lock['files']}
    for entry in lock['files']:
        if system not in (system / entry['source']).resolve().parents:
            raise ValueError('stock input escapes system root')
        raw = (system / entry['source']).read_bytes()
        if len(raw) != entry['bytes'] or digest(raw) != entry['sha256']:
            raise ValueError('changed stock input: ' + entry['source'])
        if raw[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', raw, 18)[0] != 183:
            raise ValueError('not AArch64 ELF: ' + entry['source'])
        needed = re.findall(r'Shared library: \[(.*?)\]', subprocess.check_output(
            ['readelf', '-d', str(system / entry['source'])], text=True))
        if needed != entry['needed'] or set(needed) - names - set(shared):
            raise ValueError('unclosed or changed dependency: ' + entry['source'])
        for dependency in set(needed) & set(shared):
            item = shared[dependency]
            if digest((system / item['source']).read_bytes()) != item['sha256']:
                raise ValueError('changed shared ARM64 library: ' + dependency)
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.jason-home-', dir=out.parent) as scratch:
        prepared = Path(scratch) / 'prepared'
        (prepared / 'bin').mkdir(parents=True)
        binary = prepared / 'bin/jason-goodix-home64'
        subprocess.run([str(cc), '-std=gnu99', '-O2', '-Wall', '-Wextra', '-Werror',
                        '-fPIE', '-pie', '-Wl,-z,relro,-z,now',
                        str(TREE / 'goodix_home.c'), '-ldl', '-o', str(binary)], check=True)
        headers = subprocess.check_output(['readelf', '-h', '-l', str(binary)], text=True)
        if 'AArch64' not in headers or '/system/bin/linker64' not in headers:
            raise ValueError('wrong compiler architecture/interpreter')
        manifest = dict(device='jason', purpose='navigation only; no fingerprint API',
                        source_sha256=digest((TREE / 'goodix_home.c').read_bytes()),
                        lock_sha256=digest((TREE / 'stock-20.2.25.json').read_bytes()),
                        binary_sha256=digest(binary.read_bytes()), files=lock['files'])
        for entry in lock['files']:
            target = prepared / entry['destination']
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(system / entry['source'], target)
            target.chmod(0o644)
        (prepared / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        binary.chmod(0o755)
        prepared.rename(out)
    print('Prepared ARM64 navigation companion and nine pinned libraries: ' + str(out))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--cc', type=Path, required=True,
                        help='NDK aarch64-linux-android28-clang executable')
    args = parser.parse_args()
    stage(args.system, args.out, args.cc)
