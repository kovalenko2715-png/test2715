"""S85 R41-R46, R48: the Animation panel driven like a person, with real mouse and key input in the
harness's own Xvfb: scrubbing, dragging keys (with Esc and undo), box selection, adding and deleting
keys, Record, Curves and Add Preset's hover preview. Screenshots land in build/shots.
"""

from __future__ import annotations

import json
from pathlib import Path

from harness import Editor
import ui_input

CI = True
EDITOR = {"create": True, "name": "Title Animation Timeline", "xvfb": "harness"}

SHOTS = Path(__file__).resolve().parents[3] / "build" / "shots"
S: dict = {}


async def shot(ed: Editor, name: str) -> None:
    await ui_input.frames(ed, 8)
    SHOTS.mkdir(parents=True, exist_ok=True)
    (SHOTS / name).write_bytes(await ed.screenshot("title_designer", max_width=0))


async def designer(ed: Editor) -> dict:
    """get_title's designer block: reads the window without taking the keyboard focus."""
    await ed.call("wait", frames=3)
    return (await ed.call("get_title", path=S["path"]))["designer"]


async def panel(ed: Editor) -> dict:
    return (await designer(ed))["animation_panel"]


async def tracks(ed: Editor, path: str) -> list[dict]:
    got = await ed.call("get_title", path=path, animation="Intro")
    return got["animation"]["tracks"]


def key_times(track: dict) -> list[float]:
    return [k["time"] if isinstance(k, dict) else k[0] for k in track["keys"]]


def key_xy(p: dict, row: int, time: float) -> tuple[float, float]:
    t = p["timeline"]
    return t["x"] + (time - t["view_start"]) / t["seconds_per_pixel"], t["rows_y"] + t["row_h"] * (row + 0.5)


async def fresh(ed: Editor, name: str) -> tuple[str, ui_input.Ui]:
    if S.get("ed") is not ed:
        S.clear()
        S["ed"] = ed
        S["ui"] = ui_input.for_editor(ed)
        await ed.call("tool_groups", enable=["title_art", "editor_tools", "editor_ux"])
        await ed.call("set_project_settings", values={"title_art.auto_bake": False})
    path = f"assets/{name}.titleart"
    await ed.call("edit_title", path=path, create={"text": "WIN", "overwrite": True}, bake="never", ops=[
        {"op": "add_animation", "name": "Intro", "duration": 1.0},
        {"op": "set_track", "animation": "Intro", "field": "opacity", "keys": [[0, 0], [0.5, 1]]},
        {"op": "set_track", "animation": "Intro", "field": "transform.rotation", "keys": [[0, 0], [0.5, 10]]},
    ])
    await S["ui"].focus_window("title_designer", title_designer={"path": path})
    await S["ui"].frames(12)
    S["path"] = path
    return path, S["ui"]


async def test_scrub_shows_the_pose_and_stop_ends_it(ed: Editor):
    path, ui = await fresh(ed, "scrub")
    p = await panel(ed)
    t = p["timeline"]
    await ui.click(ui.at((t["x"] + 0.25 / t["seconds_per_pixel"], t["ruler_y"] + t["ruler_h"] / 2)))
    p = await panel(ed)
    ed.check(p["previewing"], str(p))
    ed.check(abs(p["time"] - 0.25) < 1.0 / 30 + 1e-3, f"the ruler sets the time: {p['time']}")
    await shot(ed, "timeline-scrub.png")
    await ui.click_item("", "Title Designer")
    ed.check((await panel(ed))["previewing"] is False, "Stop ends the preview")


async def test_dragging_a_key_is_one_undo_step_and_esc_cancels(ed: Editor):
    path, ui = await fresh(ed, "drag")
    p = await panel(ed)
    a = key_xy(p, 0, 0.5)
    spp = p["timeline"]["seconds_per_pixel"]
    pixels = 0.2 / spp
    await ui.drag(ui.at(a), ui.at(a, (pixels, 0)), steps=6)
    await shot(ed, "timeline-dragged.png")
    moved = key_times((await tracks(ed, path))[0])
    ed.check(abs(moved[1] - 0.7) <= 1.0 / 30 + 1e-3, f"the key followed the drag: {moved}")
    ed.check(abs(moved[1] * 30 - round(moved[1] * 30)) < 1e-3, f"snapped to a frame: {moved}")
    await ed.call("undo", scope="project")
    ed.check_eq(key_times((await tracks(ed, path))[0]), [0.0, 0.5], "one undo step restores it")

    # Esc during the drag leaves the document as it was
    p = await panel(ed)
    a = key_xy(p, 0, 0.5)
    await ui.drag(ui.at(a), ui.at(a, (60, 0)), steps=4, release=False)
    await ui.key("Escape")
    await ui.release()
    ed.check_eq(key_times((await tracks(ed, path))[0]), [0.0, 0.5], "Esc reverts the drag")


async def test_box_select_double_click_and_delete(ed: Editor):
    path, ui = await fresh(ed, "box")
    p = await panel(ed)
    a = key_xy(p, 0, 0.4)
    b = key_xy(p, 1, 0.6)
    await ui.drag(ui.at(a, (0, -6)), ui.at(b, (0, 6)), steps=6)
    p = await panel(ed)
    ed.check_eq(p["selected_keys"], 2, "the box takes the 0.5 s key of both rows")

    # a double click on an empty stretch of a row adds a key with the sampled value
    at = key_xy(p, 0, 0.8)
    # adds a key: a second double click would land on it, so a slow first one is waited for
    async def added() -> bool:
        return len(key_times((await tracks(ed, path))[0])) == 3

    ed.check(await ui.double_click(ui.at(at), until=added, effect_frames=60), "the double click adds a key")
    times = key_times((await tracks(ed, path))[0])
    ed.check_eq(len(times), 3, f"a double click adds a key: {times}")

    # Delete removes the selection: click one key, press Delete
    p = await panel(ed)
    await ui.click(ui.at(key_xy(p, 0, times[2])))
    ed.check_eq((await panel(ed))["selected_keys"], 1, "the click selected it")
    await ui.key("Delete")
    await ui.frames(6)
    ed.check_eq(len(key_times((await tracks(ed, path))[0])), 2, "Delete removed the key")


async def test_mute_button_takes_clicks_in_the_track_column(ed: Editor):
    path, ui = await fresh(ed, "mute")
    p = await panel(ed)
    t = p["timeline"]
    await ui.click(ui.at((t["x"] - 300 + 14, t["rows_y"] + t["row_h"] / 2)))
    ed.check((await tracks(ed, path))[0].get("mute") is True, "the row's mute button works")


async def test_record_keys_an_edit_as_one_step(ed: Editor):
    path, ui = await fresh(ed, "record")
    await ed.call("focus_window", window="title_designer", title_designer={"select": "Title", "animation": {"name": "Intro", "time": 0.5}})
    await ui.frames(8)
    await ui.click_item("Record", "Title Designer")
    ed.check((await panel(ed))["record"], "Record is on")
    # the Move tool's drag on the canvas, at the layer's origin
    origin = (await designer(ed))["canvas_origin"]
    # the Designer's keys need its focus, not the panel's
    await ui.focus_window("title_designer", title_designer={})
    await ui.frames(4)
    await ui.key("w")
    await ui.frames(4)
    await shot(ed, "timeline-record.png")
    ed.check((await panel(ed))["record"], f"Record is still on before the drag: {await panel(ed)}")
    await ui.drag(ui.at(origin), ui.at(origin, (40, 0)), steps=6)
    got = await tracks(ed, path)
    layer_tracks = [t for t in got if t.get("layer") and t["field"] == "transform.position"]
    ed.check(layer_tracks, f"Record made a track on the layer: {[(t.get('layer'), t['field']) for t in got]}")
    ed.check_eq(key_times(layer_tracks[0]), [0.0, 0.5], "the rest at 0 and the edit at the playhead")
    layer = next(l for l in json.loads((Path(ed.project) / path).read_text())["layers"] if l["name"] == "Title")
    ed.check_eq(layer.get("transform", {}).get("position", [0, 0]), [0, 0], "the rest value did not change")
    await shot(ed, "timeline-recorded.png")
    undone = await ed.call("undo", scope="project")
    ed.check_in("Record Key", str(undone), "the step is named for the record")
    await ui.click_item("Record", "Title Designer")


async def test_curves_edit_keys(ed: Editor):
    path, ui = await fresh(ed, "curves")
    await ui.click_item("Curves", "Title Designer")
    await ui.frames(10)
    p = await panel(ed)
    ed.check(p["curves"] and "curve_view" in p, str(p)[:300])
    await shot(ed, "timeline-curves.png")
    v = p["curve_view"]
    to_x = lambda t: v["x0"] + (t - v["t0"]) / (v["t1"] - v["t0"]) * (v["x1"] - v["x0"])
    to_y = lambda value: v["y1"] - (value - v["v0"]) / (v["v1"] - v["v0"]) * (v["y1"] - v["y0"])
    a = (to_x(0.5), to_y(10.0))
    await ui.drag(ui.at(a), ui.at(a, (0, 40)), steps=6)
    got = await tracks(ed, path)
    rotation = next(t for t in got if t["field"] == "transform.rotation")
    value = rotation["keys"][1]["value"] if isinstance(rotation["keys"][1], dict) else rotation["keys"][1][1]
    ed.check(value < 9.0, f"the drag lowered the key: {rotation['keys']}")
    await ed.call("undo", scope="project")
    rotation = next(t for t in await tracks(ed, path) if t["field"] == "transform.rotation")
    value = rotation["keys"][1]["value"] if isinstance(rotation["keys"][1], dict) else rotation["keys"][1][1]
    ed.check(abs(value - 10.0) < 1e-3, f"one undo step: {rotation['keys']}")
    await ui.click_item("Curves", "Title Designer")


async def test_preset_hover_previews_without_a_step(ed: Editor):
    path, ui = await fresh(ed, "hover")
    before = await ed.call("get_title", path=path, animation="Intro")
    await ui.click_item("Add Preset", "Title Designer")
    await ui.frames(6)
    for label in ("emphasis", "Shake"):
        item = await ui.find(label, "Title Designer")
        ed.check(item, f"{label} is drawn")
        await ui.move(ui.centre(item["rect"]))
    await ui.frames(10)
    # get_title reads the state without taking the focus (focus closes the menu)
    designer = (await ed.call("get_title", path=path))["designer"]
    ed.check(designer["preview_active"], f"hovering a preset previews it: {designer}")
    # the whole editor: a shot of the window would take the focus and close the menu
    SHOTS.mkdir(parents=True, exist_ok=True)
    (SHOTS / "timeline-hover.png").write_bytes(await ed.screenshot("editor", max_width=0))
    await ui.key("Escape")
    await ui.frames(4)
    await ui.key("Escape")
    await ui.frames(6)
    ed.check((await panel(ed))["preview_active"] is False, "closing the menu ends the preview")
    after = await ed.call("get_title", path=path, animation="Intro")
    ed.check_eq(after["animation"], before["animation"], "a hover adds no step")


async def test_the_inspector_previews_and_warns(ed: Editor):
    """R49: Preview runs the default animation in Edit mode and Stop restores it; marker sounds
    without an Audio Source say so."""
    path, ui = await fresh(ed, "inspector")
    await ed.call("edit_title", path=path, bake="never", ops=[{"op": "set_marker", "animation": "Intro", "name": "ding", "time": 0.1, "sound": {"path": "assets/ding.wav", "guid": ""}}])
    await ed.call("export_title", path=path)
    made = await ed.call("create_scene", name="Hud", type="UI", path="scenes/Hud")
    scene = made["scene"]["id"]
    await ed.call("create_ui", scene=scene, root={"type": "image", "name": "Logo", "layout": {"anchor": "center", "size": [256, 128]}})
    await ed.call("add_component", scene=scene, entity="Logo", component="titleart")
    await ed.call("set_properties", scene=scene, entity="Logo", values={"titleart": {"title": path}})
    await ed.call("select_entities", scene=scene, entities=["Logo"])
    await ed.call("focus_window", window="inspector")
    await ui.reveal("Add Audio Source", "Inspector")
    (SHOTS / "inspector-animation.png").write_bytes(await ed.screenshot("editor", max_width=0))
    await ui.click_revealed("Preview", "Inspector")
    await ui.reveal("Stop Preview", "Inspector")
    first = await ed.call("get_title", entity="Logo", scene=scene)
    # The looping preview can return to the same pose after a fixed frame count.
    for frames in (2, 4) * 5:
        await ui.frames(frames)
        second = await ed.call("get_title", entity="Logo", scene=scene)
        if second["animation_time"] != first["animation_time"]:
            break
    (SHOTS / "inspector-preview.png").write_bytes(await ed.screenshot("editor", max_width=0))
    ed.check(first["animation_time"] != second["animation_time"], f"the clock runs in Edit mode: {first.get('animation')} {first['animation_time']} {second['animation_time']}; items: {(await ed.call('find_ui_item', label='Stop Preview', window='Inspector')).get('items', [])[:1]}")
    await ui.click_revealed("Stop Preview", "Inspector")
    await ui.frames(6)
    stopped = await ed.call("get_title", entity="Logo", scene=scene)
    ed.check(stopped.get("animation") is None, f"Stop restores the title: {stopped.get('animation')}")
