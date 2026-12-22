"""Component UI Buttons (feature ui-components, spec section 10, MCP e2e): Button edits from MCP
refresh the button and a ui.color / ui.texture it overwrites is refused; create_ui's texture and
Selectable keys; the Canvas Renderer rows a transition owns are read-only in the Inspector; a
9-patch button's label is not cut by its margins (Game view pixels); get_entity's resolved
navigation; and a keyboard and gamepad menu in Play (selection, Submit, the stick back to the
game) read back with get_play_state, get_runtime_entity and eval_lua.

Also: Play, Stop and Play again leave no selection or state scale behind; an ancestor still clips
a Button's label; the Selected tint in Game view pixels; the runtime state while held and disabled;
a 9-patch Image's children against its whole rect or inside its margins and its corners' multiplier
(#981, #982); the project's Default Font (#984).

A UI scene over black (canvas 1280 x 720) on an owned empty project.
"""

import struct
import zlib

import yaml

import harness
from harness import Editor
from htmlui_pixels import Shot

EDITOR = {"create": True, "name": "UI Buttons"}
CI = True

STATE = {}


def png(w: int, h: int, rgb=(255, 255, 255)) -> bytes:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


async def scene(ed: Editor) -> int:
    if "scene" in STATE:
        return STATE["scene"]
    (ed.project / "assets").mkdir(parents=True, exist_ok=True)
    (ed.project / "assets" / "btn.png").write_bytes(png(8, 8, (255, 255, 255)))
    (ed.project / "assets" / "btn_pressed.png").write_bytes(png(8, 8, (90, 90, 90)))
    await ed.call("set_project_settings", values={"graphics.canvas_width": 1280, "graphics.canvas_height": 720,
                                                  "graphics.scaling_mode": "letterbox"})
    made = await ed.call("create_scene", name="Buttons", type="UI")
    sid = made["scene"]["id"]
    await ed.call("set_scene_settings", scene=sid, settings={"background_color": [0, 0, 0, 1]})
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")
    STATE["scene"] = sid
    return sid


def component_values(got: dict, component: str) -> dict:
    values = got["components"][component]
    return {k: (v["value"] if isinstance(v, dict) and "value" in v else v) for k, v in values.items()}


async def frame(ed: Editor):
    # the editor lays the edited scene out each frame it draws
    await ed.call("screenshot", view="game", max_width=320)


async def test_button_field_edit_refreshes_and_ui_color_refused(ed: Editor):
    sid = await scene(ed)
    await ed.call("create_ui", scene=sid, root={
        "type": "button", "name": "Edit", "text": "Edit",
        "layout": {"anchor": "top_left", "position": [40, 600], "size": [160, 60]}})
    await ed.call("set_properties", scene=sid, entity="Edit", values={"button": {"colorNormal": [1, 0, 0, 1]}})
    await frame(ed)
    got = await ed.call("get_entity", scene=sid, entity="Edit", components=["ui"])
    color = component_values(got, "ui")["color"]
    ed.check([round(c, 3) for c in color] == [1, 0, 0, 1], f"an MCP edit of button.colorNormal redraws the button: ui.color {color!r}")
    await ed.call("undo")
    await frame(ed)
    got = await ed.call("get_entity", scene=sid, entity="Edit", components=["ui"])
    color = component_values(got, "ui")["color"]
    ed.check([round(c, 3) for c in color] == [1, 1, 1, 1], f"its undo redraws it too: ui.color {color!r}")
    await ed.call("set_properties", scene=sid, entity="Edit", values={"button": {"colorNormal": [1, 0, 0, 1]}})

    refused = await ed.call_raw("set_properties", {"scene": sid, "entity": "Edit", "values": {"ui": {"color": [0, 1, 0, 1]}}})
    ed.check(refused.is_error and "button.colorNormal" in refused.text, f"ui.color on a Button is refused: {refused.text[:300]}")

    # once the transition leaves the colour alone, it is the image's to set
    await ed.call("set_properties", scene=sid, entity="Edit", values={"button": {"transition": "sprite_swap"},
                                                                     "ui": {"color": [0, 1, 0, 1]}})
    await frame(ed)
    got = await ed.call("get_entity", scene=sid, entity="Edit", components=["ui"])
    color = component_values(got, "ui")["color"]
    ed.check([round(c, 3) for c in color] == [0, 1, 0, 1], f"with sprite_swap ui.color is kept: {color!r}")
    await ed.call("delete_entities", scene=sid, entity="Edit")
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")


async def test_button_normal_edit_is_saved_in_its_image(ed: Editor):
    """#615 (WS60): what a Button's transition owns (ui.texture, ui.color) is set through button.textureNormal and
    button.colorNormal; a save right after, in the same batch with no frame between, writes the Normal state's texture
    and tint into the UIComponent, so the scene file holds what renders."""
    sid = await scene(ed)
    await ed.call("create_ui", scene=sid, root={
        "type": "button", "name": "Saved", "text": "Saved", "texture": "assets/btn.png", "transition": "color_tint_and_sprite_swap",
        "layout": {"anchor": "top_left", "position": [440, 600], "size": [160, 60]}})
    await frame(ed)
    refused = await ed.call_raw("set_properties", {"scene": sid, "entity": "Saved", "values": {"ui": {"texture": "assets/btn_pressed.png"}}})
    ed.check(refused.is_error and "button.textureNormal" in refused.text, f"ui.texture names its route: {refused.text[:300]}")
    r = await ed.call("batch", calls=[
        {"tool": "set_properties", "arguments": {"scene": sid, "entity": "Saved", "values": {
            "button": {"textureNormal": "assets/btn_pressed.png", "colorNormal": [1, 0, 0, 1]}}}},
        {"tool": "save_scene", "arguments": {"scene": sid, "path": "scenes/Buttons"}}])
    ed.check(r["failed"] == 0, f"the batch ran: {r}")
    saved = yaml.safe_load((ed.project / "scenes" / "Buttons.scene").read_text(encoding="utf-8"))
    entity = next(e for e in saved["entities"] if e.get("name") == "Saved")
    ui = entity["components"]["ui"]
    ed.check("btn_pressed.png" in str(ui.get("texture")), f"the saved ui.texture is the Normal texture: {ui.get('texture')!r}")
    ed.check([round(c, 3) for c in ui.get("color", [])] == [1, 0, 0, 1], f"the saved ui.color is the Normal tint: {ui.get('color')!r}")
    got = await ed.call("get_entity", scene=sid, entity="Saved", components=["ui"])
    values = component_values(got, "ui")
    ed.check([round(c, 3) for c in values["color"]] == [1, 0, 0, 1] and "btn_pressed.png" in str(values["texture"]),
             f"and the live one: {values['color']!r}, {values['texture']!r}")
    await ed.call("delete_entities", scene=sid, entity="Saved")
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")


async def test_create_ui_button_keys(ed: Editor):
    sid = await scene(ed)
    made = await ed.call("create_ui", scene=sid, root={
        "type": "button", "name": "Keys", "text": "Keys", "texture": "assets/btn.png",
        "textures": {"pressed": "assets/btn_pressed.png"}, "transition": "color_tint_and_sprite_swap",
        "fade_duration": 0.1, "scale": {"hovered": 1.05}, "colors": {"selected": [1, 1, 0, 1]},
        "navigation": {"mode": "vertical", "wrap_around": True}, "select_on_enable": True,
        "layout": {"anchor": "top_left", "position": [240, 600], "size": [160, 60]}})
    ed.check(made, "create_ui made the button")
    got = await ed.call("get_entity", scene=sid, entity="Keys", components=["button"])
    button = component_values(got, "button")
    ed.check("btn.png" in str(button["textureNormal"]), f"texture sets the Button's Normal texture: {button['textureNormal']!r}")
    ed.check("btn_pressed.png" in str(button["texturePressed"]), f"textures.pressed: {button['texturePressed']!r}")
    ed.check(abs(button["fadeDuration"] - 0.1) < 1e-6 and abs(button["scaleHovered"] - 1.05) < 1e-6, f"fade, scale: {button!r}")
    ed.check(button["navigationMode"] == "vertical" and button["wrapAround"] is True and button["selectOnEnable"] is True,
             f"navigation and select_on_enable: {button!r}")
    bad = await ed.call_raw("create_ui", {"scene": sid, "root": {"type": "button", "name": "Bad", "navigation": "sideways"}})
    ed.check(bad.is_error, "an unknown navigation mode fails")
    bad = await ed.call_raw("create_ui", {"scene": sid, "root": {"type": "image", "name": "NoButton", "select_on_enable": True}})
    ed.check(bad.is_error and "for buttons" in bad.text, f"Selectable keys are for buttons: {bad.text[:200]}")
    await ed.call("delete_entities", scene=sid, entity="Keys")
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")


async def test_inspector_rows_read_only(ed: Editor):
    sid = await scene(ed)
    await ed.call("tool_groups", enable=["editor_ux"])
    await ed.call("create_ui", scene=sid, root={
        "type": "button", "name": "Rows", "text": "Rows",
        "layout": {"anchor": "top_left", "position": [440, 600], "size": [160, 60]}})
    got = await ed.call("find_entities", scene=sid, name="Rows")
    entity = got["entities"][0]["id"]
    await ed.call("focus_window", window="inspector")
    await ed.call("select_entities", scene=sid, entities=[entity])
    layout = await ed.call("get_inspector_layout", scene=sid, entities=[entity])
    rows = {(r.get("component"), r.get("path")): r for r in layout["rows"]}
    color = next((r for (c, p), r in rows.items() if p == "color" and "ui" in str(c).lower()), None)
    ed.check(color is not None and color.get("read_only"), f"the Canvas Renderer's Color row is read-only: {color!r}")
    interactable = [r for r in layout["rows"] if r.get("label") == "Interactable"]
    ed.check(interactable, "the Button shows Unity's Interactable")
    await ed.call("delete_entities", scene=sid, entity="Rows")
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")


async def test_nine_patch_label_not_clipped(ed: Editor):
    sid = await scene(ed)
    for name, x, margins in (("Plain", 700, 0), ("Patched", 950, 18)):
        await ed.call("create_ui", scene=sid, root={
            "type": "button", "name": name, "text": "PLAY", "font_size": 24,
            "layout": {"anchor": "top_left", "position": [x, 100], "size": [200, 40]}})
        await ed.call("set_properties", scene=sid, entity=name, values={"image": {
            "patchMarginTop": margins, "patchMarginBottom": margins, "patchMarginLeft": margins, "patchMarginRight": margins}})
    await frame(ed)
    shot_raw = await ed.call_raw("screenshot", {"view": "game", "max_width": 1280})
    ed.check(not shot_raw.is_error and shot_raw.images, f"screenshot: {shot_raw.text[:200]}")
    png_bytes = shot_raw.images[0][0]
    (ed.scratch.root / "nine-patch-label.png").write_bytes(png_bytes)
    shot = Shot(png_bytes, shot_raw.value)

    def dark(x0: int) -> int:
        return sum(1 for x in range(x0 + 20, x0 + 180, 2) for y in range(100, 140) if sum(shot.px(x, y)) < 240)

    plain, patched = dark(700), dark(950)
    ed.check(plain > 20, f"the plain button's label draws ({plain} dark samples)")
    ed.check(patched >= plain * 0.8, f"the 9-patch button's label is whole: {patched} dark samples vs {plain}")

    # an ancestor still clips the label: a long label in a button inside a narrow image that clips
    # (#982: an Image create_ui makes is Unity's and clips nothing until Clip Children is on)
    await ed.call("create_ui", scene=sid, root={
        "type": "image", "name": "Clip", "color": [0.2, 0.2, 0.2, 1], "properties": {"image": {"clipChildren": True}},
        "layout": {"anchor": "top_left", "position": [700, 300], "size": [100, 40]},
        "children": [{"type": "button", "name": "Wide", "text": "PLAYPLAYPLAYPLAY", "font_size": 24,
                      "layout": {"anchor": "top_left", "position": [0, 0], "size": [400, 40]}}]})
    await frame(ed)
    shot_raw = await ed.call_raw("screenshot", {"view": "game", "max_width": 1280})
    shot = Shot(shot_raw.images[0][0], shot_raw.value)
    # beyond the image's right edge nothing of the button draws (its white image nor its label):
    # the black background only
    drawn = sum(1 for x in range(810, 1100, 2) for y in range(302, 338) if sum(shot.px(x, y)) > 60)
    inside = sum(1 for x in range(702, 798, 2) for y in range(302, 338) if sum(shot.px(x, y)) > 60)
    ed.check(inside > 0, f"the button draws inside the image ({inside} lit samples)")
    ed.check(drawn == 0, f"the button and its label are clipped at the image's edge: {drawn} lit samples beyond it")
    await ed.call("delete_entities", scene=sid, entity="Clip")
    for name in ("Plain", "Patched"):
        await ed.call("delete_entities", scene=sid, entity=name)
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")


async def test_nine_patch_children_and_corners(ed: Editor):
    """#982: a 9-patch Image create_ui makes lays its children out against its whole rect and draws
    them past its edge (Unity's Image); Children Inside Margins and Clip Children give the old
    inset and clip. #981: Pixels Per Unit Multiplier 0.5 draws the corners twice as big."""
    sid = await scene(ed)
    (ed.project / "assets" / "frame.png").write_bytes(png(16, 16, (255, 255, 255)))
    margins = {"patchMarginTop": 4, "patchMarginBottom": 4, "patchMarginLeft": 4, "patchMarginRight": 4}

    def node(name, x, image_values):
        return {"type": "image", "name": name, "texture": "assets/frame.png", "color": [0.2, 0.2, 0.8, 1],
                "properties": {"image": {**margins, **image_values}},
                "layout": {"anchor": "top_left", "position": [x, 200], "size": [200, 100]},
                "children": [{"type": "image", "name": name + "Icon", "color": [1, 1, 0, 1],
                              "layout": {"anchor": "top_left", "position": [-30, -30], "size": [60, 60]}}]}

    await ed.call("create_ui", scene=sid, root=node("Unity", 100, {}))
    await ed.call("create_ui", scene=sid, root=node("Legacy", 600, {"childrenInsideMargins": True, "clipChildren": True}))
    got = (await ed.call("get_entity", scene=sid, entity="Unity", components=["image"]))["components"]["image"]
    values = {k: (v["value"] if isinstance(v, dict) and "value" in v else v) for k, v in got.items()}
    ed.check_eq([values.get("childrenInsideMargins"), values.get("clipChildren")], [False, False], f"create_ui's Image is Unity's: {values}")
    await frame(ed)
    shot_raw = await ed.call_raw("screenshot", {"view": "game", "max_width": 1280})
    ed.check(not shot_raw.is_error and shot_raw.images, f"screenshot: {shot_raw.text[:200]}")
    (ed.scratch.root / "nine-patch-children.png").write_bytes(shot_raw.images[0][0])
    shot = Shot(shot_raw.images[0][0], shot_raw.value)

    def yellow(x0: int, x1: int, y0: int, y1: int) -> int:
        return sum(1 for x in range(x0, x1, 2) for y in range(y0, y1, 2)
                   if (lambda p: p[0] > 180 and p[1] > 180 and p[2] < 90)(shot.px(x, y)))

    # Unity: the icon's top-left quarter overflows the frame's corner (x 70..100, y 170..200)
    ed.check(yellow(72, 98, 172, 198) > 20, "the icon draws past the Unity Image's edge")
    # Legacy: laid out from the inset corner (604, 204) and cut to the inside of the margins
    ed.check(yellow(576, 602, 176, 202) == 0, "nothing of the icon past the old Image's margins")
    ed.check(yellow(606, 630, 206, 230) > 20, "the old Image's icon is inside its margins")

    for name in ("Unity", "Legacy"):
        await ed.call("delete_entities", scene=sid, entity=name)
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")


async def test_default_font(ed: Editor):
    """#984: Project Settings > UI > Default Font draws every Text without a font in the open scene
    at once; a missing file is refused naming the fix; "" gives the engine font."""
    sid = await scene(ed)
    (ed.project / "assets" / "fonts").mkdir(parents=True, exist_ok=True)
    font = harness.REPO / "editor" / "resources" / "titleart" / "fonts" / "bangers" / "Bangers-Regular.ttf"
    (ed.project / "assets" / "fonts" / "Bangers.ttf").write_bytes(font.read_bytes())
    await ed.call("create_ui", scene=sid, root={"type": "text", "name": "Caption", "text": "DEFAULT FONT", "font_size": 48,
                                                "text_color": [1, 1, 1, 1], "layout": {"anchor": "top_left", "position": [100, 500]}})

    async def caption() -> tuple:
        await frame(ed)
        shot_raw = await ed.call_raw("screenshot", {"view": "game", "max_width": 1280})
        ed.check(not shot_raw.is_error and shot_raw.images, f"screenshot: {shot_raw.text[:200]}")
        shot = Shot(shot_raw.images[0][0], shot_raw.value)
        lit = tuple(1 if sum(shot.px(x, y)) > 300 else 0 for x in range(100, 600, 3) for y in range(500, 570, 3))
        return lit, shot_raw.images[0][0]

    engine_font, png_before = await caption()
    (ed.scratch.root / "default-font-engine.png").write_bytes(png_before)
    ed.check(sum(engine_font) > 20, "the caption draws in the engine font")
    await ed.check_error("set_project_settings", values={"ui.default_font": "fonts/Missing.ttf"}, contains="ttf")
    await ed.call("set_project_settings", values={"ui.default_font": "assets/fonts/Bangers.ttf"})
    got = await ed.call("get_project_settings", keys=["ui.default_font"])
    ed.check_in("Bangers.ttf", str(got), "the key reads back")
    with_default, png_after = await caption()
    (ed.scratch.root / "default-font-bangers.png").write_bytes(png_after)
    changed = sum(1 for a, b in zip(engine_font, with_default) if a != b)
    ed.check(changed > 20, f"the caption follows the Default Font at once ({changed} samples changed)")
    await ed.call("set_project_settings", values={"ui.default_font": ""})
    back, _ = await caption()
    ed.check(back == engine_font, "\"\" gives the engine font back")
    await ed.call("delete_entities", scene=sid, entity="Caption")
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")


async def menu(ed: Editor, sid: int):
    await ed.call("create_ui", scene=sid, root={
        "type": "container", "name": "Menu",
        "layout": {"anchor": "top_left", "position": [100, 100], "size": [300, 400]},
        "children": [
            {"type": "button", "name": "Resume", "text": "Resume", "select_on_enable": True,
             "navigation": {"mode": "vertical", "wrap_around": True},
             "colors": {"selected": [1, 1, 0, 1]}, "scale": {"selected": 1.25},
             "layout": {"anchor": "top_left", "position": [0, 0], "size": [300, 60]}},
            {"type": "button", "name": "Options", "text": "Options", "navigation": "vertical",
             "layout": {"anchor": "top_left", "position": [0, 100], "size": [300, 60]}},
            {"type": "button", "name": "Quit", "text": "Quit", "navigation": {"mode": "vertical", "wrap_around": True},
             "layout": {"anchor": "top_left", "position": [0, 200], "size": [300, 60]}},
        ]})


async def test_navigation_resolved_without_play(ed: Editor):
    sid = await scene(ed)
    await menu(ed, sid)
    await frame(ed)
    got = await ed.call("get_entity", scene=sid, entity="Menu/Resume")
    nav = (got.get("selectable") or {}).get("navigation") or {}
    ed.check(nav.get("down") and nav["down"]["path"].endswith("Options"), f"down from Resume: {nav!r}")
    ed.check(nav.get("up") and nav["up"]["path"].endswith("Quit"), f"Wrap Around: up from Resume is Quit: {nav!r}")
    ed.check(nav.get("left") is None, f"vertical: nothing left: {nav!r}")
    ed.check(nav.get("next") and nav["next"]["path"].endswith("Options"), f"Tab: {nav!r}")
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")


async def lua(ed: Editor, code: str):
    return (await ed.call("eval_lua", code=code))["values"]


async def test_keyboard_and_gamepad_menu_in_play(ed: Editor):
    sid = await scene(ed)
    got = await ed.call("find_entities", scene=sid, name="Menu")
    if not got.get("entities"):
        await menu(ed, sid)
        await ed.call("save_scene", scene=sid, path="scenes/Buttons")
    started = await ed.call("play", action="start", scene=sid)
    ed.check(started, "play started")
    try:
        await ed.call("wait", frames=3)
        await lua(ed, """
            clicks = {resume = 0, options = 0, quit = 0}
            gameKeys = 0
            gameAxis = nil
            object('Menu/Resume', 'Button').onClick = function() clicks.resume = clicks.resume + 1 end
            object('Menu/Options', 'Button').onClick = function() clicks.options = clicks.options + 1 end
            object('Menu/Quit', 'Button').onClick = function() clicks.quit = clicks.quit + 1 end
            Engine.onKeyDown:add('t', function() gameKeys = gameKeys + 1 end)
            Engine.onGamepadAxisMove:add('t', function(pad, axis, value) if axis == Input.GAMEPAD_AXIS_LEFT_X then gameAxis = value end end)
            return true""")
        state = await ed.call("get_play_state")
        selected = state["input"]["ui_selected"]
        ed.check(selected and selected[0]["entity"]["path"].endswith("Resume"), f"Select On Enable: {selected!r}")
        runtime = await ed.call("get_runtime_entity", entity="Menu/Resume")
        ed.check((runtime.get("selectable") or {}).get("state") == "selected", f"Resume shows Selected: {runtime.get('selectable')!r}")
        await ed.call("wait", frames=2)
        shot_raw = await ed.call_raw("screenshot", {"view": "game", "max_width": 1280})
        (ed.scratch.root / "selected-tint.png").write_bytes(shot_raw.images[0][0])
        r, g, b = Shot(shot_raw.images[0][0], shot_raw.value).px(110, 106)
        ed.check(r > 200 and g > 200 and b < 80, f"Resume shows the Selected tint (yellow): {(r, g, b)}")

        # the runtime state: pressed while Enter is held, disabled after a write
        await ed.call("send_input", events=[{"type": "key", "key": "enter", "action": "down"}], frames_after=1)
        runtime = await ed.call("get_runtime_entity", entity="Menu/Resume")
        ed.check((runtime.get("selectable") or {}).get("state") == "pressed", f"pressed while held: {runtime.get('selectable')!r}")
        await ed.call("send_input", events=[{"type": "key", "key": "enter", "action": "up"}], frames_after=1)
        await ed.call("set_runtime_property", entity="Menu/Resume", component="button", property="disabled", value=True)
        await ed.call("wait", frames=1)
        runtime = await ed.call("get_runtime_entity", entity="Menu/Resume")
        ed.check((runtime.get("selectable") or {}).get("state") == "disabled", f"disabled after the write: {runtime.get('selectable')!r}")
        await ed.call("set_runtime_property", entity="Menu/Resume", component="button", property="disabled", value=False)
        await ed.call("wait", frames=1)
        await lua(ed, "clicks.resume = 0; return true")

        await ed.call("send_input", events=[{"type": "key", "key": "down"}, {"type": "key", "key": "down"},
                                            {"type": "key", "key": "enter"}], frames_after=2)
        got = await lua(ed, "return {clicks.resume, clicks.options, clicks.quit, gameKeys}")
        ed.check(got[0] == [0, 0, 1, 0], f"down, down, Enter clicks Quit and the game got none of them: {got!r}")

        await ed.call("send_input", events=[{"type": "gamepad", "button": "dpad_down"}, {"type": "gamepad", "button": "a"}],
                      frames_after=2)
        got = await lua(ed, "return {clicks.resume, clicks.options, clicks.quit}")
        ed.check(got[0] == [1, 0, 1], f"the d-pad wraps to Resume and A clicks it: {got!r}")

        # the stick held while the menu goes reaches the game
        await ed.call("send_input", events=[{"type": "gamepad", "axis": "left_x", "value": 0.9}], frames_after=1)
        await lua(ed, "UI.setSelected(scene, nil); return true")
        await ed.call("wait", frames=2)
        got = await lua(ed, "return gameAxis")
        ed.check(got and got[0] is not None and abs(got[0] - 0.9) < 1e-3, f"the held stick is the game's again: {got!r}")
        await ed.call("send_input", events=[{"type": "gamepad", "axis": "left_x", "value": 0.0}], frames_after=1)

        # nothing selected: Space is the game's
        await ed.call("send_input", events=[{"type": "key", "key": "space"}], frames_after=1)
        got = await lua(ed, "return gameKeys")
        ed.check(got[0] == 1, f"with nothing selected the game gets the key: {got!r}")
        state = await ed.call("get_play_state")
        ed.check(state["input"]["ui_selected"] == [], f"no selection: {state['input']['ui_selected']!r}")
    finally:
        await ed.call("play", action="stop")


async def test_play_stop_play_resets_the_selection(ed: Editor):
    sid = await scene(ed)
    got = await ed.call("find_entities", scene=sid, name="Menu")
    if not got.get("entities"):
        await menu(ed, sid)
        await ed.call("save_scene", scene=sid, path="scenes/Buttons")
    before = await ed.call("get_entity", scene=sid, entity="Menu/Resume", components=["transform"])
    scale = component_values(before, "transform")["scale"]
    for round_ in (1, 2):
        await ed.call("play", action="start", scene=sid)
        try:
            await ed.call("wait", frames=3)
            state = await ed.call("get_play_state")
            selected = state["input"]["ui_selected"]
            ed.check(selected and selected[0]["entity"]["path"].endswith("Resume"),
                     f"Play {round_}: Select On Enable selects Resume: {selected!r}")
            # left unselected: only Select On Enable selects it again in the next Play
            await ed.call("eval_lua", code="UI.setSelected(scene, nil); return true")
            await ed.call("eval_lua", code="UI.setSelected(scene, entity('Menu/Resume')); return true")
            await ed.call("wait", frames=2)
            await ed.call("eval_lua", code="UI.setSelected(scene, nil); return true")
        finally:
            await ed.call("play", action="stop")
        await frame(ed)
        # an edit redraws the Button in edit mode: no state factor may divide the saved scale
        await ed.call("set_properties", scene=sid, entity="Menu/Resume", values={"button": {"fadeDuration": 0.05 * round_}})
        await frame(ed)
        after = await ed.call("get_entity", scene=sid, entity="Menu/Resume", components=["transform", "ui"])
        ed.check(component_values(after, "transform")["scale"] == scale,
                 f"after Stop {round_} the authored scale is kept: {component_values(after, 'transform')['scale']!r} vs {scale!r}")
        color = component_values(after, "ui")["color"]
        ed.check([round(c, 3) for c in color] == [1, 1, 1, 1], f"after Stop {round_} no Selected tint in edit mode: {color!r}")


async def test_slider_created_set_and_dragged_in_play(ed: Editor):
    """#1004: create_ui slider (Unity's GameObject > UI > Slider children, its range and value),
    set_properties writes the value clamped by the next update and undoes it, and a mouse drag in
    Play moves it once per change through onValueChanged; screenshots in the scratch directory"""
    sid = await scene(ed)
    made = await ed.call("create_ui", scene=sid, root={
        "type": "slider", "name": "Bet", "min": 0, "max": 100, "whole_numbers": True, "value": 25,
        "layout": {"anchor": "top_left", "position": [100, 300], "size": [400, 40]}})
    ed.check(made, "create_ui made the slider")
    root = made.get("root") or made
    ed.check(root.get("fill") and root.get("handle"), f"the result names its Fill and Handle: {root!r}")
    for path in ("Bet/Background", "Bet/Fill Area/Fill", "Bet/Handle Slide Area/Handle"):
        found = await ed.call_raw("get_entity", {"scene": sid, "entity": path})
        ed.check(not found.is_error, f"{path} exists: {found.text[:200]}")
    got = component_values(await ed.call("get_entity", scene=sid, entity="Bet", components=["slider"]), "slider")
    ed.check(got["value"] == 25 and got["minValue"] == 0 and got["maxValue"] == 100 and got["wholeNumbers"] is True
             and got["direction"] == "left_to_right" and got["interactable"] is True, f"the slider's values: {got!r}")
    bad = await ed.call_raw("create_ui", {"scene": sid, "root": {"type": "slider", "name": "Bad", "min": 0, "max": 1, "value": 3}})
    ed.check(bad.is_error and "min <= value <= max" in bad.text, f"a value outside the range is refused: {bad.text[:200]}")

    await ed.call("set_properties", scene=sid, entity="Bet", values={"slider": {"value": 60}})
    await ed.call("set_properties", scene=sid, entity="Bet", values={"slider": {"value": 150}})
    await frame(ed)
    got = component_values(await ed.call("get_entity", scene=sid, entity="Bet", components=["slider"]), "slider")
    ed.check(got["value"] == 100, f"the update clamps a written value to maxValue: {got['value']!r}")
    await ed.call("undo", scene=sid)
    await frame(ed)
    got = component_values(await ed.call("get_entity", scene=sid, entity="Bet", components=["slider"]), "slider")
    ed.check(got["value"] == 60, f"undo gives 60 back: {got['value']!r}")
    await ed.call("set_properties", scene=sid, entity="Bet", values={"slider": {"value": 25}})
    # a Scrollbar's step written over MCP moves its bar at the next layout, as a Slider's value does
    made = await ed.call("create_ui", scene=sid, root={"type": "scrollbar", "name": "Scroll",
                                                     "layout": {"anchor": "top_left", "position": [900, 100], "size": [20, 200]}})
    bar = (made.get("root") or made)["bar"]["id"]
    await ed.call("set_properties", scene=sid, entity="Scroll", values={"scrollbar": {"barSize": 0.25, "step": 0}})
    await frame(ed)
    before = component_values(await ed.call("get_entity", scene=sid, entity=bar, components=["recttransform"]), "recttransform")
    await ed.call("set_properties", scene=sid, entity="Scroll", values={"scrollbar": {"step": 1}})
    await frame(ed)
    after = component_values(await ed.call("get_entity", scene=sid, entity=bar, components=["recttransform"]), "recttransform")
    ed.check(after["anchorPointTop"] > before["anchorPointTop"] + 0.5, f"the bar went to the end: {before['anchorPointTop']} -> {after['anchorPointTop']}")
    await ed.call("delete_entities", scene=sid, entity="Scroll")
    shot = await ed.call_raw("screenshot", {"view": "game", "max_width": 1280})
    (ed.scratch.root / "slider-edit.png").write_bytes(shot.images[0][0])
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")

    await ed.call("play", action="start", scene=sid)
    try:
        await ed.call("wait", frames=3)
        await lua(ed, """
            changes = 0
            last = nil
            object('Bet', 'Slider'):getSliderComponent().onValueChanged:add('t', function(v) changes = changes + 1; last = v end)
            return true""")
        # the Handle Slide Area spans x 110..490 (10 inside both ends): from 50 to past the end
        await ed.call("send_input", events=[{"type": "mouse", "action": "drag", "x": 300, "y": 320, "to": [520, 320], "steps": 8}],
                      space="canvas", frames_after=2)
        values = await lua(ed, "local s = object('Bet', 'Slider'); return s.value, changes, last")
        ed.check(values[0] == 100 and values[2] == 100, f"the drag ends at maxValue: {values!r}")
        ed.check(2 <= values[1] <= 9, f"onValueChanged once per change, not per frame: {values!r}")
        shot = await ed.call_raw("screenshot", {"view": "game", "max_width": 1280})
        (ed.scratch.root / "slider-dragged.png").write_bytes(shot.images[0][0])
        await lua(ed, "object('Bet', 'Slider'):setValueWithoutNotify(10); return true")
        after = await lua(ed, "return object('Bet', 'Slider').value, changes")
        ed.check(after[0] == 10 and after[1] == values[1], f"setValueWithoutNotify calls nothing: {after!r} after {values!r}")
    finally:
        await ed.call("play", action="stop")
    await ed.call("delete_entities", scene=sid, entity="Bet")
    await ed.call("save_scene", scene=sid, path="scenes/Buttons")
