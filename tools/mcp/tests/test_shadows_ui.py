"""3D shadows in the Inspector (spec S10 AC17), scripted with real mouse input (xdotool in the
harness's Xvfb, 1600x900, default layout) and checked through MCP: the shadow rows of the AC's list
(Shadow Type, Resolution, Bias, Normal Bias, Shadow Distance, Cascade Count, the split bar's drag,
Static Shadow Caster) each edit the light or mesh as one named undo step, and undo puts the value
back.

The rows' positions are window coordinates measured in the default layout; every action is
verified through MCP, and the screenshots of each step go to build/test-output/shadows-ui, so a
layout change fails with the pictures to look at."""

from __future__ import annotations

import asyncio
import os
import shutil
import subprocess

import harness
import pngdiff
from harness import Editor, skip
import ui_input

CI = True
EDITOR = {"xvfb": "harness", "create": True, "name": "Shadows UI", "ui_probe": True}
TIMEOUT = 900

SHOT_DIR = harness.REPO / "build" / "test-output" / "shadows-ui"


class Ui(ui_input.Ui):
    """The shared frame-paced input (tools/mcp/ui_input.py) aimed where find_ui_item says a widget
    is drawn now (by its ImGui label); points here are in window coordinates."""

    async def at(self, label: str, index: int = 0, window: str = "Inspector") -> tuple[int, int]:
        """the centre of the widget drawn with this label (window coordinates), as drawn now; a
        widget drawn below its window's visible area is scrolled into view with the wheel"""
        for _ in range(30):
            drawn = (await self.ed.call("find_ui_item", label=label, window=window))["items"]
            items = [item for item in drawn if item["visible"]]
            if len(items) > index:
                rect = items[index]["rect"]
                return (int(rect["x"] + rect["width"] / 2), int(rect["y"] + rect["height"] / 2))
            if drawn:
                area = drawn[0]["window_rect"]
                await self.wheel(self.centre(area), 1)
            else:
                await self.frames(5)
        raise harness.TestFailure(f"find_ui_item: no visible {label!r} in {window!r}")

    def screen(self, point: tuple[int, int]) -> tuple[int, int]:
        return (self.origin[0] + point[0], self.origin[1] + point[1])

    async def move(self, point: tuple[int, int], frames: int = ui_input.SETTLE_FRAMES):
        """to a point in window coordinates"""
        await super().move(self.screen(point), frames)

    async def click(self, point: tuple[int, int] | None = None, button: str = "1"):
        """at a point in window coordinates"""
        await super().click(self.screen(point) if point is not None else None, button)


async def editor_shot(ed: Editor, name: str):
    await ed.screenshot("editor", SHOT_DIR / f"{name}.png", max_width=1600)


# The ImGui labels of the light's Shadows rows (editor/window/InspectorShadows.cpp, the float rows
# InspectorWindow::propertyRow's), found where they are drawn: rows other sections add above them
# (the merge of upstream's lighting work did) move them
SHADOW_TYPE = "##shadow_type"
RESOLUTION = "##shadow_resolution"
BIAS = "##input_float_shadowBias"
NORMAL_BIAS = "##input_float_shadowNormalBias"
SHADOW_DISTANCE = "##input_float_shadowDistance"
CASCADE_COUNT = "##shadow_cascades"
SPLIT_HANDLE = "##split_handle"
# a mesh's Static Shadow Caster checkbox
STATIC_SHADOW_CASTER = "##checkbox_staticShadowCaster"

S: dict = {}


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        S["ui"].xdo("mouseup", "1")
        S["ui"].xdo("key", "Escape")
        return S
    if not shutil.which("xdotool") or not ed._xvfb or not ed._xvfb.display:
        skip("needs xdotool and the harness's Xvfb")
    S.clear()
    S["ed"] = ed
    S["ui"] = Ui(ed)
    return S


async def light_value(ed: Editor, sid: int, entity: int, prop: str):
    got = await ed.call("get_entity", scene=sid, entity=entity, components=["light"])
    return harness.find_key(got, prop)


async def undo_label(ed: Editor) -> str:
    return (await ed.call("editor_status"))["undo"]["undo_label"]


async def edit_and_undo(ed: Editor, sid: int, name: str, read, act, changed):
    """act() edits through the Inspector; the value read() changes (changed(before, after)), one
    undo step names it, and undo puts the value back."""
    ui = S["ui"]
    before = await read()
    await act()
    await ed.call("wait", frames=4)
    await editor_shot(ed, f"{name}_edited")
    after = await read()
    ed.check(changed(before, after), f"{name}: the Inspector edited it ({before} -> {after})")
    label = await undo_label(ed)
    ed.check(label and label != "(none)", f"{name}: a named undo step ({label!r})")
    await ui.key("Escape")
    await ed.call("undo")
    await ed.call("wait", frames=2)
    reverted = await read()
    ed.check(reverted == before, f"{name}: undo reverts it ({after} -> {reverted}, was {before})")
    print(f"     [ui] {name}: {before} -> {after} (\"{label}\"), undone")


async def type_into(ui: Ui, label: str, text: str):
    """a drag field's text input (double click), its text replaced"""
    await ui.move(await ui.at(label))
    ui.ed.check(await ui.double_click(until=lambda: ui_input.text_input_active(ui.ed)), f"{label}: the double click opens its text input")
    await ui.key("ctrl+a")
    await ui.type(text)
    await ui.key("Return")


async def pick(ed: Editor, ui: Ui, label: str, item: str, name: str):
    """opens the combo and clicks the item with this text in its popup (above or below the combo,
    wherever ImGui opens it)"""
    await ui.click(await ui.at(label))
    await ed.call("wait", frames=3)
    await editor_shot(ed, f"{name}_popup")
    await ui.click(await ui.at(item, window="##Combo"))


async def _click_label(ui: Ui, label: str):
    await ui.click(await ui.at(label))


async def test_inspector_shadow_rows_undo(ed: Editor):
    """AC17: each shadow row of the Inspector edits as one named undo step that undo reverts."""
    s = await setup(ed)
    ui = s["ui"]
    made = await ed.call("create_scene", name="InspectorUndo", type="3D", path="scenes/InspectorUndo")
    sid = made["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    found = await ed.call("find_entities", scene=sid, component="light")
    sun = harness.entity_id_of(harness.find_entities(found)[0])
    cube = (await ed.call("create_entity", scene=sid, type="cube", name="Crate", select=False))["entity_id"]
    await ed.call("select_entities", scene=sid, entities=[sun])
    await ui.focus_window("inspector")
    await ed.call("wait", frames=4)
    await editor_shot(ed, "light")

    def read(prop):
        return lambda: light_value(ed, sid, sun, prop)

    def differs(a, b):
        return a != b

    # Shadow Type: Hard Shadows (shadows and softShadows together, one step)
    await edit_and_undo(ed, sid, "shadow_type", read("softShadows"),
                        lambda: pick(ed, ui, SHADOW_TYPE, "Hard Shadows", "shadow_type"), differs)
    # Resolution: 512 (the combo's third entry after Use Quality Settings and 256)
    await edit_and_undo(ed, sid, "resolution", read("mapResolution"),
                        lambda: pick(ed, ui, RESOLUTION, "512", "resolution"), differs)
    await edit_and_undo(ed, sid, "bias", read("shadowBias"), lambda: type_into(ui, BIAS, "2.5"), differs)
    await edit_and_undo(ed, sid, "normal_bias", read("shadowNormalBias"), lambda: type_into(ui, NORMAL_BIAS, "0.25"), differs)
    await edit_and_undo(ed, sid, "shadow_distance", read("shadowDistance"), lambda: type_into(ui, SHADOW_DISTANCE, "42"), differs)
    # Cascade Count: 2 (after Use Quality Settings and 1)
    await edit_and_undo(ed, sid, "cascade_count", read("numShadowCascades"),
                        lambda: pick(ed, ui, CASCADE_COUNT, "2", "cascade_count"), differs)

    # the cascade split bar (manual splits, 4 cascades)
    await ed.call("set_properties", scene=sid, entity=sun, values={"light": {"cascadeSplitMode": "manual", "numShadowCascades": 4}})
    await ed.call("wait", frames=4)
    await editor_shot(ed, "split_bar")
    # a handle of the bar (the first find_ui_item reports visible), dragged right: one step
    handle = await ui.at(SPLIT_HANDLE)
    y = handle[1]

    async def drag():
        start = ui.screen(handle)
        await ui.drag(start, (start[0] + 16, ui.screen((0, y))[1]), steps=8)
    await edit_and_undo(ed, sid, "split_bar", read("cascadeSplits"), drag, differs)

    # the mesh's Static Shadow Caster
    await ed.call("select_entities", scene=sid, entities=[cube])
    await ed.call("wait", frames=4)
    await editor_shot(ed, "mesh")

    async def static_flag():
        got = await ed.call("get_entity", scene=sid, entity=cube, components=["mesh"])
        return harness.find_key(got, "staticShadowCaster")
    await edit_and_undo(ed, sid, "static_shadow_caster", static_flag, lambda: _click_label(ui, STATIC_SHADOW_CASTER), differs)


async def test_baked_texture_ao_from_lighting_window(ed: Editor):
    """Preview the contacts of a four-vertex plane and assign the map in one undoable step."""
    sid = (await ed.call("create_scene", name="TextureAO", type="3D", path="scenes/TextureAO"))["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    floor = (await ed.call("create_entity", scene=sid, type="plane", name="AOReceiver"))["entity_id"]
    block = (await ed.call("create_entity", scene=sid, type="cube", name="AOBlocker",
                           position=[0, 0.3, 0], scale=[3, 0.4, 3]))["entity_id"]
    await ed.call("set_properties", scene=sid, entity=block, values={"mesh": {"contributeBakedLighting": True, "castShadows": True}})
    await ed.call("select_entities", scene=sid, entities=[floor])
    await ed.call("run_command", id="lighting.bakedAO")
    ui = ui_input.for_editor(ed)
    # This harness uses a flat project. Its assets root is the project itself.
    path = ed.project / "textures/AOReceiver_AO.png"

    async def binding():
        key = "submeshes[0].material"
        got = await ed.call("get_entity", scene=sid, entity=floor, components=["mesh"], properties=[key], detail="values")
        texture = got["components"]["mesh"][key].get("occlusionTexture")
        return texture["path"] if isinstance(texture, dict) else texture

    async def choose(label, item):
        await ui.click_revealed(label, "Lighting")
        await ui.click_item(item, "##Combo")

    await ui.click_item("AO Texture", "Lighting")
    await choose("##vp_ao_size", "64")
    await ui.click_item("Preview AO", "Lighting")
    await ui.wait_probe("lighting.ao.preview")
    await choose("##vp_ao_scope", "Scene")
    ed.check(not await ui.find("Apply Texture", "Lighting", frames=2), "a scope change invalidates the first preview")
    await ui.click_item("Preview AO", "Lighting")
    await ui.wait_probe("lighting.ao.preview")
    ed.check(not path.exists() and not await binding(), "preview neither exports nor assigns a map")
    await editor_shot(ed, "texture_ao_preview")
    await ui.click_revealed("Apply Texture", "Lighting")
    for _ in range(120):
        if await binding():
            break
        await ui.frames(2)
    ed.check_eq(await binding(), path.relative_to(ed.project).as_posix(), "the local Lit material uses the new texture")
    image = pngdiff.decode(path.read_bytes())
    ed.check_eq(image[:2], (64, 64), "the chosen resolution")
    ed.check(not pngdiff.flat(image), "per-texel AO finds contacts between the exposed corner vertices")
    await ed.call("undo", scene=sid)
    ed.check(not await binding() and path.is_file(), "undo restores the material and keeps the exported PNG")
    await ed.call("redo", scene=sid)
    ed.check_eq(await binding(), path.relative_to(ed.project).as_posix(), "redo restores the assignment")
    # Export another copy with the slot occupied. Keep the assigned asset intact.
    await ui.click_revealed("Preview AO", "Lighting")
    await ui.wait_probe("lighting.ao.preview")
    await ui.click_revealed("Assign to Material", "Lighting")
    await ui.click_revealed("Export PNG", "Lighting")
    copy = path.with_name("AOReceiver_AO_2.png")
    for _ in range(120):
        if copy.is_file():
            break
        await ui.frames(2)
    ed.check(copy.is_file() and copy.read_bytes() == path.read_bytes(), "export uses a free name for the same deterministic bake")
    ed.check_eq(await binding(), path.relative_to(ed.project).as_posix(), "export leaves the original material binding alone")
    await choose("##vp_ao_scope", "Object")
    await ui.click_revealed("Vertex Colors", "Lighting")


async def test_baked_ao_from_lighting_window(ed: Editor):
    """Set up a fresh mesh beside a mapped one and bake both masks together, then undo both steps."""
    sid = (await ed.call("create_scene", name="LightingAO", type="3D", path="scenes/LightingAO"))["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    await ed.call("select_entities", scene=sid, entities=[])
    await ed.call("set_scene_settings", scene=sid, settings={"ssao_enabled": True, "ssao_radius": 1.27})
    settings = await ed.call("get_scene_settings", scene=sid)
    ui = ui_input.for_editor(ed)
    await ui.click_revealed("Baked Ambient Occlusion...", "Inspector")
    ed.check(await ui.find("Baked Ambient Occlusion", "Lighting"), "scene AO links to Lighting")
    ed.check(not await ui.find("Bake AO", "Lighting", frames=2), "nothing to bake without a mesh")
    cube = (await ed.call("create_entity", scene=sid, type="cube", name="Receiver"))["entity_id"]
    other = (await ed.call("create_entity", scene=sid, type="cube", name="Mapped"))["entity_id"]
    prefix = "submeshes[0].material.pbr.vertexColor."
    await ed.call("set_properties", scene=sid, entity=other, values={"mesh": {prefix + "use": "masks", prefix + "b": "occlusion"}})
    await ed.call("edit_mesh_colors", scene=sid, entity=other,
                  ops=[{"op": "fill", "target": {"kind": "all"}, "channels": "rgba", "value": "#FF000000"}])
    await ed.call("select_entities", scene=sid, entities=[cube, other])

    async def target():
        return (await ed.call("get_entity", scene=sid, entity=cube))["vertex_colors"][0]

    before = await target()
    await ui.click_item("Baked Ambient Occlusion", "Lighting")
    ed.check(not await ui.find("Use A for Occlusion", "Lighting", frames=2), "collapsed")
    await ed.call("run_command", id="lighting.bakedAO")
    await ui.click_item("Use A for Occlusion", "Lighting")
    mapped = await target()
    ed.check_eq(mapped.get("occlusion_channels"), "a", "the setup button maps alpha to Lit occlusion")
    ed.check(not mapped["painted"], "choosing a channel does not paint it")
    await ui.click_item("Bake AO", "Lighting")
    for _ in range(120):
        if (await target())["painted"]:
            break
        await ui.frames(2)
    ed.check((await target())["painted"], "the bake completed")
    ed.check("Bake AO" in await undo_label(ed), "a named step for the bake")
    stats = (await ed.call("sample_mesh_colors", scene=sid, entity=other))["targets"][0]["stats"]
    ed.check_eq(stats["min"], [1, 0, 1, 0], "the second mesh gets AO in B and keeps its alpha")
    # Check the two edit steps before changing selection, which has its own undo history.
    await ed.call("undo", scene=sid)
    ed.check_eq(await target(), mapped, "one undo restores the mesh")
    stats = (await ed.call("sample_mesh_colors", scene=sid, entity=other))["targets"][0]["stats"]
    ed.check_eq(stats["max"], [1, 0, 0, 0], "the same undo restores the other mesh")
    await ed.call("undo", scene=sid)
    ed.check_eq(await target(), before, "the second undo restores the material")
    await ed.call("redo", scene=sid)
    await ed.call("redo", scene=sid)
    ed.check((await target())["painted"], "redo restores the bake")
    await ed.call("select_entities", scene=sid, entities=[cube])
    await ui.click_item("Show Mask", "Lighting")
    display = (await ed.call("set_scene_camera", scene=sid))["display"]
    ed.check_eq(display["draw_mode"], "vertex_color", "show the stored values")
    ed.check_eq(display["vertex_color_channel"], "a", "preview the baked mask")
    await ed.call("select_entities", scene=sid, entities=[])
    await ui.click_item("Show Shaded", "Lighting")
    display = (await ed.call("set_scene_camera", scene=sid))["display"]
    ed.check_eq(display["draw_mode"], "shaded", "return to the lit scene")
    ed.check_eq(await ed.call("get_scene_settings", scene=sid), settings, "baked AO leaves SSAO and scene settings alone")


async def test_baked_ao_keeps_the_mask_in_vertex_paint(ed: Editor):
    """Opening the advanced generator from Lighting must not silently switch to the RGB brush."""
    sid = (await ed.call("create_scene", name="MaskAO", type="3D", path="scenes/MaskAO"))["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    cube = (await ed.call("create_entity", scene=sid, type="cube", name="Receiver"))["entity_id"]
    prefix = "submeshes[0].material.pbr.vertexColor."
    await ed.call("set_properties", scene=sid, entity=cube, values={"mesh": {prefix + "use": "masks", prefix + "a": "occlusion"}})
    await ed.call("edit_mesh_colors", scene=sid, entity=cube,
                  ops=[{"op": "fill", "target": {"kind": "all"}, "channels": "rgba", "value": "#FF000000"}])
    await ed.call("select_entities", scene=sid, entities=[cube])
    ui = ui_input.for_editor(ed)
    await ui.click_revealed("Baked Ambient Occlusion...", "Inspector")
    await ui.click_item("Vertex Paint...", "Lighting")
    await ui.click_item("Apply", "Vertex Paint: Ambient Occlusion")
    for _ in range(120):
        if "Bake AO" in await undo_label(ed):
            break
        await ui.frames(2)
    ed.check("Bake AO" in await undo_label(ed), "the advanced bake completed")
    stats = (await ed.call("sample_mesh_colors", scene=sid, entity=cube))["targets"][0]["stats"]
    ed.check_eq(stats["max"][:3], [1, 0, 0], "the existing red tint is unchanged")
    ed.check_eq(stats["min"][3], 1, "the convex box is fully exposed in A")


async def test_screen_ao_preview_camera_beside_play(ed: Editor):
    """A stopped scene can look through its own camera while the engine frame belongs to another scene."""
    sid = (await ed.call("create_scene", name="PreviewAO", type="3D", path="scenes/PreviewAO"))["scene"]["id"]
    await ed.call("create_entity", scene=sid, type="cube", name="Contact")
    eye = (await ed.call("create_entity", scene=sid, type="camera", name="Preview", position=[2, 1, 3],
                         values={"camera": {"target": [0, 0, 0]}}))["entity_id"]
    await ed.call("set_scene_settings", scene=sid, settings={"ssao_enabled": True, "ssao_method": "cortao"})
    await ed.call("save_scene", scene=sid)
    game = (await ed.call("create_scene", name="GameAO", type="3D", path="scenes/GameAO"))["scene"]["id"]
    await ed.call("create_entity", scene=game, type="camera", name="Main", position=[0, 0, 5])
    await ed.call("set_main_camera", scene=game, entity="Main")
    await ed.call("save_scene", scene=game)
    await ed.call("configure_game_view", maximize_on_play=False)
    ui = ui_input.for_editor(ed)

    async def active_camera(expected=None):
        for _ in range(60):
            ao = (await ed.call("get_render_stats", view="scene"))["ssao"]
            if ao["valid"] and ao["active"] and ao["effective"] == "cortao" and (expected is None or ao["camera"] == expected):
                return ao["camera"]
            await ui.frames(3)
        ed.fail(f"the stopped scene never reported AO for camera {expected}: {ao}")

    await ed.call("play", action="start", scene=game)
    try:
        await ed.call("select_scene", scene=sid)
        await ui.focus_window("scene", scene=sid)
        await ed.call("select_entities", scene=sid, entities=[eye])
        await ui.focus_window("inspector")
        editor_camera = await active_camera()
        ed.check(editor_camera != eye, "the Scene view starts on its editor camera")
        await ui.click_revealed("\uf03d View", "Inspector")
        await active_camera(eye)
        await ed.call("set_scene_camera", scene=sid, position=[3, 2, 4], target=[0, 0, 0])
        await active_camera(editor_camera)
    finally:
        await ed.call("play", action="stop")


async def test_screen_ao_inspector_compare_and_inspect(ed: Editor):
    """Screen AO stays editable with lights off. Comparing and inspecting change only the preview."""
    sid = (await ed.call("create_scene", name="ScreenAO", type="3D", path="scenes/ScreenAO"))["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    await ed.call("set_scene_camera", scene=sid, position=[2, 1.8, 3], target=[0, 0.4, 0], display={"show_grid_3d": False})
    await ed.call("select_entities", scene=sid, entities=[])
    # Only the relative sizes of the raw and resolved passes matter here.
    await ed.call("set_scene_settings", scene=sid,
                  settings={"light_state": "off", "ssao_bias": 0.063, "post_processing.render_scale": 0.5})
    ui = ui_input.for_editor(ed)
    await ui.focus_window("scene", scene=sid)
    await ui.focus_window("inspector")

    async def setting(name):
        return (await ed.call("get_scene_settings", scene=sid, names=[name]))["settings"][name]

    async def choose(name, option):
        await ui.click_revealed("##ssao_" + name, "Inspector")
        await ui.click_item(option, "##Combo")

    await ui.click_revealed("##ssao_enabled", "Inspector")
    ed.check(await setting("ssao_enabled"), "SSAO is accessible with Lights Off")
    await choose("method", "CORTAO")
    values = (await ed.call("get_scene_settings", scene=sid, names=["ssao_method", "light_state"]))["settings"]
    ed.check_eq(values, {"ssao_method": "cortao", "light_state": "off"})
    ed.check(not (await ed.call("find_ui_item", label="##ssao_bias", window="Inspector"))["items"], "Classic-only Bias")
    await choose("quality", "Low")
    await choose("quality", "High")
    ed.check_eq(await setting("ssao_quality"), "high")
    await ed.call("undo", scene=sid)
    ed.check_eq(await setting("ssao_quality"), "low", "each quality choice is one step")
    await ui.click_revealed("##reset_ssao_quality", "Inspector")
    ed.check_eq(await setting("ssao_quality"), "medium", "reset uses the factory preset")
    await ed.call("undo", scene=sid)
    ed.check_eq(await setting("ssao_quality"), "low")

    radius = await setting("ssao_radius")
    box = (await ui.reveal("##ssao_radius", "Inspector"))["rect"]
    x, y = ui.centre(box)
    right = (x + int(box["width"] / 4), y)
    await ui.drag((x, y), right, steps=6)
    first = await setting("ssao_radius")
    ed.check(first > radius, "dragging Radius extends its reach")
    await ui.drag(right, (x, y), steps=6)
    second = await setting("ssao_radius")
    ed.check(radius < second < first, f"two distinct Radius drags: {radius} -> {first} -> {second}")
    await ed.call("undo", scene=sid)
    ed.check_eq(await setting("ssao_radius"), first, "undo reverts only the second Radius drag")
    await ed.call("undo", scene=sid)
    ed.check_eq(await setting("ssao_radius"), radius, "the whole first drag undoes at once")
    await choose("combine", "Minimum")
    await ui.click_revealed("Advanced##ssao_advanced", "Inspector")
    flags = ["ssao_bent_normals", "ssao_temporal", "ssao_half_resolution", "ssao_depth_pyramid"]
    for key in flags:
        await ui.click_revealed("##" + key, "Inspector")
    await choose("method", "Classic")
    values = (await ed.call("get_scene_settings", scene=sid, names=["ssao_method", "ssao_bias"]))["settings"]
    ed.check_eq(values["ssao_method"], "classic")
    ed.check(abs(values["ssao_bias"] - 0.063) < 1e-5, "switching back restores Bias")
    ed.check(not (await ed.call("find_ui_item", label="##ssao_quality", window="Inspector"))["items"], "CORTAO-only Quality")
    await ed.call("undo", scene=sid)
    names = ["ssao_method", "ssao_combine", *flags]
    values = (await ed.call("get_scene_settings", scene=sid, names=names))["settings"]
    ed.check_eq(values, {"ssao_method": "cortao", "ssao_combine": "minimum", **dict.fromkeys(flags, True)},
                "switching methods preserves the advanced choices")

    async def frame(bypassed=False, view="scene"):
        for _ in range(120):
            stats = (await ed.call("get_render_stats", view=view))["ssao"]
            if stats["valid"] and stats["bypassed"] == bypassed and (bypassed or (stats["active"] and stats["effective"] == "cortao")):
                return stats
            await ui.frames(2)
        ed.fail(f"{view} AO did not reach bypassed={bypassed}: {stats}")

    # Only the previews need geometry. Keep it out of the frames spent editing and undoing.
    preview = await ed.batch([
        ("create_entity", {"scene": sid, "type": "plane", "name": "Floor", "scale": [8, 1, 8], "select": False}),
        ("create_entity", {"scene": sid, "type": "cube", "name": "Contact", "position": [0, 0.5, 0], "select": False}),
        ("create_entity", {"scene": sid, "type": "camera", "name": "Eye", "position": [-2, 1.4, 3], "select": False,
                           "values": {"camera": {"target": [0, 0.4, 0]}}}),
        ("set_main_camera", {"scene": sid, "entity": "Eye"}),
        ("set_scene_settings", {"scene": sid, "settings": {"light_state": "on"}}),
    ])
    ed.check_eq(preview["succeeded"], 5, "the preview scene is ready")
    await frame()
    await ed.call("save_scene", scene=sid)
    settings = await ed.call("get_scene_settings", scene=sid)
    history = await ed.call("get_undo_history", scene=sid, limit=1)
    rect = (await ui.reveal("Hold to Compare", "Inspector", room=96))["rect"]
    await editor_shot(ed, "screen_ao_settings")
    for cancel in ("release", "leave", "focus"):
        try:
            await ui.press(ui.centre(rect))
            await frame(True)
            if cancel == "leave":
                await ui.move(ui.at(rect, (0, -8)))
                await frame()
                await ui.move(ui.centre(rect))
                await frame()  # returning with the same press must not reactivate it
            if cancel == "focus":
                await ui.focus_window("hierarchy")
                await frame()
        finally:
            await ui.release()
        await frame()
    await ui.focus_window("game")
    await ui.focus_window("inspector")
    both = (await ed.call("find_ui_item", label="##ssao_view", window="Inspector"))["items"]
    if both:
        await choose("view", "Game")
    await frame(view="game")
    rect = (await ui.reveal("Hold to Compare", "Inspector", room=96))["rect"]
    try:
        await ui.press(ui.centre(rect))
        await frame(True, "game")
        if both:
            await frame(False, "scene")
        await editor_shot(ed, "screen_ao_game_compare")
    finally:
        await ui.release()
    stats = await frame(view="game")
    await ui.click_revealed("Inspect AO", "Inspector")
    await ui.wait_probe("frame_debugger.preview." + stats["final_pass"])
    await editor_shot(ed, "screen_ao_resolved")
    await ui.click_item("Raw AO", "Frame Debugger")
    await ui.wait_probe("frame_debugger.preview." + stats["raw_pass"])
    await editor_shot(ed, "screen_ao_raw")

    # Keep the live debugger on Raw. Concurrent readers contend for its single
    # preview target. Half resolution distinguishes the passes even in a white mask.
    stats = await frame(view="game")
    raw_size = (stats["width"], stats["height"])
    final_size = (stats["output_width"], stats["output_height"])
    ed.check(raw_size != final_size, f"separate raw and resolved sizes: {stats}")

    async def capture(view, label, mode, attachment="color0"):
        return await ed.call_raw("capture_pass_output", {"view": view, "pass": label, "mode": mode,
                                                         "attachment": attachment, "max_width": 128})

    cases = [("game", stats["final_pass"], "r", final_size), ("game", stats["final_pass"], "g", final_size),
             ("game", stats["raw_pass"], "r", raw_size), ("game", stats["final_pass"], "visibility", final_size)]
    if both:
        scene_stats = await frame(view="scene")
        cases.append(("scene", scene_stats["final_pass"], "r", (scene_stats["output_width"], scene_stats["output_height"])))
    replies = await asyncio.gather(*(capture(view, label, mode) for view, label, mode, _ in cases),
                                   capture("game", stats["final_pass"], "r", attachment="color1"))
    for (view, _, mode, size), reply in zip(cases, replies[:-1]):
        ed.check(not reply.is_error and reply.images, f"each concurrent preview returns its own image: {reply.text}")
        ed.check_eq(reply.value["view"], view)
        ed.check_eq(reply.value["mode"], mode)
        ed.check_eq((reply.value["source_width"], reply.value["source_height"]), size, "the pass that actually drew")
        rgba = pngdiff.decode(reply.images[0][0])[2]
        if mode == "visibility":
            ed.check(max(rgba[0::4]) > 0 and rgba[0::4] == rgba[1::4] == rgba[2::4],
                     "Inspect AO and MCP both show grayscale visibility even with bent normals")
            continue
        channel = 0 if mode == "r" else 1
        ed.check(max(rgba[channel::4]) > 0 and max(rgba[1 - channel::4]) == 0, f"requested channel {channel}: {reply.text}")
    refused = replies[-1]
    ed.check(not refused.is_error and not refused.images and refused.value.get("preview_unavailable") and
             "color1" in refused.value["reason"], f"only the missing attachment was refused: {refused.text}")
    await ui.wait_probe("frame_debugger.preview." + stats["raw_pass"])
    ed.check_eq(await ed.call("get_scene_settings", scene=sid), settings, "comparison and inspection preserve scene settings")
    after = await ed.call("get_undo_history", scene=sid, limit=1)
    ed.check_eq(after["entries"][0]["id"], history["entries"][0]["id"], "neither preview added undo")
    scenes = (await ed.call("list_scenes"))["scenes"]
    ed.check(not next(scene for scene in scenes if scene["id"] == sid)["modified"], "neither preview dirtied the scene")


async def test_screen_ao_inspector_follows_loaded_scene(ed: Editor):
    """A running level replaces a menu with AO off. Inspect and compare the level without editing the menu."""
    level = (await ed.call("create_scene", name="LoadedAO", type="3D", path="scenes/LoadedAO", in_build=True))["scene"]["id"]
    await ed.call("create_entity", scene=level, type="cube", name="Contact", select=False)
    await ed.call("create_entity", scene=level, type="camera", name="Eye", position=[2, 1, 3], select=False,
                  values={"camera": {"target": [0, 0, 0]}})
    await ed.call("set_main_camera", scene=level, entity="Eye")
    await ed.call("set_scene_settings", scene=level, settings={"ssao_enabled": True, "ssao_method": "cortao"})
    await ed.call("save_scene", scene=level)
    menu = (await ed.call("create_scene", name="MenuAO", type="3D", path="scenes/MenuAO", in_build=True))["scene"]["id"]
    await ed.call("create_entity", scene=menu, type="camera", name="Main", position=[0, 0, 5], select=False)
    await ed.call("set_main_camera", scene=menu, entity="Main")
    await ed.call("select_entities", scene=menu, entities=[])
    await ed.call("save_scene", scene=menu)
    await ed.call("configure_game_view", maximize_on_play=False)
    ui = ui_input.for_editor(ed)

    async def loaded_frame(view, bypassed=False):
        for _ in range(120):
            ao = (await ed.call("get_render_stats", view=view))["ssao"]
            if ao["valid"] and ao["requested"] == "cortao" and ao["bypassed"] == bypassed:
                if bypassed or (ao["active"] and ao["effective"] == "cortao"):
                    return ao
            await ui.frames(2)
        ed.fail(f"{view} never showed the loaded level's AO with bypassed={bypassed}: {ao}")

    await ed.call("play", action="start", scene=menu)
    try:
        await ed.call("eval_lua", code='SceneManager.loadScene("LoadedAO")')
        game = await loaded_frame("game")
        ed.check((await ed.call("get_play_state"))["scene_view_scene_id"] != menu, "the menu was replaced")
        await ui.focus_window("scene", scene=menu)
        await ui.focus_window("inspector")
        scene = await loaded_frame("scene")
        ed.check(scene["camera"] != game["camera"], "the Scene view uses the mirrored editor camera")
        await ui.reveal("Hold to Compare", "Inspector", room=96)
        ed.check(not (await ed.call("find_ui_item", label="##ssao_enabled", window="Inspector"))["items"],
                 "the menu's editable switch is absent while the level is shown")
        if (await ed.call("find_ui_item", label="##ssao_view", window="Inspector"))["items"]:
            await ui.click_revealed("##ssao_view", "Inspector")
            await ui.click_item("Scene", "##Combo")
        rect = (await ui.reveal("Hold to Compare", "Inspector", room=96))["rect"]
        await editor_shot(ed, "screen_ao_loaded")
        try:
            await ui.press(ui.centre(rect))
            ed.check_eq((await loaded_frame("scene", True))["camera"], scene["camera"])
            ed.check_eq((await loaded_frame("game"))["camera"], game["camera"], "the game still receives AO")
        finally:
            await ui.release()
        restored = await loaded_frame("scene")
        await ui.click_revealed("Inspect AO", "Inspector")
        await ui.wait_probe("frame_debugger.preview." + restored["final_pass"])
    finally:
        await ed.call("play", action="stop")
    settings = (await ed.call("get_scene_settings", scene=menu, names=["ssao_enabled", "ssao_method"]))["settings"]
    ed.check_eq(settings, {"ssao_enabled": False, "ssao_method": "classic"}, "the menu's settings were untouched")
