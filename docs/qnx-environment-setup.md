# QNX OS 8.0 Environment Setup Guide (Windows + WSL2 + QEMU)

This guide covers setting up a complete QNX OS 8.0 development and target environment on a Windows host using **WSL2 (Ubuntu 24.04)**, **QNX SDP 8.0**, and **QEMU with KVM**.

> **Note:** QNX supports Windows hosts natively, but WSL2 + Ubuntu is recommended because cross-compiling, CMake workflows, and open-source porting are significantly smoother on Linux.

---

## Architecture

```text
Windows Host / IDE
  └── WSL2 (Ubuntu 24.04 + QNX SDP 8.0: qcc / cmake / unpack_qemu_image.sh)
        └── ssh / scp (127.0.0.1:2222) ──▶ QNX OS 8.0 VM (QEMU x86_64 + KVM)
```

---

## Step 0: System Requirements

- Windows 10 (recent build) or Windows 11
- Hardware virtualization enabled in BIOS/UEFI (Intel VT-x or AMD-V)
- ~30 GB free disk space
- 16 GB RAM recommended (8 GB is tight when running QEMU with 8 GB allocated)

---

## Step 1: Obtain a QNX SDP 8.0 License

1. Open the **QNX Everywhere** portal on [qnx.com](https://www.qnx.com/) and create a **myQNX** account.
2. Request the **non-commercial QNX SDP 8.0 license**; a license key will be sent to your email.
3. Log in at `qnx.com` and download **QNX Software Center for Linux hosts** (a `.run` installer).

---

## Step 2: Install WSL2 + Ubuntu 24.04

In **PowerShell (Administrator)**:

```powershell
wsl --install -d Ubuntu-24.04
```

Reboot if prompted, create your Linux user, and verify that WSL2 is active:

```powershell
wsl -l -v
```

Confirm that `Ubuntu-24.04` shows `VERSION 2`.

---

## Step 3: Install QNX Software Center (inside Ubuntu)

Copy the downloaded `.run` installer from your Windows `Downloads` folder into your Linux home directory and run it:

```bash
cd "$HOME"
cp /mnt/c/Users/<windows-user>/Downloads/qnx-setup-<version>-linux.run .
chmod +x qnx-setup-<version>-linux.run
./qnx-setup-<version>-linux.run
```

Accept the license agreement. The default installation path is `$HOME/qnx/qnxsoftwarecenter`.

---

## Step 4: Install QNX SDP 8.0

Install QNX SDP 8.0 (`qnx800`) into `~/qnx800` using the QNX Software Center CLI:

```bash
export USER_NAME="your-myqnx-username"
export PASSWORD="your-myqnx-password"
export LICENSE_KEY="your-license-key"

~/qnx/qnxsoftwarecenter/qnxsoftwarecenter_clt \
  -myqnx.user "$USER_NAME" \
  -myqnx.password "$PASSWORD" \
  -cleanInstall \
  -mirrorBaseline qnx800 \
  -installBaseline com.qnx.qnx800 \
  -destination ~/qnx800
```

> **Optional (GUI):** The GUI installer also works under WSLg if you install `sudo apt install -y default-jre libswt-gtk-4-java`.

---

## Step 5: Verify the Toolchain

Source the SDP environment script and invoke `qcc`:

```bash
source ~/qnx800/qnxsdp-env.sh
qcc
```

Expected output:

```text
cc: no files to process
```

You must run `source ~/qnx800/qnxsdp-env.sh` in every new shell session, or append it to `~/.bashrc` so it loads automatically.

---

## Step 6: Install QEMU and KVM Dependencies

Inside Ubuntu:

```bash
sudo apt update
sudo apt install -y qemu-system-x86 bridge-utils net-tools libvirt-clients libvirt-daemon-system
sudo usermod -aG kvm "$USER"
```

Restart your WSL2 terminal so the `kvm` group membership takes effect.

> **ARM64 (`aarch64le`) targets:** Also install `qemu-system-arm`.

---

## Step 7: Unpack, Build, and Run the QNX 8.0 QEMU Image (`run-qsti-8g-fast.sh`)

We use the **QNX Software Target Image (QSTI)** for `x86_64`, unpacked from `~/qnx800/images/qemu` and booted with a dedicated launcher script (`run-qsti-8g-fast.sh`).

### 7.1 First-Time Image Unpack & Launcher Script Creation

1. Source the SDP environment and unpack the QSTI image:

   ```bash
   source ~/qnx800/qnxsdp-env.sh
   cd ~/qnx800/images/qemu
   ./unpack_qemu_image.sh
   ```

   This generates the bootable kernel image (`output/ifs.bin`) and virtual disk (`output/disk-qemu.vmdk`) inside `~/qnx800/images/qemu/qemu`.

2. Enter the unpacked directory and create `run-qsti-8g-fast.sh`:

   ```bash
   cd ~/qnx800/images/qemu/qemu

   cat << 'EOF' > run-qsti-8g-fast.sh
   #!/usr/bin/env bash
   qemu-system-x86_64 \
     -smp 6,sockets=1,cores=6,threads=1 \
     --enable-kvm \
     --cpu host,host-phys-bits-limit=39 \
     -m 8G \
     -drive file=output/disk-qemu.vmdk,if=ide,id=drv0,cache=writeback,aio=threads \
     -netdev user,id=net0,hostfwd=tcp::2222-:22,hostfwd=tcp::8080-:8080 \
     -device virtio-net-pci,netdev=net0,mac=52:54:00:cf:bf:ed \
     -pidfile output/qemu.pid \
     -kernel output/ifs.bin \
     -serial mon:stdio \
     -object rng-random,filename=/dev/urandom,id=rng0 \
     -device virtio-rng-pci,rng=rng0 \
     -vga none \
     -device virtio-vga-gl \
     -display sdl,gl=on
   EOF

   chmod +x run-qsti-8g-fast.sh
   ```

### 7.2 Booting and Managing the Image Every Time

Use `run-qsti-8g-fast.sh` every time you start the QNX 8.0 QEMU target:

```bash
cd ~/qnx800/images/qemu/qemu
./run-qsti-8g-fast.sh
```

- **Networking & SSH:** `hostfwd=tcp::2222-:22` forwards local port `2222` on WSL2/Windows to SSH port `22` on the QNX VM, and `hostfwd=tcp::8080-:8080` forwards port `8080`.
- **Persistent disk:** Installed `apk` packages and files under persistent directories are stored in `output/disk-qemu.vmdk` across reboots.
- **Stopping the VM:** Run `shutdown` inside the QNX shell, or terminate the QEMU process using `output/qemu.pid`.
- **Rebuilding / resetting the image:** If you need a clean image or want to rebuild `output/ifs.bin` and `output/disk-qemu.vmdk` from scratch, re-run `./unpack_qemu_image.sh` in `~/qnx800/images/qemu` (note: this resets `output/disk-qemu.vmdk`), then boot again with `./run-qsti-8g-fast.sh`.
- **Custom or ARM64 images:** For custom images or `aarch64le` targets, use `mkqnximage --arch=aarch64le` (check `mkqnximage --help` for supported flags).

---

## Step 8: Cross-Compile and Run Hello World

Verify end-to-end compilation and deployment to the running QEMU VM:

```bash
source ~/qnx800/qnxsdp-env.sh

cat > hello.c <<'EOF'
#include <stdio.h>
int main(void) {
    puts("Hello from QNX 8.0!");
    return 0;
}
EOF

qcc -Vgcc_ntox86_64 hello.c -o hello        # use -Vgcc_ntoaarch64le for ARM64
scp -P 2222 hello qnxuser@127.0.0.1:/tmp/
ssh -p 2222 qnxuser@127.0.0.1 "/tmp/hello"
```

---

## Step 9: Passwordless SSH (`qnxuser`) & QNX `apk` Packages (`onnxruntime`)

On the QSTI QEMU image, the default SSH user is `qnxuser` on port `2222`.

1. **Generate and install an SSH key once (from WSL2 Ubuntu):**

   ```bash
   ssh-keygen -t ed25519 -f ~/.ssh/qnx-target -N ""
   ssh-copy-id -i ~/.ssh/qnx-target.pub -p 2222 qnxuser@127.0.0.1
   ```

2. **Verify passwordless SSH:**

   ```bash
   ssh -i ~/.ssh/qnx-target -p 2222 qnxuser@127.0.0.1 "uname -a"
   ```

3. **Install ONNX Runtime (`1.24.4-r0`) on the QNX VM:**

   ```bash
   ssh -i ~/.ssh/qnx-target -p 2222 qnxuser@127.0.0.1 "apk search onnx"
   # Inside the QNX VM (using root/doas if required by apk):
   apk add onnxruntime onnxruntime-dev
   ```

4. **Test ONNX Runtime (`1.24.4`) from WSL2 to the QNX VM:**

   > **Important ABI Note:** QNX's `apk` package `libonnxruntime.so.1.24.4` is linked against LLVM `libc++.so.1` / `libc++abi.so.1`, whereas SDP 8.0 `q++` links `libstdc++.so.6` (or `libc++.so.2`). Mixing C++ standard libraries in a single binary segfaults at runtime. Always use **`qcc` + `onnxruntime_c_api.h`** (pure C API) to avoid C++ ABI collisions.

   ```bash
   # Pull QNX ORT headers and shared libraries into a WSL2 sysroot
   mkdir -p ~/qnx-ort-sysroot/include ~/qnx-ort-sysroot/lib
   scp -i ~/.ssh/qnx-target -P 2222 -r qnxuser@127.0.0.1:/usr/include/onnxruntime ~/qnx-ort-sysroot/include/
   scp -i ~/.ssh/qnx-target -P 2222 qnxuser@127.0.0.1:/usr/lib/libonnxruntime* ~/qnx-ort-sysroot/lib/

   # Compile a pure-C ORT smoke test in WSL2 and run it on the QNX VM
   source ~/qnx800/qnxsdp-env.sh
   mkdir -p /tmp/qnx-bin
   qcc -Vgcc_ntox86_64 -I~/qnx-ort-sysroot/include/onnxruntime ort_c_test.c \
     -L~/qnx-ort-sysroot/lib -Wl,--allow-shlib-undefined -lonnxruntime -lm -o /tmp/qnx-bin/ort_c_test
   scp -i ~/.ssh/qnx-target -P 2222 /tmp/qnx-bin/ort_c_test /tmp/risk_model.onnx qnxuser@127.0.0.1:/tmp/
   ssh -i ~/.ssh/qnx-target -p 2222 qnxuser@127.0.0.1 "/tmp/ort_c_test"
   ```

---

## Optional Performance Tip: QNX AVX2 + FMA + F16C + AVX-VNNI Build (`llama.cpp b9006`)

By default, QNX OS 8.0's official `llama.cpp` APK (`0.0.9006-r1`, `/system/bin/llama-server`) is compiled with baseline **SSE2 only** (`0` `vfmadd` instructions), which runs vision encoding slowly (`~15 s`–`19 s` per frame on QNX QEMU).

On KVM `--cpu host` CPUs supporting AVX2/FMA/F16C/AVX-VNNI, cross-compiling upstream `ggml-org/llama.cpp` tag **`b9006`** with QNX SDP 8.0 (`qcc`/`q++`) keeps inference **100% native inside QNX OS 8.0** while cutting vision encode latency down to sub-second (`15,042 ms` -> `183–512 ms` with `LFM2.5-VL-450M`):

1. Clone tag `b9006` in WSL2 (`git clone --depth 1 --branch b9006 https://github.com/ggml-org/llama.cpp /tmp/llama-b9006`).
2. Apply three small QNX 8.0 `<limits.h>` / POSIX platform guards:
   - `common/arg.cpp` & `common/download.cpp`: add `#elif defined(__QNX__)` -> `#include <limits.h>` ahead of `#elif defined(_AIX)` (QNX provides `<limits.h>`, not `<sys/syslimits.h>`).
   - `common/common.cpp`: add `defined(__QNX__) ||` in `fs_get_cache_directory()` alongside `defined(__linux__)`.
3. Configure and build statically with QNX SDP 8.0 (`-j3` keeps RAM comfortable alongside QEMU):
   ```sh
   source ~/qnx800/qnxsdp-env.sh
   cmake -S /tmp/llama-b9006 -B /tmp/llama-b9006-build \
     -DCMAKE_SYSTEM_NAME=QNX -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
     -DCMAKE_C_COMPILER=qcc -DCMAKE_CXX_COMPILER=q++ \
     -DCMAKE_C_FLAGS_INIT="-Vgcc_ntox86_64 -D_QNX_SOURCE" \
     -DCMAKE_CXX_FLAGS_INIT="-Vgcc_ntox86_64_cxx -D_QNX_SOURCE" \
     -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DGGML_NATIVE=OFF \
     -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON -DGGML_AVX_VNNI=ON \
     -DGGML_LLAMAFILE=ON -DGGML_OPENMP=OFF -DGGML_BLAS=OFF -DLLAMA_CURL=OFF \
     -DCMAKE_EXE_LINKER_FLAGS="-lsocket -lm"
   cmake --build /tmp/llama-b9006-build --target llama-server llama-mtmd-cli -j3
   ```
4. Deploy onto QNX (`scp -P 2222 /tmp/llama-b9006-build/bin/llama-{server,mtmd-cli} qnxuser@127.0.0.1:/data/home/qnxuser/llama_avx2/`) and confirm SIMD emission (`objdump -d /data/home/qnxuser/llama_avx2/llama-mtmd-cli | grep -c vfmadd` -> `1003`).
5. For ~1.6–3.1 s structured inference on `320×240` frames, pair with `LFM2.5-VL-450M-Q4_0.gguf` (`209 MB`) + `mmproj-LFM2.5-VL-450m-Q8_0.gguf` (`98 MB`) (`--image-min-tokens 64 --image-max-tokens 64` or `96`/`128`, `-t 4 -tb 4 -fa off --cache-ram 0 --no-mmap --no-warmup`).

---

## Troubleshooting

- **No KVM in WSL2:** If `/dev/kvm` does not exist, QEMU falls back to slow software emulation. Verify hardware virtualization is enabled in BIOS/UEFI and nested virtualization is available.
- **Permission denied on `/dev/kvm`:** Confirm your user is in the `kvm` group (`groups`) and restart the WSL2 terminal after running `usermod -aG kvm "$USER"`.
- **Slow builds:** Keep repositories, `~/qnx800`, and build directories inside the WSL2 Linux filesystem (`~/`), not under `/mnt/c/`.
- **QEMU display window:** Wait until QNX Screen has finished starting before maximizing or resizing the QEMU window.
