# Contract: Parallel-vs-Serial Parity Matrix

**Date**: 2026-11-23 | **Spec**: [../spec.md](../spec.md)

Extends the 017 parity matrix (batch-vs-single) with the worker-count
axis. Every check below runs at `workers == 1` and `workers == N`
(N > max level width and shard count, so excess-idle is covered) and
compares with `==` — no tolerances.

## Corpus axes (cross product where meaningful)

1. **Level shapes**: wide fan-in forests (width ≫ N), bus slices,
   narrow chains (all widths 1), mixed wide/narrow topologies.
2. **Gate kinds**: all 8 combinational ops; fan-in 1..8 mixed.
3. **Word axes** (from 017): input counts 1..7 (partial-word live),
   8, 9..12 (multi-batch + tail), one ≥31-input net (spot slices
   incl. large indices); tied inputs; ignored dangling (word 0);
   pull-terminated (up all-ones / down all-zero).
4. **Sequential fallthrough**: DFF/DLATCH/JK/T/SRLATCH present —
   zero/NQ convention under team dispatch.
5. **Shard shapes**: slice counts that are/aren't multiples of the
   shard size (tail shard live); batch-tail nets (`count % W != 0`).
6. **Refusal classes** (verdict parity, not words): shared nets
   with ≥2 attachments, live `kTbuf`, X/Z inputs, undersized
   scratch, output-size mismatch, out-of-range slice/shard,
   `workers == 0` — parallel and serial refuse identically.
7. **Degenerate**: empty netlist, single gate, no outputs, no
   inputs.

## Checks per corpus net

- [ ] Scalar agreement: `solve_parallel(N)` vs `solve` — every
  output `==`; repeat runs `==`.
- [ ] Word agreement: `eval_block_word_parallel(N)` vs
  `eval_block_word` on every slice — every word `==`.
- [ ] Batch agreement: `eval_block_words_parallel(N)` vs
  `eval_block_words` on every batch + single tail — every word `==`.
- [ ] Truth-stream agreement: sharded enumeration (N shard
  workers) vs serial stream — every row `==` in the same order,
  including tail shards and partial-word masks.
- [ ] Narrow-net non-regression: chain nets at N workers `==`
  serial (correctness) — wall time within noise (bench record).
- [ ] Repeat determinism: same parallel call twice — every
  value/word `==`.

## Evidence location

- New `tests/test_logic_parallel.cpp` (`wengine_test_assert`
  linked); corpus nets built with runtime-seeded opaque
  construction (bench-rule: no constant-foldable builds).
- `docs/benchmarks/logic-scale.md` gains the before/after
  wall-time record per the quickstart measurement section.
