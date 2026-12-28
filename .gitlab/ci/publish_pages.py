import csv
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from urllib.parse import urlencode
from urllib.request import Request, urlopen


def check_deployment_order():
    query = urlencode({
        "environment": os.environ["CI_ENVIRONMENT_NAME"],
        "status": "success",
        "order_by": "finished_at",
        "sort": "desc",
        "per_page": 1,
    })
    api = os.environ["CI_API_V4_URL"]
    project = os.environ["CI_PROJECT_ID"]
    request = Request(f"{api}/projects/{project}/deployments?{query}", headers={"JOB-TOKEN": os.environ["CI_JOB_TOKEN"]})
    with urlopen(request, timeout=30) as response:
        deployments = json.load(response)
    if not isinstance(deployments, list):
        raise ValueError("Unexpected response from the GitLab Deployments API")
    if deployments:
        deployed_pipeline = deployments[0]["deployable"]["pipeline"]["id"]
        if int(deployed_pipeline) > int(os.environ["CI_PIPELINE_ID"]):
            raise ValueError(f"Pipeline {deployed_pipeline} has already published a newer hub")


def link(label, url):
    return f"[{label}]({url})"


def artifact_link(label, job_url, path):
    return link(label, f"{job_url}/artifacts/file/{path}")


def job_url(path):
    return f'{os.environ["CI_PROJECT_URL"]}/-/jobs/{int(path.read_text())}'


def benchmark_table(source, destination, url_prefix=""):
    reports = sorted(source.glob("*.csv"))
    if not reports:
        raise ValueError(f"No benchmark CSVs in {source}")
    destination.mkdir(parents=True, exist_ok=True)
    rows = ["| Benchmark CSV | Measurement |", "| --- | ---: |"]
    for report in reports:
        shutil.copyfile(report, destination / report.name)
        report_link = link(report.stem, f"{url_prefix}{report.name}")
        with report.open(encoding="utf-8", newline="") as stream:
            samples = csv.DictReader(stream)
            timings = [f'{sample["value"]} {sample["unit"]}' for sample in samples]
        if not timings:
            raise ValueError(f"No measurements in {report}")
        for timing in timings:
            rows.append(f"| {report_link} | {timing} |")
    return "\n".join(rows) + "\n"


def assemble_site(workspace):
    source_dir = workspace / "source"
    shutil.copytree(Path(__file__).resolve().parents[2] / "docs/hub", source_dir)
    static_dir = source_dir / "_static"
    static_dir.mkdir(exist_ok=True)
    shutil.copyfile(os.environ["WORKSHOP_DOCS_BOOTSTRAP_CSS"], static_dir / "bootstrap-utilities.min.css")
    site = workspace / "public"
    docs = Path("build/docs")
    coverage = Path("out/ci-coverage")
    bench = Path("out/ci-bench")
    for source, target in [(docs / "html", "docs"), (coverage / "html", "coverage")]:
        if (source / "index.html").stat().st_size == 0:
            raise ValueError(f"Empty report: {source / 'index.html'}")
        shutil.copytree(source, site / target)

    docs_job = job_url(docs / "job-id.txt")
    coverage_job = job_url(coverage / "job-id.txt")
    bench_job = job_url(bench / "job-id.txt")
    commit = os.environ["CI_COMMIT_SHA"]
    project = os.environ["CI_PROJECT_URL"]
    commit_link = link(commit, f"{project}/-/commit/{commit}")
    pipeline_link = link(f'Pipeline #{os.environ["CI_PIPELINE_IID"]}', os.environ["CI_PIPELINE_URL"])
    source = os.environ["CI_PIPELINE_SOURCE"]
    (source_dir / "release.inc").write_text(f"{pipeline_link} · {source} · Commit {commit_link}\n", encoding="utf-8")

    evidence = [
        ("Docs", docs_job, [artifact_link("HTML artifact", docs_job, "build/docs/html/index.html")]),
        ("Coverage", coverage_job, [artifact_link("HTML artifact", coverage_job, "out/ci-coverage/html/index.html")]),
        ("Benchmarks", bench_job, [
            link("CSV artifacts", f"{bench_job}/artifacts/browse/out/ci-bench/"),
            artifact_link("Configure log", bench_job, "ci-bench-configure.log"),
            artifact_link("Build log", bench_job, "ci-bench-build.log"),
        ]),
    ]
    job_links = "\n".join(f"- {link(name + ' job', url)} · {' · '.join(artifacts)}" for name, url, artifacts in evidence)
    (source_dir / "evidence.inc").write_text(job_links + "\n", encoding="utf-8")

    benchmarks = site / "benchmarks"
    timing_tables = "## Smoke timings\n\n" + benchmark_table(bench, benchmarks)
    if source == "schedule":
        baseline = benchmark_table(bench / "baseline", benchmarks / "baseline", "baseline/")
        timing_tables += "\n## Nightly baseline\n\n" + baseline
    (source_dir / "timings.inc").write_text(timing_tables, encoding="utf-8")
    subprocess.run(
        ["sphinx-build", "-W", "-b", "dirhtml", "-d", workspace / "doctrees", source_dir, site],
        check=True,
    )
    site.rename("public")


if __name__ == "__main__":
    try:
        check_deployment_order()
        with TemporaryDirectory(dir=".") as workspace:
            assemble_site(Path(workspace))
    except (OSError, ValueError, TypeError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(f"Pages publication refused: {error}")
