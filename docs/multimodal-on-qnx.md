# Multimodal VLM Inference on QNX 8.0 (`qnx-vlm-pipeline`)

## 1. Start Official QNX `llama-server --mmproj`
```sh
apk add llama.cpp
llama-server -m ~/models/Qwen3.5-2B-UD-Q4_K_XL.gguf --mmproj ~/models/mmproj-F16.gguf \
  --no-mmap --no-warmup --image-max-tokens 256 --jinja -c 8192 -t 4 --port 8080
```

## 2. Build & Run Benchmark (`bench_vlm`)
```bash
source ~/qnx800/qnxsdp-env.sh
cmake -S qnx-ports/llama-multimodal -B build-qnx-vlm \
  -DCMAKE_TOOLCHAIN_FILE=qnx-ports/onnxruntime/cmake/qnx-toolchain.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-qnx-vlm -j
scp build-qnx-vlm/bench_vlm build-qnx-vlm/vlm_server/vlm_server qnxuser@127.0.0.1:/tmp/
```
Then on target:
```sh
/tmp/bench_vlm --server http://127.0.0.1:8080 --frames 3
```

## 3. SDK & IPC Integration
- Link `qnx_vlm_pipeline::vlm_core` via `find_package(qnx_vlm_pipeline)` or connect to `vlm_server` via `vlm_ipc.h`.
- See [DEVELOPER_GUIDE.md](DEVELOPER_GUIDE.md) and [codelab.md](codelab.md) for full examples including [`qnx-decision-inference`](https://github.com/KhyatiNinad/qnx-decision-inference) `--decision-endpoint` ADAS triage.

---

> **Trademark Notice:** `"QNX"` is a descriptive term only. This project is not affiliated with, sponsored by, or endorsed by BlackBerry Limited or QNX Software Systems.  
> **Timing Caveat:** All QNX QEMU timing measurements are **Grade C — QEMU Emulated** (`TIMING_CAVEAT: QEMU timing is relative only`).
