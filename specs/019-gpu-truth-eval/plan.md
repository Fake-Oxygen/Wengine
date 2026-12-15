# Implementation Plan: GPU Truth Eval (Opt-In Bulk Offload + CPU Fallback)

**Branch**: `019-gpu-truth-eval` | **Date**: 2026-11-24 | **Spec**: [spec.md](spec.md)

**Input**: Feature specification from `/specs/019-gpu-truth-eval/spec.md`

## Summary

The bit-parallel word evaluator loops over 64-row slices on the CPU (scalar-word, data-parallel 017, level-parallel/sharded 018) — at 1M-gate bulk scale the word-parallel shape (independent slices × independent same-level gates × branchless 64-bit ops) fits the RX 6800 better than any CPU axis. This feature adds an opt-in bulk device path: one stream-ordered HIP launch per compiled level over a (gates × slice-lanes) grid, input columns recomputed procedurally on the device, outputs read back in ascending slice order. The CPU path stays the frozen default and reference; HIP/ROCm support is an optional build/runtime capability behind a portable backend seam (vocabulary + interface headers stay hardware-free; exactly one replaceable TU knows HIP) that degrades to identical CPU words or a loud refusal — never a partial table. Every word stays bit-identical under either path (see research.md for the backend, kernel-shape, encoding, cutoff, and measurement decisions).

## Technical Context

**Language/Version**: C++20, GCC 13.3 baseline. Engine headers stay warning-clean under `-Wall -Wextra -Wpedantic -Wconversion
-Wshadow -Wnon-virtual-dtor` (the `wengine_cli` bar); the engine itself is header-only `INTERFACE` libraries plus one
small platform TU under the constitution's library-boundary exception.

**Primary Dependencies**: None new required. Optional device capability via HIP/ROCm used from exactly one
new TU (`src/logic/gpu_hip.cpp`, compiled with `hipcc` only when ROCm is detected — QUIET, never REQUIRED;
otherwise a stub TU reports unavailable). Only the HIP TU links the ROCm runtime. Engine headers never include
`<hip/...>`: the new `logic/gpu_eval.hpp` is vocabulary-only (policy enum, verdict enum, entry declarations, layout
constants) and `logic/gpu_backend.hpp` is the narrow backend seam (probe/upload/launch/readback in portable types),
mirroring how link headers stay transport-free while `src/link/*.cpp` owns
syscalls. Pinned device: AMD RX 6800 (RDNA2, 60 CUs, ROCm 7.2 — `rocminfo` on this host); `nvidia-smi` has no driver
behind it, so CUDA is not a candidate.

**Storage**: N/A (no serialization change; the device topology image and batch workspace are derived per call from the
compiled order, cached in caller-owned storage keyed to the topology epoch — never checkpointed, never in `Netlist`
equality, following the pool-workspace discipline).

**Testing**: Plain-`assert` binaries printing `test_x: OK`, registered with `add_executable` +
`target_link_libraries` + `add_test`; new `tests/test_logic_gpu.cpp` links `wengine_logic_gpu` (+
`wengine_test_assert`) and runs green with and without a capable device (device-less runs assert the CPU-fallback
verdicts). Parity matrix (contracts/parity-matrix.md): device-vs-CPU on every slice, scalar-vs-word, refusal
verdicts, tail/below-cutoff batches, degenerate nets, repeat determinism.

**Target Platform**: Linux host; serial default builds and runs everywhere with zero new required dependencies (the
GPU TU degrades to a stub; the device path reports unavailable at runtime). Device numbers are pinned to the
measured device (recorded in the benchmark record), never assumed portable.

**Project Type**: Header-only simulation-engine domain library (`wengine/logic`) + one optional platform TU + CLI
truth-loop edge + benchmarks.

**Performance Goals**: Lower wall time on a 1M-gate-scale bulk evaluation with the device path enabled vs the CPU
baseline, transfer included, by a stated committed factor; slice counts below the documented bulk cutoff stay on the
CPU (no transfer for no win); no other baseline stage regressed beyond noise.

**Constraints**: CPU steady state allocation-free and exception-free (device setup/transfer outside the CPU walks; no
per-gate/per-slice heap or throws); device failures surface as sticky `core::Status` through the standing vocabulary,
never thrown across the engine boundary and never as exceptions from the header; bit-exact outputs (`==`, never
`near()`); determinism intact (level order, ascending slice emission, procedural columns); engine performs no I/O;
guards fire host-side before any transfer; slice/batch index arithmetic stays exact (64-bit `word_index` kernel
argument, gate ordinals as 32-bit — both exact for every supported input count).

**Scale/Scope**: Vocabulary + seam headers + one HIP TU + one CMake STATIC lib + bulk entries beside the frozen serial
walk + truth-loop opt-in driving + one parity test + bench sections + benchmark-record update. No CLI
default-behavior change (additive opt-in control only), no serialization change, no GUI/TUI change, no `Snapshot`
growth, optimizer equivalence checks stay on the frozen entries.

## Constitution Check

*GATE: Must pass before Phase 0 research. Re-check after Phase 1 design.*

- [x] **I. Correctness**: Gate truth spelled once (`apply_gate_words` semantics compiled verbatim into the kernel
  source); expected values come from the independent reference (frozen CPU entries + scalar `solve`), never from the
  device path. Bit-exact `==` throughout — no tolerances involved. Four-value/topology guards fire host-side before
  any transfer, so the device never observes X/Z.
- [x] **II. Determinism**: Traversal order (compiled level order), row/lane convention, output/emission order, and
  masking untouched; each (gate, slice-lane) writes a disjoint word and levels commit in order ⇒ device scheduling
  never shows in outputs; repeated runs bit-identical. Stable identities untouched; serialization untouched.
- [x] **III. Testing**: Multi-boundary (evaluator result → CLI truth representation → re-read parity corpus); new
  `test_*` links `wengine_test_assert`; suite builds and runs without a device, without ROCm, and without
  GUI/ROS; device-needing assertions are fallback-verdict assertions on device-less hosts, never skips pretending to
  be coverage.
- [x] **IV. Measured performance**: Cites the committed 015/016/017/018 baseline as the hotspot evidence; smallest
  change (one vocabulary header + one TU + additive bulk entries + loop-edge driving); opaque bench inputs +
  checksums retained; transfer included in the device number; re-run committed beside baseline.
- [x] **V. Minimal scope / dependencies**: Header-only preserved except the one justified platform TU (HIP library
  boundary — same exception class as SHM syscalls, YAML store, Lua runtime); dependency direction untouched
  (`logic → core`, `cli → logic` consumption only; headers stay HIP-free — the seam keeps a second backend additive);
  existing signatures frozen; no unrelated cleanup.

Post-design re-check (2026-11-24): design holds all gates — two vocabulary/seam headers + one optional HIP TU in a
new STATIC
lib, no new required dependency (ROCm detection QUIET, stub TU otherwise), no signature change to existing
entries, guards fire host-side before any transfer, answering path observable, measurement follows the standing
bench record with transfer included. No violations to justify; Complexity Tracking stays empty.

## Project Structure

### Documentation (this feature)

```text
specs/019-gpu-truth-eval/
├── plan.md              # This file (/speckit.plan command output)
├── research.md          # Phase 0 output (/speckit.plan command)
├── data-model.md        # Phase 1 output (/speckit.plan command)
├── quickstart.md        # Phase 1 output (/speckit.plan command)
├── contracts/           # Phase 1 output (/speckit.plan command)
│   ├── device-eval-api.md
│   └── parity-matrix.md
└── tasks.md             # Phase 2 output (/speckit.tasks command - NOT created by /speckit.plan)
```

### Source Code (repository root)

```text
include/wengine/logic/
├── gpu_eval.hpp            # vocabulary-only header: policy/verdict enums, entry decls, layout constants (no <hip/...>)
└── gpu_backend.hpp         # narrow backend seam: probe/upload/launch/readback in portable types (no <hip/...>)

src/logic/
└── gpu_hip.cpp             # the one hardware TU: HIP kernel, stream, transfer, launch, error translation (stub when no ROCm)

tests/
└── test_logic_gpu.cpp      # parity corpus: device-vs-CPU per slice, refusals, tail/cutoff, degenerate, determinism

benchmarks/
├── bench_logic.cpp         # bulk-device section (transfer-included) beside the CPU word sections
└── bench_logic_scale.cpp   # 1M-gate bulk point for the committed record

src/cli/commands/logic/
├── truth.cpp               # opt-in device control (default serial), serial emission unchanged
└── common.cpp              # truth-loop driving: guards once, bulk batches, ascending emission

docs/benchmarks/
└── logic-scale.md          # before/after wall-time numbers + environment AND device pin
```

**Structure Decision**: Single-project header-only layout extended by the constitution's library-boundary exception —
the feature lives in the existing logic-domain headers plus one new optional TU and their existing callers, following
the established seam ownership (`topo.hpp` owns level order → per-level launches; `eval.hpp` owns the CPU walks;
`gpu_eval.hpp`/`gpu_backend.hpp` + `gpu_hip.cpp` own the device vocabulary/seam/platform split like `link` headers vs `src/link/*.cpp`;
`truth.cpp`/`common.cpp` own streaming emission). No new directories in source.

## Complexity Tracking

> Fill ONLY if Constitution Check has violations that must be justified

(none — no violations)
