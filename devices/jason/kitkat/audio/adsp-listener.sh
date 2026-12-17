#!/system/bin/sh
# The listener serves the calibrated topology's real Hexagon modules.
# A running process is not proof that a stream can open or make sound.
fail() {
    echo "jason-adsp: $1" >&2
    /system/bin/log -p e -t jason-adsp "$1"
    exit 1
}
mounted=0
while read source target kind options rest; do
    # /vendor is a symlink; proc reports the resolved mount target.
    if [ "$target" = /system/vendor/dsp ] || [ "$target" = /vendor/dsp ]; then
        [ "$mounted" = 0 ] || fail duplicate-dsp-mount
        [ "$kind" = ext4 ] || fail dsp-filesystem
        case "$source" in
            /dev/block/platform/soc/by-name/dsp|/dev/block/bootdevice/by-name/dsp|/dev/block/mmcblk0p58) ;;
            *) fail dsp-source ;;
        esac
        case ",$options," in *,ro,*) ;; *) fail dsp-not-readonly ;; esac
        case ",$options," in *,nosuid,*) ;; *) fail dsp-nosuid ;; esac
        case ",$options," in *,nodev,*) ;; *) fail dsp-nodev ;; esac
        case ",$options," in *,norecovery,*|*,noload,*) ;; *) fail dsp-journal-replay ;; esac
        mounted=1
    fi
done < /proc/mounts
[ "$mounted" = 1 ] || fail dsp-not-mounted
[ -d /vendor/dsp/adsp ] || fail dsp-modules-missing
for file in /system/bin/linker64 /system/bin/jason-audio/adsprpcd \
    /system/jason-audio/lib64/libadsprpc.so \
    /system/jason-audio/lib64/libadsp_default_listener.so \
    /vendor/lib/rfsa/adsp/libdirac-capiv2.so \
    /vendor/lib/rfsa/adsp/dirac_resource.dar; do
    [ -r "$file" ] || fail "missing-input:$file"
done
export LD_LIBRARY_PATH=/system/jason-audio/lib64:/system/jason-peripherals/lib64
export ADSP_LIBRARY_PATH='/vendor/lib/rfsa/adsp;/vendor/dsp/adsp;/vendor/dsp;/firmware/image'
exec /system/bin/jason-audio/adsprpcd audiopd
