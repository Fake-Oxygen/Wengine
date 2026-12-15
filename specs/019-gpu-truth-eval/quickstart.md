# Quickstart: GPU Truth Eval

**Date**: 2026-11-24 | **Spec**: [spec.md](spec.md) | **Plan**: [plan.md](plan.md) |
**Research**: [research.md](research.md) | **API**: [contracts/device-eval-api.md](contracts/device-eval-api.md)

Validation guide for the opt-in bulk device path. Every step states
the expected observable outcome; implementation details belong to
`tasks.md` and the implementation phase, not here.

## Prerequisites

- Out-of-source build configured with tests on:
  `cmake -S . -B build -DBUILD_TESTS=ON -DBUILD_BENCHMARKS=ON`
- Baseline check green: `ctest --test-dir build --output-on-failure`
- Optional: the pinned RX 6800 visible to `rocminfo` (this repo's
  pinned device + ROCm version are recorded in `docs/benchmarks/logic-scale.md`).
  Nothing below requires one — device-less hosts run the same steps
  and assert the fallback verdicts.

## 1. Default behavior is unchanged (US2)

```sh
cmake --build build
./build/PhysicsSimApp logic truth --help      # no new required flag to learn
ctest --test-dir build -R 'logic' --output-on-failure
```

Expected: help output unchanged except one documented additive
opt-in flag; every `logic*` test passes with words identical to
before the feature.

## 2. Parity corpus (US1 + US3)

```sh
ctest --test-dir build -R 'logic_gpu' --output-on-failure
```

Expected: `test_logic_gpu: OK`. On a device-capable host the matrix
([parity-matrix.md](contracts/parity-matrix.md) rows P1–P9, D1–D2)
proves device-vs-CPU `==` on every word; on a device-less host the
same binary proves the fallback rows (F1) — CPU-identical words
marked CPU-answered or loud refusals, never partial tables.

## 3. Opt-in bulk run (US1)

```sh
./build/PhysicsSimApp logic truth <net> --device   # exact flag name per implementation
```

Expected: the streamed table is row-for-row identical to the
default (CPU) run; the answering path is observable (device vs
CPU). Small slice counts answer on the CPU even when requested
(bulk cutoff) with identical words.

## 4. Refusal parity (US3)

Request the device path for: a shared multi-attachment net, a live
`kTbuf` net, a cyclic/dangling net, and an undersized-scratch call.

Expected: each fails loudly with the standing failure vocabulary —
the same verdict the CPU path gives — before any transfer; no
partial output in any case.

## 5. Benchmark evidence (US4)

```sh
./build/bench_logic       # bulk section: CPU rows everywhere, device rows where capable
./build/bench_logic_scale # 1M-gate bulk point incl. transfer, warmup separated, checksummed
```

Expected: committed before/after numbers in
`docs/benchmarks/logic-scale.md` show the device path faster than
the CPU baseline at bulk scale (transfer included) by the stated
factor, with environment + device pinning; the full sweep re-run
shows no other stage regressed beyond noise. Device-less hosts
record CPU rows only.

## Links

- Entities and lifecycle: [data-model.md](data-model.md)
- Entry/error contract: [contracts/device-eval-api.md](contracts/device-eval-api.md)
- Full row matrix: [contracts/parity-matrix.md](contracts/parity-matrix.md)
- Decisions (backend, kernel, cutoff, measurement): [research.md](research.md)
