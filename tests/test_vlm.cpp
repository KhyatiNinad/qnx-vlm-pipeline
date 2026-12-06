/*
 * test_vlm.cpp - Unit tests for FrameQueue and VlmPipeline.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 */

#include "../vlm_server/frame_queue.h"
#include "../vlm_server/vlm_pipeline.h"

#include <atomic>
#include <iostream>
#include <thread>
#include <vector>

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

    // Invalid endpoint must fail closed
    strict_cfg.server_endpoint = "https://127.0.0.1:8080";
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

int main() {
    if (!test_frame_queue_drop_oldest()) return 1;
    if (!test_frame_queue_close_unblocks_blocked_consumer()) return 1;
    if (!test_vlm_pipeline_fail_closed_and_explicit_stub()) return 1;
    std::cout << "[test_vlm] ALL PASSED (3/3)\n";
    return 0;
}
