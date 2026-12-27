#!/usr/bin/env bash
set -euo pipefail

build=${1:-out/ci-coverage-build}
artifacts=${2:-out/ci-coverage}
mkdir -p "$artifacts"
artifacts=$(realpath "$artifacts")

g++ --version
gcov="$(g++ -print-prog-name=gcov)"
"$gcov" --version
lcov --version
cmake --preset dev -B "$build" \
  -DBUILD_BENCHMARKS=OFF -DBUILD_ROS2=OFF -DBUILD_TUI=ON \
  -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
  -DCMAKE_C_FLAGS=--coverage -DCMAKE_CXX_FLAGS=--coverage \
  -DCMAKE_EXE_LINKER_FLAGS=--coverage -DCMAKE_SHARED_LINKER_FLAGS=--coverage \
  -DCMAKE_MODULE_LINKER_FLAGS=--coverage \
  2>&1 | tee "$artifacts/configure.log"

cp "$build/compile_commands.json" "$artifacts/"
for target in PhysicsSimApp test_runner; do
  grep -E '^CXX_FLAGS = .*--coverage([[:space:]]|$)' "$build/CMakeFiles/$target.dir/flags.make"
  grep -E -- '(^|[[:space:]])--coverage([[:space:]]|$)' "$build/CMakeFiles/$target.dir/link.txt"
done | tee "$artifacts/coverage-flags.log"

cmake --build "$build" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}" 2>&1 | tee "$artifacts/build.log"
lcov --directory "$build" --zerocounters
ctest --test-dir "$build" --no-tests=error --output-on-failure --output-junit "$artifacts/junit.xml" \
  2>&1 | tee "$artifacts/ctest.log"

sources=(--include "$PWD/include/wengine/*" --include "$PWD/src/*" --include "$PWD/apps/*"
         --include "$PWD/examples/*")
{
  lcov --gcov-tool "$gcov" --capture --initial --directory "$build" "${sources[@]}" \
    --output-file "$build/coverage-baseline.info"
  lcov --gcov-tool "$gcov" --capture --directory "$build" "${sources[@]}" --output-file "$build/coverage-run.info"
  lcov --add-tracefile "$build/coverage-baseline.info" --add-tracefile "$build/coverage-run.info" \
    --output-file "$artifacts/coverage.info"
  grep -Eq '^DA:[0-9]+,[1-9][0-9]*(,|$)' "$artifacts/coverage.info"
  genhtml "$artifacts/coverage.info" --prefix "$PWD" --output-directory "$artifacts/html"
  test -s "$artifacts/html/index.html"
} 2>&1 | tee "$artifacts/report.log"
