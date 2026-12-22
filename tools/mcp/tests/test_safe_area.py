"""Safe area (docs/superpowers/specs/2026-10-31-safe-area-design.md §9): the Game view's simulated
device feeds Screen.safeArea (canvas units) in Play and edit mode, a rotation fires one
onSafeAreaChanged, the Safe Area component drives a panel (create_ui type safe_area) whose
children stay inside the safe rectangle and whose driven RectTransform fields are refused,
extra insets shrink it, screenshots carry the device overlay and safe_area_in_image, HTML UI
env(safe-area-inset-top) is the live inset, get_play_state reports safe_area, and "none" means
zero insets.

Runs on an owned empty project with a 390 x 844 canvas (an iPhone 13 in points) fitted to the
width, so the iPhone 13's 141 / 102 pixel portrait insets are 47 / 34 canvas units.
"""

from harness import Editor
from htmlui_pixels import decode_png

EDITOR = {"create": True, "name": "Safe Area"}
CI = True

CANVAS = (390, 844)
IPHONE_13 = {"width": 1170, "height": 2532, "portrait": (0, 141, 0, 102), "landscape": (141, 0, 141, 63)}

COUNTER = """---@class SafeCounter : ScriptInstance
local SafeCounter = { properties = {} }
function SafeCounter:init()
    safeEvents = 0
    RegisterEngineEvent(self, "onSafeAreaChanged")
end
function SafeCounter:onSafeAreaChanged() safeEvents = safeEvents + 1 end
return SafeCounter
"""

HTML = """<!DOCTYPE html>
<html>
<head><link rel="stylesheet" href="safe.css"></head>
<body><div id="hud"><div id="coins">0</div></div></body>
</html>
"""
CSS = """html, body { margin: 0; }
#hud { padding-top: env(safe-area-inset-top); }
#coins { height: 20px; }
"""

S: dict = {}


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        return S
    S.clear()
    S["ed"] = ed
    await ed.call("set_project_settings", values={"graphics.canvas_width": CANVAS[0], "graphics.canvas_height": CANVAS[1],
                                                  "graphics.scaling_mode": "fit_width"})
    made = await ed.call("create_scene", name="SafeMain", type="UI", path="scenes/SafeMain")
    S["scene"] = made["scene"]["id"]
    # a white background: the overlay's black corners show on it
    await ed.call("create_ui", scene=S["scene"], root={"type": "image", "name": "Background", "color": [1, 1, 1, 1],
                                                       "layout": {"anchor": "stretch"}})
    ui = await ed.call("create_ui", scene=S["scene"], root={
        "type": "safe_area", "name": "Safe",
        "children": [{"type": "button", "name": "Pause", "text": "II",
                      "layout": {"anchor": "top_right", "size": [60, 40], "position": [-8, 8]}}]})
    S["safe"] = ui["root"]["id"]
    ent = await ed.call("create_entity", scene=S["scene"], type="empty", name="Counter")
    await ed.call("create_script", kind="lua", name="SafeCounter", content=COUNTER, scene=S["scene"], entity=ent["entity_id"])
    await ed.call("save_scene", scene=S["scene"])
    return S


async def lua(ed: Editor, code: str, **args):
    return (await ed.call("eval_lua", code=code, **args))["values"]


def expected_safe(view: dict, insets: tuple, device: tuple) -> list:
    """Screen.safeArea for the Game view's render size: the device's insets scaled to the render
    pixels (rounded, as the Game view pushes them) and fitted to the canvas width."""
    rw, rh = view["render_size"]
    dw, dh = device
    left, top, right, bottom = (round(insets[0] * rw / dw), round(insets[1] * rh / dh),
                                round(insets[2] * rw / dw), round(insets[3] * rh / dh))
    k = CANVAS[0] / rw
    ch = rh * k
    return [left * k, top * k, CANVAS[0] - (left + right) * k, ch - (top + bottom) * k]


def edit_expected(insets: tuple, device: tuple) -> list:
    """Screen.safeArea in edit mode: in the canvas a Play on the device has (#610: Fit Width, the
    project canvas's width at the device's aspect), each edge at that Play's scale."""
    dw, dh = device
    k = CANVAS[0] / dw
    left, top, right, bottom = (v * k for v in insets)
    return [left, top, CANVAS[0] - left - right, dh * CANVAS[0] // dw - top - bottom]


async def settled_view(ed: Editor, view: dict, aspect: float) -> dict:
    """The Game view's settings once it renders at the aspect it was given: the edit-mode canvas and
    safe area follow its render size, which the window takes in a frame it draws (wait for the state)."""
    for _ in range(60):
        rw, rh = view["render_size"]
        if rh and abs(rw / rh - aspect) < 0.01:
            return view
        await ed.call("screenshot", view="game", max_width=64)
        view = await ed.call("configure_game_view")
    ed.fail(f"the Game view never rendered at aspect {aspect:.3f}: {view['render_size']}")
    return view


def edit_canvas(view: dict) -> list:
    """The whole edit-mode canvas of the Game view's render size, as a safe area without insets."""
    rw, rh = view["render_size"]
    return [0, 0, CANVAS[0], rh * CANVAS[0] // rw]


def near(ed: Editor, got, want, what: str, tolerance: float = 1.0):
    ed.check(len(got) == len(want) and all(abs(a - b) <= tolerance for a, b in zip(got, want)),
             f"{what}: {got}, expected {want}")


def rect_values(rect) -> list:
    if isinstance(rect, dict):
        return [rect["x"], rect["y"], rect["width"], rect["height"]]
    return list(rect)


async def test_device_safe_area_play_rotation_and_event(ed: Editor):
    s = await setup(ed)
    view = await ed.call("configure_game_view", device="iphone_13", orientation="portrait")
    view = await settled_view(ed, view, IPHONE_13["width"] / IPHONE_13["height"])
    ed.check_in("custom", view["devices"])
    near(ed, view["safe_area"], edit_expected(IPHONE_13["portrait"], (IPHONE_13["width"], IPHONE_13["height"])),
         "edit mode: the project canvas laid out as on the phone", 1.5)
    near(ed, view["safe_area"], [0, 47, 390, 763], "about the iPhone 13's 47 / 34 points", 1.5)
    try:
        await ed.call("play", action="start", scene=s["scene"])
        await ed.call("wait", frames=5)
        # the Game view shows the game now: its size is the device's aspect
        view = await ed.call("configure_game_view")
        portrait = expected_safe(view, IPHONE_13["portrait"], (IPHONE_13["width"], IPHONE_13["height"]))
        safe = await lua(ed, "local r = Screen.safeArea; return {r.x, r.y, r.width, r.height}")
        near(ed, safe[0], portrait, "Screen.safeArea in Play", 1.5)
        insets = await lua(ed, "local i = Screen.safeAreaInsets; return {i.left, i.top, i.right, i.bottom}")
        near(ed, insets[0], [0, 47, 0, 34], "Screen.safeAreaInsets", 1.0)
        cutouts = await lua(ed, "return #Screen.cutouts")
        ed.check_eq(cutouts, [1], "the notch is a cutout")
        await lua(ed, "safeEvents = 0")

        # rotate the phone while playing: the values swap, one event
        view = await ed.call("configure_game_view", orientation="landscape_left")
        await ed.call("wait", frames=5)
        landscape = expected_safe(view, IPHONE_13["landscape"], (IPHONE_13["height"], IPHONE_13["width"]))
        safe = await lua(ed, "local r = Screen.safeArea; return {r.x, r.y, r.width, r.height}")
        near(ed, safe[0], landscape, "Screen.safeArea in landscape", 1.0)
        ed.check(safe[0][0] > 10 and abs(safe[0][1]) < 0.01, f"landscape: the notch on the left, nothing on top: {safe}")
        ed.check_eq(await lua(ed, "return safeEvents"), [1], "one onSafeAreaChanged for the rotation")

        state = (await ed.call("get_play_state"))["safe_area"]
        ed.check_eq(state["device"], "iphone_13")
        near(ed, state["rect"], landscape, "get_play_state.safe_area.rect", 1.0)
        ed.check_eq(state["extra"], [0, 0, 0, 0])
    finally:
        await ed.call("play", action="stop")
        await ed.call("configure_game_view", device="iphone_13", orientation="portrait")


async def test_safe_area_component_drives_the_panel(ed: Editor):
    s = await setup(ed)
    await ed.call("configure_game_view", device="iphone_13", orientation="portrait")
    # edit mode: what the view shows follows the simulated device (the live component)...
    await ed.call("screenshot", view="game", max_width=64)
    shown = (await lua(ed, "local r = object('Safe', 'RectTransform'); "
                           "return {r.anchorPointLeft, r.anchorPointTop, r.anchorPointRight, r.anchorPointBottom}",
                       scene=s["scene"], allow_edit_mode=True))[0]
    ed.check(abs(shown[1] - 47 / 844) < 0.003, f"shown: top anchor at the notch: {shown}")
    ed.check(abs(shown[3] - (844 - 34) / 844) < 0.003, f"shown: bottom anchor at the home bar: {shown}")
    ed.check(shown[0] == 0 and shown[2] == 1, f"shown: no side insets: {shown}")
    # ...while the stored values (get_entity, a save) are the panel's without the device: the Safe Area
    # component drives them, they are not data (deliberate change: get_entity showed the device's until #997)
    got = await ed.call("get_entity", scene=s["scene"], entity="Safe", components=["recttransform", "safearea"])
    rect = got["components"]["recttransform"]
    stored = [float(rect_value(got, f"anchorPoint{edge}")) for edge in ("Left", "Top", "Right", "Bottom")]
    ed.check_eq(stored, [0, 0, 1, 1], f"stored without the insets: {rect}")
    ed.check("safearea" in got["components"], f"the component is listed: {list(got['components'])}")

    # driven fields are refused, the component's own fields are not
    bad = await ed.call_raw("set_properties", {"scene": s["scene"], "entity": "Safe", "values": {"recttransform": {"width": 10}}})
    ed.check(bad.is_error and "driven by the Safe Area component" in bad.text, bad.text)
    bad = await ed.call_raw("set_rect_layout", {"scene": s["scene"], "items": [{"entity": "Safe", "anchor": "center"}]})
    ed.check(bad.is_error and "driven by the Safe Area component" in bad.text, bad.text)
    await ed.call("set_properties", scene=s["scene"], entity="Safe", values={"safearea": {"left": False}})
    await ed.call("set_properties", scene=s["scene"], entity="Safe", values={"safearea": {"left": True}})
    bad = await ed.call_raw("create_ui", {"scene": s["scene"], "root": {"type": "safe_area", "layout": {"anchor": "center"}}})
    ed.check(bad.is_error and "laid out by its Safe Area component" in bad.text, bad.text)

    try:
        await ed.call("play", action="start", scene=s["scene"])
        await ed.call("wait", frames=5)
        box = await lua(ed, "local b = object('Safe/Pause', 'RectTransform'); local p = b:getWorldPosition(); "
                            "return {p.x, p.y, b.width, b.height}")
        x, y, w, h = box[0]
        safe = await lua(ed, "local r = Screen.safeArea; return {r.x, r.y, r.width, r.height}")
        sx, sy, sw, sh = safe[0]
        ed.check(x >= sx - 0.5 and x + w <= sx + sw + 0.5 and y >= sy - 0.5 and y + h <= sy + sh + 0.5,
                 f"the top-right button keeps inside the safe area: button {box[0]}, safe {safe[0]}")
        ed.check(abs(y - (sy + 8)) <= 1, f"8 below the notch: y {y}, safe top {sy}")

        # a banner at the bottom: the panel shrinks by it
        before = await lua(ed, "return object('Safe', 'RectTransform').height")
        await lua(ed, "Screen.setExtraInsets(0, 0, 0, 50)")
        await ed.call("wait", frames=3)
        after = await lua(ed, "return object('Safe', 'RectTransform').height")
        ed.check(abs((before[0] - after[0]) - 50) <= 1, f"the panel is 50 shorter: {before} -> {after}")
        state = (await ed.call("get_play_state"))["safe_area"]
        ed.check_eq(state["extra"], [0, 0, 0, 50])
        bad = await ed.call_raw("eval_lua", {"code": "Screen.setExtraInsets(0, 0, 0, 'x')"})
        ed.check(bad.is_error and "must be a number" in bad.text, bad.text)
        bad = await ed.call_raw("eval_lua", {"code": "Screen.setExtraInsets(0, 0, 0, 1, 'inches')"})
        ed.check(bad.is_error and "canvas" in bad.text, bad.text)
    finally:
        await ed.call("play", action="stop")
    # Play stop clears the extras
    state = (await ed.call("get_play_state"))["safe_area"]
    ed.check_eq(state["extra"], [0, 0, 0, 0], "extras end with the Play")


async def test_screenshot_overlay_and_safe_area_in_image(ed: Editor):
    s = await setup(ed)
    await ed.call("configure_game_view", device="iphone_13", orientation="portrait", device_overlay=True)
    shot = await ed.call_raw("screenshot", {"view": "game", "max_width": 300})
    ed.check(not shot.is_error and shot.images, shot.text)
    info = shot.structured
    ed.check_eq(info.get("device"), "iphone_13")
    safe = info["safe_area_in_image"]
    width, height, ch, rows = decode_png(shot.images[0][0])
    ed.check(abs(safe["y"] / height - 141 / 2532) < 0.01, f"safe top in the image: {safe}, image {width}x{height}")
    corner = rows[0][0:3]
    ed.check(max(corner) < 10, f"the rounded corner is black: {list(corner)}")
    middle = rows[height // 2][(width // 2) * ch:(width // 2) * ch + 3]
    ed.check(min(middle) > 200, f"the white background shows in the middle: {list(middle)}")
    notch = rows[2][(width // 2) * ch:(width // 2) * ch + 3]
    ed.check(max(notch) < 10, f"the notch is black: {list(notch)}")

    plain = await ed.call_raw("screenshot", {"view": "game", "max_width": 300, "device_overlay": False})
    _, _, ch2, rows2 = decode_png(plain.images[0][0])
    ed.check(min(rows2[0][0:3]) > 200, f"no overlay: the corner shows the game: {list(rows2[0][0:3])}")
    ed.check("safe_area_in_image" in plain.structured, "safe_area_in_image without the overlay too")

    # Device Overlay off, Safe Area outline on: only the outline is drawn
    await ed.call("configure_game_view", device_overlay=False, safe_area_outline=True)
    try:
        outlined = await ed.call_raw("screenshot", {"view": "game", "max_width": 0})
        ed.check(not outlined.is_error and outlined.images, outlined.text)
        ed.check_eq(outlined.structured.get("device_overlay"), False, "the screen is not drawn")
        w3, h3, ch3, rows3 = decode_png(outlined.images[0][0])
        ed.check(min(rows3[0][0:3]) > 200, f"no corner: {list(rows3[0][0:3])}")
        notch3 = rows3[2][(w3 // 2) * ch3:(w3 // 2) * ch3 + 3]
        ed.check(min(notch3) > 200, f"no notch without the device overlay: {list(notch3)}")
        top = round(outlined.structured["safe_area_in_image"]["y"])
        greens = sum(1 for x in range(w3) for y in (top - 1, top, top + 1) if 0 <= y < h3
                     and rows3[y][x * ch3 + 1] > 200 and rows3[y][x * ch3] < 60 and rows3[y][x * ch3 + 2] < 60)
        ed.check(greens > w3 // 4, f"the dashed green outline along the safe top ({greens} green pixels)")
    finally:
        await ed.call("configure_game_view", device_overlay=True, safe_area_outline=False)


async def test_html_env_is_the_live_inset(ed: Editor):
    s = await setup(ed)
    (ed.project / "assets/ui").mkdir(parents=True, exist_ok=True)
    (ed.project / "assets/ui/safe.html").write_text(HTML)
    (ed.project / "assets/ui/safe.css").write_text(CSS)
    made = await ed.call("create_ui_document", scene=s["scene"], html="assets/ui/safe.html")
    doc = made["entity"]["id"]
    await ed.call("configure_game_view", device="iphone_13", orientation="portrait")

    async def padding_top() -> float:
        r = await ed.call("inspect_ui", scene=s["scene"], entity=doc, selector="#hud", detail="full", styles=["padding-top"])
        styles = {x["property"]: x for x in r["details"][0]["styles"]}
        return float(str(styles["padding-top"]["value"]).replace("px", ""))

    top = await padding_top()
    ed.check(abs(top - 47) <= 1, f"edit mode: env(safe-area-inset-top) is the notch's 47 px: {top}")
    try:
        await ed.call("play", action="start", scene=s["scene"])
        await ed.call("wait", frames=5)
        top = await padding_top()
        ed.check(abs(top - 47) <= 1, f"Play: {top}")
        await lua(ed, "Screen.setExtraInsets(0, 10, 0, 0)")
        await ed.call("wait", frames=3)
        top = await padding_top()
        ed.check(abs(top - 57) <= 1, f"the extra inset shows without a reload: {top}")
    finally:
        await ed.call("play", action="stop")


async def test_custom_device_and_none(ed: Editor):
    s = await setup(ed)
    # a resolution preset is a size without insets; a device's screen wins over it
    view = await settled_view(ed, await ed.call("configure_game_view", device="none", resolution="1080x2400"), 1080 / 2400)
    near(ed, view["safe_area"], edit_canvas(view), "a resolution preset: no insets", 0.01)
    view = await ed.call("configure_game_view", custom_device={"width": 1000, "height": 2000, "dpi": 420,
                                                              "insets": {"top": 200, "bottom": 100}, "corner_radius": 50})
    ed.check_eq(view["device"], "custom")
    ed.check_eq(view["custom_device"]["insets"]["top"], 200)
    ed.check_eq(view["custom_device"]["dpi"], 420)
    ed.check_eq(view["render_size"], [1000, 2000])
    expected = edit_expected((0, 200, 0, 100), (1000, 2000))
    near(ed, view["safe_area"], expected, "the custom device's safe area", 1.5)
    bad = await ed.call_raw("configure_game_view", {"custom_device": {"width": "wide"}})
    ed.check(bad.is_error and "custom_device" in bad.text, bad.text)
    try:
        await ed.call("play", action="start", scene=s["scene"])
        await ed.call("wait", frames=3)
        ed.check_eq(await lua(ed, "return Screen.dpi"), [420], "the custom device's dpi is Screen.dpi")
    finally:
        await ed.call("play", action="stop")

    view = await ed.call("configure_game_view", device="none", resolution="free")
    near(ed, view["safe_area"], edit_canvas(view), "no device: the whole canvas", 0.01)
    try:
        await ed.call("play", action="start", scene=s["scene"])
        await ed.call("wait", frames=3)
        insets = await lua(ed, "return Screen.safeAreaInsets:isZero(), #Screen.cutouts, tostring(Screen.extraInsets)")
        ed.check_eq(insets, [True, 0, "EdgeInsets(0, 0, 0, 0)"])
        ed.check_eq((await ed.call("get_play_state"))["safe_area"]["device"], None)
    finally:
        await ed.call("play", action="stop")


DEVICE_HTML = """<!DOCTYPE html>
<html><head><link rel="stylesheet" href="device.css"></head>
<body><div id="bar"></div></body></html>
"""
DEVICE_CSS = """html, body { margin: 0; }
#bar { position: absolute; left: 0; right: 0; bottom: 0; height: 40px; background-color: #ff0000; }
"""


async def test_edit_mode_document_lays_out_at_the_game_view_canvas(ed: Editor):
    """#610 (WS55): outside Play a UI Document lays out at the canvas a Play on the Game view's resolution
    has (Fit Width: 390 x 866 on 1080 x 2400), as the Game view shows it: a bar at bottom: 0 is in the
    edit-mode screenshot, not cut off below a 390 x 844 project canvas."""
    s = await setup(ed)
    (ed.project / "assets" / "ui").mkdir(parents=True, exist_ok=True)
    (ed.project / "assets" / "ui" / "device.html").write_text(DEVICE_HTML, encoding="utf-8")
    (ed.project / "assets" / "ui" / "device.css").write_text(DEVICE_CSS, encoding="utf-8")
    ent = await ed.call("create_entity", scene=s["scene"], type="ui_document", name="Device")
    await ed.call("set_properties", scene=s["scene"], entity=ent["entity_id"], values={"uidocument": {"filename": "assets/ui/device.html"}})
    try:
        view = await settled_view(ed, await ed.call("configure_game_view", device="none", resolution="1080x2400"), 1080 / 2400)
        height = edit_canvas(view)[3]
        ed.check(abs(height - 866) <= 2, f"a 1080 x 2400 view: {view['render_size']}")
        r = await ed.call("inspect_ui", scene=s["scene"], entity="Device", selector="#bar", depth=0)
        ed.check_eq(r["document"]["viewport"], [390, height], f"the edit-mode layout is the Play canvas: {r['document']}")
        ed.check_eq([round(v) for v in r["elements"][0]["box"]], [0, height - 40, 390, 40], f"the bar sits at its bottom: {r['elements'][0]}")
        shot = await ed.call_raw("screenshot", {"view": "game", "scene": s["scene"], "max_width": 270})
        ed.check(not shot.is_error and shot.images, shot.text[:300])
        (ed.scratch.root / "edit-mode-1080x2400.png").write_bytes(shot.images[0][0])
        width, height, ch, rows = decode_png(shot.images[0][0])
        bottom = rows[height - 3][(width // 2) * ch:(width // 2) * ch + 3]
        ed.check(bottom[0] > 200 and bottom[1] < 60 and bottom[2] < 60, f"the red bar is at the image's bottom edge: {list(bottom)}")
    finally:
        await ed.call("configure_game_view", device="none", resolution="free")
        await ed.call("delete_entities", scene=s["scene"], entities=[ent["entity_id"]])


async def test_hidden_game_view_takes_a_fixed_resolution_at_once(ed: Editor):
    """#1064: a fixed resolution is the Game view's size as soon as it is set, with its tab behind the Scene tab
    (a headless editor's) and no Play: the reply's sizes and an edit-mode UI Document's layout are the new
    resolution's, not the size the tab last drew."""
    s = await setup(ed)
    (ed.project / "assets" / "ui").mkdir(parents=True, exist_ok=True)
    (ed.project / "assets" / "ui" / "device.html").write_text(DEVICE_HTML, encoding="utf-8")
    (ed.project / "assets" / "ui" / "device.css").write_text(DEVICE_CSS, encoding="utf-8")
    ent = await ed.call("create_entity", scene=s["scene"], type="ui_document", name="Hidden")
    await ed.call("set_properties", scene=s["scene"], entity=ent["entity_id"], values={"uidocument": {"filename": "assets/ui/device.html"}})
    try:
        # the tab draws once at another size, then goes behind the Scene tab
        await settled_view(ed, await ed.call("configure_game_view", device="none", resolution="1170x2000"), 1170 / 2000)
        await ed.call("focus_window", window="scene", scene=s["scene"])
        view = await ed.call("configure_game_view", device="none", resolution="1080x2400")
        ed.check(not view["visible"], f"the Game tab is hidden: {view}")
        ed.check_eq((view["view_size"], view["render_size"]), ([1080, 2400], [1080, 2400]), "the size in effect now")
        r = await ed.call("inspect_ui", scene=s["scene"], entity="Hidden", selector="#bar", depth=0)
        ed.check_eq(r["document"]["viewport"], [390, 866], f"edit mode lays out at the new canvas: {r['document']}")
        # the reporter's damage: a UI scene saved now stores its layout at the project canvas (#1034), from no stale view
        await ed.call("save_scene", scene=s["scene"])
        got = await ed.call("get_entity", scene=s["scene"], entity="Background", components=["recttransform"])
        ed.check_eq((rect_value(got, "width"), rect_value(got, "height"), got.get("layout_canvas")), (390, 844, [390, 844]),
                    f"the saved layout: {got}")
        # "free" with the tab hidden keeps the last size until the tab draws again (the view's own size needs a draw)
    finally:
        await ed.call("configure_game_view", device="none", resolution="free")
        await ed.call("delete_entities", scene=s["scene"], entities=[ent["entity_id"]])


def rect_value(got: dict, key: str):
    value = got["components"]["recttransform"][key]
    return value["value"] if isinstance(value, dict) and "value" in value else value


async def test_saved_layout_is_the_project_canvas(ed: Editor):
    """#610 follow-up (#646): the Game view lays a stretched element out at its own canvas, but the scene file,
    get_entity and a prefab made from it hold its layout at the project canvas (390 x 844): the same bytes at two
    Game view sizes, and the prefab instance gains no override."""
    s = await setup(ed)
    await ed.call("create_ui", scene=s["scene"], root={"type": "image", "name": "Stretch", "color": [0, 0, 1, 1],
                                                       "layout": {"anchor": "stretch"}})
    await ed.call("create_prefab", scene=s["scene"], entity="Stretch", path="prefabs/Stretch.prefab")
    scene_file = ed.project / "scenes" / "SafeMain.scene"
    texts = []
    try:
        for resolution, aspect in (("1080x2400", 1080 / 2400), ("1170x2000", 1170 / 2000)):
            view = await settled_view(ed, await ed.call("configure_game_view", device="none", resolution=resolution), aspect)
            ed.check(edit_canvas(view)[3] != 844, f"the view's canvas is not the project's: {view['render_size']}")
            await ed.call("save_scene", scene=s["scene"])
            texts.append(scene_file.read_text(encoding="utf-8"))
            got = await ed.call("get_entity", scene=s["scene"], entity="Stretch", components=["recttransform"])
            ed.check_eq((rect_value(got, "width"), rect_value(got, "height"), got.get("layout_canvas")), (390, 844, [390, 844]),
                        f"get_entity reads the stored layout at {resolution}")
            info = await ed.call("get_prefab_info", scene=s["scene"], entity="Stretch")
            ed.check_eq(info.get("overrides", []), [], f"no override at {resolution}")
        ed.check(texts[0] == texts[1], "the saved scene does not depend on the Game view's size")
        prefab = (ed.project / "prefabs" / "Stretch.prefab").read_text(encoding="utf-8")
        ed.check("height: 844" in prefab, "the prefab holds the project canvas layout")
        # the tools that write values work in that layout too, and say so (#691 follow-up)
        laid = await ed.call("set_rect_layout", scene=s["scene"], items=[{"entity": "Stretch", "anchor": "stretch"}])
        ed.check_eq((laid["items"][0]["layout"]["size"], laid.get("layout_canvas")), ([390, 844], [390, 844]),
                    f"set_rect_layout reads back the stored layout: {laid}")
        made = await ed.call("create_ui", scene=s["scene"], root={"type": "image", "name": "Corner", "layout": {"anchor": "bottom_left", "size": [10, 10]}})
        ed.check_eq(made.get("layout_canvas"), [390, 844], f"create_ui says its canvas: {made}")
        await ed.call("delete_entities", scene=s["scene"], entity="Corner")
    finally:
        await ed.call("configure_game_view", device="none", resolution="free")
        await ed.call("delete_entities", scene=s["scene"], entity="Stretch")
        await ed.call("save_scene", scene=s["scene"])


async def stored_layout_ms(ed: Editor) -> tuple:
    """Median ms per frame of the stored-layout re-layouts and of the whole frame, over 60 frames."""
    capture = await ed.call("capture_profile", frames=60, gpu=False)
    stored = await ed.call("get_cpu_profile", capture_id=capture["capture_id"], view="flat", frame="median", filter="UI Stored Layout")
    frame = await ed.call("get_cpu_profile", capture_id=capture["capture_id"], view="flat", frame="median", filter="Frame")
    stored_ms = stored["rows"][0]["total_ms"] if stored.get("rows") else 0.0
    frame_ms = frame["rows"][0]["total_ms"] if frame.get("rows") else 0.0
    return stored_ms, frame_ms


async def test_inspector_stored_layout_cost(ed: Editor):
    """#610 follow-up (#691): the Inspector shows a selected UI element's stored values. Its cost with 300 UI
    elements in a scene whose Game view canvas differs from the project canvas, against nothing selected and
    against equal canvases (logged: the benchmark run on a quiet machine reads the [bench] lines). With
    nothing changing no frame re-lays the scene out: the stored values are kept until an edit, the
    selection or a canvas changes; nothing UI selected, or equal canvases, costs no re-layout at all."""
    s = await setup(ed)
    made = await ed.call("create_scene", name="ManyUi", type="UI", path="scenes/ManyUi")
    scene = made["scene"]["id"]
    nodes = [{"type": "text", "name": f"Row{i}", "text": f"Row {i}",
              "layout": {"anchor": "top_wide", "size": [0, 20], "position": [0, i * 2]}} for i in range(299)]
    await ed.call("create_ui", scene=scene, root={"type": "panel", "name": "List", "layout": {"anchor": "stretch"}, "children": nodes})
    await ed.call("select_scene", scene=scene)
    await ed.call("focus_window", window="inspector")
    results = {}
    try:
        for label, resolution, aspect, selection in (("differ, selected", "1080x2400", 1080 / 2400, ["List/Row0"]),
                                                     ("differ, none selected", "1080x2400", 1080 / 2400, []),
                                                     ("equal, selected", "390x844", 390 / 844, ["List/Row0"])):
            await settled_view(ed, await ed.call("configure_game_view", device="none", resolution=resolution), aspect)
            await ed.call("select_entities", scene=scene, entities=selection)
            results[label] = await stored_layout_ms(ed)
            print(f"[bench] Inspector stored layout, 300 UI elements, canvases {label}: {results[label][0]:.3f} ms re-layout, "
                  f"{results[label][1]:.3f} ms frame (median of 60)", flush=True)
        ed.check_eq(results["differ, selected"][0], 0.0, "selected, nothing changing: the stored layout is kept, no re-layout a frame")
        ed.check_eq(results["differ, none selected"][0], 0.0, "nothing UI selected: no re-layout")
        ed.check_eq(results["equal, selected"][0], 0.0, "equal canvases: no re-layout")
    finally:
        await ed.call("configure_game_view", device="none", resolution="free")
        await ed.call("select_scene", scene=s["scene"])


def stored_anchors(text: str, name: str) -> list:
    """anchorPointLeft/Top/Right/Bottom of the GameObject `name` as a .scene or .prefab file holds them."""
    block = text[text.index(f"name: {name}\n"):]
    return [float(block.split(f"anchorPoint{edge}: ")[1].split("\n")[0]) for edge in ("Left", "Top", "Right", "Bottom")]


async def test_device_safe_area_is_not_stored(ed: Editor):
    """A Safe Area panel's anchors are the simulated device's safe fractions while shown, but a save, a prefab
    and an instance's overrides hold the panel without them (the Safe Area component drives those fields
    at run time): the same file with and without a device, and no override (#997's follow-up)."""
    s = await setup(ed)
    await ed.call("create_ui", scene=s["scene"], root={"type": "safe_area", "name": "Banner"})
    await ed.call("create_prefab", scene=s["scene"], entity="Banner", path="prefabs/Banner.prefab")
    await ed.call("instantiate_prefab", scene=s["scene"], prefab="prefabs/Banner.prefab", name="BannerCopy")
    scene_file = ed.project / "scenes" / "SafeMain.scene"
    saved = {}
    try:
        for device in ("none", "iphone_13"):
            await ed.call("configure_game_view", **({"device": device, "orientation": "portrait"} if device != "none" else {"device": "none"}))
            await ed.call("screenshot", view="game", max_width=64)
            if device == "iphone_13":
                shown = (await lua(ed, "return object('Banner', 'RectTransform').anchorPointTop", scene=s["scene"],
                                   allow_edit_mode=True))[0]
                ed.check(abs(shown - 47 / 844) < 0.003, f"shown at the notch: {shown}")
            await ed.call("save_scene", scene=s["scene"])
            text = scene_file.read_text(encoding="utf-8")
            saved[device] = [stored_anchors(text, name) for name in ("Safe", "Banner")]
            info = await ed.call("get_prefab_info", scene=s["scene"], entity="BannerCopy")
            ed.check_eq(info.get("overrides", []), [], f"no override with device {device}: {info}")
            prefab = (ed.project / "prefabs" / "Banner.prefab").read_text(encoding="utf-8")
            ed.check_eq(stored_anchors(prefab, "Banner"), [0, 0, 1, 1], f"the prefab without the device's insets ({device})")
        ed.check_eq(saved["iphone_13"], saved["none"], f"the saved panels do not depend on the device: {saved}")
        ed.check_eq(saved["none"], [[0, 0, 1, 1], [0, 0, 1, 1]], f"stored without insets: {saved}")
    finally:
        await ed.call("configure_game_view", device="none", resolution="free")
        await ed.call("delete_entities", scene=s["scene"], entity="Banner")
        await ed.call("delete_entities", scene=s["scene"], entity="BannerCopy")
        await ed.call("save_scene", scene=s["scene"])
