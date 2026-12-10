# apk_pipeline/LoaderBridge.smali
# Dalvik Smali | Android API 24+ | arm64-v8a | JNI bridge for libpool_telemetry.so
.class public final Lcom/telemetry/LoaderBridge;
.super Ljava/lang/Object;

.field private static volatile sLoaded:Z

.method static constructor <clinit>()V
    .registers 1

    invoke-static {}, Lcom/telemetry/LoaderBridge;->ensureLoaded()Z

    return-void
.end method

.method public constructor <init>()V
    .registers 1

    invoke-direct {p0}, Ljava/lang/Object;-><init>()V

    return-void
.end method

.method public static declared-synchronized ensureLoaded()Z
    .registers 4

    const-class v0, Lcom/telemetry/LoaderBridge;

    monitor-enter v0

    :try_start_0
    sget-boolean v1, Lcom/telemetry/LoaderBridge;->sLoaded:Z
    :try_end_0
    .catchall {:try_start_0 .. :try_end_0} :catchall_0

    if-eqz v1, :cond_0

    const/4 v1, 0x1

    monitor-exit v0

    return v1

    :cond_0
    :try_start_1
    const-string v1, "pool_telemetry"

    invoke-static {v1}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V

    const/4 v1, 0x1

    sput-boolean v1, Lcom/telemetry/LoaderBridge;->sLoaded:Z
    :try_end_1
    .catch Ljava/lang/UnsatisfiedLinkError; {:try_start_1 .. :try_end_1} :catch_0
    .catchall {:try_start_1 .. :try_end_1} :catchall_0

    monitor-exit v0

    return v1

    :catch_0
    move-exception v1

    :try_start_2
    const-string v2, "pool_telemetry"

    const-string v3, "Failed to load libpool_telemetry.so"

    invoke-static {v2, v3, v1}, Landroid/util/Log;->e(Ljava/lang/String;Ljava/lang/String;Ljava/lang/Throwable;)I
    :try_end_2
    .catchall {:try_start_2 .. :try_end_2} :catchall_0

    const/4 v1, 0x0

    monitor-exit v0

    return v1

    :catchall_0
    move-exception v1

    monitor-exit v0

    throw v1
.end method

.method public static native nativeSetEnabled(Z)V
.end method

.method public static native nativeReloadOffsets()V
.end method
