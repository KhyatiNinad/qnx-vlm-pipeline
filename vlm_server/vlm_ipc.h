/*
 * vlm_ipc.h - Public QNX name_attach/MsgSend + Host AF_UNIX IPC protocol for vlm_server.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>

#ifdef __QNXNTO__
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#elif defined(__unix__)
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace vlm {

constexpr std::uint32_t kVlmIpcVersion = 1;
constexpr std::size_t   kVlmIpcMaxPixels = 64u * 64u * 3u; // Fixed inline preview frame up to 64x64 RGB

struct VlmIpcMsg {
    std::uint32_t version{kVlmIpcVersion};
    std::uint32_t reserved{0};
    std::uint64_t frame_id{0};
    std::uint32_t width{0};
    std::uint32_t height{0};
    std::uint32_t channels{3};
    std::uint32_t pixel_bytes{0};
    char prompt[128]{};
    std::uint8_t pixels[kVlmIpcMaxPixels]{};
};

struct VlmIpcReply {
    std::uint32_t version{kVlmIpcVersion};
    std::uint8_t ok{0};
    std::uint8_t has_adas_triage{0};
    std::uint8_t adas_triage_ok{0};
    std::uint8_t pedestrian_hazard{1}; // Fail-closed conservative default
    std::uint64_t frame_id{0};
    float confidence{0.0f};
    float brake_urgency{1.0f};
    double latency_ms{0.0};
    char lane_action[32]{};
    char caption[512]{};
};

inline std::string host_ipc_socket_path(const std::string& channel) {
    return "/tmp/qnx_" + channel + ".sock";
}

inline bool ipc_send_frame(const std::string& channel,
                           const VlmIpcMsg& req,
                           VlmIpcReply& reply,
                           int timeout_ms = 5000) {
    reply = VlmIpcReply{};
#ifdef __QNXNTO__
    const int coid = ::name_open(channel.c_str(), 0);
    if (coid == -1) {
        return false;
    }
    if (timeout_ms > 0) {
        const std::uint64_t nsec = static_cast<std::uint64_t>(timeout_ms) * 1000000ULL;
        (void)::TimerTimeout(CLOCK_MONOTONIC,
                             _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY,
                             nullptr, &nsec, nullptr);
    }
    const int rc = ::MsgSend(coid, &req, sizeof(req), &reply, sizeof(reply));
    (void)::name_close(coid);
    return rc == 0;
#elif defined(__unix__)
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    if (timeout_ms > 0) {
        struct timeval tv{};
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        (void)::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        (void)::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const std::string path = host_ipc_socket_path(channel);
    if (path.size() >= sizeof(addr.sun_path)) {
        ::close(fd);
        return false;
    }
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return false;
    }

    const std::uint8_t* wptr = reinterpret_cast<const std::uint8_t*>(&req);
    std::size_t rem = sizeof(req);
    while (rem > 0) {
        const ssize_t n = ::send(fd, wptr, rem, 0);
        if (n <= 0) {
            ::close(fd);
            return false;
        }
        wptr += n;
        rem -= static_cast<std::size_t>(n);
    }

    std::uint8_t* rptr = reinterpret_cast<std::uint8_t*>(&reply);
    rem = sizeof(reply);
    while (rem > 0) {
        const ssize_t n = ::recv(fd, rptr, rem, 0);
        if (n <= 0) {
            ::close(fd);
            return false;
        }
        rptr += n;
        rem -= static_cast<std::size_t>(n);
    }
    ::close(fd);
    return true;
#else
    (void)channel;
    (void)req;
    (void)timeout_ms;
    return false;
#endif
}

} // namespace vlm
