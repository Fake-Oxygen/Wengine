# Logic-gate module (`logic`) — design guidelines

Status: draft scaffold (2026-10-23). No behavior wired yet; see Plane epic
`logic-gates` (parent) + LOGIC-* children for build order.

## 1. What ships in v1

- In-process `logic` module: add/list/wire/reset logic gates, solve the
  combinational block, print/stream its truth table, optimize it
  (De Morgan → NAND-only + constant folding + dead-gate elimination),
  draw it (interactive ImGui canvas with zoom/pan, `--out bmp` file
  export),
  save/restore the workspace as versioned YAML, import the documented
  Verilog subset (LOGIC-V2-IO1, §12), export simulatable Verilog
  (LOGIC-V2-IO2, §12), import the documented VHDL subset
  (LOGIC-V2-IO3, §12), and step sequential
  logic: `add DFF`/`DLATCH` with named pins, `poke` stimulus,
  `step` clock advances, `peek` flop readback (all headless).
- Generic reusable sub-shell framework (`cli/subshell.hpp`): `logic` is
  the first consumer, future modules reuse it unchanged.
- CLI-only in v1. Every feature is reachable from the CLI (REPL +
  headless one-shot). GUI arrives later against the same engine headers.

## 2. Architecture

```text
include/wengine/logic/types.hpp    GateKind, LogicValue, Netlist (SoA, header-only)
include/wengine/logic/eval.hpp     topological order + bit-parallel combinational eval
include/wengine/logic/optimize.hpp De Morgan / NAND-only / fold / DCE (pure, returns new Netlist)
include/wengine/logic/truth.hpp    bounded truth-table streaming (never unbounded print)
src/logic/yaml_store.cpp           versioned workspace save/load (the ONE TU allowed
                                   to know yaml-cpp exists; engine headers stay yaml-free)
include/wengine/logic/verilog.hpp  Verilog-subset importer+exporter seam (parse_verilog / export_verilog)
src/logic/verilog.cpp              the importer TU (own STATIC target, no third-party dep)
src/logic/verilog_export.cpp       the exporter TU (same STATIC target)
include/wengine/logic/vhdl.hpp     VHDL-subset importer seam (parse_vhdl)
src/logic/vhdl.cpp                 the VHDL importer TU (own STATIC target, no third-party dep)
src/logic/hdl_builder.hpp          internal Netlist construction shared by both HDL importers
                                   (constants, deferred edges, taps/ties, finishing); grammars stay separate
include/wengine/cli/subshell.hpp   generic module sub-shell (prompt, dispatch, scoped completion)
src/cli/commands/logic.cpp         LogicSpec + module registry wiring (thin adapter, owns iostream)
```

Dependency direction (extends AGENTS.md §4, never reversed):

```text
logic -> units? (no: pure bits, no dimensions), core/status (Status/Result only)
cli   -> logic, core   (adapter only)
```

Engine stays header-only (`INTERFACE`, like solvers). Only the raster
TUs (`src/cli/logic_draw_sdl.cpp` for the headless BMP export,
`src/cli/logic_draw_imgui.cpp` for the interactive canvas) and the YAML
file I/O TU are `.cpp` — same justification as `src/link/*.cpp`
(syscalls / display calls cannot live in headers). Layout math (layered
columns + Manhattan wires) is a pure header function with a unit test;
both raster paths consume it without changing it.

## 3. CLI sub-shell contract (generic, reused by future modules)

- Top-level `logic` command has **two modes**:
  - Bare `logic` in the REPL → enters the module session: prompt becomes
    `[logic]> `, only the module registry completes, `help` lists only
    module verbs. `back` (plus `exit`/`quit` inside the session) leaves
    the session; only the outer `exit` quits the app.
  - `logic <verb> [args...]` headless / piped → one-shot dispatch to the
    **same** module registry, no session entered. This keeps scripts,
    pipes, `--tui` parity, and tests working without a TTY.
- Implementation: `cli/subshell.hpp` owns a `SubShell` runner
  (prompt string + `span<const CommandDef>` + session state pointer).
  `Shell` owns a session stack; module entry is handled in `Shell`
  (like `help`/`exit` builtins), **not** inside `Spec::run`, because
  `run(ArgCursor&, ostream&)` has no `istream` access. `Spec::run` with
  empty args returns a dedicated `kEnterSubShell` request code the Shell
  interprets — no signature change to the `Registry` concept.
- Completion scoping: inside the session, `complete_line` is called with
  the **module** registry, never `CliRegistry`. Pinned by a test
  (`complete_line("[logic] ...", module_registry)` == session behavior).
- TUI: no TUI changes needed — one-shot `logic <verb>` lines execute via
  the existing `Shell::execute` path byte-identically (same rule as all
  commands). Interactive session entry under `--tui` is rejected loudly
  until a TUI session-pane task is scheduled (do not block v1 on it).
- Determinism: session vs one-shot dispatch is a pure routing choice;
  engine results are identical either way (same Netlist → same eval).

## 4. Netlist model (engine)

- `GateKind`: `AND OR NAND NOR XOR XNOR NOT BUF` (append-only enum;
  `XNOR` = `NOT(XOR)` internally, `BUF` needed as an optimizer output)
  plus sequential `DFF` (=16, edge-triggered D+CLK), `DLATCH`
  (=17, level-sensitive D+EN: transparent/frozen, see below), `JK`
  (=18, edge-triggered J+K+CLK), `T` (=19, edge-triggered T+CLK) and
  `SRLATCH` (=20, level-sensitive S+R: set/reset/hold, S=R=1 illegal).
  `add DFF`/`add DLATCH`/`add JK`/`add T`/`add SRLATCH` create them with
  per-kind never-reused counters, same as combinational gates.
  `add DFF` makes a bare 2-input flop by default; `add DFF --inputs 5`
  makes the full control set (D/CLK/RST/SET/EN: async reset/set + clock
  enable) for counters/FSMs; `add JK` makes a fixed 3-input flop,
  `add T` and `add SRLATCH` fixed 2-input latches/flops.
- `kMaxInputs = 8`. `NOT`/`BUF` take exactly 1 input; `DLATCH`
  takes exactly 2; `DFF` takes 2 or 5; `T` takes exactly 2; `JK` takes
  exactly 3; `SRLATCH` takes exactly 2; the rest 2..8.
- Identity: per-kind monotonic counters, never reused
  (`AND1, AND2, …`, `NOT5, …`), slots recycle — same convention as
  signal serials (AGENTS.md §8). Display names use kind+counter;
  internals use dense slot indices.
- Pins: `<NAME>.Y` (output) or `<NAME>.<1..k>` (input), e.g. `AND2.Y`,
  `NOR1.1`. Parsing is a pure `parse_pin(text) -> Result<PinRef>`.
  Sequential gates additionally accept named pins (case-insensitive):
  `DFF1.D`, `DFF1.CLK`, `DFF1.Q`, `DLATCH1.D`, `DLATCH1.EN`, `DFF1.NQ`,
  `JK1.J`, `JK1.K`, `JK1.CLK`, `JK1.Q`, `JK1.NQ`, `T1.T`, `T1.CLK`,
  `T1.Q`, `T1.NQ`, `SRLATCH1.S`, `SRLATCH1.R`, `SRLATCH1.Q`,
  `SRLATCH1.NQ`,
  plus `DFF1.RST`, `DFF1.SET`, `DFF1.EN` on full-control (5-input) flops;
  numeric aliases (`DFF1.1`, `DFF1.Y`, `DFF1.3`) keep working, and canonical
  display (`list`, YAML, step/poke/peek reports) uses the named forms.
  Named pins on combinational gates are usage errors. Control names on
  bare 2-input flops are rejected like out-of-range numerics, as are
  kind-foreign names (`D` on a JK flop, `J` on a DFF).
- Every flop exposes a second output `NQ` (negated Q, read live as NOT Q
  with zero stored state). `NQ` wires like any output (`wire DFF1.NQ
  AND1.1`); sinks read the inverted value at every evaluation (scalar,
  bit-parallel, and sequential stepping). `output_fanout` keeps Q-only
  semantics; a parallel `nq_fanout` plus per-sink polarity track NQ
  edges. Dangling `NQ` is ignored by default (stays out of listings
  and block outputs until explicitly `use`d or wired — most flops
  never use it); `ignore`/`use` accept `DFF1.NQ` via a parallel ignore
  flag. `peek` prints both (`DFF1.Q=1 NQ=0 (serial 0)`) regardless of
  the flag, since it reads clocked state directly.
- DFF control set (minimum viable flop for counters/FSMs): 5-input
  flops (`D`=0, `CLK`=1, `RST`=2, `SET`=3, `EN`=4) resolve with total
  priority `RST (async) > SET (async) > EN-hold (sync) > D capture`;
  simultaneous RST+SET reads Q=0 (reset wins). `RST`/`SET` take effect
  immediately (no clock advance; `poke`/`wire`/`tie`/`load` apply them at
  once and `step` applies them before edging). `EN=0` holds Q across
  edges; unconnected RST/SET read 0 (inactive) and unconnected EN reads
  1 (enabled), so bare and dangling-control flops behave exactly as
  before. Async forces are global (every live flop, slot order);
  EN-hold/D-capture stay per stepped clock-domain member.
  Level latches (no clock advance required, no clock domain): 2-input
  DLATCH (`D`=0, `EN`=1) is transparent while `EN` is active (Q follows
  D at once) and frozen while `EN` is released (Q holds across input
  changes and advances; re-asserting EN resumes tracking); 2-input
  SRLATCH (`S`=0, `R`=1) sets on `S` alone (Q=1), resets on `R` alone
  (Q=0), and holds on neither (memory). `S=R=1` is illegal and refused
  loudly with state unchanged on every entry path (direct drive, wired
  net, tied class, loaded file). Both resolve outside advances
  (`poke`/`wire`/`tie`/`load` settle them at once; `step` re-settles
  before edging), hold through `step` per the rule, read dangling pins
  as 0 (hold), and power on at Q=0.
- JK/T flop kinds (classic counters/dividers without DFF emulation):
  3-input JK flops (`J`=0, `K`=1, `CLK`=2) resolve per edge from pre-edge
  Q as `J=0,K=0` hold / `J=0,K=1` reset (Q=0) / `J=1,K=0` set (Q=1) /
  `J=1,K=1` toggle; 2-input T flops (`T`=0, `CLK`=1) hold on `T=0` and
  toggle on `T=1`. Both are synchronous-only (no async pins; hold is
  `J=K=0` / `T=0`), ride the same stepper and verbs as DFF/DLATCH
  (poke/wire/peek/save-load, NQ polarity, dangling-reads-inactive, X/Z
  loud), and power on at Q=0. Level latches ride the same verbs with
  immediate (no-advance) visibility and the S=R=1 refusal above.
- Wires: single-driver rule (one wire per destination input, like real
  hardware); re-wiring an occupied input is a loud usage error, never a
  silent overwrite. Fan-out is unlimited (one output → many inputs).
  A destination input can be explicitly marked shared
  (`wire --shared`, cleared by `unshare` once ≤1 driver remains): the
  per-input opt-in lifts the rule for exactly that input, admitting up
  to 4 drivers whose present values resolve through the shipped
  four-value funnel (agreement → level, low-vs-high → X, empty → Z)
  with per-net contention counted loudly in `solve`/`step` readback.
  Enable-gated buffers (`add TBUF`, exactly 2 inputs: pin 1 = data,
  pin 2 = active-high enable) wire like any gate; while enabled the
  output drives the data level, while released it drives Z into the
  funnel (transparent like an undriven net, loud at level consumers).
  Per-input pulls (`pull <TO.i> up|down`, cleared by `unpull`, default
  none) name the idle level of an all-floating net (up → 1, down → 0,
  none → Z); driven nets ignore the pull, and contention counts before
  the pull map, so a pull never creates or masks one. Pulls and
  ties/ignores are disjoint (both directions fail loudly).
  Cycles are rejected at `wire` time via incremental DFS that is
  flop-aware: edges into sequential-gate inputs never close a cycle
  (flop Q outputs break loops), so legal feedback (`DFF Q -> comb ->
  D`) wires in D-input-first order while pure combinational cycles
  still fail loudly.
- Block interface: derived on demand, never stored — dangling inputs and
  dangling outputs become the block's inputs/outputs in slot order,
  minus pins marked `ignore`. `ignore <pin>` / `use <pin>` toggles the
  mark. A pulled dangling input is terminated (resolves to its idle
  level, never a block input — `poke` refuses it as non-block). `list`
  shows gates + wires + derived interface + ignored pins.
- Tied inputs (input-input shorts as first-class nets): `tie A.1 B.2`
  merges two dangling input pins into one net, `untie A.1` removes one
  pin from its class. Equivalence classes are stored as a star in
  `Netlist::tie_rep` (0 == singleton, else leader+1); the canonical rep
  is the lowest (slot, input) and enumeration is slot order, so the
  interface counts one block input per class (leaders only). Both pins
  must dangle and be non-ignored — tying (or untying) wired/ignored/
  output pins, or tying a pin to itself, fails loudly; tying is
  idempotent within a class. `wire`/`ignore` on a tied pin fail loudly
  (untie first). `remove` detaches the gate's pins (survivors re-elect
  the lowest survivor), `reset` clears every class, and `list` shows one
  `A.1 = B.2` line per group. Standard patterns like NAND-with-pinned-
  together-inputs (NOT via NAND(a,a), AND via double inversion) are
  therefore directly usable: the tied truth table matches the replicated
  untied truth (each tied column fans out to its members).

## 5. Evaluation (perf core)

- Topology compiled once per mutation (`wire`/`add`/`remove` dirty flag):
  Kahn's algorithm over slot order → deterministic level order, cycle
  check included. Steady-state `solve` never re-sorts. The compiled
  cache is keyed by edge filter (`kAll` vs `kCombOnly`), so a
  combinational-only compile never satisfies an all-edges request.
- Derived indexes (016, never serialized, rebuilt lazily after load):
  a per-driver successor adjacency backing the Kahn drain, the
  wire-time cycle probe, gate removal, and driver rewiring; a
  per-leader tie-class member index behind tie enumeration; a
  free-slot min-heap behind gate allocation (identical slots as the
  lowest-free scan); per-driver shared-feeder counters behind the 011
  freeze predicates. Every index is maintained incrementally by the
  mutation seam at a cost proportional to the mutation; bulk writers
  (checkpoints, YAML, O2 fresh builds, reset) rebuild once. All
  consumer-visible outputs are bit-identical to the pre-index scans
  (pinned by `test_logic_adjacency`).
- Bit-parallel truth evaluation: pack up to 64 input assignments into one
  `uint64_t` word per net; each gate is one branchless word op
  (`& | ^ ~`) over the whole column. Cost is
  `O(gates × 2^n / 64)` word-ops, allocation-free after warmup
  (caller-owned scratch, same pattern as `fill_snapshot`).
  Scalar single-assignment `solve` reuses the same level order with a
  small stack array (no heap).
- `NOT`/`BUF` fold into the word op (no extra pass). `XOR` with >2
  inputs is defined as odd-parity (documented; matches 74-series cascade
  semantics only for 2 inputs — the usage text says so).
- Tied inputs share one column: scalar `solve` feeds the class leader's
  value to every member pin, and bit-parallel eval materializes one
  input-column word per class (members read the leader's word), so both
  paths stay bit-exact under the same row convention.
- Benchmark before optimizing further: `bench_logic`
  (ns/gate-word over a live Netlist, opaque depth/width args). SIMD
  intrinsics only on measured hot paths, never speculative.

## 6. Optimize

Levels, explicit and composable (`optimize [--to nand] [--level O1]`):

- O0: constant folding (`AND(x,0)→0`) + double-negation + identity
  (`AND(x,1)→x`, `OR(x,0)→x`) + dead-gate elimination (unreachable from
  any block output) + exact truth-table simplification for small blocks
  (n≤10, m≤16, no hidden outputs): detects semantic constants
  (contradictions like `x & ~x == 0` that structural folding misses) and
  dead inputs (inputs that never affect any output), collapses constants
  to canonical form and ties dead inputs off to 0. Always safe, always on.
  Never grows the net (gates_after <= gates_before).
- O1: O0 + De Morgan push (`NOT(AND)→NAND`, `NOT(OR)→NOR`, bubble pushing) —
  canonical form, still mixed gates.
- O2 (`--to nand`): full NAND-only (or `--to nor`) conversion. Small blocks
  (n≤8, m≤8, no hidden outputs) use exact two-level resynthesis
  (Quine-McCluskey + greedy cover, SOP for NAND / POS for NOR) with shared
  input inverters and globally tied dangling pins (one block input per
  variable, so the interface stays stable instead of duplicating pins for
  inversion); the caller picks the smaller of structural De Morgan vs
  minimized (gates, then inputs), so repeated O2 toggles (NAND<->NOR) stay
  near-optimal instead of 4x per toggle (e.g. `OR` 1→3→2→3→2 stable, not
  1→3→8→17). Large blocks fall back to structural De Morgan + duality with
  vocabulary-preserving cleanup (shared wired-gate dedup + internal
  double-inverter cancellation + DCE, all keep all-NAND/all-NOR and never
  merge sinks). Constant gates reuse a shared pool (internal share, sinks
  get dedicated outputs, so 1-gate constants stay at 1-2 gates, not 4+).
  Gate count may still grow for large/complex nets; the report prints
  before/after counts so the trade-off is visible, never hidden.
- Optimizer is pure: `optimize(netlist, opts) -> Netlist` (new object,
  input untouched). Loud on overflow (>existing slot cap); never
  silently drops gates. Optimizing twice is idempotent.
- Sequential nets (flop/latch gates) are opaque barriers at every level:
  no pass reads through, folds through, rewrites, or deletes a state
  element (`DFF`/`DLATCH`/`JK`/`T`/`SRLATCH`). DCE roots include every
  live sequential gate (an unobserved flop is never dead — state readback
  observes it outside the block interface, so closed state clusters with
  no block-output path survive). Constant reasoning stops at barrier pins
  (flop outputs always classify as varying, never constant). `BUF`/`NOT`
  bypass, bubble-push fusion, structural dedup, and double-inverter
  cancellation never rewire a sequential-gate input pin (a redundant gate
  feeding only a flop survives). The exact truth-table pass skips
  sequential nets entirely (block tables are history-dependent; `solve`
  reads flop outputs as `kLow`). O2 carries state elements verbatim
  through its fresh build (same kind, pin count, flags, Q/NQ polarity)
  and converts only the combinational glue around them — O2 accepts
  sequential nets instead of refusing them; same-source dangling pins
  duplicated per use are re-tied (one variable per pin) and tied
  duplicates merge in cleanup, so repeated nand<->nor toggles converge
  instead of multiplying gates and pins. Reader multiplicity may still
  differ from the original net; the loud interface report covers it. A fixed-step run of the
  optimized net reproduces the original stored values and settled outputs
  step-for-step.
- Interface caveat: folding drops dead pins, exact simplification drops
  dead inputs and collapses constants, O2 structural may duplicate pins
  for inversion (`NAND(a,a)` untied is NOT with two pins) while O2
  minimized ties them (one pin per variable, may permute input order) —
  so the post-optimize truth table matches the old one under pin
  replication/permutation, not row-for-row (e.g. `OR(AND(0,b),c)` ≡ `c`).
  The `optimize` verb prints a loud before→after interface report whenever
  pins change; re-run `truth` on the new pins and compare replicated/
  permuted assignments via `solve`.
- Ties through the optimizer: O0/O1 preserve classes whose pins survive
  (input-dropping rebuilds classes around shifted indices, De Morgan
  fusion copies each source pin's class to its fused counterpart,
  constant-collapse detaches the folded gate's pins with survivor
  re-election, exact dead-input elimination dissolves dead classes to
  ignored, DCE detaches via `remove_gate`). The O2 structural fresh build
  drops ties (each fresh dangling pin starts singleton) and reports the pin
  change through the same loud interface report — re-tie post-hoc with
  `tie`. The O2 minimized build auto-ties (one class per variable, so the
  interface stays at n inputs, not 2n); structural output for untied nets
  is otherwise unchanged.

## 7. Truth table

- `truth [--csv path] [--limit N] [--workers N]`: streams rows in input-slot order.
  The terminal prints a pretty aligned table (`A | B | Y` header,
  `-+-` separator, centered bits, truncation footer naming shown/total
  counts); `--csv` writes raw `0/1` CSV (header `in...,out...`) to a
  file plus a one-line `wrote N rows` summary. Default cap: block
  inputs ≤ 16 (65 536 rows); larger needs explicit `--limit`/`--csv`
  (refuse loudly, never print millions of rows to the terminal).
  Bit-exact vs `solve` (same word evaluator, same row convention).
  `--with-delays` appends a `settle` column (pretty) / trailing
  `settle_ps` column (`--csv`): each row's drain time in whole
  picoseconds, values otherwise identical. `--workers N` evaluates
  slices with a shared-memory thread team and streams identical rows
  (default 1: single-threaded).
- `solve [--in <bits>] [--from <pin>=<0|1> ...]`: single-assignment eval;
  unset block inputs default `0` loudly (the command echoes the assumed
  vector). Exit 0 with `Y=...` lines.

## 8. Draw + export

- `draw [--out schematic.bmp]`: layered topological layout (inputs left,
  outputs right, one column per level, deterministic pure function) +
  Manhattan wires. Two backends share the layout: the interactive window
  is a Dear ImGui canvas over the SDL2 2D renderer (GPU-anti-aliased
  vectors, embedded TTF labels, wheel-zoom + middle-drag pan, F fits,
  R resets to 1:1, Esc closes; close == stop, like `sig run --plot`
  — unsupported/no-display fails loudly with a rebuild hint), while
  file export stays on the SDL software surface + `SDL_SaveBMP`
  (headless-safe, byte-deterministic; PNG/JPG only via a later
  single-header writer task if a real consumer needs it — do not vendor
   image codecs for v1). The canvas is independent of `WEngineGui`: it
   uses the vendored imgui `sdlrenderer2` backend (SDL2 only, no Vulkan),
   and the TTF is an embedded DejaVu Sans subset (Bitstream Vera license,
   see below) so no runtime font file is ever located.
- Sequential symbols: flops and latches render as rectangles (never the
  curved combinational shapes, never empty boxes) with a centered face
  letter (`D`, `JK`, `T`, `SR`, `DL`), a clock wedge on the CLK pin of
  edge-triggered flops, a stepped notch on the DLATCH enable pin, and an
  inversion bubble on used NQ outputs. Pin anchors are role-based and
  shared: every clock wedge sits at the same relative height, so shared
  clocks trace horizontally; full-control flops stack
  D/CLK/RST/SET/EN top to bottom. Anchors and wire routes are computed
  once in the shared layout math (`wengine/logic/layout.hpp`) and the
  symbol model (`wengine/logic/seq_symbol.hpp`) — both backends paint
  from it and never recompute geometry. Role rows, clock/notch flags,
  and face letters live once in the `pins.hpp` kind table. Wires spanning
  the same column gap take deterministic staggered lanes (midpoint,
  then alternating sides in 8-unit steps), so unrelated nets never
  collapse into one trunk; branches of one driver still meet exactly at
  its output anchor. Fanout junction dots are per output (Q and NQ separately); dangling sequential pins
  show their anchor/mark with no wire.
- `export --truth t.csv --schema s.yaml [--bmp s.bmp] [--workers N]`: one command,
  three artifacts, loud per-artifact counts. `import`/workspace restore
  is `load <file.yaml>` (round-trip byte-identity pinned by test).

- **Decision: embedded DejaVu Sans subset for canvas labels** (`src/cli/
  fonts/schematic_font.hpp`, generated — do not hand-edit): the ImGui
  canvas needs real vector text (pixel fonts do not survive zoom), and
  a runtime font-file lookup would be a new failure mode plus
  byte-fragile BMPs across machines. The subset (U+0020–00FF, hinting
  kept, ~57 KB → ~240 KB C array) is generated from the system
  DejaVuSans.ttf with fontTools (`pyftsubset --unicodes="U+0020-007F,
  U+00A0-00FF"`), loaded via `AddFontFromMemoryTTF`. DejaVu changes are
  in the public domain; Bitstream's copyright + permission notices ship
  with any copy (see the header + this section).

## 9. YAML workspace (vendored yaml-cpp — 4th third-party dep)

- **Decision: yaml-cpp as a git submodule under `external/yaml-cpp`
  (pinned 0.8.0, MIT), following the exact `external/lua` path:**
  `wengine_yaml` (`STATIC`, no project warning flags, `SYSTEM`
  includes) plus the store TUs `src/logic/yaml_store*.cpp` — the
  only TUs allowed to know yaml-cpp exists (same seam as
  `src/signal/lua_solver.cpp`). Engine headers stay yaml-free, so unit
  tests link `wengine_core` alone and never pay the dep. This record is
  the dependency decision (per the README policy: no fifth dep without
  its own record).
- Rationale over hand-rolled: workspaces are user-edited artifacts, so
  real YAML (comments, quoting, multiline, anchors later) beats a
  canonical-subset parser users will fight; the submodule pin +
  from-source build keeps it auditable and warning-clean.
- Schema `version: 1` header, new generation (006): the retired
  first- and second-generation files are refused loudly (naming the found
  version), never loaded — no fallback loader, no migration. The loader
  accepts only `  version: 1` files carrying all six sections, with a loud
  found-version refusal otherwise. Sections:
  `gates: [{id: AND1, kind: and, inputs: 2, ignore: [2]}]`,
  `wires: [{from: AND2.Y, to: NOR1.1}]`,
  plus the optional additive `shared: [{net: BUS.1}]` (011: one row per
  marked input in slot order, emitted iff ≥1 mark exists; absent means
  no marks, so pre-011 files load byte-identically; repeated `to:` rows
  are legal iff the destination is marked),
  plus the optional additive `pulls: [{net: BUS.1, pull: up}]` (012:
  one row per pulled input in slot order, emitted iff ≥1 pull exists;
  absent means no pulls, so pre-012 files load byte-identically;
  level spellings are `up`|`down` only — `none` is absence, never
  written; duplicate `net:` rows, unknown levels, and tied/ignored
  destinations fail loudly), canonical save order
  `version, gates, wires, shared, pulls, ties, clocks, meta`,
  `ties: [{a: NAND1.1, b: NAND1.2}]` (one entry per non-leader tied
  member: `a` = class leader, `b` = member, ordered by `b` in slot
  order, so the bytes are canonical),
  `clocks: [{name: BUF1.Y}]` (one entry per derived clock domain, in
  first-seen slot order — source-pin spelling, or bare `clk` for the
  implicit dangling-clock domain; membership stays derived from the
  topology and is validated by set-equality on load),
  `meta: {created, tool}`.
  Strict: unknown keys/sections are loud errors (never silently
  ignored) — forward-compatible sections arrive as versioned schema
  bumps, not silent tolerance. `save`/`load` round-trip is byte-identical
  (pinned test). Sequential gates persist with per-row `init: 0|1`
  power-on values (default 0 when absent from hand-written files):
  `save` captures live pool Q as the file's inits, and `load` starts a
  new pool lifetime powered on to them. Named pins persist in wire rows
  (`from: DFF1.NQ`, `to: DFF1.D`, `to: DFF1.RST`) plus an optional
  `ignore_nq` gate key defaulting to false. DFF rows carry `inputs: 2`
  (bare) or `inputs: 5` (full control set).
  Runnable example workspaces live in `examples/logic/`
  (`nand_pair`, `fanout`, `parity3`, `tieoff`, `tied_demorgan`, `shared_bus`, `buffer_bus` plus the
  advanced sequential references `two_clock_counter`,
  `gated_async_counter`, `jk_t_latch_chain` — each header shows its run
  command and expected output); `test_logic_yaml` loads every file,
  checks its hand-derived goldens, and pins save/load/save stability.

## 10. Module verb list (v1)

```text
add <KIND> [--inputs N]     list [--wires] [--iface]   wire <FROM.out> <TO.in> [--shared]
unwire [FROM.out] <TO.i>    unshare <TO.i>             remove <GATE>
ignore <PIN> / use <PIN>    pull <TO.i> <up|down>      unpull <TO.i>
set-delay <GATE> <VALUE>  unset-delay <GATE>
tie <A.i> <B.j>             untie <PIN.i>              reset [--force]
solve [--in bits] [--from pin=0|1 ...] [--with-delays]
truth [--csv p] [--limit N] [--with-delays] [--workers N]   optimize [--to nand|nor] [--level O0|O1|O2]
draw [--out f.bmp]          save <f.yaml> / load <f.yaml> / import-verilog <f.v> / export-verilog <f.v> / import-vhdl <f.vhd>
export --truth t --schema s [--bmp b] [--workers N]   help [verb]   back
step [DOMAIN] [N] [--cycles N] [--with-delays]   poke <PIN>=<0|1|release> [--from ...] [--clear]
peek [GATE]
```

`solve`/`step` append `contention: <NET>=<N> [...] (total <T>)` when
the workspace holds any shared mark (zeros included, so counting is
visibly live); mark-free output is byte-identical. `add TBUF` makes an
enable-gated buffer (exactly 2 inputs: pin 1 = data, pin 2 = enable
active-high; released enable drives high-Z). `pull`/`unpull` set and
clear the per-input idle level (`list` annotates `pulls=PIN(up|down)`);
`solve`/`step` render floating block outputs as `Z` (reachable only
with buffers, so buffer-free flows print byte-identically).
`set-delay`/`unset-delay` annotate a gate with a propagation delay in
whole picoseconds (`list` annotates `delay=<N>ps` iff nonzero, so
un-annotated workspaces list byte-identically): bare integers mean
picoseconds, suffixed forms (`s sec ms us ns min h ps`) convert
exactly through the owned time table with pure integer arithmetic —
sub-picosecond remainders, field overflow, negatives, and
unknown/cross-dimension suffixes refuse loudly. Zero is legal and
equal to clearing (`set-delay GATE 0` ≡ `unset-delay GATE`, which
refuses when no delay is set). Stored only: evaluation stays
zero-delay, and `optimize --level O2` (which reshapes the network and
resets the field per its documented contract) prints a conditional
note naming the reset iff ≥1 annotation existed — O0/O1 preserve
delays in place with no note. `truth`
refuses netlists with 2+ attachments on a shared input or any live
buffer (the word path is 1-bit per lane) and points at scalar `solve`;
pull-only netlists stream unchanged. `optimize --level O2` refuses
shared/buffer/pull netlists loudly (O0/O1 freeze shared-feeding gates,
buffer gates, and pulled inputs instead). The opt-in timing mode
(`--with-delays` on `solve`/`step`/`truth`, shipped in 014) reads the
field and reports an ordered event trace (`timing: unit 1ps, <K>
annotated` header, `t=<T>ps <PIN>: <old>-><new>` lines in time-then-slot
order through transients, `settled in <D>ps`); un-annotated gates take
the 1ps unit, every default invocation stays byte-identical, and
`truth --with-delays` appends a per-row `settle` column (the
assignment's critical path). Setup/hold verdicts, per-pin/rise-fall
splits, inertial delay, machine-readable trace export, GUI surfaces,
and engine-runner timing integration stay named follow-ons.

Sequential session verbs (all headless: REPL session, one-shot, pipes,
scripts — zero GUI dependency):
`step` advances one clock domain (edge flops sharing a CLK driver net;
dangling CLK pins form the implicit `clk`) or all edge flops globally,
reporting the cycle count, per-flop Q transitions, and settled outputs.
Level latches belong to no domain: they settle outside advances (visible
in the next `peek` with no `step`) and their frozen Q survives any
advance; a latch-only workspace reports Q lines with no cycle line.
`poke` drives/releases dangling block inputs (sticky across steps);
`peek` prints flop/latch Q+NQ with stable serials in slot order. Poked
or wired RST/SET force Q at once (visible in the next `peek` with no
`step`); poked or wired latch nets settle at once the same way, while
an illegal SR net (S=R=1 via drive, wire, tie, or file) is refused as
a usage error with the workspace kept;
`step` applies pending async controls and the level settle before
edging, and forced/set moves report in the same `DFF1.Q: a->b` form as
captures. Poke maps and cycle counters are session state beside the
workspace, cleared by `reset`, never serialized. Wire D-inputs before Q
fanout (the incremental cycle check trips on Q-first wiring).

All verbs: `kName/kDescription/kUsage/run/complete` + module-registry
entry + `static_assert` size check (same recipe as AGENTS.md §9).

## 11. Non-goals (v1) — each with a named V2 slot in §12

Timing/delay simulation (the Verilog + VHDL subsets shipped in §12),
PNG/JPG codecs, GUI panel (separate epic, consumes the same headers).

## 12. V2 extension map (no redesign: every item below is a named slot)

V1 ships only combinational single-driver zero-delay logic, but the
scaffolding already reserves each V2 feature's place. Rule for all of
them: additive only — `Netlist` never reshapes, kind bytes are
append-only, schema bumps carry fallback loaders (a generation may still
be retired without a loader by explicit decision — see Schema evolution
below).

- **Value system (shipped).** Nets carry `LogicValue {kLow, kHigh,
  kHighZ, kUnknown}`; the funnel resolves all four (see Drivers):
  Z is transparent, X dominates, and active low+high contention
  resolves to X. Level consumers (gate inputs, sequential control
  nets, block sinks) still reject Z/X loudly. No type change, no
  call-site churn — the reservoir the former v1 tri-state non-goal
  pointed at (gated buses shipped in 012, see Drivers).
- **Drivers (funnel + allowlist shipped).** Every input resolves
  through `resolve_net(span of driver values)`, now a total four-value
  wired resolution (single-pass fold; empty/all-Z spans resolve to Z).
  Netlist-level multi-driver authoring shipped in 011: the per-input
  shared mark (`wire --shared` / `unshare`) lifts the single-driver
  rule for exactly one input (up to 4 attachments, loud cap); every
  attachment passes the same validation (live slots, range, untied
  destination, flop-aware cycle check over primary and extra edges);
  spans assemble primary-first in compact index order with per-attachment
  polarity and fold   through the unchanged funnel. Contention is a
  per-net diagnostic channel (`SolveDiag` beside the session state:
  observation-only, cleared by `reset`, never serialized) surfaced in
  `solve`/`step` readback. The optimizer freezes shared-feeding gates
  (driver-side) and skips marked sinks (sink-side); `exact_simplify`
  skips marked netlists whole; O2 refuses them loudly (a verbatim-carry
  O2 emitter is the named follow-on). Enable-gated buffers plus pulls
  shipped in 012: `TBUF` (byte 8: data + active-high enable; enabled
  drives data, released drives Z) composes with the funnel as an
  ordinary span attachment within the existing cap; per-input
  `pull up|down` (default none, `pull`/`unpull` verbs, persistent
  topology state beside the pool, additive `pulls:` section) maps
  all-floating nets to the idle level while driven nets stay inert;
  pulled dangling inputs terminate out of the derived block interface
  (idle resolve, no column); the optimizer freezes TBUF gates and
  skips pulled inputs at O0/O1 (sink-side, plus bypass/fusion guards —
  the flat-keyed rationale) and refuses O2 loudly; `truth`/`export`
  refuse live-buffer netlists (pull-only streams unchanged). What stays
  reserved is further bus primitives, importers, and additional
  tri-state gate kinds.
- **Sequential / clocks (shipped).** `GateKind` values 0..8 are combinational
  (`TBUF`=8: data + active-high enable, see Drivers);
  sequential kinds append at ≥16, pinned: `DFF`=16 (D+CLK,
  edge-triggered; 2 inputs bare, or 5 with the RST/SET/EN control set),
  `DLATCH`=17 (D+EN, level-sensitive: EN=1 transparent, EN=0 frozen),
  `JK`=18 (J+K+CLK, edge-triggered; exactly 3 inputs),
  `T`=19 (T+CLK, edge-triggered; exactly 2 inputs),
  `SRLATCH`=20 (S+R, level-sensitive: set/reset/hold, S=R=1 illegal) —
  never renumber, never reuse persisted bytes. DFF priority is total:
  `RST (async) > SET (async) > EN-hold (sync) > D`, reset wins
  simultaneous assertion; controls resolve in slot order with X/Z loud.
  JK excitation is total: `J=0,K=0` hold / `J=0,K=1` reset / `J=1,K=0`
  set / `J=1,K=1` toggle from pre-edge Q; T excitation is total: `T=0`
  hold / `T=1` toggle; both resolve in slot order with X/Z loud.
  Level rule is total: DLATCH `EN=1` follows D, `EN=0` holds; SRLATCH
  `S=1,R=0` sets, `S=0,R=1` resets, `S=0,R=0` holds, `S=1,R=1` is
  refused loudly with state unchanged on every entry path (direct drive,
  wired net, tied class, loaded file); latches resolve in slot order
  with X/Z loud, outside advances, and belong to no clock domain.
  Clocked state lives in a **parallel pool beside
  the netlist** (`logic::SeqState` in `seq_state.hpp`: per-slot Q + valid +
  never-reused serials, synced by `init_seq_state`, cleared by `reset_seq_state` —
  same pattern as `Signals` beside `Particles`), stepped per edge by
  `seq_step`/`seq_step_filtered` (global edge or one named clock domain
  over edge kinds only; level latches re-settle at every step top;
  the combinational evaluator only gained NQ-polarity reads at existing
   resolution funnels). Cycle validation is flop-aware: `topo::query`
   (EdgeFilter::kCombOnly, one Kahn core behind `topo::compile`) runs Kahn over
  combinational edges only (drivers into sequential-gate inputs
  excluded — all five DFF inputs, both DLATCH inputs, all three JK
  inputs, both T inputs, and both SR inputs; Q outputs
  break loops), and `wire()` / the `wire` verb take that path whenever
  sequential gates are present (pure-comb netlists keep the old path).
  Session verbs `step`/`poke`/`peek` expose control and readback
  headlessly; the engine path is shipped too: a header-only
  `SequentialSolver` (`kName="logic"`) behind the `ISolver` seam steps the
  singleton pool through `core::Runner` with end-of-step value-at-T+dt
  stamps, a nested `logic::SequentialRunConfig` section (topology +
  stimulus + multi-clock member list, honored only for solver `logic`)
  aggregated into `core::RunConfig`, extended `Snapshot` rows
  (`seq_serial`/`seq_value`/`seq_output` in slot order), format-v6
  checkpoints with v1–v5 fallbacks, one `link::Frame` adapter
  (`seq.count` + `seq.<serial>.Q`) plus frame-source registry entry, one
  tidy `LogicCsvSink`, and `sim run --solver logic` with
  `--seq-file/--seq-clocks/--seq-from` options.
- **Timing / delay.** Every gate already stores `propagation_delay_ps`
  (default 0; v1 eval is zero-delay, loader stores any value). The
  annotation verbs shipped in 013 (`set-delay <GATE> <VALUE>` /
  `unset-delay <GATE>`: exact whole-picosecond parse, `list`
  readback, save/load round-trip, O0/O1 preserve with an O2 reset
  note). The delay-honoring evaluator shipped in 014 as an opt-in
  timing mode (`--with-delays` on `solve`/`step`/`truth`): a
  header-only transport-delay wheel beside the zero-delay fast path
  (which gains zero code and stays byte-identical), honoring each
  gate's annotation (unit 1ps for un-annotated) and reporting ordered
  event traces through transient X/Z to the drained settled state —
  no schema, struct, checkpoint, Snapshot, or `RunConfig` change. What
  stays named follow-ons: engine-runner (`sim run --solver logic`)
  timing integration, machine-readable trace export, setup/hold
  verdicts, per-pin/rise-fall splits, and inertial delay.
- **Verilog import (shipped, LOGIC-V2-IO1).** `logic import-verilog
  <f.v>` builds a validated `Netlist` through the pure builder
  `verilog::parse_verilog(text) -> bool + line diagnostic` in its own
  TU (`src/logic/verilog.cpp`, `wengine_logic_verilog` — the YAML
  store seam shape), reusing the same validation (`add_gate` fan-in
  rules, `wire` single-driver/cycle checks, `tie_pins` for shared
  primary inputs) as the CLI verbs. No new engine concepts and no
  `Netlist` change: a file is just another author of the same struct,
  and the workspace swap is atomic like `load`. The documented subset
  is one scalar module per file: ANSI or body-declared `input`/`output`
  ports, `wire`/`supply0`/`supply1` declarations, the
  `and/or/nand/nor/xor/xnor/not/buf` primitives, and `assign` over
  `& ^ | ~ ! && ||`, parentheses, identifiers, and `1'b0`/`1'b1`
  constants (each operator one gate, each `assign` one trailing
  `BUF`; input ports tie their sink pins into one block input, output
  ports also read internally get one `BUF` tap). The only backtick
  directive skipped is `` `timescale ... `` (the exporter's header,
  inert because `#...` delays stay refused); every other directive or
  macro use (`` `ifdef ``/`` `ifndef ``/`` `include ``/`` `define ``, a
  literal macro invocation, ...) is refused with its line number —
  preprocessing/macro expansion is outside the subset, so guarded or
  expanded code is never silently imported. Vectors, delays,
  `always`/`initial`, instantiations, parameters, wider or x/z
  literals, undeclared/undriven/multiply-driven nets, and
  combinational cycles fail loudly with line numbers and keep the
  workspace. Shipped examples: `examples/logic/verilog/`
  (`half_adder`, `mux_assign`, `full_adder`), pinned by
  `test_logic_verilog`.
- **Verilog export (shipped, LOGIC-V2-IO2).** `logic export-verilog
  <f.v>` writes one simulatable Verilog module from the workspace
  through the pure exporter `verilog::export_verilog(Netlist,
  SeqState, module_name) -> bool + diagnostic` (same TU target as the
  importer): slot-order emission, display-name-stable instance/net
  stems (`AND1` -> instance `and1`, nets `and1_y`/`and1_in1`,
  sequential pins keep table names), escaped identifiers for anything
  not plain (caller module names with whitespace/non-printable bytes
  are refused, never emitted), block inputs/outputs as ANSI ports in
  derived order
  (pulled/ignored dangling inputs read their engine idle constants).
  Ports enumerate through `block_interface` and attachments through
  `assemble_input_span` (the canonical Logic seams); a shared-marked
  empty input, counted as a block input by the engine interface but
  never consumed by scalar shared resolution, is intentionally not
  exposed as a port and exports as the floating resolved wire below.
  Combinational single-driver nets round-trip through the IO1
  importer functionally identical in derived interface order (pinned
  on the three shipped examples plus a hand-built tied/ignored/
  pulled/counter-gap workspace by `test_logic_verilog_export`);
  sequential gates emit behavioral `always` blocks (engine
  excitation/priority tables; live `SeqState` Q as power-on `initial`
  values), `TBUF` emits `bufif1`, shared attachments emit one
  resolved wire with a continuous `assign` per attachment (the
  assignment propagates Z from a released driver, so wire resolution
  matches the engine funnel; a `buf` primitive would convert Z to X
  before resolution), pulls on such wires emit
  `pullup`/`pulldown`, a pulled wired input fed by a `TBUF` emits
  the same resolved destination wire so its pull resolves the
  all-floating case, and nonzero delays emit
  `#(<ps>)` under a `` `timescale 1ps/1ps `` header — those forms
  target external simulators/synthesis and are refused loudly on
  re-import, never silently reinterpreted. Documented engine-edge
  divergences: async RST/SET use Verilog async edges, an illegal SR
  `S=R=1` holds Q in Verilog (the engine refuses it at evaluation),
  and pulls on wired inputs fed by never-floating drivers (inert in
  the engine) are not emitted: the direct net already carries the
  driven level.
- **VHDL import (shipped, LOGIC-V2-IO3).** `logic import-vhdl
  <f.vhd>` builds a validated `Netlist` through the pure builder
  `vhdl::parse_vhdl(text) -> bool + line diagnostic` in its own TU
  (`src/logic/vhdl.cpp`, `wengine_logic_vhdl` — the Verilog importer
  seam shape), reusing the same engine validation (`add_gate` fan-in
  rules, `wire` single-driver/cycle checks, `tie_pins` for shared
  primary inputs). No new engine concepts and no `Netlist` change;
  the grammar stays entirely separate, while both importers share the
  internal Netlist construction module (`src/logic/hdl_builder.hpp`:
  constants, deferred edges, output taps, input ties, unused-driver
  hiding, finishing, publish-on-success), so a construction fix lands
  once for both. The documented subset is one scalar entity/architecture
  pair per file: `in`/`out std_logic` entity ports (grouped names
  allowed), architecture `signal` declarations with optional
  `'0'`/`'1'` initializers, concurrent assignments over `not` and
  `and/or/nand/nor/xor/xnor` (VHDL's single logical precedence class:
  one operator per chain folding left, mixed operators require
  parentheses and are refused unparenthesized — never reinterpreted
  with Verilog precedence; each operator one gate, each assignment
  one trailing `BUF`), `'0'`/`'1'` literals as shared constant gates,
  and structural port maps instantiating the primitive components
  `and_gate`…`buf_gate` (named or positional associations, never
  mixed; every port associated exactly once). Case-insensitive
  identifiers that collide when lowercased fail as duplicates.
  Vectors/ranges, `inout`/`buffer`, generics, `process` and other
  sequential constructs, conditional/selected assignments, x/z
  literals, and child-entity instantiations fail loudly with line
  numbers and keep the workspace. Shipped example:
  `examples/logic/vhdl/half_adder.vhd` (structural port maps), pinned
  by `test_logic_vhdl`.
- **PNG / JPG codecs.** Draw already splits pure layout math (header,
  tested) from raster output. File export goes through one
  `write_image(layout, path, format)` seam whose v1 backends are BMP
  (SDL_SaveBMP) and CSV; a single-header writer (e.g. stb-style,
  vendored like any other dep with its own record) adds backends
  without touching layout or the `draw`/`export` verbs.
- **GUI panel.** Consumes `wengine/logic` headers directly plus one
  `link::Frame` adapter + one frame-source registry entry (AGENTS.md
  §4 views rule); views stay untouched. The CLI session registry is
  the verb vocabulary the panel mirrors — no engine change for GUI.
- **Schema evolution.** `version: 1`, new generation (006): retired
  first- and second-generation files are refused loudly with no fallback
  loader — the only legacy behavior is the version-naming refusal. The
  same loud-refusal convention as `world` serialization applies to
  forward versions; unlike `world` (`v6` + fallbacks), the workspace
  keeps no backward-compatibility loaders by explicit decision.
