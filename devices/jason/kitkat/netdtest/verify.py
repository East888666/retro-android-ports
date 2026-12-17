#!/usr/bin/env python3
"""Audit saved jason-netdtest evidence without accessing the phone."""
import argparse
import hashlib
import importlib.util
import json
import re
from pathlib import Path


def read(path):
    return path.read_text(encoding='utf-8-sig').replace('\r', '')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bundle', required=True, type=Path)
    parser.add_argument('--logs', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    bundle, logs = args.bundle.resolve(), args.logs.resolve()
    spec = importlib.util.spec_from_file_location(
        'framework_bundle', Path(__file__).resolve().parent.parent/'frameworktest/prepare-bundle.py')
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    manifest = json.loads(read(bundle/'manifest.json'))
    require(manifest == json.loads(read(logs/'manifest.json')), 'manifest mismatch')
    paths = {f['path'] for f in manifest['files']}
    require(len(paths) == len(manifest['files']), 'duplicate candidate path')
    for f in manifest['files']:
        local = bundle/f['path']
        require(sha(local) == sha(logs/'readback'/Path(f['path']).name) == f['sha256'], f['path'])
        require(local.stat().st_size == f['bytes'], 'candidate size '+f['path'])
        require(helper.needed(local) == f['needed'], 'ELF closure '+f['path'])
        require(all('lib/'+n in paths for n in f['needed']), 'unclosed dependency '+f['path'])
    for f in manifest['systemInputs']:
        for phase in ('before', 'after'):
            require(sha(logs/('system-'+phase+'-'+Path(f['path']).name)) == f['sha256'], f['path'])
    unchanged = ['mounts', 'netns', 'sockets', 'properties', 'interfaces', 'routes',
                 'ipv6-routes', 'rules', 'ipv6-rules', 'links', 'addresses', 'ipv6-addresses',
                 'forwarding', 'accept-ra', 'ip-tables', 'ip6-tables', 'cgroups']
    for name in unchanged:
        require(read(logs/(name+'-before.txt')) == read(logs/(name+'-after.txt')), 'changed global '+name)
    rules = []
    for path in sorted(logs.glob('*tables-*-before.txt')):
        require(read(path) == read(path.with_name(path.name.replace('-before', '-after'))), path.name)
        rules.append(path.name.removesuffix('-before.txt'))
    out = logs/'device-output'
    private_ns = read(out/'private-net.ns').strip()
    init_ns = read(out/'init-net.ns').strip()
    require(private_ns != init_ns, 'network namespace not isolated')
    require(init_ns == read(logs/'netns-before.txt').strip(), 'wrong init netns')
    initial_interfaces = re.findall(r'^\s*([^\s:]+):', read(out/'private-dev-initial.txt'), re.M)
    require('lo' in initial_interfaces and set(initial_interfaces) <= {'lo', 'sit0', 'ip6tnl0'}, 'private hardware interface')
    test = read(logs/'test.txt')
    mounts = read(out/'private-mounts.txt').splitlines()
    for target, kind in (('/sys', 'sysfs'), ('/dev/socket', 'tmpfs')):
        matching = [line for line in mounts if line.split()[4] == target and ' - '+kind+' ' in line]
        require(bool(matching), 'missing private mount '+target)
        if target != '/dev/socket':
            require('ro' in matching[-1].split()[5].split(','), 'writable '+target)
    qtaguid = [line for line in mounts if line.split()[4].endswith('/net/xt_qtaguid') and ' - tmpfs ' in line]
    require('QTAGUID absent in private network namespace' in test or
            (bool(qtaguid) and 'ro' in qtaguid[-1].split()[5].split(',')), 'shared qtaguid exposed')
    require(not re.search(r'^(FAIL|REFUSE)\b', test, re.M), 'native failure')
    probe_only = 'PASS netns probe:' in test
    result = {'mode': 'namespace-probe' if probe_only else 'real-netd',
              'candidateHashes': len(manifest['files']), 'installedInputs': len(manifest['systemInputs']),
              'initNetworkNamespace': init_ns, 'privateNetworkNamespace': private_ns,
              'privateInterfaces': initial_interfaces, 'globalStateUnchanged': unchanged,
              'globalFirewallRuleSetsUnchanged': rules, 'logs': str(logs)}
    if not probe_only:
        require('PASS netd gate:' in test and 'PASS netd owned descendants reaped' in test, 'missing cleanup pass')
        require(re.findall(r'^PASS real netd read-only queries round=(\d+)$', test, re.M) == ['0','1','2'], 'query rounds')
        owned = re.search(r'^OWNED netd supervisor=(\d+) netd=(\d+)$', test, re.M)
        require(owned is not None, 'missing owned PIDs')
        pids = dict(zip(('supervisor', 'netd'), map(int, owned.groups())))
        after_pids = {int(m[1]) for line in read(logs/'ps-after.txt').splitlines()
                      if (m := re.match(r'^\S+\s+(\d+)\s+', line))}
        require(not set(pids.values()) & after_pids, 'owned PIDs survived')
        require(read(out/'netd-net.ns').strip() == private_ns, 'daemon wrong netns')
        require(int(re.search(r'^PPid:\s+(\d+)', read(out/'netd.status'), re.M)[1]) == pids['supervisor'], 'daemon wrong parent')
        remote = read(logs/'remote.txt').strip()
        maps = read(out/'netd.maps')
        netd = next(f for f in manifest['files'] if f['path'] == 'netd')
        # KitKat's linker provides synthetic libdl; its stub ELF is not mapped.
        mapped = [remote+'/netd']+[remote+'/lib/'+n for n in netd['needed'] if n != 'libdl.so']
        require(all(path in maps for path in mapped), 'candidate netd/library mapping missing')
        inventory = []
        for round in range(3):
            interface = read(out/('interface-%d.txt' % round))
            require('200 0 Interface list completed' in interface, 'interface command failure')
            names = re.findall(r'^110 0 (\S+)$', interface, re.M)
            require('lo' in names and set(names) <= set(initial_interfaces)|{'bonding_masters'}, 'netd inventory mismatch')
            require('211 0 Forwarding disabled' in read(out/('forwarding-%d.txt' % round)), 'forwarding query failed')
            require('213 0 00:00:00:00:00:00 0.0.0.0 0 down loopback' in read(out/('loopback-%d.txt' % round)), 'loopback query failed')
            inventory.append(names)
        require(read(out/'private-default-accept-ra.txt').strip() == '2', 'netd RA initialization absent')
        require(read(out/'private-forwarding-before.txt') == read(out/'private-forwarding-after.txt'), 'private forwarding changed')
        require(read(out/'private-routes-before.txt') == read(out/'private-routes-after.txt'), 'private route table changed')
        final = read(out/'private-mounts-final.txt').splitlines()
        for name in ('iptables','ip6tables','ip','tc'):
            matching = [line for line in final if line.split()[4] == '/system/bin/'+name]
            require(bool(matching) and 'ro' in matching[-1].split()[5].split(','), 'helper bind missing '+name)
        unix = read(out/'private-unix.txt')
        require(all('/dev/socket/'+name in unix for name in ('netd','dnsproxyd','mdns')), 'daemon socket missing')
        require('property_service' not in unix, 'property socket exposed')
        kernel = read(logs/'dmesg.txt')
        pid_logs = [line for line in kernel.splitlines() if '[%d]:' % pids['netd'] in line]
        require(any('Netd 1.0 starting' in line for line in pid_logs), 'missing real netd startup')
        result.update(ownedPids=pids, mappedCandidates=mapped, commandInventory=inventory,
                      privateDefaultAcceptRaBefore=read(out/'private-default-accept-ra-before.txt').strip(),
                      privateDefaultAcceptRaAfter='2', daemonKernelLogs=pid_logs,
                      limitations=['No framework or NetworkManagementService integration',
                                   'No physical network, storage or MIUI test',
                                   'Stock netd also lists bonding_masters sysfs attribute',
                                   'No optional libnetcmdiface or NETLINK_NFLOG quota2 logging'])
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
