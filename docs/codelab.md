# Codelab: Build & Run Dual-Mode VLM Inference on QNX OS 8.0

> **Time:** ~25 minutes | **Target:** Host (Ubuntu/WSL2) & QNX OS 8.0 (`x86_64` QEMU)  
> **Goal:** Install the `qnx_vlm_pipeline` SDK, build an external C++ app (`external_vlm_app`) using `find_package(qnx_vlm_pipeline)`, run it in both **Library Mode** (`FrameQueue` + `VlmPipeline` + [`qnx-decision-inference`](https://github.com/KhyatiNinad/qnx-decision-inference) ADAS triage) and **IPC Client Mode** (`vlm_ipc.h` → `vlm_server`), and cross-compile for QNX 8.0.

---

## Step 1: Build, Test (Release + ASan/UBSan), and Install the SDK

From the `qnx-vlm-pipeline` repository root:
```bash
cmake -S . -B build-host -DCMAKE_BUILD_TYPE=Release
cmake --build build-host -j
ctest --test-dir build-host --output-on-failure

# Sanitizer verification
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake --build build-asan -j
ctest --test-dir build-asan --output-on-failure

# Install SDK
cmake --install build-host --prefix /tmp/vlm_sdk_install
```

---

## Step 2: Build the External Consumer App (`examples/external_vlm_app`)

```bash
cmake -S examples/external_vlm_app -B /tmp/ext_vlm_build \
  -DCMAKE_PREFIX_PATH=/tmp/vlm_sdk_install
cmake --build /tmp/ext_vlm_build -j
```

---

## Step 3: Run in Library Mode + Fail-Closed ADAS Triage

1. **Offline Stub + Fail-Closed ADAS Check:**
   ```bash
   /tmp/ext_vlm_build/external_vlm_app --mode library --allow-stub \
     --decision-endpoint http://127.0.0.1:1/v1/systemone
   ```
   Observe `adas_ok=false hazard=true action=EMERGENCY_STOP` (fails closed when the [`qnx-decision-inference`](https://github.com/KhyatiNinad/qnx-decision-inference) endpoint is unreachable).

2. **Live `llama-server` + [`qnx-decision-inference`](https://github.com/KhyatiNinad/qnx-decision-inference) (`/v1/systemone`) Mode:**
   ```bash
   /tmp/ext_vlm_build/external_vlm_app --mode library \
     --server http://127.0.0.1:8080 \
     --decision-endpoint http://127.0.0.1:8090/v1/systemone
   ```

---

## Step 4: Run `vlm_server` Daemon & Connect via IPC (`vlm_ipc.h`)

Start `vlm_server` (on QNX uses `name_attach` / `MsgReceive`; on host uses `AF_UNIX`):
```bash
./build-host/vlm_server/vlm_server --server http://127.0.0.1:8080 --channel vlm_server &
/tmp/ext_vlm_build/external_vlm_app --mode ipc --channel vlm_server --prompt "Describe road hazards"
```

---

## Step 5: Cross-Compile & Install for QNX OS 8.0 (`x86_64`)

```bash
source ~/qnx800/qnxsdp-env.sh
cmake -S . -B build-qnx \
  -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-toolchain.cmake \
  -DQNX_ARCH=x86_64 -DCMAKE_BUILD_TYPE=Release
cmake --build build-qnx -j
cmake --install build-qnx --prefix /tmp/vlm_sdk_qnx800

cmake -S examples/external_vlm_app -B /tmp/ext_vlm_qnx \
  -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-toolchain.cmake \
  -DQNX_ARCH=x86_64 -DCMAKE_PREFIX_PATH=/tmp/vlm_sdk_qnx800
cmake --build /tmp/ext_vlm_qnx -j
```
Deploy `build-qnx/vlm_server/vlm_server`, `build-qnx/test_vlm`, and `/tmp/ext_vlm_qnx/external_vlm_app` to `/tmp/` on your QNX 8.0 QEMU VM and run alongside `llama-server --mmproj`.

---

> **Trademark Notice:** `"QNX"` is a descriptive term only. This project is not affiliated with, sponsored by, or endorsed by BlackBerry Limited or QNX Software Systems.  
> **Timing Caveat:** All QNX QEMU measurements are **Grade C — QEMU Emulated** (`TIMING_CAVEAT: QEMU timing is relative only`).
