#!/system/bin/sh
# Gate framework startup on the selected real mount, not merely /data's
# existence. init's post-fs actions run before the property service starts;
# this disabled service is therefore launched from on boot instead.
mode=$1
if [ "$#" -ne 1 ]; then
    mode=invalid
fi
matches=0
valid=0
while read -r source target type options rest; do
    [ "$target" = /data ] || continue
    matches=$((matches + 1))
    case ",$options," in
        *,rw,*) ;;
        *) continue ;;
    esac
    valid=0
    case "$mode:$type:$source" in
        userdata:ext4:/dev/block/platform/soc/by-name/userdata|userdata:ext4:/dev/block/mmcblk0p70)
            valid=1 ;;
        tmpfs:tmpfs:tmpfs)
            valid=1 ;;
    esac
done < /proc/mounts
if [ "$matches" -eq 1 ] && [ "$valid" -eq 1 ]; then
    # Complete wall-clock restore before any framework process can schedule
    # alarms. An invalid/missing offset must not block root ADB or boot.
    if ! /system/bin/jason-rtc-restore; then
        echo "<4>jason-data[$$]: RTC restore failed; user/network time still required" > /dev/kmsg
    fi
    if setprop sys.jason.data.ready 1; then
        echo "<6>jason-data[$$]: $mode /data is writable; releasing framework startup" > /dev/kmsg
        exit 0
    fi
fi
echo "<3>jason-data[$$]: expected writable $mode /data missing; framework held, root ADB available" > /dev/kmsg
setprop sys.jason.data.ready failed
exit 1
