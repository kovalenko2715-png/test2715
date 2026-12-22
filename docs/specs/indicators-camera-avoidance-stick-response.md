# Off-screen indicators, camera obstacle avoidance and stick response

Builds on the HTML UI world anchors (#258), the component UI (Rect Transform, Safe Area, Canvas
Group), Camera Follow (camera shake design, S95 late transform pass), S96/spatial-queries physics
queries and S22 Input Actions. Paths are relative to the repository root.

## 1. Goal

Three gameplay-feel gaps that every action game hits early. A HUD marker over an objective or an
enemy today vanishes the moment its target leaves the view, and nothing tells the player where it
went; this spec lets both UI systems clamp such markers to the screen edge with an arrow, report
distance and occlusion, and lets nameplates simply follow. A Camera Follow camera today clips
through walls; it gains Cinemachine-style obstacle avoidance. Gamepad sticks today have only an
inner deadzone and a linear response; bindings gain an outer deadzone, response curves, look
acceleration and player-saved scale and invert. Each is free when unused, and each is drivable and
checkable by agents.

## 2. Scope

**In scope**
- HTML UI: options for `doc:setWorldAnchor` (off-screen Hide or Clamp, a margin inside the safe
  area, a maximum distance, opt-in budgeted occlusion), per-frame state attributes and custom
  properties, `doc:getWorldAnchorState`, the anchor state in `inspect_ui`, an objective marker in
  the `hud` example template.
- Component UI: the World Marker component (`worldmarker`), its Inspector, GameObject > UI > World
  Marker, `create_ui` type `world_marker`, its live state in `get_runtime_entity`, Lua `WorldMarker`
  and `WorldMarker.spawn`.
- Camera Follow: an Obstacle Avoidance foldout (Avoid Obstacles, Radius, Layers, Min Distance,
  Recover Time), the vertical step-down, the runtime readout, MCP validation, Lua fields.
- Input Actions: per-binding `deadzoneMax`, `responseCurve`, `lookAcceleration`; run-time per-binding
  scale and invert overrides saved with the rebinding overrides; `edit_input_actions`,
  `get_input_state` raw and processed values; the Processors foldout in Window > Input Actions.

**Out of scope (default decisions)**
- Decluttering overlapping markers, marker pulsing and fade-in animations (CSS and tweens do these).
- A target that is another UI panel's edge.
- Occlusion for the World Marker component (the HTML anchors have it; a component marker reads
  `Physics.raycast` from Lua when it needs it). Recorded, not deferred work.
- Camera Follow blending, priorities, a "pull toward the target" strategy other than the straight
  pull-in, transparent layers, and 2D obstacle avoidance (a 2D follower ignores the setting).
- Response curves as an AnimationCurve: the asset format serialises no curves (S22 R8), so a
  curve is a named preset or an exponent.
- Processors on mouse and touch deltas (S22 contract: deltas are neither deadzoned nor clamped).
- Reversal recorded: the camera shake design (`docs/superpowers/specs/2026-10-31-camera-shake-design.md`)
  put Camera Follow "collision or occlusion" out of scope; the owner asked for it here. A Deviations
  entry there names this spec. `docs/unity-glossary.md` drops "no ... collision".

## 3. Current state

All read from the code (not run).

- **HTML world anchors.** `UIDocumentSystem::setWorldAnchor` (`engine/core/subsystem/UIDocumentSystem.cpp:474-500`)
  stores element, target scene and entity, offset and camera. `resolveWorldAnchor` (`:521-539`)
  projects through `Camera::worldToScreenPoint` and fails behind the camera; `updateWorldAnchors`
  (`:541-581`) writes `left`/`top` (document px) and hides with `visibility` otherwise; it runs
  before the layout (`:375`) and again after the late transform pass (`engine/core/Engine.cpp:3085`).
  No clamp, angle, distance, range or occlusion. Lua `doc:setWorldAnchor(element, target, offset?,
  camera?)` (`engine/core/script/binding/HtmlUIClassesLua.cpp:1196-1236`); guide
  `docs/mcp/guide/html-ui.md:822-840`. The safe area reaches documents as
  `--jasper-safe-area-inset-*` (`UIDocumentSystem.cpp:387-428`). `inspect_ui` lists elements with
  flags (`editor/mcp/tools/HtmlUiTools.cpp:691-760`); the engine side is `HtmlUIInspector`
  (`engine/core/htmlui/HtmlUIInspector.h`), whose `focus()` resolves an element's `ref`
  (`HtmlUIInspector.cpp:1563-1578`). Custom properties and `var()` are native
  (`docs/mcp/guide/html-ui-support.md:491, 1982`).
- **HUD template.** `docs/mcp/guide/html-ui-examples/hud/` (`hud.html`, `hud.css`, `HudUI.lua`), golden
  `engine/tests/htmlui/golden/examples/hud.png`, MCP test `tools/mcp/tests/test_html_ui_examples.py:343-370`.
- **Component UI.** Elements are Rect Transforms placed by `UISystem` (`engine/core/subsystem/UISystem.h`);
  `setElementOffset` moves an element by canvas px (`UISystemPointer.cpp:1790-1812`); Safe Area
  drives anchors (`UISystem.cpp:2263-2318`). Component UI is drawn in its scene's world: a HUD is a
  UI scene attached to the gameplay scene (`docs/mcp/guide/authoring.md:70-79`). No component pins
  an element to a world point; Lua `Camera:worldToScreenPoint` exists
  (`engine/core/object/Camera.cpp:756-772`, current matrices through `getCurrentMatrices`).
  `get_runtime_entity` returns live component values and per-type `runtime` blocks
  (`editor/mcp/tools/PlayTools.cpp:2608-2614, 2797-2801`); it is the tool that serves component UI
  at run time (`find_ui_item` finds editor controls, `inspect_ui` is HTML only).
- **Camera Follow.** `engine/core/component/CameraFollowComponent.h:56-95`: offset, space, SmoothDamp,
  look-at, dead zone, bounds; no collision. `CameraControlSystem::computeFollow`
  (`engine/core/subsystem/CameraControlSystem.cpp:183-279`) damps from the Transform's world
  position; `updateFollowers` then `updateShakers` (`:84-87`); the late pass re-steps from
  `frameStep` (`:369-412`). Serialised by `Stream::encode/decodeCameraFollowComponent`
  (`editor/Stream.cpp:7440-7520`), reflected in `editor/reflect/components/UpstreamMediaReflect.cpp:109-127`,
  validated in `editor/mcp/McpValues.cpp:3474-3530`, runtime JSON in `PlayTools.cpp:2608`. Shape casts:
  `PhysicsQueries3D::sphereCast` (`engine/core/physics/PhysicsQueries3D.h:37`) records itself for
  `Physics.debugDrawQueries` (`engine/core/physics/PhysicsQueryDebug.h:21-27`).
- **Stick processing.** A binding has `scale`, `invert`, optional `deadzone`
  (`engine/core/input/InputActionAsset.h:49-74`); `sampleBinding` applies the radial or scalar inner
  deadzone, then scale and invert (`engine/core/input/InputActions.cpp:636-664`). No outer deadzone,
  curve or acceleration. Player overrides are paths only (`overrides`, `saveOverrides` writes
  `{"version":1,"overrides":{...}}`, `InputActions.cpp:988-996, 1733-1815`). Edits go through ops
  (`InputActionAsset.cpp:721-771`) shared by `edit_input_actions` and the Input Actions window
  (`editor/window/InputActionsWindow.cpp:817-845`), which is how the window gets undo.
  `get_input_state` reports actions' values only (`editor/mcp/tools/GameplayTools.cpp:173-199`).

## 4. Reference

| Source | Take | Improve / note |
|---|---|---|
| Unity Cinemachine manual: "Cinemachine Deoccluder" / "Third Person Follow" obstacle avoidance (Camera Radius, Collide Against, Minimum Distance From Target, Damping) | The vocabulary (Avoid Obstacles, Radius, Layers, Min Distance) and the behaviour: in at once, out eased | Recover Time is the one damping; the target's hierarchy is always ignored; a cheap vertical step-down |
| Unity Input System manual: "Processors" (Stick Deadzone min/max, Axis Deadzone, Scale, Invert, Invert Vector2) | Outer deadzone ("max"), invert per axis | Curves as presets or an exponent; look acceleration is our addition |
| Public practice of HUD waypoint markers (screen-edge clamp, arrow toward the target, fade by distance, timed pings) | Clamp to a padded rectangle or ellipse, arrow angle, distance fade, lifetime | Both UI systems; safe area honoured |
| JasperEngine: `UIDocumentSystem` world anchors, `UISystem` Safe Area, `CameraControlSystem`, `PhysicsQueries3D`, `InputActions` | Extended in place | No new system class |

No third-party code is copied.

## 5. Requirements

### Shared indicator geometry

- **R1** One pure function (`engine/core/util/OffscreenIndicator.h`) turns a camera's view of a world
  point into indicator state: the viewport point, whether it is in front, inside the clamp
  rectangle (on screen), the clamped point for Clamp to Edge (rectangle) and Clamp to Ellipse
  (the ellipse inscribed in it), and the angle in degrees clockwise from screen-up from the
  rectangle's centre toward the target. A point behind the camera clamps to the side it is on
  (its view-space x and y, not the mirrored projection), never to the opposite edge.

### HTML UI anchors

- **R2** `setWorldAnchor` takes options: `offscreen` `"hide"` (default, today's behaviour) or
  `"clamp"`; `margin` (CSS px, default 0) inside the safe area insets; `maxDistance` (world units,
  0 = none); `occlusion` (bool, default false) and `occlusionLayers` (layer mask, default the
  raycast layers). Lua accepts `doc:setWorldAnchor(el, target, options)` and the old
  `doc:setWorldAnchor(el, target, offset?, camera?, options?)`; `options.offset` and
  `options.camera` are the same as the positional ones. A bad option raises an error naming it.
- **R3** Each frame an element anchored with options gets (one anchored without options keeps #258's
  positions-only path and its cost): attribute `data-offscreen` while the point is outside
  the clamp rectangle or behind the camera (with Clamp it is shown at the clamped point; with Hide
  it is hidden as today); `data-occluded` while the last occlusion test hit; `data-in-range` while
  the distance is within `maxDistance` (always with no maximum); custom properties
  `--anchor-angle` (`<deg>deg`, R1's angle) and `--anchor-distance` (a number, world units from the
  camera). Attributes are written only on change; the properties only when their quantised value
  changes (angle 0.5°, distance 0.1). Range and occlusion are state only: CSS decides what they do.
  The margin is a clamp's: with Hide the whole safe area counts as the screen. `clearWorldAnchor`
  removes the attributes and properties.
- **R4** Occlusion: a 3D raycast from the camera to the point, ignoring the target's whole
  hierarchy (an orthographic camera's ray starts on its plane). At most 4 tests per scene per frame,
  update and late pass together, round robin over the anchors that ask for it; a result holds until
  its anchor is tested again. A scene without a 3D world never occludes.
- **R5** `doc:getWorldAnchorState(el)` returns `{onscreen, offscreen, clamped, hidden, occluded,
  inRange, angle, distance, x, y}` (x, y: document px written), nil for an element without anchor.
- **R6** `inspect_ui` returns `anchors`: one entry per anchored element of the document with its
  `ref`, target (`entity` and `name`, or `point`), and R5's state (`in_range`, `x`, `y` snake case).
- **R7** The `hud` example gains an objective marker (`#objective-marker`): an icon, an arrow that
  turns with `--anchor-angle` while `[data-offscreen]`, and a distance label; `HudUI:setObjective(target)`
  anchors it with Clamp and a margin and shows it, `HudUI:clearObjective()` hides it. It starts hidden,
  so the template's golden image does not change.

### Component UI: World Marker

- **R8** Fields (key `worldmarker`, "World Marker", on a Rect Transform): Enabled; Target (a
  GameObject; Lua may name one of any scene); Target Point (world, used without a Target); World
  Offset; Camera (none: the main camera of the world scene); Off-screen (Hide, Clamp to Edge, Clamp
  to Ellipse; default Clamp to Edge); Padding (UI units from the Safe Area's edges to the pivot when
  clamped; default 32; a Hide marker shows on the whole Safe Area); Arrow (a child turned toward the
  target and shown only while clamped: the way it stands from the marker's pivot is turned onto the
  target's direction on the screen, under a UI and an orthographic camera alike);
  Fade By Distance, Fade Start, Fade End (alpha 1 to 0 between them, through the GameObject's Canvas
  Group, added at run time when missing); Lifetime (game seconds, 0 forever; the GameObject is
  destroyed when it runs out).
- **R9** The world scene is the target's scene (Lua may set a GameObject or Camera of another
  scene), else this scene when the Target or Camera is set, else the main scene
  (`Engine::getMainScene`): a marker in a HUD UI scene follows the gameplay scene's main camera.
  Another scene is read only while the engine runs it (a ping in a level that unloads holds; Lua
  reads `nil`).
- **R10** Each frame of Play, after the cameras moved (`Engine::runFrame` calls
  `UISystem::updateWorldMarkers` for every scene after all scenes updated and after the late
  transform pass, so a HUD scene's marker sees this frame's gameplay camera), the marker places its
  pivot on the target's screen point and composes its branch's world matrices again, so the frame
  draws it there, through its own scene's UI or orthographic
  camera (any Canvas Scaler); off screen it hides (Hide) or clamps (R1); its Arrow turns; its alpha
  follows the distance. The marker's own scene drawn through a perspective camera is not a screen:
  the marker holds and warns once.
- **R11** Runtime state: screen position (canvas px), on screen, clamped, behind, arrow angle,
  distance, alpha, age. `get_runtime_entity` returns it as `worldmarker.runtime`.
- **R12** Nameplates and health bars: Off-screen Hide, no Arrow (`create_ui` `marker {arrow: false}`),
  World Offset over the head. A child the game hid stays hidden when the marker shows again.
- **R13** Both 2D (orthographic world camera) and 3D, with behind-the-camera targets on the right
  side (R1).

### Camera Follow obstacle avoidance

- **R14** Fields: `avoidObstacles` (Avoid Obstacles, default false), `obstacleRadius` (Radius, 0.2),
  `obstacleLayers` (Layers, the raycast layers), `obstacleMinDistance` (Min Distance, 0.5),
  `obstacleRecoverTime` (Recover Time, 0.3 s). Off: no cast, no state, old scenes unchanged.
- **R15** On: from the pivot (target + Look At Offset) toward the damped camera position, a sphere
  cast of Radius on Layers (radius 0: a ray). Blocked: the camera moves in to the hit at once (not
  closer than Min Distance; a wall the sphere starts in blocks at distance 0). Clear: it eases back out, 99% of the way in Recover Time. The damping
  runs on the unobstructed position, so obstacles do not disturb it.
- **R16** The target's whole hierarchy (its root's branch) and the follower itself are never hit.
- **R17** Step-down: when the offset raises the camera above the pivot, a second cast straight up
  from the pivot lowers the height by what is blocked above.
- **R18** It runs in the Camera Follow step (and its late re-step), before the Camera Shaker: shake
  stays a view offset on top.
- **R19** A 2D follower (orthographic or UI camera) ignores Avoid Obstacles with one warning; so
  does a build without 3D physics.
- **R20** Readout: `get_runtime_entity` `camerafollow.runtime` adds `obstructed`, `obstructed_by`
  (entity and name), `distance` and `desired_distance`; Lua `isObstructed`, `obstructedBy`,
  `currentDistance`, `desiredDistance`. The Inspector shows "Obstructed by Wall (1.8 m)" in Play.
- **R21** `set_properties` refuses `obstacleMinDistance` at or past the pivot distance
  (`|offset - lookAtOffset|`), and Avoid Obstacles with empty Layers, with text naming the fix; the
  Lua setters of `obstacleMinDistance`, `obstacleLayers` and `avoidObstacles` raise the same errors.
- **R22** The cast shows through `Physics.debugDrawQueries` like any query.

### Stick response

- **R23** Binding fields, all optional (omitted when default, no version bump): `deadzoneMax` (outer
  deadzone, default 1: a magnitude at or past it reads 1); `responseCurve` (`"linear"`,
  `"quadratic"`, `"cubic"`, `"smooth"`, or an exponent 0.1-10, default linear); `lookAcceleration`
  `{threshold 0.9, rampTime 0.5, maxMultiplier 2}`.
- **R24** Order for analog controls (gamepad axes and sticks, virtual controls with any processor):
  inner deadzone, outer deadzone, response curve (on the magnitude: direction kept), look
  acceleration, scale, invert. Keys, buttons, mouse and touch are unchanged.
- **R25** Look acceleration: while the curved magnitude is at or past the threshold the multiplier
  grows linearly from 1 to the maximum over the ramp time; below it, it is 1 at once. It counts the
  evaluation's dt (unscaled frame time), so the same frames and deltas give the same values (input
  replays at a fixed delta).
- **R26** Run-time overrides per binding: scale (replaces the asset's), invert (replaces it), invert
  X and invert Y (flip one component after). Saved by `saveOverrides` in the same stored JSON
  (`"processors"`), loaded by `loadOverrides`, cleared by `resetOverrides`. Lua:
  `InputActions.setBindingProcessorOverride(id, {scale, invert, invertX, invertY})`,
  `getBindingProcessorOverride(id)`, `removeBindingProcessorOverride(id)`.
- **R27** `edit_input_actions` `set` takes `deadzone_max`, `response_curve`, `look_acceleration`
  (null resets); invalid values (max at or under the inner deadzone, an unknown preset, an exponent
  out of range, a threshold out of 0-1) fail naming the fix; a composite refuses them ("set it on a
  part").
- **R28** `get_input_state` actions list each binding with `raw` and `processed` (and the look
  `multiplier` when it is above 1).
- **R29** Window > Input Actions: a Processors foldout on a binding (Deadzone min and max, Response
  Curve, Look Acceleration), each edit one undo step; in Play it shows raw and processed.

### Platform and performance

- **R30** CPU only, no GPU change: every backend and export target behaves the same.
- **R31** Disabled costs nothing: no anchors / markers / avoidance / processors: one empty check.
- **R32** HTML anchor state stays within the UI cost budget: with 32 clamped anchors moving every
  frame the warm frame draws in 1 pass (S92 R29), and the state writes cost at most 2x the
  position-only path in CPU (reported through `perfSlack()`).
- **R33** Mobile and web: at most 4 occlusion rays per scene per frame; one sphere cast (two with
  the step-down) per avoiding follower per frame; a few scalar operations per processed binding.

### Data and compatibility

- **R34** New fields are optional with defaults; no scene, prefab or `.inputactions` version bump.
  The stored overrides gain a key older builds ignore.

## 6. Design constraints & decisions

- **D1** `engine/core/util/OffscreenIndicator.h`: `computeIndicator(eye (view space, Camera::worldToViewPoint),
  projected (canvas px), orthographic, area, IndicatorClamp {None, Rect, Ellipse})` →
  `IndicatorResult {point, front, inside, clamped, angle}`. Both UI systems call it.
- **D2** HTML: `WorldAnchorOptions` and `WorldAnchorState` in `UIDocumentSystem.h`;
  `UIDocument::setWorldAnchor(element, scene, target, offset, camera, options)` and
  `getWorldAnchorState`. Clamp rectangle = the document viewport inset by the safe-area insets and
  `margin`. `HtmlUIInspector::anchors()` fills the refs for `inspect_ui`.
- **D3** World Marker: `WorldMarkerComponent` (runtime fields after a marker, not serialised),
  `UISystem::updateWorldMarkers(dt)` (`engine/core/subsystem/UISystemWorldMarker.cpp`, called by
  `Engine::runFrame` after the late pass), object `WorldMarker` (`engine/core/object/ui/WorldMarker.h`). The marker writes its Transform's local x
  and y; anchors of its Rect Transform are turned off at run time (it drives the position, as Safe
  Area drives the anchors). `WorldMarker.spawn(template, point, options)` clones a GameObject or
  instantiates a prefab path, aims it at `point` in `options.scene` (default the main scene), sets
  `lifetime`.
- **D4** Camera Follow: runtime `freePosition`, `avoidDistance`, `obstructed`, `obstructedBy`,
  `currentDistance`, `desiredDistance`, `warnedAvoid` (saved in `frameStep` for the late re-step).
  The cast uses `PhysicsQueries3D::sphereCast` with `QueryOptions::ignore` (a scratch vector of the
  system) and triggers ignored.
- **D5** Input: `InputBindingDesc` gains `std::optional<float> deadzoneMax`, `std::optional<InputResponseCurve>
  responseCurve` (`{preset, exponent}`), `std::optional<InputLookAcceleration> lookAcceleration`.
  `RBinding` keeps `accelHeld`, `multiplier`, `raw`, `processed`. Overrides in `InputActionsRuntime::processorOverrides`.
  `InputActions::getBindingValues(id, raw, processed, multiplier)` feeds `get_input_state` and the window.
- **D6** MCP: no new tool. `create_ui` gains type `world_marker` {target, target_point, world_offset,
  offscreen, padding, arrow, fade_by_distance, fade_start, fade_end, lifetime}.

## 7. Acceptance criteria

| AC | R | Check |
|---|---|---|
| AC1 | R1, R13 | `OffscreenIndicator.*` (core unit): on-screen pass-through, edge and ellipse clamps, behind-the-camera left/right/up/down sides, angle values |
| AC2 | R2, R3, R5, R13 | `UIDocumentTest.WorldAnchorClampsAndReportsState` (clamp, state, Lua options and errors) and `WorldAnchorOrthographicSafeAreaAndHide` (an orthographic camera in four directions, the four safe-area insets, Hide ignoring the margin, clearWorldAnchor removing the state); `WorldAnchorAndWorldMarkerAgree` (both systems give the same edge point and angle) |
| AC3 | R4 | `UIDocumentTest.WorldAnchorOcclusionIsBudgeted`: a box between camera and target sets `data-occluded`, the target's own body never does; 6 anchors share 4 tests a frame, the late pass adds none |
| AC4 | R32 | `UIDocumentTest.WorldAnchorStateCost`: 32 moving anchors, CPU per frame (`gatedCpuMs`) of anchors with options against #258's positions-only anchors, at most 2x (enforced with `JASPER_HTMLUI_PERF_SLACK`, printed always); a warm drawn frame in 1 pass |
| AC5 | R6, R7 | `test_ui_anchors.py::test_hud_objective_marker` (MCP, CI): `setObjective` then `inspect_ui` `anchors` shows the marker clamped with `data-offscreen`; `clearObjective` removes it |
| AC6 | R8-R13 | `WorldMarkerTest.*` (editor unit, a HUD scene over a gameplay scene): follow; drawn (model matrix) where the target is the same frame with the camera moving; clamp to edge and ellipse; the Arrow on the target's side in eight directions for perspective and orthographic gameplay cameras under UI and orthographic HUD cameras and two Arrow layouts; behind the camera; Hide ignoring Padding; the four Safe Area insets; a hidden child kept hidden; fade, Lifetime, perspective warning; an unloaded world never read |
| AC7 | R8, R11 | `test_ui_anchors.py::test_world_marker_follows_and_clamps` (MCP): `create_ui` world_marker (bad keys refused), Play, `get_runtime_entity` runtime on screen, then clamped after moving the target with `set_runtime_property` |
| AC8 | R8 Lua | `WorldMarkerTest.LuaFieldsStateAndSpawn`: fields, read-only state, errors, `WorldMarker.spawn` with lifetime |
| AC9 | R14-R18, R22 | `FollowAvoidance.*` (core unit): wall pulls in at once (recorded for debug draw), eases out in Recover Time, min distance, target hierarchy ignored, a wall the cast starts in, step-down, off untouched, the shake's view offset on top of the lowered pose |
| AC10 | R19 | `FollowAvoidance.TwoDFollowerWarnsOnce` |
| AC11 | R20, R21 | `test_camera_shake.py::test_d2_camera_follow_obstacle_avoidance` (MCP): runtime readout, set_properties errors naming the fix, back out when clear; `FollowAvoidance.LuaReadsTheStateAndRefusesImpossibleValues` (Lua readout and errors) |
| AC12 | R23-R25, R27 | `InputActionsTest.Processors*` (core unit): outer deadzone, presets and exponent, acceleration ramp/reset and repeatability, defaults identical, file and edit-op rules; `InputRecorderTest.LookAccelerationReplaysBitForBit` (record then replay at the same fixed delta) |
| AC13 | R26 | `InputActionsTest.ProcessorOverridesSaveLoadAndReset`, with Lua `InputActions.setBindingProcessorOverride` |
| AC14 | R27-R29 | `test_input_actions.py::test_stick_processors_raw_and_processed` (MCP): set processors in one undo step (the window commits through the same op), errors, an outer deadzone under the inherited inner one named in `next`, `get_input_state` raw/processed after a `send_input` stick |
| AC15 | R34 | Asset round trip (`ProcessorsFileAndEditRules`: a file without processors saves without them); `CatalogSnapshot`, `ReflectParity`, `ReflectLocators` regenerated with the new fields |

## 8. Dependencies & conflicts

- Hotspots: `editor/mcp/McpValues.cpp`, `PlayTools.cpp`, `WorldTools.cpp` (create_ui), `Catalog.h`,
  `EntityRegistry`, `EntityCloner`, `catalog_snapshot.json`, `RuntimeFields.gen.inc`,
  `docs/mcp/TOOLS.md`, `tools/mcp/budget.json`, `tools/mcp/eval/cases.py`, `docs/features.md`.
- Uses `input-device-awareness.md`'s scheme work unchanged.

## 9. Risks & defaults

- Writing custom properties each frame restyles the element: quantised and change-only (R3), measured (R32).
- Cross-scene component targets cannot be saved in a scene file: a scene saves a same-scene
  Target; Lua sets another scene's (the HUD case) and `WorldMarker.spawn` covers pings.
- Look acceleration under a variable frame rate differs run to run; it is deterministic under a
  fixed delta only (stated).

## 10. Deviations

- **D-1 `findOldestParent`.** R4 and R16 ignore the target's root branch; `EntityRegistry::findOldestParent`
  returned the first Transform's entity for any root that was not first, so the branch was the wrong one. Fixed
  in its own commit with `EntityRegistryTest.ARootIsItsOwnOldestParent`; the HTML occlusion test walks the hits
  (`Physics::raycastAll`) and skips the target's root's GameObjects.
- **D-2 Where the markers run.** R10 first said `UISystem::update`; a HUD scene can update before the gameplay
  scene, so `Engine::runFrame` calls `updateWorldMarkers` once per scene after every scene and the late pass, and
  the marker composes its branch's world matrices there (`RenderSystem::updateTransform`), since the late pass has
  already run: the draw of the same frame uses them (`WorldMarkerTest.DrawnWhereTheTargetIsThisFrame`).
- **D-3 Tool text budget.** `create_ui` gained `world_marker` within the core budget by trimming its
  `canvas_group` keys (the guide `ui.md` lists them) and `inspect_ui` by one word; `create_ui`'s result
  `next` names `get_runtime_entity` for markers.
- **D-5 Cost measure.** AC4 measures 32 moving anchors as CPU per frame (`gatedCpuMs`): positions only
  0.0514 ms, with the state writes 0.0960 ms (1.87x), clamped 0.0979 ms (1.90x), within the 2x budget; a warm
  drawn frame takes 1 pass.
