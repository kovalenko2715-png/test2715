"""Asynchronous shader and pipeline creation (docs/specs/S32-async-shaders.md, docs/mcp/guide/
shaders.md "Asynchronous creation and the warm-up list"): get_render_stats.shader_creation (AC17),
the Shader Creation settings rows (AC16), a lobe toggle that never leaves an empty frame and ends
on the exact variant (AC6), the scene ready state waiting for creations (AC8), recording the
warm-up list in Play and exporting it (AC9), and the Lua API (AC17). The GPU quirks of those
decisions forced on draw the same image (docs/specs/release-performance-and-gpu-quirks.md AC21; on the
NVIDIA lane, where no rule applies them). A Scene or Game view screenshot whose own frames start a
creation waits for it (#1386)."""

from __future__ import annotations

import json

import pngdiff
import ui_input
from harness import Editor

ALL_QUIRKS_ON = "gl_no_worker_context:on,gl_no_compile_threads:on,gl_no_warm_draws:on"

CI = True
EDITOR = {"create": True, "name": "AsyncShaders"}
TIMEOUT = 1500

MODES = {"sync", "worker", "parallel", "deferred", "thread", "metal"}
SETTINGS = {
    "shader_creation.async_creation": (True, False),
    "shader_creation.main_thread_budget_ms": (2.0, 6.5),
    "shader_creation.gl_warm_draws": (True, False),
    "shader_creation.record_during_play": (False, True),
    "shader_creation.include_in_builds": (True, False),
    "shader_creation.hold_first_scene": (True, False),
    "shader_creation.cache_compiled_shaders": (True, False),
}

S: dict = {}


async def idle(ed: Editor, frames: int = 3000) -> dict:
    """get_render_stats.shader_creation once nothing is pending."""
    stats: dict = {}
    for _ in range(frames // 2):
        stats = (await ed.call("get_render_stats"))["shader_creation"]
        if stats["pending_shaders"] == 0 and stats["pending_pipelines"] == 0 and stats["pending_warm_draws"] == 0:
            return stats
        await ui_input.frames(ed)
    raise AssertionError(f"shader creation never went idle: {stats!r}")


async def ball_scene(ed: Editor) -> int:
    if "scene" in S:
        return S["scene"]
    made = await ed.call("create_scene", name="AsyncBalls", type="3D", path="async_balls", in_build=True)
    scene = made["scene"]["id"]
    await ed.call("select_scene", scene=scene)
    await ed.call("set_scene_settings", scene=scene, settings={"lit_quality": "standard"})
    await ed.call("create_entity", scene=scene, type="sphere", name="Ball", select=False)
    await ed.call("set_scene_camera", scene=scene, position=[0, 0.5, 3.0], target=[0, 0, 0],
                  display={"show_grid_3d": False, "hide_light_icons": True, "hide_selection_outline": True})
    await ed.call("save_scene", scene=scene)
    await idle(ed)
    S["scene"] = scene
    return scene


async def scene_shot(ed: Editor):
    """The Scene view, decoded (width, height, rgba)."""
    shot = await ed.call_raw("screenshot", {"view": "scene", "max_width": 256}, timeout=300)
    ed.check(not shot.is_error and shot.images, f"no scene screenshot: {shot.text[:300]}")
    return pngdiff.decode(shot.images[0][0])


async def test_render_stats_shader_creation(ed: Editor):
    await ball_scene(ed)
    stats = await idle(ed)
    ed.check_in(stats["mode"], MODES, "a known mode")
    for key in ("pending_shaders", "pending_pipelines", "pending_warm_draws", "created_shaders", "created_pipelines",
                "warm_draws", "interned_pipelines"):
        ed.check(isinstance(stats[key], int) and stats[key] >= 0, f"{key} is a count: {stats[key]!r}")
    for key in ("last_frame_main_ms", "max_main_ms", "max_create_ms"):
        ed.check(isinstance(stats[key], (int, float)) and stats[key] >= 0, f"{key} is a time: {stats[key]!r}")
    ed.check(stats["created_shaders"] > 0 and stats["created_pipelines"] > 0, "the scene's shaders and pipelines were created")
    ed.check(stats["interned_pipelines"] > 0, "its pipelines are interned")
    warmup = stats["warmup"]
    ed.check_eq(sorted(warmup.keys()), ["active", "pipelines", "progress", "recording", "shaders"], "warmup fields")
    ed.check_eq(warmup["recording"], False, "not recording in edit mode")


async def test_compiled_shader_cache(ed: Editor):
    """The compiled-shader cache (spec S32 deviation 10) in get_render_stats.shader_creation.cache: on llvmpipe with
    Mesa's cache it is on, its directory under the editor's cache path, the scene's programs counted; Clear Compiled
    Shader Cache (run_command) empties it; Cache Compiled Shaders off says why it is off."""
    await ball_scene(ed)
    stats = await idle(ed)
    cache = stats["cache"]
    for key in ("enabled", "hits", "misses", "rejected", "entries", "bytes", "path"):
        ed.check(key in cache, f"cache.{key}: {cache!r}")
    ed.check(cache["enabled"], f"on with llvmpipe and Mesa's shader cache: {cache!r}")
    ed.check("shadercache" in cache["path"], f"its directory: {cache['path']!r}")
    ed.check(cache["hits"] + cache["misses"] > 0, f"the scene's programs went through it: {cache!r}")
    await ed.call("run_command", id="assets.clearCompiledShaderCache")
    for _ in range(100):
        cache = (await ed.call("get_render_stats"))["shader_creation"]["cache"]
        if cache["entries"] == 0:
            break
        await ed.call("wait", frames=5, timeout_seconds=60)
    ed.check_eq(cache["entries"], 0, f"the clear emptied it: {cache!r}")
    await ed.call("set_project_settings", values={"shader_creation.cache_compiled_shaders": False})
    try:
        cache = (await idle(ed))["cache"]
        ed.check_eq(cache["enabled"], False, f"off: {cache!r}")
        ed.check_eq(cache.get("reason"), "Cache Compiled Shaders is off", f"says why: {cache!r}")
    finally:
        await ed.call("set_project_settings", values={"shader_creation.cache_compiled_shaders": True})


async def test_settings_rows(ed: Editor):
    listed = await ed.call("get_project_settings")
    text = json.dumps(listed)
    for key, (default, other) in SETTINGS.items():
        ed.check(key in text, f"{key} is listed")
        await ed.call("set_project_settings", values={key: other})
        read = await ed.call("get_project_settings", keys=[key])
        ed.check(json.dumps(other) in json.dumps(read), f"{key} reads back {other!r}: {read!r}")
        await ed.call("set_project_settings", values={key: default})
    await ed.check_error("set_project_settings", values={"shader_creation.main_thread_budget_ms": 100}, contains="main_thread_budget_ms")
    # (a Project Settings row MCP does not read: found by search, its file read below)
    found = json.dumps(await ed.call("get_project_settings", search="warm-up list"))
    ed.check("shader_creation.warmup_entries" in found, f"the list's row is found: {found[:300]}")
    yaml = (ed.project / "project.yaml").read_text()
    ed.check("shaderCreation" not in yaml, "defaults are not written to project.yaml")


async def test_lobe_toggle_never_empty(ed: Editor):
    """Clear coat on: no frame shows the background alone (the stand-in draws, then the exact
    variant), and the last one differs from before (the coat's highlight)."""
    scene = await ball_scene(ed)
    await ed.call("set_entity_state", scene=scene, entity="Ball", active=False)
    background = await scene_shot(ed)
    await ed.call("set_entity_state", scene=scene, entity="Ball", active=True)
    await idle(ed)
    before = await scene_shot(ed)
    _, ball_fraction, _ = pngdiff.compare(before, background, 8, 1.0)
    ed.check(ball_fraction > 0.02, f"the ball covers part of the view ({ball_fraction:.3f})")
    await ed.call("set_properties", scene=scene, entity="Ball",
                  values={"mesh": {"submeshes[0].material": {"pbr": {"clearcoat": {"enabled": True, "factor": 1.0, "roughness": 0.02}}}}})
    empty_frames = 0
    for _ in range(40):
        _, fraction, _ = pngdiff.compare(await scene_shot(ed), background, 8, 1.0)
        if fraction < ball_fraction * 0.5:
            empty_frames += 1
        stats = (await ed.call("get_render_stats"))["shader_creation"]
        if stats["pending_shaders"] == 0 and stats["pending_pipelines"] == 0 and stats["pending_warm_draws"] == 0:
            break
    ed.check_eq(empty_frames, 0, "no frame lost the ball while its variant was created")
    await idle(ed)
    after = await scene_shot(ed)
    ok, _, _ = pngdiff.compare(after, before, 2, 0.001)
    ed.check(not ok, "the clear coat variant draws in the end")
    variant = await ed.call("get_material_variant", scene=scene, entity="Ball")
    ed.check("PBR_CLEARCOAT" in json.dumps(variant), f"the exact variant: {variant!r}")


async def test_record_and_export(ed: Editor):
    scene = await ball_scene(ed)
    await ed.call("set_project_settings", values={"shader_creation.record_during_play": True})
    try:
        await ed.call("set_properties", scene=scene, entity="Ball",
                      values={"mesh": {"submeshes[0].material": {"pbr": {"sheen": {"enabled": True}}}}})
        await ed.call("save_scene", scene=scene)
        await ed.call("play", action="start", scene=scene)
        try:
            await ed.call("wait", frames=30)
            stats = (await ed.call("get_render_stats"))["shader_creation"]
            ed.check_eq(stats["warmup"]["recording"], True, "Play records")
            await idle(ed)
        finally:
            await ed.call("play", action="stop")
    finally:
        await ed.call("set_project_settings", values={"shader_creation.record_during_play": False})

    path = ed.project / "ShaderWarmup.json"
    ed.check(path.exists(), "Stop wrote the list next to project.yaml")
    listed = json.loads(path.read_text())
    ed.check_eq(listed["version"], 1, "version 1")
    ed.check(len(listed["shaders"]) > 0 and len(listed["pipelines"]) > 0, f"shaders and pipelines recorded: {len(listed['shaders'])}, {len(listed['pipelines'])}")
    ed.check(all("key" in s and "custom" in s for s in listed["shaders"]), "every shader has its key and custom name")
    ed.check(all(0 <= p["shader"] < len(listed["shaders"]) and isinstance(p["desc"], dict) for p in listed["pipelines"]), "pipelines name their shader")

    # the source export ships the list (embedded in the shader headers of a source export)
    out = ed.scratch.root / "async-export"
    built = await ed.call("build_project", mode="source", output_dir=str(out), platform="linux", backends=["opengl"],
                          overwrite=True, timeout_seconds=1400)
    ed.check(not built.get("errors"), f"the export succeeded: {built.get('errors')!r}")
    headers = list(out.rglob("glsl410.h"))
    shipped = (out / "project" / "shaders" / "warmup.json")
    found = shipped.exists() or any('"warmup"' in h.read_text(errors="replace") for h in headers)
    ed.check(found, "the export carries the warm-up list (shaders/warmup.json or the shader header's \"warmup\" entry)")

    # Clear empties it
    await ed.call("run_command", id="assets.clearShaderWarmup")
    cleared = json.loads(path.read_text())
    ed.check_eq((len(cleared["shaders"]), len(cleared["pipelines"])), (0, 0), "Clear empties the list")


async def test_lua_api(ed: Editor):
    scene = await ball_scene(ed)
    await ed.call("play", action="start", scene=scene)
    try:
        await ed.call("wait", frames=10)
        values = (await ed.call("eval_lua", code="""
            return ShaderPool.getPendingShaderCount() >= 0, ShaderPool.getPendingPipelineCount() >= 0,
                   type(ShaderPool.isGpuCreationIdle()), ShaderWarmup.isDone(), ShaderWarmup.getProgress(),
                   ShaderWarmup.getEntryCount()
        """))["values"]
        ed.check_eq(values[:4], [True, True, "boolean", True], "the counts and states")
        ed.check_eq(values[4], 1, "no list replays in the editor: progress 1")
        ed.check_eq(values[5], 0, "and no entries")
    finally:
        await ed.call("play", action="stop")


async def test_forced_gpu_quirks_draw_the_same_image(ed: Editor):
    """Two editors on the saved ball scene, the second with every GPU quirk forced on
    (JASPERENGINE_GPU_QUIRKS): once creation is idle, their Scene views are the same pixels, and the
    second reports the three quirks as forced on. A quirk changes how a frame is made, never what it shows."""
    await ball_scene(ed)
    shots = []
    rule_quirks: set = set()
    for label, env in (("quirks-rules", {}), ("quirks-forced", {"JASPERENGINE_GPU_QUIRKS": ALL_QUIRKS_ON})):
        async with Editor(project=ed.project, label=label, env=env) as other:
            opened = await other.call("open_scene", scene="async_balls.scene")
            sid = opened["scene"]["id"]
            await other.call("select_scene", scene=sid)
            await other.call("set_scene_camera", scene=sid, position=[0, 0.5, 3.0], target=[0, 0, 0],
                             display={"show_grid_3d": False, "hide_light_icons": True, "hide_selection_outline": True})
            await idle(other)
            await ui_input.frames(other)
            await idle(other)
            shots.append(await scene_shot(other))
            info = await other.call("get_device_info")
            if not env:
                rule_quirks = {q["name"] for q in info["quirks"]}
            if env:
                forced = {q["name"]: q["source"] for q in info["quirks"]}
                other.check_eq(forced, {"gl_no_worker_context": "forced_on", "gl_no_compile_threads": "forced_on",
                                        "gl_no_warm_draws": "forced_on"}, f"get_device_info.quirks: {info['quirks']}")
    (w1, h1, a), (w2, h2, b) = shots
    ed.check_eq((w1, h1), (w2, h2), "the same view size")
    largest = max((abs(x - y) for x, y in zip(a, b)), default=255)
    # On a software GL the rules already apply gl_no_worker_context and gl_no_compile_threads, and
    # gl_no_warm_draws acts only with a worker context: both editors make their frames the same way,
    # and two editors' frames there are the same image within test_batching's 1 (two CI runs
    # differed by 1). Where the quirks change how frames are made (the GPU lane), every channel holds.
    same_path = {"gl_no_worker_context", "gl_no_compile_threads"} <= rule_quirks
    ed.check(largest <= (1 if same_path else 0),
             f"the forced quirks draw the same pixels: max channel difference {largest} (rules applied {sorted(rule_quirks)})")


async def test_scene_shot_waits_for_creations_its_frames_start(ed: Editor):
    """set_scene_camera's draw mode and its screenshot in one call, with every creation held 1.5 s
    (JASPER_ASYNC_SHADERS_DELAY_MS): the Albedo variants are asked for by the frames the shot draws,
    after its wait for idle creation began, and those frames draw Shaded until they are in. The
    attached image is the Albedo frame drawn once they are (#1386: a shot read from frames drawn
    while something was still being created)."""
    await ball_scene(ed)
    async with Editor(project=ed.project, label="held-creations", env={"JASPER_ASYNC_SHADERS_DELAY_MS": "1500"}) as other:
        opened = await other.call("open_scene", scene="async_balls.scene")
        sid = opened["scene"]["id"]
        await other.call("select_scene", scene=sid)
        display = {"show_grid_3d": False, "hide_light_icons": True, "hide_selection_outline": True, "draw_mode": "shaded"}
        await other.call("set_scene_camera", scene=sid, position=[0, 0.5, 3.0], target=[0, 0, 0], display=display)
        await idle(other)
        shaded = await scene_shot(other)
        r = await other.call_raw("set_scene_camera", {"scene": sid, "display": {**display, "draw_mode": "albedo"},
                                                      "screenshot": True, "max_width": 256}, timeout=300)
        other.check(not r.is_error and r.images, f"no screenshot attached: {r.text[:300]}")
        attached = pngdiff.decode(r.images[0][0])
        await idle(other)
        albedo = await scene_shot(other)
        same, _, _ = pngdiff.compare(albedo, shaded, 8, 0.01)
        other.check(not same, "Albedo draws the ball otherwise than Shaded")
        same, fraction, _ = pngdiff.compare(attached, albedo, 2, 0.001)
        other.check(same, f"the attached screenshot is the Albedo frame, not the Shaded one drawn while its variants were "
                          f"made: {fraction * 100:.2f}% of the pixels differ")

async def test_game_shot_waits_for_creations_its_frames_start(ed: Editor):
    """A Game view preview shot of an open scene that is not selected selects it itself, after its
    wait for idle creation: its first frames ask for the uber pass's variant of the Pixelate it was
    given meanwhile, every creation held 1.5 s (JASPER_ASYNC_SHADERS_DELAY_MS), and draw it without
    the pass until that is in. The image is the pixelated frame drawn once it is (#1386: a shot read
    from frames drawn while something was still being created)."""
    await ball_scene(ed)
    async with Editor(project=ed.project, label="held-creations-game", env={"JASPER_ASYNC_SHADERS_DELAY_MS": "1500"}) as other:
        sid = (await other.call("create_scene", name="GameShot", type="3D"))["scene"]["id"]
        await other.call("set_scene_settings", scene=sid, settings={"lit_quality": "standard"})
        await other.call("create_entity", scene=sid, type="sphere", name="Ball", select=False)
        await other.call("create_entity", scene=sid, type="camera", name="Main Camera", position=[0, 0.5, 3.0], select=False)
        await idle(other)
        # another scene selected: GameShot is not drawn until the shot selects it again
        other_sid = (await other.call("create_scene", name="Elsewhere", type="3D"))["scene"]["id"]
        await other.call("select_scene", scene=other_sid)
        await idle(other)
        await other.call("set_scene_settings", scene=sid, settings={"post_processing.pixelate_enabled": True,
                                                                    "post_processing.pixelate_size": 16})

        async def game_shot():
            shot = await other.call_raw("screenshot", {"view": "game", "scene": sid, "max_width": 256}, timeout=300)
            other.check(not shot.is_error and shot.images, f"no game screenshot: {shot.text[:300]}")
            return pngdiff.decode(shot.images[0][0])

        attached = await game_shot()
        await idle(other)
        pixelated = await game_shot()
        await other.call("set_scene_settings", scene=sid, settings={"post_processing.pixelate_enabled": False})
        await idle(other)
        plain = await game_shot()
        same, _, _ = pngdiff.compare(pixelated, plain, 8, 0.01)
        other.check(not same, "Pixelate changes the Game view")
        same, fraction, _ = pngdiff.compare(attached, pixelated, 2, 0.001)
        other.check(same, f"the first shot is the pixelated frame, not one drawn while the uber pass's variant was made: "
                          f"{fraction * 100:.2f}% of the pixels differ")
