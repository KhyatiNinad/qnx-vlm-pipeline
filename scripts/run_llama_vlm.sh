#!/bin/sh
# QNX 8.0 Multimodal VLM Launch Script (official apk llama-server + vlm_server)
# Usage: ./run_llama_vlm.sh <model.gguf> <mmproj-F16.gguf> [port]
set -eu

MODEL="${1:?Usage: $0 <model.gguf> <mmproj-F16.gguf> [port]}"
MMPROJ="${2:?Usage: $0 <model.gguf> <mmproj-F16.gguf> [port]}"
PORT="${3:-8080}"

llama-server \
  -m "$MODEL" \
  --mmproj "$MMPROJ" \
  --jinja -c 8192 -t 4 -np 1 \
  --image-max-tokens 256 \
  --host 127.0.0.1 --port "$PORT" &
SERVER_PID=$!

trap 'kill "$SERVER_PID" 2>/dev/null || true' EXIT INT TERM
exec vlm_server --server "127.0.0.1:${PORT}" --max-dim 512
