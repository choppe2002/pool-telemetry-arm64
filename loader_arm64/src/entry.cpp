// loader_arm64/src/entry.cpp
// C++20 | Android NDK arm64-v8a | Shared library bootstrap, JNI bridge & eglSwapBuffers hook
#include "gl_overlay.hpp"
#include "hook_engine.hpp"
#include "offsets.hpp"
#include "physics_sim.hpp"

#include <EGL/egl.h>
#include <android/log.h>
#include <atomic>
#include <chrono>
#include <dlfcn.h>
#include <fstream>
#include <jni.h>
#include <mutex>
#include <string>
#include <thread>

namespace telemetry {

namespace {

constexpr const char* kLogTag = "pool_telemetry";

using EglSwapBuffersFn = EGLBoolean (*)(EGLDisplay, EGLSurface);

std::atomic<bool> g_started{false};
std::atomic<bool> g_enabled{true};
std::atomic<bool> g_reload_requested{false};
std::atomic<EglSwapBuffersFn> g_orig_egl_swap{nullptr};

std::mutex g_frame_mutex;
TrajectoryFrame g_latest_frame;
GlOverlayRenderer g_renderer;

std::string resolve_package_name() {
    std::ifstream cmdline("/proc/self/cmdline");
    std::string pkg;
    if (cmdline.is_open()) {
        std::getline(cmdline, pkg, '\0');
    }
    return pkg;
}

std::string default_config_path() {
    const std::string pkg = resolve_package_name();
    if (!pkg.empty()) {
        return "/sdcard/Android/data/" + pkg + "/files/offsets.json";
    }
    return "/data/local/tmp/offsets.json";
}

EGLBoolean hooked_egl_swap_buffers(EGLDisplay dpy, EGLSurface surface) {
    if (g_enabled.load(std::memory_order_relaxed)) {
        TrajectoryFrame snapshot_copy;
        bool has_frame = false;
        {
            // Non-blocking try_lock guarantees zero frame pacing stalls on the GL thread
            std::unique_lock<std::mutex> lock(g_frame_mutex, std::try_to_lock);
            if (lock.owns_lock() && g_latest_frame.active) {
                snapshot_copy = g_latest_frame;
                has_frame = true;
            }
        }
        if (has_frame) {
            g_renderer.render(dpy, surface, snapshot_copy);
        }
    }

    auto orig = g_orig_egl_swap.load(std::memory_order_acquire);
    if (!orig) {
        orig = reinterpret_cast<EglSwapBuffersFn>(dlsym(RTLD_NEXT, "eglSwapBuffers"));
        g_orig_egl_swap.store(orig, std::memory_order_release);
    }
    return orig ? orig(dpy, surface) : EGL_FALSE;
}

void install_graphics_hook() {
    void* orig_ptr = nullptr;
    const size_t count = HookEngine::hook_plt_symbol(
        "",
        "eglSwapBuffers",
        reinterpret_cast<void*>(&hooked_egl_swap_buffers),
        &orig_ptr);

    if (orig_ptr != nullptr) {
        g_orig_egl_swap.store(reinterpret_cast<EglSwapBuffersFn>(orig_ptr), std::memory_order_release);
    } else {
        void* fallback = dlsym(RTLD_DEFAULT, "eglSwapBuffers");
        g_orig_egl_swap.store(reinterpret_cast<EglSwapBuffersFn>(fallback), std::memory_order_release);
    }

    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "Installed eglSwapBuffers PLT hooks: count=%zu orig=%p",
                        count, orig_ptr);
}

void worker_loop() {
    const std::string cfg_path = default_config_path();
    GameMemoryReader reader;
    reader.load_config_file(cfg_path);

    // Wait for target engine shared object to be mapped by the APK loader
    bool hook_installed = false;
    while (true) {
        if (g_reload_requested.exchange(false, std::memory_order_acq_rel)) {
            reader.load_config_file(cfg_path);
            reader.attach_target();
        }

        if (!reader.is_attached()) {
            if (reader.attach_target() && !hook_installed) {
                install_graphics_hook();
                hook_installed = true;
            }
            if (!reader.is_attached()) {
                // Retry every 500ms while waiting for game .so or config update
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }
        }

        if (!hook_installed) {
            install_graphics_hook();
            hook_installed = true;
        }

        if (g_enabled.load(std::memory_order_relaxed)) {
            GameSnapshot snap{};
            TrajectoryFrame next_frame{};
            if (reader.poll_snapshot(snap)) {
                next_frame = PhysicsSolver::solve(snap);
            }
            std::lock_guard<std::mutex> lock(g_frame_mutex);
            g_latest_frame = std::move(next_frame);
        }

        // 60 Hz polling cadence (~16.6 ms; <0.25 ms CPU cost per tick)
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}

void start_once() {
    bool expected = false;
    if (!g_started.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "pool_telemetry arm64-v8a initialized");
    std::thread(worker_loop).detach();
}

} // namespace

} // namespace telemetry

__attribute__((constructor))
static void on_library_loaded() {
    telemetry::start_once();
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* /*vm*/, void* /*reserved*/) {
    telemetry::start_once();
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNICALL
Java_com_telemetry_LoaderBridge_nativeSetEnabled(JNIEnv* /*env*/, jclass /*cls*/, jboolean enabled) {
    telemetry::g_enabled.store(enabled == JNI_TRUE, std::memory_order_release);
}

extern "C" JNIEXPORT void JNICALL
Java_com_telemetry_LoaderBridge_nativeReloadOffsets(JNIEnv* /*env*/, jclass /*cls*/) {
    telemetry::g_reload_requested.store(true, std::memory_order_release);
}
