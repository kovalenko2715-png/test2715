#!/usr/bin/env python3
"""Tests for tools/ci/ccache_remote_proxy.py."""

from __future__ import annotations

import http.server
import json
import os
import socketserver
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools" / "ci" / "ccache_remote_proxy.py"


class _FakeWebDAV(http.server.BaseHTTPRequestHandler):
    store: dict[str, bytes] = {}
    auth_seen: list[str] = []

    def log_message(self, *args) -> None:
        return

    def do_PUT(self) -> None:
        self.auth_seen.append(self.headers.get("Authorization", ""))
        n = int(self.headers.get("Content-Length", "0"))
        self.store[self.path] = self.rfile.read(n)
        self.send_response(201)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self) -> None:
        self.auth_seen.append(self.headers.get("Authorization", ""))
        data = self.store.get(self.path)
        if data is None:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class _Threaded(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


class CcacheRemoteProxyTest(unittest.TestCase):
    def setUp(self) -> None:
        _FakeWebDAV.store.clear()
        _FakeWebDAV.auth_seen.clear()
        self.upstream = _Threaded(("127.0.0.1", 0), _FakeWebDAV)
        self.up_port = self.upstream.server_address[1]
        threading.Thread(target=self.upstream.serve_forever, args=(0.01,), daemon=True).start()
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self) -> None:
        self.upstream.shutdown()
        self.upstream.server_close()
        self.tmp.cleanup()

    def _start_proxy(self, read_only: bool = False):
        ready = Path(self.tmp.name) / "ready.json"
        # Notify the parent at the server's event loop, after the CLI has published its file and installed its
        # signal handlers. Keep the actual CLI and sockets in a child so teardown exercises SIGTERM too.
        launch = """import runpy, socketserver, sys
serve = socketserver.BaseServer.serve_forever
def ready(server, *args, **kwargs):
    print("ready", flush=True)
    return serve(server, *args, **kwargs)
socketserver.BaseServer.serve_forever = ready
sys.argv.pop(0)
runpy.run_path(sys.argv[0], run_name="__main__")
"""
        cmd = [
            sys.executable, "-I", "-c", launch, str(SCRIPT),
            "--endpoint", f"http://127.0.0.1:{self.up_port}",
            "--prefix", "jasperengine-ci",
            "--token-env", "TEST_NSC_TOKEN",
            "--ready-file", str(ready),
        ]
        if read_only:
            cmd.append("--read-only")
        env = dict(os.environ, TEST_NSC_TOKEN="secret-bearer-123")
        proc = subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            self.assertEqual(proc.stdout.readline().strip(), "ready", f"proxy did not start (rc={proc.poll()})")
            return proc, json.loads(ready.read_text())
        except BaseException:
            proc.terminate()
            proc.communicate()
            raise

    def test_put_get_delete_and_bearer_forwarding(self) -> None:
        proc, info = self._start_proxy()
        try:
            self.assertIn("http://127.0.0.1:", info["url"])
            self.assertNotIn("secret-bearer-123", info["url"])
            base = f"http://127.0.0.1:{info['port']}"
            # PUT
            req = urllib.request.Request(f"{base}/a/b/objR", data=b"compiled-bytes", method="PUT")
            with urllib.request.urlopen(req, timeout=5) as r:
                self.assertEqual(r.status, 201)
            # GET
            with urllib.request.urlopen(f"{base}/a/b/objR", timeout=5) as r:
                self.assertEqual(r.status, 200)
                self.assertEqual(r.read(), b"compiled-bytes")
            # DELETE is acknowledged 204
            req_d = urllib.request.Request(f"{base}/a/b/objR", method="DELETE")
            with urllib.request.urlopen(req_d, timeout=5) as r:
                self.assertEqual(r.status, 204)
            # Upstream received prefix + Authorization header
            self.assertIn("/jasperengine-ci/a/b/objR", _FakeWebDAV.store)
            self.assertTrue(all(h == "Bearer secret-bearer-123" for h in _FakeWebDAV.auth_seen))
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            proc.stdout.close()
            proc.stderr.close()

    def test_read_only_blocks_puts(self) -> None:
        proc, info = self._start_proxy(read_only=True)
        try:
            self.assertIn("|read-only", info["url"])
            base = f"http://127.0.0.1:{info['port']}"
            req = urllib.request.Request(f"{base}/a/b/objR", data=b"x", method="PUT")
            with self.assertRaises(urllib.error.HTTPError) as ctx:
                urllib.request.urlopen(req, timeout=5)
            self.assertEqual(ctx.exception.code, 403)
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            proc.stdout.close()
            proc.stderr.close()


if __name__ == "__main__":
    unittest.main()
