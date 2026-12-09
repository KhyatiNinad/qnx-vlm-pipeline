/*
 * test_vlm.cpp - Unit & integration tests for FrameQueue, VlmPipeline, ADAS triage, and vlm_ipc.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 */

#include "../vlm_server/frame_queue.h"
#include "../vlm_server/vlm_ipc.h"
#include "../vlm_server/vlm_pipeline.h"

#include <atomic>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#if defined(__unix__) || defined(__QNXNTO__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond "\n";    \
            return false;                                                                \
        }                                                                                \
    } while (0)

static bool test_frame_queue_drop_oldest() {
    vlm::FrameQueue q(2);
    CHECK(q.capacity() == 2);

    vlm::Frame f1{1, 4, 4, 3, 100, std::vector<std::uint8_t>(4 * 4 * 3, 10)};
    vlm::Frame f2{2, 4, 4, 3, 200, std::vector<std::uint8_t>(4 * 4 * 3, 20)};
    vlm::Frame f3{3, 4, 4, 3, 300, std::vector<std::uint8_t>(4 * 4 * 3, 30)};

    CHECK(q.push(f1) == true);
    CHECK(q.push(f2) == true);
    // Overflow: drops f1, returns false
    CHECK(q.push(f3) == false);
    CHECK(q.size() == 2);
    CHECK(q.dropped_count() == 1);

    vlm::Frame out;
    CHECK(q.try_pop(out));
    CHECK(out.frame_id == 2);
    CHECK(q.try_pop(out));
    CHECK(out.frame_id == 3);
    CHECK(!q.try_pop(out));
    return true;
}

static bool test_frame_queue_close_unblocks_blocked_consumer() {
    vlm::FrameQueue q(2);
    std::atomic<bool> popped{true};
    std::thread consumer([&]() {
        vlm::Frame out;
        popped.store(q.pop(out));
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    q.close();
    consumer.join();
    CHECK(q.is_closed());
    CHECK(!popped.load());
    CHECK(!q.push(vlm::Frame{1, 2, 2, 3, 0, std::vector<std::uint8_t>(2 * 2 * 3, 1)}));
    return true;
}

static bool test_vlm_pipeline_fail_closed_and_explicit_stub() {
    // Without server_endpoint and without allow_offline_stub, init must fail closed.
    vlm::VlmPipeline strict_pipe;
    vlm::VlmConfig strict_cfg;
    CHECK(!strict_pipe.init(strict_cfg));

    // Invalid endpoint (https or CRLF) must fail closed
    strict_cfg.server_endpoint = "https://127.0.0.1:8080";
    CHECK(!strict_pipe.init(strict_cfg));
    strict_cfg.server_endpoint = "http://127.0.0.1:8080\r\nX-Inject: 1";
    CHECK(!strict_pipe.init(strict_cfg));

    // Unreachable server must fail closed (ok == false, no synthetic fallback)
    strict_cfg.server_endpoint = "127.0.0.1:1";
    CHECK(strict_pipe.init(strict_cfg));
    vlm::Frame valid{7, 4, 4, 3, 42, std::vector<std::uint8_t>(4 * 4 * 3, 128)};
    auto r_unreachable = strict_pipe.process_frame(valid, "inspect");
    CHECK(!r_unreachable.ok);
    CHECK(r_unreachable.caption.rfind("VLM_SERVER_ERROR:", 0) == 0);

    // Explicit offline stub test mode
    vlm::VlmPipeline pipe;
    vlm::VlmConfig cfg;
    cfg.allow_offline_stub = true;
    CHECK(pipe.init(cfg));
    CHECK(pipe.is_initialized());

    auto r1 = pipe.process_frame(valid, "inspect");
    auto r2 = pipe.process_frame(valid, "inspect");
    CHECK(r1.ok && r2.ok);
    CHECK(r1.frame_id == 7);
    CHECK(r1.caption == r2.caption);
    CHECK(r1.confidence == 0.0f);

    // Mismatched pixel buffer size must be rejected
    vlm::Frame bad_size{8, 4, 4, 3, 0, {1, 2, 3}};
    CHECK(!pipe.process_frame(bad_size).ok);

    vlm::Frame invalid{9, 0, 8, 3, 0, {}};
    CHECK(!pipe.process_frame(invalid).ok);

    // max_image_dim downscale config accepted and fail-closed on unreachable endpoint
    vlm::VlmPipeline scaled_pipe;
    vlm::VlmConfig scaled_cfg;
    scaled_cfg.server_endpoint = "127.0.0.1:1";
    scaled_cfg.max_image_dim = 32;
    CHECK(scaled_pipe.init(scaled_cfg));
    CHECK(scaled_pipe.config().max_image_dim == 32);
    vlm::Frame large_frame{10, 128, 64, 3, 100, std::vector<std::uint8_t>(128 * 64 * 3, 90)};
    auto r_scaled = scaled_pipe.process_frame(large_frame, "inspect");
    CHECK(!r_scaled.ok);

    // Typed ADAS decision_endpoint: unreachable server fails closed (pedestrian_hazard=true, lane_action=EMERGENCY_STOP)
    vlm::VlmPipeline adas_pipe;
    vlm::VlmConfig adas_cfg;
    adas_cfg.allow_offline_stub = true;
    adas_cfg.decision_endpoint = "http://127.0.0.1:1/v1/systemone";
    CHECK(adas_pipe.init(adas_cfg));
    auto r_adas = adas_pipe.process_frame(valid, "hazard_check");
    CHECK(r_adas.ok); // VLM caption stub succeeded
    CHECK(r_adas.has_adas_triage && !r_adas.adas_triage_ok);
    CHECK(r_adas.pedestrian_hazard && r_adas.lane_action == "EMERGENCY_STOP");

    // Invalid HTTPS decision_endpoint must fail init closed
    vlm::VlmConfig bad_adas;
    bad_adas.allow_offline_stub = true;
    bad_adas.decision_endpoint = "https://127.0.0.1:8081/v1/systemone";
    CHECK(!vlm::VlmPipeline().init(bad_adas));
    return true;
}

static bool test_mock_http_vlm_and_adas_triage() {
#if defined(__unix__) || defined(__QNXNTO__)
    const int srv = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(srv >= 0);
    int opt = 1;
    (void)::setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(srv, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0);
    CHECK(::listen(srv, 8) == 0);

    socklen_t alen = sizeof(addr);
    CHECK(::getsockname(srv, reinterpret_cast<struct sockaddr*>(&addr), &alen) == 0);
    const int port = ntohs(addr.sin_port);

    std::atomic<bool> saw_bmp{false};
    std::atomic<bool> stop{false};
    std::thread srv_thread([&]() {
        while (!stop.load()) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(srv, &rfds);
            struct timeval tv{0, 50000};
            if (::select(srv + 1, &rfds, nullptr, nullptr, &tv) <= 0) continue;
            const int cli = ::accept(srv, nullptr, nullptr);
            if (cli < 0) continue;

            std::string req;
            char buf[4096];
            std::size_t header_end = std::string::npos;
            std::size_t content_len = 0;
            while (true) {
                const ssize_t n = ::recv(cli, buf, sizeof(buf), 0);
                if (n <= 0) break;
                req.append(buf, static_cast<std::size_t>(n));
                if (header_end == std::string::npos) {
                    header_end = req.find("\r\n\r\n");
                    if (header_end != std::string::npos) {
                        const auto cl = req.find("Content-Length:");
                        if (cl != std::string::npos && cl < header_end) {
                            content_len = static_cast<std::size_t>(std::strtoull(req.c_str() + cl + 15, nullptr, 10));
                        }
                    }
                }
                if (header_end != std::string::npos && req.size() >= header_end + 4 + content_len) {
                    break;
                }
            }

            std::string body;
            if (req.find("GET /health") == 0) {
                body = R"({"status":"ok"})";
            } else if (req.find("/v1/chat/completions") != std::string::npos) {
                if (req.find("data:image/bmp;base64,") != std::string::npos) {
                    saw_bmp.store(true);
                }
                body = R"({"choices":[{"message":{"content":"Clear dry road ahead, no obstacles."}}]})";
            } else if (req.find("/v1/systemone") != std::string::npos) {
                body = R"({"ok":true,"abstained":false,"pedestrian_hazard":{"noul":false},"brake_urgency":{"expected_score":0.05},"lane_action":{"choice":"KEEP_LANE"}})";
            } else {
                body = R"({"error":"not_found"})";
            }

            const std::string resp =
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: application/json\r\n"
                "Connection: close\r\n"
                "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
            (void)::send(cli, resp.data(), resp.size(), 0);
            ::close(cli);
        }
    });

    vlm::VlmPipeline pipe;
    vlm::VlmConfig cfg;
    cfg.server_endpoint = "http://127.0.0.1:" + std::to_string(port);
    cfg.decision_endpoint = "http://127.0.0.1:" + std::to_string(port) + "/v1/systemone";
    cfg.max_image_dim = 16;
    CHECK(pipe.init(cfg));
    CHECK(pipe.health_check());

    vlm::Frame frame{11, 32, 24, 3, 999, std::vector<std::uint8_t>(32 * 24 * 3, 64)};
    const auto res = pipe.process_frame(frame, "Describe road hazard");

    stop.store(true);
    srv_thread.join();
    ::close(srv);

    CHECK(res.ok);
    CHECK(saw_bmp.load());
    CHECK(res.caption.find("Clear dry road") != std::string::npos);
    CHECK(res.has_adas_triage);
    CHECK(res.adas_triage_ok);
    CHECK(!res.pedestrian_hazard);
    CHECK(res.lane_action == "KEEP_LANE");
#endif
    return true;
}

static bool test_vlm_ipc_loopback() {
#if defined(__unix__) && !defined(__QNXNTO__)
    const std::string ch = "vlm_test_unit";
    const std::string spath = vlm::host_ipc_socket_path(ch);
    (void)::unlink(spath.c_str());

    // Without server, ipc_send_frame must fail closed
    vlm::VlmIpcMsg req{};
    vlm::VlmIpcReply reply{};
    CHECK(!vlm::ipc_send_frame(ch, req, reply, 200));

    const int srv = ::socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(srv >= 0);
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, spath.c_str(), sizeof(addr.sun_path) - 1);
    CHECK(::bind(srv, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0);
    CHECK(::listen(srv, 4) == 0);

    std::thread srv_thread([&]() {
        const int cli = ::accept(srv, nullptr, nullptr);
        if (cli >= 0) {
            vlm::VlmIpcMsg in{};
            (void)::recv(cli, &in, sizeof(in), MSG_WAITALL);
            vlm::VlmIpcReply out{};
            out.version = vlm::kVlmIpcVersion;
            out.frame_id = in.frame_id;
            out.ok = 1;
            out.has_adas_triage = 1;
            out.adas_triage_ok = 1;
            out.pedestrian_hazard = 0;
            out.brake_urgency = 0.1f;
            std::strncpy(out.lane_action, "CRUISE", sizeof(out.lane_action) - 1);
            std::strncpy(out.caption, "IPC_OK", sizeof(out.caption) - 1);
            (void)::send(cli, &out, sizeof(out), 0);
            ::close(cli);
        }
    });

    req.frame_id = 42;
    req.width = 4;
    req.height = 4;
    req.channels = 3;
    req.pixel_bytes = 4 * 4 * 3;
    std::strncpy(req.prompt, "check", sizeof(req.prompt) - 1);
    const bool sent = vlm::ipc_send_frame(ch, req, reply, 1000);

    srv_thread.join();
    ::close(srv);
    (void)::unlink(spath.c_str());

    CHECK(sent);
    CHECK(reply.ok == 1);
    CHECK(reply.frame_id == 42);
    CHECK(std::string(reply.caption) == "IPC_OK");
    CHECK(std::string(reply.lane_action) == "CRUISE");
#endif
    return true;
}

int main() {
    if (!test_frame_queue_drop_oldest()) return 1;
    if (!test_frame_queue_close_unblocks_blocked_consumer()) return 1;
    if (!test_vlm_pipeline_fail_closed_and_explicit_stub()) return 1;
    if (!test_mock_http_vlm_and_adas_triage()) return 1;
    if (!test_vlm_ipc_loopback()) return 1;
    std::cout << "[test_vlm] ALL PASSED (5/5)\n";
    return 0;
}
