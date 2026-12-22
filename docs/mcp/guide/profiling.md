# Profiling and render diagnostics

How to measure a scene with the editor's tools (spec S15). The same data is in **Window >
Analysis > Profiler** and **Window > Analysis > Frame Debugger** for a human.

## The tools

They are the `profiling` tool group: `tool_groups` lists it in the session's tools, and each
tool is callable by name without it.

| Tool | What it answers |
|---|---|
| `get_render_stats` | the last frame of a view: draws, instances, triangles, passes, pipelines and bindings applied, uniform and upload bytes, alive resources, pipeline cache, `cpu_ms`, `fps`, `gpu {available, reason, frame_ms, semantics}`, `batching` (Dynamic Batching, below) (also `jasper://stats`); `samples: N` reads the next N frames too and adds `samples` (min, avg, max of the draws, main draws, instanced draws, triangles and `cpu_ms`): one frame swings after a camera move; `top_objects: N` (with `sort` draws, triangles or shadow_draws) the GameObjects that cost the most (below) |
| `get_frame_times` | the always-on history of 600 frames: median/p95/p99/max of `frame_ms`, `cpu_ms`, `gpu_ms`, `fps`; spikes over `min_frame_ms` with `spike_interval_frames`; the newest frames; monitor series; `asset_loads: true` each spike's asset reads and the late loads (below) |
| `capture_profile` | records N frames (views redraw meanwhile), then: `capture_id`, summaries, per-category ms, `worst_frame`, `overhead_note`, `path` when `save_path` is given; `load` times a scene load or Play's startup instead (below) |
| `get_cpu_profile` | one frame of a capture (or of the live recording): the scope tree of a thread, flat rows over every thread, or each thread's busy %; rows carry `alloc_bytes`/`alloc_count` (Lua GC Alloc), `sort: alloc` and `frame: worst_alloc` find the garbage |
| `get_gpu_passes` | the ordered passes of a view's frame: targets, load/store actions, draws, triangles, `cpu_ms`, `gpu_ms`; with `capture_id`, per-label GPU ms over the capture |
| `capture_pass_output` | an image of what one pass wrote (colour, alpha, depth, one channel) |
| `get_vram_report` | the estimated bytes of every GPU image and buffer by category or owner, the largest ones, the peak, the driver's own figure where it reports one |

The view (`view`) is omitted for the engine's frame (the running game while playing, else the
Scene view), `"game"` or `"scene"` by name, or a view tag.

## Workflows

**Is it fast enough?** `get_frame_times` (window 300). Compare `frame_ms` p95 with the budget
(16.7 ms at 60 fps). `cpu_ms` is the main thread's work without presenting and waiting; `gpu_ms`
is the game frame's GPU time while GPU timing runs.

**Game frame rate on a device?** Run the player with `--perf-summary=<file>` and read it (the
Performance summary of its gameplay; Lua `Performance` in Play, `get_frame_times.performance`).

**Find the worst frame and why.** `capture_profile frames=120` then `get_cpu_profile
capture_id=<id> frame=worst` (tree), `view=flat` (what costs most over every thread) and
`view=threads` (are the job workers busy?). `filter` narrows rows by name.

**Which pass costs the GPU time?** `get_gpu_passes` arms GPU timing, waits until the times of a
frame arrive (a few frames late) and lists every pass with `gpu_ms`. Over many frames:
`capture_profile frames=300` then `get_gpu_passes capture_id=<id>` gives median/p95/p99/max per
pass label. A game script that checks its own GPU budget sets `Profiler.gpuTiming = true` and reads
`Profiler.frameStats().gpuPasses` (`jasper://docs/lua-api`, 2.14).

**Which Lua function makes garbage (GC spikes)?** `capture_profile frames=120 deep_lua=true`, then
`get_cpu_profile capture_id=<id> frame=worst_alloc view=flat sort=alloc`. Rows count the Lua
memory each scope allocated (`alloc_bytes`, new blocks in `alloc_count`); with `deep_lua` a
callback is its own row (`Lua <file>:<line>`), and `next` names the top one. Without `deep_lua`
`next` says to recapture with it. Lua reads its frame's bytes from
`Profiler.frameStats().gcAllocBytes` while the profiler records.

**Which GameObjects cost the draws?** `get_render_stats top_objects=10 sort=draws|triangles|shadow_draws`
records one frame's draws and replies `top_objects {rows [{kind, entity, name, objects, scene,
draws, shadow_draws, triangles, model}], unattributed, totals}`: the rows plus `unattributed`
(sky, post-processing, UI, overlays) add up to `totals`. A draw that merged objects (Dynamic
Batching, GPU Instancing) is a `kind: "batch"` row named by its first object, with `objects` the
count it merged: its cost is theirs together. `draws` leaves the shadow maps' out
(`shadow_draws`). `next` names the top one and `inspect_models` / `set_model_import_settings` for
its model. For a picture, `set_scene_camera display={draw_mode: "render_cost",
render_cost_metric: "draws"|"triangles"|"shadow_draws"}` and a Scene view screenshot (unbatched
figures, as every analysis Draw Mode).

**Does a spike load an asset?** In Play, `get_frame_times asset_loads=true min_frame_ms=<ms>`:
each spike gets `loads [{path, ms, blocked_ms, late, repeat}]`, and `late_loads` lists the
reads made during gameplay outside a load the game asked for. The call also records reads for
10 minutes from now: with nothing recorded yet, reproduce the hitch and call again. `next`
names the worst late read: reference the asset from the scene (it loads with it and with
`SceneManager.preloadScene`) or preload it from Lua before it is needed.

**Where does a load's time go?** In Play, `capture_profile load={scene: "<name>"}` loads it and
waits; `load={startup: true}` reads the Play session's start. The reply: `total_ms` (to loaded),
`first_frame_ms` (to the first frame drawn after), `settled_ms` (to nothing left uploading),
`main_stall_ms`, `pending_at_first_frame`, `phases [{name, start_ms, ms, main_thread}]`,
`top_assets [{path, main_ms, background_ms, bytes, reads}]` and `next`. Lua:
`Profiler.lastLoadTiming()`. (`get_load_report` is something else: unreadable scene data.)

**What did a pass draw?** `capture_pass_output pass=<index or label> attachment=color0|depth
mode=color|depth|alpha|r|g|b|visibility`. Depth is normalised to the range it holds. Swapchain passes and
MSAA depth without a resolve image reply `preview_unavailable` with the reason.

**Which AO ran?** Read `get_render_stats` for that view. In `ssao`, check `effective`,
`samples` and `receivers`. Capture `final_pass` in the same view with `mode:"visibility"` for
grayscale screen AO (`jasper://docs/lighting`).

**Where does the VRAM go?** `get_vram_report` (by category), `group_by=owner` (by asset or
subsystem), `filter=shadow`. Bytes are estimates from sizes, formats, mips, slices and samples
(drivers pad, tile and compress); `driver` is what the driver reports (Vulkan
VK_EXT_memory_budget, D3D11, Metal, GL NVX/ATI meminfo), null where it reports nothing.

## Dynamic Batching

Consecutive Sprites, small meshes (one submesh, at most 64 vertices, built-in shader) and UI
elements (at most 256 vertices) that share a pipeline, textures and their unbaked values draw as
one draw call. `get_render_stats` returns `batching`: `batches`, `batched_objects`,
`saved_by_batching`, `drawn_alone`, `settled` (objects whose baked vertices were reused),
`culled`, `reordered`, `upload_bytes` and `breaks` (counts by reason). `batch_breaks: N` lists the
first N breaks of the frame with the entity, the object before it and the pass; `get_gpu_passes
include_draws` marks batch draws with `batch_items` and `batch_break`. The setting is
`graphics.dynamic_batching` (`set_project_settings`), `Engine.dynamicBatching` in Lua: on and off
draw the same image (compare two `screenshot`s).

| Reason | What to change |
|---|---|
| `texture` | the objects show other textures: put their frames in one sprite sheet, or group siblings by texture in the hierarchy (2D cameras also batch past objects that do not overlap) |
| `pipeline` | another shader variant or render state (blend, alpha mode, lighting, cull) |
| `color_factor`, `material_params`, `alpha_cutoff`, `uv_sets`, `depth_material` | per-object material values the variant does not read from vertices (a shader without vertex colour keys its colour) |
| `object_lights` | lit objects reached by different lights (or over the light cap) |
| `ui_color`, `text_params` | Texts of another colour or outline |
| `scissor`, `origin_cell`, `mirrored`, `run_vertex_limit` | a clip rect, a 4,096-unit cell boundary (cells laid around the main camera), a mirroring scale, 65,536 vertices |
| `foreign_draw` | something that never batches drew in between (Points, Lines, particles, video, HTML UI) |
| `sort_bucket` | another Sorting Layer, Order in Layer or Sorting Group: put sprites that may batch in one (`jasper://docs/rendering-2d`) |
| `pixel_snap` | a Pixel Perfect Camera snaps one sprite by its corners, the other by its pivot (rotated): keep them apart in the hierarchy |
| `custom_params` | `library:sprite` values that are not per sprite (outline colour, hue): give the sprites one material's values |
| `ineligible_frame_rect` | OUTLINE or OVERLAY on a mesh that is not a Sprite (MeshPolygon): use a Sprite |
| `ineligible_pixel_snap_pivot` | a rotated UI element under a Pixel Perfect Camera |
| `ineligible_*` | drawn alone: custom shader or a library one other than `library:sprite`, extra pass, Render On Top, IBL, skinning, lattice, Vertex Animation, LODs, more than one submesh, too many vertices, a render-target texture, a fake billboard, a Sprite Batch (it draws instanced) |

## Culling

**Are far enemies still simulating?** Read it, don't guess from a screenshot: `get_render_stats`
returns `culling` while the playing scenes have a Culling Group or a Simulation Culling component
(absent otherwise): `groups`, `spheres`, `visible`, `per_band`, `evaluate_ms` and `simulation`
{`components`, `full`, `reduced`, `culled`, `ground_not_loaded`, `focuses`,
`script_updates_skipped`, `transitions_deferred`}. One GameObject: `get_runtime_entity` lists its
Simulation Culling with `state` (full, reduced, culled), `reason` (none, distance,
ground_not_loaded) and `focusDistance`. The monitors `Culling spheres`, `Culling visible`,
`Culling ms`, `Simulation culled` and `Script updates skipped` are in `get_frame_times`.

**Show me what is culled:** `configure_game_view {culling_debug: true}`, then a Game view
`screenshot`: green spheres simulate, yellow run at the reduced rate, red are culled by distance,
grey by unloaded ground; cyan and dark blue are Culling Group spheres in and out of view; crosses
are the focuses.

Recipe, far enemies freeze over an unloaded tile: play, `set_runtime_property` the camera far from
them, `wait` a frame, then `get_render_stats`: `culling.simulation.culled` counts them and
`ground_not_loaded` those over Terrain World tiles that are not loaded. Ground that never loads
means no Terrain World focus is near: a Simulation focus streams no terrain (pair
`SimulationCulling.addFocus` with `TerrainWorld:addFocus`). Scripting: jasper://docs/scripting/culling-groups.

## Caveats

- One frame is one sample: compare medians and percentiles, not single frames.
- `pipelines_applied` is Unity's SetPass calls. A draw with its pass's last pipeline applies
  none, and one with the last bindings binds nothing. Far below `draw_calls`: materials and meshes
  are shared. Close to it in a 3D view: too many distinct materials, shaders or meshes.
- Recording costs time: `overhead_note` estimates it (the measured cost of a scope pair times the
  events). The first frame after arming is partial and is not in a capture.
- GPU time semantics differ per backend:
  - `pipeline_point` (Vulkan, D3D11): timestamps at each pass's start and end; the frame time is
    the first pass begin to the last pass end.
  - `elapsed` (OpenGL, OpenGL ES, WebGL2): one elapsed-time query per pass; the frame time is the
    sum of the passes (`frame_is_sum`). WebGL2 needs EXT_disjoint_timer_query_webgl2 (Chrome),
    Firefox and Safari report `unavailable: extension_missing`. A disjoint event drops the frame.
  - `encoder_span` (Metal): stage-boundary samples of each render encoder. Encoders overlap on
    the GPU: pass times are upper bounds, never sum them. The frame time is the command buffer's.
- GPU timing reasons: `backend` (WebGPU), `extension_missing`, `device_unsupported` (no
  timestamp bits, no Vulkan hostQueryReset, no Metal counters: then only the frame time),
  `disabled` (`JASPERENGINE_GPU_TIMER=off`).
- The editor's own ImGui rendering is not sokol's: only its CPU time is measured (`Editor Render`).
- Edit mode draws only when something changes; the profiling tools keep the views drawing while
  they wait.

## From the command line

- The editor (normal, `mcp` or `--mcp-port`) and development builds accept `--profile` (record
  from the start), `--profile-capture=<path>` and `--profile-frames=N` (default 300). The capture
  starts once every scene is loaded, runs with GPU timing, and logs `Profiler capture written:
  <path>`.
- `jasperengine-editor benchmark --project <dir> --scene <scene> --frames 300 --gpu-passes
  --out result.json` adds a `gpu` object to the result: the device, the semantics, the frame's GPU
  ms (median, p95, mean) and per pass label `perFrame`, `medianMs`, `p95Ms`, `meanMs`;
  `--profile-capture <file>` also writes the measured frames as a capture.
- A `.jetrace.json` opens in Perfetto (ui.perfetto.dev) and chrome://tracing as it is, and in the
  Profiler (Load).

## The MCP call log

To learn which of your own tool calls are slow or fail most, across a whole session or several, an
editor started with `JASPER_MCP_LOG=<file>` (or with **Log Calls To File** on in Window > MCP > MCP
Server, which writes `mcp-calls.jsonl` beside `settings.yaml`) appends one JSON line per call:
`ts, tool, group, ms, ok, error_kind, result_bytes, client`. It never holds arguments, paths,
names or results, so it can be shared. Past 16 MB the file moves to `<file>.1`. Calls that never
reach a tool (an unknown tool name) are not logged. `python3 tools/mcp/call_profile.py <file>`
prints per tool the calls, error rate, p50 and p95 ms and mean result bytes, most calls first. The
MCP Server window also shows the session's calls and error rate per tool.
