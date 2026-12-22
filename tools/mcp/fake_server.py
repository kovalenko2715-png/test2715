"""A fake JasperEngine editor MCP server, for validating the harness without the real editor.

Speaks the same command line as the editor:

    fake_server.py mcp [--project <dir|project.yaml>] [--create <dir> [--name N]] [--headless]
                       [--http-port N] [--broken]

stdio by default; with --http-port it serves Streamable HTTP on 127.0.0.1:N/mcp instead, and
with --broken as well an HTTP server whose answers are not JSON-RPC (client error handling).
With --headless and no DISPLAY it spawns `Xvfb -displayfd` like the editor and kills it at exit.
Writes chatter to stderr (never stdout), and a few tools mimic the editor's:
editor_status, create_entity, find_entities, undo/redo, batch, screenshot, read_console.
"""

from __future__ import annotations

import argparse
import atexit
import base64
import contextlib
import ctypes
import os
import signal
import struct
import subprocess
import sys
import threading
import zlib
from pathlib import Path

from mcp import types
from mcp.server.mcpserver import MCPServer
from mcp.server.mcpserver.exceptions import ToolError

# the protocol's stdout in stdio mode (go_away close_stdout)
PROTO_FD: int | None = None
TYPES = ("object", "empty", "box", "sphere", "plane", "sprite", "camera", "text")
INSTRUCTIONS = "Fake JasperEngine editor. Inspect, edit with tools, save, play, screenshot, read the console, fix."


def log(msg: str) -> None:
    print(f"[fake-editor] {msg}", file=sys.stderr, flush=True)


def tiny_png(w: int = 4, h: int = 3, rgb=(200, 40, 40)) -> bytes:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def die_with_parent() -> None:
    """Linux: the child gets SIGTERM when this process dies, even by SIGKILL."""
    with contextlib.suppress(Exception):
        ctypes.CDLL("libc.so.6", use_errno=True).prctl(1, signal.SIGTERM)  # PR_SET_PDEATHSIG


def start_xvfb() -> str | None:
    r, w = os.pipe()
    proc = subprocess.Popen(["Xvfb", "-displayfd", str(w), "-screen", "0", "1600x900x24", "-nolisten", "tcp"],
                            pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                            preexec_fn=die_with_parent)
    os.close(w)
    data = b""
    with os.fdopen(r, "rb") as f:
        while not data.endswith(b"\n"):
            b = f.read(1)
            if not b:
                break
            data += b
    if not data.strip():
        proc.kill()
        return None
    def stop(*_):
        if proc.poll() is None:
            proc.terminate()
            proc.wait()

    atexit.register(stop)
    for sig in (signal.SIGTERM, signal.SIGHUP):  # atexit does not run on a signal
        signal.signal(sig, lambda *_: (stop(), os._exit(0)))
    return ":" + data.decode().strip()


class State:
    def __init__(self):
        self.next_id = 100
        self.entities: dict[int, dict] = {1: {"id": 1, "name": "Main Camera", "type": "camera", "position": [0, 0, 0]}}
        self.undo: list[list[int]] = []
        self.redo: list[list[dict]] = []
        self.console: list[dict] = [{"id": 1, "type": "info", "message": "Fake editor started"}]

    def say(self, kind: str, message: str) -> None:
        self.console.append({"id": len(self.console) + 1, "type": kind, "message": message})


def build(args: argparse.Namespace) -> MCPServer:
    st = State()
    server = MCPServer("jasperengine-editor-fake", instructions=INSTRUCTIONS, version="0.0-fake")

    def project_dir() -> str | None:
        p = args.project or args.create
        return str(Path(p).resolve()) if p else None

    @server.tool(description="Editor state: project, cwd, HOME, DISPLAY, settings.yaml, play mode.")
    def editor_status() -> dict:
        settings = Path("settings.yaml")
        return {
            "pid": os.getpid(),
            "project": project_dir(), "cwd": os.getcwd(), "home": os.environ.get("HOME"),
            "display": os.environ.get("DISPLAY"), "libgl_software": os.environ.get("LIBGL_ALWAYS_SOFTWARE"),
            "settings_yaml": settings.read_text() if settings.exists() else None,
            "playing": False, "argv": sys.argv[1:],
        }

    @server.tool(description="Create a GameObject.")
    def create_entity(name: str, type: str = "object", parent_id: int | None = None,
                      position: dict | list | None = None, scene_id: int | None = None) -> dict:
        if type not in TYPES:
            raise ToolError(f"Unsupported GameObject type {type!r}. Valid types: {', '.join(TYPES)}")
        if parent_id is not None and parent_id not in st.entities:
            raise ToolError(f"Parent GameObject {parent_id} not found. Valid ids: {sorted(st.entities)}")
        eid = st.next_id
        st.next_id += 1
        st.entities[eid] = {"id": eid, "name": name, "type": type, "parent": parent_id, "position": position}
        st.undo.append([eid])
        st.redo.clear()
        print(f"stdout noise from create_entity {name}", flush=True)  # must not reach the protocol: see main()
        st.say("info", f"Created {name}")
        return {"scene_id": scene_id or 1, "entity_id": eid, "path": name}

    @server.tool(description="List GameObjects of a scene.")
    def find_entities(scene_id: int | None = None, limit: int = 1000, name: str | None = None) -> dict:
        found = [e for e in st.entities.values() if name is None or e["name"] == name]
        return {"scene_id": scene_id or 1, "entities": found[:limit]}

    @server.tool(description="Undo the last editor command.")
    def undo(scope: str = "scene", scene_id: int | None = None) -> str:
        if not st.undo:
            raise ToolError("Nothing to undo in scene history.")
        ids = st.undo.pop()
        st.redo.append([st.entities.pop(eid) for eid in ids])
        return "Undid last scene command."

    @server.tool(description="Redo the last undone editor command.")
    def redo(scope: str = "scene", scene_id: int | None = None) -> str:
        if not st.redo:
            raise ToolError("Nothing to redo in scene history.")
        ents = st.redo.pop()
        for ent in ents:
            st.entities[ent["id"]] = ent
        st.undo.append([ent["id"] for ent in ents])
        return "Redid last scene command."

    @server.tool(description="Run several tool calls in one round trip: calls=[{tool, arguments}].")
    def batch(calls: list[dict], undo_group: bool = False, stop_on_error: bool = True) -> types.CallToolResult:
        impl = {"create_entity": create_entity, "find_entities": find_entities, "undo": undo,
                "editor_status": editor_status}
        results = []
        depth = len(st.undo)
        for c in calls:
            fn = impl.get(c.get("tool"))
            try:
                if not fn:
                    raise ToolError(f"unknown tool {c.get('tool')}")
                results.append({"tool": c["tool"], "ok": True, "result": fn(**(c.get("arguments") or {}))})
            except Exception as e:  # noqa: BLE001
                results.append({"tool": c.get("tool"), "ok": False, "error": str(e)})
                if stop_on_error:
                    break
        if undo_group and len(st.undo) > depth + 1:  # merge this batch's edits into one undo step
            merged = [eid for step in st.undo[depth:] for eid in step]
            del st.undo[depth:]
            st.undo.append(merged)
        # as the editor's (#578): a failed call makes the batch an error result that keeps its results
        failed = sum(1 for r in results if not r["ok"])
        data = {"results": results, "succeeded": len(results) - failed, "failed": failed,
                "stopped_early": bool(failed and stop_on_error and len(results) < len(calls))}
        text = f"batch: {len(results) - failed} ok, {failed} failed."
        return types.CallToolResult(is_error=failed > 0, content=[types.TextContent(type="text", text=text)],
                                    structured_content=data)

    @server.tool(description="Screenshot the Scene or Game view as a PNG image.")
    def screenshot(view: str = "game", width: int | None = None, height: int | None = None) -> types.CallToolResult:
        if view not in ("game", "scene"):
            return types.CallToolResult(is_error=True, content=[types.TextContent(
                type="text", text=f"Unknown view {view!r}; use game or scene.")])
        png = tiny_png()
        return types.CallToolResult(content=[
            types.ImageContent(type="image", data=base64.b64encode(png).decode(), mime_type="image/png"),
            types.TextContent(type="text", text=f"{view} view, 4x3"),
        ])

    @server.tool(description="Console entries after cursor `since` (an entry id).")
    def read_console(since: int | None = None, limit: int = 200) -> dict:
        items = [e for e in st.console if since is None or e["id"] > since][:limit]
        return {"entries": items, "next_cursor": items[-1]["id"] if items else since}

    @server.tool(description="Harness self-test: lose the connection mid-call. how: exit (code 3), signal "
                             "(SIGKILL), crash (a crash line, then SIGSEGV), close_stdout (keep running), hang.")
    def go_away(how: str) -> str:
        with open("editor.log", "a") as editor_log:
            editor_log.write(f"fake editor log: going away ({how})\n")
        log(f"going away: {how}")
        if how == "exit":
            os._exit(3)
        if how == "signal":
            os.kill(os.getpid(), signal.SIGKILL)
        if how == "crash":
            # where the engine's handler writes its report: <working directory>/reports/<session>/
            folder = Path("reports") / f"fake-{os.getpid()}"
            folder.mkdir(parents=True, exist_ok=True)
            (folder / "crash.txt").write_text("JasperEngine crash report v1\nreason: SIGSEGV (fake)\nbacktrace:\n")
            print(f"JASPERENGINE CRASH: SIGSEGV (fake) report={folder.resolve()}", file=sys.stderr, flush=True)
            # (a tool runs off the main thread, where Python cannot set a handler: SIGSEGV's default kills)
            os.kill(os.getpid(), signal.SIGSEGV)
        if how == "close_stdout" and PROTO_FD is not None:
            os.close(PROTO_FD)
            threading.Event().wait()
        if how == "hang":
            if started := os.environ.get("FAKE_HANG_STARTED"):
                Path(started).write_text("ready")
            threading.Event().wait()
        raise ToolError(f"unknown how {how!r}: exit, signal, crash, close_stdout or hang")

    @server.tool(description="Always fails, with a message that says how to fix the call.")
    def fail_always(reason: str = "because") -> str:
        raise ToolError(f"Failed {reason}. Valid choices: a, b, c.")

    return server


def serve_broken(port: int | None) -> None:
    """A server that speaks HTTP but not JSON-RPC (the CLI's exit code 4 test, S31 AC5)."""
    from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

    if not port:
        raise SystemExit("--broken needs --http-port")

    class Broken(BaseHTTPRequestHandler):
        def do_POST(self):  # noqa: N802 - http.server API
            self.rfile.read(int(self.headers.get("Content-Length") or 0))
            body = b"<html>this is not JSON-RPC</html>"
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *args):
            pass

    log(f"serving broken JSON-RPC on http :{port}")
    ThreadingHTTPServer(("127.0.0.1", port), Broken).serve_forever()


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("mode", choices=["mcp"])
    ap.add_argument("--project")
    ap.add_argument("--create")
    ap.add_argument("--name", default="Project")
    ap.add_argument("--headless", action="store_true")
    ap.add_argument("--http-port", type=int)
    ap.add_argument("--mcp-port", type=int)
    ap.add_argument("--broken", action="store_true",
                    help="with --http-port: answer every POST with HTTP 200 and a body that is not JSON-RPC")
    args = ap.parse_args()

    if args.broken:
        serve_broken(args.http_port or args.mcp_port)
        return

    if args.create:
        Path(args.create).mkdir(parents=True, exist_ok=True)
        (Path(args.create) / "project.yaml").write_text(f"name: {args.name}\n")
    if args.headless and not os.environ.get("DISPLAY"):
        disp = start_xvfb()
        if disp:
            os.environ["DISPLAY"] = disp
            log(f"started Xvfb on {disp}")

    # FAKE_SLOW_EXIT: a busy editor stays alive until the harness asks it to stop. Its
    # display (a child in its process group, like Xvfb) has to outlive it.
    slow_exit = os.environ.get("FAKE_SLOW_EXIT")
    if slow_exit:
        display = subprocess.Popen(["cat"], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, preexec_fn=die_with_parent)
        stopped = threading.Event()

        def request_stop(*_):
            log("SIGTERM: stopping after the draw")
            stopped.set()

        signal.signal(signal.SIGTERM, request_stop)

    server = build(args)
    port = args.http_port if args.http_port is not None else args.mcp_port
    if port == 0:
        # Tell the client the chosen port only once connections can queue, even on a busy runner.
        import asyncio
        import socket
        from unittest.mock import patch

        async def serve():
            loop = asyncio.get_running_loop()
            create_server = loop.create_server

            async def announce(*args, **kwargs):
                listener = await create_server(*args, **kwargs)
                print(next(s.getsockname()[1] for s in listener.sockets if s.family == socket.AF_INET), flush=True)
                return listener

            with patch.object(loop, "create_server", announce):
                await server.run_streamable_http_async(port=0)

        asyncio.run(serve())
        return
    log(f"serving {'http :' + str(port) if port else 'stdio'}; project={args.project or args.create}")
    if port:
        import anyio
        anyio.run(lambda: server.run_streamable_http_async(port=port))
        return

    # Like the editor: keep the original stdout for the protocol and point fd 1 at stderr,
    # so stray prints (the one in create_entity) can't corrupt it.
    import io

    import anyio
    import mcp.server.stdio as sstdio

    proto = os.fdopen(os.dup(1), "wb", buffering=0)
    global PROTO_FD
    PROTO_FD = proto.fileno()
    os.dup2(2, 1)
    if os.environ.get("FAKE_DIRTY_STDOUT"):  # harness self-test: a server that corrupts stdout
        proto.write(b"Loading project...\n")
    stdin = anyio.wrap_file(io.TextIOWrapper(os.fdopen(os.dup(0), "rb", buffering=0), encoding="utf-8"))
    stdout = anyio.wrap_file(io.TextIOWrapper(proto, encoding="utf-8", line_buffering=True))

    async def run() -> None:
        async with sstdio.stdio_server(stdin=stdin, stdout=stdout) as (r, w):
            low = server._lowlevel_server
            await low.run(r, w, low.create_initialization_options())

    anyio.run(run)
    # FAKE_EXIT_CRASH (harness self-test): it dies as it exits, once its stdin has closed, after leaving a
    # crash report where the engine's handler writes one: segv (a crash), deliberate (a debug_crash's),
    # display (the X display lost while closing: a report with no signal, then an abort)
    exit_crash = os.environ.get("FAKE_EXIT_CRASH", "")
    if exit_crash:
        folder = Path("reports") / f"fake-exit-{os.getpid()}"
        folder.mkdir(parents=True, exist_ok=True)
        report = {"segv": "reason: SIGSEGV (fake, at exit)\nsignal: 11\nfault_address: 0x58\nbacktrace:\n#0 fake+0x58\n",
                  "deliberate": "reason: SIGSEGV (fake, at exit)\nsignal: 11\ndeliberate: true\n",
                  "display": "reason: the X display connection was lost (:0)\n"
                             "stack: none (no signal: the editor ends itself when the X display is lost, by design)\n"}[exit_crash]
        (folder / "crash.txt").write_text("JasperEngine crash report v1\n" + report + "modules:\nfake maps\n")
        signal.signal(signal.SIGSEGV, signal.SIG_DFL)
        os.kill(os.getpid(), signal.SIGABRT if exit_crash == "display" else signal.SIGSEGV)
    if slow_exit:
        stopped.wait()
        with open("editor.log", "a") as editor_log:
            editor_log.write(f"fake editor log: display alive at exit: {display.poll() is None}\n")

if __name__ == "__main__":
    main()
