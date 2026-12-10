// loader_arm64/src/entry.cpp
// C++20 | Android NDK arm64-v8a | Shared library bootstrap, EGL/input hooks & floating menu runtime
#include "gl_overlay.hpp"
#include "hook_engine.hpp"
#include "input_hook.hpp"
#include "offsets.hpp"
#include "overlay_menu.hpp"
#include "physics_sim.hpp"

#include <EGL/egl.h>
#include <android/log.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <jni.h>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace telemetry {

namespace {

constexpr const char* kLogTag = "pool_telemetry";

using EglSwapBuffersFn = EGLBoolean (*)(EGLDisplay, EGLSurface);

std::atomic<bool> g_started{false};
std::atomic<bool> g_stop_worker{false};
std::atomic<bool> g_reload_requested{false};
std::atomic<EglSwapBuffersFn> g_orig_egl_swap{nullptr};
std::atomic<size_t> g_egl_hook_count{0};
std::atomic<uintptr_t> g_target_module_base{0};

std::mutex g_frame_mutex;
TrajectoryFrame g_latest_frame;
RuntimeStatus g_runtime_status;
GlOverlayRenderer g_renderer;
FloatingMenu g_menu;

std::string resolve_package_name() {
    std::ifstream cmdline("/proc/self/cmdline");
    std::string pkg;
    if (cmdline.is_open()) {
        std::getline(cmdline, pkg, '\0');
    }
    return pkg;
}

std::string primary_config_path() {
    const std::string pkg = resolve_package_name();
    if (!pkg.empty() && pkg != "usap64" && pkg != "<pre-initialized>" && pkg.find('.') != std::string::npos) {
        return "/sdcard/Android/data/" + pkg + "/files/offsets.json";
    }
    return "/sdcard/Android/data/com.miniclip.eightballpool/files/offsets.json";
}

bool load_offsets_with_fallback(GameMemoryReader& reader) {
    if (reader.load_config_file(primary_config_path())) {
        return true;
    }
    return reader.load_config_file("/data/local/tmp/offsets.json");
}

bool handle_touch_event(int action, float x, float y) {
    return g_menu.on_touch(action, x, y);
}

EGLBoolean hooked_egl_swap_buffers(EGLDisplay dpy, EGLSurface surface) {
    static auto fps_window_start = std::chrono::steady_clock::now();
    static int fps_frame_counter = 0;
    static float cached_fps = 60.0f;

    EGLint surf_w = 0;
    EGLint surf_h = 0;
    eglQuerySurface(dpy, surface, EGL_WIDTH, &surf_w);
    eglQuerySurface(dpy, surface, EGL_HEIGHT, &surf_h);

    if (surf_w >= 480 && surf_h >= 320) {
        static std::atomic<bool> logged_first_frame{false};
        if (!logged_first_frame.exchange(true, std::memory_order_acq_rel)) {
            __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                "First eglSwapBuffers render frame: %dx%d", surf_w, surf_h);
        }
        ++fps_frame_counter;
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - fps_window_start).count();
        if (elapsed_ms >= 500) {
            cached_fps = (static_cast<float>(fps_frame_counter) * 1000.0f) / static_cast<float>(elapsed_ms);
            fps_frame_counter = 0;
            fps_window_start = now;
        }

        const OverlaySettings settings = g_menu.snapshot_settings();
        TrajectoryFrame snapshot_copy;
        RuntimeStatus status_copy{};
        {
            // Non-blocking try_lock guarantees zero frame pacing stalls on the GL thread
            std::unique_lock<std::mutex> lock(g_frame_mutex, std::try_to_lock);
            if (lock.owns_lock()) {
                if (g_latest_frame.active) {
                    snapshot_copy = g_latest_frame;
                }
                status_copy = g_runtime_status;
            }
        }
        status_copy.egl_hook_count = g_egl_hook_count.load(std::memory_order_relaxed);
        status_copy.input_hook_count = InputHook::hooked_slot_count();
        status_copy.surface_w = surf_w;
        status_copy.surface_h = surf_h;
        status_copy.fps = cached_fps;

        g_renderer.render(dpy, surface, snapshot_copy, settings, &g_menu, status_copy);
    }

    auto orig = g_orig_egl_swap.load(std::memory_order_acquire);
    if (!orig) {
        orig = reinterpret_cast<EglSwapBuffersFn>(dlsym(RTLD_NEXT, "eglSwapBuffers"));
        g_orig_egl_swap.store(orig, std::memory_order_release);
    }
    return orig ? orig(dpy, surface) : EGL_FALSE;
}

void install_graphics_and_input_hooks(uintptr_t target_module_base = 0) {
    auto* repl_egl = reinterpret_cast<void*>(&hooked_egl_swap_buffers);

    void* orig_app = nullptr;
    const size_t app_count = HookEngine::hook_plt_symbol("", "eglSwapBuffers", repl_egl, &orig_app);

    void* orig_direct = nullptr;
    size_t direct_count = 0;
    if (target_module_base != 0) {
        g_target_module_base.store(target_module_base, std::memory_order_release);
        direct_count = HookEngine::hook_module_plt_by_base(
            target_module_base, "eglSwapBuffers", repl_egl, &orig_direct);
    }

    void* orig_rt = nullptr;
    const size_t rt_count = HookEngine::hook_plt_symbol(
        "libandroid_runtime.so", "eglSwapBuffers", repl_egl, &orig_rt);

    void* orig_ptr = (orig_direct && orig_direct != repl_egl) ? orig_direct
                   : (orig_app && orig_app != repl_egl)       ? orig_app
                   : (orig_rt && orig_rt != repl_egl)         ? orig_rt
                                                              : nullptr;
    if (orig_ptr != nullptr && !g_orig_egl_swap.load(std::memory_order_acquire)) {
        g_orig_egl_swap.store(reinterpret_cast<EglSwapBuffersFn>(orig_ptr), std::memory_order_release);
    } else if (!g_orig_egl_swap.load(std::memory_order_acquire)) {
        void* fallback = dlsym(RTLD_DEFAULT, "eglSwapBuffers");
        if (fallback && fallback != repl_egl) {
            g_orig_egl_swap.store(reinterpret_cast<EglSwapBuffersFn>(fallback), std::memory_order_release);
        }
    }

    const size_t total_egl = app_count + direct_count + rt_count;
    if (total_egl > 0) {
        g_egl_hook_count.store(total_egl, std::memory_order_release);
    }

    const size_t input_count = InputHook::hooked_slot_count() > 0
                                   ? InputHook::hooked_slot_count()
                                   : InputHook::install(&handle_touch_event);

    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "Installed hooks: egl(app=%zu direct=%zu rt=%zu orig=%p) input=%zu",
        app_count,
        direct_count,
        rt_count,
        orig_ptr,
        input_count);
}

void restore_hooks() {
    InputHook::uninstall();
    if (auto orig = g_orig_egl_swap.load(std::memory_order_acquire)) {
        HookEngine::hook_plt_symbol("", "eglSwapBuffers", reinterpret_cast<void*>(orig), nullptr);
        if (const uintptr_t base = g_target_module_base.load(std::memory_order_acquire)) {
            HookEngine::hook_module_plt_by_base(base, "eglSwapBuffers", reinterpret_cast<void*>(orig), nullptr);
        }
        HookEngine::hook_plt_symbol(
            "libandroid_runtime.so", "eglSwapBuffers", reinterpret_cast<void*>(orig), nullptr);
    }
    g_egl_hook_count.store(0, std::memory_order_release);
}

void publish_status(const GameMemoryReader& reader, bool cfg_ok) {
    std::lock_guard<std::mutex> lock(g_frame_mutex);
    g_runtime_status.target_attached = reader.is_attached();
    g_runtime_status.config_loaded = cfg_ok;
    const std::string& tag = reader.config().config_build_tag;
    std::snprintf(g_runtime_status.build_tag, sizeof(g_runtime_status.build_tag), "%s",
                  tag.empty() ? "unconfigured" : tag.c_str());
}

void worker_loop() {
    // Install EGL + touch hooks immediately so the floating menu appears on first game frame
    install_graphics_and_input_hooks();

    GameMemoryReader reader;
    bool cfg_ok = load_offsets_with_fallback(reader);
    bool target_egl_hooked = false;
    if (reader.attach_target()) {
        install_graphics_and_input_hooks(reader.module_base());
        target_egl_hooked = true;
    }
    publish_status(reader, cfg_ok);

    while (!g_stop_worker.load(std::memory_order_acquire)) {
        const bool want_reload =
            g_reload_requested.exchange(false, std::memory_order_acq_rel) ||
            g_menu.consume_reload_request();
        if (want_reload) {
            cfg_ok = load_offsets_with_fallback(reader);
            if (reader.attach_target()) {
                install_graphics_and_input_hooks(reader.module_base());
                target_egl_hooked = true;
            }
            publish_status(reader, cfg_ok);
        }

        if (!reader.is_attached()) {
            if (reader.attach_target()) {
                install_graphics_and_input_hooks(reader.module_base());
                target_egl_hooked = true;
                publish_status(reader, cfg_ok);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            continue;
        }

        if (!target_egl_hooked) {
            install_graphics_and_input_hooks(reader.module_base());
            target_egl_hooked = true;
        }

        const OverlaySettings settings = g_menu.snapshot_settings();
        if (settings.master_enabled) {
            GameSnapshot snap{};
            TrajectoryFrame next_frame{};
            if (reader.poll_snapshot(snap)) {
                PhysicsParams params{};
                params.max_cue_bounces = settings.max_bounces;
                params.max_object_bounces = settings.max_bounces;
                params.cue_deflection_preview_len = settings.cue_deflection ? 72.0 : 0.0;
                next_frame = PhysicsSolver::solve(snap, params);
            }
            std::lock_guard<std::mutex> lock(g_frame_mutex);
            g_latest_frame = std::move(next_frame);
        } else {
            std::lock_guard<std::mutex> lock(g_frame_mutex);
            g_latest_frame.active = false;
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
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "pool_telemetry arm64-v8a initialized (floating menu v2)");
    std::thread(worker_loop).detach();
}

} // namespace

} // namespace telemetry

__attribute__((constructor))
static void on_library_loaded() {
    telemetry::start_once();
}

__attribute__((destructor))
static void on_library_unloaded() {
    telemetry::g_stop_worker.store(true, std::memory_order_release);
    telemetry::restore_hooks();
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* /*vm*/, void* /*reserved*/) {
    telemetry::start_once();
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNICALL
Java_com_telemetry_LoaderBridge_nativeSetEnabled(JNIEnv* /*env*/, jclass /*cls*/, jboolean enabled) {
    telemetry::g_menu.set_master_enabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_telemetry_LoaderBridge_nativeReloadOffsets(JNIEnv* /*env*/, jclass /*cls*/) {
    telemetry::g_reload_requested.store(true, std::memory_order_release);
}
