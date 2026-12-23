"""A source archive gets another attempt after a temporary error. Each test runs a real configure with `cmake`."""

import hashlib
import io
import os
import socket
import subprocess
import tarfile
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

DEPENDENCIES = Path(__file__).resolve().parents[3] / "cmake/Dependencies.cmake"
PROJECT = """cmake_minimum_required(VERSION 3.20...4.2)
project(download NONE)
set(CALIPER_DEPENDENCIES_DECLARATIONS_ONLY ON)
include("{dependencies}")
caliper_declare_archive(sample URL "{url}" URL_HASH SHA256={digest})
FetchContent_MakeAvailable(sample)
file(READ "${{sample_SOURCE_DIR}}/marker.txt" marker)
message(STATUS "marker is ${{marker}}")
"""


def archive():
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode="w:gz") as tar:
        for name, text in (("sample/marker.txt", b"unpacked"), ("sample/other.txt", b"")):
            entry = tarfile.TarInfo(name)
            entry.size = len(text)
            tar.addfile(entry, io.BytesIO(text))
    return data.getvalue()


class DownloadTest(unittest.TestCase):
    def configure(self, *answers, body=None):
        """Configure a project whose archive server gives these (status, headers) answers in order."""
        good = archive()
        remaining = list(answers)

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                status, headers = remaining.pop(0)
                content = (body or good) if status == 200 else b"error page"
                self.send_response(status)
                for name, value in headers.items():
                    self.send_header(name, value)
                self.send_header("Content-Length", str(len(content)))
                self.end_headers()
                self.wfile.write(content)

            def log_message(self, *_):
                pass

        with tempfile.TemporaryDirectory() as folder, HTTPServer(("127.0.0.1", 0), Handler) as server:
            thread = threading.Thread(target=server.serve_forever)
            thread.start()
            try:
                root = Path(folder)
                (root / "CMakeLists.txt").write_text(PROJECT.format(
                    dependencies=DEPENDENCIES.as_posix(), digest=hashlib.sha256(good).hexdigest(),
                    url=f"http://127.0.0.1:{server.server_port}/sample.tar.gz"))
                result = subprocess.run(
                    ["cmake", "-S", root, "-B", root / "build"], text=True, stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    env={**os.environ, "CALIPER_SOURCE_CACHE_DIR": (root / "sources").as_posix()})
                kept = [path.name for path in (root / "sources").iterdir()]
            finally:
                server.shutdown()
                thread.join()
        return result, len(answers) - len(remaining), kept

    def test_temporary_error_gets_another_attempt(self):
        result, requests, kept = self.configure((504, {}), (200, {}))
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("marker is unpacked", result.stdout)
        self.assertIn("HTTP status 504. New attempt in 1 s", result.stdout)
        self.assertEqual((requests, len(kept)), (2, 1))

    def test_connection_error_gets_another_attempt(self):
        # The local port of an open connection has an owner that does not listen, so it refuses a connection.
        with (socket.create_server(("127.0.0.1", 0)) as listener,
              socket.create_connection(listener.getsockname()) as client):
            refused = f"http://127.0.0.1:{client.getsockname()[1]}/"
            result, requests, _ = self.configure((302, {"Location": refused}), (200, {}))
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertRegex(result.stdout, "connect to server.* New attempt in 1 s")
        self.assertEqual(requests, 2)

    def test_retry_after_replaces_the_wait(self):
        result, requests, _ = self.configure((503, {"Retry-After": "0"}), (200, {}))
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("HTTP status 503. New attempt in 0 s", result.stdout)
        self.assertEqual(requests, 2)

    def test_third_temporary_error_fails(self):
        result, requests, kept = self.configure(*[(502, {})] * 3)
        self.assertNotEqual(result.returncode, 0)
        self.assertRegex(result.stdout, r"New attempt in 1 s\n(.*\n)*.*New attempt in 2 s\n")
        self.assertIn("HTTP status 502", result.stdout)
        self.assertEqual((requests, kept), (3, []))

    def test_permanent_error_gets_no_other_attempt(self):
        result, requests, kept = self.configure((404, {}))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("HTTP status 404", result.stdout)
        self.assertEqual((requests, kept), (1, []))

    def test_wrong_hash_fails_and_keeps_no_file(self):
        result, requests, kept = self.configure((200, {}), body=b"another file")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("wrong hash", result.stdout)
        self.assertEqual((requests, kept), (1, []))


if __name__ == "__main__":
    unittest.main()
