import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

LINT = Path(__file__).with_name("lint.py").resolve()
TOOL = """#!/usr/bin/env python3
import json
import os
import re
import sys
from pathlib import Path

name = Path(sys.argv[0]).name
args = sys.argv[1:]
if name == "git":
    if args[0] == os.environ.get("FAIL_GIT"):
        sys.stdout.buffer.write(b"partial.cpp\\0")
        sys.exit(128)
    os.execv(os.environ["REAL_GIT"], ["git", *args])
if args == ["--version"]:
    print("clang version 19.1.0")
    sys.exit(0)
if name == "clang-format-19":
    args = args[args.index("--") + 1:]
else:
    db = json.loads((Path(args[1]) / "compile_commands.json").read_text())
    paths = {os.path.abspath(os.path.join(e["directory"], e["file"])) for e in db}
    matcher = re.compile("|".join(args[4:]))
    args = sorted(path for path in paths if matcher.search(path))
    print(os.environ.get("TIDY_OUTPUT", ""))
Path("tool-inputs.json").write_text(json.dumps(args))
sys.exit(int(os.environ.get("TOOL_STATUS", "0")))
"""


class LintSelectionTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        work = Path(temporary.name)
        self.root = work / "repo[1] with space"
        self.root.mkdir()
        self.bin = work / "bin"
        self.bin.mkdir()
        self.tool_inputs = self.root / "tool-inputs.json"
        self.manifest = self.root / "selection.txt"
        self.real_git = shutil.which("git")
        self.env = {
            "PATH": f"{self.bin}{os.pathsep}{os.environ['PATH']}",
            "HOME": str(work),
            "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_AUTHOR_NAME": "Lint test",
            "GIT_AUTHOR_EMAIL": "test@example.invalid",
            "GIT_COMMITTER_NAME": "Lint test",
            "GIT_COMMITTER_EMAIL": "test@example.invalid",
            "REAL_GIT": self.real_git,
        }
        tool = self.bin / "tool"
        tool.write_text(TOOL)
        tool.chmod(0o755)
        for name in ("git", "clang-format-19", "clang-tidy-19", "run-clang-tidy-19"):
            (self.bin / name).symlink_to(tool)
        self.git("init", "-q")

    def git(self, *args):
        return subprocess.check_output([self.real_git, *args], cwd=self.root, env=self.env, text=True).strip()

    def write(self, name, content="int value;\n"):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)

    def commit(self):
        self.git("add", "-A")
        self.git("commit", "-qm", "fixture")
        return self.git("rev-parse", "HEAD")

    def lint(self, mode, *options, **env):
        self.tool_inputs.unlink(missing_ok=True)
        self.manifest.unlink(missing_ok=True)
        return subprocess.run(
            [sys.executable, "-O", str(LINT), mode, "--files", str(self.manifest), *options],
            cwd=self.root, env=self.env | env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
        )

    def assert_selection(self, result, expected):
        self.assertEqual(result.returncode, 0, result.stdout)
        files = [json.loads(line) for line in self.manifest.read_text().splitlines()]
        self.assertCountEqual(files, expected)
        if expected:
            self.assertEqual(json.loads(self.tool_inputs.read_text()), files)
        else:
            self.assertFalse(self.tool_inputs.exists())

    def test_format_mr_push_and_full_tree(self):
        self.write("deleted.cpp")
        self.write("unchanged.h")
        base = self.commit()
        self.write("earlier.c")
        before = self.commit()
        special = ("-option.cpp", "@response.cc", "src/a b\t[1]*.hpp", "src/line\nbreak.cxx", "nested/external/keep.h")
        for path in (*special, "external/vendor.cpp", "notes.txt"):
            self.write(path)
        (self.root / "deleted.cpp").unlink()
        head = self.commit()
        changed = [f"./{path}" for path in special]
        full = [*changed, "./earlier.c", "./unchanged.h"]
        ci = {"CI_COMMIT_SHA": head, "CI_COMMIT_BEFORE_SHA": before, "CI_MERGE_REQUEST_DIFF_BASE_SHA": base}
        self.assert_selection(
            self.lint("format", CI_PIPELINE_SOURCE="merge_request_event", **ci), [*changed, "./earlier.c"]
        )
        self.assert_selection(self.lint("format", CI_PIPELINE_SOURCE="push", **ci), changed)
        self.assert_selection(self.lint("format", FORCE_FULL_TREE="1", **ci), full)
        self.assert_selection(self.lint("format", "--base", "missing-ref"), full)
        self.assert_selection(self.lint("format", "--base", "HEAD^{tree}"), full)
        self.assert_selection(self.lint("format", CI_PIPELINE_SOURCE="push", CI_COMMIT_BEFORE_SHA="0" * 40), full)
        self.assert_selection(
            self.lint("format", CI_PIPELINE_SOURCE="merge_request_event", CI_COMMIT_BEFORE_SHA=before), full
        )

    def test_format_empty_and_git_failure(self):
        self.write("tracked.cpp")
        self.write("deleted.cpp")
        base = self.commit()
        self.write("external/only.cpp")
        self.commit()
        self.assert_selection(self.lint("format", "--base", base), [])
        (self.root / "deleted.cpp").unlink()
        self.commit()
        self.assert_selection(self.lint("format", "--base", "HEAD~1"), [])
        self.assert_selection(self.lint("format", "--base", "HEAD"), [])
        failures = [
            ("diff", ("--base", base)),
            ("ls-files", ("--full",)),
            ("ls-files", ("--base", "missing-ref")),
            ("rev-parse", ("--base", base)),
            ("cat-file", ("--base", base)),
        ]
        for operation, options in failures:
            with self.subTest(operation=operation, options=options):
                result = self.lint("format", *options, FAIL_GIT=operation)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn(operation, result.stdout)
                self.assertFalse(self.tool_inputs.exists())
                self.assertFalse(self.manifest.exists())
        self.assertNotEqual(self.lint("format", "--base", base, "--head", "missing-ref").returncode, 0)
        self.assertNotEqual(self.lint("format", "--full", TOOL_STATUS="1").returncode, 0)

    def write_database(self, entries):
        build = self.root / "build"
        build.mkdir(exist_ok=True)
        (build / "compile_commands.json").write_text(json.dumps([
            {"directory": str(build), "file": str(path), "arguments": ["c++", "-c", str(path)]} for path in entries
        ]))

    def test_tidy_exact_tool_inputs_and_findings(self):
        files = ["src/cli/a [b]+.cpp", "src/link/a\nb.cc", "src/tui/a.cpp"]
        alias = self.root.with_name("repo1 with space") / "src/cli/a bbb.cpp"
        self.write_database([self.root / files[0], f"../{files[0]}", f"../{files[1]}", f"../{files[2]}", alias,
                             "../src/cli-extra/no.cpp", "../external/src/cli/no.cpp"])
        self.assert_selection(self.lint("tidy", "--build-dir", "build"), [str(self.root / path) for path in files])
        result = self.lint("tidy", "--build-dir", "build", TIDY_OUTPUT="file.cpp:1:2: warning: test finding")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("test finding", result.stdout)
        self.assertNotEqual(self.lint("tidy", "--build-dir", "build", TOOL_STATUS="1").returncode, 0)

    def test_tidy_missing_scope_fails_before_runner(self):
        result = self.lint("tidy", "--build-dir", "build")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("compile_commands.json", result.stdout)
        self.write_database([])
        result = self.lint("tidy", "--build-dir", "build")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no tidy files for src/cli, src/link, src/tui", result.stdout)
        self.write_database(["../src/cli/a.cpp", "../src/link/b.cpp", "../external/src/tui/c.cpp"])
        result = self.lint("tidy", "--build-dir", "build")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no tidy files for src/tui", result.stdout)
        self.assertFalse(self.tool_inputs.exists())


if __name__ == "__main__":
    unittest.main()
