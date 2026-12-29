# Benchmarks

The [Pages benchmark report](https://gitlab-pages.homelab.lan/simulators/wengine/benchmarks/)
shows CI results against the local PC baseline. This catalog explains what each
benchmark measures and how to reproduce it.

## Run locally

```sh
cmake --preset bench
cmake --build build-bench -j$(nproc)
./build-bench/bench_ohm 1000000
```

The catalog entries show which arguments change the workload and which units
to compare. Absolute timings depend on the machine and build.

## Benchmark catalog

- [Solver benchmarks](solvers.md): `bench_ohm`, `bench_s0`, `bench_i2c`,
  `bench_projectile`.
- [Transport and signal benchmarks](transport-signal.md): `bench_link`,
  `bench_link_sockets`, `bench_sample_block`, `bench_tcp_worker`,
  `bench_signal`, `bench_signal_scale`, `bench_snapshot`.
- [Logic benchmarks](logic.md): `bench_logic`, `bench_logic_yaml`.
- [Logic scale baseline](logic-scale.md): `bench_logic_scale` (committed
  pinned-environment numbers with their own reproduction terms).

## Measurement conventions

- Every benchmark uses opaque inputs and keeps its result observable so the
  compiler cannot discard the timed work. Follow the **Pitfalls** guidance in
  the catalog when adding a benchmark.
- Benchmarks do not link `wengine_test_assert`. The `bench` preset uses the GCC
  Release defaults, `-O3 -DNDEBUG`, so test assertions do not affect timing.

## Refresh the Pages baseline

- Use the reference PC, a clean checkout of the revision to measure, and fresh
  build and output directories. Keep other CPU- and I/O-intensive work idle. The
  report identifies the source commit separately from the commit adding the CSVs.

```sh
cmake --preset bench -B out/bench-reference-build -DBUILD_ROS2=OFF \
  -DBUILD_TUI=ON -DCMAKE_DISABLE_FIND_PACKAGE_hip=ON
cmake --build out/bench-reference-build --parallel
python3 tests/ci/benchmark_performance.py out/bench-reference-build out/bench-reference
```

- Check `out/bench-reference/machine.json` and one CSV per enabled benchmark.
  The collector records the workload arguments, flags, and three sequential
  observations per case. CSV `value` is the median; `samples` holds all three.
- Replace the contents of `benchmarks/baseline/` with the new
  `machine.json` and `bench_*.csv` files as one set. Keep the
  per-run logs in the capture directory. Review and commit the data together;
  document any intentional change to the reference PC or workload in that commit.

```{toctree}
:maxdepth: 1

solvers
transport-signal
logic
logic-scale
```
