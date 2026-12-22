"""The Procedural Material window with real input (S90 R26, R27, AC15), on a fresh project, driven by REAL X input
(xdotool on the harness' Xvfb; widgets found through the UI probe, Editor(ui_probe=True)) and checked through the
.procmat file. The window's model (R7's uniform edits and debounce, R24's tier budget, pins, seed, presets, the check
report's rows) is the editor unit test editor/tests/window/ProceduralMaterialWindowTest.cpp.

Covered here, where the App's wiring, the device, focus and real input matter:
- a real double-click on the .procmat in the Project window opens it in the Procedural Material window, whose
  node images and material preview are drawn on the editor's device, with the tier line;
- a wire dragged from Blend's output and dropped on empty canvas opens the node search; typing "invert" and Enter
  adds an Invert wired to it (one undo step);
- a click on Perlin shows its output in the preview, drawn;
- Esc during a node drag puts it back with no undo step; Esc closes the search;
- Variations: a click on a cell makes its seed the graph's, in the file; a wire to a node that is gone is a
  Problems row whose Fix removes it.
Set JASPER_MCP_PROCMAT_SHOTS=<dir> to keep the editor screenshots.
"""

from __future__ import annotations

import json
import os
from pathlib import Path

import ui_input
from harness import Editor

EDITOR = {"create": True, "xvfb": "harness", "ui_probe": True}
CI = True
TIMEOUT = 900

PATH = "assets/Stone.procmat"
SHOTS = os.environ.get("JASPER_MCP_PROCMAT_SHOTS")
GRAPH = {
    "formatVersion": 1,
    "kind": "procedural_material",
    "kindVersion": 1,
    "nextId": 7,
    "nodes": [
        {"id": "n1", "type": "perlin", "position": [0.0, 0.0], "params": {}},
        {"id": "n2", "type": "blend", "position": [300.0, 0.0], "params": {"amount": 0.5}},
        {"id": "n3", "type": "material_output", "position": [620.0, 0.0], "params": {}},
    ],
    "edges": [
        {"id": "e4", "from": {"node": "n1", "port": "output"}, "to": {"node": "n2", "port": "s1"}},
        {"id": "e5", "from": {"node": "n2", "port": "output"}, "to": {"node": "n3", "port": "base_color"}},
        {"id": "e6", "from": {"node": "n1", "port": "output"}, "to": {"node": "n3", "port": "roughness"}},
    ],
}


def center(rect):
    return (rect[0] + rect[2]) / 2.0, (rect[1] + rect[3]) / 2.0


async def rect_of(ed: Editor, name: str, what: str):
    for _ in range(ui_input.LOADING_FRAMES // 2):
        rect = ed.ui_items().get(name)
        if rect:
            return rect
        await ui_input.frames(ed, 2)
    if name == "procmat.preview.current":
        await shot(ed, "selected-failed")
    ed.fail(f"{what} ({name}) is never drawn: {sorted(ed.ui_items())[:120]}")


async def focus_x(ed: Editor):
    """the window on the graph (focus_window opens a .procmat in its kind's window) holding the keyboard"""
    got = await ui_input.for_editor(ed).focus_window("graph_editor", path=PATH)
    ed.check_eq(got.get("graph"), PATH, f"the graph shown: {got}")


async def drawn(ed: Editor, name: str) -> bool:
    """the UIProbe item `name` drawn in the last frame (double_click's `until`)"""
    return name in ed.ui_items()


def graph_file(ed: Editor) -> dict:
    return json.loads((ed.project / PATH).read_text())


async def undo_name(ed: Editor) -> str:
    status = await ed.call("editor_status")
    return (status.get("undo") or {}).get("undo_name") or ""


async def shot(ed: Editor, name: str):
    if SHOTS:
        Path(SHOTS).mkdir(parents=True, exist_ok=True)
        await ed.screenshot("editor", path=Path(SHOTS) / f"procmat-{name}.png", max_width=1800)


async def test_double_click_opens_the_material_with_its_images_and_device(ed: Editor):
    ed.require_tools("focus_window", "sync_files", "editor_status", "screenshot")
    (ed.project / PATH).parent.mkdir(parents=True, exist_ok=True)
    (ed.project / PATH).write_text(json.dumps(GRAPH, indent=2) + "\n")
    await ed.call("sync_files")
    got = await ed.call("focus_window", window="project")
    ed.check(got.get("shown"), f"the Project window: {got}")
    ui = ui_input.for_editor(ed)
    ui.focus()
    entry = None
    for _ in range(12):
        await ui_input.frames(ed, 4)
        items = ed.ui_items()
        entry = items.get("project.file.Stone.procmat")
        if entry:
            break
        if "project.file.assets" in items:
            await ui.double_click(center(items["project.file.assets"]), until=ui_input.project_folder_open(ed, "assets"))
    ed.check(entry, f"the Project window lists the material: {sorted(ed.ui_items())[:80]}")
    await ui.move(center(entry))
    # (sent again while the window stays shut: a loaded frame pair loses ImGui's double click)
    await ui.double_click(until=lambda: drawn(ed, "graph.node.n1"))
    await rect_of(ed, "graph.node.n1", "Perlin on the canvas")
    await rect_of(ed, "procmat.preview.of.material", "the material in the preview")
    # drawn on the editor's own device: the node images and the material, up to date
    await rect_of(ed, "procmat.thumb.n3", "the Material Output's image")
    await rect_of(ed, "procmat.preview.current", "the material's image")
    await rect_of(ed, "procmat.preview.output.base_color", "the Base Color image")
    await rect_of(ed, "procmat.preview.ball.current", "the lit ball of the material, drawn")
    tiers = [name for name in ed.ui_items() if name.startswith("procmat.tier.") and name != "procmat.tier.reason"]
    # the harness' editor draws on llvmpipe: tier 2, said with why (S90 R8, R27), never "gpu"
    ed.check_eq(tiers, ["procmat.tier.software"], "the tier line on llvmpipe")
    await rect_of(ed, "procmat.tier.reason", "why it is slower")
    await shot(ed, "opened")


async def test_a_wire_dropped_on_the_canvas_adds_the_node_picked(ed: Editor):
    await focus_x(ed)
    port = center(await rect_of(ed, "graph.port.n2.out.output", "Blend's output port"))
    canvas = await rect_of(ed, "graph.canvas", "the canvas")
    # empty canvas below the Blend
    drop = (port[0] - 40, min(port[1] + 260, canvas[3] - 40))
    before = await undo_name(ed)
    ui = ui_input.for_editor(ed)
    await ui.drag(port, drop, steps=8)
    await rect_of(ed, "graph.search.query", "the node search")
    await ui.type("invert")
    await rect_of(ed, "graph.search.entry.0", "the search's first entry")
    await shot(ed, "search")
    await ui.key("Return")
    await ui_input.frames(ed, 4)
    ed.check(not ed.ui_items().get("graph.search.query"), "the search closed")
    got = graph_file(ed)
    added = [n for n in got["nodes"] if n["type"] == "invert"]
    ed.check_eq(len(added), 1, f"an Invert was added: {got['nodes']}")
    wires = [(e["from"]["node"], e["from"]["port"], e["to"]["node"]) for e in got["edges"] if e["to"]["node"] == added[0]["id"]]
    ed.check_eq(wires, [("n2", "output", added[0]["id"])], "wired to Blend's output")
    ed.check("Invert" in await undo_name(ed) and await undo_name(ed) != before, "one undo step names the node")


async def test_a_selected_node_shows_its_preview(ed: Editor):
    await focus_x(ed)
    node = await rect_of(ed, "graph.node.n1", "Perlin on the canvas")
    await ui_input.for_editor(ed).click((node[0] + 30, node[1] + 8))
    await rect_of(ed, "procmat.preview.of.n1", "Perlin's output in the preview")
    await rect_of(ed, "procmat.preview.current", "Perlin's image")
    await rect_of(ed, "procmat.thumb.n1", "Perlin's own image")
    await shot(ed, "selected")


async def test_esc_cancels_a_node_drag_and_closes_the_search(ed: Editor):
    await focus_x(ed)
    text = (ed.project / PATH).read_text()
    before = await undo_name(ed)
    node = await rect_of(ed, "graph.node.n2", "Blend on the canvas")
    at = (node[0] + 30, node[1] + 8)
    ui = ui_input.for_editor(ed)
    await ui.drag(at, (at[0] + 120, at[1] + 90), steps=8, release=False)
    await ui.key("Escape")
    moved = await rect_of(ed, "graph.node.n2", "Blend on the canvas")
    ed.check(abs(moved[0] - node[0]) < 1 and abs(moved[1] - node[1]) < 1, f"Esc put the node back: {moved} vs {node}")
    await ui.release()
    ed.check_eq((ed.project / PATH).read_text(), text, "no write")
    ed.check_eq(await undo_name(ed), before, "no undo step")

    canvas = await rect_of(ed, "graph.canvas", "the canvas")
    await ui.click((canvas[0] + 60, canvas[3] - 60), button="3")
    await rect_of(ed, "graph.search.query", "the node search")
    await ui.key("Escape")
    ed.check(not ed.ui_items().get("graph.search.query"), "Esc closed the search")
    ed.check_eq((ed.project / PATH).read_text(), text, "nothing added")


async def test_a_variation_click_adopts_its_seed(ed: Editor):
    await focus_x(ed)
    before = graph_file(ed).get("metadata", {}).get("seed", 0)
    await ui_input.for_editor(ed).click(center(await rect_of(ed, "procmat.variations", "the Variations button")))
    cell = await rect_of(ed, "procmat.variation.3", "the fourth variation")
    await rect_of(ed, "procmat.variation.3.current", "the fourth variation's image, of its seed")
    await shot(ed, "variations")
    await ui_input.for_editor(ed).click(center(cell))
    seed = graph_file(ed).get("metadata", {}).get("seed")
    ed.check(isinstance(seed, int) and seed != before, f"the cell's seed is the graph's: {seed} (was {before})")
    ed.check_eq(await undo_name(ed), "Use Variation Seed", "one undo step")


async def open_problems(ed: Editor):
    """the Problems strip's rows shown (its header toggles them)"""
    header = await rect_of(ed, "graph.problems", "the Problems strip")
    if not any(name.startswith("graph.problem.") for name in ed.ui_items()):
        await ui_input.for_editor(ed).click((header[0] + 40, center(header)[1]))


async def fix_rows(ed: Editor):
    """the Fix buttons of the strip's rows, waiting for one"""
    for _ in range(ui_input.LOADING_FRAMES // 2):
        fixes = [name for name in ed.ui_items() if name.startswith("graph.problem.") and name.endswith(".fix")]
        if fixes:
            return fixes
        await ui_input.frames(ed, 2)
        await open_problems(ed)
    return []


async def test_a_check_rows_fix_makes_the_repeat_count_whole(ed: Editor):
    """R27 through preview_procedural_material's rows: perlin's Scale X at 4.5 does not tile; the row's Fix is its setParam"""
    got = graph_file(ed)
    for node in got["nodes"]:
        if node["id"] == "n1":
            node.setdefault("params", {})["scale_x"] = 4.5
    (ed.project / PATH).write_text(json.dumps(got, indent=2) + "\n")
    await ed.call("sync_files")
    await focus_x(ed)
    await open_problems(ed)
    fixes = await fix_rows(ed)
    ed.check(fixes, f"a Fix on the tileability row: {sorted(n for n in ed.ui_items() if n.startswith('graph.problem'))}")
    await shot(ed, "check-fix")
    await ui_input.for_editor(ed).click(center(ed.ui_items()[fixes[0]]))
    scale = next(n for n in graph_file(ed)["nodes"] if n["id"] == "n1")["params"]["scale_x"]
    ed.check(float(scale) == round(float(scale)) and float(scale) != 4.5, f"a whole number of repeats: {scale}")
    ed.check_eq(await undo_name(ed), "Fix tileability", "one undo step")


async def test_fix_removes_a_wire_to_a_node_that_is_gone(ed: Editor):
    got = graph_file(ed)
    got["edges"].append({"id": "e99", "from": {"node": "n404", "port": "output"}, "to": {"node": "n2", "port": "s2"}})
    (ed.project / PATH).write_text(json.dumps(got, indent=2) + "\n")
    await ed.call("sync_files")
    await focus_x(ed)
    await open_problems(ed)
    fix = None
    for i in range(6):
        fix = ed.ui_items().get(f"graph.problem.{i}.fix")
        if fix:
            break
    ed.check(fix, f"a Fix on the dangling wire's row: {sorted(n for n in ed.ui_items() if n.startswith('graph.problem'))}")
    await shot(ed, "problems")
    await ui_input.for_editor(ed).click(center(fix))
    edges = [e["id"] for e in graph_file(ed)["edges"]]
    ed.check("e99" not in edges, f"Fix removed the wire: {edges}")
    ed.check_eq(await undo_name(ed), "Remove Dangling Wire", "one undo step")


async def test_bake_writes_the_material_as_one_undo_step(ed: Editor):
    """Bake through bake_procedural_material's bake, with its estimate on tier 2"""
    await focus_x(ed)
    await rect_of(ed, "procmat.bake.estimate", "the Bake button's estimated time on tier 2")
    await ui_input.for_editor(ed).click(center(await rect_of(ed, "procmat.bake", "the Bake button")))
    material = ed.project / "assets" / "Stone" / "Stone.material"
    await rect_of(ed, "procmat.bake.message", "the bake's outcome")
    ed.check(material.exists(), f"the .material is written: {sorted(str(p) for p in (ed.project / 'assets').rglob('*'))[:40]}")
    ed.check((ed.project / "assets" / "Stone" / "Stone_base_color.png").exists(), "and its Base Color PNG")
    ed.check((await undo_name(ed)).startswith("Bake Procedural Material"), "one undo step")
    await shot(ed, "baked")
