// loader_arm64/src/input_hook.hpp
// C++20 | Android NDK arm64-v8a | libandroid_runtime InputConsumer::consume PLT touch interceptor
#pragma once

#include <cstddef>

namespace telemetry {

// Returns true when the overlay menu consumed the touch event (blocking passthrough to game canvas).
using TouchCallback = bool (*)(int action, float x, float y);

class InputHook {
public:
    static size_t install(TouchCallback callback);
    static void uninstall();
    [[nodiscard]] static size_t hooked_slot_count() noexcept;
};

} // namespace telemetry
