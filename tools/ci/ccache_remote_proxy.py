#!/usr/bin/env python3
"""Local HTTP/1.1 -> HTTPS keep-alive proxy for Namespace's remote build cache.

ccache 4.14's prebuilt binaries support `http://` remote storage without TLS, whereas Namespace's
shared remote build cache (`nsc cache sccache setup -o json`) serves WebDAV GET/PUT over HTTPS with
a short-lived Bearer token. Running this tiny loopback proxy beside the build keeps the Bearer token
out of Docker containers and environment variables, reuses persistent TLS connections across all
compiles, and gives every Namespace node an instant shared L2 cache behind its local cache volume.

    python3 -I tools/ci/ccache_remote_proxy.py --cache-name jasperengine-ci \\
        --ready-file /tmp/ccache-proxy.json [--bind 127.0.0.1] [--port 0] [--read-only]
"""

from __future__ import annotations

import argparse
import http.client
import http.server
import json
import os
import signal
import socketserver
import subprocess
import sys
import threading
from pathlib import Path
from urllib.parse import urlparse


def fetch_nsc_config(cache_name: str, nsc_bin: str = "nsc") -> dict | None:
    """Ask `nsc cache sccache setup` for the Namespace remote cache endpoint, prefix and token."""
    try:
        r = subprocess.run(
            [nsc_bin, "cache", "sccache", "setup", "--cache_name", cache_name, "-o", "json"],
            capture_output=True, text=True, timeout=30,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if r.returncode != 0:
        return None
    try:
        data = json.loads(r.stdout)
    except ValueError:
        return None
    endpoint = (data.get("endpoint") or data.get("SCCACHE_WEBDAV_ENDPOINT") or "").strip()
    prefix = (data.get("key_prefix") or data.get("SCCACHE_WEBDAV_KEY_PREFIX") or "").strip("/")
    token = (data.get("token") or data.get("SCCACHE_WEBDAV_TOKEN") or "").strip()
    if not endpoint or not token:
        return None
    return {"endpoint": endpoint, "prefix": prefix, "token": token, "site": data.get("site", "")}


def make_handler(endpoint: str, prefix: str, token: str, read_only: bool = False):
    parsed = urlparse(endpoint)
    scheme = parsed.scheme.lower()
    host = parsed.hostname or ""
    port = parsed.port or (443 if scheme == "https" else 80)
    base_path = parsed.path.rstrip("/")
    full_prefix = "/".join(p for p in (base_path.lstrip("/"), prefix.lstrip("/")) if p)
    tls_local = threading.local()

    def get_conn() -> http.client.HTTPConnection:
        conn = getattr(tls_local, "conn", None)
        if conn is None:
            if scheme == "https":
                conn = http.client.HTTPSConnection(host, port, timeout=15)
            else:
                conn = http.client.HTTPConnection(host, port, timeout=15)
            tls_local.conn = conn
        return conn

    class ProxyHandler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, format: str, *args) -> None:
            return

        def _forward(self, method: str) -> None:
            cl = int(self.headers.get("Content-Length", "0") or 0)
            body = self.rfile.read(cl) if cl > 0 else None
            if read_only and method != "GET":
                self.send_response(403)
                self.send_header("Content-Length", "0")
                self.send_header("Connection", "keep-alive")
                self.end_headers()
                return
            rel = self.path.lstrip("/")
            upstream_path = f"/{full_prefix}/{rel}" if full_prefix else f"/{rel}"
            hdrs = {"Authorization": f"Bearer {token}", "Connection": "keep-alive"}
            if body is not None:
                hdrs["Content-Length"] = str(len(body))
            for _ in range(2):
                conn = get_conn()
                try:
                    conn.request(method, upstream_path, body=body, headers=hdrs)
                    resp = conn.getresponse()
                    data = resp.read()
                    self.send_response(resp.status)
                    self.send_header("Content-Length", str(len(data)))
                    self.send_header("Connection", "keep-alive")
                    self.end_headers()
                    if data:
                        self.wfile.write(data)
                    return
                except Exception:
                    try:
                        conn.close()
                    except Exception:
                        pass
                    tls_local.conn = None
            self.send_response(502)
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()

        def do_GET(self) -> None:
            self._forward("GET")

        def do_PUT(self) -> None:
            self._forward("PUT")

        def do_DELETE(self) -> None:
            # Namespace's WebDAV cache rejects DELETE with 405; acknowledge so ccache ignores it cleanly.
            self.send_response(204)
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "keep-alive")
            self.end_headers()

    return ProxyHandler


class ThreadedHTTPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cache-name", default="jasperengine-ci")
    ap.add_argument("--endpoint", default="", help="override upstream URL (for testing)")
    ap.add_argument("--prefix", default="", help="override key prefix (for testing)")
    ap.add_argument("--token-env", default="", help="env var holding the bearer token (for testing)")
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--read-only", action="store_true")
    ap.add_argument("--ready-file", type=Path, required=True, help="write JSON {url, pid, site} once listening")
    args = ap.parse_args(argv)

    if args.endpoint:
        cfg = {"endpoint": args.endpoint, "prefix": args.prefix,
               "token": os.environ.get(args.token_env, "test-token"), "site": "override"}
    else:
        cfg = fetch_nsc_config(args.cache_name)
        if not cfg:
            return 1

    handler = make_handler(cfg["endpoint"], cfg["prefix"], cfg["token"], read_only=args.read_only)
    server = ThreadedHTTPServer((args.bind, args.port), handler)
    actual_port = server.server_address[1]
    opts = "layout=subdirs|connect-timeout=2000|operation-timeout=15000"
    if args.read_only:
        opts += "|read-only"
    remote_url = f"http://{args.bind}:{actual_port}|{opts}"

    args.ready_file.parent.mkdir(parents=True, exist_ok=True)
    tmp = args.ready_file.with_suffix(".tmp")
    tmp.write_text(json.dumps({"url": remote_url, "port": actual_port, "pid": os.getpid(), "site": cfg.get("site", "")}))
    os.replace(tmp, args.ready_file)

    def _stop(_signum, _frame):
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGTERM, _stop)
    signal.signal(signal.SIGINT, _stop)
    try:
        server.serve_forever(poll_interval=0.2)
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
