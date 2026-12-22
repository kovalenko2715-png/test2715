"""Profiling and render diagnostics (spec S15, docs/mcp/guide/profiling.md): get_render_stats and
jasper://stats, GPU pass times of the frame (AC5), the VRAM report (AC8, AC17), the pass output
preview (AC10), frame-time spikes (AC11), profiler captures as .jetrace.json and their CPU trees
(AC12), the Lua Profiler table (AC13) and the CLI's capture (R38). The Performance sampler
(docs/specs/release-performance-and-gpu-quirks.md): Lua Performance and get_frame_times' main-thread
CPU in Play (AC6, AC9), the Stats overlay's rows (AC12), a player's --perf-summary (AC11, with
JASPER_SLOW_BUILD=1) and the benchmark's main-thread CPU and device (AC13).

GPU timing on the build servers' software devices: llvmpipe answers GL_TIME_ELAPSED queries and
lavapipe writes timestamps, so every pass is timed on both (a Vulkan editor: JASPER_EDITOR)."""

from __future__ import annotations

import asyncio
import json
import os
import shutil
import subprocess
import sys
import wave
from pathlib import Path

import build_cache
import harness
from harness import Editor, skip
from job_result import wait_build
from project_fixture import write_project

sys.path.insert(0, str(Path(__file__).parent))
from test_runtime_regressions import decode_png  # noqa: E402

CI = True
PREBUILT_PLAYERS = ["glcore-release"]
EDITOR = {"create": True, "name": "Profiler", "env": build_cache.player_env("glcore", "release")}
TIMEOUT = 900

DISPLAY = {"show_grid_3d": False, "hide_light_icons": True, "hide_selection_outline": True,
           "hide_camera_view": True, "hide_sound_icons": True}

PROFILER_TOOLS = ["get_render_stats", "get_frame_times", "capture_profile", "get_cpu_profile", "get_gpu_passes",
                  "capture_pass_output", "get_vram_report"]

S: dict = {}


async def red_scene(ed: Editor) -> int:
    """A 3D scene (its sun casts shadows) with a red unlit plane filling the Scene view's centre."""
    if "scene" in S:
        return S["scene"]
    made = await ed.call("create_scene", name="ProfilerRed", type="3D", in_build=True)
    scene = made["scene"]["id"]
    await ed.call("create_entity", scene=scene, type="plane", name="Red", scale=[20, 1, 20], select=False,
                  values={"mesh": {"receiveLights": False, "submeshes[0].material.baseColorFactor": [1, 0, 0, 1]}})
    await ed.call("create_entity", scene=scene, type="box", name="Caster", position=[0, 1, 0], select=False)
    await ed.call("set_scene_camera", scene=scene, position=[0, 6, 0.01], target=[0, 0, 0], display=DISPLAY)
    # the game draws through a camera of its own (no-camera spec): the Scene view's pose
    await ed.call("create_entity", scene=scene, type="camera", name="Main Camera", position=[0, 6, 0.01], select=False,
                  values={"camera": {"target": [0, 0, 0], "near": 0.3, "far": 4000}})
    await ed.screenshot("scene", max_width=64)
    S["scene"] = scene
    return scene


async def test_tools_listed(ed: Editor):
    names = {t.name for t in ed.tool_list}
    for name in PROFILER_TOOLS:
        ed.check(name in names, f"{name} is registered")
    for tool in ed.tool_list:
        # capture_profile's load mode loads a scene in Play (docs/specs/profiler-attribution.md R26)
        if tool.name in PROFILER_TOOLS and tool.name != "capture_profile":
            ed.check(tool.annotations and tool.annotations.read_only_hint, f"{tool.name} is read-only")
        if tool.name == "capture_profile":
            ed.check(not (tool.annotations and tool.annotations.read_only_hint), "capture_profile is not read-only")


async def test_render_stats(ed: Editor):
    await red_scene(ed)
    stats = await ed.call("get_render_stats")
    for key in ("draw_calls", "instances", "triangles", "passes", "pipelines_applied", "bindings_applied", "uniform_bytes",
                "image_upload_bytes", "buffer_upload_bytes", "alive", "pipeline_cache", "cpu_ms", "fps", "gpu"):
        ed.check(key in stats, f"get_render_stats has {key}")
    ed.check(stats["drawn"], "the frame drew")
    ed.check(stats["draw_calls"] >= 2 and stats["passes"] >= 1, f"draws and passes counted: {stats['draw_calls']}, {stats['passes']}")
    ed.check(stats["alive"]["images"] > 0, "alive images")
    ed.check("available" in stats["gpu"] and "semantics" in stats["gpu"], "the GPU timer's state")
    # the resource is the same view
    contents = await ed.session.read_resource("jasper://stats")
    resource = json.loads(contents.contents[0].text)
    ed.check(resource["passes"] >= 1 and "gpu" in resource, "jasper://stats")


async def test_gpu_passes(ed: Editor):
    await red_scene(ed)
    r = await ed.call("get_gpu_passes")
    ed.check_eq(r["availability"]["state"], "available", f"GPU timing: {r['availability']}")
    passes = [p for p in r["passes"] if not p.get("skipped")]
    ed.check(len(passes) >= 2, f"the frame has its passes: {[p['label'] for p in r['passes']]}")
    for p in passes:
        ed.check(p["valid"] and p["gpu_ms"] is not None and p["gpu_ms"] >= 0, f"pass {p['index']} {p['label']} timed: {p}")
    total = sum(p["gpu_ms"] for p in passes)
    ed.check(total > 0, f"the passes took GPU time: {total}")
    ed.check(r["frame_gpu_ms"] is not None and total <= r["frame_gpu_ms"] * 1.05 + 1e-6,
             f"the passes fit in the frame: {total} vs {r['frame_gpu_ms']} ({r['semantics']})")
    ed.check(r["semantics"] in ("elapsed", "pipeline_point"), f"semantics {r['semantics']}")
    for p in passes:
        ed.check(isinstance(p["targets"], list) and "actions" in p and "draws" in p and "cpu_ms" in p, "pass fields")
    # the draw list, on request
    d = await ed.call("get_gpu_passes", include_draws=True, max_draws=50)
    ed.check(0 < len(d["draws"]) <= 50, f"draw list: {len(d.get('draws', []))}")
    ed.check(all("pipeline" in x and "elements" in x for x in d["draws"]), "draw fields")
    # the game frame's GPU time reached the frame-time ring and get_render_stats
    stats = await ed.call("get_render_stats")
    ed.check(stats["gpu"]["frame_ms"] is not None, f"get_render_stats gpu.frame_ms after timing: {stats['gpu']}")


async def test_vram_report(ed: Editor):
    await red_scene(ed)
    r = await ed.call("get_vram_report", top=500)
    ed.check(r["estimated"] is True and r["total_bytes"] > 0, "estimated bytes")
    by_key = {g["key"]: g for g in r["groups"]}
    other = by_key.get("other", {"bytes": 0})["bytes"]
    ed.check(other <= r["total_bytes"] * 0.05, f"Other is {other} of {r['total_bytes']} bytes (≤ 5%)")
    shadow = [a for a in r["allocations"] if a["category"] == "shadow_maps"]
    ed.check(any(a["owner"] == "CSM atlas" for a in shadow), f"Shadow Maps holds the CSM atlas: {[a['owner'] for a in shadow]}")
    owners = await ed.call("get_vram_report", group_by="owner", top=10)
    ed.check(owners["groups"] and owners["groups"][0]["bytes"] >= owners["groups"][-1]["bytes"], "owners largest first")
    filtered = await ed.call("get_vram_report", filter="shadow")
    ed.check(all("shadow" in (a["owner"] + a["label"] + a["category"]).lower() for a in filtered["allocations"]), "filter")
    # Vulkan (lavapipe, JASPER_EDITOR=build/linux/editor-vulkan-install/...) has timestamps: pipeline_point
    semantics = (await ed.call("get_render_stats"))["gpu"]["semantics"]
    if semantics == "pipeline_point":
        ed.check(r["driver"] and r["driver"]["used_bytes"] > 0, f"lavapipe reports its memory: {r['driver']}")
    else:
        # Mesa's llvmpipe exposes GL_NVX_gpu_memory_info (its total, not what is in use): null or that
        ed.check(r["driver"] is None or r["driver"]["source"] == "GL_NVX_gpu_memory_info", f"the GL driver's figure: {r['driver']}")


async def test_capture_pass_output(ed: Editor):
    await red_scene(ed)
    r = await ed.call("get_gpu_passes")
    # the scene's opaque colour pass: one of the passes into a colour target (the Scene view also
    # draws the editor's own layers) shows the red plane
    colour = [p for p in r["passes"] if any(t["attachment"] == "color0" for t in p["targets"])]
    ed.check(colour, "a pass with a colour target")
    centres = []
    for p in sorted(colour, key=lambda p: -p["draws"]):
        shot = await ed.call_raw("capture_pass_output", {"pass": p["index"], "attachment": "color0", "mode": "color"})
        ed.check(not shot.is_error and shot.images, f"an image of pass {p['index']} {p['label']}: {shot.text}")
        w, h, n, rows = decode_png(shot.images[0][0])
        # a quarter in from the left: the plane, not the box at the centre
        pixel = list(rows[h // 2][(w // 4) * n:(w // 4) * n + 3])
        centres.append((p["index"], p["label"], p["draws"], pixel))
        if abs(pixel[0] - 255) <= 3 and pixel[1] <= 3 and pixel[2] <= 3:
            break
    else:
        ed.fail(f"no colour pass shows the red plane: {centres}")
    depth_pass = [p for p in r["passes"] if any(t["attachment"] == "depth" and t.get("samples", 1) == 1 for t in p["targets"])]
    if depth_pass:
        # the scene's pass holds the plane and the box at two depths (an editor layer's may be empty)
        uniform = []
        for target in sorted(depth_pass, key=lambda p: -p["draws"]):
            d = await ed.call_raw("capture_pass_output", {"pass": target["index"], "attachment": "depth"})
            ed.check(not d.is_error and d.images, f"a depth image: {d.text}")
            w, h, n, rows = decode_png(d.images[0][0])
            values = {rows[y][x * n] for y in range(0, h, max(1, h // 16)) for x in range(0, w, max(1, w // 16))}
            if len(values) > 1:
                break
            uniform.append((target["index"], target["label"], target["draws"]))
        else:
            ed.fail(f"every depth image is uniform: {uniform}")
    swap = [p for p in r["passes"] if any(t["attachment"] == "swapchain" for t in p["targets"])]
    if swap:
        s = await ed.call("capture_pass_output", **{"pass": swap[0]["index"]})
        ed.check(s.get("preview_unavailable") is True and "swapchain" in s["reason"], f"swapchain: {s}")
    await ed.check_error("capture_pass_output", {"pass": 100000})
    await ed.check_error("capture_pass_output", {}, contains="No such pass")


async def test_ssao_view_passes(ed: Editor):
    """The pass labels come from the same view as the AO buffer and its Lit draws."""
    scene = await red_scene(ed)
    camera = next(item["main_camera"]["id"] for item in (await ed.call("list_scenes"))["scenes"] if item["id"] == scene)
    await ed.screenshot("scene", scene=scene, max_width=128)
    off = (await ed.call("get_render_stats", view="scene"))["ssao"]
    ed.check(off["valid"] and not off["enabled"] and not off["active"], f"a real frame with AO off: {off}")
    ed.check_eq((off["reason"], off["draws"], off["receivers"]), ("disabled", 0, 0))
    absent = (await ed.call("get_render_stats", view=123456))["ssao"]
    ed.check_eq((absent["valid"], absent["reason"], absent["raw_pass"], absent["final_pass"]), (False, "unavailable", "", ""))

    async def active(view, *, lit=True):
        await ed.screenshot(view, scene=scene, max_width=128)
        for _ in range(60):
            ao = (await ed.call("get_render_stats", view=view))["ssao"]
            if ao["valid"] and ao["active"] and ao["effective"] == "cortao" and (ao["receivers"] > 0) == lit:
                break
            await ed.call("wait", frames=3)
        else:
            ed.fail(f"{view} never drew CORTAO with lit={lit}: {ao}")
        ed.check(ao["frame"] > 0 and not ao["bypassed"] and ao["normal_source"] in ("gbuffer", "prepass"), f"{view} AO source: {ao}")
        ed.check_eq((ao["requested"], ao["requested_quality"], ao["quality"], ao["samples"]), ("cortao", "medium", "medium", 12))
        ed.check(ao["width"] > 0 and ao["height"] > 0, f"{view} AO dimensions: {ao}")
        ed.check_eq((ao["width"], ao["height"]), (ao["output_width"], ao["output_height"]))
        ed.check_eq((ao["raw_pass"], ao["final_pass"]), ("ssao cortao", "ssao cortao resolve"))
        return ao

    trial = await ed.call("set_scene_settings", scene=scene,
                          settings={"ssao_enabled": True, "ssao_method": "cortao", "ssao_quality": "medium",
                                    # Packed directions make a color preview distinguishable from grayscale visibility.
                                    "ssao_bent_normals": True})
    try:
        editor_ao = await active("scene")
        game_ao = await active("game")
        ed.check(game_ao["bent_normals"], "the Game pass packs direction channels alongside visibility")
        ed.check_eq(game_ao["camera"], camera, "a stopped Game preview follows its game camera")
        ed.check(editor_ao["camera"] != camera, "the Game view did not reuse the Scene camera's frame")
        passes = (await ed.call("get_gpu_passes", view="game"))["passes"]
        draws = {p["label"]: p["draws"] for p in passes if not p.get("skipped") and p["label"].startswith("ssao cortao")}
        for label in (game_ao["raw_pass"], "ssao cortao horizontal", game_ao["final_pass"]):
            ed.check(draws.get(label, 0) > 0, f"{label} drew in the Game view: {draws}")
        ed.check_eq(game_ao["draws"], sum(draws.values()), "the AO count includes only submitted AO draws")
        shot = await ed.call_raw("capture_pass_output", {"view": "game", "pass": game_ao["final_pass"], "mode": "r", "max_width": 128})
        ed.check(not shot.is_error and shot.images, f"capture filtered visibility without a debug setting: {shot.text}")
        gray = await ed.call_raw("capture_pass_output", {"view": "game", "pass": game_ao["final_pass"],
                                                         "mode": "visibility", "max_width": 128})
        ed.check(not gray.is_error and gray.images, f"capture grayscale AO: {gray.text}")
        width, height, channels, raw = decode_png(shot.images[0][0])
        w, h, stride, rows = decode_png(gray.images[0][0])
        ed.check_eq((w, h), (width, height))
        ed.check(stride >= 3 and all(row[0::stride] == row[1::stride] == row[2::stride] == source[0::channels]
                                     for row, source in zip(rows, raw)), "visibility shows the red plane as grayscale")
        ed.check("Cavity" not in game_ao.get("next", ""), "no duplicate crease hint with Cavity off")
        crease = await ed.call("set_scene_settings", scene=scene, settings={"post_processing": {
            "cavity_enabled": True, "cavity_type": "screen", "cavity_screen_valley": 1.0}})
        try:
            await ed.screenshot("game", scene=scene, max_width=128)
            for _ in range(60):
                drawn = (await ed.call("get_render_stats", view="game"))["ssao"]
                if "post_processing.cavity_enabled" in drawn.get("next", ""):
                    break
                await ed.call("wait", frames=3)
            else:
                ed.fail(f"Game should explain overlapping Cavity and screen AO: {drawn}")
        finally:
            await ed.call("undo", scene=scene, expect_top_id=crease["undo"]["id"])
        # The red plane is already unlit. Removing the last receiver leaves a
        # valid filter result, which does not mean any Lit draw used it.
        unlit = await ed.call("set_properties", scene=scene, entity="Caster", values={"mesh": {"receiveLights": False}})
        try:
            ready = await active("game", lit=False)
            ed.check(ready["draws"] > 0 and ready["reason"] == "no_lit_receiver", f"ready without receivers: {ready}")
        finally:
            await ed.call("undo", scene=scene, expect_top_id=unlit["undo"]["id"])
    finally:
        await ed.call("undo", scene=scene, expect_top_id=trial["undo"]["id"])
        await ed.screenshot("scene", scene=scene, max_width=128)


async def test_capture_profile(ed: Editor):
    await red_scene(ed)
    path = ed.project / "captures" / "run.jetrace.json"
    r = await ed.call("capture_profile", frames=60, save_path="captures/run.jetrace.json", timeout=600)
    ed.check_eq(r["frames"], 60, "60 frames")
    ed.check(r["path"] and Path(r["path"]).exists(), f"written: {r.get('path')}")
    ed.check("overhead_note" in r and "categories" in r and r["worst_frame"] > 0, "summary")
    trace = json.loads(path.read_text())
    ed.check_eq(trace["jasper"]["version"], 1, "jasper.version")
    main = [t["id"] for t in trace["jasper"]["threads"] if t["main"]]
    ed.check(main, "a main thread")
    frames = {e["args"]["frame"] for e in trace["traceEvents"] if e.get("ph") == "X" and e.get("tid") == main[0]}
    ed.check(len(frames) == 60, f"every frame has main-thread scopes: {len(frames)}")
    ed.check(any(e.get("ph") == "M" and e.get("name") == "thread_name" for e in trace["traceEvents"]), "thread names")
    ed.check(any(e.get("ph") == "C" for e in trace["traceEvents"]), "counters")
    ed.check(len(trace["jasper"]["frames"]) == 60 and trace["jasper"]["passes"], "frames and GPU passes in jasper")
    tree = await ed.call("get_cpu_profile", capture_id=r["capture_id"], frame="worst")
    ed.check(tree["rows"] and tree["rows"][0]["depth"] == 0, f"a tree: {tree['rows'][:3]}")
    flat = await ed.call("get_cpu_profile", capture_id=r["capture_id"], view="flat", max_rows=5)
    ed.check(len(flat["rows"]) <= 5 and flat["rows"][0]["total_ms"] >= flat["rows"][-1]["total_ms"], "flat by total")
    threads = await ed.call("get_cpu_profile", capture_id=r["capture_id"], view="threads")
    ed.check(any(t["thread"] == "Main Thread" for t in threads["rows"]), f"threads: {threads['rows']}")
    gpu = await ed.call("get_gpu_passes", capture_id=r["capture_id"])
    ed.check(gpu["passes"] and gpu["frames_with_gpu"] > 30, f"the capture's pass times: {gpu.get('frames_with_gpu')}")
    resource = await ed.session.read_resource(f"jasper://profiler/capture/{r['capture_id']}")
    ed.check(json.loads(resource.contents[0].text)["jasper"]["version"] == 1, "jasper://profiler/capture/{id}")
    # the Profiler window loads the file back (its Load button, without the file dialog)
    ui = await ed.call("focus_window", window="profiler", profiler={"load": str(path)})
    ed.check(ui["shown"], "the Profiler window")
    ed.check_eq(ui["profiler"]["frames"], 60, "the Profiler shows the capture's 60 frames")
    ed.check(ui["profiler"]["target"] != 0, "its target is the loaded capture")


async def test_capture_profile_waits_for_slow_frames(ed: Editor):
    """A capture takes every frame it asks for however long each one is, as a software-rendered
    recording's are. Seven consecutive five-second clock advances take at least 34 s even
    with os.time's whole-second resolution, past the old 30 s cap before all grace frames finish."""
    scene = await red_scene(ed)
    await ed.call("play", action="start", scene=scene)
    try:
        await ed.call("eval_lua", code="""
            Profiler.enabled = false
            local remaining = 7
            local function slow()
                if Profiler.enabled then
                    local t = os.time()
                    while os.time() - t < 5 do end
                    remaining = remaining - 1
                end
                if remaining > 0 then Timer.nextFrame(slow) end
            end
            Timer.nextFrame(slow)
            return true""")
        r = await ed.call("capture_profile", frames=2, gpu=False, timeout=600)
    finally:
        await ed.call("play", action="stop")
    ed.check_eq(r["frames"], 2, f"both slow frames were captured: {r}")
    ed.check(r["frame_ms"]["median"] >= 4000, f"the captured frames took over 4 s each: {r['frame_ms']}")


async def test_capture_game_view_passes(ed: Editor):
    """A capture taken while playing: view "game" (the engine's frame then) lists the Game view's
    camera passes with their times, as the real-GPU benches read them (docs/perf/gpu-campaign.md)."""
    scene = await red_scene(ed)
    await ed.call("play", action="start", scene=scene)
    try:
        await ed.screenshot("game", max_width=64)
        r = await ed.call("capture_profile", frames=30, gpu=True)
        game = await ed.call("get_gpu_passes", view="game", capture_id=r["capture_id"])
        every = await ed.call("get_gpu_passes", capture_id=r["capture_id"])
    finally:
        await ed.call("play", action="stop")
    labels = [p["label"] for p in game["passes"]]
    ed.check(game["frames_with_gpu"] > 10 and any("camera" in label for label in labels),
             f"the Game view's camera passes: {labels} over {game.get('frames_with_gpu')} frames")
    ed.check(set(labels) <= {p["label"] for p in every["passes"]}, f"no view has the game's passes: {every['passes']}")
    ed.check(game["frame_gpu_ms"] and game["frame_gpu_ms"]["median"] > 0, f"the Game view's GPU time: {game['frame_gpu_ms']}")


async def test_frame_times_spikes(ed: Editor):
    """Each rendered Play frame passes a zero threshold. ProfilingHints feeds the
    same tool a spike every 30 frames on a deterministic frame history (AC11)."""
    scene = await red_scene(ed)
    await ed.call("play", action="start", scene=scene)
    try:
        await ed.call("wait", frames=4)
        r = await ed.call("get_frame_times", window=3, min_frame_ms=0, monitors=["FPS", "Draw calls"])
    finally:
        await ed.call("play", action="stop")
    ed.check_eq((r["spike_count"], r["spike_interval_frames"]), (3, 1), f"consecutive frames: {r['spikes']}")
    ed.check(len(r["monitors"]["FPS"]["series"]) > 0, "the FPS monitor's series")
    await ed.check_error("get_frame_times", {"monitors": ["No such monitor"]}, contains="Monitors:")


async def test_lua_profiler(ed: Editor):
    scene = await red_scene(ed)
    stats = (await ed.call("eval_lua", code="return Profiler.frameStats()", allow_edit_mode=True))["values"][0]
    ed.check(stats["drawCalls"] > 0 and stats["fps"] >= 0 and "cpuMs" in stats, f"frameStats: {stats}")
    await ed.call("play", action="start", scene=scene)
    await ed.call("eval_lua", code="""
        local function work()
            Profiler.sample("work", function() local x = 0; for i = 1, 1000 do x = x + i end; return x end)
            Timer.nextFrame(work)
        end
        Timer.nextFrame(work)
        return true""")
    r = await ed.call("capture_profile", frames=10, gpu=False)
    tree = await ed.call("get_cpu_profile", capture_id=r["capture_id"], frame="median", filter="work")
    work = [row for row in tree["rows"] if row["name"] == "work"]
    ed.check(work and work[0]["calls"] == 1, f"one 'work' sample a frame: {tree['rows']}")
    ed.check("Lua" in work[0]["path"].split("/"), f"under Lua: {work[0]['path']}")
    # an unbalanced endSample is ignored and logged once
    await ed.call("clear_console")
    await ed.call("eval_lua", code="Profiler.endSample(); Profiler.endSample(); return Profiler.enabled")
    logged = await ed.call("read_console", contains="endSample")
    await ed.call("play", action="stop")
    ed.check_eq(len(logged["entries"]), 1, f"logged once: {logged['entries']}")


async def lua(ed: Editor, code: str):
    return (await ed.call("eval_lua", code=code))["values"][0]


# ---------------------------------------------------------------------------- attribution
# docs/specs/profiler-attribution.md: GC Alloc (AC5), Late Loads (AC13), the Load Profiler (AC14)

async def test_gc_alloc(ed: Editor):
    """A callback that makes 300 tables a frame is the top GC Alloc row of the worst allocating frame,
    and next names it; without Deep Profile Lua next says to recapture with it; frameStats has the bytes."""
    scene = await red_scene(ed)
    await ed.call("play", action="start", scene=scene)
    try:
        await ed.call("eval_lua", code="""
            local keep
            local function churn()
                local t = {}
                for i = 1, 300 do t[i] = {i, i} end
                keep = t
                Timer.nextFrame(churn)
            end
            Timer.nextFrame(churn)
            return true""")
        deep = await ed.call("capture_profile", frames=10, gpu=False, deep_lua=True)
        flat = await ed.call("get_cpu_profile", capture_id=deep["capture_id"], frame="worst_alloc", view="flat", sort="alloc",
                             max_rows=50)
        ed.check(flat["gc_alloc_bytes"] > 300 * 32, f"the frame's GC Alloc: {flat['gc_alloc_bytes']}")
        lua_rows = [row for row in flat["rows"] if row["name"].startswith("Lua ") and row["alloc_count"] >= 300]
        ed.check(lua_rows, f"a Deep Profile Lua row with its 300 tables: {flat['rows'][:8]}")
        bytes_order = [row["alloc_bytes"] for row in flat["rows"]]
        ed.check(bytes_order == sorted(bytes_order, reverse=True), f"sorted by alloc_bytes: {bytes_order[:8]}")
        where = lua_rows[0]["name"].rsplit(" ", 1)[-1]
        ed.check("next" in flat and where in flat["next"] and "allocated" in flat["next"], f"next names {where}: {flat.get('next')}")
        tree = await ed.call("get_cpu_profile", capture_id=deep["capture_id"], frame="worst_alloc", sort="alloc")
        ed.check(any(row.get("alloc_bytes", 0) > 0 for row in tree["rows"]), f"tree rows carry alloc_bytes: {tree['rows'][:5]}")

        shallow = await ed.call("capture_profile", frames=5, gpu=False)
        plain = await ed.call("get_cpu_profile", capture_id=shallow["capture_id"], frame="worst_alloc")
        ed.check(plain["gc_alloc_bytes"] > 0 and "deep_lua: true" in plain.get("next", ""),
                 f"without deep Lua: recapture with it: {plain.get('next')}")
        await ed.check_error("get_cpu_profile", {"capture_id": shallow["capture_id"], "sort": "size"}, contains="alloc")

        stats = await lua(ed, "Profiler.enabled = true; return true")
        await ed.call("wait", frames=5)
        alloc = await lua(ed, "local s = Profiler.frameStats(); Profiler.enabled = false; return s.gcAllocBytes or -1")
        ed.check(stats and alloc > 0, f"frameStats().gcAllocBytes while recording: {alloc}")
    finally:
        await ed.call("play", action="stop")


async def test_asset_loads_on_spikes(ed: Editor):
    """A module required in the middle of Play (not referenced by the scene) is a late asset read of its
    frame, counted again when read again, and next says how to load it before it is needed."""
    scene = await red_scene(ed)
    await ed.call("write_file", path="late_module.lua", content="return {answer = 42}\n")
    await ed.call("play", action="start", scene=scene)
    try:
        armed = await ed.call("get_frame_times", window=30, asset_loads=True)
        ed.check(armed["asset_reads"]["recording"], f"recording armed: {armed['asset_reads']}")
        for _ in range(2):
            await lua(ed, 'package.loaded["late_module"] = nil; return require("late_module").answer')
            await ed.call("wait", frames=3)
        r = await ed.call("get_frame_times", window=60, min_frame_ms=0, asset_loads=True)
    finally:
        await ed.call("play", action="stop")
    late = [read for read in r["late_loads"]["reads"] if "late_module.lua" in read["path"]]
    ed.check(len(late) >= 2, f"two late reads of the module: {r['late_loads']}")
    ed.check(late[-1]["late"] and late[-1]["repeat"] >= 2, f"late, read again: {late[-1]}")
    spiked = [load for spike in r["spikes"] for load in spike["loads"] if "late_module.lua" in load["path"]]
    ed.check(spiked, "the read is on its frame's spike (min_frame_ms 0: every frame)")
    ed.check("late_module.lua" in r.get("next", "") and "preload" in r["next"], f"next: {r.get('next')}")


async def test_requested_loads_are_not_late(ed: Editor):
    """What the game asked for is never a late load (review finding 6): a sound preloaded from Lua, a
    scene added on top with addChildScene (its model's reads come frames later, from the load's
    continuations), a scene preloaded with preloadScene, and a script reloaded in Play."""
    scene = await red_scene(ed)
    models = ed.project / "assets" / "models"
    models.mkdir(parents=True, exist_ok=True)
    sphere = harness.REPO / "engine" / "tests" / "core" / "fixtures" / "gltf" / "instancing" / "sphere.gltf"
    for name in ("added.gltf", "preloaded.gltf"):
        shutil.copy(sphere, models / name)
    sounds = ed.project / "assets" / "sounds"
    sounds.mkdir(parents=True, exist_ok=True)
    with wave.open(str(sounds / "beep.wav"), "wb") as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(22050)
        out.writeframes(b"\x00\x10" * 2205)
    targets = {}
    for name, model in (("AddedOnTop", "added.gltf"), ("PreloadedLater", "preloaded.gltf")):
        made = await ed.call("create_scene", name=name, type="3D", in_build=True)
        sid = made["scene"]["id"]
        await ed.call("create_entity", scene=sid, type="model", model=f"assets/models/{model}", name="Thing", select=False)
        await ed.call("save_scene", scene=sid, path=f"scenes/{name}.scene")
        targets[name] = sid
    await ed.call("write_file", path="reload_me.lua", content="return {n = 1}\n")
    await ed.call("open_scene", scene=scene)
    await ed.call("play", action="start", scene=scene)
    try:
        await ed.call("get_frame_times", window=30, asset_loads=True)
        await lua(ed, 'return require("reload_me").n')
        await ed.call("wait", frames=5)
        await lua(ed, 'return AudioSystem.preload("assets/sounds/beep.wav")')
        await lua(ed, 'SceneManager.preloadScene("PreloadedLater"); return true')
        added = await lua(ed, 'return SceneManager.addChildScene("AddedOnTop")')
        ed.check(added, "the stack was added")
        await ed.call("wait", frames=60)
        # (each spike lists its frame's reads; min_frame_ms 0 makes every frame of the window one)
        all_reads = await ed.call("get_frame_times", window=90, min_frame_ms=0, asset_loads=True)
        await ed.call("write_file", path="reload_me.lua", content="return {n = 2}\n")
        await ed.call("reload_scripts")
        await ed.call("wait", frames=10)
        r = await ed.call("get_frame_times", window=600, asset_loads=True)
    finally:
        await ed.call("play", action="stop")
    reads = r["late_loads"]["reads"]
    for path in ("beep.wav", "added.gltf", "preloaded.gltf", "reload_me.lua"):
        late = [read for read in reads if path in read["path"] and read["repeat"] > (1 if path == "reload_me.lua" else 0)]
        ed.check(not late, f"{path} asked for, not late: {late}")
    seen = {load["path"] for spike in all_reads.get("spikes", []) for load in spike["loads"]}
    # (the models were loaded in Edit mode when their GameObjects were made, and the pool keeps them:
    # only the sound is sure to be read again in Play)
    ed.check(any("beep.wav" in p for p in seen), f"the sound was read (so not-late is not vacuous): {sorted(seen)[:20]}")


async def test_load_timing(ed: Editor):
    """capture_profile load: the Play session's startup, then a scene loaded in Play, phase by phase to
    its first frame; Profiler.lastLoadTiming(); the errors name their fix."""
    scene = await red_scene(ed)
    if "load_target" not in S:
        made = await ed.call("create_scene", name="ProfilerLoadTarget", type="3D", in_build=True)
        target = made["scene"]["id"]
        await ed.call("create_entity", scene=target, type="box", name="Crate", select=False)
        await ed.call("create_entity", scene=target, type="camera", name="Main Camera", position=[0, 2, 6], select=False,
                      values={"camera": {"target": [0, 0, 0]}})
        await ed.call("save_scene", scene=target, path="scenes/ProfilerLoadTarget.scene")
        S["load_target"] = target
    await ed.check_error("capture_profile", {"load": {"startup": True}}, contains="play")
    # the first frame is the Game view's frame presented: the view is shown
    await ed.call("focus_window", window="game")
    await ed.call("play", action="start", scene=scene)
    try:
        startup = await ed.call("capture_profile", load={"startup": True})
        ed.check_eq(startup["kind"], "startup")
        ed.check(startup["first_frame_ms"] is not None and startup["first_frame_ms"] >= (startup["total_ms"] or 0) > 0,
                 f"startup: {startup}")
        ed.check(startup["phases"] and startup["phases"][0]["name"] == "Play Start", f"phases: {startup['phases']}")
        loaded = await ed.call("capture_profile", load={"scene": "ProfilerLoadTarget"})
        names = [phase["name"] for phase in loaded["phases"]]
        ed.check_eq(loaded["kind"], "scene")
        for expected in ["Unload", "Build Scenes", "Load Assets", "First Frame"]:
            ed.check(expected in names, f"{expected} in {names}")
        ed.check(names.index("Unload") < names.index("Build Scenes") < names.index("Load Assets") < names.index("First Frame"),
                 f"in order: {names}")
        ed.check(loaded["first_frame_ms"] >= loaded["total_ms"] > 0, f"times: {loaded}")
        ed.check("main_stall_ms" in loaded and "pending_at_first_frame" in loaded and "next" in loaded, f"reply: {loaded}")
        timing = await lua(ed, "local t = Profiler.lastLoadTiming(); return {t.kind, t.scene, t.firstFrameMs, #t.phases}")
        ed.check(timing[0] == "scene" and timing[1] == "ProfilerLoadTarget" and timing[2] > 0 and timing[3] >= 4,
                 f"Profiler.lastLoadTiming(): {timing}")
        await ed.check_error("capture_profile", {"load": {"scene": "No Such Scene"}}, contains="Scenes:")
        # a load Stop cuts short (asked for, never applied) ends with the Stop: the next Play's
        # startup is timed from its own start, not from the stale request (review blocker 1)
        await lua(ed, 'SceneManager.loadScene("ProfilerLoadTarget"); return true')
        await ed.call("play", action="stop")
        await ed.call("focus_window", window="game")
        await ed.call("play", action="start", scene=scene)
        fresh = await ed.call("capture_profile", load={"startup": True})
        ed.check(fresh["phases"][0]["name"] == "Play Start" and fresh["phases"][0]["start_ms"] < 1.0 and not fresh["abandoned"],
                 f"a fresh startup: {fresh['phases'][:2]}")
        ed.check(fresh["first_frame_ms"] is not None and fresh["first_frame_ms"] < startup["first_frame_ms"] + 30000,
                 f"timed from its own start: {fresh['first_frame_ms']}")
    finally:
        await ed.call("play", action="stop")
    # Play without rendering presents no frame of the game: no first frame, the first simulated one
    # apart (review blocker 2)
    await ed.call("play", action="start", scene=scene, render=False)
    try:
        hidden = await ed.call("capture_profile", load={"startup": True})
        ed.check(hidden["first_frame_ms"] is None and hidden["not_presented"] and (hidden["first_simulated_ms"] or 0) > 0,
                 f"not presented: {hidden}")
    finally:
        await ed.call("play", action="stop", render=True)


# ---------------------------------------------------------------------------- Performance sampler

async def test_performance_in_play(ed: Editor):
    """AC9: Lua Performance samples Play and get_frame_times reports the frame thread's CPU.
    AC6: a second Play starts with a fresh, stopped sampler. PerfSamplerTest crosses the old
    callback boundary on its virtual clock."""
    scene = await red_scene(ed)
    # The sampler discards seconds containing a one-second frame. Keep the software
    # renderer's workload small while collecting two real sampling intervals.
    await ed.call("configure_game_view", resolution="320x180")
    await ed.call("play", action="start", scene=scene)
    await lua(ed, "Performance.setSampling(true); return true")
    await ed.call("wait", until="Performance.getSummary().seconds >= 2", poll_frames=5)
    r = await ed.call("get_frame_times", window=120, frames=0)
    ed.check(r["main_thread_cpu_ms"] is not None and r["main_thread_cpu_ms"] > 0, f"main_thread_cpu_ms: {r.get('main_thread_cpu_ms')}")
    perf = r.get("performance") or {}
    ed.check(perf.get("seconds", 0) >= 2, f"performance: {perf}")
    ed.check(perf.get("main_thread_cpu") == "thread_clock" and "frame_ms" in perf, f"snake_case summary: {perf}")
    ed.check(await lua(ed, "return Performance.getSummary().fps.p50 > 0"), "getSummary().fps.p50 > 0")
    ed.check_eq(await lua(ed, "return #Performance.getSummary{histogram = true}.histogram.counts"), 201, "201 bins")
    await lua(ed, 'Performance.onSample(function(s) print("perf old sample " .. s.seconds) end, 30); return true')
    await ed.call("play", action="stop")

    await ed.call("play", action="start", scene=scene)
    ed.check(not await lua(ed, "return Performance.isSampling()"), "Play starts with the sampler off")
    ed.check_eq(await lua(ed, "return Performance.getSummary().seconds"), 0, "the previous Play's samples are gone")
    await ed.call("play", action="stop")
    await ed.call("configure_game_view", resolution="free")


async def test_stats_overlay_rows(ed: Editor):
    """AC12: the Game view's Stats show Main Thread CPU, and Sampling while the sampler runs."""
    scene = await red_scene(ed)
    await ed.call("configure_game_view", show_stats=True)
    try:
        await ed.call("play", action="start", scene=scene)
        await ed.call("focus_window", window="game")
        await ed.call("wait", frames=10)
        found = await ed.call("find_ui_item", label="Main Thread CPU")
        ed.check(found.get("items"), f"Main Thread CPU row: {found}")
        missing = await ed.call("find_ui_item", label="Sampling")
        ed.check(not missing.get("items"), f"no Sampling row while the sampler is off: {missing}")
        await lua(ed, "Performance.setSampling(true); return true")
        await ed.call("wait", frames=2)
        found = await ed.call("find_ui_item", label="Sampling")
        ed.check(found.get("items"), f"Sampling row: {found}")
        shot = await ed.call_raw("screenshot", {"view": "editor"})
        if shot.images:
            # the evidence, beside the run's results (build/test-results outlives the image's container)
            evidence = harness.REPO / "build" / "test-results" / "stats-overlay.png"
            evidence.parent.mkdir(parents=True, exist_ok=True)
            evidence.write_bytes(shot.images[0][0])
    finally:
        await ed.call("play", action="stop")
        await ed.call("configure_game_view", show_stats=False)


async def test_player_perf_summary(ed: Editor):
    """AC11: a prebuilt player with --perf-summary samples from its ready frame and writes the summary
    (snake_case JSON) at quit. The player quits by itself (--quit-after): run_build ends a run past its
    seconds with SIGTERM, which a player does not turn into a quit."""
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real Desktop player (the run builds its prebuilt runtime once)")
    scene = await red_scene(ed)
    # a build holds saved scenes only
    await ed.call("save_scene", scene=scene, path="ProfilerRed.scene")
    # --quit-after counts frames and the summary whole seconds: uncapped (vsync, on by default, caps
    # nothing on a virtual display and overrides the target rate) the player draws the 360 frames in
    # under a second, and the summary has none
    await ed.call("set_project_settings", values={"player.target_frame_rate": 60, "quality.vsync": False})
    runtime = await build_cache.player_runtime(ed, "glcore", "release")
    out = ed.scratch.root / "export-perf"
    cursor = (await ed.call("read_console", limit=1))["next_cursor"]
    r = await ed.call("build_project", mode="desktop", output_dir=str(out), method="prebuilt")
    if r.get("status") in ("running", "pending"):
        r = await asyncio.wait_for(wait_build(ed, r, cursor), 600)
    ed.check_eq(r.get("status", "succeeded"), "succeeded", f"{r}")
    r = r.get("result", r)
    ed.check_eq((r.get("method_used"), r.get("player_id")), ("prebuilt", runtime.name), f"{r}")
    summary = ed.scratch.root / "perf.json"
    raw = await ed.call_raw("run_build", {"after_ready": True, "quit_after": 360, "seconds": 120, "screenshot": False,
                                          "args": [f"--perf-summary={summary}"]})
    ed.check(not raw.is_error, raw.text)
    ed.check_eq(raw.value.get("exit_code"), 0, f"the player quit after its frames: {raw.value}")
    ed.check(summary.is_file(), f"--perf-summary wrote {summary}: {raw.text[-2000:]}")
    data = json.loads(summary.read_text())
    ed.check(data["seconds"] >= 3, f"seconds: {data}")
    keys = set(data) | set(data["excluded"]) | set(data.get("frame_ms", {}))
    ed.check(all(k == k.lower() for k in keys), f"snake_case keys: {sorted(keys)}")
    ed.check_eq(data.get("main_thread_cpu"), "thread_clock", f"{data}")
    ed.check(data.get("main_thread_cpu_ms", 0) > 0 and data["fps"]["p50"] > 0, f"{data}")


async def test_benchmark_device_and_main_thread_cpu(ed: Editor):
    """AC13: the benchmark's result.json has the main thread's CPU per frame and the device with the
    GPU quirks get_device_info reports."""
    info = await ed.call("get_device_info")
    project = write_project(ed.scratch.root / "bench-project", scenes=True)
    out = ed.scratch.root / "bench-result.json"
    home = ed.scratch.root / "bench-home"
    home.mkdir(exist_ok=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("XDG_")}
    env.update(HOME=str(home), LIBGL_ALWAYS_SOFTWARE="1")
    xvfb = harness.Xvfb()
    env["DISPLAY"] = xvfb.start()
    try:
        r = await asyncio.to_thread(subprocess.run, harness.editor_command() + [
            "benchmark", "--project", str(project), "--scene", "World.scene", "--frames", "30", "--warmup", "5", "--out", str(out)],
            cwd=str(ed.scratch.root), env=env, capture_output=True, text=True, timeout=600)
    finally:
        xvfb.stop()
    ed.check(r.returncode == 0, f"benchmark exit {r.returncode}: {r.stderr[-3000:]}")
    result = json.loads(out.read_text())
    ed.check(result["mainThreadCpuMs"]["mean"] is not None and result["mainThreadCpuMs"]["mean"] > 0, f"{result.get('mainThreadCpuMs')}")
    device = result["device"]
    ed.check(device["gpu"] and device["tier"], f"device: {device}")
    ed.check_eq(device["quirks"], [q["name"] for q in info["quirks"]], "the benchmark's quirks are get_device_info's")


async def test_benchmark_input_segments(ed: Editor):
    """replay-transport-and-benchmark.md AC11: benchmark --input replays a 120-frame recording after the
    warm-up and times every replayed frame: segments split at its checkpoint (60) and markers (40, 80),
    the worst frames by frame number; --compare adds the deltas; --frames with --input is refused.
    Structure only: no measured time is asserted."""
    project = write_project(ed.scratch.root / "bench-input-project", scenes=True)
    recording = project / "assets" / "run.input.json"
    recording.write_text(json.dumps({
        "format": "jasperengine-input", "version": 1, "kind": "recording", "start": "play", "fixed_fps": 60, "frames": 120,
        "events": [{"frame": 0, "type": "key", "key": "right", "action": "down"},
                   {"frame": 90, "type": "key", "key": "right", "action": "up"}],
        "checkpoints": [{"frame": 60, "hash": "0123456789abcdef"}],
        "markers": [{"frame": 40, "name": "door"}, {"frame": 80, "name": "boss"}]}))
    home = ed.scratch.root / "bench-input-home"
    home.mkdir(exist_ok=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("XDG_")}
    env.update(HOME=str(home), LIBGL_ALWAYS_SOFTWARE="1")
    xvfb = harness.Xvfb()
    env["DISPLAY"] = xvfb.start()

    def bench(*extra: str):
        return subprocess.run(harness.editor_command() + ["benchmark", "--project", str(project), "--scene", "World.scene",
                                                          "--input", str(recording), "--warmup", "5", *extra],
                              cwd=str(ed.scratch.root), env=env, capture_output=True, text=True, timeout=600)
    try:
        first = ed.scratch.root / "bench-input-1.json"
        r = await asyncio.to_thread(bench, "--out", str(first))
        ed.check(r.returncode == 0, f"benchmark --input exit {r.returncode}: {r.stderr[-3000:]}")
        result = json.loads(first.read_text())
        ed.check_eq(result["input"]["frames"], 120, f"input: {result.get('input')}")
        ed.check_eq(result["input"]["warmupFrames"], 5, "the warm-up drew before the first input frame")
        segments = result["segments"]
        ed.check_eq([(s["from"], s["to"], s["label"]) for s in segments],
                    [(0, 40, "start"), (40, 60, "door"), (60, 80, "checkpoint 60"), (80, 120, "boss")], f"segments: {segments}")
        ed.check_eq([s["frames"] for s in segments], [40, 20, 20, 40], "every replayed frame timed once, in its segment")
        worst = result["worstFrames"]
        ed.check_eq(len(worst), 10, f"worstFrames: {worst}")
        ed.check(all(0 <= w["frame"] < 120 for w in worst), f"frames in range: {worst}")
        ed.check(all(worst[i]["ms"] >= worst[i + 1]["ms"] for i in range(len(worst) - 1)), f"slowest first: {worst}")
        ed.check(set(result["frameMs"]) == {"mean", "p50", "p95", "p99", "max"}, f"frameMs: {result['frameMs']}")

        second = ed.scratch.root / "bench-input-2.json"
        r = await asyncio.to_thread(bench, "--out", str(second), "--compare", str(first))
        ed.check(r.returncode == 0, f"benchmark --compare exit {r.returncode}: {r.stderr[-3000:]}")
        compare = json.loads(second.read_text())["compare"]
        ed.check("frameMs.p95" in [m["name"] for m in compare["metrics"]], f"compare: {compare}")
        ed.check_eq(len(compare["segments"]), 4, "each segment compared with the same one")
        ed.check_eq(compare["notes"], [], "the same recording and length: nothing weakens it")
        ed.check("Compared with" in r.stderr and "frameMs.p95" in r.stderr, f"the table on stderr: {r.stderr[-2000:]}")

        r = await asyncio.to_thread(bench, "--frames", "30")
        ed.check(r.returncode == 1 and "--input measures the whole recording" in r.stderr, f"--frames refused: {r.returncode} {r.stderr[-500:]}")
    finally:
        xvfb.stop()
