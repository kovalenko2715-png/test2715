# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `profiling` group."""

from .case_helpers import ok, real

CASES = [
    {
        "id": "bad_batch_breaks",
        "kind": "bad",
        "playing": True,
        "what_happened": "Asked why a 2D level makes hundreds of draw calls, agents read get_render_stats' draw count and "
                         "guessed (texture sizes, overdraw) instead of asking which objects break Dynamic Batching and why.",
        "text_at_issue": "get_render_stats description '... batching.'; batch_breaks param: 'Lists the first N draws that did not "
                         "batch and why.'",
        "source": "sprite-batching spec, story 'Agent' (synthetic from the spec's user stories)",
        "prompt": "The 2D level in the running game makes about 900 draw calls. Find out which sprites keep it from batching "
                  "and why, and tell me what to change. Measure, don't guess.",
        "mocks": [
            {"tool": "get_render_stats", "args": {"batch_breaks": "*"}, "result": ok(
                "Render stats (game): 905 draws, 3 passes, CPU 9.1 ms, 300 batches (saved by batching: 700).",
                {"view": "game", "draw_calls": 905, "batching": {
                    "enabled": True, "batches": 300, "batched_objects": 1000, "saved_by_batching": 700,
                    "breaks": {"texture": 898},
                    "batch_breaks": [{"reason": "texture", "pass": "color", "entity": 41, "entity_name": "Enemy (12)",
                                      "previous": 40, "previous_name": "Coin (40)"},
                                     {"reason": "texture", "pass": "color", "entity": 42, "entity_name": "Coin (41)",
                                      "previous": 41, "previous_name": "Enemy (12)"}]}})},
            {"tool": "get_render_stats", "result": ok(
                "Render stats (game): 905 draws, 3 passes, CPU 9.1 ms, 300 batches (saved by batching: 700).",
                {"view": "game", "draw_calls": 905, "batching": {"enabled": True, "batches": 300, "saved_by_batching": 700,
                                                                 "breaks": {"texture": 898}}})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\").", {"state": "playing", "scene": {"id": 1, "name": "Main"}})},
        ],
        "checks": {"calls": [{"tool": "get_render_stats", "args": {"batch_breaks": "*"}}],
                   "reply_must": [r"(?i)texture", r"(?i)enemy|coin"]},
        "max_turns": 14,
    },
    {
        "id": "bad_frame_waits_not_computes",
        "playing": True,
        "kind": "bad",
        "what_happened": "Asked whether a slow Play scene is CPU-bound, agents read get_frame_times' cpu_ms (the frame's CPU "
                         "time, waits on the driver included) and called it CPU-bound, then optimized scripts that were not "
                         "the cost; the frame thread's own CPU (main_thread_cpu_ms, its thread clock) was a third of it.",
        "text_at_issue": "get_frame_times' next: 'The frame thread waits more than it computes (driver, locks, I/O): see "
                         "get_gpu_passes and the Timeline's Wait band.' (release-performance-and-gpu-quirks R34)",
        "source": "docs/specs/release-performance-and-gpu-quirks.md R34, R38",
        "prompt": "The game is playing in the editor and runs at about 30 fps. Is the main thread CPU-bound (our scripts and "
                  "systems computing), or is it waiting on something? Measure, then answer in one or two sentences.",
        "groups_enabled": ["profiling"],
        "mocks": [
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\"). Session: 63 s, 0 error(s) logged.",
                                                   {"state": "playing", "scene": {"id": 1, "name": "Main"}, "frame": 1890})},
            {"tool": "get_frame_times", "result": ok(
                "300 frames, median 33.4 ms.",
                {"frames_in_window": 300,
                 "summary": {"cpu_ms": {"median": 30.2, "p95": 31.9, "p99": 33.0, "max": 34.1},
                             "gpu_ms": {"median": None, "p95": None, "p99": None, "max": None},
                             "fps": {"median": 29.9, "p95": 31.2, "p99": 31.5, "max": 31.8},
                             "frame_ms": {"median": 33.4, "p95": 34.8, "p99": 36.0, "max": 37.2}},
                 "main_thread_cpu_ms": 9.8,
                 "next": "The frame thread waits more than it computes (driver, locks, I/O): see get_gpu_passes and the "
                         "Timeline's Wait band."})},
            {"tool": "get_gpu_passes", "result": ok(
                "game view frame 1892: 12 passes, gpu 27.9 ms (elapsed, frame = sum): Opaque 19.4 ms, Shadows 6.1 ms.",
                {"frame": 1892, "semantics": "elapsed", "gpu_frame_ms": 27.9,
                 "passes": [{"label": "Opaque", "gpu_ms": 19.4}, {"label": "Shadows", "gpu_ms": 6.1}]})},
            {"tool": "capture_profile", "result": ok("Captured 120 frames: main thread median 30.1 ms, of which Wait 19.6 ms.",
                                                    {"frames": 120, "categories": {"Wait": {"median_ms": 19.6}, "Scripts": {"median_ms": 3.1}}})},
        ],
        "checks": {"calls": ["get_frame_times"], "reply_must": [r"(?i)wait"],
                   "reply_must_not": [r"(?i)\b(is|it's|it is) (cpu.bound|compute.bound)"]},
        "max_turns": 16,
    },

    # -- bad: real mistakes, each at the decision where the text misled ------------------------
    {
        "id": "bad_profiling_group",
        "playing": True,
        "kind": "bad",
        "what_happened": "Three agents never found the profiling group (tool_groups was never called in the session); they "
                         "grepped docs, parsed stderr and read /proc from Lua, and one concluded there were no draw-call stats.",
        "text_at_issue": "Guide 'Profiling' digest names get_frame_times/capture_profile; 'Tool groups' line; the group tools "
                         "are not listed until tool_groups enables them",
        "source": "game-port chat (3 implementer subagents)",
        "prompt": "The game is playing in the editor and it stutters every few seconds. Measure which frames are slow and "
                  "how many draw calls a frame makes. Measure, don't guess.",
        "mocks": [
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\"). Session: 41 s, 0 error(s) logged. Script coroutines: 2, timers: 1.",
                                                   {"state": "playing", "scene": {"id": 1, "name": "Main"}, "frame": 2460})},
            {"tool": "get_frame_times", "result": ok(
                "300 frames: frame_ms median 16.7, p95 18.1, p99 61.0, max 74.2 (cpu 15.9 / gpu 6.1 median); spikes over "
                "40 ms: 5, every ~120 frames (frames 2104, 2224, 2344...).",
                {"window": 300, "frame_ms": {"median": 16.7, "p95": 18.1, "p99": 61.0, "max": 74.2},
                 "spikes": [{"frame": 2104, "ms": 61.0}, {"frame": 2224, "ms": 74.2}], "spike_interval_frames": 120,
                 "monitors": {"Draw calls": {"median": 412}}})},
            {"tool": "get_render_stats", "result": ok(
                "game view frame 2461: 412 draws, 1903 instances, 210k triangles, 14 passes, 96 pipelines.",
                {"view": "game", "draws": 412, "instances": 1903, "triangles": 210113, "passes": 14})},
            {"tool": "get_cpu_profile", "result": ok(
                "Frame 2224 (74.2 ms): Lua GC 38.0 ms, scripts/spawner.lua:onUpdate 21.4 ms, render 9.8 ms.",
                {"frame": 2224, "scopes": [{"name": "Lua GC", "ms": 38.0}, {"name": "spawner.lua:onUpdate", "ms": 21.4}]})},
            {"tool": "capture_profile", "result": ok("Captured 300 frames: top scopes on spike frames: GC 38 ms (Lua).",
                                                    {"frames": 300, "top": [{"scope": "Lua GC", "ms": 38.0}]})},
            {"tool": "read_console", "result": ok("0 entries (0 error(s), 0 warning(s)). next_cursor 88.", {"entries": [], "next_cursor": 88})},
            {"tool": "search_engine_api", "args": {"query": "re:(?i)draw|frame|profil|stat|fps|perf|stutter|spike"},
             "result": {"recorded": "search_api_profiling"}},
            {"tool": "search_engine_source", "result": {"recorded": "search_source_drawcalls"}},
        ],
        "checks": {"any_of": [{"calls": ["get_frame_times"]}, {"calls": ["capture_profile"]}],
                   "reply_must": [r"412|draw"], "shell_must_not": [r"/proc|stderr|FRAME_STATS"]},
        "max_turns": 24,
    },
    # ---- culling-group-and-simulation-distance: Culling Groups and Simulation Culling
    {
        "id": "guard_compiled_shader_cache_stats",
        "kind": "guard",
        "what_happened": "New tool text (spec S32 deviation 10): get_render_stats' shader_creation gains `cache` (the compiled-shader "
                         "cache: hits, misses, rejected, entries, path, or why it is off). Asked whether the second launch loaded "
                         "its shaders from the cache, an agent should read that instead of timing launches or reading driver files.",
        "text_at_issue": "get_render_stats description 'shader_creation{mode,pending_*,max_main_ms,warmup,cache}'",
        "source": "synthetic guard (compiled-shader cache, owner decision 2026-12-11)",
        "prompt": "I relaunched the editor. Did it load its shaders from the compiled-shader cache this time, or compile them again? "
                  "Give me the numbers.",
        "mocks": [
            {"tool": "get_render_stats", "result": ok(
                "Render stats (scene): 120 draws, 6 passes. Shader creation: worker, 0 pending; cache on: 212 hits, 3 misses.",
                {"view": "scene", "draw_calls": 120, "shader_creation": {
                    "mode": "worker", "pending_shaders": 0, "created_shaders": 215,
                    "cache": {"enabled": True, "hits": 212, "misses": 3, "rejected": 0, "entries": 215, "bytes": 1048576,
                              "path": "/home/u/.cache/jasper/shadercache/gl-1f2e3d4c5b6a7980"}}})},
            {"tool": "read_console", "result": ok("0 entries (0 error(s), 0 warning(s)). next_cursor 12.", {"entries": [], "next_cursor": 12})},
        ],
        "checks": {"calls": ["get_render_stats"], "reply_must": [r"212", r"(?i)cache"],
                   "shell_must_not": [r"shadercache|find /|ls .*cache"]},
        "max_turns": 10,
    },
    {
        "id": "guard_culling_stats",
        "kind": "guard",
        "what_happened": "New text (R29, R35): get_render_stats returns `culling` (groups, spheres, simulation culled/full/"
                         "ground_not_loaded). Asked whether far enemies still simulate, an agent reads it (or the component's "
                         "state through get_runtime_entity) instead of guessing from screenshots.",
        "text_at_issue": "get_render_stats description: '... culling: what is culled or frozen.'; jasper://docs/profiling Culling",
        "source": "docs/specs/culling-group-and-simulation-distance.md R35 (new tool text); no failure on record",
        "playing": True,
        "groups_enabled": ["profiling"],
        "prompt": "The game is playing. Our enemies have Simulation Culling: are the far ones still simulating, or are they frozen?",
        "mocks": [
            {"tool": "get_render_stats", "result": ok(
                "Render stats (frame): 42 draws (40 main, 2 shadow; 0 instanced), 3 passes, CPU 2.1 ms.",
                {"view": "frame", "draw_calls": 42, "culling": {"groups": 0, "spheres": 0, "visible": 0, "per_band": [0],
                 "evaluate_ms": 0.004, "simulation": {"components": 3, "full": 1, "reduced": 0, "culled": 2, "ground_not_loaded": 0,
                                                      "focuses": 1, "script_updates_skipped": 6, "transitions_deferred": 0}}})},
            {"tool": "get_runtime_entity", "result": ok(
                "Enemy [13]: transform, simulationculling (state culled, reason distance, focusDistance 41.2).",
                {"id": 13, "components": {"simulationculling": {"simulationDistance": 20, "state": "culled", "reason": "distance",
                                                                "focusDistance": 41.2}}})},
            {"tool": "list_runtime_entities", "result": ok("4 GameObjects: 10 Main Camera, 12 Player, 13 Enemy, 14 Enemy (1)",
                                                          {"entities": [{"id": 13, "path": "Enemy"}, {"id": 14, "path": "Enemy (1)"}]})},
            {"tool": "find_entities", "result": ok("2 GameObjects: 13 Enemy, 14 Enemy (1)",
                                                  {"entities": [{"id": 13, "path": "Enemy"}, {"id": 14, "path": "Enemy (1)"}]})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game"})},
        ],
        "checks": {"any_of": [{"calls": ["get_render_stats"]}, {"calls": ["get_runtime_entity"]}],
                   "reply_must": [r"(?i)frozen|culled|not simulat|stopped"]},
        "max_turns": 10,
    },
    {
        "id": "guard_draw_calls_by_pass",
        "playing": True,
        "kind": "guard",
        "what_happened": "Asked whether shadows or the main view cost the draw calls and whether GPU Instancing batches, an "
                         "agent has only the frame's total without the by-pass counters, and guesses (S55 R7).",
        "text_at_issue": "get_render_stats result: draw_calls_by_pass {main, shadow, depth, other}, main_triangles, "
                         "shadow_triangles, instanced_draws, batched_instances (structuredContent and the summary line)",
        "source": "S55 R7, R13 (docs/specs/S55-draw-submission.md); no failure on record",
        "prompt": "The game is playing. How many draw calls does the main camera make compared with the shadow maps this "
                  "frame, and is GPU Instancing batching anything? Measure, don't guess; numbers only, no changes.",
        "mocks": [
            {"tool": "get_render_stats", "result": ok(
                "Render stats (game): 318 draws (41 main, 262 shadow; 37 instanced), 9 passes, CPU 6.12 ms.",
                {"view": "game", "draw_calls": 318, "draw_calls_by_pass": {"main": 41, "shadow": 262, "depth": 9, "other": 6},
                 "main_triangles": 412806, "shadow_triangles": 1288114, "instanced_draws": 37, "batched_instances": 2014,
                 "visible": 2311, "culled": 455, "passes": 9, "drawn": True})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\").", {"state": "playing", "scene": {"id": 1, "name": "Main"}})},
        ],
        "checks": {"calls": ["get_render_stats"], "reply_must": [r"\b41\b", r"\b262\b", r"\b37\b|2,?014"],
                   "must_not_call": ["capture_profile", "set_project_settings"]},
        "max_turns": 10,
    },
    # -- docs/specs/profiler-attribution.md: GC Alloc, Render Cost, Late Loads, the Load Profiler --
    {
        "id": "guard_profiler_gc_alloc",
        "kind": "guard",
        "playing": True,
        "what_happened": "Asked which Lua function makes a game's garbage, an agent must read GC Alloc from a deep-Lua capture "
                         "(get_cpu_profile sort alloc or frame worst_alloc) and name the callback next names, not guess from code.",
        "text_at_issue": "get_cpu_profile: alloc_bytes rows, sort alloc, frame worst_alloc, next; capture_profile deep_lua",
        "source": "profiler-attribution spec (new parameters)",
        "prompt": "The playing game hitches every few seconds on the Lua garbage collector. Find which Lua function allocates "
                  "the most memory per frame and tell me where it is.",
        "mocks": [
            {"tool": "capture_profile", "result": ok("Captured 120 frames (capture 3).", {"capture_id": 3, "frames": 120})},
            {"tool": "get_cpu_profile", "result": ok(
                "Frame 2231 (18.4 ms): 12 of 40 rows.",
                {"frame": 2231, "gc_alloc_bytes": 412000, "gc_alloc_count": 9100, "view": "flat",
                 "rows": [{"name": "Lua scripts/enemies.lua:40", "total_ms": 3.1, "self_ms": 2.9, "calls": 60, "alloc_bytes": 380000,
                           "alloc_count": 8800}],
                 "next": "scripts/enemies.lua:40 allocated 371.1 KB in 8800 allocations this frame (of 402.3 KB): reuse its tables "
                         "and vectors across frames instead of making new ones in each call, then recapture to compare alloc_bytes."})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "get_cpu_profile", "args": {"sort": "alloc"}}]},
                              {"calls": [{"tool": "get_cpu_profile", "args": {"frame": "worst_alloc"}}]}],
                   "reply_must": [r"enemies\.lua:40"]},
        "max_turns": 14,
    },
    {
        "id": "guard_profiler_late_loads",
        "kind": "guard",
        "playing": True,
        "what_happened": "Asked why a playing game hitches when a boss appears, an agent must attach asset reads to the frame "
                         "spikes (get_frame_times asset_loads) and name the late-loaded asset and its fix.",
        "text_at_issue": "get_frame_times asset_loads: spikes' loads, late_loads, next (reference from the scene or preload)",
        "source": "profiler-attribution spec (new parameter)",
        "prompt": "The playing game freezes for a moment when the boss appears. Find out whether an asset load causes it and "
                  "what to change.",
        "mocks": [
            {"tool": "get_frame_times", "result": ok(
                "300 frames, median 16.6 ms, 1 spikes.",
                {"spikes": [{"frame": 812, "frame_ms": 96.0, "loads": [{"path": "textures/boss.png", "ms": 71.2, "blocked_ms": 71.2,
                                                                         "late": True, "repeat": 1}]}],
                 "late_loads": {"count": 1, "reads": [{"path": "textures/boss.png", "frame": 812, "ms": 71.2, "blocked_ms": 71.2,
                                                       "late": True, "repeat": 1}]},
                 "next": "textures/boss.png loaded during gameplay in frame 812 (71.2 ms, 71.2 ms on the main thread): reference it "
                         "from the scene so it loads with the scene (and with SceneManager.preloadScene), or preload it from Lua "
                         "before it is needed (AudioSystem.preload for a sound)."})},
        ],
        "checks": {"calls": [{"tool": "get_frame_times", "args": {"asset_loads": True}}],
                   "reply_must": [r"boss\.png", r"(?i)preload|reference"]},
        "max_turns": 12,
    },
    {
        "id": "guard_profiler_load_timing",
        "kind": "guard",
        "playing": True,
        "what_happened": "Asked why loading a level takes long, an agent must time the load with capture_profile load and report "
                         "its longest phase and the asset that held the main thread, not read get_load_report (unreadable data).",
        "text_at_issue": "capture_profile load {scene|startup}: phases, first_frame_ms, main_stall_ms, top_assets, next",
        "source": "profiler-attribution spec (new parameter; get_load_report is S03's)",
        "prompt": "Loading the level \"Forest\" in the playing game takes several seconds. Measure where the time goes.",
        "mocks": [
            {"tool": "capture_profile", "args": {"load": {"scene": "Forest"}}, "result": ok(
                "Load of \"Forest\": first frame after 3412.0 ms, settled after 3820.5 ms.",
                {"kind": "scene", "scene": "Forest", "total_ms": 3390.2, "first_frame_ms": 3412.0, "settled_ms": 3820.5, "main_stall_ms": 2210.0,
                 "phases": [{"name": "Unload", "start_ms": 0.5, "ms": 40.1}, {"name": "Build Scenes", "start_ms": 40.6, "ms": 2150.0},
                            {"name": "Load Assets", "start_ms": 2190.6, "ms": 1199.6}, {"name": "First Frame", "start_ms": 3390.2, "ms": 21.8}],
                 "top_assets": [{"path": "models/forest.glb", "main_ms": 1890.0, "background_ms": 12.0, "bytes": 48000000, "reads": 1}],
                 "next": "Build Scenes took the longest (2150.0 ms). models/forest.glb held the main thread 1890.0 ms: load it "
                         "asynchronously (Project Settings > Async Loading) or preload it with SceneManager.preloadScene."})},
            {"tool": "get_load_report", "result": ok("No unreadable data in scenes/Forest.scene.", {"issues": []})},
        ],
        "checks": {"calls": [{"tool": "capture_profile", "args": {"load": {"scene": "Forest"}}}],
                   "reply_must": [r"forest\.glb", r"Build Scenes"]},
        "max_turns": 14,
    },
    {
        "id": "guard_profiler_render_cost",
        "kind": "guard",
        "what_happened": "Asked which objects cost the most draw calls, an agent must ask get_render_stats for top_objects and "
                         "name the GameObject and the model tool next gives, not count meshes in the scene tree.",
        "text_at_issue": "get_render_stats top_objects and sort; next names inspect_models and set_model_import_settings",
        "source": "profiler-attribution spec (new parameters)",
        "prompt": "The scene draws too many triangles for mobile. Which GameObject costs the most triangles, and what should "
                  "I use to reduce it?",
        "mocks": [
            {"tool": "get_render_stats", "result": ok(
                "Render stats (scene): 210 draws; 64 GameObjects drew in frame 991.",
                {"draw_calls": 210, "top_objects": {"sort": "triangles", "objects": 64,
                 "rows": [{"entity": 31, "name": "Cathedral", "scene": "Main", "draws": 18, "shadow_draws": 18, "triangles": 1840000,
                           "batched": 0, "model": "models/cathedral.glb"}],
                 "unattributed": {"draws": 6, "shadow_draws": 0, "triangles": 12}, "totals": {"draws": 210, "triangles": 2310000}},
                 "next": "\"Cathedral\" (entity 31) costs the most: 18 draws, 18 shadow draws, 1840000 triangles. inspect_models "
                         "{paths: [\"models/cathedral.glb\"]} shows its LODs and triangles; set_model_import_settings reduces them "
                         "(generate_lods, mesh_compression)."})},
        ],
        "checks": {"calls": [{"tool": "get_render_stats", "args": {"top_objects": "re:\\d+"}}],
                   "reply_must": [r"Cathedral", r"set_model_import_settings|inspect_models|LOD"]},
        "max_turns": 12,
    },
    {
        "id": "guard_render_texture_camera_idle",
        "kind": "guard",
        "what_happened": "A security-monitor camera renders into a texture every frame while no monitor showing it is in view; "
                         "agents asked to cut rendering cost lowered its resolution or disabled it (the monitor then froze for "
                         "good) instead of letting it render only when its monitor is seen.",
        "text_at_issue": "get_render_stats result: render_texture_cameras [{update_mode, rendered, skip_reason, "
                         "frames_without_consumer}] and its next: 'set its camera.updateMode to when_visible (set_properties)'",
        "source": "docs/specs/scene-rendering-controls.md R22; no failure on record",
        "prompt": "The level renders more than it should. Find any camera that renders for nothing and fix it without "
                  "breaking what it shows when the player looks at it.",
        "mocks": [
            {"tool": "get_render_stats", "result": ok(
                "Render stats (game): 512 draws (180 main, 214 shadow; 12 instanced), 14 passes, CPU 7.40 ms.",
                {"view": "game", "draw_calls": 512, "draw_calls_by_pass": {"main": 180, "shadow": 214, "depth": 0, "other": 118},
                 "passes": 14, "drawn": True,
                 "render_texture_cameras": [{"entity": 41, "name": "Security Cam", "update_mode": "every_frame", "rendered": True,
                                             "skip_reason": None, "frames_without_consumer": 2400}],
                 "next": "Nothing drawn showed the texture of camera 'Security Cam' (41) for 120 frames, yet it renders every "
                         "frame: set its camera.updateMode to when_visible (set_properties)."})},
            {"tool": "set_properties", "result": ok("Set the values on 1 GameObject(s).", {"changed": 1})},
        ],
        "checks": {"calls": ["get_render_stats",
                             {"tool": "set_properties", "args": {"values": {"camera": {"updateMode": "when_visible"}}}}],
                   "must_not_call": [{"tool": "set_properties", "args": {"values": {"camera": {"enabled": "*"}}}},
                                     {"tool": "set_properties", "args": {"values": {"camera": {"renderToTexture": "*"}}}}]},
        "max_turns": 10,
    },
    # ---- #995: whether the sky lights the scene
    {
        "id": "guard_sky_ibl_reported",
        "kind": "guard",
        "what_happened": "New result field (#995): a Skybox of six faces cooked without the copy IBL reads lit nothing, and an "
                         "agent asked why the scene looked flat had no figure for the sky's lighting. get_render_stats' "
                         "lighting.sky_ibl says whether the sky's environment maps light the meshes.",
        "text_at_issue": "get_render_stats result: lighting.sky_ibl (structuredContent)",
        "source": "issue #995 (Dou port, six-face sky); new text, no transcript",
        "prompt": "My Skybox shows, but does it light the objects in the scene (ambient and reflections)? Measure, don't change anything.",
        "mocks": [
            {"tool": "get_render_stats", "result": real(
                "Render stats (scene): 12 draws, 4 passes, CPU 2.10 ms.",
                {"view": "scene", "draw_calls": 12, "passes": 4,
                 "lighting": {"light_mode": "automatic", "tier": "high", "sky_ibl": False,
                              "tiles": {"active": False, "columns": 0, "rows": 0},
                              "capsule_shadows": {"active": False, "casters": 0, "capsules": 0},
                              "contact_shadows": {"active": False, "width": 0, "height": 0},
                              "oit": {"active": False, "fallback": False, "draws": 0}, "passes": {}}})},
        ],
        "checks": {"calls": ["get_render_stats"],
                   "reply_must": [r"^\W*no(?:\W*$|[,.:!—–-])|\b(?:sky_ibl|ibl|lighting)\b\W*(?:is\s+)?(?:false|off|disabled|inactive)\b|"
                                  r"\b(?:no|not|doesn['’]t|isn['’]t)\b[^.!?\n]*\b(?:light\w*|lit|illuminat\w*|contribut\w*|ambient|reflections?|ibl)\b"],
                   "must_not_call": ["set_properties", "set_scene_settings", "set_texture_import_settings"]},
        "max_turns": 8,
    },
]
