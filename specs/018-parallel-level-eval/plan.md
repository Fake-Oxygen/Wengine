# Implementation Plan: Parallel Level Eval (Shared-Memory Threads + Truth Sharding)

**Branch**: `018-parallel-level-eval` | **Date**: 2026-11-23 | **Spec**: [spec.md](spec.md)

**Input**: Feature specification from `/specs/018-parallel-level-eval/spec.md`

## Summary

The logic evaluator walks each topological level strictly one gate at
a time, and the `truth` verb streams 64-row slices strictly one batch
after another — even though same-level gates share no data edge and
slices share no state. This feature adds two opt-in shared-memory
axes with the serial walk as the frozen default: (a) level-parallel
gate evaluation — one thread team per call, static slot-order chunks
per level, join at each level boundary; (b) sharded truth streaming —
disjoint slice groups evaluated concurrently with private scratch,
emitted in ascending slice order through the existing serial emission
code. Every value and word stays bit-identical under any worker count
(see research.md for the team/barrier, primitive, seam-split, guard,
and measurement decisions).

## Technical Context

**Language/Version**: C++20, GCC 13.3 baseline (engine headers must
stay warning-clean under `-Wall -Wextra -Wpedantic -Wconversion
-Wshadow -Wnon-virtual-dtor` on `wengine_cli`; engine itself is a
header-only `INTERFACE` library).

**Primary Dependencies**: None new. Only existing logic-domain
headers (`eval.hpp`, `topo.hpp`, `types.hpp`, `block_interface.hpp`,
`input_resolution.hpp`, `core/status`) plus the C++ standard
threading vocabulary (`<thread>`, atomics/barrier — standard library
only, no third-party pool, no pthreads header). Consumers link the
system threads library per the in-repo `Threads::Threads` precedent.

**Storage**: N/A (no serialization change; level ranges and shards
are derived per call, thread teams are call-scoped — never
checkpointed, following the pool-workspace discipline).

**Testing**: Plain-`assert` binaries printing `test_x: OK`,
registered with `add_executable` + `target_link_libraries` +
`add_test`; new `tests/test_logic_parallel.cpp` links
`wengine_test_assert`. Parity matrix (contracts/parity-matrix.md):
scalar/word/batch parallel-vs-serial at 1 and N workers, sharded
truth-stream agreement, refusal verdicts, degenerate nets, repeat
determinism.

**Target Platform**: Linux host, baseline GCC 13.3; serial default
builds and runs everywhere with zero new required dependencies; the
team path degrades to identical words on one worker.

**Project Type**: Header-only simulation-engine domain library
(`wengine/logic`) + CLI truth-loop edge + benchmarks.

**Performance Goals**: Lower wall time on `bench_logic`'s
wide-level evaluation with workers enabled and on truth-scale
enumeration with sharding, each by a stated committed factor vs the
015/016/017 baseline; narrow/chain nets within noise; no other
baseline stage regressed beyond noise.

**Constraints**: Steady state allocation-free and exception-free
(team setup outside the walks; no per-gate/per-slice heap or throws;
worker failures re-reported as `Status`, never thrown across
threads); bit-exact outputs (`==`, never `near()`); determinism
intact (level order, slot-order chunks, ascending shard emission);
`core::Status` errors, never exceptions; engine performs no I/O.

**Scale/Scope**: Level-range helper + three parallel evaluator
twins + truth-loop shard driving + one parity test + bench
sections + benchmark-record update. No CLI default-behavior change
(additive opt-in controls only), no serialization change, no GUI/TUI
change, optimizer equivalence checks stay on the frozen entries.

## Constitution Check

*GATE: Must pass before Phase 0 research. Re-check after Phase 1 design.*

- [x] **I. Correctness**: Gate bodies reused verbatim per worker;
  expected values come from the independent reference (frozen
  serial entries + scalar `solve`), never from the team path.
  Bit-exact `==` throughout — no tolerances involved.
- [x] **II. Determinism**: Traversal order (compiled level order),
  row/lane convention, output/shard-emission order, and masking
  untouched; disjoint writes + per-level join ⇒ scheduling never
  shows in outputs; repeated runs bit-identical.
- [x] **III. Testing**: Multi-boundary (evaluator result → CLI
  truth representation → re-read parity corpus); new `test_*`
  links `wengine_test_assert`; suite builds without GUI/ROS; no
  optional-dependency test.
- [x] **IV. Measured performance**: Cites the committed 015/016/017
  baseline as the hotspot evidence; smallest change (one range
  helper + additive twins + loop-edge sharding); opaque bench
  inputs + checksums retained; re-run committed beside baseline.
- [x] **V. Minimal scope / dependencies**: Header-only preserved
  (no new TU); dependency direction untouched (`logic → core`,
  `cli → logic` consumption only; standard-library threads are
  not a third-party dependency); existing signatures frozen;
  no unrelated cleanup.

Post-design re-check (2026-11-23): design holds all gates — no new
TU, no new third-party dependency, no signature change to existing
entries, guards fire single-threaded before any team spawn,
measurement follows the standing bench record. No violations to
justify; Complexity Tracking stays empty.

## Project Structure

### Documentation (this feature)

```text
specs/018-parallel-level-eval/
├── plan.md              # This file (/speckit.plan command output)
├── research.md          # Phase 0 output (/speckit.plan command)
├── data-model.md        # Phase 1 output (/speckit.plan command)
├── quickstart.md        # Phase 1 output (/speckit.plan command)
├── contracts/           # Phase 1 output (/speckit.plan command)
│   ├── parallel-eval-api.md
│   └── parity-matrix.md
└── tasks.md             # Phase 2 output (/speckit.tasks command - NOT created by /speckit.plan)
```

### Source Code (repository root)

```text
include/wengine/logic/
├── topo.hpp                # level-range helper beside the Kahn core (pure, tested standalone)
└── eval.hpp                # three parallel twins beside the frozen serial entries (same bodies per worker)

src/cli/commands/logic/
└── common.cpp              # truth/pretty loops gain opt-in shard driving (serial emission unchanged)

benchmarks/
└── bench_logic.cpp         # level-parallel section (wide net) + shard-stream section (opaque inputs, checksums)

tests/
└── test_logic_parallel.cpp # parity corpus: parallel-vs-serial at 1/N workers, shard agreement, refusals

docs/benchmarks/
└── logic-scale.md          # before/after wall-time numbers + environment pin
```

**Structure Decision**: Single-project header-only layout — the
feature lives in the existing logic-domain headers plus their
existing callers, following the established seam ownership
(`topo.hpp` owns level order → level ranges; `eval.hpp` owns the
walks; `common.cpp` owns streaming emission). No new directories
in source.

## Complexity Tracking

> Fill ONLY if Constitution Check has violations that must be justified

(none — no violations)
