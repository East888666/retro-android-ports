#!/system/bin/sh
# Publish only a real reply from the already-ONLINE modem. Never enable
# peripherals, vote for modem, alter RIL policy or invent a version string.
PATH=/system/bin:/system/xbin
export PATH

attempt=0
while [ "$attempt" -lt 15 ]; do
    [ "$(getprop sys.jason.periph.enable)" = 1 ] || exit 1
    [ "$(getprop sys.jason.ipc.ready)" = 1 ] || exit 1
    [ "$(getprop sys.jason.periph.state)" = voted ] || exit 1
    if [ "$(getprop vendor.peripheral.modem.state)" = ONLINE ]; then
        # The native probe rechecks actual provider registration and DMS
        # discovery, then validates sender/header/TLVs before publication.
        # A failed query is nonfatal to the peripheral supervisor/WLAN.
        /system/bin/jason-radio-probe --publish-baseband && exit 0
    fi
    attempt=$((attempt + 1))
    [ "$attempt" -ge 15 ] || sleep 2
done
exit 1
