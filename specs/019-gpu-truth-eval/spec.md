# Feature Specification: GPU Truth Eval (Opt-In Bulk Offload + CPU Fallback)

**Feature Branch**: `019-gpu-truth-eval`

**Created**: 2026-11-24

**Status**: Draft

**Input**: User description: "What: Optional GPU evaluator for bulk word-parallel truth eval with CPU fallback. Why: GPU fits the word-parallel shape at 1M-gate scale, but only as an opt-in after CPU paths are proven."

## User Scenarios & Testing *(mandatory)*

### User Story 1 - Bulk truth evaluation offloads with identical tables (Priority: P1)

A developer evaluates truth for a large combinational net — many gates, many 64-row word slices (up to 1M-gate scale) — through the bit-parallel word evaluator (the `truth` verb path, the word benchmark, and every internal caller that loops over slices). Today every slice is computed on the CPU path (scalar-word, data-parallel, and level-parallel walks proven by the preceding features). After this feature, the developer can opt in to bulk device evaluation: a large batch of independent 64-row slices is transferred once, evaluated together on the device in topological level order, and transferred back, with the streamed table reading exactly as before — only the wall time changes. Every output word is bit-identical to the CPU path on the same net and slices.

**Why this priority**: The task's Why names exactly this shape — word-parallel bulk work at 1M-gate scale is what a device fits, and table identity is what makes the offload safe. Everything else in this spec is a constraint on this story.

**Independent Test**: Can be fully tested by evaluating a corpus of nets (all combinational gate kinds, mixed fan-in, tied inputs, partial-word input counts, sequential fallthrough nets, tail-batch slice counts, large slice-count nets) slice by slice on the CPU path and in bulk on the device path and asserting every emitted word matches bit-exactly — plus one benchmark run showing reduced wall time on a bulk-scale net. Delivers value alone: faster bulk truth.

**Acceptance Scenarios**:

1. **Given** any net from the corpus evaluated over all of its slices on the CPU path, **When** the same net and slices are evaluated through the opt-in bulk device path, **Then** every output word is bit-identical (same rows, same lanes, same order, same masking).
2. **Given** a bulk-scale net (large gate count with a large slice count), **When** timed on the pinned environment with the device path enabled, **Then** wall time is lower than the CPU-path run by a stated, committed factor, with before/after numbers recorded.
3. **Given** repeated bulk device evaluation of the same net and inputs, **When** re-run any number of times, **Then** outputs are bit-identical every time (determinism contract intact).
4. **Given** a net whose slice count is not a multiple of the bulk batch width (tail batch), **When** evaluated through the device path, **Then** tail rows are correct, complete, and in order — never dropped, duplicated, reordered, or padded into the outputs.

---

### User Story 2 - CPU path stays the default and the reference (Priority: P1)

A developer who never opts in — or who builds/runs where no device is available — sees exactly today's behavior: the scalar solve, the single-slice word evaluator, the data-parallel evaluator, the level-parallel evaluator, and the sharded truth stream all run on the CPU with identical words, verdicts, ordering, masking, and loud-error vocabulary. No new required dependency, no build break on the baseline compiler, no new switch the user must learn to get correct results, and no behavior change for sequential nets, four-value refusals, or degenerate nets. The CPU path is also the correctness reference the device path is checked against.

**Why this priority**: The task's Why conditions the device path on proven CPU paths — an offload that diverges or fails to build elsewhere is a regression, not an optimization. The opt-in default-off contract is what makes the first story safe, and sequencing (CPU proven first) is what makes it reviewable.

**Independent Test**: Can be fully tested by running the full truth corpus and every refusal/parity/round-trip case with the device path disabled (and on the baseline compiler/host without any device SDK) and asserting word-for-word agreement with the device-enabled build — delivering portable correctness with no benchmark story involved.

**Acceptance Scenarios**:

1. **Given** the default configuration (device path not opted in), **When** the truth corpus is evaluated, **Then** every word matches the device-path run exactly.
2. **Given** the baseline compiler and default build presets without any device SDK, **When** the project configures and builds, **Then** the build succeeds with zero new warnings and no new required dependency.
3. **Given** a host where no capable device exists, **When** evaluation is requested with the device path asked for, **Then** the request either runs correctly on the CPU path or fails loudly with the standing failure vocabulary — never a partial table, never silently different words.

---

### User Story 3 - Device unavailability and small work fall back loudly and safely (Priority: P1)

A developer requests the device path on a machine without a capable device, with an unsuitable net (four-value content, sequential fallthrough inputs, topology defects, undersized scratch), or for work too small to amortize transfer cost. The request never produces a wrong or partial table: unsupported configurations fall back to the CPU path or refuse loudly through the standing failure vocabulary, and small batches stay on the CPU path when transfer would cost more than it saves. The caller can always tell which path answered.

**Why this priority**: Bulk offload adds two new failure modes the CPU path never had — missing device and transfer/launch failure — plus one performance trap (offloading work too small to win). A loud, observable fallback rule keeps all three from becoming silent wrong answers or silent slowdowns.

**Independent Test**: Can be fully tested by requesting the device path (a) on a device-less build/host, (b) for each refusal-class net, and (c) for small slice counts, and asserting each case either returns CPU-identical words marked as CPU-answered or refuses loudly — never a partial or divergent table.

**Acceptance Scenarios**:

1. **Given** a build or host with no capable device, **When** bulk evaluation is requested with the device path asked for, **Then** the call returns CPU-identical words via the CPU path (and reports that it did) or refuses loudly — never a partial table.
2. **Given** a net carrying four-value content, sequential fallthrough, or a topology defect, **When** bulk device evaluation is requested, **Then** the standing loud refusal at the guarded entries fires before any transfer or device work, through the same failure vocabulary as the CPU path.
3. **Given** a slice count below the documented bulk cutoff, **When** bulk evaluation is requested with the device path asked for, **Then** the work runs on the CPU path with identical words (transfer cost never paid for no win), and the answering path is observable by the caller.

---

### User Story 4 - The win is measured at bulk scale and nothing else regresses (Priority: P2)

The speedup claim is evidenced, not asserted. The committed benchmark record gains before/after wall-time numbers for bulk device evaluation on a 1M-gate-scale net (warmup separated, transfer cost included, checksummed outputs, opaque inputs, per-size footprint), and the full baseline sweep shows no other stage regressed beyond measurement noise. CPU-path numbers are re-recorded beside the device numbers so the fallback baseline stays visible.

**Why this priority**: The project's performance rule admits only measured optimization; without committed evidence — transfer included — this feature is indistinguishable from appearance-based tuning.

**Independent Test**: Can be fully tested by running the shipped benchmark entries before and after and reading the committed record: the bulk-evaluation curve moved, every other stage stayed within noise. Delivers value alone: the evidence trail.

**Acceptance Scenarios**:

1. **Given** the shipped bulk-evaluation benchmark on a 1M-gate-scale net, **When** run on the pinned environment before (CPU path) and after (device path enabled), **Then** both numbers are committed beside the baseline with environment, device identity, repetition, and variance stated, transfer cost included in the device number.
2. **Given** the full baseline sweep re-run after the change, **When** stage costs are compared, **Then** no stage other than bulk evaluation regressed beyond measurement noise.
3. **Given** any timed device run, **When** measured, **Then** inputs stay opaque and outputs stay checksummed, so no measured cost is constant-folded away.

---

### Edge Cases

- What happens on a **partial final word** (fewer than 6 block inputs)? Don't-care lanes above the row count are zero-masked on outputs exactly as today; device lanes never computed are masked the same way — never leaked into outputs.
- What happens when the **slice count is not a multiple of the bulk batch width**? Tail slices evaluate correctly through masking or the CPU path — never dropped, duplicated, reordered, or padded.
- What happens with **very large slice indices** (nets with 31+ block inputs where every slice is accepted)? Slice/batch index arithmetic stays exact on host and device; no truncation or wrap changes which rows a word covers.
- What happens when **four-value content reaches the evaluator** (shared marks with multiple attachments, buffer gates, X/Z drivers)? The standing loud refusal at the guarded entries fires before any transfer or device launch; the device never observes X/Z and never silently folds a four-value net into 1-bit lanes.
- What happens with **sequential gates in the level order**? They keep the standing fallthrough (zero contribution); the device path must not invent values for state elements, and flop-aware ordering is unchanged.
- What happens with **undersized scratch, mismatched outputs, or out-of-range slices**? Loud refusal before any transfer, through the standing failure vocabulary — no transfer starts on a partial buffer.
- What happens on an **empty or degenerate net** (no gates, no inputs, no outputs)? Verdicts and outputs match the CPU path exactly under either path selection.
- What happens when **the device is unavailable, the launch fails, or device memory is exhausted**? Loud refusal or automatic CPU-path completion with identical words through the standing vocabulary — never a partial table and never a silent semantic change.
- What happens when **evaluation is interleaved with netlist mutation**? Topology recompiles when dirty before any bulk work, exactly as today; no device work reads a stale level order, and no in-flight bulk result outlives a mutation.
- What happens for **small slice counts below the bulk cutoff**? The CPU path answers with identical words; transfer is never paid for no win, and the answering path is observable.
- What happens on **a different host or device than the pinned environment**? The committed numbers belong to the pinned environment; other hosts re-run the shipped entries and record beside, never edit in place.

## Requirements *(mandatory)*

### Functional Requirements

- **FR-001**: The evaluator MUST be able to evaluate a large batch of independent 64-row slices together through an opt-in device path in one bulk operation, traversing compiled levels in topological order, so one bulk pass produces the whole batch's outputs.
- **FR-002**: Every output word from the device path MUST be bit-identical to the CPU reference path on the same net and slices: same row convention (input `j` from bit `(r>>j)&1`), same lane convention (lane `b` holds row `w*64+b`), same output order, same partial-word masking.
- **FR-003**: Device evaluation MUST be opt-in with the CPU walk as the default: callers that do not request the device path get exactly today's CPU behavior with no code or configuration change, and CPU paths MUST be proven (parity corpus green) before device-path claims are accepted.
- **FR-004**: When the device path is requested but unavailable (no capable device, unsupported build, launch/transfer failure, device memory exhaustion), the call MUST either complete on the CPU path with identical words or refuse loudly through the standing failure vocabulary — never a partial table, never silently different words — and the answering path MUST be observable by the caller.
- **FR-005**: Determinism MUST hold under either path: repeated bulk evaluation of the same net and inputs is bit-identical, level-commit order stays pinned to the standing slot-order convention, and slice emission order stays pinned to ascending slice order regardless of internal device scheduling.
- **FR-006**: The standing guards MUST fire before any transfer or device work: four-value nets (shared marks with multiple attachments, buffer gates), X/Z content, sequential fallthrough, topology defects (dangling drivers, combinational cycles), undersized scratch, output-size mismatches, and out-of-range slices/batches behave exactly as today through the same failure vocabulary.
- **FR-007**: Steady-state CPU evaluation MUST remain allocation-free and exception-free; device-path steady state MUST NOT throw across the engine boundary (failures surface as sticky status through the standing vocabulary); scratch stays caller-owned with the standing size conventions; transfer/setup costs stay outside the per-gate/per-slice CPU steady state.
- **FR-008**: Existing public entry points and their signatures MUST be preserved for CPU callers; no consumer outside the logic domain changes; the slice-loop shape stays available as the reference, and device selection is additive (opt-in control only, default preserves today's invocations).
- **FR-009**: Slice and batch index arithmetic MUST stay exact for all supported input counts (including nets with 31+ block inputs where every slice is accepted) on host and device; no truncation or wrap may change which rows a word covers.
- **FR-010**: Partial-word masking and tail-batch handling MUST be unchanged: don't-care lanes above the row count are zero exactly as before, and slice counts that are not multiples of the bulk width evaluate tail rows correctly without drops, duplicates, reordering, or padding.
- **FR-011**: A documented bulk cutoff MUST route small work to the CPU path: slice counts below the cutoff run on the CPU with identical words even when the device path is requested, so transfer cost is never paid for no win.
- **FR-012**: The change MUST be measured at bulk scale: before/after wall-time numbers from the shipped benchmarks on the pinned environment for bulk device evaluation of a 1M-gate-scale net, transfer cost included, with warmup separated, checksummed outputs, opaque inputs, device identity stated, and per-size footprints; no other baseline stage regressed beyond noise.
- **FR-013**: A parity corpus MUST be added covering all combinational gate kinds, mixed fan-in, tied inputs, partial-word input counts, sequential fallthrough, refusal classes, tail batches, small-below-cutoff batches, and degenerate nets — asserting device-vs-CPU agreement on every slice plus scalar-vs-word agreement, on device-capable and device-less builds.
- **FR-014**: The build MUST gain no new required dependency and MUST stay warning-clean on the baseline compiler; device support is an optional build/runtime capability that degrades to the CPU path, never to a configure failure; device-less builds produce word-for-word identical truth output.

### Key Entities *(include if feature involves data)*

- **64-row word slice**: the unit of bit-parallel truth — word `w` covers rows `[w*64, w*64+63]`, lane `b` holds row `w*64+b`; the row/lane convention shared with scalar solve and the `truth` verb.
- **Bulk batch**: a large group of independent 64-row slices evaluated as one device offload unit; batches are independent (no cross-slice reads) and re-emitted in ascending slice order.
- **Bulk cutoff**: the documented minimum slice count at which device offload may run; smaller work stays on the CPU path even when the device path is requested.
- **CPU reference path**: the standing CPU evaluation (scalar-word, data-parallel, level-parallel walks); the correctness reference, the default, and the automatic fallback.
- **Device path**: the opt-in bulk evaluator for large batches; a pure speedup with identical words, available only where a capable device exists.
- **Path selection**: the explicit opt-in plus automatic fallback rule (unavailable device, unsuitable net, failed launch, below-cutoff work); speed-only, never semantic, and always observable.
- **Benchmark record**: the committed before/after bulk-evaluation wall-time numbers at 1M-gate scale with environment and device pinning, transfer included, variance policy, and footprint.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: Every slice of every net in the committed corpus evaluates bit-identically through the CPU path and the device path, and against the scalar solve — including bulk, partial-word, tail-batch, below-cutoff, and degenerate cases, on device-capable and device-less builds.
- **SC-002**: On the pinned environment, the shipped bulk-evaluation benchmark on a 1M-gate-scale net reports lower wall time with the device path enabled than the CPU-path run by a stated, committed factor, transfer cost included, reproducible from the committed record.
- **SC-003**: The full pre-feature logic test suite passes unmodified, and every refusal, parity, and round-trip case in the corpus produces identical verdicts and outputs under either path selection.
- **SC-004**: A build without device support produces word-for-word identical truth output to the device-enabled build on the whole corpus, and the default build succeeds on the baseline compiler with no new required dependency and no new warnings; the streamed table order is identical in every configuration.
- **SC-005**: Every device-unavailable, launch-failure, and below-cutoff case in the corpus either returns CPU-identical words marked as CPU-answered or refuses loudly — zero partial or divergent tables across the corpus.
- **SC-006**: The full baseline sweep re-run shows no stage other than bulk evaluation regressed beyond the stated measurement noise, with per-size footprints reported.

## Assumptions

- The 015 scale-profiling baseline (word-evaluation benchmark, committed numbers, growth-ladder conventions), the 017 data-parallel word path, and the 018 level-parallel/sharded paths exist and are the before-record and substrate this feature builds on; CPU-path parity MUST be green before device-path numbers are claimed. This feature changes only where independent slices are computed, not gate truth or row/lane conventions.
- The word evaluator's row/lane conventions, input-column derivation, output ordering, partial-word masking, and loud-error vocabulary are frozen by the standing contracts; host/device scheduling and transfer batching affect only speed and wall time.
- The exact device API, kernel launch shape, batch-width choice, bulk-cutoff value, transfer strategy, and compile-time vs run-time dispatch mechanism are planning decisions; this spec contracts only the observable guarantees (opt-in, identical words/tables/order, observable loud fallback, no new required dependency).
- The compiled level order (Kahn slot-order, flop-aware levels, cached adjacency from 016) is consumed as found; this feature must neither assume nor break topology-cache or cache-invalidation invariants, and recompiles when dirty exactly as today.
- No CLI, GUI, TUI, wire-format, or serialization surface changes except additive opt-in device controls whose defaults preserve today's invocations byte-for-byte; `Snapshot` does not grow for device needs.
- Benchmarks keep opaque, non-constant-foldable inputs and checksummed outputs per the standing bench rules; benchmarks never link the assertion policy.
- Device-side work performs no application I/O and surfaces failures as status through the standing vocabulary, never as exceptions across the engine boundary; device memory pressure is a loud counted refusal, never a silent truncation.
