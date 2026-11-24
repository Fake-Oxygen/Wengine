# Data Model: Parallel Level Eval

**Date**: 2026-11-23 | **Spec**: [spec.md](spec.md) | **Research**: [research.md](research.md)

No persisted state changes. All entities below are transient
(execution policy, derived level ranges, caller-owned scratch) or
derived pool workspace. Serialization bounds, checkpoint format,
`Netlist` equality, and the compiled-topology cache contract are
untouched.

## Entities

### 1. Topological level (standing — unchanged)

- **What**: gates at equal compiled depth (`topo_level`, 0 for
  sources and sequential roots under the flop-aware filter).
- **Invariant**: same-level gates share no combinational data edge
  (level = 1 + max driver level), so they may evaluate in any
  order — including concurrently — once all prior levels joined.
- **Unchanged**: Kahn slot-order compile, flop-aware cycle
  rejection, dirty-flag recompile, cached adjacency (016).

### 2. Level range (new, derived, pure)

- **What**: half-open cuts `[begin, end)` over the compiled
  `topo_order` at `topo_level` changes — one range per level, in
  ascending level order, covering every compiled gate exactly once.
- **Fields**: `begin: std::size_t` (index into `topo_order`),
  `end: std::size_t`; derived by a pure helper from
  (`topo_order`, `topo_level`) after `topo::compile`.
- **Validation**: empty net ⇒ zero ranges; single-gate net ⇒ one
  range of width 1; ranges are contiguous and non-overlapping;
  widths sum to the compiled gate count.
- **Relationships**: the unit of team dispatch — each range is
  statically chunked across workers in slot order (chunk `c`
  covers a contiguous sub-slice; chunks tile the range).

### 3. Worker count (new, execution policy — not stored)

- **What**: explicit per-call opt-in degree of shared-memory
  parallelism (`std::uint32_t` parameter on the new entries only).
- **Validation**: `0` ⇒ loud `kInvalidArgument` before any work;
  `1` ⇒ the serial walk (bit-identical by construction);
  `N > 1` ⇒ team path; `N` larger than a level width or shard
  count ⇒ excess workers idle, outputs unchanged.
- **Lifecycle**: call-scoped only — never stored in `Netlist`,
  never serialized, no globals, no `RunConfig` field.
- **State transitions**: none (pure policy value).

### 4. Word slice / batch (standing — unchanged, from 017)

- **What**: 64-row slice (`word_index`, lane `b` = row
  `w*64+b`); batch of `W = kWordBatchWidth = 4` consecutive
  slices (`word_base`) per traversal.
- **Validation**: standing `n_inputs < 31` range rule per lane,
  per-word partial masking, exact-size scratch/output formulas.

### 5. Shard (new, loop-edge grouping — not stored)

- **What**: a disjoint group of consecutive slices/batches
  evaluated as one unit of truth-parallel work. Shard `k`
  covers slices `[k*S, k*S+S)` (tail shard possibly short).
- **Validation**: shards tile the requested slice range exactly
  once — no overlap, no gaps; tail shards evaluate through the
  same masking as the serial tail; out-of-range shards refuse
  loudly under the standing rule.
- **Ordering**: emission strictly ascending by shard (then slice)
  through the existing serial emission code — order pinned by
  construction, never by thread timing.
- **Scratch**: private caller-owned spans per shard (same size
  formulas as the serial loops); no scratch shared between
  shards.

### 6. Parallel gate scratch / outputs (caller-owned, same formulas)

- **What**: same spans as the serial twins (`gate_scratch >=
  slot_count [* W]`, `block_outputs == block_output_count [*
  W]`); within one level each slot is written by exactly one
  worker and read by later levels only after the join.
- **Validation**: size checks run single-threaded before team
  spawn (standing `kInvalidArgument` vocabulary).

### 7. Serial reference path (behavioral, frozen)

- **What**: the untouched `solve` / `eval_block_word` /
  `eval_block_words` bodies — the correctness reference and the
  automatic default when workers are not requested.
- **Invariant**: parallel-vs-serial agreement is `==` on every
  word and value (no tolerance); the parity matrix
  (contracts/parity-matrix.md) proves it.

## What this feature does NOT model

- No new gate semantics (gate bodies reused verbatim per worker).
- No new failure codes (standing `kInvalidArgument` vocabulary;
  worker-side failures re-reported as the same `Status`).
- No thread handles in the pool, no checkpoint/workspace-format
  change, no CLI surface beyond additive opt-in worker controls
  whose defaults preserve today's invocations byte-for-byte.
