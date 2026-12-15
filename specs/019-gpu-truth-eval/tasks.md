# Tasks: GPU Truth Eval (Opt-In Bulk Offload + CPU Fallback)

**Input**: Design documents from `/specs/019-gpu-truth-eval/`

**Prerequisites**: plan.md, spec.md, research.md, data-model.md, contracts/, quickstart.md

**Tests**: Requested by the spec — FR-013 mandates a parity corpus, and every user story names an Independent Test.
Test tasks are included in each story phase; tests are written FIRST and must FAIL before the implementation they pin.

**Organization**: Tasks grouped by user story; each story is an independently testable increment.

## Format: `[ID] [P?] [Story] Description`

- **[P]**: Can run in parallel (different files, no dependencies)
- **[Story]**: Which user story this task belongs to (US1–US4)
- Exact file paths in every description

## Phase 1: Setup (Shared Infrastructure)

**Purpose**: Build-system skeleton and portable headers — no behavior change

- [X] T001 Add `wengine_logic_gpu` STATIC lib skeleton plus QUIET ROCm/HIP detection in `CMakeLists.txt` (stub TU when ROCm absent; HIP TU with `hipcc` and pinned `HIP_ARCHITECTURES` when present; strict warnings like `wengine_cli`)
- [X] T002 [P] Create vocabulary-only header `include/wengine/logic/gpu_eval.hpp` (no `<hip/...>`: `DevicePolicy` with `kCpu` default, `DeviceAnswer` `kCpu`/`kDevice`, named bulk-cutoff constant, `eval_block_bulk` declarations, layout constants, full Doxygen comments)
- [X] T003 [P] Create hardware-free backend seam header `include/wengine/logic/gpu_backend.hpp` (no `<hip/...>`: probe/upload/launch-level/readback interface in portable types — `std::span<std::uint64_t>`, `core::Status` — plus error-to-`Status` rule, full Doxygen comments)

---

## Phase 2: Foundational (Blocking Prerequisites)

**Purpose**: CPU default path and unavailable-device rule that every story builds on

**⚠️ CRITICAL**: No user story work can begin until this phase is complete

- [X] T004 Implement stub TU `src/logic/gpu_stub.cpp` (implements the `gpu_backend.hpp` seam with no HIP include: always reports unavailable so every caller falls back to identical CPU words or a loud standing `Status`)
- [X] T005 Implement `eval_block_bulk` CPU default in `include/wengine/logic/gpu_eval.hpp` (host-side single-threaded guards identical to `eval_block_words` — compile-while-dirty, sizes, `n_inputs<31` range rule per lane, four-value/topology refusals — then the frozen CPU walk; always reports `answered = kDeviceAnswer::kCpu`; never throws)
- [X] T006 Wire `wengine_logic_gpu` into consumers in `CMakeLists.txt` (link into `wengine_cli` beside `wengine_logic_yaml`; register `tests/test_logic_gpu.cpp` executable + `add_test` linking `wengine_logic_gpu` + `wengine_test_assert`)

**Checkpoint**: Foundation ready — `eval_block_bulk` runs CPU-identical on every host; user story implementation can now begin

---

## Phase 3: User Story 1 — Bulk truth evaluation offloads with identical tables (Priority: P1) 🎯 MVP

**Goal**: Opt-in bulk device path on the RX 6800 produces bit-identical words to the CPU path at bulk scale with lower wall time

**Independent Test**: Parity corpus (§P1–P9, D1–D2) asserts device-vs-CPU `==` on every word plus one benchmark run showing reduced wall time on a bulk-scale net

### Tests for User Story 1 (write FIRST, ensure FAIL before T008–T011)

- [X] T007 [P] [US1] Parity test skeleton in `tests/test_logic_gpu.cpp` (plain-`assert`, prints `test_logic_gpu: OK`: corpus nets × device-vs-CPU per-word `==`, tail batches, partial words, sequential fallthrough, large slice counts, 31+ inputs, empty/degenerate nets, repeat determinism, scalar spot-rows; FAILS while only the stub backend exists)

### Implementation for User Story 1

- [X] T008 [P] [US1] Host-side topology image builder in `src/logic/gpu_hip.cpp` (per-gate `u8 kind` + `u8 n_inputs` over compiled level order; per-input `u32` source selector — wired ⇒ driver ordinal, block input ⇒ `~ordinal`, pulled-terminated ⇒ idle constant; per-level `(begin,end)` cuts from the `topo::level_ranges` seam; rebuilt on dirty-flag recompile, 32-bit ordinals exact for ≤ `kMaxGates`)
- [X] T009 [US1] HIP kernel in `src/logic/gpu_hip.cpp` (single vetted source spelling `apply_gate_words`: AND/OR/XOR folds with NAND/NOR/XNOR negation, NOT/BUF moves, sequential kinds contribute zero; `input_column_word` recomputed procedurally from `(pos, word_index)` — no input-word transfer; `word_base` as 64-bit kernel argument; no refusal paths — 0/1 property proven host-side)
- [X] T010 [US1] Stream-ordered per-level launches + transfer in `src/logic/gpu_hip.cpp` (one HIP launch per compiled level into a single async stream over a `level-width × lanes` grid; device buffers persist across launches; image upload cached per topology epoch; async H2D/D2H overlap where the bench shows a win; host-side partial-word masking on readback; HIP errors ⇒ standing `Status`, never throws)
- [X] T011 [US1] Seam dispatch in `eval_block_bulk` in `include/wengine/logic/gpu_eval.hpp` (device policy + available backend + above cutoff ⇒ device path with `answered = kDevice`; all guards from T005 still fire host-side first; turn `tests/test_logic_gpu.cpp` device rows green on the RX 6800 and fix every divergence against the CPU reference)

**Checkpoint**: US1 fully functional — bulk device runs beat CPU wall time on the pinned host with `==` words; independently testable via `ctest -R logic_gpu`

---

## Phase 4: User Story 2 — CPU path stays the default and the reference (Priority: P1)

**Goal**: Default behavior byte-identical to today on every host; device support purely additive and optional

**Independent Test**: Full truth corpus + refusal/parity/round-trip cases pass with the device path disabled and on a ROCm-less build, word-for-word against the device-enabled build

### Tests for User Story 2 (write FIRST, ensure FAIL before T013)

- [X] T012 [P] [US2] Default-off verification cases in `tests/test_logic_gpu.cpp` (default policy ⇒ frozen serial words under every backend configuration; device-less stub build asserts identical words to the HIP build on the whole corpus)

### Implementation for User Story 2

- [X] T013 [US2] Additive opt-in flag on the truth path in `src/cli/commands/logic/truth.cpp` (maps onto `DevicePolicy`; absence maps to `kCpu`; serial emission unchanged; help text documents the flag; default invocations byte-identical)
- [X] T014 [US2] ROCm-less build verification via `CMakeLists.txt` configuration without ROCm (stub TU builds; full `ctest --output-on-failure` green; baseline GCC 13.3 zero new warnings; no new required dependency — `wengine_logic` stays `INTERFACE`, only the HIP TU links the ROCm runtime)
- [X] T015 [US2] Truth-loop driving in `src/cli/commands/logic/common.cpp` (device-policy plumbing from the flag; bulk batches emitted in ascending slice order through the existing serial emission code; guards run once before any batch)

**Checkpoint**: US1 AND US2 both work — opt-in device speed plus an untouched, portable default

---

## Phase 5: User Story 3 — Device unavailability and small work fall back loudly and safely (Priority: P1)

**Goal**: Missing device, unsuitable nets, and below-cutoff work never produce a partial or divergent table

**Independent Test**: Device-less requests, refusal-class nets, and small slice counts each return CPU-identical words marked CPU-answered or refuse loudly — never partial

### Tests for User Story 3 (write FIRST, ensure FAIL before T017–T018)

- [X] T016 [P] [US3] Fallback and refusal rows in `tests/test_logic_gpu.cpp` (matrix rows R1–R4: shared multi-attachment, live `kTbuf`, cycle/dangling, undersized scratch and out-of-range lanes assert identical loud refusals before any transfer; rows F1–F2: unavailable device and injected launch failure assert `answered = kCpu` with `==` words or a loud standing `Status`; cutoff boundary rows just-below/at/above)

### Implementation for User Story 3

- [X] T017 [US3] Bulk-cutoff routing in `include/wengine/logic/gpu_eval.hpp` (named cutoff constant seeded from measurement: `slice_count < cutoff` under device policy answers on the frozen CPU walk with `answered = kCpu`; transfer never paid for no win; cutoff value pinned in the benchmark record)
- [X] T018 [US3] Unavailable/failed-device rule in the seam dispatch in `include/wengine/logic/gpu_eval.hpp` (no capable device, failed launch, or exhausted device memory ⇒ CPU-identical completion with `answered = kCpu` or loud `kInvalidArgument`/`kInternal` decided host-side; answering path observable by the caller in every case)

**Checkpoint**: All three P1 stories independently functional — fast bulk path, frozen default, loud safe fallback

---

## Phase 6: User Story 4 — The win is measured at bulk scale and nothing else regresses (Priority: P2)

**Goal**: Committed, reproducible evidence for the device speedup with transfer included; no collateral regression

**Independent Test**: Shipped benchmarks run before/after show the bulk curve moved and every other stage stayed within noise

- [X] T019 [P] [US4] Bulk device section in `benchmarks/bench_logic.cpp` (slice-count sweep below/at/above cutoff on CPU and — where available — device paths; topology-upload, launch, and readback inside the timed region; warmup separated; opaque xorshift inputs; checksummed outputs)
- [X] T020 [P] [US4] 1M-gate bulk point in `benchmarks/bench_logic_scale.cpp` (same timing/opacity/checksum rules at 1M-gate scale; device-less hosts record CPU rows only)
- [X] T021 [US4] Benchmark record in `docs/benchmarks/logic-scale.md` (committed before/after numbers with environment pin plus device pin — RX 6800 board, ROCm/HIP version, `HIP_ARCHITECTURES` target; repetition/variance stated; full sweep re-run proving no other stage regressed beyond noise)

**Checkpoint**: US4 complete — the speedup claim is committed evidence, not assertion

---

## Phase 7: Polish & Cross-Cutting Concerns

**Purpose**: Documentation duties, audits, and end-to-end validation

- [X] T022 [P] Catalog audit pass via `docs/audit_catalogs.py` (new `test_logic_gpu`, bench sections, and example entries at zero missing/zero ghost anchors)
- [X] T023 [P] User-visible documentation updates for the additive truth flag (Run examples, module table, and test list per the README living-specification duty; Doxygen coverage for the two new headers so the docs build stays warning-clean)
- [X] T024 End-to-end `quickstart.md` validation in `specs/019-gpu-truth-eval/quickstart.md` (steps 1–5 on a device-capable and a device-less configuration; full `ctest --test-dir build --output-on-failure` green; no new compiler warnings)

---

## Dependencies & Execution Order

### Phase Dependencies

- **Setup (Phase 1)**: No dependencies — can start immediately
- **Foundational (Phase 2)**: Depends on Setup — BLOCKS all user stories (CPU default + stub fallback must exist first, per the spec's "CPU paths proven first" rule)
- **User Stories (Phase 3–6)**: All depend on Foundational completion
  - US1 (P1) → US2 (P1) → US3 (P1) in priority order; US4 (P2) last (needs the device path plus the cutoff to measure)
  - Stories can proceed in parallel once Foundational is done, except US4 needs US1+US3 behavior to exist
- **Polish (Phase 7)**: Depends on all desired user stories being complete

### User Story Dependencies

- **US1 (P1)**: After Foundational — no story dependencies; this is the MVP
- **US2 (P1)**: After Foundational — integrates with US1's entries (flag → policy) but testable via the CPU path alone
- **US3 (P1)**: After Foundational — builds on the US1 dispatch shape; testable via the stub backend alone
- **US4 (P2)**: After US1 + US3 — measures the paths and cutoff those stories create

### Within Each User Story

- Tests written FIRST and FAIL before implementation (T007 before T008–T011; T012 before T013; T016 before T017–T018)
- Headers before TU implementation (T002–T003 before T008–T010)
- Core device path before CLI driving (T008–T011 before T013/T015)
- Cutoff/fallback rules before their benchmark numbers (T017 before T019–T021)

### Parallel Opportunities

- T002 + T003: different headers, no shared dependencies
- T007 can start alongside T008–T010 file scaffolding (test pins the contract the TU implements)
- T012 alongside T013–T015 planning (test defines default-off before the flag exists)
- T016 alongside T017–T018 planning (refusal rows define the contract the dispatch implements)
- T019 + T020: different benchmark binaries/sections
- T022 + T023: docs vs audit script, no shared files

---

## Parallel Example: User Story 1

```bash
# Test contract and portable pieces together (different files, no ordering constraint):
Task: "Parity test skeleton in tests/test_logic_gpu.cpp"
Task: "Host-side topology image builder in src/logic/gpu_hip.cpp"
Task: "HIP kernel in src/logic/gpu_hip.cpp"   # same file as image builder — sequential with it, parallel with the test
```

## Parallel Example: User Story 3

```bash
Task: "Fallback and refusal rows in tests/test_logic_gpu.cpp"
Task: "Bulk-cutoff routing in include/wengine/logic/gpu_eval.hpp"   # different file, test-first contract
```

---

## Implementation Strategy

### MVP First (User Story 1 Only)

1. Complete Phase 1: Setup (lib skeleton, vocabulary + seam headers)
2. Complete Phase 2: Foundational (CPU default + stub fallback — the proven reference)
3. Complete Phase 3: US1 (HIP kernel, launches, dispatch, parity green on the RX 6800)
4. **STOP and VALIDATE**: `ctest -R logic_gpu` green; bulk run faster with `==` words
5. Demo: `logic truth <net>` vs `logic truth <net> --device` row-identical tables

### Incremental Delivery

1. Setup + Foundational → portable reference ready on every host
2. + US1 → faster bulk truth on the RX 6800 (MVP)
3. + US2 → additive CLI flag, default-off proven on device-less builds
4. + US3 → loud safe fallback + measured cutoff
5. + US4 → committed benchmark evidence
6. Each step adds value without breaking previous stories (CPU path frozen throughout)

### Parallel Team Strategy

With multiple developers (after Foundational):

- Developer A: US1 device path (T007–T011)
- Developer B: US2 CLI/default-off (T012–T015)
- Developer C: US3 fallback/cutoff (T016–T018)
- Converge on US4 measurement (T019–T021), then Polish together

---

## Notes

- [P] tasks = different files, no dependencies
- [Story] label maps each task to its user story for traceability
- Per-call `DevicePolicy` and observable `DeviceAnswer` — no globals, no `Netlist` fields, no `RunConfig` fields
- HIP specifics confined to `src/logic/gpu_hip.cpp`; a second backend later adds one TU, never touches callers
- Commit after each task or logical group; stop at any checkpoint to validate the story independently
