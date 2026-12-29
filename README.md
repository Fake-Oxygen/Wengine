# WEngine

High-performance C++20 physics simulation engine. Currently CLI-driven;
a GUI and external-app streaming layer are planned. The core is a set of
header-only, allocation-free modules (math, units, solvers) with a thin
CLI adapter on top.

## Requirements

- CMake >= 3.20
- C++20 compiler (developed/tested with GCC 13.3)
- GLM via the `external/glm` submodule — clone with
  `git clone --recursive` or run `git submodule update --init` after cloning.
  Otherwise dependency-free (tests use plain `assert`, no gtest fetch)
- TUI (`-DBUILD_TUI=ON`, default `ON`): system `libncurses-dev`
  (never vendored — same category as SDL2/the Vulkan loader; without it
  the CLI still builds and `--tui` prints a rebuild hint).
- SDL2 (`libsdl2-dev`) enables CLI plotting and schematic drawing.
- GUI (`-DBUILD_GUI=ON`): Dear ImGui via the `external/imgui` submodule
  plus system `libsdl2-dev` and `libvulkan-dev`.

### Run the prebuilt Linux CLI

The Linux release archive is tested on Debian 13 (trixie) on the architecture
in the filename. Install these packages even if you only run headless commands:

```sh
sudo apt-get update
sudo apt-get install --no-install-recommends libstdc++6 libsdl2-2.0-0 libncurses6
```

Download a single archive and its `.sha256` sidecar from **Deploy → Package
registry → PhysicsSimApp** to the same directory:

```sh
sha256sum -c PhysicsSimApp-*.sha256 &&
  tar -xzf PhysicsSimApp-*.tar.gz &&
  ./PhysicsSimApp-*/bin/PhysicsSimApp ohm 12V 3A &&
  ./PhysicsSimApp-*/bin/PhysicsSimApp sim run --steps 10 --particles 1
```

## Build

Out-of-source builds only (in-source is rejected by `CMakeLists.txt`):

```sh
cmake -S . -B build
cmake --build build
```

### Install and use from CMake

```sh
cmake --install build --prefix "$HOME/.local"
"$HOME/.local/bin/PhysicsSimApp" ohm 12V 3A
```

In another CMake project, set `CMAKE_PREFIX_PATH` to the install prefix:

```cmake
find_package(WEngine 1 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE WEngine::core)
```

The prefix contains public headers, static libraries, and `PhysicsSimApp`
when `BUILD_CLI=ON`. Use `WEngine::cli` to embed the CLI or link an
individual library such as `WEngine::link_shm` or `WEngine::signal_lua`.
The package looks up the system dependencies enabled in the installed
build, including SDL2, ncurses, ROS 2, and HIP when used.

### Documentation suite

The complete documentation (user guide, developer guide, API reference,
test/benchmark/example catalogs) is generated as a logically indexed
HTML site with Sphinx + MyST + Doxygen + Breathe:

```sh
pip install -r docs/requirements.txt   # pinned docs toolchain (once)
docs/build.sh                          # doxygen → sphinx; output in build/docs/html/
python3 docs/audit_catalogs.py        # catalog completeness (tests/benchmarks/examples)
python3 docs/check_api_coverage.py     # API comment coverage (include/wengine/**)
```

See `docs/dev/regeneration.md` for the refresh procedure after code
changes.

Options (CLI/tests/benchmarks default `ON`, GUI defaults `OFF`):

```sh
cmake -S . -B build -DBUILD_CLI=ON -DBUILD_TESTS=ON -DBUILD_BENCHMARKS=ON -DBUILD_GUI=OFF
# GUI blank app: cmake -S . -B build-gui -DBUILD_GUI=ON && cmake --build build-gui
```

For a library-only build, set `BUILD_CLI=OFF` and leave `BUILD_GUI=OFF`.
`BUILD_TESTS=ON` keeps tests that do not require the CLI library or
`PhysicsSimApp`. `BUILD_TESTS=OFF` builds without tests in either CLI mode.

```sh
cmake --preset dev -B build-cli-off -DBUILD_CLI=OFF
cmake --build build-cli-off
ctest --test-dir build-cli-off --no-tests=error --output-on-failure
```

Run tests and benchmarks:

```sh
ctest --test-dir build --output-on-failure
./build/bench_ohm
./build/bench_s0
./build/bench_i2c
./build/bench_projectile
./build/bench_signal
./build/bench_logic
./build-bench/bench_logic_scale            # quick smoke ladder (minutes)
```

Benchmarks use runtime-generated (opaque) inputs so the `constexpr`
solvers cannot be constant-folded away; each prints `ns/iter` (or
`ns/particle-step` for the stepped path) plus a checksum sink.

`compile_commands.json` is exported to `build/` for clangd/clang-tidy.

### Build configurations (presets)

Reproducible presets live in `CMakePresets.json` — prefer them over
hand-rolled `-D` flags:

| Preset | Build type | Tests | Benchmarks | GUI | Test flags (GCC) | Benchmark flags (GCC) |
|---|---|---|---|---|---|---|
| `dev` | `Debug` | ON | ON | OFF | `-UNDEBUG` | — |
| `test-opt` | `Release` | ON | OFF | OFF | `-O3 -DNDEBUG -UNDEBUG` | — |
| `bench` | `Release` | OFF | ON | OFF | — | `-O3 -DNDEBUG` |

Flag columns show optimization and `NDEBUG` flags in compiler argument order.

```sh
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
cmake --preset test-opt && cmake --build --preset test-opt && ctest --preset test-opt
cmake --preset bench && cmake --build --preset bench
./build-bench/bench_ohm
```

Assertion policy: tests use plain `assert()`, so every `test_*`
binary links `wengine_test_assert` (`-UNDEBUG`, after any `-DNDEBUG`
from the build type). `ctest -R 'assert_policy|assert_probe'` pins
it: `assert_policy` fails the build if `NDEBUG` is defined or the run
if an assert side effect is skipped. `assert_probe` requires both
`SIGABRT` and the intentional assertion diagnostic; `assert_probe_rejections`
checks that the same wrapper rejects unrelated failures. Benchmarks never link the policy target.

The benchmark configure summary reports the compiler and build type.
For the actual flags used by each benchmark, see `compile_commands.json`
in the preset's build directory (`build-dev/` or `build-bench/`).

### CI

GitLab CI ([`.gitlab-ci.yml`](.gitlab-ci.yml) holds the image tags, variables,
workflow rules and default cache; jobs live in per-stage files under
`.gitlab/ci/`): stages `lint → build → test → analysis → docs → package → publish`,
recursive submodule fetch for jobs that need dependencies, and a ccache keyed by
compiler and `CMakeLists.txt`.

- Feature-branch pushes run strict GCC `test:gcc:dev`, changed-file formatting,
  `check:living-spec`, `test:release-publish-fixture`, and both security scans.
  Once a branch has an open merge request, the full MR pipeline replaces
  the branch pipeline. New commits cancel superseded interruptible push
  and MR jobs; scheduled and tag pipelines keep running.
- Pushes to the protected default branch, including merged MRs, run the full
  CI matrix. After the blocking checks pass, CI publishes a CLI snapshot and
  updates the WEngine hub.

- [WEngine hub](https://gitlab-pages.homelab.lan/simulators/wengine/) (GitLab
  sign-in and project membership required): docs, coverage, benchmark results,
  and build information from the latest published default-branch pipeline.
  The hub displays the commit, branch, pipeline, and UTC publication time.
  Coverage includes source-line drill-down; benchmarks show local vs. CI results,
  machine details, per-case deltas, and CSV downloads. CI and Builds links to
  preset results, exact job evidence, and any release archive from that pipeline.
  See [Pages configuration](docs/dev/regeneration.md#publish-the-wengine-hub).
- Preset tests: each job configures and builds its preset once with ccache,
  then runs CTest and CLI smokes in the same job. Branch-push dev tests default
  to two CTest slots when the runner reports at least two CPUs.

  | Job | Preset | Compiler and build |
  |---|---|---|
  | `test:gcc:dev` | `dev` | GCC, strict Debug |
  | `test:gcc:test-opt` | `test-opt` | GCC, Release |
  | `test:clang:dev` | `dev` | Clang 19, strict Debug |

  - Each job uploads its evidence under `out/ci/<job-slug>/`, for example
    `out/ci/test-gcc-dev/`. Available logs, `compile_commands.json`, `Testing/`
    and JUnit reports are kept for one week, including on failure. GitLab
    reads `junit.xml` and `retry-junit.xml` from that directory.
  - After building the preset, run the same checks locally with
    `tests/ci/run_preset_tests.sh dev build-dev out/ci/local-dev`.
  - Smokes: `PhysicsSimApp sim run --steps 100 --particles 1` (asserts
    `steps: 100`) and REPL `printf 'ohm 12V 3A\nexit\n'` (asserts `R = 4`).
  - The full preset jobs check for Python's `pty` module and verify the
    PTY smokes, `assert_probe_rejections`, and `logic_gpu` in CTest's JSON inventory.
  - Tests labeled `ci-retry` in CMake run with `--repeat until-pass:2`
    and retain verbose output from each attempt. CI runs all other tests
    once, including `tcp_worker` after the WENGI-58 fix.
- Logic GPU coverage: CPU test jobs verify `gpu_stub.cpp` in their compile
  database. The optional `build:logic-hip` schedule check compiles for `gfx1030`.
  See [Logic GPU coverage](docs/dev/index.md#logic-gpu-coverage).
- Benchmark smoke (WENGI-41): in full CI pipelines,
  `benchmark:gcc:release` builds `bench` once, verifies
  `-O3` and `NDEBUG` in the compile commands, then runs all enabled benchmarks
  with short inputs and a 30-second timeout each. `bench_logic --smoke` runs
  scalar and batched cases. Timing CSVs and logs are in `out/ci-bench/`;
  configure/build logs and the compile database are in `out/ci/benchmark-gcc-release/`.
  Smoke checks have no speed thresholds and do not test for constant folding.
- Benchmark comparison (WENGI-106): the same job runs the fixed performance
  workloads and retains CSVs, logs, and machine metadata in
  `out/ci-bench/performance/`. See [how to refresh the local baseline](docs/benchmarks/index.md#refresh-the-pages-baseline).
- Install smoke (WENGI-63, WENGI-88): after its tests pass, `test:gcc:test-opt`
  installs the tested Release build and checks its CMake exports for checkout
  paths. `smoke:install-consumer` relocates that prefix, builds `tests/consumer_smoke`
  against it, and checks both CLI exports and `PhysicsSimApp ohm 12V 3A`.
  Consumer logs and JUnit are retained in `out/install-smoke/` even on failure;
  the verified prefix is passed to packaging as `out/install/`.
- Releases (WENGI-42, WENGI-86): `package:cli-archive` packages the verified
  install tree as `PhysicsSimApp-<version>-<os>-<arch>.tar.gz` with a SHA256
  sidecar. `smoke:release-runtime` checks the checksum, dynamic libraries,
  Ohm's law output and a ten-step simulation on Debian 13 without a checkout.
  `publish:package` uploads that pair for eligible version tags, protected
  default-branch pushes, and opted-in default-branch schedules.
  - Push a protected `v<CMake project version>` tag after full scheduled
    validation passes for that SHA. See the [tag gate](docs/dev/regeneration.md#gate-versioned-packages).
  - The smoke job uses the prebuilt `workshop-images/cpp-runtime:stable`
    image, which supplies the documented runtime libraries.
  - Retries upload only missing files, reject conflicting content, and
    verify both registry files before succeeding. `test:release-publish-fixture`
    checks this against a local registry fixture.
- Release evidence: the preset jobs retain `compile_commands.json`,
  `coverage:gcc` retains the coverage HTML, and `benchmark:gcc:release` retains
  the timing CSVs. GitLab job artifacts request a one-week expiry.
- The `Full compilation` schedule runs on the protected default branch
  on Wednesdays at 20:00 Europe/Warsaw. It runs the full matrix, including
  Memcheck on the runner, signal, and logic tests. Valgrind logs are in
  `out/ci/test-gcc-dev/Testing/Valgrind/`. Set `WENGINE_CI_PUBLISH_MAIN_SNAPSHOT=1`
  on the trusted schedule to publish `-main.<pipeline IID>` packages.
- Strict builds: `test:gcc:dev` and `test:clang:dev` treat warnings as errors for
  enabled first-party targets, including the CLI, link tools, tests, and
  benchmarks. To opt in locally, configure with `-DWENGINE_WARNINGS_AS_ERRORS=ON`.
- [Sanitizers](docs/dev/index.md#sanitizers): `sanitize:asan-ubsan` runs
  diagnostics probes and the full GCC `dev` suite. `sanitize:tsan` uses Clang
  only and runs the reduced `tsan` CTest subset.
- Parser fuzzing (WENGI-64): `smoke:parser-fuzz` runs the [Clang libFuzzer parser
  smoke tests](docs/tests/index.md#parser-fuzz-smoke) and uploads failing inputs.
- Security scans (WENGI-66): `semgrep-sast` and `secret_detection` use the
  built-in templates on GitLab CE 19.6.3 and the Linux amd64 Docker runner.
  They run on merge requests, branch pushes, and branch schedules.
  Both skip submodule checkout and exclude `external/` from findings.
  Secret detection uses the template's commit-range scan; CI does not
  enable a full-history scan.
  - Download `gl-sast-report.json` or `gl-secret-detection-report.json` from
    the corresponding job's artifacts. Review new findings against the
    source and record confirmed issues or false positives during MR review.
    Revoke or rotate confirmed secrets before removing them; keep their
    values out of review comments. Scanner errors fail the job; findings
    require manual triage on CE.
  - [GitLab dependency scanning](https://docs.gitlab.com/user/application_security/dependency_scanning/)
    is deferred: it requires Ultimate, and WEngine's CMake dependencies
    and Git submodules aren't inventoried by the default lockfile scan.
    Revisit when Ultimate is available and CI can generate an SBOM covering
    those dependencies.
- Coverage (WENGI-41, WENGI-98): in full CI pipelines,
  `coverage:gcc` runs CTest in a separate GCC-instrumented `dev` tree. GitLab
  shows the job's project-source line coverage and its CTest results.
  - Browse `out/ci-coverage/html/index.html` or download `coverage.info` from
    the same artifact directory. Both report line coverage and exclude tests,
    benchmarks, generated code, and dependencies. Reproduce with
    `bash .gitlab/ci/coverage.sh` using GCC, matching `gcov`, and `lcov`/`genhtml`
    from the CI image.
- MR timing: compare completed pipelines for the same commit on the
  same runner class, first with a cleared project runner cache and then
  a warmed cache. Record GitLab pipeline duration and queue time against
  the agreed MR budget, and use `out/ci/<job-slug>/ccache.txt` to
  confirm the observed hits and misses.
- Format: `lint:format:changed` blocks branch pushes on formatting errors in C/C++
  files changed against the push before-SHA, excluding `external/`.
  An unavailable base falls back to tracked files; Git enumeration errors fail
  the job. `lint:format:full` checks the tracked tree in full CI pipelines.
- Tidy/cppcheck: see [static analysis scope, reports, and review](docs/dev/index.md#static-analysis).
- Options (WENGI-39): `smoke:gui-cli` builds `WEngineGui` and checks exit codes
  for headless `--help` (0) and unknown arguments (2); `smoke:tui-off` runs with `BUILD_TUI=OFF`
  (`--tui` exits 1, rebuild hint) while baselines set TUI on + ROS2 off
  explicitly; `smoke:cli-off` checks the library-only build and runs one engine test;
  advisory [`test:ros2-hil`](docs/ros2.md#ci-coverage) runs ROS-enabled tests and live DDS checks.
- CLI drawing (WENGI-93): GCC `test:gcc:dev` requires SDL2 in the CLI renderer
  and runs the headless BMP tests. `test:no-gui-discovery` disables SDL2/Vulkan
  discovery and runs the CLI refusal tests as part of full CTest.
- Docs (WENGI-40): `check:living-spec` runs on every pipeline, including
  code-only changes. See [the local check](docs/dev/regeneration.md#check-the-living-spec).

Reproduce the [lint jobs](.gitlab/ci/lint.yml) from the root of a clean
checkout of the commit to check, with submodules initialized, in the CI
`cpp:stable` image. Set `base` to the push before-SHA for changed-file formatting.

```sh
python3 .gitlab/ci/lint.py format --base "$base"
python3 .gitlab/ci/lint.py format --full --files ci-format-full-files.txt
python3 tests/ci/test_lint.py
cmake --preset dev && python3 .gitlab/ci/lint.py tidy
bash -euo pipefail -c '
  fail=0
  python3 .gitlab/ci/lint.py cppcheck || fail=1
  cppcheck-htmlreport --file=ci-cppcheck.xml --title="WEngine cppcheck" \
    --report-dir=ci-cppcheck-report --source-dir="$PWD" > ci-cppcheck-html.log 2>&1 || fail=1
  exit "$fail"
'
```

CI uses the `cpp:stable` and `cpp-ros2:stable` images from
`workshop-images`. The GCC Debug and Clang preset jobs populate their
respective caches; the other standard compile jobs read them. Update the
cache prefix when the toolchain changes. To build and use the C++ image
locally:

```sh
docker build -f cpp/Dockerfile -t cpp:local ../workshop-images
docker run --rm -v "$PWD:/work" -w /work cpp:local \
  bash -c 'cmake --preset dev && cmake --build --preset dev && ctest --preset dev'
```

For the Zephyr firmware job and its artifacts, see
[Firmware builds in CI](docs/zephyr-hil.md#firmware-builds-in-ci).

## Run (CLI)

```sh
./build/PhysicsSimApp                  # interactive REPL
./build/PhysicsSimApp ohm 12V 3A       # headless: run once and exit
./build/PhysicsSimApp s0 rate --power 2kW --const 1000imp/kWh
./build/PhysicsSimApp --help
./build/PhysicsSimApp --tui                 # ncurses TUI: same commands, form-guided display
```

TUI (`--tui`): the full CLI over ncurses — every line runs on the async
worker through `cli::Shell::execute`, so text stays byte-identical to the
REPL/headless CLI by construction (pinned by `test_tui_exec` over every
registry command: goldens + usage errors + stray positionals, and
completion == REPL `complete_line`). History is the shared REPL file
(`$XDG_CACHE_HOME/wengine/history`). `ctest -R tui_pty_smoke` drives
launch/theme selection/run/complete/history-recall/quit headlessly on a PTY. F9
opens the theme settings pane: use Up/Down to preview a palette, Enter to
save it as the default theme, or Esc to cancel the preview. The choice is
stored in `$XDG_CONFIG_HOME/wengine/tui-theme` (fallback:
`~/.config/wengine/tui-theme`). Built-in
themes include Catppuccin Mocha, Dracula, Nord, Gruvbox Dark, Tokyo Night,
Light, and Terminal. F3 opens guided
forms; the command forms use declarative argument profiles in a two-pane
builder (Ctrl-B then Left/Right switches panes, Space selects/deselects
viable inputs; mode/op-specific fields are filtered and computed values are
dimmed). Enum-valued fields show a `[choice]` marker: Space opens an
option dialog (Up/Down moves, Enter picks, Esc cancels) instead of typing,
with static options declared once per field and registry vocabularies
(solvers, signal kinds, `ic` chips/ops) resolved centrally, so future
enum arguments scale without pane changes. `tests/tui/tui_pty_smoke.py` checks Ohm pair selection and S0 mode
switching. F4 opens run builders; both builders use the same two-pane
pattern with solver/kind-specific options and prerequisite states (`sim run`
hides signal-only UART/selects under projectile and gravity under signal;
`sig run` shows duty only for square/pulse and `--rate` only with `--paced`),
and the same Space-choice dialogs for `--solver`/`--sig-kind`/
`--sig-quantity`/`--emit-uart-mode`.
The PTY smoke exercises sim solver-profile switching and signal argument
selection; non-TTY refusal (exit 1) and `--tui extra` usage (exit 2) are
covered there too. Initial theme can
also be selected with
`WENGINE_TUI_THEME=catppuccin-mocha|dracula|nord|gruvbox-dark|tokyo-night|light|terminal`
(overrides the saved preference; default: `terminal`; `default` is an alias).
Colors use ncurses/terminfo
with 256-color palettes where available and degrade to the terminal's
available colors. `NO_COLOR` disables colors while keeping the full-screen
interface; unknown theme names fall back to `terminal`.

Headless mode passes `argv` straight to the command — no shell startup, no
re-tokenizing (an argument containing spaces stays one argument), exit code
is the command result (`0` ok, `1` runtime/check failure, `2` usage error;
`exit`/`quit` map to `0`). With no arguments the interactive REPL starts.

REPL commands: `help [cmd]`, `exit`/`quit`, plus registered commands
(`ohm`, `s0`, `i2c`, `ldo`, `led`, `sim`, `sig`, `ic`, `logic`).
`logic` enters a module sub-shell (`[logic]> `, `back` leaves;
`logic <verb>` also works one-shot) — the reusable session pattern
future modules follow (see `docs/logic.md`). Verbs cover add/list/wire/
unwire/unshare/remove/ignore/use/pull/unpull/set-delay/unset-delay/tie/untie/reset/solve/truth/optimize/draw/
save/load/export, `import-verilog` (the documented scalar Verilog subset
-> validated workspace replacing the current one; `docs/logic.md` §12),
`export-verilog` (workspace -> one simulatable Verilog module with
stable gate-name stems; combinational nets round-trip through
`import-verilog`), `import-vhdl` (the documented scalar VHDL subset
-> validated workspace replacing the current one; `docs/logic.md` §12),
plus sequential `step`/`poke`/`peek`; `tie A.1 B.2` shorts two dangling inputs to one net
(canonical lowest-pin rep, one block input per class) so NAND(a,a)
inversion is first-class. `wire --shared` marks an input as an allowlisted
shared (multi-driver) net — up to 4 drivers per input, resolved through the
shipped four-value funnel with per-net contention counted loudly in
`solve`/`step`; `unshare` clears the mark once ≤1 driver remains.
`add TBUF` makes an enable-gated buffer (pin 1 = data, pin 2 = enable,
active-high; released enable drives high-Z) for disconnectable drivers,
and `pull <TO.i> up|down` names an all-floating net's idle level
(`unpull` clears it; pulled dangling inputs terminate out of the block
interface). `set-delay <GATE> <VALUE>` annotates a gate with a
propagation delay in whole picoseconds (`unset-delay` clears it;
bare integers mean picoseconds, `1.5ns`-style suffixes convert
exactly) — stored and listed (`delay=1500ps`), never simulated
(evaluation stays zero-delay). Sequential blocks use readable named pins
(`DFF1.D`, `DFF1.CLK`, `DFF1.Q`, plus negated `DFF1.NQ` — dangling NQ
is ignored unless wired or `use`d; numeric aliases still work).
`add DFF --inputs 5` makes the full control set (`RST`/`SET`/`EN`)
for counters/FSMs with priority `RST > SET > EN-hold > D`
(reset wins); unconnected controls read inactive. `add JK` (pins
`J`/`K`/`CLK`: hold/reset/set/toggle) and `add T` (pins `T`/`CLK`:
hold/toggle) cover classic counter/divider designs without emulating
them from DFFs. Level latches need no clock: `add DLATCH` (pins `D`/`EN`:
`EN=1` transparent, `EN=0` frozen) holds buses, and `add SRLATCH` (pins
`S`/`R`: set/reset/hold, `S=R=1` illegal and refused) holds async
handshake flags. Runnable workspaces live in
`examples/logic/` (`nand_pair`, `fanout`, `parity3`, `tieoff`,
`tied_demorgan`, `shared_bus`, `buffer_bus`, `glitch_chain`,
`race_window` — each header shows its run command). Verilog examples
live in `examples/logic/verilog/` (`half_adder`, `mux_assign`,
`full_adder`) for `logic import-verilog`, and `examples/logic/vhdl/`
(`half_adder`, structural port maps) for `logic import-vhdl`.
Reset + stall:

```text
> logic add DFF --inputs 5
> logic ignore DFF1.CLK
> logic poke DFF1.D=1
> logic step 1                  # DFF1.Q: 0->1
> logic poke DFF1.RST=1         # DFF1.Q: 1->0 (no clock needed)
> logic poke DFF1.RST=release
> logic poke DFF1.EN=0
> logic step 2                  # DFF1.Q: 0 (no change) — stalled
```
Shared (multi-driver) nets need an explicit per-input mark:
```text
> logic load examples/logic/shared_bus.yaml
> logic solve --in 11110
OR1.Y=1
contention: OR1.1=0 (total 0)
> logic solve --in 11000
contention: OR1.1=1 (total 1)
Error: solve failed
```
Gated buses disconnect one driver and idle the parked net:
```text
> logic load examples/logic/buffer_bus.yaml
> logic unwire AND1.Y OR1.1      # park the bus: only the buffer drives
> logic solve --in 1100          # enable low: buffer released, pull-up idles high
OR1.Y=1
contention: OR1.1=0 (total 0)
> logic pull OR1.1 down
pulled OR1.1 down
> logic solve --in 1100          # same parking, idle low now
OR1.Y=0
contention: OR1.1=0 (total 0)
> logic unpull OR1.1
unpulled OR1.1
> logic solve --in 1100          # no pull: the float fails loudly
contention: OR1.1=0 (total 0)
Error: solve failed
```
Propagation delays annotate gates without changing resolution:
```text
> logic add AND
> logic add NOT
> logic wire AND1.Y NOT1.1
> logic set-delay AND1 1.5ns
set AND1 delay=1500ps
> logic list
gates (2):
  AND1 AND inputs=2 fanout=1 delay=1500ps
  NOT1 NOT inputs=1 fanout=0
wires (1):
  AND1.Y -> NOT1.1
inputs (2):
  AND1.1
  AND1.2
outputs (1):
  NOT1.Y
ignored (0):
  (none)
ties (0):
  (none)
> logic solve --in 11            # annotation stored, never simulated
in: 11 (AND1.1=1 AND1.2=1)
NOT1.Y=0
> logic unset-delay AND1
cleared AND1 delay
```
The opt-in timing mode honors those annotations per invocation
(`--with-delays` on `solve`/`step`/`truth`) and reports the ordered
event trace through transients to the drained settled state — the
zero-delay fast path stays byte-identical:
```text
> logic load examples/logic/glitch_chain.yaml
> logic solve --in 1 --with-delays
in: 1 (NOT1.1=1)
timing: unit 1ps, 0 annotated
  t=0ps NOT1.1: 0->1
  t=1ps NOT1.Y: 1->0
  t=1ps AND1.Y: 0->1
  t=2ps NOT2.Y: 0->1
  t=3ps NOT3.Y: 1->0
  t=4ps AND1.Y: 1->0
settled in 4ps
AND1.Y=0
> logic load examples/logic/race_window.yaml
> logic poke DFF1.D=1
> logic step --with-delays
clk: cycle 1 (1 edges)
timing (edge 1): unit 1ps, 2 annotated
  t=7ps DFF1.Q: 0->1
  t=7ps DFF1.NQ: 1->0
  t=10ps BUF1.Y: 0->1
settled in 10ps
DFF1.Q: 0->1 (NQ 1->0)
DFF2.Q: 0 (no change)
DFF2.Q=0
```
`--help`/`-h` also print help. Return codes: `0` ok, `1`
runtime/unknown-command error, `2` argument/usage error, `-1` internal exit
signal (REPL loop only).

Interactive input (TTY) has shell-style line editing with persistent
history: `Up`/`Down` recall previous commands (current draft is kept while
browsing), `Left`/`Right` move the cursor, `Backspace`/`Del` delete,
`Home`/`End` (or `Ctrl-A`/`Ctrl-E`) jump, `Ctrl-U`/`Ctrl-K`/`Ctrl-W` kill
text, `Ctrl-L` clears the screen, `Ctrl-C` cancels the line, `Ctrl-D` on an
empty line exits. `Tab` autocompletes: command names (`o` → `ohm `),
`help` arguments, modes (`s0 r` → `s0 rate `), option names
(`s0 --` lists `--power --const …`) and option values (`ohm --from=`
lists `ui ur ir …`). One match completes plus a space; several complete the
common prefix or list candidates in columns. Each command provides its
vocabulary via an optional `complete` spec member (checked into the
compile-time registry). History (cap 500, skips blanks and consecutive duplicates)
is stored at `$XDG_CACHE_HOME/wengine/history` (fallback
`~/.cache/wengine/history`). Piped input keeps plain `getline` behavior, so
`printf 'ohm 12V 3A\nexit\n' | ./build/PhysicsSimApp` still works.

```text
> ohm 12.4V 0.54A
U = 12.4 V
I = 0.54 A
R = 22.963 Ohm
P = 6.696 W

> ohm --u 12V --r 4Ohm      # solve from U+R
> ohm --i 2A --r 5Ohm       # solve from I+R
> ohm --u=1kV --i=2A        # SI prefixes: mV/kV/MV, mA/kA, mOhm/kOhm/MOhm
> ohm --help
```

S0 pulse output (energy meter, constant `C` in `imp/kWh`):

```text
> s0 convert --const 1000imp/kWh     # imp/Wh, imp/J (= imp/Ws), J/Wh/kWh per imp
> s0 rate --power 2kW --const 1000imp/kWh        # f [Hz], T [s], imp/min, imp/h
> s0 power --freq 0.5556Hz --const 1000imp/kWh   # inverse: pulse rate -> W/kW
> s0 energy --pulses 500 --const 1000imp/kWh     # inverse: pulses -> kWh/Wh/J
> s0 pulses --power 2kW --time 1h --const 1000imp/kWh
> s0 pulses --energy 2kWh --const 1000imp/kWh    # energy batch -> pulse count
> s0 full --u 230V --i 10A [--pf 1.0] --const 1000imp/kWh [--time 1h]
```

Core identity: `f = P * C / 3_600_000` (`P` in W, `f` in Hz == imp/s);
`N = E_kWh * C`. Meter-constant forms accepted: `imp/kWh`, `imp/Wh`,
`imp/J` (== `imp/Ws`), `imp/kJ`, `imp/MWh`. Energy units: `J`/`Ws`/`kJ`/
`Wh`/`kWh`; power `W`/`kW`; time `s`/`ms`/`us`/`ns`/`min`/`h`.

I2C bus resistors (NXP UM10204 §7.1 pull-up sizing + series checks):

```text
> i2c pullup --vdd 3.3V --cb 200pF            # Rp window, rec, E12, tr/I/P
> i2c series --vdd 3.3V --cb 200pF --rp 1.2kOhm --rs 100Ohm
> i2c full --vdd 3.3V --cb 200pF --rp 1.2kOhm --rs 100Ohm   # + PASS/FAIL
```

Core identities: `Rp(min) = (VDD − VOL) / IOL`,
`Rp(max) = tr / (0.8473 · Cb)`; `Rs ≤ min((0.3·VDD − VOL)/IOL, Rp(max) − Rp)`.
Speed presets (`--speed std|fast|fmp`, default `fast`): tr 1000/300/120 ns,
Cb max 400/400/550 pF, IOL 3/3/30 mA. `--vol/--iol/--tr` override any preset.
Hs-mode is rejected (current-source pull-ups, UM10204 §5). Capacitance units:
`F`/`mF`/`uF`/`nF`/`pF`; resistance `Ohm`/`kOhm`; time `s`/`ms`/`us`/`ns`.

Generic LDO linear regulator (no part-specific numbers — IC datasheet
calculators stay under `ic`):

```text
> ldo --vin 5V --vout 3.3V --iout 500mA               # headroom, P, eff, PASS
> ldo --vin 5V --vout 3.3V --iout 500mA --iq 50uA --vdo 0.3V
> ldo --vin 5V --vout 3.3V --iout 500mA --ta 85 --rth 100 --tjmax 125
```

Core identities: `headroom = VIN − VOUT` (must stay ≥ `Vdo`),
`IIN = IOUT + Iq`, `Ppass = (VIN − VOUT) · IOUT`, `Pq = VIN · Iq`,
`eff = VOUT·IOUT / (VIN·IIN)`, `TJ = TA + Ptot · RthJA`.
Exit `0` on `PASS`, `1` on dropout/thermal `FAIL`, `2` on usage error.
Current units: `A`/`mA`/`uA`; `--ta`/`--rth`/`--tjmax` are plain
numbers (`C`, `C/W`, `C`).

LED series resistor (generic — user supplies `Vf`/`If`, so no part lives
under `ic`):

```text
> led --vs 5V --vf 2V --if 20mA                  # Rs exact + E12 pick, P, eff
> led --vs 5V --vf 3.2V --if 20mA --rs 100Ohm    # evaluate the Rs at hand
> led --vs 5V --vf 2V --if 20mA --prating 0.25W  # resistor power check
```

Core identities: `headroom = VS − VF` (> 0 required),
`Rs = headroom / IF`, `IF' = headroom / Rs_used`,
`Pres = headroom · IF'`, `eff = VF / VS`.
Default pick is the nearest E12 (same snap as `i2c`, next-decade rule
included); `--prating` adds a dissipation `PASS`/`FAIL`.
Exit `0` on `PASS`, `1` on infeasible headroom/rating `FAIL`.

IC-specific calculators (datasheet formulas, one chip per solver under
`solvers/ic/`, all behind the single `ic` command so parts never bloat
the top level):

```text
> ic --help                                   # lists registered chips
> ic ap63205 spec                             # fixed 5V / 1.1MHz part constants
> ic ap63205 inductor --vin 12V               # L, IL(peak) vs 2.5A limit, tON
> ic ap63205 cout --vin 12V --esr 5mOhm       # ripple + transient COUT(min)
> ic ap63205 uvlo --von 8V --voff 7V          # EN divider R5/R6
> ic ap63205 delay --ts 10ms                  # EN sequencing capacitance
> ic ap63205 thermal --vin 12V --ta 85        # TJ vs +125C design target
> ic ina219 cal --imax 15A --rshunt 2mOhm     # Cal/PGA/BRNG design (SBOS448G)
> ic ina219 decode --shunt 0x07D0 --bus 0x5D98 --cal 20480 --lsb 1mA
> ic ina219 config --brng 16 --pga 40 --avg 128 --mode bus
> ic tmc22xx current --rsense 220mOhm         # IRMS/peak vs 1.2A/2A ratings
> ic tmc22xx chop --freq 25kHz --fclk 12MHz   # TOFF/tBLANK from chopper target
> ic tmc22xx stealth --vm 24V --rcoil 5Ohm --icoil 0.5A  # ILower + PWM_AMPL
> ic tmc22xx velocity --tpwmthrs 500 --fclk 12MHz  # TSTEP<->Hz/rpm/VACTUAL
```

Each chip dispatches its own subcommands (`ic <chip> <op> [options]`);
new parts register under `ic`, never as new top-level commands.

Stepped simulation (engine vertical slice — runner + state + sinks):

```text
> sim run --steps 100 --particles 1
sim run: solver=projectile g=9.81
steps: 100 x 0.01s -> t=1s
particles: 1
p0: x=10 y=5.04595 vx=10 vy=0.19
> sim run --steps 20 --dt 10ms --particles 2 --emit-csv run.csv --emit-every 10
> sim run --steps 100 --emit-shm /wengine-demo &
> link_sample /wengine-demo --frames 5   (live SHM read in another terminal)
> link_bridge record /wengine-demo rec.csv --frames 5 &
> link_bridge play run.csv /wengine-demo --rate 10   (replay a CSV log onto the bus)
> sim run --steps 1000 --emit-tcp 192.0.2.20:9000   (TCP LinkFrame stream)
> sig run --steps 1000 --emit-udp 192.0.2.20:9001   (compact UDP frames)
> sim run --steps 100 --paced                       (real-time wall-clock pacing)
> sig run --sig-kind sine --sig-freq 1kHz --dt 0.1ms --paced --rate 1kHz --emit-shm /wengine-sig
> sim run --solver logic --seq-file counter.yaml --steps 4 --emit-csv seq.csv
sim run: solver=logic
steps: 4 x 0.01s -> t=0.04s
particles: 0
```

All `sim` parameters are named (`--solver`, `--steps`, `--dt`, `--gravity`,
`--particles`, `--x0/--y0/--vx0/--vy0`, `--emit-csv`, `--emit-shm`,
`--emit-tcp`, `--emit-udp`,
`--emit-every`, `--emit-<csv|shm|tcp|udp>-stride`,
`--emit-<csv|shm|tcp|udp>-select`, `--emit-udp-budget BYTES`,
`--paced`, `--rate`); the CSV log carries the full snapshot stream for replay,
while `--emit-shm <name>` publishes every emitted snapshot to a
wengine-link SHM segment for realtime local consumers (`examples/
link_sample` prints them live; the segment lives while `sim` runs). `--solver` selects from the
compile-time solver registry (default `projectile`; unknown names list what's
available), so new stepped solvers become runnable without touching the CLI —
`--gravity` applies to `projectile` only, particle population is generic setup.
TCP actively connects to the listening reader at `host:port` and sends a
version/domain hello followed by length-prefixed full frames. UDP sends
versioned compact datagrams containing only used entries, each fitting the
`--emit-udp-budget` payload budget (default 1200 bytes: MTU-safe on
1280-byte IPv6-minimum and 1500-byte Ethernet paths); an indivisible
over-budget record is refused loudly with a `need=` diagnostic instead of
fragmenting. Both transports are
non-blocking; use `--emit-every` (global Runner gate) plus per-output
`--emit-<out>-stride N` (step-aligned, `0` = muted) and, for signal outputs,
`--emit-<out>-select <s0,s1>` (stable serials) to decimate high-rate
simulations — an output sees steps divisible by both gates, and decimation
may alias a waveform (see `docs/delivery.md` sec. 2). Keep the recorder at
full rate while live outputs decimate/subscribe; outputs needing >64 channels
are rejected before running. Use
reader-side `LagStats` to observe network loss. Both commands run a fast
batch by default; `--paced` spaces fixed-dt steps against absolute
steady-clock deadlines instead (no drift, no skipped steps, `dt`
unchanged), with `--rate <Hz>` setting wall steps per second (default
`1/dt` = real-time). Late steps run immediately and are counted in the
`paced:` summary line, never skipped; Ctrl-C stops at a step boundary.
Three clocks stay separate: waveform Hz (`--sig-freq`, the physics),
sample rate `1/(dt*emit_every)`, and paced packet rate. Wire details and measured
rate budgets are in [docs/signals.md, section 5](docs/signals.md#5-transports-stream-out).

Signal generation (`sig run` — its own command, so solver vocabularies never
bloat `sim run`): unlimited sources, stamped U/I:

```text
> sig run --sig-kind sine --sig-freq 1kHz --sig-amp 3.3V --steps 1000 --dt 0.1ms
> sig run --sig-kind square --sig-freq 50Hz --sig-amp 5V --sig-duty 0.25
> sig run --sig-kind noise --sig-amp 1V --sig-seed 7 --sig-count 2
> sig run --sig-kind dc --sig-offset 2.5V --emit-csv sig.csv --emit-shm /wengine-sig
> sig run --sig-kind expression --sig-expr 'sin(2*pi*440*t)*0.5'
> sig run --sig-kind table --sig-table wave.csv --steps 1000
> sig run --sig-kind lua --sig-lua wah.lua --steps 1000
> sig run --sig-kind sine --sig-freq 1kHz --sig-amp 3.3V --forever
> sig run --sig-kind sine --sig-freq 1kHz --paced --plot   (live window)
> sig run --sig-kind sine --sig-freq 1kHz --dt 0.1ms --emit-uart /dev/ttyUSB0 --emit-every 4
```

Python signal receivers are under `examples/` (stdlib only). Start one in
the listening terminal, then run the publisher against that host/port:

```sh
python3 examples/link_tcp_signal_receiver.py --bind 0.0.0.0 --port 9000
./build/PhysicsSimApp sig run --sig-kind sine --sig-freq 1kHz --sig-amp 3.3V \
  --steps 100 --dt 0.1ms --emit-tcp 127.0.0.1:9000

python3 examples/link_udp_signal_receiver.py --bind 0.0.0.0 --port 9001
./build/PhysicsSimApp sig run --sig-kind sine --sig-freq 1kHz --sig-amp 3.3V \
  --steps 100 --dt 0.1ms --emit-udp 127.0.0.1:9001
```

The TCP sample validates the hello/version/domain and length-prefixed frames;
the UDP sample validates compact datagrams and prints sequence-gap counts.
`link_socket_protocol.py` contains their shared standard-library decoder.
The Zephyr HIL samples live in `examples/zephyr/` (UART stream + control
app, TCP socket app, shared C99 parsers): wiring, baud budgets, and build
steps are in `docs/zephyr-hil.md`.

For a live graph instead of terminal output, install Matplotlib and use the
TCP plotter:

```sh
python3 -m pip install matplotlib
python3 examples/link_tcp_signal_plot.py --port 9000 --history 1000
./build/PhysicsSimApp sig run --sig-kind sine --sig-freq 1kHz --sig-amp 3.3V \
  --steps 1000 --dt 0.1ms --emit-tcp 127.0.0.1:9000
```

The equivalent UDP plotter listens on port `9001` and exits after three idle
seconds by default:

```sh
python3 examples/link_udp_signal_plot.py --port 9001 --history 1000
./build/PhysicsSimApp sig run --sig-kind sine --sig-freq 1kHz --sig-amp 3.3V \
  --steps 1000 --dt 0.1ms --emit-udp 127.0.0.1:9001
```

Without any external app, `sig run --plot` opens an in-process live window
instead (SDL2 build, needs a display) — independent of the `WEngineGui`
backend and of the `--emit-*` receivers above:

```sh
./build/PhysicsSimApp sig run --sig-kind sine --sig-freq 1kHz --paced --plot
```

The window draws every emitted tick as it arrives; closing it stops the
run at a step boundary like Ctrl-C, and a finished finite run parks the
final frame until the window closes.

Kinds: `sine square triangle saw dc pulse noise sum expression table lua`
(`--sig-kind`, Tab-completed).
`--sig-freq` (`Hz`/`kHz`), `--sig-amp`/`--sig-offset` (`V`/`mV`/`kV` or
`A`/`mA` per `--sig-quantity U|I`), `--sig-phase` (rad), `--sig-duty`
(square/pulse high fraction), `--sig-seed` (noise; source `k` uses
`seed+k`), `--sig-count` (identical sources, default 1).
`--sig-expr '<math>'` compiles a closed expression over `t` (source
seconds): literals, `t`, `pi`, `e`, `+ - * / ^`, unary `-`, `sin cos exp
log sqrt abs`, `min(a,b)` `max(a,b)`, parentheses — div-by-zero and
out-of-domain fail the step loudly, never NaN. `--sig-table <csv>`
replays a waveform file (header `time,value`, SI seconds + SI value,
linear interp, clamped ends, bit-exact on exact time hits).
`--sig-lua <file>` runs a sandboxed Lua 5.4 script per step (pure
function of `t/seed/step/dt`, must return a number; `math`+`string`+small
pure base only — no `io/os/package/debug`, instruction budget enforced,
every failure stops the step loudly).
Runnable examples live in `examples/lua/` (`sine`, `chirp`, `burst`,
`seed_detune`, `softclip` — each header shows its run command).
`--emit-csv` writes the signals log (`step,time,sig_id,value,quantity`,
exact round-trip); `--emit-shm` publishes signal channels
(`sig.<slot>.U`). `sim run --solver signal` runs one default 1 Hz sine
(zero particles); mixed particle+signal runs pass `--particles N` there.
`--forever` ignores `--steps` and keeps one continuous fixed-step run alive
until Ctrl-C; interruption is handled at a step boundary and then sinks are
flushed and closed normally.
`--control-tcp <host:port>` (SIG-10) listens for text-line commands
(`HELLO/PING/LIST/ADD/SET/START/STOP/DROP`; `SELECT` reserved for the
future mux) from any number of TCP clients: commands apply at exact step
boundaries in fixed channel order with last-writer-wins per
(source, param) and log for replay, e.g. `SET 0 FREQ 50` retunes a live
sine without restarting the run. The per-source family (SIG-6) speaks
those same verbs as ready-made clients against a running
`sig run --control-tcp` (sources address by stable serial, values parse
like the batch run — the wire carries SI doubles):

```text
> sig list --control-tcp 127.0.0.1:9002
> sig add --control-tcp 127.0.0.1:9002 --sig-kind square --sig-freq 50Hz --sig-amp 5V
> sig add --control-tcp 127.0.0.1:9002 --sig-kind sum --sig-operands 0,1
> sig set 1 --control-tcp 127.0.0.1:9002 --sig-freq 60Hz --sig-amp 2.5V
> sig stop 1 --control-tcp 127.0.0.1:9002
> sig start 1 --control-tcp 127.0.0.1:9002
> sig drop 1 --control-tcp 127.0.0.1:9002
```

See `docs/signals.md` for the full design (routing, control plane, Lua,
Zephyr transports).

Argument forms (see `wengine/cli/args.hpp`): positional values with unit
suffixes (`12V`, `0.5A`, `4Ohm`, bare numbers = SI units), named options
`--key value` / `--key=value` / `-k value` (`--u/-U/--voltage`,
`--i/-I/--current`, `--r/-R/--resistance`, `--from ui|ur|ir`), flags
`--help/-h`, single/double-quoted tokens. Max 64 tokens per line
(`kMaxArgs`).

## Architecture

```
include/wengine/<module>/*.hpp   public API (header-only where hot)
src/<module>/*.cpp               implementation 1:1 with headers
apps/cli/main.cpp                 CLI entry (thin)
apps/gui/                         reserved for future GUI
src/cli/                          CLI adapter only (no physics)
tests/  benchmarks/  examples/
```

| Module | Path | Role |
|---|---|---|
| `units` | `wengine/units/units.hpp`, `scales.hpp` | `Dimension<...>`, `Value<Dim>` with dimensional `*`/`/` operators, exact comparisons, `ostream<<` (SI base), `_V`/`_A`/`_mA`/`_uA`/`_Ohm`/`_kOhm`/`_F`/`_pF`/`_nF`/`_uF`/`_s`/`_ms`/`_us`/`_ns`/`_W`/`_J`/`_Wh`/`_kWh`/`_Hz` literals, `scales_for<Dim>` suffix tables (single source of truth for CLI parsing) |
| `solvers` | `wengine/solvers/ohm_law.hpp`, `s0_pulse.hpp`, `i2c.hpp`, `ldo.hpp`, `led.hpp`, `projectile.hpp`, `signal.hpp`, `sequential.hpp`, `registry.hpp`, `solver_registry.hpp`, `run.hpp`, `signal_control.hpp` | Pure stepping/calculation functions, e.g. `OhmLawSolver::solve_from_ui/ir/ur`, `S0PulseSolver::frequency_hz/power_w_from_frequency/pulses_from_power_time`, `I2cBusSolver::solve_pullup/solve_series`, `LdoSolver::solve` (headroom/dropout, pass+quiescent power, efficiency, TJ), `LedSolver::solve` (series Rs, E12 pick, actual current, power-rating check), `ProjectileSolver::step`, `SignalSolver::step`, `SequentialSolver::step` (fixed-step flop/latch edge over the singleton sequential pool, driven by the nested `RunConfig` section) — no I/O; compile-time `SolverRegistry` catalog (mirrors the CLI registry); `ControlBus` step-boundary command drain with fixed channel order, last-writer-wins, and replay log (SIG-10). Part-specific datasheet calculators live apart in `wengine/solvers/ic/` (starter: `template.hpp`), all served through the single `ic` command |
| `signal` | `wengine/signal/types.hpp`, `expr.hpp`, `table.hpp`, `lua.hpp`, `control.hpp` | Signal kinds/params/quantity tags, pure `eval_signal` closed forms, seeded splitmix64 noise, kind/quantity parsing + validation, single quantity table + `DimensionFor`/`stamp` typed binding, sum combinator (operands by stable serial), closed expression programs (RPN, from_chars parsing, div-by-zero/out-of-domain to Status), table CSV replay (linear interp, clamped, bit-exact hits), Lua scripting source (sandboxed 5.4 runtime in an isolated TU — this header is Lua-free), control-plane line protocol vocabulary (strict verb parsing + response builders, no state, no I/O) — no I/O; pool lives in `world` |
| `core` | `wengine/core/status.hpp`, `solver.hpp`, `runner.hpp`, `run_config.hpp` | Unified errors: `Status`/`StatusCode` + `Result<T>` (no exceptions/heap strings), `to_exit_code`/`kExitOk/Runtime/Usage` mapping, `ISolver::step(State&, dt)` interface, `Runner` fixed-step loop (`run`/`advance`) |
| `world` | `wengine/world/entity.hpp`, `particles.hpp`, `signals.hpp`, `state.hpp`, `serialize.hpp` | `Entity` registry (freelist + generations), `Particles` SoA pool, `Signals` SoA pool (stable serials, sum operands, expression programs, append-only table/script stores, entity-attached), `State` (clock + entities + pools), deep-copy `Snapshot` (+ stable particle index+generation + serial-carrying signal arrays, `select_signals` subset filter; `fill_snapshot`/`select_signals_into` reuse caller-owned capacity so steady emission is allocation-free, `take_snapshot` stays the owning-copy convenience), versioned binary save/load (v1 only; older checkpoints refused) |
| `link` | `wengine/link/frame.hpp`, `protocol.hpp`, `socket_publisher.hpp`, `shm_publisher.hpp`, `control_server.hpp`, `uart_codec.hpp`, `uart_publisher.hpp` | Solver-agnostic `Frame` adapters (stable particle IDs) + versioned wire codec (SHM v3 72 B items, socket v3 70 B items); app-edge SHM publisher and POSIX TCP/UDP stream publishers (`wengine_link_net`), exact version/domain gates, compact UDP frames, and lag/loss accounting; domain-free TCP line server for the control plane (same package); UART serial publisher + control pump with COBS framing (same package) |
| `emit` | `wengine/emit/sink.hpp`, `console_sink.hpp`, `csv_sink.hpp`, `signal_sink.hpp`, `routing.hpp` | `ISink::on_snapshot()` observers: human-readable console lines, replay-grade CSV log (`step,time,slot,entity_index,entity_generation,x,y,vx,vy` v3 with stable IDs, legacy 7-col still parses as unavailable, full double precision), signals CSV log (`step,time,sig_id,value,quantity`, exact round-trip + parser), routing wrappers (`SignalSubsetSink` serial subscriptions over a reused scratch buffer, `StrideSink` step-aligned decimation, drop counters); the snapshot reference is valid only for the call — retaining sinks copy or enqueue-owned before returning |
| `physics` | `wengine/physics/components.hpp` | Component declarations solvers operate on |
| `logic` | `wengine/logic/netlist.hpp`, `types.hpp`, `eval.hpp`, `four_state.hpp`, `seq_state.hpp`, `seq_step.hpp`, `adjacency.hpp`, `tie_set.hpp` (pool-owned derived indexes: per-driver successor adjacency, per-leader tie chains, free-slot heap, per-driver shared-feeder counters — maintained by the mutation seam, never serialized) | Gate netlist (slots recycle, per-kind counters never reused), named seq pins + NQ second output with per-sink polarity, DFF RST/SET/EN control set (`RST > SET > EN-hold > D`, reset wins; async-apply with no clock), JK/T flop kinds (JK hold/reset/set/toggle, T hold/toggle — same stepper, sync-only), SR/D latch pair (DLATCH transparent/frozen, SRLATCH set/reset/hold with loud S=R=1 refusal — level settle with no clock, no clock domain), scalar/bit-parallel eval, four-value `resolve_net` funnel (Z transparent, X dominant/conflict), allowlisted shared nets (per-input mark via `wire --shared`/`unshare`, cap 4 attachments, span resolution with polarity, per-net contention counts in session readback), enable-gated buffers (`TBUF`: data + active-high enable, released drives Z) plus per-net pulls (`pull`/`unpull`, all-floating nets idle up/down, pulled dangling inputs terminate out of the interface), per-gate propagation-delay annotation (`set-delay`/`unset-delay`, exact whole picoseconds, stored + listed, honored only by the opt-in `--with-delays` timing mode: transport-delay event traces on `solve`/`step`/`truth` with per-row settle times, zero-delay default byte-identical), clocked `SeqState` pool + global/subset edge stepping, opt-in bulk truth eval (`truth --device`: per-call device request with CPU-identical fallback, portable vocabulary + narrow seam, HIP TU quarantined to `src/logic/gpu_hip.cpp`; `truth --batch-workers N`: level-parallel four-slice batches shared across the thread team, refusing `--workers`/`--device` combinations) |
| `cli` | `wengine/cli/args.hpp`, `command.hpp`, `command_registry.hpp`, `commands.hpp`, `complete.hpp`, `shell.hpp`, `line_reader.hpp` | Zero-copy parser + compile-time registry + `Shell` REPL with history and Tab completion. Two-level `ic` dispatch (`ic_dispatch.hpp` + `ic_registry.hpp`) keeps part-specific chips off the top level |
| `tui` | `wengine/tui/exec.hpp`, `wengine/tui/async.hpp`, `wengine/tui/forms.hpp`, `wengine/tui/forms/` (shared types + one form definition per command), `wengine/tui/batches.hpp`, `wengine/tui/batches/` (shared types + one builder definition per command), `wengine/tui/choice.hpp` (shared ncurses-free enum-choice dialog model + per-field resolvers), `wengine/tui/views.hpp`, `wengine/tui/run.hpp`, `wengine/cli/cancel.hpp`, `src/tui/` | Ncurses front end (`PhysicsSimApp --tui`, `BUILD_TUI`): terminal handling only — every line runs on the async worker (`AsyncTask` + its own `Shell::execute`) with captured output, so TUI text stays byte-identical to the CLI by construction (full-registry parity matrix + completion == REPL); progress + step-boundary Ctrl-C cancel (sinks flushed/closed); guided forms compose argv strings only (F3 browser for closed-form families, with declarative required/optional argument profiles and mode/op-specific filtering in the two-pane builders; Ctrl-B then Left/Right switches panes and Space toggles viable arguments; Space on a `[choice]`-marked enum field opens the option dialog instead of typing (static options declared per field, registry vocabularies resolved centrally); F4 builders for `sim run` / `sig run` batches incl. solver/kind-aware, prerequisite-filtered arguments and `--forever`); output views render captured text only (PASS/FAIL/Error highlight, `/`+`n`/`N` scrollback search, F5 save-pane-to-file, wrapped resize reflow, visible scroll position, `TERM=dumb`/NO_COLOR fallback with loud refusal on cursor-less terminals); history is the shared REPL file; `ctest -R tui_pty_smoke` covers launch/run/complete/recall/quit + dynamic form and run-builder profiles + a choice-dialog open/cancel on a PTY |

Dependency direction (never reversed):

```text
solvers -> units (+ glm directly where needed, no wrapper)
world   -> (standalone state)
emit    -> world
cli     -> solvers, core   (thin adapter, owns all iostream use)
apps    -> cli + core
```

### Math core and dependency policy (revised 2026-09-22)

| Submodule | Version | Pinned commit |
|---|---|---|
| `external/glm` | `1.0.1` | `0af55ccecd98d4e5a8d1fad7de25ba429d60e863` |
| `external/imgui` | `1.91.9b` | `f5befd2d29e66809cd1110a152e375a7f1981f06` |
| `external/lua` | `5.4.9` | `312b9efaa1061c2c4cad08554dbc1351c3270eef` |
| `external/yaml-cpp` | `0.8.0` | `f7320141120f720aecc4c32be25586e7da9eb978` |

**Decision: GLM (`external/glm` git submodule, MIT,
header-only) as the math library — the engine's only third-party
dependency.** This supersedes the same-day header-only decision: the
hand-rolled `Vector2D/3D` core is scratched in favor of battle-proven
library code. Rationale: GLM is C++-native with first-class `double`
types (`dvec`/`dmat` match the engine's all-`double` convention),
allocation-free, SIMD-friendly, and covers the roadmap needs (vectors,
matrices, quaternions) without speculative home-grown algebra. GLM is
consumed directly as `glm::` types — there is no `wengine/math` wrapper
and no alias layer. Rules:
the pin moves only by explicit decision; golden tests are implicitly
pinned to the submodule commit (re-derive goldens on bumps, never widen
tolerances); no second third-party dep without its own decision record.

GUI backend decision: Dear ImGui (`external/imgui` submodule,
MIT) + SDL2 windowing + Vulkan rendering — the authorized
second third-party dep. Chosen over SDL2/OpenGL and GLFW variants for
explicit GPU control and the highest perf ceiling (validation-layer
support, no hidden driver sync, compute-shader future for fields/particles)
at the cost of Vulkan bootstrap code owned by `apps/gui`. SDL2 and the
Vulkan loader are system packages, not vendored. CMake: `wengine_imgui`
(`STATIC`, `SYSTEM` includes so third-party headers stay warning-clean);
`WEngineGui` links `wengine_core` directly, never `wengine_cli`, and owns
all I/O. No engine headers change for GUI work.

Lua scripting decision (SIG-4b, 2026-09-24): PUC Lua (`external/lua`
submodule, MIT) — the authorized third third-party dep.
Rationale: Lua covers arbitrarily complex custom waveforms without growing
the expression language; the 5.4 interpreter line is auditable and
deterministic where LuaJIT's codegen/warmup is not, and 5.5.x is too fresh
to pin. Vendored + built from source (no system headers needed):
`wengine_lua` (`STATIC`, interpreter core + base/math/string libs only,
compiled as C++, `SYSTEM` includes) plus `wengine_signal_lua` (`STATIC`:
`src/signal/lua_solver.cpp`, the single TU allowed to know Lua exists,
strict warnings) — engine headers stay Lua-free. Sandbox (math−random,
string−dump/format behind read-only proxies, small pure base; fresh
`_ENV` per call so scripts are pure functions of `t/seed/step/dt`;
instruction-count budget; every failure is a loud step Status) and the
version contract (asserted in code and test) are locked in `docs/signals.md`
sec. 7. No fourth third-party dep without its own decision record.

Logic workspace YAML decision (LOGIC-6, 2026-10-23): yaml-cpp
(`external/yaml-cpp` submodule, MIT) — the authorized
fourth third-party dep. Rationale: workspaces are user-edited artifacts,
so real YAML (comments, quoting, multiline, block vs flow style) beats a
canonical-subset parser users will fight; the submodule pin + from-source
build keeps it auditable and warning-clean. Vendored + built from source
(no system headers needed): `wengine_yaml` (`STATIC`, parser + emitter
core `src/*.cpp` only, no contrib graphbuilder, `SYSTEM` includes) plus
`wengine_logic_yaml` (`STATIC`: `src/logic/yaml_store*.cpp`, the only TUs
allowed to know yaml-cpp exists, strict warnings) — engine headers stay
yaml-free (see `logic/yaml_store.hpp`), so existing tests keep linking
`wengine_core` alone. Strict v1 schema (new generation: `version: 1`,
gates/wires/ties/clocks/meta plus per-sequential-row `init:` power-on
values; unknown keys are loud errors with `line N:` diagnostics, never
silent tolerance), the version-1-only gate (retired generations are
refused loudly with the found version named, never loaded)
are locked in `docs/logic.md` sec. 9. No fifth third-party dep without
its own decision record.

CMake targets mirror this: `wengine_glm` (third-party import), `wengine_units`,
`wengine_solvers`, `wengine_world`, `wengine_emit`, `wengine_link` (link wire
protocol, header-only, OS-free) (all `INTERFACE`) combine
 into `wengine_core` (`wengine::core` alias). `wengine_link_shm` (`STATIC`:
  `src/link/shm_publisher.cpp`, the POSIX endpoint TU) and `wengine_link_net`
  (`STATIC`: `src/link/socket_publisher.cpp`, POSIX TCP/UDP endpoints, plus
  `src/link/control_server.cpp`, the POSIX TCP control-plane line server,
  plus `src/link/uart_publisher.cpp`, the POSIX UART serial publisher +
  control pump) link
  `wengine_core`.
 `wengine_signal_lua` (`STATIC`: `src/signal/lua_solver.cpp`, the Lua
 runtime TU) links `wengine_core` + `wengine_lua` (vendored interpreter).
 `wengine_logic_yaml` (`STATIC`: `src/logic/yaml_store.cpp`, the YAML
 workspace store TU) links `wengine_core` + `wengine_yaml` (vendored
 yaml-cpp).
 `wengine_ros2` (`STATIC`: `src/ros2/ros_publisher.cpp`, the transport-neutral
 ROS2 state-out ISink; `src/ros2/ros_control.cpp` + `src/ros2/rclcpp_transport.cpp`,
 the rmw TUs (grouped JointState + `wengine_msgs/SignalBlock` exact record +
 per-serial topics + particles), plus `src/ros2/msgs/` IDL for
 `wengine_msgs/srv/SigCommand` and `wengine_msgs/msg/SignalBlock` — rmw TUs
 and IDL only with `BUILD_ROS2=ON`) links `wengine_core` — engine headers
 stay ROS-free (`ros2/cli_options.hpp` owns the shared `--emit-ros` /
 `--ros-*` CLI vocabulary: node/namespace/stem shapes, QoS text, BridgeConfig
 builder; `ros2/lifecycle.hpp` owns the lifecycle/sim-time policy).
 `wengine_cli` (`STATIC`: `src/cli/shell.cpp`,
 `src/cli/commands/ohm.cpp`, `src/cli/commands/s0.cpp`,
 `src/cli/commands/i2c.cpp`, `src/cli/commands/ldo.cpp`, `src/cli/commands/led.cpp`,
 `src/cli/commands/sim.cpp`,
  `src/cli/commands/sig.cpp`, `src/cli/commands/ic.cpp`
 (+ `src/cli/commands/ic/<chip>.cpp` per IC part)) links `wengine_core`, `wengine_link_shm`,
  `wengine_link_net`, `wengine_ros2`
 (transport-neutral ROS2 ISink; rmw only with `BUILD_ROS2=ON`),
 and `wengine_signal_lua` (for `sig run --sig-lua`)
 + `wengine_logic_yaml` (for `logic save`/`load`/`export --schema`)
 + `wengine_imgui_sdl` (for `logic draw`: the vendored imgui over the SDL2
 2D renderer — GPU-anti-aliased vectors + embedded DejaVu Sans subset for
 labels + zoom/pan; no Vulkan in the CLI, no new third-party dep);
`PhysicsSimApp` links `wengine_cli` (+ `wengine_tui` when `BUILD_TUI` finds
 ncurses: `src/tui/` domain TUs under strict warnings + header-only
 `wengine/tui/exec.hpp`; no engine changes). Tests: `test_ohm_law`, `test_math_units`
(link core), `test_cli_args`, `test_s0`, `test_i2c`, `test_ldo` (LDO operating
point goldens + CLI run/usage/stray/completion), `test_led` (LED resistor
goldens incl. E12 recompute + CLI run/usage/stray/completion), `test_ic` (two-level
`ic` dispatch incl. chip completion), `test_ap63205` (AP63205 datasheet
goldens + CLI run/usage/stray/completion), `test_ina219` (INA219 calibration
goldens Sec. 9.2.2 + CLI run/usage/stray/completion), `test_tmc22xx` (TMC22xx
Rev. 1.14 current/chopper/StealthChop/standby/UART goldens + CLI run/usage/
stray/completion), `test_sim` (link cli),
`test_solver_registry`, `test_runner`, `test_signal` (waveform goldens,
seeded-noise sequence, solver end-of-step convention, headless signal
config + rejections, signal Frame adapter + wire round-trip, signals CSV
round-trip, expression goldens + div-by-zero step freeze, table CSV replay
+ byte-exact hits, custom headless batches + rejections, v5/v4/v1
serialization), `test_lua` (5.4.9 pin, sandbox rejections incl. read-only
proxies, instruction budget, Lua sine golden vs parametric sine, inputs,
determinism + save/load/continue purity, headless extras + rejections, sum
over Lua, shipped `examples/lua/` goldens, v5 round-trip + v4 fallback), `test_routing` (serial stability,
1:N/N:1 subscriptions, mid-run reconfig, stride alignment, sum golden +
operand rejections, dangling-operand failure, sink-failure isolation, v3
round-trip + v2 fallback), `test_ros2_mapping` (topic/channel naming incl. the
rmw digit rule, bridge config + publisher count, grouped SignalBlock layout +
block topic, `--emit-ros`/`--ros-*` option vocabulary (QoS text, node/namespace/
stem shapes, BridgeConfig builder),
service verbs, quantity suffix), `test_ros2_publisher` (grouped + per-serial
publish incl. despawn/respawn serial survival, over-bound/disconnect
stickiness, transient backpressure, owned copies, stride/subset wiring,
serial backstop; the rmw TU is covered by live `ros2_bridge` HIL instead),
`test_ros2_control` (service vocabulary + step-boundary drain + census
byte-equality; rmw services covered by live `ros2 service call` HIL instead),
`test_ros2_lifecycle` (ROS2-4: pinned QoS matrix, stamp/clock separation,
observable counters, lifecycle transition graph + sim-time sync; no rclcpp),
`test_world`, `test_emit`, `test_snapshot_reuse`
(warmed fixed-population capture/emission performs zero allocations,
bounded cold growth, retained-copy independence, subset-scratch reuse),
`test_plot_sdl` (headless SDL plot-window lifecycle on the dummy video
driver: open/render/push/`SDL_QUIT` latch/close/reopen; SDL2 builds only),
`test_logic_draw_imgui` (headless `show_schematic` smoke on the dummy
video driver: real window/renderer/ImGui frames over a wired layout,
quit queued after window creation, repeatable open/close; canvas
builds only),
`test_link_protocol` (solver-agnostic items/channels wire frame, particle
adapter, encode/decode exactness, seqlock states incl. threaded hammer,
version gate, lag accounting), `test_link_shm` (segment create/publish/
 read-back, headless fan-out exactness, drop-oldest, failure paths, reader
 attach/poll), `test_link_tools` (built `link_sample`/`link_fastread`
 binaries against a live publisher: known-frame output, receipt summary,
 exit 0/2/1), `test_link_bridge` (CSV parse fidelity + rejection, inverse
    adapter, CSV->bus->CSV byte-identity, built `link_bridge` play/record
     processes: recorded-field exactness, exit 0/1/2),
    `test_link_receiver` (reorder window + duplicates, session resets,
    pre-attach/skipped/confirmed separation, trailing-loss gating),
    `test_link_sockets` (TCP hello/version
   gate, length-prefixed loopback exactness, UDP compact codec/datagrams,
   UDP payload budget (exact fit/one-over, endpoint forms, representative
   sizes),
    transient backpressure, partial-TCP-frame preservation, publisher moves
    over live connections, sub-Hz/100-kHz soaks
     and lag accounting),     `test_link_sample_block` (batched consecutive ticks
    without decimation: golden wire bytes, schema-change seals, empty
    selections, partial blocks, flatten(batch(stream)) equality, >63
    channels, over-bound/malformed refusal, cross-kind frame/block refusal),
    `test_output_queue` (bounded owning SPSC block queue: FIFO/wraparound,
    slot + byte-budget refusal, shutdown drain, post-enqueue immutability,
    reusable slot storage, threaded producer/consumer cover),
    `test_tcp_worker` (worker-backed TCP: stream batch decode incl. kind-2
    blocks, ordered loopback exactness, latest coalescing under pressure,
    stalled-sibling isolation with State equality, bounded shutdown,
    conservation accounting),
    `test_output_health` (per-cause live-output
   accounting, shared health report, over-bound/disconnect fault injection,
   telemetry-failure numerical isolation), `test_sim` also validates `--emit-shm` wiring,
    TCP/UDP endpoint syntax, per-output strides/selects (global+per-output
    intersection, full-rate CSV + decimated live output, capacity refusal),
    `--emit-ros`/`--ros-*` flags (orphans, shapes, QoS, stride/select, capacity,
    rebuild hint without ROS2 / live publish with ROS2),
    UDP budget wiring/diagnostics +
   `sig run` expression/table/lua goldens and usage errors (incl. sandbox
   failure surfacing), `--control-tcp`/`--control-ros` flag/completion/shape errors,
   step-synchronous control drive + summary (incl. ROS service enqueue/drain),
`test_signal_control` (control-plane verb parsing, add/set/start/stop/
  drop/list/hello/ping/select + table/lua refusals, idempotent
  start/stop, phase-exact pause/resume incl. stopped save/load/resume,
  pool-untouched refusals, sum add + dangling-operand step failure,
  fixed channel order with last-writer-wins, two-channel replay-log
  exactness), `test_control_server` (loopback handshake/version gate,
  mid-run set/start/stop over TCP, malformed + overlong rejection,
  two-client conflict order, LIST census, disconnect survival, `sig run
  --control-tcp` CLI smoke, control-client transport classes, full
  `sig list/add/set/start/stop/drop` family live incl. sum + expression
  adds, census proof of SET values, unknown-serial and refused-connection
  exits), `test_uart_codec` (COBS vectors, endpoint/
  mode parsing, stream line goldens, ascii/cobs demux + resync, Zephyr C
  parser parity incl. compact v2 decode of real encoder bytes),
  `test_uart_pub` (pty-loopback ASCII/COBS exactness, UART control
  round-trips through the bus, garbage resync, flood drops without
  stalls, decimated soak + `sig run`/`sim run` UART CLI smoke and usage
  errors),
`test_determinism` (fixed-dt goldens, exact repeat, CSV replay),
`test_gui_sim_control` (GUI controller bit-parity with headless + goldens),
`test_signal_panel` (signal panel model validation/config + controller
parity for signal runs, incl. expression/table/lua batch, verb-session
parity vs headless bus, verb rejections), `test_signal_panel_lua`
(controller Lua runtime wiring: batch parity, failure text, rejection
matrix),
`test_closed_form_panels` (GUI panel models match CLI text + goldens),
`test_viewport3d` (orbit camera projection, culling, grid, guards),
`test_logic_seq_cli_pins` (named pins D/CLK/EN/S/R/Q + NQ polarity, fanout/interface counts, YAML round-trip), `test_logic` (flop/latch opaque barrier: O0/O1/O2 preservation incl. DCE roots, exact skip, O2 verbatim carry + NQ polarity, 10-step run parity, CLI success, report counts; shared-net span resolution incl. Q+NQ self-contention, solve end-to-end, optimizer freeze/O2-refusal), `test_logic_shared` (shared nets: authoring gate, span resolution, contention counting + determinism, YAML round-trip + schema refusals, optimizer soundness), `test_logic_buffer` (gated buffers + pulls: byte identity, EN×D table, seam validation, all-Z mapping + inertias, termination + disjointness, exhaustive gated spans, optimizer freeze/skip/refusal + idempotence, YAML round-trip + schema refusals, TUI parity), `test_logic_delay` (propagation-delay annotation: exact whole-ps parse goldens + refusal classes, field write/clear seam, verb lifecycle + present-only list, solve/step/truth inertness, clear lifecycle + removal recycling, YAML save/load round-trip + pre-feature fixture, O0/O1 preserve + O2 reset note + idempotence, world checkpoint round-trip, TUI parity), `test_logic_timing` (opt-in delay-honoring evaluator: hand-derived pulse/drain/race-offset goldens, transport no-cancellation, unit floor, same-instant ordering + determinism, wheel end-state parity, clock-to-Q + NQ pairing, latch response, transient 4-state windows, cap/overflow refusals, solve/step/truth CLI representation + settled-tail identity + trajectory parity + settle columns, completion, session/direct parity, never-persists, refusal conventions, example replay), `test_logic_four_state` (four-state value tables: exhaustive clean-net parity with 2-state `eval_gate`, NQ read, dominant-value/X/Z goldens, latch response, refusal surface), `test_logic_seq_cli_step`, `test_logic_seq_cli_poke`, `test_logic_seq_cli_peek` (verb goldens: advance/selective domains, poke/release, Q+NQ readback, determinism replay, completion, T divider + JK counter + mixed-kind sessions, DLATCH level + SR set/reset/refusal sessions), `test_logic_seq_controls` (DFF RST/SET/EN: fan-in rules, named pins, priority truth table, async-apply, hold, wired reset, YAML round-trip, session scenarios, conflict matrix; JK/T/SR help + completion), `test_logic_seq_kinds` (kind vocabulary incl. JK/T/SR ordinals, names, parse, pins), `test_logic_seq_step` (edge excitation incl. JK/T tables, DLATCH transparent/frozen + SR set/reset/refusal level tables, mixed edge+level and subset stepping), `test_logic_seq_runner` (SequentialSolver + configured-run driver goldens: counter/T-dividers, selective advance/hold + member rejections, snapshot/CSV/Frame parity incl. recycle serial stability, mid-run SR abort, RST>SET/EN-hold priority), `test_logic_scale` (capacity-templating pins: alias layout identity, scalar/word parity + bit-identical repeats + prefix-slice agreement at 65,536 gates, refusal parity at scale), `test_logic_adjacency` (cached-adjacency parity vs the pre-change scan oracle: Kahn-drain push sequences, wire-probe verdicts, tie member/size/count readouts, feeder predicates, slot-assignment replays, optimizer per-pass/per-sweep state, interleaved mutation/query + checkpoint-load/reset lifecycle, loud-refusal pins), `test_logic_word_batch` (data-parallel word parity: batch-vs-single agreement on every slice, scalar row agreement, repeat determinism, spot slices for unbounded nets, batch-then-tail composition, refusal-verdict parity), `test_logic_parallel` (shared-memory team parity: scalar/word/batch twins vs frozen entries at 1 and N workers, sharded slice-range agreement incl. tails/straddles/partials, verb-shape level-parallel batched-stream parity (exact batches/mixed tail/tail-only/unbounded), refusal-verdict parity, prepared-stream reuse (one preparation/team lifecycle per multi-batch wide stream incl. tail slices, explicit invalidation on netlist change)), `test_logic_gpu` (opt-in bulk truth eval: device-vs-CPU bit-identity incl. tails/partials/empties/sequential/kitchen-sink/wide nets, 16-input at-cutoff and cutoff-boundary windows, default-off CPU answers, fallback/refusal rows, CLI --device byte-identity + combination refusal), `test_logic_input_resolution` (InputResolution seam properties: one span assembly + idle map + polarity fold + contention count, three adapters agreeing on clean 0/1 nets), `test_logic_verilog` (Verilog-subset importer: shipped `.v` goldens for gates/assign/constants/output-tap/primary-input ties, assign precedence, line-numbered refusal classes, import-verilog verb atomicity), `test_logic_verilog_export` (Verilog exporter: import(export(x)) functional equivalence over every row on the shipped examples + hand-built tied/ignored/pulled nets, stable gate-name stems, sequential/TBUF/shared/delay external forms, escaped module names, loud refusals, export-verilog verb), `test_logic_vhdl` (VHDL-subset importer: shipped structural `.vhd` golden, concurrent-assignment goldens, constants/output-tap, single-operator chains, line-numbered refusal classes incl. mixed-operator/process/vector refusals, import-vhdl verb atomicity), `test_frame_source` (source registry, channels, ring,
particle + signal + sequential CSV-exactness, sink re-attach, plot bounds),
`test_gui_stream_source`
(SHM subscribe parity + lag isolation, CSV replay transport/pacing,
CLI/frame/CSV exactness, signal-log replay), `test_canvas2d` (2D mapping,
fit, zoom/pan, grid steps), `test_tui_exec` (full-registry executor parity:
every command golden + usage error + stray positional, completion ==
REPL `complete_line`, shared-history file proof, palette/help/popup),
`test_tui_forms` (compose-only parity matrices + argument-profile metadata),
`test_tui_batches` (compose-only parity matrices + batch argument profiles),
`test_tui_choice` (enum-choice dialogs: static + registry-derived options,
dialog model, future-field scaling),
`test_tui_async` (worker parity, busy/cancel/progress/emit-csv),
`test_tui_views` (highlight/search/save/reflow/scroll/no-color), plus the
headless PTY smoke `tests/tui/tui_pty_smoke.py` (`ctest -R tui_pty_smoke`:
launch/run/complete/recall/quit, history sharing, choice-dialog open/cancel,
palette filter/insertion + pinned-help flow, scrollback search n/N + F5
save/cancel, non-TTY + extra-args shapes), plus `tests/cli/repl_pty_smoke.py` (`ctest -R repl_pty_smoke`:
arrow/Delete editing, queued typeahead, history draft restore, ambiguous completion).
All PTY smokes require Python and `PhysicsSimApp`;
`logic_pty_smoke` and `repl_pty_smoke` also run without ncurses, while `tui_pty_smoke` requires TUI support.
Benchmarks:
`bench_ohm`, `bench_s0`, `bench_i2c`, `bench_projectile`, `bench_signal`
(ns/source-step over a live Runner + SignalSolver, opaque params), `bench_logic`
 (ns/gate-word over a live Netlist, opaque width/depth/words args), `bench_logic_yaml`
 (workspace save/load wall seconds over a size ladder to 1M gates, byte-identity check), `bench_signal_scale`
(dense-vs-sparse bytes + ns/step, find_serial/fan-in slopes, subscriber
pairs, custom-source churn, separated native/Lua/snapshot/filter/serial
costs with crossover points; args select live, gap, steps, sums, fan-in,
subs, customs), `bench_logic_scale`
(scale-profiling sweep to >=1M gates: per-stage growth/compile/solve/
word/shared/step/optimize/dedup/remove/reset costs over a size ladder;
args select motif, min/max size, steps, words, budget, reps), `bench_link`
(publish ns/frame + frames/s through a live SHM segment, slow-reader
published/received/missed/max_gap), `bench_link_sockets` (TCP/UDP loopback
frames/s, published-local/dropped/received bytes and reader lag; args select mode, frames,
 and particle count).
  `bench_sample_block` (batched-tick bytes/sample vs per-step frames,
  builder + encode cost; args select ticks, channels, samples-per-block),
  `bench_tcp_worker` (worker-backed TCP flood + engine end-to-end:
  sim-callback p50/max, goodput, State equality; args select snapshots,
  sources, ordered/latest).

## Flow

CLI path today:

```text
main -> Shell::run
  -> getline into owned std::string (1 alloc/line, unavoidable)
  -> tokenize_into() to string_view[64] (zero-copy, quotes aware)
  -> builtin? (help/exit)
  -> CliRegistry::find(name) (constexpr linear search)
  -> Spec::run(ArgCursor&, ostream&)
     -> take_option/take_flag/next_positional (consumed-bitmask, no alloc)
     -> parse_* via std::from_chars + suffix tables
     -> OhmLawSolver::solve_from_* (constexpr, noexcept)
     -> print to ostream
```

Simulation path: `core::Runner` owns `world::State` and advances it in
fixed-`dt` steps — `run(N)` for exact batch/headless runs, `advance(frame_dt)`
with an accumulator for real-time loops. Each step calls registered
`ISolver::step(state, dt)` implementations in order, then refills one
reused `Snapshot` buffer (`fill_snapshot`, allocation-free after warmup)
and hands the immutable reference to attached `emit::ISink` observers
(decimated via `emit_every`). Inputs are validated at the edges — finite
`dt`/`gravity`/initial conditions/signal params through the shared
configured-run builder, clock-range guards (index overflow, non-finite
next time, `dt` below clock resolution) before every solver mutation —
and rejections leave `State` bit-identical. A failed solver step freezes
time/index but keeps earlier solvers' partial mutations — the state is
not a completed tick — and latches the `Runner`: later calls return the
same failure without stepping until the run is rebuilt. Sinks observe
synchronously and copy before returning; async stages enqueue owned
blocks, never references. Engine code never knows its consumers.
Headless runs go through the `core::RunConfig` seam: frontends (CLI today,
GUI tomorrow) build the plain-data config and call
`solvers::run_headless()` with caller-owned sinks — the engine never sees
frontend types.

### Emit transport decision (recorded, see `docs/delivery.md`)

Evaluated for getting snapshots to external apps / GUI:
file+CSV replay, stdout piping, TCP/UDP sockets, POSIX shared-memory
seqlock ring, ZeroMQ, gRPC. **Decision: shared-memory seqlock snapshot bus
(`wengine-link`) for realtime local consumers; CSV/file as the durable
log + replay format; TCP/UDP socket publishers for the networked
consumer (Zephyr over IP, now shipped).** Rationale: the GUI is local,
performance is the project's identity, and the no-dependency policy holds
— SHM gives sub-µs zero-copy publish with drop-oldest semantics fitting
visualization, while the file log covers determinism, replay, and
debugging for free. Tracked as a separate Plane epic (link protocol,
writer, reader, replay bridge, versioning). Wire versions exact-match at
attach: a reader refuses a foreign segment immediately with the found
version reported
(`segment 'X' has version 1, this reader supports version 2`); version 0
is reserved as the mid-construction marker and never assigned.

Delivery promises and clocks are defined in `docs/delivery.md`:
latest-state viewing (drop-oldest/take-latest), ordered bounded sample
streaming (bounded, counted drops), and complete recording
(driver-paced/backpressured or loud failure) — over the independent
simulation clock (`dt`), emitted sample rate, wall-clock packet rate,
and UI refresh rate (waveform frequency is none of those).

## Conventions

- Files: `snake_case.hpp`/`.cpp`; types: `PascalCase` (`OhmLawSolver`,
  `ArgCursor`); functions/variables: `snake_case` (`solve_from_ui`,
  `take_option`); constants: `kName` style; namespaces:
  `wengine::<module>` (`wengine::cli`, `wengine::solvers`, ...).
- Headers: `#pragma once`, one public header per concept under
  `include/wengine/`, matching `src/` implementation file. No
  `using namespace` in headers.
- Hot path (math/solvers/parser): header-only, `constexpr`/`noexcept`
  where possible, `[[nodiscard]]` on results; no virtuals, no
  `<sstream>`/`<stoi>`/regex/exceptions — `std::from_chars`,
  `string_view`, `span`, `core::Result<T>`/`Status` instead. One
  defensive `try/catch` lives only at the `Shell::execute` boundary and
  maps to `kInternal`.
- Solvers: pure functions over `units::Value<Dim>` (SI base internally);
  never touch `iostream`, CLI types, or `world` I/O directly.
- Errors (unified): `core::Status` (void ops) + `core::Result<T>`
  (value ops) everywhere fallible;
  `std::optional` only for absence, `bool` only for predicates/state
  queries, solver `inf`/`feasible` are domain values. CLI handlers keep
  signature `int run(ArgCursor&, std::ostream&)` but produce the `int`
  only via `core::kExitOk/kExitRuntime/kExitUsage` and the shared
  `cli/status.hpp` helpers (`usage_error`/`runtime_error`/
  `unexpected_error`); `-1` is the REPL exit signal.
- Commands: spec struct (`kName`, `kDescription`, `kUsage`, `run`) +
  registration in `command_registry.hpp` as
  `using CliRegistry = Registry<...>`; duplicates/empty names fail at
  compile time via `consteval` validation.

## Adding a command / solver

1. New solver: add `include/wengine/solvers/<name>.hpp` with
   `static constexpr` solve functions on `Value<Dim>` types.
   IC-specific (datasheet) solvers instead go to
   `include/wengine/solvers/ic/<chip>.hpp` + `cli/ic/<chip>.hpp` and
   register in `IcRegistry` — never a new top-level command
   (see "Adding a command / solver" recipe in `AGENTS.md` §9).
2. New command: declare spec in `include/wengine/cli/commands.hpp`,
   implement `run` in `src/cli/commands/<name>.cpp`, append the spec to
   `CliRegistry`, add the `.cpp` to `wengine_cli` sources in
   `CMakeLists.txt`.
3. Add `test_<name>.cpp` in the matching `tests/` domain and register it in
   [`tests/CTestSuite.cmake`](tests/CTestSuite.cmake).

## Layout

```text
apps/cli/main.cpp  apps/gui/main.cpp (thin assembly: args, backend
  lifetime, frame loop, window layout)
  apps/gui/backend/vk_context.hpp/.cpp (SDL2 + Vulkan bootstrap, frames)
  apps/gui/controllers/sim_controller.hpp (engine-only RunConfig driver)
  + external_source.hpp (SHM subscriber + CSV replay, engine-only)
  apps/gui/models/closed_form_models.hpp (ohm/s0/i2c evaluate logic)
  + signal_model.hpp (batch signal config: CLI-parity validation + RunConfig,
  incl. expression/table/lua payloads)
  apps/gui/panels/sim_panel.hpp + source_panel.hpp (frame-source selector)
  + signal_panel.hpp (batch Apply + live source verbs over the SIG-10 bus)
  + closed_form_panels.hpp/.cpp (ImGui UI)
  apps/gui/views/ frame_source.hpp (solver-name adapter registry over the
  shared link::Frame view-model, frame history + recorder sink), camera3d.hpp
  (orbit/project math) + viewport3d_panel.hpp (ImGui 3D rasterization) +
  graphs_panel.hpp (channel selector + time-series plots over frames) +
  worldview2d.hpp (2D fit/zoom/pan math) + canvas2d_panel.hpp (top-down
  view with trails) + palette.hpp (shared entity colors).
  Views consume link::Frames only: new solvers add one adapter function
  plus one registry entry, and panels stay untouched. Signal runs graph
  through the shared path (signal Frame adapter + channel selector, which
  defaults to the first signal channel). Frames come from the
  in-process sim, an SHM-subscribed headless run, or a CSV replay (source
  panel); switching sources clears the shared history (one clock per view).
  Startup layout is 1600x900: sim + live views
  open, calculators and plots collapsed one click away.
benchmarks/bench_{ohm,s0,i2c,projectile,signal,signal_scale,logic,logic_scale}.cpp
examples/cli_smoke.cpp + link_sample.cpp (SHM sample reader, built with CLI)
  + link_bridge.cpp (CSV<->bus replay bridge: play/record, built with CLI)
  + link_fastread.cpp (minimum-loss subscriber: no per-frame print, reused
  buffers, lag/loss summary; built with CLI)
  + link_tcp_signal_receiver.py + link_udp_signal_receiver.py (TCP/UDP
  signal receivers; link_socket_protocol.py has the shared decoder,
  link_receiver_accounting.py the shared reorder/session accounting)
include/wengine/{cli,core,emit,link,physics,signal,solvers,units,world}/  (no math dir: glm used directly)
src/{cli,link,solvers,...}/  (cli + link filled; others reserved for .cpp as needed)
tests/<domain>/test_*.cpp and test harnesses
tests/fuzz/  (parser fuzzers and seed corpora)
docs/ (user and developer guides, API reference, and catalogs)
external/ (git submodules; see dependency policy above)
```

See the [test catalog](docs/tests/index.md) for the full inventory.
