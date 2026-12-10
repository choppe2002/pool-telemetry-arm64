// zygisk_loader/src/ipc_channel.hpp
// C++20 | Android NDK arm64-v8a | Zygisk companion Unix socket IPC & SCM_RIGHTS fd transfer
#pragma once

#include <cstdint>
#include <unistd.h>

namespace zygisk_pool {

constexpr uint32_t kProtocolMagic = 0x50545A31u; // "PTZ1"

enum class CompanionOp : uint32_t {
    kRequestPayload = 1u,
};

struct CompanionRequest {
    uint32_t magic = kProtocolMagic;
    uint32_t op = static_cast<uint32_t>(CompanionOp::kRequestPayload);
};

struct CompanionResponse {
    uint32_t magic = kProtocolMagic;
    int32_t status = 0; // 0 on success, negative errno on failure
    uint64_t file_size = 0;
    uint64_t entry_point = 0;
    uint16_t phnum = 0;
    uint16_t load_segments = 0;
    uint32_t min_align = 0;
};

class ScopedFd {
public:
    ScopedFd() noexcept = default;
    explicit ScopedFd(int fd) noexcept : fd_(fd) {}

    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;

    ScopedFd(ScopedFd&& other) noexcept : fd_(other.release()) {}
    ScopedFd& operator=(ScopedFd&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    ~ScopedFd() {
        reset();
    }

    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }
    [[nodiscard]] int get() const noexcept { return fd_; }

    int release() noexcept {
        const int out = fd_;
        fd_ = -1;
        return out;
    }

    void reset(int new_fd = -1) noexcept {
        if (fd_ >= 0 && fd_ != new_fd) {
            close(fd_);
        }
        fd_ = new_fd;
    }

private:
    int fd_ = -1;
};

bool send_packet_with_opt_fd(int sock_fd, const void* buf, size_t len, int attached_fd) noexcept;
bool recv_packet_with_opt_fd(int sock_fd, void* buf, size_t len, ScopedFd& out_fd) noexcept;

} // namespace zygisk_pool
