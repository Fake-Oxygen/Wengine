# Quickstart: Validating Parallel Level Eval

**Date**: 2026-11-23 | **Spec**: [spec.md](spec.md) | **API**: [contracts/parallel-eval-api.md](contracts/parallel-eval-api.md) | **Parity**: [contracts/parity-matrix.md](contracts/parity-matrix.md)

## Prerequisites

- Baseline compiler (GCC 13.3), out-of-source builds only.
- Standard presets: `cmake -S . -B build -DBUILD_TESTS=ON
  -DBUILD_BENCHMARKS=ON` for tests; `cmake --preset bench` for
  measurement (Release `-O3 -DNDEBUG`, flags echoed at configure).
- System threads library (linked per the in-repo `Threads::Threads`
  precedent); the serial default never creates a thread.

## 1. Parity (correctness — runs everywhere)

```sh
cmake -S . -B build -DBUILD_TESTS=ON -DBUILD_BENCHMARKS=ON
cmake --build build
ctest --test-dir build --output-on-failure
./build/test_logic_parallel   # scalar/word/batch vs serial at 1 and N workers + shard-stream agreement + refusals
```

Expected: `test_logic_parallel: OK`, full suite green
(spec SC-001/SC-004). The corpus covers wide, narrow, mixed,
partial-word, tail-shard, sequential-fallthrough, refusal-class,
and degenerate nets; `workers == 0` refusal is asserted.

## 2. CLI end-to-end (truth bytes unchanged)

```sh
printf 'logic truth --help\nexit\n' | ./build/PhysicsSimApp
# compare truth output on a sample net default vs workers-enabled:
# bytes must be identical; only timing differs
```

Expected: default-invocation truth tables byte-identical to
pre-change output; workers-enabled stream row-for-row identical
to the serial stream (spec US3 + SC-005).

## 3. Measurement (the speedup claims)

```sh
cmake --preset bench
cmake --build build-bench
./build-bench/bench_logic [width depth words]   # level-parallel section (wide net) + shard-stream section, opaque inputs, checksums
```

Expected: on the pinned environment, (a) the wide-level net
shows lower wall time with workers enabled and (b) the
truth-scale net shows lower enumeration wall time with sharding,
each by the committed factor in `docs/benchmarks/logic-scale.md`;
narrow/chain nets stay within stated noise; no other sweep stage
regressed beyond noise (spec SC-002/SC-003/SC-006). Record
environment (compiler, echoed flags, host), worker counts,
repetitions, and variance beside the numbers — never edit the
baseline in place.

## References (no duplication)

- Entry shapes and error table: [contracts/parallel-eval-api.md](contracts/parallel-eval-api.md)
- Corpus axes and checks: [contracts/parity-matrix.md](contracts/parity-matrix.md)
- Design rationale (team, primitives, seam split, guards): [research.md](research.md)
