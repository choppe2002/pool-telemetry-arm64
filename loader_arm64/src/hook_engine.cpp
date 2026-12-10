// loader_arm64/src/hook_engine.cpp
// C++20 | Android NDK arm64-v8a | ELF64 PT_DYNAMIC PLT/GOT patcher & ARM64 trampoline
#include "hook_engine.hpp"

#include <android/log.h>
#include <cstring>
#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

namespace telemetry {

namespace {

constexpr const char* kLogTag = "pool_telemetry";

#ifndef R_AARCH64_GLOB_DAT
#define R_AARCH64_GLOB_DAT 1025
#endif
#ifndef R_AARCH64_JUMP_SLOT
#define R_AARCH64_JUMP_SLOT 1026
#endif

uintptr_t page_align_down(uintptr_t addr) noexcept {
    static const uintptr_t page_size = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    return addr & ~(page_size - 1u);
}

size_t page_span(uintptr_t addr, size_t len) noexcept {
    static const uintptr_t page_size = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    const uintptr_t start = page_align_down(addr);
    const uintptr_t end = (addr + len + page_size - 1u) & ~(page_size - 1u);
    return static_cast<size_t>(end - start);
}

struct PltWalkContext {
    std::string_view module_filter;
    std::string_view symbol_name;
    void* replacement = nullptr;
    void** out_orig = nullptr;
    size_t patched_count = 0;
};

int iterate_phdr_cb(struct dl_phdr_info* info, size_t /*size*/, void* data) {
    auto* ctx = static_cast<PltWalkContext*>(data);
    if (!info || !info->dlpi_name) {
        return 0;
    }

    const std::string_view soname(info->dlpi_name);
    // Never hook our own telemetry shared object
    if (soname.find("pool_telemetry") != std::string_view::npos) {
        return 0;
    }

    if (!ctx->module_filter.empty()) {
        if (soname.find(ctx->module_filter) == std::string_view::npos) {
            return 0;
        }
    } else {
        // Default: skip core Android system libraries so we only hook app/engine binaries
        if (soname.find("/system/") == 0 || soname.find("/apex/") == 0 || soname.find("/vendor/") == 0) {
            return 0;
        }
    }

    const Elf64_Dyn* dyn = nullptr;
    for (Elf64_Half i = 0; i < info->dlpi_phnum; ++i) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) {
            dyn = reinterpret_cast<const Elf64_Dyn*>(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
            break;
        }
    }
    if (!dyn) {
        return 0;
    }

    const Elf64_Sym* symtab = nullptr;
    const char* strtab = nullptr;
    const Elf64_Rela* jmprel = nullptr;
    size_t jmprel_sz = 0;
    const Elf64_Rela* rela = nullptr;
    size_t rela_sz = 0;

    auto resolve_dyn_ptr = [base = info->dlpi_addr](Elf64_Addr ptr) noexcept -> uintptr_t {
        if (ptr == 0) return 0;
        return (ptr < base) ? static_cast<uintptr_t>(base + ptr) : static_cast<uintptr_t>(ptr);
    };

    for (; dyn->d_tag != DT_NULL; ++dyn) {
        switch (dyn->d_tag) {
            case DT_SYMTAB:
                symtab = reinterpret_cast<const Elf64_Sym*>(resolve_dyn_ptr(dyn->d_un.d_ptr));
                break;
            case DT_STRTAB:
                strtab = reinterpret_cast<const char*>(resolve_dyn_ptr(dyn->d_un.d_ptr));
                break;
            case DT_JMPREL:
                jmprel = reinterpret_cast<const Elf64_Rela*>(resolve_dyn_ptr(dyn->d_un.d_ptr));
                break;
            case DT_PLTRELSZ:
                jmprel_sz = static_cast<size_t>(dyn->d_un.d_val);
                break;
            case DT_RELA:
                rela = reinterpret_cast<const Elf64_Rela*>(resolve_dyn_ptr(dyn->d_un.d_ptr));
                break;
            case DT_RELASZ:
                rela_sz = static_cast<size_t>(dyn->d_un.d_val);
                break;
            default:
                break;
        }
    }

    if (!symtab || !strtab) {
        return 0;
    }

    auto scan_rela_table = [&](const Elf64_Rela* table, size_t byte_size) {
        if (!table || byte_size == 0) return;
        const size_t count = byte_size / sizeof(Elf64_Rela);
        for (size_t i = 0; i < count; ++i) {
            const uint32_t r_type = ELF64_R_TYPE(table[i].r_info);
            if (r_type != R_AARCH64_JUMP_SLOT && r_type != R_AARCH64_GLOB_DAT) {
                continue;
            }
            const uint32_t sym_idx = ELF64_R_SYM(table[i].r_info);
            const char* name = strtab + symtab[sym_idx].st_name;
            if (!name || ctx->symbol_name != name) {
                continue;
            }

            const uintptr_t got_slot = static_cast<uintptr_t>(info->dlpi_addr + table[i].r_offset);
            void* old_fn = nullptr;
            if (HookEngine::patch_pointer_atomic(got_slot, ctx->replacement, &old_fn)) {
                if (ctx->out_orig && *ctx->out_orig == nullptr && old_fn != ctx->replacement) {
                    *ctx->out_orig = old_fn;
                }
                ++ctx->patched_count;
                __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                    "Hooked PLT/GOT %s in %s slot=0x%lx orig=%p",
                                    name, info->dlpi_name,
                                    static_cast<unsigned long>(got_slot), old_fn);
            }
        }
    };

    scan_rela_table(jmprel, jmprel_sz);
    scan_rela_table(rela, rela_sz);
    return 0;
}

} // namespace

bool HookEngine::patch_pointer_atomic(uintptr_t slot_addr, void* new_val, void** out_old) noexcept {
    if (slot_addr == 0 || new_val == nullptr) {
        return false;
    }

    const uintptr_t page = page_align_down(slot_addr);
    const size_t span = page_span(slot_addr, sizeof(void*));

    if (mprotect(reinterpret_cast<void*>(page), span, PROT_READ | PROT_WRITE) != 0) {
        return false;
    }

    void** slot = reinterpret_cast<void**>(slot_addr);
    void* prev = __atomic_exchange_n(slot, new_val, __ATOMIC_ACQ_REL);
    if (out_old) {
        *out_old = prev;
    }

    __builtin___clear_cache(
        reinterpret_cast<char*>(slot_addr),
        reinterpret_cast<char*>(slot_addr + sizeof(void*)));

    // Keep GOT page readable/writable (RELRO sections tolerate RW or can be restored to PROT_READ)
    mprotect(reinterpret_cast<void*>(page), span, PROT_READ);
    return true;
}

size_t HookEngine::hook_plt_symbol(
    std::string_view module_filter,
    std::string_view symbol_name,
    void* replacement,
    void** out_orig) {
    PltWalkContext ctx{};
    ctx.module_filter = module_filter;
    ctx.symbol_name = symbol_name;
    ctx.replacement = replacement;
    ctx.out_orig = out_orig;

    dl_iterate_phdr(iterate_phdr_cb, &ctx);
    return ctx.patched_count;
}

size_t HookEngine::hook_module_plt_by_base(
    uintptr_t module_base,
    std::string_view symbol_name,
    void* replacement,
    void** out_orig) {
    if (module_base == 0 || symbol_name.empty() || replacement == nullptr) {
        return 0;
    }

    const auto* ehdr = reinterpret_cast<const Elf64_Ehdr*>(module_base);
    if (ehdr->e_ident[EI_MAG0] != ELFMAG0 ||
        ehdr->e_ident[EI_MAG1] != ELFMAG1 ||
        ehdr->e_ident[EI_MAG2] != ELFMAG2 ||
        ehdr->e_ident[EI_MAG3] != ELFMAG3 ||
        ehdr->e_ident[EI_CLASS] != ELFCLASS64 ||
        ehdr->e_phnum == 0 ||
        ehdr->e_phentsize != sizeof(Elf64_Phdr)) {
        return 0;
    }

    const auto* phdrs = reinterpret_cast<const Elf64_Phdr*>(module_base + ehdr->e_phoff);
    const Elf64_Dyn* dyn = nullptr;
    for (Elf64_Half i = 0; i < ehdr->e_phnum; ++i) {
        if (phdrs[i].p_type == PT_DYNAMIC) {
            dyn = reinterpret_cast<const Elf64_Dyn*>(module_base + phdrs[i].p_vaddr);
            break;
        }
    }
    if (!dyn) {
        return 0;
    }

    const Elf64_Sym* symtab = nullptr;
    const char* strtab = nullptr;
    const Elf64_Rela* jmprel = nullptr;
    size_t jmprel_sz = 0;
    const Elf64_Rela* rela = nullptr;
    size_t rela_sz = 0;

    auto resolve_dyn_ptr = [base = module_base](Elf64_Addr ptr) noexcept -> uintptr_t {
        if (ptr == 0) return 0;
        return (ptr < base) ? static_cast<uintptr_t>(base + ptr) : static_cast<uintptr_t>(ptr);
    };

    for (; dyn->d_tag != DT_NULL; ++dyn) {
        switch (dyn->d_tag) {
            case DT_SYMTAB:
                symtab = reinterpret_cast<const Elf64_Sym*>(resolve_dyn_ptr(dyn->d_un.d_ptr));
                break;
            case DT_STRTAB:
                strtab = reinterpret_cast<const char*>(resolve_dyn_ptr(dyn->d_un.d_ptr));
                break;
            case DT_JMPREL:
                jmprel = reinterpret_cast<const Elf64_Rela*>(resolve_dyn_ptr(dyn->d_un.d_ptr));
                break;
            case DT_PLTRELSZ:
                jmprel_sz = static_cast<size_t>(dyn->d_un.d_val);
                break;
            case DT_RELA:
                rela = reinterpret_cast<const Elf64_Rela*>(resolve_dyn_ptr(dyn->d_un.d_ptr));
                break;
            case DT_RELASZ:
                rela_sz = static_cast<size_t>(dyn->d_un.d_val);
                break;
            default:
                break;
        }
    }
    if (!symtab || !strtab) {
        return 0;
    }

    size_t patched = 0;
    auto scan_table = [&](const Elf64_Rela* table, size_t byte_size) {
        if (!table || byte_size == 0) return;
        const size_t count = byte_size / sizeof(Elf64_Rela);
        for (size_t i = 0; i < count; ++i) {
            const uint32_t r_type = ELF64_R_TYPE(table[i].r_info);
            if (r_type != R_AARCH64_JUMP_SLOT && r_type != R_AARCH64_GLOB_DAT) {
                continue;
            }
            const uint32_t sym_idx = ELF64_R_SYM(table[i].r_info);
            const char* name = strtab + symtab[sym_idx].st_name;
            if (!name || symbol_name != name) {
                continue;
            }
            const uintptr_t got_slot = module_base + static_cast<uintptr_t>(table[i].r_offset);
            void* old_fn = nullptr;
            if (HookEngine::patch_pointer_atomic(got_slot, replacement, &old_fn)) {
                if (out_orig && *out_orig == nullptr && old_fn != replacement) {
                    *out_orig = old_fn;
                }
                ++patched;
                __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                    "Hooked direct ELF PLT/GOT %s at base=0x%lx slot=0x%lx orig=%p",
                                    name,
                                    static_cast<unsigned long>(module_base),
                                    static_cast<unsigned long>(got_slot),
                                    old_fn);
            }
        }
    };

    scan_table(jmprel, jmprel_sz);
    scan_table(rela, rela_sz);
    return patched;
}

bool HookEngine::install_inline_arm64(
    uintptr_t target_addr,
    void* replacement,
    InlineHookRecord& out_record) {
    if (target_addr == 0 || (target_addr & 3u) != 0 || replacement == nullptr) {
        return false;
    }

    const uintptr_t page = page_align_down(target_addr);
    const size_t span = page_span(target_addr, 16);
    if (mprotect(reinterpret_cast<void*>(page), span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        return false;
    }

    std::memcpy(out_record.saved_bytes, reinterpret_cast<const void*>(target_addr), 16);

    // ARM64 absolute jump stub (16 bytes, clobbers IP0/X16 only):
    //   0x00: LDR X16, #8        -> 0x58000050
    //   0x04: BR  X16            -> 0xD61F0200
    //   0x08: .quad replacement
    uint32_t stub[4];
    stub[0] = 0x58000050u;
    stub[1] = 0xD61F0200u;
    const uint64_t dst = reinterpret_cast<uint64_t>(replacement);
    std::memcpy(&stub[2], &dst, sizeof(dst));

    std::memcpy(reinterpret_cast<void*>(target_addr), stub, sizeof(stub));
    __builtin___clear_cache(
        reinterpret_cast<char*>(target_addr),
        reinterpret_cast<char*>(target_addr + 16));

    mprotect(reinterpret_cast<void*>(page), span, PROT_READ | PROT_EXEC);

    out_record.target = target_addr;
    out_record.replacement = replacement;
    out_record.active = true;
    return true;
}

bool HookEngine::remove_inline_arm64(InlineHookRecord& record) {
    if (!record.active || record.target == 0) {
        return false;
    }

    const uintptr_t page = page_align_down(record.target);
    const size_t span = page_span(record.target, 16);
    if (mprotect(reinterpret_cast<void*>(page), span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        return false;
    }

    std::memcpy(reinterpret_cast<void*>(record.target), record.saved_bytes, 16);
    __builtin___clear_cache(
        reinterpret_cast<char*>(record.target),
        reinterpret_cast<char*>(record.target + 16));

    mprotect(reinterpret_cast<void*>(page), span, PROT_READ | PROT_EXEC);
    record.active = false;
    return true;
}

} // namespace telemetry
