#!/usr/bin/env bash
set -euo pipefail

build=${1:?pass the Debug build directory}
reports="$build/Testing/Valgrind"
targets=(test_runner test_signal test_logic)
mkdir -p "$reports"
valgrind --version
failed=0
for target in "${targets[@]}"; do
  if ! timeout 180 valgrind --error-exitcode=1 --leak-check=full \
    --errors-for-leak-kinds=definite,indirect "$build/$target" 2>&1 | tee "$reports/$target.log"; then
    failed=1
  fi
done
exit "$failed"
