#!/usr/bin/env python3
"""Collect one KitKat native dependency closure, without rebuilding images."""
import argparse
import hashlib
import json
import shutil
import struct
import zipfile
from pathlib import Path


def needed(path):
    data = path.read_bytes()
    if data[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<H', data, 18)[0] != 40:
        raise ValueError('Expected little-endian ELF32 ARM: ' + str(path))
    offset = struct.unpack_from('<I', data, 32)[0]
    size, count = struct.unpack_from('<HH', data, 46)
    sections = [struct.unpack_from('<10I', data, offset + i*size) for i in range(count)]
    names = []
    for section in sections:
        if section[1] != 6:
            continue
        strings = sections[section[6]]
        table = data[strings[4]:strings[4]+strings[5]]
        for pos in range(section[4], section[4]+section[5], 8):
            tag, value = struct.unpack_from('<II', data, pos)
            if tag == 1:
                names.append(table[value:table.index(b'\0', value)].decode('ascii'))
    return names


def metadata(path, name):
    data = path.read_bytes()
    return {'path':name, 'bytes':len(data), 'sha256':hashlib.sha256(data).hexdigest()}


def defined_classes(path):
    """Check actual DEX class_def entries, not referenced class-name strings."""
    with zipfile.ZipFile(path) as jar:
        data = jar.read('classes.dex')
    if not data.startswith(b'dex\n035\0'):
        raise ValueError('Expected KitKat DEX 035: '+str(path))
    string_count, string_offset, type_count, type_offset = struct.unpack_from('<4I', data, 56)
    class_count, class_offset = struct.unpack_from('<2I', data, 96)
    names = set()
    for i in range(class_count):
        type_index = struct.unpack_from('<I', data, class_offset+i*32)[0]
        assert type_index < type_count
        string_index = struct.unpack_from('<I', data, type_offset+type_index*4)[0]
        assert string_index < string_count
        pos = struct.unpack_from('<I', data, string_offset+string_index*4)[0]
        while data[pos] & 128:
            pos += 1
        pos += 1  # skip the final ULEB128 string-length byte
        names.add(data[pos:data.index(b'\0',pos)].decode('utf-8'))
    return names


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', required=True, type=Path, help='product system directory')
    parser.add_argument('--destination', required=True, type=Path)
    parser.add_argument('--system-server', action='store_true', help='include Binder/init-daemon candidates for the bounded system_server gate')
    parser.add_argument('--display-server', action='store_true', help='include SurfaceFlinger and display inspection clients with system_server')
    parser.add_argument('--query-server', action='store_true', help='include private input maps and read-only framework API queries; implies display-server')
    parser.add_argument("--network-server", action="store_true", help="include real netd and isolated private properties; implies query-server")
    parser.add_argument('--storage-server', action='store_true', help='include real vold with empty nodev storage; implies network-server')
    parser.add_argument('--media-server', action='store_true', help='include real mediaserver with default discard HAL; implies storage-server')
    parser.add_argument('--keystore-server', action='store_true', help='include real keystore with software-only HAL and disposable storage; implies media-server')
    parser.add_argument('--app-server', action='store_true', help='use the private reserved zygote socket and hash installed application inputs; implies keystore-server')
    args = parser.parse_args()
    if args.app_server:
        args.keystore_server = True
    if args.keystore_server:
        args.media_server = True
    if args.media_server:
        args.storage_server = True
    if args.storage_server:
        args.network_server = True
    if args.network_server:
        args.query_server = True
    if args.query_server:
        args.display_server = True
    system, dest = args.out.resolve(), args.destination.resolve()
    dest.mkdir(parents=True, exist_ok=False)
    (dest/'lib').mkdir()
    manifest = {'purpose':'AOSP 4.4.4 bounded Dalvik/JNI/zygote gate', 'files':[], 'systemInputs':[]}
    if args.system_server or args.display_server:
        manifest['purpose'] = 'AOSP 4.4.4 bounded early system_server bootstrap gate'
    # Java preload uses System.loadLibrary; the RS driver uses dlopen.
    # Neither edge appears in the executable's DT_NEEDED closure.
    seeds = ['bin/jason-frameworktest','bin/app_process','bin/dalvikvm','bin/dexopt',
             'lib/libandroid_servers.so','lib/libdvm.so','lib/libjavacore.so',
             'lib/libjavacrypto.so','lib/libmedia_jni.so','lib/libsoundpool.so',
             'lib/librs_jni.so','lib/libRSDriver.so','lib/libaudioeffect_jni.so',
             'lib/libjhead_jni.so','lib/libvideoeditor_jni.so','lib/libFFTEm.so']
    if args.system_server or args.display_server:
        seeds.extend(['bin/servicemanager','bin/installd','bin/service'])
    if args.display_server:
        manifest['purpose'] = 'AOSP 4.4.4 bounded SurfaceFlinger/default display/PackageManager/activity gate'
        seeds.extend(['bin/surfaceflinger','bin/jason-sftest','bin/dumpsys'])
    if args.network_server:
        seeds.extend("bin/"+name for name in ("netd", "ndc", "iptables", "ip6tables", "ip", "tc"))
    if args.storage_server:
        seeds.extend(['bin/vold','bin/vdc'])
    if args.media_server:
        seeds.extend(['bin/mediaserver', 'lib/hw/audio.primary.default.so', 'lib/hw/audio_policy.default.so', 'lib/hw/local_time.default.so'])
    if args.keystore_server:
        seeds.extend(['bin/keystore', 'lib/hw/keystore.default.so'])
    queue = list(seeds)
    copied = set()
    while queue:
        source = queue.pop(0)
        if source in copied:
            continue
        copied.add(source)
        path = system/source
        deps = needed(path)
        name = source if source.startswith('lib/') else Path(source).name
        (dest/name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, dest/name)
        entry = metadata(path, name)
        entry['needed'] = deps
        manifest['files'].append(entry)
        queue.extend('lib/'+dep for dep in deps)
    usr_baseline = ['usr/icu/icudt51l.dat', 'usr/share/zoneinfo/tzdata',
                    'usr/share/bmd/RFFspeed_501.bmd', 'usr/share/bmd/RFFstd_501.bmd']
    if args.query_server:
        manifest['purpose'] = 'AOSP 4.4.4 bounded read-only Activity/Package/Display/Input query gate'
        assets = usr_baseline + ['usr/keylayout/Generic.kl', 'usr/keychars/Generic.kcm',
                                 'usr/keychars/Virtual.kcm']
        for name in assets:
            path = system/name
            (dest/name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, dest/name)
            manifest['files'].append(metadata(path, name))
    for source, name in [('framework/jason-frameworkprobe.jar','probe.jar'),
                         ('lib/egl/libEGL_adreno.so','libEGL_adreno.so')]:
        shutil.copyfile(system/source, dest/name)
        manifest['files'].append(metadata(system/source,name))
    if args.display_server:
        # KitKat healthd is a static root/sbin binary, not system/bin.
        path = system.parent/'root/sbin/healthd'
        deps = needed(path)
        if deps:
            raise ValueError('Expected static KitKat healthd, got DT_NEEDED: ' + repr(deps))
        shutil.copyfile(path, dest/'healthd')
        entry = metadata(path, 'healthd')
        entry['needed'] = deps
        manifest['files'].append(entry)
    environ = system.parent/'root/init.environ.rc'
    bootline = next(line for line in environ.read_text().splitlines() if 'export BOOTCLASSPATH ' in line)
    boot = bootline.split('export BOOTCLASSPATH ',1)[1].strip().split(':')
    for path in boot + ['/system/framework/framework-res.apk', '/system/bin/linker','/system/bin/dexopt',
                        '/system/lib/libhyb.so','/system/lib/hw/gralloc.qcom.so',
                        '/system/lib/egl/libGLESv1_CM_adreno.so','/system/lib/egl/libGLESv2_adreno.so']:
        assert path.startswith('/system/'), path
        manifest['systemInputs'].append(metadata(system/path[len('/system/'):],path))
    manifest['bootclasspath'] = ':'.join(boot)
    if args.query_server:
        for name in usr_baseline:
            manifest['systemInputs'].append(metadata(system/name, '/system/' + name))
    if args.network_server:
        manifest['purpose'] = 'AOSP 4.4.4 bounded real NMS/netd + display/input gate with private network/properties'
        for name in ('iptables', 'ip6tables', 'ip', 'tc'):
            manifest['systemInputs'].append(metadata(system/'bin'/name, '/system/bin/'+name))
    if args.storage_server:
        manifest['purpose'] = 'AOSP 4.4.4 bounded real NMS/netd and MountService/vold gate with empty nodev storage'
        path = system.parent/'root/fstab.qcom'
        shutil.copyfile(path, dest/'fstab.diagnostic')
        manifest['files'].append(metadata(path, 'fstab.diagnostic'))
        manifest['systemInputs'].append(metadata(path, '/fstab.qcom'))
    if args.media_server:
        manifest['purpose'] = 'AOSP 4.4.4 bounded real media/framework gate; default discard audio HAL, no physical media devices'
        (dest/'media-hw').mkdir()
        for name in ('audio.primary.default.so', 'audio_policy.default.so', 'local_time.default.so'):
            # Preserve a single hashed file per HAL, at its actual dlopen path.
            old = dest/'lib/hw'/name
            target = dest/'media-hw'/name
            old.rename(target)
            next(f for f in manifest['files'] if f['path']=='lib/hw/'+name)['path'] = 'media-hw/'+name
        if not args.keystore_server:
            (dest/'lib/hw').rmdir()
        (dest/'media-etc').mkdir()
        for name in ('audio_policy.conf', 'audio_effects.conf'):
            source = Path(__file__).with_name(name)
            shutil.copyfile(source, dest/'media-etc'/name)
            manifest['files'].append(metadata(source, 'media-etc/'+name))
        manifest['mediaBoundary'] = 'Unmodified AOSP default output discards PCM; no inputs configured, no physical audio/camera/video nodes'
    if args.keystore_server:
        (dest/'keystore-hw').mkdir()
        name = 'keystore.default.so'
        (dest/'lib/hw'/name).rename(dest/'keystore-hw'/name)
        next(f for f in manifest['files'] if f['path']=='lib/hw/'+name)['path'] = 'keystore-hw/'+name
        (dest/'lib/hw').rmdir()
        manifest['purpose'] = 'AOSP 4.4.4 bounded real framework/media/keystore gate with disposable software credentials'
        manifest['keystoreBoundary'] = 'Unmodified keystore/default OpenSSL HAL; UID1017, no hardware key devices, fresh per-run tmpfs storage'
    if args.app_server:
        manifest['applicationInputs'] = []
        for folder in ('app','priv-app'):
            for path in sorted((system/folder).iterdir()):
                if not path.is_file() or path.suffix != '.apk':
                    raise ValueError('Expected flat KitKat APK directory: '+str(path))
                name = '/system/'+folder+'/'+path.name
                manifest['systemInputs'].append(metadata(path,name))
                manifest['applicationInputs'].append(name)
        manifest['purpose'] = 'AOSP 4.4.4 bounded real framework/keystore and stock application zygote-client gate'
        manifest['applicationBoundary'] = 'Reserved /dev/socket/zygote exists only in private socket tmpfs; installed APK inputs hashed; owned descendants reaped'
        manifest['homeCaptureBoundary'] = 'Read-only SurfaceFlinger capture and fb0 mmap, three RGB matches; observer creates no layers and writes no properties'
        manifest['appGraphicsBoundary'] = 'Private fresh ION 0664 and KGSL 0666 system:system char-node binds match supplied jason vendor rules; fb0/global nodes unchanged'
        manifest['displaySessionBoundary'] = 'Explicit bounded hold or detached resident session; UID1000 screen wake lock; stop file and owned cleanup; no boot hook'
    required_classes = ['FrameworkProbe']
    if args.query_server:
        required_classes.append('FrameworkQuery')
    if args.network_server:
        required_classes.append('NetworkQuery')
    if args.media_server:
        required_classes.append('MediaQuery')
    if args.keystore_server:
        required_classes.append('KeystoreQuery')
    if args.app_server:
        required_classes.extend(['AppForkQuery', 'DisplaySession'])
    manifest['probeClasses'] = ['Lretro/jason/'+name+';' for name in required_classes]
    missing = set(manifest['probeClasses']) - defined_classes(dest/'probe.jar')
    if missing:
        raise ValueError('Probe DEX lacks definitions (force module rebuild): '+repr(sorted(missing)))
    (dest/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
    print('Prepared %d candidates and %d installed-input checks at %s' %
          (len(manifest['files']),len(manifest['systemInputs']),dest))


if __name__ == '__main__':
    main()
