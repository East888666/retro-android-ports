#!/usr/bin/env python3
"""Stage pinned Jason ACDB inputs for the experimental speaker HAL; never build/run."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import struct
import tempfile

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / 'devices/jason/kitkat/audio/stock-20.2.25.json'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def relative(value):
    path = PurePosixPath(value)
    if not value or path.is_absolute() or '..' in path.parts or str(path) != value:
        raise ValueError('unsafe relative path: ' + value)
    return Path(*path.parts)


def validate(entry, data):
    if len(data) != entry['bytes'] or digest(data) != entry['sha256']:
        raise ValueError('input differs from pinned stock: ' + entry['source'])
    machines = {'elf32-arm': (1, 40, 52), 'elf64-aarch64': (2, 183, 64),
                'elf32-hexagon': (1, 164, 52)}
    if entry['format'] in machines:
        bits, machine, minimum = machines[entry['format']]
        if (len(data) < minimum or data[:6] != b'\x7fELF' + bytes([bits, 1])
                or struct.unpack_from('<H', data, 18)[0] != machine):
            raise ValueError('wrong ELF architecture: ' + entry['source'])
    elif entry['format'] not in ('acdb-data', 'reference-xml', 'dsp-data') or entry['needed']:
        raise ValueError('unrecognized runtime data: ' + entry['source'])


def plan(system, gpu):
    lock = json.loads(LOCK.read_text())
    if digest((system / 'build.prop').read_bytes()) != lock['build_prop_sha256']:
        raise ValueError('build.prop differs from audited Jason 20.2.25')
    entries = []
    names = {'elf32-arm': set(), 'elf64-aarch64': set(), 'elf32-hexagon': set()}
    destinations = set()
    for entry in lock['files']:
        source = system / relative(entry['source'])
        if system not in source.resolve().parents:
            raise ValueError('source escapes stock root')
        destination = relative(entry['destination'])
        if str(destination) in destinations:
            raise ValueError('duplicate destination')
        destinations.add(str(destination))
        data = source.read_bytes()
        validate(entry, data)
        kind = entry['format']
        if kind in names:
            if destination.name in names[kind]:
                raise ValueError('duplicate ELF basename')
            names[kind].add(destination.name)
            if gpu and kind == 'elf32-arm':
                existing = gpu / destination
                if existing.exists() and existing.read_bytes() != data:
                    raise ValueError('conflicting GPU dependency: ' + str(destination))
        entries.append((entry, destination, data))
    peripheral = json.loads((ROOT / 'devices/jason/kitkat/peripherals/stock-20.2.25.json').read_text())
    shared64 = {Path(e['destination']).name: e for e in peripheral['files']
                if e['destination'].startswith('lib64/')}
    for entry, _, _ in entries:
        kind = entry['format']
        external = (set(shared64) if kind == 'elf64-aarch64' else
                    set(lock.get('dsp_partition_libraries', [])) if kind == 'elf32-hexagon' else
                    set(lock['host_libraries']))
        if set(entry['needed']) - names.get(kind, set()) - external:
            raise ValueError('unclosed dependency: ' + entry['source'])
        if kind == 'elf64-aarch64':
            # Bind cross-package dependencies to the same audited stock,
            # not the ARM32 basename set used by libhyb.
            for needed in set(entry['needed']) - names[kind]:
                dep = shared64[needed]
                if digest((system / relative(dep['source'])).read_bytes()) != dep['sha256']:
                    raise ValueError('changed shared ARM64 input: ' + needed)
    return entries


def stage(system, out, gpu=None):
    system = system.resolve()
    out = out.absolute()
    if out.exists() or out.is_symlink():
        raise ValueError('output exists; no overwrite attempted')
    out = out.parent.resolve() / out.name
    if out == system or system in out.parents:
        raise ValueError('output must be outside stock input')
    entries = plan(system, gpu.resolve() if gpu else None)
    manifest = dict(device='jason', lock_sha256=digest(LOCK.read_bytes()),
                    status='source candidates; no target calibration/playback claim', files=[])
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.jason-audio-', dir=out.parent) as temp:
        prepared = Path(temp) / 'prepared'
        prepared.mkdir()
        for entry, destination, data in entries:
            target = prepared / 'root' / destination
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
            target.chmod(0o755 if destination.parts[0] == 'bin' else 0o644)
            if target.read_bytes() != data:
                raise RuntimeError('copy readback mismatch')
            manifest['files'].append(dict(source=entry['source'], destination='root/' + destination.as_posix(),
                                         sha256=entry['sha256'], bytes=entry['bytes']))
        (prepared / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        prepared.rename(out)
    return verify(out, gpu)


def verify(out, gpu=None):
    out = out.resolve()
    lock = json.loads(LOCK.read_text())
    manifest = json.loads((out / 'manifest.json').read_text())
    if manifest.get('lock_sha256') != digest(LOCK.read_bytes()):
        raise ValueError('stale audio manifest')
    expected = []
    for entry in lock['files']:
        name = 'root/' + relative(entry['destination']).as_posix()
        path = out / name
        if path.is_symlink() or out not in path.resolve().parents:
            raise ValueError('staged path escapes audio closure')
        data = path.read_bytes()
        validate(entry, data)
        if gpu and entry['format'] == 'elf32-arm':
            existing = gpu / relative(entry['destination'])
            if existing.exists() and existing.read_bytes() != data:
                raise ValueError('conflicting GPU dependency: ' + entry['destination'])
        expected.append(dict(source=entry['source'], destination=name,
                             sha256=entry['sha256'], bytes=entry['bytes']))
    if manifest.get('files') != expected:
        raise ValueError('audio manifest file list differs')
    actual = {p.relative_to(out).as_posix() for p in (out / 'root').rglob('*') if p.is_file()}
    if actual != {e['destination'] for e in expected}:
        raise ValueError('extra/missing audio files')
    print('VERIFIED {} pinned audio files; file checks do not prove audible output'.format(len(expected)))
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument('--system-root', type=Path)
    modes.add_argument('--verify-out', type=Path)
    parser.add_argument('--out', type=Path)
    parser.add_argument('--gpu-root', type=Path, help='existing jason-hyb/root; reject different shared inputs')
    args = parser.parse_args()
    if args.system_root and not args.out:
        parser.error('--system-root requires --out')
    if args.verify_out and args.out:
        parser.error('--verify-out cannot use --out')
    try:
        if args.verify_out:
            verify(args.verify_out, args.gpu_root)
        else:
            stage(args.system_root, args.out, args.gpu_root)
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, 'stage-jason-audio: ' + str(error) + '\n')


if __name__ == '__main__':
    main()
