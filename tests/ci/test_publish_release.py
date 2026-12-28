import base64
import os
import platform
import shutil
import subprocess
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Thread


TOKEN = "fixture-job-token"
BASIC_AUTH = "Basic " + base64.b64encode(f"gitlab-ci-token:{TOKEN}".encode()).decode()
REGISTRY = "/api/v4/projects/42/packages/generic/PhysicsSimApp"
CI_SCRIPTS = Path(__file__).resolve().parents[2] / ".gitlab" / "ci"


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

    def publish(self, *, succeeds=True):
        env = {
            **os.environ,
            "CI_API_V4_URL": f"http://127.0.0.1:{self.registry.server_port}/api/v4",
            "CI_PROJECT_ID": "42",
            "CI_JOB_TOKEN": TOKEN,
            "NO_PROXY": "127.0.0.1,localhost",
            "no_proxy": "127.0.0.1,localhost",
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
        self.registry.requests.clear()
        self.publish()
        self.assertEqual(self.registry.requests, [("GET", self.archive), ("GET", self.checksum)])

    def test_default_branch_version(self):
        self.archive, self.checksum = self.package_paths("1.2.3-main.7")
        self.create_archive(tag="")
        self.publish()
        self.assert_valid_pair()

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
