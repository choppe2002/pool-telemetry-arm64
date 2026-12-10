// zygisk_loader/src/elf_loader.cpp
// C++20 | Android NDK arm64-v8a | ELF64 header audit, /proc/self/maps enumeration & android_dlopen_ext lifecycle
#include "elf_loader.hpp"

#include <android/dlext.h>
#include <android/log.h>
#include <cerrno>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <fstream>
#include <limits>
#include <link.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace zygisk_pool {

namespace {

constexpr const char* kLogTag = "pool_zygisk";
constexpr uint32_t kRequiredPageAlign = 16384u;

bool pread_exact(int fd, void* dst, size_t len, off_t offset) noexcept {
    auto* out = static_cast<uint8_t*>(dst);
    size_t done = 0;
    while (done < len) {
        const ssize_t n = pread(fd, out + done, len - done, offset + static_cast<off_t>(done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) {
            errno = ENODATA;
            return false;
        }
        done += static_cast<size_t>(n);
    }
    return true;
}

struct PhdrSearchState {
    std::string_view needle;
    bool found = false;
};

int dl_iterate_cb(struct dl_phdr_info* info, size_t /*size*/, void* data) {
    auto* state = static_cast<PhdrSearchState*>(data);
    if (!info || !info->dlpi_name) {
        return 0;
    }
    if (std::string_view(info->dlpi_name).find(state->needle) != std::string_view::npos) {
        state->found = true;
        return 1;
    }
    return 0;
}

} // namespace

ElfAuditResult ElfImageAudit::inspect_fd(int fd) {
    ElfAuditResult res{};
    if (fd < 0) {
        res.error_code = EBADF;
        res.error_detail = "invalid file descriptor";
        return res;
    }

    struct stat st{};
    if (fstat(fd, &st) != 0) {
        res.error_code = errno;
        res.error_detail = "fstat failed";
        return res;
    }
    if (!S_ISREG(st.st_mode) || st.st_size < static_cast<off_t>(sizeof(Elf64_Ehdr))) {
        res.error_code = ENOEXEC;
        res.error_detail = "payload is not a regular ELF64 file";
        return res;
    }
    res.file_size = static_cast<uint64_t>(st.st_size);

    Elf64_Ehdr ehdr{};
    if (!pread_exact(fd, &ehdr, sizeof(ehdr), 0)) {
        res.error_code = errno;
        res.error_detail = "failed reading Elf64_Ehdr";
        return res;
    }

    if (ehdr.e_ident[EI_MAG0] != ELFMAG0 ||
        ehdr.e_ident[EI_MAG1] != ELFMAG1 ||
        ehdr.e_ident[EI_MAG2] != ELFMAG2 ||
        ehdr.e_ident[EI_MAG3] != ELFMAG3) {
        res.error_code = ENOEXEC;
        res.error_detail = "ELF magic mismatch";
        return res;
    }

    if (ehdr.e_ident[EI_CLASS] != ELFCLASS64 ||
        ehdr.e_ident[EI_DATA] != ELFDATA2LSB ||
        ehdr.e_ident[EI_VERSION] != EV_CURRENT) {
        res.error_code = ENOEXEC;
        res.error_detail = "ELF class/endianness mismatch (expected ELF64 LE)";
        return res;
    }

    if (ehdr.e_type != ET_DYN || ehdr.e_machine != EM_AARCH64) {
        res.error_code = ENOEXEC;
        res.error_detail = "ELF target mismatch (expected ET_DYN EM_AARCH64)";
        return res;
    }

    if (ehdr.e_ehsize != sizeof(Elf64_Ehdr) ||
        ehdr.e_phentsize != sizeof(Elf64_Phdr) ||
        ehdr.e_phnum == 0 ||
        ehdr.e_phnum > 128) {
        res.error_code = ENOEXEC;
        res.error_detail = "invalid Elf64_Ehdr program header table geometry";
        return res;
    }

    const uint64_t ph_table_bytes = static_cast<uint64_t>(ehdr.e_phnum) * sizeof(Elf64_Phdr);
    if (ehdr.e_phoff > res.file_size || ph_table_bytes > res.file_size - ehdr.e_phoff) {
        res.error_code = ENOEXEC;
        res.error_detail = "Elf64_Phdr table exceeds file size";
        return res;
    }

    if (ehdr.e_shnum > 0) {
        if (ehdr.e_shentsize != sizeof(Elf64_Shdr)) {
            res.error_code = ENOEXEC;
            res.error_detail = "invalid Elf64_Shdr entry size";
            return res;
        }
        const uint64_t sh_table_bytes = static_cast<uint64_t>(ehdr.e_shnum) * sizeof(Elf64_Shdr);
        if (ehdr.e_shoff > res.file_size || sh_table_bytes > res.file_size - ehdr.e_shoff) {
            res.error_code = ENOEXEC;
            res.error_detail = "Elf64_Shdr table exceeds file size";
            return res;
        }
    }

    std::vector<Elf64_Phdr> phdrs(ehdr.e_phnum);
    if (!pread_exact(fd, phdrs.data(), ph_table_bytes, static_cast<off_t>(ehdr.e_phoff))) {
        res.error_code = errno;
        res.error_detail = "failed reading Elf64_Phdr table";
        return res;
    }

    uint64_t min_va = std::numeric_limits<uint64_t>::max();
    uint64_t max_va = 0;
    uint32_t min_align = std::numeric_limits<uint32_t>::max();
    uint16_t load_count = 0;
    bool has_dyn = false;

    for (const Elf64_Phdr& ph : phdrs) {
        if (ph.p_type == PT_LOAD) {
            if (ph.p_filesz > ph.p_memsz ||
                ph.p_offset > res.file_size ||
                ph.p_filesz > res.file_size - ph.p_offset) {
                res.error_code = ENOEXEC;
                res.error_detail = "PT_LOAD segment bounds exceed file size";
                return res;
            }
            if (ph.p_vaddr < min_va) {
                min_va = ph.p_vaddr;
            }
            if (ph.p_vaddr + ph.p_memsz > max_va) {
                max_va = ph.p_vaddr + ph.p_memsz;
            }
            const uint32_t align32 = (ph.p_align > std::numeric_limits<uint32_t>::max())
                                         ? std::numeric_limits<uint32_t>::max()
                                         : static_cast<uint32_t>(ph.p_align);
            if (align32 < min_align) {
                min_align = align32;
            }
            ++load_count;
        } else if (ph.p_type == PT_DYNAMIC) {
            if (ph.p_offset > res.file_size || ph.p_filesz > res.file_size - ph.p_offset) {
                res.error_code = ENOEXEC;
                res.error_detail = "PT_DYNAMIC segment exceeds file size";
                return res;
            }
            has_dyn = true;
        }
    }

    if (load_count == 0 || !has_dyn) {
        res.error_code = ENOEXEC;
        res.error_detail = "missing PT_LOAD or PT_DYNAMIC segment";
        return res;
    }

    if (min_align < kRequiredPageAlign) {
        res.error_code = ENOEXEC;
        res.error_detail = "PT_LOAD p_align below 16KB page-size requirement";
        return res;
    }

    res.valid = true;
    res.entry_point = ehdr.e_entry;
    res.min_vaddr = min_va;
    res.max_vaddr = max_va;
    res.min_load_align = min_align;
    res.phnum = ehdr.e_phnum;
    res.load_segments = load_count;
    res.has_dynamic = true;
    res.error_code = 0;
    return res;
}

MapsEnumSummary ProcMapsAudit::scan_maps(std::string_view payload_needle, std::string_view loader_needle) {
    MapsEnumSummary summary{};
    std::ifstream maps("/proc/self/maps");
    if (!maps.is_open()) {
        return summary;
    }

    std::string line;
    while (std::getline(maps, line)) {
        ++summary.total_regions;
        if (!payload_needle.empty() && line.find(payload_needle) != std::string::npos) {
            ++summary.payload_regions;
        }
        if (!loader_needle.empty() && line.find(loader_needle) != std::string::npos) {
            ++summary.loader_regions;
        }
    }
    return summary;
}

bool ProcMapsAudit::is_soname_loaded(std::string_view soname_needle) {
    PhdrSearchState state{soname_needle, false};
    dl_iterate_phdr(dl_iterate_cb, &state);
    return state.found;
}

PayloadHandle::PayloadHandle(PayloadHandle&& other) noexcept
    : handle_(other.handle_), audit_(std::move(other.audit_)) {
    other.handle_ = nullptr;
    other.audit_ = ElfAuditResult{};
}

PayloadHandle& PayloadHandle::operator=(PayloadHandle&& other) noexcept {
    if (this != &other) {
        unload();
        handle_ = other.handle_;
        audit_ = std::move(other.audit_);
        other.handle_ = nullptr;
        other.audit_ = ElfAuditResult{};
    }
    return *this;
}

PayloadHandle::~PayloadHandle() {
    unload();
}

bool PayloadHandle::load_from_fd(int lib_fd, const char* soname) {
    if (handle_ != nullptr) {
        return true;
    }
    if (!soname || lib_fd < 0) {
        return false;
    }

    if (ProcMapsAudit::is_soname_loaded("libpool_telemetry.so")) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "libpool_telemetry.so already present in dl_iterate_phdr; skipping duplicate load");
        return false;
    }

    ElfAuditResult audit = ElfImageAudit::inspect_fd(lib_fd);
    if (!audit.valid) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "ELF64 audit rejected payload fd=%d: %s (errno=%d)",
                            lib_fd, audit.error_detail.c_str(), audit.error_code);
        return false;
    }

    const MapsEnumSummary before = ProcMapsAudit::scan_maps("libpool_telemetry.so", "zygisk");
    if (before.payload_regions > 0) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "/proc/self/maps already lists %zu libpool_telemetry.so regions; skipping",
                            before.payload_regions);
        return false;
    }

    android_dlextinfo dlext{};
    dlext.flags = ANDROID_DLEXT_USE_LIBRARY_FD;
    dlext.library_fd = lib_fd;

    dlerror(); // Clear stale thread-local linker error
    void* loaded = android_dlopen_ext(soname, RTLD_NOW | RTLD_LOCAL, &dlext);
    if (!loaded) {
        const char* err = dlerror();
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "android_dlopen_ext(%s, fd=%d) failed: %s",
                            soname, lib_fd, err ? err : "unknown linker error");
        return false;
    }

    handle_ = loaded;
    audit_ = std::move(audit);

    const MapsEnumSummary after = ProcMapsAudit::scan_maps("libpool_telemetry.so", "zygisk");
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "Loaded %s via fd=%d handle=%p (phnum=%u load=%u align=%u maps: %zu->%zu, payload=%zu)",
                        soname, lib_fd, handle_,
                        static_cast<unsigned>(audit_.phnum),
                        static_cast<unsigned>(audit_.load_segments),
                        audit_.min_load_align,
                        before.total_regions, after.total_regions,
                        after.payload_regions);
    return true;
}

bool PayloadHandle::unload() noexcept {
    if (!handle_) {
        return true;
    }
    dlerror();
    const int rc = dlclose(handle_);
    if (rc != 0) {
        const char* err = dlerror();
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "dlclose(%p) failed: %s", handle_, err ? err : "unknown");
    }
    handle_ = nullptr;
    audit_ = ElfAuditResult{};
    return rc == 0;
}

void* PayloadHandle::release_resident() noexcept {
    void* out = handle_;
    handle_ = nullptr;
    audit_ = ElfAuditResult{};
    return out;
}

} // namespace zygisk_pool
