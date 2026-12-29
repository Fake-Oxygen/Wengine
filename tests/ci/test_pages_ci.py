import json
import os
import subprocess
import sys
import unittest
from io import BytesIO
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
from urllib.parse import parse_qs, urlsplit

PAGES_SCRIPTS = Path(__file__).resolve().parents[2] / ".gitlab" / "ci"
sys.path.insert(0, str(PAGES_SCRIPTS))

from pages_benchmarks import compare, read_measurements
from pages_ci import build_downloads, build_summary, junit_counts
from pages_validation import validate_site
from publish_pages import assemble_site, check_deployment_order, producer_job


PROJECT = "https://gitlab.example/simulators/wengine"
SITE_URL = "https://pages.example/simulators/wengine/"


class PagesTest(unittest.TestCase):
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
        self.write("out/pages-evidence/test:gcc:dev.txt", "42 100 success\n")
        self.write("out/pages-evidence/test:clang:dev.txt", "41 999 success\n")
        self.write("out/pages-evidence/lint:clang-tidy.txt", "42 112 failed\n")
        self.write("out/pages-evidence/lint:format:full.txt", "42 113 success\n")
        self.write("out/ci/test-gcc-dev/junit.xml", '<testsuite><testcase name="runner" status="run"/></testsuite>')
        self.write("out/ci/test-gcc-dev/build.log", "Build output")
        self.write("out/ci/test-gcc-dev/ctest.log", "CTest output")
        self.write("out/ci/test-clang-dev/junit.xml", '<testsuite><testcase name="runner" status="run"/></testsuite>')
        summary = self.summary("push")
        self.assertIn(f"GCC · `dev` (strict Debug) ([`test:gcc:dev`]({PROJECT}/-/jobs/100)) | Passed |", summary)
        artifacts = f"{PROJECT}/-/jobs/100/artifacts/file/out/ci/test-gcc-dev"
        self.assertIn(f"{artifacts}/build.log", summary)
        self.assertIn(f"{artifacts}/ctest.log", summary)
        self.assertIn(f"{artifacts}/junit.xml): 1 passed, 0 failed, 0 skipped", summary)
        self.assertIn("Retry group: Unavailable", summary)
        self.assertIn("`test:clang:dev`) | Unavailable", summary)
        self.assertNotIn("/-/jobs/999", summary)
        self.assertIn(f"`lint:clang-tidy`]({PROJECT}/-/jobs/112)) | Failed", summary)
        self.assertIn(f"Formatting (full tree) ([`lint:format:full`]({PROJECT}/-/jobs/113)) | Passed |", summary)
        self.assertIn("Skipped (schedule only)", summary)

    def test_schedule_snapshot_downloads_require_opt_in_and_matching_evidence(self):
        name = "PhysicsSimApp-1.0.0-main.7-linux-x86_64.tar.gz"
        self.write(f"out/release/{name}", "archive")
        self.write(f"out/release/{name}.sha256", "checksum")
        for evidence in ("41 101 success\n", "42 0 success\n"):
            self.write("out/pages-evidence/publish:package.txt", evidence)
            self.assertIn("Unavailable", build_downloads(PROJECT, "42", True))
        self.write("out/pages-evidence/publish:package.txt", "42 101 failed\n")
        self.assertIn("No confirmed release download", build_downloads(PROJECT, "42", True))
        self.write("out/pages-evidence/publish:package.txt", "42 101 success\n")
        self.assertTrue(build_downloads(PROJECT, "42", False).startswith("Skipped:"))
        Path(f"out/release/{name}.sha256").unlink()
        self.assertIn("checksum evidence is unavailable", build_downloads(PROJECT, "42", True))
        self.write(f"out/release/{name}.sha256", "checksum")
        downloads = build_downloads(PROJECT, "42", True)
        self.assertIn(f"{PROJECT}/-/jobs/101/artifacts/raw/out/release/{name}", downloads)
        self.assertIn(f"{name}.sha256", downloads)

    def test_schedule_summary_links_job_evidence(self):
        self.write("out/pages-evidence/lint:format:full.txt", "42 102 success\n")
        self.write("out/ci/test-gcc-dev/Testing/Valgrind/test_runner.log", "Valgrind log")
        junit_jobs = (
            ("test:gcc:dev", "test-gcc-dev", 100, ("junit.xml", "retry-junit.xml")),
            ("test:gcc:test-opt", "test-gcc-test-opt", 103, ("junit.xml", "retry-junit.xml")),
            ("test:clang:dev", "test-clang-dev", 104, ("junit.xml", "retry-junit.xml")),
            ("sanitize:asan-ubsan", "sanitize-asan-ubsan", 105, ("junit.xml",)),
            ("sanitize:tsan", "sanitize-tsan", 106, ("junit.xml",)),
        )
        for name, slug, job_id, reports in junit_jobs:
            self.write(f"out/pages-evidence/{name}.txt", f"42 {job_id} success\n")
            for report in reports:
                self.write(f"out/ci/{slug}/{report}", '<testsuite><testcase name="runner" status="run"/></testsuite>')
        summary = self.summary("schedule")
        self.assertIn(f"`lint:format:full`]({PROJECT}/-/jobs/102)) | Passed", summary)
        self.assertIn(f"`test:gcc:dev`]({PROJECT}/-/jobs/100)) | Passed | — | [test_runner]", summary)
        for name, slug, job_id, reports in junit_jobs:
            self.assertIn(f"`{name}`]({PROJECT}/-/jobs/{job_id})) | Passed", summary)
            for report in reports:
                url = f"{PROJECT}/-/jobs/{job_id}/artifacts/file/out/ci/{slug}/{report}"
                self.assertIn(f"{url}): 1 passed, 0 failed, 0 skipped", summary)
        self.assertNotIn("Skipped (schedule only)", summary)

    def test_producer_provenance(self):
        path = "artifacts/provenance.txt"
        commit = "a" * 40
        environment = {"CI_PROJECT_URL": PROJECT, "CI_PIPELINE_ID": "42", "CI_COMMIT_SHA": commit}
        with patch.dict(os.environ, environment):
            with self.assertRaises(FileNotFoundError):
                producer_job(Path(path).parent)
            for record in (f"41 {commit} 89", f"42 {'b' * 40} 89", f"42 {commit} 0", "89"):
                with self.subTest(record=record), self.assertRaisesRegex(ValueError, "expected pipeline 42"):
                    self.write(path, record)
                    producer_job(Path(path).parent)
            self.write(path, f"42 {commit} 89\n")
            self.assertEqual(producer_job(Path(path).parent), f"{PROJECT}/-/jobs/89")

    def test_deployment_order(self):
        environment = {
            "CI_ENVIRONMENT_NAME": "pages", "CI_API_V4_URL": "https://gitlab.example/api/v4", "CI_PROJECT_ID": "1",
            "CI_JOB_TOKEN": "fixture", "CI_PIPELINE_ID": "42",
        }
        with patch.dict(os.environ, environment), patch("publish_pages.urlopen") as fetch:
            for deployed in (None, 41, 42, 43):
                with self.subTest(deployed=deployed):
                    deployments = [] if deployed is None else [{"deployable": {"pipeline": {"id": deployed}}}]
                    fetch.return_value = BytesIO(json.dumps(deployments).encode())
                    if deployed == 43:
                        with self.assertRaisesRegex(ValueError, "Pipeline 43 has already published"):
                            check_deployment_order()
                    else:
                        check_deployment_order()
            request = fetch.call_args.args[0]
            self.assertEqual(parse_qs(urlsplit(request.full_url).query), {
                "environment": ["pages"], "status": ["success"], "order_by": ["finished_at"], "sort": ["desc"],
                "per_page": ["1"],
            })
            fetch.return_value = BytesIO(b'{"message":"Unauthorized"}')
            with self.assertRaisesRegex(ValueError, "Unexpected response"):
                check_deployment_order()

    def test_publisher_starts_as_a_script(self):
        environment = os.environ.copy()
        environment.pop("CI_ENVIRONMENT_NAME", None)
        result = subprocess.run(
            [sys.executable, "-E", "-B", str(PAGES_SCRIPTS / "publish_pages.py")],
            env=environment,
            capture_output=True,
            text=True,
        )
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stderr.strip(), "Pages publication refused: 'CI_ENVIRONMENT_NAME'")

    def test_benchmark_delta_directions_and_incompatible_measurements(self):
        for unit, current, direction, percent, delta in (
            ("ns/iter", 75, "▲ Better", "-25.0%", "-25 ns/iter"),
            ("ns/iter", 120, "▼ Worse", "+20.0%", "+20 ns/iter"),
            ("/s", 125, "▲ Better", "+25.0%", "+25 /s"),
            ("/s", 75, "▼ Worse", "-25.0%", "-25 /s"),
        ):
            markup = compare((100, unit), (current, unit), "")
            self.assertIn(f">{direction}<", markup)
            self.assertIn(f">{percent}<", markup)
            self.assertIn(f">{delta}<", markup)
        self.assertEqual(compare((100, "/s"), (100, "/s"), ""), "No change")
        self.assertEqual(compare((100, "ns/iter"), (100, "s"), ""), "Units differ")
        self.assertEqual(compare((100, "/s"), (125, "/s"), "Workload differs"), "Workload differs")
        self.assertEqual(compare(None, (100, "/s"), ""), "No baseline measurement")
        self.assertEqual(compare((100, "/s"), None, ""), "No CI measurement")

    def test_publisher_assembles_from_downloaded_benchmark_artifacts(self):
        commit = "a" * 40
        environment = {
            "CI_PROJECT_URL": PROJECT,
            "CI_PIPELINE_ID": "42",
            "CI_PIPELINE_URL": f"{PROJECT}/-/pipelines/42",
            "CI_COMMIT_SHA": commit,
            "CI_COMMIT_REF_NAME": "main",
            "CI_PIPELINE_SOURCE": "push",
            "CI_ENVIRONMENT_URL": SITE_URL,
            "WENGINE_CI_PUBLISH_MAIN_SNAPSHOT": "0",
            "WORKSHOP_DOCS_BOOTSTRAP_CSS": "bootstrap.css",
        }
        self.write("bootstrap.css", "body {}")
        for directory in ("build/docs", "out/ci-coverage", "out/ci-bench"):
            self.write(f"{directory}/provenance.txt", f"42 {commit} 100\n")
        for directory in ("build/docs", "out/ci-coverage"):
            self.write(f"{directory}/html/index.html", "<html><body>Report</body></html>")
        archive = "PhysicsSimApp-1.0.0-main.7-linux-x86_64.tar.gz"
        self.write(f"out/release/{archive}", "archive")
        self.write(f"out/release/{archive}.sha256", "checksum")
        self.write("out/pages-evidence/publish:package.txt", "42 101 success\n")
        self.write("out/ci/benchmark-gcc-release/configure.log", "Configure output")
        self.write("out/ci/benchmark-gcc-release/compile_commands.json", json.dumps([
            {"command": "g++ -O3 -DNDEBUG -o CMakeFiles/bench_ohm.dir/bench_ohm.cpp.o -c bench_ohm.cpp"}
        ]))
        smoke_csv = "value,unit,output\n1,ns/iter,fixture\n"
        self.write("out/ci-bench/bench_ohm.csv", smoke_csv)
        baseline = PAGES_SCRIPTS.parents[1] / "benchmarks" / "baseline"
        machine = json.loads((baseline / "machine.json").read_text())
        machine.update(runner="GitLab CI", cpu="CI test CPU", runner_image="fixture:latest")
        self.write("out/ci-bench/performance/machine.json", json.dumps(machine))
        value, unit = read_measurements(baseline / "bench_ohm.csv")["solve"]
        sample = value * 0.75
        performance_csv = f"case,value,unit,output,samples\nsolve,{sample},{unit},fixture,{sample}\n"
        self.write("out/ci-bench/performance/bench_ohm.csv", performance_csv)
        workspace = Path("workspace")
        workspace.mkdir()
        with (
            patch.dict(os.environ, environment),
            patch("publish_pages.subprocess.run"),
            patch("publish_pages.validate_site") as validate,
        ):
            assemble_site(workspace)
        self.assertEqual(Path("public/benchmarks/bench_ohm.csv").read_text(), smoke_csv)
        summary = (workspace / "source/ci-summary.inc").read_text()
        self.assertIn(f"`benchmark:gcc:release`]({PROJECT}/-/jobs/100)) | Passed", summary)
        self.assertIn(f"{PROJECT}/-/jobs/100/artifacts/file/out/ci/benchmark-gcc-release/configure.log", summary)
        downloads_markup = (workspace / "source/ci-downloads.inc").read_text()
        self.assertIn(f"{PROJECT}/-/jobs/101/artifacts/raw/out/release/{archive}", downloads_markup)
        self.assertIn(f"{archive}.sha256", downloads_markup)
        self.assertEqual(Path("public/benchmarks/current/bench_ohm.csv").read_text(), performance_csv)
        self.assertEqual(
            Path("public/benchmarks/baseline/bench_ohm.csv").read_bytes(), (baseline / "bench_ohm.csv").read_bytes()
        )
        report = (workspace / "source/timings.inc").read_text()
        self.assertIn('href="bench_ohm.csv"', report)
        self.assertIn("CI test CPU", report)
        self.assertIn("Hardware or resource limits differ", report)
        self.assertIn("Runner configuration differs:</strong> Runner architecture / image", report)
        self.assertIn("▲ Better</span>", report)
        self.assertIn("<strong>-25.0%</strong>", report)
        self.assertIn('href="#bench_ohm"', report)
        self.assertIn('class="benchmark-panel benchmark-group" id="bench_ohm" open>', report)
        self.assertIn('class="benchmark-panel benchmark-group" id="bench_logic_scale">', report)
        self.assertIn('<pre class="benchmark-output">fixture</pre>', report)
        self.assertIn("No CI measurement", report)
        downloads = ["baseline/bench_ohm.csv", "current/bench_ohm.csv", "baseline/machine.json", "current/machine.json"]
        for path in downloads:
            self.assertIn(f'href="{path}"', report)
            self.assertIn(Path("benchmarks") / path, validate.call_args.args[2])

    def test_rendered_site(self):
        commit_url = f"{PROJECT}/-/commit/abc"
        pipeline_url = f"{PROJECT}/-/pipelines/42"
        release = f'<a href="{commit_url}">Commit</a><a href="{pipeline_url}">Pipeline</a>'
        root_links = '<a href="docs/">Docs</a><a href="coverage/">Coverage</a><a href="benchmarks/">Benchmarks</a>'
        coverage_index = '<a href="../">Hub</a><a href="wengine/core.gcov.html#line1">Source</a>'
        source = '<a href="../../">Hub</a><a href="../">Coverage</a><p id="line1">Code</p><img src="../up.png">'
        files = {
            "index.html": release + root_links + '<a href="ci/">CI</a>',
            "docs/index.html": '<a href="/simulators/wengine/">Hub</a>',
            "coverage/index.html": coverage_index,
            "coverage/wengine/core.gcov.html": source,
            "coverage/up.png": "present",
            "benchmarks/index.html": release + '<a href="../">Hub</a><a href="result.csv" download>CSV</a>',
            "benchmarks/result.csv": "value,unit,output\n1,ns/iter,fixture\n",
            "ci/index.html": release + '<a href="../">Hub</a><a href="../benchmarks/">Benchmarks</a>',
            "_static/hub.css": "body {}",
            "_static/bootstrap-utilities.min.css": "body {}",
        }
        for path, content in files.items():
            self.write(f"public/{path}", content)
        validation = (Path("public"), SITE_URL, {Path("benchmarks/result.csv")}, {commit_url, pipeline_url})
        validate_site(*validation)
        for path, replacement, error in (
            ("index.html", release + root_links, "missing navigation to ci/index.html"),
            ("ci/index.html", files["ci/index.html"].replace(release, ""), "missing published commit or pipeline"),
            ("coverage/index.html", coverage_index.split("</a>")[0] + "</a>", "Unreachable coverage source"),
            ("coverage/wengine/core.gcov.html", source.replace('id="line1"', 'id="line2"'), "missing Pages anchor"),
            ("coverage/up.png", "", "missing Pages link target: ../up.png"),
            ("benchmarks/result.csv", "", "Missing or empty Pages file: benchmarks/result.csv"),
            ("docs/index.html", '<a href="../../">Hub</a>', "Pages URL leaves the site"),
        ):
            with self.subTest(path=path, error=error):
                self.write(f"public/{path}", replacement)
                try:
                    with self.assertRaisesRegex(ValueError, error):
                        validate_site(*validation)
                finally:
                    self.write(f"public/{path}", files[path])


if __name__ == "__main__":
    unittest.main()
