import json
import subprocess
from pathlib import Path
from runpy import run_path
from tempfile import TemporaryDirectory

import yaml

ROOT = Path(__file__).resolve().parents[2]
STANDARD = {
    "build:clang",
    "build:gui",
    "build:tui-off",
    "configure:cli-off",
    "docs:living-spec",
    "fuzz:smoke",
    "hil:ros2",
    "lint:cppcheck",
    "lint:tidy",
    "sanitize:asan+ubsan",
    "sanitize:tsan",
    "test:dev",
    "test:install-smoke",
    "test:no-gui-discovery",
    "test:release-publish",
    "test:test-opt",
    "zephyr:examples",
}
SCANS = {"semgrep-sast", "secret_detection"}
MEASURE = {"build:bench", "coverage:gcc"}
PACKAGE = {"package:archive", "package:runtime-smoke", "package:release"}
PAGES = {"docs:html", "publish:pages"}
DIFF_FORMAT = {"format:check"}
FULL_FORMAT = {"format:check:full"}
HIP = {"WENGINE_CI_HIP_COMPILE": "1"}
SNAPSHOT = {"WENGINE_CI_PUBLISH_MAIN_SNAPSHOT": "1"}
UNPROTECTED = {"CI_COMMIT_REF_PROTECTED": "false"}
CASES = (
    ("merge request", "merge_request_event", "", "", STANDARD | SCANS | DIFF_FORMAT),
    ("merge request with HIP opt-in", "merge_request_event", "", "", STANDARD | SCANS | DIFF_FORMAT, HIP | SNAPSHOT),
    ("default push", "push", "main", "", STANDARD | SCANS | DIFF_FORMAT | MEASURE, SNAPSHOT),
    ("tag push", "push", "", "v1.0.0", STANDARD | FULL_FORMAT | MEASURE | PACKAGE),
    ("unprotected tag push", "push", "", "v1.0.0", STANDARD | FULL_FORMAT | MEASURE, UNPROTECTED | SNAPSHOT),
    ("non-version tag push", "push", "", "experimental", STANDARD | FULL_FORMAT | MEASURE),
    ("default schedule", "schedule", "main", "", STANDARD | SCANS | FULL_FORMAT | MEASURE | PAGES),
    (
        "default schedule with snapshot opt-in", "schedule", "main", "",
        STANDARD | SCANS | FULL_FORMAT | MEASURE | PAGES | PACKAGE, SNAPSHOT,
    ),
    (
        "unprotected schedule with snapshot opt-in", "schedule", "main", "",
        STANDARD | SCANS | FULL_FORMAT | MEASURE, UNPROTECTED | SNAPSHOT,
    ),
    (
        "feature schedule with snapshot opt-in", "schedule", "feature", "",
        STANDARD | SCANS | FULL_FORMAT | MEASURE, SNAPSHOT,
    ),
    (
        "default schedule with HIP opt-in", "schedule", "main", "",
        STANDARD | SCANS | FULL_FORMAT | MEASURE | PAGES | {"build:hip"}, HIP,
    ),
    ("scheduled tag", "schedule", "", "v1.0.0", STANDARD | FULL_FORMAT | MEASURE, HIP | SNAPSHOT),
    ("feature push", "push", "feature", "", set()),
    ("web on main", "web", "main", "", set()),
)
PROBE = "workflow-admission-probe"


def ci_local(state, *args):
    return subprocess.check_output(
        ["gitlab-ci-local", "--state-dir", str(state), "--no-color", *args],
        cwd=ROOT,
        text=True,
    )


def check_merged(merged):
    assert merged["stages"].index("test") < merged["stages"].index("package") < merged["stages"].index("publish")
    archive = merged["package:archive"]
    assert all(merged[name]["stage"] == "package" for name in PACKAGE)
    assert merged["test:install-smoke"]["stage"] == "test"
    assert "needs" not in archive
    assert archive["dependencies"] == ["test:install-smoke"]
    assert merged["package:runtime-smoke"]["needs"] == [
        {"job": "package:archive", "artifacts": True, "optional": False},
    ]
    assert merged["package:release"]["needs"] == [
        {"job": "package:runtime-smoke", "artifacts": True, "optional": False},
    ]
    assert "needs" not in merged["publish:pages"]
    assert "package:release" in merged["publish:pages"]["dependencies"]
    evidence = run_path(str(ROOT / ".gitlab/ci/check_release_evidence.py"))["REQUIRED_JOBS"]
    assert evidence == (STANDARD | SCANS | FULL_FORMAT | MEASURE | PAGES) - {"hil:ros2"}
    assert merged["format:check"]["variables"]["FORCE_FULL_TREE"] == "0"
    assert merged["format:check:full"]["variables"]["FORCE_FULL_TREE"] == "1"
    assert merged["test:dev"]["image"]["name"].endswith("/cpp:stable")
    assert merged["hil:ros2"]["image"]["name"].endswith("/cpp-ros2:stable")
    assert merged["build:hip"]["image"]["name"].endswith("/cpp-rocm:stable")


def check_matrix(workspace):
    state = workspace / "state"
    check_merged(yaml.safe_load(ci_local(state, "--preview")))
    config = yaml.safe_load((ROOT / ".gitlab-ci.yml").read_text())
    assert config["default"]["interruptible"] is True
    workflow = config["workflow"]
    assert workflow["auto_cancel"] == {"on_new_commit": "none"}
    assert [rule for rule in workflow["rules"] if "auto_cancel" in rule] == [
        {
            "if": '$CI_PIPELINE_SOURCE == "merge_request_event"',
            "auto_cancel": {"on_new_commit": "interruptible"},
        }
    ]

    # gitlab-ci-local evaluates job rules only; use the workflow rules on a probe job.
    probe_file = workspace / "matrix.yml"
    probe_rules = [{key: value for key, value in rule.items() if key != "auto_cancel"} for rule in workflow["rules"]]
    probe_config = {
        "include": [{"local": ".gitlab-ci.yml"}],
        PROBE: {"stage": ".pre", "rules": probe_rules, "script": ["true"]},
    }
    probe_file.write_text(yaml.safe_dump(probe_config))
    for event, source, branch, tag, expected, *overrides in CASES:
        variables = {
            "CI_PIPELINE_SOURCE": source,
            "CI_DEFAULT_BRANCH": "main",
            "CI_COMMIT_REF_PROTECTED": "true",
            "WENGINE_CI_HIP_COMPILE": "0",
            "WENGINE_CI_PUBLISH_MAIN_SNAPSHOT": "0",
        }
        if overrides:
            variables.update(overrides[0])
        ref_args = []
        for variable, value in variables.items():
            ref_args.extend(("--variable", f"{variable}={value}"))
        for variable, value in (("CI_COMMIT_BRANCH", branch), ("CI_COMMIT_TAG", tag)):
            ref_args.extend(("--variable", f"{variable}={value}") if value else ("--unset-variable", variable))
        output = ci_local(
            state,
            "--file",
            str(probe_file),
            "--list-json",
            "--ignore-predefined-vars",
            "CI_PIPELINE_SOURCE,CI_DEFAULT_BRANCH,CI_COMMIT_BRANCH,CI_COMMIT_TAG,CI_COMMIT_REF_PROTECTED",
            *ref_args,
        )
        jobs = json.loads(output)
        active = {job["name"] for job in jobs if job["when"] != "never"}
        assert (PROBE in active) == bool(expected), f"{event}: unexpected workflow admission"
        actual = active - {PROBE} if PROBE in active else set()
        assert actual == expected, f"{event}: missing {sorted(expected - actual)}, extra {sorted(actual - expected)}"
        print(f"{event}: {len(actual)} jobs" if actual else f"{event}: no pipeline")


if __name__ == "__main__":
    with TemporaryDirectory(prefix=".pipeline-matrix-", dir=ROOT) as directory:
        check_matrix(Path(directory).relative_to(ROOT))
