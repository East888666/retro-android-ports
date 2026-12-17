#!/usr/bin/env python3
"""Stage the ARM32 Jason camera probes or KitKat HAL1 inputs.

The input is the CONTENTS of the extracted Android 9 /system tree. This tool
only copies offline candidates into a new staging directory; it never runs a
vendor binary or builds, repacks, or flashes Android.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from xml.etree import ElementTree as ET

INTERFACE_REL = Path("vendor/lib/libmmcamera_interface.so")
INTERFACE_SHA256 = "d00df395ebff2406461fa0d3470bbd3d1cfe73a591b722823b8a1498a7ba786b"
MCT_REL = Path("vendor/lib/libmmcamera2_mct_shimlayer.so")
MCT_SHA256 = "3d111099c1429bcfdb372a76f6937638a3242902740939e50527b831e7f5027a"
STATS_REL = Path("vendor/lib/libmmcamera2_stats_modules.so")
STATS_SHA256 = "0971283f3122bf3b697b873e397ea35925dc289c0ba7bf5fd9b4233108b60c75"
HOST = {"libc.so", "libm.so", "libdl.so", "liblog.so", "libcutils.so", "libz.so"}
VIRTUAL = {"ld-android.so", "libdl_android.so"}
SEARCH = ("vendor/lib/egl", "vendor/lib/hw", "vendor/lib",
          "lib/hw", "lib", "lib/vndk-sp-28")
GL_ALIASES = {
    "libEGL.so": "vendor/lib/egl/libEGL_adreno.so",
    "libGLESv1_CM.so": "vendor/lib/egl/libGLESv1_CM_adreno.so",
    "libGLESv2.so": "vendor/lib/egl/libGLESv2_adreno.so",
    "libGLESv3.so": "vendor/lib/egl/libGLESv2_adreno.so",
}


CAMERA_CONFIG = Path("vendor/etc/camera/camera_config.xml")
CPP_FIRMWARE = Path("vendor/firmware/cpp_firmware_v1_12_0.fw")
TESTED_RESOLUTIONS = {
    "jason_imx386_semco": {"0", "1", "4"},
    "jason_s5k3p8sp_sunny": {"0", "1", "2"},
}
STOCK_SENSORS = set(TESTED_RESOLUTIONS) | {
    "jason_imx386_ofilm", "jason_s5k3m3_semco", "jason_s5k3m3_ofilm",
}


def basic_open_assets(system):
    """Select the inputs from the handset test without changing donor files."""
    config = ET.parse(system / CAMERA_CONFIG).getroot()
    names = {entry.findtext("SensorName") for entry in config}
    if config.tag != "CameraConfigurationRoot" or names != STOCK_SENSORS:
        raise ValueError("camera_config.xml sensor inventory differs from the tested donor")

    for entry in list(config):
        if entry.findtext("SensorName") not in TESTED_RESOLUTIONS:
            config.remove(entry)

    vendor_lib = Path("vendor/lib")
    extras = {vendor_lib / ("libmmcamera_" + name + ".so")
              for name in TESTED_RESOLUTIONS}
    extras |= {vendor_lib / ("libmmcamera_" + name + "_eeprom.so")
               for name in TESTED_RESOLUTIONS}
    extras.update(vendor_lib / name for name in (
        "libmmcamera_eeprom_util.so",
        "libmmcamera2_q3a_core.so",
        "libactuator_jason_imx386_ak7372_semco.so",
    ))
    data = {
        "system/" + CAMERA_CONFIG.as_posix(): ET.tostring(config, encoding="utf-8"),
        "firmware/" + CPP_FIRMWARE.name: (system / CPP_FIRMWARE).read_bytes(),
    }
    for sensor, modes in TESTED_RESOLUTIONS.items():
        relative = CAMERA_CONFIG.with_name(sensor + "_chromatix.xml")
        root = ET.parse(system / relative).getroot()
        if root.tag != "ChromatixConfigurationRoot":
            raise ValueError("unexpected camera tuning XML root in " + str(relative))
        for group in root:
            for profile in list(group):
                mode = profile.get("special_mode_mask", "0")
                resolution = profile.get("sensor_resolution_index")
                if mode != "0" or (resolution is not None and resolution not in modes):
                    group.remove(profile)
                    continue
                for value in profile:
                    tuning = (value.text or "").strip()
                    if not re.fullmatch(re.escape(sensor) + r"_[a-zA-Z0-9_]+", tuning):
                        raise ValueError("unexpected camera tuning library: " + tuning)
                    extras.add(vendor_lib / ("libchromatix_" + tuning + ".so"))
        data["system/" + relative.as_posix()] = ET.tostring(root, encoding="utf-8")
    return sorted(extras), data


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def readelf(path, *args):
    return subprocess.run(["readelf", *args, str(path)], check=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True).stdout


def validate_arm32(path):
    header = readelf(path, "-h")
    if not re.search(r"Class:\s+ELF32", header) or \
            not re.search(r"Machine:\s+ARM$", header, re.MULTILINE):
        raise ValueError("camera compatibility closure contains a non-ARM32 ELF: " + str(path))


def needed(path):
    dynamic = readelf(path, "-d")
    return re.findall(r"Shared library: \[(.*?)\]", dynamic)


def find_dependency(system, name):
    alias = GL_ALIASES.get(name)
    if alias:
        candidate = system / alias
        if candidate.is_file():
            return candidate
        raise ValueError("missing Adreno alias target for " + name + ": " + str(candidate))
    for directory in SEARCH:
        candidate = system / directory / name
        if candidate.is_file():
            return candidate
    raise ValueError("missing ARM32 camera dependency: " + name)


def logical_destination(system, path):
    relative = path.relative_to(system).as_posix()
    if relative.startswith("vendor/"):
        if "/vndk-sp-" in relative:
            return "vendor/lib/" + path.name
        return relative
    if relative.startswith("lib/hw/"):
        return "system/" + relative
    return "system/lib/" + path.name


def prepare(system, hyb_root, extra_roots=(), slim=False):
    system = system.resolve()
    hyb_root = hyb_root.resolve()
    roots = (INTERFACE_REL, MCT_REL)
    for relative, expected_hash in ((INTERFACE_REL, INTERFACE_SHA256), (MCT_REL, MCT_SHA256)):
        path = system / relative
        if not path.is_file():
            raise ValueError("missing donor camera input: " + str(path))
        if sha256(path) != expected_hash:
            raise ValueError("donor camera input hash differs from the audited ARM32 donor: "
                             + str(relative))
    if not hyb_root.is_dir():
        raise ValueError("stage the graphics/libhyb closure first: " + str(hyb_root))

    replaced = {}
    if slim:
        stats = system / STATS_REL
        if sha256(stats) != STATS_SHA256:
            raise ValueError("unexpected statistics library hash for the trimmed preview profile")
        # This exact build has no undefined symbols from libandroid.so.
        # Remove the unused DT_NEEDED entry from the staged copy only.
        with tempfile.TemporaryDirectory(prefix="jason-camera-stats-") as directory:
            patched = Path(directory) / stats.name
            shutil.copyfile(stats, patched)
            subprocess.run(["patchelf", "--remove-needed", "libandroid.so", str(patched)], check=True)
            if needed(patched) != [name for name in needed(stats) if name != "libandroid.so"]:
                raise ValueError("unexpected change to statistics library dependencies")
            replaced[STATS_REL] = patched.read_bytes()

    # The camera interface calls dlopen for MCT, outside its DT_NEEDED entries.
    queue = [system / relative for relative in (*roots, *extra_roots)]
    seen = set()
    libraries = []
    edges = []
    host_boundary = set()
    reused = []
    while queue:
        library = queue.pop(0)
        soname = library.name
        if soname in seen:
            continue
        seen.add(soname)
        validate_arm32(library)
        destination = logical_destination(system, library)
        relative = library.relative_to(system)
        replacement = replaced.get(relative)
        library_hash = hashlib.sha256(replacement).hexdigest() if replacement else sha256(library)
        existing = hyb_root / destination
        reuse = existing.is_file()
        if reuse and sha256(existing) != library_hash:
            raise ValueError("camera dependency conflicts with staged graphics library: " + destination)
        if reuse:
            reused.append(destination)
        libraries.append({
            "source": library.relative_to(system).as_posix(),
            "destination": destination,
            "bytes": len(replacement) if replacement else library.stat().st_size,
            "sha256": library_hash,
            "reused_from_graphics_root": reuse,
        })

        for dependency in needed(library):
            if replacement and dependency == "libandroid.so":
                continue
            if slim and dependency == "libxml2.so":
                provider = "Jason KitKat camera XML module"
            elif dependency in HOST:
                host_boundary.add(dependency)
                provider = "KitKat host/hook boundary"
            elif dependency in VIRTUAL:
                provider = "libhyb virtual library"
            else:
                resolved = find_dependency(system, dependency)
                provider = resolved.relative_to(system).as_posix()
                queue.append(resolved)
            edges.append({"from": library.relative_to(system).as_posix(),
                          "needed": dependency, "provider": provider})

    return libraries, edges, sorted(host_boundary), sorted(set(reused)), replaced


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system-root", type=Path, required=True,
                        help="contents of the extracted Android 9 /system tree")
    parser.add_argument("--hyb-root", type=Path, required=True,
                        help="existing vendor/xiaomi/jason-hyb/root staging directory")
    parser.add_argument("--out", type=Path,
                        help="new offline probe output directory")
    parser.add_argument("--check-only", action="store_true",
                        help="resolve and verify the closure without creating output")
    profiles = parser.add_mutually_exclusive_group()
    profiles.add_argument("--basic-open", action="store_true",
                          help="include the tested sensor, tuning and CPP firmware inputs")
    profiles.add_argument("--basic-preview", action="store_true",
                          help="include the measured ISP path for the standalone NV21 probe")
    profiles.add_argument("--legacy-hal", action="store_true",
                          help="stage the reduced preview files for the KitKat HAL1 worker")
    args = parser.parse_args()
    if not args.check_only and args.out is None:
        parser.error("--out is required unless --check-only is used")

    system = args.system_root.resolve()
    hyb_root = args.hyb_root.resolve()
    camera_dir = Path(__file__).resolve().parent.parent / "devices/jason/kitkat/camera"
    extra_roots, data_files = [], {}
    profile = "enumeration"
    if args.basic_open or args.basic_preview or args.legacy_hal:
        extra_roots, data_files = basic_open_assets(system)
        profile = "basic-open"
    if args.basic_preview or args.legacy_hal:
        preview_list = camera_dir / "preview-files.list"
        extra_roots.extend(Path(name) for name in preview_list.read_text(encoding="utf-8").splitlines())
        profile = "basic-preview"
    if args.legacy_hal:
        profile = "legacy-hal"
    libraries, edges, host_boundary, reused, replaced = prepare(
        system, hyb_root, extra_roots, slim=args.legacy_hal)
    new_files = [item for item in libraries if not item["reused_from_graphics_root"]]
    list_path = camera_dir / "probe-files.list"
    approved = set(list_path.read_text(encoding="utf-8").splitlines())
    approved.update(logical_destination(system, system / relative) for relative in extra_roots)
    if args.legacy_hal:
        approved.difference_update((camera_dir / "legacy-omit.list").read_text(encoding="utf-8").splitlines())
    actual = {item["destination"] for item in new_files}
    if actual != approved:
        raise ValueError("camera dependency list differs from the audited probe inventory; "
                         "added: {}; removed: {}".format(
                             ", ".join(sorted(actual - approved)) or "none",
                             ", ".join(sorted(approved - actual)) or "none"))

    summary = {"profile": profile,
               "interface_sha256": INTERFACE_SHA256,
               "mct_sha256": MCT_SHA256,
               "arm32_library_count": len(libraries),
               "new_camera_root_files": len(new_files),
               "reused_graphics_files": len(reused),
               "new_camera_root_bytes": sum(item["bytes"] for item in new_files),
               "host_boundary": host_boundary,
               "data_files": [{"destination": path, "bytes": len(data),
                               "sha256": hashlib.sha256(data).hexdigest()}
                              for path, data in sorted(data_files.items())],
               "unverified": (["HAL1 integration", "JPEG capture"]
                              if args.basic_preview or args.legacy_hal else
                              ["HAL1 integration", "camera preview", "JPEG capture"])}
    if args.check_only:
        summary["status"] = "offline closure check only; no files copied"
        print(json.dumps(summary, indent=2))
        return

    out = args.out.resolve()
    if out.exists():
        raise ValueError("output already exists; choose a new directory: " + str(out))
    if out == system or system in out.parents:
        raise ValueError("output must be outside the extracted donor system root")
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".jason-camera-stage-", dir=out.parent) as scratch:
        temporary = Path(scratch) / "prepared"
        root = temporary / "root"
        for item in new_files:
            source = system / item["source"]
            target = root / item["destination"]
            target.parent.mkdir(parents=True, exist_ok=True)
            replacement = replaced.get(Path(item["source"]))
            if replacement is None:
                shutil.copyfile(source, target)
            else:
                target.write_bytes(replacement)
            target.chmod(0o644)
            if sha256(target) != item["sha256"]:
                raise ValueError("staged camera file hash mismatch: " + item["destination"])
        for relative, data in data_files.items():
            target = temporary / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
            target.chmod(0o644)
        manifest = {
            "device": "jason",
            "source": "MIUI 20.2.25 / Android 9 ARM32 libmmcamera_interface.so and MCT",
            "status": "legacy HAL1 build inputs" if args.legacy_hal else "standalone camera probe files",
            **summary,
            "dependencies": edges,
            "files": libraries,
        }
        (temporary / "manifest.json").write_text(
            json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        temporary.rename(out)
    summary.update({"out": str(out),
                    "status": "staged offline only; no build, repack or flash"})
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, ET.ParseError, subprocess.CalledProcessError) as error:
        raise SystemExit("stage-jason-camera: " + str(error))
