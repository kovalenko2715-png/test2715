"""Lua hot reload during Play (S23 R1-R9, R44, R45; AC6, AC7).

A Counter script adds 1 per frame. Saved while the game plays, its new code (adds 10, has
onReload) runs in the same instance: the count is kept, onReload runs once, init does not run
again. A syntax error keeps the old code running (reload_scripts kept_old with the line,
get_script_status lua error); fixing it reloads. With Reload After Stopping Play the change waits
(external_changes.deferred). A change written by another program reaches the game through the
file watcher within the budget (save to new code <= 300 ms, from the [Script Reload] line).
A script reloaded while no instance runs it reaches a scene loaded later in the same Play. The
editor's Plays share one Lua state: a Play starts without the globals the last one set, and
Stop collects the Play's Lua garbage. Shared Script Modules (#565) make require() of an attached
script's file its class, reloaded once.
"""

import os
import re

from harness import Editor, over_budget

CI = True
EDITOR = {"create": True, "name": "Script Reload CI"}

TIMEOUT = 900

COUNTER = """local Counter = {{ properties = {{ {{ name = "step", type = "int", default = 1 }} }} }}

function Counter:init()
    self.count = 0
    self.updates = 0
    reloadInits = (reloadInits or 0) + 1
    RegisterEngineEvent(self, "onUpdate")
end

function Counter:onUpdate()
    self.count = self.count + {add}
    self.updates = self.updates + 1
end
{extra}
return Counter
"""

ON_RELOAD = """
function Counter:onReload(info)
    reloadHooks = (reloadHooks or 0) + 1
    print("Counter reloaded " .. info.path)
end
"""

BROKEN = """local Counter = {}
function Counter:onUpdate(
    self.count = self.count + 100
end
return Counter
"""

LATER = """local Later = {{}}
function Later:init() laterVersion = {v} end
return Later
"""

S: dict = {}


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        return S
    S.clear()
    S["ed"] = ed
    made = await ed.call("create_scene", name="Reload", type="3D", path="scenes/Reload")
    S["scene"] = made["scene"]["id"]
    ent = await ed.call("create_entity", scene=S["scene"], type="empty", name="Counter")
    made = await ed.call("create_script", kind="lua", name="Counter", content=COUNTER.format(add=1, extra=""),
                         scene=S["scene"], entity=ent["entity_id"])
    S["path"] = made["path"]
    await ed.call("save_scene", scene=S["scene"], path="scenes/Reload.scene")
    await ed.call("save_project")
    return S


async def lua(ed: Editor, code: str):
    return (await ed.call("eval_lua", code=code))["values"][0]


async def count(ed: Editor) -> int:
    return await lua(ed, "return script('Counter', 'Counter', 'Reload').count")


async def check_increment(ed: Editor, step: int):
    # Read the count and update number together. The game keeps running between MCP calls.
    code = "local c = script('Counter', 'Counter', 'Reload'); return c.count, c.updates"
    before, first = (await ed.call("eval_lua", code=code))["values"]
    await ed.call("wait", frames=4)
    after, last = (await ed.call("eval_lua", code=code))["values"]
    ed.check(last > first, f"the script ran ({first} -> {last})")
    ed.check_eq(after - before, (last - first) * step, f"each update adds {step}")


async def start(ed: Editor, policy: str = "reload"):
    s = await setup(ed)
    status = await ed.call("set_script_settings", changes_while_playing=policy)
    ed.check_eq(status["settings"]["changes_while_playing"], policy, "the policy is set")
    await ed.call("write_file", path=s["path"], content=COUNTER.format(add=1, extra=""))
    started = await ed.call("play", action="start", scene=s["scene"])
    ed.check_eq(started["state"], "playing", "play starts")
    await ed.call("wait", frames=5)
    await lua(ed, "reloadHooks = 0; return reloadInits")
    return s


async def test_reload_keeps_the_instance_and_runs_the_new_code(ed: Editor):
    s = await start(ed)
    await check_increment(ed, 1)
    before = await count(ed)
    inits = await lua(ed, "return reloadInits")

    await ed.call("write_file", path=s["path"], content=COUNTER.format(add=10, extra=ON_RELOAD))
    r = await ed.call("reload_scripts", paths=[s["path"]], language="lua")
    reloaded = [x for x in r["reloaded"] if x["path"].endswith("Counter.lua")]
    ed.check(reloaded, f"Counter.lua reloaded: {r}")
    ed.check_eq(reloaded[0]["instances"], 1, "one live instance")
    ed.check(await count(ed) >= before, "the count is kept (the same instance)")
    await check_increment(ed, 10)
    ed.check_eq(await lua(ed, "return reloadHooks"), 1, "onReload ran once")
    ed.check_eq(await lua(ed, "return reloadInits"), inits, "init did not run again")
    lines = [e["message"] for e in await ed.console_since(None, limit=1000) if "Counter reloaded" in e.get("message", "")]
    ed.check(len(lines) >= 1, "onReload's print is in the Console")
    await ed.call("play", action="stop")


async def test_broken_file_keeps_the_old_code(ed: Editor):
    s = await start(ed)
    await ed.call("write_file", path=s["path"], content=COUNTER.format(add=10, extra=""))
    await ed.call("reload_scripts", paths=[s["path"]], language="lua")
    await check_increment(ed, 10)

    r = await ed.call_raw("write_file", {"path": s["path"], "content": BROKEN})
    r = await ed.call("reload_scripts", paths=[s["path"]], language="lua")
    kept = [x for x in r["kept_old"] if x["path"].endswith("Counter.lua")]
    ed.check(kept, f"kept_old lists Counter.lua: {r}")
    ed.check_eq(kept[0].get("line"), 3, f"the error's line: {kept[0]}")
    status = await ed.call("get_script_status")
    ed.check_eq(status["lua"]["state"], "error", f"the Lua status: {status['lua']}")
    ed.check(any(f.get("line") == 3 for f in status["lua"]["findings"]), f"findings carry the line: {status['lua']}")
    await check_increment(ed, 10)
    console = await ed.call("read_console", limit=200, types=["error"])
    located = [e for e in console["entries"] if any(l["file"].endswith("Counter.lua") and l["line"] == 3 for l in e.get("locations", []))]
    ed.check(located, "the Console error has its location (path:line)")

    await ed.call("write_file", path=s["path"], content=COUNTER.format(add=10, extra=ON_RELOAD))
    r = await ed.call("reload_scripts", paths=[s["path"]], language="lua")
    ed.check([x for x in r["reloaded"] if x["path"].endswith("Counter.lua")], f"fixed: reloaded {r}")
    status = await ed.call("get_script_status")
    ed.check_eq(status["lua"]["state"], "ok", "the Lua status is ok again")
    await ed.call("play", action="stop")


async def test_external_save_reloads_within_the_budget(ed: Editor):
    """Another program saves the file: the watcher delivers it, the game runs the new code
    within 300 ms of the save ([Script Reload] ... ms after the save)."""
    s = await start(ed)
    cursor = (await ed.call("read_console", limit=1))["next_cursor"]
    path = ed.project / s["path"]
    temp = path.with_name(path.name + ".tmp")
    temp.write_text(COUNTER.format(add=10, extra=""))
    os.replace(temp, path)
    log = await ed.call("wait_for_log", since=cursor, contains="[Script Reload] Reloaded Counter.lua")
    timings = [float(m.group(1)) for e in log.get("entries", [])
               if (m := re.search(r"([0-9.]+) ms after the save", e["message"]))]
    ed.check(timings, f"the watcher reloaded the script: {log}")
    over = over_budget("save to new code", {"Counter.lua": timings[0]}, 300, unit="ms")
    ed.check(not over, f"over budget: {over}")
    await check_increment(ed, 10)
    await ed.call("play", action="stop")


async def test_reload_after_stopping_play_defers(ed: Editor):
    s = await start(ed, policy="after_stop")
    path = ed.project / s["path"]
    # content no earlier call wrote, after the last call's write window (a file stamped while a
    # writing tool ran is that tool's, not an external change)
    await ed.call("get_play_state")
    path.write_text(COUNTER.format(add=7, extra="-- edited while playing\n"))
    deferred = None
    seen = []
    for _ in range(120):
        r = await ed.call_raw("get_play_state")
        changes = (r.structured or {}).get("external_changes") or {}
        if changes:
            seen.append(changes)
            ed.check("script_reload" not in changes, f"no reload during Play: {changes}")
            deferred = deferred or changes.get("deferred")
            if deferred:
                break
    if not deferred:
        synced = await ed.call_raw("sync_files", {"paths": [s["path"]], "full": False})
        status = await ed.call_raw("editor_status")
        ed.fail(f"external_changes.deferred says the script waits for Play to stop: seen {seen}; sync_files "
                f"{synced.text[:600]} {synced.structured}; file_watcher {(status.structured or {}).get('file_watcher')}; "
                f"settings {(await ed.call('get_script_status'))['settings']}")
    await check_increment(ed, 1)
    await ed.call("play", action="stop")
    await ed.call("set_script_settings", changes_while_playing="reload")


async def edit_lua(ed: Editor, code: str) -> list:
    return (await ed.call("eval_lua", code=code, allow_edit_mode=True))["values"]


async def test_a_scene_loaded_after_a_reload_runs_the_new_code(ed: Editor):
    """#564: Later.lua's scene is unloaded, so no instance runs it when it is saved; loading that
    scene again in the same Play runs the saved code, not the chunk compiled before."""
    s = await setup(ed)
    if "later" not in s:
        made = await ed.call("create_scene", name="Later", type="3D", path="scenes/Later")
        s["later"] = made["scene"]["id"]
        ent = await ed.call("create_entity", scene=s["later"], type="empty", name="Later")
        made = await ed.call("create_script", kind="lua", name="Later", content=LATER.format(v=1),
                             scene=s["later"], entity=ent["entity_id"])
        s["later_path"] = made["path"]
        await ed.call("save_scene", scene=s["later"], path="scenes/Later.scene")
        await ed.call("save_project")
    await ed.call("set_script_settings", changes_while_playing="reload")
    await ed.call("write_file", path=s["later_path"], content=LATER.format(v=1))
    started = await ed.call("play", action="start", scene=s["later"])
    ed.check_eq(started["state"], "playing", "play starts")
    try:
        await ed.call("wait", frames=3)
        ed.check_eq(await lua(ed, "return laterVersion"), 1, "Later's first code runs")
        await ed.call("eval_lua", code="SceneManager.loadScene('Reload')")
        await ed.call("wait", frames=5)

        await ed.call("write_file", path=s["later_path"], content=LATER.format(v=2))
        r = await ed.call("reload_scripts", paths=[s["later_path"]], language="lua")
        ed.check(not [x for x in r["kept_old"] if x["path"].endswith("Later.lua")], f"Later.lua is not kept old: {r}")
        await ed.call("eval_lua", code="SceneManager.loadScene('Later')")
        await ed.call("wait", frames=5)
        ed.check_eq(await lua(ed, "return laterVersion"), 2, "the scene loaded after the save runs the saved code")
    finally:
        await ed.call("play", action="stop")


async def test_a_play_starts_without_the_globals_of_the_last_play(ed: Editor):
    """#528: what a Play set, changed or removed in the globals is put back at the next Play's
    start (it stays readable after Stop); what edit mode set is kept."""
    s = await setup(ed)
    await ed.call("play", action="stop")
    await edit_lua(ed, "editKept = 'edit'; editChanged = 'edit'; playMade = nil")
    await ed.call("play", action="start", scene=s["scene"])
    await ed.call("eval_lua", code="playMade = { 1 }; editChanged = 'play'; editKept = nil")
    await ed.call("play", action="stop")
    ed.check_eq(await edit_lua(ed, "return playMade ~= nil, editChanged, editKept == nil"), [True, "play", True],
                "after Stop the Play's globals are still readable")
    await edit_lua(ed, "editLater = 'after stop'")

    await ed.call("play", action="start", scene=s["scene"])
    seen = (await ed.call("eval_lua", code="return playMade == nil, editChanged, editKept, editLater"))["values"]
    ed.check_eq(seen, [True, "edit", "edit", "after stop"],
                "the next Play starts without the last Play's globals, with the edit-mode ones")
    await ed.call("play", action="stop")


async def test_play_stop_collects_the_lua_garbage(ed: Editor):
    """#512: Stop releases the Play's Lua garbage at once (a field of a script instance holding
    32 MB), instead of leaving it to the collector's work during the next Play."""
    s = await setup(ed)
    await ed.call("play", action="stop")
    base = (await edit_lua(ed, "collectgarbage('collect'); collectgarbage('collect'); return collectgarbage('count')"))[0]
    await ed.call("play", action="start", scene=s["scene"])
    await ed.call("wait", frames=3)
    await ed.call("eval_lua", code="local c = script('Counter', 'Counter', 'Reload'); local t = {}; "
                                   "for i = 1, 2000000 do t[i] = i end; c.ballast = t")
    grown = (await ed.call("eval_lua", code="return collectgarbage('count')"))["values"][0]
    ed.check(grown > base + 24 * 1024, f"the ballast is on the heap: {base:.0f} -> {grown:.0f} KiB")
    await ed.call("play", action="stop")
    after = (await edit_lua(ed, "return collectgarbage('count')"))[0]
    ed.check(after < base + 8 * 1024, f"Stop collected the Play's garbage: {base:.0f} KiB before Play, {after:.0f} KiB after Stop")


SAVER = """saverRuns = (saverRuns or 0) + 1
local SaveManager = {{ data = {{}} }}
function SaveManager.get() return SaveManager end
function SaveManager.version() return {v} end
function SaveManager:init() SaveManager.data.coins = 5; saverSelf = self end
return SaveManager
"""


async def test_shared_script_modules_make_require_the_attached_module(ed: Editor):
    """#565: off (the default) require() of an attached script's file is a copy of its own; with
    scripting.shared_script_modules on it is the attached instances' class, a hot reload runs the
    file once and patches it, and the next Play starts from the file again."""
    setting = "scripting.shared_script_modules"
    got = await ed.call("get_project_settings", keys=[setting])
    ed.check_eq(got["settings"][setting], False, "off in a new project")
    scene = (await ed.call("create_scene", name="Shared", type="3D", path="scenes/Shared"))["scene"]["id"]
    ent = await ed.call("create_entity", scene=scene, type="empty", name="Saver")
    made = await ed.call("create_script", kind="lua", name="SaveManager", content=SAVER.format(v=1), scene=scene,
                         entity=ent["entity_id"])
    module = made["path"][:-len(".lua")].replace("/", ".")
    await ed.call("save_scene", scene=scene, path="scenes/Shared.scene")
    other = (await ed.call("create_scene", name="SharedOther", type="3D", path="scenes/SharedOther"))["scene"]["id"]
    await ed.call("save_scene", scene=other, path="scenes/SharedOther.scene")
    probe = (f"local m = require('{module}'); local s = assert(saverSelf, 'no SaveManager instance'); "
             "return tostring(m.data.coins), rawequal(m.get, s.get), saverRuns, m.version()")

    await ed.call("play", action="start", scene=scene)
    try:
        await ed.call("wait", frames=2)
        ed.check_eq((await ed.call("eval_lua", code=probe))["values"], ["nil", False, 2, 1], "off: require runs the file again, a copy without the attached instance's data")
    finally:
        await ed.call("play", action="stop")

    await ed.call("set_project_settings", values={setting: True})
    await ed.call("play", action="start", scene=scene)
    try:
        await ed.call("wait", frames=2)
        ed.check_eq((await ed.call("eval_lua", code=probe))["values"], ["5", True, 1, 1],
                    "on: require returns the attached instance's class, the file ran once")
        await ed.call("write_file", path=made["path"], content=SAVER.format(v=2))
        await ed.call("reload_scripts", paths=[made["path"]], language="lua")
        ed.check_eq((await ed.call("eval_lua", code=probe))["values"], ["5", True, 2, 2],
                    "a reload runs the file once and patches the one module in place, its data kept")
        # no instance runs it now: the module kept for later scenes takes the new code too
        await ed.call("eval_lua", code="SceneManager.loadScene('SharedOther')")
        await ed.call("wait", **{"until": "SceneManager.currentSceneName == 'SharedOther'", "timeout_seconds": 30})
        await ed.call("write_file", path=made["path"], content=SAVER.format(v=3))
        await ed.call("reload_scripts", paths=[made["path"]], language="lua")
        await ed.call("eval_lua", code="saverSelf = nil; SceneManager.loadScene('Shared')")
        await ed.call("wait", **{"until": "SceneManager.currentSceneName == 'Shared'", "timeout_seconds": 30})
        await ed.call("wait", frames=2)
        ed.check_eq((await ed.call("eval_lua", code=probe))["values"], ["5", True, 3, 3],
                    "a scene loaded after the reload: its instance takes the patched module")
    finally:
        await ed.call("play", action="stop")

    await ed.call("play", action="start", scene=scene)
    try:
        await ed.call("wait", frames=2)
        ed.check_eq((await ed.call("eval_lua", code="return saverRuns, " + f"require('{module}').version()"))["values"], [1, 3],
                    "the next Play makes the module again from the file")
    finally:
        await ed.call("play", action="stop")
        await ed.call("set_project_settings", values={setting: False})
