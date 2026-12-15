# Contract: GPU Parity Matrix

**Date**: 2026-11-24 | **Spec**: [../spec.md](../spec.md) | **Research**: [../research.md](../research.md)

Proven by `tests/test_logic_gpu.cpp` (plain-`assert`, prints
`test_logic_gpu: OK`, links `wengine_logic_gpu` +
`wengine_test_assert`). Every comparison is `==` on words/values —
never `near()`. The matrix runs twice: on a device-capable host
(device rows execute launches) and on a device-less build/host
(device rows assert the CPU-fallback verdicts) — green in both.

## Rows (each: corpus net × path A vs path B ⇒ expected)

| # | Corpus slice | A | B | Expected |
|---|---|---|---|---|
| P1 | all combinational gate kinds, mixed fan-in | bulk device path | CPU slices, same range | every output word `==` |
| P2 | tied inputs, ignored dangling pins, pulls | bulk device path | CPU slices | every word `==` (pull-idle identical) |
| P3 | partial-word input counts (< 6 block inputs) | bulk device path | CPU slices | every word `==`, don't-care lanes zero |
| P4 | slice count not a multiple of batch width (tail) | bulk device path | CPU slices | tail rows correct, ordered, unpadded |
| P5 | slice count just below / at / above cutoff | device policy | CPU reference | below ⇒ `answered = kCpu`; at/above ⇒ `==` words under either answer |
| P6 | sequential nets (DFF strand) | bulk device path | CPU slices | fallthrough zeros `==`; flop-aware order unchanged |
| P7 | large slice counts (multi-batch truth) | bulk device, ascending emission | serial truth stream | streamed rows `==` in order |
| P8 | 31+ block inputs (every slice accepted, large indices) | bulk device path | CPU slices | every word `==`; no truncation/wrap in which rows a word covers |
| P9 | empty / degenerate nets | bulk device path | CPU slices | verdicts and outputs `==` |
| R1 | shared net, multi-attachment (refusal class) | device policy | CPU guarded entry | identical loud refusal, before any transfer |
| R2 | live `kTbuf` net (refusal class) | device policy | CPU guarded entry | identical loud refusal, before any transfer |
| R3 | topology defect (cycle, dangling driver) | device policy | CPU compile | identical `kInvalidArgument`, before any transfer |
| R4 | undersized scratch / output-size mismatch / out-of-range lane | device policy | CPU entry | identical `kInvalidArgument`, before any transfer |
| D1 | repeated bulk evaluation, same net+inputs | device path run N | same run | bit-identical every time |
| D2 | scalar `solve` spot rows vs device words | sampled truth rows | scalar solve | agreement (row convention `(r>>j)&1`) |
| F1 | no capable device (stub build or device-less host) | device policy | CPU reference | `answered = kCpu` with `==` words, or loud standing refusal — never partial |
| F2 | failed launch / exhausted device memory (fault injection where the TU seam allows) | device policy | CPU reference | `answered = kCpu` with `==` words, or loud standing refusal — never partial |

## Coverage rules

- The corpus spans narrow chains, wide levels, and mixed topologies so level-width and depth extremes are both
  pinned (per-level launch shape must not leak into words).
- The full pre-feature logic suite (`test_logic*`, word-batch, parallel) passes unmodified beside this matrix.
- Device-specific rows (P1–P8, D1–D2) execute real launches only where a capable device exists; on device-less
  configurations the same rows assert F1 instead — the matrix is never silently skipped.
