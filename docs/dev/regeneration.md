# Regenerating the documentation suite

This site is generated, not hand-maintained as a snapshot. When the code
changes, refresh the affected parts with this procedure (FR-011). The
executor's version of the same procedure lives in the feature contract
`contracts/docs-build.md` (specs `009-comprehensive-code-documentation`).

## Rebuild the site

```sh
docs/build.sh
```

The script runs Doxygen (`include/wengine/` → `build/docs/doxygen-xml/`),
the API coverage audit, and Sphinx (`docs/` → `build/docs/html/`). Missing
prerequisites, API coverage gaps, or unsuppressed renderer warnings fail
the build. The pinned Python toolchain lives in `docs/requirements.txt`.

## Check the living spec

Run `python3 docs/check_living_spec.py` with the submodules initialized.
The blocking `check:living-spec` job runs the same check in every pipeline:

- Checks the CLI registry and audits the test, benchmark, and example catalogs.
- Configures the GCC presets in temporary directories to inspect compiler flags
  and compare `bench` targets with benchmark sources and smoke cases.
- Checks documented submodule versions and commits against the gitlinks.

The link check covers local Markdown links and headings in `README.md`,
`AGENTS.md`, `GLOSSARY.md`, and `docs/`, including MyST toctree entries.
It needs no network and does not check external URLs.

## Publish the WEngine hub

- In GitLab **Settings → General → Visibility, project features,
  permissions**, set **Pages** to **Only Project Members**. The server
  uses namespace-in-path routing on `gitlab-pages.homelab.lan`. Leave the
  unique domain and primary-domain redirect disabled for the project URL
  linked in the README.
- `render:docs-html` and `publish:pages` use `workshop-images/docs:stable`.
  Keep the Python pins in `docs/requirements.txt` aligned with that image.
  `render:docs-html` runs the full catalog audit and `docs/build.sh`, then exports
  the complete HTML tree for the hub's `docs/` path. Repository-document
  links in that tree point to the GitLab commit used for the build.
- `publish:pages` runs after all earlier stages pass on protected default-branch
  schedules. It reads report trees, job status, and JUnit
  from explicit same-pipeline artifact dependencies and renders
  `docs/hub/` with Furo and Bootstrap utilities. Before uploading, it
  checks the producers' pipeline and commit, required files, and internal
  navigation. Producer artifact expiry does not affect the deployed site.
- **CI and Builds** offers snapshot downloads when the schedule opted in
  and has a successful `publish:package` record for the same pipeline
  with both the archive and checksum.
- The `wengine-pages` resource group serializes the publishing job. Under
  that lock it uses `CI_JOB_TOKEN` to read the `pages` environment's last
  successful deployment and refuses to publish an older pipeline. Keep
  **Prevent outdated deployment jobs** enabled and disable **Allow job
  retries for rollback deployments** in **Settings → CI/CD → General pipelines**.

### Verify the published site

- Bookmark the [WEngine hub](https://gitlab-pages.homelab.lan/simulators/wengine/).
  In Firefox as a project member, it should open after GitLab sign-in
  without an artifact confirmation page. The **Published build** block
  links to the exact commit and pipeline; **CI and Builds** links to
  individual jobs and retained artifacts.
- Open Documentation, drill down from Coverage to an annotated source
  and back to the hub, download a Benchmarks CSV, and open a job link
  from **CI and Builds**. In a separate session without permission,
  request both the coverage page and a direct source or asset URL. Expect
  a sign-in redirect or an access denial, with no report content.
- Compare **Published build** after two successful default-branch
  publications. Its pipeline ID should advance. It should stay unchanged
  after a failed, canceled, or invalid publication, and after an older
  overlapping pipeline finishes after the newer one.
- If the bookmark looks stale, compare the pipeline ID with the `pages`
  environment's deployment history. Check whether `publish:pages` is
  waiting for the resource group, blocked by an earlier job, or reporting
  `Pages publication refused`. That message identifies the newer
  deployment or the provenance, file, or link check that failed.

## Gate versioned packages

- In GitLab, restrict creation of protected `v*` tags to Maintainers.
  The package jobs require a protected tag push and check the version against
  the tested CMake install.
- The gate uses the same project's `CI_JOB_TOKEN` to read the default
  branch (`read_repositories`), pipelines (`read_pipelines`), and jobs
  (`read_jobs`). A successful protected-default-branch schedule must have
  completed before the tag pipeline was created, for the identical SHA.
- The gate checks the required full-validation jobs, including Pages
  (which runs only on protected default-branch schedules), before archiving
  and again before upload. Missing or inaccessible evidence blocks release.

## Refresh catalogs when inventories change

If tests, benchmarks, or examples were added, renamed, or removed, add
or update the corresponding catalog entry, then re-run the audit:

```sh
python3 docs/audit_catalogs.py
```

Delivery requires zero missing entries and zero ghost anchors: every
`add_test` registration, every `benchmarks/` file, and every
`examples/` file has a catalog entry, and no entry points at an
artifact that no longer exists. The audit compares against the live
registration, so it stays correct as the suite grows.

## Re-check API coverage after header changes

```sh
python3 docs/check_api_coverage.py
```

Delivery requires zero gaps: every public entity under
`include/wengine/` carries a `@brief`, every function parameter is
documented, and every file carries a `@file` role paragraph. New
public APIs must ship their Doxygen comments in the same change (the
comment conventions in `contracts/doxygen-comment-conventions.md` of the
`009-comprehensive-code-documentation` feature spec pin the grammar);
the audit fails the docs build until they do.

## If behavior contradicts a page

Fix the page toward actual behavior — the code is the truth, the page
is the claim. If the behavior itself looks wrong, record it as a
Finding (reported against the change, never fixed silently inside a
docs edit, and never documented-as-intended).

## Refresh rhythm

- Every code change touching public headers: rebuild + coverage audit.
- Every test/benchmark/example add or rename: catalog entry + audit.
- Before any release: the full accuracy pass — every documented
  command, example, and usage pattern executed verbatim.
