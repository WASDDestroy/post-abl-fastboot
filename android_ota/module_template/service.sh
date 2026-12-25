#!/system/bin/sh
MODDIR="${0%/*}"
LOG_FILE="/data/adb/pabl_ota/logs/service.log"

while [ "$(getprop sys.boot_completed)" != "1" ]; do
    sleep 1
done

mkdir -p /data/adb/pabl_ota/logs
"$MODDIR/bin/pabld" notify-boot-completed >/dev/null 2>&1 || true
"$MODDIR/bin/pabld" update-prop >/dev/null 2>&1 || true
"$MODDIR/bin/pabld" sync-rtc-anchor >/dev/null 2>&1 || true
"$MODDIR/bin/pabld" sync-vbh >/dev/null 2>&1 || true
{
    date
    "$MODDIR/bin/pabld" status
} >"$LOG_FILE" 2>&1
