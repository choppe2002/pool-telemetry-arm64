// zygisk_loader/src/elf_loader.hpp
// C++20 | Android NDK arm64-v8a | ELF64 header audit, /proc/self/maps enumeration & android_dlopen_ext lifecycle
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace zygisk_pool {

struct ElfAuditResult {
    bool valid = false;
    uint64_t file_size = 0;
    uint64_t entry_point = 0;
    uint64_t min_vaddr = 0;
    uint64_t max_vaddr = 0;
    uint32_t min_load_align = 0;
    uint16_t phnum = 0;
    uint16_t load_segments = 0;
    bool has_dynamic = false;
    int error_code = 0;
    std::string error_detail;
};

struct MapsEnumSummary {
    size_t total_regions = 0;
    size_t payload_regions = 0;
    size_t loader_regions = 0;
};

class ElfImageAudit {
public:
    static ElfAuditResult inspect_fd(int fd);
};

class ProcMapsAudit {
public:
    static MapsEnumSummary scan_maps(std::string_view payload_needle, std::string_view loader_needle);
    static bool is_soname_loaded(std::string_view soname_needle);
};

class PayloadHandle {
public:
    PayloadHandle() noexcept = default;
    PayloadHandle(const PayloadHandle&) = delete;
    PayloadHandle& operator=(const PayloadHandle&) = delete;

    PayloadHandle(PayloadHandle&& other) noexcept;
    PayloadHandle& operator=(PayloadHandle&& other) noexcept;
    ~PayloadHandle();

    bool load_from_fd(int lib_fd, const char* soname);
    bool unload() noexcept;
    void* release_resident() noexcept;

    [[nodiscard]] bool is_loaded() const noexcept { return handle_ != nullptr; }
    [[nodiscard]] void* raw_handle() const noexcept { return handle_; }
    [[nodiscard]] const ElfAuditResult& audit() const noexcept { return audit_; }

private:
    void* handle_ = nullptr;
    ElfAuditResult audit_{};
};

} // namespace zygisk_pool
