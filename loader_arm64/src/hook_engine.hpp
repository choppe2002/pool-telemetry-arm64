// loader_arm64/src/hook_engine.hpp
// C++20 | Android NDK arm64-v8a | Non-root ELF PLT/GOT hook & ARM64 inline trampoline
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace telemetry {

struct PltHookRecord {
    uintptr_t got_slot = 0;
    void* original = nullptr;
    void* replacement = nullptr;
    bool active = false;
};

struct InlineHookRecord {
    uintptr_t target = 0;
    uint8_t saved_bytes[16] = {};
    void* replacement = nullptr;
    bool active = false;
};

class HookEngine {
public:
    // Patches every GOT/PLT relocation entry matching `symbol_name` across loaded ELF objects
    // whose soname contains `module_filter` (empty = all non-system / game modules).
    // Returns the number of GOT slots hooked and writes the first original pointer into `out_orig`.
    static size_t hook_plt_symbol(
        std::string_view module_filter,
        std::string_view symbol_name,
        void* replacement,
        void** out_orig);

    // Patches GOT/PLT entries matching `symbol_name` directly by parsing the ELF64 headers
    // mapped at `module_base` (handles custom-loaded modules absent from dl_iterate_phdr).
    static size_t hook_module_plt_by_base(
        uintptr_t module_base,
        std::string_view symbol_name,
        void* replacement,
        void** out_orig);

    // Installs a 16-byte absolute ARM64 branch trampoline (LDR X16, #8; BR X16; .quad target).
    static bool install_inline_arm64(
        uintptr_t target_addr,
        void* replacement,
        InlineHookRecord& out_record);

    // Restores original 16 bytes of an inline hook.
    static bool remove_inline_arm64(InlineHookRecord& record);

    // Atomically swaps a GOT/data pointer slot with page-protection lift/restore and icache flush.
    static bool patch_pointer_atomic(uintptr_t slot_addr, void* new_val, void** out_old) noexcept;
};

} // namespace telemetry
