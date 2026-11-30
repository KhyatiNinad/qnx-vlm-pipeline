/*
 * bench_vlm.cpp - Multimodal VLM benchmark against live llama-server --mmproj.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * TIMING_CAVEAT: QEMU timing is relative only — not hardware-grade
 */

#include "frame_queue.h"
#include "vlm_pipeline.h"

#include <iostream>
#include <string>
#include <vector>

namespace {

vlm::Frame make_color_bar_frame(std::uint64_t id, std::uint32_t w, std::uint32_t h, int pattern) {
    vlm::Frame f;
    f.frame_id = id;
    f.width = w;
    f.height = h;
    f.channels = 3;
    f.pixels.resize(static_cast<std::size_t>(w) * h * 3);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 3;
            if (pattern == 0) {
                f.pixels[idx + 0] = 220; f.pixels[idx + 1] = 20; f.pixels[idx + 2] = 20; // red
            } else if (pattern == 1) {
                f.pixels[idx + 0] = 20; f.pixels[idx + 1] = 200; f.pixels[idx + 2] = 40; // green
            } else {
                f.pixels[idx + 0] = (x < w / 2) ? 240 : 15;
                f.pixels[idx + 1] = (y < h / 2) ? 240 : 15;
                f.pixels[idx + 2] = 200;
            }
        }
    }
    return f;
}

} // namespace

int main(int argc, char* argv[]) {
    std::string endpoint = "http://127.0.0.1:8080";
    std::string prompt = "What dominant color or pattern is in this image? Reply in one short sentence.";
    int frames = 3;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--server" && i + 1 < argc) endpoint = argv[++i];
        else if (arg == "--prompt" && i + 1 < argc) prompt = argv[++i];
        else if (arg == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " --server <host:port> [--frames N] [--prompt <text>]\n";
            return 0;
        }
    }

    vlm::VlmPipeline pipeline;
    vlm::VlmConfig cfg;
    cfg.server_endpoint = endpoint;
    cfg.max_tokens = 48;
    cfg.allow_offline_stub = false;
    if (!pipeline.init(cfg)) {
        std::cerr << "[bench_vlm] Invalid endpoint: " << endpoint << "\n";
        return 2;
    }

    const bool healthy = pipeline.health_check();
    std::cout << "[bench_vlm] endpoint=" << endpoint << " health=" << (healthy ? "OK" : "UNAVAILABLE") << "\n";
    if (!healthy) return 1;

    int ok = 0;
    for (int i = 0; i < frames; ++i) {
        const auto frame = make_color_bar_frame(static_cast<std::uint64_t>(i + 1), 64, 64, i % 3);
        const auto res = pipeline.process_frame(frame, prompt);
        std::cout << "[bench_vlm] frame=" << (i + 1)
                  << " ok=" << (res.ok ? "true" : "false")
                  << " latency_ms=" << res.latency_ms
                  << " caption=\"" << res.caption << "\"\n";
        if (res.ok) ++ok;
    }

    return (ok == frames) ? 0 : 1;
}
