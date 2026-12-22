"""Camera bounds over MCP (docs/specs/S94-rendering-anim-gaps.md F27, F28; AC27, AC28's Lua and MCP
part): a set_properties write of an orthographic camera's bound turns Auto Resize off in the same
undo step, so the bound survives Play and a canvas resize (R46: the canvas overwrote it); one undo
gives both back. Unity's Orthographic Size centres the bounds on the canvas's aspect and follows a
resize; a bound written by hand turns it off; Lua's Camera.orthographicSize drives it in Play.

#52: a perspective camera's yfov set in a script's init draws from the first recorded frame.

No camera (owner decision 2026-12-05, Unity's "No cameras rendering"): the Game view of a 3D or 2D scene
with no camera of its own draws what an export draws, its Background Color and its UI, never the
world through the Scene view's camera; in edit mode and in Play the view shows the notice, and the
screenshot's next says why the image is empty. The exported prebuilt player draws the same image (JASPER_SLOW_BUILD=1: a real player build).
A 2D scene saved before (format 11) without a camera gets its Main Camera on load, and Play / Stop
do not write it (#89)."""

import os
import shutil

import build_cache
import pngdiff
from harness import REPO, Editor, skip
from job_result import wait_job

PREBUILT_PLAYERS = ["glcore-development"]
EDITOR = {"create": True, "name": "Camera Bounds", "ui_probe": True, "env": build_cache.player_env("glcore", "development")}
CI = True
TIMEOUT = 1800

S: dict = {}


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        return S
    S.clear()
    S["ed"] = ed
    made = await ed.call("create_scene", name="Bounds", type="2D", path="scenes/Bounds")
    S["scene"] = made["scene"]["id"]
    S["path"] = "scenes/Bounds.scene"
    await ed.call("create_entity", scene=S["scene"], type="camera", name="Cam", position=[0, 0, 5],
                  values={"camera": {"type": "orthographic"}})
    await ed.call("set_main_camera", scene=S["scene"], entity="Cam")
    await ed.call("create_entity", scene=S["scene"], type="cube", name="Box", position=[0, 0, 0])
    await ed.call("save_scene", scene=S["scene"], path=S["path"])
    return S


async def camera_values(ed: Editor, s: dict) -> dict:
    got = await ed.call("get_entity", scene=s["scene"], entity="Cam", components=["camera"])
    return got["components"]["camera"]


async def runtime_camera(ed: Editor) -> dict:
    got = await ed.call("get_runtime_entity", entity="Cam", components=["camera"])
    return got["components"]["camera"]


def near(a: float, b: float, tolerance: float = 1e-3) -> bool:
    return abs(a - b) <= tolerance


async def test_clip_write_clears_auto_resize(ed: Editor):
    s = await setup(ed)
    before = await camera_values(ed, s)
    ed.check(before["autoResize"] is True, f"a new camera follows the canvas: {before}")

    await ed.call("set_properties", scene=s["scene"], entity="Cam", values={"camera": {"top": 5, "bottom": -5, "left": -8, "right": 8}})
    after = await camera_values(ed, s)
    ed.check_eq((after["top"], after["bottom"], after["left"], after["right"]), (5, -5, -8, 8), f"the bounds read back: {after}")
    ed.check(after["autoResize"] is False, f"a bound written by hand turns Auto Resize off (R46): {after}")

    await ed.call("configure_game_view", resolution="320x180")
    await ed.call("play", action="start", scene=s["scene"], fixed_fps=60, auto_pause=True)
    try:
        await ed.call("wait", frames=3)
        playing = await runtime_camera(ed)
        ed.check_eq((playing["top"], playing["right"]), (5, 8), f"the bounds survive Play: {playing}")
        await ed.call("configure_game_view", resolution="200x300")
        await ed.call("wait", frames=3)
        resized = await runtime_camera(ed)
        ed.check_eq((resized["top"], resized["right"]), (5, 8), f"and a canvas resize: {resized}")
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False)
        await ed.call("configure_game_view", resolution="free")

    await ed.call("undo", scene=s["scene"])
    undone = await camera_values(ed, s)
    ed.check(undone["autoResize"] is True, f"one undo turns Auto Resize back on: {undone}")
    ed.check(undone["top"] != 5, f"and gives the bound back: {undone}")


async def test_orthographic_size_follows_aspect(ed: Editor):
    s = await setup(ed)
    await ed.check_error("set_properties", scene=s["scene"], entity="Cam", values={"camera": {"orthographicSize": -1}}, contains="0")
    await ed.call("set_properties", scene=s["scene"], entity="Cam", values={"camera": {"orthographicSize": 5}})
    sized = await camera_values(ed, s)
    ed.check_eq(sized["orthographicSize"], 5, f"Size reads back: {sized}")

    await ed.call("configure_game_view", resolution="320x180")
    await ed.call("play", action="start", scene=s["scene"], fixed_fps=60, auto_pause=True)
    try:
        await ed.call("wait", frames=3)
        wide = await runtime_camera(ed)
        ed.check(near(wide["top"], 5) and near(wide["bottom"], -5), f"+-Size up and down: {wide}")
        ed.check(near(wide["right"], 5 * 320 / 180) and near(wide["left"], -5 * 320 / 180), f"+-Size x aspect sideways: {wide}")
        await ed.call("configure_game_view", resolution="180x320")
        await ed.call("wait", frames=3)
        tall = await runtime_camera(ed)
        ed.check(near(tall["top"], 5) and near(tall["right"], 5 * 180 / 320), f"the bounds follow the new aspect: {tall}")

        # Lua: the property drives it, and a bound written by hand turns it off
        values = (await ed.call("eval_lua", code="local c = object('Cam', 'Camera') c.orthographicSize = 3 return c.orthographicSize"))["values"]
        ed.check_eq(values, [3], "Camera.orthographicSize reads back")
        await ed.call("wait", frames=2)
        lua = await runtime_camera(ed)
        ed.check(near(lua["top"], 3) and near(lua["right"], 3 * 180 / 320), f"the Lua Size applies: {lua}")
        values = (await ed.call("eval_lua", code="local c = object('Cam', 'Camera') c.leftClip = -2 return c.orthographicSize, c.autoResize"))["values"]
        ed.check_eq(values, [0, False], "a Lua bound turns Size and Auto Resize off")
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False)
        await ed.call("configure_game_view", resolution="free")

    # an MCP bound turns it off in the same step
    await ed.call("set_properties", scene=s["scene"], entity="Cam", values={"camera": {"top": 4}})
    after = await camera_values(ed, s)
    ed.check_eq((after["orthographicSize"], after["top"]), (0, 4), f"a bound written by hand turns Size off: {after}")
    await ed.call("undo", scene=s["scene"])
    undone = await camera_values(ed, s)
    ed.check_eq(undone["orthographicSize"], 5, f"one undo gives Size back: {undone}")
    await ed.call("set_properties", scene=s["scene"], entity="Cam", values={"camera": {"orthographicSize": 0}})


FOV_SCRIPT = """---@class FovInit : ScriptInstance
local FovInit = { properties = {} }

function FovInit:init()
    Camera(self.scene, self.entity).yfov = 20
    GameObject(self.scene, self.entity).position = Vector3(0, 0, 6)
end

return FovInit
"""


def lit_pixels(png: bytes) -> int:
    """Pixels of the frame that differ from its corner (the background) by more than 40 in a channel."""
    width, height, rgba = pngdiff.decode(png)
    corner = rgba[0:3]
    count = 0
    for i in range(0, width * height * 4, 4):
        if max(abs(rgba[i + c] - corner[c]) for c in range(3)) > 40:
            count += 1
    return count


async def test_yfov_set_in_init_draws_on_the_first_frame(ed: Editor):
    made = await ed.call("create_scene", name="FovInit", type="3D", path="scenes/FovInit")
    sid = made["scene"]["id"]
    await ed.call("create_entity", scene=sid, type="camera", name="FovCam", position=[0, 0, 8],
                  values={"camera": {"type": "perspective"}})
    await ed.call("set_main_camera", scene=sid, entity="FovCam")
    await ed.call("create_entity", scene=sid, type="cube", name="Target", position=[0, 0, 0])
    await ed.call("create_script", kind="lua", name="FovInit", content=FOV_SCRIPT, scene=sid, entity="FovCam")
    await ed.call("save_scene", scene=sid)
    await ed.call("tool_groups", enable=["editor_tools"])
    out = ed.scratch.root / "fov-init"
    await ed.call("record_game", frames=2, fps=30, format="png", width=160, height=90, output=str(out),
                  timeout_seconds=900)
    if (await ed.call("get_play_state")).get("state") not in (None, "stopped"):
        await ed.call("play", action="stop")
    files = sorted(out.rglob("*.png"))
    ed.check_eq(len(files), 2, f"two frames: {files}")
    first, second = (lit_pixels(f.read_bytes()) for f in files)
    ed.check(second > 0, "the cube shows")
    ed.check(abs(first - second) <= max(4, second // 50),
             f"frame 0 draws with the yfov init set, as frame 1 does: the cube covers {first} px, then {second} px")


async def test_target_turns_use_target_on(ed: Editor):
    """#62: a camera given a target looks at it (Lua's Camera:setTarget does the same); a call that
    also sets useTarget keeps what it says; one undo gives both back."""
    s = await setup(ed)
    made = await ed.call("create_entity", scene=s["scene"], type="camera", name="Aim", position=[0, 2, 6],
                         values={"camera": {"target": [0, 1, 0]}})
    aim = made["entity"]["id"]

    async def camera(entity: int) -> dict:
        return (await ed.call("get_entity", scene=s["scene"], entity=entity, components=["camera"]))["components"]["camera"]

    got = await camera(aim)
    ed.check(got["useTarget"] is True, f"create_entity with a target: {got}")
    ed.check_eq(got["target"], [0, 1, 0])

    plain = (await ed.call("create_entity", scene=s["scene"], type="camera", name="Plain"))["entity"]["id"]
    ed.check((await camera(plain))["useTarget"] is False, "a new camera without a target looks down -Z")
    await ed.call("set_properties", scene=s["scene"], entity=plain, values={"camera": {"target": [1, 0, 0]}})
    ed.check((await camera(plain))["useTarget"] is True, "set_properties with a target")
    await ed.call("undo", scene=s["scene"])
    ed.check((await camera(plain))["useTarget"] is False, "one undo turns it back off")
    await ed.call("set_properties", scene=s["scene"], entity=plain, values={"camera": {"target": [1, 0, 0], "useTarget": False}})
    ed.check((await camera(plain))["useTarget"] is False, "an explicit useTarget false holds")
    await ed.call("delete_entities", scene=s["scene"], entities=[aim, plain])


# ---------------------------------------------------------------- no camera

def rgb_at(png: bytes, fx: float, fy: float) -> tuple:
    width, height, rgba = pngdiff.decode(png)
    x, y = min(width - 1, int(width * fx)), min(height - 1, int(height * fy))
    i = (y * width + x) * 4
    return tuple(rgba[i:i + 3])


def rgb_near(a: tuple, b: tuple, tolerance: int = 6) -> bool:
    return all(abs(x - y) <= tolerance for x, y in zip(a, b))


async def no_camera_scene(ed: Editor, type_: str, name: str) -> int:
    """A scene with no camera: a cube at the origin (a sprite there in 2D, where a UI camera's view
    starts), and a green UI Image in the top-left corner."""
    width, height = (await ed.call("configure_game_view", resolution="1280x720"))["canvas"]
    sid = (await ed.call("create_scene", name=name, type=type_, path=f"scenes/{name}"))["scene"]["id"]
    if type_ == "3D":
        await ed.call("create_entity", scene=sid, type="cube", name="Crate", scale=[3, 3, 3])
        # The fallback UI camera sees the origin at a corner. A world mesh at the sampled centre
        # makes an accidental world pass visible there and in the player comparison.
        await ed.call("create_entity", scene=sid, type="cube", name="Centre", position=[width / 2, height / 2, 0],
                      scale=[width / 4, height / 4, 1],
                      values={"mesh": {"receiveLights": False, "submeshes[0].material.baseColorFactor": [1, 0, 0, 1]}})
    else:
        art = await ed.call("generate_placeholder_art", path=f"sprites/{name}.png", width=64, height=64, shape="rounded_rect",
                            corner_radius=1, color="#E02020")
        await ed.call("create_entity", scene=sid, type="sprite", name="Crate", position=[0, 0, 0],
                      values={"sprite": {"width": 256, "height": 256}, "mesh": {"submeshes[0].material.baseColorTexture": art["path"]}})
    await ed.call("create_entity", scene=sid, type="image", name="Badge", values={"ui": {"color": [0.1, 0.9, 0.1, 1]}})
    await ed.call("create_entity", scene=sid, type="text", name="Label", position=[200, 300, 0])
    await ed.call("save_scene", scene=sid)
    return sid


async def shot(ed: Editor, sid: int, label: str) -> tuple[bytes, dict]:
    raw = await ed.call_raw("screenshot", {"view": "game", "scene": sid, "max_width": 0})
    ed.check(not raw.is_error and raw.images, f"{label}: {raw.text[:300]}")
    png = raw.images[0][0]
    if ed.scratch:
        (ed.scratch.root / f"nocam-{label}.png").write_bytes(png)
    return png, raw.value


def check_no_world(ed: Editor, png: bytes, label: str) -> None:
    background = rgb_at(png, 0.9, 0.9)
    for fx, fy in ((0.5, 0.5), (0.3, 0.6), (0.7, 0.4), (0.15, 0.85), (0.85, 0.15)):
        ed.check(rgb_near(rgb_at(png, fx, fy), background), f"{label}: no world at ({fx}, {fy}): {rgb_at(png, fx, fy)} vs the background {background}")


async def test_no_camera_game_view_draws_what_a_game_draws(ed: Editor):
    sid = await no_camera_scene(ed, "3D", "NoCam3D")
    png, info = await shot(ed, sid, "3d-edit")
    check_no_world(ed, png, "edit mode")
    ed.check("No camera renders" in info.get("next", ""), f"next says why: {info.get('next')}")
    ed.check("game.noCameraNotice" in ed.ui_items(), "the Game view shows No cameras rendering")

    await ed.call("play", action="start", scene=sid, fixed_fps=30)
    try:
        played, info = await shot(ed, sid, "3d-play")
        check_no_world(ed, played, "Play")
        ed.check("No camera renders" in info.get("next", ""), f"Play: {info.get('next')}")
        ed.check("game.noCameraNotice" in ed.ui_items(), "the notice in Play")
    finally:
        await ed.call("play", action="stop")
    ed.check(rgb_near(rgb_at(png, 0.02, 0.02), rgb_at(played, 0.02, 0.02)) and rgb_at(png, 0.02, 0.02)[1] > 150,
             f"the UI draws in both: {rgb_at(png, 0.02, 0.02)}, {rgb_at(played, 0.02, 0.02)}")

    # a camera of its own: the world again, no notice, no next
    await ed.call("create_entity", scene=sid, type="camera", name="Main Camera", position=[0, 2, 10])
    png, info = await shot(ed, sid, "3d-camera")
    ed.check(not rgb_near(rgb_at(png, 0.5, 0.5), rgb_at(png, 0.9, 0.9)), "the crate through the camera")
    ed.check("No camera renders" not in info.get("next", ""), f"no note: {info.get('next')}")
    ed.check("game.noCameraNotice" not in ed.ui_items(), "the notice goes")
    await ed.call("configure_game_view", resolution="free")


async def test_no_camera_player_draws_the_game_views_image(ed: Editor):
    """The exported prebuilt player draws a scene without a camera as the Game view does in Play (its
    Background Color and UI, the text the right way up). A real player build: JASPER_SLOW_BUILD=1
    (the nightly's full suite), as the other tests that run one."""
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real player (the run builds its prebuilt runtime once)")
    sid = await no_camera_scene(ed, "3D", "NoCamExport")
    await ed.call("play", action="start", scene=sid, fixed_fps=30)
    try:
        played, _ = await shot(ed, sid, "export-play")
    finally:
        await ed.call("play", action="stop")
    await build_cache.player_runtime(ed, "glcore", "development")
    await ed.call("edit_build_scenes", action="add", scene=sid)
    await ed.call("edit_build_scenes", action="set_start", scene=sid)
    job = await ed.call("build_project", mode="desktop", output_dir=str(ed.scratch.root / "nocam-export"), method="prebuilt",
                        development=True, start_scene=sid, wait=False)
    job = await wait_job(ed, job)
    ed.check_eq(job["status"], "succeeded", f"{job}")
    ran = await ed.call_raw("run_build", {"headless": True, "fixed_fps": 30, "screenshot_frame": 20, "quit_after": 30, "seconds": 60,
                                          "max_width": 1280})
    ed.check(not ran.is_error and ran.images, f"the player's frame: {ran.text[:500]}")
    player = ran.images[0][0]
    if ed.scratch:
        (ed.scratch.root / "nocam-player.png").write_bytes(player)
    check_no_world(ed, player, "the player")
    # the whole frame, the UI's text the right way up included
    a, b = pngdiff.decode(played), pngdiff.decode(player)
    ed.check_eq((a[0], a[1]), (b[0], b[1]), "the Game view at the player's 1280x720")
    same, fraction, _ = pngdiff.compare(a, b, 24, 0.01)
    ed.check(same, f"the player draws the Game view's image ({fraction * 100:.2f}% of the pixels differ)")
    await ed.call("configure_game_view", resolution="free")


async def test_no_camera_2d_draws_no_sprite(ed: Editor):
    sid = await no_camera_scene(ed, "2D", "NoCam2D")
    png, info = await shot(ed, sid, "2d-edit")
    check_no_world(ed, png, "2D")
    ed.check(not any(rgb_near(rgb_at(png, fx, fy), (224, 32, 32), 40) for fx in (0.02, 0.1, 0.18) for fy in (0.02, 0.1, 0.18, 0.82, 0.9, 0.98)),
             "the sprite at the origin is not drawn")
    ed.check("No camera renders" in info.get("next", ""), f"{info.get('next')}")
    await ed.call("configure_game_view", resolution="free")


async def test_old_2d_scene_gets_its_main_camera(ed: Editor):
    """A 2D scene saved by the editor before (format 11), without a camera: on load it has a Main Camera
    holding the default camera's values, draws its sprite, shows no notice, and Play / Stop leave its
    file as it was (#89)."""
    src = REPO / "editor/tests/fixtures/migrations/no-camera-2d"
    shutil.copytree(src / "scenes", ed.project / "old2d" / "scenes", dirs_exist_ok=True)
    # where its references point, so nothing in it needs writing again
    shutil.copytree(src / "assets" / "sprites", ed.project / "assets" / "sprites", dirs_exist_ok=True)
    await ed.call("sync_files")
    path = "old2d/scenes/Main.scene"
    before = (ed.project / path).read_bytes()
    opened = await ed.call("open_scene", scene=path)
    sid = opened["scene"]["id"]
    tree = await ed.call("get_scene_tree", scene=sid)
    ed.check("Main Camera" in str(tree), f"the migrated Main Camera: {str(tree)[:600]}")
    scenes = (await ed.call("list_scenes"))["scenes"]
    entry = [s for s in scenes if s["id"] == sid][0]
    ed.check(entry.get("main_camera"), f"it is the main camera: {entry}")
    png, info = await shot(ed, sid, "old2d")
    ed.check("No camera renders" not in info.get("next", ""), f"no note: {info.get('next')}")
    await ed.call("play", action="start", scene=sid, fixed_fps=30)
    try:
        await ed.call("wait", frames=10)
    finally:
        await ed.call("play", action="stop")
    ed.check_eq((ed.project / path).read_bytes(), before, "Play and Stop leave the migrated file as it was (#89)")


async def test_a_disabled_camera_renders_nothing(ed: Editor):
    """A camera turned off from Lua in Play renders no world on the next frame (Unity), the scene keeps
    it as its camera (scene.camera), Camera.rendering says so, and the Game view shows the notice;
    turned on again, the world is back. A disabled camera in edit mode shows the notice too."""
    sid = await no_camera_scene(ed, "3D", "Disabled3D")
    cam = (await ed.call("create_entity", scene=sid, type="camera", name="Main Camera", position=[0, 2, 10]))["entity_id"]
    await ed.call("save_scene", scene=sid)
    png, _ = await shot(ed, sid, "disabled-before")
    ed.check(not rgb_near(rgb_at(png, 0.5, 0.5), rgb_at(png, 0.9, 0.9)), "the crate through the camera")
    await ed.call("play", action="start", scene=sid, fixed_fps=30)
    try:
        await ed.call("wait", frames=5)
        await ed.call("eval_lua", code="Camera(scene, scene.camera).enabled = false")
        await ed.call("wait", frames=1)
        values = (await ed.call("eval_lua", code=f"local c = Camera(scene, scene.camera) return scene.camera == {cam}, c.enabled, c.rendering"))["values"]
        ed.check_eq(values, [True, False, False], "the scene keeps its disabled camera, which does not render")
        off, info = await shot(ed, sid, "disabled-off")
        check_no_world(ed, off, "a disabled camera")
        ed.check("No camera renders" in info.get("next", ""), f"next: {info.get('next')}")
        ed.check("game.noCameraNotice" in ed.ui_items(), "the notice")
        await ed.call("eval_lua", code="Camera(scene, scene.camera).enabled = true")
        await ed.call("wait", frames=1)
        on, info = await shot(ed, sid, "disabled-on")
        ed.check(not rgb_near(rgb_at(on, 0.5, 0.5), rgb_at(on, 0.9, 0.9)), "enabled again: the crate")
        ed.check("No camera renders" not in info.get("next", ""), f"no note: {info.get('next')}")
    finally:
        await ed.call("play", action="stop")
    await ed.call("set_properties", scene=sid, entity=cam, values={"camera": {"enabled": False}})
    png, info = await shot(ed, sid, "disabled-edit")
    check_no_world(ed, png, "a disabled camera in edit mode")
    ed.check("No camera renders" in info.get("next", ""), f"edit mode: {info.get('next')}")
    await ed.call("undo", scene=sid)
    await ed.call("configure_game_view", resolution="free")
