#!/usr/bin/env python3
"""Stage audited MIUI V5 IMS framework assets and optional QMI/RTP sidecars.

The QMI daemon and its pinned runtime are staged only with --include-qmid. The
RTP/DPL daemon and its proprietary DT_NEEDED closure are staged only with
--include-rtpd, which also stages QMID. A separately gated
--include-rtpd-dpl-config-mode0-experiment stages a hash-verified RTPCore
experiment without changing the donor input. This script never builds Android or
touches a device. The legacy qmuxd and DSI data daemon are deliberately
excluded on Jason (sdm660); Jason's RIL remains the only bearer owner.
"""
import argparse
import hashlib
from pathlib import Path
import shutil
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DONOR_DEFAULT = ROOT / 'work/miuiv5-audit-20261202/system-root'
STAGE_REL = Path('vendor/xiaomi/jason-ims-v5')
FRAMEWORK_ASSETS = {
    'ims.apk': ('app/ims.apk', '2fe0d47d3b35ae23a9c4502dd2985c7a4b938c6d8c7deb304a685cd8f8e40d55'),
    'QComQMIPermissions.apk': ('app/QComQMIPermissions.apk', 'b73699f64abe4ca680bcabf17994c8f529ed07669df6c48aa53ab8ca8fea3f8a'),
    'imslibrary.jar': ('framework/imslibrary.jar', 'd5c80d6bae08787fc16321e948e6a55532e71c45b87bfe39ec70e9ae69593af3'),
    'ims.xml': ('etc/permissions/ims.xml', 'c1266fc24bdb5326f20075ea2ca1a450d285f8137f1e41c9a995a03b2e9858b1'),
}

QMID_ASSETS = {
    # Optional legacy QMI transport sidecar. Install only when JASON_IMS_QMID=true.
    'qmi/bin/imsqmidaemon': ('bin/imsqmidaemon', '0da36dda228efff9ca2b54b2d6992d1402f9170bf84b15234c41a97f70e98ca7'),
    'qmi/lib/libqmiservices.so': ('vendor/lib/libqmiservices.so', 'dc9aba6f6f9e51db9e0fc4b0acd04e3d74384877ba8f8622f8850a9c71692447'),
    'qmi/lib/libqmi_cci.so': ('vendor/lib/libqmi_cci.so', 'fc4922121dde2c4d1db594c4c37a3fca924ffc8e162b4d0c25edf04a5e238934'),
    'qmi/lib/libqmi_client_qmux.so': ('vendor/lib/libqmi_client_qmux.so', '09ea9b7776ac3b7fd8822325ff2de7fcbf8b015cf3fe3bb57157c58683b34fe3'),
    'qmi/lib/libqmi_encdec.so': ('vendor/lib/libqmi_encdec.so', 'ea24666598175122def5fc151e451c63520d2e12b19b54d288d0d8cca3e46824'),
    'qmi/lib/libqmi.so': ('vendor/lib/libqmi.so', '08df6bc45a6a1e1614b95987c1148cd206bb743571bd09831b5cee32d06f3155'),
    'qmi/lib/libidl.so': ('vendor/lib/libidl.so', '9bb928c9da207aa8c4835d443634b3b47093fdfafe735da44d4ba59cac98f410'),
    'qmi/lib/libdiag.so': ('vendor/lib/libdiag.so', '8c3ca766d98e7fe11a1cc30715116afe9aec1011bd403ae972ac177074ef2c32'),
    'qmi/lib/libdsutils.so': ('vendor/lib/libdsutils.so', 'f8d9cc459d461696db75f6fcc67ac9d818a779b17dadb3caf6e1129f105443f5'),
}

RTPD_ASSETS = {
    # The donor RTP process is the DPL client. Its vendor-only dependency
    # closure is pinned here; platform libraries come from the KitKat build.
    'rtp/bin/ims_rtp_daemon': ('bin/ims_rtp_daemon', 'b2673bac2ee2aed97ad225a7aa985279c9195e206ec4815f50c243d8e06c724c'),
    'rtp/lib/lib-imsdpl.so': ('vendor/lib/lib-imsdpl.so', '7563586a30bb9f1ce018e849eaae600897ba414fae515e37e8088b25a9e7f5fb'),
    # Loaded by absolute /vendor/lib paths inside the donor RTP daemon.
    'rtp/lib/lib-imsqimf.so': ('vendor/lib/lib-imsqimf.so', '9cf4abddf3beb20a3f3a3805288166239f9cdb621945c3a55a661f1d718882b7'),
    'rtp/lib/lib-imsrcs.so': ('vendor/lib/lib-imsrcs.so', '97d4b1c92833416be4a2f045d42fe6ed219ce06f1c1478fa16629d339c98fc16'),
    'rtp/lib/lib-imsxml.so': ('vendor/lib/lib-imsxml.so', '75208feb25ee5eaaa6768dc76d4e073ddaba12e45c89465445414eda1fa026d8'),
    'rtp/lib/lib-imsSDP.so': ('vendor/lib/lib-imsSDP.so', '62c72ea1e68231f94ba7b3745f7f8555e062ee96ec0ddffd3f9546f47fad4387'),
    'rtp/lib/lib-rtpsl.so': ('vendor/lib/lib-rtpsl.so', 'ed0ef3553d3836c2eedd1d282061da05025ac73b32c19199fd99de26b9ee120e'),
    'rtp/lib/lib-rtpcore.so': ('vendor/lib/lib-rtpcore.so', '8a0f3f4bac9d190c64793c4787b5c4db35238b4cb882ec527cbd17e18560dd46'),
    'rtp/lib/lib-rtpdaemoninterface.so': ('vendor/lib/lib-rtpdaemoninterface.so', '305dfcbaa0c22e0d89e7f407c429915378815ed4f07032dbaf118f7d4ce1b4b3'),
    'rtp/lib/lib-rtpcommon.so': ('vendor/lib/lib-rtpcommon.so', '8b8d43f0fcc3a9409f1781d74e2234b91e132a4b45c3f36185c0adbf41fd2ad9'),
    'rtp/lib/libqmi_csi.so': ('vendor/lib/libqmi_csi.so', '933de834f839551704841a062dcc095f3b0ec54218f1119d2c9e402eabb828cd'),
    'rtp/lib/lib-dplmedia.so': ('vendor/lib/lib-dplmedia.so', '567c48784bc8510af46da7b02addd0519fa0a71a0cb63487c5fcff00aeeccf7a'),
    'rtp/lib/libqcci_legacy.so': ('vendor/lib/libqcci_legacy.so', '5cdbc50aec66981800c5295136831ac6fe902adec440f3aae74ebdda6be0e266'),
    'rtp/lib/libdsi_netctrl.so': ('vendor/lib/libdsi_netctrl.so', 'fc39a1c8033481daa6cf3f642659c0150c66ed1c34bddad54855628b115eb8a8'),
    'rtp/lib/libtime_genoff.so': ('vendor/lib/libtime_genoff.so', '5a3993d101267856b796df0db351951e5fe1dd2b5ad0fd9506e50f78993c6d9b'),
    'rtp/lib/libqdi.so': ('vendor/lib/libqdi.so', 'b5f2131e90ea73a00a8a364caf14c103986a1d060ffe91884a5bfd3b8ae2b7d3'),
    'rtp/lib/libnetmgr.so': ('vendor/lib/libnetmgr.so', '3db7d6f7b9d0e0fc7dcc1adb6f0c81111d4a5a2190d0fd92c3809a8ed679d346'),
    'rtp/lib/libdsnetutils.so': ('vendor/lib/libdsnetutils.so', '9d1b679cb03a26c2451ac98117d071560d08c93d37946c7ffb8ff91f5443f9e5'),
}

RTPD_MODE0_DEST = 'rtp/experimental/lib-rtpcore-dpl-config-mode0.so'
RTPD_MODE0_SHA256 = 'b52efb22fd74567a39224342b545a36c84dd9a825526e06e9a3e760f2fdda22f'
RTPD_MODE0_PATCHES = (
    (0x1f68a, bytes.fromhex('0121'), bytes.fromhex('0021')),
    (0x1f6d4, bytes.fromhex('0121'), bytes.fromhex('0021')),
)


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256(path):
    return sha256_bytes(path.read_bytes())


def patch_rtp_dpl_config_mode0(source):
    data = bytearray(source.read_bytes())
    expected_source = RTPD_ASSETS['rtp/lib/lib-rtpcore.so'][1]
    if sha256_bytes(data) != expected_source:
        raise ValueError('RTPCore mode0 experiment requires the audited donor hash')
    for offset, expected, replacement in RTPD_MODE0_PATCHES:
        if data[offset:offset + len(expected)] != expected:
            raise ValueError('unexpected RTPCore instruction at file offset ' + hex(offset))
        data[offset:offset + len(replacement)] = replacement
    patched = bytes(data)
    if sha256_bytes(patched) != RTPD_MODE0_SHA256:
        raise ValueError('RTPCore mode0 experiment output hash mismatch')
    return patched


def stage(donor, aosp, include_qmid=False, include_rtpd=False,
          include_rtpd_dpl_config_mode0_experiment=False):
    donor = donor.resolve()
    aosp = aosp.resolve()
    if not (aosp / 'build/core/main.mk').is_file():
        raise ValueError('not a KitKat AOSP checkout: ' + str(aosp))
    stage_dir = aosp / STAGE_REL
    if stage_dir.is_symlink():
        raise ValueError('staging directory must not be a symlink')
    if donor == stage_dir or donor in stage_dir.resolve().parents:
        raise ValueError('staging directory must be outside donor root')
    if include_rtpd_dpl_config_mode0_experiment:
        include_rtpd = True
    assets = dict(FRAMEWORK_ASSETS)
    if include_qmid or include_rtpd:
        assets.update(QMID_ASSETS)
    if include_rtpd:
        assets.update(RTPD_ASSETS)
    staged = {}
    for dest, (source, expected) in assets.items():
        src = donor / source
        if donor not in src.resolve().parents:
            raise ValueError('donor input escapes donor root: ' + str(src))
        if not src.is_file() or sha256(src) != expected:
            raise ValueError('missing or changed audited donor input: ' + str(src))
        staged[dest] = src
    staged_patches = {}
    if include_rtpd_dpl_config_mode0_experiment:
        src = staged['rtp/lib/lib-rtpcore.so']
        staged_patches[RTPD_MODE0_DEST] = (
            patch_rtp_dpl_config_mode0(src), RTPD_MODE0_SHA256)
    # Check every destination before writing. Existing files are immutable;
    # a second run may only fill absent files or accept identical files.
    for dest, src in staged.items():
        target = stage_dir / dest
        if target.resolve().is_relative_to(stage_dir.resolve()) is False:
            raise ValueError('staging destination escapes staging directory: ' + str(target))
        parent = target.parent
        while parent != stage_dir.parent:
            if parent.is_symlink():
                raise ValueError('staging parent must not be a symlink: ' + str(parent))
            parent = parent.parent
        if target.is_symlink() or (target.exists() and
                                  (not target.is_file() or sha256(target) != assets[dest][1])):
            raise ValueError('refusing to replace changed staged input: ' + str(target))
    for dest, (_, expected) in staged_patches.items():
        target = stage_dir / dest
        if target.resolve().is_relative_to(stage_dir.resolve()) is False:
            raise ValueError('staging destination escapes staging directory: ' + str(target))
        parent = target.parent
        while parent != stage_dir.parent:
            if parent.is_symlink():
                raise ValueError('staging parent must not be a symlink: ' + str(parent))
            parent = parent.parent
        if target.is_symlink() or (target.exists() and
                                  (not target.is_file() or sha256(target) != expected)):
            raise ValueError('refusing to replace changed staged input: ' + str(target))
    stage_dir.mkdir(parents=True, exist_ok=True)
    for dest, src in staged.items():
        target = stage_dir / dest
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists():
            with tempfile.NamedTemporaryFile(dir=stage_dir, delete=False) as scratch:
                scratch_path = Path(scratch.name)
            try:
                shutil.copyfile(src, scratch_path)
                if sha256(scratch_path) != assets[dest][1]:
                    raise ValueError('donor changed while copying: ' + str(src))
                scratch_path.chmod(0o644)
                scratch_path.replace(target)
            finally:
                scratch_path.unlink(missing_ok=True)
    for dest, (data, expected) in staged_patches.items():
        target = stage_dir / dest
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists():
            with tempfile.NamedTemporaryFile(dir=stage_dir, delete=False) as scratch:
                scratch_path = Path(scratch.name)
                scratch.write(data)
            try:
                if sha256(scratch_path) != expected:
                    raise ValueError('patched RTPCore changed while staging')
                scratch_path.chmod(0o644)
                scratch_path.replace(target)
            finally:
                scratch_path.unlink(missing_ok=True)
    print('Staged hash-verified MIUI V5 IMS assets at ' + str(stage_dir))
    print('Enable framework packages with JASON_IMS_DONOR=true.')
    if include_qmid or include_rtpd:
        print('IMS QMI daemon and IPC Router-capable runtime staged; installed and started only with JASON_IMS_QMID=true.')
    if include_rtpd:
        print('IMS RTP/DPL daemon and pinned vendor dependency closure staged; installed only with JASON_IMS_RTPD=true.')
        print('The daemon uses Jason jason-qmi-ril for ims_datad; donor imsdatadaemon and standalone qmuxd remain excluded.')
    if include_rtpd_dpl_config_mode0_experiment:
        print('Optional mode0 RTPCore experiment staged separately; select it with JASON_IMS_RTPD_DPL_CONFIG_MODE0=true.')
    print('PhoneGlobals binding is property-gated; the RIL control is implemented, but its framework caller is unverified.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--donor', type=Path, default=DONOR_DEFAULT)
    parser.add_argument('--aosp', type=Path, default=Path('/home/aosp-kitkat'))
    parser.add_argument('--include-qmid', action='store_true',
                        help='also stage the hash-pinned IMS QMI daemon and audited IPC Router-capable runtime')
    parser.add_argument('--include-rtpd', action='store_true',
                        help='also stage ims_rtp_daemon and its pinned vendor library closure (implies --include-qmid)')
    parser.add_argument('--include-rtpd-dpl-config-mode0-experiment', action='store_true',
                        help='also stage a separate hash-verified RTPCore mode0 experiment overlay')
    args = parser.parse_args()
    stage(args.donor, args.aosp, include_qmid=args.include_qmid,
          include_rtpd=args.include_rtpd,
          include_rtpd_dpl_config_mode0_experiment=args.include_rtpd_dpl_config_mode0_experiment)
