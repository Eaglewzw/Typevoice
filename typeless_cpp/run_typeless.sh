#!/usr/bin/env bash
set -euo pipefail

ROOT="/home/verser/Python/Qwen3-ASR"
BIN="$ROOT/typeless_cpp/build/qwen_typeless"

if [ ! -x "$BIN" ]; then
  echo "[QwenTypeless] Binary not found, building pure C++/CUDA target..."
  cmake -S "$ROOT/typeless_cpp" -B "$ROOT/typeless_cpp/build" -DCMAKE_BUILD_TYPE=Release
  cmake --build "$ROOT/typeless_cpp/build" -j"$(nproc)"
fi

exec "$BIN" "$@"
