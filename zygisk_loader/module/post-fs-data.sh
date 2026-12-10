#!/system/bin/sh
# zygisk_loader/module/post-fs-data.sh
MODDIR=${0%/*}

if [ -f "$MODDIR/payload/libpool_telemetry.so" ]; then
    chmod 0755 "$MODDIR/payload/libpool_telemetry.so" 2>/dev/null
    chcon u:object_r:system_file:s0 "$MODDIR/payload/libpool_telemetry.so" 2>/dev/null
fi

if [ -f "$MODDIR/zygisk/arm64-v8a.so" ]; then
    chmod 0755 "$MODDIR/zygisk/arm64-v8a.so" 2>/dev/null
    chcon u:object_r:system_file:s0 "$MODDIR/zygisk/arm64-v8a.so" 2>/dev/null
fi
