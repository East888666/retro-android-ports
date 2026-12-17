#!/system/bin/sh
# Invoke through KitKat sh; executables retain the stock /system/bin/linker64
# PT_INTERP. No global LD_LIBRARY_PATH and no replacement ARM32 libraries.
case "$1" in
    pd-mapper|pm-proxy|rmt_storage|tftp_server|irsc_util) binary="$1" ;;
    *) exit 2 ;;
esac
shift
unset LD_PRELOAD LD_CONFIG_FILE LD_AUDIT
export LD_LIBRARY_PATH=/system/jason-peripherals/lib64
exec /system/bin/jason-peripherals/"$binary" "$@"
