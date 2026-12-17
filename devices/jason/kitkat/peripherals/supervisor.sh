#!/system/bin/sh
# Modem-start paths require sys.jason.periph.enable=1 (explicitly or from
# a requested WLAN module load), plus real provider registration.
PATH=/system/bin:/system/xbin
export PATH
# KitKat init passes umask 077 to services. RFS and firmware directories
# must remain traversable after the stock daemons drop their privileges.
umask 022
CHECK=/system/bin/jason-peripheral-check

note() { echo "<6>jason-periph: $*" > /dev/kmsg; }
fail() {
    note "FAILED: $*"
    setprop sys.jason.periph.error "$1"
    setprop sys.jason.periph.state failed
    exit 1
}

# Inspect the topmost entry, including source/type/mode. Never accept a
# rootfs directory or tmpfs as a substitute for persistent modem storage.
mounted() {
    seen=0
    while read source target type options rest; do
        [ "$target" = "$1" ] || continue
        seen=0
        if { [ "$source" = "$2" ] || [ "$source" = "$3" ]; } && [ "$type" = "$4" ]; then
            case ",$options," in *,$5,*) seen=1 ;; esac
        fi
    done < /proc/mounts
    [ "$seen" = 1 ]
}

has_mount() {
    while read source target rest; do [ "$target" != "$1" ] || return 0; done < /proc/mounts
    return 1
}

alive() {
    [ "$(getprop init.svc."$1")" = running ]
}

setprop sys.jason.periph.error none || exit 1
setprop sys.jason.periph.state preparing || exit 1
[ "$(getprop sys.jason.periph.enable)" = 1 ] || fail not-enabled
[ "$(getprop sys.jason.data.ready)" = 1 ] || fail data-not-ready
alive jason-logbridge || fail log-bridge-not-running

# MSM IPC client sendmsg waits uninterruptibly until the stock security
# initializer closes its configuration socket. A PID or ONLINE modem is
# not enough. Load the exact stock policy once per boot, before any client.
if [ "$(getprop sys.jason.ipc.ready)" != 1 ]; then
    [ -r /system/etc/jason/sec_config ] && [ -s /system/etc/jason/sec_config ] || fail ipc-security-config
    /system/bin/sh /system/etc/jason/peripheral-launch.sh irsc_util /system/etc/jason/sec_config || fail ipc-security-init
    setprop sys.jason.ipc.ready 1 || fail ipc-security-state
fi

# Preserve existing aliases and fail on a conflicting device mapping.
if [ ! -e /dev/block/bootdevice ] && [ ! -L /dev/block/bootdevice ]; then
    ln -s /dev/block/platform/soc /dev/block/bootdevice || fail bootdevice-alias
fi
"$CHECK" --paths || fail storage-alias-or-uio
mounted /firmware /dev/block/platform/soc/by-name/modem /dev/block/mmcblk0p66 vfat ro || fail firmware-mount
[ -r /firmware/image/modemuw.jsn ] && [ -r /firmware/image/modemr.jsn ] || fail domain-registry

# Opt-in mounting only. No format/fsck/resize and no fallback filesystem.
# Native rmt_storage/tftp may write real modem storage once enabled.
mkdir -p /mnt/vendor/persist || fail persist-directory
chmod 0755 /mnt/vendor || fail persist-parent-mode
if ! has_mount /mnt/vendor/persist; then
    mount -t ext4 -o nosuid,nodev,noatime /dev/block/bootdevice/by-name/persist /mnt/vendor/persist || fail persist-mount
fi
mounted /mnt/vendor/persist /dev/block/bootdevice/by-name/persist /dev/block/mmcblk0p61 ext4 rw || fail persist-not-real-rw

# Only two new subdirectories are covered. GPU firmware_mnt/image remains
# untouched. The original RFS firmware link is adapted to /firmware below.
# /vendor is init's symlink to /system/vendor. /proc/mounts records the
# resolved target; checking the alias mistakes a successful bind for failure
# and can stack another bind on the next attempt.
if ! has_mount /system/vendor/firmware/image; then
    mount -o bind /firmware/image /system/vendor/firmware/image || fail registry-bind
fi
mounted /system/vendor/firmware/image /dev/block/platform/soc/by-name/modem /dev/block/mmcblk0p66 vfat ro || fail registry-bind-source

mkdir -p /dev/jason-rfs || fail rfs-root
chmod 0755 /dev/jason-rfs || fail rfs-root-mode
mkdir -p /data/vendor/tombstones/rfs || fail rfs-data-root
chmod 0711 /data/vendor /data/vendor/tombstones || fail rfs-data-parent-mode
# The stock TFTP process drops itself to UID/GID 2903 (rfs), which KitKat
# does not name. Change only its data directories, never persist recursively.
chown 2903:2903 /data/vendor/tombstones/rfs || fail rfs-data-owner
chmod 0770 /data/vendor/tombstones/rfs || fail rfs-data-mode
while read kind relative target; do
    case "$relative" in ""|/*|..|../*|*/../*|*/..) fail rfs-relative-path ;; esac
    path=/dev/jason-rfs/"$relative"
    case "$kind" in
        d)
            [ ! -L "$path" ] && mkdir -p "$path" || fail rfs-directory
            chmod 0755 "$path" || fail rfs-directory-mode ;;
        l)
            [ "$target" != /vendor/firmware_mnt ] || target=/firmware
            if [ -L "$path" ]; then
                [ "$(readlink "$path")" = "$target" ] || fail rfs-conflicting-link
            else
                [ ! -e "$path" ] && ln -s "$target" "$path" || fail rfs-link
            fi
            case "$target" in
                /mnt/vendor/persist/*)
                    if [ ! -d "$target" ]; then
                        mkdir -p "$target" || fail rfs-writable-directory
                        chown 2903:2903 "$target" || fail rfs-new-persist-owner
                        chmod 0700 "$target" || fail rfs-new-persist-mode
                    fi ;;
                /data/vendor/tombstones/rfs/*)
                    mkdir -p "$target" || fail rfs-writable-directory
                    chown 2903:2903 "$target" || fail rfs-data-owner
                    chmod 0770 "$target" || fail rfs-data-mode ;;
            esac ;;
        *) fail rfs-entry-type ;;
    esac
done < /system/etc/jason/rfs-layout.tsv
if ! has_mount /system/vendor/rfs; then
    mount -o bind /dev/jason-rfs /system/vendor/rfs || fail rfs-bind
fi
[ "$(readlink /vendor/rfs/msm/mpss/readwrite)" = /mnt/vendor/persist/rfs/msm/mpss ] || fail rfs-bind-check
mkdir -p /data/vendor/wifi || fail wifi-directory
chown wifi:wifi /data/vendor/wifi || fail wifi-owner
chmod 0770 /data/vendor/wifi || fail wifi-mode

# Read-only readiness uses the debug registry. LOOKUP_SERVER itself votes
# for modem on this kernel, and therefore cannot precede this gate.
if ! has_mount /sys/kernel/debug; then
    mount -t debugfs debugfs /sys/kernel/debug || fail debugfs-mount
fi
[ -r /sys/kernel/debug/msm_ipc_router/dump_servers ] || fail ipc-registry-unavailable

# Provider sockets must be registered before pm-service or either client
# can open the modem loader. A running PID alone is insufficient.
for service in jason-rmt jason-tftp jason-pdmapper; do
    setprop ctl.start "$service" || fail provider-start
done
i=0
while [ "$i" -lt 30 ]; do
    if alive jason-rmt && alive jason-tftp && alive jason-pdmapper && "$CHECK" --storage; then break; fi
    i=$((i + 1)); sleep 1
done
[ "$i" -lt 30 ] || fail storage-provider-timeout
setprop sys.jason.periph.state storage-ready || fail state-update
setprop ctl.start jason-vndmgr || fail vnd-manager-start
i=0
while ! alive jason-vndmgr; do
    i=$((i + 1)); [ "$i" -lt 10 ] || fail vnd-manager-timeout
    sleep 1
done
setprop ctl.start jason-pmmgr || fail pm-manager-start
i=0
while [ "$i" -lt 30 ]; do
    if alive jason-pmmgr && "$CHECK" --manager; then break; fi
    i=$((i + 1)); sleep 1
done
[ "$i" -lt 30 ] || fail pm-registration-timeout
"$CHECK" --storage || fail storage-provider-lost
setprop ctl.start jason-pmproxy || fail pm-proxy-start
setprop ctl.start jason-cnss || fail cnss-start
setprop sys.jason.periph.state voted || fail state-update
note "storage providers and vendor manager verified; modem clients requested (not WLAN-ready)"

while [ "$(getprop sys.jason.periph.enable)" = 1 ]; do
    sleep 2
    for service in jason-rmt jason-tftp jason-pdmapper jason-vndmgr jason-pmmgr jason-pmproxy jason-cnss; do
        alive "$service" || fail peripheral-service-exited
    done
    "$CHECK" --storage && "$CHECK" --manager || fail peripheral-registration-lost
done
exit 0
