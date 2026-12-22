"""S50 AC13 (docs/specs/S50-grid-tilemap.md R63-R70): the Tile Palette and the Tileset Editor,
driven like a person (xdotool in the harness's Xvfb, aimed where find_ui_item and the scene
screenshot's view_rect_in_window say things are drawn) on an isolated editor: a Grid created from
GameObject > 2D Object > Tilemap, tiles chosen in the palette, paint, box, flood, erase, pick,
terrain painting, Esc cancelling a stroke, the undo step names; the Tileset Editor painting
peering values and applying a template; S106 AC25: the Tile Rules window building a rule by clicks,
undo, a drag reorder, a delete that asks with its counts, the template, terrain-set and remap dialogs,
the window docked beside the Scene view, and Edit Rules from the Layer Inspector. The screenshots go to
$JE_EVIDENCE_DIR (else the scratch directory for s50/, build/test-results/evidence for s106/).
"""

from __future__ import annotations

import json
import os
from pathlib import Path

import harness
import pngdiff
import ui_input
from harness import Editor, skip

CI = True
EDITOR = {"create": True, "name": "TilePaletteEditor", "xvfb": "harness", "ui_probe": True}
TIMEOUT = 900

CELL = 16
ZOOM = 0.5
TILESET = "assets/art/overworld.tileset"
STATE: dict = {}
PALETTE = "Tile Palette"
EDITOR_WINDOW = "Tileset Editor"


def evidence(ed: Editor) -> Path:
    folder = Path(os.environ.get("JE_EVIDENCE_DIR") or ed.scratch.root) / "s50"
    folder.mkdir(parents=True, exist_ok=True)
    return folder


async def shot(ed: Editor, name: str) -> None:
    await ed.screenshot("editor", evidence(ed) / f"{name}.png", focus=False, max_width=0)


def ui(ed: Editor) -> ui_input.Ui:
    if "ui" not in STATE:
        STATE["ui"] = ui_input.for_editor(ed)
    return STATE["ui"]


async def click_item(ed: Editor, label: str, window: str | None = PALETTE) -> None:
    await ui(ed).click_revealed(label, window)


def write_sheet(ed: Editor) -> None:
    """A 4 x 4 sheet of opaque 16 px tiles, each with its own colour (index in the red channel)"""
    tile, cols, rows = CELL, 4, 4
    data = bytearray()
    for y in range(tile * rows):
        for x in range(tile * cols):
            index = (y // tile) * cols + (x // tile)
            data.extend([(40 + index * 13) & 255, (200 - index * 7) & 255, index * 3 & 255, 255])
    path = ed.project / "assets" / "art" / "tiles.png"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pngdiff.encode(tile * cols, tile * rows, bytes(data)))


async def cells(ed: Editor) -> list:
    got = await ed.call("get_tilemap", scene=STATE["scene"], entity=STATE["layer"], include_tiles=True, limit=4000)
    return [tuple(c[:3]) for c in got.get("cells", [])]


async def tile_at(ed: Editor, x: int, y: int) -> int | None:
    for cx, cy, tile in await cells(ed):
        if cx == x and cy == y:
            return tile
    return None


async def undo_names(ed: Editor) -> list[str]:
    got = await ed.call("get_undo_history", scene=STATE["scene"], scope="scene", limit=200)
    return [entry["name"] for entry in reversed(got["entries"])]


async def scene_rect(ed: Editor) -> dict:
    """The Scene view's rect, read once: each test asks, so one failing does not break the next"""
    if "rect" not in STATE:
        result = await ed.call_raw("screenshot", {"view": "scene", "scene": STATE["scene"], "max_width": 0})
        STATE["rect"] = result.structured["view_rect_in_window"]
    return STATE["rect"]


def cell_point(ed: Editor, rect: dict, col: float, row: float) -> tuple[int, int]:
    """The window pixel of a cell's centre: the Scene view's centre shows CENTER at 0.5 world
    units per pixel"""
    wx = (col + 0.5) * CELL
    wy = (row + 0.5) * CELL
    x = rect["width"] / 2 + (wx - STATE["center"][0]) / ZOOM
    y = rect["height"] / 2 - (wy - STATE["center"][1]) / ZOOM
    return ui(ed).at(rect, (x, y))


async def choose_tile(ed: Editor, col: int, row: int) -> None:
    item = await ui(ed).reveal("##grid", PALETTE)
    rect = item.get("rect", item)
    scale = (CELL * 2 + 1)   # the palette's 2x zoom and its one-pixel gap
    await ui(ed).click(ui(ed).at(rect, ((col + 0.5) * scale, (row + 0.5) * scale)))


async def close_tileset_editor(ed: Editor) -> None:
    """The Tileset Editor's title-bar close button, when its window is open; then it is gone, so a
    Scene-view screenshot after it shows the view whatever ran before"""
    items = [i for i in (await ed.call("find_ui_item", label="#CLOSE", window=EDITOR_WINDOW)).get("items", []) if i.get("visible", True)]
    if not items:
        return
    await ui(ed).click(ui(ed).centre(items[0]["rect"]))
    await ui_input.frames(ed, 4)
    left = (await ed.call("find_ui_item", label="#CLOSE", window=EDITOR_WINDOW)).get("items", [])
    ed.check(not left, f"the Tileset Editor closed: {left}")


async def tool(ed: Editor, name: str) -> None:
    await click_item(ed, f"###tool_{name}")


REST_FRAMES = 40


def scene_renders(ed: Editor) -> int:
    """The selected Scene view's redraws so far (the UI probe's running count)"""
    return int(ed.ui_probe_state().get("counts", {}).get("scene.renders", 0))


async def rest_renders(ed: Editor) -> int:
    """The Scene view's redraws over REST_FRAMES editor frames with no input, after the frames a
    change keeps drawing (App's RENDER_SETTLE_FRAMES, 30)"""
    await ui_input.frames(ed, 40)
    before = scene_renders(ed)
    await ui_input.frames(ed, REST_FRAMES)
    return scene_renders(ed) - before


async def project_steps(ed: Editor, name: str) -> int:
    """The project history's steps named `name` (the Tileset Editor's writes)"""
    got = await ed.call("get_undo_history", scope="project", limit=500)
    return sum(1 for entry in got["entries"] if entry["name"].startswith(name))


async def drag_held(ed: Editor, start: tuple[int, int], end: tuple[int, int], steps: int = 10) -> int:
    """A drag a frame per step: how many times the .tileset changed on disk before the release"""
    path = ed.project / TILESET
    seen, writes = path.read_bytes(), 0
    await ui(ed).press(start)
    for k in range(1, steps + 1):
        ui(ed).xdo("mousemove", str(int(start[0] + (end[0] - start[0]) * k / steps)), str(int(start[1] + (end[1] - start[1]) * k / steps)))
        await ui_input.frames(ed, 2)
        now = path.read_bytes()
        writes += now != seen
        seen = now
    await ui(ed).release()
    return writes


async def type_held(ed: Editor, text: str) -> int:
    """Types into the active field a key at a time, then Return: how many times the .tileset
    changed on disk before the Return"""
    path = ed.project / TILESET
    seen, writes = path.read_bytes(), 0
    await ui(ed).key("ctrl+a")
    for char in text:
        await ui(ed).type(char)
        await ui_input.frames(ed, 2)
        now = path.read_bytes()
        writes += now != seen
        seen = now
    await ui(ed).key("Return")
    return writes


def tile_doc(ed: Editor, tile: int) -> dict:
    doc = json.loads((ed.project / TILESET).read_text())
    return next((t for t in doc["tiles"] if t["id"] == tile), {})


async def probe(ed: Editor, name: str, frames: int = 60) -> list:
    """The UI probe rect [x0, y0, x1, y1] of `name` once the editor draws it whole (scrolled to when
    its window's edge clips it)"""
    return await ui(ed).wait_probe(name, frames)


def overlay_cells(ed: Editor) -> int | None:
    """How many cells the Scene tool's grid overlay outlined in the last frame (its probe name)"""
    for name in ed.ui_items():
        if name.startswith("tilemap.overlay.cells."):
            return int(name.rsplit(".", 1)[1])
    return None


async def layer_alpha(ed: Editor, layer: int) -> float:
    """The alpha the layer draws with: its tint times Focus On's dim (TilemapSystem)"""
    got = await ed.call("get_entity", scene=STATE["scene"], entity=layer, components=["mesh"])
    color = harness.find_key(got, "baseColorFactor", "submeshes[0].material.baseColorFactor")
    ed.check(isinstance(color, list) and len(color) == 4, f"the layer's colour: {json.dumps(got)[:600]}")
    return float(color[3])


async def test_create_grid_and_palette(ed: Editor):
    if not ed._xvfb or not ed._xvfb.display:
        skip("needs the harness Xvfb")
    await ed.call("tool_groups", enable=["tilemaps", "editor_ux", "assets_pipeline"])
    write_sheet(ed)
    made = await ed.call("edit_tileset", path=TILESET, output=True, sources=[{"texture": "assets/art/tiles.png", "tile_size": [CELL, CELL], "skip_empty": False}],
                         terrain_sets=[{"name": "Ground", "mode": "sides", "terrains": [{"name": "Water", "color": "#3a6fd8"}], "template": "sides_16", "origin": 0}])
    ed.check_eq(made["report"]["verdict"], "PASS", "the fixture tileset's coverage")
    sid = (await ed.call("create_scene", name="Palette", type="2d"))["scene"]["id"]
    STATE["scene"] = sid
    await ed.call("select_scene", scene=sid)
    await ed.call("run_command", id="gameobject.create.2DObjectTilemap.rectangular")
    selection = await ed.call("get_selection", scene=sid)
    ed.check(len(selection["entities"]) == 1, f"the created Tilemap is selected: {selection}")
    layer = selection["entities"][0]["id"]
    STATE["layer"] = layer
    got = await ed.call("get_entity", scene=sid, entity=layer)
    ed.check("tilemaplayer" in got["components"], f"a Tilemap Layer was created: {list(got['components'])}")
    parent = got.get("parent")
    STATE["grid"] = parent if isinstance(parent, int) else parent["id"] if parent else None
    grid = await ed.call("get_entity", scene=sid, entity=STATE["grid"])
    ed.check("grid" in grid["components"], f"its parent is the Grid: {grid}")
    names = await undo_names(ed)
    ed.check(len([n for n in names if "Tilemap" in n or "Grid" in n]) == 1, f"one undo step for Grid and child: {names}")
    await ed.call("set_properties", scene=sid, entity=layer, values={"tilemaplayer": {"tileset": TILESET}})
    await ed.call("run_command", id="window.tilePalette")
    STATE["center"] = (64.0, 64.0)
    await ed.call("set_scene_camera", scene=sid, center=[64, 64], zoom=ZOOM)
    ui(ed).focus()
    await ui_input.frames(ed, 6)
    await shot(ed, "palette-window")
    # what the editor draws at rest with no tile tool up (test_scene_view_rests_with_a_tool_up)
    STATE["rest_renders"] = await rest_renders(ed)


async def test_paint_erase_pick(ed: Editor):
    await choose_tile(ed, 1, 0)   # tile 1 (the sheet's second tile of the top row)
    rect = await scene_rect(ed)
    await ui(ed).click(cell_point(ed, rect, 2, 2))
    ed.check_eq(await tile_at(ed, 2, 2), 1, "Paint wrote the chosen tile")
    names = await undo_names(ed)
    ed.check_eq(names[-1], "Paint Tiles", f"the stroke's step: {names}")
    await shot(ed, "scene-painted")

    # Shift erases with Paint
    await ui(ed).click(cell_point(ed, rect, 3, 2), modifier="shift")
    await ui(ed).click(cell_point(ed, rect, 2, 2), modifier="shift")
    ed.check_eq(await tile_at(ed, 2, 2), None, "Shift erased the cell")
    ed.check_eq((await undo_names(ed))[-1], "Erase Tiles", "Erase Tiles")

    await ui(ed).click(cell_point(ed, rect, 2, 2))
    await tool(ed, "Eraser")
    await ui(ed).click(cell_point(ed, rect, 2, 2))
    ed.check_eq(await tile_at(ed, 2, 2), None, "the Eraser tool erased it")

    # the Picker takes a cell's tile as the brush and hands over to Paint
    await tool(ed, "Paint")
    await choose_tile(ed, 2, 1)   # tile 6
    await ui(ed).click(cell_point(ed, rect, 5, 5))
    ed.check_eq(await tile_at(ed, 5, 5), 6, "painted tile 6")
    await choose_tile(ed, 0, 0)
    await tool(ed, "Picker")
    await ui(ed).click(cell_point(ed, rect, 5, 5))     # picks tile 6
    await ui(ed).click(cell_point(ed, rect, 6, 5))     # Paint, with the picked tile
    ed.check_eq(await tile_at(ed, 6, 5), 6, "the picked tile was painted")
    # Ctrl picks from any tool
    await tool(ed, "Paint")
    await choose_tile(ed, 0, 0)
    await ui(ed).click(cell_point(ed, rect, 5, 5), modifier="ctrl")  # picks tile 6 again
    await ui(ed).click(cell_point(ed, rect, 7, 5))
    ed.check_eq(await tile_at(ed, 7, 5), 6, "Ctrl picked the cell's tile")
    await shot(ed, "scene-picked")


async def test_box_and_flood(ed: Editor):
    rect = await scene_rect(ed)
    await tool(ed, "Box")
    await choose_tile(ed, 3, 0)   # tile 3
    await ui(ed).drag(cell_point(ed, rect, 1, 1), cell_point(ed, rect, 3, 3))
    tiles = await cells(ed)
    box = {(x, y) for x in range(1, 4) for y in range(1, 4)}
    ed.check(box.issubset({(x, y) for x, y, t in tiles if t == 3}), f"the box filled 3 x 3: {tiles}")
    ed.check_eq((await undo_names(ed))[-1], "Box Fill", "Box Fill's step")
    await shot(ed, "scene-box")

    await tool(ed, "Flood")
    await choose_tile(ed, 0, 1)   # tile 4
    await ui(ed).click(cell_point(ed, rect, 2, 2))
    tiles = await cells(ed)
    ed.check(box.issubset({(x, y) for x, y, t in tiles if t == 4}), f"the flood replaced the box's tile: {tiles}")
    ed.check_eq((await undo_names(ed))[-1], "Flood Fill", "Flood Fill's step")


async def test_esc_cancels_a_stroke(ed: Editor):
    rect = await scene_rect(ed)
    await tool(ed, "Paint")
    await choose_tile(ed, 1, 1)   # tile 5
    before = await cells(ed)
    names = await undo_names(ed)
    start, end = cell_point(ed, rect, 9, 9), cell_point(ed, rect, 12, 9)
    await ui(ed).press(start)
    await ui(ed).move(end)
    ed.check((10, 9, 5) in await cells(ed) or (11, 9, 5) in await cells(ed), "the stroke previews live")
    await ui(ed).key("Escape")
    await ui(ed).release()
    await ui_input.frames(ed, 4)
    ed.check_eq(sorted(await cells(ed)), sorted(before), "Esc restored the cells")
    ed.check_eq(await undo_names(ed), names, "and left no undo step")


async def test_terrain_painting(ed: Editor):
    rect = await scene_rect(ed)
    await click_item(ed, "Terrains")
    await click_item(ed, "Water")
    await ui(ed).click(cell_point(ed, rect, 10, 2))
    got = await ed.call("get_tilemap", scene=STATE["scene"], entity=STATE["layer"], include_terrain=True, region=[10, 2, 10, 2])
    terrain = got.get("terrain", {})
    ed.check_eq(terrain.get("lines"), ["W"], f"the clicked cell's terrain plane holds Water: {terrain}")
    ed.check_eq(terrain.get("legend"), {"W": "Water"}, "W is Water")
    ed.check_eq((await undo_names(ed))[-1], "Paint Terrain", "Paint Terrain's step")
    await click_item(ed, "None")
    await shot(ed, "scene-terrain")


async def test_each_layout_from_the_menu_and_its_overlay(ed: Editor):
    """R63: each menu row makes its layout; R65: the overlay is drawn on it (the screenshots, AC13),
    before the Tileset Editor's window opens over the Scene view"""
    sid = STATE["scene"]
    await close_tileset_editor(ed)
    await ed.call("focus_window", window="scene")
    rect = await scene_rect(ed)
    await tool(ed, "Paint")
    for command, layout, axis in (("isometric", "isometric", None), ("isometricStaggered", "isometric_staggered", None),
                                  ("hexagonalPointyTop", "hexagon", "y"), ("hexagonalFlatTop", "hexagon", "x")):
        await ed.call("run_command", id=f"gameobject.create.2DObjectTilemap.{command}")
        layer = (await ed.call("get_selection", scene=sid))["entities"][0]["id"]
        made = await ed.call("get_entity", scene=sid, entity=layer)
        parent = made.get("parent")
        grid = (await ed.call("get_entity", scene=sid, entity=parent if isinstance(parent, int) else parent["id"]))["components"]["grid"]
        ed.check_eq(grid["layout"], layout, f"{command}'s Grid layout")
        if axis:
            ed.check_eq(grid["staggerAxis"], axis, f"{command}'s stagger axis")
        await ed.call("set_properties", scene=sid, entity=layer, values={"tilemaplayer": {"tileset": TILESET}})
        await ui_input.frames(ed, 4)
        await ui(ed).move(cell_point(ed, rect, 4, 4))
        await ui_input.frames(ed, 4)
        await shot(ed, f"overlay-{command}")


async def test_tileset_editor_peering_and_template(ed: Editor):
    try:
        await ed.call("run_command", id="window.tilesetEditor", payload=TILESET)
        await ui_input.frames(ed, 6)
        await shot(ed, "tileset-editor")
        tiles = (await ui(ed).reveal("##tiles", EDITOR_WINDOW))["rect"]
        step = CELL * 2 + 1   # the grid's 2x zoom and its one-pixel gap

        def peering_n() -> object:
            doc = json.loads((ed.project / TILESET).read_text())
            return next(t for t in doc["tiles"] if t["id"] == 1)["terrain"]["peering"]["n"]

        # tile 1 of sides_16 has its north side: the painter turns that region to None
        original = peering_n()
        ed.check(original != "none", f"the fixture's tile 1 has a north side: {original}")
        await ui(ed).click(ui(ed).at(tiles, (step * 1.5, step * 0.5)))
        await ui_input.frames(ed, 4)
        await click_item(ed, "None##paintNone", EDITOR_WINDOW)
        canvas = (await ui(ed).reveal("##peeringCanvas", EDITOR_WINDOW))["rect"]
        await ui(ed).click(ui(ed).at(canvas, (canvas["width"] / 2, canvas["height"] / 6)))   # the 3 x 3 painter's north region
        await ui_input.frames(ed, 4)
        ed.check_eq(peering_n(), "none", "the painter wrote the peering value")
        await shot(ed, "tileset-editor-peering")

        # the template's origin is the selected tile; applying it from tile 0 restores tile 1's north
        tiles = (await ui(ed).reveal("##tiles", EDITOR_WINDOW))["rect"]
        await ui(ed).click(ui(ed).at(tiles, (step * 0.5, step * 0.5)))
        await ui_input.frames(ed, 4)
        await click_item(ed, "Apply Terrain Template...", EDITOR_WINDOW)
        dialog = None
        for _ in range(200):
            dialog = (await ed.call("editor_status")).get("dialog")
            if dialog:
                break
            await ui_input.frames(ed, 3)
        ed.check(dialog, "the template modal opened")
        ed.check("template" in {f["name"] for f in dialog.get("fields", [])}, f"its fields: {dialog}")
        await ed.call("respond_dialog", choice="ok", values={"template": "Sides 16 (4x4)", "terrain": "Water"})
        still_open = None
        for _ in range(40):
            still_open = (await ed.call("editor_status")).get("dialog")
            if not still_open:
                break
            await ui_input.frames(ed, 3)
        ed.check(not still_open, f"Apply closed the dialog: {still_open}")
        ed.check_eq(peering_n(), original, "the template assigned the peering values again")
        await shot(ed, "tileset-editor-template")
    finally:
        # the window floats over the Scene view: a later test's screenshots must not show it
        await close_tileset_editor(ed)


async def close_window(ed: Editor, window: str) -> None:
    """A floating window's title-bar close button, when it is open"""
    items = [i for i in (await ed.call("find_ui_item", label="#CLOSE", window=window)).get("items", []) if i.get("visible", True)]
    if items:
        await ui(ed).click(ui(ed).centre(items[0]["rect"]))
        await ui_input.frames(ed, 4)


async def test_tileset_editor_fields_commit_once(ed: Editor):
    """R67, R70: the fields read the document every frame; one held across frames (a drag, a
    slider, typing, the Color window open on a colour field) shows its edited value until it is
    let go, then writes the file once, one undo step (a drag never wrote; a slider, a colour or a
    keystroke wrote the file every frame, which the undo history merged into one step)"""
    path = ed.project / TILESET
    doc = json.loads(path.read_text())
    doc["property_schema"] = [{"name": "speed", "type": "float"}, {"name": "tint", "type": "color", "default": "#808080ff"}]
    path.write_text(json.dumps(doc, indent=2))
    await ed.call("sync_files", paths=[TILESET])
    try:
        await ed.call("run_command", id="window.tilesetEditor", payload=TILESET)
        await ui_input.frames(ed, 6)
        tiles = (await ui(ed).reveal("##tiles", EDITOR_WINDOW))["rect"]
        step = CELL * 2 + 1
        await ui(ed).click(ui(ed).at(tiles, (step * 2.5, step * 0.5)))   # tile 2
        await ui_input.frames(ed, 4)
        # each field's outcome, checked together at the end: one field failing does not hide the next
        wrong: list[str] = []

        def expect(ok: bool, what: str) -> None:
            if not ok:
                wrong.append(what)

        # Probability: a drag
        before = await project_steps(ed, "Set Probability")
        item = (await ui(ed).reveal("Probability##probability", EDITOR_WINDOW))["rect"]
        start = ui(ed).at(item, (item["width"] * 0.3, item["height"] / 2))
        writes = await drag_held(ed, start, (start[0] + 60, start[1]))
        await ui_input.frames(ed, 4)
        expect(writes == 0, f"the probability drag wrote the file {writes} time(s) while held")
        expect(tile_doc(ed, 2).get("probability", 1.0) > 1.2, f"the drag wrote the probability: {tile_doc(ed, 2)}")
        expect((n := await project_steps(ed, "Set Probability") - before) == 1, f"one undo step for the drag: {n}")

        # Offset and Navigation Area: typed (each keystroke wrote)
        for label, text, name, key, want in (("Offset##offset", "12", "Set Tile Offset", "offset", [12, 0]),
                                             ("Navigation Area##navArea", "34", "Set Navigation Area", "nav_area", 34)):
            before = await project_steps(ed, name)
            x0, y0, x1, y1 = await probe(ed, f"tilesetEditor.{label}")
            await ui(ed).click(ui(ed).at([x0 + (x1 - x0) * 0.1, (y0 + y1) / 2]))
            writes = await type_held(ed, text)
            await ui_input.frames(ed, 4)
            expect(writes == 0, f"typing {label} wrote the file {writes} time(s) before Return")
            expect(tile_doc(ed, 2).get(key) == want, f"{label} typed: {tile_doc(ed, 2).get(key)}")
            expect((n := await project_steps(ed, name) - before) == 1, f"one undo step for typing {label}: {n}")

        # Alpha Threshold: a slider dragged
        before = await project_steps(ed, "Set Alpha Threshold")
        item = (await ui(ed).reveal("Alpha Threshold##threshold", EDITOR_WINDOW))["rect"]
        y = item["height"] / 2
        writes = await drag_held(ed, ui(ed).at(item, (item["width"] * 0.1, y)), ui(ed).at(item, (item["width"] * 0.4, y)))
        await ui_input.frames(ed, 4)
        expect(writes == 0, f"the slider wrote the file {writes} time(s) while held")
        threshold = tile_doc(ed, 2).get("collision", {}).get("threshold", 128)
        expect(threshold != 128, f"the slider wrote the threshold: {tile_doc(ed, 2)}")
        expect((n := await project_steps(ed, "Set Alpha Threshold") - before) == 1, f"one undo step for the slider: {n}")

        # a Float property dragged, a Color property's red dragged
        before = await project_steps(ed, "Set Tile Property")
        item = (await ui(ed).reveal("speed##prop", EDITOR_WINDOW))["rect"]
        start = ui(ed).at(item, (item["width"] * 0.3, item["height"] / 2))
        writes = await drag_held(ed, start, (start[0] + 60, start[1]))
        await ui_input.frames(ed, 4)
        expect(writes == 0, f"the float drag wrote the file {writes} time(s) while held")
        speed = tile_doc(ed, 2).get("properties", {}).get("speed", 0.0)
        expect(speed > 10.0, f"the drag wrote the float property: {tile_doc(ed, 2)}")
        expect((n := await project_steps(ed, "Set Tile Property") - before) == 1, f"one undo step for the float drag: {n}")
        # the Color property is the editor's colour field (S27): its swatch opens the Color window,
        # whose edits the field holds until the window closes
        x0, y0, x1, y1 = await probe(ed, "tilesetEditor.tint##prop")
        await ui(ed).click(ui(ed).at([(x0 + x1) / 2, (y0 + y1) / 2]))
        hexes: list = []
        for _ in range(30):
            # "##hex" also finds the Copy##hex button beside the field
            hexes = [i for i in (await ed.call("find_ui_item", label="##hex", window="Color"))["items"] if i["label"] == "##hex" and i["visible"]]
            if hexes:
                break
            await ui_input.frames(ed, 2)
        expect(bool(hexes), "the colour swatch opens the Color window")
        if hexes:
            seen = path.read_bytes()
            await ui(ed).click(ui(ed).centre(hexes[0]["rect"]))
            await ui(ed).key("ctrl+a")
            await ui(ed).type("20C040FF")
            # Tab leaves the field, which applies the hex to the field held open
            await ui(ed).key("Tab")
            await ui_input.frames(ed, 4)
            expect(path.read_bytes() == seen, "the Color window's change wrote the file while it was open")
            await ui(ed).click_item("#CLOSE", "Color")
            await ui_input.frames(ed, 4)
        tint = tile_doc(ed, 2).get("properties", {}).get("tint", "#808080ff")
        expect(tint.lower() == "#20c040ff", f"closing the Color window wrote the colour: {tile_doc(ed, 2)}")
        expect((n := await project_steps(ed, "Set Tile Property") - before) == 2, f"one undo step for the colour: {n}")
        await shot(ed, "tileset-editor-fields")
        ed.check(not wrong, f"fields that did not commit once: {wrong}; tile 2: {tile_doc(ed, 2)}")
    finally:
        await ui(ed).release_all()
        await close_tileset_editor(ed)


async def test_scene_view_rests_with_a_tool_up(ed: Editor):
    """R66: the tool's overlay is ImGui's, drawn every frame anyway: with a tile tool up and nothing
    changing, the scene is not redrawn every frame, as without a tool"""
    rest = STATE.get("rest_renders")
    ed.check(rest is not None, "the first test counted the redraws at rest")
    await ed.call("select_scene", scene=STATE["scene"])
    await tool(ed, "Paint")
    # the pointer at rest off the Scene view
    focus = await ui(ed).find("##FocusOn", PALETTE)
    await ui(ed).move(ui(ed).centre(focus["rect"]))
    up = await rest_renders(ed)
    print(f"     [renders] over {REST_FRAMES} frames at rest: {rest} without a tool, {up} with the Paint tool up")
    ed.check(up <= rest + 2, f"with a tool up the scene rests too: {up} redraws in {REST_FRAMES} frames, {rest} without one")


async def test_overlay_is_capped_off_the_view(ed: Editor):
    """R65: on a far zoom the diamond and hex overlay outlines a capped block of cells (81 x 81),
    also while the pointer has not been over the view (it outlined every cell the view covers)"""
    sid = STATE["scene"]
    try:
        # the active layer is the last layout's (hexagonal, flat top)
        await ed.call("set_scene_camera", scene=sid, center=[64, 64], zoom=4)
        focus = await ui(ed).find("##FocusOn", PALETTE)
        await ui(ed).move(ui(ed).centre(focus["rect"]))
        # a new tool, which has not seen the pointer
        await ed.call("run_command", id="tilePalette.paint")
        await ui_input.frames(ed, 8)
        count = overlay_cells(ed)
        print(f"     [overlay] {count} cells outlined at zoom 4 with the pointer off the view")
        ed.check(count is not None and 0 < count <= 81 * 81, f"the overlay is capped: {count} cells")
        await shot(ed, "overlay-far-zoom")
    finally:
        await ed.call("set_scene_camera", scene=sid, center=list(STATE["center"]), zoom=ZOOM)


async def test_focus_on_dims_the_others_and_clears(ed: Editor):
    """R65, R70: Focus On Layer dims the scene's other layers; once the focused layer is deleted no
    layer stays dimmed. The Palette's Create Layer... is one step named as the Inspector's Add Layer"""
    sid = STATE["scene"]
    first = STATE["layer"]
    try:
        await ed.call("select_entities", scene=sid, entities=[STATE["grid"]])
        await ui_input.frames(ed, 4)
        await click_item(ed, "##ActiveTilemap")
        await ui(ed).click_item("Create Layer...")
        await ui_input.frames(ed, 4)
        created = (await undo_names(ed))[-1]
        second = (await ed.call("get_selection", scene=sid))["entities"][0]["id"]
        ed.check(second != first, f"a new layer is selected: {second}")
        await ed.call("edit_tilemap", scene=sid, entity=second, ops=[{"op": "set", "cells": [[20, 20, 1]]}])
        await tool(ed, "Paint")
        await click_item(ed, "##FocusOn")
        await ui(ed).click_item("Layer", "##Combo")
        await ui_input.frames(ed, 6)
        ed.check(abs(await layer_alpha(ed, first) - 0.35) < 0.01, "Focus On Layer dims the other layer")
        ed.check(abs(await layer_alpha(ed, second) - 1.0) < 0.01, "and not the focused one")
        await shot(ed, "focus-on-layer")
        await ed.call("delete_entities", scene=sid, entities=[second])
        await ui_input.frames(ed, 6)
        ed.check(abs(await layer_alpha(ed, first) - 1.0) < 0.01, "the focused layer deleted, the other one is undimmed")
        ed.check_eq(created, "Add Tilemap Layer", "the Palette's Create Layer... step")
    finally:
        await click_item(ed, "##FocusOn")
        await ui(ed).click_item("None", "##Combo")
        await ui_input.frames(ed, 4)


async def test_a_stroke_never_lands_in_another_scene(ed: Editor):
    """R66, R70: a tool in another scene's view refuses the Active Tilemap of this one: its stroke
    edited this scene's layer and went to the other scene's undo history"""
    sid = STATE["scene"]
    # Paint belongs to a view, but starting it also resets the active layer to that scene.
    # Arm the empty view first, then choose the other scene's layer and brush.
    other = (await ed.call("create_scene", name="Other", type="2d"))["scene"]["id"]
    await ed.call("select_scene", scene=other)
    await ed.call("run_command", id="tilePalette.paint")
    await ed.call("select_scene", scene=sid)
    await ed.call("select_entities", scene=sid, entities=[STATE["layer"]])
    await ui_input.frames(ed, 4)
    await click_item(ed, "Tiles")
    await choose_tile(ed, 1, 0)
    before = await cells(ed)
    # the Palette follows the selected scene's Grid: closed, the Active Tilemap stays this scene's
    await close_window(ed, PALETTE)
    try:
        await ed.call("select_scene", scene=other)
        await ui_input.frames(ed, 6)
        view = (await ed.call_raw("screenshot", {"view": "scene", "scene": other, "max_width": 0})).structured["view_rect_in_window"]
        await ui(ed).click(ui(ed).at(view, (view["width"] / 2, view["height"] / 2)))
        await ui_input.frames(ed, 4)
        ed.check_eq(sorted(await cells(ed)), sorted(before), "the first scene's layer is untouched")
        steps = (await ed.call("get_undo_history", scene=other, scope="scene", limit=50))["entries"]
        ed.check(not any(entry["name"] == "Paint Tiles" for entry in steps), f"no stroke in the other scene's history: {steps}")
    finally:
        await ed.call("select_scene", scene=sid)
        await ed.call("run_command", id="window.tilePalette")


# ---- S106 M1, fast painting (docs/specs/S106-level-design.md R94 to R103, AC24): a Grid of three
# layers, Ground (bottom), Detail and Top, in a scene of its own, driven like a person

L: dict = {}
FLIP_X = 1 << 24   # TILE_FLIP_X, as get_tilemap's include_tiles gives a cell's flags
L_CENTER = (96.0, 96.0)
L_ZOOM = 1.0


def evidence104(ed: Editor) -> Path:
    # JASPER_MCP_EVIDENCE_DIR reaches the image (tools/build.sh forwards JASPER_MCP_*); JE_EVIDENCE_DIR on the
    # host; else under build/, as test_level_editor.py keeps them, where the host can fetch them
    folder = Path(os.environ.get("JE_EVIDENCE_DIR") or os.environ.get("JASPER_MCP_EVIDENCE_DIR")
                  or harness.REPO / "build" / "test-results" / "evidence") / "s106"
    folder.mkdir(parents=True, exist_ok=True)
    return folder


async def shot104(ed: Editor, name: str) -> None:
    await ed.screenshot("editor", evidence104(ed) / f"{name}.png", focus=False, max_width=0)


async def l_rect(ed: Editor) -> dict:
    if "rect" not in L:
        result = await ed.call_raw("screenshot", {"view": "scene", "scene": L["scene"], "max_width": 0})
        L["rect"] = result.structured["view_rect_in_window"]
    return L["rect"]


async def lcell(ed: Editor, col: float, row: float) -> tuple[int, int]:
    """The window pixel of a cell's centre in the layers scene (16 world units a cell, 1 a pixel)"""
    rect = await l_rect(ed)
    x = rect["width"] / 2 + ((col + 0.5) * CELL - L_CENTER[0]) / L_ZOOM
    y = rect["height"] / 2 - ((row + 0.5) * CELL - L_CENTER[1]) / L_ZOOM
    return ui(ed).at(rect, (x, y))


async def layer_cells(ed: Editor, name: str) -> dict:
    """(x, y) -> [x, y, tile, ...] of a layer of the layers scene"""
    got = await ed.call("get_tilemap", scene=L["scene"], entity=L[name], include_tiles=True, limit=4000)
    return {(c[0], c[1]): c for c in got.get("cells", [])}


async def tile_on(ed: Editor, name: str, x: int, y: int) -> int | None:
    cell = (await layer_cells(ed, name)).get((x, y))
    return cell[2] if cell else None


async def l_undo_names(ed: Editor) -> list[str]:
    got = await ed.call("get_undo_history", scene=L["scene"], scope="scene", limit=200)
    return [entry["name"] for entry in reversed(got["entries"])]


async def status_message(ed: Editor) -> str:
    return (await ed.call("editor_status")).get("status_message", "") or ""


async def layer_orders(ed: Editor) -> dict:
    read = await ed.call("get_tilemap", scene=L["scene"], entity=L["grid"])
    return {layer["name"]: layer["order_in_layer"] for layer in read["layers"]}


async def visibility(ed: Editor) -> tuple[set, set]:
    got = await ed.call("set_scene_view_filter", scene=L["scene"])
    data = got.get("data", got)
    ids = lambda key: {e["id"] if isinstance(e, dict) else e for e in data.get(key, [])}
    return ids("hidden"), ids("locked")


async def press_key_over_scene(ed: Editor, key: str) -> None:
    """A key with the pointer over the Scene view (an empty cell), the palette not focused"""
    await ui(ed).move(await lcell(ed, 13, 13))
    await ui(ed).key(key)
    await ui_input.frames(ed, 2)


async def test_first_layer_takes_the_projects_tileset(ed: Editor):
    """R102: GameObject > 2D Object > Tilemap's layer paints with the project's only tileset, in the
    same one undo step; layers the palette adds copy the active layer's"""
    tilesets = sorted(p.relative_to(ed.project).as_posix() for p in ed.project.rglob("*.tileset") if not any(part.startswith(".") for part in p.parts))
    ed.check_eq(tilesets, [TILESET], "the project's tilesets (the precondition: exactly one)")
    sid = (await ed.call("create_scene", name="Layers", type="2d"))["scene"]["id"]
    L["scene"] = sid
    await ed.call("select_scene", scene=sid)
    await ed.call("run_command", id="gameobject.create.2DObjectTilemap.rectangular")
    ground = (await ed.call("get_selection", scene=sid))["entities"][0]["id"]
    got = await ed.call("get_entity", scene=sid, entity=ground, components=["tilemaplayer"])
    ed.check("overworld.tileset" in json.dumps(got["components"]["tilemaplayer"].get("tileset")), f"the first layer has the tileset: {got}")
    names = await l_undo_names(ed)
    ed.check_eq(names[-1:], ["Create Tilemap"], f"one step: {names}")
    await ed.call("undo", scene=sid)
    ed.check(not (await ed.call("find_entities", scene=sid, name="Grid")).get("entities"), "one undo removes the Grid, its layer and the assignment")
    await ed.call("redo", scene=sid)
    ground = (await ed.call("find_entities", scene=sid, name="Tilemap"))["entities"][0]["id"]
    L["ground"] = ground
    parent = (await ed.call("get_entity", scene=sid, entity=ground)).get("parent")
    L["grid"] = parent if isinstance(parent, int) else parent["id"]
    await ed.call("rename_entity", scene=sid, entity=ground, name="Ground")
    await ed.call("select_entities", scene=sid, entities=[ground])
    await ed.call("run_command", id="window.tilePalette")
    await ed.call("set_scene_camera", scene=sid, center=list(L_CENTER), zoom=L_ZOOM)
    ui(ed).focus()
    await ui_input.frames(ed, 6)
    for name in ("Detail", "Top"):
        await click_item(ed, "##addLayer")
        await ui_input.frames(ed, 4)
        made = (await ed.call("get_selection", scene=sid))["entities"][0]["id"]
        ed.check(made not in (L["ground"], L.get("Detail")), f"a new layer for {name}: {made}")
        await ed.call("rename_entity", scene=sid, entity=made, name=name)
        layer = await ed.call("get_entity", scene=sid, entity=made, components=["tilemaplayer"])
        ed.check("overworld.tileset" in json.dumps(layer["components"]["tilemaplayer"].get("tileset")), f"{name} copies the active layer's tileset: {layer}")
        L[name] = made
    L["Ground"] = ground
    orders = await layer_orders(ed)
    ed.check(orders["Ground"] < orders["Detail"] < orders["Top"], f"each new layer draws above: {orders}")


async def test_layers_list_rows_keys_and_inspector(ed: Editor):
    """R95: the palette lists the Grid's layers top first; a click, keys 1 to 9 and the Grid
    Inspector's rows choose the active layer; a drag reorders in one step; Shift+click on an eye
    shows only that layer"""
    sid = L["scene"]
    await ui_input.frames(ed, 4)
    rows = {name: (await ui(ed).reveal(f"##layerRow.{name}", PALETTE))["rect"] for name in ("Top", "Detail", "Ground")}
    ed.check(rows["Top"]["y"] < rows["Detail"]["y"] < rows["Ground"]["y"], f"the rows top first: {rows}")
    await shot104(ed, "palette-layers")

    await click_item(ed, "##layerRow.Ground")
    await tool(ed, "Paint")
    await choose_tile(ed, 1, 0)
    await ui(ed).click(await lcell(ed, 1, 1))
    ed.check_eq(await tile_on(ed, "Ground", 1, 1), 1, "a click on the row made Ground active")
    # each layer paints with its own remembered brush (R101): only where it lands is checked here
    await press_key_over_scene(ed, "1")
    await ui(ed).click(await lcell(ed, 2, 1))
    ed.check(await tile_on(ed, "Top", 2, 1) is not None and await tile_on(ed, "Ground", 2, 1) is None, "key 1 is the top row, Top")
    await press_key_over_scene(ed, "2")
    await ui(ed).click(await lcell(ed, 3, 1))
    ed.check(await tile_on(ed, "Detail", 3, 1) is not None and await tile_on(ed, "Ground", 3, 1) is None, "key 2 is Detail")

    # the Grid Inspector's row of Ground makes it the active layer too (the palette, which floats
    # over the Inspector's lower half, closed meanwhile)
    await close_window(ed, PALETTE)
    await ed.call("select_entities", scene=sid, entities=[L["grid"]])
    await ed.call("focus_window", window="inspector")
    await ui_input.frames(ed, 4)
    orders = await layer_orders(ed)
    await ui(ed).click_revealed(f"Ground  (Order {orders['Ground']})", "Inspector")
    ed.check("Layer: Ground" in await status_message(ed), f"the Inspector's row chose Ground: {await status_message(ed)!r}")
    await ui(ed).click(await lcell(ed, 4, 1))
    landed = {name: await tile_on(ed, name, 4, 1) for name in ("Ground", "Detail", "Top")}
    ed.check_eq(landed["Ground"], 1, f"the Inspector's row made Ground active (cell (4, 1) on each layer: {landed}, status {await status_message(ed)!r})")
    await ed.call("run_command", id="window.tilePalette")
    await ui_input.frames(ed, 4)

    # Ground's row dragged onto Top's: it draws on top now, in one step
    steps = len(await l_undo_names(ed))
    ground, top = await ui(ed).reveal("##layerRow.Ground", PALETTE), await ui(ed).reveal("##layerRow.Top", PALETTE)
    await ui(ed).drag(ui(ed).centre(ground["rect"]), ui(ed).centre(top["rect"]), steps=12)
    await ui_input.frames(ed, 4)
    moved = await layer_orders(ed)
    ed.check(moved["Ground"] > moved["Top"] > moved["Detail"], f"Ground drawn on top: {moved}")
    names = await l_undo_names(ed)
    ed.check_eq((len(names) - steps, names[-1]), (1, "Reorder Tilemap Layers"), f"one step: {names}")
    await ed.call("undo", scene=sid)
    ed.check_eq(await layer_orders(ed), orders, "one undo restores the orders")

    # Shift+click on Detail's eye hides the others (the Hierarchy's own state)
    eye = await ui(ed).reveal("##layerEye.Detail", PALETTE)
    await ui(ed).click(ui(ed).centre(eye["rect"]), modifier="shift")
    hidden, _ = await visibility(ed)
    ed.check_eq(hidden & {L["Top"], L["Detail"], L["Ground"]}, {L["Top"], L["Ground"]}, "only Detail shows")
    await shot104(ed, "palette-layers-solo")
    await ed.call("set_scene_view_filter", scene=sid, show_all=True)


async def test_right_drag_erases_with_each_tool(ed: Editor):
    """R98, D13: in 2D a right drag erases with the active tool's shape (Paint's path, a box, a
    line, a flood), one step each"""
    sid = L["scene"]
    await press_key_over_scene(ed, "3")   # Ground
    row = [[x, 3, 1] for x in range(10)]
    box = [[x, y, 1] for x in range(3) for y in range(5, 8)]
    line = [[x, 9, 1] for x in range(6)]
    flood = [[x, y, 2] for x in range(10, 13) for y in range(5, 8)] + [[14, 5, 2]]
    await ed.call("edit_tilemap", scene=sid, entity=L["Ground"], ops=[{"op": "set", "cells": row + box + line + flood}])
    for name, start, end, gone, kept in (
            ("Paint", (0, 3), (9, 3), [(c[0], c[1]) for c in row], [(0, 5)]),
            ("Box", (0, 5), (2, 7), [(c[0], c[1]) for c in box], [(0, 9)]),
            ("Line", (0, 9), (5, 9), [(c[0], c[1]) for c in line], [(10, 5)]),
            ("Flood", (11, 6), (12, 6), [(c[0], c[1]) for c in flood[:-1]], [(14, 5)])):
        await tool(ed, name)
        steps = len(await l_undo_names(ed))
        await ui(ed).drag(await lcell(ed, *start), await lcell(ed, *end), steps=10, button="3")
        await ui_input.frames(ed, 4)
        cells = await layer_cells(ed, "Ground")
        left = [xy for xy in gone if xy in cells]
        ed.check(not left, f"{name}: the right drag erased its shape, left {left}")
        ed.check(all(xy in cells for xy in kept), f"{name}: cells outside the shape stay: {kept}")
        names = await l_undo_names(ed)
        ed.check_eq((len(names) - steps, names[-1]), (1, "Erase Tiles"), f"{name}: one Erase Tiles step: {names}")
    await shot104(ed, "right-drag-erased")


async def test_short_right_click_still_opens_a_menu(ed: Editor):
    """R98: a right click that travels under 4 pixels is a click: the Scene view's menu opens, and
    nothing is erased"""
    sid = L["scene"]
    script = await ed.call("create_script", kind="lua", name="TileRuntime", content="local R = {}\nreturn R\n")
    lua_dir = script["path"].rsplit("/", 1)[0] if "/" in script["path"] else ""
    path = (lua_dir + "/" if lua_dir else "") + "Editor/TileMenu.lua"
    await ed.call("write_file", path=path, content="local M = {}\n\n---@menu SceneView/Mark Tile Spot\nfunction M.mark(ctx)\n    print(\"marked\")\nend\n\nreturn M\n")
    await ed.call("sync_files", paths=[path])
    listed = {i["path"] for i in (await ed.call("list_editor_menus"))["items"]}
    ed.check("SceneView/Mark Tile Spot" in listed, f"the Scene view item is listed: {listed}")
    await ed.call("edit_tilemap", scene=sid, entity=L["Ground"], ops=[{"op": "set", "cells": [[8, 11, 1]]}])
    await tool(ed, "Paint")
    steps = len(await l_undo_names(ed))
    await ui(ed).move(await lcell(ed, 8, 11))
    opened = []
    for _ in range(3):
        # press and release in one go: a click, as quick as a person's
        ui(ed).xdo("click", "3")
        await ui_input.frames(ed, 6)
        opened = [i for i in (await ed.call("find_ui_item", label="Mark Tile Spot")).get("items", []) if i.get("visible", True)]
        if opened:
            break
    ed.check(bool(opened), "a short right click opened the Scene view's menu")
    await shot104(ed, "short-right-click-menu")
    await ui(ed).key("Escape")
    ed.check_eq(await tile_on(ed, "Ground", 8, 11), 1, "the click erased nothing")
    ed.check_eq(len(await l_undo_names(ed)), steps, "and made no step")


async def test_alt_click_picks_across_layers(ed: Editor):
    """R99: Alt+click picks the topmost visible, unlocked layer's tile under the pointer (with its
    flips), makes that layer active and says so; Focus On Layer picks on the active layer only"""
    sid = L["scene"]
    await ed.call("edit_tilemap", scene=sid, entity=L["Ground"], ops=[{"op": "set", "cells": [[6, 13, 3, "x"]]}])
    await ed.call("edit_tilemap", scene=sid, entity=L["Top"], ops=[{"op": "set", "cells": [[6, 13, 7]]}])
    await press_key_over_scene(ed, "2")   # Detail, which has nothing there
    await tool(ed, "Paint")
    await ui(ed).click(await lcell(ed, 6, 13), modifier="alt")
    ed.check("Layer: Top" in await status_message(ed), f"the status names the picked layer: {await status_message(ed)!r}")
    # the picked layer takes back its remembered tool (R101): Paint, so one click paints one cell
    await tool(ed, "Paint")
    await ui(ed).click(await lcell(ed, 7, 13))
    ed.check_eq(await tile_on(ed, "Top", 7, 13), 7, "Top became active with its tile as the brush")

    await ed.call("set_scene_view_filter", scene=sid, lock=[L["Top"]])
    await ui(ed).click(await lcell(ed, 6, 13), modifier="alt")
    ed.check("Layer: Ground" in await status_message(ed), f"a locked Top is passed over: {await status_message(ed)!r}")
    await tool(ed, "Paint")
    await ui(ed).click(await lcell(ed, 8, 13))
    cell = (await layer_cells(ed, "Ground")).get((8, 13))
    ed.check(cell is not None and cell[2] == 3 and len(cell) > 3 and cell[3] & FLIP_X, f"Ground's tile with its flip: {cell}")
    await ed.call("set_scene_view_filter", scene=sid, unlock=[L["Top"]])

    await press_key_over_scene(ed, "2")
    try:
        await click_item(ed, "##FocusOn")
        await ui(ed).click_item("Layer", "##Combo")
        await ui_input.frames(ed, 4)
        await ui(ed).click(await lcell(ed, 6, 13), modifier="alt")
        ed.check("Nothing to pick" in await status_message(ed), f"Focus On Layer: only Detail is read: {await status_message(ed)!r}")
        await ui(ed).click(await lcell(ed, 9, 13))
        ed.check(await tile_on(ed, "Detail", 9, 13) is not None, "and Detail stays active")
    finally:
        await click_item(ed, "##FocusOn")
        await ui(ed).click_item("None", "##Combo")
        await ui_input.frames(ed, 4)


async def test_locked_layer_refuses_the_brushes(ed: Editor):
    """R100: the layers list's lock is the Hierarchy's pick lock; a brush on a locked layer is
    refused with a status line and edits nothing"""
    sid = L["scene"]
    await press_key_over_scene(ed, "3")   # Ground
    await click_item(ed, "##layerLock.Ground")
    _, locked = await visibility(ed)
    ed.check(L["Ground"] in locked, f"the lock button locked Ground in the Hierarchy's state: {locked}")
    steps = len(await l_undo_names(ed))
    await ui(ed).click(await lcell(ed, 10, 11))
    ed.check_eq(await tile_on(ed, "Ground", 10, 11), None, "the locked layer was not painted")
    ed.check("is locked" in await status_message(ed), f"the status says why: {await status_message(ed)!r}")
    ed.check_eq(len(await l_undo_names(ed)), steps, "no step")
    await shot104(ed, "locked-layer")
    await click_item(ed, "##layerLock.Ground")
    await ui(ed).click(await lcell(ed, 10, 11))
    ed.check(await tile_on(ed, "Ground", 10, 11) is not None, "unlocked, it paints")


async def test_brush_memory_and_tool_keys_from_the_scene_view(ed: Editor):
    """R101: each layer keeps its tool and brush; R97: with the palette closed and a Grid selected,
    the tool keys work with the pointer over the Scene view"""
    sid = L["scene"]
    await press_key_over_scene(ed, "3")   # Ground: Paint with tile 1
    await tool(ed, "Paint")
    await choose_tile(ed, 1, 0)
    await press_key_over_scene(ed, "1")   # Top: Box with tile 2
    await choose_tile(ed, 2, 0)
    await tool(ed, "Box")
    await press_key_over_scene(ed, "3")
    await ui(ed).drag(await lcell(ed, 0, 12), await lcell(ed, 2, 14), steps=8)
    painted = {xy for xy, c in (await layer_cells(ed, "Ground")).items() if 0 <= xy[0] <= 2 and 12 <= xy[1] <= 14 and c[2] == 1}
    ed.check(0 < len(painted) < 9, f"back on Ground: Paint's path with tile 1, not a box: {sorted(painted)}")
    await press_key_over_scene(ed, "1")
    await ui(ed).drag(await lcell(ed, 4, 12), await lcell(ed, 6, 14), steps=8)
    boxed = {xy for xy, c in (await layer_cells(ed, "Top")).items() if 4 <= xy[0] <= 6 and 12 <= xy[1] <= 14 and c[2] == 2}
    ed.check_eq(len(boxed), 9, f"back on Top: the Box with tile 2: {sorted(boxed)}")

    # Esc leaves the tool; the palette closed, the Grid selected: B over the Scene view paints again
    await ui(ed).move(await lcell(ed, 13, 13))
    await ui(ed).key("Escape")
    await close_window(ed, PALETTE)
    await ed.call("select_entities", scene=sid, entities=[L["grid"]])
    await ui(ed).focus_window("scene")
    await press_key_over_scene(ed, "b")
    await ui(ed).click(await lcell(ed, 10, 13))
    ed.check_eq(await tile_on(ed, "Top", 10, 13), 2, "B armed Paint on the active layer with its brush")
    await ed.call("run_command", id="window.tilePalette")
    await ui_input.frames(ed, 4)


async def test_fast_stroke_leaves_no_gap(ed: Editor):
    """R103: a stroke whose pointer jumps across a row in one move paints every cell between"""
    await press_key_over_scene(ed, "1")
    await tool(ed, "Paint")
    await choose_tile(ed, 3, 0)
    await ui(ed).drag(await lcell(ed, 0, 0), await lcell(ed, 12, 0), steps=1)
    cells = await layer_cells(ed, "Top")
    missing = [x for x in range(13) if (x, 0) not in cells]
    ed.check(not missing, f"every cell of the jump is painted, missing {missing}")


async def project_entry(ed: Editor, name: str, folders=("assets", "art")) -> tuple[int, int]:
    """The screen point of the Project window's entry `name`, the folders opened on the way"""
    await ed.call("focus_window", window="project")
    for _ in range(12):
        await ui_input.frames(ed, 4)
        items = ed.ui_items()
        if "project.file." + name in items:
            r = items["project.file." + name]
            return ui(ed).at([(r[0] + r[2]) / 2, (r[1] + r[3]) / 2])
        for folder in reversed(folders):
            if "project.file." + folder in items:
                r = items["project.file." + folder]
                await ui(ed).double_click(ui(ed).at([(r[0] + r[2]) / 2, (r[1] + r[3]) / 2]), until=ui_input.project_folder_open(ed, folder))
                break
    ed.fail(f"the Project window never lists {name}: {sorted(ed.ui_items())[:60]}")


async def test_create_tilemap_from_a_dropped_sheet(ed: Editor):
    """R94: a tile sheet dragged into the Scene view opens Create Tilemap with the tile size from its
    name; Create makes the tileset, a Grid and its layer, opens the palette with Paint armed, and
    one undo takes it all back"""
    sheet = "sheet@16x16.png"
    data = bytearray()
    for y in range(32):
        for x in range(64):
            index = (y // 16) * 4 + x // 16
            data.extend([(30 + index * 25) & 255, 120, (200 - index * 20) & 255, 255])
    (ed.project / "assets" / "art" / sheet).write_bytes(pngdiff.encode(64, 32, bytes(data)))
    await ed.call("sync_files", full=False)
    sid = (await ed.call("create_scene", name="Drop", type="2d"))["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    await close_window(ed, PALETTE)
    start = await project_entry(ed, sheet)
    view = (await ed.call_raw("screenshot", {"view": "scene", "scene": sid, "max_width": 0})).structured["view_rect_in_window"]
    await ui(ed).drag(start, ui(ed).at(view, (view["width"] / 2, view["height"] / 2)))
    dialog = None
    for _ in range(80):
        dialog = (await ed.call("editor_status")).get("dialog")
        if dialog and "Create Tilemap" in dialog.get("title", ""):
            break
        await ui_input.frames(ed, 2)
    ed.check(dialog and "Create Tilemap" in dialog.get("title", ""), f"the drop opened Create Tilemap: {dialog}")
    fields = {f["name"]: f.get("value") for f in dialog.get("fields", [])}
    ed.check_eq((fields.get("tile_width"), fields.get("tile_height")), (16, 16), f"the tile size from the name: {dialog}")
    await shot104(ed, "create-tilemap-dialog")
    steps = len((await ed.call("get_undo_history", scene=sid, scope="scene", limit=200))["entries"])
    await ed.call("respond_dialog", choice="ok")
    grid = []
    for _ in range(40):
        grid = (await ed.call("find_entities", scene=sid, name="Grid")).get("entities", [])
        if grid:
            break
        await ui_input.frames(ed, 2)
    ed.check(len(grid) == 1, f"a Grid was made: {grid}")
    layer = (await ed.call("get_selection", scene=sid))["entities"][0]["id"]
    got = await ed.call("get_entity", scene=sid, entity=layer, components=["tilemaplayer"])
    ed.check("sheet@16x16.tileset" in json.dumps(got["components"]["tilemaplayer"].get("tileset")), f"its layer paints with the sheet's tileset: {got}")
    tileset = ed.project / "assets" / "art" / "sheet@16x16.tileset"
    ed.check(tileset.exists() and len(json.loads(tileset.read_text())["tiles"]) == 8, "the tileset was made: 4 x 2 tiles")
    history = (await ed.call("get_undo_history", scene=sid, scope="scene", limit=200))["entries"]
    ed.check_eq((len(history) - steps, history[0]["name"]), (1, "Create Tilemap"), f"one step: {history[:3]}")
    await ui_input.frames(ed, 4)
    rows = [i for i in (await ed.call("find_ui_item", label="##layerRow.Tilemap", window=PALETTE)).get("items", []) if i.get("visible", True)]
    ed.check(bool(rows), "the Tile Palette opened on the new layer")
    badge = [i for i in (await ed.call("find_ui_item", label=f"##ExitSceneTool{sid}")).get("items", []) if i.get("visible", True)]
    ed.check(bool(badge), "a tile tool is up in the Scene view")
    await ui(ed).click(ui(ed).at(view, (view["width"] / 2 + 40, view["height"] / 2 + 40)))
    painted = await ed.call("get_tilemap", scene=sid, entity=layer, include_tiles=True)
    ed.check(len(painted.get("cells", [])) == 1, f"Paint is armed: a click painted the new layer: {painted.get('cells')}")
    await shot104(ed, "create-tilemap-painted")
    await ed.call("undo", scene=sid)
    await ed.call("undo", scene=sid)
    ed.check(not (await ed.call("find_entities", scene=sid, name="Grid")).get("entities"), "one undo removed the Grid and its layer")
    ed.check(not tileset.exists(), "and the tileset it made")


# ---------------------------------------------------------------- S106 AC25: the Tile Rules window

RULES = "assets/art/cave.tilerules"
RULES_WINDOW = "Tile Rules"
# the window's first item (its Name field), found by its whole label wherever the window is docked or scrolled:
# its window_rect is the Tile Rules window's
RULES_ROOT_ITEM = "Name##tileRulesName"


def rules_doc(ed: Editor) -> dict:
    return json.loads((ed.project / RULES).read_text())


def walls_groups(ed: Editor) -> list:
    return next(layer for layer in rules_doc(ed)["layers"] if layer["name"] == "Walls").get("groups", [])


async def rules_shot(ed: Editor, name: str) -> None:
    await ed.screenshot("editor", evidence104(ed) / f"tile-rules-{name}.png", focus=False, max_width=0)


async def probe_click(ed: Editor, name: str, button: str = "1") -> None:
    """A click at the centre of the UI probe rect `name`, then the frames that draw the edit"""
    x0, y0, x1, y1 = await probe(ed, name)
    await ui(ed).click(ui(ed).at([(x0 + x1) / 2, (y0 + y1) / 2]), button=button)
    await ui_input.frames(ed, 6)


async def until_file(ed: Editor, check, what: str, frames: int = 40):
    """The rules file once `check(doc)` holds (the window writes on the frame it reads the click)"""
    doc = None
    for _ in range(frames // 2):
        doc = rules_doc(ed)
        if check(doc):
            return doc
        await ui_input.frames(ed, 2)
    ed.fail(f"{what}: {json.dumps(doc)[:1500]}")


async def dialog_now(ed: Editor, title: str, frames: int = 120) -> dict | None:
    for _ in range(frames // 2):
        dialog = (await ed.call("editor_status")).get("dialog")
        if dialog and title in dialog.get("title", ""):
            return dialog
        await ui_input.frames(ed, 2)
    return None


async def no_dialog(ed: Editor, frames: int = 60) -> bool:
    for _ in range(frames // 2):
        if not (await ed.call("editor_status")).get("dialog"):
            return True
        await ui_input.frames(ed, 2)
    return False


RULES_CENTER = (48.0, 32.0)


async def generated_tile(ed: Editor, sid: int, x: int, y: int) -> int:
    code = f"local walls = TilemapLayer(scene, scene:findEntity('Walls'))\nlocal t = walls:getGeneratedTiles({x}, {y})\nreturn t[1] and t[1].tile or -1"
    return (await ed.call("eval_lua", code=code, scene=sid, allow_edit_mode=True))["values"][0]


async def until_tile(ed: Editor, sid: int, x: int, y: int, want: int, what: str) -> None:
    got = None
    for _ in range(30):
        got = await generated_tile(ed, sid, x, y)
        if got == want:
            return
        await ui_input.frames(ed, 2)
    ed.fail(f"{what}: the generated tile at ({x}, {y}) is {got}, not {want}")


def outlined_cells(ed: Editor) -> int | None:
    for name in ed.ui_items():
        if name.startswith("tileRules.outline.cells."):
            return int(name.rsplit(".", 1)[1])
    return None


def overlaps(a: dict, b: dict) -> bool:
    return a["x"] < b["x"] + b["width"] and b["x"] < a["x"] + a["width"] and a["y"] < b["y"] + b["height"] and b["y"] < a["y"] + a["height"]


async def dock_rules_window(ed: Editor, sid: int) -> None:
    """The floating Tile Rules window dragged by its title bar onto the middle of the Hierarchy's panel
    (taller than the bottom one, where the window's lists would be clipped, and leaving the Inspector
    in view): docked there as a tab, it no longer covers the Scene view"""
    view = (await ed.call_raw("screenshot", {"view": "scene", "scene": sid, "max_width": 0})).structured["view_rect_in_window"]
    panel = (await ed.call("focus_window", window="hierarchy"))["rect"]
    await ui_input.frames(ed, 4)
    close = await ui(ed).find("#CLOSE", RULES_WINDOW)
    ed.check(close is not None, "the floating Tile Rules window's title bar")
    title = (close["rect"]["x"] - 120, close["rect"]["y"] + close["rect"]["height"] / 2)
    ed.check(title[0] > close["window_rect"]["x"] + 20, f"a point of its title bar left of the close button: {close}")
    # by way of the Scene view's middle: the title bar may start over the panel already, and a window
    # docks only once it is dragged onto a dock target
    start, middle, target = ui(ed).at(title), ui(ed).centre(view), ui(ed).centre(panel)
    await ui(ed).drag(start, middle, steps=16, release=False)
    await ui(ed).drag_to(middle, target[0] - middle[0], target[1] - middle[1], steps=24)
    await ui_input.frames(ed, 8)
    await ui(ed).release()
    await ui_input.frames(ed, 8)
    docked = (await ui(ed).find(RULES_ROOT_ITEM, RULES_WINDOW))["window_rect"]
    ed.check(not overlaps(docked, view), f"docked, the window {docked} leaves the Scene view {view} free")


async def close_rules_window(ed: Editor) -> None:
    """The Tile Rules window closed by its close button: the title bar's when it floats, its dock tab's
    when docked (on the tab bar at the top of its panel)"""
    await close_window(ed, RULES_WINDOW)
    root = await ui(ed).find(RULES_ROOT_ITEM, RULES_WINDOW, frames=8)
    if root is None:
        return
    panel = root["window_rect"]
    buttons = [i["rect"] for i in (await ed.call("find_ui_item", label="#CLOSE")).get("items", []) if i.get("visible", True)]
    on_tabs = [b for b in buttons if panel["x"] <= b["x"] + b["width"] / 2 <= panel["x"] + panel["width"]
               and panel["y"] - 40 <= b["y"] + b["height"] / 2 <= panel["y"] + 40]
    ed.check(bool(on_tabs), f"the docked Tile Rules tab's close button near {panel}: {buttons}")
    await ui(ed).click(ui(ed).centre(min(on_tabs, key=lambda b: abs(b["y"] - panel["y"]))))
    await ui_input.frames(ed, 4)
    ed.check(await ui(ed).find(RULES_ROOT_ITEM, RULES_WINDOW, frames=8) is None, "the Tile Rules window closed")


async def tile_rules_in_a_scene(ed: Editor) -> None:
    """AC25 with the open scenes (R106, R107, R110): a Values layer of Solid read by a Rule layer of
    the asset; a group turned off in the window changes the art and one undo restores asset and art;
    a used value's delete counts the scene's cells; the selected rule's cells are outlined in the
    Scene view; Alt+click on a generated tile selects the rule that made it; the coverage panel
    lists the uncovered cells and a click frames one"""
    groups = walls_groups(ed)
    edge = groups[0]["rules"][0]["id"]               # ". !Solid ." over Solid: tile 6, first
    ground = next(g for g in groups if g["name"] == "Ground")
    full = next(r["id"] for r in ground["rules"] if r["piece"] == "full")
    sid = (await ed.call("create_scene", name="Rules", type="2d"))["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    await ed.call("edit_tilemap", scene=sid, create={"name": "Map"}, tileset=TILESET, cell_size=[CELL, CELL])
    await ed.call("create_entity", scene=sid, type="empty", name="Logic", parent="Map", select=False, components=["tilemaplayer"],
                  values={"tilemaplayer": {"tileRules": RULES, "chunkSize": 8}})
    await ed.call("create_entity", scene=sid, type="empty", name="Walls", parent="Map", select=False, components=["tilemaplayer"],
                  values={"tilemaplayer": {"tileset": TILESET, "tileRules": RULES, "ruleLayer": "Walls", "valueSource": "Logic", "chunkSize": 8}})
    await ed.call("eval_lua", code="local v = TilemapLayer(scene, scene:findEntity('Logic'))\nv:fillValue(0, 0, 5, 3, 'Solid')\nreturn 1",
                  scene=sid, allow_edit_mode=True)
    await ed.call("set_scene_camera", scene=sid, center=list(RULES_CENTER), zoom=ZOOM)
    # the art: the top row takes the edge rule's tile 6, the inside block_3x3's centre (tile 5)
    await until_tile(ed, sid, 2, 3, 6, "the Rule layer drew the edge rule")

    # R106: the group off in the window re-tiles the open scene; undo restores the asset and the art
    await click_item(ed, "##groupEnabled0", RULES_WINDOW)
    await until_file(ed, lambda d: walls_groups(ed)[0].get("enabled") is False, "the group was turned off")
    await until_tile(ed, sid, 2, 3, 1, "the art followed the edit: block_3x3's edge_n (tile 1)")
    await rules_shot(ed, "scene-group-off")
    await ed.call("undo", scope="project")
    await until_file(ed, lambda d: walls_groups(ed)[0].get("enabled", True) is True, "undo restored the asset")
    await until_tile(ed, sid, 2, 3, 6, "undo restored the art")

    # R107: deleting the used value counts the scene's 24 Solid cells
    await click_item(ed, "##deleteValue1", RULES_WINDOW)
    dialog = await dialog_now(ed, "Delete")
    ed.check(dialog is not None and "24 cells" in dialog.get("message", ""), f"the prompt counts the open scene's cells: {dialog}")
    await ed.call("respond_dialog", choice="cancel")
    ed.check(await no_dialog(ed), "Cancel closed it")

    # R110: the selected rule's cells outlined in the Scene view (the top row: 6 cells)
    await click_item(ed, f"##rule{edge}", RULES_WINDOW)
    count = None
    for _ in range(20):
        count = outlined_cells(ed)
        if count:
            break
        await ui_input.frames(ed, 2)
    ed.check_eq(count, 6, "the edge rule's cells are outlined")
    await rules_shot(ed, "scene-outline")

    # R110: Alt+click on a generated tile (a tile tool up on Walls) selects the rule that made it
    walls = (await ed.call("find_entities", scene=sid, name="Walls"))["entities"][0]["id"]
    await ed.call("select_entities", scene=sid, entities=[walls])
    await ed.call("run_command", id="tilePalette.paint")
    rect = (await ed.call_raw("screenshot", {"view": "scene", "scene": sid, "max_width": 0})).structured["view_rect_in_window"]
    # the floating Tile Rules window covers part of the view: the cell is brought to a corner of the
    # view outside it
    win = (await ui(ed).find(RULES_ROOT_ITEM, RULES_WINDOW))["window_rect"]
    spot = None
    for fx, fy in ((0.12, 0.15), (0.88, 0.15), (0.12, 0.85), (0.88, 0.85), (0.5, 0.15), (0.5, 0.85)):
        px, py = rect["x"] + rect["width"] * fx, rect["y"] + rect["height"] * fy
        if not (win["x"] - 20 <= px <= win["x"] + win["width"] + 20 and win["y"] - 20 <= py <= win["y"] + win["height"] + 20):
            spot = (fx, fy)
            break
    ed.check(spot is not None, f"a part of the Scene view {rect} outside the Tile Rules window {win}")
    world = ((2 + 0.5) * CELL, (1 + 0.5) * CELL)
    centre = (world[0] - (spot[0] - 0.5) * rect["width"] * ZOOM, world[1] + (spot[1] - 0.5) * rect["height"] * ZOOM)
    await ed.call("set_scene_camera", scene=sid, center=list(centre), zoom=ZOOM)
    await ui_input.frames(ed, 4)
    await ui(ed).click(ui(ed).at(rect, (rect["width"] * spot[0], rect["height"] * spot[1])), modifier="alt")
    await probe(ed, f"tileRules.selected.{full}")
    ed.check(await generated_tile(ed, sid, 2, 1) >= 0, "the clicked cell holds a generated tile")

    # R110: the coverage of the active Rule layer; Ground off leaves the inside uncovered, a click frames a cell
    await click_item(ed, "##groupEnabled1", RULES_WINDOW)
    await until_file(ed, lambda d: next(g for g in walls_groups(ed) if g["name"] == "Ground").get("enabled") is False, "Ground off")
    await until_tile(ed, sid, 2, 1, -1, "the inside lost its tiles")
    await click_item(ed, "##coverageActive", RULES_WINDOW)
    before = (await ed.call("set_scene_camera", scene=sid))
    await click_item(ed, "##coverageCell1_0", RULES_WINDOW)
    await ui_input.frames(ed, 4)
    after = (await ed.call("set_scene_camera", scene=sid))
    ed.check(json.dumps(before.get("camera")) != json.dumps(after.get("camera")), f"a coverage cell framed the view: {before} {after}")
    await rules_shot(ed, "coverage")
    await ed.call("undo", scope="project")
    await until_tile(ed, sid, 2, 1, 5, "undo brought Ground back")

    # R110 with the window docked beside the Scene view: the outline in full sight
    await dock_rules_window(ed, sid)
    await click_item(ed, f"##rule{edge}", RULES_WINDOW)
    count = None
    for _ in range(20):
        count = outlined_cells(ed)
        if count == 6:
            break
        await ui_input.frames(ed, 2)
    ed.check_eq(count, 6, "docked, the edge rule's cells are outlined")
    await rules_shot(ed, "scene-outline-docked")


def tile_ids(tiles: list) -> list:
    return [t if isinstance(t, int) else t["tile"] for t in tiles]


async def terrain_set_and_remap_dialogs(ed: Editor) -> None:
    """R109 (R30, R31): New Group from Terrain Set... turns the tileset's sides set (Ground: Water) into
    a group and Water into a value; Duplicate and Remap... copies Ground with Solid mapped to Water and
    its tiles a column over, greyed out with the reason while the shift leaves the sheet; each dialog
    is one project undo step"""
    steps = await project_steps(ed, "New Group from Terrain Set")
    await click_item(ed, "##fromTerrain", RULES_WINDOW)
    dialog = await dialog_now(ed, "New Group from Terrain Set")
    ed.check(dialog is not None, "the terrain-set dialog opened")
    ed.check({"set", "value_0", "name"} <= {f["name"] for f in dialog.get("fields", [])}, f"its fields: {dialog}")
    await ed.call("respond_dialog", values={"set": "Ground", "value_0": "New value Water", "name": "Shore"})
    await ui_input.frames(ed, 8)
    await rules_shot(ed, "terrain-set-dialog")
    await ed.call("respond_dialog", choice="ok")
    ed.check(await no_dialog(ed), "Write closed the dialog")
    doc = await until_file(ed, lambda d: any(g["name"] == "Shore" for g in walls_groups(ed)), "the terrain set wrote a group")
    water = next((v for v in doc["values"] if v["name"] == "Water"), None)
    ed.check(water is not None and water["color"].lower() == "#3a6fd8", f"the terrain became a value in its colour: {doc['values']}")
    shore = next(g for g in walls_groups(ed) if g["name"] == "Shore")
    ed.check(len(shore["rules"]) > 0, f"a rule per tile with peering data: {shore}")
    for rule in shore["rules"]:
        rows = [row.split(" ") for row in rule["pattern"]]
        ed.check_eq(rows[len(rows) // 2][len(rows) // 2], "Water", f"a Water tile's rule asks Water at its cell: {rule}")
        ed.check(all(token in (".", "Water", "!Water") for row in rows for token in row), f"and Water or not around it: {rule}")
    ed.check_eq(await project_steps(ed, "New Group from Terrain Set") - steps, 1, "one undo step")

    # Duplicate and Remap of the Ground group (selected by its row)
    groups = walls_groups(ed)
    ground_index = next(i for i, g in enumerate(groups) if g["name"] == "Ground")
    await click_item(ed, f"##group{ground_index}", RULES_WINDOW)
    await ui_input.frames(ed, 4)
    steps = await project_steps(ed, "Duplicate and Remap")
    await click_item(ed, "##remap", RULES_WINDOW)
    dialog = await dialog_now(ed, "Duplicate and Remap")
    ed.check(dialog is not None, "the remap dialog opened")
    ed.check({"whole_layer", "name", "shift_x", "shift_y", "map_Solid", "map_Water"} <= {f["name"] for f in dialog.get("fields", [])},
             f"its fields, a group selected: {dialog}")
    before = rules_doc(ed)
    # block_3x3 takes three columns of the four-column sheet: two columns over leaves it
    await ed.call("respond_dialog", values={"name": "Ground_2", "shift_x": 2, "shift_y": 0, "map_Solid": "Water"})
    await ui_input.frames(ed, 8)
    dialog = await dialog_now(ed, "Duplicate and Remap")
    ed.check("ok" in dialog.get("disabled_choices", []) and dialog.get("error"), f"Write greyed out with the reason: {dialog}")
    ed.check_eq(rules_doc(ed), before, "nothing written")
    await ed.call("respond_dialog", values={"shift_x": 1})
    await ui_input.frames(ed, 8)
    await rules_shot(ed, "remap-dialog")
    await ed.call("respond_dialog", choice="ok")
    ed.check(await no_dialog(ed), "Write closed the dialog")
    await until_file(ed, lambda d: any(g["name"] == "Ground_2" for g in walls_groups(ed)), "the remap wrote a copy")
    ground = next(g for g in walls_groups(ed) if g["name"] == "Ground")
    copy = next(g for g in walls_groups(ed) if g["name"] == "Ground_2")
    ed.check_eq(len(copy["rules"]), len(ground["rules"]), "a copy of every rule")
    for a, b in zip(ground["rules"], copy["rules"]):
        ed.check_eq(b["pattern"], [row.replace("Solid", "Water") for row in a["pattern"]], "Solid became Water")
        ed.check_eq(tile_ids(b["tiles"]), [t + 1 for t in tile_ids(a["tiles"])], "each tile a column over")
        ed.check(b["id"] != a["id"] and b["salt"] != a["salt"], f"each copy has its own id and salt: {a} {b}")
    ed.check_eq(await project_steps(ed, "Duplicate and Remap") - steps, 1, "one undo step")
    await ed.call("undo", scope="project")
    await until_file(ed, lambda d: not any(g["name"] == "Ground_2" for g in walls_groups(ed)), "undo took the copy back")


async def test_tile_rules_window(ed: Editor):
    """S106 AC25 (R105 to R109): double-click opens the asset; a value added (the least used colour);
    a rule built by clicks: the value table's row chooses Solid, Add Group and Add Rule, the pattern
    grid's ring grows the pattern, a second click flips a cell to "not" and a right click clears it
    (stored trimmed), a tile picked; each a project undo step, and undo restores the file and the
    window; Ctrl+D duplicates with a new id and salt; a drag reorders rules; an unused value deletes at
    once, a used one asks with its counts in a modal an agent answers; the template, terrain-set and remap
    dialogs write groups; then, with the window docked, the scene parts (tile_rules_in_a_scene)"""
    rows: list = []
    try:
        made = await ed.call("edit_tile_rules", path=RULES, output=True, values=[{"name": "Solid", "collision": "solid"}],
                             layers=[{"name": "Walls", "tileset": TILESET}])
        ed.check((ed.project / RULES).exists(), f"the fixture asset was written: {json.dumps(made)[:400]}")
        solid = rules_doc(ed)["values"][0]
        # R105: a double-click in the Project window opens it
        await ed.call("sync_files", full=False)
        async def rules_open() -> bool:
            return await ui(ed).find("##addValue", RULES_WINDOW, frames=1) is not None

        # the window may open over the entry: a resend waits until a slow first one would show
        ed.check(await ui(ed).double_click(await project_entry(ed, "cave.tilerules"), until=rules_open, effect_frames=120),
                 "the double-click opened the Tile Rules window")
        await ui_input.frames(ed, 6)

        # R105, R108: Add Value takes the palette's least used colour
        steps = await project_steps(ed, "Add Value")
        await click_item(ed, "##addValue", RULES_WINDOW)
        doc = await until_file(ed, lambda d: len(d.get("values", [])) == 2, "Add Value wrote a second value")
        # the fixed palette's first colour no value has yet (levels::paletteColor, the Levels' palette, as #rrggbb)
        palette = ["#5ea14f", "#d96b4f", "#4d85d9"]
        expected = next(c for c in palette if c != solid["color"].lower())
        ed.check_eq(doc["values"][1]["color"].lower(), expected, f"the least used colour after {solid['color']} (R108)")
        ed.check_eq(await project_steps(ed, "Add Value") - steps, 1, "one undo step")

        # the value table's row chooses Solid for the pattern; a group and a rule requiring it
        await click_item(ed, f"##valueRow{solid['value']}", RULES_WINDOW)
        await click_item(ed, "##addGroup", RULES_WINDOW)
        await until_file(ed, lambda d: len(next(l for l in d["layers"] if l["name"] == "Walls").get("groups", [])) == 1, "Add Group")
        await ui_input.frames(ed, 4)
        await click_item(ed, "##addRule", RULES_WINDOW)
        doc = await until_file(ed, lambda d: walls_groups(ed) and walls_groups(ed)[0].get("rules"), "Add Rule")
        rule = walls_groups(ed)[0]["rules"][0]
        ed.check_eq(rule["pattern"], ["Solid"], "a new rule requires the chosen value at its centre")
        await ui_input.frames(ed, 6)

        def pattern(d: dict) -> list:
            return next(l for l in d["layers"] if l["name"] == "Walls")["groups"][0]["rules"][0]["pattern"]

        # the 3 x 3 grid around a side-1 pattern: north of the centre grows it to 3
        await probe_click(ed, "tileRules.pattern.0.1")
        await until_file(ed, lambda d: pattern(d) == [". Solid .", ". Solid .", ". . ."], "a click in the ring grows the pattern")
        # now a 5 x 5 grid: the same cell is (1, 2); a second click flips it to "not"
        await probe_click(ed, "tileRules.pattern.1.2")
        await until_file(ed, lambda d: pattern(d) == [". !Solid .", ". Solid .", ". . ."], "a second click flips the cell to not")
        # a right click clears it, and the stored pattern is trimmed back to one cell
        await probe_click(ed, "tileRules.pattern.1.2", button="3")
        await until_file(ed, lambda d: pattern(d) == ["Solid"], "a right click clears the cell; the pattern is stored trimmed")
        await probe_click(ed, "tileRules.pattern.0.1")
        await probe_click(ed, "tileRules.pattern.1.2")
        await until_file(ed, lambda d: pattern(d) == [". !Solid .", ". Solid .", ". . ."], "the edge rule's pattern")
        names = [e["name"] for e in (await ed.call("get_undo_history", scope="project", limit=50))["entries"]]
        ed.check("Clear Pattern Cell" in names and "Edit Pattern" in names, f"each click is a project step: {names[:12]}")

        # a tile picked from the sheet: an alternative
        await probe_click(ed, "tileRules.tile.5")
        await until_file(ed, lambda d: walls_groups(ed)[0]["rules"][0].get("tiles") == [5], "the picked tile is the rule's alternative")
        await rules_shot(ed, "rule-editor")
        # R106: undo restores the file, and the window shows the restored asset (the next pick
        # starts from it: tile 6 alone, not 5 and 6)
        await ed.call("undo", scope="project")
        await until_file(ed, lambda d: not walls_groups(ed)[0]["rules"][0].get("tiles"), "undo restored the asset")
        await ui_input.frames(ed, 8)
        await probe_click(ed, "tileRules.tile.6")
        await until_file(ed, lambda d: walls_groups(ed)[0]["rules"][0].get("tiles") == [6], "the window re-read the undone file")

        # Ctrl+D (the catalog's tileRules.duplicate) with the rule selected: a copy with a new id and salt
        first = walls_groups(ed)[0]["rules"][0]
        await click_item(ed, f"##rule{first['id']}", RULES_WINDOW)
        await ui(ed).key("ctrl+d")
        doc = await until_file(ed, lambda d: len(walls_groups(ed)[0]["rules"]) == 2, "Ctrl+D duplicated the rule")
        copy = walls_groups(ed)[0]["rules"][1]
        ed.check(copy["id"] != first["id"] and copy["salt"] != first["salt"], f"the copy has its own id and salt (O5): {first} {copy}")
        ed.check_eq((copy["pattern"], copy.get("tiles")), (first["pattern"], first.get("tiles")), "and the same pattern and tiles")
        await ui_input.frames(ed, 6)
        await rules_shot(ed, "rule-list")

        # R105: dragging the second rule onto the first puts it first
        order = [r["id"] for r in walls_groups(ed)[0]["rules"]]
        src = await ui(ed).find(f"##rule{order[1]}", RULES_WINDOW)
        dst = await ui(ed).find(f"##rule{order[0]}", RULES_WINDOW)
        ed.check(src is not None and dst is not None, "both rule rows are drawn")
        await ui(ed).drag(ui(ed).centre(src["rect"]), ui(ed).centre(dst["rect"]), steps=16)
        await until_file(ed, lambda d: [r["id"] for r in walls_groups(ed)[0]["rules"]] == [order[1], order[0]], "the drag reordered the rules")
        ed.check_eq((await ed.call("get_undo_history", scope="project", limit=5))["entries"][0]["name"], "Move Rule", "one Move Rule step")

        # R107: an unused value deletes at once
        unused = rules_doc(ed)["values"][1]["value"]
        await click_item(ed, f"##deleteValue{unused}", RULES_WINDOW)
        await until_file(ed, lambda d: len(d.get("values", [])) == 1, "the unused value was deleted at once")
        ed.check(await no_dialog(ed, 6), "no question for an unused value")
        # a used one asks with its counts; Cancel keeps it, Delete takes it and its rules, undo brings both back
        await click_item(ed, f"##deleteValue{solid['value']}", RULES_WINDOW)
        dialog = await dialog_now(ed, "Delete")
        ed.check(dialog is not None, "deleting a used value opened a modal")
        ed.check("2 rules" in dialog.get("message", "") and "cells" in dialog.get("message", ""), f"it says how many rules and cells use it: {dialog}")
        ed.check({"yes", "cancel"} <= set(dialog.get("choices", [])), f"an agent can answer it: {dialog}")
        await rules_shot(ed, "delete-used-value")
        await ed.call("respond_dialog", choice="cancel")
        ed.check(await no_dialog(ed), "Cancel closed it")
        ed.check_eq(len(rules_doc(ed).get("values", [])), 1, "Cancel kept the value")
        await click_item(ed, f"##deleteValue{solid['value']}", RULES_WINDOW)
        ed.check(await dialog_now(ed, "Delete") is not None, "the modal again")
        await ed.call("respond_dialog", choice="yes")
        ed.check(await no_dialog(ed), "Delete closed it")
        doc = await until_file(ed, lambda d: not d.get("values"), "Delete removed the value")
        ed.check_eq(walls_groups(ed)[0].get("rules", []), [], "and the rules that used it")
        await ed.call("undo", scope="project")
        await until_file(ed, lambda d: len(d.get("values", [])) == 1 and len(walls_groups(ed)[0].get("rules", [])) == 2, "undo restored the value and its rules")
        await ui_input.frames(ed, 8)

        # R109: New Group from Template... shows the rules and a preview, then writes the group
        await click_item(ed, "##fromTemplate", RULES_WINDOW)
        dialog = await dialog_now(ed, "New Group from Template")
        ed.check(dialog is not None, "the template dialog opened")
        fields = {f["name"] for f in dialog.get("fields", [])}
        ed.check({"template", "origin", "value", "outer", "name"} <= fields, f"its fields: {dialog}")
        await ed.call("respond_dialog", values={"template": "Block 3x3", "origin": 0, "value": "Solid", "name": "Ground"})
        await ui_input.frames(ed, 8)
        await probe(ed, "tileRules.templatePreview")
        await rules_shot(ed, "template-dialog")
        await ed.call("respond_dialog", choice="ok")
        ed.check(await no_dialog(ed), "Write closed the dialog")
        doc = await until_file(ed, lambda d: any(g["name"] == "Ground" for g in walls_groups(ed)), "the template wrote a group")
        ground = next(g for g in walls_groups(ed) if g["name"] == "Ground")
        ed.check_eq((ground["template"]["name"], len(ground["rules"]), ground["rules"][-1]["piece"]), ("block_3x3", 9, "full"), f"block_3x3's nine rules: {ground}")
        await ui_input.frames(ed, 8)
        await rules_shot(ed, "window")
        rows = walls_groups(ed)
        await terrain_set_and_remap_dialogs(ed)
        await tile_rules_in_a_scene(ed)
    finally:
        await ui(ed).release_all()
        await close_rules_window(ed)
    ed.check(len(rows) == 2, f"two groups at the end: {[g['name'] for g in rows]}")
# ---- S106 M7, objects on the grid (docs/specs/S106-level-design.md R96, R98 to R100, R112; the
# objects part of AC26): an Object Layer made from the menu and from the palette, the Objects tab,
# place, drag, duplicate, limits, right-drag erase, Alt+click pick, the lock and the Project
# window's drops, driven like a person

O: dict = {}
O_CENTER = (96.0, 96.0)
O_ZOOM = 1.0


def write_placement(ed: Editor, prefab: str, block: str) -> None:
    """A prefab file's placement block on disk (what the Objects tab writes), its time past the
    editor's last write so the change is picked up"""
    path = ed.project / prefab
    previous = path.stat().st_mtime_ns
    path.write_text(path.read_text().rstrip("\n") + "\nplacement:\n" + block)
    stamp = path.stat()
    os.utime(path, ns=(stamp.st_atime_ns, max(previous, stamp.st_mtime_ns) + 2_000_000_000))


async def scene_prefab(ed: Editor, sid: int, name: str) -> str:
    """A prefab of one empty GameObject (it draws nothing, so the view frames it), its source deleted"""
    entity = (await ed.call("create_entity", scene=sid, name=name))["entity_id"]
    path = f"assets/art/{name}.prefab"
    await ed.call("create_prefab", scene=sid, entity=entity, path=path)
    await ed.call("delete_entities", scene=sid, entities=[entity])
    return path


async def o_rect(ed: Editor) -> dict:
    if "rect" not in O:
        result = await ed.call_raw("screenshot", {"view": "scene", "scene": O["scene"], "max_width": 0})
        O["rect"] = result.structured["view_rect_in_window"]
    return O["rect"]


async def ocell(ed: Editor, col: float, row: float) -> tuple[int, int]:
    """The window pixel of a cell's centre in the objects scene (16 world units a cell, 1 a pixel)"""
    rect = await o_rect(ed)
    x = rect["width"] / 2 + ((col + 0.5) * CELL - O_CENTER[0]) / O_ZOOM
    y = rect["height"] / 2 - ((row + 0.5) * CELL - O_CENTER[1]) / O_ZOOM
    return ui(ed).at(rect, (x, y))


async def o_objects(ed: Editor) -> dict:
    """(x, y) -> the prefab names of the objects standing in that cell"""
    read = await ed.call("get_tilemap", scene=O["scene"], entity=O["grid"], include_tiles=True)
    cells: dict = {}
    for item in read.get("objects", []):
        cells.setdefault(tuple(item["cell"]), []).append(Path(item["prefab"]).stem if item.get("prefab") else None)
    return cells


async def o_undo_names(ed: Editor) -> list[str]:
    got = await ed.call("get_undo_history", scene=O["scene"], scope="scene", limit=200)
    return [entry["name"] for entry in reversed(got["entries"])]


def frames_drawn(ed: Editor) -> int | None:
    """How many object frames the Scene view drew in the last frame (its probe name)"""
    for name in ed.ui_items():
        if name.startswith("objects.frames."):
            return int(name.rsplit(".", 1)[1])
    return None


async def test_objects_tab_place_drag_and_duplicate(ed: Editor):
    """R48, R96, R112: an Object Layer's row makes the palette show the Objects tab; Paint places the
    chosen prefab at the clicked cell, the same press drags it, a press on an object drags it and
    Ctrl+drag duplicates it, each one undo step; objects that draw nothing get a frame in their colour"""
    sid = (await ed.call("create_scene", name="Objects", type="2d"))["scene"]["id"]
    O["scene"] = sid
    await ed.call("select_scene", scene=sid)
    coin = await scene_prefab(ed, sid, "Coin")
    hero = await scene_prefab(ed, sid, "Hero")
    write_placement(ed, coin, "  color: [0.95, 0.8, 0.25, 1]\n")
    write_placement(ed, hero, "  color: [0.9, 0.3, 0.3, 1]\n  maxPerLevel: 1\n  limit: moveexisting\n")
    await ed.call("sync_files", paths=[coin, hero])
    O["coin"], O["hero"] = coin, hero
    await ed.call("run_command", id="gameobject.create.2DObject.objectLayer")
    layer = (await ed.call("get_selection", scene=sid))["entities"][0]["id"]
    parent = (await ed.call("get_entity", scene=sid, entity=layer)).get("parent")
    O["layer"], O["grid"] = layer, parent if isinstance(parent, int) else parent["id"]
    await ed.call("run_command", id="window.tilePalette")
    await ed.call("set_scene_camera", scene=sid, center=list(O_CENTER), zoom=O_ZOOM)
    ui(ed).focus()
    await ui_input.frames(ed, 6)
    await ui(ed).reveal("##layerRow.Objects", PALETTE)
    await click_item(ed, "##objectPrefab.Coin")
    await tool(ed, "Paint")
    await shot104(ed, "objects-tab")

    await ui(ed).click(await ocell(ed, 2, 2))
    ed.check_eq((await o_objects(ed)).get((2, 2)), ["Coin"], "a click placed a Coin in the cell")
    ed.check_eq((await o_undo_names(ed))[-1], "Place Coin", "its step")

    steps = len(await o_undo_names(ed))
    await ui(ed).drag(await ocell(ed, 4, 2), await ocell(ed, 6, 3), steps=8)
    objects = await o_objects(ed)
    ed.check((4, 2) not in objects and objects.get((6, 3)) == ["Coin"], f"the press placed a Coin and dragged it to (6, 3): {objects}")
    names = await o_undo_names(ed)
    ed.check_eq((len(names) - steps, names[-1]), (1, "Place Coin"), f"place and drag are one step: {names}")

    await ui(ed).drag(await ocell(ed, 2, 2), await ocell(ed, 2, 5), steps=8)
    objects = await o_objects(ed)
    ed.check((2, 2) not in objects and objects.get((2, 5)) == ["Coin"], f"a press on the Coin dragged it: {objects}")
    ed.check(len(await o_undo_names(ed)) == len(names) + 1 and (await o_undo_names(ed))[-1].startswith("Move "), "one Move step")

    await ui(ed).drag(await ocell(ed, 2, 5), await ocell(ed, 8, 5), steps=8, modifier="ctrl")
    objects = await o_objects(ed)
    ed.check(objects.get((2, 5)) == ["Coin"] and objects.get((8, 5)) == ["Coin"], f"Ctrl+drag duplicated the Coin: {objects}")
    ed.check((await o_undo_names(ed))[-1].startswith("Duplicate "), "one Duplicate step")

    await ui(ed).move(await ocell(ed, 12, 12))
    await ui_input.frames(ed, 4)
    ed.check_eq(frames_drawn(ed), 3, "each Coin, which draws nothing, has its frame")
    await shot104(ed, "objects-placed-frames")


async def test_objects_limits_erase_pick_and_lock(ed: Editor):
    """R51 through the tool: Move Existing moves the Hero there is (a duplicate too), Prevent
    refuses; R98 a right drag erases the objects whose cell it crosses; R99 Alt+click picks an
    object's prefab; R100 a locked Object Layer refuses"""
    sid = O["scene"]
    await click_item(ed, "##objectPrefab.Hero")
    await tool(ed, "Paint")
    await ui(ed).click(await ocell(ed, 1, 1))
    await ui(ed).click(await ocell(ed, 9, 1))
    heroes = [xy for xy, names in (await o_objects(ed)).items() if "Hero" in names]
    ed.check_eq(heroes, [(9, 1)], "Max Per Level 1, Move Existing: the second click moved the Hero")
    await ui(ed).drag(await ocell(ed, 9, 1), await ocell(ed, 9, 3), steps=8, modifier="ctrl")
    heroes = [xy for xy, names in (await o_objects(ed)).items() if "Hero" in names]
    ed.check_eq(heroes, [(9, 3)], "a Ctrl+drag past the limit moves it instead of duplicating")

    # Prevent, chosen in the tab: one undo step on the project history, written in the prefab
    await click_item(ed, "Limit##objectLimit")
    await ui(ed).click_item("Prevent", "##Combo")
    await ui_input.frames(ed, 4)
    ed.check("limit: prevent" in (ed.project / O["hero"]).read_text(), "the tab wrote the block's limit")
    steps = len(await o_undo_names(ed))
    await ui(ed).drag(await ocell(ed, 9, 3), await ocell(ed, 10, 3), steps=8, modifier="ctrl")
    ed.check("limit_reached" in await status_message(ed), f"the duplicate is refused: {await status_message(ed)!r}")
    await ui(ed).click(await ocell(ed, 3, 8))
    heroes = [xy for xy, names in (await o_objects(ed)).items() if "Hero" in names]
    ed.check_eq(heroes, [(9, 3)], "Prevent: still one Hero, where it was")
    ed.check_eq(len(await o_undo_names(ed)), steps, "the refusals left no step")

    await ui(ed).drag(await ocell(ed, 0, 5), await ocell(ed, 9, 5), steps=10, button="3")
    objects = await o_objects(ed)
    ed.check((2, 5) not in objects and (8, 5) not in objects and objects.get((6, 3)) == ["Coin"], f"the right drag erased row 5 only: {objects}")
    ed.check_eq((await o_undo_names(ed))[-1], "Erase Objects", "one Erase Objects step")

    await ui(ed).click(await ocell(ed, 6, 3), modifier="alt")
    ed.check("Layer: Objects" in await status_message(ed), f"Alt+click picked on the Object Layer: {await status_message(ed)!r}")
    await ui(ed).click(await ocell(ed, 0, 7))
    ed.check_eq((await o_objects(ed)).get((0, 7)), ["Coin"], "the picked prefab, a Coin, is the brush")

    await click_item(ed, "##layerLock.Objects")
    steps = len(await o_undo_names(ed))
    await ui(ed).click(await ocell(ed, 5, 7))
    ed.check((5, 7) not in await o_objects(ed), "the locked layer was not placed on")
    ed.check("is locked" in await status_message(ed), f"the status says why: {await status_message(ed)!r}")
    ed.check_eq(len(await o_undo_names(ed)), steps, "no step")
    await shot104(ed, "objects-locked-layer")
    await click_item(ed, "##layerLock.Objects")

    # a prefab dropped from the Project window snaps to the cell under the Object Layer
    await close_window(ed, PALETTE)
    start = await project_entry(ed, "Coin.prefab")
    await ed.call("focus_window", window="scene")
    await ui(ed).drag(start, await ocell(ed, 3, 7))
    await ui_input.frames(ed, 4)
    objects = await o_objects(ed)
    ed.check_eq(objects.get((3, 7)), ["Coin"], f"the drop landed in cell (3, 7): {objects}")
    dropped = next(o for o in (await ed.call("get_tilemap", scene=sid, entity=O["grid"], include_tiles=True))["objects"] if o["cell"] == [3, 7])
    position = (await ed.call("get_entity", scene=sid, entity=dropped["entity"]["id"], components=["transform"]))["components"]["transform"]["position"]
    ed.check_eq([round(position[0], 3), round(position[1], 3)], [56.0, 120.0], "at the cell's centre (Cell Center snap)")
    await ed.call("run_command", id="window.tilePalette")
    await ui_input.frames(ed, 4)


async def test_objects_tab_takes_a_dragged_prefab_and_makes_object_layers(ed: Editor):
    """R112: a prefab dragged from the Project window into the Objects tab gets a placement block (one
    step of the project history); the layers list makes an Object Layer under the Grid"""
    sid = O["scene"]
    gem = await scene_prefab(ed, sid, "Gem")
    ed.check("placement" not in (ed.project / gem).read_text(), "a prefab without a block")
    # the palette follows the selection's Grid: the Object Layer selected again shows its Objects tab
    await ed.call("select_entities", scene=sid, entities=[O["layer"]])
    await ui_input.frames(ed, 4)
    start = await project_entry(ed, "Gem.prefab")
    # the floating palette may cover the Project window's entry: then it moves up by its title bar
    close = await ui(ed).find("#CLOSE", PALETTE)
    first = await ui(ed).find("###tool_Select", PALETTE)
    ed.check(close is not None and first is not None, "the palette's title bar and toolbar")
    right, top = ui(ed).centre(close["rect"])
    left = ui(ed).at(first["rect"])[0]
    bottom = top + 460
    if left - 16 <= start[0] <= right + 16 and top - 16 <= start[1] <= bottom:
        await ui(ed).drag((right - 120, top), (right - 120, ui(ed).at([0, 70])[1]), steps=8)
        await ui_input.frames(ed, 4)
    # (the drop lands 40 px under the filter: kept in view)
    box = (await ui(ed).reveal("##objectFilter", PALETTE, room=ui_input.ROOM))["rect"]
    await ui(ed).drag(start, ui(ed).at(box, (box["width"] / 2, box["height"] + 40)), steps=12)
    await ui_input.frames(ed, 6)
    ed.check("placement:" in (ed.project / gem).read_text(), "the drop gave Gem a placement block")
    # (a row under the filter: scrolled to, so a row cut at the edge is not taken for a missing one)
    await ui(ed).reveal("##objectPrefab.Gem", PALETTE)
    project_steps = [e["name"] for e in (await ed.call("get_undo_history", scope="project", limit=50))["entries"]]
    ed.check(any(name == "Add Placement Gem" for name in project_steps), f"one step of the project history: {project_steps[:5]}")
    await shot104(ed, "objects-tab-dropped")

    await ed.call("select_entities", scene=sid, entities=[O["grid"]])
    await ui_input.frames(ed, 4)
    await click_item(ed, "##addObjectLayer")
    await ui_input.frames(ed, 4)
    made = (await ed.call("get_selection", scene=sid))["entities"][0]
    ed.check(made["id"] != O["layer"], f"a second Object Layer: {made}")
    got = await ed.call("get_entity", scene=sid, entity=made["id"])
    ed.check("objectlayer" in got["components"], f"it is an Object Layer: {list(got['components'])}")
    ed.check(bool(await ui(ed).find(f"##layerRow.{made['name']}", PALETTE)), "its row in the layers list")
    ed.check(bool(await ui(ed).find("##objectFilter", PALETTE)), "made active: the Objects tab shows")


async def test_import_dialog_options_reach_the_importer(ed: Editor):
    """S106 R117, AC26 (the import dialog): a .ldtk dragged into the Scene view opens the import dialog
    with Linked, Levels, Levels as Prefabs, Auto-layers, the object mapping and the tilesets folder, and
    the report; the options it is answered with (one level, Rules, a prefab for Door) are the
    importer's"""
    folder = ed.project / "assets" / "art"
    (folder / "art").mkdir(parents=True, exist_ok=True)
    for image in ("terrain.png", "props.png", "sky.png"):
        (folder / "art" / image).write_bytes(pngdiff.encode(64, 64, bytes([90, 140, 60, 255] * (64 * 64))))
    source = Path(__file__).resolve().parents[3] / "editor/tests/fixtures/tilemaps/ldtk_levels.ldtk"
    (folder / "dialog_levels.ldtk").write_text(source.read_text())
    await ed.call("sync_files", full=True)
    sid = (await ed.call("create_scene", name="Import Dialog", type="2d"))["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    gate = (await ed.call("create_entity", scene=sid, name="Gate"))["entity_id"]
    await ed.call("create_prefab", scene=sid, entity=gate, path="prefabs/Gate.prefab")
    await close_window(ed, PALETTE)
    start = await project_entry(ed, "dialog_levels.ldtk")
    view = (await ed.call_raw("screenshot", {"view": "scene", "scene": sid, "max_width": 0})).structured["view_rect_in_window"]
    await ui(ed).drag(start, ui(ed).at(view, (view["width"] / 2, view["height"] / 2)))
    dialog = None
    for _ in range(80):
        dialog = (await ed.call("editor_status")).get("dialog")
        if dialog and "Import Map" in dialog.get("title", ""):
            break
        await ui_input.frames(ed, 2)
    ed.check(dialog and "Import Map" in dialog.get("title", ""), f"the drop opened the import dialog: {dialog}")
    fields = {f["name"]: f for f in dialog.get("fields", [])}
    for name in ("linked", "level", "levels_as_prefabs", "auto_layers", "tilesets_dir", "prefab.Player", "prefab.Door"):
        ed.check(name in fields, f"the dialog has {name}: {sorted(fields)}")
    ed.check("Cave" in fields["level"].get("options", []), f"one level or all: {fields['level']}")
    ed.check("not imported" in dialog.get("message", ""), f"the report: {dialog.get('message')}")
    await shot104(ed, "import-dialog")
    await ed.call("respond_dialog", choice="ok", values={"level": "Cave", "auto_layers": "Rules", "prefab.Door": "prefabs/Gate.prefab"})
    cave = []
    for _ in range(40):
        cave = (await ed.call("find_entities", scene=sid, name="Cave")).get("entities", [])
        if cave:
            break
        await ui_input.frames(ed, 2)
    ed.check_eq(len(cave), 1, "the one level chosen was imported")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Start"))["count"], 0, "and no other")
    mapimport = (await ed.call("get_entity", scene=sid, entity=cave[0]["id"], components=["mapimport"]))["components"]["mapimport"]
    ed.check_eq(mapimport.get("autoLayers"), "rules", f"Auto-layers reached the importer: {mapimport}")
    gates = [e for e in (await ed.call("find_entities", scene=sid, name="Gate")).get("entities", []) if "/Cave/" in "/" + e.get("path", "")]
    ed.check_eq(len(gates), 1, "Cave's Door is an instance of the prefab the mapping named")
    await shot104(ed, "import-dialog-imported")

# ---- S106 values (docs/specs/S106-level-design.md O1, R94, R96, R98 to R100, R104, R111, R134; the
# values parts of AC24): O1's fixed flow from an empty scene (a sheet dragged into the Scene view, the
# template chosen in Create Tilemap, two paint strokes: 6 inputs, no MCP edit) ending with a collider
# under the painted cells and art drawn by the rules on them; the value tools by real input, the Values
# tab, the overlay and its toggle, the status pill, Alt+click to the Values layer, the Layer
# Inspector's rows and the Tile Rules refusal on a layer with terrain

V: dict = {}
V_SHEET = "ground@16x16.png"


async def vshot(ed: Editor, name: str) -> None:
    """A screenshot of the editor into $JASPER_MCP_EVIDENCE_DIR (forwarded into the build image), else
    $JE_EVIDENCE_DIR, else the scratch directory"""
    root = os.environ.get("JASPER_MCP_EVIDENCE_DIR") or os.environ.get("JE_EVIDENCE_DIR") or str(ed.scratch.root)
    folder = Path(root) / "s106-values"
    folder.mkdir(parents=True, exist_ok=True)
    await ed.screenshot("editor", folder / f"{name}.png", focus=False, max_width=0)


def write_block_sheet(ed: Editor) -> None:
    """A 3 x 3 block of opaque 16 px tiles (corners, edges and centre for block_3x3), each its own colour"""
    data = bytearray()
    for y in range(48):
        for x in range(48):
            index = (y // 16) * 3 + x // 16
            data.extend([(60 + index * 20) & 255, (180 - index * 15) & 255, (20 + index * 25) & 255, 255])
    path = ed.project / "assets" / "art" / V_SHEET
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pngdiff.encode(48, 48, bytes(data)))


async def vcell(ed: Editor, col: float, row: float) -> tuple[int, int]:
    """The window pixel of a cell's centre in the O1 scene (16 screen pixels a cell)"""
    rect, cell = V["rect"], V["cell"]
    x = rect["width"] / 2 + ((col + 0.5) * cell - V["center"][0]) / V["zoom"]
    y = rect["height"] / 2 - ((row + 0.5) * cell - V["center"][1]) / V["zoom"]
    return ui(ed).at(rect, (x, y))


async def v_undo_names(ed: Editor) -> list[str]:
    got = await ed.call("get_undo_history", scene=V["scene"], scope="scene", limit=200)
    return [entry["name"] for entry in reversed(got["entries"])]


async def value_cells(ed: Editor) -> dict:
    """(x, y) -> the value name of each cell of the Values layer that holds one"""
    got = await ed.call("get_tilemap", scene=V["scene"], entity=V["values"], include_terrain=True, region=[-4, -4, 15, 12])
    grid = got["terrain"]
    out = {}
    for i, line in enumerate(grid["lines"]):
        for j, ch in enumerate(line):
            if ch != ".":
                out[(-4 + j, 12 - i)] = grid["legend"][ch]
    return out


async def generated_cells(ed: Editor) -> dict:
    """(x, y) -> the tiles the Rule layer's rules draw there, top first"""
    got = await ed.call("get_tilemap", scene=V["scene"], entity=V["walls"], include_tiles=True, region=[-4, -4, 15, 12], limit=4000)
    out: dict = {}
    for entry in sorted(got.get("entries", []), key=lambda e: e["order"]):
        out.setdefault(tuple(entry["cell"]), []).append(entry["tile"])
    return out


def probed(ed: Editor, prefix: str) -> str | None:
    """The rest of the name of the UI probe rect whose name starts with `prefix` (the last frame's)"""
    for name in ed.ui_items():
        if name.startswith(prefix):
            return name[len(prefix):]
    return None


async def dialog_titled(ed: Editor, title: str) -> dict | None:
    for _ in range(80):
        dialog = (await ed.call("editor_status")).get("dialog")
        if dialog and title in dialog.get("title", ""):
            return dialog
        await ui_input.frames(ed, 2)
    return None


async def test_o1_fixed_flow_paints_a_colliding_auto_tiled_level(ed: Editor):
    """O1, R94: from an empty scene and one tile sheet, 6 inputs on 3 surfaces (the Project window, Create
    Tilemap, the Scene view) make a level whose painted cells collide and are drawn by Tile Rules"""
    write_block_sheet(ed)
    await ed.call("sync_files", full=False)
    sid = (await ed.call("create_scene", name="O1", type="2d", path="scenes/O1"))["scene"]["id"]
    V["scene"] = sid
    await ed.call("select_scene", scene=sid)
    await close_window(ed, PALETTE)
    inputs, surfaces = 0, set()

    # 1: the sheet dragged from the Project window into the Scene view
    start = await project_entry(ed, V_SHEET)
    view = (await ed.call_raw("screenshot", {"view": "scene", "scene": sid, "max_width": 0})).structured["view_rect_in_window"]
    await ui(ed).drag(start, ui(ed).at(view, (view["width"] / 2, view["height"] / 2)))
    inputs += 1
    surfaces |= {"project", "scene"}
    dialog = await dialog_titled(ed, "Create Tilemap")
    ed.check(dialog is not None, "the drop opened Create Tilemap")
    fields = {f["name"]: f.get("value") for f in dialog.get("fields", [])}
    ed.check_eq((fields.get("tile_width"), fields.get("tile_height")), (16, 16), f"the tile size from the name: {dialog}")
    ed.check_in("template", fields, f"R94: the dialog offers the Tile Rules template: {dialog}")
    # 2, 3: the template list opened, block_3x3 chosen
    await ui(ed).click_item("Tile Rules", "CreateTilemap")
    inputs += 1
    await ui(ed).click_item("block_3x3", "##Combo")
    inputs += 1
    surfaces.add("create_tilemap")
    await ui_input.frames(ed, 4)
    await vshot(ed, "values-create-tilemap-template")
    # 4: Create
    await ui(ed).click_item("Create", "CreateTilemap")
    inputs += 1
    grids = []
    for _ in range(40):
        grids = (await ed.call("find_entities", scene=sid, name="Grid")).get("entities", [])
        if grids:
            break
        await ui_input.frames(ed, 2)
    ed.check(len(grids) == 1, f"a Grid was made: {grids}")
    V["grid"] = grids[0]["id"]
    read = await ed.call("get_tilemap", scene=sid, entity=V["grid"])
    kinds = {layer["name"]: layer for layer in read["layers"]}
    ed.check_eq(sorted((name, layer["kind"]) for name, layer in kinds.items()), [("Main", "rules"), ("Values", "values")],
                f"a Values layer and a Rule layer per rule layer: {read['layers']}")
    V["values"], V["walls"] = kinds["Values"]["entity"]["id"], kinds["Main"]["entity"]["id"]
    ed.check_eq(kinds["Main"]["value_source"]["id"], V["values"], "the Rule layer reads the Values layer")
    rules_file = ed.project / "assets" / "art" / "ground@16x16.tilerules"
    ed.check(rules_file.exists(), "the template's .tilerules was written beside the tileset")
    rules = json.loads(rules_file.read_text())
    ed.check_eq([(v["name"], v.get("collision")) for v in rules["values"]], [("Solid", "solid")], "one value Solid, which collides")
    ed.check_eq(rules["layers"][0]["groups"][0]["template"]["name"], "block_3x3", "the chosen template made the rules")
    collider = (await ed.call("get_entity", scene=sid, entity=V["values"], components=["tilemapcollider2d"]))["components"].get("tilemapcollider2d")
    ed.check(collider is not None and collider.get("source") == "values", f"a Tilemap Collider 2D with source Values: {collider}")
    ed.check_eq((await v_undo_names(ed))[-1:], ["Create Tilemap"], "one undo step")
    rows = [i for i in (await ed.call("find_ui_item", label="##layerRow.Values", window=PALETTE)).get("items", []) if i.get("visible", True)]
    ed.check(bool(rows), "the Tile Palette opened on the Values layer")
    badge = [i for i in (await ed.call("find_ui_item", label=f"##ExitSceneTool{sid}")).get("items", []) if i.get("visible", True)]
    ed.check(bool(badge), "Paint is armed in the Scene view")

    # the view frames the cells about the origin, 16 screen pixels a cell (no edit)
    grid = (await ed.call("get_entity", scene=sid, entity=V["grid"], components=["grid"]))["components"]["grid"]
    V["cell"] = float(grid["cellSize"][0])
    V["zoom"] = V["cell"] / 16.0
    V["center"] = (5 * V["cell"], 3 * V["cell"])
    await ed.call("set_scene_camera", scene=sid, center=list(V["center"]), zoom=V["zoom"])
    await ui_input.frames(ed, 4)
    V["rect"] = (await ed.call_raw("screenshot", {"view": "scene", "scene": sid, "max_width": 0})).structured["view_rect_in_window"]
    # 5, 6: two strokes, a floor and a wall
    await ui(ed).drag(await vcell(ed, 0, 0), await vcell(ed, 7, 0), steps=10)
    inputs += 1
    await ui(ed).drag(await vcell(ed, 0, 1), await vcell(ed, 0, 4), steps=8)
    inputs += 1
    await ui_input.frames(ed, 6)
    ed.check_eq(inputs, 6, "O1: six inputs")
    ed.check(len(surfaces) <= 3, f"O1: at most three surfaces: {surfaces}")

    painted = {(x, 0) for x in range(8)} | {(0, y) for y in range(1, 5)}
    values = await value_cells(ed)
    ed.check_eq(set(values), painted, f"the strokes painted Solid on their cells: {sorted(values)}")
    ed.check(all(name == "Solid" for name in values.values()), f"Solid: {values}")
    ed.check_eq((await v_undo_names(ed))[-2:], ["Paint Values", "Paint Values"], "one undo step a stroke")
    art = await generated_cells(ed)
    ed.check(all(art.get(cell) for cell in painted), f"the rules drew every painted cell: {sorted(art)}")
    ed.check(all(cell in painted for cell in art), f"and only them: {sorted(art)}")
    await vshot(ed, "values-o1-painted")

    # the collider under the painted cells: a ray down onto the floor stops at its top, in Play
    await ed.call("save_scene", scene=sid)
    await ed.call("tool_groups", enable=["physics"])
    await ed.call("play", action="start", scene=sid)
    try:
        await ed.call("wait", frames=3)
        cell = V["cell"]
        hit = await ed.call("query_physics", scene=sid, dimension="2d", shape="ray", origin=[4.5 * cell, 4 * cell], direction=[0, -1], max_distance=10 * cell)
        hits = hit.get("hits", [])
        ed.check(hits and hits[0]["name"].endswith("Values"), f"the floor collides: {hit}")
        ed.check(abs(hits[0]["distance"] - 3 * cell) < 0.01 * cell, f"at the floor's top, 3 cells down: {hits[0]}")
        missed = await ed.call("query_physics", scene=sid, dimension="2d", shape="ray", origin=[9.5 * cell, 4 * cell], direction=[0, -1], max_distance=10 * cell)
        ed.check(not missed.get("hits"), f"no collider where nothing was painted: {missed}")
    finally:
        await ed.call("play", action="stop")
    # O1 ends with the level checked: a read, not an edit
    checked = await ed.call("check_level", scene=sid, entity=V["grid"])
    ed.check_eq(checked["verdict"], "PASS", f"check_level passes the level the six inputs made: {checked}")
    # Play brought the Game view forward: the Scene view takes the next tests' input again
    await ed.call("focus_window", window="scene", scene=sid)
    await ui_input.frames(ed, 6)


async def test_value_tools_by_real_input(ed: Editor):
    """R96, R98: Box, Line, Flood, Eraser and Picker act on values; Shift and a right drag erase; each
    stroke one undo step. The Values tab lists the table, Erase first"""
    sid = V["scene"]
    await ed.call("select_entities", scene=sid, entities=[V["values"]])
    await ed.call("run_command", id="window.tilePalette")
    await ui_input.frames(ed, 6)
    for row in ("##valueRow.0", "##valueRow.Solid"):
        ed.check(bool(await ui(ed).find(row, PALETTE)), f"the Values tab's row {row}")
    await click_item(ed, "##valueRow.Solid")

    async def step(name: str) -> None:
        names = await v_undo_names(ed)
        ed.check_eq(names[-1], name, f"the step's name: {names[-3:]}")

    await tool(ed, "Box")
    await ui(ed).drag(await vcell(ed, 2, 6), await vcell(ed, 4, 7), steps=8)
    box = {(x, y) for x in range(2, 5) for y in range(6, 8)}
    ed.check(box <= set(await value_cells(ed)), "Box filled 3 x 2 cells")
    await step("Box Fill Values")
    await tool(ed, "Line")
    await ui(ed).drag(await vcell(ed, 6, 6), await vcell(ed, 9, 6), steps=8)
    ed.check({(x, 6) for x in range(6, 10)} <= set(await value_cells(ed)), "Line painted its cells")
    await step("Paint Values")
    await tool(ed, "Eraser")
    await ui(ed).click(await vcell(ed, 3, 6))
    ed.check((3, 6) not in await value_cells(ed), "the Eraser erased a value")
    await step("Erase Values")
    await tool(ed, "Paint")
    await ui(ed).click(await vcell(ed, 4, 6), modifier="shift")
    ed.check((4, 6) not in await value_cells(ed), "Shift erased with Paint")
    await step("Erase Values")
    await ui(ed).drag(await vcell(ed, 6, 6), await vcell(ed, 9, 6), steps=10, button="3")
    ed.check(not {(x, 6) for x in range(6, 10)} & set(await value_cells(ed)), "a right drag erased Paint's path")
    await step("Erase Values")
    # Flood with the Erase row empties the connected cells of the clicked value
    await click_item(ed, "##valueRow.0")
    await tool(ed, "Flood")
    await ui(ed).click(await vcell(ed, 2, 7))
    ed.check(not box & set(await value_cells(ed)), "Flood erased what was left of the box")
    await step("Flood Fill Values")
    # the Picker takes a cell's value and hands over to Paint
    await tool(ed, "Picker")
    await ui(ed).click(await vcell(ed, 0, 0))
    await ui(ed).click(await vcell(ed, 5, 8))
    ed.check_eq((await value_cells(ed)).get((5, 8)), "Solid", "the picked value was painted")
    await ui(ed).move(await vcell(ed, 3, 9))
    await ui_input.frames(ed, 4)
    await vshot(ed, "values-tab-and-overlay")


async def test_status_pill_and_alt_click_to_the_values_layer(ed: Editor):
    """R104: the pill reads the cell, its value, and the rule layer and rule that drew its top tile;
    R99: Alt+click on a Rule layer picks the value under it and makes the Values layer active"""
    await tool(ed, "Paint")
    await ui(ed).move(await vcell(ed, 2, 0))
    await ui_input.frames(ed, 6)
    # (2, 0) is in the floor: Solid both sides, empty above and below: block_3x3's edge_n
    ed.check_eq(probed(ed, "tilemap.status."), "Cell (2, 0) · Solid · Main: edge_n", "the status pill")
    await click_item(ed, "##layerRow.Main")
    await ui(ed).click(await vcell(ed, 5, 0), modifier="alt")
    ed.check("Layer: Values" in await status_message(ed), f"Alt+click jumped to the Values layer: {await status_message(ed)!r}")
    await tool(ed, "Paint")
    await ui(ed).click(await vcell(ed, 8, 8))
    ed.check_eq((await value_cells(ed)).get((8, 8)), "Solid", "with the picked value as the brush")


async def test_values_overlay_and_its_toggle(ed: Editor):
    """R104: the active Values layer's cells show in their colours while a tile tool is up; Gizmos >
    Show Values (display.show_values) shows every Values layer's without one"""
    sid = V["scene"]
    await tool(ed, "Paint")
    await ui(ed).move(await vcell(ed, 12, 10))
    await ui_input.frames(ed, 4)
    drawn = probed(ed, "tilemap.values.overlay.")
    ed.check(drawn is not None and int(drawn) > 0, f"the active Values layer's cells are drawn: {drawn}")
    await ui(ed).key("Escape")
    await ui(ed).key("Escape")
    await ui_input.frames(ed, 4)
    ed.check(probed(ed, "tilemap.values.overlay.") is None, "without a tool, no overlay")
    await ed.call("set_scene_camera", scene=sid, display={"show_values": True})
    await ui_input.frames(ed, 4)
    drawn = probed(ed, "tilemap.values.overlay.")
    ed.check(drawn is not None and int(drawn) > 0, f"Show Values draws them: {drawn}")
    await vshot(ed, "values-show-values")
    await ed.call("set_scene_camera", scene=sid, display={"show_values": False})
    await ui_input.frames(ed, 4)
    ed.check(probed(ed, "tilemap.values.overlay.") is None, "and turning it off hides them")


async def test_layer_inspector_rows(ed: Editor):
    """R111: a Rule layer shows Tile Rules, Rule Layer, Value Source and a read-only Generated Tiles;
    a Values layer Runtime Rules instead; both Edit Rules and Refresh, and Edit Rules opens the Tile
    Rules window on the layer's asset and rule layer. R134: Tile Rules dropped on a
    layer whose plane holds terrains is refused with the fix"""
    sid = V["scene"]
    await close_window(ed, PALETTE)
    await ed.call("tool_groups", enable=["editor_ux"])
    await ed.call("select_entities", scene=sid, entities=[V["walls"]])
    await ed.call("focus_window", window="inspector")
    await ui_input.frames(ed, 6)
    layout = await ed.call("get_inspector_layout", scene=sid, entities=[V["walls"]])
    rows = {row["label"]: row for row in layout["rows"]}
    for label in ("Tile Rules", "Rule Layer", "Value Source", "Generated Tiles"):
        ed.check_in(label, rows, f"a Rule layer's {label} row")
    ed.check(rows["Generated Tiles"].get("read_only"), f"Generated Tiles is read-only: {rows['Generated Tiles']}")
    ed.check("Runtime Rules" not in rows, "Runtime Rules is a Values layer's row")
    for label in ("Edit Rules", "Refresh##tileRulesRefresh"):
        ed.check(bool(await ui(ed).reveal(label, "Inspector")), f"the {label} button")
    await vshot(ed, "values-inspector-rule-layer")

    # R105, R111: Edit Rules opens the Tile Rules window on the layer's asset and its rule layer, also
    # when the window shows another rule layer of that asset (a second one, "Shadow", for the test)
    rules = "assets/art/ground@16x16.tilerules"
    await ed.call("edit_tile_rules", path=rules, output=True, layers=[{"name": "Shadow"}])

    async def editing(want: str) -> None:
        shown = None
        for _ in range(30):
            shown = probed(ed, "tileRules.editing.")
            if shown and shown.endswith(want):
                return
            await ui_input.frames(ed, 2)
        ed.fail(f"the Tile Rules window edits {shown!r}, not ...{want}")

    try:
        await ui(ed).click_revealed("Edit Rules", "Inspector")
        await editing("ground@16x16.tilerules|Main")
        await click_item(ed, "Shadow##layer1", RULES_WINDOW)
        await editing("ground@16x16.tilerules|Shadow")
        await ed.call("focus_window", window="inspector")
        await ui_input.frames(ed, 4)
        await ui(ed).click_revealed("Edit Rules", "Inspector")
        await editing("ground@16x16.tilerules|Main")
        await vshot(ed, "values-edit-rules")
    finally:
        await close_rules_window(ed)
        await ed.call("undo", scope="project")
    ed.check_eq([layer["name"] for layer in json.loads((ed.project / rules).read_text())["layers"]], ["Main"], "undo took Shadow back")
    await ed.call("select_entities", scene=sid, entities=[V["values"]])
    await ui_input.frames(ed, 6)
    rows = {row["label"]: row for row in (await ed.call("get_inspector_layout", scene=sid, entities=[V["values"]]))["rows"]}
    ed.check("Runtime Rules" in rows and "Value Source" not in rows and "Generated Tiles" not in rows, f"a Values layer's rows: {sorted(rows)}")
    await vshot(ed, "values-inspector-values-layer")

    # R134: the S50 layer painted with Water above holds terrains: its Tile Rules field refuses the asset
    palette_scene, layer = STATE["scene"], STATE["layer"]
    await ed.call("select_scene", scene=palette_scene)
    await ed.call("select_entities", scene=palette_scene, entities=[layer])
    await ed.call("clear_console")
    start = await project_entry(ed, "ground@16x16.tilerules")
    await ed.call("focus_window", window="inspector")
    await ui_input.frames(ed, 4)
    field = await ui(ed).reveal("##input_asset_tileRules", "Inspector")
    await ui(ed).drag(start, ui(ed).centre(field["rect"]), steps=12)
    await ui_input.frames(ed, 4)
    got = (await ed.call("get_entity", scene=palette_scene, entity=layer, components=["tilemaplayer"]))["components"]["tilemaplayer"]
    ed.check(not got.get("tileRules"), f"the layer did not become a Values layer: {got.get('tileRules')}")
    warned = await ed.call("read_console", contains="clear the terrain or use a new layer")
    ed.check(len(warned["entries"]) >= 1, f"the refusal names the fix: {warned}")
    await ed.call("select_scene", scene=sid)


async def test_create_tilemap_from_a_dropped_tile_rules(ed: Editor):
    """R94: a .tilerules dropped on the Scene view opens Create Tilemap on it; Create makes its Grid,
    Values layer and Rule layers in one step"""
    sid = V["scene"]
    await ed.call("select_scene", scene=sid)
    start = await project_entry(ed, "ground@16x16.tilerules")
    view = (await ed.call_raw("screenshot", {"view": "scene", "scene": sid, "max_width": 0})).structured["view_rect_in_window"]
    await ui(ed).drag(start, ui(ed).at(view, (view["width"] / 4, view["height"] / 4)))
    dialog = await dialog_titled(ed, "Create Tilemap")
    ed.check(dialog is not None and "template" not in {f["name"] for f in dialog.get("fields", [])}, f"the dialog on the Tile Rules, no template: {dialog}")
    steps = len(await v_undo_names(ed))
    await ui(ed).click_item("Create", "CreateTilemap")
    for _ in range(40):
        if len(await v_undo_names(ed)) > steps:
            break
        await ui_input.frames(ed, 2)
    names = await v_undo_names(ed)
    ed.check_eq((len(names) - steps, names[-1]), (1, "Create Tilemap"), f"one step: {names[-3:]}")
    # the new Values layer is selected: its Grid holds it and a Rule layer per rule layer
    made = (await ed.call("get_selection", scene=sid))["entities"][0]["id"]
    ed.check(made != V["values"], "a new Values layer")
    read = await ed.call("get_tilemap", scene=sid, entity=made)
    ed.check_eq(sorted((layer["name"].split(" ")[0], layer["kind"]) for layer in read["layers"]), [("Main", "rules"), ("Values", "values")],
                f"its layers: {read['layers']}")
