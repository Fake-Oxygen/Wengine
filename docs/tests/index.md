# Tests

The test catalog: an entry for every test artifact in the repository —
every registered test binary and every test-support script or probe.

Each entry answers six things: **what it checks** (specific behaviors
asserted), **purpose** (why those behaviors matter), **guards against**
(the regression class caught if this broke), **how to run** (exact
commands), **prerequisites** (environments like a real PTY, the ROS 2
stack, or embedded hardware, and what happens without them), and
**boundaries** (what the test deliberately does not cover).

The suite protects, in order: deterministic stepping and state
(`core::Runner`, `world::State`), closed-form solver goldens anchored to
independent references, exact output and routing with loud drop counting,
signal generation with stable serials, scripted sources in a sealed
runtime, versioned transports with exact loss accounting, and the CLI/TUI/
GUI seams that drive them all.

Run the whole suite from a standard build tree:

```console
$ cmake -S . -B build -DBUILD_TESTS=ON
$ cmake --build build
$ ctest --test-dir build --output-on-failure
```

Individual binaries print `test_x: OK` lines and can be run directly
(`./build/test_runner`); the `ctest -R <name>` form uses the CTest name,
which drops the `test_` prefix (`ctest --test-dir build -R runner`
matches target `test_runner`).

Assertion policy: every `test_*` target (plus `assert_fail_probe`) links
`wengine_test_assert` (`-UNDEBUG`), so plain-`assert` checks — including
asserts around operations with side effects — execute in Debug and in
optimized `--preset test-opt` runs alike. Benchmarks never link this
target and keep their own `NDEBUG`/optimization behavior. The policy
itself is pinned by `test_assert_policy`, and the intentional-failure
probe (`assert_fail_probe` + `assert_probe_check.sh`) proves asserts
cannot be silently compiled out.

The suite totals 92 registered CTest targets with SDL2 (91 without; the
plot lifecycle test is SDL2-only) plus support artifacts;
completeness against the live registration is audited by
`docs/audit_catalogs.py` (zero missing entries, zero ghost anchors at
delivery).

## Parser fuzz smoke

- `BUILD_FUZZERS=ON` requires Clang with the libFuzzer and AddressSanitizer
  runtimes. It adds `fuzz_link_frame`, `fuzz_signal_expr`, `fuzz_signal_control`,
  `fuzz_csv`, `fuzz_checkpoint`, `fuzz_uart`, `fuzz_compact`, `fuzz_verilog`,
  `fuzz_vhdl`, and `fuzz_yaml` and instruments their parser code. The ordinary
  build and tests do not require those runtimes.
- Seed corpora live in `tests/fuzz/<family>/seed`. Link, UART, and compact frame
  seeds come from `test_link_protocol.cpp`, `test_uart_codec.cpp`, and `test_link_compact.cpp`.
  The compact sample-block seed (`sample::encode_block`, 3 channels) exercises
  `decode_block`; the multi-channel seed (`compact::encode_record`, 2 items +
  3 channels incl. a NaN payload) exercises host/embedded agreement in `fuzz_compact`.
  The link-frame seeds are the valid round-trip record plus bad-count,
  unterminated-name, and bad-identity mutations of it for `fuzz_link_frame`.
  HDL and workspace seeds come from `examples/logic/`.
  The signal-expression seeds combine `test_signal.cpp` primitives (valid,
  nested/unary, and `1/(t-1)`/`log`/`sqrt` domain failures).
  The signal-control seeds are `test_signal_control.cpp` lines (HELLO, SET,
  ADD, ADD sum) plus malformed, embedded-NUL, and overlong (`>kMaxLineBytes`)
  inputs for `parse_line`.
- The YAML seeds for `fuzz_yaml` (`nand_pair` plus sequential-init, shared-pin, and
  tied-pin canonical workspaces) drive the save/load/save byte-stability check for
  accepted workspaces; rejected inputs must leave the bundle untouched.
- The CSV seeds for `fuzz_csv` are valid legacy and v3 logs plus a
  `time,value` table, each with a late-failure variant (decreasing step,
  short row, non-increasing time) whose partial output must be discarded.
- The checkpoint seeds for `fuzz_checkpoint` drive bounded semantic
  mutations of a fixed tiny v1 `State` (signals incl. sum/table/expr/Lua and
  a dead slot, particles, two-flop sequential pool) before saving — never
  raw wire counts — plus truncation and header-flip cases; accepted loads
  must re-save byte-identically, rejected loads must leave the target
  cleared.
- The `smoke:parser-fuzz` job allows up to 60 seconds per harness and 10 seconds per
  input. It saves crash and timeout inputs under `out/fuzz/fuzz/<family>/artifacts/`
  and CTest logs under `out/fuzz/Testing/Temporary/`.

Build and run one harness locally:

```sh
cmake -S . -B out/fuzz -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DBUILD_FUZZERS=ON -DBUILD_TESTS=OFF -DBUILD_CLI=OFF -DBUILD_BENCHMARKS=OFF
cmake --build out/fuzz --target fuzz_uart
ctest --test-dir out/fuzz -R '^fuzz_uart$' --no-tests=error --output-on-failure
```

Build target `fuzzers` and select `-L '^fuzz$'` to run the full smoke suite.
To replay a saved input, pass its file path directly to the matching binary,
for example `out/fuzz/fuzz_uart /path/to/crash-input`.

## Domain map

| Domain | Page | Targets |
| --- | --- | --- |
| Core and world | [Core and world](core-world.md) | `test_runner`, `test_world`, `test_sim`, `test_run_config`, `test_determinism`, `test_snapshot_reuse`, `test_particle_identity`, `test_solver_registry` |
| Solvers | [Solvers](solvers.md) | `test_math_units`, `test_ohm_law`, `test_s0`, `test_i2c`, `test_ic`, `test_ldo`, `test_led`, `test_ina219`, `test_ap63205`, `test_tmc22xx` |
| Emit and routing | [Emit and routing](emit-routing.md) | `test_emit`, `test_routing`, `test_output_health`, `test_output_queue`, `test_paced`, `test_plot_sdl` |
| Signals and scripting | [Signals and scripting](signal-scripting.md) | `test_signal`, `test_signal_control`, `test_lua` |
| Link transport | [Link transport](link-transport.md) | `test_link_shm`, `test_link_tools`, `test_link_protocol`, `test_link_compact`, `test_link_bridge`, `test_link_receiver`, `test_link_sample_block`, `test_link_sockets`, `test_tcp_worker`, `test_uart_codec`, `test_uart_pub` |
| Logic | [Logic](logic.md) | logic solver, sequential extensions, workspace store, CLI verbs, `test_logic_draw_imgui` |
| TUI | [TUI](tui.md) | TUI executor, forms, batches, async worker, views, `tui_pty_smoke.py` |
| GUI models | [GUI models](gui-models.md) | stream sources, sim control, panels, viewport, frame source, canvas |
| Integrations and fabric | [Integrations and fabric](integrations-fabric.md) | ROS 2 bridge, control server, `assert_fail_probe` + `assert_probe_check.sh`, CLI args, `repl_pty_smoke.py` |

Support scripts and probes live on their domain pages: the PTY smokes
(`logic_pty_smoke.py`, `repl_pty_smoke.py`, `tui_pty_smoke.py`, needing a
real PTY via `python3 pty.fork` and the built `PhysicsSimApp`) on the
logic, integrations, and TUI pages, and the assertion-policy probe
(`assert_fail_probe`, `assert_probe_check.sh`) on the integrations page.

```{toctree}
:maxdepth: 1

core-world
solvers
emit-routing
signal-scripting
link-transport
logic
tui
gui-models
integrations-fabric
```
