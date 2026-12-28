from collections import Counter
from pathlib import Path
from urllib.parse import quote
from xml.etree import ElementTree


def link(label, url):
    return f"[{label}]({url})"


def job_link(project, job_id):
    return f"{project}/-/jobs/{int(job_id)}"


def artifact_link(label, job_url, path, *, download=False):
    view = "raw" if download else "file"
    return link(label, f"{job_url}/artifacts/{view}/{quote(str(path))}")


def job_evidence(project, pipeline_id, name):
    try:
        pipeline, job_id, status = Path(f"out/pages-evidence/{name}.txt").read_text().split()
        if int(pipeline) != int(pipeline_id):
            return None, "Unavailable"
        result = {"success": "Passed", "failed": "Failed", "canceled": "Canceled", "skipped": "Skipped"}[status]
        return job_link(project, job_id), result
    except (OSError, ValueError, KeyError):
        return None, "Unavailable"


def junit_counts(path):
    try:
        root = ElementTree.parse(path).getroot()
    except (OSError, ElementTree.ParseError):
        return "Unavailable"
    if root.tag not in ("testsuite", "testsuites"):
        return "Unavailable"
    counts = Counter()
    for case in root.iter("testcase"):
        if case.find("skipped") is not None or case.get("status") in ("notrun", "disabled"):
            counts["skipped"] += 1
        elif case.find("failure") is not None or case.find("error") is not None or case.get("status") == "fail":
            counts["failed"] += 1
        else:
            counts["passed"] += 1
    if not counts:
        return "No tests reported"
    return ", ".join(f"{counts[status]} {status}" for status in ("passed", "failed", "skipped"))


def log_links(url, files):
    if not url:
        return []
    return [artifact_link(label, url, path) for label, path in files if Path(path).is_file()]


def test_result(label, url, path):
    count = junit_counts(path) if url else "Unavailable"
    if url and Path(path).is_file():
        label = artifact_link(label, url, path)
    return f"{label}: {count}"


def job_row(title, name, url, status, files=(), tests=()):
    job = link(f"`{name}`", url) if url else f"`{name}`"
    results = "<br>".join(test_result(label, url, path) for label, path in tests)
    evidence = " · ".join(log_links(url, files))
    return f"| {title} ({job}) | {status} | {results or '—'} | {evidence or '—'} |"


def build_summary(project, pipeline_id, source, docs_job, coverage_job, bench_job):
    rows = [
        "| Build or check (GitLab job) | Job result | CTest (JUnit) | Logs and artifacts |",
        "| --- | --- | --- | --- |",
    ]
    for title, name, prefix in (
        ("GCC · `dev` (Debug)", "test:dev", "ci-dev"),
        ("GCC · `test-opt` (Release)", "test:test-opt", "ci-test-opt"),
        ("Clang · `dev` (strict Debug)", "build:clang", "ci-clang"),
    ):
        url, status = job_evidence(project, pipeline_id, name)
        files = (
            ("Configure", f"{prefix}-configure.log"),
            ("Build", f"{prefix}-build.log"),
            ("CTest", f"{prefix}-ctest.log"),
            ("CTest retry", f"{prefix}-flaky-ctest.log"),
            ("Inventory", f"{prefix}-pty-list.log"),
            ("CLI smoke", f"{prefix}-smoke.log"),
            ("REPL smoke", f"{prefix}-repl.log"),
        )
        tests = (("Standard", f"{prefix}-junit.xml"), ("Retry group", f"{prefix}-flaky-junit.xml"))
        rows.append(job_row(title, name, url, status, files, tests))

    checks = [
        ("GCC · `dev` (strict build)", "build:gcc-strict", (
            ("Configure", "ci-gcc-strict-configure.log"), ("Build", "ci-gcc-strict-build.log"),
        ), ()),
        ("ASan + UBSan · `dev`", "sanitize:asan+ubsan", (
            ("Configure", "ci-asan-configure.log"), ("Build", "ci-asan-build.log"),
            ("Probes", "ci-asan-probes.log"), ("CTest", "ci-asan-ctest.log"),
        ), (("Sanitizer suite", "ci-asan-junit.xml"),)),
        ("TSan · `dev`", "sanitize:tsan", (
            ("Configure", "ci-tsan-configure.log"), ("Build", "ci-tsan-build.log"),
            ("Inventory", "ci-tsan-list.log"), ("CTest", "ci-tsan-ctest.log"),
        ), (("Thread-sensitive subset", "ci-tsan-junit.xml"),)),
        ("Clang-Tidy", "lint:tidy", (("Lint log", "ci-tidy.log"), ("Diagnostics", "ci-tidy-diagnostics.json")), ()),
        ("Cppcheck", "lint:cppcheck", (("HTML", "ci-cppcheck-report/index.html"), ("XML", "ci-cppcheck.xml")), ()),
    ]
    scheduled = source == "schedule"
    if scheduled:
        checks.append(("Formatting (full tree)", "format:check:full", (("Format log", "ci-format-full.log"),), ()))
    else:
        checks.append(("Formatting (changed files)", "format:check", (("Format log", "ci-format.log"),), ()))
    for title, name, files, tests in checks:
        rows.append(job_row(title, name, *job_evidence(project, pipeline_id, name), files, tests))

    valgrind_logs = [(path.stem, path) for path in sorted(Path("build-dev/Testing/Valgrind").glob("*.log"))]
    if scheduled:
        url, status = job_evidence(project, pipeline_id, "test:dev")
        if status != "Passed" or not valgrind_logs:
            status = "Unavailable"
    else:
        url, status = None, "Skipped (schedule only)"
    rows.append(job_row("Valgrind", "test:dev", url, status, valgrind_logs))

    bench_files = (("Configure", "ci-bench-configure.log"), ("Build", "ci-bench-build.log"))
    rows.append(job_row("GCC · `bench` (Release smoke)", "build:bench", bench_job, "Passed", bench_files))
    rows.append(job_row("GCC coverage · `dev`", "coverage:gcc", coverage_job, "Passed", (
        ("Build", "out/ci-coverage/build.log"), ("CTest", "out/ci-coverage/ctest.log"),
        ("HTML", "out/ci-coverage/html/index.html"),
    ), (("Coverage suite", "out/ci-coverage/junit.xml"),)))
    rows.append(job_row("Documentation", "docs:html", docs_job, "Passed", (("HTML", "build/docs/html/index.html"),)))
    return "\n".join(rows) + "\n"


def build_downloads(project, pipeline_id, source):
    if source == "schedule":
        return "Skipped: scheduled pipelines do not publish release packages.\n"
    url, status = job_evidence(project, pipeline_id, "package:release")
    if not url:
        return "Unavailable: no packaging job evidence for this pipeline.\n"
    job = link("`package:release`", url)
    if status != "Passed":
        return f"{job}: {status}. No confirmed release download for this pipeline.\n"

    downloads = []
    for archive in sorted(Path("out/release").glob("PhysicsSimApp-*.tar.gz")):
        checksum = archive.with_suffix(".gz.sha256")
        if archive.is_file() and checksum.is_file():
            binary = artifact_link(archive.name, url, archive, download=True)
            sha256 = artifact_link("SHA-256", url, checksum, download=True)
            downloads.append(f"- {binary} · {sha256}")
    if not downloads:
        return f"{job}: Passed. The archive or checksum evidence is unavailable.\n"
    return f"Published by {job}:\n\n" + "\n".join(downloads) + "\n"
