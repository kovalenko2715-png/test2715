"""`jasperengine-editor call` / `batch` / `list-tools` (S31 R1-R11, R15, R16, R29; AC3-AC7).

The harness editor serves HTTP on a free port with a bearer token; the CLI attaches with --port
and --token. Each CLI run gets a HOME of its own (no instance file of another editor can
answer) and an empty working directory, which must stay empty (R15).

- help offline: `call create_entity --help` with no target lists every property of the live
  tool and both examples; offline `list-tools --json` equals the live tools/list per tool;
- --dry-run prints the exact arguments, contacts no editor (no session, nothing created), and,
  like --help and list-tools, takes at most 300 ms (best of three);
- exit codes: create_entity 0 (and the --json envelope), a missing entity 1 (tool_error), a bad
  enum 2, a wrong token 3, a port nobody listens on 3, a server that answers garbage 4
  (fake_server.py --broken); screenshot writes a PNG named in images[0].path, no base64 out;
- --timeout 1 on a 5 s wait exits 3 and the editor logs the call cancelled;
- a call waits for the job it started (owner decision 2026-12-08; --wait-job is the default): it
  follows a generate_shaders job to its end, with or without --wait-job; SIGINT while waiting on an
  attached editor exits 3 and leaves the job running; build_project under JASPER_SLOW_BUILD=1;
- with a synthesize_texture job held unfinished (JASPER_TEST_JOB_HOLD, so on any machine): attached,
  an explicit --timeout exits 3 with job {id, status: running} and the job still running, --no-wait
  returns it at once with 0, a plain call waits until it is let go and exits 0; a one-shot editor
  (`--project` copy) waits likewise, and on --timeout asks the editor to cancel it and exits 3;
  --no-wait with a one-shot editor is a usage error before any editor starts;
- batch: 3 lines with the second failing print 2 envelopes and exit 1, with --continue 3;
  a line failing the schema check stops the batch before any call and says nothing ran, with
  --continue it is a usage envelope of its own and the valid lines run (#57); `call batch` with a
  failed call exits 1 with its results kept (#578);
  --atomic makes them one undo step; 201 lines with --atomic exit 2 before anything runs;
- check_shader on a shader that does not compile is an MCP error and exits 1 (S98 REQ-22).
"""

from __future__ import annotations

import asyncio
import json
import os
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

import build_cache
import harness
from harness import Editor, HttpSession, free_port, wait_for_port
from job_result import job_reply

FIXTURE = harness.REPO / "tools" / "fixtures" / "scene-inputs"
TEXTURE = "assets/textures/checker.png"
# a short synthesis whose job replies "running" after 1 s; held, it runs until the hold file goes
SYNTH = json.dumps({"examples": [TEXTURE], "size": 64, "quality": "draft", "companions": "none", "timeout_seconds": 1})

CI = True
TIMEOUT = 1200
PORT = free_port()
TOKEN = "s31-call-token"
# test_wait_job_build's game: built with the run's prebuilt glcore runtime (tools/mcp/build_cache.py)
PREBUILT_PLAYERS = ["glcore-release"]
# a job does not finish while this file is in its project (JASPER_TEST_JOB_HOLD; a dot file is no asset)
HOLD = ".job-hold"
EDITOR = {"create": True, "name": "CallCli", "extra_args": ["--http-port", str(PORT)],
          "settings": {"mcp": {"http_token": TOKEN}},
          "env": {"JASPER_MCP_TRACE": "1", "JASPER_TEST_JOB_HOLD": HOLD, **build_cache.player_env("glcore", "release")}}
ATTACH = ["--port", str(PORT), "--token", TOKEN]


class Cli:
    """The editor binary as the CLI, in an empty working directory with a HOME of its own."""

    def __init__(self, root: Path):
        self.root = root
        self.root.mkdir()
        self.cwd = self.root / "cwd"
        self.home = self.root / "home"
        self.cwd.mkdir()
        self.home.mkdir()

    def env(self, extra: dict[str, str] | None = None) -> dict[str, str]:
        env = {k: v for k, v in os.environ.items() if k not in ("JASPER_MCP_URL", "JASPER_MCP_TOKEN", "DISPLAY",
                                                              "XDG_CONFIG_HOME", "WAYLAND_DISPLAY")}
        env["HOME"] = str(self.home)
        env.update(extra or {})
        return env

    def run(self, *args: str, stdin: str | None = None, extra_env: dict[str, str] | None = None,
            timeout: float = 600) -> subprocess.CompletedProcess:
        return subprocess.run(harness.editor_command() + list(args), cwd=str(self.cwd), env=self.env(extra_env),
                              input=stdin, capture_output=True, text=True, timeout=timeout)

    async def arun(self, *args: str, **kw) -> subprocess.CompletedProcess:
        return await asyncio.to_thread(self.run, *args, **kw)

    def timed(self, *args: str) -> float:
        """Best wall time of three runs (R29)."""
        best = 1e9
        for _ in range(3):
            t0 = time.monotonic()
            self.run(*args)
            best = min(best, time.monotonic() - t0)
        return best


def envelopes(proc: subprocess.CompletedProcess) -> list[dict]:
    return [json.loads(line) for line in proc.stdout.splitlines() if line.strip()]


def flag(key: str) -> str:
    return "--" + key.replace("_", "-")


CLIENTS: dict[Path, Cli] = {}


async def cli_for(ed: Editor) -> Cli:
    root = ed.scratch.root / "call-cli"
    if root not in CLIENTS:
        await ed.call("editor_status")  # Main-thread replies follow HTTP startup.
        CLIENTS[root] = Cli(root)
    return CLIENTS[root]


async def test_help_offline(ed: Editor):
    cli = await cli_for(ed)
    p = await cli.arun("call", "create_entity", "--help")
    ed.check(p.returncode == 0, f"call create_entity --help exits 0: {p.returncode} {p.stderr[-500:]}")
    props = ed.tool("create_entity").input_schema["properties"]
    missing = [k for k in props if flag(k) not in p.stdout]
    ed.check(not missing, f"help lists every property: missing {missing}\n{p.stdout}")
    ed.check(p.stdout.count("call create_entity") >= 2 and "call create_entity '{" in p.stdout, f"two examples:\n{p.stdout}")
    ed.check("Group: core" in p.stdout and "Allowed while playing:" in p.stdout and "offline" in p.stdout,
             f"group, play rule, offline note:\n{p.stdout[:600]}")
    p = await cli.arun("call", "--help")
    ed.check(p.returncode == 0 and "core (" in p.stdout and "create_entity" in p.stdout, f"call --help: {p.stdout[-800:]}")
    p = await cli.arun("call")
    ed.check(p.returncode == 2 and "no tool given" in p.stderr, f"call without a tool: {p.returncode} {p.stderr}")
    p = await cli.arun("call", "create-entity", "--help")
    ed.check(p.returncode == 0 and "create_entity" in p.stdout, "kebab-case tool names")
    p = await cli.arun("call", "creat_entity", "--name", "X")
    ed.check(p.returncode == 2 and "did you mean create_entity" in p.stderr, f"unknown tool: {p.returncode} {p.stderr}")
    p = await cli.arun("call", "--nope", "editor_status")
    ed.check(p.returncode == 2 and "unknown option --nope" in p.stderr, f"unknown global: {p.stderr}")
    ed.check(not any(cli.cwd.iterdir()), f"the working directory stays empty: {list(cli.cwd.iterdir())}")


async def test_offline_registry_matches_live(ed: Editor):
    cli = await cli_for(ed)
    p = await cli.arun("list-tools", "--json")
    ed.check(p.returncode == 0, f"list-tools --json: {p.stderr[-400:]}")
    offline = {t["name"]: t for t in json.loads(p.stdout)}
    http = HttpSession(PORT, token=TOKEN)
    await asyncio.to_thread(http.initialize)
    a = await asyncio.to_thread(http.request, "tools/list", {"_meta": {"jasper/groups": "all"}})
    live = {t["name"]: t for t in a.response["result"]["tools"]}
    ed.check_eq(sorted(offline), sorted(live), "the same tools")
    differ = [n for n in live if json.dumps(live[n], sort_keys=True) != json.dumps(offline[n], sort_keys=True)]
    ed.check(not differ, f"offline definitions equal the live ones: {differ[:5]}")
    p = await cli.arun("list-tools")
    ed.check(p.returncode == 0 and "create_entity" in p.stdout and " tools, " in p.stdout, f"list-tools: {p.stdout[-300:]}")
    p = await cli.arun("list-tools", "--group", "diagnostics")
    ed.check(p.returncode == 0 and "get_memory_stats" in p.stdout and "create_entity" not in p.stdout, "--group")
    # attached: the live list
    p = await cli.arun("list-tools", *ATTACH, "--json")
    ed.check(p.returncode == 0 and len(json.loads(p.stdout)) == len(live), "list-tools against the editor")


async def test_dry_run(ed: Editor):
    cli = await cli_for(ed)
    before = await ed.call("editor_status")
    p = await cli.arun("call", "--dry-run", "create_entity", "--name", "DryBox", "--type", "cube", "--position", "1,2,3",
                       "--no-select")
    ed.check(p.returncode == 0, f"dry run: {p.returncode} {p.stderr}")
    ed.check_eq(json.loads(p.stdout), {"tool": "create_entity", "arguments": {
        "name": "DryBox", "type": "cube", "position": [1.0, 2.0, 3.0], "select": False}}, "the exact arguments")
    after = await ed.call("editor_status")
    ed.check_eq(len(after["mcp"]["sessions"]), len(before["mcp"]["sessions"]), "no session opened")
    found = await ed.call("find_entities", name="DryBox")
    ed.check(not harness.find_entities(found), f"nothing created: {found}")
    ed.check(not any(cli.cwd.iterdir()), "no settings.yaml or editor.log in the working directory")
    p = await cli.arun("call", "--dry-run", "create_entity", "--type", "nope")
    ed.check(p.returncode == 2 and "nope" in p.stderr, f"a bad enum in a dry run: {p.stderr}")
    times = {
        "--help": await asyncio.to_thread(cli.timed, "call", "create_entity", "--help"),
        "--dry-run": await asyncio.to_thread(cli.timed, "call", "--dry-run", "create_entity", "--name", "T"),
        "list-tools": await asyncio.to_thread(cli.timed, "list-tools"),
    }
    # R29's 300 ms is a wall-clock budget: the benchmark run enforces it (harness.over_budget)
    slow = harness.over_budget("R29 call --help, --dry-run, list-tools", {k: v * 1000 for k, v in times.items()}, 300, "ms")
    ed.check(not slow, f"R29: at most 300 ms each: {slow}")


async def test_exit_codes(ed: Editor):
    cli = await cli_for(ed)
    p = await cli.arun("call", *ATTACH, "create_entity", "--name", "CliBox", "--type", "cube")
    ed.check(p.returncode == 0 and "CliBox" in p.stdout, f"create_entity: {p.returncode} {p.stdout} {p.stderr}")
    ed.check(harness.find_entities(await ed.call("find_entities", name="CliBox")), "the GameObject exists")
    p = await cli.arun("call", *ATTACH, "--json", "find_entities", "--name", "CliBox")
    env = envelopes(p)
    ed.check(p.returncode == 0 and len(env) == 1 and env[0]["ok"] is True and env[0]["code"] is None, f"envelope: {p.stdout}")
    for key in ("ok", "exit_code", "code", "tool", "text", "structured", "images", "error", "editor"):
        ed.check(key in env[0], f"envelope key {key}")
    ed.check(env[0]["editor"]["url"] == f"http://127.0.0.1:{PORT}/mcp" and env[0]["editor"]["spawned"] is False,
             f"editor: {env[0]['editor']}")
    # structured output
    p = await cli.arun("call", *ATTACH, "--structured", "editor_status")
    ed.check(p.returncode == 0 and json.loads(p.stdout)["project"]["name"], "--structured prints structuredContent")
    # 1: the tool says no
    p = await cli.arun("call", *ATTACH, "--json", "delete_entities", "--entities", "NoSuchThing")
    env = envelopes(p)
    ed.check(p.returncode == 1 and env[0]["code"] == "tool_error" and env[0]["ok"] is False, f"tool error: {p.stdout}")
    # 2: usage
    p = await cli.arun("call", *ATTACH, "create_entity", "--type", "nope")
    ed.check(p.returncode == 2 and "must be one of" in p.stderr, f"bad enum: {p.returncode} {p.stderr}")
    p = await cli.arun("call", *ATTACH, "--json", "create_entity", "--nmae", "x")
    ed.check(p.returncode == 2 and envelopes(p)[0]["code"] == "usage" and "did you mean --name" in envelopes(p)[0]["error"],
             f"unknown flag: {p.stdout}")
    p = await cli.arun("call", *ATTACH, "set_transform", "--entity", "CliBox", "--position", "1,2")
    ed.check(p.returncode == 2 and "position: expected 3 items" in p.stderr, f"schema validation: {p.stderr}")
    # 3: connection
    p = await cli.arun("call", "--port", str(PORT), "--token", "wrong", "editor_status")
    ed.check(p.returncode == 3 and "token" in p.stderr, f"wrong token: {p.returncode} {p.stderr}")
    p = await cli.arun("call", "--port", str(PORT), "editor_status")
    ed.check(p.returncode == 3, f"no token: {p.returncode} {p.stderr}")
    p = await cli.arun("call", "--port", str(PORT), "editor_status", extra_env={"JASPER_MCP_TOKEN": TOKEN})
    ed.check(p.returncode == 0, f"JASPER_MCP_TOKEN: {p.returncode} {p.stderr}")
    p = await cli.arun("call", "--port", str(free_port()), "editor_status")
    ed.check(p.returncode == 3 and "connection refused" in p.stderr, f"nothing listening: {p.returncode} {p.stderr}")
    p = await cli.arun("call", "--url", f"http://127.0.0.1:{PORT}/mcp", "--token", TOKEN, "editor_status")
    ed.check(p.returncode == 0, f"--url: {p.stderr}")
    p = await cli.arun("call", "editor_status", extra_env={"JASPER_MCP_URL": f"http://127.0.0.1:{PORT}/mcp",
                                                           "JASPER_MCP_TOKEN": TOKEN})
    ed.check(p.returncode == 0, f"JASPER_MCP_URL: {p.stderr}")


async def test_screenshot_image_file(ed: Editor):
    cli = await cli_for(ed)
    shots = cli.root / "shots"
    p = await cli.arun("call", *ATTACH, "--json", "--image-dir", str(shots), "screenshot", "--view", "scene")
    env = envelopes(p)
    ed.check(p.returncode == 0 and env and env[0]["images"], f"screenshot: {p.returncode} {p.stdout[:300]} {p.stderr}")
    image = env[0]["images"][0]
    path = Path(image["path"])
    ed.check(path.parent == shots and path.name == "screenshot-1.png" and image["mime_type"] == "image/png", f"{image}")
    ed.check(path.read_bytes().startswith(b"\x89PNG") and image["bytes"] == path.stat().st_size, "a PNG file")
    ed.check(len(p.stdout) < 20000 and "iVBORw0KGgo" not in p.stdout, "no base64 on stdout")
    p = await cli.arun("call", *ATTACH, "--image-dir", str(shots), "screenshot", "--view", "scene")
    ed.check(p.returncode == 0 and (shots / "screenshot-2.png").exists(), "no clobbering: screenshot-2.png")
    ed.check(str(shots / "screenshot-2.png") in p.stderr, f"the path goes to stderr: {p.stderr}")


async def test_preview_font_image_file(ed: Editor):
    """S51 AC16 (R26): preview_font with text writes the PNG through the CLI's image rule"""
    cli = await cli_for(ed)
    shots = cli.root / "fonts"
    p = await cli.arun("call", *ATTACH, "--json", "--image-dir", str(shots), "preview_font", "--path", "builtin:pixel", "--text", "HP 99")
    env = envelopes(p)
    ed.check(p.returncode == 0 and env and env[0]["images"], f"preview_font: {p.returncode} {p.stdout[:300]} {p.stderr}")
    path = Path(env[0]["images"][0]["path"])
    ed.check(path.name == "preview_font-1.png" and path.read_bytes().startswith(b"\x89PNG"), f"a PNG file: {path}")


async def test_broken_server(ed: Editor):
    cli = await cli_for(ed)
    port = free_port()
    fake = subprocess.Popen([sys.executable, str(harness.HERE / "fake_server.py"), "mcp", "--http-port", str(port), "--broken"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        await wait_for_port(port)
        p = await cli.arun("call", "--port", str(port), "editor_status")
        ed.check(p.returncode == 4 and "malformed JSON-RPC" in p.stderr, f"garbage JSON-RPC: {p.returncode} {p.stderr}")
    finally:
        fake.kill()
        fake.wait()


async def test_timeout_cancels(ed: Editor):
    cli = await cli_for(ed)
    start = len(ed.stderr_text())
    p = await cli.arun("call", *ATTACH, "--timeout", "1", "wait", "--seconds", "5")
    ed.check(p.returncode == 3 and "timed out" in p.stderr, f"--timeout 1: {p.returncode} {p.stderr}")
    # The editor only traces a cancellation while that call is still in flight.
    for _ in range(60):
        await ed.call("editor_status")
        lines = [line for line in ed.stderr_text()[start:].splitlines() if "mcp-trace" in line and "done wait" in line]
        if lines:
            break
    ed.check(lines and lines[-1].endswith(" cancelled"), f"the editor logs the call cancelled: {lines[-3:]}")


async def test_wait_job(ed: Editor):
    cli = await cli_for(ed)
    # generate_shaders writes only to the export folder, the default export location or a folder of the
    # project (upstream's output_dir rule): a project folder
    out = ed.project / "call-cli-shaders"
    p = await cli.arun("call", *ATTACH, "--json", "--wait-job", "generate_shaders", "--output-dir", str(out),
                       "--wait=false", timeout=900)
    env = envelopes(p)
    ed.check(p.returncode == 0 and env and env[-1]["structured"]["status"] == "succeeded",
             f"--wait-job: {p.returncode} {p.stdout[-500:]} {p.stderr[-500:]}")
    # waiting is the default
    p = await cli.arun("call", *ATTACH, "--json", "generate_shaders", "--output-dir", str(ed.project / "call-cli-shaders3"),
                       "--wait=false", timeout=900)
    env = envelopes(p)
    ed.check(p.returncode == 0 and env and env[-1]["structured"]["status"] == "succeeded" and env[-1]["job"]["status"] == "succeeded",
             f"without --wait-job: {p.returncode} {p.stdout[-500:]} {p.stderr[-500:]}")

    # Hold the job until Ctrl-C arrives. A shader job could finish before the CLI saw SIGINT.
    (ed.project / TEXTURE).parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(FIXTURE / TEXTURE, ed.project / TEXTURE)
    hold = ed.project / HOLD
    hold.write_text("")
    try:
        proc = await asyncio.create_subprocess_exec(
            *harness.editor_command(), "call", *ATTACH, "--wait-job", "synthesize_texture", SYNTH,
            cwd=str(cli.cwd), env=cli.env(), stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)
        seen = await started_waiting(proc, timeout=120)
        ed.check("waiting for job" in seen, f"the CLI waits for the job: {seen}")
        job = seen.split("waiting for job", 1)[1].split()[0]
        ed.check("Ctrl-C stops waiting; the job keeps running" in seen, f"it says Ctrl-C leaves the job: {seen}")
        proc.send_signal(signal.SIGINT)
        rest = await asyncio.wait_for(proc.communicate(), 120)
        ed.check(proc.returncode == 3 and "is still running in the editor" in rest[1].decode() and "cancel_job" in rest[1].decode(),
                 f"SIGINT: {proc.returncode} {rest[1].decode()[-400:]}")
        ed.check_eq((await ed.call("get_job", job_id=job))["status"], "running", "Ctrl-C left the job running")
        await ed.call("cancel_job", job_id=job)
        ended = await job_reply(ed, job)
        ed.check_eq(ended.structured["status"], "cancelled", "cancel_job stopped it")
    finally:
        hold.unlink(missing_ok=True)


async def test_wait_job_build(ed: Editor):
    if os.environ.get("JASPER_SLOW_BUILD") != "1":
        harness.skip("JASPER_SLOW_BUILD=1 builds a real game (the run builds its prebuilt player runtime once)")
    cli = await cli_for(ed)
    await ed.call("save_scene", path="scenes/CallCli")
    # the game is built with the prebuilt player (what --wait-job waits for is the build job; the
    # compile path is test_build.py's)
    runtime = await build_cache.player_runtime(ed, "glcore", "release")
    # a loaded host can make the build slow: the CLI's own timeout bounds it, not the hang guard
    with ed.busy():
        p = await cli.arun("call", *ATTACH, "--json", "--timeout", "7200", "--wait-job", "build_project",
                           '{"mode": "desktop", "build_type": "Release", "method": "prebuilt", "wait": false, "output_dir": "' +
                           str(ed.scratch.root / "call-cli-build") + '"}',
                           timeout=7300)
    env = envelopes(p)
    ed.check(p.returncode == 0 and env[-1]["structured"]["status"] == "succeeded", f"build: {p.stdout[-800:]}")
    result = env[-1]["structured"].get("result") or {}
    ed.check_eq((result.get("method_used"), result.get("player_id")), ("prebuilt", runtime.name), f"build: {p.stdout[-800:]}")


async def started_waiting(proc: asyncio.subprocess.Process, timeout: int = 300) -> str:
    """The CLI's stderr up to its "waiting for job" line."""
    async def announcement():
        seen = bytearray()
        async for line in proc.stderr:
            seen.extend(line)
            if b"waiting for job" in line:
                break
        return seen.decode()

    return await asyncio.wait_for(announcement(), timeout)


async def test_held_job_attached(ed: Editor):
    cli = await cli_for(ed)
    (ed.project / TEXTURE).parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(FIXTURE / TEXTURE, ed.project / TEXTURE)
    hold = ed.project / HOLD
    hold.write_text("")
    jobs: list[str] = []
    try:
        # an explicit --timeout bounds the job too: exit 3, the job named and left running
        p = await cli.arun("call", *ATTACH, "--json", "--timeout", "4", "synthesize_texture", SYNTH, timeout=120)
        env = envelopes(p)
        ed.check(p.returncode == 3 and env and (env[-1].get("job") or {}).get("status") == "running",
                 f"--timeout with the job running: exit 3 and job running: {p.returncode} {p.stdout[-600:]} {p.stderr[-400:]}")
        job = env[-1]["job"]["id"]
        jobs.append(job)
        ed.check(f'job_id "{job}"' in env[-1]["error"] and "cancel_job" in env[-1]["error"], f"it names the job: {env[-1]['error']}")
        ed.check_eq((await ed.call("get_job", job_id=job))["status"], "running", "the attached editor keeps the job")
        # --no-wait: the running job at once
        p = await cli.arun("call", *ATTACH, "--json", "--no-wait", "synthesize_texture", SYNTH, timeout=120)
        env = envelopes(p)
        ed.check(p.returncode == 0 and env and env[-1]["structured"].get("status") == "running" and env[-1]["job"] is None,
                 f"--no-wait: {p.returncode} {p.stdout[-600:]} {p.stderr[-400:]}")
        jobs.append(env[-1]["structured"]["job_id"])
        # a plain call waits until the job ends
        proc = await asyncio.create_subprocess_exec(
            *harness.editor_command(), "call", *ATTACH, "--json", "synthesize_texture", SYNTH, cwd=str(cli.cwd), env=cli.env(),
            stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)
        seen = await started_waiting(proc)
        ed.check("waiting for job" in seen and proc.returncode is None, f"the call waits for the held job: {seen}")
        hold.unlink()
        out, err = await asyncio.wait_for(proc.communicate(), 300)
        env = [json.loads(line) for line in out.decode().splitlines() if line.strip()]
        ed.check(proc.returncode == 0 and env and env[-1]["job"]["status"] == "succeeded" and env[-1]["structured"]["status"] == "succeeded",
                 f"let go, the job ends and the call exits 0: {proc.returncode} {out.decode()[-600:]} {err.decode()[-400:]}")
    finally:
        hold.unlink(missing_ok=True)
        for job in jobs:
            await job_reply(ed, job)


async def test_held_job_one_shot(ed: Editor):
    cli = await cli_for(ed)
    project = cli.root / "one shot"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".jasperengine"))
    hold = project / HOLD
    hold.write_text("")
    held = {"JASPER_TEST_JOB_HOLD": HOLD}
    try:
        # --no-wait: the job would die with the editor; refused before one starts
        p = await cli.arun("call", "--project", str(project), "--no-wait", "synthesize_texture", SYNTH, extra_env=held, timeout=120)
        ed.check(p.returncode == 2 and "--no-wait" in p.stderr and "started an editor" not in p.stderr,
                 f"--no-wait with a one-shot editor: {p.returncode} {p.stderr[-600:]}")
        # an explicit --timeout runs out: the editor is asked to cancel the job, exit 3
        p = await cli.arun("call", "--project", str(project), "--json", "--timeout", "8", "synthesize_texture", SYNTH,
                           extra_env=held, timeout=600)
        env = envelopes(p)
        ed.check(p.returncode == 3 and env and (env[-1].get("job") or {}).get("status") == "running"
                 and "asked the editor to cancel" in env[-1]["error"],
                 f"one-shot --timeout with the job running: {p.returncode} {p.stdout[-600:]} {p.stderr[-600:]}")
        # without --timeout it waits until the job ends
        proc = await asyncio.create_subprocess_exec(
            *harness.editor_command(), "call", "--project", str(project), "--json", "synthesize_texture", SYNTH, cwd=str(cli.cwd),
            env=cli.env(held), stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)
        seen = await started_waiting(proc)
        ed.check("waiting for job" in seen and "Ctrl-C cancels it" in seen, f"the one-shot call waits for the held job: {seen}")
        hold.unlink()
        out, err = await asyncio.wait_for(proc.communicate(), 300)
        env = [json.loads(line) for line in out.decode().splitlines() if line.strip()]
        ed.check(proc.returncode == 0 and env and env[-1]["job"]["status"] == "succeeded",
                 f"let go, the one-shot call exits 0 with the job's end: {proc.returncode} {out.decode()[-600:]} {err.decode()[-600:]}")
    finally:
        hold.unlink(missing_ok=True)


def batch_lines(*calls: tuple[str, dict]) -> str:
    return "\n".join(json.dumps({"tool": t, "arguments": a}) for t, a in calls) + "\n"


async def test_batch(ed: Editor):
    cli = await cli_for(ed)
    lines = batch_lines(("create_entity", {"name": "B1"}), ("delete_entities", {"entities": ["NoSuchB"]}),
                        ("create_entity", {"name": "B3"}))
    p = await cli.arun("batch", *ATTACH, stdin="# a comment\n\n" + lines)
    env = envelopes(p)
    ed.check(p.returncode == 1 and len(env) == 2 and env[0]["ok"] and not env[1]["ok"], f"stops at the failure: {p.stdout}")
    p = await cli.arun("batch", *ATTACH, "--continue", stdin=lines)
    env = envelopes(p)
    ed.check(p.returncode == 1 and len(env) == 3 and env[2]["ok"], f"--continue: {p.stdout}")
    # a malformed line: nothing runs
    p = await cli.arun("batch", *ATTACH, stdin=batch_lines(("create_entity", {"name": "NeverMade"})) + "{oops\n")
    ed.check(p.returncode == 2 and "line 2" in p.stdout and
             not harness.find_entities(await ed.call("find_entities", name="NeverMade")), f"malformed line: {p.stdout}")
    p = await cli.arun("batch", *ATTACH, stdin=batch_lines(("create_entity", {"name": "NeverMade"}),
                                                          ("create_entity", {"name": "NeverMade2", "type": "nope"})))
    ed.check(p.returncode == 2 and not harness.find_entities(await ed.call("find_entities", name="NeverMade")),
             f"invalid arguments are checked before anything runs: {p.stdout}")
    ed.check("nothing ran (1 of 2 lines invalid" in envelopes(p)[0]["error"], f"and it says nothing ran: {p.stdout}")
    # --continue: the invalid line is its own usage envelope, the valid ones run (#57)
    p = await cli.arun("batch", *ATTACH, "--continue", stdin=batch_lines(
        ("create_entity", {"name": "C1"}), ("set_texture_import_settings", {"scene": 1, "paths": ["x.png"]}),
        ("create_entity", {"name": "C3"})))
    env = envelopes(p)
    ed.check(p.returncode == 2 and len(env) == 3 and env[0]["ok"] and env[2]["ok"], f"--continue runs the valid lines: {p.stdout}")
    ed.check(env[1]["code"] == "usage" and "line 2" in env[1]["error"] and "not run" in env[1]["error"], f"the invalid one: {env[1]}")
    for name in ("C1", "C3"):
        ed.check(harness.find_entities(await ed.call("find_entities", name=name)), f"{name} made")
    # the batch tool with a failed call is an error: exit 1, its results kept (#578)
    p = await cli.arun("call", *ATTACH, "--json", "batch", json.dumps({"calls": [
        {"tool": "editor_status", "arguments": {}}, {"tool": "delete_entities", "arguments": {"entities": ["NoSuchB"]}}]}))
    env = envelopes(p)
    ed.check(p.returncode == 1 and env and not env[0]["ok"], f"call batch with a failed call exits 1: {p.stdout} {p.stderr}")
    ed.check(env and (env[0]["structured"] or {}).get("failed") == 1, f"and keeps its results: {p.stdout}")
    # --atomic: one undo reverts every line
    atomic = batch_lines(("create_entity", {"name": "A1"}), ("create_entity", {"name": "A2"}),
                         ("create_entity", {"name": "A3"}))
    p = await cli.arun("batch", *ATTACH, "--atomic", stdin=atomic)
    env = envelopes(p)
    ed.check(p.returncode == 0 and len(env) == 3 and all(e["ok"] for e in env), f"--atomic: {p.stdout} {p.stderr}")
    for name in ("A1", "A2", "A3"):
        ed.check(harness.find_entities(await ed.call("find_entities", name=name)), f"{name} made")
    await ed.call("undo")
    for name in ("A1", "A2", "A3"):
        ed.check(not harness.find_entities(await ed.call("find_entities", name=name)), f"one undo removed {name}")
    many = batch_lines(*[("editor_status", {}) for _ in range(201)])
    p = await cli.arun("batch", *ATTACH, "--atomic", stdin=many)
    ed.check(p.returncode == 2 and envelopes(p)[0]["code"] == "usage" and "at most 200" in envelopes(p)[0]["error"],
             f"201 lines: {p.returncode} {p.stdout} {p.stderr}")


async def test_export_platform_android(ed: Editor):
    """`export --platform android` compiles the GLES3 shaders alone, as the Build Settings preset
    does (S98 REQ-18, AC16); an unknown platform exits 2 and lists the names."""
    cli = await cli_for(ed)
    await ed.call("save_project", untitled_scene_dir="scenes")
    out = cli.root / "export-android"
    p = await cli.arun("export", "--project", str(ed.project), "--out", str(out), "--platform", "android", timeout=900)
    ed.check(p.returncode == 0, f"export --platform android: {p.returncode} {p.stdout[-800:]} {p.stderr[-800:]}")
    shaders = out / "shaders"
    ed.check((shaders / "glsl300es.h").stat().st_size > 4096, "the GLES3 shaders are compiled")
    # the other backends' headers stay the SDK's empty stubs
    for name in ("spirv10.h", "glsl410.h", "hlsl5.h", "msl21macos.h"):
        size = (shaders / name).stat().st_size if (shaders / name).exists() else 0
        ed.check(size < 1024, f"no {name} shaders for Android: {size} bytes")
    bogus = await cli.arun("export", "--project", str(ed.project), "--out", str(cli.root / "export-bogus"), "--platform", "bogus")
    ed.check(bogus.returncode == 2 and "windows, linux, macos, android, ios, web" in bogus.stderr,
             f"--platform bogus: {bogus.returncode} {bogus.stderr[-400:]}")


# check_shader (S98 REQ-22): a failed compile is an MCP error (isError, its structuredContent kept)
# and the CLI exits 1 on it, 0 on a shader that compiles
SHADER_VERT = "#version 450\n#include \"includes/surface_vs.glsl\"\n"
SHADER_GOOD_FRAG = ("#version 450\n// @shader mesh\nout vec4 g_finalColor;\n#include \"includes/output.glsl\"\n"
                    "void main() { g_finalColor = finalizeColor(vec4(1.0, 0.5, 0.25, 1.0)); }\n")
# a vec2 where the output takes a vec4: no overload of finalizeColor matches
SHADER_BAD_FRAG = ("#version 450\n// @shader mesh\nout vec4 g_finalColor;\n#include \"includes/output.glsl\"\n"
                   "void main() { vec2 uv = vec2(0.5); g_finalColor = finalizeColor(uv); }\n")


async def test_check_shader_failure_is_error(ed: Editor):
    for name, frag in (("Good", SHADER_GOOD_FRAG), ("Bad", SHADER_BAD_FRAG)):
        await ed.call("write_file", path=f"shaders/{name}.vert", content=SHADER_VERT, timeout=300)
        await ed.call("write_file", path=f"shaders/{name}.frag", content=frag, timeout=300)

    good = await ed.call_raw("check_shader", {"shader": "shaders/Good", "shader_type": "mesh"}, timeout=300)
    ed.check(not good.is_error and good.value["failed"] == 0, f"a compiling shader is a success: {good.text[:800]}")

    bad = await ed.call_raw("check_shader", {"shader": "shaders/Bad", "shader_type": "mesh"}, timeout=300)
    ed.check(bad.is_error, f"a failed compile is an error: {bad.text[:800]}")
    data = bad.value
    ed.check_eq(data.get("failed"), 1, f"structuredContent keeps the result: {str(data)[:800]}")
    ed.check(isinstance(data.get("results"), list) and data["results"] and not data["results"][0]["ok"], f"results: {str(data)[:800]}")
    ed.check("findings" in data, "and the findings")
    ed.check("failed to compile" in bad.text and "FAILED" in bad.text, f"the same text: {bad.text[:800]}")

    cli = await cli_for(ed)
    p = await cli.arun("call", *ATTACH, "check_shader", "--shader", "shaders/Bad", "--shader-type", "mesh")
    ed.check_eq(p.returncode, 1, f"the CLI exits 1 on a failed check: {p.stdout[-800:]} {p.stderr[-800:]}")
    p = await cli.arun("call", *ATTACH, "check_shader", "--shader", "shaders/Good", "--shader-type", "mesh")
    ed.check_eq(p.returncode, 0, f"and 0 on a passing one: {p.stdout[-800:]} {p.stderr[-800:]}")
