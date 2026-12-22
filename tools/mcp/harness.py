"""Test harness for the JasperEngine editor's MCP server.

Run with:  uv run --no-project --with-requirements tools/mcp/requirements.txt python <script>

    from harness import Editor, ToolError

    async with Editor(create=True) as ed:            # a new isolated project
        status = await ed.call("editor_status")
        made = await ed.call("create_entity", name="Box", type="box")
        await ed.screenshot(view="game", path="game.png")

    async with Editor(project="/path/proj") as ed: ...   # a copy of that project
    async with Editor(url="http://127.0.0.1:47615/mcp", token="...") as ed: ...   # attach over HTTP

Each stdio Editor gets a scratch directory (temp) holding:
    project/             the copied (or created) project
    home/                $HOME of the editor
    settings.yaml        editor settings (the editor reads/writes it in its cwd); its
                         mcp.http_token is HTTP_TOKEN, so `--http-port` editors take that token
                         (the editor moves it to mcp_http_token, an owner-only file, at start)
    editor.stderr.log    everything the editor wrote to stderr (stdout is the protocol)
The scratch directory is deleted on success and kept (path printed) on failure,
or always kept with keep=True / JASPER_KEEP_SCRATCH=1.

Environment:
    JASPER_EDITOR    editor command (shell-split; default: build/linux/editor-install/bin/jasperengine-editor
                     of this checkout, else of the main checkout)
    JASPER_FIXTURE   default fixture project (default: build/fixture-unity of this or the main
                     checkout, /fixture, ~/je/fixture-unity: default_fixture(); without one, the
                     tests that need it skip)
    JASPER_XVFB      editor | harness | none   (see Editor's xvfb argument)
    JASPER_FAKE=1    use tools/mcp/fake_server.py instead of the editor (harness self-test)
    JASPER_KEEP_SCRATCH=1   keep scratch directories
    JASPER_MCP_CRASH_DIR  a directory: each editor's crash reports are copied there as it closes
                     (save_crash_reports; CI: tools/ci/mcp_shard.sh, as the shard's scratch dirs die with its container)
    JASPER_MCP_LOG_DIR  a directory: the tail of editor.log and editor.stderr.log of each failed test's
                     editor, in a folder named by the test (save_failed_logs; CI: tools/ci/mcp_shard.sh)
    JASPER_MCP_URL   when set, Editor() with no project/url attaches to this URL instead
    JASPER_MCP_PERF_SLACK   the factor wall-clock budgets are enforced with (over_budget); unset
                     or 0: budgets are printed only (the benchmark run sets it, docs/testing.md)
    JASPER_MCP_TOKEN bearer token for url mode (the editor's MCP window copies it)
    JASPER_MCP_HEAP_CHECK=1  glibc's heap checks in every editor (heap_check_env; CI: the nightly)
    JASPER_MCP_GRAPHICS_RECORD  a file: run_tests.py appends what the editors render with (graphics_record;
                     CI: tools/ci/mcp_shard.sh, the shard's mcp-build-ids.txt)
    JASPER_MCP_CALL_LOG  a directory: every tool call's tool, test, arguments (shortened) and
                     seconds, one JSON line per call in <dir>/<file stem>.jsonl (where a slow
                     test's time goes: tools/mcp/call_profile.py sums it up)
"""

from __future__ import annotations

import asyncio
import base64
import contextlib
import json
import os
import re
import selectors
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

import yaml

import build_cache
import contextvars

import mcp.client.stdio as _mcp_stdio
from mcp import ClientSession, types
from mcp.client.stdio import StdioServerParameters, stdio_client
from mcp.shared.exceptions import MCPError

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent

# The in-flight name of an atomic write, ".<name>.<pid>-<counter>.je-tmp" beside <name>
# (makeTemporarySiblingPath and kTempSuffix in engine/core/io/AtomicFile.cpp), as an fnmatch pattern.
# A running editor renames one over its target at any moment, anywhere in its project (the asset cache,
# a .meta under assets/): a copy of a live project leaves these out, they are never project content.
ATOMIC_TEMP_PATTERN = ".*.*-*.je-tmp"

# The editor process stdio_client spawns (its pid and, once reaped, its returncode), so a lost
# connection can say why the editor went away (#706). The SDK does not hand it out: its process
# factory is wrapped, and the process goes to the list of the Editor starting in this context.
_spawn_sink: contextvars.ContextVar[list | None] = contextvars.ContextVar("jasper_spawn_sink", default=None)
_sdk_create_process = getattr(_mcp_stdio, "_create_platform_compatible_process", None)
if _sdk_create_process is not None:
    async def _recording_create_process(*args, **kwargs):
        process = await _sdk_create_process(*args, **kwargs)
        sink = _spawn_sink.get()
        if sink is not None:
            sink.append(process)
        return process
    _mcp_stdio._create_platform_compatible_process = _recording_create_process

# An editor that has not exited within the SDK's grace after its stdin closed gets SIGTERM to its whole
# process group, which holds the Xvfb a headless editor forks (editor/mcp/McpLaunch.cpp): the display
# went down under an editor still busy (a long llvmpipe draw on a loaded runner), which then reported
# "the X display connection was lost" (run 47773864846). The editor alone is stopped first, SIGTERM then
# SIGKILL, and the group (its display) only once it has exited.
EDITOR_EXIT_SECONDS = 20.0
EDITOR_KILL_SECONDS = 5.0
_sdk_terminate_tree = getattr(_mcp_stdio, "_terminate_process_tree", None)
_sdk_wait_for_exit = getattr(_mcp_stdio, "_wait_for_process_exit", None)
if _sdk_terminate_tree is not None and _sdk_wait_for_exit is not None and os.name == "posix":
    async def _terminate_editor_first(process) -> None:
        for sig, seconds in ((signal.SIGTERM, EDITOR_EXIT_SECONDS), (signal.SIGKILL, EDITOR_KILL_SECONDS)):
            if process.returncode is not None:
                break
            with contextlib.suppress(ProcessLookupError):
                process.send_signal(sig)
            if await _sdk_wait_for_exit(process, seconds):
                break
        await _sdk_terminate_tree(process)
    _mcp_stdio._terminate_process_tree = _terminate_editor_first

# JSON-RPC codes the SDK raises itself when the editor stops answering (mcp.types)
CONNECTION_CLOSED = -32000
REQUEST_TIMEOUT = -32001
# The lines of each log a lost-connection report quotes
LOST_TAIL_LINES = 25

# The bearer token of the editors the harness starts (settings.yaml mcp.http_token): HTTP
# requires one, and an editor with none would make a random one
HTTP_TOKEN = "jasper-harness-http-token"


# ---------------------------------------------------------------------------
# Errors and skips


class HarnessError(Exception):
    """The harness itself could not do something (editor missing, Xvfb failed...)."""


class ToolError(Exception):
    """A tool returned isError: true. `.message` is the tool's text, `.result` the CallResult."""

    def __init__(self, tool: str, message: str, result: "CallResult | None" = None):
        super().__init__(f"{tool}: {message}")
        self.tool = tool
        self.message = message
        self.result = result


class ProtocolError(Exception):
    """The server answered with a JSON-RPC error (unknown tool, bad params shape...)."""

    def __init__(self, method: str, error: MCPError, lost: str = ""):
        text = f"{method}: JSON-RPC error {getattr(error, 'code', '?')}: {error}"
        super().__init__(text + ("\n" + lost if lost else ""))
        self.method = method
        self.code = getattr(error, "code", None)
        self.error = error
        # why the editor stopped answering (Editor.lost_report): "" for an answer of the editor's
        self.lost = lost


class TestFailure(AssertionError):
    """A failed check. Carries the editor's stderr tail so the report shows what the editor said."""


class Skip(Exception):
    """Raised (via skip()) to skip the current test cleanly."""


def skip(reason: str) -> None:
    raise Skip(reason)


def make_native_player(path: Path, c_body: str) -> Path:
    """Compile a native fake player at `path`. run_build runs only the player recorded by the
    project's last Desktop build: record it with record_built_player first. Skips the test without
    a C compiler."""
    if not shutil.which("cc"):
        skip("no C compiler (cc) to build a fake player")
    path.parent.mkdir(parents=True, exist_ok=True)
    src = path.parent / (path.name + ".c")
    src.write_text("#include <stdio.h>\n#include <stdlib.h>\n#include <unistd.h>\n" + c_body)
    subprocess.run(["cc", "-o", str(path), str(src)], check=True)
    src.unlink()
    return path


def record_built_player(project_dir: str | Path, player_path: str | Path, mode: str = "desktop") -> dict:
    """Record `player_path` (as it is now) as the player built for `mode` in `project_dir`, in
    .jasperengine/user/runbuild.yaml, exactly as the editor's own Desktop build does
    (editor/util/BuiltPlayers.cpp): one entry per mode, keys resolved (realpath), dev, ino, size,
    mtime (st_mtime_ns), sha256 (lowercase hex); other modes' entries are kept.

    A TEST FIXTURE standing in for build_project mode=desktop (a multi-minute engine build), so the
    run_build tests can run a small fake player. run_build only runs a recorded file that is still
    unchanged, so record it after the last change to it. Returns the entry written."""
    import hashlib

    player = Path(player_path)
    resolved = Path(os.path.realpath(player))
    st = os.stat(resolved)
    sha = hashlib.sha256(resolved.read_bytes()).hexdigest()
    record = Path(project_dir) / ".jasperengine" / "user" / "runbuild.yaml"
    root: Any = None
    if record.is_file():
        try:
            root = yaml.safe_load(record.read_text())
        except yaml.YAMLError:
            root = None
    if not isinstance(root, dict):
        root = {}
    entry = {"resolved": str(resolved), "dev": st.st_dev, "ino": st.st_ino, "size": st.st_size,
             "mtime": st.st_mtime_ns, "sha256": sha}
    root[mode] = entry
    record.parent.mkdir(parents=True, exist_ok=True)
    tmp = record.with_name(record.name + ".tmp")
    tmp.write_text(yaml.safe_dump(root, sort_keys=False, default_flow_style=False) + "\n")
    os.replace(tmp, record)
    return entry


async def project_player_name(ed: "Editor") -> str:
    """The player executable name run_build expects for this project (from its own message)."""
    empty = ed.scratch.root / "fake-players" / "empty-dir-for-name"
    empty.mkdir(parents=True, exist_ok=True)
    msg = await ed.call("run_build", path=str(empty), expect_error=True)
    return msg.split("(expected ")[1].split(")")[0]


def symlinks_permitted() -> bool:
    """Whether this process may create symbolic links (Windows may not): the symlink tests skip without."""
    probe = Path(tempfile.mkdtemp(prefix="jasper-symlink-probe-"))
    try:
        os.symlink(probe / "missing", probe / "link")
        return True
    except (OSError, NotImplementedError):
        return False
    finally:
        shutil.rmtree(probe, ignore_errors=True)


# ---------------------------------------------------------------------------
# Locations


def _main_checkout() -> Path | None:
    """The main checkout when this file lives in a git worktree (its build/ holds the editor)."""
    try:
        common = subprocess.run(
            ["git", "-C", str(REPO), "rev-parse", "--path-format=absolute", "--git-common-dir"],
            capture_output=True, text=True, timeout=10,
        ).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return None
    return Path(common).parent if common else None


def _first_existing(rel: str) -> Path | None:
    for root in (REPO, _main_checkout()):
        if root and (root / rel).exists():
            return root / rel
    return None


def editor_command() -> list[str]:
    """The command that starts the editor (without the `mcp ...` arguments)."""
    if _env_flag("JASPER_FAKE"):
        return fake_editor_command()
    env = os.environ.get("JASPER_EDITOR")
    if env:
        return shlex.split(env)
    found = _first_existing("build/linux/editor-install/bin/jasperengine-editor")
    if not found:
        raise HarnessError(
            "No editor found at build/linux/editor-install/bin/jasperengine-editor "
            "(run tools/build.sh linux) and JASPER_EDITOR is not set")
    return [str(found)]


def fake_editor_command() -> list[str]:
    """The fake MCP server (tools/mcp/fake_server.py) run by this Python."""
    return [sys.executable, str(HERE / "fake_server.py")]


# Where the default fixture project (not in git: its licence is unknown) is looked for when
# JASPER_FIXTURE is not set: build/fixture-unity of this checkout or of the main checkout, the
# mount point of the linux build image (rb.sh --img, tools/build.sh mcp-tests: /fixture), and the
# build servers' copy (~/je/fixture-unity). tools/build.sh mcp-tests looks in the same places.
FIXTURE_HOME = Path("je") / "fixture-unity"
FIXTURE_MOUNT = Path("/fixture")


class FixtureMissing(HarnessError, Skip):
    """No default fixture project anywhere: the tests that need it skip (run_tests.py)."""


def fixture_candidates() -> list[Path]:
    found = [root / "build" / "fixture-unity" for root in (REPO, _main_checkout()) if root]
    found.append(FIXTURE_MOUNT)
    with contextlib.suppress(RuntimeError):
        found.append(Path.home() / FIXTURE_HOME)
    return found


def default_fixture() -> Path:
    """The default fixture project: JASPER_FIXTURE, else the first of fixture_candidates() that
    holds a project.yaml. Raises FixtureMissing (a Skip) when there is none."""
    env = os.environ.get("JASPER_FIXTURE")
    if env:
        if not (Path(env) / "project.yaml").exists():
            raise HarnessError(f"JASPER_FIXTURE={env} has no project.yaml")
        return Path(env)
    for candidate in fixture_candidates():
        if (candidate / "project.yaml").exists():
            return candidate
    raise FixtureMissing("needs the default fixture project, found nowhere: set JASPER_FIXTURE, or put it at "
                         + ", ".join(str(c) for c in fixture_candidates()))


# ---------------------------------------------------------------------------
# Xvfb


def _die_with_parent() -> None:
    """Linux: the child gets SIGTERM when the harness dies, even by SIGKILL (no stray Xvfb)."""
    with contextlib.suppress(Exception):
        import ctypes
        ctypes.CDLL("libc.so.6", use_errno=True).prctl(1, signal.SIGTERM)  # PR_SET_PDEATHSIG


class Xvfb:
    """A private X server: `Xvfb -displayfd` picks a free display number."""

    def __init__(self, size: str = "1600x900x24"):
        self.size = size
        self.proc: subprocess.Popen | None = None
        self.display: str | None = None

    def start(self, timeout: float = 15.0) -> str:
        # the real-GPU lane (run_tests.py): the chunk's own headless NVIDIA X display, the same size,
        # instead of a Mesa Xvfb (an editor of the chunk renders on the GPU, and xdotool input still
        # goes to that chunk's display only)
        if os.environ.get("JASPER_MCP_GPU_DISPLAY"):
            self.display = os.environ["JASPER_MCP_GPU_DISPLAY"]
            return self.display
        if not shutil.which("Xvfb"):
            raise HarnessError("Xvfb is not installed")
        r, w = os.pipe()
        try:
            self.proc = subprocess.Popen(
                ["Xvfb", "-displayfd", str(w), "-screen", "0", self.size, "-nolisten", "tcp", "-noreset"],
                pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                start_new_session=True, preexec_fn=_die_with_parent,
            )
        finally:
            os.close(w)
        deadline = time.monotonic() + timeout
        buf = b""
        try:
            with selectors.DefaultSelector() as selector:
                selector.register(r, selectors.EVENT_READ)
                while not buf.endswith(b"\n"):
                    readable = selector.select(deadline - time.monotonic())
                    if not readable or not (chunk := os.read(r, 64)) or self.proc.poll() is not None:
                        self.stop()
                        raise HarnessError("Xvfb did not report a display number")
                    buf += chunk
        finally:
            os.close(r)
        self.display = ":" + buf.decode().strip()
        return self.display

    def stop(self) -> None:
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.proc = None


# ---------------------------------------------------------------------------
# Scratch directory and launch spec


@dataclass
class Scratch:
    """A temp working dir for one editor: project/, home/, settings.yaml, editor.stderr.log."""

    root: Path
    project: Path
    home: Path
    stderr_log: Path

    @classmethod
    def make(cls, project: str | Path | None = None, create: bool = False,
             prefix: str = "jasper-mcp-", settings: dict[str, Any] | None = None) -> "Scratch":
        root = Path(tempfile.mkdtemp(prefix=prefix))
        home = root / "home"
        home.mkdir()
        proj = root / "project"
        if not create:
            src = Path(project) if project else default_fixture()
            if src.is_file():  # project.yaml given
                src = src.parent
            if not (src / "project.yaml").exists():
                raise HarnessError(f"{src} has no project.yaml")
            shutil.copytree(src, proj, symlinks=True, ignore=shutil.ignore_patterns(".git"))
        extra_settings = settings
        settings = {
            "window": {"width": 1600, "height": 900, "maximized": True},
            "mcp": {"http_token": HTTP_TOKEN},
            # builds an agent starts go to the default export location (or the project's chosen
            # export folder): the scratch dir, so the tests' output_dir under it is allowed
            "export": {"default_dir": str(root)},
        }
        if not create:
            settings["last_project_path"] = str(proj)
            settings["recent_projects"] = [str(proj)]
        settings.update(extra_settings or {})
        (root / "settings.yaml").write_text(yaml.safe_dump(settings, sort_keys=False))
        return cls(root=root, project=proj, home=home, stderr_log=root / "editor.stderr.log")

    def remove(self) -> None:
        shutil.rmtree(self.root, ignore_errors=True)

    def save_crash_reports(self, label: str, failed: bool, closing_since: float | None = None) -> list[Path]:
        """Copies the editor's report folders to JASPER_MCP_CRASH_DIR, where they outlive the scratch dir."""
        dest = os.environ.get("JASPER_MCP_CRASH_DIR")
        try:
            return save_crash_reports(self.root / "reports", Path(dest), label, failed, closing_since) if dest else []
        except OSError as error:   # (never the close's failure: the scratch dir still goes or stays)
            print(f"[harness] crash reports not saved to {dest}: {error}", file=sys.stderr)
            return []

    def save_failed_logs(self, test: str) -> Path | None:
        """Copies the tails of the editor's logs to JASPER_MCP_LOG_DIR, for a test that failed."""
        dest = os.environ.get("JASPER_MCP_LOG_DIR")
        try:
            return save_failed_logs(self.root, Path(dest), test) if dest else None
        except OSError as error:
            print(f"[harness] editor logs not saved to {dest}: {error}", file=sys.stderr)
            return None


# What save_crash_reports keeps: a crash.txt's head holds the backtrace, its tail the process's maps
CRASH_REPORT_FILE_BYTES = 512 * 1024
CRASH_REPORT_FOLDERS = 10


# What save_failed_logs keeps: the end of each log (where the test's own lines are), and no more once
# the directory holds SAVED_LOG_BYTES (a shard's results stay small however many tests fail)
LOG_TAIL_BYTES = 256 * 1024
SAVED_LOG_BYTES = 16 * 1024 * 1024
# the logs a failed test's folder holds, under names that no build-log parser takes for its own
FAILED_LOGS = {"editor.log": "editor-log.txt", "editor.stderr.log": "editor-stderr.txt"}


def _folder_name(label: str) -> str:
    return re.sub(r"[^\w.-]+", "_", label or "editor").strip("_")[:120]


def save_failed_logs(root: Path, dest: Path, test: str) -> Path | None:
    """Copies the last LOG_TAIL_BYTES of the editor.log and editor.stderr.log in an editor's scratch
    root to dest/<test>/ (FAILED_LOGS names them), with test.txt naming the test; nothing once dest holds
    SAVED_LOG_BYTES. Returns the folder it made."""
    logs = [(root / name, saved) for name, saved in FAILED_LOGS.items() if (root / name).is_file()]
    if not logs:
        return None
    dest.mkdir(parents=True, exist_ok=True)
    if sum(p.stat().st_size for p in dest.rglob("*") if p.is_file()) >= SAVED_LOG_BYTES:
        print(f"[harness] editor logs not saved: {dest} holds {SAVED_LOG_BYTES} bytes already ({test})", file=sys.stderr)
        return None
    base = _folder_name(test)
    out, n = dest / base, 2
    while out.exists():   # (the test's other editor)
        out, n = dest / f"{base}-{n}", n + 1
    out.mkdir()
    (out / "test.txt").write_text(test + "\n")
    for log, saved in logs:
        with open(log, "rb") as src:
            size = src.seek(0, os.SEEK_END)
            src.seek(max(0, size - LOG_TAIL_BYTES))
            data = src.read()
        if size > LOG_TAIL_BYTES:
            data = b"[harness: the last %d of %d bytes]\n" % (len(data), size) + data
        (out / saved).write_bytes(data)
    print(f"[harness] editor logs saved: {out}", file=sys.stderr)
    return out


# what save_crash_reports writes into a saved folder whose crash.txt is no crash: the editor lost its X
# display (editor/backend/BackendLinux.cpp onDisplayLost: a reason and no signal) while the harness was
# closing it. tools/ci/report.py lists those apart from the crashes
DISPLAY_LOST_AT_SHUTDOWN = "kind: display lost at shutdown"


def display_lost_at_shutdown(crash: Path, closing_since: float | None) -> bool:
    """Whether crash.txt says the X display went away, with no signal ("stack: none (no signal: ...)";
    an editor built before that line: no "signal:" line), written after the harness began closing its
    editor (wall-clock seconds; None: it was not closing it)."""
    if closing_since is None:
        return False
    text = crash.read_text(errors="replace")
    no_signal = re.search(r"^stack: none \(no signal", text, re.M) or not re.search(r"^signal:", text, re.M)
    return bool("reason: the X display connection was lost" in text and no_signal
                and crash.stat().st_mtime >= closing_since - 1.0)


# An editor that dies by one of these as it exits, after its file's tests, crashed: the file gets one more
# result, `<file>::(editor exit)`, that fails (run_tests.py). The stdio client stops an editor slow to exit
# with SIGTERM, then SIGKILL: neither is a crash of the editor's own.
EXIT_CRASH_TEST = "(editor exit)"
CRASH_SIGNALS = (signal.SIGSEGV, signal.SIGABRT, signal.SIGBUS, signal.SIGILL, signal.SIGFPE)
# the lines of its crash.txt the failure quotes (the head: reason, signal, fault address, backtrace)
EXIT_CRASH_REPORT_LINES = 40


def exit_crash_test(test: str) -> str:
    """The result name of an exit crash of the editor that ran `test` (`<file>::<test>`, or a label)."""
    return f"{test.partition('::')[0] or 'editor'}::{EXIT_CRASH_TEST}"


def exit_crash(returncode: int | None, reports: Path, closing_since: float | None) -> str:
    """Why an editor's exit is a crash, or "" when it is none: a crash signal, and no report of its says it
    was a debug_crash (deliberate: true) or the display lost while the harness was closing it (#838)."""
    if returncode is None or returncode >= 0 or -returncode not in CRASH_SIGNALS:
        return ""
    crashes = sorted(reports.glob("*/crash.txt"), key=lambda p: p.stat().st_mtime) if reports.is_dir() else []
    for crash in crashes:
        if "deliberate: true" in crash.read_text(errors="replace") or display_lost_at_shutdown(crash, closing_since):
            return ""
    why = f"the editor was killed by {signal.Signals(-returncode).name} as it exited, after its tests had run"
    if not crashes:
        return why + " (it left no crash report)"
    lines = crashes[-1].read_text(errors="replace").splitlines()
    head = lines[:next((i for i, line in enumerate(lines) if line.startswith("modules:")), len(lines))]
    return (why + f"; its crash report ({crashes[-1].parent.name}/crash.txt):\n"
            + "\n".join(head[:EXIT_CRASH_REPORT_LINES]))


def save_crash_reports(reports: Path, dest: Path, label: str, failed: bool,
                       closing_since: float | None = None) -> list[Path]:
    """Copies the report folders an editor's crash handler wrote (<its working directory, the scratch
    root>/reports/<session>/: engine/core/diag/CrashHandler.cpp install) to dest/<label>-<session>/: all of
    them when the editor failed, else those whose crash.txt is not a debug_crash (deliberate: true).
    Only their .txt and .json files, each cut to CRASH_REPORT_FILE_BYTES, and no more than
    CRASH_REPORT_FOLDERS folders in dest; a display lost while the harness was closing the editor
    (closing_since, display_lost_at_shutdown) gets a harness.txt saying so. Returns the folders it made."""
    if not reports.is_dir():
        return []
    saved = []
    name = _folder_name(label)
    for folder in sorted(p for p in reports.iterdir() if p.is_dir()):
        crash = folder / "crash.txt"
        if not failed and (not crash.is_file() or "deliberate: true" in crash.read_text(errors="replace")):
            continue
        out = dest / f"{name}-{folder.name}"
        if out.exists():   # (an editor closed twice)
            continue
        dest.mkdir(parents=True, exist_ok=True)
        if sum(1 for p in dest.iterdir() if p.is_dir()) >= CRASH_REPORT_FOLDERS:
            print(f"[harness] crash report not saved: {dest} holds {CRASH_REPORT_FOLDERS} already ({folder})", file=sys.stderr)
            break
        out.mkdir()
        for file in sorted(folder.iterdir()):
            if file.is_file() and file.suffix in (".txt", ".json"):
                with open(file, "rb") as src:
                    data = src.read(CRASH_REPORT_FILE_BYTES + 1)
                if len(data) > CRASH_REPORT_FILE_BYTES:
                    data = data[:CRASH_REPORT_FILE_BYTES] + b"\n[harness: cut at %d bytes]\n" % CRASH_REPORT_FILE_BYTES
                (out / file.name).write_bytes(data)
        if crash.is_file() and display_lost_at_shutdown(crash, closing_since):
            (out / "harness.txt").write_text(f"{DISPLAY_LOST_AT_SHUTDOWN}: the harness was closing the editor; not a crash\n")
            print(f"[harness] display lost at shutdown (not a crash), saved: {out}", file=sys.stderr)
            saved.append(out)
            continue
        print(f"[harness] crash report saved: {out}", file=sys.stderr)
        saved.append(out)
    return saved


def launch_spec(scratch: Scratch, *, create: bool = False, name: str = "Scratch",
                command: list[str] | None = None, display: str | None = None,
                headless: bool = True, extra_args: list[str] | None = None,
                inherit_display: bool = False, extra_env: dict[str, str] | None = None,
                ui_probe: bool = False, open_last: bool = False) -> tuple[list[str], dict[str, str], Path]:
    """argv, environment and cwd of `<editor> mcp ...` for this scratch dir.

    open_last: no --project, the editor opens settings.yaml's last project as a normal start does.
    Also used by tests that need a raw subprocess (e.g. the stdout purity test).
    """
    cmd = list(command or editor_command())
    args = ["mcp"]
    if create:
        args += ["--create", str(scratch.project), "--name", name]
    elif not open_last:
        args += ["--project", str(scratch.project)]
    if headless:
        args.append("--headless")
    args += extra_args or []
    env = dict(os.environ)
    for k in ("XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR"):
        env.pop(k, None)
    if not inherit_display:
        env.pop("DISPLAY", None)
        env.pop("WAYLAND_DISPLAY", None)
    if display:
        env["DISPLAY"] = display
    env["HOME"] = str(scratch.home)
    env["LIBGL_ALWAYS_SOFTWARE"] = "1"
    # llvmpipe's and lavapipe's rasterizer threads (Mesa: one per CPU it sees, the host's, not the
    # container's quota): render_threads()
    threads = render_threads()
    if threads and "LP_NUM_THREADS" not in os.environ:
        env["LP_NUM_THREADS"] = str(threads)
    # Mesa's own disk cache of the shaders llvmpipe and lavapipe compile to machine code (on for every
    # Mesa user; its key is the shader and the driver's build): kept across editors and runs
    # instead of in each scratch HOME, where every editor compiled every shader again
    if "MESA_SHADER_CACHE_DIR" not in os.environ:
        env["MESA_SHADER_CACHE_DIR"] = str(mesa_shader_cache())
        env.setdefault("MESA_SHADER_CACHE_MAX_SIZE", "4G")
    # the engine's Lua state used off the main thread aborts the editor (LuaBinding::ThreadCheck)
    env.setdefault("JASPER_LUA_THREAD_CHECK", "abort")
    # a created project keeps the flat layout (assets and scripts at its root) the tests are written
    # against; a new project's real layout (assets/, scripts/) is tested with env {"...": "0"}
    env.setdefault("JASPER_TEST_FLAT_NEW_PROJECT", "1")
    # no test editor asks GitHub for a newer nightly (editor/util/UpdateCheck.h); test_update_notice.py
    # turns it on with a recorded answer
    env.setdefault("JASPER_NO_UPDATE_CHECK", "1")
    # test-only widget locator (editor/util/UIProbe.h): the editor writes the rectangles of the
    # widgets it names there (Editor.ui_rect)
    if ui_probe:
        env["JASPER_UI_PROBE"] = str(scratch.root / "ui-probe.json")
    else:
        env.pop("JASPER_UI_PROBE", None)
    env.update(heap_check_env(env))
    env.update(extra_env or {})
    _empty_compile_home(env)
    return cmd + args, env, scratch.root


# ---------------------------------------------------------------------------
# Results


@dataclass
class CallResult:
    tool: str
    is_error: bool
    texts: list[str] = field(default_factory=list)
    images: list[tuple[bytes, str]] = field(default_factory=list)  # (data, mime type)
    structured: Any = None
    raw: Any = None

    @property
    def text(self) -> str:
        return "\n".join(self.texts)

    @property
    def value(self) -> Any:
        """structuredContent if present, else the text parsed as JSON if it is JSON, else the text."""
        if self.structured is not None:
            return self.structured
        t = self.text
        s = t.strip()
        if s[:1] in "{[":
            with contextlib.suppress(ValueError):
                return json.loads(s)
        return t

    @classmethod
    def from_mcp(cls, tool: str, r: Any) -> "CallResult":
        out = cls(tool=tool, is_error=bool(getattr(r, "is_error", False)), raw=r,
                  structured=getattr(r, "structured_content", None))
        for c in getattr(r, "content", None) or []:
            kind = getattr(c, "type", None)
            if kind == "text":
                out.texts.append(c.text)
            elif kind == "image":
                out.images.append((base64.b64decode(c.data), c.mime_type))
        return out


# ---------------------------------------------------------------------------
# Wall-clock budgets

# What one compile job of an engine source can take (cc1plus on the Lua bindings: 1.8 GB resident)
COMPILE_JOB_BYTES = 2 << 30


def _memory_available() -> int | None:
    """Bytes this process can still allocate: the host's MemAvailable, and the container's
    memory.max less its memory.current when it has a limit (None when neither is readable)."""
    found = []
    with contextlib.suppress(OSError, ValueError):
        for line in Path("/proc/meminfo").read_text().splitlines():
            if line.startswith("MemAvailable:"):
                found.append(int(line.split()[1]) * 1024)
    with contextlib.suppress(OSError, ValueError):
        limit = Path("/sys/fs/cgroup/memory.max").read_text().strip()
        if limit != "max":
            found.append(int(limit) - int(Path("/sys/fs/cgroup/memory.current").read_text()))
    return min(found) if found else None


def build_jobs() -> int:
    """The parallel jobs a game build of a test uses: JOBS when set, else the CPUs this process may
    use, a container's CPU quota included (docker --cpus, which tools/build.sh sets from JOBS and
    which is what shares a build server; nproc does not see the quota, cgroup cpu.max does). Either
    way at most one job per COMPILE_JOB_BYTES of the memory available now: on a loaded server (other
    editors, another test's compile) a job per CPU ran out of memory and the kernel killed cc1plus."""
    if os.environ.get("JOBS", "").isdigit() and int(os.environ["JOBS"]) > 0:
        cpus = int(os.environ["JOBS"])
    else:
        cpus = len(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else (os.cpu_count() or 2)
        with contextlib.suppress(OSError, ValueError):
            quota, period = Path("/sys/fs/cgroup/cpu.max").read_text().split()
            if quota != "max":
                cpus = min(cpus, max(1, int(quota) // int(period)))
    available = _memory_available()
    if available is not None:
        cpus = min(cpus, available // COMPILE_JOB_BYTES)
    return max(1, cpus)


# the compile homes (compile_env) this process has emptied: once, as its first editor starts
_emptied_compile_homes: set[str] = set()


def _empty_compile_home(env: dict[str, str]) -> None:
    """Empties the compile home of an editor's environment the first time this process starts an
    editor with it. Not at compile_env: test files call it as they load, and the runner's --list
    (any run's -k, check-changed) loads every file, which wiped the tree of a run building in it."""
    home = env.get("XDG_CACHE_HOME", "")
    if not home or home in _emptied_compile_homes or Path(home).parent != REPO / "build" / "mcp-compile-home":
        return
    _emptied_compile_homes.add(home)
    shutil.rmtree(home, ignore_errors=True)
    Path(home).mkdir(parents=True, exist_ok=True)


def compile_env(name: str, lto: bool = False, local: bool = False) -> dict[str, str]:
    """The environment of an editor whose tests compile games (build_project method "compile"):
    the user cache (XDG_CACHE_HOME, where the kit's compile tree goes) at a fixed path,
    build/mcp-compile-home/<name> of the checkout (/src/... in the Linux image whatever the
    worktree), emptied when this process starts its first editor with it, and ccache as the compiler launcher (CMAKE_<LANG>_COMPILER_LAUNCHER,
    which CMake takes from the environment) when the run has one (CCACHE_DIR, as tools/build.sh's
    containers do). Every run still compiles from an empty tree, its configure, every compile
    command and the link: an object comes from ccache only when its preprocessed source, compiler,
    flags and directory are those it was compiled with. Without ccache a run compiles as before.
    lto=False: the release game links without GCC's link-time optimisation (JASPERENGINE_RELEASE_LTO=OFF,
    engine/CMakeLists.txt), which costs a quarter of an hour of link and changes nothing the test
    checks; the suite's LTO check is test_build.py's compiled game (lto=True, docs/testing.md).
    local: the engine is compiled even when the run has engine library archives (engine_library_env); otherwise the
    editor waits as it starts for the archives the nightly's shards fetch while they run
    (build_cache.release_engine_library_env)."""
    home = REPO / "build" / "mcp-compile-home" / name
    env = {"XDG_CACHE_HOME": str(home), **build_cache.engine_library_env(local)}
    if not lto:
        env["JASPERENGINE_RELEASE_LTO"] = "OFF"
    if shutil.which("ccache") and os.environ.get("CCACHE_DIR"):
        # (its hits and misses: <home>/ccache-stats.log, ccache's stats_log)
        env.update({"CMAKE_C_COMPILER_LAUNCHER": "ccache", "CMAKE_CXX_COMPILER_LAUNCHER": "ccache",
                    "CCACHE_STATSLOG": str(home / "ccache-stats.log")})
    return env


# llvmpipe threads per editor when nothing says otherwise (docs/testing.md, "Caches and CPU caps";
# the same four files at -j 4 on 8 CPUs: Mesa's default 2,009 s, median load 21, peak 53; 4 threads 1,772 s,
# median load 12, peak 23; 2 threads 2,517 s and a screenshot timeout)
RENDER_THREADS_MAX = 4
RENDER_THREADS_MIN = 2


def cpu_allowance() -> int:
    """The CPUs this process may use: its affinity, and a container's quota (cgroup cpu.max)."""
    cpus = len(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else (os.cpu_count() or 2)
    with contextlib.suppress(OSError, ValueError):
        quota, period = Path("/sys/fs/cgroup/cpu.max").read_text().split()
        if quota != "max":
            cpus = min(cpus, max(1, int(quota) // int(period)))
    return max(1, cpus)


def render_threads() -> int:
    """LP_NUM_THREADS for an editor (and the players it runs): JASPER_MCP_RENDER_THREADS when set
    (0: Mesa's own default, a thread per CPU of the host), else 4, or fewer down to 2 when the run's
    CPU allowance gives its editors (JASPER_MCP_WORKERS, the runner's -j) less than half a CPU per
    thread. Mesa's default gives every editor of a -j run as many threads as the host has CPUs, all
    inside the container's quota: the quota throttles them all at once, the editors' main threads
    included (seconds-long stalls on a loaded server). LP_NUM_THREADS in the run's environment wins."""
    value = os.environ.get("JASPER_MCP_RENDER_THREADS", "")
    if value.isdigit():
        return int(value)
    workers = int(os.environ["JASPER_MCP_WORKERS"]) if os.environ.get("JASPER_MCP_WORKERS", "").isdigit() else 1
    return max(RENDER_THREADS_MIN, min(RENDER_THREADS_MAX, 2 * cpu_allowance() // max(1, workers)))


def mesa_shader_cache() -> Path:
    """Where the editors' Mesa shader cache lives: the machine's shared MCP cache when there is one
    (JASPER_MCP_SHARED_BUILD_CACHE, a build server's ~/je/mcp-build-cache: every worktree and run of
    the machine), else the checkout's build/.cache/mesa-shader-cache."""
    shared = os.environ.get("JASPER_MCP_SHARED_BUILD_CACHE", "")
    return Path(shared) / "mesa-shader-cache" if shared else REPO / "build" / ".cache" / "mesa-shader-cache"


# JASPER_MCP_HEAP_CHECK=1 (the nightly's MCP shards): glibc's heap checks in each editor, for heap damage
# ASan cannot see (Mesa's llvmpipe is no sanitizer build). check=3 aborts at the first bad free or
# overrun past an allocation's end instead of a later "corrupted double-linked list"; perturb fills
# freed memory with 0xa5 and new memory with 0x5a, so a use after free reads garbage at once. Since
# glibc 2.34 the check lives in libc_malloc_debug.so, which must be preloaded for it to act.
HEAP_CHECK_TUNABLES = "glibc.malloc.check=3:glibc.malloc.perturb=165"
HEAP_CHECK_PRELOAD = "libc_malloc_debug.so.0"


def heap_check_env(env: dict[str, str]) -> dict[str, str]:
    """GLIBC_TUNABLES and LD_PRELOAD of an editor with glibc's heap checks on (JASPER_MCP_HEAP_CHECK=1),
    added to what `env` already has; empty when the variable is off."""
    if not _env_flag("JASPER_MCP_HEAP_CHECK"):
        return {}
    return {"GLIBC_TUNABLES": ":".join(t for t in (env.get("GLIBC_TUNABLES", ""), HEAP_CHECK_TUNABLES) if t),
            "LD_PRELOAD": " ".join(p for p in (HEAP_CHECK_PRELOAD, env.get("LD_PRELOAD", "")) if p)}


def graphics_record() -> list[str]:
    """What the editors render with, as "key: value" lines (tools/ci/mcp_shard.sh appends them to the
    shard's mcp-build-ids.txt, through JASPER_MCP_GRAPHICS_RECORD): the Mesa package, glxinfo's renderer
    and OpenGL version on a private Xvfb with the editors' LP_NUM_THREADS, GALLIUM_DRIVER when set, the
    machine's CPUs and the share of them this run may use, and the heap checks when on. What cannot be
    read says why; nothing here raises."""
    lines = []
    try:
        version = subprocess.run(["dpkg-query", "-W", "-f=${Version}", "libgl1-mesa-dri"],
                                 capture_output=True, text=True, timeout=20).stdout.strip()
        lines.append(f"mesa: libgl1-mesa-dri {version or 'not installed'}")
    except (OSError, subprocess.SubprocessError) as error:
        lines.append(f"mesa: unknown ({error})")
    threads = os.environ.get("LP_NUM_THREADS") or str(render_threads() or "")
    env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY")}
    env["LIBGL_ALWAYS_SOFTWARE"] = "1"
    if threads:
        env["LP_NUM_THREADS"] = threads
    xvfb = Xvfb("64x64x24")
    found = {}
    try:
        env["DISPLAY"] = xvfb.start()
        out = subprocess.run(["glxinfo", "-B"], env=env, capture_output=True, text=True, timeout=60).stdout
        for line in out.splitlines():
            key, _, value = line.strip().partition(": ")
            if key in ("OpenGL renderer string", "OpenGL core profile version string", "OpenGL version string"):
                found.setdefault("renderer" if "renderer" in key else "gl", value.strip())
    except (HarnessError, OSError, subprocess.SubprocessError) as error:
        found.setdefault("renderer", f"unknown ({error})")
    finally:
        xvfb.stop()
    lines.append(f"renderer: {found.get('renderer', 'unknown (glxinfo named none)')}")
    if "gl" in found:
        lines.append(f"gl: {found['gl']}")
    lines.append(f"LP_NUM_THREADS: {threads or 'unset (Mesa: a thread per CPU)'}")
    if os.environ.get("GALLIUM_DRIVER"):
        lines.append(f"GALLIUM_DRIVER: {os.environ['GALLIUM_DRIVER']}")
    lines.append(f"cpus: {os.cpu_count()} (this run may use {cpu_allowance()})")
    heap = heap_check_env({})
    if heap:
        lines.append("heap check: " + " ".join(f"{k}={v}" for k, v in heap.items()))
    return lines


def perf_slack() -> float:
    """The factor wall-clock budgets are enforced with: JASPER_MCP_PERF_SLACK, 0 (not enforced)
    unless set. A shared build server's load alone misses them, so a functional run asserts the
    behaviour and prints the times; the benchmark run on a quiet server enforces them."""
    try:
        return max(0.0, float(os.environ.get("JASPER_MCP_PERF_SLACK", "") or 0))
    except ValueError:
        return 0.0


def over_budget(what: str, measured: dict[str, float], budget: float, unit: str = "s") -> dict[str, float]:
    """Prints `[bench] what: name value, ... (budget B)` and returns the measures over budget x
    perf_slack(): always empty in a functional run (perf_slack() 0), for the benchmark run to fail
    on. The measures and the budget are in `unit`."""
    shown = ", ".join(f"{name} {value:.4g} {unit}" for name, value in measured.items())
    slack = perf_slack()
    enforced = f", enforced x{slack:g}" if slack > 0 else ", not enforced"
    print(f"     [bench] {what}: {shown} (budget {budget:g} {unit}{enforced})", flush=True)
    if slack <= 0:
        return {}
    return {name: value for name, value in measured.items() if value > budget * slack}


# ---------------------------------------------------------------------------
# Editor


def _env_flag(name: str) -> bool:
    return os.environ.get(name, "") not in ("", "0", "false", "no")


# Tools that run game frames (wait, send_input, play step): the editor ends them when the game stops
# advancing, so the client only guards against a hung editor (Editor.call_raw)
FRAME_TOOLS = frozenset({"wait", "send_input", "play"})
FRAME_CALL_TIMEOUT = 3600.0

# The test the runner is running (run_tests.py sets it), for JASPER_MCP_CALL_LOG
current_test = ""

# What each stdio editor this process started cost besides its tests, in seconds (run_tests.py reports
# it per file): "scratch" the scratch directory and project copy, "start" from there to the tool list,
# "first_call" the first tool call (it waits for the project to load), "close" the shutdown and cleanup
editor_timings: list[dict[str, Any]] = []


def _log_call(label: str, tool: str, args: dict | None, seconds: float, error: bool) -> None:
    """One line of JASPER_MCP_CALL_LOG (a profile of where the tests' time goes)."""
    root = os.environ.get("JASPER_MCP_CALL_LOG")
    if not root:
        return
    with contextlib.suppress(OSError, TypeError, ValueError):
        text = json.dumps(args or {}, default=str, sort_keys=True)
        line = json.dumps({"test": current_test, "editor": label, "tool": tool, "seconds": round(seconds, 3),
                           "error": error, "args": text[:300], "t": round(time.time(), 3)})
        Path(root).mkdir(parents=True, exist_ok=True)
        with open(Path(root) / f"{(current_test.split('::')[0] or label).removesuffix('.py')}.jsonl", "a") as f:
            f.write(line + "\n")


class Editor:
    """One editor driven over MCP. Use as `async with Editor(...) as ed:`.

    project   project dir or project.yaml to copy (default: JASPER_FIXTURE / build/fixture-unity)
    create    start with a new empty project (`mcp --create <scratch>/project --name <name>`)
    url       attach to a running editor over Streamable HTTP instead of launching one
    token     bearer token for url mode (default JASPER_MCP_TOKEN)
    scratch_prefix  name prefix of the scratch directory (e.g. non-ASCII, to test such paths)
    xvfb      "editor"  (default) pass --headless with DISPLAY unset: the editor spawns its Xvfb
              "harness" the harness spawns `Xvfb -displayfd` and sets DISPLAY
              "none"    inherit the caller's DISPLAY (a visible editor on a desktop)
    command   editor command (default: editor_command()); fake=True uses tools/mcp/fake_server.py
    extra_args  appended to the `mcp` command line
    env       extra environment variables of the editor (stdio mode)
    settings  extra top-level keys of the scratch settings.yaml (stdio mode), e.g. {"mcp": {...}}
    startup_timeout  seconds for the editor to answer initialize
    call_timeout     default seconds per tool call
    keep      keep the scratch dir even on success
    ui_probe  the editor writes the rectangles of the widgets it names (editor/util/UIProbe.h), read
              by ui_items() / ui_rect(): UI tests click widgets wherever the layout puts them
    open_last start without --project: the editor opens the copy as settings.yaml's last project
    stderr_events  observe lines from the local editor without waking it
    """

    def __init__(self, project: str | Path | None = None, *, create: bool = False, name: str = "Scratch",
                 url: str | None = None, token: str | None = None, xvfb: str | None = None,
                 command: list[str] | None = None, fake: bool | None = None,
                 extra_args: list[str] | None = None, env: dict[str, str] | None = None,
                 settings: dict[str, Any] | None = None, startup_timeout: float = 180.0,
                 call_timeout: float = 300.0, keep: bool | None = None, label: str = "",
                 scratch_prefix: str | None = None, ui_probe: bool = False, open_last: bool = False,
                 stderr_events: bool = False):
        if url is None and project is None and not create and os.environ.get("JASPER_MCP_URL"):
            url = os.environ["JASPER_MCP_URL"]
        if fake is None:
            fake = _env_flag("JASPER_FAKE")
        self.project_src = project
        self.create = create
        self.name = name
        self.url = url
        self.token = token or os.environ.get("JASPER_MCP_TOKEN")
        self.xvfb_mode = xvfb or os.environ.get("JASPER_XVFB", "editor")
        if self.xvfb_mode not in ("editor", "harness", "none"):
            raise HarnessError(f"xvfb must be editor, harness or none, not {self.xvfb_mode!r}")
        self.command = command or (fake_editor_command() if fake else None)
        self.extra_args = extra_args or []
        self.extra_env = env or {}
        self.extra_settings = settings or {}
        self.startup_timeout = startup_timeout
        self.call_timeout = call_timeout
        self.keep = _env_flag("JASPER_KEEP_SCRATCH") if keep is None else keep
        self.label = label
        self.scratch_prefix = scratch_prefix
        self.ui_probe = ui_probe
        self.open_last = open_last
        self.stderr_events = asyncio.Event() if stderr_events else None

        self.scratch: Scratch | None = None
        self.session: ClientSession | None = None
        self.init_result: Any = None
        self.instructions: str = ""
        self.tool_list: list[Any] = []
        self.failed = False
        # the runner's hang guard (run_tests.py) measures the time without a tool call in flight
        self.in_flight = 0
        self.last_activity = time.monotonic()
        self._stack: contextlib.AsyncExitStack | None = None
        self._xvfb: Xvfb | None = None
        # the editor process (stdio only) and whether the harness is stopping it (lost_report)
        self._process = None
        # why its exit was a crash, once close() has seen it end ("" none: exit_crash)
        self.exit_crash = ""
        self._stopping = False
        # when the harness began closing it (wall clock: a report's mtime is compared with it)
        self._closing_since: float | None = None
        self._stderr_file = None
        self._console_cursor: Any = None
        # whether a failed test's runner saved this editor's logs already (save_failed_logs)
        self._logs_saved = False
        self.timing: dict[str, Any] | None = None

    # -- lifecycle ---------------------------------------------------------

    @property
    def project(self) -> Path | None:
        """The scratch project directory (stdio mode)."""
        return self.scratch.project if self.scratch else None

    async def __aenter__(self) -> "Editor":
        try:
            await self.start()
        except BaseException:
            self.failed = True
            await self.close()
            raise
        return self

    async def __aexit__(self, exc_type, exc, tb) -> None:
        if exc_type is not None and not issubclass(exc_type, Skip):
            self.failed = True
        await self.close()
        # a test's own editor: its crash at exit fails the test (the file's editor: run_tests.py)
        if self.exit_crash and exc_type is None:
            raise TestFailure(self.exit_crash)

    async def start(self) -> None:
        started = time.monotonic()
        self._stack = contextlib.AsyncExitStack()
        if self.url:
            from mcp.client.streamable_http import create_mcp_http_client, streamable_http_client
            headers = {"Authorization": f"Bearer {self.token}"} if self.token else None
            http = await self._stack.enter_async_context(create_mcp_http_client(headers=headers))
            streams = await self._stack.enter_async_context(streamable_http_client(self.url, http_client=http))
        else:
            extra = {"prefix": self.scratch_prefix} if self.scratch_prefix else {}
            self.scratch = Scratch.make(self.project_src, create=self.create, settings=self.extra_settings, **extra)
            scratch_seconds = time.monotonic() - started
            display = None
            inherit = self.xvfb_mode == "none"
            if self.xvfb_mode == "harness":
                self._xvfb = Xvfb()
                display = self._xvfb.start()
            extra_env = self.extra_env
            if extra_env and extra_env.get(build_cache.ENGINE_LIBRARY):
                # (a compile test's editor, compile_env: the release's engine library may still be on its way)
                with self.busy():
                    extra_env = await asyncio.to_thread(build_cache.release_engine_library_env, extra_env)
            argv, env, cwd = launch_spec(
                self.scratch, create=self.create, name=self.name, command=self.command,
                display=display, extra_args=self.extra_args, inherit_display=inherit, extra_env=extra_env,
                ui_probe=self.ui_probe, open_last=self.open_last)
            self.argv = argv
            self._stderr_file = open(self.scratch.stderr_log, "w", buffering=1)
            params = StdioServerParameters(command=argv[0], args=argv[1:], env=env, cwd=str(cwd))
            errlog = self._stderr_file
            if self.stderr_events is not None:
                errlog = self._stack.enter_context(self._observe_stderr())
            spawned: list = []
            token = _spawn_sink.set(spawned)
            try:
                streams = await self._stack.enter_async_context(stdio_client(params, errlog=errlog))
            finally:
                _spawn_sink.reset(token)
            self._process = spawned[0] if spawned else None
        read, write = streams[0], streams[1]
        self.session = await self._stack.enter_async_context(
            ClientSession(read, write, read_timeout_seconds=self.call_timeout))
        try:
            self.init_result = await asyncio.wait_for(self.session.initialize(), self.startup_timeout)
        except asyncio.TimeoutError:
            raise HarnessError(
                f"editor did not answer initialize within {self.startup_timeout}s\n" + self._tail_block())
        except Exception as e:  # noqa: BLE001 - the editor died or wrote garbage
            raise HarnessError(f"initialize failed: {e!r}\n" + await self.lost_report("initialize")) from e
        self.instructions = self.session.instructions or ""
        await self.tools()
        if self.scratch:
            self.timing = {"test": current_test, "scratch": round(scratch_seconds, 3),
                           "start": round(time.monotonic() - started, 3), "first_call": None, "first_tool": None,
                           "close": None}
            editor_timings.append(self.timing)
        await self._check_device()

    async def _check_device(self) -> None:
        """JASPER_MCP_EXPECT_DEVICE (the runner sets it on the GPU lane's server: "NVIDIA" for a GPU
        chunk's editors, "llvmpipe" for the others): the editor renders on that device, or it does
        not start (a test of the lane never runs on llvmpipe unnoticed, nor a golden on the GPU)."""
        expected = os.environ.get("JASPER_MCP_EXPECT_DEVICE", "")
        if not expected or self.url or not self.has_tool("get_render_stats"):
            return
        device = ""
        for _ in range(3):
            stats = await self.call("get_render_stats")
            device = str((stats.get("gpu") or {}).get("device") or "")
            if device:
                break
            await self.call("wait", frames=2)
        if expected.lower() not in device.lower():
            raise HarnessError(f"the editor renders on {device or 'an unnamed device'!r}, not on {expected!r} "
                               "(JASPER_MCP_EXPECT_DEVICE)\n" + self._tail_block())

    async def close(self) -> None:
        started = time.monotonic()
        # a call still in flight now loses its editor to the harness, not to a crash
        self._stopping = True
        if self._closing_since is None:
            self._closing_since = time.time()
        # (an editor gone before its close went during a test, which says so: lost_report)
        process = self._process
        running = process is not None and process.returncode is None
        if self._stack:
            stack, self._stack = self._stack, None
            with contextlib.suppress(Exception):
                await stack.aclose()
        self.session = None
        label = current_test or self.label
        if running and self.scratch:
            if process.returncode is None:
                with contextlib.suppress(Exception):
                    await asyncio.wait_for(process.wait(), 5.0)
            self.exit_crash = exit_crash(process.returncode, self.scratch.root / "reports", self._closing_since)
            if self.exit_crash:
                self.failed = True
                label = exit_crash_test(label)
        if self._xvfb:
            self._xvfb.stop()
            self._xvfb = None
        if self._stderr_file:
            self._stderr_file.close()
            self._stderr_file = None
        if self.scratch:
            self.scratch.save_crash_reports(label, self.failed, self._closing_since)
            if self.failed and (not self._logs_saved or self.exit_crash):
                self.scratch.save_failed_logs(label)
            if self.failed or self.keep:
                print(f"[harness] scratch kept: {self.scratch.root}", file=sys.stderr)
            else:
                self.scratch.remove()
        if self.timing is not None and self.timing["close"] is None:
            self.timing["close"] = round(time.monotonic() - started, 3)

    # -- tools -------------------------------------------------------------

    async def tools(self, groups: str | list[str] | None = "all") -> list[Any]:
        """tools/list (all pages). Items are mcp Tool objects (.name, .description, .input_schema, .meta).

        groups: the tool groups to list (params._meta["jasper/groups"]): "all" (default: every
        registered tool, so tests never need tool_groups first), a list of group names, or None
        for what the session lists by default (core plus the groups it enabled)."""
        tools: list[Any] = []
        cursor = None
        meta = {"jasper/groups": groups} if groups is not None else None
        while True:
            params = types.PaginatedRequestParams(cursor=cursor, _meta=meta) if cursor or meta else None
            r = await self.session.list_tools(params=params)
            tools += list(r.tools)
            cursor = getattr(r, "next_cursor", None)
            if not cursor:
                break
        if groups == "all":
            self.tool_list = tools
        return tools

    @property
    def tool_names(self) -> set[str]:
        return {t.name for t in self.tool_list}

    def has_tool(self, name: str) -> bool:
        return name in self.tool_names

    def tool(self, name: str) -> Any:
        for t in self.tool_list:
            if t.name == name:
                return t
        return None

    def require_tools(self, *names: str) -> None:
        """Skip the test unless every tool exists (for features not built yet)."""
        missing = [n for n in names if not self.has_tool(n)]
        if missing:
            skip("tool(s) not available yet: " + ", ".join(missing))

    async def call_raw(self, tool: str, args: dict | None = None, *, timeout: float | None = None,
                       progress=None) -> CallResult:
        """tools/call; returns the CallResult whatever isError is. JSON-RPC errors raise ProtocolError.

        The tools that run game frames (FRAME_TOOLS) take as long as their frames take: the editor
        ends them itself when the game stops advancing (60 s without a frame), so their default
        client timeout is FRAME_CALL_TIMEOUT, a guard against a hung editor only. However slowly a
        loaded machine renders, a wait for N frames is never cut short here."""
        if not self.session:
            raise HarnessError("editor is not running")
        if timeout is None:
            timeout = max(self.call_timeout, FRAME_CALL_TIMEOUT) if tool in FRAME_TOOLS else self.call_timeout
        self.in_flight += 1
        started, error = time.monotonic(), True
        try:
            r = await self.session.call_tool(
                tool, args or {}, read_timeout_seconds=timeout, progress_callback=progress)
            error = bool(getattr(r, "is_error", False))
        except MCPError as e:
            lost = ""
            if getattr(e, "code", None) in (CONNECTION_CLOSED, REQUEST_TIMEOUT):
                lost = await self.lost_report(f"tools/call {tool}", time.monotonic() - started,
                                              timed_out=getattr(e, "code", None) == REQUEST_TIMEOUT, timeout=timeout)
            raise ProtocolError(f"tools/call {tool}", e, lost) from e
        finally:
            self.in_flight -= 1
            self.last_activity = time.monotonic()
            _log_call(self.label, tool, args, self.last_activity - started, error)
            if self.timing is not None and self.timing["first_call"] is None:
                self.timing.update(first_call=round(self.last_activity - started, 3), first_tool=tool)
        return CallResult.from_mcp(tool, r)

    def idle_seconds(self) -> float:
        """Seconds since the last tool call ended; 0 while one is in flight."""
        return 0.0 if self.in_flight else time.monotonic() - self.last_activity

    @contextlib.contextmanager
    def busy(self):
        """Work with a timeout of its own that drives this editor some other way (a CLI run
        attached to it, polling a build for minutes) counts as a call in flight: the runner's hang
        guard (TIMEOUT) does not cut it short."""
        self.in_flight += 1
        try:
            yield
        finally:
            self.in_flight -= 1
            self.last_activity = time.monotonic()

    async def call(self, tool: str, _args: dict | None = None, *, expect_error: bool = False,
                   timeout: float | None = None, **args: Any) -> Any:
        """Call a tool and return its value (structuredContent, else JSON-parsed text, else text).

        Raises ToolError on isError (unless expect_error=True, which returns the error message and
        fails the test when the call succeeds). Arguments come as keywords or a dict (for names
        that are Python keywords or clash with `timeout`/`expect_error`).
        """
        merged = dict(_args or {})
        merged.update(args)
        r = await self.call_raw(tool, merged, timeout=timeout)
        if expect_error:
            if not r.is_error:
                self.fail(f"{tool} was expected to fail but returned: {r.text[:500]}")
            return r.text
        if r.is_error:
            raise ToolError(tool, r.text, r)
        return r.value

    async def batch(self, calls: list[tuple[str, dict]] | list[dict], *, undo_group: bool = False,
                    stop_on_error: bool = True) -> Any:
        """The `batch` tool: calls as [(tool, args)] or [{"tool":..., "arguments":...}]. Returns its
        structuredContent (results, succeeded, failed) also when a call failed, which makes the batch
        an error result: check `failed`."""
        norm = [c if isinstance(c, dict) else {"tool": c[0], "arguments": c[1]} for c in calls]
        r = await self.call_raw("batch", {"calls": norm, "undo_group": undo_group, "stop_on_error": stop_on_error})
        if r.is_error and not (isinstance(r.structured, dict) and "results" in r.structured):
            raise ToolError("batch", r.text, r)
        return r.value

    async def screenshot(self, view: str = "game", path: str | Path | None = None, **args: Any) -> bytes:
        """Call the screenshot tool and save its first image to `path` (default scratch/<view>.png).

        Returns the image bytes. Fails the test when the result holds no image.
        """
        self.require_tools("screenshot")
        r = await self.call_raw("screenshot", {"view": view, **args})
        if r.is_error:
            raise ToolError("screenshot", r.text, r)
        if not r.images:
            self.fail(f"screenshot returned no image content: {r.text[:300]}")
        data, mime = r.images[0]
        if path is None:
            base = self.scratch.root if self.scratch else Path(tempfile.gettempdir())
            path = base / f"{view}.png"
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        Path(path).write_bytes(data)
        if mime == "image/png" and not data.startswith(b"\x89PNG\r\n\x1a\n"):
            self.fail("screenshot said image/png but the data is not a PNG")
        return data

    def ui_items(self) -> dict[str, list[float]]:
        """The widgets the editor drew whole in its last frame, {name: [x0, y0, x1, y1]} in editor
        window pixels (Editor(ui_probe=True); {} before the first frame or without it)."""
        if not self.scratch:
            return {}
        path = self.scratch.root / "ui-probe.json"
        with contextlib.suppress(OSError, ValueError):
            return json.loads(path.read_text()).get("items", {})
        return {}

    def ui_probe_state(self) -> dict:
        """The whole UI probe of the editor's last frame: {"frame", "items", "clipped": {name: [x0, y0, x1, y1,
        visible area x0, y0, x1, y1]}, "scroll": {name: [y, max_y]}} ({} before the first frame or without ui_probe)."""
        if not self.scratch:
            return {}
        path = self.scratch.root / "ui-probe.json"
        with contextlib.suppress(OSError, ValueError):
            return json.loads(path.read_text())
        return {}

    async def ui_rect(self, name: str, timeout: float = 10.0) -> list[float] | None:
        """A widget's rectangle once the editor draws it whole (None after timeout seconds)."""
        from ui_input import frames

        async def drawn():
            while not (rect := self.ui_items().get(name)):
                await frames(self)
            return rect

        drawing = asyncio.create_task(drawn())
        try:
            return await asyncio.wait_for(drawing, timeout)
        except asyncio.TimeoutError:
            if not drawing.cancelled():
                raise  # a failed editor call, not the widget's deadline
            return self.ui_items().get(name)

    async def console_since(self, since: Any = "last", **args: Any) -> list[dict]:
        """Console entries newer than `since` (a cursor). "last" (default) continues from the previous
        console_since() call, None reads from the start. Returns a list of entries (dicts with at least
        `message`); remembers the returned cursor."""
        self.require_tools("read_console")
        if since == "last":
            since = self._console_cursor
        a = dict(args)
        if since is not None:
            a["since"] = since
        result = await self.call("read_console", a)
        self._console_cursor = result["next_cursor"]
        return result["entries"]

    async def ping(self) -> None:
        await self.session.send_ping()

    # -- stderr and assertions ----------------------------------------------

    def exit_state(self) -> str:
        """What became of the editor process: running, exited with a code, killed by a signal, or
        stopped by the harness ("" when attached over HTTP: no process of ours)."""
        process = self._process
        if process is None:
            return ""
        code = process.returncode
        by_harness = " by the harness (Editor.close, a test's teardown or the runner's timeout)" if self._stopping else ""
        if code is None:
            if self._stopping:
                return f"it was being stopped{by_harness} (pid {process.pid})"
            return (f"it is still running (pid {process.pid}): the connection closed without the editor exiting "
                    "(it closed its protocol stream, or the harness's pipe broke)")
        if code >= 0:
            return f"it exited with code {code}" + (f", stopped{by_harness}" if self._stopping else "")
        try:
            name = signal.Signals(-code).name
        except ValueError:
            name = f"signal {-code}"
        if self._stopping:
            return f"it was killed by {name}{by_harness}"
        why = " (no crash handler runs: a kill -9 or the kernel's out-of-memory killer)" if -code == signal.SIGKILL else ""
        return f"it was killed by {name}{why}"

    def _redact(self, text: str) -> str:
        # the scratch HOME and the user's home: neither belongs in a report
        if self.scratch:
            text = text.replace(str(self.scratch.home), "<scratch home>")
        home = os.path.expanduser("~")
        return text.replace(home, "~") if home not in ("", "/") else text

    async def lost_report(self, what: str, seconds: float | None = None, *, timed_out: bool = False,
                          timeout: float | None = None) -> str:
        """Why the editor stopped answering `what` (#706): its exit code or signal (or that it still
        runs), whether the harness was stopping it, the crash and hang lines it printed, and the last
        lines of its stderr and editor.log. Bounded (LOST_TAIL_LINES a log)."""
        process = self._process
        if process is not None and process.returncode is None and not timed_out:
            # the closed pipe comes before the event loop reaps the process
            with contextlib.suppress(asyncio.TimeoutError):
                await asyncio.wait_for(process.wait(), 3.0)
        took = f" ({seconds:.1f} s in flight)" if seconds is not None else ""
        if timed_out:
            head = f"the editor did not answer {what} within {timeout:.0f} s"
        else:
            head = f"the editor connection was lost during {what}{took}"
        state = self.exit_state()
        lines = [head + (": " + state if state else " (attached over HTTP: no process to inspect)")]
        stderr = self.stderr_text()
        log_path = self.scratch.root / "editor.log" if self.scratch else None
        log = log_path.read_text(errors="replace") if log_path and log_path.exists() else ""
        for line in (stderr + "\n" + log).splitlines():
            if "JASPERENGINE CRASH:" in line or "JASPERENGINE HANG:" in line:
                entry = "  " + line.strip()[:400]
                if entry not in lines:
                    lines.append(entry)
        if stderr:
            tail = "\n".join(stderr.splitlines()[-LOST_TAIL_LINES:])
            lines.append(f"--- editor stderr tail ({self.scratch.stderr_log}) ---\n{tail}\n--- end ---")
        if log:
            tail = "\n".join(log.splitlines()[-LOST_TAIL_LINES:])
            lines.append(f"--- editor.log tail ({log_path}) ---\n{tail}\n--- end ---")
        return self._redact("\n".join(lines))

    def stderr_tail(self, lines: int = 40) -> str:
        """The last lines the editor wrote to stderr ("" when attached over HTTP)."""
        if not self.scratch or not self.scratch.stderr_log.exists():
            return ""
        if self._stderr_file:
            with contextlib.suppress(Exception):
                self._stderr_file.flush()
        text = self.scratch.stderr_log.read_text(errors="replace")
        return "\n".join(text.splitlines()[-lines:])

    @contextlib.contextmanager
    def _observe_stderr(self):
        # Entered before the stdio client, so the editor exits before the writer closes.
        loop = asyncio.get_running_loop()
        reader, writer = os.pipe()
        end = b"\0end of editor stderr\n"

        def tee():
            with os.fdopen(reader, "rb") as stream:
                for line in stream:
                    if line.endswith(end):
                        self._stderr_file.buffer.write(line[:-len(end)])
                        return
                    self._stderr_file.buffer.write(line)
                    self._stderr_file.flush()
                    loop.call_soon_threadsafe(self.stderr_events.set)

        worker = threading.Thread(target=tee)
        worker.start()
        try:
            with os.fdopen(writer, "wb") as target:
                try:
                    yield target
                finally:
                    # A launched child may still hold a writer after the editor exits.
                    target.write(end)
        finally:
            worker.join()

    async def wait_for_stderr(self, ready):
        """Check the whole log after each change. Arm before reading to catch a concurrent write."""
        while True:
            self.stderr_events.clear()
            if ready(self.stderr_text()):
                return
            await self.stderr_events.wait()

    def stderr_text(self) -> str:
        if not self.scratch or not self.scratch.stderr_log.exists():
            return ""
        return self.scratch.stderr_log.read_text(errors="replace")

    def _tail_block(self, lines: int = 40) -> str:
        tail = self.stderr_tail(lines)
        where = f" ({self.scratch.stderr_log})" if self.scratch else ""
        return f"--- editor stderr tail{where} ---\n{tail}\n--- end ---" if tail else "(no editor stderr)"

    def fail(self, message: str) -> None:
        self.failed = True
        raise TestFailure(message + "\n" + self._tail_block())

    def save_failed_logs(self, test: str) -> None:
        """The runner's, when `test` failed on this editor while it lives on: its logs as they are now
        (JASPER_MCP_LOG_DIR), so its close does not save them again under a later test's name."""
        if not self.scratch:
            return
        if self._stderr_file:
            with contextlib.suppress(Exception):
                self._stderr_file.flush()
        self.scratch.save_failed_logs(test)
        self._logs_saved = True

    def check(self, cond: Any, message: str = "check failed") -> None:
        if not cond:
            self.fail(message)

    def check_eq(self, actual: Any, expected: Any, message: str = "") -> None:
        if actual != expected:
            self.fail(f"{message + ': ' if message else ''}expected {expected!r}, got {actual!r}")

    def check_in(self, needle: Any, haystack: Any, message: str = "") -> None:
        if needle not in haystack:
            shown = repr(haystack)
            self.fail(f"{message + ': ' if message else ''}{needle!r} not in {shown[:800]}")

    async def check_error(self, tool: str, _args: dict | None = None, *, contains: str | None = None,
                          **args: Any) -> str:
        """Call a tool that must fail (isError or JSON-RPC error); returns the message."""
        try:
            msg = await self.call(tool, _args, expect_error=True, **args)
        except ProtocolError as e:
            msg = str(e)
        if contains and contains.lower() not in msg.lower():
            self.fail(f"{tool} error should mention {contains!r}: {msg[:500]}")
        return msg

    async def check_alive(self, timeout: float = 15.0) -> None:
        """Fail unless the editor still answers ping."""
        if self.session is None:
            self.fail("editor session is closed")
        try:
            await asyncio.wait_for(self.session.send_ping(), timeout)
        except Exception as e:  # noqa: BLE001
            self.fail(f"editor does not answer ping: {e!r}")


# ---------------------------------------------------------------------------
# Raw stdio access (protocol-level tests)


class RawEditor:
    """The editor launched as a plain subprocess speaking newline-delimited JSON-RPC on stdio,
    with no MCP client in between. For protocol tests (stdout purity, version negotiation).

        async with RawEditor() as raw:
            raw.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {...}})
            msg = await raw.response(1)          # waits for the response with id 1
        raw.lines   # every stdout line seen, raw.bad_lines: those that are not JSON-RPC 2.0
    """

    def __init__(self, project: str | Path | None = None, *, create: bool = False, name: str = "Scratch",
                 xvfb: str | None = None, command: list[str] | None = None, keep: bool | None = None,
                 extra_args: list[str] | None = None, env: dict[str, str] | None = None,
                 settings: dict[str, Any] | None = None):
        self.project_src, self.create, self.name = project, create, name
        self.extra_env = env or {}
        self.extra_settings = settings or {}
        self.xvfb_mode = xvfb or os.environ.get("JASPER_XVFB", "editor")
        self.command = command
        self.extra_args = extra_args or []
        self.keep = _env_flag("JASPER_KEEP_SCRATCH") if keep is None else keep
        self.scratch: Scratch | None = None
        self.proc: asyncio.subprocess.Process | None = None
        self.lines: list[str] = []
        self.bad_lines: list[str] = []
        self.messages: list[dict] = []
        self.failed = False
        self._xvfb: Xvfb | None = None
        self._stderr = None
        self._reader: asyncio.Task | None = None
        self._new = asyncio.Event()

    async def __aenter__(self) -> "RawEditor":
        self.scratch = Scratch.make(self.project_src, create=self.create, settings=self.extra_settings)
        display = None
        if self.xvfb_mode == "harness":
            self._xvfb = Xvfb()
            display = self._xvfb.start()
        argv, env, cwd = launch_spec(self.scratch, create=self.create, name=self.name, command=self.command,
                                     display=display, extra_args=self.extra_args,
                                     inherit_display=self.xvfb_mode == "none", extra_env=self.extra_env)
        self._stderr = open(self.scratch.stderr_log, "w")
        self.proc = await asyncio.create_subprocess_exec(
            *argv, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, stderr=self._stderr,
            env=env, cwd=str(cwd), start_new_session=True, limit=64 * 1024 * 1024)
        self._reader = asyncio.create_task(self._read())
        self._reader.add_done_callback(lambda _: self._new.set())
        return self

    async def _read(self) -> None:
        assert self.proc and self.proc.stdout
        while True:
            line = await self.proc.stdout.readline()
            if not line:
                break
            text = line.decode("utf-8", errors="replace").rstrip("\n")
            self.lines.append(text)
            try:
                msg = json.loads(text)
                if not isinstance(msg, dict) or msg.get("jsonrpc") != "2.0":
                    raise ValueError("not a JSON-RPC 2.0 object")
                self.messages.append(msg)
            except ValueError:
                self.bad_lines.append(text)
            self._new.set()

    def send(self, msg: dict | str) -> None:
        data = msg if isinstance(msg, str) else json.dumps(msg)
        assert self.proc and self.proc.stdin
        self.proc.stdin.write(data.encode() + b"\n")

    async def response(self, id: Any, timeout: float = 180.0) -> dict:
        """Wait for the JSON-RPC response with this id."""
        deadline = time.monotonic() + timeout
        while True:
            for m in self.messages:
                if m.get("id") == id and ("result" in m or "error" in m):
                    return m
            if self._reader.done():
                self._reader.result()  # propagate a read error before diagnosing a clean EOF
                # the closed pipe comes before the exit status: give it a moment
                with contextlib.suppress(asyncio.TimeoutError):
                    await asyncio.wait_for(self.proc.wait(), 3.0)
                raise HarnessError(f"editor closed stdout before answering id {id}: {self.exit_state()}\n{self.stderr_tail()}")
            left = deadline - time.monotonic()
            if left <= 0:
                raise HarnessError(f"no response to id {id} within {timeout}s: {self.exit_state()}\n{self.stderr_tail()}")
            self._new.clear()
            with contextlib.suppress(asyncio.TimeoutError):
                await asyncio.wait_for(self._new.wait(), left)

    async def initialize(self, version: str = "2025-11-25", id: Any = 1, timeout: float = 180.0) -> dict:
        self.send({"jsonrpc": "2.0", "id": id, "method": "initialize", "params": {
            "protocolVersion": version, "capabilities": {},
            "clientInfo": {"name": "jasper-harness-raw", "version": "1"}}})
        r = await self.response(id, timeout)
        self.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        return r

    async def close_stdin_and_wait(self, timeout: float = 30.0) -> int | None:
        """Close stdin (the MCP shutdown signal) and wait for the editor to exit; None if it didn't."""
        assert self.proc and self.proc.stdin
        with contextlib.suppress(Exception):
            self.proc.stdin.close()
        try:
            return await asyncio.wait_for(self.proc.wait(), timeout)
        except asyncio.TimeoutError:
            return None

    def exit_state(self) -> str:
        """The editor process: still running, or its exit code or signal."""
        code = self.proc.returncode if self.proc else None
        if code is None:
            return f"the editor is still running (pid {self.proc.pid})" if self.proc else "no editor process"
        if code >= 0:
            return f"the editor exited with code {code}"
        try:
            return f"the editor was killed by {signal.Signals(-code).name}"
        except ValueError:
            return f"the editor was killed by signal {-code}"

    def stderr_tail(self, lines: int = 40) -> str:
        if not self.scratch or not self.scratch.stderr_log.exists():
            return ""
        if self._stderr:
            with contextlib.suppress(Exception):
                self._stderr.flush()
        text = self.scratch.stderr_log.read_text(errors="replace")
        return "--- editor stderr tail ---\n" + "\n".join(text.splitlines()[-lines:]) + "\n--- end ---"

    def fail(self, message: str) -> None:
        self.failed = True
        raise TestFailure(message + "\n" + self.stderr_tail())

    async def __aexit__(self, exc_type, exc, tb) -> None:
        if exc_type is not None and not issubclass(exc_type, Skip):
            self.failed = True
        closing_since = time.time()
        if self.proc and self.proc.returncode is None:
            with contextlib.suppress(Exception):
                self.proc.stdin.close()
            # the editor first, its group (the Xvfb it forked) once it has exited: _terminate_editor_first
            for sig, seconds in ((None, 10.0), (signal.SIGTERM, EDITOR_EXIT_SECONDS), (signal.SIGKILL, EDITOR_KILL_SECONDS)):
                if sig is not None:
                    with contextlib.suppress(ProcessLookupError):
                        self.proc.send_signal(sig)
                try:
                    await asyncio.wait_for(self.proc.wait(), seconds)
                    break
                except asyncio.TimeoutError:
                    pass
            with contextlib.suppress(ProcessLookupError):
                os.killpg(self.proc.pid, signal.SIGKILL)
            await self.proc.wait()
        if self._reader:
            with contextlib.suppress(Exception):
                await asyncio.wait_for(self._reader, 5)
        if self._xvfb:
            self._xvfb.stop()
        if self._stderr:
            self._stderr.close()
        if self.scratch:
            self.scratch.save_crash_reports(current_test, self.failed, closing_since)
            if self.failed:
                self.scratch.save_failed_logs(current_test)
            if self.failed or self.keep:
                print(f"[harness] scratch kept: {self.scratch.root}", file=sys.stderr)
            else:
                self.scratch.remove()


# ---------------------------------------------------------------------------
# Raw Streamable HTTP access (transport-level tests)


def free_port() -> int:
    """A TCP port on 127.0.0.1 that nothing listens on right now."""
    import socket
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


@dataclass
class HttpAnswer:
    status: int
    headers: dict[str, str]           # lower-case names
    messages: list[dict]              # JSON-RPC messages of the body (one, or the SSE events)
    body: str

    @property
    def sse(self) -> bool:
        return self.headers.get("content-type", "").startswith("text/event-stream")

    @property
    def response(self) -> dict | None:
        """The JSON-RPC response (the last message with an id)."""
        for m in reversed(self.messages):
            if "id" in m and ("result" in m or "error" in m):
                return m
        return None

    def notifications(self, method: str | None = None) -> list[dict]:
        return [m for m in self.messages if "id" not in m and (method is None or m.get("method") == method)]


class HttpSession:
    """The editor's MCP over Streamable HTTP with no client library in between: one JSON-RPC
    message per POST (http.client), the Mcp-Session-Id kept after initialize.

        http = HttpSession(port)
        http.initialize()
        a = http.request("tools/call", {"name": "tool_groups", "arguments": {}}, sse=True)
        a.sse, a.notifications("notifications/tools/list_changed"), a.response["result"]
    """

    def __init__(self, port: int, *, token: str | None = None, host: str = "127.0.0.1"):
        self.port, self.token, self.host = port, token, host
        self.session_id: str | None = None
        self._next_id = 0

    def post(self, message: dict | str, *, sse: bool = True, headers: dict[str, str] | None = None,
             timeout: float = 120.0) -> HttpAnswer:
        import http.client
        conn = http.client.HTTPConnection(self.host, self.port, timeout=timeout)
        try:
            h = {"Content-Type": "application/json",
                 "Accept": "application/json, text/event-stream" if sse else "application/json"}
            if self.token:
                h["Authorization"] = f"Bearer {self.token}"
            if self.session_id:
                h["Mcp-Session-Id"] = self.session_id
            h.update(headers or {})
            body = message if isinstance(message, str) else json.dumps(message)
            conn.request("POST", "/mcp", body=body.encode(), headers=h)
            r = conn.getresponse()
            text = r.read().decode("utf-8", errors="replace")
            hdrs = {k.lower(): v for k, v in r.getheaders()}
        finally:
            conn.close()
        msgs: list[dict] = []
        if hdrs.get("content-type", "").startswith("text/event-stream"):
            for event in text.replace("\r\n", "\n").split("\n\n"):
                data = "\n".join(line[5:].lstrip() for line in event.split("\n") if line.startswith("data:"))
                if data:
                    msgs.append(json.loads(data))
        elif text.strip():
            with contextlib.suppress(ValueError):
                value = json.loads(text)
                if isinstance(value, dict):
                    msgs.append(value)
        return HttpAnswer(r.status, hdrs, msgs, text)

    def request(self, method: str, params: dict | None = None, *, sse: bool = True,
                timeout: float = 120.0) -> HttpAnswer:
        self._next_id += 1
        msg: dict[str, Any] = {"jsonrpc": "2.0", "id": self._next_id, "method": method}
        if params is not None:
            msg["params"] = params
        return self.post(msg, sse=sse, timeout=timeout)

    def notify(self, method: str, params: dict | None = None) -> HttpAnswer:
        msg: dict[str, Any] = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            msg["params"] = params
        return self.post(msg)

    def initialize(self, version: str = "2025-11-25") -> dict:
        a = self.request("initialize", {"protocolVersion": version, "capabilities": {},
                                        "clientInfo": {"name": "jasper-harness-http", "version": "1"}})
        if a.status != 200 or not a.response or "result" not in a.response:
            raise HarnessError(f"HTTP initialize failed: {a.status} {a.body[:300]}")
        self.session_id = a.headers.get("mcp-session-id")
        self.notify("notifications/initialized")
        return a.response["result"]


async def wait_for_port(port: int, timeout: float = 60.0) -> None:
    """Until something accepts connections on 127.0.0.1:port."""
    import socket
    deadline = time.monotonic() + timeout
    while True:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
            s.settimeout(1.0)
            if s.connect_ex(("127.0.0.1", port)) == 0:
                return
        if time.monotonic() > deadline:
            raise HarnessError(f"nothing listens on port {port} after {timeout}s")
        await asyncio.sleep(0.2)


def tool_meta(tool: Any) -> dict:
    """A listed tool's _meta as a dict ({"jasper/group", "jasper/module"} from this editor)."""
    meta = getattr(tool, "meta", None)
    if meta is None:
        return {}
    if isinstance(meta, dict):
        return meta
    with contextlib.suppress(Exception):
        return dict(meta.model_dump(by_alias=True))
    return {}


# ---------------------------------------------------------------------------
# Result helpers (tolerant of legacy vs new result shapes)


def find_key(value: Any, *keys: str) -> Any:
    """First value of any of `keys` found walking a JSON value depth-first (None if absent)."""
    if isinstance(value, dict):
        for k in keys:
            if k in value:
                return value[k]
        for v in value.values():
            r = find_key(v, *keys)
            if r is not None:
                return r
    elif isinstance(value, list):
        for v in value:
            r = find_key(v, *keys)
            if r is not None:
                return r
    return None


def find_entities(value: Any) -> list[dict]:
    """Every dict in a JSON value that looks like a GameObject entry (has an id/entity_id and a name)."""
    out: list[dict] = []
    if isinstance(value, dict):
        if ("id" in value or "entity_id" in value) and "name" in value:
            out.append(value)
        for v in value.values():
            out += find_entities(v)
    elif isinstance(value, list):
        for v in value:
            out += find_entities(v)
    return out


def entity_id_of(entry: dict) -> Any:
    return entry.get("entity_id", entry.get("id"))
