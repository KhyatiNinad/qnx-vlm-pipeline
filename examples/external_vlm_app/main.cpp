// External consumer example for qnx_vlm_pipeline SDK.
// Supports both:
//   --mode library : Direct C++ FrameQueue + VlmPipeline (+ optional qnx-decision-inference decision_endpoint)
//   --mode ipc     : QNX name_open/MsgSend (or host AF_UNIX) client to running vlm_server
//
// QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
// SPDX-License-Identifier: Apache-2.0

#include <qnx_vlm_pipeline/frame_queue.h>
#include <qnx_vlm_pipeline/vlm_ipc.h>
#include <qnx_vlm_pipeline/vlm_pipeline.h>

#include <cstring>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char* argv[]) {
    std::string mode = "library";
    std::string server_url;
    std::string decision_url;
    std::string channel = "vlm_server";
    std::string prompt = "Describe road hazards in one sentence.";
    bool allow_stub = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--mode" && i + 1 < argc) mode = argv[++i];
        else if (arg == "--server" && i + 1 < argc) server_url = argv[++i];
        else if (arg == "--decision-endpoint" && i + 1 < argc) decision_url = argv[++i];
        else if (arg == "--channel" && i + 1 < argc) channel = argv[++i];
        else if (arg == "--prompt" && i + 1 < argc) prompt = argv[++i];
        else if (arg == "--allow-stub") allow_stub = true;
    }

    if (mode == "ipc") {
        vlm::VlmIpcMsg req{};
        req.frame_id = 1;
        req.width = 16;
        req.height = 16;
        req.channels = 3;
        req.pixel_bytes = 16 * 16 * 3;
        std::memset(req.pixels, 180, req.pixel_bytes);
        std::strncpy(req.prompt, prompt.c_str(), sizeof(req.prompt) - 1);

        vlm::VlmIpcReply reply{};
        if (!vlm::ipc_send_frame(channel, req, reply, 5000)) {
            std::cerr << "[external_vlm_app] IPC failed (channel=" << channel << ")\n";
            return 1;
        }
        std::cout << "[external_vlm_app] IPC ok=" << static_cast<int>(reply.ok)
                  << " caption=\"" << reply.caption << "\"";
        if (reply.has_adas_triage) {
            std::cout << " hazard=" << static_cast<int>(reply.pedestrian_hazard)
                      << " action=" << reply.lane_action;
        }
        std::cout << "\n";
        return reply.ok ? 0 : 1;
    }

    // Library mode: FrameQueue + VlmPipeline directly in-process
    vlm::VlmPipeline pipeline;
    vlm::VlmConfig cfg;
    cfg.server_endpoint = server_url;
    cfg.decision_endpoint = decision_url;
    cfg.max_image_dim = 256;
    cfg.allow_offline_stub = allow_stub || server_url.empty();
    if (!pipeline.init(cfg)) {
        std::cerr << "[external_vlm_app] VlmPipeline init failed.\n";
        return 1;
    }

    vlm::FrameQueue queue(4);
    vlm::Frame f{1, 64, 48, 3, 0, std::vector<std::uint8_t>(64 * 48 * 3, 200)};
    queue.push(std::move(f));
    queue.close();

    vlm::Frame popped;
    while (queue.pop(popped)) {
        const auto res = pipeline.process_frame(popped, prompt);
        std::cout << "[external_vlm_app] ok=" << (res.ok ? "true" : "false")
                  << " latency_ms=" << res.latency_ms
                  << " caption=\"" << res.caption << "\"";
        if (res.has_adas_triage) {
            std::cout << " adas_ok=" << (res.adas_triage_ok ? "true" : "false")
                      << " hazard=" << (res.pedestrian_hazard ? "true" : "false")
                      << " action=" << res.lane_action;
        }
        std::cout << "\n";
        if (!res.ok) return 1;
    }
    return 0;
}
