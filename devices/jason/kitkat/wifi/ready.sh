#!/system/bin/sh
# init_module success is not proof that ICNSS has registered wlan0.
# Never invent an OK status when firmware/QMI/board data are still missing.
count=0
while [ "$count" -lt 15 ]; do
    if [ -d /sys/module/wlan ] && [ -d /sys/class/net/wlan0 ]; then
        setprop wlan.driver.status ok
        exit 0
    fi
    sleep 1
    count=$((count + 1))
done
echo "<3>jason-wifi[$$]: wlan0 did not appear; inspect ICNSS/QMI/firmware logs" > /dev/kmsg
setprop wlan.driver.status failed
exit 1
