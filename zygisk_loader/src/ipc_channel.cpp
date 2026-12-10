// zygisk_loader/src/ipc_channel.cpp
// C++20 | Android NDK arm64-v8a | Zygisk companion Unix socket IPC & SCM_RIGHTS fd transfer
#include "ipc_channel.hpp"

#include <cerrno>
#include <cstring>
#include <sys/socket.h>

namespace zygisk_pool {

namespace {

bool write_remaining(int sock_fd, const uint8_t* data, size_t remaining) noexcept {
    while (remaining > 0) {
        const ssize_t sent = send(sock_fd, data, remaining, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (sent == 0) return false;
        data += sent;
        remaining -= static_cast<size_t>(sent);
    }
    return true;
}

bool read_remaining(int sock_fd, uint8_t* data, size_t remaining) noexcept {
    while (remaining > 0) {
        const ssize_t got = recv(sock_fd, data, remaining, 0);
        if (got < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (got == 0) return false;
        data += got;
        remaining -= static_cast<size_t>(got);
    }
    return true;
}

} // namespace

bool send_packet_with_opt_fd(int sock_fd, const void* buf, size_t len, int attached_fd) noexcept {
    if (sock_fd < 0 || !buf || len == 0) {
        errno = EINVAL;
        return false;
    }

    const auto* bytes = static_cast<const uint8_t*>(buf);

    struct iovec iov{};
    iov.iov_base = const_cast<uint8_t*>(bytes);
    iov.iov_len = len;

    alignas(struct cmsghdr) char cmsg_buf[CMSG_SPACE(sizeof(int))] = {};
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;

    if (attached_fd >= 0) {
        msg.msg_control = cmsg_buf;
        msg.msg_controllen = sizeof(cmsg_buf);
        struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        std::memcpy(CMSG_DATA(cmsg), &attached_fd, sizeof(int));
    }

    ssize_t sent = -1;
    do {
        sent = sendmsg(sock_fd, &msg, MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);

    if (sent <= 0) {
        return false;
    }

    const size_t n = static_cast<size_t>(sent);
    if (n < len) {
        return write_remaining(sock_fd, bytes + n, len - n);
    }
    return true;
}

bool recv_packet_with_opt_fd(int sock_fd, void* buf, size_t len, ScopedFd& out_fd) noexcept {
    out_fd.reset();
    if (sock_fd < 0 || !buf || len == 0) {
        errno = EINVAL;
        return false;
    }

    auto* bytes = static_cast<uint8_t*>(buf);

    struct iovec iov{};
    iov.iov_base = bytes;
    iov.iov_len = len;

    alignas(struct cmsghdr) char cmsg_buf[CMSG_SPACE(sizeof(int))] = {};
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsg_buf;
    msg.msg_controllen = sizeof(cmsg_buf);

    ssize_t got = -1;
    do {
        got = recvmsg(sock_fd, &msg, MSG_CMSG_CLOEXEC);
    } while (got < 0 && errno == EINTR);

    if (got <= 0) {
        return false;
    }

    for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg != nullptr; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
        if (cmsg->cmsg_level == SOL_SOCKET &&
            cmsg->cmsg_type == SCM_RIGHTS &&
            cmsg->cmsg_len >= CMSG_LEN(sizeof(int))) {
            int received_fd = -1;
            std::memcpy(&received_fd, CMSG_DATA(cmsg), sizeof(int));
            if (received_fd >= 0) {
                out_fd.reset(received_fd);
            }
            break;
        }
    }

    const size_t n = static_cast<size_t>(got);
    if (n < len) {
        if (!read_remaining(sock_fd, bytes + n, len - n)) {
            out_fd.reset();
            return false;
        }
    }
    return true;
}

} // namespace zygisk_pool
