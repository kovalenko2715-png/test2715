"""The Inspector's Add Script and script drops, driven like a human with xdotool in the harness's
Xvfb (scripting catch-up, Doriax 9844a94a7): Add Script lists the project's scripts and attaches the
one picked (a Lua one too: it used to add an empty C++ entry), one undo step; a script dragged
from the Project window onto a GameObject in the Hierarchy is attached to it. S106 R115: a script's
property attributes in the Inspector (a range's slider, an enum's dropdown, the header, the multiline
box, R45's error marks); the screenshots go to build/test-output/script-fields."""

from __future__ import annotations

import harness
from harness import Editor
import ui_input

EDITOR = {"create": True, "name": "Inspector Add Script", "xvfb": "harness", "ui_probe": True}
CI = True

ENEMY = """local Enemy = {
    properties = {
        { name = "speed", type = "float", default = 3.0 },
    }
}
return Enemy
"""


async def scripts_of(ed: Editor, entity: str) -> list:
    return (await ed.call("list_scripts", entity=entity))["scripts"]


def centre(rect) -> tuple[int, int]:
    """the middle of a UI probe rectangle [x0, y0, x1, y1] (editor window pixels; ui.at makes it a screen point)"""
    return int((rect[0] + rect[2]) / 2), int((rect[1] + rect[3]) / 2)


async def reveal(ed: Editor, ui, name: str) -> list:
    """A probed Inspector widget's rectangle, scrolling the Inspector from its top until it is drawn whole."""
    await ui.frames()
    rect = ed.ui_items().get(name)
    if rect:
        return rect
    panel = await ed.ui_rect("inspector")
    ed.check(panel, "the inspector is drawn")
    at = ui.at(list(centre(panel)))
    await ui.wheel(at, -60)
    for _ in range(80):
        await ui.frames()
        rect = ed.ui_items().get(name)
        if rect:
            return rect
        await ui.wheel(at, 2)
    ed.fail(f"{name} is never drawn in the inspector: {sorted(ed.ui_items())}")


async def test_add_script_picks_a_lua_script(ed: Editor):
    ui = ui_input.for_editor(ed)
    ui.focus()
    await ed.call("create_script", kind="lua", name="Enemy", content=ENEMY, directory="ai")
    # an empty GameObject: the Script component is drawn near the Inspector's top
    await ed.call("create_entity", name="Grunt", type="empty")
    await ed.call("add_component", entity="Grunt", component="script")
    await ed.call("select_entities", entities=["Grunt"])
    await ui.focus_window("inspector")
    await ui.frames(6)

    await ui.click(ui.at(list(centre(await reveal(ed, ui, "inspector.addScript")))))
    await ui.frames(4)
    await ui.type("ene")
    await ui.frames(4)
    await ui.click_item("Enemy  [Lua]")
    await ui.frames(6)

    scripts = await scripts_of(ed, "Grunt")
    ed.check_eq(len(scripts), 1, f"one script attached: {scripts}")
    ed.check_eq(scripts[0]["type"], "lua", scripts[0])
    ed.check(scripts[0]["path"].endswith("ai/Enemy.lua"), scripts[0])
    ed.check_eq([p["name"] for p in scripts[0]["properties"]], ["speed"], "its properties are read")

    await ed.call("undo", scope="scene")
    ed.check_eq(await scripts_of(ed, "Grunt"), [], "one undo step takes it off")


async def test_drop_on_hierarchy(ed: Editor):
    ui = ui_input.for_editor(ed)
    ui.focus()
    await ed.call("create_entity", name="Target", type="box")
    await ed.call("focus_window", window="project")
    await ui.frames(6)

    def node(state, path):
        return next((n for n in state["tree"] if n["path"] == path), None)

    def entry(state):
        return next((e["rect"] for e in state["entries"] if e["name"] == "Enemy.lua"), None)

    state = (await ed.call("editor_status"))["ui"]["project_window"]
    for _ in range(10):
        if state["directory"] == "ai" and entry(state):
            break
        target = node(state, "ai")
        ed.check(target, f"ai in the tree: {[n['path'] for n in state['tree']]}")
        await ui.click(ui.centre(target["rect"]))
        await ui.frames()
        state = (await ed.call("editor_status"))["ui"]["project_window"]
    source = entry(state)
    ed.check(source, f"Enemy.lua listed: {[e['name'] for e in state['entries']]}")

    row = await ui.find("Target", window="Hierarchy")
    ed.check(row, "the Hierarchy row is drawn")
    await ui.drag(ui.centre(source), ui.centre(row["rect"]), steps=16)
    await ui.frames(8)

    scripts = await scripts_of(ed, "Target")
    ed.check(len(scripts) == 1 and scripts[0]["path"].endswith("ai/Enemy.lua"), f"dropped script attached: {scripts}")


FIELDS = """local Sentinel = {
    properties = {
        { name = "speed", type = "float", default = 2, min = 0, max = 10, tooltip = "Cells per second", header = "Motion" },
        { name = "kind", type = "enum", options = { "Grunt", { name = "Archer", color = "#FF8000" } } },
        { name = "note", type = "string", multiline = true, default = "Guards the gate" },
        { name = "door", type = "entity", required = true, gizmo = "link" },
    }
}
return Sentinel
"""
SHOT_DIR = harness.REPO / "build" / "test-output" / "script-fields"


async def fields_shot(ed: Editor, name: str):
    r = await ed.call_raw("screenshot", {"view": "editor", "max_width": 1600})
    ed.check(not r.is_error and r.images, f"no editor screenshot: {r.text[:300]}")
    SHOT_DIR.mkdir(parents=True, exist_ok=True)
    (SHOT_DIR / f"{name}.png").write_bytes(r.images[0][0])


def field_value(scripts: list, name: str):
    return next(p for p in scripts[0]["properties"] if p["name"] == name)["value"]


async def test_inspector_draws_property_attributes(ed: Editor):
    ui = ui_input.for_editor(ed)
    ui.focus()
    await ed.call("create_entity", name="Watch", type="empty")
    made = await ed.call("create_script", kind="lua", name="Sentinel", content=FIELDS, entity="Watch")
    await ed.call("set_script_properties", entity="Watch", values={"speed": 8})
    # the range shrinks under the stored 8: kept, and marked as an error like the unset required door
    await ed.call("write_file", path=made["path"], content=FIELDS.replace("max = 10", "max = 5"))
    for _ in range(50):
        listed = await scripts_of(ed, "Watch")
        if next(p for p in listed[0]["properties"] if p["name"] == "speed").get("max") == 5:
            break
        await ui.frames(2)
    ed.check_eq(next(p for p in listed[0]["properties"] if p["name"] == "speed").get("max"), 5, "the new range is read")
    await ed.call("select_entities", entities=["Watch"])
    await ed.call("focus_window", window="inspector")
    await ui.frames(6)

    await reveal(ed, ui, "inspector.scriptPropertyError.door")
    await reveal(ed, ui, "inspector.scriptPropertyError.speed")
    ed.check_eq(field_value(await scripts_of(ed, "Watch"), "speed"), 8, "a stored value outside the range is kept")
    await fields_shot(ed, "inspector-fields")

    # the enum's dropdown: its names, one picked
    await ui.click(ui.at(list(centre(await reveal(ed, ui, "scriptValue.kind")))))
    await ui.frames(4)
    await fields_shot(ed, "inspector-enum-open")
    await ui.click_item("Archer")
    await ui.frames(4)
    ed.check_eq(field_value(await scripts_of(ed, "Watch"), "kind"), "Archer")

    # the slider: a click at its left end edits the value inside the range, and the mark goes
    slider = await reveal(ed, ui, "scriptValue.speed")
    await ui.click(ui.at([int(slider[0]) + 2, int((slider[1] + slider[3]) / 2)]))
    await ui.frames(6)
    speed = field_value(await scripts_of(ed, "Watch"), "speed")
    ed.check(0 <= speed <= 0.5, f"the slider set a value at its low end: {speed}")
    await ui.frames(2)
    ed.check("inspector.scriptPropertyError.speed" not in ed.ui_items(), "the value is back in range")
    ed.check("inspector.scriptPropertyError.door" in ed.ui_items(), "the unset required door stays marked")
    await fields_shot(ed, "inspector-fields-edited")


# ---- S106 R45, R46, R113, R114 (AC26's gizmo part): the Scene view's field gizmos, a path's point
# handles with snapping, Pick in Scene. Positions come from the UI probe (the handles, the rings and
# the error marks name themselves), so the view's zoom and layout do not matter.

WALKER = """local Walker = {
    properties = {
        { name = "patrol", type = "list", of = "vec2", gizmo = "path" },
        { name = "target", type = "entity", gizmo = "link" },
    }
}
return Walker
"""

SHOWCASE = """local Showcase = {
    properties = {
        { name = "sight", type = "float", default = 1.5, gizmo = "radius", unit = "cells" },
        { name = "room", type = "vec2", default = {48, 32}, gizmo = "area" },
        { name = "spots", type = "list", of = "vec2", gizmo = "points" },
        { name = "ring", type = "list", of = "vec2", gizmo = "loop" },
        { name = "friend", type = "entity", gizmo = "link" },
        { name = "hp", type = "int", default = 7, gizmo = "label" },
        { name = "colour", type = "color3", default = {1, 0.6, 0.1}, gizmo = "tint" },
        { name = "key", type = "entity", required = true },
    }
}
return Showcase
"""
FIELD_SCENE: dict = {}


async def field_scene(ed: Editor) -> int:
    """A 2D scene: a Grid of 16 px cells (Level) holding Walker at (8, 8) with a two-point patrol on
    cell centres, and Door at (40, 40); made once for the tests below"""
    if "scene" in FIELD_SCENE:
        await ed.call("select_scene", scene=FIELD_SCENE["scene"])
        return FIELD_SCENE["scene"]
    sid = (await ed.call("create_scene", name="Field Gizmos", type="2d"))["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    await ed.call("create_entity", scene=sid, name="Level", type="empty", components=["grid"])
    await ed.call("create_entity", scene=sid, name="Walker", type="empty", parent="Level", position=[8, 8, 0])
    await ed.call("create_entity", scene=sid, name="Door", type="empty", parent="Level", position=[40, 40, 0])
    await ed.call("create_script", kind="lua", name="Walker", content=WALKER, entity="Walker")
    await ed.call("set_script_properties", entity="Walker", values={"patrol": [[0, 0], [16, 0]]})
    await ed.call("set_scene_camera", scene=sid, center=[32, 24], zoom=0.25)
    # a saved scene: the workspace keeps the view settings of scenes with a file
    await ed.call("save_scene", scene=sid, path="scenes/FieldGizmos")
    FIELD_SCENE["scene"] = sid
    return sid


async def scene_probe(ed: Editor, ui, name: str, frames: int = 60) -> list:
    for _ in range(max(1, frames // 2)):
        rect = ed.ui_items().get(name)
        if rect:
            return rect
        await ui.frames(2)
    ed.fail(f"{name} is never drawn: {sorted(k for k in ed.ui_items() if k.startswith('scene.'))}")


def close(a, b, tolerance: float = 0.01) -> bool:
    return all(abs(x - y) <= tolerance for x, y in zip(a, b)) and len(a) == len(b)


async def undo_count(ed: Editor, sid: int) -> int:
    """the applied steps (a new step drops the redo tail an undo left)"""
    return len((await ed.call("get_undo_history", scene=sid, scope="scene", limit=200, include_redo=False))["entries"])


async def test_scene_view_drags_a_path_point_with_snapping(ed: Editor):
    ui = ui_input.for_editor(ed)
    ui.focus()
    sid = await field_scene(ed)
    await ed.call("select_entities", scene=sid, entities=["Walker"])
    await ui.frames(6)
    h0 = await scene_probe(ed, ui, "scene.fieldHandle.patrol.0")
    h1 = await scene_probe(ed, ui, "scene.fieldHandle.patrol.1")
    # the two handles are 16 world units apart along x: the view's pixels per unit
    ppu = (centre(h1)[0] - centre(h0)[0]) / 16.0
    ed.check(ppu > 0.5, f"the handles are drawn apart: {h0} {h1}")
    before = await undo_count(ed, sid)

    # to (24 + 35, 8 + 18) = (59, 26): the cell (3, 1), whose centre is (56, 24), 48 and 16 from Walker
    start = ui.at(list(centre(h1)))
    await ui.drag(start, (start[0] + int(35 * ppu), start[1] - int(18 * ppu)), steps=12)
    await ui.frames(4)
    patrol = field_value(await scripts_of(ed, "Walker"), "patrol")
    ed.check(close(patrol[1], [48, 16]), f"the point snapped to a cell centre, local to Walker (R46): {patrol}")
    ed.check(close(patrol[0], [0, 0]), f"the other point stays: {patrol}")
    ed.check_eq(await undo_count(ed, sid), before + 1, "the drag is one undo step")
    ed.check_eq(field_value(await scripts_of(ed, "Walker"), "target"), None, "nothing else changed")
    await fields_shot(ed, "scene-path-dragged")

    await ed.call("undo", scope="scene")
    patrol = field_value(await scripts_of(ed, "Walker"), "patrol")
    ed.check(close(patrol[1], [16, 0]), f"one undo puts the point back: {patrol}")

    # Ctrl: no snapping. To (24 + 5, 8 + 3): local (21, 3), where a snap would keep (16, 0)
    await ui.frames(4)
    h1 = await scene_probe(ed, ui, "scene.fieldHandle.patrol.1")
    start = ui.at(list(centre(h1)))
    await ui.drag(start, (start[0] + int(5 * ppu), start[1] - int(3 * ppu)), steps=8, modifier="ctrl")
    await ui.frames(4)
    patrol = field_value(await scripts_of(ed, "Walker"), "patrol")
    slack = 2.0 / ppu + 0.5
    ed.check(abs(patrol[1][0] - 21) <= slack and abs(patrol[1][1] - 3) <= slack, f"Ctrl moves the point freely: {patrol}")
    await ed.call("undo", scope="scene")


async def test_pick_in_scene_assigns_a_reference(ed: Editor):
    ui = ui_input.for_editor(ed)
    ui.focus()
    sid = await field_scene(ed)
    await ed.call("select_entities", scene=sid, entities=["Walker"])
    await ui.focus_window("inspector")
    await ui.frames(6)
    before = await undo_count(ed, sid)

    await ui.click(ui.at(list(centre(await reveal(ed, ui, "inspector.pickInScene.target")))))
    await ui.frames(6)
    ring = await scene_probe(ed, ui, "scene.pickTarget.Door")
    ed.check("scene.pickTarget.Walker" not in ed.ui_items(), "the referrer itself is not offered")
    await fields_shot(ed, "scene-pick-rings")
    await ui.click(ui.at(list(centre(ring))))
    await ui.frames(6)
    target = field_value(await scripts_of(ed, "Walker"), "target")
    ed.check(isinstance(target, dict) and target.get("name") == "Door", f"the click assigned Door: {target}")
    ed.check_eq(await undo_count(ed, sid), before + 1, "one undo step")
    selection = await ed.call("get_selection", scene=sid)
    ed.check_eq([e["name"] for e in selection["entities"]], ["Walker"], "the pick selected nothing")
    ed.check("scene.pickTarget.Door" not in ed.ui_items(), "the pick ended")
    # the link's arrow is drawn now; the shot shows it
    await fields_shot(ed, "scene-link-assigned")

    await ed.call("undo", scope="scene")
    ed.check_eq(field_value(await scripts_of(ed, "Walker"), "target"), None, "undo unsets it")

    # Esc cancels with nothing assigned
    await ui.click(ui.at(list(centre(await reveal(ed, ui, "inspector.pickInScene.target")))))
    ring = await scene_probe(ed, ui, "scene.pickTarget.Door")
    await ui.move(ui.at(list(centre(ring))))
    await ui.key("Escape")
    await ui.frames(6)
    ed.check("scene.pickTarget.Door" not in ed.ui_items(), "Esc ended the pick")
    ed.check_eq(field_value(await scripts_of(ed, "Walker"), "target"), None, "Esc assigned nothing")


async def test_field_gizmos_toggle_draws_every_object_and_error_marks(ed: Editor):
    ui = ui_input.for_editor(ed)
    ui.focus()
    sid = await field_scene(ed)
    await ed.call("create_entity", scene=sid, name="Showcase", type="empty", parent="Level", position=[88, 24, 0])
    await ed.call("create_script", kind="lua", name="Showcase", content=SHOWCASE, entity="Showcase")
    await ed.call("set_script_properties", entity="Showcase",
                  values={"spots": [[-24, 24], [-8, 24]], "ring": [[24, -8], [40, -8], [32, 8]], "friend": "Door"})
    await ed.call("select_entities", scene=sid, entities=[])
    await ui.frames(6)
    # off with nothing selected: nothing is drawn (R91), not even an error mark
    ed.check("scene.fieldError.Showcase" not in ed.ui_items(), "Field Gizmos off and nothing selected draw nothing")

    made = await ed.call("set_scene_camera", scene=sid, display={"field_gizmos": True}, center=[56, 24], zoom=0.4)
    ed.check(made.get("display", {}).get("field_gizmos") is True, f"the flag reads back: {made.get('display')}")
    workspace = (ed.project / ".jasperengine" / "user" / "workspace.yaml").read_text()
    ed.check("fieldGizmos: true" in workspace, "Field Gizmos is saved with the user's workspace")
    await scene_probe(ed, ui, "scene.fieldError.Showcase")
    ed.check("scene.fieldHandle.patrol.0" not in ed.ui_items(), "handles are for the selected object only")
    await fields_shot(ed, "scene-field-gizmos-all")

    await ed.call("set_scene_camera", scene=sid, display={"field_gizmos": False})
    await ui.frames(6)
    ed.check("scene.fieldError.Showcase" not in ed.ui_items(), "off again: gone")
    await ed.call("select_entities", scene=sid, entities=["Showcase"])
    await scene_probe(ed, ui, "scene.fieldError.Showcase")
    await fields_shot(ed, "scene-field-gizmos-selected")
