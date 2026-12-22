"""Input scripts and recordings as an agent sees them (docs/specs/input-recorder-and-input-scripts.md
AC7, AC10, AC11, AC14, AC15, AC17, R21): send_input {file} runs a script file's steps (wait until,
shot), a recording is refused there and replays from Play's start with play {input} (its shots into
Recordings/Input/<stem>/); the toolbar's Record Input records a Play into Tests/Input/ (one undo step)
and its replay matches every checkpoint; record_game replays a file (the same PNGs twice, shots per
resolution); a desktop player runs a script headless per resolution; Lua's InputRecording records and
replays. The replay transport (docs/specs/replay-transport-and-benchmark.md AC5-AC7): play pauses a
replay at a frame, a marker or its first divergence and reports it; the Game view's replay bar.

Scene InputRec (3D) with one cube running KeyCounter: it moves with the frames and the presses, and
checkpoints a math.random roll every frame (a replay without the recording's seed diverges at the
first checkpoint). Play runs with a fixed 1/60 s step. The player test needs JASPER_SLOW_BUILD=1
(the run's shared glcore runtime, tools/mcp/build_cache.py).
"""

import hashlib
import json
import os
import struct
import time
from pathlib import Path

import build_cache
from harness import Editor, skip
from job_result import wait_job

CI = True
EDITOR = {"create": True, "name": "Input Recording CI"}
PREBUILT_PLAYERS = ["glcore-release"]

TIMEOUT = int(os.environ.get("JASPER_BUILD_TIMEOUT", "3600"))

COUNTER = """---@class KeyCounter : ScriptInstance
local KeyCounter = { properties = {} }

function KeyCounter:init()
    presses = 0
    frames = 0
    self.go = GameObject(self.scene, self.entity)
    RegisterEngineEvent(self, "onUpdate")
    drawn = 0
    Engine.onDraw = function() if InputRecording.frame >= 0 then drawn = drawn + 1 end end
end

function KeyCounter:onUpdate()
    frames = frames + 1
    MenuReady = frames >= 30
    if Input.getKeyDown(Input.KEY_SPACE) then presses = presses + 1 end
    self.go.position = Vector3(frames * 0.01, 0, presses * 0.5)
    InputRecording.checkpoint("roll", math.random(1, 1000000))
    InputRecording.checkpoint("presses", presses)
    -- a marker while Record Input records (nil, err otherwise): the replay transport runs to it
    if frames == 45 then InputRecording.marker("halfway") end
    -- game state onDraw changes (replay-transport-and-benchmark.md R10): Fast Forward must not skip it
    InputRecording.checkpoint("drawn", drawn or 0)
end

return KeyCounter
"""

S: dict = {}


def script_file(events: list, **header) -> str:
    return json.dumps({"format": "jasperengine-input", "version": 1, "kind": "script", **header, "events": events})


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        return S
    S.clear()
    S["ed"] = ed
    made = await ed.call("create_scene", name="InputRec", type="3D", path="scenes/InputRec", in_build=True)
    S["scene"] = made["scene"]["id"]
    ent = await ed.call("create_entity", scene=S["scene"], type="cube", name="Counter")
    await ed.call("create_script", kind="lua", name="KeyCounter", content=COUNTER, scene=S["scene"], entity=ent["entity_id"])
    await ed.call("save_scene", scene=S["scene"])
    await ed.call("save_project")
    return S


async def start(ed: Editor, **extra) -> dict:
    s = await setup(ed)
    st = await ed.call("get_play_state")
    if st["state"] != "stopped":
        await ed.call("play", action="stop")
    started = await ed.call("play", action="start", scene=s["scene"], fixed_fps=60, **extra)
    ed.check_eq(started["state"], "playing", f"start: {started}")
    return started


async def stop(ed: Editor) -> None:
    await ed.call("play", action="stop", fixed_fps=0)


async def lua(ed: Editor, code: str):
    return (await ed.call("eval_lua", code=code))["values"][0]


def png_size(path) -> tuple[int, int]:
    with open(path, "rb") as f:
        head = f.read(24)
    return struct.unpack(">II", head[16:24])


async def disarm(ed: Editor) -> None:
    """Record Input off again: the tests share one editor."""
    state = await ed.call("get_play_state")
    if state.get("record_input", {}).get("armed"):
        await ed.call("run_command", id="playmode.recordInput")


async def wait_for_file(ed: Editor, path, what: str) -> None:
    relative = path.relative_to(ed.project).as_posix()
    for _ in range(120):
        record = (await ed.call("get_play_state")).get("record_input", {})
        ed.check(not record.get("error"), f"{what}: {record}")
        if record.get("last_file") == relative:
            ed.check(path.is_file(), f"{what}: no {path}")
            return
    ed.fail(f"{what}: no save receipt for {relative}: {record}")


async def test_send_input_file_steps(ed: Editor):
    """A script file: wait until the menu is ready, shot, press space; its shots come back."""
    await setup(ed)
    folder = ed.project / "Tests" / "Input"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "menu.input.json").write_text(script_file([
        {"type": "wait", "until": "MenuReady", "frames": 300},
        {"type": "shot", "name": "01_menu"},
        {"type": "key", "key": "space", "hold_ms": 50},
    ]))
    await start(ed)
    try:
        await ed.call("eval_lua", code="presses = 0")
        result = await ed.call("send_input", file="Tests/Input/menu.input.json")
        ed.check_eq(await lua(ed, "return presses"), 1, f"the press reached the game: {result}")
        shots = result.get("shots", [])
        ed.check_eq([s["name"] for s in shots], ["01_menu"], f"shots: {shots}")
        ed.check((ed.project / "Recordings" / "Input" / "menu" / "01_menu.png").is_file(), "the shot's PNG")
        # a wait until past its cap fails naming the condition
        (folder / "never.input.json").write_text(script_file([{"type": "wait", "until": "NeverTrue == true", "frames": 10}]))
        failed = await ed.call("send_input", file="Tests/Input/never.input.json", expect_error=True)
        ed.check("until timed out after 10 frames: NeverTrue == true" in failed, f"cap: {failed}")
        # a recording replays from Play's start
        (folder / "rec.input.json").write_text(json.dumps({"format": "jasperengine-input", "version": 1, "kind": "recording",
                                                           "events": [{"frame": 0, "type": "key", "key": "a", "action": "down"}]}))
        refused = await ed.call("send_input", file="Tests/Input/rec.input.json", expect_error=True)
        ed.check("A recording replays from Play's start: play {action: \"start\", input: \"Tests/Input/rec.input.json\"}" in refused,
                 f"refusal: {refused}")
        # ms in a file are frames; view cannot be stored
        (folder / "view.input.json").write_text(script_file([{"type": "touch", "x": 1, "y": 1, "space": "view"}]))
        view = await ed.call("send_input", file="Tests/Input/view.input.json", expect_error=True)
        ed.check("cannot be stored" in view, f"view: {view}")
    finally:
        await stop(ed)


async def test_play_replays_a_recording(ed: Editor):
    """play {input}: a recording replays from the first frame the scene runs; next says how to wait for it."""
    await setup(ed)
    folder = ed.project / "Tests" / "Input"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "presses.input.json").write_text(json.dumps({
        "format": "jasperengine-input", "version": 1, "kind": "recording", "start": "play", "fixed_fps": 60,
        "events": [{"frame": 10, "type": "key", "key": "space", "action": "down"},
                   {"frame": 12, "type": "key", "key": "space", "action": "up"},
                   {"frame": 40, "type": "key", "key": "space", "action": "down"},
                   {"frame": 41, "type": "key", "key": "space", "action": "up"}]}))
    started = await start(ed, input="Tests/Input/presses.input.json")
    try:
        nxt = started.get("next", {})
        ed.check_eq(nxt.get("tool"), "wait", f"next: {started}")
        await ed.call("wait", **nxt["args"])
        ed.check_eq(await lua(ed, "return presses"), 2, "both presses replayed")
        ed.check_eq(await lua(ed, "return InputRecording.isReplaying()"), False, "the replay ended")
        state = await ed.call("get_play_state")
        ed.check_eq(state["input"]["replaying"]["kind"], "recording", f"input: {state['input']}")
    finally:
        await stop(ed)


async def test_lua_input_recording(ed: Editor):
    """InputRecording.start, send_input keys, stop into data://; play returns a handle that ends."""
    await start(ed)
    try:
        ed.check_eq(await lua(ed, "return InputRecording.start()"), True, "start")
        await ed.call("send_input", events=[{"type": "key", "key": "space"}, {"type": "wait", "frames": 5}])
        path = await lua(ed, "return InputRecording.stop('data://r.input.json')")
        ed.check_eq(path, "data://r.input.json", "stop returns the path")
        recorded = await lua(ed, "return File.readText('data://r.input.json')")
        keys = [e for e in json.loads(recorded or "{}").get("events", []) if e.get("type") == "key"]
        ed.check_eq([(e["key"], e["action"]) for e in keys], [("space", "down"), ("space", "up")], f"the press was recorded: {recorded}")
        # asked in the same chunk: Play runs on between calls, past the few frames the recording lasts
        started = await lua(ed, "presses = 0; replay = InputRecording.play('data://r.input.json'); return replay:isDone()")
        ed.check_eq(started, False, "running")
        await ed.call("wait", until="replay:isDone()", frames=600)
        ed.check_eq(await lua(ed, "return presses"), 1, "the recorded press replayed")
    finally:
        await stop(ed)


async def test_play_input_shots(ed: Editor):
    """R21: play {input}'s shot steps are PNGs in Recordings/Input/<file stem>/, listed in input.shots."""
    await setup(ed)
    folder = ed.project / "Tests" / "Input"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "shots.input.json").write_text(script_file([
        {"type": "wait", "until": "MenuReady", "frames": 300},
        {"type": "shot", "name": "01_menu"},
        {"type": "key", "key": "space"},
        {"type": "wait", "frames": 5},
        {"type": "shot", "name": "02_after"},
    ]))
    started = await start(ed, input="Tests/Input/shots.input.json")
    try:
        await ed.call("wait", **started["next"]["args"])
        state = await ed.call("get_play_state")
        shots = state["input"].get("shots", [])
        ed.check_eq([s["name"] for s in shots], ["01_menu", "02_after"], f"shots: {state['input']}")
        for name in ("01_menu", "02_after"):
            png = ed.project / "Recordings" / "Input" / "shots" / f"{name}.png"
            ed.check(png.is_file(), f"the shot's PNG {png}")
        ed.check_eq(await lua(ed, "return presses"), 1, "the press between the shots")
    finally:
        await stop(ed)


async def test_record_then_replay_matches(ed: Editor):
    """AC7: Record Input armed, Play records from Play's start (seed, events, a checkpoint every 60
    frames); play {input} replays it with every checkpoint compared and none diverged."""
    s = await setup(ed)
    st = await ed.call("get_play_state")
    if st["state"] != "stopped":
        await ed.call("play", action="stop")
    await ed.call("run_command", id="playmode.recordInput")
    try:
        ed.check((await ed.call("get_play_state")).get("record_input", {}).get("armed"), "armed")
        await ed.call("play", action="start", scene=s["scene"])
        state = await ed.call("get_play_state")
        recording = state["input"].get("recording", {})
        ed.check("file" in recording, f"recording: {state['input']}")
        for _ in range(5):
            await ed.call("send_input", events=[{"type": "key", "key": "space"}, {"type": "wait", "frames": 59}])
        await ed.call("play", action="stop")
        file = ed.project / recording["file"]
        await wait_for_file(ed, file, "Play's stop writes the recording")
    finally:
        await disarm(ed)
    data = json.loads(file.read_text())
    ed.check_eq((data["kind"], data["start"]), ("recording", "play"), f"header: {list(data)}")
    ed.check(isinstance(data.get("seed"), int), f"seed: {data.get('seed')}")
    keys = [e for e in data["events"] if e["type"] == "key"]
    ed.check_eq(len(keys), 10, f"5 presses down and up: {keys}")
    ed.check(len(data.get("checkpoints", [])) >= 5, f"a checkpoint every 60 frames: {data.get('checkpoints')}")

    started = await start(ed, input=recording["file"])
    try:
        await ed.call("wait", **started["next"]["args"])
        replaying = (await ed.call("get_play_state"))["input"]["replaying"]
        ed.check_eq(replaying["compared"], len(data["checkpoints"]), f"every checkpoint compared: {replaying}")
        ed.check_eq(replaying["diverged_at_frame"], None, f"no divergence: {replaying}")
        ed.check_eq(await lua(ed, "return presses"), 5, "the presses replayed")
    finally:
        await stop(ed)


async def test_record_input_toolbar(ed: Editor):
    """AC17: the toolbar's Record Input; armed, Play records into the test root's Input/; Stop
    Recording leaves Play running; undo removes the file."""
    await setup(ed)
    (ed.project / "Tests").mkdir(exist_ok=True)
    (ed.project / "Tests" / "tests.yaml").write_text("version: 1\n")
    items = (await ed.call("find_ui_item", label="##Record Input")).get("items", [])
    ed.check(items and items[0].get("enabled", True), f"the toolbar button: {items}")
    await ed.call("run_command", id="playmode.recordInput")
    try:
        await start(ed)
        state = await ed.call("get_play_state")
        recording = state["input"].get("recording", {})
        ed.check(recording.get("file", "").startswith("Tests/Input/"), f"into the test root: {recording}")
        await ed.call("send_input", events=[{"type": "key", "key": "space"}, {"type": "wait", "frames": 10}])
        await ed.call("run_command", id="playmode.recordInput")
        state = await ed.call("get_play_state")
        ed.check_eq(state["state"], "playing", "Stop Recording leaves Play running")
        ed.check("recording" not in state["input"], f"stopped: {state['input']}")
        file = ed.project / recording["file"]
        await wait_for_file(ed, file, "Stop Recording writes the recording")
        await ed.call("undo", scope="project")
        ed.check(not file.exists(), "undo removes the recording")
    finally:
        await stop(ed)
        await disarm(ed)
        (ed.project / "Tests" / "tests.yaml").unlink(missing_ok=True)


async def test_record_game_replays_input(ed: Editor):
    """AC14: two record_game {input, png} runs give the same PNGs frame by frame; shots per
    resolution land in <output>/<WxH>/ at that size; another fps is refused naming the file's."""
    await setup(ed)
    folder = ed.project / "Tests" / "Input"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "rec120.input.json").write_text(json.dumps({
        "format": "jasperengine-input", "version": 1, "kind": "recording", "start": "play", "fixed_fps": 60, "seed": 4242,
        "scene": "scenes/InputRec.scene", "frames": 120,
        "events": [{"frame": 10, "type": "key", "key": "space", "action": "down"},
                   {"frame": 12, "type": "key", "key": "space", "action": "up"},
                   {"frame": 70, "type": "key", "key": "space", "action": "down"},
                   {"frame": 71, "type": "key", "key": "space", "action": "up"}]}))
    hashes = []
    for run in range(2):
        result = await ed.call("record_game", input="Tests/Input/rec120.input.json", format="png", frames=120,
                               output=f"Recordings/replay{run}", timeout_seconds=600, timeout=900)
        files = result.get("files", [])
        ed.check_eq(len(files), 120, f"run {run}: {result.get('runs')}")
        hashes.append([hashlib.sha256(open(f, "rb").read()).hexdigest() for f in files])
    differ = [i for i, (a, b) in enumerate(zip(*hashes)) if a != b]
    ed.check(not differ, f"frames that differ between the runs: {differ[:10]}")

    (folder / "store.input.json").write_text(script_file([
        {"type": "wait", "frames": 30}, {"type": "shot", "name": "01_menu"},
        {"type": "key", "key": "space"}, {"type": "wait", "frames": 10}, {"type": "shot", "name": "02_game"}]))
    result = await ed.call("record_game", input="Tests/Input/store.input.json", format="shots", resolutions=["1280x720", "720x1280"],
                           output="Recordings/Store", timeout_seconds=600, timeout=900)
    for size, (w, h) in (("1280x720", (1280, 720)), ("720x1280", (720, 1280))):
        for name in ("01_menu", "02_game"):
            png = ed.project / "Recordings" / "Store" / size / f"{name}.png"
            ed.check(png.is_file(), f"{png}: {result}")
            ed.check_eq(png_size(png), (w, h), f"{png}")
    ed.check((ed.project / "Recordings" / "Store" / "input-capture.json").is_file(), "the sidecar")
    refused = await ed.call("record_game", input="Tests/Input/rec120.input.json", fps=30, frames=10, expect_error=True)
    ed.check("This file runs at 60 fps (fixed_fps); record_game fps must be 60 or omitted." in refused, f"fps: {refused}")


TRANSPORT = {
    "format": "jasperengine-input", "version": 1, "kind": "recording", "start": "play", "fixed_fps": 60, "frames": 120,
    "scene": "scenes/InputRec.scene",
    "events": [{"frame": 10, "type": "key", "key": "space", "action": "down"},
               {"frame": 12, "type": "key", "key": "space", "action": "up"},
               {"frame": 40, "type": "key", "key": "space", "action": "down"},
               {"frame": 41, "type": "key", "key": "space", "action": "up"},
               {"frame": 70, "type": "key", "key": "space", "action": "down"},
               {"frame": 71, "type": "key", "key": "space", "action": "up"}],
    "markers": [{"frame": 50, "name": "second"}]}


async def test_replay_pause_at(ed: Editor):
    """AC5: play {start, input, pause_at} replies paused there with where and why; step steps one replay
    frame; resume {pause_at: <marker>} runs on to it; a point behind is refused with the restart, an
    unknown marker lists the file's, and restart {pause_at} is the way back."""
    await setup(ed)
    folder = ed.project / "Tests" / "Input"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "transport.input.json").write_text(json.dumps(TRANSPORT))
    if (await ed.call("get_play_state"))["state"] != "stopped":
        await ed.call("play", action="stop")
    refused = await ed.call("play", action="start", pause_at=30, expect_error=True)
    ed.check("pause_at needs input" in refused, f"without input: {refused}")
    refused = await ed.call("play", action="start", pause_on_divergence=False, expect_error=True)
    ed.check("pause_on_divergence needs input" in refused, f"names the parameter: {refused}")
    # frame 0: before the first frame runs
    zero = await ed.call("play", action="start", input="Tests/Input/transport.input.json", pause_at=0)
    try:
        ed.check_eq((zero["paused"]["frame"], zero["input"]["replaying"]["frame"]), (0, 0), f"pause at 0: {zero.get('paused')}")
        ed.check_eq(await lua(ed, "return frames"), 0, "no frame of the replay ran")
        await ed.call("play", action="step")
        ed.check_eq((await ed.call("get_play_state"))["input"]["replaying"]["frame"], 1, "a step runs frame 0")
    finally:
        await stop(ed)
    paused = await ed.call("play", action="start", input="Tests/Input/transport.input.json", pause_at=30, data="clean")
    try:
        ed.check_eq(paused["paused"], {"frame": 30, "reason": "frame", "diverged_probes": []}, f"start: {paused}")
        ed.check_in("then play {action: \"resume\"}", paused["next"], "next: inspect, then resume")
        state = await ed.call("get_play_state")
        ed.check_eq(state["state"], "paused", "the editor's Pause")
        ed.check_eq(state["input"]["replaying"]["frame"], 30, f"replaying: {state['input']['replaying']}")
        ed.check_eq(state["input"]["replaying"]["markers"], [{"frame": 50, "name": "second"}], "the file's markers")
        ed.check_eq(await lua(ed, "return presses"), 1, "the press at frame 10 ran, the one at 40 not yet")
        await ed.call("play", action="step")
        ed.check_eq((await ed.call("get_play_state"))["input"]["replaying"]["frame"], 31, "a step is one replay frame")

        marker = await ed.call("play", action="resume", pause_at="second")
        ed.check_eq((marker["paused"]["frame"], marker["paused"]["reason"], marker["paused"].get("marker")), (50, "marker", "second"),
                    f"resume to the marker: {marker}")
        ed.check_eq(await lua(ed, "return presses"), 2, "the press at frame 40 ran on the way")

        unknown = await ed.call("play", action="resume", pause_at="nope", expect_error=True)
        ed.check("No marker \"nope\" in Tests/Input/transport.input.json; its markers: second (50)." in unknown, f"unknown: {unknown}")
        refused = await ed.call("play", action="stop", pause_at=10, expect_error=True)
        ed.check("pause_at is for start (with input), restart and resume." in refused, f"stop: {refused}")

        # behind the replay: the session restarts from Play's start on the same Play Data (clean)
        behind = await ed.call("play", action="resume", pause_at=15)
        ed.check_eq(behind["paused"]["frame"], 15, f"restarted and ran to it: {behind}")
        ed.check_eq(await lua(ed, "return presses"), 1, "a new session from Play's start")
        ed.check_eq((await ed.call("get_play_state"))["data"]["profile"], "clean", "the restart kept the session's Play Data")

        again = await ed.call("play", action="restart", input="Tests/Input/transport.input.json", pause_at=20)
        ed.check_eq(again["paused"]["frame"], 20, f"restart and run to it: {again}")
        # R24 (measured, not gated): a run to the last frame fast-forwards; game seconds per wall second
        began = time.monotonic()
        end = await ed.call("play", action="resume", pause_at=120)
        wall = time.monotonic() - began
        ed.check_eq(end["paused"]["frame"], 120, f"run to the end: {end}")
        print(f"[bench] fast forward: 100 frames (1.667 game s) in {wall:.3f} s wall: {1.667 / max(wall, 1e-6):.1f}x real time")
    finally:
        await stop(ed)


async def test_replay_pauses_on_divergence(ed: Editor):
    """AC6: a Record Input recording (with the KeyCounter's marker) whose seed is changed diverges at
    its first checkpoint: the start's wait ends replay_paused there with the divergence and next; with
    pause_on_divergence false it runs to the end. The marker set from Lua while recording is in the file
    and a replay runs to the state the game had then."""
    s = await setup(ed)
    if (await ed.call("get_play_state"))["state"] != "stopped":
        await ed.call("play", action="stop")
    await ed.call("run_command", id="playmode.recordInput")
    try:
        await ed.call("play", action="start", scene=s["scene"])
        recording = (await ed.call("get_play_state"))["input"].get("recording", {})
        await ed.call("wait", frames=130)
        await ed.call("play", action="stop")
        file = ed.project / recording["file"]
        await wait_for_file(ed, file, "Play's stop writes the recording")
    finally:
        await disarm(ed)
    data = json.loads(file.read_text())
    markers = data.get("markers", [])
    ed.check_eq([m["name"] for m in markers], ["halfway"], f"InputRecording.marker reached the file: {markers}")

    reached = await ed.call("play", action="start", input=recording["file"], pause_at="halfway")
    try:
        ed.check_eq((reached["paused"]["reason"], reached["paused"]["frame"]), ("marker", markers[0]["frame"]), f"{reached}")
        ed.check_eq(await lua(ed, "return frames"), 45, "paused where the game set the marker")
    finally:
        await stop(ed)

    # R10: Fast Forward to the end skips drawing, not onDraw: the drawn checkpoint matches every time
    last = await ed.call("play", action="start", input=recording["file"], pause_at=data["frames"], pause_on_divergence=False)
    try:
        replaying = last["input"]["replaying"]
        ed.check_eq((last["paused"]["frame"], replaying["diverged_at_frame"]), (data["frames"], None), f"fast forward: {replaying}")
        ed.check_eq(replaying["compared"], len(data["checkpoints"]), "every checkpoint compared, the drawn count included")
    finally:
        await stop(ed)

    first = data["checkpoints"][0]["frame"]
    data["seed"] = (data["seed"] + 1) % 4294967296
    diverging = ed.project / "Tests" / "Input" / "diverging.input.json"
    diverging.parent.mkdir(parents=True, exist_ok=True)
    diverging.write_text(json.dumps(data))
    started = await ed.call("play", action="start", input="Tests/Input/diverging.input.json")
    try:
        waited = await ed.call("wait", **started["next"]["args"])
        ed.check_eq(waited["reason"], "replay_paused", f"the wait ends at the pause: {waited.get('reason')}")
        ed.check_eq((waited["replay_paused"]["reason"], waited["replay_paused"]["frame"]), ("divergence", first), f"{waited['replay_paused']}")
        ed.check(any(d.get("value") == "roll" for d in waited["replay_paused"]["differences"]), f"the roll differs: {waited['replay_paused']}")
        ed.check_in("then play {action: \"resume\"}", waited["next"], "next: inspect, then resume")
        ed.check_eq((await ed.call("get_play_state"))["state"], "paused", "paused at the divergence")
    finally:
        await stop(ed)

    started = await ed.call("play", action="start", input="Tests/Input/diverging.input.json", pause_on_divergence=False)
    try:
        waited = await ed.call("wait", **started["next"]["args"])
        ed.check_eq(waited["reason"], "condition", f"the replay ran to its end: {waited.get('reason')}")
        replaying = (await ed.call("get_play_state"))["input"]["replaying"]
        ed.check_eq(replaying["diverged_at_frame"], first, f"still reported: {replaying}")
        ed.check_eq(replaying["pauses"], 0, "and not paused for")
    finally:
        await stop(ed)


async def find_until(ed: Editor, label: str, present: bool) -> list:
    """The Game view's items of that label once they are (or are no longer) drawn: polled for the
    state, at most 120 looks (a wait for frames would step the paused replay)."""
    items: list = []
    for _ in range(120):
        items = (await ed.call("find_ui_item", label=label, window="Game")).get("items", [])
        if bool(items) == present:
            break
    return items


async def test_replay_bar(ed: Editor):
    """AC7: the Game view's replay bar shows while a recording replays (here paused at a point) and
    not once Play stops."""
    s = await setup(ed)
    if not S.get("camera"):
        # something to see behind the bar in the evidence screenshot
        await ed.call("create_entity", scene=s["scene"], type="camera", name="Main Camera", position=[0, 2, 6], select=False,
                      values={"camera": {"target": [0, 0, 0]}})
        await ed.call("save_scene", scene=s["scene"])
        S["camera"] = True
    folder = ed.project / "Tests" / "Input"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "transport.input.json").write_text(json.dumps(TRANSPORT))
    if (await ed.call("get_play_state"))["state"] != "stopped":
        await ed.call("play", action="stop")
    await ed.call("play", action="start", input="Tests/Input/transport.input.json", pause_at="second")
    try:
        for label in ("Run To Frame", "Pause At Divergence", "Step", "Speed"):
            items = await find_until(ed, label, present=True)
            ed.check(items, f"the bar's {label}: {items}")
        # PR evidence: the editor with the bar, paused at the marker (JASPER_EVIDENCE_DIR, when set)
        if os.environ.get("JASPER_EVIDENCE_DIR"):
            await ed.screenshot(view="editor", path=Path(os.environ["JASPER_EVIDENCE_DIR"]) / "replay-bar-paused-at-marker.png")
    finally:
        await stop(ed)
    gone = await find_until(ed, "Run To Frame", present=False)
    ed.check(not gone, f"no bar without a replay: {gone}")

async def test_desktop_player_runs_input_script():
    """AC11: run_build {input_script, resolutions, headless} on a release prebuilt player, with no
    DISPLAY: each size exits 0 with its two shots at that size and the [input] done line."""
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run prebuilt players (the run builds its glcore runtimes once)")
    async with Editor(create=True, name="Input Script Player", env=build_cache.player_env("glcore", "release")) as ed:
        await build_cache.player_runtime(ed, "glcore", "release")
        await setup(ed)
        saved = await ed.call("save_project", untitled_scene_dir="scenes")
        await ed.call("edit_build_scenes", action="set_start", scene=saved["scenes_in_build"][0]["id"])
        job = await ed.call("build_project", mode="desktop", output_dir=str(ed.scratch.root / "export"), method="prebuilt",
                            timeout_seconds=30)
        job = await wait_job(ed, job)
        ed.check_eq(job["status"], "succeeded", f"{job}")
        folder = ed.project / "Tests" / "Input"
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "player.input.json").write_text(script_file([
            {"type": "wait", "until": "MenuReady", "frames": 300}, {"type": "shot", "name": "01_menu"},
            {"type": "key", "key": "space"}, {"type": "wait", "frames": 5}, {"type": "shot", "name": "02_game"}]))
        result = await ed.call("run_build", input_script="Tests/Input/player.input.json", resolutions=["800x600", "600x800"],
                               headless=True, timeout=900)
        runs = result.get("runs", [])
        ed.check_eq([r["resolution"] for r in runs], ["800x600", "600x800"], f"{result}")
        for run, size in zip(runs, ((800, 600), (600, 800))):
            ed.check_eq(run.get("exit_code"), 0, f"{run.get('log')}")
            shots = run["input_script"]["shots"]
            ed.check_eq([s["name"] for s in shots], ["01_menu", "02_game"], f"{run['input_script']}")
            for shot in shots:
                ed.check_eq((shot["width"], shot["height"]), size, f"{shot}")
            ed.check(any(line.startswith("[input] done") for line in run["input_script"]["lines"]), f"{run['input_script']['lines']}")

