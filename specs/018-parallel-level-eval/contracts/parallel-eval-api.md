# Contract: Parallel Evaluation API

**Date**: 2026-11-23 | **Spec**: [../spec.md](../spec.md) | **Research**: [../research.md](../research.md)

Engine-internal header contract (no wire/serialization surface).
All items live in `wengine::logic` unless noted. Existing entries
are frozen; everything below is additive.

## 1. Level ranges (`topo.hpp`, pure helper)

```cpp
/** @brief Cut the compiled order into per-level [begin,end) ranges.
 *
 * Pure over the compiled order: one linear scan cutting at
 * topo_level changes. Ranges are contiguous, non-overlapping, in
 * ascending level order, and tile the whole order. Empty net yields
 * zero ranges.
 */
struct LevelRange { std::size_t begin; std::size_t end; };
// Helper fills caller-provided storage with one entry per level;
// returns the range count (or the needed count when storage is short,
// following the standing scratch-size reporting style).
```

- Validation: must run after successful `topo::compile`; level
  values read from `topo_level` for live slots in `topo_order`.
- Unit-tested standalone: empty / single-gate / chain /
  wide-level / mixed nets; widths sum to compiled count.

## 2. Parallel evaluator twins (`eval.hpp`, additive)

```cpp
/** @brief Scalar solve sharing independent gates of each level across workers.
 * Guards + validation identical to solve(), run single-threaded first;
 * levels strictly ordered with a per-level join; workers == 1 runs the
 * frozen serial body; workers == 0 fails loudly. Bit-identical to solve().
 */
/[[nodiscard]] inline core::Status solve_parallel(Netlist &nl, ...inputs/outputs/diag...,
                                                  std::uint32_t workers);

/** @brief Single-slice word eval with level-parallel gate sharing. Bit-identical
 * per slice to eval_block_word under any worker count. Same scratch/output
 * size rules, same range rule, same TBUF/sequential arms per worker. */
/[[nodiscard]] inline core::Status eval_block_word_parallel(Netlist &nl, std::uint64_t word_index,
    std::span<std::uint64_t> gate_scratch, std::span<std::uint64_t> block_outputs,
    std::uint32_t workers);

/** @brief Batched word eval with level-parallel gate sharing. Bit-identical per
 * lane to eval_block_words under any worker count. Same size/range rules. */
/[[nodiscard]] inline core::Status eval_block_words_parallel(Netlist &nl, std::uint64_t word_base,
    std::span<std::uint64_t> gate_scratch, std::span<std::uint64_t> block_outputs,
    std::uint32_t workers);
```

Pool-backed convenience overloads mirror the serial pair only if
they follow the `ws_*` amortized-growth precedent (never
serialized, excluded from `operator==`); otherwise callers use
the span overloads.

## 3. Shard driver (loop edge: `common.cpp` truth loops + bench)

- Shards tile the requested slice/batch range exactly once (tail
  shard possibly short); each shard evaluates with private
  caller-owned scratch via the (serial or parallel) evaluator
  entries; emission stays in the existing serial ascending-order
  code — the streaming bytes are unchanged.
- Opt-in worker control on the truth path defaults to serial;
  the default invocation is byte-identical to today.
- Guards (`shared_word_blocked`, `has_buffer_gates`) run once
  before any shard spawns.

## 4. Untouched (contract frozen)

- `solve`, `eval_block_word`, `eval_block_words`,
  `apply_gate_words`, `resolve_word`, `resolve_word_lane`,
  `input_column_word`, `bit_words_for_inputs`,
  `block_input_count`/`block_output_count`, guard predicates.
- `Netlist` persisted fields, `operator==`, checkpoint format,
  workspace conventions.
- Caller-visible CLI behavior of `solve`/`truth` (bytes
  unchanged); optimizer equivalence checks stay on the frozen
  entries.

## 5. Error contract

| Condition | Result |
|---|---|
| `workers == 0` | `kInvalidArgument`, before any work |
| `gate_scratch` / `block_outputs` size mismatch | `kInvalidArgument`, single-threaded, before team spawn |
| any slice/shard out of range (`n_inputs < 31` rule) | `kInvalidArgument`, before team spawn |
| topology defect (cycle, dangling) | `kInvalidArgument` via `topo::compile`, before team spawn |
| live `kTbuf` / multi-attachment shared net via guarded entries | refused before entry (standing) |
| worker-side failure mid-walk (defensive) | captured, re-reported as standing `Status` after join — never thrown, never partial |
| absurd worker count (huge N) | valid, excess workers idle — outputs unchanged (no silent truncation) |
