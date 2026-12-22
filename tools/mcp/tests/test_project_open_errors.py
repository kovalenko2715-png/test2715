"""A project whose project.yaml does not parse is a clean error for every opener; an `mcp --project`
or `--create` that cannot be honoured exits with 2 (project_unavailable) instead of working on a
temporary project.

Project::loadProject's error path refreshes the Project window, whose thumbnail cleanup walked the
project directory with a throwing iterator. For the first project of a run there is no project path
yet, so it threw from inside the catch: the GUI aborted at startup when its last project was broken,
and `mcp --project` reported a filesystem error instead of the parse error.
"""

from __future__ import annotations

import asyncio
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

import harness
from scene_history import SCENE_INPUTS

CI = True
BROKEN = "name: [unclosed\n"
PARSE_ERROR = "Failed to load project YAML"


def check(cond, message: str) -> None:
    if not cond:
        raise AssertionError(message)


def broken_copy(root: Path) -> Path:
    project = root / "broken"
    shutil.copytree(SCENE_INPUTS, project, ignore=shutil.ignore_patterns(".git", ".jasperengine"))
    (project / "project.yaml").write_text(BROKEN)
    return project


async def test_gui_start_with_a_broken_last_project():
    """The GUI editor whose last project's project.yaml does not parse logs the parse error and keeps
    running (on a temporary project), instead of aborting"""
    port = harness.free_port()
    http = {"http_enabled": True, "http_port": port, "http_token": harness.HTTP_TOKEN}
    scratch = harness.Scratch.make(SCENE_INPUTS, settings={"mcp": http})
    xvfb = harness.Xvfb()
    proc = None
    try:
        (scratch.project / "project.yaml").write_text(BROKEN)
        env = dict(os.environ)
        for key in ("XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "WAYLAND_DISPLAY"):
            env.pop(key, None)
        env["DISPLAY"] = xvfb.start()
        env["HOME"] = str(scratch.home)
        # Keep the fallback under this run's own temp directory, separate from the broken project.
        (scratch.root / "tmp").mkdir()
        env["TMPDIR"] = str(scratch.root / "tmp")
        env["LIBGL_ALWAYS_SOFTWARE"] = "1"
        out_log, err_log = scratch.root / "editor.stdout.log", scratch.root / "editor.stderr.log"
        # the editor's log: editor.log beside the settings.yaml it uses (the working directory's)
        editor_log = scratch.root / "editor.log"

        async def fallback_ready():
            # The GUI serves main-thread tools only after it has handled the failed open.
            await harness.wait_for_port(port, timeout=180)
            async with harness.Editor(url=f"http://127.0.0.1:{port}/mcp", token=harness.HTTP_TOKEN) as gui:
                return (await gui.call("editor_status"))["project"]["temporary"]

        with open(out_log, "wb") as out, open(err_log, "wb") as err:
            # the GUI with no argument opens settings.yaml's last project (Scratch.make wrote it)
            proc = subprocess.Popen(harness.editor_command(), cwd=scratch.root, env=env, stdout=out, stderr=err)
            check(await asyncio.wait_for(fallback_ready(), 180), "the GUI opened a temporary project after the error")
            log = editor_log.read_text(errors="replace") if editor_log.exists() else ""
            stderr = err_log.read_text(errors="replace")
            print(f"[open] GUI: running {proc.poll() is None}; editor.log tail:\n" + "\n".join(log.splitlines()[-6:]) +
                  "\nstderr tail:\n" + "\n".join(stderr.splitlines()[-6:]))
            check(PARSE_ERROR in log + stderr, "the parse error was logged: " + log[-2000:] + stderr[-2000:])
            check(proc.poll() is None, f"the editor still runs after the error (exit {proc.returncode}): " + stderr[-2000:])
            check("terminate called" not in stderr and "filesystem error" not in log + stderr, "no exception escaped: " + stderr[-2000:])
    finally:
        if proc is not None and proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(30)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        xvfb.stop()
        scratch.remove()


def mcp_start(scratch: harness.Scratch, create: bool) -> subprocess.CompletedProcess:
    """`<editor> mcp --project|--create <scratch.project> --headless`, stdin held open: it must exit on its own"""
    argv, env, cwd = harness.launch_spec(scratch, create=create)
    proc = subprocess.Popen(argv, cwd=str(cwd), env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
    try:
        out, err = proc.communicate(timeout=180)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, err = proc.communicate()
        raise AssertionError(f"{' '.join(argv)} kept running on a project it could not open; stderr:\n{err[-3000:]}")
    return subprocess.CompletedProcess(argv, proc.returncode, out, err)


async def test_mcp_project_that_does_not_parse():
    """`mcp --project` on a project.yaml that does not parse exits with 2 and the parse error as
    project_unavailable (#58: it opened an empty temporary project and kept running, exit 0), and so
    does a one-shot `call --project` on it"""
    root = Path(tempfile.mkdtemp(prefix="jasper-open-"))
    try:
        project = broken_copy(root)
        (root / "home").mkdir()
        scratch = harness.Scratch(root=root, project=project, home=root / "home", stderr_log=root / "editor.stderr.log")
        run = mcp_start(scratch, create=False)
        lines = [line for line in run.stderr.splitlines() if line.startswith("[mcp] project_unavailable: could not open the project at")]
        print(f"[open] mcp: exit {run.returncode} {lines}")
        check(run.returncode == 2, f"exit 2, got {run.returncode}:\n{run.stderr[-2000:]}")
        check(len(lines) == 1 and PARSE_ERROR in lines[0] and "filesystem" not in lines[0], f"the open error: {lines}")
        check(not run.stdout.strip(), f"nothing on the protocol stream: {run.stdout[:500]}")
        check("Opened project" not in run.stderr, "no project opened:\n" + run.stderr[-2000:])

        cwd = root / "cli"
        cwd.mkdir()
        env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "JASPER_MCP_URL")}
        env["HOME"] = str(root / "home")
        call = subprocess.run(harness.editor_command() + ["call", "--project", str(project), "editor_status"], cwd=str(cwd),
                              env=env, capture_output=True, text=True, timeout=300)
        print(f"[open] call: exit {call.returncode} {call.stderr[-400:]}")
        check(call.returncode == 2 and "project_unavailable" in call.stderr and PARSE_ERROR in call.stderr,
              f"call --project: exit 2 naming the parse error, got {call.returncode}: {call.stdout[-800:]} {call.stderr[-1500:]}")
    finally:
        shutil.rmtree(root, ignore_errors=True)


async def test_mcp_create_that_cannot_be_made():
    """`mcp --create` under a regular file (no folder can be made there, whatever the user) exits with 2
    and project_unavailable, and makes no temporary project (#58)"""
    root = Path(tempfile.mkdtemp(prefix="jasper-create-"))
    try:
        (root / "home").mkdir()
        (root / "tmp").mkdir()
        (root / "file.txt").write_text("not a folder\n")
        scratch = harness.Scratch(root=root, project=root / "file.txt" / "proj", home=root / "home",
                                  stderr_log=root / "editor.stderr.log")
        argv, env, cwd = harness.launch_spec(scratch, create=True, extra_env={"TMPDIR": str(root / "tmp")})
        proc = subprocess.run(argv, cwd=str(cwd), env=env, input="", capture_output=True, text=True, timeout=180)
        lines = [line for line in proc.stderr.splitlines() if line.startswith("[mcp] project_unavailable: could not create the project at")]
        print(f"[open] create: exit {proc.returncode} {lines}")
        check(proc.returncode == 2, f"exit 2, got {proc.returncode}:\n{proc.stderr[-2000:]}")
        check(len(lines) == 1 and "file.txt" in lines[0], f"the create error: {lines}")
        made = list((root / "tmp").glob("MyJasperEngineProject*"))
        check(not made, f"no temporary project: {made}")
    finally:
        shutil.rmtree(root, ignore_errors=True)
