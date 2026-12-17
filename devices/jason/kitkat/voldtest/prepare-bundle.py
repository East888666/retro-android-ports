#!/usr/bin/env python3
"""Collect the isolated real-vold diagnostic without rebuilding system images."""
import argparse
import importlib.util
import json
import shutil
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', required=True, type=Path)
    parser.add_argument('--destination', required=True, type=Path)
    args = parser.parse_args()
    spec = importlib.util.spec_from_file_location(
        'framework_bundle', Path(__file__).resolve().parent.parent/'frameworktest/prepare-bundle.py')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    system, dest = args.out.resolve(), args.destination.resolve()
    dest.mkdir(parents=True, exist_ok=False)
    (dest/'lib').mkdir()
    seeds = ['bin/'+name for name in ('jason-voldtest', 'vold', 'vdc')]
    queue, copied, files = list(seeds), set(), []
    while queue:
        source = queue.pop(0)
        if source in copied:
            continue
        copied.add(source)
        path = system/source
        deps = helper.needed(path)
        name = source if source.startswith('lib/') else Path(source).name
        shutil.copyfile(path, dest/name)
        entry = helper.metadata(path, name)
        entry['needed'] = deps
        files.append(entry)
        queue.extend('lib/'+name for name in deps)
    shutil.copyfile(system.parent/'root/fstab.qcom', dest/'fstab.diagnostic')
    files.append(helper.metadata(dest/'fstab.diagnostic', 'fstab.diagnostic'))
    inputs = [helper.metadata(system/'bin'/name, '/system/bin/'+name)
              for name in ('iptables', 'ip6tables', 'ip', 'tc', 'linker')]
    inputs.append(helper.metadata(system.parent/'root/fstab.qcom', '/fstab.qcom'))
    manifest = {'purpose': 'AOSP 4.4.4 real vold read-only gate with empty nodev storage and no managed volumes',
                'files': files, 'systemInputs': inputs}
    (dest/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n', encoding='utf-8')
    print('Prepared %d candidates and %d installed-input checks at %s' %
          (len(files), len(inputs), dest))


if __name__ == '__main__':
    main()
