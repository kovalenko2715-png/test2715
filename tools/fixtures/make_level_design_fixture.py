#!/usr/bin/env python3
# (c) JasperDev and contributors
# SPDX-License-Identifier: MIT
"""Writes tools/fixtures/level-design (docs/specs/S106-level-design.md AC28: R84, R85, R133, R135,
R136, R138, R140), the smoke test's level design project: an editor-made project (driven over MCP,
tools/mcp/harness.py) whose start scene holds a Level World "World" with two Levels side by side:

- Level "A": the Grid "Cave" made from a .tilerules (assets/tiles/world.tilerules: values Solid
  (collides) and Water (a sensor); rule layers "Walls", block_3x3, and "Decor", a half-transparent
  tile on top of each surface, both over assets/tiles/world.tileset): its Values layer "Values"
  with a Tilemap Collider 2D of source Values, the Rule layers "Walls" and "Decor", and an Object
  Layer "Objects" holding two instances of prefabs/Crate.prefab (a dynamic box, no art) that fall
  onto the floor;
- Level "B": the Grid "Ruins", a plain tile layer with painted cells and baked tiles
  (stacked, offset and translucent entries, written into the scene as an import would: R135).

Runtime Rules is off, so a game ships no .tilerules: its Rule layers draw the entries the export
cooked and the Values collider is built from the cooked value table (R138). LevelProbe.lua (on
"Values") logs the value table and cooked tiles, then writes three values and logs whether the Walls
layer re-tiled there (only with Runtime Rules on, which tools/mcp/tests/test_tilemap_export.py turns on);
CrateCheck.lua logs that each crate rests on the Values collider. smoke-expect.txt lists those
lines; smoke-golden.json the image the game's own frame must match: the editor's Game view of the
start scene (record_game: no editor overlays). Every device tier keeps Render Scale 1: the tiles are
pixel art at their size.

    uv run --no-project --with-requirements tools/mcp/requirements.txt python tools/fixtures/make_level_design_fixture.py
    SMOKE_METHOD=compile SMOKE_PLAY=1 tools/smoke-test.sh tools/fixtures/level-design
    tools/smoke-test.sh tools/fixtures/level-design
"""

from __future__ import annotations

import asyncio
import base64
import json
import shutil
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "mcp"))

import pngdiff  # noqa: E402
from harness import Editor  # noqa: E402

WIDTH, HEIGHT = 640, 360
CELL = 16
SHEET = "assets/tiles/world.png"
TILESET = "assets/tiles/world.tileset"
RULES = "assets/tiles/world.tilerules"
CRATE = "prefabs/Crate.prefab"
SCENE = "scenes/Level.scene"
# the layer edit_tilemap's create makes under the Grid "Ruins"
RUINS_LAYER = "Tilemap"

# Level A's values, 20 x 12 cells, the top row first: a two-row floor, a platform, a floating block
# and a pool of Water (a sensor: no rule draws it)
VALUES = [
    "....................",
    "....................",
    ".............SSSSS..",
    ".............SSSSS..",
    "....................",
    "....................",
    "....SSSSS...........",
    "....SSSSS...........",
    "....................",
    "..............WWW...",
    "SSSSSSSSSSSSSSSSSSSS",
    "SSSSSSSSSSSSSSSSSSSS",
]
# the floor's top edge in world units (two rows of 16)
FLOOR_TOP = 2 * CELL

# Level B's baked entries (R135): (cell, tile, offset, alpha, order); several in one cell stack,
# order 0 on top
BAKED = [((2, 3), 13, (0, 4), 255, 0), ((3, 3), 13, (0, 4), 255, 0),
         ((6, 3), 14, (8, 0), 128, 0), ((6, 3), 15, (0, 0), 255, 1),
         ((10, 4), 12, (0, -6), 200, 0)]
CHUNK = 32

PROBE = """---@class LevelProbe : ScriptInstance
-- On the Values layer: the value table and a cooked tile, then a value write and whether the
-- Walls layer re-tiled there (it does only with Runtime Rules on)
local LevelProbe = { properties = {} }

function LevelProbe:init()
    self.values = TilemapLayer(self.scene, self.entity)
    self.walls = TilemapLayer(self.scene, self.scene:findEntity("Walls"))
    self.decor = TilemapLayer(self.scene, self.scene:findEntity("Decor"))
    self.frames = 0
    RegisterEngineEvent(self, "onUpdate")
end

function LevelProbe:onUpdate()
    self.frames = self.frames + 1
    if self.frames == 5 then
        local names = {}
        for _, v in ipairs(self.values.valueTable) do names[#names + 1] = v.name .. ":" .. v.collision end
        Log.print("[gate] level-design values: " .. table.concat(names, ","))
        Log.print("[gate] level-design cooked tiles: walls=" .. #self.walls:getGeneratedTiles(3, 1) ..
                  " decor=" .. #self.decor:getGeneratedTiles(5, 5))
        self.before = #self.walls:getGeneratedTiles(9, 2)
        self.values:fillValue(8, 2, 10, 2, "Solid")
    elseif self.frames == 8 then
        Log.print("[gate] level-design retile at (9,2): " .. self.before .. " -> " .. #self.walls:getGeneratedTiles(9, 2))
    end
end

return LevelProbe
"""

CRATE_CHECK = """---@class CrateCheck : ScriptInstance
-- On a crate: after 100 fixed steps it has fallen and rests on the Values collider's floor
local CrateCheck = { properties = { { name = "floorY", type = "float", default = 32 } } }

function CrateCheck:init()
    self.object = GameObject(self.scene, self.entity)
    self.startY = self.object.position.y
    self.steps = 0
    RegisterEngineEvent(self, "onFixedUpdate")
end

function CrateCheck:onFixedUpdate()
    self.steps = self.steps + 1
    if self.steps ~= 100 then return end
    local y = self.object.position.y
    if y < self.startY - 4 and y > self.floorY and y < self.floorY + 16 then
        Log.print("[gate] level-design crate rests on the values collider: " .. self.object.name)
    else
        Log.error(string.format("[gate] level-design crate %s at y=%.2f (start %.2f, floor %.2f): not resting on the floor",
                                self.object.name, y, self.startY, self.floorY))
    end
end

return CrateCheck
"""

EXPECT = """# tools/smoke-test.sh: lines the exported game logs (tools/fixtures/make_level_design_fixture.py)
[gate] level-design values: Solid:solid,Water:sensor
[gate] level-design cooked tiles: walls=1 decor=1
[gate] level-design retile at (9,2): 0 -> 0
[gate] level-design crate rests on the values collider: Crate A
[gate] level-design crate rests on the values collider: Crate B
"""


def sheet_png() -> bytes:
    """4 x 4 tiles of 16 px, each its own colour with a darker one-pixel border"""
    data = bytearray()
    for y in range(64):
        for x in range(64):
            tile = (y // 16) * 4 + x // 16
            r, g, b = 40 + (tile % 4) * 60, 50 + (tile // 4) * 50, 200 - tile * 10
            if x % 16 in (0, 15) or y % 16 in (0, 15):
                r, g, b = r // 2, g // 2, b // 2
            data.extend([r, g, b, 255])
    return pngdiff.encode(64, 64, bytes(data))


def varint(value: int) -> bytes:
    out = bytearray()
    while value >= 0x80:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    out.append(value)
    return bytes(out)


def zigzag(value: int) -> int:
    return ((value << 1) ^ (value >> 31)) & 0xFFFFFFFF


def baked_chunk() -> str:
    """chunk (0, 0) of BAKED in engine/core/tilemap/TileEntries.cpp's encodeChunk form"""
    entries = sorted(((cell[0] + cell[1] * CHUNK, order, tile, offset, alpha) for cell, tile, offset, alpha, order in BAKED))
    out = bytearray([1, CHUNK.bit_length() - 1])
    out += varint(len(entries))
    previous = 0
    for index, order, tile, (dx, dy), alpha in entries:
        out += varint(index - previous)
        previous = index
        out += varint(order)
        out += (tile + 1).to_bytes(4, "little")
        out += varint(zigzag(dx)) + varint(zigzag(dy))
        out.append(alpha)
    return base64.b64encode(bytes(out)).decode()


def write_baked(scene: Path, layer: str) -> None:
    """the bakedTiles map under the tilemaplayer of the entity named `layer` (R135)"""
    lines = scene.read_text().split("\n")
    named = [i for i, line in enumerate(lines) if line.strip() == f"name: {layer}"]
    assert len(named) == 1, f"one GameObject named {layer}: lines {named}"
    named = named[0]
    at = next(i for i in range(named, len(lines)) if lines[i].strip() == "tilemaplayer:")
    indent = " " * (len(lines[at]) - len(lines[at].lstrip()) + 2)
    lines[at + 1:at + 1] = [f"{indent}bakedTiles:", f'{indent}  "0,0": "{baked_chunk()}"']
    scene.write_text("\n".join(lines))


async def make_project(ed: Editor) -> None:
    await ed.call("tool_groups", enable=["tilemaps"])
    await ed.call("set_project_settings", values={
        "graphics.canvas_width": WIDTH, "graphics.canvas_height": HEIGHT,
        "player.window_width": WIDTH, "player.window_height": HEIGHT})
    # pixel art at its size: no tier renders it at a lower scale (Low's 0.5 and Medium's 0.85 blur
    # the one-pixel tile borders the golden compares; the editor's Game view applies no tier)
    await ed.call("set_project_settings", values={f"quality.device_tiers.{family}.{tier}": {"render_scale": 1}
                                                  for family in ("desktop", "mobile", "web") for tier in ("low", "medium")})
    (ed.project / SHEET).parent.mkdir(parents=True, exist_ok=True)
    (ed.project / SHEET).write_bytes(sheet_png())
    await ed.call("edit_tileset", path=TILESET, output=True, sources=[{"texture": SHEET, "tile_size": [CELL, CELL], "skip_empty": False}])
    await ed.call("edit_tile_rules", path=RULES, output=True,
                  values=[{"name": "Solid", "collision": "solid"}, {"name": "Water", "collision": "sensor"}],
                  layers=[{"name": "Walls", "tileset": TILESET}, {"name": "Decor", "tileset": TILESET}],
                  template={"layer": "Walls", "name": "block_3x3", "origin": [0, 0], "value": "Solid", "group": "Ground"})
    await ed.call("edit_tile_rules", path=RULES, output=True, groups=[{"layer": "Decor", "name": "Grass"}],
                  rules=[{"layer": "Decor", "group": "Grass", "pattern": [". _ .", ". Solid .", ". . ."], "tiles": [12], "alpha": 0.75}])

    sid = (await ed.call("create_scene", name="Level", type="2d", path="scenes/Level", in_build=True))["scene"]["id"]
    await ed.call("edit_build_scenes", action="set_start", scene=sid)
    await ed.call("create_entity", scene=sid, type="camera", name="Level Camera")
    await ed.call("set_main_camera", scene=sid, entity="Level Camera")

    # the crate: a dynamic box with its check, made a prefab and its scene source deleted
    crate = (await ed.call("create_entity", scene=sid, name="Crate", type="rigidbody2d"))["entity_id"]
    await ed.call("edit_colliders", scene=sid, entity=crate, body_type="dynamic", add=[{"shape": "box", "size": [12, 12], "fit": False}])
    await ed.call("create_script", scene=sid, kind="lua", name="CrateCheck", content=CRATE_CHECK, entity=crate)
    await ed.call("create_prefab", scene=sid, entity=crate, path=CRATE)
    await ed.call("delete_entities", scene=sid, entities=[crate])

    await ed.call("create_entity", scene=sid, type="empty", name="World", components=["levelworld"])
    size = [20 * CELL, 12 * CELL]
    await ed.call("edit_tilemap", scene=sid, entity="World", ops=[
        {"op": "add_level", "name": "A", "size": size, "at": [0, 0]},
        {"op": "add_level", "name": "B", "size": size, "beside": {"level": "A", "side": "e"}}])

    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Cave", "parent": "A"}, tileset=RULES, cell_size=[CELL, CELL],
                         ops=[{"op": "values", "at": [0, 0], "legend": {"S": "Solid", "W": "Water"}, "grid": VALUES}])
    names = [layer["name"] for layer in made["rule_layers"]]
    assert names == ["Walls", "Decor"], names
    assert made["layer"]["name"] == "Values" and made["collider"], made
    grid = made["grid"]["id"]
    await ed.call("create_script", scene=sid, kind="lua", name="LevelProbe", content=PROBE, entity=made["layer"]["id"])
    await ed.call("edit_tilemap", scene=sid, entity=grid, ops=[
        {"op": "place", "layer": "Objects", "prefab": CRATE, "at": [2, 5], "name": "Crate A", "values": {"floorY": FLOOR_TOP}},
        {"op": "place", "layer": "Objects", "prefab": CRATE, "at": [16, 5], "name": "Crate B", "values": {"floorY": FLOOR_TOP}}])

    ruins = await ed.call("edit_tilemap", scene=sid, create={"name": "Ruins", "parent": "B"}, tileset=TILESET, cell_size=[CELL, CELL],
                          ops=[{"op": "fill", "tile": 5, "from": [0, 0], "to": [19, 1]}, {"op": "fill", "tile": 1, "from": [0, 2], "to": [19, 2]}])
    assert ruins["tilemap"]["name"] == RUINS_LAYER, ruins["tilemap"]
    await ed.call("save_scene", scene=sid)
    await ed.call("save_project")


async def main() -> int:
    target = REPO / "tools" / "fixtures" / "level-design"
    async with Editor(create=True, name="Level Design", label="fixture-level-design") as ed:
        await make_project(ed)
        if target.exists():
            shutil.rmtree(target)
        shutil.copytree(ed.project, target, ignore=shutil.ignore_patterns(".jasperengine", "build", ".clangd", ".vscode", ".luarc.json", "AGENTS.md",
                                                                  "CLAUDE.md", "CMakeLists.txt", ".gitignore", ".gitattributes"))
    write_baked(target / SCENE, RUINS_LAYER)

    # the baked tiles load; a save writes the scene in its own form; the editor's Game view is the golden
    async with Editor(target, label="fixture-level-design-golden") as ed:
        await ed.call("tool_groups", enable=["tilemaps", "editor_tools"])
        sid = (await ed.call("open_scene", scene=SCENE))["scene"]["id"]
        layers = (await ed.call("get_tilemap", scene=sid, entity="Ruins"))["layers"]
        baked = [layer.get("baked_tiles") for layer in layers]
        assert baked == [len(BAKED)], f"the baked entries load: {layers}"
        # Save As to its own path writes the scene whether or not it changed
        await ed.call("save_scene", scene=sid, path=SCENE)
        shutil.copyfile(ed.project / SCENE, target / SCENE)
        frames = ed.scratch.root / "golden"
        await ed.call("record_game", frames=1, format="png", width=WIDTH, height=HEIGHT, output=str(frames), timeout_seconds=900)
        golden = sorted(frames.rglob("*.png"))
        if not golden:
            print("[fixture] record_game wrote no frame", file=sys.stderr)
            return 1
        shutil.copyfile(golden[-1], target / "smoke-golden.png")
    (target / "smoke-expect.txt").write_text(EXPECT)
    (target / "smoke-golden.json").write_text(json.dumps(
        {"image": "smoke-golden.png", "tolerance": 24, "max_fraction": 0.01,
         "about": "the editor's Game view of the start scene (record_game); the game's own frame (SMOKE_PLAY=1) must match it: "
                  "the Rule layers drawn from the cooked entries, the baked tiles, both Levels (S106 AC28)"},
        indent=1) + "\n")
    print(f"[fixture] wrote {target}: {sorted(str(p.relative_to(target)) for p in target.rglob('*') if p.is_file())}")
    return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
