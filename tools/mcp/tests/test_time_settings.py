"""S95 REQ-13 (AC-14): Project Settings > Time as an agent sees it. time.fixed_timestep and
time.maximum_delta_time are set before the scripts of Play run; a step a script sets in Play does
not leak into the next Play (Play stop gives the editor the defaults back). A scene's own
fixed_timestep (set_scene_settings, one undo step) is the step while it is the played scene.

The game clocks start with Play (#53): Time.time, Time.frameCount, Engine.gameTime and the other
game clocks are 0 in the scripts' init and count the Play's frames after it, the played scene's
water clock and the fixed-delta shader clock too, so two Plays of the same scene see the same
values, whatever edit time ran before; two record_game takes of a scene animated by Engine.gameTime
give the same bytes (#45)."""

from harness import Editor

CI = True
EDITOR = {"create": True, "name": "Time Settings"}


async def step(ed: Editor, edit_mode: bool = False) -> float:
    return (await ed.call("eval_lua", code="return Time.fixedDeltaTime", allow_edit_mode=edit_mode))["values"][0]


async def play(ed: Editor, scene: int) -> None:
    started = await ed.call("play", action="start", scene=scene)
    ed.check_eq(started["state"], "playing", f"start: {started}")
    await ed.call("wait", frames=2)


CLOCK_PROBE = """---@class ClockProbe : ScriptInstance
local ClockProbe = { properties = {} }

local function clocks()
    return {Time.time, Time.frameCount, Engine.gameTime, Engine.frameCount, Time.fixedTime, Time.unscaledTime,
            Time.timeSinceLevelLoad}
end

function ClockProbe:init()
    clockLog = {clocks()}
    RegisterEngineEvent(self, "onUpdate")
end

function ClockProbe:onUpdate()
    if #clockLog < 4 then clockLog[#clockLog + 1] = clocks() end
end

return ClockProbe
"""


async def play_clocks(ed: Editor, scene: int) -> tuple[list, list, float, float]:
    """The probe's clocks in init and its first three updates, then the game time and frames, the
    water and shader clocks once the frames ran (Play's first frame, then three)."""
    started = await ed.call("play", action="start", scene=scene, auto_pause=True, fixed_fps=60, time_scale=1)
    ed.check_eq(started["state"], "playing", f"start: {started}")
    try:
        await ed.call("wait", frames=3)
        log = (await ed.call("eval_lua", code="return clockLog"))["values"][0]
        now = (await ed.call("eval_lua", code="return Engine.gameTime, Engine.frameCount"))["values"]
        sampled = await ed.call("sample_water", points=[[0, 0, 0]])
        return log, now, sampled["water_time"], sampled["shader_time"]
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0, time_scale=1)


async def test_play_starts_the_game_clocks(ed: Editor):
    ed.require_tools("play", "wait", "eval_lua", "sample_water", "create_script")
    made = await ed.call("create_scene", name="ClockCI", type="2D", path="scenes/ClockCI")
    sid = made["scene"]["id"]
    probe = (await ed.call("create_entity", scene=sid, name="Probe"))["entity_id"]
    await ed.call("create_script", kind="lua", name="ClockProbe", content=CLOCK_PROBE, scene=sid, entity=probe)
    await ed.call("save_scene", scene=sid)
    edit = (await ed.call("eval_lua", code="return Engine.gameTime, Engine.frameCount", allow_edit_mode=True))["values"]
    ed.check(edit[1] > 0, f"edit time runs the engine's frames: {edit}")

    first, now, water, shader = await play_clocks(ed, sid)
    ed.check_eq(len(first), 4, f"init and three updates: {first}")
    ed.check_eq(first[0], [0, 0, 0, 0, 0, 0, 0], "every game clock is 0 in init, nothing of edit time in it")
    for frame in (1, 2, 3):
        got = first[frame]
        ed.check_eq((got[1], got[3]), (frame, frame), f"update {frame} is frame {frame}: {got}")
        for value in (got[0], got[2], got[5], got[6]):
            ed.check(abs(value - frame / 60) < 1e-9, f"update {frame} is at {frame}/60 s: {got}")
    ed.check(abs(water - now[0]) < 1e-6, f"the played scene's water clock starts with Play: {water}, game time {now}")
    ed.check(abs(shader - now[1] / 60) < 1e-6, f"the fixed-delta shader clock counts the Play's frames: {shader}, {now}")

    # more edit time, then the same Play again: the same clocks, bit for bit
    await ed.call("eval_lua", code="return 1", allow_edit_mode=True)
    second, now2, water2, shader2 = await play_clocks(ed, sid)
    ed.check_eq((second, now2), (first, now), "a second Play sees the same clocks")
    ed.check_eq((water2, shader2), (water, shader), "and the same water and shader clocks")


GAME_TIME_MOVER = """---@class GameTimeMover : ScriptInstance
local GameTimeMover = { properties = {} }

function GameTimeMover:init()
    self.go = GameObject(self.scene, self.entity)
    RegisterEngineEvent(self, "onUpdate")
end

function GameTimeMover:onUpdate()
    -- a hue-like cycle on the game clock, as the takes of #45 had
    self.go.position = Vector3(20 + 120 * math.abs(math.sin(Engine.gameTime * 3.1)), 45 + 30 * math.sin(Time.time * 7.3), 0)
end

return GameTimeMover
"""


async def test_takes_of_a_game_time_scene_are_identical(ed: Editor):
    await ed.call("tool_groups", enable=["editor_tools"])
    await ed.call("set_project_settings", values={"graphics.canvas_width": 160, "graphics.canvas_height": 90,
                                                   "graphics.scaling_mode": "letterbox"})
    made = await ed.call("create_scene", name="TakesCI", type="2D", path="scenes/TakesCI")
    sid = made["scene"]["id"]
    await ed.call("create_entity", scene=sid, type="camera", name="Main Camera")
    square = (await ed.call("create_entity", scene=sid, type="sprite", name="Square", position=[20, 45, 0],
                            values={"sprite": {"width": 12, "height": 12},
                                    "mesh": {"submeshes[0].material.baseColorFactor": [1, 0, 0, 1]}}))["entity_id"]
    await ed.call("create_script", kind="lua", name="GameTimeMover", content=GAME_TIME_MOVER, scene=sid, entity=square)
    await ed.call("save_scene", scene=sid)
    await ed.call("select_scene", scene=sid)
    takes = []
    for take in range(2):
        out = ed.scratch.root / f"takes-{take}"
        await ed.call("record_game", frames=12, fps=30, format="png", width=160, height=90, output=str(out), timeout_seconds=900)
        if (await ed.call("get_play_state")).get("state") not in (None, "stopped"):
            await ed.call("play", action="stop")
        takes.append([f.read_bytes() for f in sorted(out.rglob("*.png"))])
        # edit time between the takes
        await ed.call("eval_lua", code="return 1", allow_edit_mode=True)
    ed.check_eq([len(take) for take in takes], [12, 12], "12 frames per take")
    ed.check(takes[0][5] != takes[0][6], "the square moves across the requested start frame")
    differing = [k for k, (a, b) in enumerate(zip(takes[0], takes[1])) if a != b]
    ed.check_eq(differing, [], "two takes of a scene moved by Engine.gameTime are byte-identical")
    out = ed.scratch.root / "takes-late"
    await ed.call("record_game", frames=3, start_frame=5, fps=30, format="png", width=160, height=90, output=str(out),
                  timeout_seconds=900)
    if (await ed.call("get_play_state")).get("state") not in (None, "stopped"):
        await ed.call("play", action="stop")
    late = [f.read_bytes() for f in sorted(out.rglob("*.png"))]
    ed.check_eq(len(late), 3, "frames 5 to 7")
    ed.check(late == takes[0][5:8], "a take from start_frame 5 has the bytes of the first take's frames 5 to 7")


async def test_time_settings(ed: Editor):
    ed.require_tools("set_project_settings", "get_project_settings", "set_scene_settings", "get_scene_settings", "play",
                     "eval_lua", "undo")
    made = await ed.call("create_scene", name="TimeCI", type="2D", path="scenes/TimeCI")
    sid = made["scene"]["id"]
    await ed.call("save_scene", scene=sid)

    keys = ["time.fixed_timestep", "time.maximum_delta_time"]
    got = (await ed.call("get_project_settings", keys=keys))["settings"]
    ed.check_eq((round(got["time.fixed_timestep"], 9), got["time.maximum_delta_time"]), (round(1 / 60, 9), 0.25), "defaults")
    await ed.call("set_project_settings", values={"time.fixed_timestep": 0.02, "time.maximum_delta_time": 0.1})
    got = (await ed.call("get_project_settings", keys=keys))["settings"]
    ed.check_eq((got["time.fixed_timestep"], got["time.maximum_delta_time"]), (0.02, 0.1), "set")
    refused = await ed.call_raw("set_project_settings", {"values": {"time.fixed_timestep": 0}})
    ed.check(refused.is_error, f"a zero step is refused: {refused.text}")

    await play(ed, sid)
    try:
        ed.check_eq(round(await step(ed), 6), 0.02, "Play starts at the project's step")
        maximum = (await ed.call("eval_lua", code="return Time.maximumDeltaTime"))["values"][0]
        ed.check_eq(round(maximum, 6), 0.1, "and its frame cap")
        await ed.call("eval_lua", code="Time.fixedDeltaTime = 1 / 120")
        ed.check_eq(round(await step(ed), 6), round(1 / 120, 6), "a script sets it at runtime")
    finally:
        await ed.call("play", action="stop")
    ed.check_eq(round(await step(ed, edit_mode=True), 6), round(1 / 60, 6), "Play stop gives the editor its step back")

    await play(ed, sid)
    try:
        ed.check_eq(round(await step(ed), 6), 0.02, "the script's step did not leak into the next Play")
    finally:
        await ed.call("play", action="stop")

    # the scene's own step while it is the played scene
    await ed.call("set_scene_settings", scene=sid, settings={"fixed_timestep": 0.0025})
    ed.check_eq((await ed.call("get_scene_settings", scene=sid, names=["fixed_timestep"]))["settings"]["fixed_timestep"],
                0.0025, "scene setting")
    bad = await ed.call_raw("set_scene_settings", {"scene": sid, "settings": {"fixed_timestep": -1}})
    ed.check(bad.is_error, f"a negative step is refused: {bad.text}")
    await play(ed, sid)
    try:
        ed.check_eq(round(await step(ed), 6), 0.0025, "the scene's override")
    finally:
        await ed.call("play", action="stop")
    await ed.call("undo")
    ed.check_eq((await ed.call("get_scene_settings", scene=sid, names=["fixed_timestep"]))["settings"]["fixed_timestep"],
                0, "one undo step: back to the project's")



LOADER = """---@class SlowLoader : ScriptInstance
local SlowLoader = { properties = {} }

function SlowLoader:init()
    self.frames = 0
    RegisterEngineEvent(self, "onUpdate")
end

function SlowLoader:onUpdate()
    self.frames = self.frames + 1
    if self.frames == 3 then SceneManager.loadScene("SlowLoadCI") end
end

return SlowLoader
"""

SLOW_INIT = """---@class SlowInit : ScriptInstance
local SlowInit = { properties = {} }

function SlowInit:init()
    -- the load holds the main thread 0.4 s (real time), longer than Time.maximumDeltaTime
    local t0 = Time.realtimeSinceStartup
    while Time.realtimeSinceStartup - t0 < 0.4 do end
    loadLog = {}
    loadFrame = Time.frameCount
    self.steps = 0
    RegisterEngineEvent(self, "onFixedUpdate")
    RegisterEngineEvent(self, "onUpdate")
end

function SlowInit:onFixedUpdate()
    self.steps = self.steps + 1
end

function SlowInit:onUpdate()
    if #loadLog < 5 then loadLog[#loadLog + 1] = {Time.deltaTime, Time.unscaledDeltaTime, self.steps, Time.frameCount} end
    self.steps = 0
end

return SlowInit
"""


async def play_slow_load(ed: Editor, scene: int) -> tuple[list, int, dict]:
    """The loaded scene's first five updates (delta, unscaled delta, fixed steps, frame), the frame
    count its init saw and the Time values of the Play."""
    started = await ed.call("play", action="start", scene=scene, fixed_fps=0, time_scale=1)
    ed.check_eq(started["state"], "playing", f"start: {started}")
    try:
        for _ in range(60):
            await ed.call("wait", frames=5)
            got = (await ed.call("eval_lua", code="return loadLog, loadFrame"))["values"]
            if got and got[0] and len(got[0]) == 5:
                values = (await ed.call("eval_lua", code="return Time.maximumDeltaTime, Time.fixedDeltaTime, Time.smoothStartFrames"))["values"]
                return got[0], got[1], {"cap": values[0], "step": values[1], "smooth": values[2]}
        ed.check(False, "the loaded scene never ran five updates")
        return [], 0, {}
    finally:
        await ed.call("play", action="stop")


# #574: a scene load that holds the main thread is not game time: the frames after it do not get the
# load's duration (clamped to Time.maximumDeltaTime, 0.25 s, with 15 catch-up fixed steps), so motion
# driven by deltaTime does not jump. With Smooth Start Frames (time.smooth_start_frames) the frames
# after the load are capped at the fixed step too. Measured frames: a fixed_fps Play would hide both.
async def test_a_slow_scene_load_is_not_game_time(ed: Editor):
    made = await ed.call("create_scene", name="SlowStartCI", type="2D", path="scenes/SlowStartCI")
    first = made["scene"]["id"]
    loader = (await ed.call("create_entity", scene=first, name="Loader"))["entity_id"]
    await ed.call("create_script", kind="lua", name="SlowLoader", content=LOADER, scene=first, entity=loader)
    await ed.call("save_scene", scene=first)
    slow = (await ed.call("create_scene", name="SlowLoadCI", type="2D", path="scenes/SlowLoadCI"))["scene"]["id"]
    probe = (await ed.call("create_entity", scene=slow, name="Probe"))["entity_id"]
    await ed.call("create_script", kind="lua", name="SlowInit", content=SLOW_INIT, scene=slow, entity=probe)
    await ed.call("save_scene", scene=slow)

    # The frame cap raised above the load's 0.4 s hold, so a frame given the load's duration shows it
    # whole: under a lower cap a runner's stalled frame (the first draws after a load are real time)
    # reads the same as the load, the cap.
    cap_before = (await ed.call("get_project_settings", keys=["time.maximum_delta_time"]))["settings"]["time.maximum_delta_time"]
    await ed.call("set_project_settings", values={"time.maximum_delta_time": 1.0})
    log, init_frame, time = await play_slow_load(ed, first)
    ed.check_eq(time["smooth"], 0, "Smooth Start Frames is off by default")
    # the load ran before its frame counted: init+2 is the frame that measured it (without #574's clamp
    # it gets the 0.4 s). The other frames' deltas are the runner's own frame times, not judged here.
    measured = [entry for entry in log if entry[3] - init_frame == 2]
    ed.check_eq(len(measured), 1, f"an update in the frame that measured the load: {log}, init at {init_frame}")
    for delta, unscaled, steps, frame in measured:
        ed.check(delta < 0.3 and unscaled < 0.3, f"frame {frame} after the load got its 0.4 s: {log}, init at {init_frame}")
        ed.check(steps * time["step"] < 0.3, f"frame {frame} after the load ran its catch-up fixed steps: {log}, init at {init_frame}")

    await ed.call("set_project_settings", values={"time.smooth_start_frames": 3})
    got = (await ed.call("get_project_settings", keys=["time.smooth_start_frames"]))["settings"]
    ed.check_eq(got["time.smooth_start_frames"], 3, "set")
    log, init_frame, time = await play_slow_load(ed, first)
    ed.check_eq(time["smooth"], 3, "Play starts with the project's Smooth Start Frames")
    # the load ran before its frame counted: frames init+2 .. init+4 are the three after it
    after = [entry for entry in log if 2 <= entry[3] - init_frame <= 4]
    ed.check_eq(len(after), 3, f"three updates after the load: {log}, init at {init_frame}")
    for delta, _, steps, frame in after:
        ed.check(delta <= time["step"] + 1e-6 and steps <= 1, f"frame {frame} of the smooth start is capped at the fixed step: {log}")
    ed.check_eq((await ed.call("eval_lua", code="return Time.smoothStartFrames", allow_edit_mode=True))["values"][0], 0,
                "Play stop gives the editor the default back")
    await ed.call("set_project_settings", values={"time.smooth_start_frames": 0, "time.maximum_delta_time": cap_before})
