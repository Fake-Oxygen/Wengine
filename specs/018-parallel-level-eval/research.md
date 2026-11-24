# Research: Parallel Level Eval (Shared-Memory Threads + Truth Sharding)

**Date**: 2026-11-23 | **Spec**: [spec.md](spec.md) | **Plan**: [plan.md](plan.md)

All unknowns resolved below. No NEEDS CLARIFICATION remains.

## R1 — Level-parallel mechanism: per-entry thread team + per-level join over slot-order chunks

**Decision**: One thread team per parallel entry call; levels run strictly in order with a join at each level boundary. Within one level, the level's gate range is split into contiguous slot-order chunks (static partitioning, one chunk per worker); each worker runs the standing serial gate body over its chunk; the next level starts only after every worker finished. Narrow levels (width below a named cutoff) run on the calling thread with no worker wakeup. Level ranges derive from the compiled order: one linear scan of `topo_order` cut at `topo_level` changes (levels are non-decreasing along the Kahn order — verified against `topo.hpp:236-326`: emission is BFS over slot-ordered successors with depth `1+max(driver)`, so a gate always emits after its drivers and level values never decrease along `topo_order`).

**Rationale**: The independence property is exactly "same level ⇒ no data edge between the two gates" (level = 1 + max driver level), so same-level gates read only joined prior levels plus read-only input columns — disjoint writes, no data race by construction, deterministic regardless of scheduling. Static slot-order chunks keep the commit order pinned to the standing convention and keep the per-gate body diffable against the serial walk. Per-entry team (spawn once per `solve`/word-eval call, barrier per level) amortizes creation over all levels, unlike fork-join per level.

**Alternatives considered**:
- *Fork-join per level (spawn threads at every level)*: rejected — thread-creation cost per level dwarfs gate ops on deep nets; per-entry team pays creation once.
- *Persistent global pool*: rejected — global mutable state in engine headers breaks the header-only stateless-seam discipline (workspace lives in the pool, threads would live outside it); lifetime, reset, and test-isolation review surface explodes for unmeasured gain.
- *Work-stealing queue*: rejected — dynamic scheduling adds synchronization to the hot path (constitution IV forbids unneeded sync) and a second ordering story to prove deterministic; static chunks are already load-balanced on the bench's uniform layers and adequate for the first measured step.

## R2 — Threading primitive: standard-library threads only, no new dependency

**Decision**: `std::thread` + atomics/barrier from the C++ standard library inside the existing header-only logic headers. No `<pthread.h>`, no third-party pool, no intrinsics, no attributes. Consumers link the system threads library following the in-repo precedent (`Threads::Threads` for the TUI async test); system threads are not a new required third-party dependency and the serial path compiles and runs identically without ever creating a thread.

**Rationale**: Four constraints converge: (1) engine headers must stay platform-free — `<thread>` is standard C++, `<pthread.h>` is not; (2) no new required third-party dependency per spec FR-013 and constitution V; (3) the `wengine_test_assert` + plain-`assert` test discipline is unaffected (workers return `Status`, never throw across thread boundaries — exceptions are captured and re-reported as the standing `kInvalidArgument`/topology verdicts); (4) the hot path stays allocation-free and exception-free — team creation (which may allocate) happens once outside the walks, never per gate/slice.

**Alternatives considered**:
- *OpenMP pragmas*: rejected — pragma dialect in engine headers + `-fopenmp` flag fork of the build matrix and bench pin; same dual-path parity cost as intrinsics were in 017.
- *Raw pthreads*: rejected — platform-specific header in the engine breaks the Windows-port rule (replace the TU, never the header).
- *C++17 parallel algorithms (`std::execution::par`)*: rejected — implementation-defined thread behavior, exception semantics, and GCC/TBB linkage variance the project cannot pin; explicit team keeps determinism reviewable.

## R3 — Two axes, two homes: level-parallel in `eval`, shard-parallel at the loop edge

**Decision**: Gate-level parallelism lives in the evaluator headers (`eval.hpp` walks, level ranges derived via a `topo` helper): it is a property of one level-order traversal. Truth-shard parallelism lives at the streaming-loop edge (`common.cpp` truth loops + bench): each shard (a disjoint group of slices/batches with private caller-owned scratch) evaluates concurrently, and completed shards emit in ascending slice order through the existing serial emission code. Both axes share the worker-count vocabulary but are independently testable and independently adoptable.

**Rationale**: Keeps seams honest — the evaluator never does I/O (constitution: CLI owns interaction), so ordered emission stays with the loop that already owns the `ostream`; the evaluator stays a pure function of (netlist, slice) → words. Shard workers never share scratch (private spans per shard ⇒ no data race, steady-state allocation-free after setup), and ordering is pinned by construction (emit shard k before k+1), which is the determinism half of spec FR-005. Level-parallel + batch-word (017) compose: a parallel walk may evaluate one batch (W slices) with gates shared across workers — the two multiplications stack.

**Alternatives considered**:
- *Shard ordering inside `eval.hpp`*: rejected — pushes emission/streaming knowledge into the pure evaluator, reversing the CLI-owns-I/O boundary.
- *One unified "parallel everything" entry*: rejected — couples two independently testable stories (US1 vs US2) into one entry; planning keeps them separable so either can land alone.

## R4 — API shape: additive parallel twins, serial entries frozen

**Decision**: Existing signatures (`solve`, `eval_block_word`, `eval_block_words`) stay byte-for-byte as the serial reference (spec FR-008). New additive entries take an explicit worker count (0 = loud `kInvalidArgument`; 1 = serial walk, bit-identical by construction; N = team path): scalar `solve_par`-style twin, word twins for single-slice and batch, plus a `topo::level_ranges` pure helper (order + levels → [begin,end) cuts) that is unit-tested on its own. Shard driving is a loop-edge helper in the CLI/bench layer, not a new evaluator entry. Worker-count type is a small explicit value (`std::uint32_t`), never a global or a `RunConfig` field (logic has no `RunConfig` section; `RunConfig` stays generic per constitution).

**Rationale**: Additive-only is what makes US3 ("single-threaded default never moves") provable: the reference path is untouched source, not a `workers==1` branch of new code. Explicit per-call worker count keeps determinism reviewable (no hidden global thread state) and keeps the optimizer/equivalence-check callers on the frozen entries with zero churn.

**Alternatives considered**:
- *Branch inside existing entries on a global worker setting*: rejected — touches the reference path, adds hidden global state, and risks silent semantic drift for all existing callers.
- *Worker count in `Netlist`*: rejected — threads are execution policy, not topology state; persisting them would leak into equality/checkpoint surface.

## R5 — Guards fire single-threaded before any team spawn

**Decision**: Every parallel twin performs the identical entry checks as its serial twin (topology compile-while-dirty, scratch/output sizes, `word_base` range rule for `n_inputs < 31`, four-value refusal via the standing `shared_word_blocked` / `has_buffer_gates` entry guards in the loop layer) on the calling thread *before* spawning workers. Inside the team walk, the `kTbuf` arm and sequential zero-contribution arms are the same per-worker code as the serial body. Any worker-side failure (topology defect surfacing mid-walk, which cannot happen post-compile but is coded defensively) is captured and re-reported as the standing `Status` after the join — never thrown across threads, never partial.

**Rationale**: Guard-before-team is what makes refusal classes observably identical under any worker count (spec FR-006); workers never observe X/Z because the serial prelude already refused those nets. Single-threaded validation also keeps the failure vocabulary (`kInvalidArgument` before any work) exact.

## R6 — Scratch discipline: caller-owned spans, private per shard, pool workspace extended by convention

**Decision**: Parallel twins keep the caller-owned span shape (`gate_scratch`, `block_outputs` with the standing size formulas, generalized per shard). Shard workers each get private scratch spans (setup allocates/fills them once per streaming call — outside the timed per-slice steady state). The pool gains no thread handles; if a pool-backed convenience overload is added it follows the `ws_wordblock` precedent (amortized growth, never serialized, excluded from `operator==`). Steady-state per-gate/per-slice work allocates nothing and throws nothing.

## R7 — Measurement: bench preset, wide-level nets, committed deltas

**Decision**: Before-numbers are the committed 015/016/017 `bench_logic` figures on the pinned bench preset (`-O3 -DNDEBUG`, opaque xorshift construction, checksummed outputs). `bench_logic`'s existing `width × depth` construction already builds wide-level nets directly (width gates per level), so the level-parallel section reuses it with a worker-count axis, plus a truth-streaming shard section; both land in `docs/benchmarks/logic-scale.md` beside the environment pin (compiler, flags, host, worker counts), with the repetition/variance policy; the full sweep re-run proves no other stage regressed. Narrow/chain nets are measured too, pinning the "no regression where there is nothing to share" clause (spec US1-AC3).

**Alternatives considered**:
- *Separate parallel benchmark binary*: rejected — same-net same-slice comparability is stronger inside one binary; a second binary doubles the `docs/audit_catalogs.py` audit surface (same argument as 017 R7).
