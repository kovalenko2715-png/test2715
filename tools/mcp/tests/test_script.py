"""Public script editing contracts on a small project owned by this module, and script debugging
(docs/specs/script-debugging.md AC5, AC10, AC11, AC15) in editor Play: Debug.draw* shapes listed by
list_debug_draws with the Lua line that drew them, the Game view's Gizmos in a screenshot, the events
log and its event lines, the pending timers of get_play_state, breakpoints through edit_breakpoints,
and Debug.breakPlay().
"""

import os
from pathlib import Path

import ui_input
from harness import REPO, Editor
from htmlui_pixels import decode_png

EDITOR = {"create": True, "name": "Script Tools"}
CI = True

MOVER = """local Mover = {
    properties = {
        { name = "speed", type = "float", default = 5.0 },
    }
}
function Mover:init()
    RegisterEngineEvent(self, "onUpdate")
end
function Mover:onUpdate()
end
return Mover
"""


def prop(script: dict, name: str) -> dict:
    return next(p for p in script["properties"] if p["name"] == name)


async def make_entity(ed: Editor, name: str):
    return (await ed.call("create_entity", name=name, type="box"))["entity_id"]


async def test_create_lua_script_and_properties(ed: Editor):
    entity = await make_entity(ed, "PropertyHost")
    made = await ed.call("create_script", kind="lua", name="PropertyProbe", content=MOVER, entity=entity)
    path = ed.project / made["path"]
    ed.check_eq(path.read_text(), MOVER, "script source is written without alteration")
    ed.check_eq(prop(made["script"], "speed")["value"], 5.0)
    await ed.check_error("create_script", kind="lua", name="PropertyProbe", content="return {}", contains="exists")
    ed.check_eq(path.read_text(), MOVER, "creating an existing script does not overwrite user code")

    await ed.call("set_script_properties", entity=entity, values={"speed": 42})
    listed = await ed.call("list_scripts", entity=entity)
    ed.check_eq(prop(listed["scripts"][0], "speed")["value"], 42.0)
    await ed.call("undo", scope="scene")
    listed = await ed.call("list_scripts", entity=entity)
    ed.check_eq(prop(listed["scripts"][0], "speed")["value"], 5.0, "one undo restores the property")
    await ed.check_error("set_script_properties", entity=entity, values={"speed": 17, "unknown": 1}, contains="speed")
    listed = await ed.call("list_scripts", entity=entity)
    ed.check_eq(prop(listed["scripts"][0], "speed")["value"], 5.0, "an invalid update changes nothing")


async def test_prefab_and_entity_script_properties(ed: Editor):
    entity = await make_entity(ed, "ReferenceHost")
    target = await make_entity(ed, "ReferenceTarget")
    brick = await make_entity(ed, "PrefabSource")
    made = await ed.call("create_prefab", entity=brick, path="prefabs/ScriptBrick.prefab")
    guid = made["prefabs"][0]["guid"]
    source = """return { properties = {
    { name = "brick", type = "Prefab" },
    { name = "target", type = "entity" },
} }
"""
    script = await ed.call("create_script", kind="lua", name="ReferenceProbe", content=source, entity=entity)
    out = await ed.call("set_script_properties", entity=entity,
                        values={"brick": "prefabs/ScriptBrick.prefab", "target": target})
    ed.check_eq(prop(out["script"], "brick")["value"].get("guid"), guid)
    reference = prop(out["script"], "target")["value"]
    ed.check(reference.get("id") == target and not reference.get("missing"), "entity property resolves its target")
    await ed.call("set_properties", entity=entity, values={"script": {"scripts[0].brick": None}})
    cleared = (await ed.call("list_scripts", entity=entity))["scripts"][0]
    ed.check_eq(prop(cleared, "brick")["value"], None, "None clears a prefab property; it reads as null, as an unset GameObject")
    await ed.call("set_properties", entity=entity,
                  values={"script": {"scripts[0].brick": "prefabs/ScriptBrick.prefab"}})
    restored = (await ed.call("list_scripts", entity=entity))["scripts"][0]
    ed.check_eq(prop(restored, "brick")["value"].get("guid"), guid)
    ed.check((ed.project / script["path"]).is_file(), "wrong-type fixture exists")
    await ed.check_error("set_properties", entity=entity,
                         values={"script": {"scripts[0].brick": script["path"]}}, contains="prefab")


async def test_check_script(ed: Editor):
    good = await ed.call("check_script", code=MOVER, language="lua")
    ed.check(good["ok"], good)
    ed.check({"name": "speed", "type": "float"} in good["properties"], "checker exposes the authored property schema")
    broken = await ed.call("check_script", code="local T = {}\n\nlocal x = = 1\nreturn T\n", language="lua")
    ed.check_eq(broken["ok"], False)
    ed.check_eq(broken["errors"][0]["line"], 3, "syntax error points at the authored broken line")
    bad_default = await ed.call("check_script", code='return { properties = {{ name = "speed", type = "float", default = "fast" }} }',
                                language="lua")
    ed.check_eq(bad_default["ok"], False)
    ed.check(bad_default["errors"] and "speed" in str(bad_default["errors"]), "invalid property default has a located property error")
    # #972: a game test file declares its cases with the Test API run_tests binds; no case body runs
    tests = ed.project / "Tests"
    tests.mkdir(exist_ok=True)
    (tests / "tests.yaml").write_text("version: 1\n")
    (tests / "declares.test.lua").write_text('Test.config{tags = {"smoke"}}\n'
                                             'Test.case("runs only in run_tests", function(t) error("a case body ran") end)\n')
    (tests / "misuse.test.lua").write_text('Test.config{tags = {"smoke"}}\n\nTest.check(true, "outside a case")\n')
    try:
        declares = await ed.call("check_script", path="Tests/declares.test.lua")
        ed.check(declares["ok"], f"a test file loads with the Test API: {declares}")
        misuse = await ed.call("check_script", path="Tests/misuse.test.lua")
        ed.check_eq(misuse["ok"], False, f"a Test check at the top level is an error: {misuse}")
        ed.check(misuse.get("errors") and misuse["errors"][0]["line"] == 3 and "inside a case" in misuse["errors"][0]["message"],
                 f"at its line: {misuse}")
    finally:
        for name in ("declares.test.lua", "misuse.test.lua", "tests.yaml"):
            (tests / name).unlink(missing_ok=True)
    await ed.check_alive()


async def test_write_file_reports_syntax_and_undoes(ed: Editor):
    made = await ed.call("create_script", kind="lua", name="WriteProbe", content=MOVER)
    path = made["path"]
    broken = MOVER.replace("function Mover:onUpdate()", "function Mover:onUpdate(")
    result = await ed.call("write_file", path=path, content=broken)
    ed.check_eq(result["syntax_ok"], False)
    ed.check(result["errors"][0]["line"] > 0, "write_file exposes the Lua diagnostic location")
    await ed.call("undo", scope="project")
    ed.check_eq((ed.project / path).read_text(), MOVER, "undo restores the authored source bytes")
    before = (ed.project / "project.yaml").read_bytes()
    await ed.check_error("write_file", path="project.yaml", content="x", contains="project")
    ed.check_eq((ed.project / "project.yaml").read_bytes(), before, "protected project configuration is not overwritten")


async def test_attach_detach_update(ed: Editor):
    entity = await make_entity(ed, "MultipleScripts")
    first = await ed.call("create_script", kind="lua", name="FirstProbe", content=MOVER)
    second_source = "return { properties = {} }\n"
    second = await ed.call("create_script", kind="lua", name="SecondProbe", content=second_source)
    await ed.call("attach_script", entity=entity, path=first["path"])
    await ed.call("attach_script", entity=entity, path=second["path"])
    await ed.check_error("attach_script", entity=entity, path=first["path"], contains="already")
    moved = await ed.call("update_script_entry", entity=entity, script="SecondProbe", move_to=0, enabled=False)
    ed.check_eq([s["class_name"] for s in moved["scripts"]], ["SecondProbe", "FirstProbe"])
    ed.check_eq(moved["scripts"][0]["enabled"], False)
    detached = await ed.call("detach_script", entity=entity, script=0)
    ed.check_eq([s["class_name"] for s in detached["scripts"]], ["FirstProbe"])
    ed.check_eq((ed.project / second["path"]).read_text(), second_source, "detaching keeps source files")
    await ed.call("undo", scope="scene")
    restored = (await ed.call("list_scripts", entity=entity))["scripts"]
    ed.check_eq([s["class_name"] for s in restored], ["SecondProbe", "FirstProbe"])
    files = (await ed.call("list_scripts", include_files=True))["files"]
    ed.check({first["path"], second["path"]} <= {f["path"] for f in files}, "authored script files remain discoverable")


DRAWER = """local Drawer = {}

function Drawer:init()
    RegisterEngineEvent(self, "onUpdate")
end

function Drawer:onUpdate()
    Debug.drawLine(Vector3(-3, 0, 0), Vector3(3, 0, 0), Vector4(1, 0, 0, 1), 0, false)
    Debug.drawWireSphere(Vector3(0, 0, 0), 2, Vector4(1, 0, 0, 1), 0, false)
    Debug.drawText(Vector3(0, 2.5, 0), "hello", Vector4(1, 0, 0, 1))
end

return Drawer
"""

DOOR = """local Door = {}

function Door:init()
    self.opened = Event()
    DoorOpened = self.opened
    RegisterEngineEvent(self, "onUpdate")
    self:invoke("later", 30)
    Timer.after(40, function() end)
end

function Door:onUpdate()
    self.opened:invoke(7)
end

function Door:later()
end

return Door
"""

LAMP = """local Lamp = {}

function Lamp:init()
    RegisterEngineEvent(self, "onUpdate")
end

function Lamp:onUpdate()
    if not self.hooked and DoorOpened then
        DoorOpened:addListener(self, "onOpened")
        self.hooked = true
    end
end

function Lamp:onOpened(n)
    self.last = n
end

return Lamp
"""

BP_MOVER = """local Mover = {}

function Mover:init()
    self.x = 0
    RegisterEngineEvent(self, "onUpdate")
end

function Mover:onUpdate()
    local speed = 2.5
    self.x = self.x + speed
end

return Mover
"""

RED = (255, 0, 0)

# JASPER_MCP_SCRIPT_DEBUG_SHOTS=<dir> (relative: to the repository) keeps the Game view shots a reviewer looks
# at; else they go to the scratch dir
SHOTS = REPO / os.environ["JASPER_MCP_SCRIPT_DEBUG_SHOTS"] if os.environ.get("JASPER_MCP_SCRIPT_DEBUG_SHOTS") else None


def shot(name: str) -> Path | None:
    return SHOTS / name if SHOTS else None


def red_pixels(png: bytes) -> int:
    w, h, ch, rows = decode_png(png)
    count = 0
    for y in range(h):
        row = rows[y]
        for x in range(w):
            r, g, b = row[x * ch], row[x * ch + 1], row[x * ch + 2]
            if r > 180 and g < 80 and b < 80:
                count += 1
    return count


async def make_debug_scene(ed: Editor, name: str, content: str, position: list[float] | None = None) -> tuple[int, str]:
    made = await ed.call("create_scene", name=name, type="3D", path=f"scenes/{name}")
    scene = made["scene"]["id"]
    # a scene made over MCP has no camera of its own: the shapes are drawn through this one (it looks
    # down -z at the origin)
    camera = await ed.call("create_entity", scene=scene, type="camera", name="Main Camera", position=[0, 0, 10], select=False)
    await ed.call("set_main_camera", scene=scene, entity=camera["entity_id"])
    path = await add_scripted(ed, scene, name, content, position or [0, 0, 0])
    await ed.call("save_scene", scene=scene, path=f"scenes/{name}.scene")
    await ed.call("save_project")
    return scene, path


async def add_scripted(ed: Editor, scene: int, name: str, content: str, position: list[float]) -> str:
    ent = await ed.call("create_entity", scene=scene, type="empty", name=name, position=position, select=False)
    script = await ed.call("create_script", kind="lua", name=name, content=content, scene=scene, entity=ent["entity_id"])
    return script["path"]


async def wait_state(ed: Editor, state: str) -> dict:
    for _ in range(120):
        play = await ed.call("get_play_state")
        if play.get("state") == state:
            return play
        await ui_input.frames(ed)
    ed.fail(f"Play did not reach {state}: {play.get('state')}")
    return play


async def test_debug_draw(ed: Editor):
    scene, path = await make_debug_scene(ed, "Drawer", DRAWER)
    await ed.call("play", action="start", scene=scene, auto_pause=True, fixed_fps=60)
    try:
        await ed.call("wait", frames=4)
        listed = await ed.call("list_debug_draws")
        ed.check(listed["active"] and listed["visible"], f"active and shown: {listed}")
        ed.check(listed["lines"] > 72, f"the shapes' segments went to the lines: {listed['lines']}")
        kinds = {shape["kind"] for shape in listed["shapes"]}
        ed.check({"line", "wire_sphere", "text"} <= kinds, f"the three shapes: {kinds}")
        line = next(shape for shape in listed["shapes"] if shape["kind"] == "line")
        ed.check_eq(line["points"], [[-3, 0, 0], [3, 0, 0]], "the line's points")
        ed.check_eq(line["source"]["line"], 8, "the Lua line that drew it")
        ed.check(line["source"]["file"].endswith("Drawer.lua"), f"the Lua file: {line['source']}")
        ed.check_eq(line["remaining"], "frame", "duration 0 drawn in an update lasts the frame")
        ed.check_eq(line["color"], [1, 0, 0, 1], "its colour")
        ed.check_eq(line["game_object"]["name"], "Drawer", "the GameObject that drew it")
        text = next(shape for shape in listed["shapes"] if shape["kind"] == "text")
        ed.check_eq(text["text"], "hello", "the text")
        ed.check(not text["depth_test"], "text draws on top by default")

        view = await ed.call("configure_game_view")
        ed.check(view["debug_draw"] and view["debug_draw_shapes"] >= 3, f"the Gizmos and the shapes: {view}")
        # the lines' pipeline is made at runtime the first time (S32: nothing drawn until it exists)
        red = 0
        for _ in range(30):
            shown = await ed.screenshot("game", path=shot("debug_draw_gizmos_on.png"))
            red = red_pixels(shown)
            if red > 40:
                break
            await ed.call("wait", frames=5)
        ed.check(red > 40, f"the red shapes are drawn: {red} red pixels; list_debug_draws {await ed.call('list_debug_draws', max_items=3)}; "
                           f"configure_game_view {await ed.call('configure_game_view')}")

        # Gizmos off: recorded and listed, not drawn
        await ed.call("configure_game_view", debug_draw=False)
        await ed.call("wait", frames=2)
        hidden = await ed.screenshot("game", path=shot("debug_draw_gizmos_off.png"))
        ed.check_eq(red_pixels(hidden), 0, "nothing red once the Gizmos are off")
        listed = await ed.call("list_debug_draws")
        ed.check(listed["total"] >= 3 and not listed["visible"], f"still listed: {listed['total']}")
        ed.check_in("configure_game_view", listed.get("next", ""), "next says how to show them")
    finally:
        await ed.call("configure_game_view", debug_draw=True)
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)

    # Debug Draw off for the build: nothing recorded, next names the setting
    await ed.call("set_project_settings", values={"debug.draw": "never"})
    await ed.call("play", action="start", scene=scene, auto_pause=True, fixed_fps=60)
    try:
        await ed.call("wait", frames=3)
        listed = await ed.call("list_debug_draws")
        ed.check_eq(listed["total"], 0, "nothing recorded with Debug Draw never")
        ed.check(not listed["active"], "not active")
        ed.check_in("debug.draw", listed["next"], "next names the setting")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)
        await ed.call("set_project_settings", values={"debug.draw": "development"})

    # never in Edit mode, and nothing playing is an error naming the fix
    await ed.check_error("list_debug_draws", contains="play")


async def test_events(ed: Editor):
    scene, _ = await make_debug_scene(ed, "Door", DOOR, position=[-2, 0, 0])
    await add_scripted(ed, scene, "Lamp", LAMP, [2, 0, 0])
    await ed.call("save_scene", scene=scene)
    level = await ed.call("set_log_level", category="events", level="info")
    ed.check_in("read_console", level.get("next", ""), "next names read_console")
    await ed.call("configure_game_view", event_lines=True)
    await ed.call("play", action="start", scene=scene, auto_pause=True, fixed_fps=60)
    try:
        before = (await ed.call("get_play_state"))["console_cursor"]
        await ed.call("wait", frames=4)
        console = await ed.call("read_console", since=before, categories=["events"], limit=50)
        lines = [entry["message"] for entry in console["entries"]]
        ed.check(any("Door (Door #" in line and ".opened(7) -> Lamp (Lamp #" in line and ":onOpened" in line for line in lines),
                 f"one line per dispatch naming the sender, field, argument and listener: {lines[:3]}")
        ed.check(all(entry["category"] == "events" for entry in console["entries"]), "only events lines")

        listed = await ed.call("list_debug_draws")
        await ed.screenshot("game", path=shot("event_lines.png"))
        texts = [shape for shape in listed["shapes"] if shape["kind"] == "text"]
        ed.check(any(shape["text"] == "opened" for shape in texts), f"the event lines label the sender: {texts[:2]}")
        # from the sender to the listener, green: it ran
        drawn = [shape for shape in listed["shapes"] if shape["kind"] == "line"]
        ed.check(any(shape["points"] == [[-2, 0, 0], [2, 0, 0]] for shape in drawn), f"a line from the Door to the Lamp: {drawn[:2]}")
        ran = next((shape for shape in drawn if shape["points"] == [[-2, 0, 0], [2, 0, 0]]), None)
        if ran:
            ed.check(all(abs(a - b) < 0.01 for a, b in zip(ran["color"], [0.2, 1, 0.3, 1])), f"green, the listener ran: {ran['color']}")

        # the pending timers and delayed calls
        play = await ed.call("get_play_state")
        timers = play.get("pending_timers", [])
        ed.check(any(timer["callback"] == "later" and timer["kind"] == "delayed_call" for timer in timers),
                 f"self:invoke('later', 30) is listed: {timers}")
        ed.check(any(timer["kind"] == "timer" for timer in timers), f"Timer.after(40) is listed: {timers}")
        ed.check(play["pending_timers_total"] >= 2, f"the total: {play.get('pending_timers_total')}")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)
        await ed.call("configure_game_view", event_lines=False)
        await ed.call("set_log_level", category="events", level="warn")

    # a global level never turns the opt-in category on
    await ed.call("set_log_level", level="debug")
    config = await ed.call("get_log_config")
    events = next(category for category in config["categories"] if category["name"] == "events")
    ed.check_eq(events["level"], "warn", "events stays at warn under a global level")
    await ed.call("set_log_level", level="info")


async def test_breakpoints(ed: Editor):
    scene, path = await make_debug_scene(ed, "Mover", BP_MOVER)
    await ed.check_error("edit_breakpoints", action="set", file=path, line=7, contains="the nearest line with code is 8")
    await ed.check_error("edit_breakpoints", action="set", file="scripts/Nope.lua", line=1, contains="cannot read")
    made = await ed.call("edit_breakpoints", action="set", file=path, line=10)
    ed.check_eq(len(made["breakpoints"]), 1, "one breakpoint")
    ed.check(made["breakpoints"][0]["verified"], "on a line with code")
    ed.check_in("get_play_state", made["next"], "next names where the hit is read")

    await ed.call("play", action="start", scene=scene, auto_pause=False, fixed_fps=60)
    try:
        play = await wait_state(ed, "paused")
        hits = play["breakpoint_hits"]
        hit = hits[-1]
        ed.check_eq((hit["kind"], hit["line"]), ("break", 10), "the hit")
        ed.check_eq(hit["locals"].get("speed"), "2.5", f"the locals: {hit['locals']}")
        ed.check_in("x", hit.get("self", {}), "self's fields")
        ed.check_in(":10", hit["traceback"], "the traceback")
        ed.check_in("resume", play.get("next", ""), "next says how to go on")
        ed.check_eq(play.get("paused_by", {}).get("hit"), hit["id"], f"the pause names its hit: {play.get('paused_by')}")
        listed = await ed.call("edit_breakpoints", action="list")
        ed.check(listed["breakpoints"][0]["hits"] >= 1, f"the hits: {listed['breakpoints']}")

        # a logpoint logs and goes on
        await ed.call("edit_breakpoints", action="set", file=path, line=10, log_message="x is {self.x}")
        before = play["console_cursor"]
        await ed.call("play", action="resume")
        await ed.call("wait", frames=5)
        state = await ed.call("get_play_state")
        ed.check_eq(state["state"], "playing", "a logpoint does not pause")
        console = await ed.call("read_console", since=before, contains="x is ", limit=20)
        ed.check(len(console["entries"]) >= 2, f"each hit logs: {[e['message'] for e in console['entries']]}")
        # a pause of the user's after logpoints: no breakpoint caused it
        await ed.call("play", action="pause")
        state = await wait_state(ed, "paused")
        ed.check("paused_by" not in state, f"a manual pause names no breakpoint: {state.get('paused_by')}")
        ed.check("breakpoint" not in state.get("next", ""), f"nor does next: {state.get('next')}")
        await ed.call("play", action="resume")

        # Debug.breakPlay() pauses at the end of the frame
        cleared = await ed.call("edit_breakpoints", action="clear")
        ed.check_eq(cleared["breakpoints"], [], "all cleared")
        await ed.call("eval_lua", code="Debug.breakPlay()")
        play = await wait_state(ed, "paused")
        ed.check_eq(play["breakpoint_hits"][-1]["kind"], "break_play", "the breakPlay hit")
    finally:
        await ed.call("edit_breakpoints", action="clear")
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)
