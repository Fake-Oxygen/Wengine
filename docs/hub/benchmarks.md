# Benchmark results

{doc}`Back to WEngine hub <index>`

```{include} release.inc
```

The performance comparison uses median results from three runs of each fixed
workload. Changes are **(CI − local) ÷ local**: lower times and higher rates are
better. Bars show absolute percentage change, capped at 100%; the signed
percentage and absolute change are shown alongside each bar.

The local PC and CI may differ in hardware, build flags, and runtime conditions.
These deltas describe the two runs; they cannot isolate a code regression.
Smoke checks run separately and have no speed thresholds.

[How to refresh the baseline](../docs/benchmarks/index.html#refresh-the-pages-baseline)

```{include} benchmark-job.inc
```

```{include} timings.inc
```
