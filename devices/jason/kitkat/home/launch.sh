#!/system/bin/sh
# Private ARM64 bionic search path must not leak into KitKat shell helpers.
PATH=/system/bin:/system/xbin
export PATH
attempt=0
while [ "$attempt" -lt 60 ]; do
    [ "$(getprop persist.jason.home)" = 0 ] && exit 0
    if [ "$(getprop sys.boot_completed)" = 1 ] &&
       [ -c /dev/goodix_fp ] && [ -c /dev/qseecom ] &&
       [ -r /sys/class/leds/lcd-backlight/brightness ] &&
       [ -d /data/system ]; then
        export LD_LIBRARY_PATH=/system/jason-home/lib64:/system/jason-peripherals/lib64
        exec /system/bin/jason-goodix-home64
    fi
    attempt=$((attempt + 1))
    sleep 1
done
exit 1
