#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 3 ]]; then
  echo "Usage: $0 PRESET BUILD_DIR OUTPUT_DIR" >&2
  exit 2
fi

preset=$1
build=$2
mkdir -p -- "$3"
output=$(cd -- "$3" && pwd)
rm -f -- "$output/junit.xml" "$output/retry-junit.xml"

failed=0
{
  ctest --preset "$preset" --show-only=json-v1 --no-tests=error |
    python3 tests/ci/check_required_tests.py "$build/required-ci-tests.txt"
} 2>&1 | tee "$output/inventory.log" || failed=1

ctest --preset "$preset" --no-tests=error -L '^ci-retry$' --repeat until-pass:2 --verbose \
  --output-junit "$output/retry-junit.xml" 2>&1 | tee "$output/retry-ctest.log" || failed=1
ctest --preset "$preset" --no-tests=error -LE '^ci-retry$' --output-on-failure \
  --output-junit "$output/junit.xml" 2>&1 | tee "$output/ctest.log" || failed=1

"$build/PhysicsSimApp" sim run --steps 100 --particles 1 2>&1 | tee "$output/smoke.log" || failed=1
grep -q 'steps: 100' "$output/smoke.log" || failed=1
printf 'ohm 12V 3A\nexit\n' | "$build/PhysicsSimApp" 2>&1 | tee "$output/repl.log" || failed=1
grep -q 'R = 4' "$output/repl.log" || failed=1
exit "$failed"
