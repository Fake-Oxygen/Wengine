import base64
import json
import os
import platform
import shutil
import subprocess
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Thread
from urllib.parse import parse_qs, urlsplit


TOKEN = "fixture-job-token"
BASIC_AUTH = "Basic " + base64.b64encode(f"gitlab-ci-token:{TOKEN}".encode()).decode()
PROJECT = "/api/v4/projects/42"
REGISTRY = f"{PROJECT}/packages/generic/PhysicsSimApp"
CI_SCRIPTS = Path(__file__).resolve().parents[2] / ".gitlab" / "ci"
SHA = "a" * 40
EVIDENCE_JOBS = (
    "benchmark:gcc:release", "build:zephyr-examples", "check:living-spec", "coverage:gcc", "lint:clang-tidy",
    "lint:cppcheck", "lint:format:full", "publish:pages", "render:docs-html", "sanitize:asan-ubsan",
    "sanitize:tsan", "secret_detection", "semgrep-sast", "smoke:cli-off", "smoke:gui-cli", "smoke:install-consumer",
    "smoke:parser-fuzz", "smoke:tui-off", "test:clang:dev", "test:gcc:dev", "test:gcc:test-opt",
    "test:no-gui-discovery", "test:release-publish-fixture",
)


class RegistryHandler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def reply(self, status, body=b"", location=None):
        self.send_response(status)
        if location:
            self.send_header("Location", location)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        registry = self.server
        url = urlsplit(self.path)
        if url.path.startswith((f"{PROJECT}/repository/", f"{PROJECT}/pipelines")):
            query = parse_qs(url.query)
            registry.evidence_requests.append((url.path, query))
            if self.headers.get("JOB-TOKEN") != TOKEN or self.headers.get("Authorization"):
                return self.reply(401)
            return self.evidence(url.path, query)
        registry.requests.append(("GET", self.path))
        if self.path.startswith("/objects/"):
            if self.headers.get("Authorization") or self.headers.get("JOB-TOKEN"):
                return self.reply(403)
            path = self.path.removeprefix("/objects")
        else:
            if self.headers.get("Authorization") != BASIC_AUTH:
                return self.reply(401)
            path = self.path
            if path in registry.read_errors:
                return self.reply(registry.read_errors[path], TOKEN.encode())
            if path in registry.redirects:
                return self.reply(302, location=f"http://localhost:{registry.server_port}/objects{path}")
        if path not in registry.files:
            return self.reply(404)
        self.reply(200, registry.files[path])

    def evidence(self, path, query):
        response = self.server.evidence.get(path)
        if isinstance(response, int):
            return self.reply(response, TOKEN.encode(), location="/unexpected" if response == 302 else None)
        if response is None:
            return self.reply(404)
        if isinstance(response, list):
            start = (int(query["page"][0]) - 1) * int(query["per_page"][0])
            response = response[start:start + int(query["per_page"][0])]
        self.reply(200, json.dumps(response).encode())

    def do_PUT(self):
        registry = self.server
        registry.requests.append(("PUT", self.path))
        data = self.rfile.read(int(self.headers["Content-Length"]))
        if self.headers.get("JOB-TOKEN") != TOKEN:
            return self.reply(401)
        if self.path in registry.files:
            return self.reply(409)
        if registry.failed_put == self.path:
            return self.reply(503, TOKEN.encode())
        registry.files[self.path] = b"corrupted" if self.path == registry.corrupt_put else data
        if registry.committed_put_error == self.path:
            return self.reply(503, TOKEN.encode())
        self.reply(201)


class PublishReleaseTest(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        install_bin = self.root / "out/install/bin"
        install_bin.mkdir(parents=True)
        app = install_bin / "PhysicsSimApp"
        app.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        app.chmod(0o755)
        (self.root / "out/install-version.txt").write_text("1.2.3\n", encoding="utf-8")
        self.run_command("git", "init", "-q")
        self.run_command(
            "git", "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
            "-c", "commit.gpgsign=false", "commit", "--allow-empty", "-qm", "Fixture",
        )
        self.create_archive()

        self.registry = HTTPServer(("127.0.0.1", 0), RegistryHandler)
        self.registry.requests = []
        self.registry.files = {}
        self.registry.evidence_requests = []
        self.registry.evidence = {
            f"{PROJECT}/repository/branches": [{"name": "main", "default": True, "protected": True}],
            f"{PROJECT}/pipelines": [{"id": 40}],
            f"{PROJECT}/pipelines/40": {
                "id": 40, "project_id": 42, "ref": "main", "sha": SHA, "source": "schedule",
                "status": "success", "tag": False, "finished_at": "2026-12-29T04:00:00Z",
            },
            f"{PROJECT}/pipelines/40/jobs": [
                {"name": name, "status": "success", "allow_failure": False} for name in EVIDENCE_JOBS
            ],
        }
        self.registry.read_errors = {}
        self.registry.redirects = set()
        self.registry.failed_put = None
        self.registry.corrupt_put = None
        self.registry.committed_put_error = None
        self.addCleanup(self.registry.server_close)
        thread = Thread(target=self.registry.serve_forever, kwargs={"poll_interval": 0.01})
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(self.registry.shutdown)
        self.archive, self.checksum = self.package_paths("1.2.3")

    def run_command(self, *args):
        return subprocess.run(args, cwd=self.root, capture_output=True, text=True, check=True, timeout=10)

    def package_paths(self, version):
        name = f"PhysicsSimApp-{version}-{platform.system().lower()}-{platform.machine()}.tar.gz"
        archive = f"{REGISTRY}/{version}/{name}"
        return archive, f"{archive}.sha256"

    def create_archive(self, tag="v1.2.3", *, succeeds=True):
        env = {**os.environ, "CI_COMMIT_SHA": "HEAD", "CI_COMMIT_TAG": tag, "CI_PIPELINE_IID": "7"}
        result = subprocess.run(
            ["bash", CI_SCRIPTS / "create_release_archive.sh"],
            cwd=self.root, env=env, capture_output=True, text=True, timeout=10,
        )
        if succeeds:
            self.assertEqual(result.returncode, 0, result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stderr)
        return result.stderr

    def publish(self, *, succeeds=True, **variables):
        env = {
            **os.environ,
            "CI_API_V4_URL": f"http://127.0.0.1:{self.registry.server_port}/api/v4",
            "CI_PROJECT_ID": "42",
            "CI_JOB_TOKEN": TOKEN,
            "CI_PIPELINE_SOURCE": "push",
            "CI_PIPELINE_CREATED_AT": "2026-12-29T04:05:00Z",
            "CI_DEFAULT_BRANCH": "main",
            "CI_COMMIT_BRANCH": "",
            "CI_COMMIT_REF_PROTECTED": "true",
            "CI_COMMIT_SHA": SHA,
            "CI_COMMIT_TAG": "v1.2.3",
            "WENGINE_CI_PUBLISH_MAIN_SNAPSHOT": "0",
            "NO_PROXY": "127.0.0.1,localhost",
            "no_proxy": "127.0.0.1,localhost",
            **variables,
        }
        result = subprocess.run(
            ["bash", "-x", CI_SCRIPTS / "publish_release.sh"],
            cwd=self.root, env=env, capture_output=True, text=True, timeout=10,
        )
        log = result.stdout + result.stderr
        self.assertNotIn(TOKEN, log)
        self.assertNotIn(BASIC_AUTH, log)
        if succeeds:
            self.assertEqual(result.returncode, 0, log)
        else:
            self.assertNotEqual(result.returncode, 0, log)
            self.assertNotIn("Verified ", log)
        return log

    def uploads(self):
        return [path for method, path in self.registry.requests if method == "PUT"]

    def assert_valid_pair(self):
        self.assertEqual(set(self.registry.files), {self.archive, self.checksum})
        download = self.root / "download"
        download.mkdir()
        for path, data in self.registry.files.items():
            self.assertEqual(data, (self.root / "out/release" / Path(path).name).read_bytes())
            (download / Path(path).name).write_bytes(data)
        subprocess.run(["sha256sum", "-c", Path(self.checksum).name], cwd=download, check=True, capture_output=True)

    def test_clean_publish_and_identical_rerun(self):
        shutil.rmtree(self.root / "out/install")
        self.publish()
        self.assertEqual(self.registry.requests, [
            ("GET", self.archive), ("GET", self.checksum),
            ("PUT", self.archive), ("PUT", self.checksum),
            ("GET", self.archive), ("GET", self.checksum),
        ])
        self.assert_valid_pair()
        self.assertIn((f"{PROJECT}/pipelines", {
            "page": ["1"], "per_page": ["100"], "source": ["schedule"], "ref": ["main"],
            "status": ["success"], "sha": [SHA],
        }), self.registry.evidence_requests)
        self.assertIn((f"{PROJECT}/pipelines/40/jobs", {
            "page": ["1"], "per_page": ["100"], "include_retried": ["false"],
        }), self.registry.evidence_requests)
        self.registry.requests.clear()
        self.publish()
        self.assertEqual(self.registry.requests, [("GET", self.archive), ("GET", self.checksum)])

    def test_opted_in_default_schedule_version(self):
        self.archive, self.checksum = self.package_paths("1.2.3-main.7")
        self.create_archive(tag="")
        schedule = {"CI_PIPELINE_SOURCE": "schedule", "CI_COMMIT_BRANCH": "main", "CI_COMMIT_TAG": ""}
        self.publish(succeeds=False, **schedule)
        self.assertEqual(self.registry.requests, [])
        self.publish(**schedule, WENGINE_CI_PUBLISH_MAIN_SNAPSHOT="1")
        self.assertEqual(self.registry.evidence_requests, [])
        self.assert_valid_pair()

    def test_default_branch_push_publishes_snapshot_without_opt_in(self):
        self.archive, self.checksum = self.package_paths("1.2.3-main.7")
        self.create_archive(tag="")
        self.publish(CI_COMMIT_TAG="", CI_COMMIT_BRANCH="main")
        self.assertEqual(self.registry.evidence_requests, [])
        self.assert_valid_pair()

    def test_denied_release_sources_and_refs(self):
        for variables in (
            {"CI_COMMIT_REF_PROTECTED": "false"},
            {"CI_PIPELINE_SOURCE": "schedule", "WENGINE_CI_PUBLISH_MAIN_SNAPSHOT": "1"},
            {"CI_PIPELINE_SOURCE": "merge_request_event"},
            {"CI_PIPELINE_SOURCE": "web"},
            {"CI_COMMIT_TAG": "", "CI_COMMIT_BRANCH": "main", "CI_COMMIT_REF_PROTECTED": "false"},
            {"CI_COMMIT_TAG": "", "CI_COMMIT_BRANCH": "feature", "WENGINE_CI_PUBLISH_MAIN_SNAPSHOT": "1"},
            {"CI_PIPELINE_SOURCE": "schedule", "CI_COMMIT_TAG": "", "CI_COMMIT_BRANCH": "feature",
             "WENGINE_CI_PUBLISH_MAIN_SNAPSHOT": "1"},
        ):
            with self.subTest(variables=variables):
                self.assertIn("Release refused", self.publish(succeeds=False, **variables))
                self.assertEqual(self.registry.requests, [])
                self.assertEqual(self.registry.evidence_requests, [])

    def test_invalid_prior_pipeline_prevents_upload(self):
        pipeline = self.registry.evidence[f"{PROJECT}/pipelines/40"]
        for field, value in (
            ("sha", "b" * 40), ("source", "push"), ("source", "merge_request_event"), ("ref", "feature"),
            ("project_id", 43), ("tag", True), ("status", "failed"), ("finished_at", None),
            ("finished_at", "2026-12-29T04:06:00Z"),
        ):
            with self.subTest(field=field, value=value):
                self.registry.evidence[f"{PROJECT}/pipelines/40"] = {**pipeline, field: value}
                self.assertIn("No prior successful full scheduled pipeline", self.publish(succeeds=False))
                self.assertEqual(self.registry.requests, [])

    def test_missing_failed_skipped_or_advisory_required_job_prevents_upload(self):
        jobs = self.registry.evidence[f"{PROJECT}/pipelines/40/jobs"]
        for replacement in (None, {"status": "failed"}, {"status": "skipped"}, {"allow_failure": True}):
            with self.subTest(replacement=replacement):
                self.registry.evidence[f"{PROJECT}/pipelines/40/jobs"] = jobs[:-1]
                if replacement is not None:
                    self.registry.evidence[f"{PROJECT}/pipelines/40/jobs"].append({**jobs[-1], **replacement})
                self.assertIn("No prior successful full scheduled pipeline", self.publish(succeeds=False))
                self.assertEqual(self.registry.requests, [])

    def test_missing_unprotected_or_inaccessible_evidence_prevents_upload(self):
        for path, response, error in (
            ("repository/branches", [{"name": "main", "default": True, "protected": False}], "not protected"),
            ("pipelines", [], "No prior successful full scheduled pipeline"),
            ("pipelines", 302, "HTTP Error 302"),
            ("pipelines", 403, "HTTP Error 403"),
            ("pipelines/40/jobs", 500, "HTTP Error 500"),
            ("pipelines/40/jobs", {"message": "Unauthorized"}, "Unexpected GitLab response"),
        ):
            with self.subTest(path=path, response=response):
                endpoint = f"{PROJECT}/{path}"
                original = self.registry.evidence[endpoint]
                self.registry.evidence[endpoint] = response
                self.assertIn(error, self.publish(succeeds=False))
                self.assertEqual(self.registry.requests, [])
                self.registry.evidence[endpoint] = original

    def test_accepts_paginated_evidence_and_advisory_failures(self):
        endpoint = f"{PROJECT}/pipelines/40/jobs"
        self.registry.evidence[endpoint] = [
            {"name": f"advisory:{index}", "status": "failed", "allow_failure": True} for index in range(100)
        ] + self.registry.evidence[endpoint]
        self.publish()
        self.assert_valid_pair()

    def test_rechecks_evidence_on_publish_retry(self):
        self.publish()
        self.registry.requests.clear()
        self.registry.evidence[f"{PROJECT}/pipelines"] = []
        self.publish(succeeds=False)
        self.assertEqual(self.registry.requests, [])

    def test_retry_after_second_file_fails(self):
        self.registry.failed_put = self.checksum
        self.assertIn("HTTP 503", self.publish(succeeds=False))
        self.assertEqual(self.uploads(), [self.archive, self.checksum])
        self.assertEqual(set(self.registry.files), {self.archive})
        self.registry.failed_put = None
        self.registry.requests.clear()
        self.publish()
        self.assertEqual(self.uploads(), [self.checksum])
        self.assert_valid_pair()

    def test_retry_after_upload_commits_but_reports_failure(self):
        self.registry.committed_put_error = self.checksum
        self.assertIn("HTTP 503", self.publish(succeeds=False))
        self.assertEqual(self.uploads(), [self.archive, self.checksum])
        self.assert_valid_pair()
        self.registry.requests.clear()
        self.publish()
        self.assertEqual(self.uploads(), [])

    def test_conflicting_existing_file_prevents_all_uploads(self):
        for path in (self.archive, self.checksum):
            with self.subTest(path=path):
                self.registry.files = {path: b"conflicting content"}
                self.assertIn("content conflicts", self.publish(succeeds=False))
                self.assertEqual(self.uploads(), [])
                self.assertEqual(self.registry.files, {path: b"conflicting content"})

    def test_access_error_is_not_a_missing_file(self):
        for status in (401, 403, 500):
            with self.subTest(status=status):
                self.registry.read_errors[self.checksum] = status
                self.assertIn(f"HTTP {status}", self.publish(succeeds=False))
                self.assertEqual(self.uploads(), [])

    def test_wrong_tag_never_contacts_registry(self):
        self.assertIn("does not match CMake version", self.create_archive(tag="v1.2.4", succeeds=False))
        self.assertEqual(self.registry.requests, [])

    def test_corrupted_archive_never_contacts_registry(self):
        (self.root / "out/release" / Path(self.archive).name).write_bytes(b"corrupted")
        self.assertIn("Release checksum verification failed", self.publish(succeeds=False))
        self.assertEqual(self.registry.requests, [])

    def test_rejects_corrupted_upload(self):
        self.registry.corrupt_put = self.checksum
        self.assertIn("content conflicts", self.publish(succeeds=False))
        self.assertEqual(self.uploads(), [self.archive, self.checksum])

    def test_redirect_download_omits_job_credentials(self):
        self.publish()
        self.registry.requests.clear()
        self.registry.redirects.add(self.archive)
        self.publish()
        self.assertIn(("GET", f"/objects{self.archive}"), self.registry.requests)
        self.assertEqual(self.uploads(), [])

    def test_redirected_404_does_not_trigger_upload(self):
        self.registry.redirects.add(self.archive)
        self.assertIn("HTTP 404", self.publish(succeeds=False))
        self.assertEqual(self.uploads(), [])


if __name__ == "__main__":
    unittest.main()
