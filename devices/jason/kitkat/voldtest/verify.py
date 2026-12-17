#!/usr/bin/env python3
"""Audit real-vold saved evidence; reusable storage guards for the joint gate."""
import argparse
import hashlib
import importlib.util
import json
import re
from pathlib import Path


def read(path):
    return path.read_text(encoding='utf-8-sig').replace('\r','')


def require(value,message):
    if not value:
        raise ValueError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def audit_storage(out,test):
    mounts=read(out/'storage-mounts-final.txt').splitlines()
    for target in ('/sys/block','/sys/class/block','/sys/dev/block','/dev/block','/mnt','/data/app-asec'):
        matching=[line for line in mounts if line.split()[4]==target and ' - tmpfs ' in line]
        require(matching,'private storage mount '+target)
        require({'ro','nodev'} <= set(matching[-1].split()[5].split(',')),'storage mount flags '+target)
    fstab=read(out/'storage-fstab.txt')
    entries=[line.split() for line in fstab.splitlines() if line.strip() and not line.startswith('#')]
    require(entries==[['/dev/block/platform/soc/c0c4000.sdhci/by-name/system','/system','ext4','ro,barrier=1,discard','wait']], 'diagnostic fstab')
    require('PASS storage guards:' in test,'storage guards not acknowledged')
    status=read(out/'vold.status')
    denied=(1<<21)|(1<<17)|(1<<16)|(1<<22)|(1<<27)
    caps={}
    for kind in ('CapEff','CapPrm','CapBnd'):
        match=re.search(r'^'+kind+r':\s+([0-9a-f]+)$',status,re.M)
        require(match,'missing '+kind)
        caps[kind]=match[1]
        require(int(match[1],16)&denied==0,'dangerous vold capabilities '+kind)
    # This downstream 3.18 status file omits NoNewPrivs. The launcher checks
    # PR_SET_NO_NEW_PRIVS before exec; do not invent a kernel readback field.
    nnp=re.search(r'^NoNewPrivs:\s+(\d+)$',status,re.M)
    if nnp:
        require(nnp[1]=='1','vold no_new_privs unset')
    return {'mountsReadOnlyNodev':True,'managedVolumes':0,'capabilities':caps,
            'deniedCapabilities':['SYS_ADMIN','SYS_RAWIO','SYS_MODULE','SYS_BOOT','MKNOD'],
            'noNewPrivsKernelStatus':None if nnp is None else int(nnp[1])}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bundle',required=True,type=Path)
    parser.add_argument('--logs',required=True,type=Path)
    parser.add_argument('--output',required=True,type=Path)
    args=parser.parse_args();bundle=args.bundle.resolve();logs=args.logs.resolve();out=logs/'device-output'
    helper_spec=importlib.util.spec_from_file_location('bundle',Path(__file__).resolve().parent.parent/'frameworktest/prepare-bundle.py')
    helper=importlib.util.module_from_spec(helper_spec);helper_spec.loader.exec_module(helper)
    manifest=json.loads(read(bundle/'manifest.json'))
    require(manifest==json.loads(read(logs/'manifest.json')),'manifest')
    paths={f['path'] for f in manifest['files']}
    require(len(paths)==len(manifest['files']),'duplicate candidates')
    for f in manifest['files']:
        path=bundle/f['path']
        require(sha(path)==sha(logs/'readback'/Path(f['path']).name)==f['sha256'],f['path'])
        require(path.stat().st_size==f['bytes'],'size '+f['path'])
        if 'needed' in f:
            require(helper.needed(path)==f['needed'],'ELF '+f['path'])
            require(all('lib/'+n in paths for n in f['needed']),'closure '+f['path'])
    for f in manifest['systemInputs']:
        for phase in ('before','after'):
            require(sha(logs/('system-'+phase+'-'+Path(f['path']).name))==f['sha256'],f['path'])
    unchanged=['mounts','netns','sockets','properties','interfaces','routes','ipv6-routes','rules','ipv6-rules',
               'links','addresses','ipv6-addresses','forwarding','accept-ra','ip-tables','ip6-tables','cgroups',
               'block-nodes','sys-block','mnt','app-asec']
    for name in unchanged:
        require(read(logs/(name+'-before.txt'))==read(logs/(name+'-after.txt')),'global '+name)
    firewall=[]
    for path in sorted(logs.glob('*tables-*-before.txt')):
        require(read(path)==read(path.with_name(path.name.replace('-before','-after'))),path.name)
        firewall.append(path.name.removesuffix('-before.txt'))
    test=read(logs/'test.txt')
    require(not re.search(r'^(FAIL|REFUSE)\b',test,re.M),'native failure')
    require('PASS vold gate:' in test and 'PASS vold owned descendants reaped' in test,'cleanup')
    require(re.findall(r'^PASS real vold volume/asec queries round=(\d+)',test,re.M)==['0','1','2'],'query rounds')
    owned=re.search(r'^OWNED vold supervisor=(\d+) vold=(\d+)',test,re.M);require(owned,'owned PIDs')
    pids=dict(zip(('supervisor','vold'),map(int,owned.groups())))
    after={int(m[1]) for line in read(logs/'ps-after.txt').splitlines() if (m:=re.match(r'^\S+\s+(\d+)\s+',line))}
    require(not set(pids.values())&after,'process survived')
    private=read(out/'private-net.ns').strip()
    require(private!=read(out/'init-net.ns').strip(),'shared netns')
    require(private==read(out/'vold-net.ns').strip(),'vold netns')
    require(read(out/'init-net.ns').strip()==read(logs/'netns-before.txt').strip(),'init netns')
    require(int(re.search(r'^PPid:\s+(\d+)',read(out/'vold.status'),re.M)[1])==pids['supervisor'],'vold parent')
    remote=read(logs/'remote.txt').strip();vold=next(f for f in manifest['files'] if f['path']=='vold')
    require(all(path in read(out/'vold.maps') for path in [remote+'/vold']+[remote+'/lib/'+n for n in vold['needed'] if n!='libdl.so']),'candidate mappings')
    for round in range(3):
        require(read(out/('volume-%d.txt'%round)).strip()=='200 0 Volumes listed.','unexpected volume inventory')
        require(read(out/('asec-%d.txt'%round)).strip()=='200 0 asec operation succeeded','unexpected ASEC inventory')
    require('property_service' not in read(out/'private-unix.txt'),'property socket exposed')
    require('PASS private storage inventories remain empty after real vold' in test,'post-run empty inventories')
    kernel=[line for line in read(logs/'dmesg.txt').splitlines() if 'Vold[%d]:'%pids['vold'] in line]
    require(any('Vold 2.1 (the revenge) firing up' in line for line in kernel),'real vold startup')
    require(not any('Error reading configuration' in line or 'failed to open /fstab' in line for line in kernel),'fstab parse failure')
    result={'mode':'real-vold-empty-storage','candidateHashes':len(paths),'installedInputs':len(manifest['systemInputs']),
            'ownedPids':pids,'privateNetworkNamespace':private,'globalStateUnchanged':unchanged,
            'globalFirewallRuleSetsUnchanged':firewall,'storageGuards':audit_storage(out,test),'kernelLogs':kernel,
            'logs':str(logs),'limitations':['No real volume/ASEC mount or storage hardware test','No framework/MIUI integration in this standalone run']}
    args.output.parent.mkdir(parents=True,exist_ok=True);args.output.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(json.dumps(result,indent=2))


if __name__=='__main__':
    main()
