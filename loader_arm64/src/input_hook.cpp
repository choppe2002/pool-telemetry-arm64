// loader_arm64/src/input_hook.cpp
// C++20 | Android NDK arm64-v8a | libandroid_runtime InputConsumer::consume PLT touch interceptor
#include "input_hook.hpp"

#include "hook_engine.hpp"

#include <android/input.h>
#include <android/log.h>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <dlfcn.h>

namespace telemetry {

namespace {

constexpr const char* kLogTag = "pool_telemetry";

// Verified Android 10-16 ARM64 Itanium C++ ABI symbols in libinput.so / libandroid_runtime.so
constexpr const char* kSymInputConsume =
    "_ZN7android13InputConsumer7consumeEPNS_26InputEventFactoryInterfaceEblPjPPNS_10InputEventE";
constexpr const char* kSymSendFinished =
    "_ZN7android13InputConsumer18sendFinishedSignalEjb";

using ConsumeFn = int32_t (*)(
    void* thiz,
    void* factory,
    bool consume_batches,
    int64_t frame_time,
    uint32_t* out_seq,
    AInputEvent** out_event);

using SendFinishedFn = int32_t (*)(void* thiz, uint32_t seq, bool handled);
using AInputQueueGetEventFn = int32_t (*)(AInputQueue* queue, AInputEvent** out_event);

std::atomic<TouchCallback> g_callback{nullptr};
std::atomic<ConsumeFn> g_orig_consume{nullptr};
std::atomic<SendFinishedFn> g_send_finished{nullptr};
std::atomic<AInputQueueGetEventFn> g_orig_queue_get{nullptr};
std::atomic<size_t> g_hooked_slots{0};

bool dispatch_motion_event(const AInputEvent* event) noexcept {
    if (!event || AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION) {
        return false;
    }
    const auto cb = g_callback.load(std::memory_order_acquire);
    if (!cb) {
        return false;
    }
    const int32_t action = AMotionEvent_getAction(event);
    const float x = AMotionEvent_getX(event, 0);
    const float y = AMotionEvent_getY(event, 0);
    return cb(action, x, y);
}

int32_t hooked_input_consume(
    void* thiz,
    void* factory,
    bool consume_batches,
    int64_t frame_time,
    uint32_t* out_seq,
    AInputEvent** out_event) {
    const auto orig = g_orig_consume.load(std::memory_order_acquire);
    if (!orig) {
        return -EAGAIN;
    }

    const int32_t status = orig(thiz, factory, consume_batches, frame_time, out_seq, out_event);
    if (status == 0 && out_event != nullptr && *out_event != nullptr) {
        if (dispatch_motion_event(*out_event)) {
            const auto send_fin = g_send_finished.load(std::memory_order_acquire);
            if (send_fin && out_seq != nullptr) {
                // Acknowledge sequence number immediately so InputDispatcher never ANRs
                send_fin(thiz, *out_seq, true);
                *out_event = nullptr;
                return -EAGAIN; // android::WOULD_BLOCK
            }
        }
    }
    return status;
}

int32_t hooked_queue_get_event(AInputQueue* queue, AInputEvent** out_event) {
    const auto orig = g_orig_queue_get.load(std::memory_order_acquire);
    if (!orig) {
        return -1;
    }
    const int32_t rc = orig(queue, out_event);
    if (rc >= 0 && out_event != nullptr && *out_event != nullptr) {
        if (dispatch_motion_event(*out_event)) {
            AInputQueue_finishEvent(queue, *out_event, 1);
            *out_event = nullptr;
            return -1;
        }
    }
    return rc;
}

} // namespace

size_t InputHook::install(TouchCallback callback) {
    g_callback.store(callback, std::memory_order_release);

    if (!g_send_finished.load(std::memory_order_acquire)) {
        void* fin_sym = dlsym(RTLD_DEFAULT, kSymSendFinished);
        if (fin_sym) {
            g_send_finished.store(reinterpret_cast<SendFinishedFn>(fin_sym), std::memory_order_release);
        }
    }

    size_t total = 0;

    auto* repl_consume = reinterpret_cast<void*>(&hooked_input_consume);
    void* orig_consume = nullptr;
    const size_t c1 = HookEngine::hook_plt_symbol(
        "libandroid_runtime.so",
        kSymInputConsume,
        repl_consume,
        &orig_consume);
    if (orig_consume && orig_consume != repl_consume && !g_orig_consume.load(std::memory_order_acquire)) {
        g_orig_consume.store(reinterpret_cast<ConsumeFn>(orig_consume), std::memory_order_release);
    }
    total += c1;

    auto* repl_q = reinterpret_cast<void*>(&hooked_queue_get_event);
    void* orig_q = nullptr;
    const size_t c2 = HookEngine::hook_plt_symbol(
        "",
        "AInputQueue_getEvent",
        repl_q,
        &orig_q);
    if (orig_q && orig_q != repl_q && !g_orig_queue_get.load(std::memory_order_acquire)) {
        g_orig_queue_get.store(reinterpret_cast<AInputQueueGetEventFn>(orig_q), std::memory_order_release);
    }
    total += c2;

    if (total > 0) {
        g_hooked_slots.store(total, std::memory_order_release);
    }

    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "Installed touch PLT hooks: runtime=%zu queue=%zu sendFinished=%p",
        c1,
        c2,
        reinterpret_cast<void*>(g_send_finished.load(std::memory_order_acquire)));
    return total;
}

void InputHook::uninstall() {
    g_callback.store(nullptr, std::memory_order_release);

    if (auto orig = g_orig_consume.load(std::memory_order_acquire)) {
        HookEngine::hook_plt_symbol(
            "libandroid_runtime.so",
            kSymInputConsume,
            reinterpret_cast<void*>(orig),
            nullptr);
    }
    if (auto orig_q = g_orig_queue_get.load(std::memory_order_acquire)) {
        HookEngine::hook_plt_symbol(
            "",
            "AInputQueue_getEvent",
            reinterpret_cast<void*>(orig_q),
            nullptr);
    }
    g_hooked_slots.store(0, std::memory_order_release);
}

size_t InputHook::hooked_slot_count() noexcept {
    return g_hooked_slots.load(std::memory_order_acquire);
}

} // namespace telemetry
