"""Fixed-step play control and standalone process adapters; no game project is required."""

import asyncio
import json
import os
import re
import shutil
import stat
import subprocess
from pathlib import Path

import harness
from harness import Editor, HttpSession, free_port, make_native_player, project_player_name, record_built_player, skip
from htmlui_pixels import decode_png

EDITOR = {"create": True, "name": "Play Clock"}
CI = True


async def clock(ed: Editor) -> dict:
    return (await ed.call("get_play_state"))["time"]


def make_script(path: Path, body: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("#!/bin/sh\n" + body)
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return path


async def test_auto_pause_freezes_between_calls(ed: Editor):
    await ed.call("play", action="start", auto_pause=True, fixed_fps=60, time_scale=1)
    try:
        before = await clock(ed)
        ed.check(before["held"], before)
        # Keep the editor drawing while the simulation is held between commands.
        await ed.screenshot("game", max_width=160)
        after = await clock(ed)
        ed.check_eq(after["frames"], before["frames"])
        ed.check_eq(after["game_time"], before["game_time"])
        dt = await ed.call("eval_lua", code="return Time.captureDeltaTime")
        ed.check(abs(dt["values"][0] - 1 / 60) < 1e-9, dt)
        await ed.call("play", action="stop")
        await ed.call("play", action="start")
        kept = await clock(ed)
        ed.check(kept["held"] and kept["auto_pause"] and kept["fixed_fps"] == 60,
                 "MCP clock settings survive Stop and apply to the next session")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0, time_scale=1)


async def test_play_owner_across_clients():
    """#598: play start's owner holds the session against another client's Play changes (refused, naming the
    owner and the fix); the owner and force go through; no owner is the shared session it always was."""
    port = free_port()
    async with Editor(create=True, name="Play Owner", extra_args=["--http-port", str(port)]) as ed:
        await ed.call("editor_status")  # The main thread answers after HTTP startup.
        other = HttpSession(port, token=harness.HTTP_TOKEN)
        await asyncio.to_thread(other.initialize)

        async def by_other(tool: str, args: dict) -> tuple[bool, str]:
            answer = await asyncio.to_thread(other.request, "tools/call", {"name": tool, "arguments": args})
            result = answer.response["result"]
            return bool(result.get("isError")), " ".join(c.get("text", "") for c in result.get("content", []))

        started = await ed.call("play", action="start", owner="agent-a")
        ed.check_eq(started.get("owner"), "agent-a", f"the start's result names the owner: {started}")
        status = await ed.call("editor_status")
        ed.check_eq(status.get("play_owner"), "agent-a", "editor_status shows the session is taken")
        for tool, args in (("play", {"action": "stop"}), ("play", {"action": "pause"}), ("play", {"action": "step"}),
                           ("play", {"action": "stop", "owner": "agent-b"}), ("play", {"action": "start"}),
                           ("play", {"action": "restart"}), ("record_game", {"frames": 1})):
            failed, text = await by_other(tool, args)
            ed.check(failed and 'held by owner "agent-a"' in text and "Pass owner" in text, f"{tool} {args}: {text}")
        ed.check_eq((await ed.call("get_play_state"))["state"], "playing", "the owned session ran on")

        # the owner drives it; another client takes it over only with force
        await ed.call("play", action="pause", owner="agent-a")
        await ed.call("play", action="resume", owner="agent-a")
        failed, text = await by_other("play", {"action": "stop", "force": True})
        ed.check(not failed, f"force stops another owner's session: {text}")
        ed.check_eq((await ed.call("get_play_state"))["state"], "stopped")

        # no owner: anyone stops it, as before
        await ed.call("play", action="start")
        ed.check("play_owner" not in await ed.call("editor_status"), "no owner, none reported")
        failed, text = await by_other("play", {"action": "stop"})
        ed.check(not failed, f"an unowned session is shared: {text}")


async def test_play_saves_only_its_clients_scenes():
    """#598 (owner decision 2026-12-08): an MCP client's play start saves only the modified scenes that client alone
    changed; the others play from memory and stay modified, listed in not_saved with who changed them. A client is a
    stateful session (stdio, an HTTP Mcp-Session-Id), else the name a `call --client` gives, else every unnamed
    one-shot `call` together."""
    port = free_port()
    async with Editor(create=True, name="Play Saves", extra_args=["--http-port", str(port)]) as ed:
        await ed.call("editor_status")
        other = HttpSession(port, token=harness.HTTP_TOKEN)
        await asyncio.to_thread(other.initialize)

        async def stdio(tool: str, args: dict) -> dict:
            return await ed.call(tool, **args)

        async def http(tool: str, args: dict) -> dict:
            answer = await asyncio.to_thread(other.request, "tools/call", {"name": tool, "arguments": args})
            result = answer.response["result"]
            ed.check(not result.get("isError"), f"{tool} {args} by the HTTP client: {result}")
            return result.get("structuredContent") or {}

        def call_cli(name: str | None = None, env_name: str | None = None):
            """One `jasperengine-editor call` process per call, as an agent scripting the CLI runs them."""
            async def run(tool: str, args: dict) -> dict:
                env = {k: v for k, v in os.environ.items() if k not in ("JASPER_MCP_URL", "JASPER_MCP_CLIENT")}
                if env_name:
                    env["JASPER_MCP_CLIENT"] = env_name
                argv = [*harness.editor_command(), "call", "--port", str(port), "--token", harness.HTTP_TOKEN, "--json",
                        *(["--client", name] if name else []), tool, json.dumps(args)]
                p = await asyncio.to_thread(subprocess.run, argv, env=env, capture_output=True, text=True, timeout=300)
                envelope = json.loads(p.stdout.strip().splitlines()[-1]) if p.stdout.strip() else {}
                ed.check(p.returncode == 0 and envelope.get("ok"), f"call {tool} {args}: {p.returncode} {p.stdout[-800:]} {p.stderr[-800:]}")
                structured = envelope.get("structured") or {}
                # a reply that names a job: `call` waits for it and prints get_job's, the reply inside
                return structured["result"] if isinstance(structured.get("result"), dict) and "job_id" in structured else structured
            return run

        scenes = {}
        for name in ("Main", "Side1", "Side2", "Child"):
            scenes[name] = (await ed.call("create_scene", name=name, type="3D", path=f"scenes/{name}"))["scene"]["id"]
        await ed.call("create_entity", scene=scenes["Main"], type="camera", name="Main Camera", position=[0, 2, 8])
        await ed.call("set_main_camera", scene=scenes["Main"], entity="Main Camera")
        await ed.call("set_child_scene", scene=scenes["Main"], child=scenes["Child"], start_active=True)
        await ed.call("save_scene", all=True)

        def on_disk(scene: str, entity: str) -> bool:
            return entity in (ed.project / "scenes" / f"{scene}.scene").read_text()

        count = [0]

        async def edit(client, scene: str) -> str:
            count[0] += 1
            entity = f"Edit{count[0]}"
            await client("create_entity", {"scene": scenes[scene], "type": "empty", "name": entity})
            return entity

        async def play(client, what: str, saved: list[str], not_saved: dict[str, int]) -> dict:
            started = await client("play", {"action": "start", "scene": scenes["Main"]})
            ed.check_eq(sorted(started.get("saved_scenes", [])), sorted(saved), f"{what}: saved_scenes {started}")
            got = {entry["scene"]: entry for entry in started.get("not_saved", [])}
            ed.check_eq(sorted(got), sorted(not_saved), f"{what}: not_saved {started}")
            for scene, editors in not_saved.items():
                ed.check_eq(len(got[scene]["changed_by"]), editors, f"{what}: who changed {scene}: {got[scene]}")
            if not_saved:
                ed.check("save_scene" in started.get("next", ""), f"{what}: next says how to save: {started}")
            return started

        async def reset(client):
            await client("play", {"action": "stop"})
            await ed.call("save_scene", all=True)

        # two stateful clients: each Play saves its own scene only; the other's plays from memory
        mine, theirs = await edit(stdio, "Side1"), await edit(http, "Side2")
        await play(stdio, "stdio plays", ["Side1"], {"Side2": 1})
        ed.check(on_disk("Side1", mine) and not on_disk("Side2", theirs), "only the stdio client's scene was written")
        await stdio("play", {"action": "stop"})
        await play(http, "HTTP plays", ["Side2"], {})
        ed.check(on_disk("Side2", theirs), "the HTTP client's Play saved its own scene")
        await reset(http)

        # a stateful client and a bare `call`
        mine, theirs = await edit(stdio, "Side1"), await edit(call_cli(), "Side2")
        await play(call_cli(), "bare call plays", ["Side2"], {"Side1": 1})
        ed.check(on_disk("Side2", theirs) and not on_disk("Side1", mine), "the bare call saved only its own")
        await reset(stdio)

        # two bare `call`s are one client: today's implicit save of its own edits
        first, second = await edit(call_cli(), "Side1"), await edit(call_cli(), "Side2")
        await play(call_cli(), "bare calls", ["Side1", "Side2"], {})
        ed.check(on_disk("Side1", first) and on_disk("Side2", second), "every bare call's scene saved")
        await reset(stdio)

        # named calls (--client, JASPER_MCP_CLIENT) are separate clients
        alpha, beta = await edit(call_cli("alpha"), "Side1"), await edit(call_cli(env_name="beta"), "Side2")
        await play(call_cli(env_name="alpha"), "alpha plays", ["Side1"], {"Side2": 1})
        ed.check(on_disk("Side1", alpha) and not on_disk("Side2", beta), "alpha saved only its own")
        await reset(stdio)

        # one scene two clients changed is nobody's to save: it plays from memory, both named
        mine, theirs = await edit(stdio, "Side1"), await edit(http, "Side1")
        await play(stdio, "shared scene", [], {"Side1": 2})
        ed.check(not on_disk("Side1", mine) and not on_disk("Side1", theirs), "the shared scene was not written")
        await reset(stdio)

        # another client's change to a scene the played one loads: in the game, not on disk
        theirs = await edit(http, "Child")
        await play(stdio, "child scene", [], {"Child": 1})
        running = await ed.call("list_runtime_entities", scene=scenes["Child"], name_contains=theirs)
        ed.check(any(e.get("name") == theirs for e in running.get("entities", [])), f"Play runs the unsaved change: {running}")
        ed.check(not on_disk("Child", theirs), "the child scene was not written")
        await stdio("play", {"action": "stop"})
        state = {s["id"]: s for s in (await ed.call("list_scenes"))["scenes"]}
        ed.check(state[scenes["Child"]].get("modified"), f"the unsaved child scene stays modified: {state[scenes['Child']]}")


async def test_wait_advances_exact_frames(ed: Editor):
    await ed.call("play", action="start", auto_pause=True, fixed_fps=60, time_scale=1)
    try:
        before = await clock(ed)
        waited = await ed.call("wait", frames=6)
        ed.check_eq(waited["frames"], 6)
        ed.check(abs(waited["game_seconds"] - 0.1) < 1e-6, waited)
        ed.check_eq((await clock(ed))["frames"] - before["frames"], 6)
        timed = await ed.call("wait", game_seconds=0.05)
        ed.check_eq(timed["frames"], 3)
        stepped = await ed.call("play", action="step", frames=2)
        ed.check_eq(stepped["stepped_frames"], 2)
        ed.check(stepped["time"]["held"], "step restores the auto-pause hold")
        until = await ed.call("wait", until="Engine.frameCount % 10 == 3")
        ed.check_eq(until["reason"], "condition")
        ed.check_eq((await ed.call("eval_lua", code="return Engine.frameCount % 10"))["values"], [3])
        capped = await ed.call_raw("wait", {"until": "false", "game_seconds": 0.1})
        ed.check(capped.is_error and capped.structured["reason"] == "game_seconds", capped.text)
        ed.check_eq(capped.structured["frames"], 6, "an unmet condition stops at its game-time cap")
        await ed.call("play", action="set", time_scale=0.5)
        scaled = await ed.call("wait", frames=6)
        ed.check(abs(scaled["game_seconds"] - 0.05) < 1e-6, scaled)
        cut = await ed.call("wait", frames=2, input=[
            {"type": "key", "key": "up", "action": "down"},
            {"type": "wait", "frames": 100},
            {"type": "key", "key": "up", "action": "up"}])
        ed.check(cut["input"]["cut_short"], cut)
        ed.check_eq((await ed.call("eval_lua", code="return Input.isKeyPressed(Input.KEY_UP)"))["values"], [False],
                    "cutting an input sequence short releases its held keys")
        await ed.check_error("play", action="set", time_scale=-1)
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0, time_scale=1)


async def test_run_build_flags_lua_errors(ed: Editor):
    name = await project_player_name(ed)
    broken = make_native_player(ed.scratch.root / "fake-players" / "broken" / name, (
        'int main(void){ printf("Scene loaded\\n");'
        ' printf("(ERROR): Lua init() failed for \'PlayerProbe\': scripts/PlayerProbe.lua:12: boom\\n");'
        ' printf("(WARN): something odd\\n"); fflush(stdout); return 0; }\n'))
    record_built_player(ed.project, broken)   # stands in for build_project mode=desktop
    # the run ends when the player exits (its output read to the end), not after a fixed half
    # second a loaded host may spend starting it
    raw = await ed.call_raw("run_build", {"path": str(broken), "seconds": 30, "screenshot": False})
    ed.check(not raw.is_error, raw.text)
    r = raw.value
    ed.check_eq(r["error_count"], 1, f"errors: {r}")
    ed.check("Lua init() failed" in r["errors"][0], f"errors: {r['errors']}")
    ed.check_eq(r["warning_count"], 1, "warnings")
    ed.check(not r["crashed"], "a script error is not a crash")
    ed.check("ERROR" in raw.text, f"text: {raw.text}")
    await ed.check_error("run_build", {"path": str(broken), "input": [{"type": "gamepad", "button": "a"}]})
    await ed.check_error("run_build", {"path": str(broken), "input": [{"type": "key", "key": "nokey"}]},
                         contains="unknown key")


async def test_run_build_input_reaches_window(ed: Editor):
    xev = shutil.which("xev")
    if not xev:
        skip("xev not installed (stands in for a player window)")
    name = await project_player_name(ed)
    player = make_native_player(ed.scratch.root / "fake-players" / "xev" / name, (
        'int main(void){ execl("' + xev + '", "xev", "-geometry", "400x300+0+0", (char*)0); return 127; }\n'))
    record_built_player(ed.project, player)
    raw = await ed.call_raw("run_build", {
        "path": str(player),
        "input_delay_seconds": 0.1,
        "input": [
            {"type": "mouse", "action": "click", "x": 0.5, "y": 0.5},
            {"type": "key", "key": "space"},
            {"type": "text", "text": "Hi"},
            {"type": "screenshot"},
            {"type": "mouse", "action": "move", "x": 10, "y": 20},
        ],
        "screenshots_at": [0.05],
        "max_width": 400,
    })
    ed.check(not raw.is_error, raw.text)
    r = raw.value
    print("[test] xev run:", raw.text[:600])
    inp = r["input"]
    ed.check_eq(inp["actions_done"], inp["actions_total"], f"input: {inp}")
    ed.check("error" not in inp, f"input error: {inp}")
    log = "\n".join(r["log"]) + "\n" + Path(r["log_file"]).read_text()
    ed.check("ButtonPress" in log and "ButtonRelease" in log, "the click reached the window")
    ed.check("(keysym 0x20, space)" in log, "space reached the window")
    ed.check("(keysym 0x48, H)" in log or "(keysym 0x68, h)" in log, "typed text reached the window")
    ed.check("MotionNotify" in log, "pointer motion")
    # the input's screenshot is the player window's pixels; screenshots_at is the player's own frame
    # (--screenshot-at), which xev does not write: no image, never a grab (#989)
    shots = {s["from"]: s for s in r["screenshots"]}
    ed.check_eq(set(shots), {"player", "input"}, f"{r['screenshots']}")
    ed.check("image" in shots["input"] and "image" not in shots["player"], f"{r['screenshots']}")
    ed.check("wrote no frame" in shots["player"]["error"], f"{shots['player']}")
    ed.check_eq(len(raw.images), 1, f"the input's screenshot: {r.get('screenshots')}")
    for i, (data, _) in enumerate(raw.images):
        (ed.scratch.root / f"player-input-{i}.png").write_bytes(data)


# #1007: a tap on space lights the background white for 0.3 s of game time (a short effect), then black
FLASH = """---@class TapFlash : ScriptInstance
local TapFlash = { properties = {} }

function TapFlash:init()
    flashLeft = 0
    self.scene:setBackgroundColor(0, 0, 0, 1)
    RegisterEngineEvent(self, "onUpdate")
end

function TapFlash:onUpdate()
    if Input.getKeyDown(Input.KEY_SPACE) then flashLeft = 0.3 end
    if flashLeft > 0 then
        self.scene:setBackgroundColor(1, 1, 1, 1)
        flashLeft = flashLeft - Engine.deltatime
    else
        self.scene:setBackgroundColor(0, 0, 0, 1)
    end
end

return TapFlash
"""

TAP = [{"type": "key", "key": "space", "hold_frames": 0}]
DRIFT = re.compile(r"(?m)^(\d+) frame\(s\) \([0-9.]+ s of game time\) ran between the end of send_input")
FLASH_SCENE: dict = {}


async def flash_scene(ed: Editor) -> int:
    if FLASH_SCENE.get("ed") is not ed:
        # 2D: the background colour is what the camera clears to (a 3D scene draws its sky over it)
        made = (await ed.call("create_scene", name="TapFlash", type="2D", path="scenes/TapFlash"))["scene"]["id"]
        await ed.call("create_entity", scene=made, type="camera", name="Main Camera")
        await ed.call("set_main_camera", scene=made, entity="Main Camera")
        holder = await ed.call("create_entity", scene=made, type="empty", name="Flash")
        await ed.call("create_script", kind="lua", name="TapFlash", content=FLASH, scene=made, entity=holder["entity_id"])
        await ed.call("save_scene", scene=made)
        FLASH_SCENE.update(ed=ed, scene=made)
    return FLASH_SCENE["scene"]


def centre_brightness(png: bytes) -> int:
    width, height, channels, rows = decode_png(png)
    row = rows[height // 2]
    return sum(row[(width // 2) * channels + k] for k in range(3)) // 3


async def shoot(ed: Editor, view: str = "game"):
    shot = await ed.call_raw("screenshot", {"view": view, "max_width": 160})
    ed.check(not shot.is_error and shot.images and (shot.structured or {}).get("view") == view, shot.text)
    return shot


async def test_held_game_shows_a_short_effect_after_input(ed: Editor):
    """#1007 guard (the route predates the issue): with auto_pause and a fixed step, a tap followed by a
    screenshot shows the 0.3 s flash K frames after the tap, the same image and game time on every run, and
    stepping past 0.3 s ends it. No hint: nothing ran between the calls."""
    scene = await flash_scene(ed)
    await ed.call("play", action="start", scene=scene, auto_pause=True, fixed_fps=60, time_scale=1)
    try:
        images, spans = set(), set()
        for run in range(10):
            before = await clock(ed)
            sent = await ed.call("send_input", events=TAP, frames_after=6)
            ed.check(sent["time"]["held"], f"run {run}: held after the input: {sent['time']}")
            # A screenshot waits for settled draws. The simulation must stay at the input's last frame.
            shot = await shoot(ed)
            ed.check(centre_brightness(shot.images[0][0]) > 200, f"run {run}: the flash is in the image: {shot.structured}")
            ed.check(DRIFT.search(shot.structured.get("next", "")) is None,
                     f"run {run}: a held game needs no hint: {shot.structured}")
            images.add(shot.images[0][0])
            # game_time is reported to the millisecond: frames are the exact count, game time follows them
            after = await clock(ed)
            ed.check_eq(after["frames"], sent["time"]["frames"], f"run {run}: no game frame between input and image")
            ed.check_eq(after["game_time"], sent["time"]["game_time"], f"run {run}: the game clock stayed held")
            frames = after["frames"] - before["frames"]
            spans.add(frames)
            ed.check(abs(after["game_time"] - before["game_time"] - frames / 60) < 0.0015, f"run {run}: {before} -> {after}")
            await ed.call("wait", frames=30)
            later = await shoot(ed)
            if centre_brightness(later.images[0][0]) >= 50:
                left = (await ed.call("eval_lua", code="return {flashLeft, Engine.deltatime}"))["values"]
                ed.fail(f"run {run}: flash still visible after 0.5 s: {later.structured} (flashLeft, deltatime: {left})")
        ed.check_eq(len(images), 1, "the same image on every run")
        ed.check_eq(len(spans), 1, f"the same frames (each 1/60 s) from the tap to the image: {spans}")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0, time_scale=1)


async def test_screenshot_after_input_says_the_game_ran_on(ed: Editor):
    """#1007: in a game that runs in real time between calls, the first Game view screenshot after a send_input
    says, in next, how many frames ran since the input ended and how to hold the game; once per input (a Scene
    view image neither carries nor takes it; a wait, a new session or Stop drops it), counted from the latest
    input. A send_input into a game paused with play pause names the hold."""
    scene = await flash_scene(ed)
    await ed.call("play", action="start", scene=scene, auto_pause=False, fixed_fps=60, time_scale=1)
    try:
        def drift_frames(shot) -> int | None:
            match = DRIFT.search(shot.structured.get("next", ""))
            return int(match.group(1)) if match else None

        await ed.call("send_input", events=TAP)
        ended = (await ed.call("send_input", events=TAP))["time"]["frames"]
        # The views draw while the game runs. A wait here would consume the pending hint.
        scene_shot = await shoot(ed, "scene")
        ed.check(drift_frames(scene_shot) is None, f"Scene view: {scene_shot.structured}")
        shot = await shoot(ed)
        first = drift_frames(shot)
        now = (await clock(ed))["frames"]
        ed.check(first is not None and 1 <= first <= now - ended,
                 f"the hint counts the frames since the latest input ended: {first} of {now - ended}: {shot.structured}")
        ed.check("auto_pause: true, fixed_fps: 60" in shot.structured["next"], f"the first hint gives the route: {shot.structured}")
        ed.check(drift_frames(await shoot(ed)) is None, "said once per input")

        # the route once a session; a later input gets only the measure
        await ed.call("send_input", events=TAP)
        again = await shoot(ed)
        ed.check(drift_frames(again) is not None and "auto_pause" not in again.structured["next"],
                 f"the second hint of a session is the measure alone: {again.structured}")

        await ed.call("send_input", events=TAP)
        await ed.call("wait", frames=2)
        ed.check(drift_frames(await shoot(ed)) is None, "a wait after the input runs the game on purpose")

        await ed.call("send_input", events=TAP)
        await ed.call("play", action="restart", scene=scene)
        ed.check(drift_frames(await shoot(ed)) is None, "an input of an earlier session is not this one's")

        await ed.call("send_input", events=TAP)
        await ed.call("play", action="stop")
        stopped = await shoot(ed)
        ed.check(stopped.structured.get("playing") is False and drift_frames(stopped) is None, f"edit mode: {stopped.structured}")

        await ed.call("play", action="start", scene=scene)
        await ed.call("play", action="pause")
        await ed.check_error("send_input", {"events": TAP}, contains="auto_pause: true")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0, time_scale=1)
