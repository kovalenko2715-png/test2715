"""Levels and Level Worlds (docs/specs/S106-level-design.md R60-R63, R117, R125, §6.4; bindings in
engine/core/script/binding/LevelClassesLua.cpp). Made in Edit mode with GameObject > 2D Object > Level
World, Level and Object Layer (each one undo step, the Levels placed east of each other), then in Play
through eval_lua: every member of §6.4's Level World block (LevelWorld(scene, entity), addFocus,
removeFocus, levelAt, neighbours, levels, currentLevel, onLevelEntered, onLevelActivated,
onLevelDeactivated, layout, streaming, neighbourSteps, confineCamera; WorldLevel's rect, size, depth,
color, active, world, contains, cellRect, WorldLevel(scene)), streaming Neighbours following the focus,
and Stop handing back every Level as authored with no Play Mode Change.
"""

from __future__ import annotations

from harness import Editor

CI = True
EDITOR = {"create": True, "name": "LevelWorldLua"}
TIMEOUT = 300

HEAD = ("local world = LevelWorld(scene, scene:findEntity('Level World'))\n"
        "local player = scene:findEntity('Player')\n"
        "local function named(n) return WorldLevel(scene, scene:findEntity(n)) end\n")

S: dict = {}


async def selection(ed: Editor, sid: int) -> int:
    got = await ed.call("get_selection", scene=sid)
    ed.check(len(got["entities"]) == 1, f"one GameObject selected: {got}")
    return got["entities"][0]["id"]


async def setup(ed: Editor) -> int:
    if S.get("ed") is ed:
        return S["scene"]
    S.clear()
    S["ed"] = ed
    made = await ed.call("create_scene", name="Levels", type="2D", path="scenes/Levels")
    sid = made["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    await ed.call("create_entity", scene=sid, type="camera", name="Main Camera")
    await ed.call("set_main_camera", scene=sid, entity="Main Camera")
    await ed.call("set_properties", scene=sid, entity="Main Camera", values={"transform": {"position": [100, 90, 10]}})

    # GameObject > 2D Object > Level World: the World and its first Level, one undo step
    await ed.call("run_command", id="gameobject.create.2DObject.levelWorld")
    world = await selection(ed, sid)
    got = await ed.call("get_entity", scene=sid, entity=world)
    ed.check("levelworld" in got["components"], f"a Level World was made: {list(got['components'])}")
    await ed.call("undo", scene=sid)
    ed.check((await ed.call("find_entities", scene=sid, name="Level 1")).get("entities") in ([], None),
             "one undo takes the World and its Level away")
    await ed.call("redo", scene=sid)

    # GameObject > 2D Object > Level with the World selected: Levels 2 to 4, each east of the last
    for _ in range(3):
        await ed.call("select_entities", scene=sid, entities=["Level World"])
        await ed.call("run_command", id="gameobject.create.2DObject.level")
    level4 = await ed.call("get_entity", scene=sid, entity="Level 4", components=["transform", "level"])
    ed.check_eq(level4["components"]["transform"]["position"][:2], [960, 0], "Level 4 beside Level 3")

    # GameObject > 2D Object > Object Layer with Level 1 selected: no Grid there, so a new Grid holds it
    await ed.call("select_entities", scene=sid, entities=["Level 1"])
    await ed.call("run_command", id="gameobject.create.2DObject.objectLayer")
    objects = await selection(ed, sid)
    got = await ed.call("get_entity", scene=sid, entity=objects)
    ed.check("objectlayer" in got["components"], f"an Object Layer was made: {list(got['components'])}")

    await ed.call("set_properties", scene=sid, entity="Level World", values={"levelworld": {"streaming": "neighbours", "neighbourSteps": 1}})
    await ed.call("create_entity", scene=sid, type="empty", name="Player")
    await ed.call("set_properties", scene=sid, entity="Player", values={"transform": {"position": [100, 90, 0]}})
    await ed.call("save_scene", scene=sid)
    S["scene"] = sid
    return sid


async def lua(ed: Editor, code: str) -> list:
    return (await ed.call("eval_lua", code=HEAD + code))["values"][0]


def active_set(states: list) -> str:
    return "".join(str(i + 1) if on else "." for i, on in enumerate(states))


async def actives(ed: Editor) -> str:
    return active_set(await lua(ed, "local out = {} for _, l in ipairs(world.levels) do out[#out + 1] = l.active end return out"))


async def test_level_world_lua(ed: Editor):
    sid = await setup(ed)
    started = await ed.call("play", action="start", scene=sid)
    ed.check_eq(started["state"], "playing", "the scene plays")
    try:
        await ed.call("wait", frames=3)
        ed.check_eq(await actives(ed), "12..", "the main camera is the default focus: its Level and the next stay active")

        shape = await lua(ed, """
local l2 = named('Level 2')
local r = l2.rect
local names = {}
for _, l in ipairs(world.levels) do names[#names + 1] = l.name end
local at = world:levelAt(Vector3(700, 10, 0))
local none = world:levelAt(Vector3(700, 500, 0))
local deep = world:levelAt(Vector3(700, 10, 0), 1)
local seen = {}
for _, nb in ipairs(world:neighbours(l2)) do seen[#seen + 1] = string.format('%s %s %g %g', nb.level.name, nb.side, nb.from, nb.to) end
local grid = scene:findEntity('Grid')
local cells = named('Level 1'):cellRect(GameObject(scene, grid))
return {names, r.x, r.y, r.width, r.height, l2.size.x, l2.size.y, l2.depth, l2.color.w, l2.world.name,
        l2:contains(Vector3(330, 10, 0)), l2:contains(Vector3(10, 10, 0)), at and at.name or 'nil', none == nil, deep == nil, seen,
        cells.x, cells.y, cells.width, cells.height,
        world.layout == LevelLayout.FREE, world.streaming == LevelStreaming.NEIGHBOURS, world.neighbourSteps, world.confineCamera,
        world.cellSize.x, world.spacing}
""")
        (names, rx, ry, rw, rh, sx, sy, depth, alpha, world_name, inside, outside, at, none, deep, seen,
         cx, cy, cw, ch, free, neighbours, steps, confine, cell_x, spacing) = shape
        ed.check_eq(names, ["Level 1", "Level 2", "Level 3", "Level 4"], "world.levels in sibling order")
        ed.check_eq([rx, ry, rw, rh], [320, 0, 320, 180], "level.rect in world units")
        ed.check((sx, sy, depth, alpha, world_name) == (320, 180, 0, 1, "Level World"), f"size, depth, color, world: {shape}")
        ed.check(inside and not outside, f"contains: {shape}")
        ed.check((at, none, deep) == ("Level 3", True, True), f"levelAt with and without depth: {shape}")
        ed.check_eq(sorted(seen), ["Level 1 w 0 180", "Level 3 e 0 180"], "neighbours with sides and spans")
        ed.check_eq([cx, cy, cw, ch], [0, 0, 20, 11], "cellRect: the 16-unit cells whose centres Level 1 holds")
        ed.check((free, neighbours, steps, confine, cell_x, spacing) == (True, True, 1, False, 320, 0), f"the World's settings: {shape}")

        # the events, and a focus a script adds: the player walks into Level 3
        await lua(ed, """
_G.levelLog = {}
world.onLevelEntered = function(level, previous) table.insert(levelLog, 'entered ' .. level.name .. ' from ' .. (previous and previous.name or 'nil')) end
world.onLevelActivated = function(level) table.insert(levelLog, 'activated ' .. level.name) end
world.onLevelDeactivated = function(level) table.insert(levelLog, 'deactivated ' .. level.name) end
world:addFocus(GameObject(scene, player))
GameObject(scene, player).position = Vector3(700, 90, 0)
return {}
""")
        await ed.call("wait", frames=3)
        log = await lua(ed, "local out = levelLog _G.levelLog = {} return {out, world.currentLevel.name}")
        ed.check_eq(log[0], ["activated Level 3", "activated Level 4", "deactivated Level 1", "entered Level 3 from Level 1"],
                    "onLevelActivated, onLevelDeactivated, onLevelEntered, once each")
        ed.check_eq(log[1], "Level 3", "world.currentLevel")
        ed.check_eq(await actives(ed), ".234", "Level 3 and its neighbours")

        await ed.call("wait", frames=5)
        quiet = await lua(ed, "local out = levelLog _G.levelLog = {} return out")
        ed.check(quiet in ([], {}), f"standing still raises nothing: {quiet}")

        # the focus taken off: the main camera again (in Level 1)
        await lua(ed, "world:removeFocus(player) return {}")
        await ed.call("wait", frames=3)
        log = await lua(ed, "local out = levelLog _G.levelLog = {} return out")
        ed.check_eq(log, ["activated Level 1", "deactivated Level 3", "deactivated Level 4", "entered Level 1 from Level 3"],
                    "removeFocus with an entity number")
        ed.check_eq(await actives(ed), "12..", "back around the camera")

        errors = await lua(ed, """
local ok, message = pcall(function() world:addFocus('nope') end)
local made = WorldLevel(scene)
return {ok, tostring(message), made.size.x, made.depth, made.rect.width}
""")
        ed.check(not errors[0] and "takes a GameObject" in errors[1], f"addFocus refuses what is no GameObject: {errors}")
        ed.check_eq(errors[2:], [320, 0, 320], "WorldLevel(scene) makes a GameObject with a Level")
    finally:
        await ed.call("play", action="stop")

    for name in ("Level 1", "Level 2", "Level 3", "Level 4"):
        got = await ed.call("get_entity", scene=sid, entity=name)
        ed.check(got.get("active", True) is True, f"{name} is active again after Stop, as authored: {got.get('active')}")
    # R60: activations are runtime state, never a Play Mode Change (no review waits, or none of a Level)
    changes = await ed.call_raw("get_play_changes", {"scene": sid})
    if changes.is_error:
        ed.check(changes.text.startswith("No play-mode changes are waiting for scene "), changes.text)
    rows = [row for row in changes.structured["rows"] if (row["game_object"] or {}).get("name", "").startswith("Level")]
    ed.check_eq(rows, [], "streaming lists no Play Mode Change")
