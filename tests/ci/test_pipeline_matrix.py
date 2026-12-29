import json
import subprocess
from pathlib import Path
from runpy import run_path
from shutil import copy2, copytree, ignore_patterns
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
FULL_FORMAT = {"format:check:full"}
FAST = {"test:dev", "format:check", "docs:living-spec", "test:release-publish"} | SCANS
FULL = STANDARD | FULL_FORMAT | MEASURE
HIP = {"WENGINE_CI_HIP_COMPILE": "1"}
SNAPSHOT = {"WENGINE_CI_PUBLISH_MAIN_SNAPSHOT": "1"}
UNPROTECTED = {"CI_COMMIT_REF_PROTECTED": "false"}
OPEN_MR = {"CI_OPEN_MERGE_REQUESTS": "simulators/wengine!12"}
GUI = {"build:gui"}
ZEPHYR = {"zephyr:examples"}
ROS2 = {"hil:ros2"}
FIRST_PUSH = {"CI_COMMIT_BEFORE_SHA": "0" * 40}
CASES = (
    ("default push", "push", "main", "", FAST, HIP | SNAPSHOT),
    ("feature push", "push", "feature", "", FAST, UNPROTECTED),
    ("feature push with open MR", "push", "feature", "", set(), OPEN_MR),
    ("default push with open MR", "push", "main", "", set(), OPEN_MR),
    ("merge request", "merge_request_event", "", "", FULL | SCANS, OPEN_MR | UNPROTECTED),
    ("merge request with HIP opt-in", "merge_request_event", "", "", FULL | SCANS, HIP | SNAPSHOT),
    ("release tag push", "push", "", "v1.0.0", FULL | PACKAGE),
    ("unprotected tag push", "push", "", "v1.0.0", FULL, UNPROTECTED | SNAPSHOT),
    ("non-version tag push", "push", "", "experimental", FULL),
    ("default schedule", "schedule", "main", "", FULL | SCANS | PAGES),
    (
        "default schedule with snapshot opt-in", "schedule", "main", "",
        FULL | SCANS | PAGES | PACKAGE, SNAPSHOT,
    ),
    (
        "unprotected schedule with snapshot opt-in", "schedule", "main", "",
        FULL | SCANS, UNPROTECTED | SNAPSHOT,
    ),
    (
        "feature schedule with open MR and opt-ins", "schedule", "feature", "",
        FULL | SCANS, OPEN_MR | UNPROTECTED | SNAPSHOT | HIP,
    ),
    (
        "default schedule with HIP opt-in", "schedule", "main", "",
        FULL | SCANS | PAGES | {"build:hip"}, HIP,
    ),
    ("scheduled tag", "schedule", "", "v1.0.0", FULL, HIP | SNAPSHOT),
    ("web on main", "web", "main", "", set()),
    ("web on tag", "web", "", "v1.0.0", set()),
    ("API on main", "api", "main", "", set()),
    ("trigger on tag", "trigger", "", "v1.0.0", set()),
    ("parent pipeline on feature", "parent_pipeline", "feature", "", set()),
)
PUSH_CHANGES = (
    ("unrelated CLI", ("src/cli/commands/ohm.cpp",), set(), {}),
    ("GUI", ("apps/gui/backend/vk_context.cpp",), GUI, {}),
    ("Zephyr", ("examples/zephyr/common/wuart.c",), ZEPHYR, {}),
    ("ROS2", ("src/ros2/msgs/msg/SignalBlock.msg",), ROS2, {}),
    ("ROS2 CLI integration", ("src/cli/commands/sig.cpp",), ROS2, {}),
    ("mixed edits", ("apps/gui/main.cpp", "examples/zephyr/socket/prj.conf"), GUI | ZEPHYR, {}),
    ("removed ROS2 service", ("-src/ros2/msgs/srv/SigCommand.srv",), ROS2, {}),
    ("first push with no component changes", ("src/cli/commands/ohm.cpp",), set(), FIRST_PUSH),
    ("first push with GUI changes", ("apps/gui/main.cpp",), GUI, FIRST_PUSH),
    ("shared CMake", ("CMakeLists.txt",), GUI | ROS2, {}),
    ("shared engine header", ("include/wengine/signal/types.hpp",), GUI | ROS2, {}),
    ("GUI submodule", ("external/imgui",), GUI | ROS2, {}),
    ("shared pipeline definition", (".gitlab-ci.yml",), GUI | ROS2 | ZEPHYR, {}),
    ("optional job definitions", (".gitlab/ci/options.yml",), GUI | ROS2, {}),
    ("Zephyr job definition", (".gitlab/ci/zephyr.yml",), ZEPHYR, {}),
)
PROBE = "workflow-admission-probe"
NEEDS = {
    "test:install-smoke": "test:test-opt",
    "package:runtime-smoke": "package:archive",
    "package:release": "package:runtime-smoke",
}
PAGES_DEPENDENCIES = {
    "docs:html", "coverage:gcc", "build:bench", "build:clang", "test:dev", "test:test-opt", "format:check:full",
    "lint:tidy", "lint:cppcheck", "sanitize:asan+ubsan", "sanitize:tsan", "package:release",
}
STAGE_ORDERED = {"format:check", "format:check:full", "lint:tidy", "lint:cppcheck", "package:archive", "publish:pages"}


class GitLabLoader(yaml.SafeLoader):
    pass


GitLabLoader.add_constructor("!reference", GitLabLoader.construct_sequence)


def ci_local(workspace, *args):
    return subprocess.check_output(
        ["gitlab-ci-local", "--state-dir", "state", "--no-color", *args],
        cwd=workspace,
        text=True,
    )


def fixture_repo(workspace):
    copy2(ROOT / ".gitlab-ci.yml", workspace)
    copytree(ROOT / ".gitlab/ci", workspace / ".gitlab/ci", ignore=ignore_patterns("__pycache__"))
    for _, paths, _, _ in PUSH_CHANGES:
        for path in paths:
            file = workspace / path.removeprefix("-")
            if not file.exists():
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_text("fixture\n")

    def git(*args):
        return subprocess.check_output(["git", *args], cwd=workspace, text=True).strip()

    git("init", "--initial-branch=main", "--quiet")
    git("add", "--all", "--force")
    git("-c", "user.name=CI Fixture", "-c", "user.email=ci@example.test", "commit", "--quiet", "-m", "Baseline")
    git("remote", "add", "origin", "https://gitlab.example.com/simulators/wengine.git")
    git("update-ref", "refs/remotes/origin/main", "HEAD")
    git("symbolic-ref", "refs/remotes/origin/HEAD", "refs/remotes/origin/main")
    return git("rev-parse", "HEAD")


def check_merged(merged, full_rules):
    assert merged["stages"].index("test") < merged["stages"].index("package") < merged["stages"].index("publish")
    archive = merged["package:archive"]
    assert all(merged[name]["stage"] == "package" for name in PACKAGE)
    assert merged["test:install-smoke"]["stage"] == "test"
    assert "needs" not in archive
    assert archive["dependencies"] == ["test:install-smoke"]
    assert "needs" not in merged["publish:pages"]
    assert set(merged["publish:pages"]["dependencies"]) == PAGES_DEPENDENCIES
    for name in FULL | FAST | PACKAGE | PAGES | {"build:hip"}:
        assert merged[name].get("interruptible", True) == (name not in {"package:release", "publish:pages"}), name
    evidence = run_path(str(ROOT / ".gitlab/ci/check_release_evidence.py"))["REQUIRED_JOBS"]
    assert evidence == (FULL | SCANS | PAGES) - {"hil:ros2"}
    assert merged["format:check"]["variables"]["FORCE_FULL_TREE"] == "0"
    assert merged["format:check:full"]["variables"]["FORCE_FULL_TREE"] == "1"
    for name in {"format:check", "format:check:full", "test:release-publish"}:
        assert merged[name]["variables"]["GIT_SUBMODULE_STRATEGY"] == "none", name
        assert merged[name]["cache"] == [], name
    assert merged["variables"]["GIT_SUBMODULE_STRATEGY"] == "recursive"
    for name in {"test:dev", "docs:living-spec"}:
        assert merged[name].get("variables", {}).get("GIT_SUBMODULE_STRATEGY", "recursive") == "recursive", name
    assert merged["test:dev"]["image"]["name"].endswith("/cpp:stable")
    assert merged["hil:ros2"]["image"]["name"].endswith("/cpp-ros2:stable")
    assert merged["build:hip"]["image"]["name"].endswith("/cpp-rocm:stable")
    for name in GUI | ROS2 | ZEPHYR:
        *full, first_push, existing_push = merged[name]["rules"]
        assert full == full_rules, name
        branch_push = '$CI_PIPELINE_SOURCE == "push" && $CI_COMMIT_BRANCH'
        zero_sha = FIRST_PUSH["CI_COMMIT_BEFORE_SHA"]
        assert first_push["if"] == f'{branch_push} && $CI_COMMIT_BEFORE_SHA == "{zero_sha}"', name
        assert existing_push["if"] == f'{branch_push} && $CI_COMMIT_BEFORE_SHA != "{zero_sha}"', name
        first_changes = first_push["changes"]
        assert first_changes["compare_to"] == "refs/heads/$CI_DEFAULT_BRANCH", name
        assert existing_push["changes"] == {"paths": first_changes["paths"]}, name


def check_matrix(workspace, before_sha):
    config = yaml.load((ROOT / ".gitlab-ci.yml").read_text(), Loader=GitLabLoader)
    check_merged(yaml.safe_load(ci_local(workspace, "--preview")), config[".rules:full"]["rules"])
    assert config["default"]["interruptible"] is True
    workflow = config["workflow"]
    assert workflow["auto_cancel"] == {"on_new_commit": "none"}
    schedule_rule = next(rule for rule in workflow["rules"] if rule["if"] == '$CI_PIPELINE_SOURCE == "schedule"')
    assert schedule_rule["variables"] == {"AST_ENABLE_MR_PIPELINES": "false"}

    # gitlab-ci-local evaluates job rules only. Probe admission and encode auto-cancel as allow_failure.
    probe_file = workspace / "matrix.yml"
    probe_rules = [
        {
            **{key: value for key, value in rule.items() if key not in {"auto_cancel", "variables"}},
            "allow_failure": rule.get("auto_cancel", workflow["auto_cancel"])["on_new_commit"] == "interruptible",
        }
        for rule in workflow["rules"]
    ]
    probe_config = {
        "include": [{"local": ".gitlab-ci.yml"}],
        PROBE: {"stage": ".pre", "rules": probe_rules, "script": ["true"]},
    }
    probe_file.write_text(yaml.safe_dump(probe_config))
    event_cases = [(case[:5], case[5] if len(case) > 5 else {}, ()) for case in CASES]
    push_cases = [
        ((event, "push", "feature", "", FAST | optional), UNPROTECTED | overrides, paths)
        for event, paths, optional, overrides in PUSH_CHANGES
    ]
    for (event, source, branch, tag, expected), overrides, paths in event_cases + push_cases:
        variables = {
            "CI_PIPELINE_SOURCE": source,
            "CI_DEFAULT_BRANCH": "main",
            "CI_COMMIT_BEFORE_SHA": before_sha,
            "CI_COMMIT_REF_PROTECTED": "true",
            "WENGINE_CI_HIP_COMPILE": "0",
            "WENGINE_CI_PUBLISH_MAIN_SNAPSHOT": "0",
        }
        if source == "schedule":
            variables.update(schedule_rule["variables"])
        variables.update(overrides)
        ref_args = []
        variables.update({"CI_COMMIT_BRANCH": branch, "CI_COMMIT_TAG": tag})
        variables.setdefault("CI_OPEN_MERGE_REQUESTS", "")
        for variable, value in variables.items():
            ref_args.extend(("--variable", f"{variable}={value}") if value else ("--unset-variable", variable))
        # The simulator always diffs against origin/main. The fixture supplies the
        # baseline for either push type; check_merged checks the actual GitLab refs.
        original = {}
        try:
            for path in paths:
                file = workspace / path.removeprefix("-")
                original[file] = file.read_bytes()
                if path.startswith("-"):
                    file.unlink()
                else:
                    file.write_bytes(original[file] + b"\n")
            output = ci_local(
                workspace,
                "--file",
                probe_file.name,
                "--list-json",
                "--ignore-predefined-vars",
                "CI_PIPELINE_SOURCE,CI_DEFAULT_BRANCH,CI_COMMIT_BRANCH,CI_COMMIT_TAG,"
                "CI_COMMIT_BEFORE_SHA,CI_COMMIT_REF_PROTECTED,CI_OPEN_MERGE_REQUESTS",
                *ref_args,
            )
        finally:
            for file, contents in original.items():
                file.write_bytes(contents)
        jobs = json.loads(output)
        active = {job["name"]: job for job in jobs if job["when"] != "never"}
        probe = active.pop(PROBE, None)
        assert bool(probe) == bool(expected), f"{event}: unexpected workflow admission"
        actual = set(active) if probe else set()
        assert actual == expected, f"{event}: missing {sorted(expected - actual)}, extra {sorted(actual - expected)}"
        if probe:
            assert probe["allow_failure"] == (source == "merge_request_event" or (source == "push" and bool(branch))), (
                f"{event}: unexpected auto-cancel policy"
            )
        for name in actual:
            job = active[name]
            assert job["when"] == "on_success", (event, name, job["when"])
            assert job["allow_failure"] == (name == "hil:ros2"), (event, name, job["allow_failure"])
            needs = job.get("needs")
            expected_needs = [{"job": NEEDS[name], "artifacts": True, "optional": False}] if name in NEEDS else []
            assert needs == (None if name in STAGE_ORDERED else expected_needs), (event, name, needs)
            assert all(need["job"] in actual for need in expected_needs), (event, name, needs)
        if "publish:pages" in actual:
            assert PAGES_DEPENDENCIES - {"package:release"} <= actual, event
        print(f"{event}: {len(actual)} jobs" if actual else f"{event}: no pipeline")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="wengine-pipeline-matrix-") as directory:
        workspace = Path(directory)
        check_matrix(workspace, fixture_repo(workspace))
