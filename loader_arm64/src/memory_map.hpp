// loader_arm64/src/memory_map.hpp
// C++20 | Android NDK arm64-v8a | In-process memory mapping, guarded reader & AOB scanner
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace telemetry {

struct MemoryRegion {
    uintptr_t start = 0;
    uintptr_t end = 0;
    uint32_t perms = 0; // bit 0: R, bit 1: W, bit 2: X
    uintptr_t offset = 0;
    std::string path;

    [[nodiscard]] bool readable() const noexcept { return (perms & 1u) != 0; }
    [[nodiscard]] bool writable() const noexcept { return (perms & 2u) != 0; }
    [[nodiscard]] bool executable() const noexcept { return (perms & 4u) != 0; }
    [[nodiscard]] size_t size() const noexcept { return end > start ? (end - start) : 0; }
};

struct ModuleView {
    std::string name;
    uintptr_t base = 0;
    uintptr_t end = 0;
    std::vector<MemoryRegion> regions;

    [[nodiscard]] bool valid() const noexcept { return base != 0 && end > base; }
};

struct BytePattern {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask; // 0xFF = exact match, 0x00 = wildcard

    [[nodiscard]] bool empty() const noexcept { return bytes.empty(); }
    [[nodiscard]] size_t size() const noexcept { return bytes.size(); }

    // Parses IDA-style byte patterns such as "F4 4F BE A9 ? ? ? 90 FD 7B 01 A9"
    static std::optional<BytePattern> parse(std::string_view pattern_str);
};

class MemoryMap {
public:
    // Enumerates /proc/self/maps; zero root requirement.
    static std::vector<MemoryRegion> snapshot_regions();

    // Finds the base and segments for a loaded shared object matching `substr`.
    static std::optional<ModuleView> find_module(std::string_view substr);

    // Safe in-process read using process_vm_readv (no SIGSEGV on unmapped/stale pointers).
    static bool safe_read(uintptr_t addr, void* out, size_t len) noexcept;

    template <typename T>
    static bool read_val(uintptr_t addr, T& out) noexcept {
        return safe_read(addr, &out, sizeof(T));
    }

    template <typename T>
    static std::optional<T> read(uintptr_t addr) noexcept {
        T val{};
        if (!safe_read(addr, &val, sizeof(T))) {
            return std::nullopt;
        }
        return val;
    }

    // Walks a pointer chain: base + rva -> *(ptr + offsets[0]) -> ... + final_disp.
    static std::optional<uintptr_t> resolve_chain(
        uintptr_t module_base,
        uintptr_t rva,
        const std::vector<intptr_t>& offsets,
        intptr_t final_displacement = 0) noexcept;

    // Scans executable (or all readable) regions of a module for an IDA-style byte pattern.
    static std::optional<uintptr_t> scan_module(
        const ModuleView& mod,
        const BytePattern& pat,
        bool executable_only = true);

    // Scans all readable regions for an exact ASCII string and returns its runtime address.
    static std::optional<uintptr_t> find_string(
        const ModuleView& mod,
        std::string_view needle);

    // Decodes an ARM64 ADRP + ADD (immediate) pair at `adrp_addr` into the target virtual address.
    // Returns std::nullopt if the instructions at `adrp_addr` / `adrp_addr + 4` are not ADRP + ADD.
    static std::optional<uintptr_t> decode_adrp_add(uintptr_t adrp_addr) noexcept;

    // Decodes an ARM64 ADRP + LDR (64-bit unsigned offset) pair at `adrp_addr` into the target slot address.
    static std::optional<uintptr_t> decode_adrp_ldr(uintptr_t adrp_addr) noexcept;

    // Decodes an ARM64 B / BL PC-relative branch instruction into its target address.
    static std::optional<uintptr_t> decode_branch(uintptr_t insn_addr) noexcept;
};

} // namespace telemetry
