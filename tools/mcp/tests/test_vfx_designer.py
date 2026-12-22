# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT

"""The Visual Effect Designer (docs/specs/VFX-visual-effects.md R62-R78; AC35, AC37, AC41, AC42, AC56, AC57), driven
through focus_window {window: "vfx_designer", vfx_designer: {...}}: every key is the window's scripted API, which the
window's own buttons, menus and shortcuts call too. editor_status.ui.vfx_designer reads it back.

- wiring (AC41): closed it holds no stage; focus_window opens it on an effect; the search palette lists it; a layout
  preset saves it and the Default layout closes it (and its stage goes); screenshot {view: vfx_designer};
- the Timeline (AC37): a bar drag is one undo step, Esc during one leaves none and the file as it was; a marker drag
  moves the bars on it; rows reorder the layers, and undo puts the order back;
- Properties (AC56): a field that does not apply is hidden until it does, search, reset, a warning naming its fix,
  Add Layer makes a layer the playhead shows, a curve chip sets the curve, the transport frame-steps;
- Open in Particle Effect (AC57): an inline emitter's edit in the Particle Effect window is one undo step of the
  Visual Effect's document, and undo restores the file;
- In Context (AC42): the scene is exactly as before once it ends;
- Draw Path (AC38): a stroke dragged over the viewport is one undo step making a path of at most 14 knots that the
  selected Ribbon follows, and edit_vfx add_path {stroke} with the stroke's points makes the same knots;
- the Library (AC39): hovering a Color Scheme tile writes nothing and makes no step; a click is one undo step;
- Checks (AC35): on one effect the Designer's rows, the Inspector's (ui_probe), preview_vfx frames: 0 and
  `jasperengine-editor check --vfx` give the same check ids and statuses.

Runs in one new empty project; tests run in order and share the editor.
"""

from __future__ import annotations

import asyncio
import hashlib
import json
import os
import subprocess
from pathlib import Path

import harness
import ui_input
from harness import Editor
from ui_input import Ui

CI = True
EDITOR = {"create": True, "name": "Visual Effect Designer", "xvfb": "harness", "ui_probe": True}
TIMEOUT = 900

EFFECT = "assets/fx/designer.vfx"
STARTER = "slash/moon_arc_cut"
WINDOW = "Visual Effect Designer"

S: dict = {}


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        return S
    S.clear()
    S["ed"] = ed
    ed.require_tools("tool_groups", "focus_window", "editor_status", "get_undo_history", "undo")
    await ed.call("tool_groups", enable=["vfx", "editor_ux"])
    made = await ed.call("create_scene", name="VfxDesigner", type="3D", path="scenes/VfxDesigner")
    S["scene"] = made["scene"]["id"]
    await ed.call("select_scene", scene=S["scene"])
    await ed.call("edit_vfx", path=EFFECT, create={"from": STARTER})
    # a marker and a Mesh on it: the bar the marker drag moves
    await ed.call("edit_vfx", path=EFFECT, ops=[
        {"op": "set_marker", "id": "hit", "time": 0.3},
        {"op": "add_layer", "type": "mesh", "name": "Ring", "values": {"start": {"at": "hit", "offset": 0.05}, "duration": 0.5}},
    ])
    return S


async def state(ed: Editor) -> dict:
    return (await ed.call("editor_status"))["ui"]["vfx_designer"]


async def show_region(ed: Editor, tab: str) -> None:
    """Below 960 px the Designer's regions are tabs (R62), and the harness's 1600 px Default layout gives it less"""
    if (await state(ed))["narrow"]:
        await ui_input.for_editor(ed).click_revealed(f"###vfx_tab_{tab}", WINDOW)


async def focus(ed: Editor, **keys) -> dict:
    return (await ed.call("focus_window", window="vfx_designer", vfx_designer=keys))["state"]


async def steps(ed: Editor, scope: str = "project") -> int:
    return len((await ed.call("get_undo_history", scope=scope, limit=500, include_redo=False))["entries"])


def text(ed: Editor) -> str:
    return (ed.project / EFFECT).read_text()


def row(s: dict, name: str) -> dict:
    for layer in s["layers"]:
        if layer["name"] == name:
            return layer
    raise AssertionError(f"no layer {name}: {[layer['name'] for layer in s['layers']]}")


def keys_of(s: dict) -> list[str]:
    return [r["key"] for r in s["properties"]]


async def shot(ed: Editor, name: str) -> None:
    shots = Path(os.environ["JASPER_SHOTS_DIR"]) if os.environ.get("JASPER_SHOTS_DIR") else ed.scratch.root
    shots.mkdir(parents=True, exist_ok=True)
    await ed.screenshot("vfx_designer", path=str(shots / f"vfx-designer-{name}.png"), max_width=1600)


async def test_closed_it_holds_nothing_and_opens_on_an_effect(ed: Editor):
    """AC41, R57: before it opens there is no stage; focus_window opens it on the effect and fronts it"""
    await setup(ed)
    before = await state(ed)
    ed.check(not before["open"] and not before["stage"], f"closed, it holds no stage: {before}")
    s = await focus(ed, path=EFFECT)
    ed.check(s["open"] and s["stage"], f"open, it has its stage: {s}")
    ed.check_eq(s["path"], EFFECT, "it shows the effect")
    ed.check(len(s["layers"]) >= 2, f"its layers: {s['layers']}")
    for _ in range(3):
        status = await ed.call("editor_status")
    ed.check_eq(status["windows"]["focused"], WINDOW, "focus_window fronts it")
    ed.check_eq(status["windows"]["open"].get(WINDOW), True, "a panel the layouts know")
    ring = row(s, "Ring")
    await show_region(ed, "timeline")
    ed.check(await ed.ui_rect(f"vfx_designer.timeline.bar.{ring['id']}"), f"the Timeline draws Ring's bar: {sorted(ed.ui_items())[:40]}")
    await shot(ed, "01-opened")
    await show_region(ed, "viewport")


async def test_search_palette_layouts_and_screenshot(ed: Editor):
    """AC41: the search palette's window list, a layout preset, the Default layout closing it, screenshot"""
    await setup(ed)
    await focus(ed, path=EFFECT)
    listed = await ed.call("search_editor", query="/", scopes=["panel"], limit=100)
    ed.check_in("panel:" + WINDOW, {r["key"] for r in listed["results"]}, "the palette lists the window")
    saved = await ed.call("edit_layout_presets", action="save", name="VfxDesigner")
    ed.check_in(WINDOW, Path(saved["files_written"][0]).read_text(), "the preset's panels hold it")
    await ed.call("edit_layout_presets", action="apply", name="Default")
    for _ in range(3):
        status = await ed.call("editor_status")
    ed.check_eq(status["windows"]["open"].get(WINDOW), False, "the Default layout closes it")
    closed = status["ui"]["vfx_designer"]
    ed.check(not closed["stage"] and not closed["checks"]["pending"] and not closed["in_context"]["on"], f"closed, it holds nothing: {closed}")
    await ed.call("edit_layout_presets", action="apply", name="VfxDesigner")
    for _ in range(3):
        status = await ed.call("editor_status")
    ed.check_eq(status["windows"]["open"].get(WINDOW), True, "the preset opens it again")
    await ed.call("edit_layout_presets", action="delete", name="VfxDesigner")
    await focus(ed, path=EFFECT)
    small = await ed.screenshot("vfx_designer", max_width=400)
    ed.check(len(small) > 1000, "screenshot view vfx_designer is an image")


async def test_a_bar_drag_is_one_step_and_esc_leaves_none(ed: Editor):
    """AC37, R65: a drag's commits merge into one undo step; Esc during a drag restores the file with no step"""
    await setup(ed)
    s = await focus(ed, path=EFFECT, select=["Ring"])
    before = row(s, "Ring")
    count = await steps(ed)
    s = await focus(ed, drag={"layer": "Ring", "by": 0.1})
    after = row(s, "Ring")
    ed.check(abs(after["start"] - before["start"] - 0.1) < 0.02, f"the bar moved by the drag: {before} -> {after}")
    ed.check_eq(after["marker"], "hit", "a dragged bar keeps its marker (its offset changes)")
    ed.check_eq(await steps(ed), count + 1, "the drag is one undo step")

    held = text(ed)
    count = await steps(ed)
    s = await focus(ed, drag={"layer": "Ring", "by": 0.2, "edge": "end", "cancel": True})
    ed.check_eq(text(ed), held, "Esc puts the file back")
    ed.check_eq(await steps(ed), count, "and leaves no undo step")
    ed.check(abs(row(s, "Ring")["duration"] - after["duration"]) < 1e-4, "the bar is as it was")


async def test_a_marker_drag_moves_its_bars(ed: Editor):
    """AC37, R66: the bars on a marker move with it, in one undo step"""
    await setup(ed)
    s = await focus(ed, path=EFFECT)
    ring = row(s, "Ring")
    marker = s["markers"]["hit"]
    count = await steps(ed)
    s = await focus(ed, drag_marker={"marker": "hit", "by": 0.1})
    ed.check(abs(s["markers"]["hit"] - marker - 0.1) < 0.02, f"the marker moved: {marker} -> {s['markers']['hit']}")
    ed.check(abs(row(s, "Ring")["start"] - ring["start"] - 0.1) < 0.02, "Ring follows its marker")
    ed.check_eq(await steps(ed), count + 1, "one undo step")


async def test_rows_reorder_the_layers(ed: Editor):
    """AC37, R65: a row drag is the layers' draw order; undo puts it back"""
    await setup(ed)
    s = await focus(ed, path=EFFECT)
    order = [layer["id"] for layer in s["layers"]]
    reversed_order = list(reversed(order))
    s = await focus(ed, reorder=reversed_order)
    ed.check_eq([layer["id"] for layer in s["layers"]], reversed_order, "the rows, front first, in the new order")
    await ed.call("undo", scope="project")
    ed.check_eq([layer["id"] for layer in (await state(ed))["layers"]], order, "undo puts the order back")


async def test_properties_rows(ed: Editor):
    """AC56, R68: a hidden field, search, reset, a warning naming its fix"""
    await setup(ed)
    s = await focus(ed, path=EFFECT, select=["Ring"], search="")
    ed.check("innerRadius" in keys_of(s), f"a Ring's rows: {keys_of(s)}")
    ed.check("spikeCount" not in keys_of(s), "Spike Count does not apply to a Ring: hidden")
    count = await steps(ed)
    s = await focus(ed, set={"field": "shape", "value": "spikes"})
    ed.check("spikeCount" in keys_of(s), "it shows once the shape has spikes")
    shape = next(r for r in s["properties"] if r["key"] == "shape")
    ed.check(not shape["default"], "a value off its default is marked")
    ed.check_eq(await steps(ed), count + 1, "one undo step")

    s = await focus(ed, search="spike")
    ed.check(keys_of(s) and all("spike" in k.lower() for k in keys_of(s)), f"search keeps the matching rows: {keys_of(s)}")
    s = await focus(ed, search="", set={"field": "shape", "value": None})
    shape = next(r for r in s["properties"] if r["key"] == "shape")
    ed.check(shape["default"] and "spikeCount" not in keys_of(s), "reset: back to the default, and the row it showed hides again")

    s = await focus(ed, add_layer={"type": "ribbon"})
    ribbon = s["selection"]["layers"][-1]
    ed.check_eq(s["warnings"], [], f"a new Ribbon follows a path: {s['warnings']}")
    s = await focus(ed, set={"field": "path", "value": None})
    ed.check(any("Draw Path" in w for w in s["warnings"]), f"a Ribbon without a path names the fix: {s['warnings']}")
    await ed.call("undo", scope="project")
    await ed.call("undo", scope="project")
    ed.check(all(layer["id"] != ribbon for layer in (await state(ed))["layers"]), "undo removes the Ribbon")


async def test_add_layer_curve_chip_and_frame_step(ed: Editor):
    """AC56, R67, R69, R70: a new layer shows at once; a chip sets the curve; comma and period step frames"""
    await setup(ed)
    s = await focus(ed, path=EFFECT)
    near_end = s["duration"] - 0.02
    s = await focus(ed, time=near_end)
    count, layers = await steps(ed), len(s["layers"])
    s = await focus(ed, add_layer={"type": "mesh"})
    ed.check_eq(len(s["layers"]), layers + 1, "a layer added")
    ed.check_eq(await steps(ed), count + 1, "one undo step")
    added = next(layer for layer in s["layers"] if layer["id"] == s["selection"]["layers"][-1])
    ed.check(added["start"] - 1e-3 <= s["time"] <= added["start"] + added["duration"], f"the playhead moved where it shows: {s['time']} {added}")

    count = await steps(ed)
    await focus(ed, curve_chip={"field": "sizeCurve", "chip": "Pulse"})
    saved = json.loads(text(ed))["layers"][added["id"]]
    ed.check("sizeCurve" in saved, f"the chip set the curve: {saved}")
    ed.check_eq(await steps(ed), count + 1, "one undo step")
    wrong = await ed.call("focus_window", window="vfx_designer", vfx_designer={"curve_chip": {"field": "sizeCurve", "chip": "Wobble"}},
                          expect_error=True)
    ed.check("Pulse" in wrong, f"an unknown chip names the chips: {wrong}")

    s = await focus(ed, time=0.0, step=1)
    ed.check(abs(s["time"] - 1.0 / 30.0) < 1e-3, f"one frame on: {s['time']}")
    s = await focus(ed, command="vfxDesigner.stepForward")
    ed.check(abs(s["time"] - 2.0 / 30.0) < 1e-3, f"the period command: {s['time']}")
    s = await focus(ed, command="vfxDesigner.stepBack")
    ed.check(abs(s["time"] - 1.0 / 30.0) < 1e-3, f"the comma command: {s['time']}")
    await shot(ed, "02-edited")


async def test_open_in_particle_effect_commits_through_the_effect(ed: Editor):
    """AC57, R71: an inline emitter opens in the Particle Effect window; an edit there is one undo step of the .vfx"""
    await setup(ed)
    s = await focus(ed, path=EFFECT, add_layer={"preset": "spark_burst"})
    sparks = s["selection"]["layers"][-1]
    ed.check(isinstance(json.loads(text(ed))["layers"][sparks].get("inline"), dict), "the preset brings an inline emitter")
    await focus(ed, open_particles=sparks)
    ui = Ui(ed)
    particle = (await ed.call("editor_status"))["ui"]["particle_effect"]
    ed.check_eq((particle["vfx"], particle["vfx_layer"]), (EFFECT, sparks), f"the window shows the inline emitter: {particle}")
    before = json.loads(text(ed))["layers"][sparks]["inline"]
    count = await steps(ed)
    rect = None
    for _ in range(40):
        await ui.frames(2)
        rect = ed.ui_items().get("particle_effect.effect.duration")
        if rect:
            break
    ed.check(rect is not None, "the emitter's Duration row is drawn")
    grab = ui.at(rect, ((rect[2] - rect[0]) / 2, (rect[3] - rect[1]) / 2))
    await ui.drag(grab, (grab[0] + 40, grab[1]))
    await ui.frames(4)
    after = json.loads(text(ed))["layers"][sparks]["inline"]
    ed.check(after != before, "the drag changed the inline emitter in the .vfx")
    ed.check_eq(await steps(ed), count + 1, "one undo step of the project (the effect's document)")
    await ed.call("undo", scope="project")
    ed.check_eq(json.loads(text(ed))["layers"][sparks]["inline"], before, "undo puts the emitter back")


async def test_in_context_restores_the_scene(ed: Editor):
    """AC42, R75: the instance plays the Designer's time over the scene; leaving puts the scene back exactly"""
    await setup(ed)
    entity = (await ed.call("create_entity", scene=S["scene"], name="FxHost"))["entity_id"]
    await ed.call("add_component", entity=entity, component="visualeffect", values={"visualeffect": {"effect": EFFECT}})
    await ed.call("select_entities", entities=[entity])

    async def scene_hash() -> str:
        tree = await ed.call("get_scene_tree", format="json")
        values = await ed.call("get_entity", entity=entity, detail="yaml")
        return hashlib.sha256(json.dumps([tree, values], sort_keys=True).encode()).hexdigest()

    before, count = await scene_hash(), await steps(ed, "scene")
    s = await focus(ed, path=EFFECT, in_context=True, time=0.3)
    ed.check(s["in_context"]["on"], f"In Context on the selected instance: {s['in_context']}")
    await focus(ed, time=0.5)
    s = await focus(ed, in_context=False)
    ed.check(not s["in_context"]["on"], "In Context off")
    ed.check_eq(await scene_hash(), before, "the scene is as it was")
    ed.check_eq(await steps(ed, "scene"), count, "and In Context made no undo step")


async def test_draw_path_is_one_step_of_an_attached_path(ed: Editor):
    """AC38 (R72): Draw Path over the viewport (real pointer drags, ui_probe) makes one path of at most 14 knots, the
    selected Ribbon follows it, and the stroke is one undo step; edit_vfx add_path {stroke} with the same points makes
    the same knots (strokeToPath behind both)."""
    await setup(ed)
    ui = ui_input.for_editor(ed)
    s = await focus(ed, path=EFFECT)
    ribbon = next(layer for layer in s["layers"] if layer["type"] == "ribbon")
    s = await focus(ed, select=[ribbon["id"]], tool="draw_path")
    ed.check_eq(s["tool"], "draw_path", "the Draw Path tool is on")
    rect = await ed.ui_rect("vfx_designer.viewport")
    ed.check(rect is not None, f"the viewport is drawn: {sorted(ed.ui_items())[:40]}")
    width, height = rect[2] - rect[0], rect[3] - rect[1]
    before = json.loads(text(ed))
    count = await steps(ed)
    # an arc across the lower half: the rays meet the floor in front of the camera
    arc = [(0.28, 0.66), (0.36, 0.74), (0.46, 0.78), (0.56, 0.78), (0.66, 0.74), (0.74, 0.66)]
    points = [ui.at(rect, (fx * width, fy * height)) for fx, fy in arc]
    await ui.move(points[0])
    await ui.press(points[0])
    for a, b in zip(points, points[1:]):
        for k in range(1, 5):
            await ui.move((a[0] + (b[0] - a[0]) * k // 4, a[1] + (b[1] - a[1]) * k // 4), frames=1)
    await ui.release()
    await ui.frames(4)
    after = json.loads(text(ed))
    added = sorted(set(after.get("paths", {})) - set(before.get("paths", {})))
    ed.check_eq(len(added), 1, f"one path drawn: {added}; {(await state(ed))['message']}")
    drawn = after["paths"][added[0]]
    knots = drawn.get("knots") or []
    ed.check(2 <= len(knots) <= 14, f"at most 14 knots: {len(knots)}")
    layer = after["layers"][ribbon["id"]]
    ed.check_eq((layer.get("placement") or {}).get("path"), added[0], f"the selected Ribbon follows it: {layer}")
    ed.check_eq(await steps(ed), count + 1, "the stroke is one undo step")
    ed.check_eq((await state(ed))["tool"], "orbit", "the tool goes back to Orbit once a stroke lands")

    # the same points through edit_vfx give the same knots
    stroke = (await state(ed)).get("last_stroke") or {}
    ed.check(stroke.get("points"), f"the Designer's state holds the last stroke's points: {stroke}")
    made = await ed.call("edit_vfx", path=EFFECT, ops=[{"op": "add_path", "stroke": {"points": stroke["points"]}}])
    again = json.loads(text(ed))["paths"][made["added_paths"][0]]
    ed.check_eq(again.get("knots"), knots, "edit_vfx's stroke makes the knots Draw Path made")
    await ed.call("undo", scope="project")
    await ed.call("undo", scope="project")
    ed.check_eq(json.loads(text(ed)).get("paths"), before.get("paths"), "undo removes the drawn path")


async def test_color_scheme_hover_writes_nothing_and_a_click_is_one_step(ed: Editor):
    """AC39 (R83, R85): resting on a Color Scheme tile previews on a copy: the file and the undo history stay; a click
    applies it as one undo step, which undo takes back."""
    await setup(ed)
    ui = ui_input.for_editor(ed)
    await focus(ed, path=EFFECT)
    await show_region(ed, "library")
    await ui.click_revealed("Color Schemes", WINDOW)
    # the scheme's swatch: an ImGui ColorButton labelled with its name (find_ui_item knows it by its id), scrolled into view
    tile = await ui.reveal("Arcane", WINDOW)
    held, count = text(ed), await steps(ed)
    await ui.move(ui.centre(tile["rect"]))
    await ui.settle(0.6, frames=8)      # past the hover intent (0.15 s): the preview runs
    ed.check_eq(text(ed), held, "hovering a scheme writes nothing")
    ed.check_eq(await steps(ed), count, "and makes no undo step")
    await ui.click(ui.centre(tile["rect"]))
    await ui.frames(4)
    ed.check(text(ed) != held, "a click applies the scheme")
    ed.check_eq(await steps(ed), count + 1, "as one undo step")
    await ui.move(ui.at(tile["window_rect"], (4, 4)))
    await ed.call("undo", scope="project")
    ed.check_eq(text(ed), held, "undo puts the colours back")


CHECKED = "assets/fx/checked.vfx"


async def inspector_check_rows(ed: Editor, ui: Ui) -> dict:
    """The Inspector's Checks rows, {id: status}, read from their ui_probe names while the page scrolls past them"""
    prefix = "asset.vfx.checks.status."
    # the Platform combo of the Checks: a combo reports no label, so it is found by its full id
    item = await ui.reveal("Platform##vfx_checks", "Inspector")
    point = ui.centre(item["window_rect"])
    found: dict = {}
    unchanged = 0
    for _ in range(40):
        await ui.frames(2)
        size = len(found)
        for name in ed.ui_items():
            if name.startswith(prefix):
                check_id, status = name[len(prefix):].rsplit(".", 1)
                found[check_id] = status
        unchanged = unchanged + 1 if len(found) == size else 0
        if unchanged >= 3:
            break
        await ui.wheel(point, 3)
    return found


def cli_check_rows(ed: Editor) -> tuple[dict, dict]:
    """`jasperengine-editor check --vfx <effect>`'s rows, {id: status} (it lists the WARN and FAIL ones), and its counts"""
    cmd = harness.editor_command() + ["check", "--project", str(ed.project), "--vfx", str(ed.project / CHECKED), "--format", "json"]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=600)
    out = r.stdout[r.stdout.find("{"):] if "{" in r.stdout else ""
    ed.check(out, f"check --vfx prints its JSON: {(r.stdout + r.stderr)[-1500:]}")
    result = json.loads(out)
    rows = {}
    for finding in result["findings"]:
        if finding.get("tool") == "vfx":
            # "<id> <STATUS>: ..."
            check_id, status = finding["message"].split(" ", 2)[:2]
            rows[check_id] = status.rstrip(":")
    return rows, result.get("checked", {})


async def test_checks_rows_equal_preview_vfx(ed: Editor):
    """AC35, R76, R101: the Designer's Checks, the Inspector's Checks, check --vfx and preview_vfx frames: 0 run through
    one request builder: on one effect (a Ring that outlives the clip: one_shot_end FAILs) they give the same check ids
    and statuses. check --vfx lists only WARN and FAIL rows, and runs the pixel checks only where it has a renderer:
    its rows are compared where preview_vfx frames: 0 does not SKIP."""
    await setup(ed)
    if not (ed.project / CHECKED).exists():
        await ed.call("edit_vfx", path=CHECKED, create=True, ops=[
            {"op": "add_layer", "type": "mesh", "name": "Ring"},
            {"op": "retime", "layer": "Ring", "start": 1.5, "duration": 1.0}])
    report = await ed.call("preview_vfx", path=CHECKED, frames=0)
    tool_rows = {c["id"]: c["status"] for c in report["checks"]}
    ed.check_eq(tool_rows.get("one_shot_end"), "FAIL", f"the effect has a FAIL to agree on: {tool_rows}")

    await focus(ed, path=CHECKED, checks={"frames": 0})
    s = {}
    for _ in range(60):
        s = await state(ed)
        if not s["checks"]["pending"] and s["checks"].get("rows"):
            break
        await ui_input.frames(ed, 2)
    ed.check(s["checks"].get("rows"), f"the Designer's run ended with rows: {s['checks']}")
    designer_rows = [(c["id"], c["status"], c.get("measured")) for c in s["checks"]["rows"]]
    ed.check_eq(designer_rows, [(c["id"], c["status"], c.get("measured")) for c in report["checks"]], "the Designer's rows are preview_vfx's")

    # the Inspector's asset page: the effect selected in the Project window
    ui = ui_input.for_editor(ed)
    await ed.call("edit_bookmarks", action="add", ref=CHECKED)
    await ed.call("edit_bookmarks", action="navigate", ref=CHECKED)
    await ed.call("focus_window", window="project")
    name = "project.file." + Path(CHECKED).name
    entry = await ed.ui_rect(name)
    ed.check(entry is not None, f"the Project window lists {CHECKED}")
    await ui.click(ui.at(entry, ((entry[2] - entry[0]) / 2, (entry[3] - entry[1]) / 2)))
    await ed.call("focus_window", window="inspector")
    inspector = await inspector_check_rows(ed, ui)
    ed.check_eq(inspector, tool_rows, "the Inspector's rows are preview_vfx's")

    cli, checked = await asyncio.to_thread(cli_check_rows, ed)
    ed.check_eq(checked.get("vfx"), 1, f"check --vfx checked the one effect: {checked}")
    expected = {k: v for k, v in tool_rows.items() if v in ("WARN", "FAIL")}
    ed.check_eq({k: v for k, v in cli.items() if tool_rows.get(k) != "SKIP"}, expected, "check --vfx's rows are preview_vfx's")
