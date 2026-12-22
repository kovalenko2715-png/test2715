"""Render Cost per GameObject with real input (docs/specs/profiler-attribution.md AC10): clicking a
GameObject's row in the Profiler's Rendering module (its Objects table) and its draw in the Frame
Debugger selects that GameObject. The rows are found by their ImGui ids (##prof-object-<name>,
##fd-object-<name>) through find_ui_item and clicked with the shared frame-paced input
(tools/mcp/ui_input.py) in the harness's Xvfb; the selection is read back through MCP."""

from __future__ import annotations

from harness import Editor
import ui_input

CI = True
EDITOR = {"xvfb": "harness", "create": True, "name": "Profiler UI"}
TIMEOUT = 900


async def cubes(ed: Editor) -> tuple[int, int, int]:
    # a sphere and a box: two meshes no batch merges, so each draw is its object's own
    made = await ed.call("create_scene", name="Costs", type="3D")
    scene = made["scene"]["id"]
    first = await ed.call("create_entity", scene=scene, type="sphere", name="Cost A", position=[-1.5, 0.5, 0], select=False)
    second = await ed.call("create_entity", scene=scene, type="box", name="Cost B", position=[1.5, 0.5, 0], select=False)
    await ed.call("set_scene_camera", scene=scene, position=[0, 3, 8], target=[0, 0.5, 0])
    await ed.call("open_scene", scene=scene)
    await ed.screenshot("scene", max_width=64)
    return scene, first["entity_id"], second["entity_id"]


async def selected(ed: Editor, scene: int) -> list[int]:
    got = await ed.call("get_selection", scene=scene)
    return [entity["id"] for entity in got.get("entities", [])]


async def test_clicks_select_game_objects(ed: Editor):
    scene, cost_a, cost_b = await cubes(ed)
    ui = ui_input.Ui(ed)

    # the Profiler: Record, the Rendering module, then Cost A's row of its Objects table
    await ed.call("focus_window", window="profiler")
    await ui.click_item("Record", "Profiler")
    await ui.click_item("Rendering", "Profiler")
    await ed.call("select_entities", scene=scene, entities=[cost_b])
    await ui.click_item("##prof-object-Cost A", "Profiler")
    await ui.frames()
    ed.check_eq(await selected(ed, scene), [cost_a], "the Objects row selected Cost A")
    await ui.click_item("Recording", "Profiler")

    # the Frame Debugger: Enable and Draw list, then Cost B's draw in the camera pass
    await ed.call("focus_window", window="frame_debugger")
    await ui.click_item("Enable", "Frame Debugger")
    await ui.click_item("Draw list", "Frame Debugger")
    await ui.click_revealed("##fd-object-Cost B", "Frame Debugger")
    await ui.frames()
    ed.check_eq(await selected(ed, scene), [cost_b], "the draw selected Cost B")
    await ui.click_item("Enable", "Frame Debugger")
