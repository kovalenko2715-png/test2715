"""S106 AC26's Levels (docs/specs/S106-level-design.md R92, R116; editor/tilemap/LevelFrames.cpp), driven
like a person (xdotool in the harness's Xvfb, aimed where the UI probe says the frames, handles and "+"
marks are drawn) on an isolated editor: in each layout (Free, Grid, Horizontal, Vertical) a drag inside a
frame moves the Level by the layout's rule (Free snaps to its Grid's cells and to another Level's edge,
Ctrl places it freely; Grid snaps whole cells; the linear layouts reorder), an edge handle resizes it, a
"+" mark makes a Level of its size beside it and Ctrl+D duplicates it beside its source, each one undo
step; Levels at another depth are dimmed and take no drag, Page Up / Page Down change the depth; zoomed
out, each Level shows a thumbnail, one built a frame at most, rebuilt only for the Level whose layers
changed; the Inspector's neighbour rows select and its Create Level adds a Level; Check Level on the Level,
Level World and Grid Inspectors lists its findings in the Console, and a click on a line selects or frames
what it names (R123, R128). The screenshots go to
$JE_EVIDENCE_DIR (else build/test-results/evidence/s106-lvled).
"""

from __future__ import annotations

import os
from pathlib import Path

import pngdiff
import ui_input
from harness import REPO, Editor, skip

CI = True
EDITOR = {"create": True, "name": "LevelEditor", "xvfb": "harness", "ui_probe": True}
TIMEOUT = 900

ZOOM = 0.25            # world units per view pixel
TILESET = "assets/art/levels.tileset"
LEVEL = [40, 22]       # world units: 40 x 22 cells of one unit (16 px tiles at 16 pixels per unit)
STATE: dict = {}


def evidence(ed: Editor) -> Path:
    folder = Path(os.environ.get("JE_EVIDENCE_DIR") or REPO / "build" / "test-results" / "evidence") / "s106-lvled"
    folder.mkdir(parents=True, exist_ok=True)
    return folder


async def shot(ed: Editor, name: str) -> None:
    await ed.screenshot("editor", evidence(ed) / f"{name}.png", focus=False, max_width=0)


def ui(ed: Editor) -> ui_input.Ui:
    if "ui" not in STATE:
        STATE["ui"] = ui_input.for_editor(ed)
    return STATE["ui"]


def write_sheet(ed: Editor) -> None:
    """A 4 x 1 sheet of opaque 16 px tiles, each its own colour"""
    data = bytearray()
    for y in range(16):
        for x in range(64):
            index = x // 16
            data.extend([60 + index * 50, 200 - index * 40, 40 + index * 30, 255])
    path = ed.project / "assets" / "art" / "levels.png"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pngdiff.encode(64, 16, bytes(data)))


async def probe(ed: Editor, name: str, frames: int = 60) -> list:
    """The UI probe rect [x0, y0, x1, y1] of `name` once the editor draws it whole"""
    for _ in range(frames // 2):
        rect = ed.ui_items().get(name)
        if rect:
            return rect
        await ui_input.frames(ed, 2)
    ed.fail(f"the UI probe never listed {name!r}: {sorted(n for n in ed.ui_items() if n.startswith('level'))[:40]}")


async def gone(ed: Editor, name: str, frames: int = 30) -> None:
    for _ in range(frames // 2):
        if name not in ed.ui_items():
            return
        await ui_input.frames(ed, 2)
    ed.fail(f"the UI probe still lists {name!r}")


def centre(rect: list) -> tuple[float, float]:
    return ((rect[0] + rect[2]) / 2, (rect[1] + rect[3]) / 2)


def point(ed: Editor, x: float, y: float) -> tuple[int, int]:
    return ui(ed).at([x, y])


async def overview(ed: Editor) -> dict:
    return await ed.call("get_tilemap", scene=STATE["scene"], entity=STATE["world"])


async def rects(ed: Editor) -> dict:
    return {level["name"]: level["rect"] for level in (await overview(ed))["levels"]}


async def order(ed: Editor) -> list[str]:
    return [level["name"] for level in (await overview(ed))["levels"]]


async def undo_names(ed: Editor) -> list[str]:
    got = await ed.call("get_undo_history", scene=STATE["scene"], scope="scene", limit=200, include_redo=False)
    return [entry["name"] for entry in reversed(got["entries"])]


async def one_step(ed: Editor, before: list[str], name: str, what: str) -> None:
    after = await undo_names(ed)
    ed.check_eq(len(after), len(before) + 1, f"{what}: one undo step ({after[-3:]})")
    ed.check_eq(after[-1], name, f"{what}: the step's name")


async def undo(ed: Editor) -> None:
    await ed.call("undo", scene=STATE["scene"])
    await ui_input.frames(ed, 4)


async def select(ed: Editor, *names: str) -> None:
    await ed.call("select_entities", scene=STATE["scene"], entities=list(names))
    await ui_input.frames(ed, 4)


async def make_world(ed: Editor, layout: str) -> None:
    """A scene with a Level World of `layout` holding A (with a Grid of one-unit cells) and B beside
    it, A selected, the camera on them"""
    if "scene" not in STATE:
        await prepare_tileset(ed)
    made = await ed.call("create_scene", name=f"Levels {layout}", type="2d")
    sid = made["scene"]["id"]
    STATE["scene"] = sid
    await ed.call("select_scene", scene=sid)
    world = (await ed.call("create_entity", scene=sid, type="empty", name="World"))["entity"]["id"]
    STATE["world"] = world
    await ed.call("add_component", scene=sid, entity=world, component="levelworld")
    values = {"layout": layout}
    if layout == "grid":
        values["cellSize"] = LEVEL
    await ed.call("set_properties", scene=sid, entity=world, values={"levelworld": values})
    first = {"op": "add_level", "name": "A", "size": LEVEL}
    if layout in ("free", "grid"):
        first["at"] = [0, 0]
    side = "s" if layout == "vertical" else "e"
    await ed.call("edit_tilemap", scene=sid, entity=world,
                  ops=[first, {"op": "add_level", "name": "B", "size": LEVEL, "beside": {"level": "A", "side": side}}])
    await ed.call("edit_tilemap", scene=sid, create={"name": "A Grid", "parent": "A"}, tileset=TILESET,
                  ops=[{"op": "set", "cells": [[0, 0, 1], [1, 0, 2]]}])
    boxes = await rects(ed)
    xs = [r[0] for r in boxes.values()] + [r[0] + r[2] for r in boxes.values()]
    ys = [r[1] for r in boxes.values()] + [r[1] + r[3] for r in boxes.values()]
    await ed.call("set_scene_camera", scene=sid, center=[(min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2], zoom=ZOOM)
    await select(ed, "A")
    await probe(ed, "levelFrames.frame.A")
    await probe(ed, "levelFrames.frame.B")


async def drag_inside(ed: Editor, name: str, dx: float, dy: float, modifier: str | None = None) -> None:
    """A drag from a point of the frame away from its name pill and its painted cells"""
    rect = await probe(ed, f"levelFrames.frame.{name}")
    x, y = centre(rect)
    await ui(ed).drag(point(ed, x, y), point(ed, x + dx, y + dy), steps=10, modifier=modifier)
    await ui_input.frames(ed, 4)


async def drag_edge(ed: Editor, name: str, edge: str, dx: float, dy: float) -> None:
    x0, y0, x1, y1 = await probe(ed, f"levelFrames.frame.{name}")
    at = {"n": ((x0 + x1) / 2, y0), "s": ((x0 + x1) / 2, y1), "e": (x1, (y0 + y1) / 2), "w": (x0, (y0 + y1) / 2)}[edge]
    await ui(ed).drag(point(ed, *at), point(ed, at[0] + dx, at[1] + dy), steps=10)
    await ui_input.frames(ed, 4)


async def click_plus(ed: Editor, name: str, side: str) -> None:
    rect = await probe(ed, f"levelFrames.plus.{name}.{side}")
    await ui(ed).click(point(ed, *centre(rect)))
    await ui_input.frames(ed, 4)


async def focus_view(ed: Editor) -> None:
    """The Scene view has the keyboard: a click inside A's empty part selects A (no tile there)"""
    rect = await probe(ed, "levelFrames.frame.A")
    x, y = centre(rect)
    await ui(ed).click(point(ed, x, y))
    await ui_input.frames(ed, 4)
    selection = await ed.call("get_selection", scene=STATE["scene"])
    ed.check_eq([e["name"] for e in selection["entities"]], ["A"], "a click inside A's frame, on nothing of it, selects A")


async def new_level(ed: Editor, before: set) -> str:
    names = set(await order(ed)) - before
    ed.check_eq(len(names), 1, f"one new Level: {names}")
    return names.pop()


# ---------------------------------------------------------------- per layout: move, resize, create beside, duplicate

async def exercise(ed: Editor, layout: str) -> None:
    await make_world(ed, layout)
    start = await rects(ed)

    # move
    before = await undo_names(ed)
    if layout == "free":
        await drag_inside(ed, "A", 0, -37)            # 9.25 units up: its Grid's cell
        ed.check_eq((await rects(ed))["A"], [0, 9, 40, 22], "Free: snapped to a whole cell")
    elif layout == "grid":
        await drag_inside(ed, "A", 0, 60)             # 15 units down: whole World cells
        ed.check_eq((await rects(ed))["A"], [0, -22, 40, 22], "Grid: a whole cell down")
    else:
        horizontal = layout == "horizontal"
        await drag_inside(ed, "A", 260 if horizontal else 0, 0 if horizontal else 260)
        ed.check_eq(await order(ed), ["B", "A"], f"{layout}: dropped past B, reordered")
    await one_step(ed, before, "Move Level", f"{layout} move")
    await undo(ed)
    ed.check_eq(await rects(ed), start, f"{layout}: undo puts the move back")
    await shot(ed, f"levels-{layout}")

    # resize
    await select(ed, "A")
    before = await undo_names(ed)
    if layout == "vertical":
        await drag_edge(ed, "A", "e", 20, 0)
        ed.check_eq((await rects(ed))["A"], [0, -22, 45, 22], "Vertical: the east edge 5 units out")
    elif layout == "horizontal":
        await drag_edge(ed, "A", "n", 0, -20)
        ed.check_eq((await rects(ed))["A"], [0, -27, 40, 27], "Horizontal: 5 units taller, its top kept on the line")
    elif layout == "grid":
        await drag_edge(ed, "A", "n", 0, -100)
        ed.check_eq((await rects(ed))["A"], [0, 0, 40, 44], "Grid: 25 units taller snaps to two cells")
    else:
        await drag_edge(ed, "A", "n", 0, -20)
        ed.check_eq((await rects(ed))["A"], [0, 0, 40, 27], "Free: 5 units taller")
    await one_step(ed, before, "Resize Level", f"{layout} resize")
    grids = next(level for level in (await overview(ed))["levels"] if level["name"] == "A")["grids"]
    ed.check_eq(grids, 1, "a resize keeps what the Level holds")
    await undo(ed)
    ed.check_eq(await rects(ed), start, f"{layout}: undo puts the size back")

    # create beside with the "+" mark
    await select(ed, "A")
    names = set(await order(ed))
    before = await undo_names(ed)
    side = {"free": "n", "grid": "n", "horizontal": "e", "vertical": "s"}[layout]
    await click_plus(ed, "A", side)
    made = await new_level(ed, names)
    await one_step(ed, before, "Create Level", f"{layout} create beside")
    boxes = await rects(ed)
    ed.check_eq(boxes[made][2:], LEVEL, "the new Level has A's size")
    if layout in ("free", "grid"):
        ed.check_eq(boxes[made][:2], [0, 22], f"{layout}: north of A")
    else:
        ed.check_eq(await order(ed), ["A", made, "B"], f"{layout}: right after A, B laid out after it")
    selection = await ed.call("get_selection", scene=STATE["scene"])
    ed.check_eq([e["name"] for e in selection["entities"]], [made], "the new Level is selected")
    await undo(ed)
    ed.check_eq(await rects(ed), start, f"{layout}: undo takes it away")

    # Ctrl+D: a copy beside its source, by the layout's rule
    await focus_view(ed)
    names = set(await order(ed))
    before = await undo_names(ed)
    await ui(ed).key("ctrl+d")
    await ui_input.frames(ed, 4)
    copy = await new_level(ed, names)
    await one_step(ed, before, "Duplicate Level", f"{layout} duplicate")
    boxes = await rects(ed)
    if layout in ("free", "grid"):
        ed.check_eq(boxes[copy], [0, -22, 40, 22], f"{layout}: east is B's, so south of A")
    else:
        ed.check_eq(await order(ed), ["A", copy, "B"], f"{layout}: right after its source")
    copied = next(level for level in (await overview(ed))["levels"] if level["name"] == copy)
    ed.check_eq(copied["grids"], 1, "the copy holds A's content")
    await undo(ed)
    ed.check_eq(await rects(ed), start, f"{layout}: undo takes the copy away")


async def prepare_tileset(ed: Editor):
    if not ed._xvfb or not ed._xvfb.display:
        skip("needs the harness Xvfb")
    await ed.call("tool_groups", enable=["tilemaps", "editor_ux"])
    await ed.call("set_project_settings", values={"graphics.pixels_per_unit": 16})
    write_sheet(ed)
    made = await ed.call("edit_tileset", path=TILESET, output=True, sources=[{"texture": "assets/art/levels.png", "tile_size": [16, 16], "skip_empty": False}])
    ed.check(made.get("path"), f"the fixture tileset: {made}")
    ui(ed).focus()
    await ui_input.frames(ed, 6)


async def test_free_layout(ed: Editor):
    await exercise(ed, "free")
    # Free snaps to another Level's edge before a cell: 21 units up brings A's bottom 1 from B's top
    await select(ed, "A")
    await drag_inside(ed, "A", 0, -84)
    ed.check_eq((await rects(ed))["A"], [0, 22, 40, 22], "onto B's top edge")
    await undo(ed)
    # Ctrl places it where it is dropped
    await select(ed, "A")
    await drag_inside(ed, "A", 0, 37, modifier="ctrl")
    a = (await rects(ed))["A"]
    ed.check(a[0] == 0 and abs(a[1] + 9.25) < 0.01 and a[2:] == [40, 22], f"Ctrl: no snapping, 9.25 units down: {a}")
    await undo(ed)
    # Esc during a drag writes nothing
    await select(ed, "A")
    before = await undo_names(ed)
    rect = await probe(ed, "levelFrames.frame.A")
    x, y = centre(rect)
    await ui(ed).drag(point(ed, x, y), point(ed, x + 40, y), steps=6, release=False)
    await probe(ed, "levelFrames.ghost")
    await ui(ed).key("Escape")
    await ui(ed).release()
    await ui_input.frames(ed, 4)
    ed.check_eq((await rects(ed))["A"], [0, 0, 40, 22], "Esc cancelled the move")
    ed.check_eq(await undo_names(ed), before, "and left no undo step")


async def test_grid_layout(ed: Editor):
    await exercise(ed, "grid")


async def test_horizontal_layout(ed: Editor):
    await exercise(ed, "horizontal")


async def test_vertical_layout(ed: Editor):
    await exercise(ed, "vertical")


async def test_depths_are_dimmed_and_page_keys_change_the_depth(ed: Editor):
    await make_world(ed, "free")
    await ed.call("set_properties", scene=STATE["scene"], entity="B", values={"level": {"depth": 1}})
    await select(ed, "A")
    await probe(ed, "levelFrames.dimmed.B")
    await probe(ed, "levelFrames.depth.0")
    await gone(ed, "levelFrames.frame.B")
    await shot(ed, "level-frames")
    # a dimmed Level takes no drag
    rect = await probe(ed, "levelFrames.dimmed.B")
    x, y = centre(rect)
    before = await rects(ed)
    await ui(ed).drag(point(ed, x, y), point(ed, x, y - 40), steps=8)
    await ui_input.frames(ed, 4)
    ed.check_eq((await rects(ed))["B"], before["B"], "the dimmed Level stayed")
    # (that drag over B's empty space was the view's marquee: it cleared the selection)
    await select(ed, "A")
    # Page Up: depth 1 is edited, A dims
    await focus_view(ed)
    await ui(ed).key("Prior")
    await probe(ed, "levelFrames.depth.1")
    await probe(ed, "levelFrames.frame.B")
    await probe(ed, "levelFrames.dimmed.A")
    await shot(ed, "level-depth-1")
    await ui(ed).key("Next")
    await probe(ed, "levelFrames.depth.0")
    await probe(ed, "levelFrames.frame.A")


async def test_thumbnails_when_zoomed_out(ed: Editor):
    await make_world(ed, "free")
    await ed.call("edit_tilemap", scene=STATE["scene"], entity=STATE["world"],
                  ops=[{"op": "add_level", "name": f"R{k}", "size": LEVEL, "at": [k * 40, -40]} for k in range(6)])
    for k in range(6):
        await ed.call("edit_tilemap", scene=STATE["scene"], create={"name": f"R{k} Grid", "parent": f"R{k}"}, tileset=TILESET,
                      ops=[{"op": "fill", "tile": k % 4, "from": [0, 0], "to": [39, 21]}])
    state = ed.ui_probe_state()
    frame0, builds0 = state.get("frame", 0), state.get("counts", {}).get("levelFrames.thumbnailBuilds", 0)
    # 40 units at 2 units a pixel: 20 pixels wide, under 48
    await ed.call("set_scene_camera", scene=STATE["scene"], center=[120, -10], zoom=2.0)
    for name in ["A", "B"] + [f"R{k}" for k in range(6)]:
        await probe(ed, f"levelFrames.thumbnail.{name}")
    state = ed.ui_probe_state()
    built = state.get("counts", {}).get("levelFrames.thumbnailBuilds", 0) - builds0
    # (A and B may have had theirs already: a new scene's view starts zoomed out)
    ed.check(built >= 6, f"the six R Levels each got a thumbnail: {built}")
    ed.check(built <= state.get("frame", 0) - frame0 + 1, f"one built a frame at most: {built} in {state.get('frame', 0) - frame0} frames")
    await shot(ed, "level-thumbnails")
    # a cell of R2 changes: R2's thumbnail alone is built again
    await ui_input.frames(ed, 10)
    settled = ed.ui_probe_state().get("counts", {}).get("levelFrames.thumbnailBuilds", 0)
    await ed.call("edit_tilemap", scene=STATE["scene"], entity="R2 Grid", ops=[{"op": "set", "cells": [[5, 5, 3]]}])
    await ui_input.frames(ed, 10)
    after = ed.ui_probe_state().get("counts", {}).get("levelFrames.thumbnailBuilds", 0)
    ed.check_eq(after - settled, 1, "only the changed Level's thumbnail was rebuilt")
    # zoomed in again: the layers themselves
    await ed.call("set_scene_camera", scene=STATE["scene"], center=[20, 11], zoom=ZOOM)
    await gone(ed, "levelFrames.thumbnail.A")


async def test_inspector_neighbours_and_create_level(ed: Editor):
    await make_world(ed, "free")
    await select(ed, "A")
    await ui(ed).click_revealed("##neighbour0", "Inspector")
    await ui_input.frames(ed, 4)
    selection = await ed.call("get_selection", scene=STATE["scene"])
    ed.check_eq([e["name"] for e in selection["entities"]], ["B"], "a neighbour row selects that Level")
    await select(ed, "World")
    names = set(await order(ed))
    before = await undo_names(ed)
    await ui(ed).click_revealed("Create Level", "Inspector")
    await ui_input.frames(ed, 4)
    made = await new_level(ed, names)
    await one_step(ed, before, "Create Level", "the Inspector's Create Level")
    ed.check_eq((await rects(ed))[made], [80, 0, 40, 22], "beside the last Level")


# ---------------------------------------------------------------- Check Level in the Inspector (R123, R128)

RULES = "assets/art/levels.tilerules"


async def scene_check_state(ed: Editor) -> dict:
    return (await ed.call("editor_status"))["ui"]["scene_check"]


async def run_check_level(ed: Editor, name: str) -> dict:
    """The Inspector's Check Level clicked with `name` selected: the Scene Check window's state"""
    await select(ed, name)
    await ed.call("focus_window", window="inspector")
    await ui_input.frames(ed, 4)
    await ui(ed).click_revealed("Check Level", "Inspector")
    await ui_input.frames(ed, 6)
    state = await scene_check_state(ed)
    ed.check(state["open"], f"{name}: Check Level opens the Scene Check window: {state}")
    return state


async def finding_row(ed: Editor, finding_id: str) -> tuple:
    """The screen point of a finding's row in the Scene Check window (its UI probe item)"""
    rect = await probe(ed, "sceneCheck.row." + finding_id)
    return point(ed, *centre(rect))


async def test_inspector_check_level(ed: Editor):
    """R123, R128 and scene-check-presets-build-content R24: Check Level on the Level, Level World and Grid
    Inspectors opens the Scene Check window on that GameObject with its findings; a double-click on a
    finding's row selects the GameObject it is about, and frames its cells in the Scene view when it names
    cells"""
    await make_world(ed, "free")
    sid = STATE["scene"]
    await ed.call("tool_groups", enable=["editor_ux"])
    # in A's Grid: a Values layer without a collider (collision FAIL) read by a Rule layer without
    # rules, so its Solid cells get no tile (coverage WARN, with the cells)
    await ed.call("edit_tile_rules", path=RULES, output=True, values=[{"name": "Solid", "collision": "solid"}],
                  layers=[{"name": "Walls", "tileset": TILESET}])
    await ed.call("create_entity", scene=sid, type="empty", name="Logic", parent="A Grid", select=False, components=["tilemaplayer"],
                  values={"tilemaplayer": {"tileRules": RULES}})
    await ed.call("create_entity", scene=sid, type="empty", name="Walls", parent="A Grid", select=False, components=["tilemaplayer"],
                  values={"tilemaplayer": {"tileset": TILESET, "tileRules": RULES, "ruleLayer": "Walls", "valueSource": "Logic"}})
    await ed.call("eval_lua", scene=sid, allow_edit_mode=True,
                  code="local v = TilemapLayer(scene, scene:findEntity('Logic'))\nv:fillValue(30, 15, 35, 17, 'Solid')\nreturn 1")
    expected = await ed.call("check_level", scene=sid, entity="A")
    ed.check_eq(sorted(f["id"].split("/")[0] for f in expected["findings"]), ["collision", "coverage"], f"the fixture's findings: {expected['findings']}")
    collision = next(f["id"] for f in expected["findings"] if f["rule"] == "collision")
    coverage = next(f["id"] for f in expected["findings"] if f["rule"] == "coverage")

    # the Level's Inspector: the window scoped to it, with the same findings
    state = await run_check_level(ed, "A")
    ed.check_eq(state.get("scope"), "World/A", "the window checks the Level")
    ed.check_eq(sorted(state["findings"]), sorted([collision, coverage]))
    await shot(ed, "check-level-window")

    async def selected(name: str):
        async def check() -> bool:
            got = await ed.call("get_selection", scene=sid)
            return [e["name"] for e in got["entities"]] == [name]
        return check

    # a double-click on the collision row selects the Values layer it is about
    await ui(ed).double_click(await finding_row(ed, collision), until=await selected("Logic"))
    await ui_input.frames(ed, 4)
    selection = await ed.call("get_selection", scene=sid)
    ed.check_eq([e["name"] for e in selection["entities"]], ["Logic"], "the collision row selects the Values layer")
    # a double-click on the coverage row selects the Rule layer and frames its cells
    before = (await ed.call("set_scene_camera", scene=sid)).get("camera")

    async def framed() -> bool:
        return (await ed.call("set_scene_camera", scene=sid)).get("camera") != before

    await ui(ed).double_click(await finding_row(ed, coverage), until=framed)
    await ui_input.frames(ed, 6)
    selection = await ed.call("get_selection", scene=sid)
    ed.check_eq([e["name"] for e in selection["entities"]], ["Walls"], "the coverage row selects the Rule layer")
    after = (await ed.call("set_scene_camera", scene=sid)).get("camera")
    ed.check(before != after, f"and frames its cells: {before} {after}")
    await shot(ed, "check-level-framed-cells")

    # the Level World's and the Grid's Inspectors check their own scope
    state = await run_check_level(ed, "World")
    ed.check_eq(state.get("scope"), "World")
    ed.check(collision in state["findings"], f"the World's findings: {state['findings']}")
    state = await run_check_level(ed, "A Grid")
    ed.check_eq(state.get("scope"), "World/A/A Grid")
    ed.check(coverage in state["findings"], f"the Grid's findings: {state['findings']}")

    if os.environ.get("JE_EVIDENCE_DIR"):
        # a component header's Presets popup (scene-check-presets-build-content R24), for the evidence
        await select(ed, "A")
        await ed.call("focus_window", window="inspector")
        await ui_input.frames(ed, 4)
        rect = await probe(ed, "component.presets.level")
        await ui(ed).click(point(ed, *centre(rect)))
        await ui_input.frames(ed, 6)
        await shot(ed, "presets-popup")
        await ui(ed).key("Escape")
        # a .preset picked in the Project window shows its Inspector
        saved = await ed.call("copy_component", scene=sid, entity="A", component="level", save_preset="Presets/Room.preset",
                              exclude=["color"])
        await ed.call("tool_groups", enable=["editor_ux"])
        await ed.call("edit_bookmarks", action="add", ref=saved["preset"]["path"])
        await ed.call("edit_bookmarks", action="navigate", index=0)
        await ed.call("focus_window", window="project")
        await ui_input.frames(ed, 8)
        names = [n for n in ed.ui_items() if n.startswith("project.file.Room")]
        if names:
            await ui(ed).click(point(ed, *centre(ed.ui_items()[names[0]])))
            await ui_input.frames(ed, 8)
            await shot(ed, "preset-inspector")
        else:
            print("evidence: no project.file.Room item:", sorted(n for n in ed.ui_items() if n.startswith("project.")))


# ---------------------------------------------------------------- ui_input: an item under the window's edge (#794)

async def test_a_line_pushed_under_the_inspectors_edge_is_scrolled_to(ed: Editor):
    """Owner decision 2026-12-06 (#794's flake): content above a revealed line that grows afterwards (a state or
    warning arriving in the background) pushes the line under the Inspector's bottom edge, where it is clipped and
    no UIProbe item: waiting never brought it back. ui_input's wait_probe scrolls to an item the probe lists as
    clipped."""
    if "scene" not in STATE:
        await make_world(ed, "grid")
    sid = STATE["scene"]
    await ed.call("create_entity", scene=sid, type="empty", name="Pushed World", select=False, components=["levelworld"])
    await select(ed, "Pushed World")
    await ed.call("focus_window", window="inspector")
    helper = ui(ed)
    await helper.reveal("Create Level", "Inspector")
    ed.check(await ed.ui_rect("levelWorld.createLevel", timeout=5), "Create Level shows whole once revealed")
    # sections above it, taller than the Inspector: Create Level ends below its bottom edge, still drawn
    await ed.call("add_component", scene=sid, entity="Pushed World", component="particles")
    await ed.call("add_component", scene=sid, entity="Pushed World", component="camera")
    await ed.call("add_component", scene=sid, entity="Pushed World", component="audiosource")
    await ui_input.frames(ed, 6)
    ed.check("levelWorld.createLevel" not in ed.ui_items(), f"Create Level is pushed out of view: {ed.ui_probe_state().get('clipped', {})}")
    rect = await helper.wait_probe("levelWorld.createLevel")
    ed.check(rect, "the clipped Create Level is scrolled into view")
