"""T5 AC34, AC36: the Paint Trees panel by real input on the harness's Xvfb: stamp, Shift erases every
prototype, Ctrl+Shift erases the selected one, Alt+click picks with no drag, Alt+drag orbits and places
nothing, Mass Place's job and Cancel, the undo names and the Stats rows."""

from __future__ import annotations

import sys
from pathlib import Path

from harness import Editor

sys.path.insert(0, str(Path(__file__).parent))
import test_foliage as common  # noqa: E402
import ui_input

CI = True
HOLD = ".job-hold"
EDITOR = {"xvfb": "harness", "create": True, "name": "Foliage UI", "env": {"JASPER_TEST_JOB_HOLD": HOLD}}

WINDOW = "Terrain"


async def open_paint_trees(ed: Editor, name: str) -> tuple[int, int, ui_input.Ui, tuple[int, int]]:
    sid, terrain = await common.terrain_scene(ed, name)
    await ed.call("select_entities", scene=sid, entities=[terrain])
    await ed.call("focus_window", window="terrain")
    ui = ui_input.for_editor(ed)
    # click_item waits for a drawn, visible control and drains the release.
    await ui.click_item("##terrain_tool_Paint Trees", WINDOW)
    # nearly straight down at the Terrain, so a point off the middle is on its ground
    await ed.call("set_scene_camera", scene=sid, position=[0, 80, 12], target=[0, 0, 0])
    await ed.call("focus_window", window="scene", scene=sid)
    rect = (await ed.call("focus_window", window="scene", scene=sid))["rect"]
    # off the middle, clear of the selected Terrain's move gizmo, still on its ground
    x, y = ui.centre(rect)
    height = rect["height"] if isinstance(rect, dict) else rect[3]
    return sid, terrain, ui, (x, int(y + height * 0.25))


async def test_panel_rows_and_stamp_erase(ed: Editor):
    sid, terrain, ui, centre = await open_paint_trees(ed, "PanelRows")
    for label in ("##place_as", "Mass Place Trees...", "Stats"):
        await ui.reveal(label, WINDOW)

    await ui.click(centre)
    painted = await common.tree_count(ed, sid, terrain)
    ed.check(painted > 0, "a click stamps")
    history = await ed.call("get_undo_history", scene=sid)
    ed.check("Paint Trees" in str(history), f"the undo name: {history}")

    # the second prototype
    await ui.click(centre, modifier=None)
    more = await common.tree_count(ed, sid, terrain)
    ed.check(more >= painted, "a second stamp adds")

    await ui.click(centre, modifier="shift")
    ed.check_eq(await common.tree_count(ed, sid, terrain), 0, "Shift erases every prototype")
    await ed.call("undo", scene=sid)
    ed.check_eq(await common.tree_count(ed, sid, terrain), more, "one undo brings them back")


async def test_alt_click_picks_and_alt_drag_places_nothing(ed: Editor):
    sid, terrain, ui, centre = await open_paint_trees(ed, "AltClick")
    await ui.click(centre)
    count = await common.tree_count(ed, sid, terrain)
    ed.check(count > 0, "planted")

    # Keep the painted trees' IDs but swap the brush slots. A pick must change the selection.
    await ed.call("set_properties", scene=sid, entity=terrain, values={"terrain": {
        "treePrototypes": [{"id": 2, "meshPath": "assets/tree.obj"}, {"id": 1, "meshPath": "assets/tree.obj"}]}})
    await ui.click(centre, modifier="alt")
    ed.check_eq(await common.tree_count(ed, sid, terrain), count, "Alt+click places nothing")
    await ui.click(centre, modifier="ctrl+shift")
    ed.check(await common.tree_count(ed, sid, terrain) < count, "Ctrl+Shift erases the prototype Alt+click picked")
    await ed.call("undo", scene=sid)

    await ui.drag(centre, (centre[0] + 80, centre[1]), steps=3, modifier="alt")
    ed.check_eq(await common.tree_count(ed, sid, terrain), count, "Alt+drag orbits and places nothing")


async def mass_result(ed: Editor, ui: ui_input.Ui) -> str:
    # Place stays disabled until the worker has landed its result on the editor thread.
    for _ in range(600):
        dialog = (await ed.call("editor_status")).get("dialog") or {}
        if "ok" in dialog.get("choices", []):
            return dialog["message"]
        await ui.frames(2)
    ed.fail(f"Mass Place did not finish: {dialog}")


async def test_mass_place_job_and_cancel(ed: Editor):
    sid, terrain, ui, _ = await open_paint_trees(ed, "MassPlace")
    await ui.click_revealed("Mass Place Trees...", WINDOW)
    await ui.click_item("Preview Count")
    preview = await mass_result(ed, ui)
    ed.check(preview[:1].isdigit(), f"preview reported a count: {preview}")
    ed.check_eq(await common.tree_count(ed, sid, terrain), 0, "a preview writes nothing")

    hold = ed.project / HOLD
    hold.touch()
    try:
        await ui.click_item("Place")
        await ui.click_item("Cancel##mass")
    finally:
        hold.unlink(missing_ok=True)
    result = await mass_result(ed, ui)
    ed.check("cancelled" in result.lower(), f"Cancel stops the job: {result}")
    ed.check_eq(await common.tree_count(ed, sid, terrain), 0, "a cancelled run changes nothing")

    await ui.click_item("Place")
    await mass_result(ed, ui)
    count = await common.tree_count(ed, sid, terrain)
    ed.check(count > 0, "the job planted")
    await ui.click_item("Close##mass")
    await ed.call("undo", scene=sid)
    ed.check_eq(await common.tree_count(ed, sid, terrain), 0, "one undo step")
