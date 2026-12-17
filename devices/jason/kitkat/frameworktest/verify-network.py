#!/usr/bin/env python3
"""Independently audit a saved bounded framework/netd run; no device access."""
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


def require(value, message):
    if not value:
        raise ValueError(message)


def properties(path):
    return dict(re.findall(r'^\[([^\]]+)\]: \[(.*)\]$', read(path), re.M))


def audit_capture_pairs(out, prefix=''):
    observer = read(out/(prefix+'home-capture.txt'))
    require('PASS home observer: 3 read-only captures + 3 fb0 RGB matches; no layer/transaction/property writes' in observer, 'scene observer completion')
    frames = re.findall(r'^PASS home observer frame=(\d) rgb_hash=([0-9a-f]+) lit=(\d+) matched_pixels=2073600 yoffset=(\d+)$',observer,re.M)
    require([f[0] for f in frames]==['0','1','2'], 'three full scene RGB matches')
    captures = []
    for round, rgb_hash, lit, offset in frames:
        capture = (out/(prefix+'home-%02d.ppm'%int(round))).read_bytes()
        scanout = (out/(prefix+'home-fb-%02d.ppm'%int(round))).read_bytes()
        header = b'P6\n1080 1920\n255\n'
        require(capture.startswith(header) and len(capture)==len(header)+1080*1920*3, 'scene PPM layout/size')
        require(capture==scanout, 'saved capture/scanout RGB mismatch')
        pixels = memoryview(capture)[len(header):]
        nonblack = sum(r>3 or g>3 or b>3 for r,g,b in zip(pixels[::3],pixels[1::3],pixels[2::3]))
        fnv = 1469598103934665603
        for byte in pixels:
            fnv = ((fnv ^ byte)*1099511628211) & 0xffffffffffffffff
        require(nonblack>50 and nonblack==int(lit) and fnv==int(rgb_hash,16), 'independently recomputed scene pixels')
        captures.append({'round':int(round),'width':1080,'height':1920,'matchedRgbPixels':1080*1920,
                         'nonblackPixels':nonblack,'yoffset':int(offset),'ppmSha256':hashlib.sha256(capture).hexdigest()})
    return captures


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bundle', required=True, type=Path)
    parser.add_argument('--logs', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--require-media-device-audit', action='store_true', help='require the later per-node and open-FD media guard evidence')
    parser.add_argument('--require-home-ready', action='store_true', help='require three actual foreground Home/AMS rounds, not only the zygote-client test')
    parser.add_argument('--require-home-capture', action='store_true', help='also require three saved passive Home/SF and fb0 RGB pairs')
    parser.add_argument('--require-display-session', action='store_true', help='require a sustained display wake lock and matching pixels after the 60-second idle timeout')
    args = parser.parse_args()
    if args.require_display_session:
        args.require_home_capture = True
    if args.require_home_capture:
        args.require_home_ready = True
    bundle, logs = args.bundle.resolve(), args.logs.resolve()
    out = logs/'device-output'
    spec = importlib.util.spec_from_file_location('bundle', Path(__file__).with_name('prepare-bundle.py'))
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    manifest = json.loads(read(bundle/'manifest.json'))
    require(manifest == json.loads(read(logs/'manifest.json')), 'manifest mismatch')
    if 'probeClasses' in manifest:
        require(set(manifest['probeClasses']) <= helper.defined_classes(bundle/'probe.jar'), 'missing DEX class definitions')
    paths = {f['path'] for f in manifest['files']}
    require(len(paths) == len(manifest['files']), 'duplicate paths')
    for f in manifest['files']:
        path = bundle/f['path']
        require(sha(path) == sha(logs/'readback'/Path(f['path']).name) == f['sha256'], f['path'])
        require(path.stat().st_size == f['bytes'], 'size '+f['path'])
        if 'needed' in f:
            require(helper.needed(path) == f['needed'], 'ELF '+f['path'])
            require(all('lib/'+n in paths for n in f['needed']), 'closure '+f['path'])
    for f in manifest['systemInputs']:
        require(sha(logs/'system-inputs'/Path(f['path']).name) == f['sha256'], f['path'])
        if f['path'].startswith('/system/bin/') or f['path']=='/fstab.qcom':
            for phase in ('before', 'after'):
                require(sha(logs/('network-system-'+phase+'-'+Path(f['path']).name)) == f['sha256'], f['path'])
    unchanged = ['mounts','netns','sockets','properties','interfaces','routes','ipv6-routes',
                 'rules','ipv6-rules','links','addresses','ipv6-addresses','forwarding','accept-ra',
                 'ip-tables','ip6-tables','cgroups']
    for name in unchanged:
        require(read(logs/('net-'+name+'-before.txt')) == read(logs/('net-'+name+'-after.txt')), 'global '+name)
    for name in ('usr','input','sockets','mounts','persist-dalvik'):
        require(read(logs/(name+'-before.txt')) == read(logs/(name+'-after.txt')), 'global '+name)
    require(sha(logs/'egl-before.so') == sha(logs/'egl-after.so'), 'global EGL')
    firewall = []
    for path in sorted(logs.glob('net-*tables-*-before.txt')):
        require(read(path) == read(path.with_name(path.name.replace('-before','-after'))), path.name)
        firewall.append(path.name.removeprefix('net-').removesuffix('-before.txt'))
    test = read(logs/'test.txt')
    application = 'PASS application/system_server gate:' in test
    keystore = application or 'PASS keystore/system_server gate:' in test
    media = keystore or 'PASS media/system_server gate:' in test
    storage = media or 'PASS storage/system_server gate:' in test
    require(not re.search(r'^(FAIL|REFUSE)\b', test, re.M), 'native failure')
    require(('PASS application/system_server gate:' if application else 'PASS keystore/system_server gate:' if keystore else 'PASS media/system_server gate:' if media else 'PASS storage/system_server gate:' if storage else 'PASS network/system_server gate:') in test
            and 'PASS framework owned descendants reaped' in test, 'cleanup')
    for pattern in (r'^PASS remote NMS/netd queries round=(\d+)$', r'^PASS read-only query round=(\d+)$'):
        require(re.findall(pattern, test, re.M) == ['0','1','2'], 'three query rounds')
    owned = re.search(r'^OWNED systemserver supervisor=(\d+) servicemanager=(\d+) installd=(\d+) zygote=(\d+)$', test, re.M)
    require(owned, 'owned main processes')
    pids = dict(zip(('supervisor','servicemanager','installd','zygote'), map(int, owned.groups())))
    for name, pattern in {
        'system_server': r'^SYSTEM_SERVER bootstrap pid=(\d+)',
        'surfaceflinger': r'^OWNED display surfaceflinger=(\d+)',
        'healthd': r'^OWNED battery healthd=(\d+)',
        'netd': r'^OWNED network netd=(\d+)',
        'properties': r'^OWNED properties pid=(\d+)',
    }.items():
        match = re.search(pattern, test, re.M)
        require(match, 'PID '+name)
        pids[name] = int(match[1])
    if storage:
        match = re.search(r'^OWNED storage vold=(\d+)', test, re.M)
        require(match, 'owned vold PID')
        pids['vold'] = int(match[1])
    if media:
        match = re.search(r'^OWNED media mediaserver=(\d+)', test, re.M)
        require(match, 'owned mediaserver PID')
        pids['mediaserver'] = int(match[1])
    if keystore:
        match = re.search(r'^OWNED keystore pid=(\d+)', test, re.M)
        require(match, 'owned keystore PID')
        pids['keystore'] = int(match[1])
    if application:
        match = re.search(r'^OWNED application probe=(\d+) zygote=(\d+)',test,re.M)
        require(match and int(match[2])==pids['zygote'], 'app probe parent declaration')
        pids['appProbe'] = int(match[1])
        for match in re.finditer(r'^OWNED application resident=(\d+) zygote=(\d+)',test,re.M):
            require(int(match[2])==pids['zygote'], 'resident parent declaration')
            pids['residentApp'+match[1]] = int(match[1])
    holder = re.search(r'^OWNED display holder=(\d+)$', test, re.M)
    if holder:
        pids['displayHolder'] = int(holder[1])
    require(not args.require_display_session or holder, 'display wake-lock holder PID')
    after = {int(m[1]) for line in read(logs/'net-ps-after.txt').splitlines()
             if (m := re.match(r'^\S+\s+(\d+)\s+',line))}
    require(not set(pids.values()) & after, 'owned processes survived')
    private_ns = read(out/'private-net.ns').strip()
    require(private_ns != read(out/'init-net.ns').strip(), 'shared netns')
    require(read(out/'init-net.ns').strip() == read(logs/'net-netns-before.txt').strip(), 'init netns')
    require(read(out/'netd-net.ns').strip() == read(out/'system-server-net.ns').strip() == private_ns, 'joint netns')
    names = re.findall(r'^\s*([^\s:]+):',read(out/'private-dev-initial.txt'),re.M)
    require('lo' in names and set(names) <= {'lo','sit0','ip6tnl0'}, 'hardware interface exposed')
    for filename, parent, uid in (('netd.status','supervisor',0),('system-server.status','zygote',1000)):
        status = read(out/filename)
        require(int(re.search(r'^PPid:\s+(\d+)',status,re.M)[1]) == pids[parent], 'parent '+filename)
        require(int(re.search(r'^Uid:\s+(\d+)',status,re.M)[1]) == uid, 'UID '+filename)
    remote = read(logs/'remote.txt').strip()
    netd = next(f for f in manifest['files'] if f['path']=='netd')
    mapped = [remote+'/netd']+[remote+'/lib/'+n for n in netd['needed'] if n!='libdl.so']
    require(all(path in read(out/'netd.maps') for path in mapped), 'candidate netd mapping')
    require(remote+'/lib/libandroid_servers.so' in read(out/'system-server.maps'), 'candidate JNI')
    mounts = read(out/'private-mounts-final.txt').splitlines()
    self_exec = re.search(r'^PASS readonly app_process self-reexec bind candidate_inode=(\d+) original_inode=(\d+)$',test,re.M)
    if self_exec:
        require(sha(logs/'app-process-before.elf') == sha(logs/'app-process-after.elf'), 'global app_process changed')
        matching = [line for line in mounts if line.split()[4]=='/system/bin/app_process']
        require(matching and 'ro' in matching[-1].split()[5].split(','), 'private app_process bind missing')
        require(matching[-1].split()[3].endswith(remote.removeprefix('/data')+'/app_process'), 'wrong self-exec bind source')
        mapped_app = [line for line in read(out/'system-server.maps').splitlines() if line.split()[-1].endswith('/app_process')]
        require(mapped_app and all(line.split()[4] == self_exec[1] for line in mapped_app), 'self-exec mapped wrong inode')
    for target in ('/sys','/dev/__properties__','/system/bin/iptables','/system/bin/ip6tables','/system/bin/ip','/system/bin/tc'):
        matching = [line for line in mounts if line.split()[4]==target]
        require(matching and 'ro' in matching[-1].split()[5].split(','), 'readonly bind '+target)
    private = properties(out/'properties-private-final.txt')
    global_props = properties(logs/'net-properties-before.txt')
    require(properties(out/'properties-seed.txt') == global_props, 'seed differs from real properties')
    require(private.get('debug.jason.private')=='isolated' and private.get('debug.jason.query')=='readback', 'private readback')
    require('debug.jason.private' not in global_props and 'debug.jason.query' not in global_props, 'canary already global')
    require(private.get('persist.sys.dalvik.vm.lib')=='libdvm.so', 'private Dalvik property')
    property_log = read(out/'property-service.log')
    require(re.search(r'^SET uid=1000 pid=%d persist.sys.dalvik.vm.lib=libdvm.so result=0$' % pids['system_server'],property_log,re.M), 'actual system_server property write')
    kernel = read(logs/'dmesg.txt')
    traces = read(out/'traces.txt')
    trace = re.search(r'^----- pid %d\b.*?^----- end %d -----' %
                      (pids['system_server'],pids['system_server']),traces,re.M|re.S)
    require(trace, 'missing current-PID system_server trace (old traces may be appended)')
    main_thread = re.search(r'^"main".*?(?=^"|\Z)',trace[0],re.M|re.S)
    require(main_thread, 'current main thread not captured')
    server_lines = [line for line in kernel.splitlines() if 'SystemServer[%d]:' % pids['system_server'] in line]
    require(any('NetworkStats Service' in line for line in server_lines), 'did not pass NMS connection')
    require(any('Netd[%d]: Netd 1.0 starting' % pids['netd'] in line for line in kernel.splitlines()), 'real netd startup')
    for round in range(3):
        require('PASS queries: remote Activity/Package/Display/Input' in read(out/('query-%d.txt'%round)), 'framework round')
        require('PASS network: real remote NMS/netd' in read(out/('network-%d.txt'%round)), 'NMS round')
    result = {'mode':'real-framework-netd-vold' if storage else 'real-framework-netd','candidateHashes':len(paths),'installedInputs':len(manifest['systemInputs']),
              'ownedPids':pids,'privateNetworkNamespace':private_ns,'privateInterfaces':names,
              'globalStateUnchanged':unchanged,'globalFirewallRuleSetsUnchanged':firewall,
              'privatePropertyChanges':{k:v for k,v in private.items() if global_props.get(k)!=v},
              'systemServerStages':server_lines,'logs':str(logs),
              'currentSystemServerMainThread':main_thread[0].strip(),
              'candidateAppProcessSelfExecBound':self_exec is not None,
              'limitations':['No vold or physical storage integration','No physical network test',
                             'Private property store has no init triggers or persistence','No launcher/MIUI runtime test']}
    if not self_exec:
        result['limitations'].append('Historical run: ARM app_process re-exec used installed executable, not the new candidate')
    if storage:
        storage_spec = importlib.util.spec_from_file_location('storage',Path(__file__).resolve().parent.parent/'voldtest/verify.py')
        storage_helper = importlib.util.module_from_spec(storage_spec)
        storage_spec.loader.exec_module(storage_helper)
        result['storageGuards'] = storage_helper.audit_storage(out,test)
        for name in ('block-nodes','sys-block','mnt','app-asec'):
            require(read(logs/('net-'+name+'-before.txt')) == read(logs/('net-'+name+'-after.txt')), 'global storage '+name)
        require(read(out/'vold-net.ns').strip() == private_ns, 'vold wrong namespace')
        require(int(re.search(r'^PPid:\s+(\d+)',read(out/'vold.status'),re.M)[1]) == pids['supervisor'], 'vold wrong parent')
        require(any('Notification Manager' in line for line in server_lines), 'ASEC wait not passed')
        require('PASS MountService connected to real isolated vold; ASEC scan returned; NotificationManager registered' in test, 'MountService gate')
        for round in range(3):
            require('PASS storage: real remote MountService/vold' in read(out/('network-%d.txt'%round)), 'MountService query round')
        require(sha(out/'storage-fstab.txt') == sha(bundle/'fstab.diagnostic'), 'private fstab mapping')
        vold = next(f for f in manifest['files'] if f['path']=='vold')
        require(all(path in read(out/'vold.maps') for path in [remote+'/vold']+[remote+'/lib/'+n for n in vold['needed'] if n!='libdl.so']), 'candidate vold mappings')
        require(any('Vold[%d]: Vold 2.1 (the revenge) firing up' % pids['vold'] in line for line in kernel.splitlines()), 'real vold startup')
        result['limitations'][0] = 'No physical storage/ASEC mount test; diagnostic inventories are empty'
    if media:
        result['mode'] = 'real-framework-netd-vold-media-discard'
        require(self_exec is not None, 'media gate requires candidate absolute app_process')
        for name in ('media-dev','media-hw','media-etc','kmsg-node'):
            require(read(logs/('net-'+name+'-before.txt')) == read(logs/('net-'+name+'-after.txt')), 'global '+name)
        require(re.findall(r'^PASS remote audio \+ discard PCM round=(\d+)$',test,re.M) == ['0','1','2'], 'three media rounds')
        require('PASS AudioService constructor returned; real remote audio + discard PCM: 3 rounds; no physical audio test' in test, 'AudioService constructor')
        media_log = read(out/'mediaserver.log')
        require('PASS media guards: uid=1013 groups=none caps=0 no_new_privs=1;' in media_log, 'media native guard')
        media_status = read(out/'mediaserver-final.status')
        require(int(re.search(r'^PPid:\s+(\d+)',media_status,re.M)[1]) == pids['supervisor'], 'media parent')
        for kind in ('Uid','Gid'):
            require(re.findall(r'^'+kind+r':\s+(.*)$',media_status,re.M)[0].split() == ['1013']*4, 'media '+kind)
        require(not re.search(r'^Groups:\s*\d',media_status,re.M), 'media supplementary groups')
        for kind in ('CapInh','CapPrm','CapEff','CapBnd'):
            require(int(re.search(r'^'+kind+r':\s+([0-9a-f]+)',media_status,re.M)[1],16) == 0, 'media '+kind)
        no_new_privs = re.search(r'^NoNewPrivs:\s+(\d+)$',media_status,re.M)
        require(no_new_privs is None or no_new_privs[1]=='1', 'media NoNewPrivs not set')
        media_maps = read(out/'mediaserver-final.maps')
        exe = next(f for f in manifest['files'] if f['path']=='mediaserver')
        require(all(path in media_maps for path in [remote+'/mediaserver']+[remote+'/lib/'+n for n in exe['needed'] if n!='libdl.so']), 'media candidate closure')
        media_mounts = read(out/'mediaserver-final.mountinfo').splitlines()
        for target, suffix in (('/system/lib/hw','media-hw'),('/system/etc','media-etc')):
            selected = [line.split() for line in media_mounts if line.split()[4]==target]
            require(selected and 'ro' in selected[-1][5].split(',') and selected[-1][3].endswith(remote.removeprefix('/data')+'/'+suffix), 'media private '+target)
        whitelist = {'binder','ashmem','null','zero','random','urandom','__properties__','socket'}
        # mountinfo also lists submounts hidden below the replaced /dev.
        # Follow only the descendants of the topmost replacement mount.
        dev_root = [line.split()[0] for line in media_mounts if line.split()[4]=='/dev'][-1]
        descendants = {dev_root}
        for unused in media_mounts:
            expanded = descendants | {line.split()[0] for line in media_mounts if line.split()[1] in descendants}
            if expanded == descendants:
                break
            descendants = expanded
        dev_mounts = {line.split()[4].removeprefix('/dev/') for line in media_mounts
                      if line.split()[0] in descendants and line.split()[4].startswith('/dev/')}
        require(dev_mounts == whitelist, 'unexpected media device mounts: '+str(dev_mounts))
        for name in ('audio.primary.default.so','audio_policy.default.so','local_time.default.so'):
            require('/'+name in media_maps, 'media dlopen '+name)
        require('CameraService[%d]: Could not load camera HAL module' % pids['mediaserver'] in kernel, 'camera HAL not excluded')
        require(any('Dock Observer' in line for line in server_lines), 'AudioService did not return')
        pcm = []
        for round in range(3):
            evidence = read(out/('media-%d.txt'%round))
            require('PASS media: real remote AudioService/AudioFlinger/AudioPolicyService' in evidence, 'audio query')
            match = re.search(r'^PCM rate=44100 bytes=(\d+) playbackHead=(\d+)$',evidence,re.M)
            require(match and 0 < int(match[2]) <= int(match[1])//4, 'PCM did not advance')
            pcm.append({'bytes':int(match[1]),'playbackHead':int(match[2])})
        result['media'] = {'uid':1013,'capabilities':0,'deviceMountWhitelist':sorted(whitelist),
                           'hal':'unmodified AOSP audio.primary.default discard output','pcmRounds':pcm,
                           'noNewPrivileges': 'native prctl success; '+('kernel status present' if 'NoNewPrivs:' in media_status else 'kernel status readback unavailable')}
        device_audit = 'PASS media FD audit: no block or non-whitelisted character devices' in test
        require(device_audit or not args.require_media_device_audit, 'strict media device audit missing')
        result['media']['deviceInventoryAndFdAudit'] = device_audit
        if device_audit:
            inventory = re.findall(r'^MEDIA_DEVICE name=(\S+) type=(\S+) rdev=(\d+) uid=(\d+) gid=(\d+) mode=([0-7]+)$',media_log,re.M)
            require(len(inventory)==9 and {n[0] for n in inventory} == whitelist | {'kmsg'}, 'media visible device inventory')
            devices = {n[0]:n for n in inventory}
            require(all(n[1]=='char' for n in inventory if n[0] not in ('socket','__properties__')), 'media node types')
            require(devices['socket'][1]=='dir' and devices['__properties__'][1]=='file', 'media socket/property types')
            require(devices['kmsg'][3:]==('1013','1013','200'), 'media private log permissions')
            allowed_rdev = {n[2] for n in inventory if n[1]=='char'}
            fds = read(out/'mediaserver-fds.txt')
            require(fds and all(rdev in allowed_rdev for rdev in re.findall(r'^fd=\d+ type=char rdev=(\d+)',fds,re.M)), 'media FD device inventory')
            require('/dev/binder' in fds and '/dev/kmsg' in fds, 'media Binder/log FD proof')
            require(re.search(r'^fd=0 type=char rdev=\d+ target=/dev/null$',fds,re.M), 'media inherited stdin')
            require(not (out/'media-core-core').exists(), 'unexpected media crash core')
        else:
            result['limitations'].append('Earlier media run: no saved per-node/open-FD device audit')
        audio_dump = read(out/'audioflinger.dump')
        policy_dump = read(out/'audiopolicy.dump')
        # KitKat prints mInWrite here: a momentary Boolean, not an error count.
        # The default discard HAL intentionally sleeps inside write().
        in_write = re.search(r'^blocked in write: ([01])$',audio_dump,re.M)
        writes = re.search(r'^total writes: (\d+)$',audio_dump,re.M)
        require('Sample rate: 44100' in audio_dump and 'Channel Count: 2' in audio_dump
                and in_write and writes and int(writes[1]) > 0, 'mixer output dump')
        result['media']['mixerSnapshot'] = {'inWrite':bool(int(in_write[1])), 'totalWrites':int(writes[1])}
        require('Input devices: 00000000' in policy_dump and 'Primary Output: 2' in policy_dump, 'discard output policy')
        result['media']['physicalInputsConfigured'] = 0
        result['limitations'].extend(['No physical speaker/microphone, vendor audio HAL, Bluetooth/USB audio or camera test',
                                      'Audio input profiles and effect libraries deliberately absent'])
    if keystore:
        result['mode'] = 'real-framework-media-software-keystore'
        require('keystoreBoundary' in manifest, 'keystore manifest boundary')
        require(read(logs/'net-keystore-data-before.txt') == read(logs/'net-keystore-data-after.txt'), 'global keystore directory')
        require(re.findall(r'^PASS real keystore CRUD \+ software RSA round=(\d+)$',test,re.M) == ['0','1','2'], 'three keystore rounds')
        require('PASS keystore private tmpfs unmounted' in test and 'PASS keystore cwd='+remote+'/keystore-data' in test, 'keystore cwd/lifetime')
        key_status = read(out/'keystore-final.status')
        require(int(re.search(r'^PPid:\s+(\d+)',key_status,re.M)[1]) == pids['supervisor'], 'keystore parent')
        for kind in ('Uid','Gid'):
            require(re.search(r'^'+kind+r':\s+(.*)$',key_status,re.M)[1].split() == ['1017']*4, 'keystore '+kind)
        require(not re.search(r'^Groups:\s*\d',key_status,re.M), 'keystore supplementary groups')
        for kind in ('CapInh','CapPrm','CapEff','CapBnd'):
            require(int(re.search(r'^'+kind+r':\s+([0-9a-f]+)',key_status,re.M)[1],16) == 0, 'keystore '+kind)
        key_log = read(out/'keystore.log')
        require('PASS keystore guards: uid=1017 groups=none caps=0 no_new_privs=1;' in key_log, 'keystore native guard')
        inventory = re.findall(r'^KEYSTORE_DEVICE name=(\S+) type=(\S+) rdev=(\d+) uid=(\d+) gid=(\d+) mode=([0-7]+)$',key_log,re.M)
        allowed = {'binder','ashmem','null','zero','random','urandom','__properties__','kmsg'}
        require(len(inventory)==8 and {n[0] for n in inventory} == allowed, 'keystore device inventory')
        require(all(n[1] == ('file' if n[0]=='__properties__' else 'char') for n in inventory), 'keystore node types')
        require(next(n[3:] for n in inventory if n[0]=='kmsg') == ('1017','1017','200'), 'keystore private logging')
        fds = read(out/'keystore-fds.txt')
        require('PASS keystore FD audit:' in test and not re.search(r'^fd=\d+ type=block',fds,re.M), 'keystore FD audit')
        rdevs = {n[2] for n in inventory if n[1]=='char'}
        require(all(n in rdevs for n in re.findall(r'^fd=\d+ type=char rdev=(\d+)',fds,re.M)), 'keystore FD devices')
        require(re.search(r'^fd=0 type=char rdev=\d+ target=/dev/null$',fds,re.M), 'keystore inherited stdin')
        require('/dev/binder' in fds and '/dev/urandom' in fds, 'keystore live Binder/entropy')
        key_maps = read(out/'keystore-final.maps')
        executable = next(f for f in manifest['files'] if f['path']=='keystore')
        require(all(p in key_maps for p in [remote+'/keystore','/system/lib/hw/keystore.default.so']+
                [remote+'/lib/'+n for n in executable['needed'] if n!='libdl.so']), 'keystore candidate mappings')
        key_mounts = [line.split() for line in read(out/'keystore-final.mountinfo').splitlines()]
        hw = [m for m in key_mounts if m[4]=='/system/lib/hw']
        require(hw and 'ro' in hw[-1][5].split(',') and hw[-1][3].endswith(remote.removeprefix('/data')+'/keystore-hw'), 'keystore HAL view')
        data = [m for m in key_mounts if m[4]==remote+'/keystore-data']
        require(data and {'nodev','nosuid','noexec'} <= set(data[-1][5].split(','))
                and data[-1][data[-1].index('-')+1]=='tmpfs', 'keystore temporary storage')
        root = [m[0] for m in key_mounts if m[4]=='/dev'][-1]
        children = {root}
        for unused in key_mounts:
            expanded = children | {m[0] for m in key_mounts if m[1] in children}
            if expanded == children:
                break
            children = expanded
        require({m[4].removeprefix('/dev/') for m in key_mounts if m[0] in children and m[4].startswith('/dev/')} == allowed-{'kmsg'}, 'keystore device mount tree')
        for round in range(3):
            evidence = read(out/('results-keystore-%d.txt'%round))
            require('PASS keystore: real remote CRUD + software RSA-2048 sign/verify/delete' in evidence
                    and 'UID=1000 state=UNINITIALIZED hardwareBacked=false lockdownVpn=false' in evidence
                    and 'VERIFY codes uninitialized=3 missing=7 good=1 mismatch=4' in evidence
                    and 'PASSWORD initialize/encrypt/lock/unlock/reset=OK (disposable tmpfs user only)' in evidence, 'keystore remote results')
        require('PASS keystore tmpfs storage: metadata + user_0/.masterkey only; no probe aliases remain' in test, 'keystore residual files')
        require(re.search(r'^name=user_0/\.masterkey uid=1017 gid=1017 mode=600 bytes=\d+$',read(out/'keystore-storage.txt'),re.M), 'temporary masterkey inventory')
        result['keystore'] = {'uid':1017,'capabilities':0,'softwareOnly':True,'rounds':3,
                              'temporaryStorageUnmounted':True,'deviceInventoryAndFdAudit':True,
                              'noNewPrivileges':'native prctl success; kernel status may omit field',
                              'credentialPersistenceTested':False}
        result['limitations'].append('No TEE/hardware keys or persistent credentials; stock reset retains .masterkey inside discarded tmpfs')
        require(not any('BOOT FAILURE making Connectivity Service ready' in line for line in server_lines), 'ConnectivityService readiness failure')
        require('Looper.loop' in main_thread[0], 'keystore/framework main did not reach Looper')
        result['keystore']['connectivityReadinessFailureAbsent'] = True
    if application:
        result['mode'] = 'real-framework-software-keystore-stock-zygote-client'
        require(manifest.get('applicationBoundary') and manifest.get('applicationInputs'), 'application input boundary')
        for folder in ('app','priv-app'):
            expected = sorted(Path(p).name for p in manifest['applicationInputs'] if p.startswith('/system/'+folder+'/'))
            before = read(logs/('net-'+folder+'-files-before.txt'))
            require(sorted(before.split()) == expected, 'installed '+folder+' inventory')
            require(before == read(logs/('net-'+folder+'-files-after.txt')), 'global '+folder+' inventory')
        require('PASS application socket=/dev/socket/zygote mode=0660 uid=0 gid=1000 (private tmpfs socket view)' in test, 'reserved private socket')
        require('PASS application zygote: stock Process.start + uid1000 JNI/Parcel/input/data + child reaped' in test, 'stock application fork gate')
        require(re.search(r'\s/dev/socket/zygote$',read(out/'private-unix-app-final.txt'),re.M), 'reserved zygote socket missing')
        launch = read(out/'app-fork.txt')
        require('PASS app fork: stock Process.start through reserved zygote socket' in launch
                and 'CHILD pid=%d uid=1000 gid=1000 wrapper=false' % pids['appProbe'] in launch, 'stock Process.start result')
        child = read(out/'zygote.status')
        require(int(re.search(r'^PPid:\s+(\d+)',child,re.M)[1]) == pids['zygote'], 'actual probe parent')
        for kind in ('Uid','Gid'):
            require(re.search(r'^'+kind+r':\s+(.*)$',child,re.M)[1].split() == ['1000']*4, 'app probe '+kind)
        require('PASS zygote: libcore/direct-buffer/crypto/XML/threads + JNI/Parcel/Binder + uid1000/input/data access' in read(out/'results-zygote.txt'), 'forked probe operations')
        mapped = [line for line in read(out/'zygote.maps').splitlines() if line.split()[-1].endswith('/app_process')]
        require(mapped and all(line.split()[4]==self_exec[1] for line in mapped), 'probe app_process provenance')
        residents = []
        for name, pid in pids.items():
            if not name.startswith('residentApp'):
                continue
            status = read(out/('app-%d.status'%pid))
            require(int(re.search(r'^PPid:\s+(\d+)',status,re.M)[1])==pids['zygote'], 'resident app parent')
            uid = int(re.search(r'^Uid:\s+(\d+)',status,re.M)[1])
            require(uid>=1000, 'resident app still root')
            mapped = [line for line in read(out/('app-%d.maps'%pid)).splitlines() if line.split()[-1].endswith('/app_process')]
            require(mapped and all(line.split()[4]==self_exec[1] for line in mapped), 'resident app_process provenance')
            residents.append({'pid':pid,'uid':uid,'name':re.search(r'^Name:\s+(\S+)',status,re.M)[1]})
        result['application'] = {'stockProcessStart':True,'privateReservedSocket':True,
                                 'installedApkHashes':len(manifest['applicationInputs']),
                                 'probeUid':1000,'probeReaped':True,'residentSnapshot':residents}
        if manifest.get('appGraphicsBoundary'):
            require(read(logs/'net-app-graphics-before.txt')==read(logs/'net-app-graphics-after.txt'), 'global graphics nodes changed')
            require('PASS private app graphics: ion=0664 system:system kgsl-3d0=0666 system:system; original nodes unchanged, fb0 remains restricted' in test
                    and 'PASS private app graphics tmpfs unmounted' in test, 'private graphics lifecycle')
            nodes = re.findall(r'^APP_GRAPHICS name=(\S+) rdev=(\d+) uid=1000 gid=1000 mode=(\d+) private_inode=\d+ original_inode=\d+$',test,re.M)
            require([(name,mode) for name,rdev,mode in nodes]==[('ion','664'),('kgsl-3d0','666')], 'private graphics node access')
            home_mounts = [line.split() for line in read(out/'app-home.mountinfo').splitlines()]
            for name,rdev,mode in nodes:
                selected = [line for line in home_mounts if line[4]=='/dev/'+name]
                require(selected and selected[-1][3]=='/'+name and selected[-1][selected[-1].index('-')+1]=='tmpfs', 'Home graphics bind '+name)
            require(not any(line[4]=='/dev/graphics/fb0' for line in home_mounts), 'unexpected private framebuffer override')
            result['application']['privateGraphicsNodes'] = {name:{'rdev':int(rdev),'mode':mode,'uid':1000,'gid':1000} for name,rdev,mode in nodes}
        home_ready = re.search(r'^PASS application activity: stable Home pid=(\d+) across three foreground task queries$',test,re.M)
        require(home_ready or not args.require_home_ready, 'actual foreground Home readiness missing')
        if home_ready:
            home_pid = int(home_ready[1])
            require('PASS application bootclasspath: shared environment for zygote/installd/dexopt; no per-VM append' in test, 'shared compiler/runtime classpath')
            require(re.findall(r'^PASS remote Home readiness round=(\d+) pid=%d uid=\d+$'%home_pid,test,re.M)==['0','1','2'], 'three stable AMS rounds')
            require(any(p['pid']==home_pid and p['uid']>=10000 for p in residents), 'Home resident/provenance snapshot')
            for round in range(3):
                evidence = read(out/('application-%d.txt'%round))
                require('PASS application: real AMS Home process + foreground task' in evidence
                        and re.search(r'^HOME pid=%d uid=\d+ importance=100 top=com\.example\.android\.home/\.Home$'%home_pid,evidence,re.M), 'foreground Home query')
            starts = re.findall(r'ActivityManager\[%d\]: Start proc com\.example\.android\.home for activity .*?pid=(\d+)'%pids['system_server'],kernel)
            require(starts==[str(home_pid)], 'Home restart loop or missing initial start')
            home_lines = '\n'.join(line for line in kernel.splitlines() if '[%d]:'%home_pid in line)
            if manifest.get('homeCaptureBoundary'):
                require(not re.search(r'Failed to open ion device|ION_IOC_IMPORT failed|registerBuffer.*failed|failed locking buffer',home_lines), 'Home ION/import/CPU lock failure')
            result['application']['home'] = {'pid':home_pid,'foregroundRounds':3,'startsInCurrentRun':len(starts)}
            require('mResumedActivity:' in read(out/'activity-activities.dump')
                    and 'com.example.android.home/.Home' in read(out/'activity-activities.dump'), 'resumed Home activity dump')
            result['limitations'].remove('No launcher/MIUI runtime test')
            result['limitations'].append('No MIUI runtime test; this Home is the AOSP sample')
            captures = []
            if manifest.get('homeCaptureBoundary'):
                require('PASS application pixels: three passive Home captures match fb0 RGB; no observer layer' in test, 'Home pixel gate')
                require('com.example.android.home/com.example.android.home.Home' in read(out/'home-surfaceflinger.dump'), 'real Home SF layer')
                captures = audit_capture_pairs(out)
                result['application']['home']['captures'] = captures
                result['application']['home']['physicalScreenConfirmed'] = False
            else:
                require(not args.require_home_capture, 'historical run has no passive Home capture boundary')
                result['limitations'].append('Historical Home readiness run: no saved capture/fb0 pixel pairs')
        else:
            result['limitations'].append('Historical Process.start-only gate; no stable ActivityManager-launched Home proof')
        result['limitations'].append('No sustained SystemUI, physical input interaction or MIUI desktop test')
    else:
        require(not args.require_home_ready, 'home readiness requires application mode')
    if holder:
        require(application, 'display session needs application gate')
        ready = re.search(r'^READY display session supervisor=(\d+) seconds=(\d+) stop_file=(.+)/stop-display-session$', test, re.M)
        stopped = re.search(r'^PASS display session stopped reason=(timeout|stop-file|signal) elapsed_ms=(\d+)$', test, re.M)
        require(ready and stopped and int(ready[1]) == pids['supervisor']
                and ready[3] == remote and 1 <= int(ready[2]) <= 3590, 'display session lifecycle')
        status = read(out/'display-holder.status')
        require(int(re.search(r'^PPid:\s+(\d+)', status, re.M)[1]) == pids['supervisor']
                and int(re.search(r'^Uid:\s+(\d+)', status, re.M)[1]) == 1000, 'display-holder parent/UID')
        binding = re.search(r'^PASS readonly app_process self-reexec bind candidate_inode=(\d+) original_inode=\d+$', test, re.M)
        maps = [line.split() for line in read(out/'display-holder.maps').splitlines()]
        require(binding and any(len(parts) >= 6 and parts[4] == binding[1]
                and parts[-1] in (remote+'/app_process', '/system/bin/app_process') for parts in maps),
                'display-holder candidate executable inode')
        require('PASS display wake lock: UID1000 SCREEN_BRIGHT_WAKE_LOCK; screenOn=true'
                in read(out/'display-wakelock.txt'), 'display wake-lock readiness')
        late = re.search(r'^PASS display session late pixels elapsed_ms=(\d+)$', test, re.M)
        require(not args.require_display_session or (late and int(late[1]) >= 65000
                and int(stopped[2]) >= int(late[1])), 'display session beyond idle timeout')
        if late:
            power = read(out/'display-session-power.dump')
            require('mWakefulness=Awake' in power and 'mScreenOn=true' in power
                    and 'SCREEN_BRIGHT_WAKE_LOCK' in power and 'jason-display-session' in power,
                    'late power state and live screen wake lock')
        late_captures = audit_capture_pairs(out, 'display-late-') if late else []
        if late:
            require('PASS session: real AMS foreground task + display/input queries' in read(out/'display-session-query.txt'),
                    'interactive display session health query')
        result['displaySession'] = dict(holderPid=pids['displayHolder'], requestedSeconds=int(ready[2]),
                elapsedMs=int(stopped[2]), stopReason=stopped[1], latePixelCaptureMs=int(late[1]) if late else None,
                screenWakeLockUid=1000, lateCaptures=late_captures, physicalScreenConfirmed=False, automaticBootStartup=False)
    args.output.parent.mkdir(parents=True,exist_ok=True)
    args.output.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(json.dumps(result,indent=2))


if __name__=='__main__':
    main()
