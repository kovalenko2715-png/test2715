"""Public console, play-session, Lua evaluation and input contracts on an owned empty project."""

import asyncio
import hashlib
import json
import math
import time

import harness
from harness import Editor, skip
from job_result import job_reply
from htmlui_pixels import decode_png

EDITOR = {"create": True, "name": "Play Contracts"}
CI = True


async def test_console_cursor_and_filters(ed: Editor):
    ed.require_tools("read_console", "clear_console", "eval_lua")
    first = await ed.call("read_console", limit=5)
    ed.check(isinstance(first.get("entries"), list), f"entries missing: {first!r}")
    cursor = first["next_cursor"]
    ed.check(isinstance(cursor, int), f"next_cursor is not an int: {cursor!r}")

    # Log.* from Lua reaches the console (edit mode eval)
    await ed.call("eval_lua", code="Log.print('mcp-probe-info'); Log.error('mcp-probe-error')", allow_edit_mode=True)
    new = await ed.call("read_console", since=cursor)
    msgs = [e["message"] for e in new["entries"]]
    ed.check(any("mcp-probe-info" in m for m in msgs), f"Log.print not in the console: {msgs}")
    ed.check(any("mcp-probe-error" in m for m in msgs), f"Log.error not in the console: {msgs}")
    for e in new["entries"]:
        ed.check({"id", "type", "message", "time"} <= set(e), f"entry fields: {e}")
        ed.check(e["id"] > cursor, "entry older than the cursor")
    text_cursor = await ed.call("read_console", since=str(cursor), limit=len(new["entries"]))
    ed.check_eq(text_cursor["entries"], new["entries"], "string and integer cursors return the same entries")
    await ed.check_error("read_console", since="not-a-cursor", contains="since")

    errors = await ed.call("read_console", since=cursor, types=["error"])
    ed.check(errors["entries"] and all(e["type"] == "error" for e in errors["entries"]), f"type filter: {errors}")
    found = await ed.call("read_console", since=cursor, contains="MCP-PROBE-INFO")
    ed.check_eq(len(found["entries"]), 1, "contains filter is case-insensitive")
    # a Lua Log.error carries its Lua traceback under the message (Project Settings > Debug)
    ed.check(any("mcp-probe-error\nstack traceback:" in m for m in msgs), f"Log.error with its traceback: {msgs}")
    rx = await ed.call("read_console", since=cursor, regex=r"probe-(info|error)(\n|$)")
    ed.check_eq(len(rx["entries"]), 2, "regex filter")
    await ed.check_error("read_console", regex="([")

    # paging: limit + more + next_cursor
    page = await ed.call("read_console", since=cursor, limit=1)
    ed.check(page["more"], "limit 1 over 2 entries should say more")
    rest = await ed.call("read_console", since=page["next_cursor"])
    ed.check(len(rest["entries"]) >= 1, "the second page is empty")

    cleared = await ed.call("clear_console")
    after = await ed.call("read_console", since=0)
    ed.check(all(e["id"] > cleared["next_cursor"] for e in after["entries"]), "clear_console left old entries")


async def test_screenshot_png_save_and_width_cap(ed: Editor):
    made = await ed.call("create_scene", name="Screenshot", type="ui")
    sid = made["scene"]["id"]
    await ed.call("create_ui", scene=sid, root={
        "type": "image", "name": "Marker", "color": [0, 1, 0, 1],
        "layout": {"anchor": "stretch"}})
    result = await ed.call_raw("screenshot", {
        "view": "game", "scene": sid, "save_path": "screenshots/probe.png", "max_width": 320})
    ed.check(not result.is_error and result.images, result.text)
    data, mime = result.images[0]
    ed.check_eq(mime, "image/png")
    width, height, channels, rows = decode_png(data)
    ed.check(0 < width <= 320 and height > 0, "the public maximum-width cap applies")
    center = rows[height // 2][(width // 2) * channels:(width // 2) * channels + 3]
    ed.check(center[1] > 200 and center[0] < 30 and center[2] < 30,
             "the saved image contains the authored UI marker")
    ed.check_eq((ed.project / "screenshots/probe.png").read_bytes(), data,
                "save_path and the returned PNG contain the same capture")
    await ed.call("close_scene", scene=sid, unsaved="discard")


async def test_not_playing_errors(ed: Editor):
    ed.check_eq((await ed.call("get_play_state"))["state"], "stopped")
    await ed.check_error("eval_lua", code="return 1", contains="allow_edit_mode")
    await ed.check_error("send_input", events=[{"type": "key", "key": "space"}], contains="play")
    await ed.call("create_entity", name="StoppedProbe", type="empty")
    await ed.check_error("get_runtime_entity", entity="StoppedProbe", contains="playing")
    await ed.check_error("wait")
    await ed.check_error("play", action="pause")
    ed.check_eq((await ed.call("play", action="stop"))["state"], "stopped")
    value = await ed.call("eval_lua", code="return 1 + 2, {a = true}", allow_edit_mode=True)
    ed.check_eq(value["values"], [3, {"a": True}])
    error = await ed.call_raw("eval_lua", {"code": "return (", "allow_edit_mode": True})
    ed.check(error.is_error and "syntax" in error.text.lower(), error.text)


async def test_eval_lua_values_errors_and_timeout(ed: Editor):
    await ed.call("create_entity", name="EvalHandle", type="sprite")
    await ed.call("play", action="start", auto_pause=True, fixed_fps=60)
    try:
        value = await ed.call("eval_lua", code="print('probe', 42); return Vector3(1, 2, 3), {a=true}, object('EvalHandle', 'Sprite')")
        ed.check_eq(value["values"][:2], [[1, 2, 3], {"a": True}])
        ed.check_eq(value["values"][2]["type"], "Sprite")
        ed.check_eq(value["values"][2]["name"], "EvalHandle")
        ed.check_eq(value["printed"], ["probe\t42"])
        error = await ed.call_raw("eval_lua", {"code": "error('evaluation-probe')"})
        ed.check(error.is_error and "evaluation-probe" in error.text, error.text)
        # a coroutine.create the eval made runs on after it without the eval's timeout (#513)
        await ed.call("eval_lua", timeout_seconds=0.1, code=(
            "evalCoRuns, evalCoError = 0, nil "
            "evalCo = coroutine.create(function() while true do "
            "for _ = 1, 20000 do end evalCoRuns = evalCoRuns + 1 coroutine.yield() end end) "
            "Timer.every(0.01, function() local ok, e = coroutine.resume(evalCo) "
            "if not ok then evalCoError = tostring(e) return false end end)"))
        # S98 REQ-24 / AC22: the expired limit, parameter and route for longer work.
        loop = await ed.call_raw("eval_lua", {"code": "while true do end", "timeout_seconds": 0.2})
        ed.check(loop.is_error, loop.text)
        ed.check("timed out after 0.2 s" in loop.text, f"the limit that ran out: {loop.text}")
        ed.check("timeout_seconds" in loop.text and "60" in loop.text, f"names the parameter and its maximum: {loop.text}")
        ed.check("wait {until}" in loop.text, f"names the route for longer work: {loop.text}")
        # Play is held. Resume the coroutine after the eval's deadline, with no further eval
        # (even wait until installs a fresh deadline).
        await ed.call("wait", frames=10)
        co = (await ed.call("eval_lua", code="return evalCoError, evalCoRuns"))["values"]
        ed.check(co[0] is None, f"the coroutine failed after the eval: {co[0]}")
        ed.check(co[1] >= 5, f"it ran each frame: {co[1]} runs")
        ed.check_eq((await ed.call("get_play_state"))["state"], "playing",
                    "an evaluation failure does not crash the running scene")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)


async def test_wait_game_seconds_time_scale_zero(ed: Editor):
    """S98 REQ-23 / AC21: a game_seconds wait into a game whose time scale is 0 (its own pause menu)
    ends after 1 s of it, successfully, with reason time_scale_zero and a next; a frames wait still
    runs its frames."""
    await ed.call("play", action="start", auto_pause=True, fixed_fps=60)
    try:
        await ed.call("eval_lua", code="Time.timeScale = 0")
        raw = await ed.call_raw("wait", {"game_seconds": 2})
        ed.check(not raw.is_error, f"a paused game is not a failure: {raw.text}")
        data = raw.value
        ed.check_eq(data.get("reason"), "time_scale_zero", f"{raw.text}")
        ed.check("time scale is 0" in data.get("next", ""), f"next names the cause and the routes: {data}")
        ed.check_eq(data.get("game_seconds"), 0, "no game time passed")
        harness.over_budget("wait game_seconds at time scale 0", {"elapsed": data["elapsed_seconds"]}, 3.0)
        frames = await ed.call("wait", frames=10)
        ed.check_eq((frames["reason"], frames["frames"]), ("frames", 10), "a frames wait is unchanged")
        await ed.call("eval_lua", code="Time.timeScale = 1")
        timed = await ed.call("wait", game_seconds=0.5)
        ed.check_eq(timed["reason"], "game_seconds", "with the time scale back the wait runs its game time")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)


async def test_stop_restores_scene(ed: Editor):
    await ed.call("create_entity", name="SessionProbe", type="empty", position=[1, 2, 3])
    started = await ed.call("play", action="start", wait=False, auto_pause=True, fixed_fps=60)
    if "job_id" in started:
        job = (await job_reply(ed, started["job_id"])).structured
        ed.check_eq(job["status"], "succeeded", job)
    try:
        ed.check_eq((await ed.call("get_play_state"))["state"], "playing")
        await ed.call("play", action="pause")
        read = await ed.call("get_runtime_entity", entity="SessionProbe", components=["transform"], properties=["position"])
        ed.check_eq(read["components"]["transform"]["position"], [1, 2, 3])
        await ed.call("set_runtime_property", entity="SessionProbe", component="transform", values={"position": [9, 8, 7]})
        actual = await ed.call("eval_lua", code="return object('SessionProbe').position")
        ed.check_eq(actual["values"], [[9, 8, 7]])
        listed = await ed.call("list_runtime_entities", name_contains="SessionProbe")
        ed.check_eq([e["name"] for e in listed["entities"]], ["SessionProbe"])
        await ed.check_error("set_runtime_property", entity="SessionProbe", component="transform", values={"nope": 1})
        ed.check_eq((await ed.call("play", action="step", frames=3))["state"], "paused")
        await ed.check_error("send_input", events=[{"type": "key", "key": "space"}], contains="paused")
        await ed.call("play", action="resume")
        await ed.call("send_input", events=[{"type": "key", "key": "up", "action": "down"}])
    finally:
        stopped = await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)
    ed.check_eq(stopped["last_session"]["ended"], "stopped")
    actual = await ed.call("eval_lua", code="return object('SessionProbe').position", allow_edit_mode=True)
    ed.check_eq(actual["values"], [[1, 2, 3]], "runtime edits do not change the authored scene")
    await ed.check_error("get_runtime_entity", entity="SessionProbe", contains="playing")
    await ed.call("play", action="start", auto_pause=True, fixed_fps=60)
    try:
        key = await ed.call("eval_lua", code="return Input.isKeyPressed(Input.KEY_UP)")
        ed.check_eq(key["values"], [False], "Stop releases held input before another session")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)


async def test_held_input_and_coordinate_omission(ed: Editor):
    await ed.call("play", action="start", auto_pause=True, fixed_fps=60)
    try:
        await ed.call("eval_lua", code="""inputProbe = {clicks=0}
function inputProbe:onMouseDown()
    self.clicks = self.clicks + 1
    self.position = Input.getMousePosition()
end
RegisterEngineEvent(inputProbe, 'onMouseDown')""")
        await ed.call("send_input", events=[{"type": "key", "key": "up", "action": "down"}])
        held = await ed.call("eval_lua", code="return Input.isKeyPressed(Input.KEY_UP)")
        ed.check_eq(held["values"], [True])
        await ed.call("send_input", events=[{"type": "release_all"}])
        released = await ed.call("eval_lua", code="return Input.isKeyPressed(Input.KEY_UP)")
        ed.check_eq(released["values"], [False])
        await ed.call("send_input", events=[{"type": "mouse", "action": "move", "x": 100, "y": 120}])
        await ed.call("send_input", events=[{"type": "mouse", "action": "click"}])
        mouse = await ed.call("eval_lua", code="return inputProbe.clicks, inputProbe.position")
        ed.check_eq(mouse["values"][0], 1, "the click reaches the registered mouse handler")
        ed.check(all(abs(a-b) < 1e-3 for a,b in zip(mouse["values"][1], [100,120])),
                 "a click without coordinates uses the last cursor")
        await ed.check_error("send_input", events=[{"type": "key", "key": "nokey"}], contains="unknown key")
        await ed.check_error("send_input", events=[{"type": "mouse", "x": 5000, "y": 10}], contains="outside")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)


async def test_lua_script_error_file(ed: Editor):
    await ed.call("create_entity", name="CrashProbe", type="empty")
    await ed.call("create_script", kind="lua", name="CrashProbe", entity="CrashProbe", content="""local CrashProbe = {}
function CrashProbe:init()
    self.armed = false
    RegisterEngineEvent(self, 'onUpdate')
end
function CrashProbe:onUpdate()
    if self.armed then error('runtime-contract-crash') end
end
return CrashProbe""")
    await ed.call("play", action="start", auto_pause=True, fixed_fps=60)
    try:
        runtime = await ed.call("get_runtime_entity", entity="CrashProbe")
        ed.check_eq(runtime["scripts"][0]["class"], "CrashProbe")
        ed.check_eq(runtime["scripts"][0]["state"]["armed"], False)
        await ed.call("eval_lua", code="script('CrashProbe').armed = true")
        result = await ed.call_raw("wait", {"frames": 2})
        ed.check(result.is_error and result.structured["reason"] == "play_ended", result.text)
        ed.check_in("runtime-contract-crash", result.text, "the original script failure reaches the waiting caller")
        state = await ed.call("get_play_state")
        ed.check_eq(state["state"], "stopped")
        ed.check_eq(state["last_session"]["ended"], "crashed")
        ed.check_in("runtime-contract-crash", state["last_session"].get("crash", ""))
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)
    await ed.call("delete_entities", entity="CrashProbe")


async def test_cpp_build_failure_reported(ed: Editor):
    """Slow (builds the project's C++ scripts with the host compiler): JASPER_SLOW_TESTS=1."""
    import os
    if not os.environ.get("JASPER_SLOW_TESTS"):
        skip("set JASPER_SLOW_TESTS=1 to build C++ scripts")
    ed.require_tools("create_script")
    user = ed.project / ".jasperengine" / "user"
    user.mkdir(parents=True, exist_ok=True)
    (user / "build.yaml").write_text("build:\n  build_jobs: 2\n")
    await ed.call("create_entity", name="CompileProbe", type="empty")
    await ed.call("create_script", kind="cpp_script", name="Broken", entity="CompileProbe")
    cpp = ed.project / "scripts" / "Broken.cpp"
    ed.check(cpp.is_file(), "the created compiler probe exists before corruption")
    cpp.write_text(cpp.read_text() + "\nthis is not C++;\n")
    r = await ed.call_raw("play", {"action": "start", "timeout_seconds": 900}, timeout=960)
    ed.check(r.is_error, f"a broken C++ script must fail play start: {r.text[:500]}")
    ed.check("error" in r.text.lower() and "Broken.cpp" in r.text, f"the compiler error is not reported: {r.text[:1500]}")
    st = await ed.call("get_play_state")
    ed.check_eq(st["state"], "stopped", "stopped after the failed build")
    ed.check_eq(st["last_session"]["ended"], "failed_to_start", f"last session: {st['last_session']}")
    # the file's later tests play this project: the broken probe goes
    await ed.call("delete_entities", entities=["CompileProbe"])
    await ed.call("delete_asset", paths=[p.relative_to(ed.project).as_posix() for p in (ed.project / "scripts").glob("Broken.*")
                                         if p.suffix != ".meta"])



async def test_scene_camera_3d(ed: Editor):
    made = await ed.call("create_scene", name="Camera3D", type="3d")
    sid = made["scene"]["id"]
    try:
        await ed.call("set_scene_camera", scene=sid, position=[0, 5, 10], target=[0, 0, 0])
        camera = (await ed.call("set_scene_camera", scene=sid))["camera"]
        ed.check_eq(camera["mode"], "3d")
        ed.check(abs(camera["distance"] - 125 ** 0.5) < 0.05, camera)
        await ed.call("set_scene_camera", scene=sid, orbit={"yaw": 90}, distance=20)
        camera = (await ed.call("set_scene_camera", scene=sid))["camera"]
        ed.check(abs(camera["distance"] - 20) < 0.05, camera)
        await ed.check_error("set_scene_camera", scene=sid, zoom=2, contains="2D")
    finally:
        await ed.call("close_scene", scene=sid, unsaved="discard")


async def test_scene_camera_timed_move(ed: Editor):
    """#64: set_scene_camera duration travels there over that many seconds at an even speed, one step
    per frame (an orbit around its target, a 90 degree turn here), and replies at the end where an instant call
    lands; a later moving call cuts a move short, a read does not."""
    made = await ed.call("create_scene", name="CameraMove", type="3d")
    sid = made["scene"]["id"]
    try:
        await ed.call("set_scene_camera", scene=sid, position=[0, 0, 10], target=[0, 0, 0])
        started = time.monotonic()
        move = asyncio.create_task(ed.call_raw("set_scene_camera", {"scene": sid, "orbit": {"yaw": 90}, "duration": 2.0}))
        while True:
            mid = (await ed.call("set_scene_camera", scene=sid))["camera"]["position"]
            angle = math.degrees(math.atan2(abs(mid[0]), mid[2]))
            if angle > 5 or move.done():
                break
        done = await move
        took = time.monotonic() - started
        ed.check(not done.is_error, done.text)
        x, _, z = done.value["camera"]["position"]
        ed.check(abs(abs(x) - 10) < 0.05 and abs(z) < 0.05, f"a quarter turn at distance 10: {done.value['camera']}")
        ed.check(took >= 2.0, f"the call took the move's 2 s: {took:.2f}")
        ed.check(5 < angle < 85, f"midway the camera was on the way, not at an end: {mid} ({angle:.1f} degrees)")
        ed.check(abs(math.hypot(mid[0], mid[2]) - 10) < 0.1, f"it turned around the target, not across: {mid}")

        move = asyncio.create_task(ed.call_raw("set_scene_camera", {"scene": sid, "orbit": {"yaw": 90}, "duration": 5.0}))
        # Interrupt only once the next orbit has moved off the X axis.
        while not move.done():
            position = (await ed.call("set_scene_camera", scene=sid))["camera"]["position"]
            if abs(position[2]) > 0.1:
                break
        await ed.call("set_scene_camera", scene=sid, position=[0, 3, 8])
        cut = await move
        ed.check(not cut.is_error and cut.value.get("interrupted"), f"the later call cut the move short: {cut.text}")
        await ed.check_error("set_scene_camera", scene=sid, view="top", duration=1, contains="without duration")
    finally:
        await ed.call("close_scene", scene=sid, unsaved="discard")


async def test_screenshot_names_the_resolution_route(ed: Editor):
    """#46: a Game view screenshot smaller than asked is the view's size, and next names
    configure_game_view's resolution; with a fixed resolution the image is that size."""
    made = await ed.call("create_scene", name="ShotSize", type="ui")
    sid = made["scene"]["id"]
    try:
        await ed.call("create_ui", scene=sid, root={"type": "image", "name": "Marker", "color": [0, 1, 0, 1],
                                                     "layout": {"anchor": "stretch"}})
        free = await ed.call_raw("screenshot", {"view": "game", "scene": sid, "max_width": 4096})
        ed.check(not free.is_error, free.text)
        ed.check("configure_game_view" in free.value.get("next", ""), f"next names the route: {free.value}")
        await ed.call("configure_game_view", resolution="1280x720")
        try:
            fixed = await ed.call_raw("screenshot", {"view": "game", "scene": sid, "max_width": 0})
            ed.check(not fixed.is_error, fixed.text)
            ed.check_eq((fixed.value["source_width"], fixed.value["source_height"]), (1280, 720), "the fixed resolution")
            ed.check("next" not in fixed.value or "configure_game_view" not in fixed.value["next"], f"no hint: {fixed.value}")
        finally:
            await ed.call("configure_game_view", resolution="free")
    finally:
        await ed.call("close_scene", scene=sid, unsaved="discard")


async def test_transparent_screenshot(ed: Editor):
    """#502: screenshot transparent of the Game view: RGBA, the sky and background transparent, the
    box opaque; the scene's background and sky are as before afterwards; a running game is refused."""
    made = await ed.call("create_scene", name="Cutout", type="3D", path="scenes/Cutout")
    sid = made["scene"]["id"]
    await ed.call("create_entity", scene=sid, type="box", name="Box")
    camera = (await ed.call("create_entity", scene=sid, type="camera", name="Camera"))["entity_id"]
    await ed.call("set_main_camera", scene=sid, entity=camera)
    await ed.call("set_transform", scene=sid, entity=camera, position=[0, 0, 4])
    await ed.call("set_properties", scene=sid, entity=camera, values={"camera": {"useTarget": True, "target": [0, 0, 0]}})
    await ed.call("save_scene", scene=sid)
    try:
        cut = await ed.call_raw("screenshot", {"view": "game", "scene": sid, "transparent": True, "max_width": 256})
        ed.check(not cut.is_error and cut.images, cut.text)
        ed.check_eq(cut.value.get("alpha"), "straight", cut.text)
        width, height, channels, rows = decode_png(cut.images[0][0])
        ed.check_eq(channels, 4, "an RGBA image")
        corner = rows[2][2 * channels + 3]
        middle = rows[height // 2][(width // 2) * channels + 3]
        ed.check(corner <= 8, f"the background is transparent: alpha {corner}")
        ed.check(middle >= 247, f"the box is opaque: alpha {middle}")
        plain = await ed.call_raw("screenshot", {"view": "game", "scene": sid, "max_width": 256})
        width, height, channels, rows = decode_png(plain.images[0][0])
        ed.check_eq(channels, 3, "a plain screenshot stays RGB")
        sky = rows[2][0:3]
        ed.check(min(sky) < 245 and max(sky) > 10, f"the sky is drawn again, not the capture's black or white: {sky}")
        await ed.call("play", action="start", scene=sid)
        try:
            await ed.check_error("screenshot", view="game", transparent=True, contains="pause")
            await ed.call("play", action="pause")
            paused = await ed.call_raw("screenshot", {"view": "game", "transparent": True, "max_width": 128})
            ed.check(not paused.is_error and paused.images, f"a paused game cuts out: {paused.text}")
        finally:
            await ed.call("play", action="stop")
        await ed.check_error("screenshot", view="scene", scene=sid, transparent=True, contains="game")
    finally:
        await ed.call("close_scene", scene=sid, unsaved="discard")


async def test_play_without_rendering(ed: Editor):
    """#507: play render false runs the game (frames, game time) without drawing it: a screenshot of
    the running game is refused naming the fix, a paused one draws, render true draws again; a long
    wait streams notifications/progress."""
    made = await ed.call("create_scene", name="NoRender", type="ui", path="scenes/NoRender")
    sid = made["scene"]["id"]
    await ed.call("create_ui", scene=sid, root={"type": "image", "name": "Marker", "color": [0, 1, 0, 1],
                                                 "layout": {"anchor": "stretch"}})
    await ed.call("save_scene", scene=sid)
    await ed.call("play", action="start", scene=sid, render=False, fixed_fps=60)
    try:
        clock = (await ed.call("get_play_state"))["time"]
        ed.check_eq(clock["render"], False, f"the play state says it: {clock}")
        ran = await ed.call("wait", frames=60)
        ed.check_eq((ran["reason"], ran["frames"]), ("frames", 60), "the game runs its frames")
        ed.check(ran["game_seconds"] >= 0.99, f"game time advanced: {ran}")
        await ed.check_error("screenshot", view="game", contains="render: true")
        notes: list = []

        async def heard(progress, total, message):
            notes.append(message or "")

        streamed = await ed.call_raw("wait", {"seconds": 2.5}, progress=heard)
        ed.check(not streamed.is_error, streamed.text)
        ed.check(any("frame(s)" in note for note in notes), f"the wait streamed its progress: {notes}")
        await ed.call("play", action="pause")
        paused = await ed.call_raw("screenshot", {"view": "game", "max_width": 128})
        ed.check(not paused.is_error and paused.images, f"a paused game still draws: {paused.text}")
        await ed.call("play", action="resume")
        await ed.call("play", action="set", render=True)
        drawn = await ed.call_raw("screenshot", {"view": "game", "max_width": 128})
        ed.check(not drawn.is_error and drawn.images, f"render true draws again: {drawn.text}")
    finally:
        await ed.call("play", action="stop", render=True, fixed_fps=0)
    await ed.call("close_scene", scene=sid, unsaved="discard")


# -- Play Mode Changes (S24 R26-R30, R39; AC13) -----------------------------------------------

SPAWNER = """---@class PlaySpawner : ScriptInstance
local PlaySpawner = { properties = {} }

function PlaySpawner:init()
    local go = GameObject(self.scene)
    go.name = "Spawned By Script"
end

return PlaySpawner
"""


async def test_play_change_review():
    """Edits made while playing are offered after Stop: the authored light's intensity and cube's
    position, a GameObject made by create_entity, and an edit of a script-spawned GameObject
    (that one can't be kept). Keeping the light's only gives it its play value, the cube keeps
    its edit value; one undo gives the light back its edit value. keep_changes all keeps a
    GameObject made while playing."""
    async with Editor(create=True, name="Play Changes CI") as ed:
        made = await ed.call("create_scene", name="PlayChanges", type="3D", path="scenes/PlayChanges")
        scene = made["scene"]["id"]
        await ed.call("select_scene", scene=scene)
        light = (await ed.call("create_entity", scene=scene, type="point_light", name="Lamp"))["entity_id"]
        cube = (await ed.call("create_entity", scene=scene, type="box", name="Crate"))["entity_id"]
        host = (await ed.call("create_entity", scene=scene, type="empty", name="Host"))["entity_id"]
        await ed.call("create_script", kind="lua", name="PlaySpawner", content=SPAWNER, scene=scene, entity=host)
        edit_intensity = (await ed.call("get_entity", scene=scene, entity=light, components=["light"],
                                        properties=["intensity"]))["components"]["light"]["intensity"]
        await ed.call("save_scene", scene=scene)

        started = await ed.call("play", action="start", scene=scene)
        ed.check_eq(started["state"], "playing", f"play start: {started}")
        await ed.call("wait", frames=3)
        await ed.call("set_properties", scene=scene, entity=light, values={"light": {"intensity": edit_intensity + 4}})
        await ed.call("set_transform", scene=scene, entity=cube, position=[4, 0, 0])
        await ed.call("create_entity", scene=scene, type="empty", name="Made In Play")
        spawned = await ed.call("find_entities", scene=scene, name="Spawned By Script", runtime=True)
        ed.check(spawned["entities"], f"the script's GameObject: {spawned}")
        await ed.call("set_properties", scene=scene, entity=spawned["entities"][0]["id"],
                      values={"transform": {"position": [9, 9, 9]}})

        stopped = await ed.call("play", action="stop")
        ed.check_eq(stopped["state"], "stopped", "stop")
        ed.check_eq(stopped["pending_play_changes"], 4, f"pending rows: {stopped}")
        state = await ed.call("get_play_state")
        ed.check_eq(state["pending_play_changes"], 4, "get_play_state")

        rows = (await ed.call("get_play_changes", scene=scene))["rows"]
        ed.check_eq(len(rows), 4, f"rows: {rows}")
        by_name = {(r["game_object"] or {}).get("name"): r for r in rows}
        ed.check(by_name["Spawned By Script"]["keepable"] is False, f"script-spawned: {by_name['Spawned By Script']}")
        ed.check_eq(by_name["Spawned By Script"].get("reason"), "Created by a script during Play", "reason")
        ed.check(by_name["Lamp"]["keepable"] and by_name["Crate"]["keepable"] and by_name["Made In Play"]["keepable"],
                 f"keepable rows: {rows}")
        ed.check_eq(by_name["Made In Play"]["kind"], "created", "created row")

        kept = await ed.call("apply_play_changes", scene=scene, ids=[by_name["Lamp"]["id"]])
        ed.check(kept.get("undo", {}).get("name", "").startswith("Apply Play Mode Changes"), f"one step: {kept}")
        intensity = (await ed.call("get_entity", scene=scene, entity=light, components=["light"],
                                   properties=["intensity"]))["components"]["light"]["intensity"]
        ed.check(abs(intensity - (edit_intensity + 4)) < 1e-3, f"the light has its play value: {intensity}")
        pos = (await ed.call("get_entity", scene=scene, entity=cube, components=["transform"]))["components"]["transform"]["position"]
        ed.check(abs(pos[0]) < 1e-3, f"the cube keeps its edit value: {pos}")
        ed.check_eq((await ed.call("get_play_state"))["pending_play_changes"], 0, "the rest was discarded")

        await ed.call("undo", scope="scene", scene=scene)
        intensity = (await ed.call("get_entity", scene=scene, entity=light, components=["light"],
                                   properties=["intensity"]))["components"]["light"]["intensity"]
        ed.check(abs(intensity - edit_intensity) < 1e-3, f"undo: the edit value: {intensity}")

        # keep_changes all: a GameObject made while playing exists after Stop
        await ed.call("play", action="start", scene=scene)
        await ed.call("create_entity", scene=scene, type="box", name="Kept From Play")
        stopped = await ed.call("play", action="stop", keep_changes="all")
        ed.check(stopped.get("kept_changes", {}).get("kept", 0) >= 1, f"kept: {stopped}")
        found = await ed.call("find_entities", scene=scene, name="Kept From Play")
        ed.check(found["entities"], f"the GameObject made while playing exists after Stop: {found}")


STOP_MAKER = """local StopMaker = {}
function StopMaker:init()
  -- an object no authored GameObject draws like: its variant exists only during Play
  local sphere = Primitive(self.scene)
  sphere:createSphere(1)
  local m = sphere:getMaterial()
  m.clearcoatEnabled = true
  m.clearcoatFactor = 1
  sphere:setMaterial(m)
  _G.stopMakerReady = true
end
return StopMaker
"""


async def test_stop_writes_no_scene(ed: Editor):
    """S98 REQ-27 (AC27): Stop writes no scene file. The variant a script's object drew with, which
    no scene lists, goes to ShaderWarmup.json, written only when it gains a key; the build list
    (get_build_info, what an export ships) has it."""
    played = (await ed.call("create_scene", name="StopPlayed", type="3D", path="scenes/StopPlayed"))["scene"]["id"]
    await ed.call("create_entity", scene=played, type="empty", name="Maker")
    await ed.call("create_script", kind="lua", name="StopMaker", entity="Maker", scene=played, content=STOP_MAKER)
    other = (await ed.call("create_scene", name="StopOther", type="3D", path="scenes/StopOther"))["scene"]["id"]
    await ed.call("create_entity", scene=other, type="cube", name="OtherBox")
    await ed.call("save_scene", all=True)
    await ed.call("select_scene", scene=played)

    def scene_files() -> dict:
        # An atomic save replaces the file even when its contents stay the same.
        return {p.relative_to(ed.project).as_posix(): (p.stat().st_ino, hashlib.sha1(p.read_bytes()).hexdigest())
                for p in ed.project.rglob("*.scene") if ".jasperengine" not in p.parts}

    warmup = ed.project / "ShaderWarmup.json"

    def clearcoat_listed() -> bool:
        if not warmup.exists():
            return False
        return any("PBR_CLEARCOAT" in s.get("custom", "") for s in json.loads(warmup.read_text())["shaders"])

    async def build_names() -> list:
        info = await ed.call("get_build_info", include_shaders=True)
        return [s["name"] for s in info.get("shaders", [])]

    ed.check(not any("PBR_CLEARCOAT" in n for n in await build_names()), "no scene draws a clear coat before Play")
    before = scene_files()
    ed.check({"scenes/StopPlayed.scene", "scenes/StopOther.scene"} <= set(before), f"the scene files: {sorted(before)}")

    async def play_once():
        await ed.call("play", action="start", scene=played)
        await ed.call("wait", until="stopMakerReady == true", timeout_seconds=120)
        await ed.call("wait", frames=10)
        stopped = await ed.call("play", action="stop", keep_changes="none")
        ed.check_eq(stopped["state"], "stopped", "stop")
        # A main-thread call follows Stop's queued work. Check for an in-flight save as well (S98).
        status = await ed.call("editor_status")
        ed.check(not status["saving"], "Stop did not start a scene save")

    await play_once()
    ed.check(clearcoat_listed(), f"ShaderWarmup.json gained the clear coat variant: {warmup.read_text() if warmup.exists() else 'absent'}")
    ed.check_eq(scene_files(), before, "Stop changed no .scene file")
    # Extra JSON whitespace makes even a rewrite with identical keys observable.
    listed = warmup.read_bytes() + b"\n"
    warmup.write_bytes(listed)

    await play_once()
    ed.check(warmup.read_bytes() == listed, "a second identical Play leaves ShaderWarmup.json as it was")
    ed.check_eq(scene_files(), before, "nor any .scene file")
    ed.check(any("PBR_CLEARCOAT" in n for n in await build_names()), "the build ships the variant")


TILE_OBJ = ("mtllib Tile.mtl\no Tile\nusemtl tile\nv -8 0 8\nv 8 0 8\nv 8 0 -8\nv -8 0 -8\nvt 0 1\nvt 1 1\nvt 1 0\nvt 0 0\n"
            "vn 0 1 0\nf 1/1/1 2/2/1 3/3/1 4/4/1\n")


def tile_png(rgb) -> bytes:
    import struct
    import zlib
    raw = b"".join(b"\x00" + bytes(rgb) * 8 for _ in range(8))

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) +
            chunk(b"IEND", b""))


async def test_stop_leaves_open_scenes_unmodified(ed: Editor):
    """A scene that is only open while another plays is as it was after Stop: not marked modified, so the
    next Play start does not write it again (#477 E18; a game's zones after every Stop). Its OBJ tiles (no
    tangents) link a .material naming its textures by path alone, as a file does: Stop reads the linked
    files again for every open scene, and a copy with the GUIDs its load resolved is that same material."""
    for rel, data in {"assets/tiles/Tile.obj": TILE_OBJ.encode(), "assets/tiles/Tile.mtl": b"newmtl tile\nKd 0.8 0.8 0.8\n",
                      "assets/tiles/base.png": tile_png([200, 180, 150]), "assets/tiles/normal.png": tile_png([128, 128, 255])}.items():
        (ed.project / rel).parent.mkdir(parents=True, exist_ok=True)
        (ed.project / rel).write_bytes(data)
    texture = "  textureType: 2D\n  source: path\n  path: {}\n  releaseDataAfterLoad: true\n"
    (ed.project / "assets/tiles/Tile.material").write_text(
        "formatVersion: 1\nbaseColorTexture:\n" + texture.format("assets/tiles/base.png") +
        "normalTexture:\n" + texture.format("assets/tiles/normal.png") + "baseColorTexCoord: 0\nnormalTexCoord: 0\n")
    await ed.call("sync_files")
    zone = (await ed.call("create_scene", name="OpenZone", type="3D", path="scenes/OpenZone"))["scene"]["id"]
    for name in ("TileA", "TileB"):
        await ed.call("create_entity", scene=zone, type="model", model="assets/tiles/Tile.obj", name=name)
        await ed.call("link_material", scene=zone, entity=name, material="assets/tiles/Tile.material")
    played = (await ed.call("create_scene", name="PlayedBoot", type="3D", path="scenes/PlayedBoot"))["scene"]["id"]
    await ed.call("create_entity", scene=played, type="cube", name="Box")
    await ed.call("save_scene", all=True)
    await ed.call("select_scene", scene=played)
    zone_file = ed.project / "scenes/OpenZone.scene"
    saved, saved_at = zone_file.read_bytes(), zone_file.stat().st_mtime_ns
    ed.check(saved.count(b"hasNormalMap: true") == 2, "the tiles' normal map is in the scene")

    async def zone_modified() -> bool:
        scenes = (await ed.call("list_scenes"))["scenes"]
        return next(s for s in scenes if s["id"] == zone)["modified"]

    ed.check(not await zone_modified(), "saved: not modified")
    await ed.call("play", action="start", scene=played)
    await ed.call("wait", game_seconds=1)
    await ed.call("play", action="stop", keep_changes="none")
    for _ in range(3):
        await ed.call("editor_status")
    ed.check(not await zone_modified(), "an open scene that did not play is not modified after Stop")
    await ed.call("play", action="start", scene=played)
    await ed.call("play", action="stop", keep_changes="none")
    ed.check(zone_file.read_bytes() == saved and zone_file.stat().st_mtime_ns == saved_at,
             "nor written by the next Play start: its bytes and its mtime are what its save left")
