from collections import Counter
from pathlib import Path
from urllib.parse import quote
from xml.etree import ElementTree


BENCH_JOB = "benchmark:gcc:release"


def ci_evidence_dir(name):
    return Path("out/ci") / name.replace(":", "-")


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
        if int(pipeline) != int(pipeline_id) or int(job_id) <= 0:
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
    gcc_dev = "test:gcc:dev"
    for title, name in (
        ("GCC · `dev` (strict Debug)", gcc_dev),
        ("GCC · `test-opt` (Release)", "test:gcc:test-opt"),
        ("Clang · `dev` (strict Debug)", "test:clang:dev"),
    ):
        directory = ci_evidence_dir(name)
        url, status = job_evidence(project, pipeline_id, name)
        files = (
            ("Configure", f"{directory}/configure.log"),
            ("Build", f"{directory}/build.log"),
            ("CTest", f"{directory}/ctest.log"),
            ("CTest retry", f"{directory}/retry-ctest.log"),
            ("Inventory", f"{directory}/inventory.log"),
            ("CLI smoke", f"{directory}/smoke.log"),
            ("REPL smoke", f"{directory}/repl.log"),
        )
        tests = (("Standard", f"{directory}/junit.xml"), ("Retry group", f"{directory}/retry-junit.xml"))
        rows.append(job_row(title, name, url, status, files, tests))

    for title, name, extra_log, suite in (
        ("ASan + UBSan · `dev`", "sanitize:asan-ubsan", ("Probes", "probes.log"), "Sanitizer suite"),
        ("TSan · `dev`", "sanitize:tsan", ("Inventory", "inventory.log"), "Thread-sensitive subset"),
    ):
        directory = ci_evidence_dir(name)
        files = (
            ("Configure", directory / "configure.log"),
            ("Build", directory / "build.log"),
            (extra_log[0], directory / extra_log[1]),
            ("CTest", directory / "ctest.log"),
        )
        tests = ((suite, directory / "junit.xml"),)
        rows.append(job_row(title, name, *job_evidence(project, pipeline_id, name), files, tests))

    checks = [
        ("Clang-Tidy", "lint:clang-tidy", (("Lint log", "ci-tidy.log"), ("Diagnostics", "ci-tidy-diagnostics.json")), ()),
        ("Cppcheck", "lint:cppcheck", (("HTML", "ci-cppcheck-report/index.html"), ("XML", "ci-cppcheck.xml")), ()),
    ]
    scheduled = source == "schedule"
    if scheduled:
        checks.append(("Formatting (full tree)", "lint:format:full", (("Format log", "ci-format-full.log"),), ()))
    else:
        checks.append(("Formatting (changed files)", "lint:format:changed", (("Format log", "ci-format.log"),), ()))
    for title, name, files, tests in checks:
        rows.append(job_row(title, name, *job_evidence(project, pipeline_id, name), files, tests))

    valgrind_dir = ci_evidence_dir(gcc_dev) / "Testing" / "Valgrind"
    valgrind_logs = [(path.stem, path) for path in sorted(valgrind_dir.glob("*.log"))]
    if scheduled:
        url, status = job_evidence(project, pipeline_id, gcc_dev)
        if status != "Passed" or not valgrind_logs:
            status = "Unavailable"
    else:
        url, status = None, "Skipped (schedule only)"
    rows.append(job_row("Valgrind", gcc_dev, url, status, valgrind_logs))

    bench_dir = ci_evidence_dir(BENCH_JOB)
    bench_files = (("Configure", bench_dir / "configure.log"), ("Build", bench_dir / "build.log"))
    rows.append(job_row("GCC · `bench` (Release smoke and performance)", BENCH_JOB, bench_job, "Passed", bench_files))
    rows.append(job_row("GCC coverage · `dev`", "coverage:gcc", coverage_job, "Passed", (
        ("Build", "out/ci-coverage/build.log"), ("CTest", "out/ci-coverage/ctest.log"),
        ("HTML", "out/ci-coverage/html/index.html"),
    ), (("Coverage suite", "out/ci-coverage/junit.xml"),)))
    rows.append(job_row("Documentation", "render:docs-html", docs_job, "Passed", (("HTML", "build/docs/html/index.html"),)))
    return "\n".join(rows) + "\n"


def build_downloads(project, pipeline_id, snapshot_enabled):
    if not snapshot_enabled:
        return "Skipped: main snapshot publication was not enabled for this schedule.\n"
    url, status = job_evidence(project, pipeline_id, "publish:package")
    if not url:
        return "Unavailable: no packaging job evidence for this pipeline.\n"
    job = link("`publish:package`", url)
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
