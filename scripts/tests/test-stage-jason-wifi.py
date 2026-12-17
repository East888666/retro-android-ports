#!/usr/bin/env python3
"""Offline tests of audited WLAN staging. No ADB, module loading or builds."""
import argparse
import contextlib
import hashlib
import io
from pathlib import Path
import runpy
import shutil
import tempfile

ROOT = Path(__file__).resolve().parents[2]
api = runpy.run_path(str(ROOT / 'scripts/stage-jason-wifi.py'))
stage, inputs = api['stage'], api['INPUTS']


def rejected(source, output):
    try:
        stage(source, output)
    except (OSError, ValueError):
        return
    raise AssertionError('unsafe input/output accepted: ' + str(output))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--system-root', type=Path, required=True)
    source = p.parse_args().system_root.resolve()
    with tempfile.TemporaryDirectory(prefix='jason-wifi-test-') as temp:
        temp = Path(temp)
        with contextlib.redirect_stdout(io.StringIO()):
            stage(source, temp / 'good')
        before = {f.name: f.read_bytes() for f in (temp / 'good').iterdir()}
        for relative, expected in inputs.items():
            assert hashlib.sha256((temp / 'good' / Path(relative).name).read_bytes()).hexdigest() == expected
        rejected(source, temp / 'good')
        assert before == {f.name: f.read_bytes() for f in (temp / 'good').iterdir()}
        bad = temp / 'bad'
        for relative in inputs:
            target = bad / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source / relative, target)
        first = bad / next(iter(inputs))
        data = first.read_bytes()
        first.write_bytes(bytes([data[0] ^ 1]) + data[1:])
        rejected(bad, temp / 'bad-output')
        assert not (temp / 'bad-output').exists()
        rejected(temp / 'missing', temp / 'missing-output')
        rejected(bad, bad / 'inside')
        (temp / 'alias').symlink_to(bad, target_is_directory=True)
        rejected(bad, temp / 'alias' / 'inside-via-parent-symlink')
        (temp / 'dangling').symlink_to(temp / 'absent')
        rejected(source, temp / 'dangling')
        assert not any(p.name.startswith('.jason-wifi-') for p in temp.iterdir())
    print('PASS audited staging/readback; rejects existing, modified, missing, '
          'nested and symlinked output; input system unchanged')


if __name__ == '__main__':
    main()
