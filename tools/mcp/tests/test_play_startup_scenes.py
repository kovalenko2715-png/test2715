"""Play's startup reads the scenes on the main thread, and agents' edits wait for it.

Project::runPlayStartup used to save the scenes, write their generated sources, make the runtime
copies and take the Play snapshot on its worker thread while the main thread kept changing them
(MCP edits, the other scenes' views making gizmos, a scene opened or created). That part now runs as
one main-thread task (Project::preparePlayStartup); the worker only builds shaders and C++ scripts.
While Play is starting (its scene LOADING) MCP refuses edits and project switches, with a message.
This plays a two-scene project (a child scene that starts active, both with Lua scripts, the child
open in its own tab) several times, stopping during the startup too.
"""

from __future__ import annotations

import difflib

from harness import Editor, find_key

EDITOR = {"create": True, "name": "Play Startup Scenes"}
CI = True

S: dict = {}


def probe_script(tag: str) -> str:
    return f"""local Probe = {{}}
function Probe:init()
    Log.print("{tag}-INIT")
end
return Probe
"""


async def batch_results(ed: Editor, calls: list[tuple[str, dict]]) -> list[dict]:
    return (await ed.batch(calls, stop_on_error=False))["results"]


async def test_edits_refused_while_play_starts(ed: Editor):
    child = (await ed.call("create_scene", name="StartupChild", type="3D"))["scene"]["id"]
    made = await ed.call("create_entity", scene=child, name="ChildProbe", type="cube", position=[0, 1, 0],
                         components=["Rigidbody"])
    await ed.call("create_script", kind="lua", name="ChildProbe", content=probe_script("CHILD"), scene=child,
                  entity=made["entity_id"])
    await ed.call("create_entity", scene=child, name="ChildLight", type="point_light", position=[0, 3, 0])
    await ed.call("save_scene", scene=child, path="StartupChild.scene")

    main = (await ed.call("create_scene", name="StartupMain", type="3D"))["scene"]["id"]
    made = await ed.call("create_entity", scene=main, name="MainProbe", type="cube", position=[2, 1, 0])
    await ed.call("create_script", kind="lua", name="MainProbe", content=probe_script("MAIN"), scene=main,
                  entity=made["entity_id"])
    await ed.call("set_child_scene", scene=main, child=child, start_active=True)
    await ed.call("save_scene", scene=main, path="StartupMain.scene")
    S.update(main=main, child=child)

    main, child = S["main"], S["child"]
    results = await batch_results(ed, [
        ("play", {"action": "start", "scene": main, "wait": False}),
        # in the same frame: the scene is LOADING
        ("create_entity", {"scene": child, "name": "TooEarly", "type": "cube"}),
        ("set_transform", {"scene": main, "entity": "MainProbe", "position": [5, 5, 5]}),
        ("open_project", {"path": str(ed.scratch.root / "no-such-project")}),
        ("eval_lua", {"code": "return 1", "allow_edit_mode": True}),
        # these only drive the game: not refused for the startup (they answer about it themselves)
        ("wait", {"frames": 1}),
        ("send_input", {"events": [{"type": "key", "key": "space"}]}),
        ("get_play_state", {}),
    ])
    try:
        ed.check(results[0]["ok"], f"play started: {results[0]}")
        job = find_key(results[0], "job_id") or results[0]["text"].split("job ")[1].split(")")[0]
        for item in results[1:3] + [results[4]]:
            ed.check(not item["ok"] and "is refused while Play mode is starting" in item["text"],
                     f"{item['tool']} refused while Play starts: {item}")
            ed.check(item["text"].startswith("This call") and f'get_job with job_id "{job}"' in item["text"],
                     f"{item['tool']}: neutral wording, the play job to poll: {item['text']}")
        # (a project switch is refused while any scene plays or starts)
        ed.check(not results[3]["ok"] and ("Play mode is starting" in results[3]["text"] or "playing" in results[3]["text"]),
                 f"open_project refused while Play starts: {results[3]}")
        for item in results[5:7]:
            ed.check("refused while Play mode is starting" not in item["text"], f"{item['tool']} not refused: {item}")
        ed.check(results[7]["ok"] and "loading" in results[7]["text"].lower(), f"still starting: {results[7]}")
        # joining the startup waits for it
        started = await ed.call("play", action="start", scene=main)
        ed.check_eq(started["state"], "playing", f"started: {started}")
    finally:
        await ed.call("play", action="stop")
    await ed.check_error("get_entity", {"scene": child, "entity": "TooEarly"})
    probe = await ed.call("get_entity", scene=main, entity="MainProbe")
    position = [round(v, 4) for v in find_key(probe, "position")]
    ed.check_eq(position, [2, 1, 0], "the refused move did nothing")
    # edits work again once stopped
    await ed.call("create_entity", scene=child, name="AfterStop", type="cube")
    await ed.call("delete_entities", scene=child, entity="AfterStop")


async def test_two_scene_play_repeats(ed: Editor):
    main, child = S["main"], S["child"]
    for cycle in range(4):
        # the child's own tab in front on odd cycles: its Scene view draws (and makes gizmos) while
        # the played scene starts
        await ed.call("focus_window", window="scene", scene=child if cycle % 2 else main)
        cursor = (await ed.call("read_console", limit=1))["next_cursor"]
        if cycle == 2:
            # stopped during the startup
            await ed.call("play", action="start", scene=main, wait=False)
            await ed.call("play", action="stop")
            continue
        await ed.call("play", action="start", scene=main, auto_pause=True, fixed_fps=60)
        try:
            await ed.call("wait", frames=2)
            logs = [e["message"] for e in (await ed.call("read_console", since=cursor))["entries"]]
            for tag in ("MAIN-INIT", "CHILD-INIT"):
                ed.check(any(tag in m for m in logs), f"cycle {cycle}: {tag} logged: {logs[-20:]}")
            # the child was created first (it comes first in the scene list): the played scene's
            # scripts still start first, then its child scenes', as the exported game's GameRunner does
            order = [tag for m in logs for tag in ("MAIN-INIT", "CHILD-INIT") if tag in m]
            ed.check_eq(order[:2], ["MAIN-INIT", "CHILD-INIT"], f"cycle {cycle}: the player's init order")
            listed = await ed.call_raw("list_runtime_entities", {})
            ed.check(not listed.is_error and "MainProbe" in listed.text, f"cycle {cycle}: it runs: {listed.text[:600]}")
        finally:
            await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)
        ed.check_eq((await ed.call("get_play_state"))["state"], "stopped")
    await ed.check_alive()
    for scene, name in ((main, "MainProbe"), (child, "ChildProbe"), (child, "ChildLight")):
        await ed.call("get_entity", scene=scene, entity=name)


CAMERA_PROBE = """local CameraProbe = {}
function CameraProbe:init()
    initCamera = self.scene.camera
end
return CameraProbe
"""


async def test_script_init_reads_the_main_camera(ed: Editor):
    # an export resolves the main camera before any script runs; Play read the Scene view's (#412)
    scene = (await ed.call("create_scene", name="CameraInit", type="3D"))["scene"]["id"]
    camera = (await ed.call("create_entity", scene=scene, type="camera", name="Main Camera", position=[0, 2, 8]))["entity_id"]
    await ed.call("set_main_camera", scene=scene, entity=camera)
    made = await ed.call("create_entity", scene=scene, name="CameraProbe", type="empty")
    await ed.call("create_script", kind="lua", name="CameraProbe", content=CAMERA_PROBE, scene=scene,
                  entity=made["entity_id"])
    await ed.call("save_scene", scene=scene, path="CameraInit.scene")
    await ed.call("play", action="start", scene=scene)
    try:
        ed.check_eq((await ed.call("eval_lua", code="return initCamera"))["values"], [camera])
    finally:
        await ed.call("play", action="stop")


SIZE_PROBE = """local SizeProbe = {}
local function sample(self, tag)
    local c = self.scene:getCanvasScaler().canvasSize
    table.insert(sizeLog, {tag, c.x, c.y, Engine.canvasWidth, Engine.canvasHeight})
end
function SizeProbe:init()
    sizeLog = {}
    RegisterEngineEvent(self, "onCanvasChanged")
    sample(self, "init")
end
function SizeProbe:start() sample(self, "start") end
function SizeProbe:onCanvasChanged() sample(self, "canvas") end
return SizeProbe
"""


PORTRAIT_LAYOUT = """local s = getScene('PortraitHud')
local function rect(name)
    local r = RectTransform(s, s:findEntity(name))
    return {r.width, r.height, r.anchorPointBottom}
end
local c = s:getCanvasScaler().canvasSize
local safe = Screen.safeArea
return {ui = {c.x, c.y}, canvas = {Engine.canvasWidth, Engine.canvasHeight}, backdrop = rect('Backdrop'),
        safe = rect('SafePanel'), screen_safe = {safe.width, safe.height}, holder = rect('HolderCopy'),
        nested = rect('NestedSafe'), seen = sizeLog}
"""


async def test_child_ui_scene_lays_out_for_the_play_resolution(ed: Editor):
    # #997: a child UI scene of a played scene, the Game view at a portrait resolution and the project
    # canvas landscape (Fit Width, the UI scaled with the screen size, Expand): its stretched panels
    # cover the portrait UI size from the first frames, not the landscape one, whichever view was in front
    await ed.call("set_project_settings", values={
        "graphics.canvas_width": 2784, "graphics.canvas_height": 1566, "graphics.scaling_mode": "fit_width",
        "graphics.ui_scale": {"mode": "scale_with_screen_size", "reference": [2784, 1566], "match_mode": "expand"}})
    try:
        hud = (await ed.call("create_scene", name="PortraitHud", type="UI", path="scenes/PortraitHud"))["scene"]["id"]
        await ed.call("create_ui", scene=hud, root={"type": "image", "name": "Backdrop", "color": [1, 0, 0, 1],
                                                    "layout": {"anchor": "stretch"}})
        await ed.call("create_ui", scene=hud, root={"type": "safe_area", "name": "SafePanel"})
        # as the reporter's HUD: a Safe Area panel inside a stretched prefab instance its script scales
        await ed.call("create_ui", scene=hud, root={"type": "image", "name": "Holder", "color": [0, 0, 1, 0.5],
                                                    "layout": {"anchor": "stretch"},
                                                    "children": [{"type": "safe_area", "name": "NestedSafe"}]})
        await ed.call("create_prefab", scene=hud, entity="Holder", path="prefabs/PortraitHolder.prefab")
        await ed.call("delete_entities", scene=hud, entity="Holder")
        await ed.call("instantiate_prefab", scene=hud, prefab="prefabs/PortraitHolder.prefab", name="HolderCopy")
        await ed.call("set_transform", scene=hud, entity="HolderCopy", scale=[0.8, 0.8, 1])
        # what a script of the child scene sees from its init on (the reporter's sizes come from there)
        probe = (await ed.call("create_entity", scene=hud, type="empty", name="SizeProbe"))["entity_id"]
        await ed.call("create_script", kind="lua", name="SizeProbe", content=SIZE_PROBE, scene=hud, entity=probe)
        await ed.call("save_scene", scene=hud)
        main = (await ed.call("create_scene", name="PortraitMain", type="3D"))["scene"]["id"]
        camera = (await ed.call("create_entity", scene=main, type="camera", name="Main Camera", position=[0, 2, 8]))["entity_id"]
        await ed.call("set_main_camera", scene=main, entity=camera)
        await ed.call("set_child_scene", scene=main, child=hud, start_active=True)
        await ed.call("save_scene", scene=main, path="PortraitMain.scene")

        def portrait(width, height):
            # Fit Width: the canvas 2784 wide at the view's aspect, and Expand's UI size the same
            return [2784, round(2784 * height / width)]

        results = {}
        for front in ("main", "hud", "switched"):
            await ed.call("focus_window", window="scene", scene=hud if front == "hud" else main)
            await ed.call("configure_game_view", resolution="2400x1080" if front == "switched" else "1080x2400")
            await ed.call("play", action="start", scene=main)
            try:
                if front == "switched":
                    await ed.call("wait", frames=2)
                    await ed.call("configure_game_view", resolution="1080x2400")
                await ed.call("wait", frames=3)
                results[front] = ((1080, 2400), (await ed.call("eval_lua", code=PORTRAIT_LAYOUT))["values"][0])
            finally:
                await ed.call("play", action="stop")

        # sizes changed in quick succession while playing, the main thread held between them (the
        # reporter's machine under load): each settles once frames have run
        await ed.call("play", action="start", scene=main)
        try:
            steps = ((720, 1560), (1080, 2400), (2400, 1080), (720, 1560), (1080, 1920), (720, 1560))
            for index, (width, height) in enumerate(steps):
                await ed.call("configure_game_view", resolution=f"{width}x{height}")
                await ed.call("eval_lua", code="local x = 0 for i = 1, 20000000 do x = x + i end return x > 0")
                if index % 2 == 0:
                    continue
                await ed.call("wait", frames=3)
                results[f"rapid{index}"] = ((width, height), (await ed.call("eval_lua", code=PORTRAIT_LAYOUT))["values"][0])
        finally:
            await ed.call("play", action="stop")

        # the reporter's sequence: a Play started landscape and turned portrait (right), then Play started
        # again, and restarted, with the view already portrait; also after a resize during that Play
        # For these long runs and the prefab cases below, draw at 1/4 width and height.
        # Fit Width and Expand keep the original logical sizes at the same aspect.
        await ed.call("configure_game_view", resolution="480x270")
        await ed.call("play", action="start", scene=main)
        try:
            await ed.call("wait", frames=3)
            await ed.call("configure_game_view", resolution="270x585")
            await ed.call("wait", frames=3)
            results["turned"] = ((270, 585), (await ed.call("eval_lua", code=PORTRAIT_LAYOUT))["values"][0])
        finally:
            await ed.call("play", action="stop")
        await ed.call("play", action="start", scene=main)
        try:
            await ed.call("wait", frames=3)
            results["again3"] = ((270, 585), (await ed.call("eval_lua", code=PORTRAIT_LAYOUT))["values"][0])
            await ed.call("wait", frames=27)
            results["again30"] = ((270, 585), (await ed.call("eval_lua", code=PORTRAIT_LAYOUT))["values"][0])
            await ed.call("play", action="restart")
            await ed.call("wait", frames=3)
            results["restart3"] = ((270, 585), (await ed.call("eval_lua", code=PORTRAIT_LAYOUT))["values"][0])
            await ed.call("configure_game_view", resolution="270x600@400")
            await ed.call("wait", frames=10)
            results["restart_resized"] = ((270, 600), (await ed.call("eval_lua", code=PORTRAIT_LAYOUT))["values"][0])
        finally:
            await ed.call("play", action="stop")

        for front, ((width, height), got) in results.items():
            expected = portrait(width, height)
            # (the game canvas is whole units: it may round down where the UI size has a fraction)
            for what in ("canvas", "ui", "backdrop", "safe"):
                ed.check(abs(got[what][0] - expected[0]) <= 1 and abs(got[what][1] - expected[1]) <= 1,
                         f"{front}: the {what} size is the view's: {results}")
            # a script reads the Play size from its init on, as in the exported game (whose window size is
            # known before any scene loads): never the Scene view's (#997)
            if front in ("main", "hud", "again3", "again30"):
                for tag, ui_w, ui_h, canvas_w, canvas_h in got["seen"]:
                    ed.check(abs(ui_w - expected[0]) <= 1 and abs(ui_h - expected[1]) <= 1 and abs(canvas_h - expected[1]) <= 1,
                             f"{front}: the child scene's script saw the Play size at {tag}: {got['seen']}")
            # the nested panel fills its scaled holder (no insets): its layout is the holder's
            ed.check(abs(got["nested"][0] - got["holder"][0]) <= 1 and abs(got["nested"][1] - got["holder"][1]) <= 1,
                     f"{front}: the nested Safe Area panel fills its holder: {results}")
    finally:
        await ed.call("configure_game_view", resolution="free")
        await ed.call("set_project_settings", values={"graphics.ui_scale": {"mode": "follow_game_canvas"}})


FRESH_LAYOUT = """local s = getScene('FreshHud')
local r = RectTransform(s, s:findEntity('Backdrop'))
local c = s:getCanvasScaler().canvasSize
return {ui = {c.x, c.y}, canvas = {Engine.canvasWidth, Engine.canvasHeight}, backdrop = {r.width, r.height}, seen = sizeLog}
"""


async def test_child_ui_scene_in_a_just_started_editor():
    # #997 as reported: a headless editor just started, its Game view at a portrait resolution and
    # never drawn, and Play started as the first call: the child UI scene and its scripts get the
    # Play size from their init on
    setup = Editor(create=True, keep=True, label="portrait-setup")
    async with setup as ed:
        await ed.call("set_project_settings", values={
            "graphics.canvas_width": 2784, "graphics.canvas_height": 1566, "graphics.scaling_mode": "fit_width",
            "graphics.ui_scale": {"mode": "scale_with_screen_size", "reference": [2784, 1566], "match_mode": "expand"}})
        hud = (await ed.call("create_scene", name="FreshHud", type="UI", path="scenes/FreshHud"))["scene"]["id"]
        await ed.call("create_ui", scene=hud, root={"type": "image", "name": "Backdrop", "color": [1, 0, 0, 1],
                                                    "layout": {"anchor": "stretch"}})
        probe = (await ed.call("create_entity", scene=hud, type="empty", name="SizeProbe"))["entity_id"]
        await ed.call("create_script", kind="lua", name="SizeProbe", content=SIZE_PROBE, scene=hud, entity=probe)
        await ed.call("save_scene", scene=hud)
        main = (await ed.call("create_scene", name="FreshMain", type="3D", path="scenes/FreshMain"))["scene"]["id"]
        camera = (await ed.call("create_entity", scene=main, type="camera", name="Main Camera", position=[0, 2, 8]))["entity_id"]
        await ed.call("set_main_camera", scene=main, entity=camera)
        await ed.call("set_child_scene", scene=main, child=hud, start_active=True)
        await ed.call("save_scene", scene=main)
        project = ed.project
    portrait = {"editor": {"game_view": {"resolution": {"name": "1080x2340", "width": 1080, "height": 2340}}}}
    fresh = Editor(project=project, keep=False, label="portrait-play", settings=portrait)
    try:
        async with fresh as played:
            await played.call("play", action="start", scene="FreshMain")
            try:
                await played.call("wait", frames=3)
                got = (await played.call("eval_lua", code=FRESH_LAYOUT))["values"][0]
            finally:
                await played.call("play", action="stop")
            expected = [2784, 6032]
            for what in ("canvas", "ui", "backdrop"):
                played.check(abs(got[what][0] - expected[0]) <= 1 and abs(got[what][1] - expected[1]) <= 1,
                             f"the {what} size is the Game view's: {got}")
            for tag, ui_w, ui_h, canvas_w, canvas_h in got["seen"]:
                played.check(abs(ui_w - expected[0]) <= 1 and abs(ui_h - expected[1]) <= 1 and abs(canvas_h - expected[1]) <= 1,
                             f"the child scene's script saw the Play size at {tag}: {got['seen']}")
    finally:
        setup.scratch.remove()


STRETCHED_SIZE = """local s = getScene('PrefabHud')
local function rect(name)
    local r = RectTransform(s, s:findEntity(name))
    return {r.width, r.height, r.anchorOffsetRight, r.anchorOffsetBottom}
end
local c = s:getCanvasScaler().canvasSize
return {ui = {c.x, c.y}, menu = rect('MenuCopy'), same = rect('SameCopy')}
"""

LABEL_SCRIPT = """local Label = { properties = { { name = "label", type = "string", default = "" } } }
return Label
"""


def stored_rect(text: str, name: str) -> dict:
    """width, height, anchorPoint* and anchorOffset* of the GameObject `name` (empty: the file's first, a
    prefab's root) as a scene or prefab file holds them."""
    block = text[text.index(f"name: {name}\n"):] if name else text
    keys = ["width", "height"] + [f"anchorPoint{e}" for e in ("Left", "Top", "Right", "Bottom")] + \
           [f"anchorOffset{e}" for e in ("Left", "Top", "Right", "Bottom")]
    return {key: float(block.split(f"{key}: ")[1].split("\n")[0]) for key in keys}


async def badge_offsets(ed: Editor, hud) -> list:
    got = await ed.call("get_entity", scene=hud, entity="MenuCopy/Badge", components=["recttransform"])
    rect = got["components"]["recttransform"]
    value = lambda key: rect[key]["value"] if isinstance(rect[key], dict) else rect[key]
    return [value(f"anchorOffset{e}") for e in ("Left", "Top", "Right", "Bottom")]


async def test_prefab_instance_saved_landscape_stays_stretched_in_portrait(ed: Editor):
    # #997 as the reporter's probe showed it: a stretched prefab instance root of a child UI scene, its
    # prefab saved at another UI size (3480x1566: an editor before #1139 saved at the Game view's, here a
    # project canvas 3480 wide) than the scene (2784x1566). Play in portrait laid it out at its saved height
    # for the whole session (the first layout turned the saved size into anchorOffsetBottom -4466), and a
    # save under the other orientation wrote it
    await ed.call("set_project_settings", values={
        "graphics.canvas_width": 2784, "graphics.canvas_height": 1566, "graphics.scaling_mode": "fit_width",
        "graphics.ui_scale": {"mode": "scale_with_screen_size", "reference": [2784, 1566], "match_mode": "expand"}})
    try:
        hud = (await ed.call("create_scene", name="PrefabHud", type="UI", path="scenes/PrefabHud"))["scene"]["id"]
        main = (await ed.call("create_scene", name="PrefabMain", type="3D", path="scenes/PrefabMain"))["scene"]["id"]
        camera = (await ed.call("create_entity", scene=main, type="camera", name="Main Camera", position=[0, 2, 8]))["entity_id"]
        await ed.call("set_main_camera", scene=main, entity=camera)
        await ed.call("set_child_scene", scene=main, child=hud, start_active=True)
        await ed.call("save_scene", scene=main)

        await ed.call("set_project_settings", values={"graphics.canvas_width": 3480})
        await ed.call("configure_game_view", resolution="600x270@400")
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        await ed.call("create_ui", scene=hud, root={
            "type": "image", "name": "Menu", "color": [0, 0, 0, 0.8], "layout": {"anchor": "stretch"},
            "children": [{"type": "safe_area", "name": "MenuSafe",
                          "children": [{"type": "image", "name": "Backdrop", "color": [0, 0, 1, 0.5], "layout": {"anchor": "stretch"}}]},
                         {"type": "image", "name": "Badge", "color": [1, 1, 0, 1], "layout": {"anchor": "center", "size": [200, 100]}}]})
        # stretched by custom anchors, as imported UI is (no preset: the layout keeps its offsets)
        await ed.call("eval_lua", scene=hud, allow_edit_mode=True, code=(
            "for _, name in ipairs({'Menu', 'Backdrop'}) do local r = RectTransform(scene, scene:findEntity(name)) "
            "r:setAnchorPoints(0, 0, 1, 1) r:setAnchorOffsets(0, 0, 0, 0) end return 1"))
        await ed.call("create_prefab", scene=hud, entity="Menu", path="prefabs/PrefabMenu.prefab")
        await ed.call("delete_entities", scene=hud, entity="Menu")
        await ed.call("instantiate_prefab", scene=hud, prefab="prefabs/PrefabMenu.prefab", name="MenuCopy")
        # a member moved in the instance: a position override, whose offsets follow from it
        await ed.call("set_transform", scene=hud, entity="MenuCopy/Badge", position=[300, 200, 0])
        await ed.call("set_project_settings", values={"graphics.canvas_width": 2784})
        await ed.call("configure_game_view", resolution="480x270")
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        # a second one saved at its prefab's own size, its root carrying a script property override
        await ed.call("create_ui", scene=hud, root={"type": "image", "name": "Same", "color": [0, 0, 0, 0.5]})
        await ed.call("eval_lua", scene=hud, allow_edit_mode=True, code=(
            "local r = RectTransform(scene, scene:findEntity('Same')) r:setAnchorPoints(0, 0, 1, 1) "
            "r:setAnchorOffsets(0, 0, 0, 0) return 1"))
        await ed.call("create_script", scene=hud, kind="lua", name="PortraitLabel", content=LABEL_SCRIPT, entity="Same")
        await ed.call("create_prefab", scene=hud, entity="Same", path="prefabs/PrefabSame.prefab")
        await ed.call("delete_entities", scene=hud, entity="Same")
        await ed.call("instantiate_prefab", scene=hud, prefab="prefabs/PrefabSame.prefab", name="SameCopy")
        await ed.call("set_script_properties", scene=hud, entity="SameCopy", values={"label": "copy"})
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        await ed.call("save_scene", scene=hud)
        moved = await badge_offsets(ed, hud)
        hud_file = ed.project / "scenes" / "PrefabHud.scene"
        prefab = stored_rect((ed.project / "prefabs" / "PrefabMenu.prefab").read_text(encoding="utf-8"), "")
        saved = stored_rect(hud_file.read_text(encoding="utf-8"), "MenuCopy")
        # the precondition: the instance root is saved at another size than its prefab
        ed.check(round(prefab["width"]) == 3480 and round(saved["width"]) == 2784 and round(saved["height"]) == 1566,
                 f"prefab {prefab}, instance {saved}")
        scene_text = hud_file.read_text(encoding="utf-8")
        ed.check("anchorPreset: NONE" in scene_text[scene_text.index("name: MenuCopy\n"):].split("\n  - type")[0],
                 "the instance root is stretched by custom anchors, no preset")
        same_prefab = stored_rect((ed.project / "prefabs" / "PrefabSame.prefab").read_text(encoding="utf-8"), "")
        same = stored_rect(scene_text, "SameCopy")
        ed.check(round(same_prefab["width"]) == round(same["width"]) and round(same_prefab["height"]) == round(same["height"]) == 1566,
                 f"the second instance is saved at its prefab's size: prefab {same_prefab}, instance {same}")
        await ed.call("close_scene", scene=hud)

        seen = {}
        # opened from disk and played at once in portrait (no Play before)
        await ed.call("configure_game_view", resolution="270x585")
        await ed.call("play", action="start", scene=main)
        try:
            await ed.call("wait", frames=3)
            seen["direct3"] = (await ed.call("eval_lua", code=STRETCHED_SIZE))["values"][0]
            await ed.call("wait", frames=27)
            seen["direct30"] = (await ed.call("eval_lua", code=STRETCHED_SIZE))["values"][0]
        finally:
            await ed.call("play", action="stop")
        # a Play started landscape and turned portrait, then Play and a restart with the view portrait
        await ed.call("configure_game_view", resolution="480x270")
        await ed.call("play", action="start", scene=main)
        try:
            await ed.call("wait", frames=3)
            await ed.call("configure_game_view", resolution="270x585")
            await ed.call("wait", frames=40)
            seen["turned"] = (await ed.call("eval_lua", code=STRETCHED_SIZE))["values"][0]
        finally:
            await ed.call("play", action="stop")
        await ed.call("play", action="start", scene=main)
        try:
            await ed.call("wait", frames=3)
            seen["portrait3"] = (await ed.call("eval_lua", code=STRETCHED_SIZE))["values"][0]
            await ed.call("wait", frames=27)
            seen["portrait30"] = (await ed.call("eval_lua", code=STRETCHED_SIZE))["values"][0]
            await ed.call("play", action="restart")
            await ed.call("wait", frames=3)
            seen["restart3"] = (await ed.call("eval_lua", code=STRETCHED_SIZE))["values"][0]
        finally:
            await ed.call("play", action="stop")
        for when, got in seen.items():
            for name in ("menu", "same"):
                ed.check(abs(got[name][0] - got["ui"][0]) <= 1 and abs(got[name][1] - got["ui"][1]) <= 1
                         and got[name][2] == 0 and got[name][3] == 0,
                         f"{when}: the stretched instance {name} covers the UI ({got['ui']}): {seen}")

        # opened with the view portrait, laid out and saved: the file keeps the instance's offsets, and
        # the moved member its place
        hud = (await ed.call("open_scene", scene="scenes/PrefabHud.scene"))["scene"]["id"]
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        await ed.call("wait", frames=3)
        await ed.call("save_scene", scene=hud)
        resaved = stored_rect(hud_file.read_text(encoding="utf-8"), "MenuCopy")
        ed.check_eq([resaved[f"anchorOffset{e}"] for e in ("Left", "Top", "Right", "Bottom")], [0, 0, 0, 0],
                    f"the resave under portrait keeps the instance's offsets: {resaved}")
        ed.check_eq(await badge_offsets(ed, hud), moved, "the moved member keeps its place")
    finally:
        await ed.call("configure_game_view", resolution="free")
        await ed.call("set_project_settings", values={"graphics.ui_scale": {"mode": "follow_game_canvas"}})


KEEPER_SCRIPT = """local Keeper = {}
function Keeper:init()
    DontDestroyOnLoad(self.gameObject)
    -- the canvas the persistent scene lays its first update out in (an edit pending at the move converts there)
    local c = SceneManager.persistentScene:getCanvasScaler().canvasSize
    keeperInitUi = {c.x, c.y}
end
return Keeper
"""

PERSISTED_SIZE = """local s = SceneManager.persistentScene
local r = RectTransform(s, s:findEntity('KeeperCopy'))
local c = s:getCanvasScaler().canvasSize
return {ui = {c.x, c.y}, keeper = {r.width, r.height, r.anchorOffsetRight, r.anchorOffsetBottom}, init_ui = keeperInitUi}
"""


async def test_persisted_instance_root_stays_stretched(ed: Editor):
    # #1100: a stretched prefab instance root (custom anchors) of a child UI scene that its script moves
    # into the persistent scene at init, in a real-time Play. Its saved size (another UI size than the
    # Play's: here saved with the project canvas 3480 wide) was turned into anchor offsets at the persistent
    # scene's first layout (#997's bake), and the root stayed at its saved width for the session
    await ed.call("set_project_settings", values={
        "graphics.canvas_width": 2784, "graphics.canvas_height": 1566, "graphics.scaling_mode": "fit_width",
        "graphics.ui_scale": {"mode": "scale_with_screen_size", "reference": [2784, 1566], "match_mode": "expand"}})
    try:
        hud = (await ed.call("create_scene", name="KeepHud", type="UI", path="scenes/KeepHud"))["scene"]["id"]
        main = (await ed.call("create_scene", name="KeepMain", type="3D", path="scenes/KeepMain"))["scene"]["id"]
        camera = (await ed.call("create_entity", scene=main, type="camera", name="Main Camera", position=[0, 2, 8]))["entity_id"]
        await ed.call("set_main_camera", scene=main, entity=camera)
        await ed.call("set_child_scene", scene=main, child=hud, start_active=True)
        await ed.call("save_scene", scene=main)

        await ed.call("set_project_settings", values={"graphics.canvas_width": 3480})
        await ed.call("configure_game_view", resolution="600x270@400")
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        await ed.call("create_ui", scene=hud, root={"type": "image", "name": "Keeper", "color": [0, 0, 0, 0.5]})
        await ed.call("eval_lua", scene=hud, allow_edit_mode=True, code=(
            "local r = RectTransform(scene, scene:findEntity('Keeper')) r:setAnchorPoints(0, 0, 1, 1) "
            "r:setAnchorOffsets(0, 0, 0, 0) return 1"))
        await ed.call("create_script", scene=hud, kind="lua", name="Keeper", content=KEEPER_SCRIPT, entity="Keeper")
        await ed.call("create_prefab", scene=hud, entity="Keeper", path="prefabs/Keeper.prefab")
        await ed.call("delete_entities", scene=hud, entity="Keeper")
        await ed.call("instantiate_prefab", scene=hud, prefab="prefabs/Keeper.prefab", name="KeeperCopy")
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        await ed.call("save_scene", scene=hud)
        saved = stored_rect((ed.project / "scenes" / "KeepHud.scene").read_text(encoding="utf-8"), "KeeperCopy")
        ed.check(round(saved["width"]) == 3480, f"the precondition: saved at another UI width than the Play's: {saved}")
        await ed.call("close_scene", scene=hud)

        # real time: no fixed frame rate, no pause
        await ed.call("set_project_settings", values={"graphics.canvas_width": 2784})
        await ed.call("configure_game_view", resolution="480x270")
        await ed.call("play", action="start", scene=main)
        try:
            await ed.call("wait", frames=30)
            got = (await ed.call("eval_lua", code=PERSISTED_SIZE))["values"][0]
        finally:
            await ed.call("play", action="stop")
        ed.check(abs(got["keeper"][0] - got["ui"][0]) <= 1 and abs(got["keeper"][1] - got["ui"][1]) <= 1
                 and got["keeper"][2] == 0 and got["keeper"][3] == 0,
                 f"the persistent root covers the UI with offsets 0: {got}")
        ed.check(abs(got["init_ui"][0] - got["ui"][0]) <= 1 and abs(got["init_ui"][1] - got["ui"][1]) <= 1,
                 f"the persistent scene is made with the Play's canvas: {got}")
    finally:
        await ed.call("configure_game_view", resolution="free")
        await ed.call("set_project_settings", values={"graphics.ui_scale": {"mode": "follow_game_canvas"}})


def changed_lines(before: str, after: str) -> list[str]:
    """The lines `after` removed (-) and added (+) against `before`, without their indentation."""
    return [line[0] + line[1:].strip() for line in difflib.unified_diff(before.splitlines(), after.splitlines(), lineterm="", n=0)
            if line[:1] in "+-" and not line.startswith(("+++", "---"))]


async def test_play_autosave_writes_a_ui_scene_as_stored(ed: Editor):
    # #1139: a UI scene saved under a landscape Game view (UI 3480x1566), edited with the view portrait
    # (UI 2784x6186.7) and played: the save before Play wrote it as laid out for the view (its stretched
    # root 6187 high, a Safe Area panel's bottom anchor 0.9999461, a Text sized to its content measured at
    # the view's raster size: 400 -> 403). A save of any kind, and the cook a build ships, is the scene laid
    # out at the project canvas: only the edit changes, whatever the view
    await ed.call("set_project_settings", values={
        "graphics.canvas_width": 2784, "graphics.canvas_height": 1566, "graphics.scaling_mode": "fit_width",
        "graphics.ui_scale": {"mode": "scale_with_screen_size", "reference": [2784, 1566], "match_mode": "expand"}})
    try:
        hud = (await ed.call("create_scene", name="AutoHud", type="UI", path="scenes/AutoHud"))["scene"]["id"]
        main = (await ed.call("create_scene", name="AutoMain", type="3D", path="scenes/AutoMain"))["scene"]["id"]
        camera = (await ed.call("create_entity", scene=main, type="camera", name="Main Camera", position=[0, 2, 8]))["entity_id"]
        await ed.call("set_main_camera", scene=main, entity=camera)
        await ed.call("set_child_scene", scene=main, child=hud, start_active=True)
        await ed.call("save_scene", scene=main)

        # the reporter's shape: a root stretched by custom anchors, a Safe Area panel in it holding a title
        # hung from the top centre, a badge in a corner and a label as wide as its text
        await ed.call("configure_game_view", resolution="2400x1080")
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        await ed.call("create_ui", scene=hud, root={
            "type": "image", "name": "Root", "color": [0, 0, 0, 0.5],
            "children": [{"type": "safe_area", "name": "RootSafe",
                          "children": [{"type": "image", "name": "Title", "color": [1, 1, 1, 1]}]},
                         {"type": "image", "name": "Badge", "color": [1, 1, 0, 1]},
                         {"type": "text", "name": "Label", "text": "MAPA DEL MUNDO", "font_size": 70},
                         {"type": "input_field", "name": "Name", "placeholder": "NOMBRE DEL DOU"}]})
        await ed.call("eval_lua", scene=hud, allow_edit_mode=True, code=(
            "local function set(name, a, o) local r = RectTransform(scene, scene:findEntity(name)) "
            "r:setAnchorPoints(a[1], a[2], a[3], a[4]) r:setAnchorOffsets(o[1], o[2], o[3], o[4]) end "
            "set('Root', {0, 0, 1, 1}, {0, 0, 0, 0}) set('Title', {0.5, 0, 0.5, 0}, {-400, 40, 400, 190}) "
            "set('Badge', {1, 1, 1, 1}, {-300, -200, -100, -100}) return 1"))
        # as wide and as tall as its text, placed without anchors (the reporter's Input Field text is too)
        await ed.call("set_properties", scene=hud, entity="Root/Label", values={
            "text": {"fixedWidth": False, "fixedHeight": False}, "recttransform": {"usingAnchors": False}})
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        await ed.call("save_scene", scene=hud)
        hud_file = ed.project / "scenes" / "AutoHud.scene"
        stored = hud_file.read_text(encoding="utf-8")
        ed.check(round(stored_rect(stored, "Root")["height"]) == 1566, f"the precondition: stored landscape: {stored_rect(stored, 'Root')}")

        # the view portrait, one edit, Play: the start saves the edited scene
        await ed.call("configure_game_view", resolution="1080x2400")
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        # the Safe Area panel as the view lays it out, its UI height 6186.7 over the root's 6187
        safe_bottom = (await ed.call("eval_lua", scene=hud, allow_edit_mode=True, code=(
            "return RectTransform(scene, scene:findEntity('RootSafe')).anchorPointBottom")))["values"][0]
        await ed.call("set_properties", scene=hud, entity="Root/Badge", values={"ui": {"color": [0, 1, 0, 1]}})
        started = await ed.call("play", action="start", scene=main)
        try:
            await ed.call("wait", frames=3)
        finally:
            await ed.call("play", action="stop")
        results = {"start": started.get("saved_scenes"), "autosave": changed_lines(stored, hud_file.read_text(encoding="utf-8")),
                   "safe_bottom": safe_bottom}
        title = (await ed.call("get_entity", scene=hud, entity="Root/RootSafe/Title", components=["recttransform"]))["components"]["recttransform"]
        value = lambda key: title[key]["value"] if isinstance(title[key], dict) else title[key]
        results["title"] = [value(f"anchorOffset{e}") for e in ("Left", "Top", "Right", "Bottom")]

        # the view landscape again and a save (the reporter's attempt to repair it)
        await ed.call("configure_game_view", resolution="2400x1080")
        await ed.call("save_scene", scene=hud)
        landscape = hud_file.read_text(encoding="utf-8")
        results["resave"] = changed_lines(stored, landscape)
        # what a build ships: the scene cooked as a save leaves it (the export cooks through the same
        # withAuthoredScene), under the landscape view and then the portrait one
        cooked = ed.project / ".jasperengine" / "cooked" / "scenes" / f"{hud}.jscn"
        cooked_landscape = cooked.read_bytes()
        await ed.call("configure_game_view", resolution="1080x2400")
        await ed.call("screenshot", view="game", scene=hud, max_width=64)
        cooked.unlink()
        await ed.call("save_scene", scene=hud)
        results["portrait_save"] = changed_lines(landscape, hud_file.read_text(encoding="utf-8"))
        results["cooked_same"] = cooked.is_file() and cooked.read_bytes() == cooked_landscape

        edit = ["-color: [1, 1, 0, 1]", "+color: [0, 1, 0, 1]"]
        ed.check(results["start"] == ["AutoHud"], f"Play's start saved the edited scene: {results}")
        ed.check(results["autosave"] == edit, f"the save before Play wrote the edit alone: {results}")
        ed.check(results["title"] == [-400, 40, 400, 190], f"the scene keeps its authored offsets through Play: {results}")
        ed.check(results["resave"] == edit, f"a save after Stop writes the edit alone: {results}")
        ed.check(results["portrait_save"] == [] and results["cooked_same"], f"a save and its cook do not depend on the view: {results}")
        ed.check(results["safe_bottom"] == 1, f"the Safe Area panel without insets ends at its parent's edge: {results}")
    finally:
        await ed.call("configure_game_view", resolution="free")
        await ed.call("set_project_settings", values={"graphics.ui_scale": {"mode": "follow_game_canvas"}})
