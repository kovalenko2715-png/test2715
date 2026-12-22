# VFX — Visual Effects: `.vfx` layers on a path, the runtime, the Designer, the library, agent tools

**Wave / Depends on.** Visual Effects (spec-first). One spec for the whole feature, by the owner's
decision on 2026-11-29; the milestones at the end are the delivery order. Builds on S20, S49 and
S91 (particles, Analytic mode, the preview stage and checks), S18 (splines), S27 (curve and gradient
encoding, the Recorder), S80 to S85 (Title Art and the document pattern), S35 (the check row), S37
(Sound Events), S43 (palettes), S48 (camera shake, hit-stop, the Transition overlay), S56 (device
tiers) and S13 (post-processing), all on `main`. Owner area: `engine/core/vfx/` (new),
`editor/vfx/` (new), `editor/window/VisualEffectDesigner*` (new), `engine/core/particles/`,
`engine/core/render/LineRibbonBuilder.*`, `engine/shaderlib/library/`,
`editor/mcp/tools/VfxTools.cpp` (new), `editor/resources/vfx/` (new), `docs/mcp/guide/vfx.md` (new).

**Basis of this spec.** The current state below comes from twelve read-only analyses of `main` at
`26cc35a071` and of VFX.LAB at `336b3a5`. Nothing in the engine was built or run. VFX.LAB was run in
a browser on a software renderer, for screenshots only. Effort figures are estimates. The owner
chose the asset shape on 2026-11-29 (D1).

## 1. Goal

Stylised game effects (a slash, a projectile, an impact, an aura) are today built here from several
`.particles` files, trail and line components, meshes with hand-made materials and Lua glue. Nothing
holds them together as one thing that can be scrubbed, recoloured, previewed, spawned or handed to
an agent.

This spec adds the **Visual Effect**: one self-contained asset that is a short clip of timed layers
following a 3D path, where every frame is a function of time. It delivers the whole feature:

- the `.vfx` document and eight layer kinds;
- the component that plays it in a game, with Lua;
- the **Visual Effect Designer**, where a person draws a path, stacks layers on a timeline and
  restyles the result in one click;
- a library of starter effects, building blocks, Color Schemes, Variations and Looks;
- a bake to a sprite sheet for low-end devices;
- agent tools that write an effect, see it as a filmstrip and check it by numbers.

**Not a goal: running VFX.LAB.** Its renderer, file format and editor are not ported. Its effect
model, shading maths, recipes and authoring ideas are (§4).

## 2. Scope

**In scope**

- The `.vfx` document v1: codec, migrations, the asset type and its editor wiring.
- Paths embedded in the document, templates, drawing and editing.
- Layer kinds Particles, Ribbon, Mesh, Screen, Lettering, Overlay, Occluder and Media.
- A particle **Path** shape and **Follow Path** module on S20, in both simulation modes.
- `library:vfx_surface`, `vfx_ribbon`, `vfx_card` and one screen pass for flashes and overlays;
  pattern textures; the ramp atlas; a curve envelope on camera shake.
- The Visual Effect component, system, Lua `VisualEffect`, spawn handles, cook and export.
- The Visual Effect Designer window and a Scene view path tool.
- The library: Starters, Kits, Layer Presets, Surface Styles, Color Schemes, Variations, Looks.
- Sixteen Looks as post-processing presets, with the two post passes they need.
- Bake to sprite sheet, sequence and still with alpha; a Baked render mode; video recording.
- MCP group `vfx` (five tools), the guide, `check --vfx`.

**Out of scope**

- A node or graph VFX editor and GPU (compute) particles (`S20:33-40`, do-not-copy list).
- HDR render targets (S11, S13). The look is tuned for 8-bit targets (D6).
- A general Timeline asset with tracks that drive arbitrary objects (S40 D1, `S85:74`).
- `.particles` schema v2 with several emitters in one file (S91 D1 stays as decided; D1 here).
- An importer for VFX.LAB `.json` files.
- Alpha video output (`S27:81`). A sprite sheet is the substitute.
- A "spawn effect" cue kind on animation clips. A clip event that calls `VisualEffect.spawn` does
  it.
- Runtime chroma or luma keying of the game's own camera image.
- Growing Analytic particles beyond R11 (noise, curves on start values).

## 3. Current state

- **Stateless particles exist.** `SimulationMode::Analytic` evaluates every particle in the vertex
  shader from seed, slot and time, with a CPU twin, exact seeks and exact loops
  (`engine/core/particles/ParticleEffect.h:430-431`, `AnalyticParticles.cpp:396-491`). Its module
  subset is narrow: no noise, trails, sub-emitters or curves on start values, and arc modes other
  than Random are rejected. Its uniform block is full at 1,024 bytes (`AnalyticParticles.h:79`).
- **No particle shape reads a path.** `ShapeType` ends at `Mesh` (`ParticleEffect.h:101`).
  `ShapeMultiMode` Loop, PingPong and BurstSpread already describe a head moving along a shape
  (`ParticleEffect.h:123`).
- **Three ribbon mechanisms, none path-swept.** Particle Trails and the Trail Renderer keep history
  and cannot scrub. The Line Renderer is a stateless polyline with a width curve, a gradient and a
  custom `lines` shader (`LineRendererComponent.h:75-169`, `LineRibbonBuilder.h:31-114`), but has
  no source spline, head and tail window, erosion or gradient map.
- **Shading pieces exist apart.** `library:panner` (scroll, distortion), `dissolve` (cutoff, HDR
  edge), `rim` (fresnel), `depth_fade` (soft intersections). No shader maps a pattern through a
  ramp, and nothing bakes a `Gradient` into a material texture.
- **Targets are 8-bit.** Colour targets are RGBA8 holding sRGB-encoded colour; tone mapping runs
  inside shaders (`SokolFramebuffer.cpp:148`, `output.glsl:1-11`). Bloom is a quarter-resolution
  dual filter on display values (`bloom.frag:7-21`).
- **Paths.** `spline::SplineData` is a value type with an arc-length table and transported frames,
  independent of `SplineComponent` (`SplineData.h:76-173`, `SplineEvaluator.h:35-78`).
  `SplineStroke` turns a freehand stroke into a spline (`SplineStroke.h:11-63`). There is no JSON
  codec for `SplineData`, no arc, spiral or helix preset, the freehand plane is the spline's local
  XZ or XY only (`SplineSceneRender.cpp:234-265`), and the edit tools are bound to scene entities
  and Scene views (`SplineEditCmd.h:62`, `SceneTool.h:1-105`).
- **Curves and gradients** are shared engine types with one JSON encoding, editor fields and a
  `.curves` preset library (`math/Curve.h`, `math/CurveJson.h`, `editor/widget/CurveField.h`,
  `GradientField.h`, `CurvePresets.h`).
- **Screen.** Camera shake is rich but its envelope is a linear fade
  (`CameraShakerComponent.h:37-67`, `ShakePreset.h:40-76`). Hit-stop exists and reaches the
  animator, actions and particles through `HitStop::deltaFor` (`HitStop.h:43-111`). There is no
  smooth full-screen flash. The Transition overlay's `FADE` is a dithered cover, it plays one
  global run that a new one replaces, and covering the UI is a project-wide setting
  (`ScreenTransition.h:32,60,101,150`, `transition.frag:19,262`).
- **Manga vocabulary exists only inside Title Art.** Speed, focus and flash lines, halftone and
  sunburst are title generators and effects (`titleart/gen/speed_lines.glsl`,
  `SpeedLineLayout.*`, `StylizeEffects.cpp:78-111`). No camera overlay draws them, and there is no
  impact frame.
- **Lettering.** A `.titleart` has shear, per-glyph animation with seeded shake, vertical Japanese
  layout, bundled OFL display fonts and a `stamp_in` animation preset. It plays on its own
  component clock, or follows a keyable `animationTime`
  (`TitleArtRendererComponent.h:103-118`). It has no camera-facing option in world space.
- **Media.** The Video Player decodes WebM AV1 on every target and is frame-exact under a fixed
  timestep, except the Web source (`VideoPlayerSystem.cpp:723-829`, `WebVideoSource.cpp:394`).
  There is no runtime chroma or luma key and no alpha video.
- **Post.** The stack has grade, tone mapping, vignette, FXAA, chromatic aberration, pixelate, CRT,
  edge detect, grain, VHS, palette quantize, glitch, bloom and a user pass list that takes any
  shader (`SceneSettings.h:429-463`). Halftone and a two-colour map are missing as post passes.
  The 10 presets are hard-coded settings without passes (`PostProcessingPresets.cpp:32-182`).
- **Composition.** One `.particles` file holds one emitter. S91 D1 kept composition at a GameObject
  tree or sub-emitter files and deferred a multi-emitter file "until the tree view proves
  insufficient" (`S91:36,205-210`). The entity Animation timeline has bars with drag and resize,
  but each layer is a GameObject and a scrub replays from zero (`AnimationWindow.cpp:1609-1615`).
- **Spawning.** `GameObject.instantiate` and `destroy(obj, delay)` exist. There is no GameObject
  pool; `engine/core/pool` holds asset caches.
- **Preview and checks.** `ParticlePreviewRender` draws a private offscreen scene in stepped mode;
  `preview_particle_effect` returns a deterministic filmstrip, metrics and `QaChecks` rows
  (`ParticleTools.cpp:1053-1119`, `ParticleEffectChecks.cpp:341-410`). `screenshot` has no time
  parameter (`ViewTools.cpp:2359`). No tool renders a multi-layer effect at a time T without Play.
- **Bake.** Particles bake to a sheet with alpha, at most 24 frames and no gutters
  (`ParticleSheetBake.cpp:65-81`). Titles bake to sheets with gutters, trim and dedupe, up to
  1,024 frames (`TitleFlipbookBaker.h:4-17`). The Recorder records the Game view only, opaque.
- **Editor.** The Particle Effect window has an outline, read-only timing bars, a private stage and
  shared checks (`ParticleEffectWindow.h:6-39`). Three windows draw their own timeline; none has a
  reusable widget with editable bars. Library grids and thumbnail queues are window-specific
  (`TitleDesignerLibrary.cpp`, `TitlePreviewQueue.h`).
- **Documents.** `.titleart` is the precedent for a designed asset: canonical JSON with the GUID in
  the file, a lenient reader that keeps unknown members, its own migration table, and an editor
  document that commits through `WriteFilesCmd` (`TitleArtDocument.h:4-51`, `S80` §6.1).
- **MCP budget.** Core is full, and the `particles` group is at 13 tools and 9,851 of 10,000
  characters (`tools/mcp/budget.json`). `AssetType` ends at 41 (`AssetType.h:60`).

## 4. Reference: VFX.LAB at `336b3a5` (MIT)

A static page of three scripts on Three.js r128. Treat a clone as untrusted: read it, never run it
outside a browser.

**Take**

- The effect model: timed layers on a path, each a function of time, so any frame renders on demand.
- The surface model shared by ribbons and meshes: a pattern is eroded by a cutoff and mapped through
  a gradient, with a core boost and bands. One premultiplied output,
  `(rgb * a, a * (1 - additive))`, makes additive-to-solid a continuous value with one blend state.
- The ribbon: a strip on the path with a moving head and tail, helix strands and jitter.
- The closed-form particle motion along a path (ride, orbit, converge).
- The overlay maths: focus lines as angular cells with jagged tips that re-roll several times a
  second, speed lines as scrolling lanes, a 45-degree screentone, and the two-tone impact frame.
- The recipes. Its 26 starters (241 layers) reduce to about 20 building blocks and nine composites,
  written around one impact time, one gradient and a few path sockets.
- Recolour as a rotation of every hue so the dominant hue lands on a target, keeping lightness.
- Variation as a multiplicative jitter on motion and shape values, never on colour or timing.
- Authoring ideas: a stroke becomes a path and the selected layer follows it at once; one undo step
  per gesture; curve shape chips; the particle-lifetime tail on a timeline bar; warnings that name
  the fix; starting from something that already plays.

**Do not copy**

- One sequential random stream per layer, so changing the count reshuffles every particle. Ours
  hash seed, index and channel (S20 already does).
- Every feature as a runtime branch on a uniform. A disabled feature must cost nothing (R57).
- A `v: 2` field nothing reads, and an upgrade that only fills missing keys.
- Keys that change meaning by layer type (`size`, `grad`).
- Procedural noise per fragment (16 hashes for one fbm), and hashes built on `sin`.
- A float path texture read with `texelFetch`. Ours needs no float texture (D5).
- Loop handling: looped layers ignore their start, and particles longer than the loop pop.
- One full-screen pass per overlay layer. Ours folds them into one (R18).
- Recolour that compounds saturation on each click. Ours is idempotent (R85).
- A timeline with no snapping, zoom, multi-select or reordering; single selection; presets that
  only replace; thumbnails that are gradients rather than renders; no transform gizmo.
- Real-time video capture that keeps dropped frames, and square sprite sheets without alpha.

**Licence.** MIT, Copyright (c) 2026 Spellbound Labs. No file carries its own header; check again
at the commit used. Ported maths, shader steps and preset constants go in a `NOTICE.md` section
"Visual Effects" with file and commit rows, and each ported file keeps the notice beside ours. The
shaders get `engine/shaderlib/library/LICENSE.vfx-lab.txt`, copied by the Exporter into games that
use them, as `postFxLicensePath` is (`Exporter.cpp:8006-8024`). Every library entry carries
`provenance`. The product name and its starter names are not used: starters are renamed and checked
against a `denied_terms.txt`, as S84 does.

## 5. Requirements

### Functional: document and time

- **R1. Document.** A `.vfx` file is canonical JSON: `format`, `version`, `guid`, `duration`
  (seconds, above 0), `loop`, `seed`, `markers`, `paths`, `gradients`, `exposed`, `layers`,
  `preview`. `paths`, `gradients`, `exposed` and `layers` are maps keyed by a stable id. Layers
  carry an explicit `order`. Only values that differ from a default are written.
- **R2. Time.** A layer has `start` and `duration` in seconds. Its local time is
  `u = (t - start) / duration`, and it draws for `u` in [0, 1]. Curves are functions of `u`. For
  every layer kind but Particles and video Media, the drawn frame depends only on the document, the
  seed and `t`.
- **R3. Markers.** `markers` names times: a number (`{"impact": 0.12}`), or `{"time", "sound"}`
  when it names a `.soundevent`. A layer's `start` is a number, or `{"at": "<marker>", "offset":
  <seconds>}`. Moving a marker moves every layer attached to it. A marker fires a Lua event when
  crossed (R33). A missing marker is a load problem, not a crash.
- **R4. Loop.** With `loop` on, `t` wraps at `duration`. A Particles layer whose emitter is Looping
  runs on unwrapped time, so its stream has no seam.
- **R5. Paths.** A path is a `spline::SplineData` value: a `template` with parameters, or `knots`
  with `type` and `closed`. Templates: `line`, `arc`, `circle`, `rise`, `wave`, `spiral`, `helix`,
  at effect scale (about 1 to 4 units). A template is stored as its parameters and expanded at
  load. Several layers may share one path.
- **R6. Gradients as roles.** `gradients` names colour ramps (`main`, `accent`, `smoke`). A layer's
  `gradient` is a role name or an inline gradient. Recolouring replaces or rotates the roles (R85).
- **R7. Placement.** Every world layer has a `placement`: a fixed `position` and `rotation`; or a
  `path` with `at` (pinned, 0 to 1); or a `path` with `from`, `to` and `ease` (travelling over the
  layer's life). `align` is None, Path or Camera. A Particles layer takes a fixed or pinned
  placement only: motion along a path is its Path shape's job (R11), so no emitter ever moves.
- **R8. Exposed parameters.** `exposed` names values a game may override per instance: `float`
  (sets or scales numeric layer fields), `color` (sets colour fields) and `gradient` (replaces a
  role). Each has a default, a range and its targets. Changing a `float` or `color` updates
  uniforms and rebuilds nothing. Changing a `gradient` rewrites the ramp atlas rows that use the
  role.
- **R9. Preview settings.** `preview` holds what only previews use: camera framing, background,
  Figure (a 1.75 m reference dummy), Look, and backdrop or foreground plates. It never reaches a
  game. It makes thumbnails and filmstrips repeatable.

### Functional: layers

One field table per layer kind (`engine/core/vfx/VfxLayerFields.cpp`) drives the codec, validation,
the Properties rows, `get_vfx {layer_fields}`, Variations and the generated docs, as
`ParticleModules.cpp` does for particles. Field names below are display names; keys are their
camelCase. Every layer has Name, Enabled, Start, Duration and Order.

- **R10. Particles.** Holds `effect` (a reference to a `.particles` file) or `inline` (one emitter
  in the `.particles` form, read by `ParticleEffectCodec`). Optional `overrides` (a merge patch
  applied at bind), `path` (feeds R11) and `colorRole` (a gradient role that replaces the emitter's
  Color over Lifetime at bind). `start` offsets the emitter clock; `duration`, when set, stops
  emission at that local time. The layer is live until its last particle dies.
- **R11. Particle Path shape and Follow Path.** `ShapeType::Path` (appended) emits along a path that
  the host binds to the instance. Where along it comes from the existing `ShapeMultiMode`: Random,
  Loop, PingPong and BurstSpread, all four in both simulation modes. A head moving along the path
  (sparks left behind a projectile) is Loop with a speed: the spawn point is a function of birth
  time. A new module **Follow Path** (appended `ModuleId`) moves a particle along the path over its
  life: Travel (a curve of path position by age), Radius and Orbit in the path's frame. Both work
  in Simulated and Analytic modes with a parity test. A `.particles` previewed alone gets a
  straight unit path.
- **R12. Ribbon.** A strip along the path between a tail and a head. Fields: Width, Width Curve
  (over length), Travel (the share of the life the head takes to reach the end), Tail Delay, Tail
  Erode, Path Ease, Facing (Camera, Flat, Upright), Strands (1 to 24) with Strand Variation, Helix
  Radius, Turns and Spin, Jitter Amplitude, Frequency, Rate and Pin, plus the Surface group.
  Geometry is built once per document revision; the window, helix spin and jitter step are
  functions of `t`.
- **R13. Mesh.** A generated shape riding its placement. Shape: Ring, Disc, Cylinder, Sphere, Dome,
  Torus, Plane, Spikes, Spike Burst. Fields: Size, Inner Radius, Taper, Spike Count, Seed, Spin,
  Twist, Wobble, Fresnel, Fade Start and Fade End (along v), Size Curve, Visibility Curve, plus the
  Surface group. Shapes that close on themselves tile the pattern a whole number of times.
- **R14. Surface group** (Ribbon and Mesh): Pattern (None, Clouds, Flames, Cells, Sigil, Streaks,
  Waves, Dots, or a texture asset), Tiling, Scroll, Contrast, Distortion with its own Tiling and
  Scroll, Cutoff, Fill, Softness, Edge Boost, Core and Core Threshold, Bands, Gradient Source (Life,
  Pattern, V), Additive (0 to 1), Intensity, Gradient, Soft Intersection.
- **R15. Screen.** Flash (Color, Amount, Blend Add or Alpha, a curve over `u`) and Shake (Amplitude,
  Frequency, Radius, an envelope curve, or a `.shake` preset). The evaluator returns these as a
  request; the preview applies it to its own camera and frame, and the runtime routes it (R34).
- **R16. Lettering.** References a `.titleart` and one of its animations. Fields: Title, Animation,
  Space (World, Screen), Facing (None, Camera), Scale, Size Curve, Visibility Curve, Jitter Amount
  and Rate (a stepped, seeded shake of the whole word). Layer time drives the title's
  `animationTime`. The instance draws the title's output on its own quad; no GameObject is made.
- **R17. Lettering from text.** Adding a Lettering layer with `text` and a `template` writes a new
  `.titleart` beside the effect from a Title Library template of family `sfx`, in the same undo
  step. Six templates ship: Impact, Rumble, Bang, Slash, Pop, Emote, on the bundled OFL fonts with
  per-glyph chaos, outline and a punch-in animation.
- **R18. Overlay.** A full-screen layer of Kind Focus Lines, Speed Lines, Sunburst, Screentone or
  Impact Frame. Fields: Color, Color 2, Opacity, Visibility Curve, Density, Thickness, Inner Radius,
  Inner Variation, Skip, Boil Rate, Scroll, Angle, Dot Size, Gradient Range, Threshold, Invert,
  Seed, Anchor (Screen, World) with a placement for World. All live overlays and flashes of all
  instances draw in one screen pass (R34), after post-processing and under the UI. At most four line
  overlays, one Screentone and one Impact Frame draw in a frame; the strongest win and R96's
  `overlay_budget` reports the rest.
- **R19. Occluder.** An invisible shape that hides the effect behind it. Shape (Box, Sphere,
  Capsule, Cylinder, Wall, Floor), Size, Size Curve, Always On, a placement. It writes depth and no
  colour, before the instance's other layers, casts no shadow and is left out of SSAO and SSR.
- **R20. Media.** A world card showing a texture or a video. Fields: Source, Scale, Facing, Opacity,
  Brightness, Additive, Hides Effects Behind It, Size Curve, Visibility Curve, Key (None, Luma,
  Chroma) with Key Color, Threshold, Softness and Invert, and for video Offset, Rate and Loop.
  Backdrop and foreground plates are preview settings (R9), not layers. An image used as a particle
  sprite or as a Surface pattern needs no Media layer: those are the emitter's texture sheet and
  R14's Pattern.
- **R21. Layer Presets.** A preset is a sparse layer document with an id, a name and tags, shipped
  as JSON in `editor/resources/vfx/layer-presets/`. Adding from a preset copies its values; nothing
  links back. These ship: `shockwave`, `pulse_ring`, `spike_burst`, `core_flash`, `ground_seal`,
  `ground_decal`, `fire_column`, `shell`, `spark_burst`, `glints`, `smoke_puff`, `debris`,
  `orbiters`, `converge`, `blade`, `edge_line`, `helix_threads`, `lightning`, `hit_flash`,
  `tremor`, `impact_frame`, `focus_lines`, `speed_lines`, `screentone`, `sfx_text`.
- **R22. Surface Styles.** Ten presets of the Surface group, applied to a Ribbon or Mesh in one
  action: Toon Fire, Plasma, Electric, Smoke, Water, Speed Lines, Crystal, Halftone, Solid Paint,
  Hot Glow. The last three keep the layer's gradient.
- **R23. Determinism.** The same document, seed and time give the same bytes on one device, and the
  same `state_hash` on every device for layers that are functions of time. Random values hash
  (seed, layer id, index, channel), so adding a layer or changing a count never changes another
  layer.

### Functional: runtime

- **R24. Component.** **Visual Effect** (`VisualEffectComponent`): Effect (asset), Play On Awake,
  Loop (Asset, On, Off), Speed, Time, Drive Time, Use Unscaled Time, Seed, Auto Random Seed, Stop
  Action (None, Disable, Destroy, Callback), Screen Effects, Render Mode (Live, Baked, Auto), path
  bindings and `overrides` keyed by exposed name. GameObject > Effects > Visual Effect, and a drop
  of a `.vfx` into the Scene view or Hierarchy, create one.
- **R25. Transform.** The GameObject's position, rotation and scale apply to every world layer and
  path. Screen-space layers ignore it, except World-anchored overlays.
- **R26. Playback.** Play, pause, stop and seek. A seek is exact for layers that are functions of
  time and for Analytic emitters. A Simulated emitter re-simulates from zero on a backward seek.
- **R27. Keyable time.** `visualeffect.time` and `visualeffect.enabled` are animation property
  rows. With Drive Time on, a clip, an Animator or a script sets Time and the effect seeks to it,
  in Edit mode too, as `titleart.animationTime` does.
- **R28. Hit-stop.** The system advances each instance by `HitStop::deltaFor`, and honours
  `HitStopExemptComponent` and Use Unscaled Time. A spawned instance has no entity: it follows the
  scene-wide hit-stop unless spawned with `exemptFromHitStop`, through an entity-free query that
  `HitStop` gains.
- **R29. Path bindings.** Per path id, a component may leave the authored path, bind **Endpoints**
  (two world points: the authored path is moved, rotated and uniformly scaled so its ends land on
  them), or bind a **Spline** (a GameObject with a Spline). A projectile from A to B is Endpoints.
- **R30. Overrides.** A component value for an exposed parameter overrides the document's default
  for that instance, and is a prefab override like any field.
- **R31. Spawn handles.** `VisualEffect.spawn(asset, options)` plays an effect with no GameObject.
  The system owns the instance, returns a handle, and frees it when the effect ends. The instance
  belongs to the scene of the script that spawned it and is freed when that scene unloads. With a
  `parent` it follows that GameObject's transform and ends with it; without one it stays where it
  was spawned. Instances are recycled per asset, so repeated spawns allocate nothing after warm-up.
- **R32. Seeds in games.** Auto Random Seed (on by default on the component and for spawns) gives
  each play a new seed. A fixed Seed gives the same effect every time.
- **R33. Markers at run time.** When playback crosses a marker going forward, its Sound Event plays
  at the instance's position and `onMarker` handlers run. A seek fires nothing.
- **R34. Screen routing.** Flash requests and Overlay layers draw in one engine-level screen pass,
  `vfx_screen`, after post-processing, under the UI and before the Transition overlay, which it
  never interrupts or replaces. When several instances flash, the largest amount wins. A Shake
  request starts a shake on the cameras that have a Camera Shaker, scaled by distance when Radius is
  set; `ShakePreset` gains an optional envelope curve whose default equals today's linear fades.
- **R35. Reduce Flashing.** Project setting and Lua value `VisualEffect.reduceFlashing` (0 to 1)
  scales every Flash amount and Impact Frame opacity. Screen Effects off on a component drops that
  instance's Screen and Overlay layers.
- **R36. Culling.** An instance outside every camera still advances time and fires markers, but
  prepares no draws. It honours `SimulationCullingComponent`.
- **R37. Render Mode.** Live evaluates layers. Baked plays the asset's baked sheet (R44) as one
  camera-facing quad with frame blending; Screen, Overlay and Screen-space Lettering layers stay
  live. Auto picks Baked on
  the Low device tier when a current bake exists, else Live.
- **R38. Optional modules.** Lettering needs the `titleart` player module, video Media needs
  `video`, and marker sounds need `soundlayer`. In a player built without one, that layer or sound
  is skipped and logged once. The `module_off` check says so before export.

### Functional: looks

- **R39. Looks are post-processing presets.** Sixteen presets ship as data in
  `editor/resources/vfx/looks/`: Anime Glow, Cel Shade, Ink And Paper, Ink Negative, Manga Tone,
  Pixel Art, Game Boy, Neon Night, Pastel Dream, Comic Pop, Noir, Retro Tape, Hologram, Ember Gold,
  Frost, Blueprint. Ids are `look/<slug>`, and no Look shares an id or a name with an existing
  preset (lookup matches either, `PostProcessingPresets.h:28`). Each is settings of the existing
  stack plus an optional pass list, with a cost class per device tier.
- **R40. New post passes.** `library:halftone` (45-degree dots by luminance) and `library:duotone`
  (a two-colour map by luminance, with an amount) are listed passes: they cost nothing unless a
  scene lists them.
- **R41. Presets carry passes.** `PostProcessingPresets` reads data presets. Applying one writes
  the scene's `post_processing` settings and its pass list (`SceneSettings::postProcess`), which
  are separate today, as one compound undo step. The ten existing presets keep their ids and
  results.
- **R42. A Look belongs to the scene, not the effect.** Applying a Look to a scene uses the
  existing post-processing preset route. In an effect, `preview.look` restyles previews and
  thumbnails only, and a bake may include it (R44).

### Functional: bake and capture

- **R43. Capture.** A whole effect renders at any fps and frame range in a private scene with a
  transparent clear. Alpha is straight, derived by drawing each frame on black and on white, so
  additive glow survives, as the particle bake does.
- **R44. Bake.** Four outputs, each a job and one undo step whose undo removes the files, as
  `ParticleSheetBake` does:
  - a **Sprite Sheet** for use anywhere: a plain uniform grid named `<name>@<W>x<H>.png`, with no
    gutters and every frame present, so the engine's grid naming slices it as it is;
  - a **PNG Sequence** and a **Still**;
  - the **Baked** data R37 plays: `<name>.vfxbake.png` packed with 4 px gutters on a 4 px grid and
    identical frames stored once, plus `<name>.vfxbake.json`, an index of frame rectangles, frame
    order, fps, pivot, world size and the recipe hash.

  At most 256 frames and 4,096 px a side. Options: fps, frame range, cell size, view, Include Look,
  per-platform compression budget. A bake older than its document is stale.
- **R45. What a bake holds.** Particles, Ribbon, Mesh, Media, World-space Lettering and the effect
  of Occluders. Screen, Overlay and Screen-space Lettering layers are never baked. Soft
  Intersection is dropped with a warning, since it reads a scene the bake does not have.
- **R46. Video.** Record Video writes MP4 or MOV of the preview through the Recorder at a fixed
  timestep, opaque, with the chosen background and Look. It needs FFmpeg as the Recorder does and
  says so when it is missing.

### Platform and backends

- **R47.** Everything works on all five backends and six targets with no compute, SSBO, bindless,
  indirect draw, 64-bit atomic, float texture or `gl_VertexID`. Soft Intersection has a defined
  result where scene depth is off: draw without it, and say so in the checks.
- **R48.** The look holds on 8-bit targets: the surface shader whitens its own core (Core, Core
  Threshold, Intensity above 1), and no layer depends on values above display white reaching bloom.
- **R49.** Video Media is frame-exact wherever the Video Player is. On the Web source it is not,
  and the checks warn.

### Performance

- **R50.** One draw per Mesh layer, one per Ribbon layer (all strands), one per Particles layer,
  one per Lettering and Media layer, one tiny depth draw per Occluder. One 64-texel-wide RGBA8 ramp
  atlas per document, one row per layer. A layer binds at most 3 textures of its own (pattern,
  distortion pattern, ramp), plus scene depth when Soft Intersection is on.
- **R51.** A Ribbon layer has at most 8,192 vertices; more is a validation error naming Strands and
  the segment count.
- **R52.** Evaluating a frame allocates nothing and rebuilds no geometry, except a jittered Ribbon
  at its Jitter Rate.
- **R53.** While any Overlay or Flash is live the frame gains one full-screen draw, and one frame
  copy more while an Impact Frame is live. While none is live it gains nothing. No overlay or flash
  toggles a setting that recompiles mesh shader variants.
- **R54.** `docs/perf/vfx.md` records `vfx_ref_20`: 20 instances of the reference slash and
  reference blast (D16), CPU evaluation and draw preparation per frame, on desktop, web and one
  Android device. The first figures recorded become the budget. `docs/perf/particles.md` budgets
  still hold.
- **R55.** Pattern textures are 256 x 256 R8, tileable. The editor generates one from
  `engine/core/noise` kernels on first use, on a job. An export cooks the patterns its effects use
  into the game as textures; a player never generates one, so the `vfx` module does not need the
  `noise` module.
- **R56.** The first play of an effect does not hitch on shader creation: loading a `.vfx` requests
  its variants through S32's warm-up path, and S64's shader lists include them.
- **R57.** A disabled feature costs nothing. A project with no `.vfx` compiles no `vfx_*` shader
  variant, builds or ships no pattern texture and runs no system work. Pattern, Distortion, Soft
  Intersection and the keys are shader features; a layer without them pays no fetch. The Designer
  closed holds no GPU resource and runs no job.
- **R58.** The runtime is a player module `vfx` (`JASPERENGINE_VFX`) that depends on no optional
  module. It is in every prebuilt variant in `engine/player/variants.json`, and compiled games that
  use no `.vfx` leave it out (`ModuleUsage`). Player size growth with and without it is recorded.

### Editor UX (human): asset and Inspector

Asset and component name **Visual Effect**. Unity users know the name from VFX Graph;
`docs/unity-glossary.md` gains rows saying ours is a timeline of layers, not a graph.

- **R59. Create and browse.** Assets > Create > Visual Effect. The Project window shows an icon and
  a rendered thumbnail (the frame at the effect's busiest time). Double-click opens the Designer.
  Asset search lists the type.
- **R60. Inspector asset page.** Duration, loop and seed; the layers as rows with timing bars; a
  preview with play, pause, a scrub slider and Reroll; the Checks rows; Open in Visual Effect
  Designer; Bake.
- **R61. Inspector component page.** R24's fields, the exposed parameters as fields with reset,
  path bindings with a pick button, and a test strip: Play, Stop, a time slider that scrubs the
  instance in the Scene view without entering Play.

### Editor UX (human): the Visual Effect Designer

Window **Visual Effect Designer**, under Window > Visual Effects. One window with internal regions,
docked beside Scene and Game: a toolbar, Library (left), Viewport (centre), Properties (right) and
Timeline (bottom). Regions resize and collapse; below 960 px they become tabs.

- **R62. Viewport.** A private stage with its own clock and seed. Orbit, pan, zoom and Reframe.
  View toggles: Paths, Grid, Figure, Bloom, Overdraw. Backgrounds: dark, light, checker, the open
  scene's sky, or the preview plates. A statistics line shows particles, draws and layers. An edit
  while playing or paused holds the time and the seed; Reroll changes the preview seed only.
- **R63. Gizmo.** The selected layer's placement has a move, rotate and scale gizmo. F frames the
  selection.
- **R64. Timeline rows.** One row per layer, front first: a preview-only eye and solo, a type
  colour, the name (double-click renames), and a bar. A Particles bar shows a thin tail for how
  long particles outlive emission. A disabled layer is dimmed.
- **R65. Timeline editing.** Drag a bar to move it, an edge to retime it. Bars snap to the
  playhead, markers, other bar edges, zero, the duration and ruler ticks; Ctrl turns snapping off.
  Multi-select with Shift and Ctrl and a marquee; a drag moves the selection together. Drag a row
  to reorder. The time axis zooms and pans. Bars are clamped when the duration shrinks, with one
  undo step. Esc during a drag restores everything.
- **R66. Markers lane.** Add, move, rename and delete markers. A bar attached to a marker shows a
  link glyph and moves with it. Dragging such a bar changes its offset; Alt-drag detaches it.
- **R67. Transport.** Play, pause, loop, speed, frame step (comma and period), Home and End, a loop
  range, and a time field in seconds. Scrub on the ruler or on empty track space.
- **R68. Properties.** The selected layers' fields as document rows, grouped as the layer field
  table groups them, with live search, non-default values marked, reset per field and per group,
  and copy and paste of a group. Fields show only when they apply. Multi-selection edits shared
  fields. A warning names its fix ("A Ribbon needs a path. Pick one, or use Draw Path.").
- **R69. Curves and gradients.** Curve fields open the shared Curve window with a playhead, and
  show shape chips from a built-in "Visual Effects" curve preset group: Flat, Rise, Fall, Bell,
  Fade, Sustain, Flash Out, Expand, Pop, Contract, Pulse. A gradient field offers the document's
  roles first, then Custom, then the element gradients (R86).
- **R70. Adding layers.** Add Layer lists the eight kinds and the Layer Presets. Defaults make the
  new layer visible at once: it attaches to the active path, a Ribbon with no path creates an Arc,
  Overlay and Lettering start at the playhead, and the playhead moves if the layer would be
  off-screen in time.
- **R71. Particles layers.** Properties shows the layer's own fields and **Open in Particle
  Effect**, which opens the referenced file, or the inline emitter as a sub-document that commits
  through the Visual Effect's document. Emitter modules are not redrawn here.
- **R72. Draw Path.** A viewport tool. Plane: Floor, Wall (upright, facing the camera) or View,
  through the stage pivot, with a depth handle. Release turns the stroke into a path of at most 14
  knots through `SplineStroke`, closing it when the ends are within 8% of its length. If a layer is
  selected the path is attached to it and playback restarts just before that layer's start. One
  undo step. A second pointer or Esc cancels with a message.
- **R73. Path editing.** The active path is the selected path, or the selected layer's. Its knots
  show as handles: drag in the view plane, Shift for vertical only, a midpoint dot that inserts and
  drags in one gesture, Delete or double-click to remove, the first knot drawn square. The path's
  Properties list the layers it drives. Templates are one click.
- **R74. Scene view path tool.** With a Visual Effect selected in a scene, **Edit Path** is a
  `SceneTool` that draws or edits a bound Spline for one path id, snapping to surfaces. Import From
  Spline and Bake To Spline copy between a document path and a scene Spline.
- **R75. In Context.** A toggle previews the effect over the open scene at the selected instance,
  with the scene's post-processing, through `PreviewOwner`. Leaving it restores the scene.
- **R76. Filmstrip and Checks.** The same filmstrip and rows as `preview_vfx`, with a Fix button
  when a fix is a single op.
- **R77. Undo and keys.** Every edit goes through `VisualEffectDocument::commit`, one named step on
  the project history. A drag merges into one step, a no-op makes none. Selection and view state
  are not undo. Delete, Duplicate, Copy, Paste and F go through `PanelClaims`; the window has its
  own shortcut context and `vfxDesigner.*` catalogue commands (Space, V orbit, D draw, comma and
  period). Layers copy and paste between effects.
- **R78. Window wiring.** Docked once, saved by layout presets, listed in the search palette,
  reachable by `focus_window` and `screenshot {view}`, and reported in `editor_status`. Per-user
  view state goes in `.jasperengine/user/visual-effect-designer.yaml`. Modals use `EditorModal`.

### Editor UX (human): library

The Library region has tabs Starters, Kits, Layer Presets, Color Schemes, Looks and Paths, with
search over names, synonyms and tags, Favorites and Recent. Scopes are Built-in, Project
(`EditorSettings/VfxLibrary/`) and User (`<config>/vfx-library/`), with a trash folder.

- **R79. Tiles.** Every Starter, Kit and Layer Preset has a rendered thumbnail that plays on hover.
  Built-in thumbnails are pre-rendered and carry a recipe hash; `bake-thumbnails --check` reports
  stale ones. User items render through a queue under a per-frame budget.
- **R80. Starters.** The 26 reference effects, renamed, in families Slash, Projectile, Strike,
  Blast, Aura, Shield, Status and Manga. A starter is a `.vfx` with a `library` member (id
  `<family>/<slug>`, en and ja names, tags, synonyms, `provenance`). **New From Starter** copies it
  into the project without that member and records its id. Nothing links back.
- **R81. Add To Effect.** Any Starter or Kit can be merged into the open effect instead of
  replacing it: its layers, paths and roles are added with fresh ids, placed at the playhead or at
  a chosen marker.
- **R82. Kits.** Small multi-layer recipes with slots: Impact Kit, Slash Kit, Projectile Kit, Aura
  Kit, Manga Punch. Adding one asks for its marker, path, scale and colour role, and fills them
  from the selection when it can.
- **R83. Hover preview equals apply.** Hovering a Color Scheme, Surface Style or Look shows the
  result in the viewport by applying it to a copy. Click applies it as one undo step.
- **R84. Save To Library.** Saves the open effect as a Starter, or the selected layers as a Kit or
  Layer Preset, in the Project or User scope, with a rendered thumbnail.
- **R85. Color Schemes.** A scheme is a target hue and a target saturation. Applying one rotates
  every hue in the effect (roles, inline gradients, flash colours, and overlay and lettering colours
  when Include Ink is on) so the dominant hue lands on the target, and scales saturation so the
  mean lands on the target. Lightness never changes. A nearly grey effect takes the target hue
  directly. Applying a scheme twice changes nothing. Ten ship: Blood, Ember, Gold, Toxic, Jade,
  Frost, Azure, Arcane, Rose, Ash. A custom hue is one field.
- **R86. Element gradients.** Twelve gradient presets for roles: Fire, Ice, Holy, Arcane, Electric,
  Teal, Toxic, Water, Blood, Smoke, Dust, White.
- **R87. Variations.** A grid of nine seeded variants of the open effect; a click adopts one as one
  undo step. A variant multiplies listed motion and shape fields by a seeded factor (the per-field
  range is in the field table, 12% to 30%) and re-seeds layers. Colours, timing, paths and curves
  never change, and a zero stays zero. Any field can be locked out.
- **R88. Looks.** The Looks tab sets `preview.look`. **Apply To Scene** applies the Look to the
  open scene as R41 does.
- **R89. Bake and Record.** Buttons in the toolbar open R44's and R46's options as panels, never a
  native save dialog, and show the result's size against the platform budget.

### Agent UX (MCP, Lua, CLI)

Group `vfx`, off by default, with no core tools. Tools follow the gated `verb_noun` rule. Playing
an effect in a scene needs no tool: the component is added with `add_component` and driven with
`set_properties` and `eval_lua`.

- **R90. `list_vfx_library`** (read-only). `kind`: `layer_types`, `layer_presets`,
  `surface_styles`, `path_templates`, `starters`, `kits`, `color_schemes`, `looks`,
  `lettering_templates`. No arguments returns counts per kind. `id` returns an item's values and a
  ready `use` op. `query` and `tags` filter. `sheet {ids}` returns up to nine numbered
  mini-filmstrips in one image, to pick by seeing.
- **R91. `get_vfx`** (read-only). `path`; returns `rev`, duration, markers, paths, gradients,
  exposed parameters, layers (id, name, type, start, duration, enabled) and the analytic timing
  table. `detail`: `overrides` or `full`. `layer_fields: <type>` returns that kind's fields,
  defaults and ranges from the layer field table.
- **R92. `edit_vfx`** (edit). All-or-nothing ops in one undo step, with `expect_rev`, `dry_run`
  and `create` (`true`, a whole document, or `{from: <starter id>}`). Ops: `set {layer?, values}`,
  `add_layer {type | preset, name?, after?, values?}`, `remove_layer`, `duplicate_layer`,
  `move_layer`, `retime {layer, start?, duration?, scale?}`, `add_path {id, template | knots |
  stroke}`, `set_path`, `remove_path`, `set_marker`, `remove_marker`, `set_gradient`,
  `remove_gradient`, `set_exposed`, `remove_exposed`, `set_preview`, `use {starter | kit, at?,
  path?, scale?, role?}`, `apply_style {layer, style}`, `apply_color_scheme {scheme | hue,
  saturation?}`, `randomize {seed, amount, fields?}`. A layer is addressed by id or by name; an
  ambiguous name is refused with the matches. `stroke` takes the points and options `edit_spline`
  takes. `preview: true` adds a small filmstrip to the result.
- **R93. `preview_vfx`** (read-only unless `save_path`; a job past 1 s). `path`, or `entity` with
  `mode: scene` to render an instance through its scene's camera and post-processing. `frames` (0
  to 24, default 6, 0 for the report only) or `times`; `seed`; `view`; `background`; `look`;
  `platform`; `layers: true` (one row per layer plus the composite); `try` (up to six op batches
  rendered as variants, nothing saved); `compare: rev:<n>`; `overdraw_map`; `fail_on`;
  `save_path`; `wait`; `timeout_seconds`. World layers are framed once from the bounds of the whole
  run; screen layers draw in a 16:9 band. It leaves the live scene and undo stack untouched.
- **R94. `bake_vfx`** (edit, a job). R44's outputs and options, and R46's video. Without `output`
  it returns the sheet as an image and writes nothing.
- **R95. Effect report.** `structuredContent` has `verdict`, `seed`, `state_hash`, per-layer rows
  (`active`, `peak_particles`, `draw_calls_est`, `overdraw`, `bounds`, `textures`), totals, a
  timeline of about 32 samples, `checks`, `fixes` (ops) and `next`.
- **R96. Checks**, in S35's row shape with its anti-gaming rules: `invisible`, `empty_window`,
  `layer_out_of_range`, `one_shot_end`, `loop_seam`, `degenerate_path`, `missing_marker`,
  `missing_asset`, `simulated_layer`, `capacity_hit`, `blown_out`, `overdraw_budget`,
  `draw_call_budget`, `platform_budget`, `overlay_budget`, `flash_rate` (WARN above 3 flashes a
  second, counting Impact Frames), `shake_amplitude`, `video_not_exact`, `module_off`,
  `scene_reader_off`, `stale_bake`, `bake_size`, `determinism`. Thresholds are project settings
  `vfx.qa.*`, never tool parameters.
- **R97. Honesty about cost.** Cost figures are `estimate_from_bench_table`, and every result says
  "estimate, not measured on a device". The closing line says a metric cannot judge the look, so
  look at the filmstrip.
- **R98. Errors.** An unknown layer, field, preset, starter, scheme, template, marker or role lists
  the valid names and the nearest one. A stale `expect_rev` says to read again with `get_vfx`.
  Every refusal ends "Nothing was applied."
- **R99. Guide.** `docs/mcp/guide/vfx.md`, served as `jasper://docs/vfx`: the document model, the
  op table, the loop (pick a starter by sheet, report, fix the worst row, look, try variants,
  bake), the check table, recipes (slash, projectile, sky strike, blast, charge and release, aura,
  shield, status pop, manga punch) with their timing rules, playing an effect from Lua, and common
  mistakes. The group row names it. No agent-guide entry unless an eval case fails without one.
- **R100. Lua.** `gameObject:getVisualEffect()` returns a `VisualEffect`: `play`, `pause`, `stop`,
  `seek`, `time`, `duration`, `speed`, `loop`, `isPlaying`, `setFloat`, `setColor`, `setGradient`,
  `setPathEndpoints`, `setPath`, `clearPath`, `onFinished`, `onMarker`. `VisualEffect.spawn` (R31)
  takes `position`, `rotation`, `scale`, `parent`, `from`, `to`, `seed` and `overrides`.
  `VisualEffect.reduceFlashing`. The Path shape and Follow Path are bound through the particle
  module table and `tools/gen_particle_stubs.py`. Windows and previews have no Lua.
- **R101. CLI and parity.** `jasperengine-editor check --vfx <path>` prints R96's rows in compiler
  style and exits non-zero on `fail_on`. The Designer's Checks, the Inspector, the CLI and
  `preview_vfx` use one request builder.

### Data and compatibility

- **R102. Versioning.** `version` starts at 1. The reader is lenient, keeps unknown members and
  writes them back, and refuses to save over a newer version. `VfxMigrations` is an ordered table
  with a fixture per step in `engine/tests/core/fixtures/vfx/`. An optional new field gets a default
  and no bump.
- **R103. Particles stay at schema 1.** `ShapeType::Path` and the Follow Path `ModuleId` are
  appended; their fields are optional with defaults. Every file in `tools/fixtures/particles` loads
  and draws as before.
- **R104. Appended values.** `AssetType::VisualEffect = 45` and the new `ComponentType` are
  appended. `ShakePreset`'s envelope is optional; old `.shake` files and every existing
  post-processing preset give the same result. The Transition overlay is unchanged.
- **R105. Asset wiring.** The GUID is in the file. The type is a referrer (its `.particles`,
  `.titleart`, textures, video, `.shake` and `.soundevent` references), is strippable, hot reloads
  into open previews and live instances, is tracked by `McpAutoSync`, and ships in exports as a
  file, without its `preview` and `library` members, with its bake when one is current and the
  patterns it uses.
- **R106. Component data.** The component is reflected, regenerates `RuntimeFields.gen.inc`, clones
  with prefabs, and old scenes load unchanged.
- **R107. Writes.** Every write goes through `WriteFilesCmd` or `io::writeFileAtomic`.

## 6. Design constraints and decisions

- **D1. A new asset, built from existing parts.** The owner chose a `.vfx` document over a
  `.particles` v2 and over a prefab on the entity Animation timeline. Particle layers reuse the
  `.particles` form (referenced or inline) and its codec, checks and modules. Lettering references
  `.titleart`. The new format owns only paths, timing, ribbons, meshes, screen layers, overlays,
  occluders and cards. S91 D1 is unchanged: `.particles` still holds one emitter.
- **D2. Layers drive the existing render paths.** Particles layers are emitter states owned by the
  effect instance, as sub-emitter children are. Ribbons are built by `LineRibbonBuilder` and drawn
  as `lines` with `library:vfx_ribbon`. Meshes, cards and lettering quads draw through the Mesh
  path. No hidden GameObjects. Within an instance, layers draw in `order`; the instance sorts among
  other transparents as one item.
- **D3. A fixed layer model, not the entity timeline.** `start`, `duration` and curves over `u`,
  evaluated as a function of time, as title animation is (`TitleAnimSampling.h:67`). Particles are
  the stated exception: Analytic emitters seek exactly, Simulated ones re-simulate, and R96 says
  which a layer is.
- **D4. Paths are embedded `SplineData`.** Not a reference to a scene `SplineComponent`, which would
  stop an effect being spawned anywhere, and not a new polyline type. This needs a `SplineData` JSON
  codec in `engine/core/spline/`, effect-scale templates, and a view-plane stroke mode. Scenes
  reach an instance's path through R29's bindings.
- **D5. The path reaches the GPU as a uniform block.** Only Analytic particles need it there, in a
  second block beside `AnalyticBlock`, behind a new variant bit. The block is at most 64 uniform
  vectors (1 KB), because GL backends flatten blocks into uniform vectors and WebGL2 guarantees few
  to a vertex shader. Default: 32 samples of position and normal, tangents by difference, cubic
  interpolation between samples. The builder may pack the normal to fit 64 samples. Ribbons and
  meshes sample the spline on the CPU.
- **D6. 8-bit by design.** Additive layers saturate at display white instead of feeding bloom. The
  surface shader's core whitening replaces VFX.LAB's HDR roll-off. M0 judges whether that is enough
  before anything else is built.
- **D7. Patterns are textures.** Eight built-in tileable patterns, generated in the editor and
  cooked into games (R55), plus any texture asset. A fetch instead of 16 hashes per fragment, wrap
  tiling for free, and no generation in a player.
- **D8. Ops, not a merge patch.** The layer stack is ordered, and the proven precedents for layered
  documents are op-based (`edit_title`, `edit_sprite`). New capabilities add ops, never tools.
  Layers are still a keyed map, so a hand-written merge patch would not replace the stack whole.
- **D9. Curves over `u` are evaluated on the CPU per frame** and sent as uniforms. Only the gradient
  and the along-length Width Curve reach the GPU, as the ramp atlas and vertex data.
- **D10. Names.** Asset and component "Visual Effect", extension `.vfx`, MCP group and tool noun
  `vfx`, window "Visual Effect Designer". Looks, Color Schemes, Variations and Reroll reuse the
  words S84, S90 and S91 already use. Never bare "Effect", which already means particle, HTML UI,
  Title Art, Text and audio effects. No MCP parameter named `timeline`, which is the undo scope.
- **D11. One preview implementation.** A `VfxPreviewRender` beside `ParticlePreviewRender`, used by
  the Designer, the Inspector, thumbnails, `preview_vfx`, the bake and the CLI.
- **D12. A designer window with a private stage,** not authoring in the Scene view and not a prefab
  stage. An effect is a document, not entities; a private stage gives deterministic captures and
  needs no ownership of the live scene. In Context (R75) is the one place the scene is borrowed.
- **D13. Two shared widgets come first.** `editor/widget/TimelineBars` (a model and ops without
  ImGui, plus the widget, as `CurveEditorOps` is) and `editor/widget/ThumbnailGrid` over a queue
  generalised from `TitlePreviewQueue`. The Particle Effect window's bars move onto the first only
  if that is free.
- **D14. Spawns are handles, not GameObjects.** One-shot effects are the common case and there is no
  GameObject pool. The system owns and recycles instances, as `SoundHandle` does for sounds.
- **D15. Flash and overlays share one screen pass; shake is the Shaker's.** Flash is not a
  Transition kind: that overlay plays one global run, so a flash would cancel a scene transition,
  and its UI coverage is project-wide. `vfx_screen` is its own engine-level pass, inserted only
  while a Flash or Overlay is live. Nothing here toggles a T0 colour feature, which would reload
  every mesh variant (`RenderSystem.cpp:5420-5427`).
- **D16. Two reference effects** are committed as `tools/fixtures/vfx/reference_slash.vfx` and
  `reference_blast.vfx`, written by hand from raw fields with constants ported from VFX.LAB's
  "Crescent Slash" and "Toon Blast". Slash: a Blade ribbon, an Edge Line ribbon and a Hit screen
  layer. Blast: a Shockwave ring, a Spike Burst, a Core Flash sphere and a Hit screen layer. M3 adds
  a spark Particles layer to each and regenerates their goldens, saying so in the commit. M0's
  spike, the goldens and R54 all use these two.
- **D17. Inline emitters are allowed.** A starter must be one file. A referenced `.particles` is
  preferred when two effects share an emitter.
- **D18. Looks are not stored in the effect** beyond `preview.look`. In a game the scene owns
  post-processing, and one effect must not restyle the frame for everything else.
- **D19. Recolour works on roles and is idempotent** (R85), so an agent or a person can apply a
  scheme without tracking what was applied before.
- **D20. The bake reuses packing code, not bake behaviour.** It takes the title sheet packer's
  gutters, dedupe and budgets, and the particle bake's black-and-white alpha, behind one writer in
  `editor/vfx/`. Unlike the title flipbook bake, which is not an undo step
  (`TitleFlipbookBaker.h:11-12`), this one is, as the particle bake is. The Baked data has its own
  index file because grid naming cannot describe gutters or shared frames
  (`SpriteSheetSources.cpp:174-181`).

**File format sample**

```json
{"format": "jasperengine.vfx", "version": 1, "guid": "…",
 "duration": 1.5, "seed": 1,
 "markers": {"impact": {"time": 0.12, "sound": "Sounds/slash_hit.soundevent"}},
 "paths": {"swing": {"template": "arc", "radius": 2.2, "angle": 150, "tilt": 20}},
 "gradients": {"main": {"colorKeys": [[0, 0.1, 0.1, 0.5], [0.6, 0.4, 0.6, 1], [1, 1, 1, 1]]}},
 "exposed": {"power": {"type": "float", "default": 1, "min": 0, "max": 2,
             "targets": [{"layer": "b1", "field": "intensity", "mode": "scale"}]}},
 "layers": {
  "b1": {"name": "Blade", "type": "ribbon", "order": 0, "start": 0, "duration": 0.8,
         "placement": {"path": "swing"}, "facing": "flat", "width": 1.1, "travel": 0.3,
         "tailDelay": 0.5, "pathEase": "cubicOut", "gradient": "main",
         "pattern": "clouds", "cutoff": 0.14, "fill": 0.6, "core": 0.85},
  "s1": {"name": "Tip sparks", "type": "particles", "order": 1,
         "start": {"at": "impact", "offset": 0.02},
         "placement": {"path": "swing", "at": 1}, "colorRole": "main",
         "inline": {"…": "one emitter in the .particles form"}},
  "t1": {"name": "Zan", "type": "lettering", "order": 2, "start": {"at": "impact"},
         "duration": 1.2, "title": "Effects/slash.zan.titleart", "space": "world",
         "facing": "camera", "placement": {"path": "swing", "at": 1}},
  "h1": {"name": "Hit", "type": "screen", "order": 3, "start": {"at": "impact"},
         "duration": 0.25, "flashAmount": 0.15, "shakeAmplitude": 0.08}},
 "preview": {"look": "anime_glow", "figure": true}}
```

**Lua sketch**

```lua
local fx = self.gameObject:getVisualEffect()
fx:setFloat("power", 1.5)
fx:setPathEndpoints("flight", muzzle.position, target.position)
fx:onMarker("impact", function() target:takeHit() end)
fx:play()

local h = VisualEffect.spawn("Effects/blast.vfx", {position = hit.point, scale = 1.5})
```

**Budget** (characters, drafted; `tool_budget.py` replaces them): `list_vfx_library` about 1,100,
`get_vfx` about 700, `edit_vfx` about 1,400, `preview_vfx` about 1,500, `bake_vfx` about 1,000.
Group `vfx` about 5,700 of 15,000 and 5 of 12 tools. Core +0: the Looks are not named in
`list_post_processing_presets`' description, and the `focus_window` key is `vfx_designer`.

## 7. Acceptance criteria

| AC | Check | Verified by |
|---|---|---|
| AC1 | A document with every v1 field round-trips to the same text; an unknown member survives a read and write | `VfxCodec.RoundTripCanonical`, `VfxCodec.KeepsUnknownMembers` |
| AC2 | A file with a newer `version` loads read-only and is never overwritten | `VfxCodec.RefusesToSaveOverNewer` |
| AC3 | Moving a marker moves every attached layer; a missing marker is reported, not fatal | `VfxDocument.MarkersDriveStarts` |
| AC4 | Every path template expands to the expected knots, and `SplineData` JSON round-trips | `SplineJson.RoundTrip`, `VfxPaths.TemplatesExpand` |
| AC5 | Layers that are functions of time give the same evaluation for the same time whatever was evaluated before | `VfxEvaluator.IsAFunctionOfTime` |
| AC6 | Changing one layer's count or adding a layer leaves every other layer's random values unchanged | `VfxEvaluator.LayersDoNotShareRandomness` |
| AC7 | Goldens of the reference slash and blast at three times each | `VfxInstanceGpu.ReferenceEffectsAtThreeTimes`, created on glcore and matched on Vulkan |
| AC8 | Additive 0, 0.5 and 1 draw with one pipeline state | `VfxGpu.AdditiveIsOneBlendState` |
| AC9 | Path shape and Follow Path draw the same particles in Simulated and Analytic modes | `ParticlesPixelGpu.PathAnalyticMatchesCpu` |
| AC10 | Every file in `tools/fixtures/particles` loads and hashes as on `main` | `ParticleEase.EveryEffectOfTheRepositoryStillLoads`; the red control is a build with the enums reordered |
| AC11 | A project without `.vfx` compiles no `vfx_*` variant, generates no pattern texture and runs no system work | `VfxGpu.UnusedCostsNothing` |
| AC12 | A frame's evaluation allocates nothing; repeated spawns allocate nothing after warm-up | `VfxEvaluator.NoAllocationPerFrame`, `VfxSystem.SpawnsAreRecycled` |
| AC13 | `vfx_ref_20` is recorded on desktop, web and Android; particle budgets and the web particle check still pass | `tools/perf/`, `check_web_particles.py` |
| AC14 | A scene with a Visual Effect saves, loads, clones as a prefab and plays in a prebuilt and a compiled player | `VisualEffectReflect`, `SMOKE_METHOD=compile tools/smoke-test.sh` on `tools/fixtures/vfx/smoke` (`tools/fixtures/make_vfx_smoke_fixture.py`) |
| AC15 | A clip keying `visualeffect.time` scrubs an instance in Edit mode | `VfxSystem.KeyedTimeSeeks`, MCP test |
| AC16 | Hit-stop freezes an instance; an exempt one keeps playing | `VfxSystem.HonoursHitStop` |
| AC17 | Endpoints binding lands a path's ends on two points; a Spline binding follows the Spline | `VfxSystem.PathBindings` |
| AC18 | A marker fires its Lua handler and Sound Event once when crossed forward, and never on a seek | `VfxSystem.MarkersFireForwardOnly`, Lua doc test |
| AC19 | A Flash draws in the screen pass under the UI and does not interrupt a running Transition; the larger of two flashes wins; Radius scales a shake by distance; with nothing live the frame has no extra pass | `VfxGpu.FlashCostsOnlyWhenLive`, `VfxSystem.ScreenRouting`, `get_gpu_passes` in an MCP test |
| AC20 | Reduce Flashing at 0 removes every Flash; Screen Effects off drops an instance's Screen layers | `VfxSystem.ReduceFlashing` |
| AC21 | Old `.shake` files and the ten existing post-processing presets give the same result as on `main` | `ShakeFile.UnitsAndTickRoundTripAndOldFilesStayByteIdentical`, `PostProcessingPresets.BuiltInPresetsAreFrozen` |
| AC22 | Goldens of each Overlay kind, a Lettering layer facing the camera, an Occluder hiding a ribbon, and a chroma-keyed card; several overlays cost one draw and an Impact Frame one copy; Reduce Flashing at 0 removes an Impact Frame | `VfxLayersGpu`, `VfxGpu.OverlayKindsDrawInTheirInk`, `VfxGpu.CardKeysCutTheirTexels`, `VfxGpu.FlashCostsOnlyWhenLive`, `VfxInstanceGpu.OccluderHidesARibbon` |
| AC23 | Each of the 16 Looks renders on the reference blast; `halftone` and `duotone` cost nothing when unlisted; applying a Look to a scene is one undo step; `preview.look` and a Look hover change no scene | `VfxLooksGpu` (its Looks from `PostProcessingPresets.LookFixturesAreTheShippedLooks`), `LookPassesGpu.UnlistedPassesCostNothing`, `PostProcessingPresets.ApplyingALookIsOneUndoStep`, `test_vfx.py` |
| AC24 | A bake's alpha matches an independent oracle on a test effect; the Sprite Sheet slices by its name; the Baked sheet's gutters hold and identical frames are stored once; no Screen or Overlay layer is in a sheet; Soft Intersection is dropped with a warning | MCP test with a Python oracle |
| AC25 | A bake is one undo step and undo removes its files; editing the document marks the bake stale; a video holds fps times duration frames, and without FFmpeg the refusal names it | `test_vfx.py` |
| AC26 | Baked mode draws one quad and matches the Live frame within a stated tolerance; Auto picks Baked on the Low tier with a current bake and Live otherwise | `VfxInstanceGpu.BakedMatchesLive`, `VfxSystem.AutoRenderMode` |
| AC27 | The group is hidden by default; a misspelled field is refused with the nearest name and the file is unchanged; a stale `expect_rev` is refused | `tools/mcp/tests/test_vfx.py`, with a red control |
| AC28 | One `edit_vfx` call is one undo step, and undo restores every written file byte for byte, including a `.titleart` it created | `test_vfx.py`, `editor/tests/command/VfxDocumentCmdTest.cpp` |
| AC29 | The same `preview_vfx` request gives the same filmstrip bytes twice, as does a `list_vfx_library` sheet; `invisible` fails on an empty effect; `one_shot_end` fails on a layer that outlives `duration` | `test_vfx.py` |
| AC30 | `preview_vfx` leaves the live scene and the undo stack unchanged, also with `mode: scene` | `test_vfx.py` |
| AC31 | Applying a Color Scheme twice equals applying it once, and never changes a lightness | `VfxColorScheme.IsIdempotent` |
| AC32 | `randomize` with one seed gives one result; it changes no colour, time, path or locked field | `VfxVariations.AreSeededAndBounded` |
| AC33 | Every built-in Starter, Kit, Layer Preset, Surface Style and element gradient loads, passes the checks at default thresholds on desktop, and has a current thumbnail; each `sfx` template makes a title that passes `check_title` | `vfx-library bake-thumbnails --check`, `VfxLibrary.EveryEntryIsClean`, `VfxLibrary.BuiltinsReadClean` |
| AC34 | No library entry name or tag matches the denied terms, and each has `provenance` | `VfxLibrary.ProvenanceAndDeniedTerms` |
| AC35 | The Designer's Checks, the Inspector, `check --vfx` and `preview_vfx` match on one effect | Editor test calling the four paths |
| AC36 | Each eval case fails without its text: `preview_vfx` over `screenshot` and Play; a `fixes` op; a starter picked by sheet; `apply_color_scheme` over per-gradient edits; `VisualEffect.spawn` for a one-shot; never claiming an effect "runs on mobile" | `tools/mcp/eval/cases.py` |
| AC37 | Timeline: a bar drag is one undo step, snaps to a marker, and Esc cancels with no step; a marker drag moves attached bars; rows reorder | `TimelineBarsOps` unit tests, `test_vfx_designer.py` (`ui_probe`) |
| AC38 | Draw Path makes a path of at most 14 knots, attaches it to the selected layer and is one undo step; `edit_vfx {stroke}` gives the same path from the same points | `VfxPaths.StrokeMatchesTool`, `test_vfx_designer.py` |
| AC39 | Hovering a Color Scheme or Surface Style changes nothing on disk; a click is one undo step | `test_vfx_designer.py` |
| AC40 | Add To Effect merges a Kit with fresh ids at a marker and leaves existing layers unchanged | `VfxLibrary.MergeKeepsExistingLayers` |
| AC41 | The Designer closed holds no GPU resource and runs no job; open, it is in the search palette, layout presets, `focus_window`, `screenshot` and `editor_status` | `test_vfx_designer.py` |
| AC42 | In Context restores the scene exactly on exit | `test_vfx_designer.py`, scene hash before and after |
| AC43 | An agent edit to a `.vfx` on disk shows in `external_changes` and reloads the open preview and live instances | MCP test |
| AC44 | Exporting a game that uses the shaders ships `LICENSE.vfx-lab.txt`; one that does not, does not | Export test, `tools/ci/check-notices.py` |
| AC45 | Web and Android builds pass; `tools/check_raw_writes.py` passes; player size with and without the `vfx` module is recorded | `tools/build.sh web`, `android`; S34 size check |
| AC46 | Screenshots of the Designer, each Library tab, the Inspector pages and all 26 Starters as filmstrips | An isolated editor on a scratch project, attached to the PR |
| AC47 | With `loop` on, layers wrap at `duration`, and a Looping emitter shows no seam across the wrap | `VfxEvaluator.LoopWraps`, `VfxInstanceGpu.LoopHasNoSeam` |
| AC48 | Fixed, pinned and travelling placements with each Align put a Mesh where expected; a Particles layer refuses a travelling placement and names the fix | `VfxEvaluator.Placements` |
| AC49 | Setting an exposed float or colour every frame rebuilds nothing; a component override beats the document default and survives as a prefab override | `VfxSystem.ExposedValuesRebuildNothing`, `VisualEffectReflect.KeyedOverridesArePrefabOverrides` |
| AC50 | The transform applies to world layers; a backward seek re-simulates a Simulated emitter to the same state; Auto Random Seed differs per play and a fixed Seed repeats; a culled instance fires markers and prepares no draws | `VfxSystem.TransformApplies`, `VfxInstance.BackwardSeekResimulates`, `VfxSystem.SeedsPerPlay`, `VfxSystem.CulledAdvancesTimeOnly` |
| AC51 | A spawned instance ends with its scene and with its parent, and follows scene-wide hit-stop unless exempt | `VfxSystem.SpawnOwnership` |
| AC52 | In a player without `titleart`, `video` or `soundlayer` the layer or sound is skipped with one log line, and `module_off` reports it in the editor | `VfxModulesOff`, `VfxChecks.ModuleOff`, `test_vfx.py` |
| AC53 | An exported game's `.vfx` has no `preview` or `library` member and ships only the patterns it uses; `get_build_info` lists its shader variants | Export test |
| AC54 | Draw and texture counts per layer kind match R50 on the reference effects; a Ribbon over 8,192 vertices is refused naming Strands | `VfxInstanceGpu.DrawCounts`, `VfxCodec.RibbonVertexCap` |
| AC55 | Create, the thumbnail, double-click opening the Designer, the asset page's scrub and Reroll, and the component page's test strip | `test_vfx_inspector.py` (`ui_probe`) |
| AC56 | Properties search, reset, a field hidden when it does not apply and a warning naming its fix; Add Layer makes a layer that is visible at once; a curve chip sets the curve; the transport frame-steps | `test_vfx_designer.py` |
| AC57 | Open in Particle Effect on an inline emitter commits through the Visual Effect's document as one undo step | `test_vfx_designer.py` |
| AC58 | `video_not_exact` warns for a video card when the platform is web | `VfxChecks.VideoNotExactOnTheWeb`, `test_vfx.py` |

## 8. Dependencies and conflicts

- **Merge hotspots:** `AssetType.h`, `editor/asset/AssetTypes.cpp`, `AssetIndex.cpp`, `Catalog.h`,
  `editor/reflect/Registry.cpp`, `RuntimeFields.gen.inc`, `ParticleEffect.h`,
  `ParticleModules.cpp`, `ParticleCompiler.cpp`, `AnalyticParticles.*`,
  `particles_analytic_vs.glsl`, `ShaderVariantCompiler.cpp`, `RenderSystemParticles.cpp`,
  `RenderSystem.cpp`, `ScreenTransition.*`, `ShakePreset.*`, `PostProcessingPresets.cpp`,
  `PropertyBindings.cpp`, `App.cpp`, `AppCommands.cpp`, `InspectorWindow.cpp`,
  `ProjectWindow.cpp`, `ViewTools.cpp`, `McpAutoSync.cpp`, `McpToolGroups.cpp`,
  `engine/player/variants.json`, `tools/mcp/budget.json`.
- **S91** shares the preview stage, timing rows, `QaChecks` and gains R71's sub-document source.
  **S49** owns Analytic mode; R11 grows it. **S18** owns `SplineData`; D4 adds its JSON codec and a
  stroke plane there. **S80 to S85** own Title Art; R16 needs its output on a quad the instance
  owns, and R17 adds a template family. **S48** owns the Transition overlay and shake presets.
  **S13** owns post-processing presets. **S27** owns the Recorder; R46 gives it a second source.
- Generated files to rerun: `RuntimeFields.gen.inc`, `ParticleSystemModules.lua`,
  `docs/mcp/TOOLS.md`, `docs/shaders/library.md`, `docs/editor/keyboard-shortcuts.md`.
- New docs: `docs/editor/visual-effect-designer.md`, `docs/mcp/guide/vfx.md`, `docs/perf/vfx.md`,
  rows in `docs/unity-glossary.md`.

## 9. Risks and defaults

1. **The look may not survive 8 bits.** VFX.LAB leans on HDR bloom. Default: M0 is a throwaway spike
   of the surface shader and a ribbon, composed by hand into D16's slash and blast. Its output is a
   side-by-side sheet: our frame beside VFX.LAB's at three times each (start, peak, fade), on the
   default post-processing and with Bloom on. The owner, who commissioned this spec and signs off
   its PRs, answers yes or no from that sheet before M1 starts; there is no numeric bar, because the
   question is taste. If the answer is no, stop and reconsider scope rather than adding HDR.
2. **The Mesh and lines draw paths may not take draws without an entity** (D2). Default: try that
   first; if it costs more than a week, the instance owns engine-internal entities that are never
   serialised or listed, and the Deviation says so.
3. **Thirty-two path samples may facet tight spirals** for Analytic particles. Default: cubic
   interpolation hides it for points; if a spiral still shows corners, pack to 64 samples (D5).
   More than 64 vectors is not available on web.
4. **Growing Analytic** means GPU and CPU twin code with parity tests for each addition. Default:
   only the Path shape and Follow Path. Starters that need noise use a Simulated emitter and carry
   the `simulated_layer` warning.
5. **Title Art may not hand its output to a quad it does not own** (R16). Default: use its Baked
   output and flipbook first; Realtime follows only if that seam exists or is small to add.
6. **The screen pass needs the graded frame for Impact Frame.** Default: one copy while an Impact
   Frame is live. If the pass cannot sit after the uber pass, it runs last in the user pass list
   and the lines and flashes draw graded; the Deviation says so.
7. **Shader creation may hitch on first play, and pattern generation in the editor.** Default:
   R56's warm-up; in the editor a layer draws unpatterned until its texture is ready, and previews
   wait instead. Players load cooked patterns like any texture.
8. **A PASS will be read as "looks good" or "runs on a phone".** Default: R97's wording, and the
   guide's first common mistake.
9. **Two effect editors** (Particle Effect, Visual Effect) may confuse. Default: the glossary rows,
   and R71 opens emitters in the Particle Effect window rather than redrawing their modules.
10. **The 26 starters are the largest content task** and the easiest to ship half-tuned. Default:
    AC33 gates every entry, and a starter that cannot pass on 8 bits is cut and named in the
    Deviations rather than shipped weak.
11. **Screen layers in multiplayer or split-screen.** Default: Screen Effects per component, and
    shake only on cameras with a Camera Shaker. Per-player routing is left to the game.
12. **Flashing content.** Default: the `flash_rate` check at 3 a second, Reduce Flashing, and a
    line in the guide. This is a guard, not a compliance claim.
13. **Bakes on compressed formats.** Default: 4 px gutters on a 4 px grid as titles use, and the
    `bake_size` check against the platform budget.
14. **Size.** This is one spec with thirteen milestones. Default: each milestone lands as its own PR
    and leaves `main` working; a milestone that slips does not block the ones before it.

## Milestones

Effort in person-weeks, estimates at ±50%. Total about 35 to 50. Each milestone is its own PR.

- **M0 (0.5–1). Look spike,** throwaway. Risk 1's gate and its side-by-side sheet. Nothing from it
  is kept but the two fixture files' constants.
- **M1 (2–3). Document.** R1 to R9: codec, migrations, `SplineData` JSON, templates, markers,
  roles, asset wiring, Create, the editor document. AC1 to AC4, AC43.
- **M2 (3–4). Core layers.** Evaluator, Ribbon, Mesh, Screen request, `vfx_surface` and
  `vfx_ribbon`, patterns, ramp atlas, the preview render, thumbnails. AC5 to AC8, AC11, AC48, AC54.
- **M3 (2–3). Particles.** Particles layer, Path shape, Follow Path in both modes, loop. AC9, AC10,
  AC47.
- **M4 (2–3). Agent core.** `list_vfx_library`, `get_vfx`, `edit_vfx`, `preview_vfx`, report,
  checks, Layer Presets, Surface Styles, the guide's first version, CLI. AC27 to AC30.
- **M5 (3–4). Runtime.** R24 to R36: component, system, culling, hit-stop, keyable time, path
  bindings, exposed parameters, spawn handles, markers with sound, the screen pass with Flash, the
  shake envelope, Lua, shader warm-up, cook, export, the player module. AC12, AC14 to AC21, AC44,
  AC45, AC49 to AC51, AC53.
- **M6 (5–7). Designer.** `TimelineBars`, the window, Viewport and gizmo, Timeline, Properties, the
  curve preset group, inline emitters in the Particle Effect window, Inspector pages, Filmstrip and
  Checks, window wiring. AC35, AC37, AC41, AC55 to AC57.
- **M7 (2–3). Paths.** Draw Path, knot editing, the Scene view tool, In Context. AC38, AC42.
- **M8 (4–6). Lettering, overlays, occluders, media.** R16 to R20 and R38, the `sfx` templates,
  overlays in the screen pass, `vfx_card`. AC22, AC52, AC58.
- **M9 (4–6). Library.** `ThumbnailGrid`, Starters, Kits, Add To Effect, Color Schemes, element
  gradients, Variations, Save To Library, thumbnails. AC31 to AC34, AC39, AC40.
- **M10 (2–3). Looks.** `halftone`, `duotone`, data presets with passes, the 16 Looks, the Looks
  tab. AC23.
- **M11 (3–4). Bake.** Capture, the four outputs, Baked mode, Auto, Record Video, `bake_vfx`, the
  Bake and Record panels. AC24 to AC26.
- **M12 (2–3). Finish.** Eval cases, guide recipes, docs, perf rows, screenshots, budgets, final
  gate. AC13, AC36, AC46.

## Deviations

### M0's gate (owner, 2026-12-01)

The owner asked for the whole spec to be built in one go, without waiting on the look spike's yes
or no (Risk 1). The reference slash and blast (D16) are still built first, and the PR's screenshots
are where the look is judged.

### The Visual Effect Designer's window (M6)

- **Core listing.** `focus_window` gains the window value `vfx_designer` and its free-form `vfx_designer` object,
  and `screenshot` the view `vfx_designer`: 91 characters of the core listing by hand count of the compact schema
  (15 + 61 + 15), not "Core +0". `tool_budget.py --check` was not run with this change; if core is over its limit,
  `focus_window`'s description pays for it, as S82's Deviation 15 did.
- **Keys.** Besides R77's commands, `vfxDesigner.copy`, `.paste` and `.selectAll` (Ctrl+C, Ctrl+V, Ctrl+A) are
  catalogue commands, so the window's `PanelClaims` claim owns every edit verb it answers.
- **Reopening.** Whether the window was open, and on which effect, is per project in
  `.jasperengine/user/visual-effect-designer.yaml`, not in the editor's panel visibility settings.

### Built-in images (R55, D7, Risk 7)

- **Patterns are pre-generated.** `tools/vfx/gen_patterns.py` writes the seven patterns as committed
  256 x 256 PNGs (`editor/resources/vfx/patterns/`), embedded in the editor. The editor never generates
  one from `engine/core/noise`: when an effect names a pattern, its commit writes the image into the
  project as an ordinary texture (`vfx/patterns/<name>.png`), and an export ships it as one. A project
  without a `.vfx` gets none, so R57 holds; Risk 7's unpatterned draw while a pattern generates never
  happens.
- **Built-in particle sprites, not in the spec.** Eleven sprites (`editor/resources/vfx/sprites/`:
  cross, diamond, drop, glow, heart, ring, shard, smoke, star, streak, vein), from the same script and
  copied into a project the same way, because the starters' particle layers need shaped sprites to
  read as the reference effects do.

### Fields and library data (R12 to R18, R82)

- **Fields beyond R12 to R18**, from the reference's own defaults: Ribbon gains Mode (Travel, or Full,
  which shows the whole path and hides Travel, Tail Delay and Path Ease), Edge Power, Edge Bias and a
  Visibility Curve; Mesh gains Wobble Tiling, Wobble Speed and Fresnel Power; the Surface group gains
  Skew, Edge Width and Pattern Texture (the asset a Pattern of `texture` reads). Ribbon also gains
  Segments (8 to 512, default 160), the strip's length resolution that R51's cap counts.
- **Lettering stores Text and Template.** R17's inputs are layer fields, so an edit or a paste keeps
  what the title was made from.
- **Overlay's Scroll is keyed `scrollSpeed`**, not `scroll`, its display name's camelCase.
- **Kits have no `slots` member.** A built-in Kit's slots are its first marker, path and role in file
  order. A saved Kit may name them in `library.slots`; the codec warns about that member, and a
  built-in must read without a warning.
- **Particle layers are all Analytic.** All 90 particle emitters of the Starters, Kits and Layer
  Presets are Analytic. The reference's flicker, halo, dissolve and turbulence have no Analytic module
  and are left out, rather than moved to Simulated emitters as Risk 4's default would; no built-in
  carries the `simulated_layer` warning.
- **The Title Library's `sfx` family** holds R17's six templates and no Looks, unlike S84 R23's
  families, and raises S84's template count from 73 to 79.

### Agent tools (R90 to R93)

- **`list_vfx_library` lists `gradients`** (R86's element gradients) as a tenth kind, and `set_gradient`
  takes a `preset`.
- **`add_path`'s `id` is optional**; a fresh one is made.
- **`compare: rev:<n>` covers this editor session's revisions only.** Earlier revisions are not kept
  on disk.
- **No overdraw map.** `preview_vfx` accepts `overdraw_map` and renders no map, and the Designer has
  no Overdraw view toggle (R62). The report's overdraw is analytic: each live layer's bounds on a
  64 x 64 grid over the run's framing.
- **`mode: scene` draws a private copy.** The instance renders in the private preview scene through a
  copy of the scene's main camera, its post-processing and its sky, without the scene's objects, so
  level geometry does not hide it. A Spline path binding draws the authored path there.
- **The preview functions return `not_ready:`** while shaders, textures or pipelines load, instead of
  blocking; the Designer, the Inspector, thumbnails, `preview_vfx`'s job and the bake retry on a later
  frame.

### Designer and editor (R75, R79, R84, R105, R107)

- **In Context plays in the Scene view.** It drives the selected GameObject's own instance through
  `PreviewOwner` on the Designer's clock; the Designer's viewport keeps its private stage.
- **Save To Library writes without an undo step**, through `io::writeFileAtomic`, and saves no
  thumbnail: a project or user item's tile renders through the thumbnail queue.
- **Built-in thumbnails are staged beside the editor binary** (`vfx/thumbnails/`, on macOS in
  `Contents/Resources/`), from `editor/resources/vfx/thumbnails/`, not embedded.
- **A moved or renamed asset's paths inside `.vfx` files** are rewritten by `io::writeFileAtomic`
  inside the move command, not as `WriteFilesCmd` items; the undo's move back rewrites them again.

### Runtime (R16, R34, R38, Risk 6)

- **Lettering draws a title's bake or flipbook, else a Realtime render** at the title's own
  resolution. It has no Glyph Atlas path.
- **Impact Frame reads the frame before the last output pass (Risk 6).** `vfx_screen` draws inside the
  pass that writes the view (the uber pass, the post-process chain's or SSR's composite), after its draw
  and under the HTML UI documents. An Impact Frame reads that pass's input, so its image lacks that
  last pass's effect. A multisampled camera pass that writes the view itself draws no Impact Frame;
  the lines and flashes still draw.
- **`ModuleUsage` counts what `.vfx` files need.** A compiled game that has Lettering, marker sounds or
  video Media in an effect keeps `titleart`, `soundlayer` or `video`, so R38's skip only happens in a
  player built without them.

### Appended values after main's (R104)

- **`AssetType::VisualEffect` is 45, not 42.** Main took 42 to 44 (`LightBake`, `TileRules`,
  `MapSource`) while this was built, and those values may already be in users' files, so this
  feature's values come after main's: `AssetType::VisualEffect = 45`, `AssetKind::VisualEffect`,
  `ComponentType::VisualEffectComponent`, `AppMenuCommand`'s two commands and
  `ShortcutContext::VfxDesigner` follow main's S105 and S106 additions. The asset index cache is
  version 4 (main's 3 plus `.vfx` referrers), and the user shader cache is `v81` (main's `v80` plus
  the Path shape and the Visual Effect programs in one step).

### Acceptance tests named differently

- AC7, AC26's Baked check and AC54's draw counts are `VfxInstanceGpu.ReferenceEffectsAtThreeTimes`,
  `VfxInstanceGpu.BakedMatchesLive` and `VfxInstanceGpu.DrawCounts`.
- AC22's `VfxLayersGpu` is `VfxGpu.OverlayKindsDrawInTheirInk`, `VfxGpu.CardKeysCutTheirTexels`,
  `VfxGpu.OccluderHidesTheSurfaceBehindIt`, `VfxInstanceGpu.OccluderHidesARibbon` and
  `VfxInstanceGpu.RealtimeLetteringFollowsItsAnimation`.
- AC23's `VfxLooksGpu` is `LookPassesGpu` (the two passes, and nothing when unlisted) with
  `PostProcessingPresets.ShippedLooksParse` and `PostProcessingPresets.ApplyingALookIsOneUndoStep`.
- AC52's unit test is `VfxModulesOff`.

### Follow-up decisions (reviewers' open items)

- **R36.** Simulation Culling acts on a Visual Effect as on an Animator: Culled freezes it (no time,
  marker or shake advances) and its frozen frame still draws where a camera sees it; Reduced, which
  only thins scripts, plays it at the full rate.
- **R44.** A Baked index's `recipe` is the document's hash alone; the options it was baked with
  (fps, view, cell size, an Included Look) are recorded apart in `options` and never make it stale.
- **R96, AC29.** `one_shot_end` judges layers, not their particles' tails: a Particles layer
  outlives the clip only while it still emits, since a one-shot plays its last particles out.
  Stills, hover strips and a bake's default range cover the whole run, tails included.
- **R10.** A Particles layer's `path` field is labelled Emitter Path (what its Path shape and
  Follow Path read); its placement's path is where the emitter sits. The JSON keys are unchanged.
- **AC44.** The notice also ships with the `library:halftone` pass or a built-in pattern or sprite
  image among the exported assets, all ported material.
- **R38, R96, AC52.** No setting can leave `titleart`, `video` or `soundlayer` out of an export once a
  `.vfx` needs it: Project Settings have no switch for them, a prebuilt variant is the smallest that
  holds what the detection found, and a Compile build keeps what it found. A video Media layer also
  needs `htmlui`, which `video` is built on. So `module_off` passes, with a note, where the player's
  modules are not known, and fails only for a module list that leaves one out (an effect that is not
  a `.vfx` of the project, or a caller's own list), its fix to save the effect in the project.

### Endpoints that follow GameObjects (particle-limits-paths-skinned-shape.md)

- **R29's Endpoints may follow GameObjects.** `VisualEffectPathBinding` gained `fromObject` and
  `toObject`: with one set, that endpoint is the object's world transform applied to `from` / `to`;
  `VfxSystem` resolves them every frame and resends the binding only when a point moved. The Particle
  System reuses the same struct as its Path (`docs/specs/particle-limits-paths-skinned-shape.md` R6,
  R7), so the extension landed for both.
