"""S28 crash and hang diagnostics (docs/crash-diagnostics.md): the diagnostics group's tools.

get_editor_health answers off the main thread while debug_crash hangs it; the hang becomes a
report of this session; a runaway Lua function in Play is interrupted and Play goes on; a
session killed without a clean exit is reported at the next start (the notice, Lua
Crash.setReportHook, dismiss_crash_notice). An editor that crashes during a session is named as
such in the harness's error and the CLI's, one-shot or HTTP (#706). Editors that need flags or a
shared report root start their own.

shipped-game-diagnostics AC20, AC21: get_crash_reports reads a game's reports root (folder), filters
kinds, inlines files and groups the shared fixtures of tools/crash/fixtures/group as
symbolicate.py --group does; Window > Analysis > Crash Reports opens such a folder, shows its
controls and Mark Handled writes `handled` (screenshots to $JE_EVIDENCE_DIR or
$JASPER_MCP_EVIDENCE_DIR, which tools/build.sh forwards, else the scratch directory).
"""

import asyncio
import calendar
import json
import os
import re
import shutil
import signal
import tempfile
import time
from pathlib import Path

import harness
import pngdiff
import ui_input
from harness import REPO, Editor

CI = True
EDITOR = {"create": True, "name": "Crash CI"}

TIMEOUT = 900

GROUP_FIXTURES = REPO / "tools" / "crash" / "fixtures" / "group"
GROUP_KEYS = ("signature", "kind", "count", "versions", "platforms", "first_seen", "last_seen", "report_ids", "unresolved")

RUNAWAY = """---@class Runaway : ScriptInstance
local Runaway = { properties = {} }

function Runaway:init()
    self.frames = 0
    RegisterEngineEvent(self, "onUpdate")
end

-- the third frame never returns, until the hang watchdog interrupts it
function Runaway:onUpdate()
    self.frames = self.frames + 1
    runawayFrames = self.frames
    if self.frames == 3 then
        while true do end
    end
end

return Runaway
"""


async def test_debug_crash_is_refused_without_the_flag(ed: Editor):
    text = await ed.call("debug_crash", mode="segv", expect_error=True)
    ed.check("--allow-debug-crash" in text, f"the refusal says how to allow it: {text}")
    health = await ed.call("get_editor_health")
    ed.check(health["responsive"], f"still responsive: {health}")
    ed.check(health["watchdog"]["enabled"], "the editor runs the hang watchdog by default")


async def test_health_while_the_project_loads():
    """#503: while the editor opens its project (held 8 s by JASPER_TEST_PROJECT_LOAD_DELAY_MS) the
    main thread answers nothing: get_editor_health says the project is loading and with what, and a
    call waiting in the queue hears it as progress before it runs."""
    env = {"JASPER_TEST_PROJECT_LOAD_DELAY_MS": "8000"}
    # the harness's device check (JASPER_MCP_EXPECT_DEVICE) is a main-thread call: it would wait out the load
    expected_device = os.environ.pop("JASPER_MCP_EXPECT_DEVICE", None)
    try:
        async with Editor(create=True, name="Crash Loading CI", env=env) as ed:
            await loading_answers(ed)
    finally:
        if expected_device is not None:
            os.environ["JASPER_MCP_EXPECT_DEVICE"] = expected_device


async def loading_answers(ed: Editor) -> None:
    health = await ed.call("get_editor_health", timeout=10)
    ed.check(health.get("project_loading"), f"the load shows: {health}")
    notes: list = []

    async def heard(progress, total, message):
        notes.append(message or "")

    r = await ed.call_raw("editor_status", progress=heard, timeout=120)
    ed.check(not r.is_error, r.text)
    ed.check(any("opening the project" in note for note in notes), f"progress while it waited: {notes}")
    health = await ed.call("get_editor_health")
    ed.check("project_loading" not in health, f"the load is over: {health}")


async def test_health_off_main():
    async with Editor(create=True, name="Crash Health CI", extra_args=["--allow-debug-crash"], stderr_events=True) as ed:
        await ed.call("set_hang_watchdog", threshold_ms=1000)
        before = await ed.call("get_crash_reports")
        ed.check(not [r for r in before["reports"] if r["this_session"]], "no report of this session yet")

        answer = await ed.call("debug_crash", mode="hang", hang_ms=6000)
        ed.check_eq(answer["mode"], "hang")
        # The watchdog flushes this line from its own thread while the main thread hangs.
        # An earlier slow frame can already have a different hang report.
        def reported(text):
            return any("JASPERENGINE HANG:" in line and "phase: debug_crash:hang" in line for line in text.splitlines())

        latencies = []
        for during_hang in (False, True):
            if during_hang:
                await asyncio.wait_for(ed.wait_for_stderr(reported), 60)
            start = time.monotonic()
            health = await ed.call("get_editor_health", timeout=10)
            latencies.append(time.monotonic() - start)
        ed.check(not health["responsive"], f"responsive is false during the hang: {health}")
        ed.check(health["stalled_ms"] >= 1000, f"stalled_ms: {health}")
        ed.check_eq(health["phase"], "debug_crash:hang", "the hang's phase")
        # how fast the off-main answers come is a budget (the benchmark run enforces it)
        slow = harness.over_budget("get_editor_health while the main thread hangs", {"slowest answer": max(latencies)}, 0.5)
        ed.check(not slow, f"get_editor_health answered in {max(latencies):.2f} s while the main thread hangs")

        # after the hang a normal (main-thread) call answers again, and the hang was reported
        reports = await ed.call("get_crash_reports", include_text=True, timeout=60)
        mine = [r for r in reports["reports"] if r["this_session"]]
        ed.check(mine and mine[0]["kind"] == "hang", f"this session's hang is listed: {reports}")
        # a loaded machine's main thread also misses the 1 s threshold on its own, before or after the
        # debug hang (each a hang-NNN.txt of its own; the text is the newest's): the debug hang's file
        # is the one that names its phase
        hangs = sorted(f for f in mine[0]["files"] if f.startswith("hang-") and f.endswith(".txt"))
        ed.check(hangs and hangs[0] == "hang-001.txt", f"hang-001.txt: {mine[0]['files']}")
        named = [f for f in hangs if "phase: debug_crash:hang" in (Path(mine[0]["folder"]) / f).read_text(errors="replace")]
        ed.check(named, f"a report names the phase: {hangs}, {mine[0].get('text', '')[:600]}")
        # (a loaded machine's slow frame can pass the 1 s threshold again: responsive is a state)
        for _ in range(60):
            health = await ed.call("get_editor_health")
            if health["responsive"]:
                break
            await ui_input.frames(ed, 1)
        ed.check(health["responsive"], f"responsive again: {health}")
        ed.check(health["hang_reports"] >= 1, f"hang_reports: {health}")
        ed.check("JASPERENGINE HANG:" in ed.stderr_text() and "phase: debug_crash:hang" in ed.stderr_text(), "the stderr line")


async def test_an_unscoped_stall_names_its_frame_phase():
    """#1361: a stall outside every busy scope was reported as phase unknown, its main thread as an idle
    job thread, and without a stack once one capture had timed out. Every frame held in its first part
    (JASPER_TEST_FRAME_DELAY_MS) past the threshold: the report names the editor frame's phase, says the
    main thread waited (and where, from the OS) and has its stack."""
    async with Editor(create=True, name="Crash Phase CI", env={"JASPER_TEST_FRAME_DELAY_MS": "1500"}, stderr_events=True) as ed:
        await ed.call("set_hang_watchdog", threshold_ms=1000)
        line = re.compile(r"JASPERENGINE HANG: .*\(phase: Frame Start, busy: none\) report=(\S+)")
        found: list[str] = []

        def reported(text):
            found[:] = [m.group(1) for m in map(line.search, text.splitlines()) if m]
            return bool(found)

        try:
            await asyncio.wait_for(ed.wait_for_stderr(reported), 120)
        except asyncio.TimeoutError:
            ed.fail("no Frame Start hang: " + "\n".join(l for l in ed.stderr_text().splitlines() if "JASPERENGINE HANG" in l))
        text = Path(found[0]).read_text(errors="replace")
        ed.check("phase: Frame Start" in text, f"the frame's phase: {text}")
        ed.check(re.search(r"main_thread_cpu_ms: \d+ \(\d+% of the stall: waiting\)", text), f"it waited: {text}")
        ed.check("main_thread: tid " in text and "main_thread_syscall: " in text, f"what the OS says of it: {text}")
        ed.check("stack:\n#0 " in text, f"its stack: {text}")
        ed.check("(main): no job" in text and "(main): idle" not in text, f"the main thread is not an idle job thread: {text}")


async def test_runaway_lua():
    async with Editor(create=True, name="Crash Lua CI") as ed:
        await ed.call("set_hang_watchdog", enabled=True, threshold_ms=3000, break_lua_after_s=2)
        made = await ed.call("create_scene", name="Runaway", type="3D", path="scenes/Runaway")
        scene = made["scene"]["id"]
        ent = await ed.call("create_entity", scene=scene, type="empty", name="Runner")
        await ed.call("create_script", kind="lua", name="Runaway", content=RUNAWAY, scene=scene, entity=ent["entity_id"])
        await ed.call("save_scene", scene=scene)
        since = (await ed.call("read_console", limit=1))["next_cursor"]
        started = await ed.call("play", action="start", scene=scene)
        ed.check_eq(started["state"], "playing", "play starts")
        report = await ed.call("wait_for_log", since=since, contains="script interrupted", limit=10, timeout_ms=30000)
        found = report.get("entries", [])
        if not found:
            health = await ed.call("get_editor_health")
            frames = (await ed.call("eval_lua", code="return runawayFrames"))["values"]
            recent = [e.get("message", "")[:300] for e in await ed.console_since(None, limit=40)]
            ed.fail(f"no script interrupted error; health {health}, runawayFrames {frames}, console {recent}, "
                    f"stderr {ed.stderr_text()[-3000:]}")
        message = found[0].get("message", "")
        ed.check("ran for" in message and "hang watchdog" in message, f"the message: {message}")
        health = await ed.call("get_editor_health")
        ed.check(health["responsive"], f"responsive after the interrupt: {health}")
        await ed.call("wait", frames=3)
        state = await ed.call("get_play_state")
        ed.check_eq(state["state"], "playing", "Play goes on after the interrupt")
        frames = (await ed.call("eval_lua", code="return runawayFrames"))["values"][0]
        ed.check(frames > 3, f"later frames ran: {frames}")
        await ed.call("play", action="stop")


async def test_notice_after_abnormal_exit():
    root = Path(tempfile.mkdtemp(prefix="jasper-crash-root-"))
    env = {"JASPERENGINE_CRASH_REPORT_DIR": str(root)}

    first = Editor(create=True, name="Crash Notice CI", env=env)
    await first.__aenter__()
    try:
        session = (await first.call("get_crash_reports"))["session"]
        pid = int(session.rsplit("-", 1)[1])
        first.check((root / "sessions" / f"{pid}.json").is_file(), "the session marker exists while it runs")
        os.kill(pid, signal.SIGKILL)
        await first._process.wait()
    finally:
        await first.close()

    async with Editor(create=True, name="Crash Notice CI 2", env=env) as ed:
        reports = await ed.call("get_crash_reports")
        ed.check(reports["notice_open"], f"the notice is open after a killed session: {reports}")
        ed.check_eq(reports["notice"]["id"], session, "the notice is about that session")
        killed = [r for r in reports["reports"] if r["id"] == session]
        ed.check(killed and killed[0]["kind"] == "abnormal_exit", f"listed as abnormal_exit: {reports['reports']}")
        ed.check(not killed[0]["handled"], "not handled yet")
        ed.check("closed unexpectedly last time" in reports["notice"]["text"], reports["notice"]["text"])
        warned = await ed.console_since(None, contains="closed unexpectedly last time", limit=5)
        ed.check(warned, "the Console has the notice too")

        # the Lua API sees it; a hook that declines leaves it pending
        hooked = (await ed.call("eval_lua", allow_edit_mode=True, code=(
            "local calls = {} "
            "Crash.setReportHook(function(r) calls[#calls + 1] = r.kind .. ' ' .. r.id; return false end) "
            "return calls, Crash.lastSessionEndedAbnormally(), #Crash.getPendingReports()")))["values"]
        ed.check_eq(hooked[0], [f"abnormal_exit {session}"], "the hook got the pending report once")
        ed.check_eq(hooked[1], True, "lastSessionEndedAbnormally")
        ed.check_eq(hooked[2], 1, "still pending after a declining hook")

        dismissed = await ed.call("dismiss_crash_notice", id=session)
        ed.check_eq(dismissed["notice_open"], False, "Dismiss closes the notice")
        ed.check((root / "reports" / session / "handled").is_file(), "Dismiss writes handled")
        again = (await ed.call("eval_lua", allow_edit_mode=True, code="return #Crash.getPendingReports()"))["values"]
        ed.check_eq(again, [0], "nothing pending once handled")

    # the dismissed report is not offered again. (The harness kills an editor that takes longer
    # than 2 s to exit; such a session is rightly reported as abnormal, so only this one is checked.)
    async with Editor(create=True, name="Crash Notice CI 3", env=env) as ed:
        reports = await ed.call("get_crash_reports")
        notice = reports.get("notice") or {}
        ed.check(notice.get("id") != session, f"the dismissed report is not noticed again: {reports}")
        killed = [r for r in reports["reports"] if r["id"] == session]
        ed.check(killed and killed[0]["handled"], f"it stays handled: {reports['reports']}")


async def test_sigterm_is_a_clean_exit():
    """#82: SIGTERM asks for the clean exit, which removes the session marker, so the next start
    reports no unexpected close (the marker of a dead process is what it reports)."""
    root = Path(tempfile.mkdtemp(prefix="jasper-sigterm-root-"))
    env = {"JASPERENGINE_CRASH_REPORT_DIR": str(root)}
    ed = Editor(create=True, name="Sigterm CI", env=env)
    await ed.__aenter__()
    try:
        session = (await ed.call("get_crash_reports"))["session"]
        pid = int(session.rsplit("-", 1)[1])
        marker = root / "sessions" / f"{pid}.json"
        ed.check(marker.is_file(), "the session marker exists while it runs")
        os.kill(pid, signal.SIGTERM)
        await ed._process.wait()
        ed.check(not marker.exists(), "SIGTERM ended the session cleanly: its marker is gone")
        abnormal = [r for r in (root / "reports").glob("*") if r.name == session]
        ed.check(not abnormal, f"no report of the stopped session: {abnormal}")
    finally:
        await ed.close()
        shutil.rmtree(root, ignore_errors=True)


async def test_notice_after_crash():
    with tempfile.TemporaryDirectory(prefix="jasper-segv-root-") as root_text:
        root = Path(root_text)
        env = {"JASPERENGINE_CRASH_REPORT_DIR": str(root)}
        first = Editor(create=True, name="Native Crash CI", env=env, extra_args=["--allow-debug-crash"])
        await first.__aenter__()
        try:
            session = (await first.call("get_crash_reports"))["session"]
            crashed_at = time.time()
            await first.call("debug_crash", mode="segv")
            report = root / "reports" / session / "crash.txt"
            await first._process.wait()
            first.check(report.is_file(), "SIGSEGV wrote the native crash report")
            first.check("reason: SIGSEGV" in report.read_text(), "the report records the original signal")
            # its place on the run's timeline: when (within this call), and after the frames the editor drew
            text = report.read_text()
            when = re.search(r"^time_utc: (\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3})Z$", text, re.M)
            frame = re.search(r"^frame: (\d+)$", text, re.M)
            first.check(when and frame, f"time_utc and frame lines: {text[:1200]}")
            written = calendar.timegm(time.strptime(when[1][:19], "%Y-%m-%dT%H:%M:%S"))
            first.check(crashed_at - 5 <= written <= time.time() + 5, f"written during the test: {when[1]}")
            first.check(int(frame[1]) > 0, f"the editor had drawn frames: {frame[1]}")
        finally:
            await first.close()
        async with Editor(create=True, name="Native Crash Restart CI", env=env) as ed:
            reports = await ed.call("get_crash_reports", include_text=True)
            ed.check(reports["notice_open"], "a native crash opens the startup notice")
            crashed = [r for r in reports["reports"] if r["id"] == session]
            ed.check(crashed and crashed[0]["kind"] == "crash", f"native report listed: {reports}")
            ed.check(not crashed[0]["handled"], "report starts unhandled")
            await ed.call("dismiss_crash_notice", id=session)
            ed.check((report.parent / "handled").is_file(), "dismissal saved")
        # (as test_notice_after_abnormal_exit: a slow exit the harness kills is its own abnormal session)
        async with Editor(create=True, name="Native Crash Dismissed CI", env=env) as ed:
            reports = await ed.call("get_crash_reports")
            notice = reports.get("notice") or {}
            ed.check(notice.get("id") != session, f"dismissed crash stays dismissed after restart: {reports}")
            crashed = [r for r in reports["reports"] if r["id"] == session]
            ed.check(crashed and crashed[0]["handled"], f"it stays handled: {reports['reports']}")


async def test_a_lost_display_ends_like_a_crash():
    """#646: when the X display goes (an X server crash, a dropped SSH display, a test's Xvfb ended
    first) Xlib's default handler called exit(1) under the running editor: its static destructors
    ran while it still worked (under ASan a heap-use-after-free in the static App's teardown). Now
    the editor ends as its crash handler ends it: the line naming the cause (which the harness
    shows), a report of the session, the session left unclean so the next start reports it, and no
    destructor run (an ASan editor prints no report)."""
    with tempfile.TemporaryDirectory(prefix="jasper-display-root-") as root_text:
        root = Path(root_text)
        env = {"JASPERENGINE_CRASH_REPORT_DIR": str(root)}
        first = Editor(create=True, name="Display Lost CI", env=env, xvfb="harness", keep=True)
        await first.__aenter__()
        try:
            session = (await first.call("get_crash_reports"))["session"]
            # an open scene, as a user's session has: its editor camera is what the old exit encoded
            await first.call("create_scene", name="Lost", type="3D", path="scenes/Lost")
            first._xvfb.stop()
            try:
                for _ in range(100):
                    await first.call("editor_status")
                first.fail("the editor kept answering after its display went")
            except harness.ProtocolError as error:
                text = str(error)
            print(f"[display] {text[:800]}")
            first.check("JASPERENGINE CRASH: the X display connection was lost" in text, f"the harness names the cause: {text[:2000]}")
            stderr = first.stderr_text()
            first.check("AddressSanitizer" not in stderr and "runtime error" not in stderr, f"no sanitizer report: {stderr[-3000:]}")
            report = root / "reports" / session / "crash.txt"
            first.check(report.is_file() and "reason: the X display connection was lost" in report.read_text(),
                        f"the session's report: {sorted(p.name for p in (root / 'reports').rglob('*'))}")
            # when, at which frame, and that it has no stack by design (no signal)
            lost = report.read_text()
            first.check(re.search(r"^time_utc: \d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z$", lost, re.M) and
                        re.search(r"^time_since_start_ms: \d+$", lost, re.M) and re.search(r"^frame: [1-9]\d*$", lost, re.M),
                        f"the report's time and frame: {lost}")
            first.check(re.search(r"^stack: none \(no signal", lost, re.M), f"no stack, said so: {lost}")
        finally:
            await first.close()
        async with Editor(create=True, name="Display Lost Restart CI", env=env) as ed:
            reports = await ed.call("get_crash_reports")
            lost = [r for r in reports["reports"] if r["id"] == session]
            ed.check(lost and lost[0]["kind"] == "crash" and "display connection was lost" in lost[0].get("reason", ""),
                     f"the next start lists the session with its reason: {reports['reports'][:3]}")


def cli_batch(args: list[str], lines: list[dict], env: dict[str, str], cwd: Path) -> "subprocess.CompletedProcess":
    import subprocess
    text = "".join(json.dumps(line) + "\n" for line in lines)
    return subprocess.run(harness.editor_command() + ["batch", "--json", *args], input=text, capture_output=True,
                          text=True, timeout=600, env=env, cwd=str(cwd))


async def test_a_lost_editor_says_why():
    """#706: an editor that crashes during a session is named as such wherever the call came from: the
    harness's error has the signal and the crash handler's line, `batch` against a one-shot editor
    the same, and `batch` against an HTTP editor says it no longer runs (its stderr is not the
    CLI's to read), instead of a bare "Connection closed"."""
    crash_env = {"JASPERENGINE_CRASH_REPORT_DIR": tempfile.mkdtemp(prefix="jasper-lost-root-")}
    lines = [{"tool": "debug_crash", "arguments": {"mode": "segv"}}, {"tool": "wait", "arguments": {"frames": 30}},
             {"tool": "editor_status", "arguments": {}}]
    work = Path(tempfile.mkdtemp(prefix="jasper-lost-"))
    kept: list[Path] = []
    try:
        # the harness: the next call after the crash
        made = Editor(create=True, name="Lost Harness CI", env=crash_env, extra_args=["--allow-debug-crash"], keep=True)
        await made.__aenter__()
        try:
            await made.call("debug_crash", mode="segv")
            try:
                for _ in range(50):
                    await made.call("editor_status")
                made.fail("the editor kept answering after debug_crash segv")
            except harness.ProtocolError as error:
                text = str(error)
            print(f"[lost] harness: {text[:600]}")
            made.check("killed by SIGSEGV" in text and "JASPERENGINE CRASH:" in text and "tools/call editor_status" in text,
                       f"the harness names the crash: {text[:2000]}")
            project = made.project
        finally:
            await made.close()
            if made.scratch:
                kept.append(made.scratch.root)

        # a one-shot editor the CLI starts on that project
        env = dict(os.environ, HOME=str(work), JASPERENGINE_ALLOW_DEBUG_CRASH="1", **crash_env)
        for key in ("JASPER_MCP_URL", "JASPER_MCP_TOKEN", "DISPLAY", "WAYLAND_DISPLAY", "XDG_CONFIG_HOME"):
            env.pop(key, None)
        run = await asyncio.to_thread(cli_batch, ["--project", str(project)], lines, env, work)
        out = run.stdout + run.stderr
        print(f"[lost] one-shot: exit {run.returncode}: {out[-600:]}")
        if run.returncode != 3 or "was killed by SIGSEGV" not in out or "JASPERENGINE CRASH:" not in out:
            raise AssertionError(f"one-shot batch: exit 3 naming SIGSEGV and the crash line, got {run.returncode}: {out[-3000:]}")

        # an HTTP editor the CLI attaches to (its instance file, so its HOME)
        port = harness.free_port()
        http = Editor(create=True, name="Lost Http CI", env=crash_env, extra_args=["--http-port", str(port), "--allow-debug-crash"])
        await http.__aenter__()
        try:
            await http.call("editor_status")  # Wait for instance registration before the CLI looks up the editor.
            env = dict(env, HOME=str(http.scratch.home))
            env.pop("JASPERENGINE_ALLOW_DEBUG_CRASH", None)
            run = await asyncio.to_thread(cli_batch, ["--port", str(port), "--token", harness.HTTP_TOKEN], lines, env, work)
            out = run.stdout + run.stderr
            print(f"[lost] http: exit {run.returncode}: {out[-600:]}")
            http.check(run.returncode == 3 and "is no longer running" in out,
                       f"http batch: exit 3 saying the editor no longer runs, got {run.returncode}: {out[-3000:]}")
        finally:
            await http.close()
    finally:
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(crash_env["JASPERENGINE_CRASH_REPORT_DIR"], ignore_errors=True)
        for root in kept:
            shutil.rmtree(root, ignore_errors=True)


# -- the Gameplay Journal and user reports (docs/specs/shipped-game-diagnostics.md) ----------------


def jpeg_size(data: bytes):
    """A baseline or progressive JPEG's (width, height), from its SOF marker."""
    at = 2
    while at + 9 < len(data):
        if data[at] != 0xFF:
            return 0, 0
        marker = data[at + 1]
        length = int.from_bytes(data[at + 2:at + 4], "big")
        if marker in (0xC0, 0xC1, 0xC2):
            return int.from_bytes(data[at + 7:at + 9], "big"), int.from_bytes(data[at + 5:at + 7], "big")
        at += 2 + length
    return 0, 0


async def journal_scene(ed: Editor, name: str):
    """A 2D scene with a red background, saved: Play shows a red frame."""
    made = await ed.call("create_scene", name=name, type="2D", path=f"scenes/{name}")
    scene = made["scene"]["id"]
    await ed.call("set_scene_settings", scene=scene, settings={"background_color": [1.0, 0.0, 0.0, 1.0]})
    await ed.call("save_scene", scene=scene)
    return scene


async def journal_entries(ed: Editor, since: int):
    return [e["message"] for e in (await ed.call("read_console", since=since, categories=["journal"], limit=200))["entries"]]


async def test_journal_engine_events(ed: Editor):
    scene = await journal_scene(ed, "JournalEvents")
    since = (await ed.call("read_console", limit=1))["next_cursor"]
    await ed.call("play", action="start", scene=scene)
    await ed.call("wait", frames=3)
    await ed.call("play", action="pause")
    await ed.call("play", action="resume")
    await ed.call("wait", frames=2)
    await ed.call("play", action="stop")
    messages = await journal_entries(ed, since)
    ed.check(any(m.startswith("engine.play state=start") for m in messages), f"engine.play start: {messages}")
    ed.check(any(m.startswith("engine.play state=pause") for m in messages), f"engine.play pause: {messages}")
    ed.check(any(m.startswith("engine.scene_loaded ") and "name=JournalEvents" in m for m in messages),
             f"engine.scene_loaded: {messages}")
    ed.check(all(not m.startswith("+") for m in messages), f"the Console shows the entry without its time: {messages}")

    await ed.call("set_project_settings", values={"player.crash.journal_engine_events": False})
    since = (await ed.call("read_console", limit=1))["next_cursor"]
    await ed.call("play", action="start", scene=scene)
    await ed.call("wait", frames=3)
    await ed.call("play", action="stop")
    messages = await journal_entries(ed, since)
    ed.check_eq([m for m in messages if m.startswith("engine.")], [], "no engine entries with Journal Engine Events off")
    await ed.call("set_project_settings", values={"player.crash.journal_engine_events": True})


async def test_journal_in_console(ed: Editor):
    scene = await journal_scene(ed, "JournalConsole")
    await ed.call("play", action="start", scene=scene)
    since = (await ed.call("read_console", limit=1))["next_cursor"]
    values = (await ed.call("eval_lua", code=(
        'Journal.log("test.kind", {a = 1}) '
        'local e = Journal.getEntries(1)[1] '
        'return e.kind, e.frame >= 0, Journal.enabled, Journal.getText():sub(1, 23)')))["values"]
    await ed.call("play", action="stop")
    ed.check_eq(values, ["test.kind", True, True, "JasperEngine journal v1"], "Journal.getEntries and getText")
    messages = await journal_entries(ed, since)
    ed.check("test.kind a=1" in messages, f"read_console categories journal: {messages}")


async def test_user_report_screenshot(ed: Editor):
    scene = await journal_scene(ed, "UserReport")
    await ed.call("play", action="start", scene=scene)
    await ed.call("wait", frames=5)
    await ed.call("eval_lua", code="_G.shot = nil; Crash.beginReport(function(ok, err) _G.shot = ok; _G.shotError = err end)")
    waited = await ed.call_raw("wait", {"until": "_G.shot ~= nil", "timeout_seconds": 60})
    ed.check(not waited.is_error, f"the capture's callback ran: {waited.text[:500]}")
    values = (await ed.call("eval_lua", code=(
        'local r, err = Crash.createReport{note = "x", category = "gameplay", fields = {level = "forest-2"}} '
        'return _G.shot, tostring(_G.shotError), r and r.id or err, r and r.kind, r and r.category')))["values"]
    await ed.call("play", action="stop")
    ed.check_eq(values[0], True, f"a screenshot is in the draft: {values}")
    report_id = values[2]
    ed.check_eq(values[3:], ["user", "gameplay"], f"the report table: {values}")

    listed = await ed.call("get_crash_reports", kinds=["user"], files=["user.txt"])
    users = [r for r in listed["reports"] if r["id"] == report_id]
    ed.check(users and all(r["kind"] == "user" for r in listed["reports"]), f"only user reports, including this one: {listed}")
    crashes = await ed.call("get_crash_reports", kinds=["crash"])
    ed.check(not any(r["id"] == report_id for r in crashes["reports"]), f"a user report listed as a crash: {crashes}")
    folder = Path(users[0]["folder"])
    jpeg = (folder / "screenshot.jpg").read_bytes()
    ed.check(jpeg[:2] == b"\xff\xd8", "screenshot.jpg is a JPEG")
    ed.check(len(jpeg) <= 600 * 1024, f"at most 600 KiB: {len(jpeg)}")
    width, height = jpeg_size(jpeg)
    ed.check(0 < width <= 1280, f"at most 1280 px wide: {width}x{height}")
    # the centre against a red image of that size (diff_images decodes the JPEG)
    project = ed.project
    shutil.copy(folder / "screenshot.jpg", project / "user-report-shot.jpg")
    (project / "user-report-red.png").write_bytes(pngdiff.encode(width, height, bytes([255, 0, 0, 255]) * (width * height)))
    diff = await ed.call("diff_images", a="user-report-shot.jpg", b="user-report-red.png", tolerance=24, max_fraction=0.0,
                         max_diff=255, max_mean=255, crop=[width // 2 - 8, height // 2 - 8, 16, 16], image="none")
    ed.check(diff["ok"], f"the centre is the red frame: {diff}")
    ed.check((folder / "journal.txt").is_file() and (folder / "device.json").is_file(), "journal.txt and device.json")
    await ed.call("eval_lua", allow_edit_mode=True, code=f'return Crash.markHandled("{report_id}")')


async def test_read_report_file(ed: Editor):
    scene = await journal_scene(ed, "ReadReportFile")
    await ed.call("play", action="start", scene=scene)
    values = (await ed.call("eval_lua", code=(
        'local r, err = Crash.createReport{note = "read me"} '
        'if not r then return err end '
        'local bytes = Crash.readReportFile(r.id, "user.txt") '
        'local missing, why = Crash.readReportFile(r.id, "nope.txt") '
        'local escape = Crash.readReportFile(r.id, "../" .. r.id .. "/user.txt") '
        'Crash.markHandled(r.id) '
        'return r.id, bytes, missing == nil, why, escape == nil')))["values"]
    await ed.call("play", action="stop")
    ed.check(len(values) == 5, f"a report was created: {values}")
    report_id, text = values[0], values[1]
    listed = await ed.call("get_crash_reports")
    folder = Path([r for r in listed["reports"] if r["id"] == report_id][0]["folder"])
    ed.check_eq(text, (folder / "user.txt").read_text(), "readReportFile returns the file's bytes")
    ed.check_eq(values[2:], [True, "not_found", True], "an unknown or escaping name: nil, not_found")

def group_fixtures(into: Path, copies: int = 1) -> dict:
    """The shared fixture folders under `into` (as tools/crash/test_symbolicate.py: every file dated
    its folder's session time + the offset); copies > 1 repeats each under another pid"""
    expected = json.loads((GROUP_FIXTURES / "expected.json").read_text())
    into.mkdir(parents=True, exist_ok=True)
    for folder in sorted(p for p in GROUP_FIXTURES.iterdir() if p.is_dir()):
        match = re.match(r"(\d{4})(\d{2})(\d{2})T(\d{2})(\d{2})(\d{2})Z", folder.name)
        when = calendar.timegm(tuple(int(g) for g in match.groups()) + (0, 0, 0)) + expected["mtime_offset_seconds"]
        for copy in range(copies):
            name = folder.name if copies == 1 else f"{folder.name[:16]}-{copy:02d}{folder.name[17:]}"
            shutil.copytree(folder, into / name)
            for file in (into / name).iterdir():
                os.utime(file, (when, when))
    return expected


async def test_crash_reports_folder_group(ed: Editor):
    root = ed.scratch.root / "game-crash-root"
    expected = group_fixtures(root / "reports")
    # a game's crash root as pulled from a device holds reports/
    grouped = await ed.call("get_crash_reports", folder=str(root), group=True)
    got = [{k: g[k] for k in GROUP_KEYS} for g in grouped["groups"]]
    ed.check_eq(got, expected["groups"], "the groups of tools/crash/fixtures/group/expected.json")
    ed.check_eq(grouped["folder"], str(root / "reports"), "the report folders are in reports/")
    ed.check_eq(grouped.get("next"), f"Names need symbols: python3 -I tools/crash/symbolicate.py --group {root / 'reports'} --symbols <dir>",
                "an unresolved group names the symbolicate command")

    users = await ed.call("get_crash_reports", folder=str(root / "reports"), kinds=["user"], files=["journal.txt", "user.txt"])
    ed.check_eq([r["kind"] for r in users["reports"]], ["user"], "kinds filters")
    texts = users["reports"][0].get("texts", {})
    ed.check("level.start" in texts.get("journal.txt", ""), f"files inlines journal.txt: {texts}")
    ed.check(texts.get("user.txt", "").startswith("JasperEngine user report v1"), f"and user.txt: {texts}")
    crashes = await ed.call("get_crash_reports", folder=str(root / "reports"), kinds=["crash", "hang"], limit=100)
    ed.check_eq(sorted({r["kind"] for r in crashes["reports"]}), ["crash", "hang"], "two kinds")
    ed.check_eq(len(crashes["reports"]), 7, "6 crashes and a hang")

    missing = root / "nothing-here"
    text = await ed.call("get_crash_reports", folder=str(missing), expect_error=True)
    ed.check(f"No report folder at {missing}: give a reports root (it holds <yyyymmddThhmmssZ>-<pid> folders)." in text,
             f"a missing folder: {text}")
    text = await ed.call("get_crash_reports", files=["../secret.txt"], expect_error=True)
    ed.check("not a file name" in text, f"files takes names, not paths: {text}")

    # R32: group over 100 folders answers within 200 ms (a budget: the benchmark run enforces it)
    many = ed.scratch.root / "many-reports"
    group_fixtures(many, copies=13)
    started = time.monotonic()
    big = await ed.call("get_crash_reports", folder=str(many), group=True)
    elapsed = time.monotonic() - started
    ed.check_eq(big["reports_read"], 117, "117 folders read")
    ed.check_eq(sorted((g["signature"], g["count"]) for g in big["groups"]),
                sorted((g["signature"], g["count"] * 13) for g in expected["groups"]), "the counts scale")
    slow = harness.over_budget("get_crash_reports group over 117 folders", {"answer": elapsed}, 0.2)
    ed.check(not slow, f"get_crash_reports group answered in {elapsed:.3f} s")


async def click_raw(ui: ui_input.Ui, item: dict) -> None:
    """a click whose handler may open a picker: ui.click's frame pacer is refused while one holds the editor"""
    x, y = ui.centre(item["rect"])
    ui.xdo("mousemove", str(x), str(y))
    await ui.frames(4)
    ui.xdo("mousedown", "1")
    await ui.frames(2)
    ui.xdo("mouseup", "1")


async def test_crash_reports_window():
    async with Editor(create=True, name="Crash Reports Window CI", xvfb="harness") as ed:
        root = ed.scratch.root / "device-crash"
        group_fixtures(root / "reports")
        window = "Crash Reports"
        focused = await ed.call("focus_window", window="crash_reports")
        ed.check(focused["shown"], f"focus_window crash_reports shows the window: {focused}")
        ui = ui_input.for_editor(ed)
        for label in ("Group Similar", "Open Folder...", "Mark Handled"):
            ed.check(await ui.find(label, window), f"the window draws {label}")

        await click_raw(ui, await ui.find("Open Folder...", window))
        # editor_status runs on the main thread until the picker takes it over. The picker
        # can also answer a queued status call with its dialog, but refuses the frame pacer.
        picker = None
        for _ in range(80):
            picker = ((await ed.call_raw("editor_status", {})).structured or {}).get("dialog")
            if picker and picker["kind"] == "file_picker":
                break
        ed.check(picker and picker["kind"] == "file_picker", f"Open Folder... asks for a folder: {picker}")
        await ed.call("respond_dialog", values={"path": str(root)})

        evidence = Path(os.environ.get("JE_EVIDENCE_DIR") or os.environ.get("JASPER_MCP_EVIDENCE_DIR") or ed.scratch.root) / "crash-reports"
        evidence.mkdir(parents=True, exist_ok=True)
        crash = "20261104T100000Z-4001"
        # a row spans every column, but is drawn while the Kind column clips it: find_ui_item reports its
        # centre as not visible, so it is clicked inside the Kind column
        row = None
        for _ in range(60):
            items = (await ed.call("find_ui_item", label=f"##row_{crash}", window=window)).get("items", [])
            if items:
                row = items[0]
                break
            await ui.frames(2)
        ed.check(row is not None, "the opened folder's reports are listed")
        await ui.click(ui.at(row["rect"], (12, row["rect"]["height"] / 2)))
        await ed.screenshot("editor", evidence / "crash-reports-window.png", focus=False, max_width=0)
        await ui.click_item("Mark Handled", window)
        handled = root / "reports" / crash / "handled"
        for _ in range(60):
            if handled.exists():
                break
            await ui.frames(2)
        ed.check(handled.is_file(), "Mark Handled writes handled into the selected report's folder")
        others = [p.name for p in (root / "reports").glob("*/handled") if p.parent.name != crash]
        ed.check_eq(others, [], "only the selected report is marked")

        await ui.click_item("Group Similar", window)
        await ui.frames(4)
        await ed.screenshot("editor", evidence / "crash-reports-window-grouped.png", focus=False, max_width=0)
        local = (ed.project / ".jasperengine" / "user" / "build.yaml").read_text()
        ed.check(str(root) in local, f"the folder is remembered for the project: {local}")
