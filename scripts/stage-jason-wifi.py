#!/usr/bin/env python3
"""Stage the audited Jason 20.2.25 WLAN module/config; never execute or load it.

Use --system-root for the contents of the verified stock /system extraction.
Output must be a new directory, normally AOSP/vendor/xiaomi/jason-wifi.
This does not provide CNSS/QMI services or device-specific calibration.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import tempfile


INPUTS = {
    'vendor/lib/modules/qca_cld3_wlan.ko':
        '8632fe06bc55671522c6c74de41c77a10f507ee084ee005ae416b87f29834682',
    'vendor/etc/wifi/WCNSS_qcom_cfg.ini':
        '96e7e81ef125a99e920bf561d83b7dea6fe8d8de499899fdc70625932dba3879',
}


def stage(system, out):
    system, out = system.resolve(), out.absolute()
    if out.exists() or out.is_symlink():
        raise ValueError('output exists; choose a new directory, no overwrite attempted')
    # Resolve existing parent symlinks before checking the source boundary.
    out = out.parent.resolve() / out.name
    if system == out or system in out.parents:
        raise ValueError('output must be outside the input system root')
    files = []
    for relative, digest in INPUTS.items():
        p = system / relative
        if not p.is_file() or hashlib.sha256(p.read_bytes()).hexdigest() != digest:
            raise ValueError('input differs from audited 20.2.25: ' + str(p))
        files.append((p, digest))
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.jason-wifi-', dir=out.parent) as tmp:
        prepared = Path(tmp) / 'prepared'
        prepared.mkdir()
        manifest = {'device': 'jason', 'module_name': 'wlan',
                    'vermagic': '4.4.153-perf-g04eac49 SMP preempt mod_unload modversions aarch64',
                    'status': 'staged only; no load/firmware/QMI/RF test', 'files': []}
        for source, digest in files:
            target = prepared / source.name
            shutil.copyfile(source, target)
            target.chmod(0o644)
            if hashlib.sha256(target.read_bytes()).hexdigest() != digest:
                raise RuntimeError('staging readback failed: ' + source.name)
            manifest['files'].append({'name': source.name, 'sha256': digest})
        (prepared / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        prepared.rename(out)
    print('Staged and hash-verified WLAN inputs: ' + str(out))
    print('No module load, device write, build or flash performed.')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--system-root', type=Path, required=True)
    p.add_argument('--out', type=Path, required=True)
    args = p.parse_args()
    try:
        stage(args.system_root, args.out)
    except (OSError, ValueError, RuntimeError) as error:
        p.exit(1, 'stage-jason-wifi: ' + str(error) + '\n')


if __name__ == '__main__':
    main()
