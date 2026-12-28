import os
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from pages_ci import build_downloads, build_summary, junit_counts


PROJECT = "https://gitlab.example/simulators/wengine"


class PagesEvidenceTest(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.addCleanup(os.chdir, Path.cwd())
        os.chdir(temp.name)

    def write(self, name, data):
        path = Path(name)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(data, encoding="utf-8")

    def summary(self, source):
        return build_summary(PROJECT, "42", source, *(f"{PROJECT}/-/jobs/{job}" for job in (89, 90, 91)))

    def test_junit_final_outcomes(self):
        self.write("tests.xml", """\
<testsuites><testsuite tests="4" failures="1" skipped="2">
  <testcase name="passed" status="run"/>
  <testcase name="failed" status="fail"><failure/></testcase>
  <testcase name="skipped" status="notrun"><skipped/></testcase>
  <testcase name="disabled" status="disabled"><skipped/></testcase>
</testsuite></testsuites>
""")
        self.assertEqual(junit_counts("tests.xml"), "1 passed, 1 failed, 2 skipped")
        self.write("tests.xml", "<testsuite/>")
        self.assertEqual(junit_counts("tests.xml"), "No tests reported")
        self.write("tests.xml", "<testsuite>")
        self.assertEqual(junit_counts("tests.xml"), "Unavailable")

    def test_push_summary_links_only_matching_evidence(self):
        self.write("out/pages-evidence/test:dev.txt", "42 100 success\n")
        self.write("out/pages-evidence/build:clang.txt", "41 999 success\n")
        self.write("out/pages-evidence/lint:tidy.txt", "42 112 failed\n")
        self.write("ci-dev-junit.xml", '<testsuite><testcase name="runner" status="run"/></testsuite>')
        self.write("ci-dev-ctest.log", "CTest output")
        self.write("ci-clang-junit.xml", '<testsuite><testcase name="runner" status="run"/></testsuite>')
        summary = self.summary("push")
        self.assertIn(f"`test:dev`]({PROJECT}/-/jobs/100)) | Passed |", summary)
        self.assertIn(f"{PROJECT}/-/jobs/100/artifacts/file/ci-dev-ctest.log", summary)
        self.assertIn(f"{PROJECT}/-/jobs/100/artifacts/file/ci-dev-junit.xml): 1 passed, 0 failed, 0 skipped", summary)
        self.assertIn("Retry group: Unavailable", summary)
        self.assertIn("`build:clang`) | Unavailable", summary)
        self.assertNotIn("/-/jobs/999", summary)
        self.assertIn(f"`lint:tidy`]({PROJECT}/-/jobs/112)) | Failed", summary)
        self.assertIn("Formatting (changed files)", summary)
        self.assertIn("Skipped (schedule only)", summary)

    def test_schedule_and_build_downloads(self):
        name = "PhysicsSimApp-1.0.0-main.7-linux-x86_64.tar.gz"
        self.write(f"out/release/{name}", "archive")
        self.assertIn("Unavailable", build_downloads(PROJECT, "42", "push"))
        self.write("out/pages-evidence/package:release.txt", "42 101 success\n")
        self.assertIn("checksum evidence is unavailable", build_downloads(PROJECT, "42", "push"))
        self.write(f"out/release/{name}.sha256", "checksum")
        downloads = build_downloads(PROJECT, "42", "push")
        self.assertIn(f"{PROJECT}/-/jobs/101/artifacts/raw/out/release/{name}", downloads)
        self.assertIn(f"{name}.sha256", downloads)
        self.assertTrue(build_downloads(PROJECT, "42", "schedule").startswith("Skipped:"))

        self.write("out/pages-evidence/format:check:full.txt", "42 102 success\n")
        self.write("out/pages-evidence/test:dev.txt", "42 100 success\n")
        self.write("build-dev/Testing/Valgrind/test_runner.log", "Valgrind log")
        summary = self.summary("schedule")
        self.assertIn(f"`format:check:full`]({PROJECT}/-/jobs/102)) | Passed", summary)
        self.assertIn(f"`test:dev`]({PROJECT}/-/jobs/100)) | Passed | — | [test_runner]", summary)
        self.assertNotIn("Skipped (schedule only)", summary)


if __name__ == "__main__":
    unittest.main()
