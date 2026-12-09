/*
 * main.cpp - QNX Multimodal Vision-Language Server (vlm_server).
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 */

#include "frame_queue.h"
#include "vlm_ipc.h"
#include "vlm_pipeline.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifdef __QNXNTO__
#include <pthread.h>
#include <sched.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <unistd.h>
#elif defined(__unix__)
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {

volatile std::sig_atomic_t g_stop = 0;

void on_signal(int) {
    g_stop = 1;
}

// IPC protocol structs live in vlm_ipc.h

void fill_reply_from_result(const vlm::VlmResult& res, vlm::VlmIpcReply& reply) {
    reply.version = vlm::kVlmIpcVersion;
    reply.frame_id = res.frame_id;
    reply.ok = res.ok ? 1 : 0;
    reply.has_adas_triage = res.has_adas_triage ? 1 : 0;
    reply.adas_triage_ok = res.adas_triage_ok ? 1 : 0;
    reply.pedestrian_hazard = res.pedestrian_hazard ? 1 : 0;
    reply.confidence = res.confidence;
    reply.brake_urgency = res.brake_urgency;
    reply.latency_ms = res.latency_ms;
    std::strncpy(reply.lane_action, res.lane_action.c_str(), sizeof(reply.lane_action) - 1);
    std::strncpy(reply.caption, res.caption.c_str(), sizeof(reply.caption) - 1);
}

vlm::Frame make_synthetic_frame(std::uint64_t id, std::uint32_t w, std::uint32_t h, std::uint8_t base_val) {
    vlm::Frame f;
    f.frame_id = id;
    f.width = w;
    f.height = h;
    f.channels = 3;
    // TIMING_CAVEAT: QEMU timing is relative only — not hardware-grade
    f.timestamp_ns = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    f.pixels.resize(static_cast<std::size_t>(w) * h * 3);
    for (std::size_t i = 0; i < f.pixels.size(); ++i) {
        f.pixels[i] = static_cast<std::uint8_t>((base_val + (i % 17)) & 0xFF);
    }
    return f;
}

void print_usage(const char* prog) {
    std::cerr << "Usage: " << prog
              << " [--demo] [--server <host:port>] [--decision-endpoint <url>] [--allow-stub] [--channel <name>] [--prio <1..255>] [--pin-cpu <mask>] [--max-dim <px>]\n";
}

int run_demo(const std::string& server_endpoint, const std::string& decision_endpoint, bool allow_stub) {
    std::cout << "[vlm_server] Running --demo: processing 3 frames\n";
    if (!server_endpoint.empty()) {
        std::cout << "[vlm_server] llama-server endpoint: " << server_endpoint << "\n";
    }
    if (!decision_endpoint.empty()) {
        std::cout << "[vlm_server] ADAS decision endpoint: " << decision_endpoint << "\n";
    }

    vlm::FrameQueue queue(4);
    vlm::VlmPipeline pipeline;
    vlm::VlmConfig cfg;
    cfg.server_endpoint = server_endpoint;
    cfg.decision_endpoint = decision_endpoint;
    cfg.allow_offline_stub = allow_stub || server_endpoint.empty();
    if (!pipeline.init(cfg)) {
        std::cerr << "[vlm_server] Failed to initialize VlmPipeline\n";
        return 1;
    }

    // Producer thread pushes 3 frames; consumer thread pops and runs inference.
    std::thread producer([&]() {
        queue.push(make_synthetic_frame(1, 64, 48, 32));
        queue.push(make_synthetic_frame(2, 64, 48, 120));
        queue.push(make_synthetic_frame(3, 64, 48, 210));
        queue.close();
    });

    vlm::Frame frame;
    int processed = 0;
    int failures = 0;
    while (queue.pop(frame)) {
        const vlm::VlmResult res = pipeline.process_frame(frame, "hazard_check");
        std::cout << std::fixed << std::setprecision(3)
                  << "  frame_id=" << res.frame_id
                  << " ok=" << (res.ok ? "true" : "false")
                  << " conf=" << res.confidence
                  << " latency_ms=" << res.latency_ms
                  << " caption=\"" << res.caption << "\"";
        if (res.has_adas_triage) {
            std::cout << " adas_ok=" << (res.adas_triage_ok ? "true" : "false")
                      << " hazard=" << (res.pedestrian_hazard ? "true" : "false")
                      << " brake=" << res.brake_urgency
                      << " action=" << res.lane_action;
        }
        std::cout << "\n";
        if (!res.ok) {
            ++failures;
        }
        ++processed;
    }
    producer.join();

    std::cout << "[vlm_server] Demo complete: processed=" << processed
              << " failures=" << failures
              << " dropped=" << queue.dropped_count() << "\n";
    return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char* argv[]) {
    std::cout << "[vlm_server] QNX Multimodal Vision-Language Server starting...\n";

    bool demo_mode = false;
    bool allow_stub = false;
    std::string server_endpoint;
    std::string decision_endpoint;
    std::string channel_name = "vlm_server";
    int rt_prio = 0;
    unsigned long cpu_mask = 0;
    std::uint32_t max_dim = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--demo") {
            demo_mode = true;
        } else if (arg == "--allow-stub") {
            allow_stub = true;
        } else if (arg == "--server") {
            if (i + 1 >= argc) { print_usage(argv[0]); return 2; }
            server_endpoint = argv[++i];
        } else if (arg.rfind("--server=", 0) == 0) {
            server_endpoint = arg.substr(9);
        } else if (arg == "--decision-endpoint") {
            if (i + 1 >= argc) { print_usage(argv[0]); return 2; }
            decision_endpoint = argv[++i];
        } else if (arg == "--channel") {
            if (i + 1 >= argc) { print_usage(argv[0]); return 2; }
            channel_name = argv[++i];
        } else if (arg == "--prio") {
            if (i + 1 >= argc) { print_usage(argv[0]); return 2; }
            rt_prio = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
        } else if (arg == "--pin-cpu") {
            if (i + 1 >= argc) { print_usage(argv[0]); return 2; }
            cpu_mask = std::strtoul(argv[++i], nullptr, 0);
        } else if (arg == "--max-dim") {
            if (i + 1 >= argc) { print_usage(argv[0]); return 2; }
            max_dim = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else {
            std::cerr << "[vlm_server] Unknown argument: " << arg << "\n";
            print_usage(argv[0]);
            return 2;
        }
    }

    if (demo_mode) {
        return run_demo(server_endpoint, decision_endpoint, allow_stub);
    }

    if (server_endpoint.empty()) {
        std::cerr << "[vlm_server] Error: --server <host:port> is required in service mode (or pass --demo).\n";
        return 2;
    }

    vlm::VlmPipeline pipeline;
    vlm::VlmConfig cfg;
    cfg.server_endpoint = server_endpoint;
    cfg.decision_endpoint = decision_endpoint;
    cfg.max_image_dim = max_dim;
    cfg.allow_offline_stub = false;
    if (!pipeline.init(cfg)) {
        std::cerr << "[vlm_server] Invalid server endpoint or config: " << server_endpoint << "\n";
        return 1;
    }

#ifdef __QNXNTO__
    std::cout << "[vlm_server] Target OS: QNX Neutrino RTOS detected.\n";
    if (::mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        std::cerr << "[vlm_server] Warning: mlockall failed (errno=" << errno << ")\n";
    }
    if (rt_prio > 0 && rt_prio <= 255) {
        struct sched_param sp{};
        sp.sched_priority = rt_prio;
        if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) {
            std::cerr << "[vlm_server] Warning: SCHED_FIFO prio=" << rt_prio << " failed\n";
        }
    }
    if (cpu_mask != 0) {
        unsigned runmask = static_cast<unsigned>(cpu_mask);
        (void)ThreadCtl(_NTO_TCTL_RUNMASK, reinterpret_cast<void*>(static_cast<std::uintptr_t>(runmask)));
    }
    name_attach_t* attach = name_attach(nullptr, channel_name.c_str(), 0);
    if (!attach) {
        std::cerr << "[vlm_server] name_attach(" << channel_name << ") failed: " << std::strerror(errno) << "\n";
        return 1;
    }

    struct sigaction sa{};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    (void)::sigaction(SIGINT, &sa, nullptr);
    (void)::sigaction(SIGTERM, &sa, nullptr);

    std::cout << "[vlm_server] Listening on /dev/name/local/" << channel_name
              << " -> llama-server=" << server_endpoint << "\n";
    union {
        struct _pulse pulse;
        vlm::VlmIpcMsg msg;
    } buf{};

    while (!g_stop) {
        struct _msg_info msg_info{};
        const int rcvid = MsgReceive(attach->chid, &buf, sizeof(buf), &msg_info);
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            break;
        }
        if (rcvid == 0) {
            if (buf.pulse.code == _PULSE_CODE_DISCONNECT) {
                (void)ConnectDetach(buf.pulse.scoid);
            } else if (buf.pulse.code == _PULSE_CODE_UNBLOCK) {
                (void)MsgError(buf.pulse.value.sival_int, EINTR);
            }
            continue;
        }

        vlm::VlmIpcReply reply{};
        reply.version = vlm::kVlmIpcVersion;
        reply.frame_id = buf.msg.frame_id;
        struct _client_info cinfo{};
        if (ConnectClientInfo(msg_info.scoid, &cinfo, 0) != 0 || cinfo.pid <= 0 ||
            (cinfo.cred.euid != ::geteuid() && cinfo.cred.euid != 0)) {
            reply.ok = 0;
            std::strncpy(reply.caption, "CLIENT_IDENTITY_UNVERIFIED", sizeof(reply.caption) - 1);
            (void)MsgReply(rcvid, EOK, &reply, sizeof(reply));
            continue;
        }
        if (buf.msg.version != vlm::kVlmIpcVersion) {
            reply.ok = 0;
            std::strncpy(reply.caption, "INVALID_IPC_VERSION", sizeof(reply.caption) - 1);
            (void)MsgReply(rcvid, EOK, &reply, sizeof(reply));
            continue;
        }
        if (buf.msg.pixel_bytes > sizeof(buf.msg.pixels)) {
            reply.ok = 0;
            std::strncpy(reply.caption, "PIXEL_PAYLOAD_TOO_LARGE", sizeof(reply.caption) - 1);
            (void)MsgReply(rcvid, EOK, &reply, sizeof(reply));
            continue;
        }

        vlm::Frame frame;
        frame.frame_id = buf.msg.frame_id;
        frame.width = buf.msg.width;
        frame.height = buf.msg.height;
        frame.channels = buf.msg.channels;
        frame.pixels.assign(buf.msg.pixels, buf.msg.pixels + buf.msg.pixel_bytes);
        buf.msg.prompt[sizeof(buf.msg.prompt) - 1] = '\0';
        const std::string prompt = buf.msg.prompt[0] ? std::string(buf.msg.prompt) : "Describe scene:";

        const vlm::VlmResult res = pipeline.process_frame(frame, prompt);
        fill_reply_from_result(res, reply);
        (void)MsgReply(rcvid, EOK, &reply, sizeof(reply));
    }

    (void)name_detach(attach, 0);
    std::cout << "[vlm_server] Shutdown complete.\n";
    return 0;
#elif defined(__unix__)
    (void)rt_prio;
    (void)cpu_mask;
    const std::string sock_path = vlm::host_ipc_socket_path(channel_name);
    (void)::unlink(sock_path.c_str());

    const int srv = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (srv < 0) {
        std::cerr << "[vlm_server] AF_UNIX socket() failed: " << std::strerror(errno) << "\n";
        return 1;
    }
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (sock_path.size() >= sizeof(addr.sun_path)) {
        ::close(srv);
        return 1;
    }
    std::strncpy(addr.sun_path, sock_path.c_str(), sizeof(addr.sun_path) - 1);
    if (::bind(srv, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(srv, 16) != 0) {
        std::cerr << "[vlm_server] bind/listen(" << sock_path << ") failed: " << std::strerror(errno) << "\n";
        ::close(srv);
        return 1;
    }

    struct sigaction sa{};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    (void)::sigaction(SIGINT, &sa, nullptr);
    (void)::sigaction(SIGTERM, &sa, nullptr);

    std::cout << "[vlm_server] Host AF_UNIX IPC listening on " << sock_path
              << " -> llama-server=" << server_endpoint << "\n";

    while (!g_stop) {
        struct pollfd pfd{srv, POLLIN, 0};
        const int prc = ::poll(&pfd, 1, 200);
        if (prc <= 0) continue;

        const int cli = ::accept(srv, nullptr, nullptr);
        if (cli < 0) continue;

        vlm::VlmIpcMsg req{};
        std::uint8_t* rptr = reinterpret_cast<std::uint8_t*>(&req);
        std::size_t rem = sizeof(req);
        bool read_ok = true;
        while (rem > 0) {
            const ssize_t n = ::recv(cli, rptr, rem, 0);
            if (n <= 0) { read_ok = false; break; }
            rptr += n;
            rem -= static_cast<std::size_t>(n);
        }

        if (read_ok) {
            vlm::VlmIpcReply reply{};
            reply.version = vlm::kVlmIpcVersion;
            reply.frame_id = req.frame_id;
            if (req.version != vlm::kVlmIpcVersion) {
                reply.ok = 0;
                std::strncpy(reply.caption, "INVALID_IPC_VERSION", sizeof(reply.caption) - 1);
            } else if (req.pixel_bytes > sizeof(req.pixels)) {
                reply.ok = 0;
                std::strncpy(reply.caption, "PIXEL_PAYLOAD_TOO_LARGE", sizeof(reply.caption) - 1);
            } else {
                vlm::Frame frame;
                frame.frame_id = req.frame_id;
                frame.width = req.width;
                frame.height = req.height;
                frame.channels = req.channels;
                frame.pixels.assign(req.pixels, req.pixels + req.pixel_bytes);
                req.prompt[sizeof(req.prompt) - 1] = '\0';
                const std::string prompt = req.prompt[0] ? std::string(req.prompt) : "Describe scene:";
                const vlm::VlmResult res = pipeline.process_frame(frame, prompt);
                fill_reply_from_result(res, reply);
            }
            const std::uint8_t* wptr = reinterpret_cast<const std::uint8_t*>(&reply);
            std::size_t wrem = sizeof(reply);
            while (wrem > 0) {
                const ssize_t n = ::send(cli, wptr, wrem, 0);
                if (n <= 0) break;
                wptr += n;
                wrem -= static_cast<std::size_t>(n);
            }
        }
        ::close(cli);
    }

    ::close(srv);
    (void)::unlink(sock_path.c_str());
    std::cout << "[vlm_server] Shutdown complete.\n";
    return 0;
#else
    (void)channel_name;
    (void)rt_prio;
    (void)cpu_mask;
    std::cout << "[vlm_server] Target OS: Host environment; initialized for server=" << server_endpoint << ".\n";
    return 0;
#endif
}
