/*
 * vlm_pipeline.h - QNX llama.cpp vision-language inference pipeline.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 */
#pragma once

#include "frame_queue.h"

#include <cstdint>
#include <string>

namespace vlm {

struct VlmConfig {
    std::string model_path = "models/qwen2-vl-q4.gguf";
    std::string mmproj_path = "models/mmproj-f16.gguf";
    int n_threads = 2;
    int max_tokens = 64;
    std::uint32_t max_image_dim = 0; // 0 = native size; >0 downscales longer edge before BMP encode
    std::string server_endpoint; // host:port or http://host:port for live llama-server
    std::string decision_endpoint; // Optional /v1/systemone or /v1/decisions ADAS triage endpoint
    bool allow_offline_stub = false; // Must be explicitly enabled for offline tests without server
};

struct VlmResult {
    std::uint64_t frame_id = 0;
    std::string caption;
    float confidence = 0.0f;
    double latency_ms = 0.0;
    bool ok = false;

    // Optional Typed ADAS Triage result (populated when decision_endpoint is set; fail-closed on error)
    bool has_adas_triage = false;
    bool adas_triage_ok = false;
    bool pedestrian_hazard = true; // Fail-closed conservative default when triage runs & fails
    float brake_urgency = 1.0f;
    std::string lane_action = "EMERGENCY_STOP";
    std::string decision_error;
};

class VlmPipeline {
public:
    VlmPipeline() = default;
    ~VlmPipeline() = default;

    bool init(const VlmConfig& config);
    bool health_check() const;
    bool is_initialized() const noexcept { return initialized_; }

    VlmResult process_frame(const Frame& frame, const std::string& prompt = "Describe scene:");

    const VlmConfig& config() const noexcept { return config_; }

private:
    VlmConfig config_;
    bool initialized_ = false;
};

} // namespace vlm
