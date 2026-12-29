# Benchmarks

The benchmark catalog: one entry per binary in `benchmarks/`, each naming
the measured path, why that path matters, how to run it, how to read its
output, and the pitfalls that make numbers lie. Measured numbers are
machine-dependent: use the interpretation fields to decide what to compare
(ns/iter across commits and configs), never treat absolute times as targets.
The [Pages benchmark report](https://gitlab-pages.homelab.lan/simulators/wengine/benchmarks/)
compares CI measurements against a checked-in reference from a local PC.

Build and run via the reproducible `bench` preset:

```sh
cmake --preset bench
cmake --build build-bench -j$(nproc)
./build-bench/bench_ohm 1000000
```

Every benchmark takes an optional count argument (iterations, steps, or
frames depending on the binary); the per-page entries document a
representative invocation each, all verified against the current tree.

Two rules hold for the whole suite. First, the constant-folding discipline:
a `constexpr` solver called only with literal arguments can be optimized
away before running and therefore measures nothing. Every benchmark defeats
this with opaque inputs — runtime-seeded xorshift vectors, `argc`-derived
seeds, or `volatile` guards — plus a checksum/`sink` accumulation behind an
`asm volatile` barrier so the timed loop cannot be discarded. When adding a
benchmark, copy that machinery; the per-page Pitfalls fields name the exact
mechanism each binary relies on. Second, the assertion policy: benchmarks
never link `wengine_test_assert`. Their `-O3 -DNDEBUG` behavior (GCC Release
defaults from the `bench` preset) is their own, so timing reflects shipped
optimization, not test instrumentation.

Pages:

- [Solver benchmarks](solvers.md): `bench_ohm`, `bench_s0`, `bench_i2c`,
  `bench_projectile`.
- [Transport and signal benchmarks](transport-signal.md): `bench_link`,
  `bench_link_sockets`, `bench_sample_block`, `bench_tcp_worker`,
  `bench_signal`, `bench_signal_scale`, `bench_snapshot`.
- [Logic benchmarks](logic.md): `bench_logic`, `bench_logic_yaml`.
- [Logic scale baseline](logic-scale.md): `bench_logic_scale` (committed
  pinned-environment numbers with their own reproduction terms).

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
