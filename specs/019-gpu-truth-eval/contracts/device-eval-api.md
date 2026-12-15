# Contract: Device Evaluation API

**Date**: 2026-11-24 | **Spec**: [../spec.md](../spec.md) | **Research**: [../research.md](../research.md)

Engine-internal header contract (no wire/serialization surface).
All items live in `wengine::logic` unless noted. Existing entries
are frozen; everything below is additive. The new headers
`logic/gpu_eval.hpp` (vocabulary) and `logic/gpu_backend.hpp`
(backend seam) are hardware-free: no `<hip/...>`, no I/O, no exceptions.
HIP specifics live in `src/logic/gpu_hip.cpp` only.

## 1. Device policy + answering-path verdict (`gpu_eval.hpp`)

```cpp
/** @brief Per-call opt-in for bulk device evaluation. Default answers on the CPU. */
enum class DevicePolicy : std::uint8_t { kCpu = 0, kDeviceMayAnswer = 1 };

/** @brief Which path answered a bulk call. Readable by the caller after every bulk entry. */
enum class DeviceAnswer : std::uint8_t { kCpu = 0, kDevice = 1 };

/** @brief Minimum slice count for a device launch; below it the CPU answers even under device policy. */
// Named constant seeded from measurement (research R5), pinned in the benchmark record.
```

- Validation: policy is a per-call value only — never stored in `Netlist`, never global, never serialized.
- The `truth` verb's additive opt-in flag maps onto `DevicePolicy`; its absence maps to `kCpu` (bytes unchanged).

## 2. Bulk evaluator entries (`gpu_eval.hpp` declares, seam dispatches, `src/logic/gpu_hip.cpp` executes)

```cpp
/** @brief Bulk word eval over [word_base, word_base+slice_count): device when opted in and viable.
 * Guards + validation identical to eval_block_words, run host-side single-threaded first (compile,
 * sizes, n_inputs<31 range rule per lane, four-value/topology refusals); below-cutoff or unavailable
 * device answers on the frozen CPU walk. Every output word bit-identical under either answer.
 * Reports the answering path; failures are the standing Status, never throws, never partial. */
/[[nodiscard]] core::Status eval_block_bulk(Netlist &nl, std::uint64_t word_base, std::uint64_t slice_count,
    std::span<std::uint64_t> gate_scratch, std::span<std::uint64_t> block_outputs,
    DevicePolicy policy, DeviceAnswer &answered);
```

- Scratch/output size formulas generalize the standing ones (`gate_scratch >= slot_count * slice_count`-family,
  `block_outputs == block_output_count * slice_count`); size checks run before any transfer.
- A pool-backed convenience overload mirrors the serial pair only if it follows the `ws_*` amortized-growth
  precedent (never serialized, excluded from `operator==`); otherwise callers use the span overload.
- Caller-owned device workspace (topology-image cache keyed to the topology epoch) travels as an explicit
  workspace value — never hidden global state, never a `Netlist` member.

## 3. Topology image layout (derived data, built host-side per epoch)

- Three flat arrays over the compiled level order: per-gate (`u8 kind`, `u8 n_inputs`); per-input `u32` source
  selector (wired ⇒ driver ordinal in level order; block input ⇒ `~ordinal`; pulled-terminated ⇒ idle constant);
  per-level `(begin, end)` cuts from the `topo::level_ranges` seam.
- `word_base` rides each launch as a `u64` kernel argument; input columns recompute procedurally on-device from the
  `input_column_word` spelling (no input-word transfer); partial-word masking runs host-side on readback.
- Rebuilt on dirty-flag recompile, re-uploaded only then; empty net ⇒ empty image with CPU-matching verdicts.

## 4. Untouched (contract frozen)

- `solve`, `eval_block_word`, `eval_block_words`, `apply_gate_words`, `resolve_word`, `resolve_word_lane`,
  `input_column_word`, `bit_words_for_inputs`, `block_input_count`/`block_output_count`, guard predicates
  (`shared_word_blocked`, `has_buffer_gates`), `topo::compile`/`level_ranges`, the 018 parallel twins.
- `Netlist` persisted fields, `operator==`, checkpoint format, workspace conventions, `Snapshot`.
- Caller-visible CLI behavior of `solve`/`truth` (bytes unchanged); optimizer equivalence checks stay on the
  frozen entries.

## 5. Error contract

| Condition | Result |
|---|---|
| policy `kCpu` | frozen CPU walk; `answered = kCpu` |
| `slice_count < cutoff` under device policy | CPU walk; `answered = kCpu`, identical words |
| no capable device / failed build, launch, or device memory | CPU walk (`answered = kCpu`) or loud standing `Status` — never partial |
| `gate_scratch` / `block_outputs` size mismatch | `kInvalidArgument`, host-side, before any transfer |
| any lane out of range (`n_inputs < 31` rule) | `kInvalidArgument`, host-side, before any transfer |
| topology defect (cycle, dangling) | `kInvalidArgument` via `topo::compile`, before any transfer |
| live `kTbuf` / multi-attachment shared net / X/Z via guarded entries | refused before entry (standing), device never observes X/Z |
| netlist mutated mid-batch | recompile-while-dirty before launch; no stale image ever launched |
| absurd policy value / huge slice count | loud `kInvalidArgument` (no silent truncation, no wrap) |
