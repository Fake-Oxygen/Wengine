# WEngine hub

:::{container} bg-dark text-white p-3 p-md-4 rounded-3 mb-3
**Physics simulation engine**

Documentation and CI results from the same default-branch pipeline.
:::

::::{container} hub-sections gap-3 mb-4
:::{container} p-3 border rounded-3 shadow-sm
**[Documentation](docs/)**

Read the user and developer guides, C++ API reference, and catalogs for
tests, benchmarks, and examples.
:::

:::{container} p-3 border rounded-3 shadow-sm
**[Coverage](coverage/)**

Browse module and line coverage from the GCC-instrumented build.
:::

:::{container} p-3 border rounded-3 shadow-sm
**{doc}`Benchmarks <benchmarks>`**

Inspect smoke measurements and download the timing CSVs.
:::

:::{container} p-3 border rounded-3 shadow-sm
**{doc}`CI and Builds <ci>`**

See preset test results, check logs, and downloads for this pipeline.
:::
::::

## Published build

```{include} release.inc
```

```{include} project-links.inc
```

```{toctree}
:hidden:

benchmarks
ci
```
