# Developer Guide — QNX VLM Pipeline SDK (`qnx-vlm-pipeline`)

`qnx-vlm-pipeline` supports **two clean integration models** for QNX OS 8.0 and Linux/WSL2 hosts:

1. **C++17 Library SDK (`qnx_vlm_pipeline::vlm_core`):** Embed `FrameQueue` and `VlmPipeline` directly in your camera or perception app via `find_package(qnx_vlm_pipeline)` or `add_subdirectory` (unlimited frame resolution, optional `max_image_dim` downscaling).
2. **Deployed QNX IPC Service (`vlm_server` + `vlm_ipc.h`):** Run `vlm_server` as a dedicated `SCHED_FIFO` daemon and connect from any external C++ process via `vlm::ipc_send_frame(...)` (`name_open` / `MsgSend` on QNX 8.0, `AF_UNIX` socket fallback on host).
   - Optional ADAS hazard triage: connect `--decision-endpoint` to [`qnx-decision-inference`](https://github.com/KhyatiNinad/qnx-decision-inference) (`/v1/systemone`).

---

## 1. Installing & Linking `vlm_core`

```bash
cmake -S . -B build-host -DCMAKE_BUILD_TYPE=Release
cmake --build build-host -j
cmake --install build-host --prefix /tmp/vlm_sdk_install
```

In your external project's `CMakeLists.txt`:
```cmake
find_package(qnx_vlm_pipeline REQUIRED)
add_executable(my_camera_app main.cpp)
target_link_libraries(my_camera_app PRIVATE qnx_vlm_pipeline::vlm_core)
```
Configure with `-DCMAKE_PREFIX_PATH=/tmp/vlm_sdk_install` (or use `add_subdirectory(...)` directly).

---

## 2. Mode A — Using `vlm_core` as a Library

```cpp
#include <qnx_vlm_pipeline/frame_queue.h>
#include <qnx_vlm_pipeline/vlm_pipeline.h>

vlm::VlmPipeline pipeline;
vlm::VlmConfig cfg;
cfg.server_endpoint = "http://127.0.0.1:8080";
cfg.decision_endpoint = "http://127.0.0.1:8090/v1/systemone"; // optional ADAS triage
cfg.max_image_dim = 256;
pipeline.init(cfg);

vlm::FrameQueue queue(4); // drop-oldest bounded ring buffer
queue.push(frame);
// consumer thread:
vlm::Frame popped;
if (queue.pop(popped)) {
    vlm::VlmResult res = pipeline.process_frame(popped, "Describe road hazards.");
}
```

---

## 3. Mode B — Calling `vlm_server` over QNX IPC (`vlm_ipc.h`)

Start the daemon on QNX 8.0 (or host):
```sh
vlm_server --server http://127.0.0.1:8080 --channel vlm_server \
  --decision-endpoint http://127.0.0.1:8090/v1/systemone --prio 20
```
From any external C++ client (`examples/external_vlm_app/main.cpp --mode ipc`):
```cpp
#include <qnx_vlm_pipeline/vlm_ipc.h>

vlm::VlmIpcMsg req{};
req.frame_id = 1;
req.width = 16; req.height = 16; req.channels = 3;
req.pixel_bytes = 16 * 16 * 3;
std::strncpy(req.prompt, "hazard_check", sizeof(req.prompt) - 1);

vlm::VlmIpcReply reply{};
if (vlm::ipc_send_frame("vlm_server", req, reply, 5000)) {
    // Check reply.ok, reply.caption, reply.pedestrian_hazard, reply.lane_action
}
```
*(Note: Inline IPC `VlmIpcMsg::pixels` is bounded at `64x64x3` RGB (`12,288` bytes) for deterministic IPC copy; use Library Mode for larger raw frames.)*

---

## 4. ADAS Hazard Triage ([`qnx-decision-inference`](https://github.com/KhyatiNinad/qnx-decision-inference))

When `--decision-endpoint` (`VlmConfig::decision_endpoint`) is set (e.g., `http://127.0.0.1:8090/v1/systemone` served by [`qnx-decision-inference`](https://github.com/KhyatiNinad/qnx-decision-inference)), `VlmPipeline` sends the generated VLM caption for typed hazard classification (`pedestrian_hazard`, `brake_urgency`, `lane_action`). If the endpoint is unreachable, times out, or returns an error, `VlmResult` **fails closed** (`adas_triage_ok = false`, `pedestrian_hazard = true`, `lane_action = "EMERGENCY_STOP"`).

---

## 5. Swapping Multimodal Models

Any multimodal GGUF + `mmproj` pair supported by QNX's `llama-server` APK works with `entry-04`:
```sh
llama-server -m /data/models/<model>.gguf --mmproj /data/models/<mmproj>.gguf \
  --jinja -c 8192 -t 4 -np 1 --image-max-tokens 256 --host 127.0.0.1 --port 8080
```
Tune `VlmConfig::max_image_dim` (`--max-dim`) and `--image-max-tokens` to balance token latency vs. visual detail on QNX 8.0.

---

> **Trademark Notice:** `"QNX"` is a descriptive term only. This project is not affiliated with, sponsored by, or endorsed by BlackBerry Limited or QNX Software Systems.  
> **Timing Caveat:** All QNX QEMU measurements are **Grade C — QEMU Emulated** (`TIMING_CAVEAT: QEMU timing is relative only`).
