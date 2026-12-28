# CI and Builds

{doc}`Back to WEngine hub <index>`

```{include} release.inc
```

## Builds and checks

The table summarizes selected jobs from the pipeline above. Open that pipeline for the full job list.
Job results and CTest counts are separate: retry counts show the final outcome per test, and CLI and REPL smokes have their own logs.
**Skipped** means the check was not scheduled or the test was skipped; **Unavailable** means its evidence could not be read.

```{include} ci-summary.inc
```

See the {doc}`benchmark results and CSVs <benchmarks>`. GitLab job links open exact logs, and artifact links work while retained.

## Downloads from this pipeline

```{include} ci-downloads.inc
```

## Browse releases and packages

These listings update independently of the pipeline shown above.

```{include} rolling-releases.inc
```
