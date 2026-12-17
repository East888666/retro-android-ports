#!/usr/bin/env python3
"""Stage Jason's pinned Pie ARM64 peripheral runtime; never execute/build/flash.

The input is the contents of the audited stock /system. ARM64 libraries stay
under one private root; they never replace KitKat ARM32 or the working GPU
closure. A probe interpreter may only be used for a temporary ADB test bundle.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import tempfile


ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / 'devices/jason/kitkat/peripherals/stock-20.2.25.json'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def relative(value):
    p = Path(value)
    if p.is_absolute() or '..' in p.parts or not p.parts:
        raise ValueError('unsafe relative path: ' + value)
    return p


def elf(data):
    if (len(data) < 64 or data[:6] != b'\x7fELF\x02\x01'
            or struct.unpack_from('<H', data, 18)[0] != 183):
        raise ValueError('expected little-endian AArch64 ELF')
    phoff = struct.unpack_from('<Q', data, 32)[0]
    size, count = struct.unpack_from('<HH', data, 54)
    if size != 56 or phoff + size * count > len(data):
        raise ValueError('invalid ELF program headers')
    result = []
    for i in range(count):
        kind, flags, off, va, pa, filesz, memsz, align = struct.unpack_from(
            '<IIQQQQQQ', data, phoff + i * size)
        if off + filesz > len(data):
            raise ValueError('ELF segment outside file')
        result.append((kind, off, filesz))
    return result


def interpreter(data, replacement=None):
    parts = [x for x in elf(data) if x[0] == 3]
    if not parts:
        return data
    if len(parts) != 1:
        raise ValueError('multiple PT_INTERP segments')
    _, off, length = parts[0]
    original = data[off:off + length].split(b'\0', 1)[0]
    if original != b'/system/bin/linker64':
        raise ValueError('unexpected stock interpreter: ' + repr(original))
    if replacement is None:
        return data
    encoded = replacement.encode('ascii') + b'\0'
    if not replacement.startswith('/data/local/tmp/') or len(encoded) > length:
        raise ValueError('probe interpreter must fit existing PT_INTERP under /data/local/tmp/')
    return data[:off] + encoded.ljust(length, b'\0') + data[off + length:]


def runtime_input(entry, data, probe_interpreter=None):
    """Keep the one pinned non-ELF policy distinct from executable inputs."""
    kind = entry.get('format', 'elf')
    if kind == 'elf':
        return interpreter(data, probe_interpreter)
    if (kind != 'ipc-security-config'
            or entry['source'] != 'vendor/etc/sec_config'
            or entry['destination'] != 'etc/sec_config' or entry['needed']):
        raise ValueError('unexpected non-ELF runtime input')
    if not data or b'\0' in data:
        raise ValueError('invalid IPC security config')
    data.decode('ascii')
    return data


def stage(system, out, probe_interpreter=None):
    system = system.resolve()
    out = out.absolute()
    if out.exists() or out.is_symlink():
        raise ValueError('output exists; no overwrite attempted')
    out = out.parent.resolve() / out.name
    if out == system or system in out.parents:
        raise ValueError('output must be outside input system root')
    lock = json.loads(LOCK.read_text())
    if digest((system / 'build.prop').read_bytes()) != lock['build_prop_sha256']:
        raise ValueError('build.prop differs from audited Jason 20.2.25')
    plan, destinations = [], set()
    for entry in lock['files']:
        source = system / relative(entry['source'])
        if system not in source.resolve().parents:
            raise ValueError('source resolves outside input: ' + str(source))
        destination = relative(entry['destination'])
        if destination.as_posix() in destinations:
            raise ValueError('duplicate destination: ' + str(destination))
        destinations.add(destination.as_posix())
        data = source.read_bytes()
        if len(data) != entry['bytes'] or digest(data) != entry['sha256']:
            raise ValueError('input differs from pinned stock file: ' + str(source))
        data = runtime_input(entry, data, probe_interpreter)
        plan.append((entry, destination, data))
    for entry, _, _ in plan:
        for needed in entry['needed']:
            if 'lib64/' + needed not in destinations:
                raise ValueError('unclosed DT_NEEDED: ' + needed)
    manifest = dict(device='jason', purpose='peripheral-runtime-candidates',
                    lock_sha256=digest(LOCK.read_bytes()),
                    probe_interpreter=probe_interpreter, files=[],
                    status='hash/ELF/dependency checks only; no hardware readiness claim')
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.jason-peripherals-', dir=out.parent) as tmp:
        prepared = Path(tmp) / 'prepared'
        prepared.mkdir()
        for entry, destination, data in plan:
            p = prepared / 'root' / destination
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
            p.chmod(0o755 if destination.parts[0] == 'bin' else 0o644)
            if digest(p.read_bytes()) != digest(data):
                raise RuntimeError('copy readback failed: ' + str(destination))
            manifest['files'].append(dict(source=entry['source'],
                destination='root/' + destination.as_posix(),
                source_sha256=entry['sha256'], sha256=digest(data), bytes=len(data)))
        (prepared / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        prepared.rename(out)
    print('Staged {} pinned runtime/config files: {}'.format(len(plan), out))
    if probe_interpreter:
        print('PROBE ONLY: copied executable PT_INTERP changed; not a production package.')
    print('No executable run, Android build, device access or flash performed.')
    return manifest


def verify_staged(out):
    """Reject probes, drift and extra runtime files before product packaging."""
    out = out.resolve()
    lock = json.loads(LOCK.read_text())
    manifest = json.loads((out / 'manifest.json').read_text())
    if (manifest.get('probe_interpreter') is not None
            or manifest.get('lock_sha256') != digest(LOCK.read_bytes())):
        raise ValueError('probe or stale peripheral manifest: ' + str(out))
    expected = {}
    for entry in lock['files']:
        name = 'root/' + relative(entry['destination']).as_posix()
        path = out / name
        if path.is_symlink() or out not in path.resolve().parents:
            raise ValueError('staged runtime path escapes closure: ' + name)
        data = path.read_bytes()
        if len(data) != entry['bytes'] or digest(data) != entry['sha256']:
            raise ValueError('staged file differs from pinned stock: ' + name)
        runtime_input(entry, data)
        expected[name] = dict(source=entry['source'], destination=name,
            source_sha256=entry['sha256'], sha256=entry['sha256'], bytes=len(data))
    records = manifest.get('files', [])
    if (len(records) != len(expected)
            or {x.get('destination') for x in records} != set(expected)
            or any(expected.get(x.get('destination')) != x for x in records)):
        raise ValueError('staged manifest file list differs from pinned closure')
    actual = {p.relative_to(out).as_posix() for p in (out / 'root').rglob('*') if p.is_file()}
    if actual != set(expected):
        raise ValueError('extra/missing peripheral runtime files')
    print('VERIFIED {} pinned production runtime/config files (not daemon readiness)'.format(len(expected)))
    return manifest


def main():
    p = argparse.ArgumentParser(description=__doc__)
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument('--system-root', type=Path)
    mode.add_argument('--verify-out', type=Path, help='verify an existing production stage only')
    p.add_argument('--out', type=Path)
    p.add_argument('--probe-interpreter', help='temporary /data/local/tmp/ ELF interpreter alias')
    args = p.parse_args()
    if args.verify_out and (args.out or args.probe_interpreter):
        p.error('--verify-out cannot be combined with --out or --probe-interpreter')
    if args.system_root and not args.out:
        p.error('--system-root requires --out')
    try:
        if args.verify_out:
            verify_staged(args.verify_out)
        else:
            stage(args.system_root, args.out, args.probe_interpreter)
    except (OSError, ValueError, RuntimeError, struct.error) as error:
        p.exit(1, 'stage-jason-peripherals: ' + str(error) + '\n')


if __name__ == '__main__':
    main()
