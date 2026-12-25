#!/system/bin/sh
MODDIR="${0%/*}"
RUN_DIR="/dev/pabl_ota"
LIB64_LAYER="$RUN_DIR/lib64_layer"
LOG_DIR="/data/adb/pabl_ota/logs"
LOG_FILE="$LOG_DIR/service.log"

echo "- Hot-installing PABL-FB OTA Bridge..."

# 1. Detect active update_engine service name before stopping anything.
UE_SVC=""
UE_STATE=""
for _cand in update_engine update_engine_resident update_engine_lazy; do
    _st="$(getprop "init.svc.$_cand" 2>/dev/null)"
    if [ "$_st" = "running" ]; then
        UE_SVC="$_cand"
        UE_STATE="$_st"
        break
    elif [ -n "$_st" ] && [ -z "$UE_SVC" ]; then
        UE_SVC="$_cand"
        UE_STATE="$_st"
    fi
done

# 2. Stop old pabld cleanly so it releases loops and will not race to restart update_engine.
if [ -x "$MODDIR/bin/pabld" ]; then
    _stop_out="$("$MODDIR/bin/pabld" stop-daemon --timeout-ms 5000 2>&1)"
    _stop_rc=$?
    echo "- stop-daemon: $_stop_out (rc=$_stop_rc)"
fi

# 3. Stop update_engine so its private OverlayFS and by-name tmpfs are torn down before replacing hook .so.
if [ -n "$UE_SVC" ] && [ "$UE_STATE" != "stopped" ]; then
    echo "- Stopping $UE_SVC (was $UE_STATE)..."
    setprop ctl.stop "$UE_SVC" 2>/dev/null || stop "$UE_SVC" 2>/dev/null || true
    _stopped=0
    if sleep 0.1 2>/dev/null; then
        _i=0
        while [ "$_i" -lt 50 ]; do
            if [ "$(getprop "init.svc.$UE_SVC" 2>/dev/null)" = "stopped" ]; then
                _stopped=1
                break
            fi
            sleep 0.1 2>/dev/null || break
            _i=$((_i + 1))
        done
    else
        _i=0
        while [ "$_i" -lt 5 ]; do
            if [ "$(getprop "init.svc.$UE_SVC" 2>/dev/null)" = "stopped" ]; then
                _stopped=1
                break
            fi
            sleep 1
            _i=$((_i + 1))
        done
    fi
    if [ "$_stopped" -ne 1 ]; then
        echo "! Warning: $UE_SVC did not reach stopped state in time"
    fi
fi

# 4. Prepare runtime directories and atomically stage updated binaries + arch_ver.
mkdir -p "$RUN_DIR" "$LIB64_LAYER" "$LOG_DIR"
chown 0:0 "$RUN_DIR" "$LIB64_LAYER"
chmod 0700 "$RUN_DIR"
chmod 0755 "$LIB64_LAYER"
chcon u:object_r:system_lib_file:s0 "$LIB64_LAYER" 2>/dev/null || true

if [ -x "$MODDIR/bin/pabl_ue_shim" ]; then
    cp -f "$MODDIR/bin/pabl_ue_shim" "$RUN_DIR/pabl_ue_shim.new"
    chown 0:2000 "$RUN_DIR/pabl_ue_shim.new"
    chmod 0755 "$RUN_DIR/pabl_ue_shim.new"
    chcon u:object_r:update_engine_exec:s0 "$RUN_DIR/pabl_ue_shim.new" 2>/dev/null || true
    mv -f "$RUN_DIR/pabl_ue_shim.new" "$RUN_DIR/pabl_ue_shim"
fi

if [ -f "$MODDIR/lib64/libpabl_ue_hook.so" ]; then
    cp -f "$MODDIR/lib64/libpabl_ue_hook.so" "$LIB64_LAYER/libpabl_ue_hook.so.new"
    chown 0:0 "$LIB64_LAYER/libpabl_ue_hook.so.new"
    chmod 0644 "$LIB64_LAYER/libpabl_ue_hook.so.new"
    chcon u:object_r:system_lib_file:s0 "$LIB64_LAYER/libpabl_ue_hook.so.new" 2>/dev/null || true
    mv -f "$LIB64_LAYER/libpabl_ue_hook.so.new" "$LIB64_LAYER/libpabl_ue_hook.so"
fi

if [ -x "$MODDIR/bin/pabld" ]; then
    cp -f "$MODDIR/bin/pabld" "$RUN_DIR/pabld.new"
    chown 0:0 "$RUN_DIR/pabld.new"
    chmod 0755 "$RUN_DIR/pabld.new"
    mv -f "$RUN_DIR/pabld.new" "$RUN_DIR/pabld"
fi

ARCH_VER="$(sed -n 's/^archVer=//p' "$MODDIR/module.prop" 2>/dev/null | head -n 1 | tr -d '\r\n ')"
if [ -n "$ARCH_VER" ]; then
    printf '%s\n' "$ARCH_VER" >"$RUN_DIR/arch_ver.new"
    chmod 0600 "$RUN_DIR/arch_ver.new"
    mv -f "$RUN_DIR/arch_ver.new" "$RUN_DIR/arch_ver"
fi

# 5. Start new pabld daemon detached from installer stdio pipes.
if [ -x "$RUN_DIR/pabld" ]; then
    if [ -n "$UE_SVC" ]; then
        "$RUN_DIR/pabld" daemon --force-reinject --ue-service "$UE_SVC" </dev/null >/dev/null 2>&1 &
    else
        "$RUN_DIR/pabld" daemon --force-reinject </dev/null >/dev/null 2>&1 &
    fi
fi

# 6. Briefly wait for daemon shadow loops + update_engine hook re-injection.
if [ -x "$MODDIR/bin/pabld" ]; then
    _ready_out="$("$MODDIR/bin/pabld" wait-ready --timeout-ms 10000 --require-hook 2>&1)"
    _ready_rc=$?
    if [ "$_ready_rc" -eq 0 ]; then
        echo "- Hot install ready: $_ready_out"
    else
        echo "! Warning: wait-ready did not confirm hook within 10s: $_ready_out"
    fi
fi

# 7. Run service.sh-equivalent post-start tasks.
"$MODDIR/bin/pabld" cleanup-preinit-mounts >/dev/null 2>&1 || true
"$MODDIR/bin/pabld" notify-boot-completed >/dev/null 2>&1 || true
"$MODDIR/bin/pabld" sync-vbh >/dev/null 2>&1 || true
"$MODDIR/bin/pabld" update-prop >/dev/null 2>&1 || true
"$MODDIR/bin/pabld" sync-rtc-anchor >/dev/null 2>&1 || true
{
    date
    "$MODDIR/bin/pabld" status
} >"$LOG_FILE" 2>&1

echo "- PABL-FB OTA Bridge hot install complete."
