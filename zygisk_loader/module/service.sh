#!/system/bin/sh
# zygisk_loader/module/service.sh
MODDIR=${0%/*}
PKG="com.miniclip.eightballpool"
SRC_CFG="$MODDIR/payload/offsets.json"

while [ "$(getprop sys.boot_completed)" != "1" ]; do
    sleep 2
done

if [ ! -f "$SRC_CFG" ]; then
    exit 0
fi

# Seed fallback offsets.json only if absent so user-tuned configs are preserved
if [ ! -f "/data/local/tmp/offsets.json" ]; then
    cp "$SRC_CFG" "/data/local/tmp/offsets.json" 2>/dev/null
    chmod 0644 "/data/local/tmp/offsets.json" 2>/dev/null
    chcon u:object_r:shell_data_file:s0 "/data/local/tmp/offsets.json" 2>/dev/null
fi

APP_FILES="/sdcard/Android/data/$PKG/files"
if [ -d "/sdcard/Android/data/$PKG" ] && [ ! -f "$APP_FILES/offsets.json" ]; then
    mkdir -p "$APP_FILES" 2>/dev/null
    cp "$SRC_CFG" "$APP_FILES/offsets.json" 2>/dev/null
    chmod 0644 "$APP_FILES/offsets.json" 2>/dev/null
fi
