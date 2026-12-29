# Benchmark results

{doc}`Back to WEngine hub <index>` ·
[How to refresh the baseline](../docs/benchmarks/index.html#refresh-the-pages-baseline)

Each value is the median of three runs. **▲ Better** means less time or higher
throughput; **▼ Worse** means the reverse.

```{include} timings.inc
```

## Reading the comparison

- The percentage is **(CI − local) ÷ local**. The bar stops at 100%; the number shows the full change.
- Different hardware and build settings can affect the results. Smoke checks have no speed thresholds.

## Run provenance

```{include} benchmark-job.inc
```

```{include} release.inc
```
