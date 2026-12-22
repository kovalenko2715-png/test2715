# Render object updates in proportion to what changed

Issue #104 (10,000 moving GameObjects from Lua), the fifth round. `RenderSystem::update`'s per-object pass
("Render Objects") visits every Transform every update. For each mesh it polls its whole state: detail levels
pending, each submesh's render state, alpha mode, shadow cutout, lighting mode, texture stand-ins, then loads,
bounds, the view's matrices and bones.

## 1. Goal

A still, loaded mesh costs the main thread nothing in that pass. A moved one costs its bounds, matrices and
bones. The frame is the same.

## 2. Target for closing #104

The issue's scene as filed: 10,000 coins, each with its own Lua `onUpdate`, a shadowed directional light,
editor Play on the RTX 3080 Ti machine. It reaches 30 FPS: a main-thread frame of 33 ms or less, the mean over
300 frames of `test_many_moving_objects.py`. The bulk API (`Scene:setPositions`) reaches 60 FPS on the same
scene.

Why these numbers:
- The owner's yardstick is Unity with this scene on similar hardware: interactive rates. Assumed, not measured
  here; no Unity runs on the benchmark machine.
- 30 FPS is the lower bound of interactive.
- The per-object scripts cannot reach 60 FPS while 10,000 Lua callbacks run on one thread. They cost about
  30 ms today, 3 us a call; the last stage of #104 measures the engine's share of that.
- The bulk API has no per-object call, so its frame is the engine's own work.

## 3. Current state (measured, `test_many_moving_objects.py`, 300 frames)

- Per update and per mesh, the poll reads the MeshComponent and every Submesh: about 330 ns a mesh, cache
  misses over a large component.
  - Of that, 1.2 ms is detail levels pending and 1.9 ms is the submesh checks, for 10,000 still meshes.
- A moved mesh adds its bounds (1.0 ms for 10,000) and its view matrices (2.4 ms).
- In the editor's Play, `update` runs twice a frame: the editor's own update before the frame (gizmos), then
  the scene's. Both poll every mesh.

## 4. Requirements

- R1 With 512 objects or more, the job workers sort each Transform's object into one of three kinds.
  - Every other kind of object, a terrain, an instanced mesh, and a mesh whose state the mesh branch would act
    on (`meshStateNeedsUpdate`) go to the full branch. The state conditions are the branch's, read-only:
    - not loaded, loading, reload or variant reload asked, a failed load;
    - a texture update, an Order Independent variant building, a detail level pending;
    - the submesh's resolved queue, alpha mode, shadow cutout, shader alpha bits, lighting mode or texture
      stand-in out of date;
    - the mesh's derived transparency out of date.
  - A mesh whose state is as loaded but moved (or whose bounds or child visibility are pending) is moved only.
  - The rest need nothing.
- R2 The main thread runs the unchanged branch for the first kind.
  - A moved-only mesh gets its bounds, view matrices and bones, which is what the branch does for it.
  - A mesh that needs nothing gets only what a moved view asks of it (`updateViewDependents`).
- R3 An update that may touch every mesh checks every mesh on the main thread, as before:
  - detail levels toggled;
  - a texture made again (`rendersMayBeOutdated`);
  - a lent texture (fluids, titles);
  - fewer than 512 objects.
- R4 A script's direct write to a material is seen the same update as before (R1 polls it).
- R5 `RenderSystem::getObjectUpdateStats()` counts the meshes visited, moved only and skipped (tests).
  `JASPER_RENDER_OBJECT_SCAN=0` and `setObjectScanEnabled(false)` turn the scan off (benchmarks, tests).
- R6 No backend or platform code; jobs run on every target (a single-threaded web build runs the scan on the
  main thread).

## 5. Acceptance criteria

- AC1 (R1, R2, R5) 2,000 still boxes: 0 meshes visited once loaded, 2,000 with the scan off.
- AC2 (R2) The frame drawn right after a move is the frame drawn once everything settled, with the scan on and
  off. The moves cover a box leaving the view, a box inside it, a parent with a child, and a shadow caster.
  The moved bounds are checked the same frame. With the scan on, the five moved meshes are moved only and none
  is visited.
- AC3 (R4) A direct write of `alphaMode` and `lighting` to a loaded material reloads the mesh with the scan on.
- AC4 `test_many_moving_objects.py` before and after, per variant (per-object scripts or bulk, shadows on or
  off, still), on then off then on again in one session.

## 6. Editor Play: one update a frame

- R7 In Play, the editor updates the played scene's systems before the Engine's frame (`SceneRender::updateRenderSystem`)
  only when that frame does not update the scene: a held simulation (`auto_pause`, the Recorder waiting) or a
  paused app. The frame's own update runs the same systems before it draws, and the Scene view's gizmos follow
  after it, so the early one did every object's work twice a frame.
  - Edit mode keeps its update for the gizmos' latency.
  - `JASPER_EDITOR_PLAY_EARLY_UPDATE=1` keeps the early update in every Play frame (benchmarks).
- AC5 (R7) In Play, `Render Objects` runs once a frame (`get_cpu_profile`, 10 frames; two with the variable set).
  The Game view after 20 fixed steps of a scripted box with a shadowed sun is the same, pixel for pixel, in an
  editor with the variable set (`test_render_perf.py::test_play_updates_the_scene_once_a_frame`).

## 7. A dirty list instead of the scan: the owner's decision

Not done; written down so the owner can decide with a number.

- The change: every field the scan polls gets a setter that marks its mesh, and C++ scripts must use it.
  - The polled fields are the material's `alphaMode`, `lighting`, blend, cull and depth state,
    `shaderFeatures` and textures, and the mesh's `autoTransparency`.
  - Lua bindings and editor commands write through engine functions, which could mark the mesh. C++ scripts
    and generated code write the fields directly today.
  - The scan would then read only the marked meshes, and the loop would visit only them and the moved ones.
- What it saves: the scan's cost for unchanged objects. With 10,000 meshes that is 0.3 to 0.8 ms of job-worker
  time a frame (`Render Object Scan`), during which the main thread waits. On a phone with fewer workers it is
  several times that.
- What it costs: an API change for C++ scripts. A direct write would no longer be seen, a behaviour change
  without an error. Old projects' scripts would compile and then silently miss the update.

## Deviations

- Not a dirty list. A material's fields are written without a setter (the branch's own comment: "Alpha mode
  can be changed directly by scripts/generated code"), so no event says a mesh's state changed. The state
  is still read every update, by the job workers. Making it event-driven needs a setter on every polled
  field, an API change for C++ scripts and the owner's sign-off.
- Render Frame Lights stays outside this change: the objects' light picks (`updateObjectLights`) and the
  shadow casters' states (`updateShadowCasters`) walk every mesh each update, 3 to 8 ms with 10,000 meshes.
  It is the next part of the per-object cost.
- In the editor's Play, `update` still runs twice a frame (`SceneRender::updateRenderSystem`, kept for the
  gizmos). Each run costs the scan and Frame Lights.

## Results

`tools/mcp/tests/test_many_moving_objects.py`, RTX 3080 Ti machine, editor Play at a fixed step with vsync
off and shadows redrawn every frame, the mean of 300 frames. The scan on, off (`JASPER_RENDER_OBJECT_SCAN=0`)
and on again, in one session (load 3 to 5, nothing else building):

| main-thread ms per frame | on | off | on again |
|---|---:|---:|---:|
| Render Objects, per-object scripts + shadows | 15.3 | 21.1 | 15.4 |
| Render Objects, per-object scripts | 11.8 | 17.5 | 12.8 |
| Render Objects, bulk + shadows | 17.2 | 23.4 | 17.2 |
| Render Objects, bulk | 13.4 | 21.6 | 13.1 |
| Render Objects, still + shadows | 7.2 | 14.1 | 7.7 |
| frame, per-object scripts + shadows (FPS) | 88.4 (11.3) | 94.2 (10.6) | 89.7 (11.1) |
| frame, bulk (FPS) | 42.4 (23.6) | 51.2 (19.5) | 40.6 (24.6) |
| frame, still + shadows (FPS) | 44.7 (22.4) | 51.6 (19.4) | 46.1 (21.7) |
