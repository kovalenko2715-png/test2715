"""The grid tilemap Lua API (docs/specs/S50-grid-tilemap.md R80, R29, §6.4, AC12; bindings in
engine/core/script/binding/TilemapClassesLua.cpp), in Play through eval_lua: Grid and TilemapLayer,
cells with TileFlip flags, fill, erase, clear, world <-> cell on a rotated and scaled Grid, getCellAt,
terrain painting and refresh with the error of an unknown terrain, usedRect, cellCount, Tileset lookups
and properties, the Grid's cellSize and layout, and 1,000 setCells in one frame.

The rebuild counter of R29 (TilemapSystem::getRebuiltChunks, TilemapLayerState::rebuilt) has no Lua or
MCP reader, so the batch's test checks what a script sees: every cell, and the chunks they fill.

Values layers and Rule layers (docs/specs/S106-level-design.md AC8: R9, R33, R88, R91, R125, §6.4), set
up through the generic component tools (no tilemap op exists for them yet): with Runtime Rules off a
value write in Play logs one warning and solves nothing; with it on setValue re-tiles the neighbourhood
and the collider follows at the next fixed step, 100 writes in a frame are one solve (the layer's Rule
Solves count), optional groups and refreshRules work, tile writes on the Values layer are refused; a
scene without Rule layers shows no TileRules.Solve scope in the CPU profiler while one with them does.
"""

from __future__ import annotations

import json

import pngdiff
from harness import Editor

CI = True
EDITOR = {"create": True, "name": "TilemapLua"}
TIMEOUT = 300

TILES_PNG = "assets/art/lua_tiles.png"
TILESET = "assets/art/lua_tiles.tileset"
HEAD = "local grid = Grid(scene, scene:findEntity('Map'))\nlocal layer = TilemapLayer(scene, scene:findEntity('Tilemap'))\nlocal ts = layer.tileset\n"

S: dict = {}


async def setup(ed: Editor) -> int:
    if S.get("ed") is ed:
        return S["scene"]
    S.clear()
    S["ed"] = ed
    data = bytearray()
    for y in range(64):
        for x in range(64):
            data.extend([(x // 16) * 60, (y // 16) * 60, 100, 255])
    path = ed.project / TILES_PNG
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pngdiff.encode(64, 64, bytes(data)))
    await ed.call("edit_tileset", path=TILESET, output=True, sources=[{"texture": TILES_PNG, "tile_size": [16, 16], "skip_empty": False}],
                  property_schema=[{"name": "damage", "type": "int", "default": 0}],
                  terrain_sets=[{"name": "Shore", "mode": "sides", "terrains": [{"name": "Water", "color": "#3a6fd8"}], "template": "sides_16", "origin": 0}],
                  tiles=[{"id": 15, "name": "lava", "properties": {"damage": 3}}, {"id": 1, "name": "stone"}])
    made = await ed.call("create_scene", name="TilemapLua", type="2D", path="scenes/TilemapLua")
    sid = made["scene"]["id"]
    await ed.call("create_entity", scene=sid, type="camera", name="Main Camera")
    await ed.call("set_main_camera", scene=sid, entity="Main Camera")
    await ed.call("edit_tilemap", scene=sid, create={"name": "Map", "position": [100, 50, 0]}, tileset=TILESET, cell_size=[16, 16])
    await ed.call("set_properties", scene=sid, entity="Map", values={"transform": {"rotation": {"euler": [0, 0, 90]}, "scale": [2, 2, 1]}})
    await ed.call("save_scene", scene=sid)
    S["scene"] = sid
    return sid


async def lua(ed: Editor, code: str) -> list:
    return (await ed.call("eval_lua", code=HEAD + code))["values"][0]


async def test_lua_api(ed: Editor):
    sid = await setup(ed)
    started = await ed.call("play", action="start", scene=sid)
    ed.check_eq(started["state"], "playing", "the scene plays")
    try:
        cells = await lua(ed, """
local lava, stone = ts:findTile('lava'), ts:findTile('stone')
layer:setCell(4, -2, lava)
layer:setCell(5, -2, lava, TileFlip.X | TileFlip.TRANSPOSE)
local id4, flags4 = layer:getCell(4, -2)
local id5, flags5 = layer:getCell(5, -2)
layer:fill(0, 0, 9, 3, stone)
local filled = layer.cellCount
layer:eraseCell(4, -2)
local erased = layer:getCell(4, -2)
local r = layer.usedRect
local used = {r.x, r.y, r.width, r.height}
layer:clear()
return {lava, stone, id4, flags4, id5, flags5 == (TileFlip.X | TileFlip.TRANSPOSE), filled, erased, used, layer.cellCount,
        ts:findTile('nope'), ts:getProperty(lava, 'damage'), (ts:getProperty(stone, 'damage') or -99), ts:getTileName(lava),
        grid.cellSize.x, grid.cellSize.y, grid.layout == TileGridLayout.RECTANGLE, ts.tileCount}
""")
        lava, stone, id4, flags4, id5, flipped, filled, erased, used, after_clear, nope, damage, stone_damage, name, cw, ch, rect, count = cells
        ed.check(lava == 15 and stone == 1, f"findTile by name: {cells}")
        ed.check(id4 == lava and flags4 == 0 and id5 == lava and flipped, f"setCell/getCell with TileFlip flags: {cells}")
        ed.check_eq(filled, 42, "fill 10 x 4 plus the two cells")
        ed.check_eq(erased, -1, "eraseCell empties the cell")
        ed.check_eq(used, [0, -2, 10, 6], "usedRect in cells (x, y, width, height)")
        ed.check_eq(after_clear, 0, "clear empties the layer")
        ed.check_eq(nope, -1, "findTile of an unknown name")
        ed.check(damage == 3 and stone_damage == 0, f"getProperty: the tile's value and the schema default: {cells}")
        ed.check_eq(name, "lava", "getTileName")
        ed.check(cw == 16 and ch == 16 and rect, f"grid.cellSize and grid.layout: {cells}")
        ed.check_eq(count, 16, "tileCount")

        space = await lua(ed, """
local a = grid:cellToWorld(1, 0)
local b = grid:cellToWorld(2, 1)
local center = Vector3((a.x + b.x) / 2, (a.y + b.y) / 2, 0)
local gx, gy = grid:worldToCell(center)
local lx, ly = layer:worldToCell(center)
local p = layer:cellToWorld(1, 0)
layer:setCell(1, 0, ts:findTile('lava'))
local tile, cx, cy = layer:getCellAt(center)
local none = layer:getCellAt(Vector3(center.x + 200, center.y + 200, 0))
return {a.x, a.y, p.x, p.y, gx, gy, lx, ly, tile, cx, cy, none}
""")
        ax, ay, px, py, gx, gy, lx, ly, tile, cx, cy, none = space
        # rotated 90 degrees and scaled 2: cell (1, 0)'s anchor is 32 units from the Grid, across its x axis
        ed.check(abs(ax - 100) < 1e-3 and abs(abs(ay - 50) - 32) < 1e-3, f"cellToWorld on a rotated, scaled Grid: {space}")
        ed.check(abs(px - ax) < 1e-3 and abs(py - ay) < 1e-3, "the layer's cellToWorld is its Grid's")
        ed.check((gx, gy, lx, ly) == (1, 0, 1, 0), f"worldToCell inverts it: {space}")
        ed.check((tile, cx, cy) == (15, 1, 0), f"getCellAt: {space}")
        ed.check_eq(none, -1, "getCellAt on an empty cell")

        terrain = await lua(ed, """
local water = ts:findTerrain('Water')
layer:fillTerrain(10, 10, 14, 14, 'Water')
layer:setTerrain(20, 20, 'Water')
layer:refreshAutotile(10, 10, 20, 20)
local inner = layer:getCell(12, 12)
local ok, message = pcall(function() layer:setTerrain(1, 1, 'Lava') end)
return {water, layer:getTerrain(12, 12), layer:getTerrain(20, 20), layer:getTerrain(30, 30), inner, ok, tostring(message), ts.terrainCount, ts:getTerrainName(water)}
""")
        water, t12, t20, t30, inner, ok, message, terrains, terrain_name = terrain
        ed.check(water >= 0 and t12 == water and t20 == water, f"fillTerrain, setTerrain and getTerrain: {terrain}")
        ed.check_eq(t30, -1, "getTerrain of a cell without terrain")
        ed.check(inner >= 0, f"the terrain chose a tile: {terrain}")
        ed.check(not ok and 'unknown terrain "Lava"' in message, f"an unknown terrain is an error naming it: {terrain}")
        ed.check(terrains == 1 and terrain_name == "Water", f"terrainCount and getTerrainName: {terrain}")

        batch = await lua(ed, """
layer:clear()
for y = 0, 24 do
    for x = 0, 39 do
        layer:setCell(x, y, 1)
    end
end
return {layer.cellCount, layer.chunkCount}
""")
        ed.check_eq(batch, [1000, 2], "1,000 setCells in one frame: every cell, in the two 32 x 32 chunks they touch")
        await ed.call("wait", frames=3)
        later = await lua(ed, "return {layer.cellCount, layer.chunkCount}")
        ed.check_eq(later, [1000, 2], "the frame after keeps them")
    finally:
        await ed.call("play", action="stop")



RULES = "assets/art/lua_values.tilerules"
VALUES_HEAD = ("local values = TilemapLayer(scene, scene:findEntity('Logic'))\n"
               "local walls = TilemapLayer(scene, scene:findEntity('Walls'))\n")


async def rule_layers(ed: Editor, runtime_rules: bool) -> int:
    """the S50 scene plus a Values layer 'Logic' (Solid, Water) with a Values collider and a Rule
    layer 'Walls' under the Map Grid; Runtime Rules as asked"""
    sid = await setup(ed)
    if "rules" not in S:
        document = {
            "version": 1, "name": "LuaValues", "next_value": 3, "next_id": 3,
            "values": [{"value": 1, "name": "Solid", "color": "#8a6a3f", "collision": "solid"},
                       {"value": 2, "name": "Water", "color": "#3a6fd8", "collision": "sensor", "nav_area": 2}],
            "layers": [{"name": "Walls", "groups": [
                {"name": "Plants", "optional": True, "rules": [
                    {"id": 2, "salt": 777, "pattern": [". _ .", ". Solid .", ". . ."], "stop": False, "tiles": [3], "alpha": 0.5}]},
                {"name": "Ground", "rules": [
                    {"id": 0, "salt": 12345, "pattern": [". _ .", ". Solid .", ". . ."], "tiles": [1]},
                    {"id": 1, "salt": 54321, "pattern": ["Solid"], "tiles": [2]}]}]}]}
        path = ed.project / RULES
        path.write_text(json.dumps(document, indent=1), encoding="utf-8")
        await ed.call("create_entity", scene=sid, type="empty", name="Logic", parent="Map", select=False,
                      components=["tilemaplayer", "rigidbody2d", "tilemapcollider2d"],
                      values={"tilemaplayer": {"tileRules": RULES, "chunkSize": 8}, "rigidbody2d": {"type": "static"},
                              "tilemapcollider2d": {"source": "values"}})
        await ed.call("create_entity", scene=sid, type="empty", name="Walls", parent="Map", select=False, components=["tilemaplayer"],
                      values={"tilemaplayer": {"tileset": TILESET, "tileRules": RULES, "ruleLayer": "Walls",
                                               "valueSource": "Logic", "chunkSize": 8}})
        S["rules"] = True
    await ed.call("set_properties", scene=sid, entity="Logic", values={"tilemaplayer": {"runtimeRules": runtime_rules}})
    await ed.call("save_scene", scene=sid)
    return sid


async def layer_counts(ed: Editor, sid: int) -> dict:
    walls = (await ed.call("get_entity", scene=sid, entity="Walls", components=["tilemaplayer"]))["components"]["tilemaplayer"]
    logic = (await ed.call("get_entity", scene=sid, entity="Logic", components=["tilemapcollider2d"]))["components"]["tilemapcollider2d"]
    return {"solves": walls["ruleSolves"], "generated": walls["generatedTiles"],
            "shapes": logic["generatedChains"] + logic["generatedPolygons"]}


async def values_lua(ed: Editor, code: str) -> list:
    return (await ed.call("eval_lua", code=VALUES_HEAD + code))["values"][0]


async def test_values_without_runtime_rules(ed: Editor):
    sid = await rule_layers(ed, False)
    await ed.call("play", action="start", scene=sid)
    try:
        await ed.call("wait", frames=3)
        before = await layer_counts(ed, sid)
        ed.check_eq(before["generated"], 0, f"no values yet, no generated tiles: {before}")
        await ed.call("clear_console")
        got = await values_lua(ed, """
values:setValue(3, 0, 'Solid')
values:setValue(4, 0, 1)
return {values:getValue(3, 0), values:getValue(4, 0), #walls:getGeneratedTiles(3, 0)}
""")
        await ed.call("wait", frames=3)
        after = await layer_counts(ed, sid)
        more = await values_lua(ed, "values:fillValue(0, 3, 9, 3, 'Solid')\nreturn #walls:getGeneratedTiles(5, 3)")
        await ed.call("wait", frames=3)
        later = await layer_counts(ed, sid)
        warned = await ed.call("read_console", contains="Runtime Rules")
        ed.check_eq(got, [1, 1, 0], "values written by name and number; nothing generated")
        ed.check_eq(more, 0, "R9: nothing generated for later writes either")
        ed.check_eq(later["solves"], after["solves"], f"R9: Runtime Rules off, value writes solve nothing: {after} -> {later}")
        ed.check_eq(later["generated"], 0, "R9: the art keeps its tiles")
        ed.check_eq(len(warned["entries"]), 1, f"R9: one warning naming the checkbox: {warned['entries']}")
        ed.check(after["shapes"] > 0, f"R9: the collider follows the values even so: {after}")
        refused = await values_lua(ed, """
local ok, message = pcall(function() walls:refreshRules() end)
return {ok, tostring(message)}
""")
        ed.check(not refused[0] and "Runtime Rules" in refused[1], f"refreshRules needs Runtime Rules in a game: {refused}")
    finally:
        await ed.call("play", action="stop")


async def test_values_with_runtime_rules(ed: Editor):
    sid = await rule_layers(ed, True)
    await ed.call("play", action="start", scene=sid)
    try:
        await ed.call("wait", frames=3)
        table = await values_lua(ed, """
local names = {}
for _, v in ipairs(values.valueTable) do names[#names + 1] = v.name .. ':' .. v.collision end
return {names, values:findValue('Water'), values:getValueName(1), values.valueTable[2].navArea}
""")
        ed.check_eq(table, [["Solid:solid", "Water:sensor"], 2, "Solid", 2], "R5: the value table, names and numbers")
        start = await layer_counts(ed, sid)
        floor = await values_lua(ed, "values:fillValue(0, 0, 9, 0, 'Solid')\nreturn values:getValue(5, 0)")
        ed.check_eq(floor, 1, "fillValue")
        await ed.call("wait", frames=2)
        tiled = await values_lua(ed, """
local top = walls:getGeneratedTiles(5, 0)
values:setValue(5, 1, 'Solid')
return {#top, top[1] and top[1].tile or -1, top[1] and top[1].alpha or -1}
""")
        await ed.call("wait", frames=2)
        covered = await values_lua(ed, "local t = walls:getGeneratedTiles(5, 0)\nreturn {#t, t[1] and t[1].tile or -1}")
        counts = await layer_counts(ed, sid)
        ed.check_eq(tiled, [1, 1, 1], "R33: the floor re-tiled in Play (the edge tile, alpha 1)")
        ed.check_eq(covered, [1, 2], "R23: a value above re-tiles its neighbourhood (the filled tile)")
        ed.check(counts["solves"] == start["solves"] + 2, f"one solve per frame that wrote: {start} -> {counts}")
        ed.check(counts["shapes"] > start["shapes"], f"the collider followed at the next fixed step: {start} -> {counts}")

        batch = await values_lua(ed, """
for i = 0, 99 do values:setValue(20 + i % 20, 4 + i // 20, 'Solid') end
return values:getValue(39, 8)
""")
        ed.check_eq(batch, 1, "100 writes")
        await ed.call("wait", frames=3)
        after = await layer_counts(ed, sid)
        ed.check_eq(after["solves"], counts["solves"] + 1, f"R88: 100 writes in one frame are one solve: {counts} -> {after}")

        plants = await values_lua(ed, """
walls:setRuleGroupEnabled('Plants', true)
local ok, message = pcall(function() walls:setRuleGroupEnabled('Nope', true) end)
return {tostring(message)}
""")
        await ed.call("wait", frames=2)
        stacked = await values_lua(ed, "local t = walls:getGeneratedTiles(2, 0)\nreturn {#t, t[1] and t[1].tile, t[2] and t[2].tile, "
                                       "t[2] and t[1].order < t[2].order, t[1] and math.floor(t[1].alpha * 100 + 0.5)}")
        ed.check("unknown_group" in plants[0], f"an unknown group is named: {plants}")
        # (half alpha: an opaque cell-sized tile would end the cell, R22)
        ed.check_eq(stacked, [2, 3, 1, True, 50], "R24: the optional group's tile on top of the edge tile, at its alpha")
        errors = await values_lua(ed, """
local a, ma = pcall(function() values:setCell(0, 0, 1) end)
local b, mb = pcall(function() values:setValue(0, 0, 'Lava') end)
local c, mc = pcall(function() values:fillTerrain(0, 0, 1, 1, 0) end)
return {tostring(ma), tostring(mb), tostring(mc)}
""")
        ed.check("values_layer" in errors[0], f"R2: setCell on a Values layer: {errors[0]}")
        ed.check("unknown_value" in errors[1] and "Solid, Water" in errors[1], f"an unknown value name lists the values: {errors[1]}")
        ed.check("values_layer" in errors[2], f"R2: a terrain write on a Values layer: {errors[2]}")

        # R91 (positive control): a value written every frame solves every frame, under its own scope.
        # Each write changes its cell (a cell rewritten with its own value solves nothing), past the
        # first round of the 10 cells too: the capture below starts after it.
        await ed.call("eval_lua", code=VALUES_HEAD + """
local n = 0
local function tick() n = n + 1; values:setValue(50 + n % 10, 0, (n // 10) % 2 + 1); Timer.nextFrame(tick) end
Timer.nextFrame(tick)
return true""")
        await ed.call("wait", frames=12)
        r = await ed.call("capture_profile", frames=10, gpu=False)
        tree = await ed.call("get_cpu_profile", capture_id=r["capture_id"], frame="median", filter="TileRules", view="flat")
        ed.check(any(row["name"] == "TileRules.Solve" for row in tree["rows"]), f"the solve shows in the profiler: {tree['rows']}")
    finally:
        await ed.call("play", action="stop")


async def test_no_rule_layers_no_solver_time(ed: Editor):
    """R91: a scene whose layers have no Tile Rules runs no solver code, even with a tile written every frame"""
    await setup(ed)
    made = await ed.call("create_scene", name="PlainTiles", type="2D", path="scenes/PlainTiles")
    plain = made["scene"]["id"]
    await ed.call("create_entity", scene=plain, type="camera", name="Main Camera")
    await ed.call("set_main_camera", scene=plain, entity="Main Camera")
    await ed.call("edit_tilemap", scene=plain, create={"name": "Plain"}, tileset=TILESET, cell_size=[16, 16])
    await ed.call("save_scene", scene=plain)
    await ed.call("play", action="start", scene=plain)
    try:
        await ed.call("eval_lua", code="""
local layer = TilemapLayer(scene, scene:findEntity('Tilemap'))
local n = 0
local function tick() n = n + 1; layer:setCell(n % 30, 0, (n // 30) % 2 + 1); Timer.nextFrame(tick) end
Timer.nextFrame(tick)
return true""")
        r = await ed.call("capture_profile", frames=10, gpu=False)
        for frame in ("median", "worst"):
            tree = await ed.call("get_cpu_profile", capture_id=r["capture_id"], frame=frame, filter="TileRules", view="flat")
            ed.check_eq([row["name"] for row in tree["rows"]], [], f"no TileRules scope in the {frame} frame")
        profile = await ed.call("get_cpu_profile", capture_id=r["capture_id"], frame="median", max_rows=1, view="flat")
        ed.check(profile["rows"], "the capture has CPU scopes before filtering")
        written = await ed.call("eval_lua", code="return TilemapLayer(scene, scene:findEntity('Tilemap')).cellCount")
        ed.check(written["values"][0] > 0, "the plain layer received tile writes during Play")
    finally:
        await ed.call("play", action="stop")
