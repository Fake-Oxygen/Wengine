# Research: GPU Truth Eval (Opt-In Bulk Offload + CPU Fallback)

**Date**: 2026-11-24 | **Spec**: [spec.md](spec.md) | **Plan**: [plan.md](plan.md)

All unknowns resolved below. No NEEDS CLARIFICATION remains.

## R1 — Device backend: HIP/ROCm for the RX 6800 behind a portable backend seam

**Decision**: The device capability targets the pinned RX 6800 through HIP/ROCm (ROCm 7.2, `hipcc` present on this
host; `rocminfo` reports the RX 6800 GPU with 60 CUs). Architecture isolates hardware specifics in three layers:

1. `logic/gpu_eval.hpp` — portable vocabulary only: policy/verdict enums, bulk entry declarations, topology-image
   layout constants. No HIP, no OpenCL, no vendor headers, no I/O — consumable from any TU on any host.
2. `logic/gpu_backend.hpp` — narrow backend seam: a small interface (probe/init, upload image, launch level range,
   read back outputs, last-error as `core::Status`) spoken in portable types (`span<uint64_t>`, `Status`, plain
   structs). The interface is batch/level-granular, so dispatch cost never touches the per-gate hot path. Adding a
   future backend means adding one TU that implements the seam plus one registration line — never touching the
   vocabulary header, the evaluator, or callers.
3. `src/logic/gpu_hip.cpp` — the only TU that includes `<hip/hip_runtime.h>`: kernel source, stream management,
   transfer, launch, and error translation (HIP errors ⇒ standing `Status`, never throws). Compiled with `hipcc`
   only when ROCm is detected; otherwise a stub TU implementing the same seam reports unavailable, so every caller
   falls back to identical CPU words.

The bulk entries (`eval_block_bulk`) program against the seam, never against HIP directly — the day a second backend
exists, selection is a runtime choice behind the same entries. Host evidence: `hipcc`/`rocminfo` present, RX 6800
visible; `nvidia-smi` has no driver behind it, so CUDA is not a candidate anywhere in this plan.

**Rationale**: The user pins the RX 6800 and permits ROCm, and HIP is the path that uses its full potential (native
64-bit ops, async streams, occupancy across 60 CUs, RDNA2-tuned launch geometry) instead of the lowest-common-denominator
OpenCL 1.2 subset. The seam answers the portability objection structurally rather than verbally: hardware knowledge
lives in exactly one replaceable TU, the engine headers stay hardware-free per constitution V (same exception class
as `src/link/*.cpp`, the YAML store, and the Lua runtime), and builds without ROCm configure, build, and test
identically through the stub. No link-time ROCm dependency for non-HIP consumers: only the HIP TU links the ROCm
runtime; everything else links the seam library.

**Alternatives considered**:
- *Vendor-neutral OpenCL 1.2 via dlopen (previous decision)*: set aside — it deliberately leaves RX 6800 potential
  on the table (1.2 feature ceiling, ICD indirection, no RDNA2 tuning) to buy portability the user did not ask for.
  The seam preserves the option: an OpenCL TU can implement the same interface later without touching callers.
- *CUDA (`nvcc`, `libcuda`)*: rejected — wrong vendor for the pinned RX 6800; no NVIDIA driver on this host, so
  CUDA numbers could not be reproduced here.
- *Vulkan compute*: rejected — far more host boilerplate for a kernel that needs none of it, with no performance
  argument over HIP on AMD hardware.
- *SYCL*: rejected — compiler fork (DPC++/hipSYCL pinning) for unmeasured gain over HIP C++-like kernels the team
  can read in one screen.
- *HIP calls inline in `eval.hpp`*: rejected — puts a vendor SDK include and runtime linkage into the header-only
  engine, violating constitution V and breaking every device-less build.

## R2 — Kernel shape: one HIP kernel, one stream-ordered launch per compiled level

**Decision**: A single HIP kernel evaluates one compiled level: a 1D grid over `level-width × lanes`, each thread
computing one gate's word for one slice-lane with the same branchless fold as `apply_gate_words` (AND/OR/XOR folds
with NAND/NOR/XNOR negation, NOT/BUF moves, sequential kinds contribute zero). The host loops over compiled levels in
ascending order (reusing the `topo::level_ranges` seam from 018), enqueuing one kernel launch per level into a single
async stream, with device buffers persisting across the launches of one bulk batch; `word_base` rides as a kernel
argument and input columns recompute procedurally on-device (R3). One launch per level — not one launch per batch —
because cross-block synchronization inside one kernel is the fragile path; stream-ordered per-level launches are the
portable join and reuse the proven 018 level-range vocabulary instead of inventing a second ordering story. Launch
geometry targets the RX 6800 (RDNA2, 60 CUs): 1M-gate × many-lane grids saturate the device with room to spare, and
block size / occupancy tuning is a measured bench parameter, not a correctness property.

**Rationale**: Levels are the independence boundary the whole logic domain already proves (same level ⇒ no data edge),
so per-level launches keep the determinism argument identical to 018: each (gate, lane) writes a disjoint word and
the next level launches only after the prior committed. For the target shape (wide levels, deep bulk — few levels,
many gates × many lanes) launch count is small and amortized; deep-chain nets stay on the CPU path via the cutoff
(R5) because per-level launch overhead is exactly what the cutoff measures against. One kernel source (no per-net
codegen, no runtime compiler flags beyond the pinned build target) keeps the device half auditable and the build
warning-clean.

**Alternatives considered**:
- *One kernel with the level loop inside (grid-wide barrier between levels)*: rejected — in-kernel grid sync
  (cooperative launch) couples correctness to launch-configuration limits and driver support; stream-ordered
  host-side joins are unconditional.
- *Per-net generated kernel (unrolled gates)*: rejected — runtime codegen per topology is a new failure/ordering
  surface with unmeasured payoff; the table-driven kernel (topology as data, R4) evaluates any net with one vetted
  source.
- *One launch per (gate, slice)*: rejected — launch overhead per gate-word dwarfs the op cost; bulk exists precisely
  to amortize launches over the batch.

## R3 — Input columns are procedural on the device: no input-word transfer

**Decision**: `input_column_word(pos, word_index)` is a pure closed form of its two arguments (standing contract in
`block_interface.hpp`), so the HIP kernel recomputes it from the same spelling compiled into the kernel — the host
transfers no input words at all. Per bulk batch the host transfers once: the compact topology image (R4, cached per
topology epoch so repeated batches on an unmutated netlist skip re-upload) plus `word_base`; the device returns the
output words. Async H2D/D2H on the same stream overlap the next batch's upload with the current batch's compute where
the bench shows it wins; the committed number always includes the full transfer. Transfer cost in the committed
number is therefore (amortized topology upload) + (output readback).

**Rationale**: This is what makes the transfer math winnable at 1M-gate scale: inputs for a bulk batch would be
`n_inputs × lanes` words of redundant data (every word is a pure function of two scalars), while outputs are the only
genuinely new information. Recomputing columns on-device is also exactness-free — the same bit pattern by
construction, proved by the parity corpus rather than by float-style tolerance. Pull-idle constants ride the topology
image (R4), so terminated dangling inputs resolve identically without a transfer.

**Alternatives considered**:
- *Upload precomputed input columns*: rejected — multiplies transfer by the input count for bit-identical results;
  the one case it could win (tiny input counts where columns are trivially compressible) is unmeasured and the
  procedural path is already exact there too.

## R4 — Topology as data: compact per-gate encoding uploaded once per epoch

**Decision**: The device image is three flat arrays over the compiled level order: per-gate `kind` byte + `input_count`,
per-input source selector (wired ⇒ driver gate ordinal in level order; block input ⇒ `~ordinal`; pulled-terminated ⇒
idle constant selector), and per-level `(begin, end)` cuts. Gate ordinals are 32-bit (exact for every net: live gates
≤ `kMaxGates` = 2²⁰); `word_base`/`word_index` are 64-bit kernel arguments (exact for every supported input
count, including 31+ where every slice is accepted). Guards that the CPU entries enforce — `shared_word_blocked`,
`has_buffer_gates`, X/Z block inputs, topology defects, scratch/output sizes, the `n_inputs < 31` range rule — all
run host-side *before* any transfer or launch, so the kernel contains no refusal paths: it assumes the 0/1 property
its callers already proved. Partial-word masking and tail-lane handling run host-side on readback with the standing
spelling (device lanes for don't-care rows are masked, never trusted).

**Rationale**: Data-not-codegen keeps one vetted kernel for all nets (R2); 32/64-bit index widths make "no truncation
or wrap" (spec FR-009) a type-level property instead of a test-only hope. Guard-before-transfer is what keeps refusal
verdicts observably identical and keeps X/Z off the device entirely (spec FR-006). Host-side masking on readback
means the kernel never branches on input counts — the partial-word contract stays in the one place that already owns
it.

**Alternatives considered**:
- *Device-side guards (kernel refuses four-value nets)*: rejected — pushes the failure vocabulary across the
  host/device boundary and lets X/Z reach device memory; the host already proves the 0/1 property for free.
- *16-bit gate ordinals*: rejected — saves negligible transfer while risking truncation at exactly the 1M-gate scale
  this feature targets.

## R5 — Selection and cutoff: explicit opt-in, observable answer, measured cutoff

**Decision**: New bulk entries take an explicit device-policy value (default = CPU; opt-in = device-may-answer) and
report an answering-path verdict the caller can read (CPU-answered vs device-answered vs loud refusal) — selection is
a per-call value, never a global, never a `Netlist` field, never a `RunConfig` field (logic owns no `RunConfig`
section). A documented bulk cutoff (minimum slice count for device launch, seeded from measurement during
implementation and pinned in the benchmark record) routes small work to the CPU path even when the device is
requested, so transfer is never paid for no win. `policy == device` with no capable device, failed build/launch, or
exhausted device memory ⇒ CPU-identical completion or loud `kInvalidArgument`/`kInternal` through the standing
vocabulary — decided host-side before any partial result can form.

**Rationale**: Per-call policy keeps determinism reviewable (no hidden global device state) and makes US3's three
cases (no device / unsuitable net / too-small work) each a pinned parity-test row instead of a log message. The
cutoff is a measured number, not a guess: the bench section (R7) sweeps slice counts so the committed value is the
crossover the record shows, and other hosts re-sweep rather than inherit it blindly.

**Alternatives considered**:
- *Global "use GPU" flag*: rejected — hidden execution state the parity corpus cannot pin per call; risks silent
  semantic drift for all existing callers, the same reason 018 rejected a global worker setting.
- *Heuristic auto-dispatch (always pick the faster path)*: rejected — "faster" is host- and net-dependent and
  unmeasurable at the call site; explicit opt-in plus a documented cutoff is reviewable where a heuristic is a guess.

## R6 — Build plumbing: new STATIC lib, header-guarded TU, no consumer churn

**Decision**: CMake gains `wengine_logic_gpu` (STATIC: the seam + `src/logic/gpu_hip.cpp`, strict warnings like
`wengine_cli`), linked by `wengine_cli` beside `wengine_logic_yaml` and by the new test/bench targets; engine
`wengine_logic` stays `INTERFACE`. ROCm detection is QUIET and never REQUIRED (`hipcc` presence / HIP language check);
when ROCm is absent the same lib builds the stub TU, so the entry reports unavailable before any work. Only the HIP TU
links the ROCm runtime and only it is compiled with `hipcc` (single file, `HIP_ARCHITECTURES` pinned to the RX 6800
target family — gfx1030 — with the pinned value recorded beside the benchmark record, not assumed portable).
`logic/gpu_eval.hpp` (vocabulary-only, no `<hip/...>`, no I/O) plus `logic/gpu_backend.hpp` (seam interface, likewise
hardware-free) are the only new engine headers — the portability rule holds: a future backend adds a TU that
implements the seam, never touching the headers. Registry-size `static_assert`s are unaffected (no new
CLI command: the `truth` verb gains an additive `--device`-style opt-in flag through the existing option plumbing,
defaults preserving today's invocations byte-for-byte).

**Rationale**: This mirrors the repo's proven optional-capability shape (SDL2 plot hint, ncurses TUI fallback,
`wengine_logic_yaml` seam) with one stricter property: not even a *build-time* requirement. Consumers outside
`logic`/`cli-truth`/bench never change; optimizer equivalence checks stay on the frozen CPU entries.

## R7 — Measurement: transfer-included bulk section, pinned device, full-sweep re-run

**Decision**: Before-numbers are the committed 015/016/017/018 figures on the pinned bench preset
(`--preset bench`, opaque xorshift construction, checksummed outputs). A new `bench_logic` bulk section evaluates a
1M-gate-scale net over a slice-count sweep (below-cutoff, at-cutoff, bulk) on the CPU path and — where available —
the device path, with topology-upload, launch, and readback all inside the timed region (warmup separated: first
upload + first build excluded from steady state exactly like first-compile is today). Every row carries the committed
grammar (median/min, footprint, checksum) plus device identity (board, ROCm/HIP version, target arch); the committed
record lands in `docs/benchmarks/logic-scale.md` beside the CPU baseline with repetition/variance stated, and the
full sweep re-run proves no other stage regressed. Device-less hosts run the same binary and record CPU rows only.

**Alternatives considered**:
- *Separate device benchmark binary*: rejected — same-net same-slice comparability is stronger inside one binary; a
  second binary doubles the `docs/audit_catalogs.py` audit surface (same argument as 017 R7).
- *Excluding transfer from the device number*: rejected — transfer is the cost the cutoff exists to amortize;
  excluding it would make the cutoff unmeasurable and the speedup claim dishonest.
