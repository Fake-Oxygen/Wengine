#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
  echo "Usage: $0 BUILD_DIR" >&2
  exit 2
fi

build=$1
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_CLI=OFF -DBUILD_GUI=OFF -DBUILD_ROS2=OFF -DBUILD_TESTS=OFF -DBUILD_BENCHMARKS=OFF \
  -DCMAKE_HIP_ARCHITECTURES=gfx1030 -DGPU_TARGETS=gfx1030
python3 tests/ci/check_logic_gpu_backend.py "$build/compile_commands.json" hip
cmake --build "$build" --target wengine_logic_gpu --verbose
