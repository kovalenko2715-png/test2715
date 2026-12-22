# Profiler attribution

## 1. Goal

The profiler says how big a cost is; this spec makes it name what caused it. Four answers a
developer (or an agent) asks for after a slow frame: which scope made the Lua garbage (GC Alloc),
which GameObject made the draw calls and triangles (Render Cost), which asset load hitched
gameplay (Late Loads), and where a scene load or the startup spent its time (Load Profiler). Each
answer is in the Profiler window with Unity's names, in the MCP tools with a `next` that names the
fix, and (where it is runtime data) in Lua.

## 2. Scope

**In scope**
- **GC Alloc.** Lua allocation bytes and new-block counts per CPU profiler scope while the profiler
  records; `GC Alloc` and `GC Alloc Calls` columns in the CPU Usage Hierarchy and a new Flat view;
  a worst-allocation frame; `get_cpu_profile` sort and `worst_alloc`; `Profiler.frameStats()`
  `gcAllocBytes` and `gcAllocCalls`.
- **Render Cost per GameObject.** Draw records name the GameObject (and the objects a batched draw
  merged) while something records draws; `get_render_stats` `top_objects` with an `unattributed`
  row; a `Render Cost` Scene view Draw Mode with a metric and a legend; selecting the GameObject
  from a Frame Debugger draw and from a new Objects list in the Profiler's Rendering module.
  Editor only: no Lua.
- **Late Loads.** A ring of asset reads recorded at the two choke points (the asset I/O service's
  completion and a synchronous `Data::open`) while the profiler records, an MCP call asks, or a
  load is being timed; `late` and `repeat` per read; `get_frame_times` `asset_loads`.
- **Load Profiler.** Timing of each scene load and of the startup (a player's launch, the editor's
  Play start): phases, per-asset main-thread and background milliseconds and bytes, time to the
  first frame after the load and the uploads still pending then; the last eight kept;
  `capture_profile` `load`; `Profiler.lastLoadTiming()` in Lua; release builds keep the
  first-frame number only.
- One Profiler module for the last two, **Asset Loading** (Unity's name): a loads list with a
  phase waterfall and a sortable asset table, and an asset-reads table whose frames link to the
  chart's spikes.

**Out of scope**
- Native heap allocation counting (C++ `new`/`malloc` per scope).
- Per-object GPU time (no portable per-draw timer) and in-world cost labels.
- Per-asset decode and GPU upload time: a read is the unit; decode and upload are phases.
- A scene key listing extra assets to preload ("Preload Assets"): `preloadScene` already loads
  what a scene references, and the `next` hints point to referencing or preloading from Lua.
- Unity's per-object memory snapshots (Memory Profiler package).

**Anti-goals**
- Any cost while not recording: one relaxed load and a branch per Lua allocation, per entity
  draw and per asset read; no allocation, no lock.
- A row set that does not add up: Render Cost rows plus `unattributed` equal the frame totals.
- Calling anything a "load report": `get_load_report` is S03's unreadable-data report.

No line of the do-not-copy list (`docs/specs/README.md`) is involved. No earlier spec's recorded
decision is reversed: S15's out-of-scope list names none of these, and S54's Draw Modes are
extended by appending one mode ("Saved by name: append only", `engine/core/render/ViewDrawMode.h`).

## 3. Current state (read 2026-12-09, `main` at 6c6a4a6423)

- **CPU profiler** (`engine/core/profiler/Profiler.h/.cpp`, S15). 16-byte events in per-thread
  rings (`Event{ns, nameKind, aux}`; `aux` is always 0), drained into `Interval{startNs, endNs,
  nameId, depth, flags}` per thread per `Frame`. `buildTree`/`buildFlat` give `TreeRow`/`FlatRow`
  with ms and calls only. Captures save `.jetrace.json` (`jasper.version` 1).
- **Lua allocator** (`engine/core/script/LuaBinding.cpp` `threadCheckedLuaAlloc`): checks the
  thread and feeds one `Lua.Heap` `TrackedBytes` total. Nothing per scope or per frame. Deep Lua
  scopes are named `Lua <short_src>:<linedefined>` (`LuaProfileScope`, same file).
- **Profiler window** (`editor/window/profiler/ProfilerWindow.cpp/.h`): modules CPU Usage, GPU
  Usage, Rendering, GPU Memory, Monitors; the CPU detail has Hierarchy (Name, Total ms, Self ms,
  Calls, Total %) and Timeline, no flat view and no allocation column; Rendering's detail is a
  counter table with nothing per object.
- **MCP** (`editor/mcp/tools/ProfilerTools.cpp`, group `profiling`): `get_cpu_profile` rows
  `{name, depth, total_ms, self_ms, calls}` with no sort; `get_render_stats` frame totals, LOD and
  batching counters; `get_frame_times` spikes without causes; `capture_profile` records frames only.
- **Draw records** (`engine/core/render/RenderStats.h` `DrawRecord`, filled only by
  `engine/renders/sokol/SokolPassRecorder.cpp` `onDraw` while `setDrawListEnabled(true)`): pipeline,
  shader, elements, instances, `batchItems`, `batchBreak`; no GameObject. The switch is one bool
  the Frame Debugger and `get_gpu_passes include_draws` both write. Draws reach sokol through
  `ObjectRender::draw` → `SokolObject::draw`, which may hold a draw for automatic GPU instancing
  (`SokolDrawBatch::holdDraw`/`flush`, `engine/renders/sokol/SokolObject.cpp`) and submit it later.
  `RenderSystem` knows the entity in `drawMesh`, `drawMeshDepth`, `drawSubmeshGeometry`,
  `drawParticles`, `drawTrail`, `drawPoints`, `drawLines`, `drawRepeatInstance` and the batch path
  `drawBatchRun` (`engine/core/subsystem/RenderSystem*.cpp`). The only entity-tagged render record
  is `BatchBreakEvent` (`engine/core/render/DrawBatcher.h`).
- **Draw Modes** (`engine/core/render/ViewDrawMode.h`, `editor/render/SceneDrawModes.h/.cpp`,
  toolbar in `editor/window/SceneWindow.cpp`, saved as `drawMode` by key in the workspace by
  `editor/Stream.cpp`): LOD Level tints through `drawModeMaterial` in `RenderSystem::drawMesh`
  and has a legend (`drawLodLegend`). MCP sets them through `set_scene_camera display.draw_mode`.
- **Frame Debugger** (`editor/window/profiler/FrameDebuggerWindow.cpp`): draws are `BulletText`
  lines with no GameObject and no click.
- **Asset reads.** `engine/core/io/AssetIOService.cpp` `execute` completes every queued read (on an
  `je-io-N` reader, or on a waiter's own thread through `helpRead`, which can be the main thread);
  its inline mode (web, no readers) reads in `readFile` from the continuation. Synchronous loads
  read whole files with `Data::open` (`engine/core/io/Data.cpp`): textures, models, Lua, scenes,
  fonts, materials. `IOStats` has no timings. No per-asset history exists anywhere.
- **Scene loads** (`engine/core/manager/SceneManager.cpp`): `loadScene` → `applyPendingLoad`
  (Covering) → `startLoading` → `runFactory` (unload, build stacks: read, deserialize, script init)
  → `updateLoading` after each frame's commit (`Engine.cpp`) until load counts reach 0 (`Loaded`);
  the journal keeps one `engine.scene_loaded{ms}`. No phases, no per-asset data, no first-frame
  time. Player startup (`Engine::systemInit` → `systemStartProject` → `systemViewLoaded`) records
  nothing; `PerfSampler` only excludes loading seconds.
- **Lua** (`engine/core/script/binding/ProfilerClassesLua.cpp`, stub
  `engine/core/script/binding/stubs/Profiler.lua`): `frameStats()` has draws, triangles, cpuMs,
  fps, gpuMs; no allocation or load figures.

## 4. Reference

Public concepts only (Unity manual pages): "CPU Usage Profiler module" (the GC Alloc column, Raw
Hierarchy), "Rendering Profiler module", "Frame Debugger" (selecting a draw's object), "Scene view
View Options toolbar" (Draw Modes), "Asset Loading Profiler module" and "File Access Profiler
module". JasperEngine code it builds on: S15's profiler, pass recorder and MCP tools
(`docs/specs/S15-profiling-diagnostics.md`), S54's Draw Modes (`docs/specs/S54-lod-crossfade.md`),
S55's held draws (`docs/specs/S55-draw-submission.md`), S06's `AssetIOService`
(`docs/specs/S06-jobs-memory.md`), S03's `get_load_report` (the name to avoid).

## 5. Requirements

### Functional: GC Alloc

- **R1.** While the profiler records, the Lua allocator counts, on the Lua thread: a new block
  (`ptr == NULL`, `nsize > 0`) as one call and `nsize` bytes; a grown block (`nsize > osize`) as
  its growth in bytes and no call; shrinks and frees as nothing. The count goes to the innermost
  scope open on that thread when the allocation happens (with Deep Profile Lua, the callback's
  scope), and always to the frame's total. Not recording: one relaxed load and a branch.
- **R2.** Each kept interval carries its self allocation; `Frame` carries `gcAllocBytes` and
  `gcAllocCount` (the main thread's whole frame, in scopes or not). `TreeRow` and `FlatRow` carry
  `allocBytes` and `allocCount` inclusive of their children (as `totalMs`; recursion counted once
  in the flat view) and `selfAllocBytes`.
- **R3.** Captures keep the figures: `.jetrace.json` X events gain `args.alloc` and
  `args.allocCalls` when non-zero, `jasper.frames[]` gain `gcAllocBytes`/`gcAllocCalls`; version
  stays 1 (optional keys); a capture without them loads with zeros.

### Functional: Render Cost

- **R4.** `DrawRecord` gains `entity` (`NULL_ENTITY` when no GameObject issued it), an opaque
  `scene` key and `triangles`. They are filled only while the draw list records (R6); the draw's
  source is set by `RenderSystem` around every entity draw of R5's list and kept with a held draw
  until it is submitted.
- **R5.** Attribution rules: a mesh, terrain, sprite, particle, trail, line or point draw is its
  entity's; a Dynamic Batching draw and an automatic GPU instancing draw are a batch row of their
  own, named by their first object and counting the objects they merged (`batchItems`), never
  charged to that one object; sky, post-processing, editor overlays, UI and HTML UI have none (they
  are `unattributed`). Shadow-map draws are the caster's.
- **R6.** The draw list records while any of these asks: the Frame Debugger's Draw list,
  `get_gpu_passes include_draws`, `get_render_stats top_objects`, the Render Cost Draw Mode, the
  Profiler's Rendering module showing its Objects list while recording. Each consumer leases it
  for a number of frames and renews the lease while it wants records
  (`SystemRender::leaseDrawList(frames)`), so one consumer stopping does not stop another's.
- **R7.** `RenderCost::build(const PassList&)` (`engine/core/render/RenderCost.h`) rolls a view's
  frame into rows per (scene, entity, batch or not): `draws` (colour and other passes),
  `shadowDraws`, `depthDraws`, `triangles`, `objects` (a batch row's merged objects, else 1); plus
  one unattributed row. Draw Calls are `draws + depthDraws` everywhere (sort, MCP field, Objects
  table, tint); shadow draws are their own metric. The rows' draws and
  triangles add up to the executed passes' `draws` and `triangles` exactly.

### Functional: Late Loads and Load Profiler (one recording)

- **R8.** `loadtiming` (`engine/core/profiler/LoadTiming.h/.cpp`) keeps a ring of the last 2,048
  asset reads: path, frame (`FrameTimes` serial), start, `ms`, `blockedMainMs`, bytes, thread
  name, `async`, `late`, `repeat` (how many times the path was read since recording began,
  1 = first) and the open load's id.
- **R9.** Reads are recorded at both choke points: `AssetIOService::execute` (reader thread, or a
  waiter's: on the main thread its whole time is `blockedMainMs`), the inline mode's read, and
  `Data::open` (on the main thread, `blockedMainMs` = `ms`). A `Data::open` inside the service's
  own read is not counted again. Recording is on while the profiler records, while an MCP lease
  runs (R12), or while a load is timed (R13); otherwise one relaxed load and a branch per read.
- **R10.** A read is `late` when it happens during gameplay (a player, or the editor's Play) and
  is not part of a load the game asked for: not while `SceneManager` loads or covers a load, not
  while a stack `addChildScene` added still loads, not inside a `preloadScene` update, an
  `AudioSystem.preload`, a hot reload (assets or scripts) or a timed load before its first frame.
  For a queued read the context is taken when it is submitted, on the submitting thread, and the
  reads its decode makes inherit it.
- **R11.** Frames link to their reads: the reads of frame N are those whose `frame` is N.
- **R12.** `get_frame_times asset_loads: true` arms recording for 10 minutes (re-armed by each such
  call), attaches to each spike `loads: [{path, ms, blocked_ms, late, repeat}]`, and adds
  `late_loads` (the window's late reads, newest 50, and `count`) and `asset_reads` (count, blocked
  ms). With nothing recorded yet it says recording is armed and to reproduce, then call again.
  `next` names the worst late read and the fix: reference the asset from the scene (it then loads
  with the scene and with `SceneManager.preloadScene`), or preload it from Lua before it is needed
  (`AudioSystem.preload` for sounds).
- **R13.** A load timing is recorded for each scene load (`SceneManager` from the request) and for
  the startup (a player from `Engine::systemInit`; the editor from Play's start): kind (`scene` or
  `startup`), scene name, phases `[{name, startMs, ms}]`, `totalMs` (request to `Loaded`),
  `firstFrameMs` (request to the present of the first game frame drawn after `Loaded`; in the
  editor only the Game view's frame counts; null when no game frame was presented within 10 s,
  `notPresented`, with `firstSimulatedMs`, the first frame that ran after `Loaded`, apart),
  `mainStallMs`
  (main-thread time of the synchronous phases plus main-thread blocked reads in the others),
  `pendingAtFirstFrame {uploads, shaders, pipelines, textures}`, `settledMs` (request to the first
  frame where `Engine::areScenesLoaded` is true, null after 10 s), and assets
  `[{path, mainMs, backgroundMs, bytes, reads}]` (the reads with its load id that were not late, top
  64 by time). A load cut short (Play stopped, a failed start, a quit) ends there, `abandoned`,
  and recording stops with it.
- **R14.** Phases: scene load `Cover` (only when a loading scene covers), `Unload`, `Build Scenes`
  (factories may split it: the player marks `Read Scenes` and `Start Scripts`), `Load Assets`,
  `First Frame`; startup `Engine Init`, `Project Init`, `Renderer Setup` (player only), then the
  first scene's load phases inside the same record. The last eight timings are kept.
- **R15.** Release builds (no `JASPERENGINE_PROFILER`) keep only the kind, scene and
  `firstFrameMs` of the last load (one record): no ring, no phases, no hooks at the read choke
  points, no draw sources.

### Platform & backends

- **R16.** Everything is CPU bookkeeping: no GPU feature, the same on GL 4.1, GLES3/WebGL2, Metal,
  D3D11 and Vulkan, and on Windows, Linux, macOS, Android, iOS and HTML5. On the web's inline
  reads every read blocks the main thread and is recorded so. The Render Cost tint goes through the
  material path LOD Level uses (no new shader, no variant).

### Performance

- **R17.** Not recording: GC Alloc, draw attribution and read recording add one relaxed load and a
  branch on their paths, no allocation and no lock; the Render Cost mode adds nothing unless
  selected. Recording: an allocation adds under 30 ns (a thread-local add; the event is written
  at the next scope boundary, only when it allocated); an attributed draw adds two words to a
  draw record the list already makes; a read adds one lock and one string copy (under 2 µs).
  Memory: 8 bytes per kept interval, 16 per draw record, the read ring under 400 KiB. Each
  `RenderView` carries the Render Cost mode's fields in every build (an empty map and four
  scalars): the class's layout must not depend on the Draw Modes' define.

### Editor UX (human)

- **R18.** CPU Usage: Hierarchy gains sortable `GC Alloc` (bytes, KB/MB) and `GC Alloc Calls`
  columns; a `Flat` view joins Hierarchy and Timeline (every scope name over all threads: Name,
  Total ms, Self ms, Calls, GC Alloc, GC Alloc Calls; sortable); the toolbar's `Worst GC Alloc`
  button selects the kept frame with the most `gcAllocBytes`; the CPU chart's tooltip shows the
  frame's GC Alloc.
- **R19.** Rendering module: an `Objects` table under the counters (GameObject, Draw Calls,
  Shadow Draws, Triangles, Batched), sortable, with the `Unattributed` row last; clicking a row
  selects the GameObject (Hierarchy and Inspector follow).
- **R20.** Frame Debugger: each draw line shows its GameObject's name; clicking a draw with a
  GameObject selects it.
- **R21.** Scene view Draw Mode `Render Cost` (in a Performance group at the end of the list): a `Metric` combo beside
  the Draw Mode (Draw Calls, Triangles, Shadow Draws), a legend (the ramp, `0` and the frame's
  maximum, the metric's name), objects tinted blue→green→yellow→red by their cost over the frame's
  maximum, measured on the view's previous frame (Dynamic Batching and instancing are off in every
  analysis Draw Mode, so the figures are unbatched; the tooltip says so). View state: saved with
  the workspace, no undo, as the other Draw Modes.
- **R22.** Asset Loading module: a chart of each frame's read time (main-thread blocked, and
  background) and a detail with two views. `Loads`: the timed loads (Startup or the scene name,
  Total, First Frame, Main Thread Stall), the selected one's phase waterfall (bars on one time
  axis) and its asset table (Asset, Main Thread ms, Background ms, Bytes, Reads; sortable).
  `Asset Reads`: the recorded reads (Frame, Asset, Time ms, Blocked Main Thread ms, Thread, Repeat,
  Late; late rows highlighted; sortable), with `Selected Frame Only`. Clicking a chart frame
  selects it everywhere; the CPU detail shows "N asset reads in this frame (x ms on the main
  thread)" with a `Show` button that opens Asset Loading's Asset Reads on that frame.

### Agent UX (MCP, Lua)

- **R23.** `get_cpu_profile`: tree and flat rows gain `alloc_bytes` and `alloc_count`; `sort`
  (`time` | `alloc`; omitted: the current order) orders flat rows, and tree siblings under their
  parent; `frame: "worst_alloc"`; the reply has the frame's `gc_alloc_bytes` and `gc_alloc_count`.
  When the frame allocated, `next` names the top allocating deep-Lua row (`Lua <file>:<line>`) with
  its bytes and calls; when no deep-Lua row exists, it says to recapture with
  `capture_profile deep_lua: true`.
- **R24.** `get_render_stats`: `top_objects` (0–100) and `sort` (`draws` | `triangles` |
  `shadow_draws`, default `draws`) add `top_objects: {rows: [{kind (object | batch), entity, name,
  objects, scene, draws, shadow_draws, triangles, model?}], unattributed: {draws, shadow_draws,
  triangles}, totals: {draws, triangles}, objects}`; the call records draws for a frame and waits
  for it. `next` names the top row (a batch as a batch of N objects) and the tools that reduce it
  (`inspect_models`, `set_model_import_settings`).
- **R25.** `set_scene_camera`: `display.draw_mode: "render_cost"`, `display.render_cost_metric:
  "draws" | "triangles" | "shadow_draws"`.
- **R26.** `capture_profile`: `load: {scene: <name>}` loads that scene in Play and waits for its
  timing (first frame, then settled or 10 s); `load: {startup: true}` returns the current Play
  session's startup timing (waiting for it to finish). The reply: `kind, scene, total_ms,
  first_frame_ms, main_stall_ms, settled_ms, pending_at_first_frame, phases[{name, start_ms, ms}],
  top_assets[{path, main_ms, background_ms, bytes, reads}], next`. Outside Play it fails with
  "start Play first (play {action: start})"; an unknown scene fails listing the scenes. `next`
  names the longest phase or the top main-thread asset and the fix.
- **R27.** Lua: `Profiler.frameStats()` gains `gcAllocBytes` and `gcAllocCalls` (the last recorded
  frame, while the profiler records; absent otherwise). `Profiler.lastLoadTiming()` returns the
  last finished load `{kind, scene, totalMs, firstFrameMs, mainStallMs, settledMs?, phases =
  {{name, startMs, ms}}}` or nil; a release build returns `{kind, scene, firstFrameMs}`.
- **R28.** Docs: `docs/profiling.md`, `docs/mcp/guide/profiling.md`, `docs/mcp/guide/lua-api.md`
  §Profiler, the `Profiler.lua` stub, `docs/features.md`, regenerated `docs/mcp/TOOLS.md`; eval
  cases for the new tool text.

### Data & compatibility

- **R29.** New optional keys only, no version bump: workspace `drawMode: render_cost` (an older
  editor reads an unknown key as Shaded) and `renderCostMetric` (written when not `draws`); editor
  settings `profiler.asset_loading_module` (default true) and `cpu_view` 2 (Flat); capture
  `alloc`/`allocCalls`/`gcAllocBytes`/`gcAllocCalls`. Old projects, workspaces, settings and
  captures load unchanged.

## 6. Design decisions

- **Allocation events, not a per-scope table.** The allocator adds to two thread-local counters
  (`profiler::noteAlloc(bytes, newBlock)`); `beginScope`, `endScope` and `frameMark` write the
  pending counters as one 16-byte event (`KIND_END | KIND_ALLOC`, count in the low 30 bits, bytes
  in `aux`, at most 4 GiB) before their own, only when non-zero, inside the room the ring already
  reserves for ends. The drain adds it to the innermost open scope (or the frame). The event size
  stays 16 bytes (S15 R14).
- **One source register for draws.** `SokolPassRecorder::setDrawSource({scene, entity})` is sticky
  (unlike the one-shot batch annotation) and set by an RAII `DrawSourceScope` in R5's
  `RenderSystem` funnels, only while the list records; `SokolDrawBatch` copies it into a held
  draw and restores it around the held draw's submission. The scene key is the `Scene*`, compared
  with the live scenes before any use, never dereferenced from a record.
- **Render Cost from the previous frame.** The mode leases the draw list, rolls up the view's last
  pass list with R7 and tints in `drawMesh` through the same `drawModeMaterial` substitution as LOD
  Level. One frame late is invisible in a static view and keeps one code path.
- **Late is decided at the request.** The game asking for a load is the moment that matters, and
  the request thread knows its context (a scene load, a preload, a hot reload) while a reader
  thread does not.
- **Startup in the editor is Play's start.** An editor cannot relaunch itself; Play start runs the
  same steps a player's launch runs after its engine init. `capture_profile load {startup}` reads
  that record rather than starting Play itself, so the tool stays free of Play's build steps.
- **Names.** `LoadTiming`, `lastLoadTiming`, "Asset Loading", "Asset Reads": never "load report".

```cpp
// engine/core/profiler/Profiler.h
JASPERENGINE_API void noteAlloc(size_t bytes, bool newBlock);   // the calling thread, while recording
struct TreeRow { ... uint64_t allocBytes, selfAllocBytes; uint32_t allocCount; };
struct FlatRow { ... uint64_t allocBytes, selfAllocBytes; uint32_t allocCount; };
struct Frame   { ... uint64_t gcAllocBytes; uint32_t gcAllocCount; };

// engine/core/render/RenderCost.h
struct RenderCostRow { const void* scene; Entity entity; uint32_t draws, shadowDraws, depthDraws,
                       batchedDraws; uint64_t triangles; };
struct RenderCostFrame { std::vector<RenderCostRow> rows; RenderCostRow unattributed;
                         uint32_t draws; uint64_t triangles; };
RenderCostFrame build(const PassList& list);

// engine/core/profiler/LoadTiming.h (namespace jasperengine::loadtiming)
bool isRecording();                       // relaxed load
void noteRead(const char* path, uint64_t bytes, double ms, double blockedMainMs, bool async, const ReadContext& ctx);
ReadContext currentContext();             // the calling thread's: late?, load id
class ContextScope;                       // HotReload, RequestedLoad (addChildScene, preloads)
uint32_t beginLoad(Kind kind, const std::string& scene);   // returns the id; startup nests the first scene
void phase(const char* name);             // closes the previous phase of the open load
void markLoaded(); void onFrameCommitted(); void setGameplay(bool playing);
void leaseRecording(double seconds);
std::vector<AssetRead> reads(); std::vector<LoadRecord> loads(); bool lastLoad(LoadRecord&);
```

MCP: `get_cpu_profile {sort, frame: "worst_alloc"}`, `get_render_stats {top_objects, sort}`,
`get_frame_times {asset_loads}`, `capture_profile {load: {scene | startup}}`,
`set_scene_camera {display: {draw_mode: "render_cost", render_cost_metric}}`; no new tool. The
`profiling` group's budget entry is raised by what the parameters measure, with this spec named.

## 7. Acceptance criteria

| AC | Requirements | Check |
|---|---|---|
| AC1 | R1, R2 | `Profiler.GcAllocGoesToTheInnermostScope` (`engine/tests/core/profiler/ProfilerTest.cpp`): `noteAlloc` inside nested scopes; tree rows' inclusive and self bytes and calls, flat rows, frame totals; an allocation outside scopes counts only in the frame. Red: no `noteAlloc`. |
| AC2 | R1, R17 | `Profiler.GcAllocNotRecordedWhileOff`: with recording off, `noteAlloc` leaves no event and no total. |
| AC3 | R3 | `Profiler.GcAllocRoundTripsThroughJetraceJson`: save and load keep `alloc`, `allocCalls` and the frame totals; a file without them loads with zeros. |
| AC4 | R1, R27 | `ProfilerLuaAlloc.DeepLuaScopeGetsItsTables` (`engine/tests/core/script/ProfilerLuaAllocTest.cpp`): a Lua function making 100 tables under Deep Profile Lua puts ≥ 100 calls in its `Lua <chunk>:<line>` row; `Profiler.frameStats().gcAllocBytes` > 0 while recording and nil when not. |
| AC5 | R23 | `test_profiler.py::test_gc_alloc` (MCP): Play a scene whose script allocates in `update`, `capture_profile deep_lua`, `get_cpu_profile frame=worst_alloc sort=alloc view=flat`; the first `Lua` row has `alloc_bytes` > 0 and `next` names it; without deep Lua `next` says to recapture with `deep_lua`. Hint text: `ProfilingHints.GcAllocNamesTheLuaCallback` (`editor/tests/mcp/ProfilingHintsTest.cpp`). |
| AC6 | R7, R5 | `RenderCost.RowsAddUpToThePassTotals` and `RenderCost.ShadowAndBatchedDrawsAreCounted` (`engine/tests/core/render/RenderCostTest.cpp`) on a hand-made `PassList`. |
| AC7 | R4, R6 | `PassRecorderGpu.DrawsCarryTheirGameObject` (`engine/tests/core/render/ProfilerGpuTest.cpp`, GPU suite): two consumers' frame leases overlap; while one records, the plane's draws carry its scene and entity and the rows add up to the passes; after both no draw is recorded. A held (instanced) draw keeping its source: `test_top_objects`' batch row named by its first ball. |
| AC8 | R24, R5 | `test_render_stats.py::test_top_objects` (MCP, an instanced crowd of 16 balls on a floor): the balls are one batch row counting them, the floor an object row; rows + `unattributed` equal `totals` and the frame's draws by pass; each sort orders by its field; `next` names `inspect_models`. `test_top_objects_sprite_batch`: ten batched sprites are one batch row of ten and `next` says so. `RenderCost.AMergedDrawIsABatchRowOfItsObjects`. |
| AC9 | R21, R25, R29 | `SceneDrawModes.RenderCostKeyRoundTrips` (`editor/tests/render/SceneDrawModesTest.cpp`: key, label, metric keys); `test_render_stats.py::test_render_cost_draw_mode`: `set_scene_camera display.draw_mode render_cost` with each metric reads back and screenshots differ from Shaded; a screenshot per metric is the PR evidence. |
| AC10 | R19, R20, R22, R18 | `test_profiler_ui.py::test_clicks_select_game_objects` (MCP, `CI = True`, the shared frame-paced input of `tools/mcp/ui_input.py` aimed by `find_ui_item`): clicking a cube's row in the Profiler's Rendering Objects table, then its draw in the Frame Debugger, selects that cube (the selection read back); and screenshots from an editor on a scratch project: CPU Usage with GC Alloc columns and the Flat view, Rendering's Objects, Frame Debugger draw names, Asset Loading's Loads and Asset Reads. |
| AC11 | R8, R9, R10 | `LoadTiming.DataOpenIsRecordedOnce` and `LoadTiming.LateOnlyInGameplayOutsideRequestedLoads` (`engine/tests/core/profiler/LoadTimingTest.cpp`): a `Data::open` is recorded once with bytes and blocked time on the main thread, not inside the service's read, its repeat counted, nothing while off; `late` only in gameplay outside a requested load, a context scope (preload, additive, hot reload) and a timed load's first frame. `Readers/AssetIO.ReadIsRecordedOnceForLoadTiming/*` (`engine/tests/core/io/AssetIOServiceTest.cpp`): a queued read is one async read with its bytes, inline and with 1 or 2 readers. |
| AC12 | R13, R14, R15 | `LoadTiming.SceneLoadPhasesAndFirstFrame`, `StartupNestsTheFirstScene`, `KeepsTheLastEight`, `SettledAfterUploads`, `StopDuringLoadEndsItAndTheNextStartIsFresh`, `FirstFrameIsThePresentOfADrawnFrame`, `NeverPresentedEndsNotPresented`, `EditorCountsOnlyTheGameViewFrame` (driven through the module's API with a fake clock). `test_profiler.py::test_requested_loads_are_not_late` (MCP): `AudioSystem.preload`, `addChildScene`, `preloadScene` and a script reload read nothing late. |
| AC13 | R12 | `test_profiler.py::test_asset_loads_on_spikes` (MCP): in Play, a script reads an unreferenced asset late; `get_frame_times asset_loads min_frame_ms=0` lists it in `late_loads` with `late: true` and `repeat`, in a spike's `loads`, and `next` names it. Hint text: `ProfilingHints.LateLoadPointsToPreload`. |
| AC14 | R26, R27 | `test_profiler.py::test_load_timing` (MCP): in Play, `capture_profile load {scene}` returns phases in order with `first_frame_ms ≥ total_ms > 0`; `load {startup: true}` returns kind `startup`; an unknown scene fails listing scenes; outside Play it fails naming `play`; `eval_lua Profiler.lastLoadTiming().firstFrameMs > 0`; a load Stop cut short leaves the next Play's startup fresh; Play without rendering gives `first_frame_ms: null`, `not_presented` and `first_simulated_ms`. |
| AC15 | R28 | `gen_tool_docs.py --check`, `tool_budget.py --check`, `tools/lua_api/tests/test_lua_api.py`, eval cases in `tools/mcp/eval/cases.py` (`guard_profiler_gc_alloc`, `guard_profiler_render_cost`, `guard_profiler_late_loads`, `guard_profiler_load_timing`). |

## 8. Dependencies & conflicts

- Builds on S15 (profiler, recorder, tools), S54 (Draw Modes), S55 (held draws), S06
  (`AssetIOService`), S32 (`GpuCreationStats`), S05 (hot reload service).
- Merge hotspots: `ViewDrawMode.h`, `SceneDrawModes.cpp`, `SceneWindow.cpp` toolbar and
  `ViewTools.cpp`'s draw-mode error text (another spec of this batch appends material channel
  modes: both append at the end, modes are saved by key); `ProfilerTools.cpp`, `ProfilerWindow.cpp`,
  `RenderSystem.cpp` (`drawMesh`), `SceneManager.cpp`, `Engine.cpp`, `AssetIOService.cpp`,
  `Data.cpp`, `tools/mcp/budget.json`, `docs/mcp/TOOLS.md` (regenerate, never hand-merge). The
  Draw Mode list's separators and tooltips come with each mode's row of `kDrawModes`
  (`drawModeGroup`, `drawModeHelp`), so modes appended by either branch land in their own group.

## 9. Risks & defaults

- **A batch is one row.** Default: a merged draw is a batch row named by its first object and
  counting its objects; the rows still add up. Splitting a batch by member needs an entity per
  appended instance: a follow-up if users ask.
- **Render Cost figures are unbatched** (the mode turns Dynamic Batching and automatic instancing
  off: per-object tints would split their groups every other frame). Default: said in the tooltip
  and legend; `get_render_stats top_objects` reports the batched truth of the Shaded view. Only
  meshes are tinted (particles, trails and lines are attributed but drawn as they are), and each
  scene tints against its own most costly object.
- **A read is not a load.** Decode and upload time are not per asset. Default: phases carry them,
  and the asset table's time is the read; documented in `docs/profiling.md`.
- **`File` handles opened for streaming** (audio streams, shader binaries) are not reads of R9.
  Default: not recorded; `Data::open` and the I/O service cover the loaders.
- **First frame** is stamped at present: `Engine::systemFramePresented`, which every platform's
  frame loop now calls after its swap (Android already did), and the editor after its window's
  present. A headless player presents nothing: its loads end `notPresented`.
- **Lua allocations off the Lua thread** are already an error (the thread check); they are counted
  in that thread's scope like any other.

## Deviations

- R21: Render Cost sits in its own Performance group at the end of the Draw Mode list, not in Mesh
  Analysis: the combo lists modes in enum order, and the appended mode comes after Baked Lighting.
- AC7: the recorder's source tests run in the GPU suite (`PassRecorderGpu`): the pass recorder reads
  sokol's state when a pass begins, so it cannot be driven without a device.
- R20: the cameras' passes in the Frame Debugger open by default, so a draw (and its GameObject)
  shows without expanding its pass.
- R5, R7, R24 (review): a merged draw was charged whole to its first object; it is now a batch row
  counting its objects, so a crowd or a sprite batch is never reported as one object's cost.
- R13 (review): the first frame was stamped when the frame was committed; it is now the present of
  the first drawn game frame, with not-presented loads reported as such, and a load Stop cuts short
  is closed (`abandoned`).
- R6 (review): leases count frames, not seconds, and the Frame Debugger and `get_gpu_passes
  include_draws` lease too (the switch stays for tests and code that holds the list).
