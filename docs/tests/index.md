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

Use `ctest --test-dir build -N` to list tests enabled in your build.
Run `python3 docs/audit_catalogs.py` to check the catalog against the
test registrations and support files.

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

| Test source | Catalog | Covers |
| --- | --- | --- |
| [`tests/core/`](../../tests/core/) | [Core and world](core-world.md) | Runner, world state, simulation, determinism, solver registry |
| [`tests/solvers/`](../../tests/solvers/) | [Solvers](solvers.md) | Units, closed-form solvers, IC calculators |
| [`tests/emit/`](../../tests/emit/) | [Emit and routing](emit-routing.md) | Sinks, routing, queues, pacing, SDL plots |
| [`tests/signal/`](../../tests/signal/) | [Signals and scripting](signal-scripting.md), [control server](integrations-fabric.md#test_control_server) | Signal sources, Lua, command parsing, control server |
| [`tests/link/`](../../tests/link/) | [Link transport](link-transport.md) | Frame codecs, SHM, sockets, UART, bridge and reader tools |
| [`tests/logic/`](../../tests/logic/) | [Logic](logic.md) | Netlists, shared pins, CLI PTY smoke |
| [`tests/logic/evaluation/`](../../tests/logic/evaluation/) | [Logic](logic.md) | Timing, four-state values, batch, parallel and GPU evaluation |
| [`tests/logic/formats/`](../../tests/logic/formats/) | [Logic](logic.md) | YAML workspaces, Verilog, VHDL |
| [`tests/logic/sequential/`](../../tests/logic/sequential/) | [Logic](logic.md) | Sequential state, stepping, and related CLI commands |
| [`tests/cli/`](../../tests/cli/) | [Integrations and fabric](integrations-fabric.md) | Argument parsing and REPL PTY smoke |
| [`tests/tui/`](../../tests/tui/) | [TUI](tui.md) | Executor, forms, batches, async worker, views, PTY smoke |
| [`tests/gui/`](../../tests/gui/) | [GUI models](gui-models.md), [Logic](logic.md) | Controllers, panels, canvas, logic layout and drawing |
| [`tests/ros2/`](../../tests/ros2/) | [Integrations and fabric](integrations-fabric.md) | ROS 2 bridge, publisher, control, and lifecycle |
| [`tests/assertions/`](../../tests/assertions/) | [Integrations and fabric](integrations-fabric.md) | Assertion policy, failure probe, and checker |

CI checks are in [`tests/ci/`](../../tests/ci/), installed-package checks in
[`tests/consumer_smoke/`](../../tests/consumer_smoke/), and fuzz harnesses
and seeds in [`tests/fuzz/`](../../tests/fuzz/).

Register new tests in [`tests/CTestSuite.cmake`](../../tests/CTestSuite.cmake).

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
