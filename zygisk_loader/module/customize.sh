#!/system/bin/sh
# zygisk_loader/module/customize.sh
SKIPUNZIP=0

if [ "$ARCH" != "arm64" ]; then
    abort "! Unsupported architecture '$ARCH'. This module targets arm64-v8a only."
fi

if [ ! -f "$MODPATH/zygisk/arm64-v8a.so" ]; then
    abort "! Missing zygisk/arm64-v8a.so in module archive."
fi

if [ ! -f "$MODPATH/payload/libpool_telemetry.so" ]; then
    abort "! Missing payload/libpool_telemetry.so in module archive."
fi

ui_print "- Setting permissions and SELinux contexts for arm64-v8a payload"
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/zygisk/arm64-v8a.so" 0 0 0755 u:object_r:system_file:s0
set_perm "$MODPATH/payload/libpool_telemetry.so" 0 0 0755 u:object_r:system_file:s0

if [ -f "$MODPATH/payload/offsets.json" ]; then
    set_perm "$MODPATH/payload/offsets.json" 0 0 0644 u:object_r:system_file:s0
fi
