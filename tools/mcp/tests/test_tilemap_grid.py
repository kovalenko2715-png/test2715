"""edit_tilemap and get_tilemap on grid tilemaps (docs/specs/S50-grid-tilemap.md R75, R76, R79,
R83, R84, AC10; editor/mcp/tools/TilemapGridTools.cpp): create each layout; paint ASCII; a terrain
lake read back through include_terrain and a stable image; region; missing_tiles; every typed
error with its fix; rollback on a failing later op; preview writes nothing and adds no undo step;
the same operation gives the same cells as the brush rules. S106 (R65, R119, R121, R124, R129; AC22's
Levels): add_level at a place and beside a Level, move_level, resize_level, the Level World's
overview and its stable image, unknown_level, level_overlap as a warning and with strict, rollback.

S106 values and rules (docs/specs/S106-level-design.md R119, R121, R124, R127, R129, the values and
rules parts of AC22; editor/mcp/tools/TilemapValueOps.cpp): a .tilerules `tileset` creates the Grid,
the Values layer, its Rule layers and the collider in one step; the values op and include_terrain
read the same grid back; a Rule layer reads as its rules draw it (text, entries, a stable image);
the tile list only with include_tiles; clipped_cells under a Level; the next hint after values a
Rule layer draws nothing on; the wrong-op errors and the new kinds with their fixes.

S106 O2 (AC27): test_agent_level_loop builds and checks a 40 x 22 platformer screen in at most 8 calls.
"""

from __future__ import annotations

import hashlib
import json
import os

import pngdiff
from harness import REPO, Editor

CI = True
EDITOR = {"create": True, "name": "TilemapGrid"}
TIMEOUT = 300

TILES_PNG = "assets/art/tiles.png"
TILESET = "assets/art/overworld.tileset"


def write_sheet(ed: Editor, relative: str, tile: int, columns: int, rows: int) -> None:
    """A sheet of opaque tiles, each with its own colour (index in the red channel)"""
    width, height = tile * columns, tile * rows
    data = bytearray()
    for y in range(height):
        for x in range(width):
            index = (y // tile) * columns + (x // tile)
            data.extend([(40 + index * 13) & 255, (200 - index * 7) & 255, index * 3 & 255, 255])
    path = ed.project / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pngdiff.encode(width, height, bytes(data)))


async def scene(ed: Editor, name: str) -> int:
    return (await ed.call("create_scene", name=name, type="2d"))["scene"]["id"]


async def errors_of(ed: Editor, tool: str, args: dict) -> dict:
    result = await ed.call_raw(tool, args, timeout=120)
    ed.check(result.is_error, f"{tool} {args} should fail: {result.text[:400]}")
    structured = result.structured if isinstance(result.structured, dict) else {}
    errors = structured.get("errors") or []
    ed.check(bool(errors), f"typed errors: {result.text[:400]} {structured}")
    ed.check(all(e.get("fix") for e in errors), f"every error names its fix: {errors}")
    return errors[0]


async def undo_count(ed: Editor, sid: int) -> int:
    history = await ed.call("get_undo_history", scene=sid, scope="scene", limit=200)
    return len(history["entries"])


async def test_create_each_layout(ed: Editor):
    await ed.call("tool_groups", enable=["tilemaps"])
    write_sheet(ed, TILES_PNG, 16, 4, 4)
    # a sides_16 terrain over the 4x4 sheet: the fixture the terrain and lake tests paint with
    made = await ed.call("edit_tileset", path=TILESET, output=True, sources=[{"texture": TILES_PNG, "tile_size": [16, 16], "skip_empty": False}],
                         terrain_sets=[{"name": "Ground", "mode": "sides", "terrains": [{"name": "Water", "color": "#3a6fd8"}], "template": "sides_16", "origin": 0}])
    ed.check_eq(made["report"]["verdict"], "PASS", f"the fixture tileset's coverage: {made['report']}")

    sid = await scene(ed, "Layouts")
    for layout in ("rectangle", "isometric", "isometric_staggered", "hexagon"):
        made = await ed.call("edit_tilemap", scene=sid, create={"name": f"G_{layout}"}, layout=layout, tileset=TILESET,
                             ops=[{"op": "paint", "grid": "ab\nb.", "legend": {"a": 0, "b": 1}}])
        ed.check(made["created"], f"{layout}: created")
        ed.check_eq(made["grid"]["lines"], ["ab", "b."], f"{layout}: the ASCII of the touched region")
        ed.check_eq(made["changed_cells"], 3, f"{layout}: changed cells")
        read = await ed.call("get_tilemap", scene=sid, entity=made["grid"]["id"])
        ed.check_eq(read["layout"], layout, "the Grid's layout")
        ed.check_eq(len(read["layers"]), 1, "one Tilemap Layer")
        # GameObject names are unique per scene, so later Grids' layers read "Tilemap 2", ...
        ed.check(read["layers"][0]["name"].startswith("Tilemap"), f"the child's name: {read['layers'][0]['name']}")
    tree = await ed.call("find_entities", scene=sid, name="G_rectangle")
    ed.check_eq(tree["count"], 1, "the Grid keeps the given name")


async def test_create_entity_tilemap_is_one_undo_step(ed: Editor):
    sid = await scene(ed, "CreateEntity")
    before = await undo_count(ed, sid)
    made = await ed.call("create_entity", scene=sid, type="tilemap", name="Level")
    ed.check_eq((await undo_count(ed, sid)), before + 1, "one undo step for the Grid and its layer")
    ed.check_eq(made["entity"]["name"], "Level", "the given name is the Grid's")
    ed.check("children" in made and made["children"][0]["name"] == "Tilemap", f"the child: {made.get('children')}")
    await ed.call("undo", scene=sid)
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Level"))["count"], 0, "undo removes the Grid and the layer")


async def test_legacy_tilemap_is_not_offered_but_still_edits(ed: Editor):
    """R49: the legacy Free Tilemap leaves Add Component; one made otherwise still edits"""
    listed = await ed.call("list_component_types", component="tilemap")
    ed.check_eq(listed["addable"], False, "Add Component does not offer the legacy Tilemap")
    sid = await scene(ed, "Legacy")
    made = await ed.call("create_entity", scene=sid, type="free_tilemap", name="Old")
    entity = made["entity"]["id"]
    await ed.check_error("add_component", scene=sid, entity=(await ed.call("create_entity", scene=sid, type="empty", name="Bare"))["entity"]["id"],
                         component="tilemap", contains="cannot be added")
    await ed.call("set_properties", scene=sid, entity=entity, values={"tilemap": {"pixelsPerUnit": 2.0}})
    got = await ed.call("get_entity", scene=sid, entity=entity, components=["tilemap"])
    ed.check_eq(got["components"]["tilemap"]["pixelsPerUnit"], 2.0, "an existing legacy Tilemap still edits")


async def test_paint_and_flips_and_region(ed: Editor):
    sid = await scene(ed, "Paint")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Map"}, tileset=TILESET,
                         ops=[{"op": "paint", "grid": ["abc", "d.a"], "legend": {"a": 0, "b": 1, "c": 2, "d": 3}, "at": [-1, 4]},
                              {"op": "set", "cells": [[5, 0, 1, "xt"], [6, 0, 2], [5, 0, None]]}])
    layer = made["tilemap"]["id"]
    ed.check_eq(made["grid"]["columns"], [-1, 6], "the touched columns")
    got = await ed.call("get_tilemap", scene=sid, entity=layer, region=[-1, 4, 1, 5])
    # get_tilemap picks its own legend (R76): read the lines back through it
    legend = got["grid"]["legend"]
    names = [[None if ch == "." else legend[ch] for ch in line] for line in got["grid"]["lines"]]
    ids = {"a": 0, "b": 1, "c": 2, "d": 3}
    # S106 R121 (a deliberate change): the tileset's tile list comes with include_tiles only
    ed.check("rects" not in got, "no tile list on a plain read")
    listed = await ed.call("get_tilemap", scene=sid, entity=layer, region=[-1, 4, 1, 5], include_tiles=True)
    tile_names = {rect["index"]: rect["name"] for rect in listed["rects"]}
    expected = [[tile_names[ids[ch]] if ch != "." else None for ch in line] for line in ["abc", "d.a"]]
    ed.check_eq(names, expected, "the top line is the highest row, negative x included")
    ed.check_eq(got["region"], [-1, 4, 1, 5], "the region returned")
    tiles = await ed.call("get_tilemap", scene=sid, entity=layer, region=[6, 0, 6, 0], include_tiles=True)
    ed.check_eq(tiles["cells"], [[6, 0, 2, 0]], "cells as [x, y, tile, flags]")
    await ed.call("edit_tilemap", scene=sid, entity=layer, ops=[{"op": "set", "cells": [[5, 0, 1, "xt"]]}])
    flipped = await ed.call("get_tilemap", scene=sid, entity=layer, region=[5, 0, 5, 0], include_tiles=True)
    x, y, tile, flags = flipped["cells"][0]
    ed.check_eq((x, y, tile), (5, 0, 1), "the flipped cell")
    ed.check(flags & (1 << 24) and flags & (1 << 26), f"flip x and transpose bits: {flags:#x}")


async def test_terrain_lake_reads_back_and_image_is_stable(ed: Editor):
    sid = await scene(ed, "Lake")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Lake"}, tileset=TILESET,
                         ops=[{"op": "terrain", "terrain": "Water", "from": [2, 2], "to": [8, 6]}])
    ed.check(made["changed_cells"] >= 35, f"the lake's cells: {made['changed_cells']}")
    ed.check_eq(made["warnings"], [], f"no cell without a tile: {made['warnings']}")
    layer = made["tilemap"]["id"]
    got = await ed.call("get_tilemap", scene=sid, entity=layer, include_terrain=True, region=[2, 2, 8, 6])
    ed.check(all(line == "W" * 7 for line in got["terrain"]["lines"]), f"the terrain plane: {got['terrain']}")
    ed.check_eq(got["terrain"]["legend"], {"W": "Water"}, "the terrain legend")

    first = await ed.call_raw("get_tilemap", {"scene": sid, "entity": layer, "image": True, "scale": 2, "region": [2, 2, 8, 6]}, timeout=60)
    second = await ed.call_raw("get_tilemap", {"scene": sid, "entity": layer, "image": True, "scale": 2, "region": [2, 2, 8, 6]}, timeout=60)
    ed.check(first.images and second.images, "an image each")
    ed.check_eq(hashlib.sha256(first.images[0][0]).hexdigest(), hashlib.sha256(second.images[0][0]).hexdigest(), "the same image bytes (R83)")
    width, height, _ = pngdiff.decode(first.images[0][0])
    ed.check_eq((width, height), (7 * 16 * 2, 5 * 16 * 2), "the region at scale 2")

    other = await ed.call("edit_tilemap", scene=sid, create={"name": "Lake2"}, tileset=TILESET,
                          ops=[{"op": "terrain", "terrain": "Water", "from": [2, 2], "to": [8, 6]}])
    again = await ed.call_raw("get_tilemap", {"scene": sid, "entity": other["tilemap"]["id"], "image": True, "scale": 2, "region": [2, 2, 8, 6]}, timeout=60)
    ed.check_eq(hashlib.sha256(again.images[0][0]).hexdigest(), hashlib.sha256(first.images[0][0]).hexdigest(), "the same arguments give the same image")


async def test_missing_tiles(ed: Editor):
    sid = await scene(ed, "Missing")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Map"}, tileset=TILESET,
                         ops=[{"op": "set", "cells": [[0, 0, 3], [1, 0, 15]]}])
    layer = made["tilemap"]["id"]
    # a smaller tileset assigned over the same cells: id 15 no longer exists there
    write_sheet(ed, "assets/art/small.png", 16, 2, 1)
    small = "assets/art/small.tileset"
    await ed.call("edit_tileset", path=small, output=True, sources=[{"texture": "assets/art/small.png", "tile_size": [16, 16], "skip_empty": False}])
    await ed.call("edit_tilemap", scene=sid, entity=layer, tileset=small)
    got = await ed.call("get_tilemap", scene=sid, entity=layer, missing_tiles=True)
    ed.check_eq(got["missing_count"], 2, "both cells are outside the small tileset")
    ed.check([0, 0, 3] in got["missing_tiles"] and [1, 0, 15] in got["missing_tiles"], f"the cells: {got['missing_tiles']}")


async def test_typed_errors(ed: Editor):
    sid = await scene(ed, "Errors")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Rect"}, tileset=TILESET,
                         ops=[{"op": "set", "cells": [[0, 0, 0]]}])
    entity = made["grid"]["id"]
    layer = made["tilemap"]["id"]
    base = {"scene": sid, "entity": layer}

    kind = await errors_of(ed, "edit_tilemap", {**base, "ops": [{"op": "fill", "tile": "nope", "from": [0, 0], "to": [1, 1]}]})
    ed.check_eq(kind["kind"], "unknown_tile", f"unknown_tile: {kind}")
    ed.check("use one of" in kind["fix"], f"the fix lists tiles: {kind['fix']}")
    kind = await errors_of(ed, "edit_tilemap", {**base, "ops": [{"op": "terrain", "terrain": "Lava", "from": [0, 0], "to": [1, 1]}]})
    ed.check_eq(kind["kind"], "unknown_terrain", f"unknown_terrain: {kind}")
    ed.check("Water" in kind["fix"], f"the fix names terrains: {kind['fix']}")
    kind = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": entity, "layer": "Nope", "ops": [{"op": "set", "cells": [[0, 0, 0]]}]})
    ed.check_eq(kind["kind"], "unknown_layer", f"unknown_layer: {kind}")
    kind = await errors_of(ed, "edit_tilemap", {"scene": sid, "create": {"name": "Hex"}, "layout": "hexagon", "tileset": TILESET,
                                                "ops": [{"op": "set", "cells": [[0, 0, 0, "t"]]}]})
    ed.check_eq(kind["kind"], "layout_mismatch", f"layout_mismatch (hexagon transpose): {kind}")
    kind = await errors_of(ed, "edit_tilemap", {"scene": sid, "create": {"name": "NoFile"}, "tileset": "assets/art/none.tileset"})
    ed.check_eq(kind["kind"], "tileset_missing", f"tileset_missing: {kind}")
    kind = await errors_of(ed, "get_tilemap", {"scene": sid, "entity": entity, "region": [0, 0, 2000, 2000]})
    ed.check_eq(kind["kind"], "region_too_large", f"region_too_large: {kind}")

    await ed.call("set_properties", scene=sid, entity=entity, values={"grid": {"linked": True}})
    kind = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": entity, "ops": [{"op": "set", "cells": [[0, 0, 0]]}]})
    ed.check_eq(kind["kind"], "locked_linked", f"locked_linked: {kind}")
    await ed.call("set_properties", scene=sid, entity=entity, values={"grid": {"linked": False}})

    # a legacy Free Tilemap, off the grid: tiles from two cell sizes
    legacy = await ed.call("edit_tilemap", scene=sid, create={"name": "Free"}, texture=TILES_PNG,
                           rects=[{"name": "a", "rect": [0, 0, 16, 16]}], cell_size=[16, 16],
                           ops=[{"op": "set", "cells": [[0, 0, "a"], [1, 0, "a"]]}])
    await ed.call("edit_tilemap", scene=sid, entity=legacy["tilemap"]["id"], cell_size=[10, 10], ops=[{"op": "set", "cells": [[2, 2, "a"]]}])
    kind = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": legacy["tilemap"]["id"], "ops": [{"op": "convert"}]})
    ed.check_eq(kind["kind"], "not_grid_aligned", f"not_grid_aligned: {kind}")


async def test_rollback_on_a_failing_later_op(ed: Editor):
    sid = await scene(ed, "Rollback")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Map"}, tileset=TILESET, ops=[{"op": "set", "cells": [[0, 0, 0]]}])
    layer = made["tilemap"]["id"]
    before = await ed.call("get_tilemap", scene=sid, entity=layer, include_tiles=True)
    undo_before = await undo_count(ed, sid)
    await ed.check_error("edit_tilemap", scene=sid, entity=layer, contains="legend",
                         ops=[{"op": "clear"}, {"op": "paint", "grid": "X", "legend": {}}])
    after = await ed.call("get_tilemap", scene=sid, entity=layer, include_tiles=True)
    ed.check_eq(after["cells"], before["cells"], "a failing later op leaves the cells as they were")
    ed.check_eq(await undo_count(ed, sid), undo_before, "and no undo entry")


async def test_preview_writes_nothing(ed: Editor):
    sid = await scene(ed, "Preview")
    write_sheet(ed, "assets/art/preview.png", 16, 2, 1)
    undo_before = await undo_count(ed, sid)
    result = await ed.call_raw("edit_tilemap", {"scene": sid, "create": {"name": "Ghost"}, "texture": "assets/art/preview.png",
                                                 "tileset": {"tile_size": [16, 16], "names": ["a", "b"]}, "preview": True,
                                                 "ops": [{"op": "fill", "tile": "a", "from": [0, 0], "to": [2, 1]}]}, timeout=60)
    ed.check(not result.is_error, result.text[:400])
    ed.check(result.images, "the preview's image")
    ed.check_eq(result.structured["changed_cells"], 6, "the preview's result")
    ed.check_eq(await undo_count(ed, sid), undo_before, "no undo entry")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Ghost"))["count"], 0, "no GameObject")
    ed.check(not (ed.project / "assets/art/preview.tileset").exists(), "no tileset file")


async def test_slice_writes_tileset_and_assigns_it(ed: Editor):
    sid = await scene(ed, "Slice")
    write_sheet(ed, "assets/art/slice.png", 16, 2, 1)
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Map"}, texture="assets/art/slice.png",
                         tileset={"columns": 2, "rows": 1, "names": ["grass", "stone"]},
                         ops=[{"op": "paint", "grid": "ab", "legend": {"a": "grass", "b": "stone"}}])
    ed.check((ed.project / "assets/art/slice.tileset").exists(), "the slice wrote <texture>.tileset")
    ed.check_eq(made["tile_rects"], 2, "both tiles")
    read = await ed.call("get_tilemap", scene=sid, entity=made["tilemap"]["id"])
    ed.check_eq(read["texture"], "assets/art/slice.png", "the texture of the tileset")
    ed.check_eq(read["layers"][0]["tileset"], "assets/art/slice.tileset", "assigned to the layer")
    await ed.call("undo", scene=sid)
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Map"))["count"], 0, "one undo removes the whole create")
    ed.check(not (ed.project / "assets/art/slice.tileset").exists(), "undo removes the tileset file written in the step")


async def test_add_layer_and_layer_targeting(ed: Editor):
    sid = await scene(ed, "Layers")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Map"}, tileset=TILESET,
                         ops=[{"op": "add_layer", "name": "Over"}, {"op": "set", "layer": "Over", "cells": [[0, 0, 1]]},
                              {"op": "set", "cells": [[1, 1, 2]]}])
    read = await ed.call("get_tilemap", scene=sid, entity=made["grid"]["id"])
    ed.check_eq([layer["name"] for layer in read["layers"]], ["Tilemap", "Over"], "the layers in hierarchy order")
    ed.check_eq(read["layers"][0]["cells"], 1, "the default layer got its op")
    ed.check_eq(read["layers"][1]["cells"], 1, "the added layer got its op")
    ed.check(read["layers"][1]["order_in_layer"] > read["layers"][0]["order_in_layer"], f"the next Order in Layer: {read['layers']}")
    over = await ed.call("get_tilemap", scene=sid, entity=made["grid"]["id"], layer="Over", include_tiles=True)
    ed.check_eq(over["cells"], [[0, 0, 1, 0]], "layer by name")


def bresenham(ax, ay, bx, by):
    """tilegrid::line on a rectangle (the tie rule of gridBresenham): the expected cells of AC6's comparison"""
    dx, dy = abs(bx - ax), -abs(by - ay)
    sx, sy = 1 if ax < bx else -1, 1 if ay < by else -1
    error = dx + dy
    cells = []
    x, y = ax, ay
    while True:
        cells.append((x, y))
        if (x, y) == (bx, by):
            return cells
        e2 = 2 * error
        if e2 >= dy:
            error += dy
            x += sx
        if e2 <= dx:
            error += dx
            y += sy


async def test_brush_ops_equal_the_expected_cells(ed: Editor):
    """AC6, as far as MCP can reach: edit_tilemap's line and flood give the brush's documented cells,
    and random is the same map for the same arguments (TilemapBrushTest compares the C++ brush)."""
    sid = await scene(ed, "Brush")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Map"}, tileset=TILESET,
                         ops=[{"op": "line", "tile": 0, "from": [0, 0], "to": [6, 3]}])
    layer = made["tilemap"]["id"]
    tiles = await ed.call("get_tilemap", scene=sid, entity=layer, include_tiles=True, limit=500)
    ed.check_eq(sorted((c[0], c[1]) for c in tiles["cells"]), sorted(bresenham(0, 0, 6, 3)), "the line's cells")

    await ed.call("edit_tilemap", scene=sid, entity=layer, ops=[{"op": "clear"}, {"op": "fill", "tile": 1, "from": [0, 0], "to": [3, 3]},
                                                                  {"op": "set", "cells": [[1, 1, None], [2, 1, None]]},
                                                                  {"op": "flood", "tile": 2, "at": [0, 0]}])
    tiles = await ed.call("get_tilemap", scene=sid, entity=layer, include_tiles=True, limit=500)
    filled = sum(1 for c in tiles["cells"] if c[2] == 2)
    ed.check_eq(filled, 14, "the flood replaced the connected tile, not the two holes")

    ops = [{"op": "random", "tiles": [0, {"tile": 1, "weight": 3}], "from": [0, 0], "to": [9, 9], "seed": 7}]
    first = await ed.call("edit_tilemap", scene=sid, create={"name": "R1"}, tileset=TILESET, ops=ops)
    second = await ed.call("edit_tilemap", scene=sid, create={"name": "R2"}, tileset=TILESET, ops=ops)
    a = await ed.call("get_tilemap", scene=sid, entity=first["tilemap"]["id"], include_tiles=True, limit=500)
    b = await ed.call("get_tilemap", scene=sid, entity=second["tilemap"]["id"], include_tiles=True, limit=500)
    ed.check_eq(a["cells"], b["cells"], "the same random op gives the same cells")
    ed.check(len({c[2] for c in a["cells"]}) == 2, f"both tiles appear: {a['cells'][:5]}")


async def test_pick(ed: Editor):
    """AC14 (R10): the Scene view picks a layer where it shows a tile (its cell, then the tile's image
    above the cell), not over its empty cells"""
    write_sheet(ed, "assets/art/tall.png", 16, 2, 1)
    tall_png = ed.project / "assets/art/tall.png"
    # 16 x 32 tiles: each reaches one cell above its own on a 16-unit Grid
    width, height = 32, 32
    data = bytearray()
    for y in range(height):
        for x in range(width):
            data.extend([90 + (x // 16) * 80, 120, 60, 255])
    tall_png.write_bytes(pngdiff.encode(width, height, bytes(data)))
    tall = "assets/art/tall.tileset"
    await ed.call("edit_tileset", path=tall, output=True, tile_size=[16, 32],
                  sources=[{"texture": "assets/art/tall.png", "tile_size": [16, 32], "skip_empty": False}])
    made = await ed.call("create_scene", name="Pick", type="2d", path="scenes/Pick")
    sid = made["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    flat = (await ed.call("edit_tilemap", scene=sid, create={"name": "Flat"}, tileset=TILESET, cell_size=[16, 16],
                          ops=[{"op": "set", "cells": [[0, 0, 0]]}]))["tilemap"]["id"]
    high = (await ed.call("edit_tilemap", scene=sid, create={"name": "High", "position": [200, 0, 0]}, tileset=tall, cell_size=[16, 16],
                          ops=[{"op": "set", "cells": [[0, 0, 0]]}]))["tilemap"]["id"]
    await ed.call("wait", frames=5)

    async def hits_at(x: float, y: float) -> list[int]:
        # a 2D scene's camera is placed by its view centre (and zoom), the centre being u, v = 0.5
        await ed.call("set_scene_camera", scene=sid, center=[x, y], zoom=1)
        got = await ed.call("pick_at", scene=sid, u=0.5, v=0.5)
        return [h["entity"] for h in got["hits"]]

    ed.check(flat in await hits_at(8, 8), "a tile picks its layer")
    ed.check(flat not in await hits_at(40, 8), "an empty cell of the same layer does not")
    ed.check(high in await hits_at(208, 24), "the tall tile's image above its cell picks the layer")
    ed.check(high not in await hits_at(208, 40), "above the image, nothing")


async def test_check_pixel_art_lists_a_bilinear_tile_page(ed: Editor):
    """AC10 (R74a): the validator reads each tile page through the layer's Mesh sampler"""
    # the validator reads pixel-art scenes only: the mode is what makes this scene one (R9)
    await ed.call("set_project_settings", values={"pixel_art.enabled": True})
    made = await ed.call("create_scene", name="PixelCheck", type="2d", path="scenes/PixelCheck")
    sid = made["scene"]["id"]
    layer = (await ed.call("edit_tilemap", scene=sid, create={"name": "PixelGrid"}, tileset=TILESET,
                           ops=[{"op": "set", "cells": [[0, 0, 0]]}]))["tilemap"]["id"]
    sampler = "submeshes[0].material.baseColorTexture"
    await ed.call("set_properties", scene=sid, entity=layer,
                  values={"mesh": {sampler: {"path": TILES_PNG, "min_filter": "linear", "mag_filter": "linear"}}})
    scope = {"scenes": ["scenes/PixelCheck.scene"], "rules": ["filtering"]}
    result = await ed.call("check_pixel_art", scope, timeout=120)
    found = [f for f in result["findings"] if f["rule"] == "filtering" and f["target"].get("entity") == "/PixelGrid/Tilemap"]
    ed.check(found and found[0]["status"] == "FAIL", f"the bilinear tile page is listed: {result['findings']}")
    ed.check_eq(found[0]["measured"], {"min_filter": "linear", "mag_filter": "linear"}, "the sampler read")

    await ed.call("set_properties", scene=sid, entity=layer,
                  values={"mesh": {sampler: {"path": TILES_PNG, "min_filter": "nearest", "mag_filter": "nearest"}}})
    fixed = await ed.call("check_pixel_art", scope, timeout=120)
    rule = next(r for r in fixed["rules"] if r["id"] == "filtering")
    ed.check_eq(rule["status"], "PASS", f"nearest passes: {fixed['findings']}")


async def test_cell_size_is_in_world_units(ed: Editor):
    """Units (spec Deviations): a Grid's Cell Size is the tile's pixels over the project's Pixels Per
    Unit, on create and for a layer without a Grid; the image places tiles where the scene does"""
    sid = await scene(ed, "Units")
    await ed.call("set_project_settings", values={"graphics.pixels_per_unit": 16})
    try:
        made = await ed.call("edit_tilemap", scene=sid, create={"name": "Units"}, tileset=TILESET, ops=[{"op": "set", "cells": [[0, 0, 0], [1, 0, 1]]}])
        grid, layer = made["grid"]["id"], made["tilemap"]["id"]
        read = await ed.call("get_tilemap", scene=sid, entity=grid)
        ed.check_eq(read["cell_size"], [1, 1], "16-pixel tiles at 16 pixels per unit: one world unit a cell")
        stored = (await ed.call("get_entity", scene=sid, entity=grid, components=["grid"]))["components"]["grid"]
        ed.check_eq(stored["cellSize"], [1, 1], f"the Grid's Cell Size: {stored}")
        image = await ed.call_raw("get_tilemap", {"scene": sid, "entity": layer, "image": True}, timeout=60)
        ed.check_eq(pngdiff.decode(image.images[0][0])[:2], (32, 16), "two cells of 16 pixels")

        # cells 2 units apart: 32 pixels at 16 pixels per unit, so the two tiles have a gap
        await ed.call("set_properties", scene=sid, entity=grid, values={"grid": {"cellSize": [2, 1]}})
        spaced = await ed.call_raw("get_tilemap", {"scene": sid, "entity": layer, "image": True}, timeout=60)
        ed.check_eq(pngdiff.decode(spaced.images[0][0])[:2], (64, 16), "the image follows the scene's spacing")

        # a layer with no Grid above it takes its tileset's tile size, in world units
        await ed.call("remove_component", scene=sid, entity=grid, component="grid")
        alone = await ed.call("get_tilemap", scene=sid, entity=layer)
        ed.check_eq(alone["cell_size"], [1, 1], "a layer without a Grid")
    finally:
        await ed.call("set_project_settings", values={"graphics.pixels_per_unit": 1})


async def test_convert_then_failing_op_rolls_back(ed: Editor):
    """R75: a convert followed by a failing op leaves the Free Tilemap as it was; a convert followed by
    ops that succeed is one undo step"""
    sid = await scene(ed, "ConvertRollback")
    write_sheet(ed, "assets/art/legacy.png", 16, 2, 1)
    legacy = await ed.call("edit_tilemap", scene=sid, create={"name": "Free"}, texture="assets/art/legacy.png",
                           rects=[{"name": "a", "rect": [0, 0, 16, 16]}, {"name": "b", "rect": [16, 0, 16, 16]}], cell_size=[16, 16],
                           ops=[{"op": "set", "cells": [[0, 0, "a"], [1, 0, "b"]]}])
    entity = legacy["tilemap"]["id"]
    undo_before = await undo_count(ed, sid)
    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": entity, "ops": [{"op": "convert"}, {"op": "fill", "tile": "nope", "from": [0, 0]}]})
    ed.check_eq(error["kind"], "unknown_tile", f"the failing op's error: {error}")
    after = await ed.call("get_tilemap", scene=sid, entity=entity)
    ed.check("layers" not in after, f"still a Free Tilemap: {sorted(after)}")
    ed.check_eq(await undo_count(ed, sid), undo_before, "no undo entry left")
    ed.check(not (ed.project / "assets/art/legacy.tileset").exists(), "the conversion's tileset file is gone with it")

    done = await ed.call("edit_tilemap", scene=sid, entity=entity, ops=[{"op": "convert"}, {"op": "set", "cells": [[2, 0, 0]]}])
    ed.check(done["converted"] and done["kind"] == "grid", f"converted: {done.get('kind')}")
    ed.check_eq(await undo_count(ed, sid), undo_before + 1, "the convert and the ops are one undo step")
    await ed.call("undo", scene=sid)
    ed.check("layers" not in await ed.call("get_tilemap", scene=sid, entity=entity), "one undo brings the Free Tilemap back")


async def test_free_tilemap_fields_say_what_they_make(ed: Editor):
    """R75: rects/origin make a create a Free Tilemap (kind and next say so); on a Grid they are refused"""
    sid = await scene(ed, "Kinds")
    write_sheet(ed, "assets/art/kinds.png", 16, 2, 1)
    free = await ed.call("edit_tilemap", scene=sid, create={"name": "Free"}, texture="assets/art/kinds.png",
                         rects=[{"name": "a", "rect": [0, 0, 16, 16]}], ops=[{"op": "set", "cells": [[0, 0, "a"]]}])
    ed.check_eq(free["kind"], "free_tilemap", "rects made a Free Tilemap")
    ed.check("Free Tilemap" in free.get("next", ""), f"next says so: {free.get('next')}")
    grid = await ed.call("edit_tilemap", scene=sid, create={"name": "Grid"}, tileset=TILESET, ops=[{"op": "set", "cells": [[0, 0, 0]]}])
    ed.check_eq(grid["kind"], "grid", "a create without them is a Grid")
    for field, value in (("rects", [{"name": "x", "rect": [0, 0, 16, 16]}]), ("origin", [0, 0]), ("replace_rects", True)):
        error = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": grid["tilemap"]["id"], field: value, "ops": [{"op": "set", "cells": [[1, 0, 0]]}]})
        ed.check_eq((error["kind"], error.get("field")), ("invalid_value", field), f"{field} on a Grid is refused: {error}")
        ed.check("edit_tileset" in error["fix"], f"the fix names the route: {error['fix']}")
    tiles = await ed.call("get_tilemap", scene=sid, entity=grid["tilemap"]["id"], include_tiles=True)
    ed.check_eq(tiles["cells"], [[0, 0, 0, 0]], "the refused calls changed nothing")


async def test_grid_without_layers_takes_add_layer(ed: Editor):
    """A Grid whose layers were deleted: the error's add_layer fix works, and the call's tileset goes
    to the new layer"""
    sid = await scene(ed, "Empty")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Bare"}, tileset=TILESET, ops=[{"op": "set", "cells": [[0, 0, 0]]}])
    grid = made["grid"]["id"]
    await ed.call("delete_entities", scene=sid, entity=made["tilemap"]["id"])
    error = await errors_of(ed, "get_tilemap", {"scene": sid, "entity": grid})
    ed.check(error["kind"] == "unknown_layer" and "add_layer" in error["fix"], f"get_tilemap names the fix: {error}")
    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": grid, "ops": [{"op": "set", "cells": [[0, 0, 0]]}]})
    ed.check(error["kind"] == "unknown_layer" and "add_layer" in error["fix"], f"edit_tilemap names the fix: {error}")
    added = await ed.call("edit_tilemap", scene=sid, entity=grid, tileset=TILESET,
                          ops=[{"op": "add_layer", "name": "Ground"}, {"op": "set", "cells": [[1, 1, 2]]}])
    ed.check_eq(added["layer"]["name"], "Ground", "the new layer")
    read = await ed.call("get_tilemap", scene=sid, entity=grid, include_tiles=True)
    ed.check_eq([layer["name"] for layer in read["layers"]], ["Ground"], "the Grid has its layer")
    ed.check_eq(read["layers"][0]["tileset"], TILESET, "with the call's tileset")
    ed.check_eq(read["cells"], [[1, 1, 2, 0]], "and the op's cell")


async def test_image_past_the_pixel_limit_names_the_fix(ed: Editor):
    """R76: the composite is capped by its pixels (a region under the cell limit can still be a huge image)"""
    sid = await scene(ed, "Huge")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Huge"}, tileset=TILESET, ops=[{"op": "set", "cells": [[0, 0, 0]]}])
    error = await errors_of(ed, "get_tilemap", {"scene": sid, "entity": made["tilemap"]["id"], "image": True, "region": [0, 0, 299, 299]})
    ed.check_eq(error["kind"], "region_too_large", f"300 x 300 cells of 16 pixels: {error}")
    ed.check("region" in error["fix"] and "scale" in error["fix"], f"the fix: {error['fix']}")


async def test_brush_identity(ed: Editor):
    """AC6: the ops of editor/tests/fixtures/tilemaps/brush_identity.json through edit_tilemap give
    the cells TilemapBrushTest.McpOpsGiveTheGoldenCells gets through the brush, on every layout"""
    golden = json.loads((REPO / "editor/tests/fixtures/tilemaps/brush_identity.json").read_text())
    ed.check(golden["cells"], "the golden has cells")
    write_sheet(ed, "assets/art/plain.png", 16, 4, 4)
    plain = "assets/art/plain.tileset"
    await ed.call("edit_tileset", path=plain, output=True, sources=[{"texture": "assets/art/plain.png", "tile_size": [16, 16], "skip_empty": False}])
    sid = await scene(ed, "Identity")
    for layout, expected in golden["cells"].items():
        made = await ed.call("edit_tilemap", scene=sid, create={"name": f"Id_{layout}"}, layout=layout, tileset=plain, ops=golden["ops"])
        got = await ed.call("get_tilemap", scene=sid, entity=made["tilemap"]["id"], include_tiles=True, limit=5000)
        ed.check_eq(sorted(got["cells"]), expected, f"{layout}: edit_tilemap and the brush give the same cells")


async def test_convert_after_a_draw_keeps_negative_positions(ed: Editor):
    """R50: a Free Tilemap whose tiles sit at negative positions, drawn at least once, converts to
    the cells of the positions it stores (the legacy build draws them at 0 but must not write that
    back)"""
    sid = await scene(ed, "ConvertNegative")
    write_sheet(ed, "assets/art/negative.png", 16, 2, 1)
    legacy = await ed.call("edit_tilemap", scene=sid, create={"name": "Free"}, texture="assets/art/negative.png",
                           rects=[{"name": "a", "rect": [0, 0, 16, 16]}, {"name": "b", "rect": [16, 0, 16, 16]}], cell_size=[16, 16],
                           ops=[{"op": "set", "cells": [[0, 0, "a"], [1, 0, "b"]]}])
    entity = legacy["tilemap"]["id"]
    await ed.call("set_properties", scene=sid, entity=entity, values={"tilemap": {"tiles[1].position": [-32, -16]}})
    # draw it: the legacy mesh build runs
    for _ in range(3):
        await ed.call_raw("screenshot", {"view": "scene", "scene": sid, "max_width": 64})
    stored = await ed.call("get_tilemap", scene=sid, entity=entity, include_tiles=True)
    positions = sorted(tuple(t["position"]) for t in stored["tile_list"])
    ed.check_eq(positions, [(-32, -16), (0, 0)], "a draw keeps the stored positions")
    done = await ed.call("edit_tilemap", scene=sid, entity=entity, ops=[{"op": "convert"}])
    ed.check(done.get("converted"), f"converted: {done}")
    cells = await ed.call("get_tilemap", scene=sid, entity=entity, include_tiles=True)
    got = sorted((c[0], c[1], c[2]) for c in cells["cells"])
    ed.check_eq(got, [(-2, -1, 1), (0, 0, 0)], "the cells of the stored positions")


# ---- S106 objects on the grid (docs/specs/S106-level-design.md R119 `place`, R120, R121 objects,
# R124; the place part of AC22): a legend of prefabs with names, values and a reference by name,
# `cell` / `cells` values, the read-back under include_tiles, each new error kind with its fix, and
# the whole call rolled back when a later op fails

LEVER_LUA = """local Lever = {
    properties = {
        { name = "door", type = "entity" },
        { name = "speed", type = "float", default = 1 },
        { name = "spot", type = "vec2" },
        { name = "patrol", type = "list", of = "vec2" },
    }
}
return Lever
"""
DOOR_LUA = """local Door = { properties = { { name = "hp", type = "int", default = 3 } } }
return Door
"""


def add_placement(ed: Editor, prefab: str, block: str) -> None:
    """A prefab file's placement block written on disk (what the Objects tab writes), its time past
    the editor's last write so the change is picked up"""
    path = ed.project / prefab
    previous = path.stat().st_mtime_ns
    path.write_text(path.read_text().rstrip("\n") + "\nplacement:\n" + block)
    stamp = path.stat()
    os.utime(path, ns=(stamp.st_atime_ns, max(previous, stamp.st_mtime_ns) + 2_000_000_000))


async def object_prefab(ed: Editor, sid: int, name: str, lua: str | None) -> str:
    """A prefab of one GameObject (with a Lua script), its scene source deleted again"""
    entity = (await ed.call("create_entity", scene=sid, name=name))["entity_id"]
    if lua:
        await ed.call("create_script", scene=sid, kind="lua", name=name, content=lua, entity=entity)
    path = f"prefabs/{name}.prefab"
    await ed.call("create_prefab", scene=sid, entity=entity, path=path)
    await ed.call("delete_entities", scene=sid, entities=[entity])
    return path


async def objects_of(ed: Editor, sid: int, grid: int) -> list:
    return (await ed.call("get_tilemap", scene=sid, entity=grid, include_tiles=True)).get("objects", [])


async def test_place_with_a_legend_values_and_a_reference(ed: Editor):
    sid = await scene(ed, "Objects")
    lever = await object_prefab(ed, sid, "Lever", LEVER_LUA)
    door = await object_prefab(ed, sid, "Door", DOOR_LUA)
    steps = await undo_count(ed, sid)
    # the Grid, its tiles and its objects in one call: the Object Layer is made on first use
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Cave"}, tileset=TILESET, cell_size=[16, 16], ops=[
        {"op": "paint", "grid": "aaaaaaaa", "legend": {"a": 0}},
        {"op": "place", "layer": "Objects", "at": [0, 1],
         "legend": {"L": {"prefab": lever, "name": "Lever B",
                          "values": {"door": "Door A", "speed": 5, "spot": {"cell": [4, 3]}, "patrol": {"cells": [[1, 1], [2, 1]]}}},
                    "D": {"prefab": door, "name": "Door A"}, "d": door},
         "grid": [".L....D", "d......"]}])
    ed.check_eq(await undo_count(ed, sid) - steps, 1, "tiles, layer and objects are one undo step")
    objects = made["objects"]
    ed.check_eq([(o["prefab"], o["cell"], o["layer"]) for o in objects],
                [(lever, [1, 2], "Objects"), (door, [6, 2], "Objects"), (door, [0, 1], "Objects")], f"the objects in reading order: {objects}")
    ed.check_eq([o["name"] for o in objects[:2]], ["Lever B", "Door A"], "named as the legend says")
    ed.check(all(o["entity"]["id"] for o in objects), f"each with its GameObject: {objects}")
    grid = made["grid"]["id"]
    lever_id, door_id = objects[0]["entity"]["id"], objects[1]["entity"]["id"]

    read = {o["name"]: o for o in await objects_of(ed, sid, grid)}
    ed.check_eq(sorted(read), ["Door", "Door A", "Lever B"], f"get_tilemap include_tiles lists the Grid's objects: {sorted(read)}")
    values = read["Lever B"]["values"]
    ed.check_eq(values.get("door", {}).get("id"), door_id, f"the reference by name became the door: {values}")
    ed.check_eq(values.get("speed"), 5, "speed")
    # the lever stands at cell (1, 2)'s centre (24, 40): cell (4, 3)'s centre (72, 56) is (48, 16) from it
    ed.check_eq(values.get("spot"), [48, 16], f"a cell value is a position relative to the object: {values}")
    ed.check_eq(values.get("patrol"), [[0, -16], [16, -16]], f"cells values too: {values}")
    ed.check_eq(read["Door A"]["values"], {}, "a door with no values differs in nothing")
    ed.check_eq((read["Lever B"]["cell"], read["Lever B"]["layer"], read["Lever B"]["prefab"]), ([1, 2], "Objects", lever), "cell, layer, prefab")
    scripts = (await ed.call("list_scripts", scene=sid, entity=lever_id))["scripts"][0]
    ed.check_eq(next(p["value"] for p in scripts["properties"] if p["name"] == "speed"), 5, "the value is set on the instance")

    # the same objects read back the same (R129)
    ed.check_eq(await objects_of(ed, sid, grid), await objects_of(ed, sid, grid), "a stable read-back")
    await ed.call("undo", scene=sid)
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Cave"))["count"], 0, "one undo takes the Grid and its objects")


async def test_place_errors_name_their_fix(ed: Editor):
    sid = await scene(ed, "PlaceErrors")
    lever = await object_prefab(ed, sid, "Lever2", LEVER_LUA)
    boss = await object_prefab(ed, sid, "Boss", None)
    add_placement(ed, boss, "  maxPerLevel: 1\n  limit: prevent\n")
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Arena"}, tileset=TILESET, cell_size=[16, 16], ops=[
        {"op": "set", "cells": [[0, 0, 0]]}, {"op": "place", "prefab": boss, "at": [2, 2]}])
    grid = made["grid"]["id"]
    layer_name = made["tilemap"]["name"]
    steps = await undo_count(ed, sid)
    base = {"scene": sid, "entity": grid}
    cases = [
        ({"op": "place", "layer": layer_name, "prefab": lever, "at": [0, 0]}, "not_object_layer", "ops[0].layer"),
        ({"op": "place", "prefab": "prefabs/Nope.prefab", "at": [0, 0]}, "unknown_prefab", "ops[0].prefab"),
        ({"op": "place", "prefab": lever, "at": [0, 0], "values": {"colour": 2}}, "unknown_property", "ops[0].values.colour"),
        ({"op": "place", "prefab": lever, "at": [0, 0], "values": {"door": "Nowhere"}}, "unresolved_reference", "ops[0].values.door"),
        ({"op": "place", "prefab": boss, "at": [5, 5]}, "limit_reached", "ops[0].prefab"),
    ]
    for op, kind, field in cases:
        error = await errors_of(ed, "edit_tilemap", {**base, "ops": [op]})
        ed.check_eq(error["kind"], kind, f"{kind}: {error}")
        ed.check_eq(error.get("field"), field, f"{kind} names the op's field: {error}")
    ed.check("list_prefabs" in (await errors_of(ed, "edit_tilemap", {**base, "ops": [cases[1][0]]}))["fix"], "unknown_prefab's fix names list_prefabs")
    ed.check("speed" in (await errors_of(ed, "edit_tilemap", {**base, "ops": [cases[2][0]]}))["fix"], "unknown_property's fix lists the properties")
    error = await errors_of(ed, "edit_tilemap", {**base, "ops": [{"op": "place", "at": [0, 0], "grid": "XX",
                                                                  "legend": {"X": {"prefab": lever, "name": "Twin"}}}]})
    ed.check_eq(error["kind"], "invalid_value", f"a named legend entry is one object: {error}")
    ed.check_eq(await undo_count(ed, sid), steps, "no failing call left a step")
    ed.check_eq(len(await objects_of(ed, sid, grid)), 1, "and no object")


async def test_place_rolls_back_with_a_failing_later_op(ed: Editor):
    sid = await scene(ed, "PlaceRollback")
    door = await object_prefab(ed, sid, "Door3", DOOR_LUA)
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Hall"}, tileset=TILESET, cell_size=[16, 16], ops=[{"op": "set", "cells": [[0, 0, 0]]}])
    grid, layer = made["grid"]["id"], made["tilemap"]["id"]
    tiles = (await ed.call("get_tilemap", scene=sid, entity=layer, include_tiles=True))["cells"]
    steps = await undo_count(ed, sid)
    # a place, then a paint that fails: neither lands
    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": grid, "ops": [
        {"op": "place", "prefab": door, "at": [1, 1]}, {"op": "fill", "tile": "nope", "from": [0, 0], "to": [3, 3]}]})
    ed.check_eq(error["kind"], "unknown_tile", f"the later op's error: {error}")
    # a paint, then a place whose reference resolves to nothing (found at the commit): neither lands
    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": grid, "ops": [
        {"op": "fill", "tile": 1, "from": [0, 0], "to": [3, 3]}, {"op": "place", "prefab": door, "at": [1, 1], "name": "D"},
        {"op": "place", "prefab": door, "at": [2, 1], "values": {"hp": "many"}}]})
    ed.check_eq(error["kind"], "invalid_value", f"a value of the wrong type: {error}")
    ed.check_eq(await objects_of(ed, sid, grid), [], "no object was left")
    ed.check_eq((await ed.call("get_tilemap", scene=sid, entity=layer, include_tiles=True))["cells"], tiles, "nor a painted cell")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Objects"))["count"], 0, "nor the Object Layer the call would have made")
    ed.check_eq(await undo_count(ed, sid), steps, "and no undo step")
    # preview: the plan, nothing written
    preview = await ed.call("edit_tilemap", scene=sid, entity=grid, preview=True, ops=[{"op": "place", "prefab": door, "at": [1, 1], "name": "Ghost"}])
    ed.check_eq([(o["cell"], o.get("name")) for o in preview["objects"]], [([1, 1], "Ghost")], f"the preview lists what it would place: {preview['objects']}")
    ed.check_eq(await objects_of(ed, sid, grid), [], "a preview places nothing")


async def test_place_on_a_grid_of_object_layers_alone(ed: Editor):
    sid = await scene(ed, "OnlyObjects")
    await ed.call("select_scene", scene=sid)
    door = await object_prefab(ed, sid, "Door4", DOOR_LUA)
    await ed.call("run_command", id="gameobject.create.2DObject.objectLayer")
    layer = (await ed.call("get_selection", scene=sid))["entities"][0]["id"]
    read_layer = await ed.call("get_entity", scene=sid, entity=layer)
    ed.check("place op" in read_layer.get("next", ""), f"an Object Layer's read names the place op: {read_layer.get('next')}")
    parent = read_layer.get("parent")
    grid = parent if isinstance(parent, int) else parent["id"]
    placed = await ed.call("edit_tilemap", scene=sid, entity=layer, ops=[{"op": "place", "prefab": door, "at": [3, -2], "values": {"hp": 7}}])
    ed.check_eq([(o["cell"], o["layer"]) for o in placed["objects"]], [([3, -2], "Objects")], f"placed on the existing layer: {placed}")
    read = await ed.call("get_tilemap", scene=sid, entity=grid, include_tiles=True)
    ed.check_eq(read["layers"], [], "the Grid has no Tilemap Layer")
    ed.check_eq([(o["cell"], o["values"]) for o in read["objects"]], [([3, -2], {"hp": 7})], f"its objects: {read}")
    ed.check("objects" not in await ed.call("get_tilemap", scene=sid, entity=grid), "objects only with include_tiles")


# ---------------------------------------------------------------- S106 values and rules

LEVEL_RULES = "assets/art/level.tilerules"
# block_3x3 at the overworld sheet's top-left (4 columns): its nine tiles
BLOCK = {"nw": 0, "n": 1, "ne": 2, "w": 4, "c": 5, "e": 6, "sw": 8, "s": 9, "se": 10}


async def level_rules(ed: Editor) -> None:
    """A Tile Rules asset over the overworld tileset: Solid (collides) drawn by block_3x3, Water (a
    sensor) with no rule, so Water cells get no tile"""
    if (ed.project / LEVEL_RULES).exists():
        return
    await ed.call("tool_groups", enable=["tilemaps"])
    made = await ed.call("edit_tile_rules", path=LEVEL_RULES, output=True,
                         values=[{"name": "Solid", "collision": "solid"}, {"name": "Water", "collision": "sensor"}],
                         layers=[{"name": "Walls", "tileset": TILESET}],
                         template={"name": "block_3x3", "origin": [0, 0], "value": "Solid", "group": "Ground"})
    ed.check(made.get("written"), f"the fixture asset: {made}")


def grid_names(got: dict, top: int | None = None, left: int | None = None) -> dict:
    """(x, y) -> name of a text grid read back through its legend ('.' left out); its corner from its
    rows and columns unless given"""
    top = got["rows"][1] if top is None else top
    left = got["columns"][0] if left is None else left
    out = {}
    for i, line in enumerate(got["lines"]):
        for j, ch in enumerate(line):
            if ch != ".":
                out[(left + j, top - i)] = got["legend"][ch]
    return out


async def test_values_create_from_tile_rules_and_read_back(ed: Editor):
    await level_rules(ed)
    sid = await scene(ed, "Values")
    steps = await undo_count(ed, sid)
    grid = ["SSS", "SSS", "SSS", "...", "WWW"]
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Level"}, tileset=LEVEL_RULES,
                         ops=[{"op": "values", "at": [0, -2], "legend": {"S": "Solid", "W": "Water"}, "grid": grid}])
    ed.check_eq(await undo_count(ed, sid) - steps, 1, "Grid, layers, collider and values: one undo step")
    ed.check(made["created"] and made["layer"]["name"] == "Values", f"the Values layer is the call's layer: {made['layer']}")
    ed.check_eq([layer["name"] for layer in made["rule_layers"]], ["Walls"], "one Rule layer per rule layer")
    ed.check(made["collider"], "a value collides: the Values collider")
    ed.check_eq((made["values_written"], made["clipped_cells"]), (12, 0), "written and clipped counts")
    ed.check_eq(made["grid"]["legend"], {"S": "Solid", "W": "Water"}, f"the call's grid shows values: {made['grid']}")
    # R127: Water has no rule: the Rule layer draws nothing on it, and the result says where to look
    ed.check("edit_tile_rules" in made.get("next", "") and "check" in made.get("next", ""), f"the next hint: {made.get('next')}")
    ed.check("check_level" in made.get("next", ""), f"R127: an applied values op points at check_level: {made.get('next')}")
    ed.check(any(w.startswith("no_tile_for_value") for w in made["warnings"]), f"the warning: {made['warnings']}")

    values, walls = made["layer"]["id"], made["rule_layers"][0]["id"]
    read = await ed.call("get_tilemap", scene=sid, entity=made["grid"]["id"])
    kinds = {layer["name"]: layer for layer in read["layers"]}
    ed.check_eq((kinds["Values"]["kind"], kinds["Walls"]["kind"]), ("values", "rules"), f"the kinds: {read['layers']}")
    ed.check_eq(kinds["Walls"]["value_source"]["id"], values, "the Rule layer reads the Values layer")
    ed.check_eq(kinds["Walls"]["rule_layer"], "Walls", "its rule layer")
    collider = (await ed.call("get_entity", scene=sid, entity=values, components=["tilemapcollider2d", "rigidbody2d"]))["components"]
    ed.check_eq(collider.get("tilemapcollider2d", {}).get("source"), "values", f"the collider reads values: {collider}")

    # the values grid reads back as written (R121)
    terrain = (await ed.call("get_tilemap", scene=sid, entity=values, include_terrain=True))["terrain"]
    written = grid_names({"lines": grid, "legend": {"S": "Solid", "W": "Water"}}, 2, 0)
    ed.check_eq(grid_names(terrain), written, f"include_terrain reads the same grid: {terrain}")

    # the Rule layer reads as its rules draw it: the block's pieces at the corners, edges and centre
    rule = await ed.call("get_tilemap", scene=sid, entity=walls, include_tiles=True)
    ed.check("rects" in rule, "include_tiles carries the tile list")
    tiles = {tuple(e["cell"]): e["tile"] for e in rule["entries"]}
    ed.check_eq({cell: tiles.get(cell) for cell in ((0, 2), (1, 2), (2, 2), (1, 1), (2, 0))},
                {(0, 2): BLOCK["nw"], (1, 2): BLOCK["n"], (2, 2): BLOCK["ne"], (1, 1): BLOCK["c"], (2, 0): BLOCK["se"]}, f"the entries: {rule['entries']}")
    ed.check(not any(cell[1] < 0 for cell in tiles), "nothing on Water or the empty row")
    ed.check_eq(rule["generated_tiles"], 9, "nine generated tiles")
    text = grid_names(rule["grid"])
    ed.check_eq(sorted(text), sorted((x, y) for x in range(3) for y in range(3)), f"the text grid shows the top tile per cell: {rule['grid']}")
    ed.check("rects" not in await ed.call("get_tilemap", scene=sid, entity=walls), "no tile list without include_tiles")
    first = await ed.call_raw("get_tilemap", {"scene": sid, "entity": walls, "image": True}, timeout=60)
    second = await ed.call_raw("get_tilemap", {"scene": sid, "entity": walls, "image": True}, timeout=60)
    ed.check(first.images and second.images, "the Rule layer's image")
    ed.check_eq(hashlib.sha256(first.images[0][0]).hexdigest(), hashlib.sha256(second.images[0][0]).hexdigest(), "the same image bytes (R129)")
    width, height, _ = pngdiff.decode(first.images[0][0])
    # the default region: every cell the rules reach, the values grown by one ring (block_3x3's 3 x 3)
    ed.check_eq((rule["region"], (width, height)), ([-1, -3, 3, 3], (5 * 16, 7 * 16)), "the generated tiles' region")

    # a painted override hides the generated tiles of its cell (R26): the text shows it
    await ed.call("edit_tilemap", scene=sid, entity=walls, ops=[{"op": "set", "cells": [[1, 1, 15]]}])
    painted = await ed.call("get_tilemap", scene=sid, entity=walls, region=[1, 1, 1, 1], include_tiles=True)
    ed.check_eq(painted["cells"], [[1, 1, 15, 0]], "the override")
    ed.check_eq([e["tile"] for e in painted["entries"]], [BLOCK["c"]], "the generated tile stays, hidden")

    await ed.call("undo", scene=sid)
    await ed.call("undo", scene=sid)
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Level"))["count"], 0, "one undo takes the Grid, its layers and the collider")


async def test_values_preview_clipping_and_errors(ed: Editor):
    await level_rules(ed)
    sid = await scene(ed, "ValueErrors")
    steps = await undo_count(ed, sid)
    preview = await ed.call("edit_tilemap", scene=sid, create={"name": "Ghost"}, tileset=LEVEL_RULES, preview=True,
                            ops=[{"op": "values", "value": "Water", "from": [0, 0], "to": [1, 0]}])
    ed.check_eq([layer["name"] for layer in preview["rule_layers"]], ["Walls"], "a preview names the Rule layers it would make")
    ed.check("no_tile_for_value" in " ".join(preview["warnings"]), f"and what they would not draw: {preview['warnings']}")
    ed.check_eq(await undo_count(ed, sid), steps, "a preview writes nothing")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Ghost"))["count"], 0, "and makes no GameObject")

    # R4: under a Level the writes outside its rectangle are dropped and counted
    room = (await ed.call("create_entity", scene=sid, type="empty", name="Room", components=["level"], values={"level": {"size": [4, 2]}}))["entity_id"]
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Clip", "parent": room}, tileset=LEVEL_RULES, cell_size=[1, 1])
    values = made["layer"]["id"]
    await ed.call("wait", frames=2)
    clipped = await ed.call("edit_tilemap", scene=sid, entity=values, ops=[{"op": "values", "value": "Solid", "from": [0, 0], "to": [5, 2]}])
    ed.check_eq((clipped["values_written"], clipped["clipped_cells"]), (8, 10), f"4 x 2 cells inside, 10 outside: {clipped}")
    ed.check("check_level" in clipped.get("next", "") and "Room" in clipped["next"], f"the hint checks the Level holding the layer: {clipped.get('next')}")
    ed.check("check_level" not in preview.get("next", ""), "a preview gets no check_level hint")
    inside = grid_names((await ed.call("get_tilemap", scene=sid, entity=values, include_terrain=True))["terrain"])
    ed.check_eq(sorted(inside), sorted((x, y) for x in range(4) for y in range(2)), f"only the Level's cells hold values: {sorted(inside)}")
    walls = made["rule_layers"][0]["id"]

    base = {"scene": sid}
    kind = await errors_of(ed, "edit_tilemap", {**base, "entity": values, "ops": [{"op": "terrain", "terrain": "Water", "from": [0, 0]}]})
    ed.check_eq(kind["kind"], "values_layer", f"terrain on a Values layer: {kind}")
    ed.check("values" in kind["fix"], f"the fix names the values op: {kind['fix']}")
    kind = await errors_of(ed, "edit_tilemap", {**base, "entity": values, "ops": [{"op": "set", "cells": [[0, 0, 1]]}]})
    ed.check_eq(kind["kind"], "values_layer", f"a tile on a Values layer: {kind}")
    kind = await errors_of(ed, "edit_tilemap", {**base, "entity": walls, "ops": [{"op": "values", "value": "Solid", "cells": [[0, 0]]}]})
    ed.check_eq(kind["kind"], "values_layer", f"values on a Rule layer: {kind}")
    ed.check("Values" in kind["fix"], f"the fix names its Value Source: {kind['fix']}")
    tiles = await ed.call("edit_tilemap", scene=sid, create={"name": "Tiles"}, tileset=TILESET, ops=[{"op": "set", "cells": [[0, 0, 0]]}])
    kind = await errors_of(ed, "edit_tilemap", {**base, "entity": tiles["tilemap"]["id"], "ops": [{"op": "values", "value": "Solid", "cells": [[0, 0]]}]})
    ed.check_eq(kind["kind"], "values_layer", f"values on a tile layer: {kind}")
    ed.check("terrain" in kind["fix"], f"the fix names the terrain op: {kind['fix']}")
    kind = await errors_of(ed, "edit_tilemap", {**base, "entity": values, "ops": [{"op": "values", "value": "Lava", "cells": [[0, 0]]}]})
    ed.check_eq(kind["kind"], "unknown_value", f"unknown_value: {kind}")
    ed.check("Solid" in kind["fix"] and "Water" in kind["fix"], f"the fix lists the values: {kind['fix']}")
    kind = await errors_of(ed, "edit_tilemap", {**base, "entity": values, "ops": [{"op": "values", "grid": "SX", "legend": {"S": "Solid"}}]})
    ed.check_eq(kind["kind"], "unknown_value", f"a grid character outside the legend: {kind}")
    kind = await errors_of(ed, "edit_tilemap", {**base, "create": {"name": "Gone"}, "tileset": "assets/art/none.tilerules"})
    ed.check_eq(kind["kind"], "tile_rules_missing", f"tile_rules_missing: {kind}")
    kind = await errors_of(ed, "edit_tilemap", {**base, "entity": values, "tileset": LEVEL_RULES})
    ed.check_eq(kind["kind"], "invalid_value", f"a .tilerules without create: {kind}")
    ed.check("create" in kind["fix"], f"the fix names create: {kind['fix']}")
    kind = await errors_of(ed, "get_tilemap", {**base, "entity": values, "image": True})
    ed.check_eq(kind["kind"], "values_layer", f"a Values layer draws nothing: {kind}")
    ed.check("Walls" in kind["fix"], f"the fix names its Rule layer: {kind['fix']}")
    # R124 unknown_rule_layer: a Rule layer naming a rule layer its asset lacks reads with the warning
    await ed.call("set_properties", scene=sid, entity=walls, values={"tilemaplayer": {"ruleLayer": "Nope"}})
    read = await ed.call("get_tilemap", scene=sid, entity=walls)
    ed.check(any(w.startswith("unknown_rule_layer") and "Walls" in w for w in read.get("warnings", [])), f"unknown_rule_layer, naming the fix: {read.get('warnings')}")
    await ed.call("undo", scene=sid)


# ---------------------------------------------------------------- S106 Levels (R65, R119, R121, R124, R129; AC22)

async def level_world(ed: Editor, sid: int, name: str, layout: str = "free") -> int:
    made = await ed.call("create_entity", scene=sid, type="empty", name=name)
    world = made["entity"]["id"]
    await ed.call("add_component", scene=sid, entity=world, component="levelworld")
    if layout != "free":
        await ed.call("set_properties", scene=sid, entity=world, values={"levelworld": {"layout": layout}})
    return world


def level_named(result: dict, name: str) -> dict:
    for level in result["levels"]:
        if level["name"] == name:
            return level
    raise AssertionError(f"no Level {name!r} in {[level['name'] for level in result['levels']]}")


async def test_level_ops_add_move_resize_and_the_overview(ed: Editor):
    sid = await scene(ed, "Levels")
    world = await level_world(ed, sid, "World")
    before = await undo_count(ed, sid)
    # sizes in cells of a given cell size, then in world units; one at a place, one beside it
    made = await ed.call("edit_tilemap", scene=sid, entity=world,
                         ops=[{"op": "add_level", "name": "Hall", "size": [80, 44], "cell_size": [0.5, 0.5], "at": [0, 0]},
                              {"op": "add_level", "name": "Kitchen", "size": [40, 22], "beside": {"level": "Hall", "side": "e"}}])
    ed.check_eq(await undo_count(ed, sid), before + 1, "the call is one undo step")
    ed.check_eq(level_named(made, "Hall")["rect"], [0, 0, 40, 22], "80 x 44 cells of half a unit")
    ed.check_eq(level_named(made, "Kitchen")["rect"], [40, 0, 40, 22], "east of Hall")
    ed.check(level_named(made, "Kitchen").get("created"), f"created: {made}")
    ed.check("create" in made.get("next", ""), f"next names how to give it content: {made.get('next')}")
    ed.check_eq(made["warnings"], [], "no overlap")

    overview = await ed.call("get_tilemap", scene=sid, entity=world)
    ed.check_eq(overview["kind"], "levels", "a Level World answers with the overview")
    ed.check_eq(overview["world"]["layout"], "free", "its layout")
    ed.check_eq([level["name"] for level in overview["levels"]], ["Hall", "Kitchen"], "its Levels in sibling order")
    hall = level_named(overview, "Hall")
    ed.check_eq(hall["neighbours"], [{"level": "Kitchen", "side": "e", "span": [0, 22]}], "Hall's neighbour with its span")
    ed.check_eq((hall["depth"], hall["layers"], hall["objects"]), (0, 0, 0), "an empty Level")
    read_world = await ed.call("get_entity", scene=sid, entity=world)
    ed.check("get_tilemap" in read_world.get("next", ""), f"a Level World's read names the overview: {read_world.get('next')}")

    # content: a Grid under Hall, then the counts and the image
    await ed.call("edit_tilemap", scene=sid, create={"name": "Hall Grid", "parent": "Hall"}, tileset=TILESET,
                  ops=[{"op": "set", "cells": [[0, 0, 1], [1, 0, 2]]}])
    hall = level_named(await ed.call("get_tilemap", scene=sid, entity=world), "Hall")
    ed.check_eq((hall["grids"], hall["layers"]), (1, 1), f"Hall holds a Grid and a layer: {hall}")
    first = await ed.call_raw("get_tilemap", {"scene": sid, "entity": world, "image": True}, timeout=60)
    second = await ed.call_raw("get_tilemap", {"scene": sid, "entity": world, "image": True}, timeout=60)
    ed.check(first.images and second.images, "an overview image each")
    ed.check_eq(hashlib.sha256(first.images[0][0]).hexdigest(), hashlib.sha256(second.images[0][0]).hexdigest(), "the same image bytes (R129)")
    info = first.structured["image"]
    width, height, _ = pngdiff.decode(first.images[0][0])
    ed.check_eq((width, height), (info["width"], info["height"]), "the image's reported size")
    ed.check_eq(width, round(80 * info["pixels_per_unit"]), f"both Levels across, one pixel per cell: {info}")

    # move_level by an offset, resize_level in place: the span follows
    moved = await ed.call("edit_tilemap", scene=sid, ops=[{"op": "move_level", "level": "Kitchen", "by": [0, 10]}])
    ed.check_eq(level_named(moved, "Kitchen")["rect"], [40, 10, 40, 22], "moved up 10")
    resized = await ed.call("edit_tilemap", scene=sid, entity="Hall", ops=[{"op": "resize_level", "size": [40, 40]}])
    ed.check_eq(level_named(resized, "Hall")["rect"], [0, 0, 40, 40], "the call's entity is the Level")
    hall = level_named(await ed.call("get_tilemap", scene=sid, entity="Hall"), "Hall")
    ed.check_eq(hall["neighbours"], [{"level": "Kitchen", "side": "e", "span": [10, 32]}], "a Level answers for itself, the span moved")
    ed.check_eq(hall["layers"], 1, "a resize never touches what the Level holds")
    await ed.call("undo", scene=sid)
    hall = level_named(await ed.call("get_tilemap", scene=sid, entity=world), "Hall")
    ed.check_eq(hall["rect"], [0, 0, 40, 22], "one undo takes the resize back")

    # a Level works alone: at the scene's root, no World, no neighbours
    alone = await ed.call("edit_tilemap", scene=sid, ops=[{"op": "add_level", "name": "Attic", "size": [10, 10], "at": [500, 500]}])
    ed.check_eq(level_named(alone, "Attic")["rect"], [500, 500, 10, 10], "at the root")
    read = await ed.call("get_tilemap", scene=sid, entity="Attic")
    ed.check(read["world"] is None and level_named(read, "Attic")["neighbours"] == [], f"alone: {read}")


async def test_level_ops_in_a_linear_world(ed: Editor):
    sid = await scene(ed, "LinearLevels")
    world = await level_world(ed, sid, "Row", "horizontal")
    made = await ed.call("edit_tilemap", scene=sid, entity=world,
                         ops=[{"op": "add_level", "name": "A", "size": [30, 20]}, {"op": "add_level", "name": "B", "size": [10, 20]},
                              {"op": "add_level", "name": "C", "size": [20, 20], "beside": {"level": "A", "side": "e"}}])
    read = await ed.call("get_tilemap", scene=sid, entity=world)
    ed.check_eq([(level["name"], level["rect"][0]) for level in read["levels"]], [("A", 0), ("C", 30), ("B", 50)],
                f"appended, then C right after A with B laid out after it: {made}")
    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "ops": [{"op": "add_level", "size": [5, 5], "beside": {"level": "A", "side": "n"}}]})
    ed.check_eq(error["kind"], "invalid_value", f"a Horizontal World takes e and w only: {error}")
    ed.check("e or w" in error["message"], f"it says which: {error}")
    reordered = await ed.call("edit_tilemap", scene=sid, ops=[{"op": "move_level", "level": "A", "at": [60, 0]}])
    read = await ed.call("get_tilemap", scene=sid, entity=world)
    ed.check_eq([level["name"] for level in read["levels"]], ["C", "B", "A"], f"dropped past the others: reordered ({reordered})")


async def test_level_errors_overlap_rollback_and_preview(ed: Editor):
    sid = await scene(ed, "LevelErrors")
    world = await level_world(ed, sid, "W")
    await ed.call("edit_tilemap", scene=sid, entity=world, ops=[{"op": "add_level", "name": "Room", "size": [40, 22], "at": [0, 0]}])
    count = await undo_count(ed, sid)

    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "ops": [{"op": "move_level", "level": "Nope", "by": [1, 0]}]})
    ed.check_eq(error["kind"], "unknown_level", f"unknown_level: {error}")
    ed.check("Room" in error["fix"], f"the fix lists the Levels: {error['fix']}")
    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "ops": [{"op": "add_level", "size": [4, 4], "beside": {"level": "W", "side": "e"}}]})
    ed.check_eq(error["kind"], "unknown_level", f"a Level World is no Level to stand beside: {error}")

    # an overlap: a warning, or with strict the op's failure
    warned = await ed.call("edit_tilemap", scene=sid, entity=world, ops=[{"op": "add_level", "name": "Over", "size": [40, 22], "at": [10, 0]}])
    ed.check(any(w.startswith("level_overlap") for w in warned["warnings"]), f"level_overlap as a warning: {warned['warnings']}")
    ed.check_eq(level_named(warned, "Over")["rect"], [10, 0, 40, 22], "made all the same")
    await ed.call("undo", scene=sid)
    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": world,
                                                 "ops": [{"op": "add_level", "name": "Over", "size": [40, 22], "at": [10, 0], "strict": True}]})
    ed.check_eq(error["kind"], "level_overlap", f"level_overlap with strict: {error}")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Over"))["count"], 0, "strict wrote nothing")

    # a failing later op rolls the earlier ones back
    await ed.check_error("edit_tilemap", scene=sid, entity=world, contains="unknown_level",
                         ops=[{"op": "add_level", "name": "Kept", "size": [5, 5], "at": [100, 0]}, {"op": "resize_level", "level": "Ghost", "size": [1, 1]}])
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Kept"))["count"], 0, "the first op was rolled back")
    ed.check_eq(await undo_count(ed, sid), count, "and no undo entry")

    # preview: the result, nothing written
    shown = await ed.call("edit_tilemap", scene=sid, entity=world, preview=True,
                          ops=[{"op": "add_level", "name": "Maybe", "size": [40, 22], "beside": {"level": "Room", "side": "n"}}])
    ed.check(shown["preview"] and level_named(shown, "Maybe")["rect"] == [0, 22, 40, 22], f"the preview's result: {shown}")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Maybe"))["count"], 0, "no GameObject")
    ed.check_eq(await undo_count(ed, sid), count, "no undo entry")

    # the Level ops run alone, and take none of a Grid's arguments
    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "entity": world,
                                                 "ops": [{"op": "add_level", "size": [5, 5], "at": [0, 50]}, {"op": "set", "cells": [[0, 0, 0]]}]})
    ed.check_eq(error["kind"], "invalid_value", f"mixed ops: {error}")
    error = await errors_of(ed, "edit_tilemap", {"scene": sid, "ops": [{"op": "add_level", "size": [5, 5]}], "entity": world})
    ed.check("at" in error["fix"], f"a Free World needs at or beside: {error}")


# ---------------------------------------------------------------- S106 O2: the agent loop (AC27)

SCREEN_PNG = "assets/art/screen.png"
SCREEN_TILESET = "assets/art/screen.tileset"
SCREEN_RULES = "assets/art/screen.tilerules"
SCREEN_DOOR_LUA = """local ScreenDoor = { properties = { { name = "locked", type = "bool", default = true } } }
return ScreenDoor
"""
# the Switch's door is a required reference to a GameObject carrying the ScreenDoor script
SCREEN_SWITCH_LUA = """local ScreenSwitch = {
    properties = {
        { name = "door", type = "ScreenDoor", required = true, gizmo = "link" },
    }
}
return ScreenSwitch
"""
SCREEN_COLUMNS, SCREEN_ROWS = 40, 22
# cells: two rows of ground, a wall at each side, three platforms (two thick, one thin)
SCREEN_PLATFORMS = [(8, 15, 6, 7), (22, 30, 11, 12), (12, 18, 16, 16)]
# a cell above the ground or a platform for each object: the Switch opens the Exit Door
SCREEN_OBJECTS = {(4, 2): "S", (36, 2): "E", (11, 8): "d", (26, 13): "d", (15, 17): "d"}


def screen_solid(x: int, y: int) -> bool:
    if y <= 1 or x in (0, SCREEN_COLUMNS - 1):
        return True
    return any(x0 <= x <= x1 and y0 <= y <= y1 for x0, x1, y0, y1 in SCREEN_PLATFORMS)


def screen_grid(cell) -> list:
    """A 40 x 22 text grid, top row first (its bottom-left corner is cell (0, 0)): cell(x, y) -> char"""
    return ["".join(cell(x, y) for x in range(SCREEN_COLUMNS)) for y in range(SCREEN_ROWS - 1, -1, -1)]


async def test_agent_level_loop(ed: Editor):
    """O2 (AC27): from a project with a tile sheet and two prefabs with scripts, an agent's sequence of
    at most 8 MCP calls builds and verifies a 40 x 22 platformer screen: the logic as values, the art
    by rules from a template, the collider, five objects of which one references another by name,
    check_level PASS and a get_tilemap read-back. Cells only (no world-coordinate arithmetic), no
    screenshot; each call takes what it needs from the results before it."""
    # the project the agent starts from (not counted): a tile sheet and two prefabs with scripts
    sid = await scene(ed, "Screen")
    write_sheet(ed, SCREEN_PNG, 16, 4, 4)
    door = await object_prefab(ed, sid, "ScreenDoor", SCREEN_DOOR_LUA)
    switch = await object_prefab(ed, sid, "ScreenSwitch", SCREEN_SWITCH_LUA)
    steps = await undo_count(ed, sid)

    calls: list = []

    async def agent(tool: str, **args) -> "CallResult":
        calls.append(tool)
        result = await ed.call_raw(tool, args, timeout=120)
        ed.check(not result.is_error, f"call {len(calls)} {tool}: {result.text[:600]}")
        return result

    # 1: the Tile Rules and check tools
    await agent("tool_groups", enable=["tilemaps"])
    # 2: the sheet becomes a tileset
    sliced = (await agent("edit_tileset", path=SCREEN_TILESET, output=True,
                          sources=[{"texture": SCREEN_PNG, "tile_size": [16, 16], "skip_empty": False}])).structured
    ed.check(sliced.get("written") or (ed.project / SCREEN_TILESET).exists(), f"the tileset: {sliced}")
    # 3, 4: the art by rules: one Solid value drawn by block_3x3 from the sheet's top-left tile; a preview, then the write
    rules = {"path": SCREEN_RULES, "values": [{"name": "Solid", "collision": "solid"}],
             "layers": [{"name": "Walls", "tileset": SCREEN_TILESET}],
             "template": {"name": "block_3x3", "origin": [0, 0], "value": "Solid", "group": "Ground"}}
    preview = await agent("edit_tile_rules", **rules)
    ed.check_eq(preview.structured["validation"]["verdict"], "PASS", f"the preview's validation: {preview.structured['validation']}")
    ed.check(preview.images and "output" in preview.structured.get("next", ""), f"a preview with its sample image says how to write: {preview.structured.get('next')}")
    ed.check(not (ed.project / SCREEN_RULES).exists(), "the preview wrote nothing")
    written = (await agent("edit_tile_rules", **rules, output=True)).structured
    ed.check_eq(written.get("written"), SCREEN_RULES, f"the Tile Rules asset: {written}")
    # 5: the screen: a Level of 40 x 22 cells
    level = (await agent("edit_tilemap", scene=sid, ops=[{"op": "add_level", "name": "Screen", "size": [SCREEN_COLUMNS, SCREEN_ROWS],
                                                          "cell_size": [1, 1], "at": [0, 0]}])).structured
    ed.check_eq([lv["name"] for lv in level["levels"]], ["Screen"], f"the Level: {level}")
    # 6: in the Level, the Grid from the Tile Rules (Values layer, Rule layer, collider), the logic as
    # values and the five objects, the Switch's door given by the Exit Door's name
    values = screen_grid(lambda x, y: "#" if screen_solid(x, y) else ".")
    objects = screen_grid(lambda x, y: SCREEN_OBJECTS.get((x, y), "."))
    made = (await agent("edit_tilemap", scene=sid, create={"name": "Screen Map", "parent": "Screen"}, tileset=SCREEN_RULES, cell_size=[1, 1], ops=[
        {"op": "values", "at": [0, 0], "legend": {"#": "Solid"}, "grid": values},
        {"op": "place", "layer": "Objects", "at": [0, 0], "grid": objects,
         "legend": {"S": {"prefab": switch, "name": "Switch", "values": {"door": "Exit Door"}},
                    "E": {"prefab": door, "name": "Exit Door"}, "d": door}}])).structured
    solid_cells = sum(screen_solid(x, y) for x in range(SCREEN_COLUMNS) for y in range(SCREEN_ROWS))
    ed.check_eq((made["values_written"], made["clipped_cells"]), (solid_cells, 0), "every value inside the Level")
    ed.check_eq([layer["name"] for layer in made["rule_layers"]], ["Walls"], "the Rule layer")
    ed.check(made["collider"], "Solid collides: the Values collider")
    ed.check_eq(sorted(tuple(o["cell"]) for o in made["objects"]), sorted(SCREEN_OBJECTS), f"five objects at their cells: {made['objects']}")
    ed.check(not any(w.startswith("no_tile_for_value") for w in made["warnings"]), f"the rules draw every value: {made['warnings']}")
    hint = made.get("next", "")
    ed.check_eq(hint.count("check_level"), 1, f"one check_level hint for the values and the objects: {hint}")
    # 7: the check the result points at, with the arguments it names
    check_args = json.loads(hint[hint.index("check_level") + len("check_level"):].split(" (")[0])
    checked = (await agent("check_level", **check_args)).structured
    ed.check_eq(checked["scope"].get("entity", {}).get("name"), "Screen", f"the hint checks the Level: {check_args}")
    ed.check_eq((checked["verdict"], checked["findings"]), ("PASS", []), f"the level checks: {checked}")
    # 8: the read-back: the values as written, the layers, and the objects with the reference
    read = (await agent("get_tilemap", scene=sid, entity=made["grid"]["id"], layer="Values", include_terrain=True, include_tiles=True)).structured
    ed.check_eq(grid_names(read["terrain"]), grid_names({"lines": values, "legend": {"#": "Solid"}}, SCREEN_ROWS - 1, 0), "the values read back")
    ed.check_eq(sorted((layer["name"], layer["kind"]) for layer in read["layers"]), [("Values", "values"), ("Walls", "rules")], f"the layers: {read['layers']}")
    placed = {tuple(o["cell"]): o for o in read["objects"]}
    ed.check_eq(sorted(placed), sorted(SCREEN_OBJECTS), "the objects read back at their cells")
    ed.check_eq(placed[(4, 2)]["values"].get("door", {}).get("id"), placed[(36, 2)]["entity"]["id"], f"the Switch opens the Exit Door: {placed[(4, 2)]}")

    ed.check(len(calls) <= 8, f"O2: at most 8 calls, made {len(calls)}: {calls}")
    ed.check("screenshot" not in calls, "no screenshot")
    ed.check_eq(await undo_count(ed, sid) - steps, 2, "the Level, then the Grid with its values and objects: two undo steps")
