# Developing WEngine

You change or extend the engine. This portal explains how the engine
works as a whole — the module map, the life of one simulation step from
configuration through state mutation to emitted output, the rules every
change must obey (dependency direction, determinism, units, error
vocabulary), and the playbook for each extension point.

## Guides

- **Architecture** — module responsibilities, step lifecycle,
  dependency rules.
- **Determinism** — the ordering contracts that make runs
  reproducible.
- **Extension points** — where a new solver, command, sink, signal
  quantity, or GUI view plugs in.

## GitLab pipeline events

`workflow:rules` admits pipelines and enables cancellation of superseded
interruptible MR jobs. Standard jobs run on every admitted pipeline.

| Event | Format | Scans | Bench and coverage | Release package | Pages | Total jobs |
|---|---|---|---|---|---|---:|
| Merge request | Diff | Yes | — | — | Render only | 23 |
| Default-branch push | Diff | Yes | Yes | Yes | Yes | 27 |
| Tag push | Full | — | Yes | Yes | — | 23 |
| Default-branch schedule | Full | Yes | Yes | — | Yes | 24 |
| Scheduled tag | Full | — | Yes | — | — | 20 |
| Ordinary feature push | No pipeline | — | — | — | — | 0 |
| Web on default branch | No pipeline | — | — | — | — | 0 |

- Run the matrix check from the repository root with Node.js 24.14+ and PyYAML:
  `npm exec --package=gitlab-ci-local@4.79.1 -- python3 tests/ci/test_pipeline_matrix.py`.
  It lists jobs without running them and checks the merged configuration.
- In GitLab's project Pipeline Editor, use **Validate** to check includes and
  references. Its default push simulation covers one row; the local matrix
  supplies separate source and ref variables for tags and schedules.
- Job names use `action:subject[:variant]` with lowercase kebab-case segments.
  `semgrep-sast` and `secret_detection` keep their GitLab template names.

## Static analysis

- Tidy checks all `src/` translation units in `build-dev/compile_commands.json`.
  This leaves out vendor and generated sources outside `src/` and optional
  sources the dev configuration does not compile. The driver ({repo}`.gitlab/ci/lint.py`)
  uses compiler dependencies to find which tracked `include/wengine/` headers
  those units reach, then generates standalone units for the remaining eligible
  headers. {repo}`.clang-tidy` defines the checks and diagnostic header filter.
- Cppcheck takes `src/` and each eligible public header as explicit inputs.
  The driver defines the shared header inventory and lists the two ROS2 headers
  excluded from standalone analysis because they require generated messages.
  See each job's `ci-*-scope.json` for its actual inputs and exclusions.
- Both jobs publish `ci-*-code-quality.json` for GitLab Code Quality. Findings
  without a repository file and line stay in the lint evidence. Review
  `ci-*-diagnostics.json` for findings deduplicated by check, location, and message;
  cppcheck also publishes XML and HTML. Any reported finding or tool failure
  blocks the job.
- Keep generated manifests, logs, reports, and the compile database out of Git.
  The lint jobs in {repo}`.gitlab/ci/lint.yml` list the artifact paths.

## Logic GPU coverage

- The preset jobs, `test:no-gui-discovery`, `sanitize:asan-ubsan` and
  `coverage:gcc` record the selected backend in their `*logic-gpu-backend.log`
  artifacts. They require `src/logic/gpu_stub.cpp`; `logic_gpu` in these
  jobs exercises CPU fallback.
- `build:logic-hip` uses the workshop `cpp-rocm:stable` image on default-branch
  schedules with `WENGINE_CI_HIP_COMPILE=1`. The image must be published
  before enabling the variable. It keeps the compile database in `out/ci-hip/`
  and the compile log at the fixed path `out/ci/build-hip/compile.log`.
  The job checks for `src/logic/gpu_hip.cpp` in HIP mode with
  `--offload-arch=gfx1030` before building `wengine_logic_gpu`.
- To run the same check in the image or on a ROCm host with the toolchain
  discoverable by CMake, run `bash tests/ci/build_logic_hip.sh out/ci-hip`.
  It requires no GPU or driver and provides compile coverage only. See
  [test_logic_gpu](../tests/logic.md#test_logic_gpu) for device testing.

## Sanitizers

- `sanitize:asan-ubsan` uses AddressSanitizer with leak detection and GCC's
  `undefined` group plus `float-cast-overflow`. This enables `bool`, `builtin`,
  and `vptr` along with the other checks in the group. `bounds-strict` and
  `float-divide-by-zero` are outside the group and outside this policy;
  `function` is not a GCC option.
- GCC 13.5.0 rejects the command and solver registries' `consteval`
  function-pointer comparisons against null with any of `null`,
  `nonnull-attribute`, or `returns-nonnull-attribute` enabled. The job
  disables those three checks and keeps the remaining UBSan checks fatal.
- The disposable heap-use-after-free and invalid `bool` probes must each
  emit the expected diagnostic and exit nonzero. `out/ci/sanitize-asan-ubsan/probes.log`
  records the image reference, compiler, flags, and stack traces. The
  Docker runner job trace records the resolved image digest;
  `compile_commands.json` and CTest logs record the full `dev` run.

Topic guides already shipped with the repository (they live at the
`docs/` root and join this portal's toctree from there):

```{toctree}
:maxdepth: 1

architecture
determinism
extension-points
regeneration
/signals
/delivery
/ros2
/zephyr-hil
```
