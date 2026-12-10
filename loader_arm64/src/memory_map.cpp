// loader_arm64/src/memory_map.cpp
// C++20 | Android NDK arm64-v8a | /proc/self/maps parser, process_vm_readv reader & ARM64 decoder
#include "memory_map.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

namespace telemetry {

namespace {

int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool is_canonical_user_ptr(uintptr_t addr) noexcept {
    // Android ARM64 user VA space (39-bit or 48-bit VA, excluding low null page)
    constexpr uintptr_t kMinUserAddr = 0x10000ull;
    constexpr uintptr_t kMaxUserAddr = 0x0000FFFFFFFFFFFFull;
    // Strip top-byte-ignore (TBI / MTE / HWASan) tag bits if present
    const uintptr_t untagged = addr & 0x00FFFFFFFFFFFFFFull;
    return untagged >= kMinUserAddr && untagged <= kMaxUserAddr;
}

ssize_t raw_process_vm_readv(pid_t pid,
                             const struct iovec* local_iov,
                             unsigned long liovcnt,
                             const struct iovec* remote_iov,
                             unsigned long riovcnt,
                             unsigned long flags) noexcept {
#if defined(__NR_process_vm_readv)
    return syscall(__NR_process_vm_readv, pid, local_iov, liovcnt, remote_iov, riovcnt, flags);
#else
    return process_vm_readv(pid, local_iov, liovcnt, remote_iov, riovcnt, flags);
#endif
}

} // namespace

std::optional<BytePattern> BytePattern::parse(std::string_view pattern_str) {
    BytePattern out;
    size_t i = 0;
    const size_t n = pattern_str.size();

    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(pattern_str[i]))) {
            ++i;
        }
        if (i >= n) break;

        if (pattern_str[i] == '?') {
            out.bytes.push_back(0x00);
            out.mask.push_back(0x00);
            ++i;
            if (i < n && pattern_str[i] == '?') {
                ++i;
            }
        } else {
            if (i + 1 >= n) return std::nullopt;
            const int hi = hex_nibble(pattern_str[i]);
            const int lo = hex_nibble(pattern_str[i + 1]);
            if (hi < 0 || lo < 0) return std::nullopt;
            out.bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
            out.mask.push_back(0xFF);
            i += 2;
        }
    }

    if (out.bytes.empty()) {
        return std::nullopt;
    }
    return out;
}

std::vector<MemoryRegion> MemoryMap::snapshot_regions() {
    std::vector<MemoryRegion> regions;
    std::ifstream maps("/proc/self/maps");
    if (!maps.is_open()) {
        return regions;
    }

    std::string line;
    regions.reserve(512);
    while (std::getline(maps, line)) {
        uintptr_t start = 0;
        uintptr_t end = 0;
        uintptr_t offset = 0;
        char perms_buf[8] = {};
        int path_offset = 0;

        const int matched = std::sscanf(
            line.c_str(),
            "%lx-%lx %7s %lx %*x:%*x %*u %n",
            &start,
            &end,
            perms_buf,
            &offset,
            &path_offset);

        if (matched < 4) continue;

        MemoryRegion reg{};
        reg.start = start;
        reg.end = end;
        reg.offset = offset;
        if (perms_buf[0] == 'r') reg.perms |= 1u;
        if (perms_buf[1] == 'w') reg.perms |= 2u;
        if (perms_buf[2] == 'x') reg.perms |= 4u;

        if (path_offset > 0 && static_cast<size_t>(path_offset) < line.size()) {
            reg.path = line.substr(static_cast<size_t>(path_offset));
            while (!reg.path.empty() && (reg.path.back() == '\r' || reg.path.back() == '\n')) {
                reg.path.pop_back();
            }
        }
        regions.push_back(std::move(reg));
    }

    return regions;
}

std::optional<ModuleView> MemoryMap::find_module(std::string_view substr) {
    const auto regions = snapshot_regions();
    ModuleView view{};
    view.name = std::string(substr);

    for (const auto& reg : regions) {
        if (reg.path.find(substr) == std::string::npos) {
            continue;
        }
        if (view.base == 0 || reg.start < view.base) {
            view.base = reg.start;
        }
        if (reg.end > view.end) {
            view.end = reg.end;
        }
        view.regions.push_back(reg);
    }

    if (!view.valid()) {
        return std::nullopt;
    }
    return view;
}

bool MemoryMap::safe_read(uintptr_t addr, void* out, size_t len) noexcept {
    if (out == nullptr || len == 0 || !is_canonical_user_ptr(addr)) {
        return false;
    }

    struct iovec local_iov{};
    local_iov.iov_base = out;
    local_iov.iov_len = len;

    struct iovec remote_iov{};
    remote_iov.iov_base = reinterpret_cast<void*>(addr);
    remote_iov.iov_len = len;

    static const pid_t self_pid = getpid();
    const ssize_t nread = raw_process_vm_readv(self_pid, &local_iov, 1, &remote_iov, 1, 0);
    return nread == static_cast<ssize_t>(len);
}

std::optional<uintptr_t> MemoryMap::resolve_chain(
    uintptr_t module_base,
    uintptr_t rva,
    const std::vector<intptr_t>& offsets,
    intptr_t final_displacement) noexcept {
    if (module_base == 0 || rva == 0) {
        return std::nullopt;
    }

    uintptr_t cursor = module_base + rva;
    for (intptr_t off : offsets) {
        uintptr_t next_ptr = 0;
        if (!read_val(cursor, next_ptr) || !is_canonical_user_ptr(next_ptr)) {
            return std::nullopt;
        }
        // Preserve canonical address without top-byte tag noise when arithmetic is applied
        const intptr_t signed_next = static_cast<intptr_t>(next_ptr) + off;
        if (signed_next <= 0) {
            return std::nullopt;
        }
        cursor = static_cast<uintptr_t>(signed_next);
    }

    const intptr_t final_addr = static_cast<intptr_t>(cursor) + final_displacement;
    if (final_addr <= 0 || !is_canonical_user_ptr(static_cast<uintptr_t>(final_addr))) {
        return std::nullopt;
    }
    return static_cast<uintptr_t>(final_addr);
}

std::optional<uintptr_t> MemoryMap::scan_module(
    const ModuleView& mod,
    const BytePattern& pat,
    bool executable_only) {
    if (!mod.valid() || pat.empty()) {
        return std::nullopt;
    }

    const size_t pat_len = pat.size();
    const uint8_t* pat_bytes = pat.bytes.data();
    const uint8_t* pat_mask = pat.mask.data();

    // Find first non-wildcard byte to accelerate candidate scanning
    size_t anchor_idx = 0;
    while (anchor_idx < pat_len && pat_mask[anchor_idx] == 0x00) {
        ++anchor_idx;
    }

    std::vector<uint8_t> chunk;
    constexpr size_t kChunkSize = 256 * 1024;

    for (const auto& reg : mod.regions) {
        if (!reg.readable()) continue;
        if (executable_only && !reg.executable()) continue;
        if (reg.size() < pat_len) continue;

        uintptr_t cursor = reg.start;
        while (cursor < reg.end) {
            const size_t remaining = reg.end - cursor;
            const size_t read_len = std::min(remaining, kChunkSize + pat_len - 1);
            chunk.resize(read_len);

            if (!safe_read(cursor, chunk.data(), read_len)) {
                cursor += std::min(remaining, static_cast<size_t>(4096));
                continue;
            }

            const size_t limit = read_len - pat_len;
            for (size_t i = 0; i <= limit; ++i) {
                if (anchor_idx < pat_len && chunk[i + anchor_idx] != pat_bytes[anchor_idx]) {
                    continue;
                }
                bool match = true;
                for (size_t j = 0; j < pat_len; ++j) {
                    if (pat_mask[j] != 0x00 && chunk[i + j] != pat_bytes[j]) {
                        match = false;
                        break;
                    }
                }
                if (match) {
                    return cursor + i;
                }
            }

            if (remaining <= kChunkSize) break;
            cursor += kChunkSize;
        }
    }

    return std::nullopt;
}

std::optional<uintptr_t> MemoryMap::find_string(const ModuleView& mod, std::string_view needle) {
    if (!mod.valid() || needle.empty()) {
        return std::nullopt;
    }
    BytePattern pat;
    pat.bytes.assign(needle.begin(), needle.end());
    pat.mask.assign(needle.size(), 0xFF);
    return scan_module(mod, pat, false);
}

std::optional<uintptr_t> MemoryMap::decode_adrp_add(uintptr_t adrp_addr) noexcept {
    uint32_t insn0 = 0;
    uint32_t insn1 = 0;
    if (!read_val(adrp_addr, insn0) || !read_val(adrp_addr + 4, insn1)) {
        return std::nullopt;
    }

    // ADRP: op=1 (bit 31), bits[28:24]=10000 -> (insn & 0x9F000000) == 0x90000000
    if ((insn0 & 0x9F000000u) != 0x90000000u) {
        return std::nullopt;
    }
    // ADD (immediate, 64-bit): (insn & 0xFF800000) == 0x91000000
    if ((insn1 & 0xFF800000u) != 0x91000000u) {
        return std::nullopt;
    }

    const uint32_t adrp_rd = insn0 & 0x1Fu;
    const uint32_t add_rn = (insn1 >> 5) & 0x1Fu;
    if (adrp_rd != add_rn) {
        return std::nullopt;
    }

    const uint32_t immlo = (insn0 >> 29) & 0x3u;
    const uint32_t immhi = (insn0 >> 5) & 0x7FFFFu;
    int64_t imm21 = static_cast<int64_t>((immhi << 2) | immlo);
    if ((imm21 & (1LL << 20)) != 0) {
        imm21 |= ~((1LL << 21) - 1);
    }

    const uint64_t page_base = (adrp_addr & ~0xFFFull) + static_cast<uint64_t>(imm21 << 12);

    uint32_t imm12 = (insn1 >> 10) & 0xFFFu;
    const uint32_t shift = (insn1 >> 22) & 0x3u;
    if (shift == 1u) {
        imm12 <<= 12;
    }

    return static_cast<uintptr_t>(page_base + imm12);
}

std::optional<uintptr_t> MemoryMap::decode_adrp_ldr(uintptr_t adrp_addr) noexcept {
    uint32_t insn0 = 0;
    uint32_t insn1 = 0;
    if (!read_val(adrp_addr, insn0) || !read_val(adrp_addr + 4, insn1)) {
        return std::nullopt;
    }

    if ((insn0 & 0x9F000000u) != 0x90000000u) {
        return std::nullopt;
    }
    // LDR Xt, [Xn, #pimm] (64-bit unsigned offset): (insn & 0xFFC00000) == 0xF9400000
    if ((insn1 & 0xFFC00000u) != 0xF9400000u) {
        return std::nullopt;
    }

    const uint32_t adrp_rd = insn0 & 0x1Fu;
    const uint32_t ldr_rn = (insn1 >> 5) & 0x1Fu;
    if (adrp_rd != ldr_rn) {
        return std::nullopt;
    }

    const uint32_t immlo = (insn0 >> 29) & 0x3u;
    const uint32_t immhi = (insn0 >> 5) & 0x7FFFFu;
    int64_t imm21 = static_cast<int64_t>((immhi << 2) | immlo);
    if ((imm21 & (1LL << 20)) != 0) {
        imm21 |= ~((1LL << 21) - 1);
    }

    const uint64_t page_base = (adrp_addr & ~0xFFFull) + static_cast<uint64_t>(imm21 << 12);
    const uint64_t imm12_scaled = static_cast<uint64_t>((insn1 >> 10) & 0xFFFu) * 8ull;
    return static_cast<uintptr_t>(page_base + imm12_scaled);
}

std::optional<uintptr_t> MemoryMap::decode_branch(uintptr_t insn_addr) noexcept {
    uint32_t insn = 0;
    if (!read_val(insn_addr, insn)) {
        return std::nullopt;
    }
    // B (0x14000000) or BL (0x94000000)
    const uint32_t op = insn & 0xFC000000u;
    if (op != 0x14000000u && op != 0x94000000u) {
        return std::nullopt;
    }
    int64_t imm26 = static_cast<int64_t>(insn & 0x03FFFFFFu);
    if ((imm26 & (1LL << 25)) != 0) {
        imm26 |= ~((1LL << 26) - 1);
    }
    return static_cast<uintptr_t>(static_cast<int64_t>(insn_addr) + (imm26 << 2));
}

} // namespace telemetry
