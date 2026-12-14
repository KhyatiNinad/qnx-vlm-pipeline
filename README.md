# QNX Multimodal VLM Pipeline (`qnx-vlm-pipeline`)

[![License: Apache-2.0](https://img.shields.io/badge/License-Apache--2.0-blue.svg)](LICENSE)
[![Target: QNX OS 8.0](https://img.shields.io/badge/Target-QNX%20OS%208.0-green.svg)](#prerequisites--model-setup)

**Bounded, fail-closed multimodal vision-language C++17 SDK and QNX IPC service (`FrameQueue` + `VlmPipeline` + `vlm_server` + `vlm_ipc.h`) integrating with the official QNX OS 8.0 `llama.cpp` APK (`llama-server --mmproj`) and optional [`qnx-decision-inference`](https://github.com/KhyatiNinad/qnx-decision-inference) ADAS hazard triage.**

> **Timing Caveat:** All timing figures are **Grade C — QEMU Emulated** (software-emulation results only). No hardware benchmarks are claimed; results on real QNX hardware will differ.

---

## What Is `qnx-vlm-pipeline`?

`qnx-vlm-pipeline` brings **bounded, fail-closed vision-language inference** to **QNX OS 8.0** for automotive ADAS and edge perception workloads.

Rather than compiling `llama.cpp` from source or mixing incompatible C++ ABIs inside a safety-relevant daemon, `qnx-vlm-pipeline` runs multimodal inference **out-of-process** against QNX OS 8.0's official `llama.cpp` APK (`llama-server --mmproj`) over hardened HTTP/1.1, while exposing a native QNX `name_attach` / `MsgReceive` IPC channel and a drop-oldest `FrameQueue` so camera capture threads never block under burst load.

---

## Deployment Topology

![QNX OS 8.0 Deployment Topology](docs/assets/qnx-deployment-topology.svg)

---

## Architecture & Bounded Pipeline

![QNX VLM Pipeline Architecture](docs/assets/vlm-pipeline-architecture.svg)

- **`FrameQueue` (`vlm_server/frame_queue.{h,cpp}`):** Fixed-capacity mutex/condition-variable ring buffer with **drop-oldest** eviction under frame overload (`pushed`, `dropped_count()`, `close()` unblock).
- **`VlmPipeline` (`vlm_server/vlm_pipeline.{h,cpp}`):** Validates frame dimensions and optional downscaling (`--max-dim`), encodes raw RGB/RGBA pixels as 24-bit BMP `image_url` payloads (`data:image/bmp;base64,...`), enforces CRLF injection rejection, supports HTTP/1.1 keep-alive + IPv6 + chunked replies, and **fails closed** (`VLM_SERVER_ERROR:*`) unless `--allow-stub` is explicitly enabled for offline tests.
- **`vlm_server` Daemon (`vlm_server/main.cpp`):** Exposes QNX `name_attach` / `MsgReceive` / `MsgReply` IPC (`__QNXNTO__`) with `ConnectClientInfo()` EUID verification, `SCHED_FIFO` priority (`--prio`), `ThreadCtl(_NTO_TCTL_RUNMASK)` CPU pinning (`--pin-cpu`), `mlockall`, and optional post-VLM ADAS triage (`--decision-endpoint`).

```mermaid
flowchart LR
  CAM["Camera / QNX IPC Client"] -->|"push(Frame)"| FQ["FrameQueue (Drop-Oldest Bounded Ring)"]
  FQ -->|"pop(Frame)"| PIP["VlmPipeline (Validate -> BMP + Base64 -> JSON)"]
  PIP -->|"HTTP POST /v1/chat/completions"| LS["llama-server (QNX apk 0.0.9006-r1, --mmproj, :8080)"]
  LS -->|"JSON / Chunked Reply"| PIP
  PIP -->|"Optional --decision-endpoint"| ADAS["ADAS Decision Triage (/v1/systemone)"]
  PIP -->|"Error?"| FC["Fail Closed (ok=false, VLM_SERVER_ERROR)"]
```

---

## Quick Start

- **QNX Version:** QNX OS 8.0 / QNX SDP 8.0.0 (`qnx800`)
- **Target:** QEMU `x86_64` with KVM (`QSTI` image: `output/ifs.bin` + `output/disk-qemu.vmdk`, 6 vCPUs, 8 GB RAM, SSH on `127.0.0.1:2222` as `qnxuser`), booted via `run-qsti-8g-fast.sh` (cross-compilation also supports `aarch64le`)
- **Toolchain:** QNX SDP 8.0 `qcc` / `q++` (`gcc_ntox86_64` / `gcc_ntoaarch64le`), CMake (`cmake/qnx-toolchain.cmake`), and official `llama.cpp` (`0.0.9006-r1`) APK on WSL2 Ubuntu 24.04

For full step-by-step instructions on installing WSL2, QNX SDP 8.0, QEMU/KVM, unpacking and booting the QSTI image with `run-qsti-8g-fast.sh`, configuring passwordless SSH, and installing QNX APKs, see the **[QNX OS 8.0 Environment Setup Guide](docs/qnx-environment-setup.md)**.

---

## Prerequisites & Model Setup

For zero-build quick start, install the official APK package on QNX OS 8.0:

```sh
# On QNX OS 8.0 target
apk update && apk add llama.cpp
```

> **Optional Performance Tip (AVX2 + FMA + F16C + AVX-VNNI):** The stock `llama.cpp` APK (`0.0.9006-r1`) ships compiled for baseline SSE2 (`0` `vfmadd` ops). For **~6×–29× faster vision encoding** natively inside QNX OS 8.0, see the [QNX AVX2 Cross-Compile Guide](docs/qnx-environment-setup.md#optional-performance-tip-qnx-avx2--fma--f16c--avx-vnni-build-llamacpp-b9006).

Download GGUF weights (Apache 2.0, never committed to git) onto your QNX target (`/data/models/`):
- **Fast Edge Robotics / ~1.6–3.1 s VLM:** `LFM2.5-VL-450M-Q4_0.gguf` (~209 MB) + `mmproj-LFM2.5-VL-450m-Q8_0.gguf` (~98 MB) from `LiquidAI/LFM2.5-VL-450M-GGUF`
- **Higher-Capacity VLM:** `Qwen3.5-2B-UD-Q4_K_XL.gguf` (~1.35 GB) + `mmproj-F16.gguf` (~667 MB) from `unsloth/Qwen3.5-2B-GGUF`

Start `llama-server`:

```sh
llama-server \
  -m /data/models/Qwen3.5-2B-UD-Q4_K_XL.gguf \
  --mmproj /data/models/mmproj-F16.gguf \
  --jinja -c 8192 -t 4 -np 1 --image-max-tokens 256 \
  --host 127.0.0.1 --port 8080
```

---

## Performance KPIs (QNX OS 8.0 QEMU, Grade C)

Measured natively inside **QNX OS 8.0 (`x86_64`, QEMU/KVM `--cpu host`, 6 vCPUs, `-t 4 -tb 4`)** comparing the stock QNX `llama.cpp` APK (`0.0.9006-r1`) vs. the optional native QNX AVX2 + FMA + F16C + AVX-VNNI build (`llama.cpp b9006`).

> **Timing Caveat:** `TIMING_CAVEAT: QEMU timing is relative only` (`timing_grade: qemu_relative`). Relative throughput and latency deltas hold across QNX builds; bare-metal hardware timings will differ.

| Metric | Stock QNX APK (`SSE2` Only) | QNX Native `AVX2+FMA+F16C+AVX-VNNI` (`b9006`) | Delta / Notes |
| --- | --- | --- | --- |
| **FMA SIMD Instructions (`vfmadd`)** | `0` ops | `1,003` ops | Verified via `objdump -d` on QNX binary |
| **`LFM2.5-VL-450M` Vision Slice Encode** | `15,042 ms` | **`183–394 ms`** (`275–289 ms` image prep) | **~38×–82× faster** slice encode (`--image-max-tokens 64`) |
| **`LFM2.5-VL-450M` Prompt Eval Rate** | — | **`~222–237 tok/s`** (`431–456 ms` / 102 tok) | `809.9 ms` / 180 tok at `--image-max-tokens 128` |
| **`LFM2.5-VL-450M` Token Gen Rate** | — | **`~56.7–70.7 tok/s`** (`1.06–1.25 s` / 71–75 tok) | Structured JSON response (`max_tokens=96`) |
| **`LFM2.5-VL-450M` Model Total (`llama-server`)** | `>16 s` | **`1.55–1.88 s`** | `1.55–1.71 s` (`64` img tok) · `1.87 s` (`128` img tok) |

---

## Build & Test

### Host Build & Unit Tests (`g++`)

```bash
cmake -S . -B build-host -DCMAKE_BUILD_TYPE=Release
cmake --build build-host -j
ctest --test-dir build-host --output-on-failure
```

### QNX 8.0 Cross-Compile (`x86_64` & `aarch64le`)

On QNX 8.0, `vlm_server` links `-lsocket` automatically via `vlm_server/CMakeLists.txt`:

```bash
source ~/qnx800/qnxsdp-env.sh

cmake -S . -B build-qnx \
  -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-toolchain.cmake \
  -DQNX_ARCH=x86_64 \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-qnx -j
```

*(Pass `-DQNX_ARCH=aarch64le` for ARM64 targets.)*

---

## CLI Reference

- `vlm_server [--demo] [--allow-stub] [--server <host:port>] [--decision-endpoint <url>] [--channel <name>] [--prio <1..255>] [--pin-cpu <mask>] [--max-dim <px>]`
- `bench_vlm --server <host:port> [--frames N] [--prompt <text>]`
- `scripts/run_llama_vlm.sh <model.gguf> <mmproj-F16.gguf> [port]`

## Using as a Library SDK or QNX IPC Service

- **Library Mode (`qnx_vlm_pipeline::vlm_core`):** Install via `cmake --install build-host --prefix /tmp/vlm_sdk_install` and link `qnx_vlm_pipeline::vlm_core` (`find_package(qnx_vlm_pipeline)`) to run `FrameQueue` + `VlmPipeline` at any resolution.
- **IPC Service Mode (`vlm_ipc.h`):** Connect external QNX/host processes to `vlm_server` using `vlm::ipc_send_frame(...)`.
- **Example & Guides:** See [examples/external_vlm_app/main.cpp](examples/external_vlm_app/main.cpp), [docs/DEVELOPER_GUIDE.md](docs/DEVELOPER_GUIDE.md), [docs/codelab.md](docs/codelab.md), and [docs/multimodal-on-qnx.md](docs/multimodal-on-qnx.md).

---

## Licence & Notice

Licensed under the Apache License, Version 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).

> **Trademark Notice:** `"QNX"` is a descriptive term only. This project is not affiliated with, sponsored by, or endorsed by BlackBerry Limited or QNX Software Systems.  
> **Timing Caveat:** All timing figures are **Grade C — QEMU Emulated** (software-emulation results only). No hardware benchmarks are claimed; results on real QNX hardware will differ.
