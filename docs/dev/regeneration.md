# Regenerating the documentation suite

This site is generated, not hand-maintained as a snapshot. When the code
changes, refresh the affected parts with this procedure (FR-011). The
executor's version of the same procedure lives in the feature contract
`contracts/docs-build.md` (specs `009-comprehensive-code-documentation`).

## Rebuild the site

```sh
docs/build.sh
```

This runs Doxygen (`include/wengine/` → `build/docs/doxygen-xml/`) and
then Sphinx (`docs/` → `build/docs/html/`). It fails loudly on missing
prerequisites, on any Doxygen warning (broken comment blocks, misused
`@file`, unknown commands — every warning here is actionable), and on
any API coverage gap (see below). Nothing is generated inside the
source tree; deleting `build/docs/` and re-running reproduces the site
from the pinned toolchain (`docs/requirements.txt`).

## Check the living spec

Run `python3 docs/check_living_spec.py` with the submodules initialized.
The blocking `docs:living-spec` job runs the same check in every pipeline.
It reads the CLI registry and test catalog, configures the GCC presets in
temporary directories to inspect compiler flags, and checks documented
submodule versions and commits against the gitlinks.

The link check covers local Markdown links and headings in `README.md`,
`AGENTS.md`, `GLOSSARY.md`, and `docs/`, including MyST toctree entries.
It needs no network and does not check external URLs.

## Publish the WEngine hub

- In GitLab **Settings → General → Visibility, project features,
  permissions**, set **Pages** to **Only Project Members**. The server
  uses namespace-in-path routing on `gitlab-pages.homelab.lan`. Leave the
  unique domain and primary-domain redirect disabled for the project URL
  linked in the README.
- `docs:html` and `publish:pages` use `workshop-images/docs:stable`.
  Keep the Python pins in `docs/requirements.txt` aligned with that image.
  The local `docs/build.sh` also runs the strict API coverage audit.
- `publish:pages` runs after all earlier stages pass on default-branch
  pushes and schedules. It downloads only the three producer artifacts
  from that pipeline and renders the MyST hub in `docs/hub/` using
  Furo and Bootstrap utilities. The Pages deployment has no expiry and
  is independent of the producer artifacts' retention.
- The `wengine-pages` resource group serializes the publishing job. Under
  that lock it uses `CI_JOB_TOKEN` to read the `pages` environment's last
  successful deployment and refuses to publish an older pipeline. Keep
  **Prevent outdated deployment jobs** enabled and disable **Allow job
  retries for rollback deployments** in **Settings → CI/CD → General pipelines**.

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
