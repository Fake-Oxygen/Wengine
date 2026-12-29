import json
import os
import re
import sys
from datetime import datetime
from itertools import count
from urllib.parse import urlencode
from urllib.request import HTTPRedirectHandler, Request, build_opener


REQUIRED_JOBS = {
    "benchmark:gcc:release",
    "build:zephyr-examples",
    "check:living-spec",
    "coverage:gcc",
    "lint:clang-tidy",
    "lint:cppcheck",
    "lint:format:full",
    "publish:pages",
    "render:docs-html",
    "sanitize:asan-ubsan",
    "sanitize:tsan",
    "secret_detection",
    "semgrep-sast",
    "smoke:cli-off",
    "smoke:gui-cli",
    "smoke:install-consumer",
    "smoke:parser-fuzz",
    "smoke:tui-off",
    "test:clang:dev",
    "test:gcc:dev",
    "test:gcc:test-opt",
    "test:no-gui-discovery",
    "test:release-publish-fixture",
}


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, *_args, **_kwargs):
        return None


class GitLab:
    def __init__(self):
        self.project_id = int(os.environ["CI_PROJECT_ID"])
        self.url = f'{os.environ["CI_API_V4_URL"]}/projects/{self.project_id}'
        self.token = os.environ["CI_JOB_TOKEN"]
        self.opener = build_opener(NoRedirect())

    def get(self, path, **query):
        request = Request(f"{self.url}/{path}?{urlencode(query)}", headers={"JOB-TOKEN": self.token})
        with self.opener.open(request, timeout=30) as response:
            return json.load(response)

    def records(self, path, **query):
        page_size = 100
        for page in count(1):
            records = self.get(path, page=page, per_page=page_size, **query)
            if not isinstance(records, list) or not all(isinstance(record, dict) for record in records):
                raise ValueError(f"Unexpected GitLab response for {path}")
            yield from records
            if len(records) < page_size:
                return


def timestamp(value):
    if not isinstance(value, str):
        raise ValueError("Invalid GitLab timestamp")
    instant = datetime.fromisoformat(value.replace("Z", "+00:00"))
    if instant.tzinfo is None:
        raise ValueError("GitLab timestamp has no timezone")
    return instant


def check_tag_evidence(branch):
    gitlab = GitLab()
    if not any(
        entry.get("name") == branch and entry.get("default") is True and entry.get("protected") is True
        for entry in gitlab.records("repository/branches", search=branch)
    ):
        raise ValueError("The default branch is not protected")

    release_created = timestamp(os.environ["CI_PIPELINE_CREATED_AT"])
    sha = os.environ["CI_COMMIT_SHA"]
    expected = {"ref": branch, "sha": sha, "source": "schedule", "status": "success"}
    for candidate in gitlab.records("pipelines", **expected):
        pipeline_id = candidate.get("id")
        if type(pipeline_id) is not int or pipeline_id <= 0:
            raise ValueError("GitLab returned an invalid pipeline ID")
        pipeline = gitlab.get(f"pipelines/{pipeline_id}")
        if not isinstance(pipeline, dict):
            raise ValueError("Unexpected GitLab pipeline response")
        if (
            pipeline.get("id") != pipeline_id
            or pipeline.get("project_id") != gitlab.project_id
            or pipeline.get("tag") is not False
            or any(pipeline.get(key) != value for key, value in expected.items())
            or not pipeline.get("finished_at")
            or timestamp(pipeline["finished_at"]) >= release_created
        ):
            continue

        jobs = {}
        for job in gitlab.records(f"pipelines/{pipeline_id}/jobs", include_retried="false"):
            name = job["name"]
            if name in jobs:
                raise ValueError(f"GitLab returned duplicate jobs for pipeline {pipeline_id}")
            jobs[name] = job
        if all(
            name in jobs and jobs[name].get("status") == "success" and jobs[name].get("allow_failure") is False
            for name in REQUIRED_JOBS
        ):
            print(f"Release evidence: full scheduled pipeline {pipeline_id} passed for {sha}.")
            return

    raise ValueError(f"No prior successful full scheduled pipeline for {sha} on {branch}")


def check_release_evidence():
    if os.environ.get("CI_COMMIT_REF_PROTECTED") != "true":
        raise ValueError("The release ref is not protected")
    source = os.environ["CI_PIPELINE_SOURCE"]
    branch = os.environ["CI_DEFAULT_BRANCH"]
    tag = os.environ.get("CI_COMMIT_TAG", "")
    if source == "push" and re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag):
        check_tag_evidence(branch)
        return
    if not tag and os.environ.get("CI_COMMIT_BRANCH") == branch:
        if source == "push" or (source == "schedule" and os.environ.get("WENGINE_CI_PUBLISH_MAIN_SNAPSHOT") == "1"):
            return
    raise ValueError("Expected a pushed version tag, default-branch push, or opted-in default-branch schedule")


if __name__ == "__main__":
    try:
        check_release_evidence()
    except (OSError, ValueError, TypeError, KeyError) as error:
        sys.exit(f"Release refused: {error}")
