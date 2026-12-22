"""The Inspector's animation clip sections (animation clips spec 4.2, 9.R30; editor/window/InspectorWindowClips.cpp),
driven like a human with xdotool in the harness's Xvfb on a scratch copy of tools/fixtures/pose-animation:

- an Animation Player on the animated hero with an .anim clip (one misspelled path, one event), the `#Walk`
  sub-clip with wrap loop and a clip deleted from disk: the section draws, + Add Clip is one scene undo step,
  the row menu's Remove is one step too;
- its Layers table: Mesh Space Rotation under Mask, disabled on the base layer, a click one scene undo step;
- the Model section: Use Animation Player (T2d's hook) turns the entity animations off;
- the live states while playing;
- the .anim asset section after a Project window click: the Length Auto checkbox writes the file (project undo);
  a programmatic selection change and a click on a GameObject in the Scene view show the selection again (R30);
- a model's clips as an asset (the Animation tab of its Import Settings, S53 R16); the AnimationComponent's
  Convert to Clip button.

Widgets are found through the UI probe (Editor(ui_probe=True), editor/util/UIProbe.h). The Project window's
tree and listing are clicked at the rects editor_status reports (ui.project_window).
Set $JASPER_SHOTS_DIR to capture screenshots.
"""

from __future__ import annotations

import json
import os
import shutil
from pathlib import Path

import ui_input
from harness import Editor, REPO

EDITOR = {"project": REPO / "tools" / "fixtures" / "pose-animation", "xvfb": "harness", "ui_probe": True}
CI = True
TIMEOUT = 900

GUID = "0a1b2c3d4e5f60718293a4b5c6d7e8f9"
HIPS = "Hero/mixamorig:Hips"
SPINE = HIPS + "/mixamorig:Spine"
WAVE = {
    "format": "jasperengine.anim", "version": 1, "guid": GUID, "frame_rate": 30, "wrap": "loop",
    "tracks": [
        {"path": HIPS, "channel": "rotation", "keys": [[0, [0, 0, 0, 1]], [0.5, {"euler": [0, 30, 0]}], [1, [0, 0, 0, 1]]]},
        {"path": SPINE, "channel": "rotation", "keys": [[0, [0, 0, 0, 1]], [1, {"euler": [10, 0, 0]}]]},
        {"path": HIPS + "/mixamorig:Spne", "channel": "position", "keys": [[0, [0, 0, 0]], [1, [0, 0.1, 0]]]},
    ],
    "events": [{"time": 0.5, "function": "onWave", "args": ["left", 1]}],
    "preview": {"model": "models/hero_animated.gltf"},
}


def center(rect):
    return (rect[0] + rect[2]) / 2.0, (rect[1] + rect[3]) / 2.0


async def project_window(ed: Editor) -> dict:
    return (await ed.call("editor_status"))["ui"]["project_window"]


async def inspect_asset(ed: Editor, ui: ui_input.Ui, folder: str, name: str) -> None:
    """Shows `folder` from the Project window's tree and clicks `name` in its listing, at the rects
    editor_status reports (ui.project_window, window pixels [x, y, w, h]): the tree's rows move with
    what the window shows above them (S25's Favorites), so no fixed positions"""
    await ui.focus_window("project")

    def node(state, path):
        return next((n for n in state["tree"] if n["path"] == path), None)

    def entry(state):
        return next((e["rect"] for e in state["entries"] if e["name"] == name), None)

    state = await project_window(ed)
    for _ in range(40):
        if state["drawn"] and node(state, "assets"):
            break
        await ui.frames()
        state = await project_window(ed)
    parts = folder.split("/")
    for depth in range(1, len(parts)):
        parent = node(state, "/".join(parts[:depth]))
        ed.check(parent, f"{'/'.join(parts[:depth])} in the tree: {[n['path'] for n in state['tree']]}")
        if not node(state, "/".join(parts[:depth + 1])):
            await ui.click(ui.at(parent["arrow"]))
            state = await project_window(ed)
    if state["directory"] != folder:
        target = node(state, folder)
        ed.check(target, f"{folder} in the tree: {[n['path'] for n in state['tree']]}")
        await ui.click(ui.centre(target["rect"]))
    for _ in range(40):
        state = await project_window(ed)
        if state["directory"] == folder and entry(state):
            break
        await ui.frames(2)
    else:
        ed.fail(f"{name} missing from {state['directory']}: {[e['name'] for e in state['entries']]}")
    await ui.click(ui.centre(entry(state)))
    await ui.wait_probe("asset.header")


async def shot(ed: Editor, name: str):
    if not os.environ.get("JASPER_SHOTS_DIR"):
        return
    shots = Path(os.environ["JASPER_SHOTS_DIR"])
    shots.mkdir(parents=True, exist_ok=True)
    await ed.call("wait", frames=4)
    await ed.screenshot("editor", path=str(shots / f"{name}.png"), max_width=1600)


async def player(ed: Editor) -> dict:
    got = await ed.call("get_entity", entity="Animated", components=["animationplayer"])
    comps = got.get("components", {})
    return comps.get("animationplayer", comps)


async def test_player_section(ed: Editor):
    if not shutil.which("xdotool") or not getattr(ed, "_xvfb", None) or not ed._xvfb.display:
        ed.fail("the Inspector's real-input tests need xdotool and the harness Xvfb")
    anim = ed.project / "assets" / "anim"
    anim.mkdir(parents=True, exist_ok=True)
    (anim / "hero_wave.anim").write_text(json.dumps(WAVE, indent=2) + "\n")
    gone = dict(WAVE, guid="ffeeddccbbaa99887766554433221100", tracks=WAVE["tracks"][:1], events=[])
    (anim / "gone.anim").write_text(json.dumps(gone, indent=2) + "\n")
    await ed.call("sync_files")

    await ed.call("set_model", path="assets/models/hero_animated.gltf", create={"name": "Animated", "position": [2, 0, 0]})
    await ed.call("add_component", entity="Animated", component="animationplayer", values={"animationplayer": {
        "clips": [{"clip": "assets/anim/hero_wave.anim", "name": "Wave"},
                  {"clip": "assets/models/hero_animated.gltf#Walk", "wrap": "loop"},
                  {"clip": "assets/anim/gone.anim"}],
        "defaultClip": "Walk"}})
    got = await player(ed)
    ed.check_eq(len(got["clips"]), 3, "the assigned entries are listed")
    # the third clip's file goes away: the entry keeps its reference (R8)
    (anim / "gone.anim").unlink()
    await ed.call("sync_files")
    await ed.call("select_entities", entities=["Animated"])
    ui = ui_input.for_editor(ed)
    await ui.focus_window("inspector")
    await ui.wait_probe("player.addClip")
    await shot(ed, "01-player-section")
    # the Bindings foldout opens by itself the first time it has problems
    await ui.wait_probe("player.bindings")
    await shot(ed, "02-player-bindings")
    rect = await ui.wait_probe("player.addClip")
    await shot(ed, "02b-player-clips")
    # an Add Clip click is one scene undo step
    before = await player(ed)
    await ui.click(ui.at(center(rect)))
    after = await player(ed)
    ed.check_eq(len(after["clips"]), len(before["clips"]) + 1, "Add Clip appends an entry")
    await ed.call("undo")
    undone = await player(ed)
    ed.check_eq(len(undone["clips"]), len(before["clips"]), "undo removes it")

    # the row menu (right click on the clip field): Remove is one step
    await ui.frames()
    rect = await ui.wait_probe("player.clip.2")
    await ui.click(ui.at(center(rect)), button="3")
    item = await ui.wait_probe("player.clipMenu.remove")
    await shot(ed, "02c-player-row-menu")
    await ui.click(ui.at(center(item)))
    removed = await player(ed)
    ed.check_eq(len(removed["clips"]), len(before["clips"]) - 1, "Remove drops the entry")
    await ed.call("undo")
    back = await player(ed)
    ed.check_eq(len(back["clips"]), len(before["clips"]), "undo brings it back")


async def test_player_layers_mesh_space_rotation(ed: Editor):
    """mesh-space-rotation spec R32: the Layers table's Mesh Space Rotation checkbox sits directly under Mask, is
    disabled on the base layer, and a click on an Override layer's is one scene undo step"""
    ui = ui_input.for_editor(ed)
    await ed.call("edit_avatar_mask", path="assets/anim/upper.mask", create=True, default=0,
                  paths={SPINE: {"weight": 1, "children": True}})
    await ed.call("set_properties", entity="Animated", values={"animationplayer": {
        "layers": [{"name": "Base Layer"}, {"name": "Upper Body", "mask": "assets/anim/upper.mask"}]}})
    await ui.frames()
    header = await ui.wait_probe("player.layers")
    # open already when Mask is drawn at all: a Mask clipped at the panel's edge is no reason to click
    # the header (that would close it)
    if not ui_input.probe_drawn(ed, "player.layer.1.mask"):
        await ui.click(ui.at(center(header)))
    # The second row may scroll the first one. Compare their rectangles from the same frame.
    await ui.wait_probe("player.layer.1.mask")
    await ui.wait_probe("player.layer.1.meshSpaceRotation")
    items = ed.ui_items()
    mask, box = items.get("player.layer.1.mask"), items.get("player.layer.1.meshSpaceRotation")
    ed.check(mask and box, f"the checkbox is drawn with Mask: {sorted(items)}")
    ed.check(mask[3] <= box[1] < mask[3] + 0.8 * (mask[3] - mask[1]) + 12, f"the checkbox is the row under Mask: mask {mask}, box {box}")
    await ui.click(ui.at(center(box)))
    layers = (await player(ed))["layers"]
    ed.check_eq([l.get("meshSpaceRotation", False) for l in layers], [False, True], f"a click turns it on: {layers}")
    await ui.wait_probe("player.layer.1.meshSpaceBoundary")
    await shot(ed, "02d-player-layers-mesh-space")
    # the base layer's is disabled: a click changes nothing
    base = await ui.wait_probe("player.layer.0.meshSpaceRotation")
    await ui.click(ui.at(center(base)))
    layers = (await player(ed))["layers"]
    ed.check_eq([l.get("meshSpaceRotation", False) for l in layers], [False, True], f"the base layer's stays off: {layers}")
    await ed.call("undo")
    layers = (await player(ed))["layers"]
    ed.check_eq([l.get("meshSpaceRotation", False) for l in layers], [False, False], f"one undo step turns it off: {layers}")
    await ed.call("undo")
    ed.check_eq(len((await player(ed))["layers"]), 1, "the layers go with the next undo")


async def test_use_animation_player(ed: Editor):
    """Model Clips appears only when Use Animation Player replaces the entity rows."""
    ui = ui_input.for_editor(ed)
    await ui.frames()
    rect = await ui.wait_probe("model.usePlayer")
    ed.check(not ui_input.probe_drawn(ed, "model.clips"), "no Model Clips table while the entity rows show every clip")
    await shot(ed, "03-model-section")
    await ui.click(ui.at(center(rect)))
    got = await ed.call("get_entity", entity="Animated", components=["model"])
    found = []

    def walk(v):
        if isinstance(v, dict):
            for k, x in v.items():
                if k == "animationEntities":
                    found.append(x)
                walk(x)
        elif isinstance(v, list):
            for x in v:
                walk(x)
    walk(got)
    ed.check(found and found[0] is False, f"animationEntities off: {json.dumps(got)[:600]}")
    await ui.wait_probe("model.clips")
    await shot(ed, "03b-model-after-use-player")
    await ed.call("undo")
    await ui.wait_probe("model.usePlayer")


async def test_live_states(ed: Editor):
    ui = ui_input.for_editor(ed)
    await ed.call("play", action="start")
    try:
        await ed.call("select_entities", entities=["Animated"])
        await ui.frames()
        await ui.wait_probe("player.states")
        await shot(ed, "04-player-play-states")
    finally:
        await ed.call("play", action="stop")


async def test_asset_section(ed: Editor):
    ui = ui_input.for_editor(ed)
    await inspect_asset(ed, ui, "assets/anim", "hero_wave.anim")
    await shot(ed, "06-clip-asset")
    ed.check("asset.header" in ed.ui_items(), f"asset section drawn: {sorted(ed.ui_items())}")
    # an edit in the asset section is a project step through the document
    clip = ed.project / "assets" / "anim" / "hero_wave.anim"
    ed.check('"length"' not in clip.read_text(), "auto length at first")
    rect = await ui.wait_probe("clipAsset.lengthAuto")
    await ui.click(ui.at(center(rect)))
    await ui.frames()
    ed.check('"length": 1' in clip.read_text(), f"explicit length written: {clip.read_text()[:300]}")
    await shot(ed, "06b-clip-asset-length")
    await ed.call("undo", scope="project")
    await ui.frames()
    ed.check('"length"' not in clip.read_text(), "project undo restores the auto length")
    # a programmatic selection change shows the selection again (R30)
    await ed.call("select_entities", entities=["Hero"])
    await ui.frames()
    ed.check(not ui_input.probe_drawn(ed, "asset.header"), "the selection is shown again")
    await shot(ed, "07-selection-again")


async def test_scene_click_shows_the_selection(ed: Editor):
    """R30: clicking the GameObject that is already selected (no selection change) in the Scene view makes it
    the inspected object again"""
    ui = ui_input.for_editor(ed)
    await inspect_asset(ed, ui, "assets/anim", "hero_wave.anim")
    ed.check("asset.header" in ed.ui_items(), f"the clip asset is inspected: {sorted(ed.ui_items())}")
    selected = (await ed.call("get_selection"))["entities"]
    ed.check_eq([e["name"] for e in selected], ["Hero"], "Hero was already selected")
    await ed.call("frame_entity", entity="Hero")
    await ui.focus_window("scene")
    view = await ui.wait_probe("scene.view")
    # Hero's chest, above the view's centre: framed from the front, the selected Hero's Move gizmo
    # stands on its feet and its Y handle runs through the centre, where a click grabs the handle
    await ui.click(ui.at(((view[0] + view[2]) / 2.0, view[1] + (view[3] - view[1]) * 0.35)))
    await ui.frames()
    after = (await ed.call("get_selection"))["entities"]
    ed.check_eq([e["id"] for e in after], [e["id"] for e in selected], "the click kept Hero selected")
    ed.check(not ui_input.probe_drawn(ed, "asset.header"), f"a Scene view click shows the selection (was {selected})")
    await shot(ed, "07b-scene-click")


async def test_animation_component_buttons(ed: Editor):
    ui = ui_input.for_editor(ed)
    found = await ed.call("find_entities", name="Walk")
    ed.check("Walk" in json.dumps(found), f"Walk animation: {json.dumps(found)[:400]}")
    await ed.call("select_entities", entities=["Walk"])
    await ui.focus_window("inspector")
    await ui.wait_probe("animation.convert")
    await shot(ed, "09-animation-component")


async def test_pose_animator_bake_menu(ed: Editor):
    """The Pose Animator section's Bake offers what the Pose window's does: Bake to Animation Clip (a shared
    .anim next to the pose animation, listed in the Model's Animation Player) and Bake into Scene (an entity
    Animation); each one scene undo step."""
    ui = ui_input.for_editor(ed)
    walk = "assets/anim/inspector_walk.poseanim"
    await ed.call("edit_pose_animation", path=walk, create={"preview_model": "assets/models/hero_tpose.gltf"}, ops=[
        {"op": "add_pose", "name": "Up", "hold": 0.1, "angles": {"left_upper_arm.raise": 60}},
        {"op": "add_pose", "name": "Down", "hold": 0.1, "angles": {"left_upper_arm.raise": 10}}])
    await ed.call("add_component", entity="Hero", component="poseanimator", values={"poseanimator": {"animation": walk}})
    await ed.call("select_entities", entities=["Hero"])

    async def bake_menu(item: str):
        # Undo removes the Animation Player above Bake. Get the inspector's new layout
        # before reading the button, which was also visible at its old position.
        await ui.focus_window("inspector")
        rect = await ui.wait_probe("poseanimator.bake")
        await ui.click(ui.at(center(rect)))
        entry = await ui.wait_probe(item)
        await shot(ed, "10-pose-bake-menu")
        await ui.click(ui.at(center(entry)))

    await bake_menu("poseanimator.bakeMenu.clip")
    clip = ed.project / "assets/anim/inspector_walk.anim"
    ed.check(clip.is_file(), "Bake to Animation Clip writes the .anim next to the pose animation")
    got = json.dumps(await ed.call("get_entity", entity="Hero", components=["animationplayer"]))
    ed.check("inspector_walk.anim" in got, f"listed in the Hero's Animation Player: {got[:600]}")
    await ed.call("undo", scope="scene")
    ed.check(not clip.is_file(), "one scene undo step (the file it wrote goes with it)")

    await bake_menu("poseanimator.bakeMenu.scene")
    found = json.dumps(await ed.call("find_entities", name="inspector_walk"))
    ed.check("inspector_walk" in found, f"Bake into Scene makes the entity Animation: {found[:400]}")
    await ed.call("undo", scope="scene")
    ed.check("inspector_walk" not in json.dumps(await ed.call("find_entities", name="inspector_walk")), "one scene undo step")
    await ed.call("remove_component", entity="Hero", component="poseanimator")
