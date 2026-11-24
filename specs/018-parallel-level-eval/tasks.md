# Tasks: Parallel Level Eval (Shared-Memory Threads + Truth Sharding)

**Input**: Design documents from `/specs/018-parallel-level-eval/`

**Prerequisites**: plan.md (required), spec.md (required for user stories), research.md, data-model.md, contracts/

**Tests**: Included — explicitly requested by spec FR-012 (parity corpus) and the per-story Independent Test criteria.

**Organization**: Tasks are grouped by user story to enable independent implementation and testing of each story.

## Format: `[ID] [P?] [Story] Description`

- **[P]**: Can run in parallel (different files, no dependencies)
- **[Story]**: Which user story this task belongs to (e.g., US1, US2, US3)
- Include exact file paths in descriptions

## Phase 1: Setup (Shared Infrastructure)

**Purpose**: Baseline gates and before-numbers the whole feature measures against

- [X] T001 Configure and build baseline per plan.md presets in `build/` from `CMakeLists.txt` and confirm `ctest --test-dir build --output-on-failure` is green before any change
- [X] T002 [P] Record committed before-numbers for word-evaluation and truth-streaming from `benchmarks/bench_logic.cpp` into `docs/benchmarks/logic-scale.md` (environment pin, repetitions, variance per quickstart.md section 3)

---

## Phase 2: Foundational (Blocking Prerequisites)

**Purpose**: Shared substrate every user story builds on (level ranges, thread linkage, parity-test skeleton)

**⚠️ CRITICAL**: No user story work can begin until this phase is complete

- [X] T003 Add pure `LevelRange` helper (contiguous `[begin,end)` cuts of `topo_order` at `topo_level` changes, ascending level order, tiling the whole order) in `include/wengine/logic/topo.hpp` with Doxygen comments (`@brief`, params, `@file` role paragraph)
- [X] T004 [P] Create parity-test skeleton `tests/test_logic_parallel.cpp` covering the `LevelRange` helper (empty / single-gate / chain / wide-level / mixed nets; widths sum to compiled count; opaque runtime-seeded construction) and register it in `CMakeLists.txt` (`add_executable` + `target_link_libraries` + `add_test`, beside the `test_logic_word_batch` entry)
- [X] T005 Link the system threads library (`Threads::Threads`, following the `test_tui_async` precedent in `CMakeLists.txt`) for every target that will include the parallel entries (`test_logic_parallel`, `bench_logic`, and `wengine_cli` if `src/cli/commands/logic/common.cpp` takes the shard path) — system threads only, no new third-party dependency
- [X] T006 Verify the Kahn-order level monotonicity assumption (levels non-decreasing along `topo_order`) with an assertion-style probe over the existing corpus in `tests/test_logic_parallel.cpp` before building team dispatch on it

**Checkpoint**: Foundation ready - user story implementation can now begin in parallel

---

## Phase 3: User Story 1 - Wide levels evaluate faster with identical words (Priority: P1) 🎯 MVP

**Goal**: Opt-in thread team shares each level's independent gates across workers with a per-level join; levels strictly ordered; every value/word bit-identical to serial

**Independent Test**: Corpus nets at 1 and N workers agree bit-exactly on every scalar output and word slice; wide-level net shows lower wall time; narrow nets stay within noise; repeats identical

### Tests for User Story 1

> **NOTE: Write these tests FIRST, ensure they FAIL before implementation**

- [X] T007 [P] [US1] Parallel-vs-serial parity cases in `tests/test_logic_parallel.cpp`: scalar `solve` twin vs `solve` on wide/narrow/mixed nets (all 8 combinational kinds, fan-in 1..8, tied inputs, ignored dangling, partial-word counts, sequential fallthrough nets, degenerate nets) — every output `==`, repeats `==`
- [X] T008 [P] [US1] Word/batch parallel-vs-serial cases in `tests/test_logic_parallel.cpp`: single-slice and `kWordBatchWidth` batch twins vs `eval_block_word`/`eval_block_words` on every slice (tail slices, ≥31-input spot slices, `workers == 0` loud refusal, excess-workers-idle) — every word `==`

### Implementation for User Story 1

- [X] T009 [US1] Implement per-entry thread-team dispatcher with per-level join over static slot-order chunks (narrow levels run on the calling thread; `workers == 1` runs the frozen serial body; `workers == 0` returns `kInvalidArgument` before any work; worker failures re-reported as standing `Status`, never thrown) in `include/wengine/logic/eval.hpp`
- [X] T010 [US1] Implement scalar `solve` parallel twin reusing the frozen gate body per worker in `include/wengine/logic/eval.hpp` with Doxygen comments, guards/validation single-threaded before team spawn (compile-while-dirty, sizes, four-value entry guards, `kTbuf`/sequential arms preserved)
- [X] T011 [US1] Implement single-slice and batched word-eval parallel twins reusing `apply_gate_words`/`resolve_word_lane` per worker in `include/wengine/logic/eval.hpp` with Doxygen comments (same row/lane convention, per-word partial masking, same range/size rules)
- [X] T012 [US1] Add level-parallel bench section for a wide-level `width × depth` net (opaque xorshift construction, checksummed outputs, worker-count axis) in `benchmarks/bench_logic.cpp` — benchmarks never link the assertion policy
- [X] T013 [US1] Build, run `ctest --test-dir build --output-on-failure`, and confirm `test_logic_parallel` US1 cases pass plus the full pre-feature logic suite is green

**Checkpoint**: At this point, User Story 1 should be fully functional and testable independently

---

## Phase 4: User Story 2 - Full-truth enumeration streams faster shard by shard (Priority: P1)

**Goal**: Opt-in sharded truth streaming — disjoint slice groups evaluated concurrently with private scratch, emitted ascending through the serial emission code; streamed bytes identical

**Independent Test**: Sharded vs serial full-truth streams agree row-for-row on small/partial-word/multi-output/tail-shard nets; repeats identical; one bench run shows lower enumeration wall time

### Tests for User Story 2

> **NOTE: Write these tests FIRST, ensure they FAIL before implementation**

- [X] T014 [P] [US2] Shard-stream agreement cases in `tests/test_logic_parallel.cpp`: sharded enumeration vs serial stream on slice counts that are/aren't multiples of the shard size, partial-word nets (don't-care lanes zero), ≥31-input spot ranges — every row `==` in order, repeats `==`
- [X] T015 [P] [US2] Shard refusal/verdict cases in `tests/test_logic_parallel.cpp`: shared nets with ≥2 attachments, live `kTbuf`, out-of-range shards, undersized shard scratch — parallel and serial refuse identically

### Implementation for User Story 2

- [X] T016 [US2] Add opt-in shard driving to the truth-streaming loops in `src/cli/commands/logic/common.cpp` (shards tile the slice range exactly once; private caller-owned scratch per shard; guards `shared_word_blocked`/`has_buffer_gates` run once before any spawn; existing serial ascending-order emission code untouched; default invocation byte-identical)
- [X] T017 [US2] Add truth-scale sharded-enumeration bench section (opaque inputs, checksummed outputs, worker-count axis) in `benchmarks/bench_logic.cpp` — benchmarks never link the assertion policy
- [X] T018 [US2] Build, run `ctest --test-dir build --output-on-failure`, and confirm `test_logic_parallel` US2 cases pass plus truth-verb replay bytes are unchanged

**Checkpoint**: At this point, User Stories 1 AND 2 should both work independently

---

## Phase 5: User Story 3 - Single-threaded default never moves (Priority: P1)

**Goal**: Default (workers not opted in) and thread-less builds behave exactly as today — frozen entries, zero new warnings, no new required dependency

**Independent Test**: Full truth corpus with workers disabled matches multi-worker runs word-for-word; baseline-compiler default build succeeds with no new warnings/dependencies; unavailable-thread request is loud-or-correct, never partial

- [X] T019 [US3] Verify frozen serial entries are untouched in `include/wengine/logic/eval.hpp` (`solve`, `eval_block_word`, `eval_block_words` byte-identical bodies) and run the whole corpus with workers disabled vs enabled in `tests/test_logic_parallel.cpp` — every word `==`
- [X] T020 [US3] Verify default build on the baseline compiler (GCC 13.3, default presets, `build/` from `CMakeLists.txt`) succeeds with zero new warnings and no new required dependency; confirm the unavailable-threads path (workers requested where unsupported) resolves to correct single-worker execution or loud standing-vocabulary failure, never a partial table

**Checkpoint**: All user stories should now be independently functional

---

## Phase 6: User Story 4 - The win is measured and nothing else regresses (Priority: P2)

**Goal**: Committed before/after wall-time evidence for both axes; full sweep proves no other stage regressed

**Independent Test**: Bench record shows both parallel curves moved with environment/workers/variance stated; every other stage within noise; inputs opaque, outputs checksummed

- [X] T021 [US4] Run `benchmarks/bench_logic.cpp` level-parallel and shard-stream sections on the pinned bench preset before/after and commit both deltas with environment pin, worker counts, repetitions, and variance to `docs/benchmarks/logic-scale.md` (never edit the baseline in place; per-size footprints reported)
- [X] T022 [US4] Re-run the full `benchmarks/bench_logic_scale.cpp` sweep after the change and confirm no stage other than the two parallelized ones regressed beyond stated measurement noise

---

## Phase 7: Polish & Cross-Cutting Concerns

**Purpose**: Release gates that span all stories

- [X] T023 Run the full validation from `specs/018-parallel-level-eval/quickstart.md`: `ctest --test-dir build --output-on-failure`, `test_logic_parallel`, truth-verb byte-identity replay, and bench measurement reproduction
- [X] T024 [P] Confirm `docs/audit_catalogs.py` reports zero missing/zero ghost entries for the new test and bench sections, and that new public APIs in `include/wengine/logic/topo.hpp` and `include/wengine/logic/eval.hpp` carry Doxygen comments so `docs/build.sh` passes without new warnings
- [X] T025 [P] Confirm no unrelated files changed, architecture/dependency rules preserved (header-only, `logic → core` only, no `wengine_cli` link from new code), and the `tests/test_*` assertion-policy linkage holds for `test_logic_parallel`
- [X] T026 Run the optimized preset suite (`test-opt`) via `ctest --test-dir build --output-on-failure` and leave the tree buildable with all tests passing

---

## Dependencies & Execution Order

### Phase Dependencies

- **Setup (Phase 1)**: No dependencies - can start immediately
- **Foundational (Phase 2)**: Depends on Setup completion - BLOCKS all user stories
- **User Stories (Phases 3-6)**: All depend on Foundational phase completion
  - User stories can then proceed in parallel (if staffed)
  - Or sequentially in priority order (US1 → US2 → US3 → US4)
- **Polish (Phase 7)**: Depends on all desired user stories being complete

### User Story Dependencies

- **User Story 1 (P1)**: Can start after Foundational (Phase 2) - No dependencies on other stories
- **User Story 2 (P1)**: Can start after Foundational (Phase 2) - May reuse the US1 team dispatcher but must remain independently testable (shard agreement holds even if level twins are stubbed to serial)
- **User Story 3 (P1)**: Can start after Foundational (Phase 2) - Verification-only, no dependencies on US1/US2 implementation
- **User Story 4 (P2)**: Depends on US1 and US2 bench sections being present - records and sweeps

### Within Each User Story

- Tests MUST be written and FAIL before implementation
- Level ranges before twins (US1: T003/T006 → T009 → T010/T011)
- Guards/validation before team spawn in every twin
- Story complete (tests + full suite green) before moving to next priority

### Parallel Opportunities

- T002 can run in parallel with T001 (different artifacts: bench record vs build)
- T004 can run in parallel with T003 (skeleton vs header; converge at T006 probe)
- T007 and T008 can run in parallel (different cases, same file appended in separate sections — coordinate to avoid same-hunk edits, or sequence them)
- T014 and T015 can run in parallel (same reason as above)
- T024 and T025 can run in parallel (docs audit vs diff/architecture review)
- Once Foundational completes, US1/US2/US3 can start in parallel if staffed (US4 waits for US1+US2)

---

## Parallel Example: User Story 1

```bash
# Launch all tests for User Story 1 together:
Task: "Parallel-vs-serial parity cases in tests/test_logic_parallel.cpp (T007)"
Task: "Word/batch parallel-vs-serial cases in tests/test_logic_parallel.cpp (T008)"

# Note: T007/T008 append different sections of the same file — run in
# parallel only with disjoint section ownership, otherwise sequence them.
```

## Parallel Example: Foundational

```bash
# Launch LevelRange helper and test skeleton together:
Task: "Add pure LevelRange helper in include/wengine/logic/topo.hpp (T003)"
Task: "Create parity-test skeleton tests/test_logic_parallel.cpp + CMakeLists.txt entry (T004)"
```

---

## Implementation Strategy

### MVP First (User Story 1 Only)

1. Complete Phase 1: Setup (baseline green + before-numbers)
2. Complete Phase 2: Foundational (CRITICAL - blocks all stories)
3. Complete Phase 3: User Story 1 (level-parallel twins + parity + bench section)
4. **STOP and VALIDATE**: Test User Story 1 independently (parity `==`, wide-net speedup, narrow-net noise, full suite green)
5. Deploy/demo if ready

### Incremental Delivery

1. Complete Setup + Foundational → Foundation ready
2. Add User Story 1 → Test independently → Deploy/Demo (MVP!)
3. Add User Story 2 → Test independently → Deploy/Demo (sharded truth)
4. Add User Story 3 → Verify (default frozen) → Deploy/Demo
5. Add User Story 4 → Commit measurement → Done
6. Each story adds value without breaking previous stories

### Parallel Team Strategy

With multiple developers:

1. Team completes Setup + Foundational together
2. Once Foundational is done:
   - Developer A: User Story 1 (evaluator twins)
   - Developer B: User Story 2 (shard driving + bench)
   - Developer C: User Story 3 (default-frozen verification)
3. US4 (measurement record) after US1 + US2 land
4. Stories complete and integrate independently

---

## Notes

- [P] tasks = different files, no dependencies
- [Story] label maps task to specific user story for traceability
- Each user story is independently completable and testable
- Tests (requested by FR-012) are written first and fail before implementation
- File paths: engine `include/wengine/logic/`, CLI edge `src/cli/commands/logic/common.cpp`, benches `benchmarks/`, tests `tests/`, record `docs/benchmarks/logic-scale.md`, build config `CMakeLists.txt`
- Stop at any checkpoint to validate the story independently
- Avoid: vague tasks, same-file conflicts, cross-story dependencies that break independence
