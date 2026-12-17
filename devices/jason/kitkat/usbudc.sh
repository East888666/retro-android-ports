#!/system/bin/sh
# Configfs gadget manager for Jason's KitKat FunctionFS ADB + kernel MTP.
# The stock target kernel has CONFIG_USB_CONFIGFS_F_MTP and names its function
# mtp.gs0. Keep the UDC discovery dynamic; do not assume a controller address.
G=/config/usb_gadget/g1
C=$G/configs/b.1
LOG_FILE=/data/local/tmp/jason-usb.log
mkdir -p /data/local/tmp 2>/dev/null
if ! ( : >> "$LOG_FILE" ) 2>/dev/null; then
    LOG_FILE=/cache/jason-usb.log
    if ! ( : >> "$LOG_FILE" ) 2>/dev/null; then
        LOG_FILE=
    fi
fi
if [ -n "$LOG_FILE" ]; then
    chmod 0644 "$LOG_FILE" 2>/dev/null
    exec 2>> "$LOG_FILE"
    echo 'jason-usb: usbudc.sh entered' >> "$LOG_FILE" 2>/dev/null
else
    echo 'jason-usb: no writable data/cache log' > /dev/kmsg 2>/dev/null
fi
log() {
    if [ -n "$LOG_FILE" ]; then
        echo "jason-usb: $*" >> "$LOG_FILE" 2>/dev/null
    fi
    echo "jason-usb: $*" > /dev/kmsg 2>/dev/null
    /system/bin/log -t jason-usb "$*" 2>/dev/null
}
find_udc() {
    requested=$(getprop ro.boot.usbcontroller)
    if [ -n "$requested" ] && [ -d "/sys/class/udc/$requested" ]; then
        UDC=$requested
        return 0
    fi
    set -- /sys/class/udc/*
    [ "$#" = 1 ] && [ -d "$1" ] || return 1
    UDC=${1##*/}
}

available_udcs() {
    set -- /sys/class/udc/*
    [ -d "$1" ] || { echo none; return; }
    echo "$*"
}

log "started: bootcontroller='$(getprop ro.boot.usbcontroller)' config='$(getprop sys.usb.config)' state='$(getprop sys.usb.state)' controller='$(getprop sys.usb.controller)'"
log "kernel cmdline: $(cat /proc/cmdline 2>/dev/null)"
log "available UDCs: $(available_udcs)"

wait_count=0
while ! find_udc; do
    if [ "$((wait_count % 10))" -eq 0 ]; then
        log "waiting for UDC: configured='$(getprop ro.boot.usbcontroller)' available='$(available_udcs)'"
    fi
    wait_count=$((wait_count + 1))
    sleep 1
done
log "using UDC '$UDC' for '$(getprop sys.usb.config)'"

serial=$(getprop ro.serialno)
[ -n "$serial" ] || serial=jason-bringup
echo "$serial" > "$G/strings/0x409/serialnumber" || { log "failed to set gadget serial"; exit 1; }
setprop sys.usb.controller "$UDC"
setprop ctl.start adbd

wait_for_adb_endpoints() {
    attempt=0
    while [ "$attempt" -lt 20 ]; do
        # Do not let a slow FunctionFS start block a newer none/MTP request.
        [ "$(getprop sys.usb.config)" = "$requested" ] || return 2
        if [ -e /dev/usb-ffs/adb/ep1 ] && [ -e /dev/usb-ffs/adb/ep2 ]; then
            return 0
        fi
        attempt=$((attempt + 1))
        sleep 1
    done
    return 1
}

active=
rejected=
last_observed=
while true; do
    requested=$(getprop sys.usb.config)
    if [ -z "$requested" ]; then
        sleep 1
        continue
    fi
    bound=$(cat "$G/UDC" 2>/dev/null)
    observed="$requested:$bound:$active"
    if [ "$observed" != "$last_observed" ]; then
        log "observed request='$requested' active='${active:-none}' bound='${bound:-none}'"
        last_observed=$observed
    fi
    if [ "$requested" = "$active" ]; then
        case "$requested" in
            none|charging)
                [ -z "$bound" ] && { sleep 1; continue; }
                ;;
            *)
                [ "$bound" = "$UDC" ] && { sleep 1; continue; }
                ;;
        esac
    fi

    # ADB-only is the bring-up default; retain optional MTP function mappings.
    # requested function list aligned so MtpService receives the MTP flag.
    case "$requested" in
        adb|adb,adb)
            # Handle the legacy eng default before UsbDeviceManager migrates it.
            mode=adb; vid=0x18d1; pid=0x4ee7; label=adb
            ;;
        mtp)
            mode=mtp; vid=0x18d1; pid=0x4ee1; label=mtp
            ;;
        # Match KitKat's Android MTP/ADB IDs so the host binds its standard ADB driver.
        mtp,adb|adb,mtp)
            mode=mtp,adb; vid=0x18d1; pid=0x4ee2; label=mtp,adb
            ;;
        none|charging)
            mode=none; vid=0x18d1; pid=0x4ee7; label=none
            ;;
        *)
            if [ "$requested" != "$rejected" ]; then
                log "unsupported USB composition '$requested'; keeping current binding"
                rejected=$requested
            fi
            sleep 1
            continue
            ;;
    esac
    rejected=

    # Only write an empty UDC value when a controller is actually bound.
    # Some target kernels reject an unbind request when the attribute is already
    # empty; that must not block the initial gadget setup.
    if [ -n "$bound" ]; then
        if ! echo "" > "$G/UDC"; then
            log "failed to detach UDC '$bound' for '$requested'"
            sleep 1
            continue
        fi
        if [ -n "$(cat "$G/UDC" 2>/dev/null)" ]; then
            log "UDC remained bound while switching to '$requested'"
            sleep 1
            continue
        fi
    else
        log "UDC already unbound for '$requested'"
    fi
    # Link MTP before waiting for ADB: MtpService opens /dev/mtp_usb as soon as
    # the framework sees the gadget, while adbd may publish FunctionFS endpoints later.
    rm -f "$C/f1" "$C/f2" || { log "failed to remove old USB function links"; sleep 1; continue; }
    echo "$label" > "$C/strings/0x409/configuration" || { log "failed to set USB configuration label for '$requested'"; sleep 1; continue; }
    echo "$vid" > "$G/idVendor" || { log "failed to set USB vendor ID for '$requested'"; sleep 1; continue; }
    echo "$pid" > "$G/idProduct" || { log "failed to set USB product ID for '$requested'"; sleep 1; continue; }

    case "$mode" in
        adb)
            ln -s "$G/functions/ffs.adb" "$C/f1" || { log "failed to link FunctionFS ADB"; sleep 1; continue; }
            ;;
        mtp)
            [ -d "$G/functions/mtp.gs0" ] || { log "kernel MTP function mtp.gs0 is unavailable"; sleep 1; continue; }
            ln -s "$G/functions/mtp.gs0" "$C/f1" || { log "failed to link MTP function"; sleep 1; continue; }
            ;;
        mtp,adb)
            [ -d "$G/functions/mtp.gs0" ] || { log "kernel MTP function mtp.gs0 is unavailable"; sleep 1; continue; }
            ln -s "$G/functions/mtp.gs0" "$C/f1" || { log "failed to link MTP function"; sleep 1; continue; }
            ln -s "$G/functions/ffs.adb" "$C/f2" || { log "failed to link FunctionFS ADB"; rm -f "$C/f1"; sleep 1; continue; }
            ;;
        none)
            setprop sys.usb.state "$requested"
            active=$requested
            log "USB composition disabled"
            sleep 1
            continue
            ;;
    esac

    # KitKat adbd reports FunctionFS readiness by creating ep1/ep2 after it
    # writes the descriptors. The MTP function has already been linked above,
    # so its /dev/mtp_usb node can exist while this wait is in progress.
    if [ "$mode" = adb ] || [ "$mode" = mtp,adb ]; then
        setprop ctl.start adbd
        if ! wait_for_adb_endpoints; then
            # A changed request is handled immediately by the outer loop.
            [ "$(getprop sys.usb.config)" = "$requested" ] || continue
            log "FunctionFS ADB endpoints did not become ready for '$requested'"
            active=
            sleep 1
            continue
        fi
    fi

    attempt=0
    while [ "$attempt" -lt 30 ]; do
        echo "$UDC" > "$G/UDC" 2>/dev/null
        [ "$(cat "$G/UDC" 2>/dev/null)" = "$UDC" ] && break
        attempt=$((attempt + 1))
        sleep 1
    done
    if [ "$(cat "$G/UDC" 2>/dev/null)" != "$UDC" ]; then
        log "USB bind timed out for '$requested' on UDC '$UDC'"
        active=
        sleep 1
        continue
    fi
    setprop sys.usb.state "$requested"
    active=$requested
    log "bound $UDC as '$requested'"
done
