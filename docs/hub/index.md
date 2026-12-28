# WEngine hub

:::{container} bg-dark text-white p-3 p-md-4 rounded-3 mb-3
**Physics simulation engine**

Documentation and CI evidence for the same WEngine release.
:::

```{include} release.inc
```

::::{container} d-flex flex-column flex-lg-row gap-3 mb-4
:::{container} flex-fill p-3 border rounded-3 shadow-sm
**[Documentation](docs/)**

Read the user guide, architecture notes, and C++ API reference.
:::

:::{container} flex-fill p-3 border rounded-3 shadow-sm
**[GCC coverage](coverage/)**

Browse module and line coverage from the instrumented build.
:::

:::{container} flex-fill p-3 border rounded-3 shadow-sm
**{doc}`Benchmark timings <benchmarks>`**

Inspect smoke measurements and download the timing CSVs.
:::
::::

## CI and build information

```{include} evidence.inc
```

```{toctree}
:hidden:

benchmarks
```
