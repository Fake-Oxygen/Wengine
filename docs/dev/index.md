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

## Static analysis

- Run `cmake --preset dev`, then `python3 .gitlab/ci/lint.py tidy`.
  The job measures the CLI, link, and TUI translation units' compiler
  dependencies and generates one standalone translation unit per uncovered
  public header. The CI image reaches 135 public headers through existing
  translation units and checks seven more standalone.
- Run `python3 .gitlab/ci/lint.py cppcheck` to check `src/` and the public
  headers as explicit inputs. Both jobs exclude the two ROS2 headers listed in
  `.gitlab/ci/lint-baseline.json` because the standard image lacks the
  generated message headers.
- Each job publishes `ci-*-scope.json` and `ci-*-diagnostics.json`. The
  latter counts unique findings by check and location and lists the reviewed
  per-check budgets from `lint-baseline.json`. A finding at a new location,
  any source finding outside the existing cppcheck suppression, or a tool
  failure blocks the job.

## Sanitizers

- `sanitize:asan+ubsan` uses AddressSanitizer with leak detection and GCC's
  `undefined` group plus `float-cast-overflow`. This enables `bool`, `builtin`,
  and `vptr` along with the other checks in the group. `bounds-strict` and
  `float-divide-by-zero` are outside the group and outside this policy;
  `function` is not a GCC option.
- GCC 13.5.0 rejects the command and solver registries' `consteval`
  function-pointer comparisons against null with any of `null`,
  `nonnull-attribute`, or `returns-nonnull-attribute` enabled. The job
  disables those three checks and keeps the remaining UBSan checks fatal.
- The disposable heap-use-after-free and invalid `bool` probes must each
  emit the expected diagnostic and exit nonzero. `ci-asan-probes.log`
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
