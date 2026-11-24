# Feature Specification: Parallel Level Eval (Shared-Memory Threads + Truth Sharding)

**Feature Branch**: `018-parallel-level-eval`

**Created**: 2026-11-23

**Status**: Draft

**Input**: User description: "Shared-memory parallel eval across independent gates in the same topological level. Wide levels expose task parallelism SIMD cannot; opt-in threads keep determinism by joining per level. Parallel truth-table streaming over independent 64-row word shards. Full-truth enumeration is embarrassingly parallel; sharding cuts wall time without touching eval semantics."

## User Scenarios & Testing *(mandatory)*

### User Story 1 - Wide levels evaluate faster with identical words (Priority: P1)

A developer evaluates a large combinational net whose compiled topology contains wide levels (many independent gates at the same depth — for example wide AND/OR forests, bus-wide XOR trees, or replicated datapath slices). Today the scalar solve and the bit-parallel word evaluator walk each level strictly one gate at a time, so a wide level costs the sum of its gates even though no gate in the level reads another gate in the same level. After this feature, the developer can opt in to shared-memory parallel evaluation: gates within one topological level evaluate concurrently across worker threads, the level completes only when every gate in it has finished (a per-level join/barrier), and levels still run strictly in topological order. Every output value and every output word is bit-identical to the single-threaded walk on the same net and inputs.

**Why this priority**: The feature's Why names this the task parallelism that data-parallel word evaluation cannot capture — word ops multiply slices, threads multiply independent gates. Everything else in this spec is a constraint on this story.

**Independent Test**: Can be fully tested by evaluating a corpus of wide-level nets (wide fan-in forests, bus slices, mixed narrow/wide topologies, tied inputs, partial-word input counts, sequential fallthrough nets) with worker counts 1 and N and asserting every scalar output and every word slice matches bit-exactly — plus one benchmark run showing reduced wall time on a wide-level net. Delivers value alone: faster wide eval.

**Acceptance Scenarios**:

1. **Given** any net from the corpus evaluated with a single worker, **When** the same net and inputs are evaluated with multiple workers, **Then** every scalar output and every word-slice output is bit-identical.
2. **Given** a wide-level net (level width substantially larger than the worker count), **When** timed on the pinned environment with workers enabled, **Then** wall time is lower than the single-worker run by a stated, committed factor, with before/after numbers recorded.
3. **Given** a narrow or chain-shaped net (levels of width 1), **When** evaluated with multiple workers enabled, **Then** outputs remain bit-identical and wall time does not regress beyond stated measurement noise (parallelism simply has nothing to exploit).
4. **Given** repeated parallel evaluation of the same net and inputs, **When** re-run any number of times, **Then** outputs are bit-identical every time (determinism contract intact).

---

### User Story 2 - Full-truth enumeration streams faster shard by shard (Priority: P1)

A developer enumerates the full truth table of a combinational net (the `truth` verb path: every 64-row word slice from first to last, streamed in order). Today slices are evaluated strictly one after another (or one batch after another), so full enumeration costs the sum of its slices even though no slice reads any other slice. After this feature, the developer can opt in to sharded truth streaming: disjoint groups of 64-row slices (shards) evaluate concurrently, and the completed shards are still emitted in ascending slice order, so the streamed table reads exactly as before — only the wall time changes.

**Why this priority**: The feature's second half names full-truth enumeration embarrassingly parallel — independent slices with no cross-talk. Sharding is the wall-time win for truth at scale and is independently testable from gate-level parallelism.

**Independent Test**: Can be fully tested by enumerating full truth tables for a corpus of nets (small, partial-word, multi-output, and large slice-count nets where the shard count does not divide the slice count) with 1 shard-worker and N shard-workers and asserting the streamed row sequence matches bit-exactly — plus one benchmark run showing reduced enumeration wall time. Delivers value alone: faster truth.

**Acceptance Scenarios**:

1. **Given** any net in the corpus enumerated end to end, **When** the streamed rows from single-worker and multi-worker runs are compared, **Then** every row matches bit-exactly in the same order.
2. **Given** a net whose slice count is not a multiple of the shard size (tail shard), **When** enumerated with multiple workers, **Then** tail rows are correct, complete, and in order — never dropped, duplicated, reordered, or padded into the outputs.
3. **Given** a net with a partial final word (fewer than 6 block inputs), **When** enumerated with multiple workers, **Then** don't-care lanes above the row count are zero exactly as in the single-worker stream.
4. **Given** repeated sharded enumeration of the same net, **When** re-run, **Then** the streamed table is bit-identical every time.

---

### User Story 3 - Single-threaded default never moves (Priority: P1)

A developer who never opts in — or who builds/runs where worker threads are unavailable — sees exactly today's behavior: the scalar solve, the single-slice word evaluator, the batched word evaluator, and the truth stream all run on one thread with identical words, verdicts, ordering, masking, and loud-error vocabulary. No new required dependency, no build break on the baseline compiler, no new switch the user must learn to get correct results, and no behavior change for sequential nets, four-value refusals, or degenerate nets.

**Why this priority**: Correctness on every host is the precondition for claiming a speedup on one host — a faster path that diverges or fails to build elsewhere is a regression, not an optimization. The opt-in default-off contract is what makes the first two stories safe.

**Independent Test**: Can be fully tested by running the full truth corpus and every refusal/parity/round-trip case with workers disabled (and on the baseline compiler/host) and asserting word-for-word agreement with the multi-worker build — delivering portable correctness with no benchmark story involved.

**Acceptance Scenarios**:

1. **Given** the default configuration (workers not opted in), **When** the truth corpus is evaluated, **Then** every word matches the multi-worker run exactly.
2. **Given** the baseline compiler and default build presets, **When** the project configures and builds, **Then** the build succeeds with zero new warnings and no new required dependency.
3. **Given** a host where worker threads cannot run, **When** evaluation or enumeration is requested with workers asked for, **Then** the request either runs correctly on one worker or fails loudly with the standing failure vocabulary — never a partial table or silent fallback to different words.

---

### User Story 4 - The win is measured and nothing else regresses (Priority: P2)

The speedup claims are evidenced, not asserted. The committed benchmark record gains before/after wall-time numbers for the level-parallel stage on a wide-level net and for sharded enumeration on a truth-scale net (warmup separated, checksummed outputs, opaque inputs, per-size footprint), and the full baseline sweep shows no other stage regressed beyond measurement noise.

**Why this priority**: The project's performance rule admits only measured optimization; without committed evidence this feature is indistinguishable from appearance-based tuning.

**Independent Test**: Can be fully tested by running the shipped benchmark entries before and after and reading the committed record: the parallel curves moved, every other stage stayed within noise. Delivers value alone: the evidence trail.

**Acceptance Scenarios**:

1. **Given** the shipped evaluation benchmark on a wide-level net, **When** run on the pinned environment before and after with workers enabled, **Then** both numbers are committed beside the baseline with environment, worker count, repetition, and variance stated.
2. **Given** the shipped truth-enumeration benchmark, **When** run on the pinned environment before and after with sharding enabled, **Then** both numbers are committed the same way.
3. **Given** the full baseline sweep re-run after the change, **When** stage costs are compared, **Then** no stage other than the two parallelized ones regressed beyond measurement noise.
4. **Given** any timed parallel run, **When** measured, **Then** inputs stay opaque and outputs stay checksummed, so no measured cost is constant-folded away.

---

### Edge Cases

- What happens on a **narrow net** (all levels width 1)? Parallel workers have nothing independent to share; outputs stay identical and wall time stays within noise of the single-worker run.
- What happens with **worker count 1**? The parallel entries must behave exactly like today's serial walk (the degenerate opt-in is the reference).
- What happens when the **requested worker count exceeds the level width or shard count**? Excess workers idle; outputs stay identical, no out-of-range work is invented, no lanes are padded into outputs.
- What happens on an **empty or degenerate net** (no gates, no inputs, no outputs)? Verdicts and outputs match the serial path exactly under any worker count.
- What happens when **four-value content reaches the evaluator** (shared marks with multiple attachments, buffer gates, X/Z drivers)? The standing loud refusal at the guarded entries fires before any parallel work; worker threads never observe X/Z and never silently fold four-value nets into 1-bit lanes.
- What happens with **sequential gates in the level order**? They keep the standing fallthrough (zero contribution); parallel workers must not invent values for state elements, and flop-aware ordering is unchanged.
- What happens with **undersized scratch or mismatched outputs**? Loud refusal before any work, through the standing failure vocabulary — no worker starts on a partial buffer.
- What happens with **out-of-range slice or shard indices** (input counts below 31)? Loud refusal exactly as today; shard arithmetic for large indices stays exact (no truncation or wrap changing which rows a word covers).
- What happens on a **partial final word or tail shard**? Don't-care lanes are zero-masked on outputs exactly as today; tail slices evaluate correctly through the same masking — never dropped, duplicated, or reordered.
- What happens when **evaluation is interleaved with netlist mutation**? Topology recompiles when dirty before any parallel walk, exactly as today; no worker reads a stale level order.
- What happens when **threads are unavailable or the worker request is invalid** (zero workers, absurd count)? Loud refusal or automatic single-worker execution through the standing vocabulary — never a partial result and never a silent semantic change.
- What happens on **a different host or compiler than the pinned environment**? The committed numbers belong to the pinned environment; other hosts re-run the shipped entries and record beside, never edit in place.

## Requirements *(mandatory)*

### Functional Requirements

- **FR-001**: The evaluator MUST be able to evaluate the independent gates of one topological level concurrently across opt-in shared-memory workers, with levels still processed strictly in topological order and a join at each level boundary before the next level starts.
- **FR-002**: Every scalar output and every word-slice output from a parallel-level run MUST be bit-identical to the single-worker run on the same net and inputs: same row convention (input `j` from bit `(r>>j)&1`), same lane convention (lane `b` holds row `w*64+b`), same output order, same partial-word masking.
- **FR-003**: Full-truth enumeration MUST be able to evaluate disjoint groups of 64-row slices (shards) concurrently across opt-in workers while emitting completed shards in ascending slice order, so the streamed table is row-for-row identical to the serial stream.
- **FR-004**: Parallelism MUST be opt-in with the serial walk as the default: callers that do not request workers get exactly today's single-threaded behavior with no code or configuration change.
- **FR-005**: Determinism MUST hold under any worker count: repeated parallel evaluation or enumeration of the same net and inputs is bit-identical, level-commit order stays pinned to the standing slot-order convention, and shard emission order stays pinned to ascending slice order.
- **FR-006**: The standing guards MUST fire before any parallel work: four-value nets (shared marks with multiple attachments, buffer gates), X/Z content, sequential fallthrough, topology defects (dangling drivers, combinational cycles), undersized scratch, output-size mismatches, and out-of-range slices/shards behave exactly as today through the same failure vocabulary.
- **FR-007**: Steady-state evaluation MUST remain allocation-free and exception-free on the worker paths; scratch stays caller-owned with the standing size conventions; worker setup/teardown costs stay outside the per-gate/per-slice steady state (no new per-evaluation heap use, no throwing control flow).
- **FR-008**: Existing public entry points and their signatures MUST be preserved for serial callers; no consumer outside the logic domain changes; the serial loop-over-slices and walk-over-levels shape stays available as the reference.
- **FR-009**: Slice and shard index arithmetic MUST stay exact for all supported input counts (including nets with 31+ block inputs where every slice is accepted); no truncation or wrap may change which rows a word covers.
- **FR-010**: Partial-word masking and tail-shard handling MUST be unchanged: don't-care lanes above the row count are zero exactly as before, and slice counts that are not multiples of the shard/batch width evaluate tail rows correctly without drops, duplicates, reordering, or padding.
- **FR-011**: The change MUST be measured: before/after wall-time numbers from the shipped benchmarks on the pinned environment for (a) level-parallel evaluation of a wide-level net and (b) sharded enumeration of a truth-scale net, with warmup separated, checksummed outputs, opaque inputs, worker counts stated, and per-size footprints; no other baseline stage regressed beyond noise.
- **FR-012**: A parity corpus MUST be added covering wide levels, narrow chains, mixed topologies, all combinational gate kinds, tied inputs, partial-word input counts, sequential fallthrough, refusal classes, tail shards, and degenerate nets — asserting parallel-vs-serial agreement on every output and every slice under worker counts 1 and N, plus scalar-vs-word agreement.
- **FR-013**: The build MUST gain no new required dependency and MUST stay warning-clean on the baseline compiler; hosts without worker support build and run the serial path with identical words, never a configure failure.

### Key Entities *(include if feature involves data)*

- **Topological level**: the set of gates at equal compiled depth (same Kahn level); gates in one level share no combinational data edge, so they may evaluate concurrently once all prior levels have joined.
- **Level join**: the barrier at each level boundary — the next level starts only after every gate in the current level has completed, keeping level order deterministic under any worker count.
- **64-row word slice**: the unit of bit-parallel truth — word `w` covers rows `[w*64, w*64+63]`, lane `b` holds row `w*64+b`; the row/lane convention shared with scalar solve and the `truth` verb.
- **Shard**: a disjoint group of consecutive 64-row slices evaluated as one unit of truth-parallel work; shards are independent (no cross-slice reads) and re-emitted in ascending slice order.
- **Worker count**: the opt-in degree of shared-memory parallelism selected by the caller; 1 reproduces today's serial walk; higher counts share independent gates (within a level) or independent shards (across the table) with identical results.
- **Serial reference path**: the standing single-threaded level walk and slice loop; the correctness reference and the automatic default.
- **Benchmark record**: the committed before/after wall-time numbers (level-parallel eval + sharded enumeration) with environment pinning, worker counts, variance policy, and footprint.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: Every output and every slice of every net in the committed corpus evaluates bit-identically with 1 worker and with N workers, and against the scalar solve — including wide, narrow, mixed, partial-word, tail-shard, and degenerate cases.
- **SC-002**: On the pinned environment, the shipped level-parallel benchmark on a wide-level net reports lower wall time with workers enabled than the serial run by a stated, committed factor, reproducible from the committed record.
- **SC-003**: On the pinned environment, the shipped sharded-enumeration benchmark on a truth-scale net reports lower wall time with sharding enabled than the serial stream by a stated, committed factor, reproducible from the committed record.
- **SC-004**: The full pre-feature logic test suite passes unmodified, and every refusal, parity, and round-trip case in the corpus produces identical verdicts and outputs under any worker count.
- **SC-005**: A build with workers unavailable or disabled produces word-for-word identical truth output to the parallel build on the whole corpus, and the default build succeeds on the baseline compiler with no new required dependency and no new warnings; the streamed table order is identical in every configuration.
- **SC-006**: The full baseline sweep re-run shows no stage other than the two parallelized ones regressed beyond the stated measurement noise, with per-size footprints reported.

## Assumptions

- The 015 scale-profiling baseline (word-evaluation benchmark, committed numbers, growth-ladder conventions) and the 017 data-parallel word path (batched slices with portable fallback, parity corpus) exist and are the before-record and substrate this feature builds on; this feature changes only how independent gates and independent slices share work, not gate truth or row/lane conventions.
- The word evaluator's row/lane conventions, input-column derivation, output ordering, partial-word masking, and loud-error vocabulary are frozen by the standing contracts; thread and shard scheduling affect only speed and wall time.
- The exact worker-pool shape, thread-cap defaults, level-width cutoff for spawning parallel work, shard-size choice, and compile-time vs run-time dispatch mechanism are planning decisions; this spec contracts only the observable guarantees (opt-in, identical words/tables/order, loud errors, no new dependency).
- The compiled level order (Kahn slot-order, flop-aware levels, cached adjacency from 016) is consumed as found; this feature must neither assume nor break topology-cache or cache-invalidation invariants, and recompiles when dirty exactly as today.
- No CLI, GUI, TUI, wire-format, or serialization surface changes: the evaluator's callers and artifacts are untouched except for additive opt-in worker/shard controls whose defaults preserve today's invocations byte-for-byte.
- Benchmarks keep opaque, non-constant-foldable inputs and checksummed outputs per the standing bench rules; benchmarks never link the assertion policy.
