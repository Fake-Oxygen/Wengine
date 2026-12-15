# Data Model: GPU Truth Eval

**Date**: 2026-11-24 | **Spec**: [spec.md](spec.md) | **Research**: [research.md](research.md)

No persisted state changes. All entities below are transient (execution policy, derived device image, caller-owned
workspace) or derived pool state. Serialization bounds, checkpoint format, `Netlist` fields and equality, the
compiled-topology cache contract, and `Snapshot` are untouched.

## Entities

### 1. Word slice / bulk batch (standing 64-row unit, new batch grouping)

- **What**: 64-row slice (`word_index`, lane `b` = row `w*64+b`); a bulk batch is a large run of consecutive slices
  (`word_base`, `slice_count`) evaluated as one device offload unit. Batches tile the requested truth range exactly
  once; a tail batch may be short.
- **Validation**: standing `n_inputs < 31` range rule applied to every lane in the batch; per-word partial masking
  with the standing spelling on host-side readback; out-of-range lanes refuse loudly before any transfer.
- **Relationships**: the unit of transfer amortization — one topology upload serves the whole batch; outputs return in
  ascending slice order through the existing serial emission code.

### 2. Device policy (new, execution policy — not stored)

- **What**: explicit per-call opt-in value on the new bulk entries: CPU-only (default, today's behavior) vs
  device-may-answer. Never a global, never a `Netlist` field, never a `RunConfig` field, never serialized.
- **Validation**: CPU policy ⇒ frozen serial walk, no device touched; device policy with an unsuitable net ⇒
  standing refusal before transfer; device policy with too-small work ⇒ CPU path (cutoff, entity 3).
- **Lifecycle**: call-scoped only. State transitions: none (pure policy value).

### 3. Bulk cutoff (new, documented threshold — not stored per call)

- **What**: minimum slice count at which a device launch may run; below it the CPU path answers even under device
  policy. A named constant seeded from measurement (research R5/R7) and pinned in the benchmark record.
- **Validation**: `slice_count < cutoff` ⇒ CPU-answered verdict with identical words; cutoff crossings are parity-test
  rows (just below / exactly at / just above).
- **Relationships**: guards the transfer amortization claim — transfer is never paid for no win.

### 4. Device topology image (new, derived, cached in caller-owned workspace)

- **What**: three flat arrays over the compiled level order — per-gate kind + input count, per-input source selector
  (wired ⇒ driver ordinal; block input ⇒ `~ordinal`; pulled-terminated ⇒ idle constant), per-level `(begin, end)`
  cuts — plus the `word_base` launch argument. Rebuilt when the topology epoch changes (dirty-flag recompile),
  re-uploaded only then; repeated batches on an unmutated netlist skip re-upload.
- **Fields**: `u8 kind`, `u8 n_inputs` per gate; `u32` source selector per input (ordinals exact: live gates ≤ 2²⁰);
  `u64 word_base` per launch; per-level cuts from the `topo::level_ranges` seam.
- **Validation**: built only after successful `topo::compile` and after all host-side guards pass; empty net ⇒ empty
  image (verdicts match the CPU path); sizes bounded by `slot_count`, never `kMaxGates` scans beyond live gates.
- **Lifecycle**: caller-owned workspace (setup may allocate; steady-state launches do not); never serialized, never
  in `Netlist` equality, never in checkpoints.

### 5. Answering-path verdict (new, observable result — not stored)

- **What**: the value the caller reads after a bulk call: CPU-answered (default policy, below-cutoff, or fallback),
  device-answered (bulk ran on the device), or loud refusal (standing `Status`). Makes path selection observable
  instead of a log message.
- **Validation**: device-answered ⇒ every word `==` the CPU reference on the same batch; CPU-answered ⇒ bit-identical
  by construction (the frozen walk ran); refusal ⇒ no partial outputs, standing failure code.
- **State transitions**: none (result value, not state).

### 6. Device availability (new, runtime property — not configured)

- **What**: whether a capable device exists *right now*: ROCm-present build + HIP device query +
  kernel-launch success. Any link in that chain failing ⇒ unavailable.
- **Validation**: unavailable + device policy ⇒ CPU-answered identical words or loud refusal (never partial, never
  silently different); device-less builds and device-less hosts run the full parity corpus green via this rule.
- **Relationships**: the only place the optional capability surfaces — no build matrix fork, no required SDK.

### 7. Serial reference path (behavioral, frozen)

- **What**: the untouched `solve` / `eval_block_word` / `eval_block_words` / parallel twins — the correctness
  reference and the automatic default and fallback.
- **Invariant**: device-vs-CPU agreement is `==` on every word and value (no tolerance); the parity matrix
  (contracts/parity-matrix.md) proves it.

## What this feature does NOT model

- No new gate semantics (kernel truth is the `apply_gate_words` spelling compiled to HIP, one vetted source).
- No new failure codes (standing `kInvalidArgument`/`kInternal` vocabulary; device-side failures re-reported as the
  same `Status`, never thrown, never partial).
- No device handles in the pool or `Netlist`, no checkpoint/workspace-format change, no CLI surface beyond an
  additive opt-in flag whose default preserves today's invocations byte-for-byte, no `Snapshot` growth.
