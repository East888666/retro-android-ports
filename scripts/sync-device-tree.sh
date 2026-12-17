#!/usr/bin/env bash
# Sync a device tree from devices/<codename>/<version> into the AOSP checkout
# at $AOSP_DIR (default: <repo>/aosp-donut), where the build system expects it
# as vendor/<vendor>/<codename>.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
AOSP="${AOSP_DIR:-$ROOT/aosp-donut}"

case "${1:-}" in
    cooper) VENDOR=samsung; DEVICE=cooper ;;
    maple) VENDOR=sony; DEVICE=maple ;;
    poplar) VENDOR=sony; DEVICE=poplar ;;
    jason) VENDOR=xiaomi; DEVICE=jason ;;
    *)
        echo "usage: $0 <codename> [version]   (known: cooper, maple, poplar, jason)"
        exit 1
        ;;
esac
VERSION="${2:-}"
if [ -z "$VERSION" ]; then
    case "$DEVICE" in
        cooper) VERSION=donut ;;
        maple|poplar|jason) VERSION=kitkat ;;
    esac
fi

SRC="$ROOT/devices/$DEVICE/$VERSION"
DST="$AOSP/vendor/$VENDOR/$DEVICE"

[ -d "$SRC" ] || { echo "no such device tree: $SRC" >&2; exit 1; }
[ -d "$AOSP" ] || { echo "no AOSP checkout at $AOSP (set AOSP_DIR)" >&2; exit 1; }

mkdir -p "$DST"
# `kernel` is the gitignored dumped kernel blob staged inside the synced path (§4 of the
# build docs: vendor/<vendor>/<device>/kernel, TARGET_PREBUILT_KERNEL). A plain --delete
# silently removes it and the next `make bootimage` dies with "No rule to make target
# 'vendor/sony/maple/kernel'" — hit 2026-10-19, kitkat tree.
# The old Jason camera dump is a reference inventory. The HAL1 payload is
# staged independently in vendor/xiaomi/jason-camera from the pinned donor.
if [ "$DEVICE" = jason ]; then
    rsync -a --delete --exclude kernel --exclude /camera/proprietary/ "$SRC/" "$DST/"
else
    rsync -a --delete --exclude kernel "$SRC/" "$DST/"
fi
echo "synced $SRC -> $DST"
