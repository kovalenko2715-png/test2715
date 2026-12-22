# Scene rendering controls

Post-processing Volumes, the Update Mode of render-texture cameras, material channel Draw Modes and
runtime decals.

## 1. Goal

Four controls a scene author reaches for daily and JasperEngine lacks. A Post-processing Volume
gives a place its own look (a cave darker, an underwater blue) blended as the camera moves, the way
Fog Zones already blend fog. A camera that renders to a texture renders only when something shows
that texture, so a level of security monitors does not pay a scene pass per monitor every frame.
Material channel Draw Modes show what a material's albedo, normals, roughness, metallic, occlusion,
emission and mip choice really are, so an artist sees a bad normal map or an over-dark albedo
without guessing from the lit image. Runtime decals put impacts, footprints and splats on meshes
and terrain from a script, in a bounded pool, on every tier.

## 2. Scope

**In scope**
- **Post-processing Volume**: a component (Global, Box, Sphere; Blend Distance, Priority, Weight)
  linking a `.postprofile` asset whose fields each carry an override tick; resolved on the CPU at
  the display camera over the scene's Post-processing settings with the Fog Zone layering; a
  throttled colour LUT rebake; editor (component and profile Inspectors, gizmo, menus, undo), Lua,
  MCP, docs, tests.
- **Render-texture camera Update Mode**: Every Frame, When Visible, Interval, Via Scripting; a
  per-camera Render Shadows toggle; `get_render_stats` per-camera rows and a `next` hint.
- **Material channel Draw Modes** in the Scene view: Unlit, Albedo, Normals, Roughness, Metallic,
  Ambient Occlusion, Emission, Mipmaps, Validate Albedo; Validate Albedo thresholds in Project
  Settings; `set_scene_camera` keys and its `next`.
- **Runtime decals**: `Decals.spawn` in Lua and C++, clipped on a job into one shared dynamic mesh
  per material, on static meshes and Terrain; a pool with Max Decals and a Device Tier cap; recycle
  and overlap replacement; lifetime and fade; `get_render_stats` and an MCP tool to spawn and list.

**Out of scope**
- Time-based volume fades, an exclusive flag or a maximum weight: a script tweens `weight`.
- Volumes for anything but post-processing (fog keeps Fog Zones).
- Runtime (scripted) `.postprofile` clones; scripts change a volume's `weight` or `profile`.
- HTML UI or a video surface showing a camera's texture: no such route exists today (§3), so When
  Visible has no such consumer to track; a later route must stamp the camera (D7).
- Draw Modes in the Game view or in players; a numeric mip read-back; Validate Metal Specular.
- Decals on skinned meshes, InstancedMesh, transparent surfaces, sprites and voxel volumes (R43);
  decals saved in scenes or save games; a depth-reading (deferred) decal.

**Reversals of earlier specs (approved by the owner's request for these features)**
- S13 put "Post-process volumes and Volume-style blending" out of scope. This spec builds them;
  S13's Deviations records it.
- `decal-projector.md` put terrain receivers and fades out of scope. Runtime decals receive on
  Terrain and fade; the Decal Projector itself is unchanged. `decal-projector.md`'s Deviations
  records it.

## 3. Current state (read 2026-12-09, `main` at 6c6a4a6423)

**Post-processing.** One `PostProcessingSettings` per scene (`engine/core/SceneSettings.h:207-444`,
field table `SceneSettings.cpp:47`), read by the renderer at 18 places through
`scene->getPostProcessing()`. `applyPostProcessing()` (`RenderSystem.cpp:5601`) runs when
`postProcessingDirty` is set: it picks passes and uber variants (`getPostProcessingTiers`,
`RenderSystem.h:4817`) and bakes the colour LUTs (`bakePostColorLut`, `util/PostColorLut.cpp`:
exposure, tonemap, grading, LUT contribution and monochrome go into the LUT). MCP:
`apply_post_processing_preset`, `get_post_processing_status` (`editor/mcp/tools/SceneTools.cpp`).
Lua: `scene.postProcessing` copy-assign (`CoreClassesLua.cpp:4430`).

**Fog Zones** are the pattern to reuse: `FogZoneComponent` (Box, Sphere; `blendDistance`,
`priority`, `weight`, `profile`), `FogProfile.h` (`.fogprofile` JSON, a `FogFieldSet` of override
ticks, `FogFields::blend`, `FogProfileLibrary` cache with hot reload), `FogResolve.h/.cpp`
(`fogZoneDistance`, `fogZoneWeight`, layering by priority then entity id), the Inspectors
(`editor/window/InspectorFogProfiles.cpp`), `FogProfileAssetCmd`/`LinkFogProfileCmd`, the gizmo
(`SceneRender3D.cpp:412`), MCP `create_entity fog_zone`, `apply_atmosphere_preset {entity}`,
`edit_fog_profile`, `get_atmosphere_info {resolved}` (`AtmosphereTools.cpp`). There is no Global
zone.

**Render-texture cameras.** `CameraComponent.renderToTexture` plus framebuffer size and filter
(`CameraComponent.h:80-89`). `drawCameras` (`RenderSystem.cpp:20977`) renders every enabled one
every frame with its own terrain cut, foliage list and shadow maps; a disabled one keeps its last
image. Consumers are found by `samplesCameraTarget` (`RenderSystem.cpp:18638`): mesh and sprite
materials, `PointsComponent.texture`, `UIComponent.texture`. HTML UI images load only files
(`RmlRenderer::LoadTexture`), and video players only produce textures: neither can show a camera's
texture. Nothing keeps a visible set between frames; `ParticleSubsystem::markVisible` stamps a frame
number, a pattern to reuse. Reflection Probes have `updateMode` (On Load, On Move, Interval, Manual)
and `updateInterval`, timed by the scene's (scaled) `dt` (`RenderSystem.cpp:3145`).

**Draw Modes.** `ViewDrawMode` (`engine/core/render/ViewDrawMode.h`: Shaded ... Baked Bounce, saved
by name, editor-only under `JE_VIEW_DRAW_MODES`), keys in `editor/render/SceneDrawModes.cpp`, the
combo in `SceneWindow.cpp:3465`, saved in the workspace (`editor/Stream.cpp:2445`). Vertex Color is a
view variant: MESH property bits 56-59 (`ShaderPool.cpp:729`) make `ShaderVariantCompiler` rename the
shader's `main` and append one that writes the view colour, keeping every binding
(`ShaderVariantCompiler.cpp:1571`; `sameLodFadeBindings` refuses a variant whose bindings differ).
Bit 63 is the only free MESH bit. `set_scene_camera` takes `display.draw_mode`
(`ViewTools.cpp:1561`) and sets no `next`.

**Decals.** The Decal Projector clips opaque unskinned meshes in its box on the CPU
(`util/DecalGeometry.h`: `appendSurface`, scene-free; `MeshSystemDecal.cpp`) into its GameObject's
Mesh. No spawn API, pool, lifetime or fade; Terrain is never a receiver. Terrain heights:
`querySurface`, `terrainSurfaceView` (`object/TerrainEdit.h`), holes `terrain/TerrainHoles.h`.
System entities (`EntityRegistry::createSystemEntity`, used by `PixelParticles`) are never saved.
Device Tier caps: `DeviceOverride` (`device/DeviceSettings.h`, append-only), resolved by
`QualityResolver` (`ParticleBudget` is the template). `get_render_stats` lives in
`editor/mcp/tools/ProfilerTools.cpp`.

## 4. Reference

Public concepts, Unity's names: the Volume framework (Global and Local volumes, Blend Distance,
Priority, Weight, a Volume Profile with per-property override checkboxes); Camera Target Texture and
the Reflection Probe's Refresh Mode (Every Frame, Via Scripting) for the update vocabulary; the Scene
view Draw Modes (Mipmaps, Albedo, Normal, Validate Albedo) and the Rendering Debugger's material
overrides; the URP Decal Projector for decal fields. JasperEngine code it builds on: `FogResolve`,
`FogProfile`, `DecalGeometry`, the Vertex Color view variant, `samplesCameraTarget`,
`ReflectionProbeUpdateMode`. Nothing is copied from another engine.

## 5. Requirements

### A. Post-processing Volume

**Functional**
- **R1. Component.** `PostProcessingVolumeComponent` (YAML key `postprocessingvolume`):

  | Field | Type | Default | Inspector label |
  | --- | --- | --- | --- |
  | `shape` | Enum Global, Box, Sphere | Global | Mode |
  | `size` | Vector3 | (10, 10, 10) | Size (Box, Sphere) |
  | `blendDistance` | Float >= 0 | 5 | Blend Distance (Box, Sphere) |
  | `priority` | Int | 0 | Priority |
  | `weight` | Float 0..1 | 1 | Weight |
  | `profile` | AssetRef `.postprofile` | none | Profile |

  Box and Sphere use the GameObject's world transform exactly as `fogZoneDistance`/`fogZoneWeight`
  do (a Sphere of a non-uniform scale is the ellipsoid). Global weighs `weight` everywhere.
- **R2. Profile asset.** `.postprofile` (JSON, `AssetType::PostProcessingProfile`, sidecar `.meta`):
  `{"version":1,"name","description"?,"fields":{<field>:<value>}}`, field names those of
  `PostProcessingSettings`; a field present is ticked (overridden). Written canonically through
  `io::writeFileAtomic`. Unknown keys are kept on rewrite and reported; a bad value is an error
  naming the field.
- **R3. Blendable and base-only fields.** Blendable: every Float, Vector3 (colour or vector) field of
  `PostProcessingSettings` but `renderScale` and `dynamicResolutionMinScale`. Base-only: every
  Bool, enum, integer and asset field, `renderScale`, `msaaSamples` and the dynamic resolution
  fields (`tonemap` among them: a volume's exposure works through the scene's curve, or through
  the plain exposure curve its tick turns on). The pass and variant set is the scene's settings
  plus every effect an enabled volume's profile turns on (the pass settings, `postPassSettings`):
  its switch ticked on, or one of its triggers ticked. Each such effect has a neutral value that
  draws what the effect off draws, which the pass settings hold where the base leaves the effect
  off:

  | Effect | Switch | Triggers | Neutral |
  | --- | --- | --- | --- |
  | Exposure (curve) | none | exposure | exposure a hair from 0 |
  | Color Grading | colorGradingEnabled | temperature ... gain | neutral grade, contrast a hair above 1, LUT contribution 0 |
  | LUT (with a LUT named) | none | lutContribution | a hair above 0 |
  | Monochrome, Vignette, Chromatic Aberration, Edge Detect, Film Grain, Sharpen, Bloom, Halation | its switch | its intensity | intensity a hair above 0 |
  | Pixelate | pixelateEnabled | pixelateSize | a hair above 1 |
  | CRT | crtEnabled | its four amounts | scanlines, mask, curvature, vignette 0 |
  | Cavity | cavityEnabled | its ridges and valleys | all 0 (every factor 1: the pass discards) |
  | VHS (not over FXAA or sharpen) | vhsEnabled | vhsIntensity | intensity a hair above 0, wobble, tracking, interference and glitches 0 |
  | Film Damage | filmDamageEnabled | intensity, gate weave | intensity a hair above 0, weave 0, no gate mask |
  | Blur | blurEnabled | intensity, radius | intensity 0 |
  | Depth of Field | depthOfFieldEnabled | its four distances and radius | `depthOfFieldAmount` 0 (the blur reaches nothing) |
  | Glitch | glitchEnabled | glitchIntensity | intensity 0 (no bursts of its own) |

  So outside the volume the frame is the scene's own; inside, the effect's neutral fields blend to
  the profile's values (ticked, or its defaults: a switch alone brings the effect's default look),
  and depth of field's amount to 1, by the volume's weight. The set is worked out when the
  volumes, their profiles (the library's generation) or the scene's settings change, never from
  the camera's position, and the export collects the same set. Every ticked strength blends, never
  across its threshold: an effect on in the pass settings stays on (kept a hair above it). Scene
  only, with no neutral: modes, enums, integers and assets (`tonemap`, `filmGrainType`,
  `monochromeMode`, `cavityType`, `vignetteFalloff`, `lutTexture`, `palette`, the quality
  fields), the switches of effects with no strength (`fxaaEnabled`, `ditherEnabled`),
  `renderScale`, `msaaSamples`, dynamic resolution, and a switch ticked off. A profile may hold one
  (from a hand edit or `set`); the resolve ignores it and the volume Inspector,
  `edit_post_processing_profile` and `get_post_processing_status` warn "`<field>` is taken from the
  scene's settings only: a volume blends values, not switches or modes" (a switch ticked off adds
  "; a volume turns an effect on, never off: blend its strength to zero instead").
- **R4. Resolve.** Each frame, when at least one active volume with a profile exists, the base
  (the scene's settings, including script writes) is copied and the volumes are applied in order of
  ascending priority, ties by entity id: each ticked blendable field is lerped toward the profile's
  value by the volume's weight at the display camera (R5). Volumes of weight 0 or without a profile
  are skipped. The copy starts from the pass settings (R3). The result and, per field, its source
  (`scene` or `volume:<entity>`) are kept.
- **R5. Display camera.** Each view resolves at the camera that draws it, as Fog Zones do: the
  frame at the scene's camera (the player's, the game camera in Play, the Scene view's camera at
  edit time), a view the editor draws through another camera (the Scene view while playing, the
  Game view at edit time, a Scene view pane) at that camera.
- **R6. Effect off in the base.** A volume's blendable value for an effect the pass settings
  leave off (one no volume turns on: Palette Quantize, whose palette has no neutral; VHS over a
  scene running FXAA or sharpen, which VHS turns off; a LUT contribution without a LUT) has no
  effect: the resolve keeps the base's value; the volume
  Inspector and `get_post_processing_status` say "`<Effect>` is off in the scene's settings and a
  volume cannot turn it on: turn it on there to let volumes blend it".
- **R7. Consumers.** Every renderer read of the post-processing values (the 18 sites of §3) reads
  the resolve of the view being drawn while a volume with a profile exists, the scene's settings
  otherwise. The pass and variant set is always computed from the pass settings (R3).
- **R8. LUT rebake throttle.** When the resolved LUT inputs (exposure, grading, LUT contribution,
  monochrome intensity) change, the LUT is rebaked at most 15 times per second per resolve point
  (the frame, each view); when they stop changing, a final bake of the exact values follows within
  100 ms (the editor keeps drawing until it has). Other resolved values reach their uniforms every
  frame without a bake. No volume: no resolve, no extra bake.

**Editor UX**
- **R9.** Add Component > Effects > Post-processing Volume (beside Fog Zone); GameObject > Effects >
  Post-processing Volume (3D scenes). Inspector: Mode, Size, Blend Distance, Priority, Weight, a
  "Weight now" readout naming its camera (the Scene view camera at edit time, the game camera in
  Play, from the resolve the renderer drew that view with), and a Profile row with New, Clone and
  the profile's users, as Fog Zone's. The R3 and R6 warnings show there.
- **R10.** Assets > Create > Post-processing Profile. The `.postprofile` Inspector lists the
  blendable fields grouped by effect (Color Grading, Monochrome, Vignette, Chromatic Aberration,
  Pixelate, CRT, Edge Detect, Cavity, Film Grain, VHS, Film Damage, Sharpen, Bloom, Blur, Depth of
  Field, Halation, Palette, Glitch) with an override tick per row and All/None per group. Every edit is
  one undo step (drags merge); hot reload of an external edit applies on the next frame.
- **R11.** Gizmo: the Box or Sphere shape and its blend shell, drawn as Fog Zone's; none for Global.

**Agent UX**
- **R12. MCP.** `create_entity {type: "post_processing_volume"}`.
  `apply_post_processing_preset {entity, preset}` links a profile to a volume (a `.postprofile`
  path, or a built-in preset or Look, copied on first use to
  `PostProcessingProfiles/<id>.postprofile` with its non-default blendable fields ticked);
  `{entity, unlink: true}` unlinks; one undo step. New `edit_post_processing_profile {path,
  from?: {preset|scene|profile}, set?, clear?}` (group `rendering_fx`) shaped like
  `edit_fog_profile`, one undo step, returns the profile, its users and the warnings of R3.
  `get_post_processing_status` gains `volumes: [{entity, name, shape, priority, weight, profile}]`
  (the volumes with a weight above 0 at the Game view's camera), `volume_passes` (the effects the
  volumes keep running that the scene's settings leave off) and, with `resolved: true`,
  `resolved: {<field>: {value, source}}` and `resolved_at: {view, camera, position, drawn}`; its
  `next` carries the R3/R6 warnings and, with `volume_passes`, that those passes cost also outside
  the volumes.
- **R13. Lua.** `PostProcessingVolume(scene, entity)`: `shape`, `size`, `blendDistance`,
  `priority`, `weight`, `profile` (path or nil), read-only `currentWeight`;
  `scene.resolvedPostProcessing` (read-only `PostProcessingSettings` copy of the last resolve, the
  base when none ran); enum `PostProcessingVolumeShape`.

**Data & compatibility**
- **R14.** A new component and asset type, appended: old scenes load unchanged. The cooked scene
  reads the component through `RuntimeFields.gen.inc`; export ships the referenced profiles.

### B. Render-texture camera Update Mode

**Functional**
- **R15. Fields** on `CameraComponent` (shown only when it renders to a texture):

  | Field | Type | Default | Inspector label |
  | --- | --- | --- | --- |
  | `updateMode` | Enum Every Frame, When Visible, Interval, Via Scripting | Every Frame | Update Mode |
  | `updateInterval` | Float seconds > 0 | 1 | Interval (Interval only) |
  | `renderShadows` | Bool | true | Render Shadows |

  Old scenes have none of these keys and behave as today.
- **R16. Every Frame** renders each frame (today's behaviour).
- **R17. When Visible** renders in frame N when (a) a consumer of its texture was drawn by any camera
  pass or the editor's Scene or Game view in frame N-1, or (b) a consumer that samples its texture
  has world bounds inside a display camera's frustum in frame N (checked before the render-texture
  cameras draw, so a consumer coming into view never shows a stale image), or (c) the camera has
  never rendered (or its target was made anew). Consumers: meshes and sprites whose material
  samples the texture (a texture slot or a shader texture), Points, UI components; in (b) an
  active, visible Points or UI consumer counts as inside. A camera texture bound as a shader
  global counts as always visible. The scene's own camera always renders, whatever its mode.
- **R18. Interval** renders when `updateInterval` seconds of unscaled time passed since its last
  render (the first frame included): the beat keeps going at edit time, in a paused Play and at time
  scale 0 (a pause menu), as the views showing the monitors do.
- **R19. Via Scripting** renders once at first (so a consumer never samples an empty target), then
  only on the frame after `camera:render()`; several calls in one frame render once. `render()` on a camera of another mode also forces a render that frame.
- **R20.** A skipped camera keeps its last image and costs no pass, shadow map, terrain cut or
  foliage list that frame.
- **R21. Render Shadows** off: the camera's pass draws lit surfaces without shadows and allocates
  no shadow map; the main camera's shadow maps are never sampled in its place.

**Agent UX**
- **R22.** `get_render_stats` gains `render_texture_cameras: [{entity, name, update_mode, rendered,
  skip_reason, frames_without_consumer}]`; `skip_reason` is `null`, `"no_consumer"`,
  `"interval"`, `"not_requested"` or `"disabled"`. When an Every Frame camera had no consumer
  drawn for 120 consecutive frames, `next` says to set its `camera.updateMode` to `when_visible`.
- **R23. Lua.** `camera.updateMode` (`CameraUpdateMode.EVERY_FRAME`, `WHEN_VISIBLE`, `INTERVAL`,
  `VIA_SCRIPTING`), `camera.updateInterval`, `camera.renderShadows`, `camera:render()`.

**Editor UX**
- **R24.** Camera Inspector, Render Target section: Update Mode, Interval, Render Shadows (undoable
  rows), and a greyed line "Skipped last frame: nothing visible shows this texture" when When Visible
  skipped it.

### C. Material channel Draw Modes

**Functional**
- **R25. Modes** appended to `ViewDrawMode` (saved by name), Scene view keys and labels:
  `unlit` Unlit, `albedo` Albedo, `normals` Normals, `roughness` Roughness, `metallic` Metallic,
  `ambient_occlusion` Ambient Occlusion, `emission` Emission, `mipmaps` Mipmaps,
  `validate_albedo` Validate Albedo.
- **R26. Output.** Unlit: base colour times vertex tint plus emission, no lighting, the material's
  alpha blending kept. Albedo: the base colour (texture, factor, vertex tint), opaque. Normals: the
  world-space shading normal (after the normal map) as `n * 0.5 + 0.5`. Roughness, Metallic,
  Ambient Occlusion: the material's value as grey. Emission: the emissive colour. Values shown as
  sRGB display colours. Terrain (drawn by the Lit path) shows its layers' values.
- **R27. Mipmaps.** The base colour texture's mip level `log2(max(|d(uv*size)/dx|,
  |d(uv*size)/dy|))` from `dFdx`/`dFdy` and `textureSize` (no `textureQueryLod`, so GLES3/WebGL2 and
  every backend run it) tints its luminance: level below -0.5 blue (the texture could be larger),
  -0.5..1 untinted, above 1 red rising to full at 3 (the texture is larger than the view needs).
  Untextured surfaces (an unlit one's 1x1 stand-in texture included) and Terrain (its layers are not
  a base colour texture) draw mid grey.
- **R28. Validate Albedo.** For a dielectric (metallic below 0.5) the albedo's sRGB luminance below
  the minimum is red, above the maximum blue, else its grey luminance; metals (and unlit materials,
  which have no metallic) draw dark grey.
  Thresholds: Project Settings > Graphics > Material Checks, Validate Albedo Min Luminance (default
  30/255) and Max Luminance (240/255); a change shows on the next frame without a shader rebuild
  being visible to the user.
- **R29. One editor-only variant.** The modes are one view variant of the MESH shaders (property
  bit 63 with the channel in bits 56-59), compiled on first use, only in builds with
  `JE_VIEW_DRAW_MODES` (editor and tests); players compile and ship none of it. The Lit path
  (`mesh.frag`, and library shaders built on it) carries the hook. A shader without it (a custom or
  library shader that does not run the Lit path, a library sprite shader) draws a flat stand-in colour (slate,
  0.25, 0.28, 0.33) and is listed (R31). Play shows Shaded, as the existing modes do.

**Editor UX**
- **R30.** The Scene view Draw Mode combo gains a "Material" group (Unlit ... Emission) and a
  "Texture" group (Mipmaps, Validate Albedo), with tooltips; Mipmaps and Validate Albedo show a
  colour legend under the combo. View state, saved in the workspace; no undo.

**Agent UX**
- **R31.** `set_scene_camera {display: {draw_mode}}` accepts the R25 keys (its error lists them).
  With a material mode on, the result's `next` lists the shaders drawn in the stand-in colour
  (`"<shader>: no material channel hook, drawn slate"`), or says the variants are still compiling.
  The thresholds are `set_project_settings` keys.

### D. Runtime decals

**Functional**
- **R32. Spawn.** `Decals.spawn(material, point, normal, size, options)` (Lua) and
  `RuntimeDecals::spawn(Scene*, const DecalSpawn&)` (C++) place a decal box centred on `point`, its
  -Z along `-normal`, `size` a number (square, depth = size) or a Vector3 (width, height, depth).
  Options: `rotation` (degrees about the normal, 0), `lifetime` (seconds of scene time, 0 = until
  recycled), `fade` (seconds at the end of the lifetime, 0), `permanent` (false), `maxAngle` (80),
  `scene` (Lua: default `Engine.scene`; Deviations). `material` is a material asset path (on a mesh of the running scenes), or a
  texture path that gets the projector's default look (built-in Lit, alpha blended). It returns
  an integer handle, or nil (with a reason in the log) when nothing can receive it.
- **R33. Clipping on a job.** The main thread gathers the receivers' triangles that meet the
  decal's world bounds (R34) and returns; a worker clips them with `DecalGeometry` and the main
  thread takes the result in the next frame's update (the same frame when no job system runs). At
  most 1,024 vertices per decal (more: the decal is refused with a warning).
- **R34. Receivers.** Opaque, unskinned MeshComponents with geometry of their own (the projector's
  rule, R2 of `decal-projector.md`), and Terrain: the heightfield is sampled at its own resolution
  over the box's footprint, holes left out; a Terrain World uses its resident tiles.
- **R35. Shared mesh.** All decals of one material are one dynamic mesh (32-bit indices) on a
  system entity per scene and material, never saved: one draw per material, no shadows, the
  projector's surface offset (0.002) and polygon offset (-2).
- **R36. Pool.** `Max Decals` (Project Settings > Graphics > Decals, default 256, 1..4096) capped
  by the Device Tier override `max_decals` (Project Settings > Quality > Device Tiers). A decal
  joins the pool when its clip is accepted; a full pool then recycles its oldest non-permanent
  decal. When the pool's Max Decals are all permanent the spawn is refused.
- **R37. Overlap.** A new decal, when its clip is accepted, replaces each older non-permanent decal
  of the same material whose box lies inside the new one (every corner, 1 % tolerance) and whose
  face area is smaller. A decal dropped when its clip comes back replaced and recycled nothing.
- **R38. Lifetime and fade.** A decal past its lifetime is removed; during its last `fade` seconds
  its vertex alpha falls linearly from 1 to 0 (seen on a blending material; an opaque one stays
  whole until the end). A fade writes only the fading decals' colours into the material's vertex
  buffer, once per frame while one fades; a decal coming or going builds the mesh again.
- **R39. Removal.** `Decals.remove(handle)`, `Decals.clear(scene?)`; leaving Play and unloading the
  scene drop every decal.
- **R40. Read.** `Decals.count(scene?)`, `Decals.max()`, `Decals.isAlive(handle)`.

**Receivers that do not hold still**
- **R41. Moving receivers.** A decal records each receiver it was clipped on and that receiver's
  world matrix. When one of them moves, is deactivated or is destroyed, the decal is removed on the
  next frame (no decal floats in the air or stays on a door that opened). A Terrain receiver is
  checked the same way, and an edit of its heights removes the decals on the edited area. On a
  Terrain World a decal records the resident tiles whose samples it took; when one of them leaves
  memory the decal is removed on the next update (the count, the list and `get_render_stats` with
  it). A decal follows the tiles' full-resolution samples: a tile drawn at a coarser level of detail
  can show it a little off the drawn surface, within the depth bias.
- **R42. Skinned meshes** are never receivers: a decal over only skinned surfaces returns nil.
- **R43. InstancedMesh, transparent surfaces, sprites, voxel volumes** are never receivers.

**Agent UX**
- **R44.** `get_render_stats` gains `decals: {max, used, recycled, recycled_last_frame,
  by_material: [{material, count, vertices}]}` when the scene has decals; `next` says to raise Max
  Decals or shorten lifetimes when decals were recycled in each of the last 30 frames.
- **R45.** New tool `edit_decals {scene?, spawn?: {material, point?, normal?, ray?: {origin,
  direction}, size, rotation?, lifetime?, fade?, permanent?}, remove?: [handles], clear?}` (group
  `rendering_fx`), Play only (an error outside Play names `play_mode`): `ray` casts physics and
  terrain to find the point and normal; the result lists every live decal `{handle, material,
  point, normal, size, age, lifetime, permanent, vertices}`. With no operation it only lists.

**Editor UX**
- **R46.** Project Settings > Graphics > Decals: Max Decals; the Device Tiers table gains Max
  Decals. Undoable as every settings row is; `set_project_settings` keys.

### E. Shared

- **R47. Platforms.** Every runtime part works on GL 4.1, GLES3/WebGL2, Metal, D3D11 and Vulkan and
  on all six export targets: CPU resolves, existing passes, ordinary mesh draws, a fragment-only
  editor variant. No compute, SSBO, bindless or indirect draws.
- **R48. Cost when unused.** No volume: no resolve and no rebake. Every render-texture camera on
  Every Frame: only the consumer stamp (a pointer compare per drawn material slot while such
  cameras exist). No material Draw Mode: no variant built. No decal: no entity, no buffer, no
  per-frame work.
- **R49. Budgets** (desktop reference server, release build): resolve of 16 volumes <= 0.05 ms per
  frame; a LUT bake <= 10 ms, at most 15 per second; When Visible bookkeeping <= 0.1 ms per frame
  for 4 cameras over 5,000 meshes; decal spawn gather <= 0.5 ms on the main thread and clip <= 2 ms
  on a worker for a 1 m decal on terrain and a 10,000-triangle mesh, and the same gather budget over
  a 200,000-triangle model mesh (the job, not the main thread, walks its triangles); 256 decals of one
  material: one draw, and their fade measured per frame. Mobile and web inherit the same work; Low
  tiers should cap Max Decals.
- **R50. Docs.** `docs/features.md`, the MCP guide (`post-processing.md`, `camera.md`,
  `materials.md`, the Draw Modes in `meshes.md`), Lua API stubs and docs, `docs/mcp/TOOLS.md`.

## 6. Design constraints & decisions

- **D1. Volumes reuse Fog Zone's code, not a generic volume framework.** `fogZoneDistance` and
  `fogZoneWeight` take the shape and size, so Box and Sphere share them; Global is weight alone.
  The post-processing field table follows `FogFields` (name, label, kind, blend) and
  `PostProcessingProfileLibrary` follows `FogProfileLibrary` (cache, `reload`, `generation`).
- **D2. One resolved copy per resolve point.** `RenderSystem` keeps `framePostProcessing` and a
  `postSettings()` accessor the 18 sites use; `getPostProcessingTiers` takes the pass settings
  only (R3), so a blend never creates or destroys a pass or compiles a variant mid-blend.
- **D3. A resolve point per camera drawing.** The frame resolves at the scene's camera; a view
  drawn through another camera (`RenderSystem::drawView`) resolves at it and swaps its own resolve
  and colour LUTs (tail and grade, their sizes, shaper, baked inputs and last bake time) in for
  its pass, as its Fog Zone look is swapped in. A view at the frame's camera position uses the
  frame's. Two views of one scene never rebake one LUT back and forth, and each keeps R8's
  throttle; a view's LUTs bake again for a new pass set and are released with the last volume.
- **D4. Update Mode vocabulary.** `CameraUpdateMode {EVERY_FRAME, WHEN_VISIBLE, INTERVAL,
  VIA_SCRIPTING}`, tokens `every_frame`, `when_visible`, `interval`, `via_scripting`; `updateInterval`
  is the Reflection Probe's name and unit.
- **D5. Consumer stamp.** The draw paths that call `samplesCameraTarget` stamp the sampled camera's
  `lastConsumerFrame` (a frame counter, as `ParticleSubsystem::markVisible`), through a map from
  framebuffer to camera built in the camera loop; built only while render-texture cameras exist.
- **D6. Render Shadows off** prepares the camera's `CameraShadows` with no shadow slots, so the pass
  never falls back to the main camera's maps.
- **D7. HTML UI and video.** Neither can sample a camera texture today; adding that route is not
  this spec's. Whoever adds one stamps the camera in its draw (D5) and adds it to R17.
- **D8. Material view variant.** Property bit 63 (`Mcv`) marks the variant; bits 56-59 (Vertex
  Color's, unused when bit 63 is on) hold the channel index. `ShaderVariantCompiler` wraps the
  shader as for Vertex Color and defines `MATERIAL_CHANNEL_VIEW`; `mesh.frag` writes the channel
  and returns at the point its material values are known and defines the hook marker; the appended
  `main` writes the stand-in colour when the marker is absent and records the shader as lacking it.
  The thresholds reach the shader packed into a uniform block the Lit path already binds (as the
  baked-lighting view values are), so bindings stay identical.
- **D9. Decals in world space** on per-material system entities with DYNAMIC buffers; the
  clipper is `DecalGeometry::appendSurface` fed with world-space triangles; a decal owns a vertex
  range, and removal compacts that material's mesh once per frame.
- **D10. Tool count.** `rendering_fx` holds 11 tools; this spec adds `edit_post_processing_profile`
  and `edit_decals`, so `tools/mcp/budget.json` gets a `rendering_fx` entry of 13 tools with this
  spec as its reason.

**API sketches**

```cpp
// engine/core/render/PostProcessingProfile.h
enum class PostField : uint16_t { /* one per PostProcessingSettings field */ };
struct PostProcessingProfileData { std::string name, description; PostFieldSet set; PostProcessingSettings values; };
struct PostProcessingResolve { PostProcessingSettings resolved; std::array<int32_t, POST_FIELD_COUNT> source; };
void resolvePostProcessing(const PostProcessingSettings& base, std::span<const PostVolumeSample> volumes, PostProcessingResolve& out);

// engine/core/render/RuntimeDecals.h
struct DecalSpawn { std::string material; Vector3 point, normal, size; float rotation = 0, lifetime = 0, fade = 0, maxAngle = 80; bool permanent = false; };
class RuntimeDecals { public: static uint32_t spawn(Scene*, const DecalSpawn&); static bool remove(Scene*, uint32_t);
    static void clear(Scene*); static size_t count(Scene*); static uint32_t maxDecals(); static void finishPending(Scene*); };
```

```lua
local id = Decals.spawn("Decals/BulletHole.material", hit.point, hit.normal, 0.2, {lifetime = 20, fade = 2})
local cam = Camera(scene, monitorCam); cam.updateMode = CameraUpdateMode.WHEN_VISIBLE
PostProcessingVolume(scene, cave).weight = 0.5
print(scene.resolvedPostProcessing.exposure)
```

## 7. Acceptance criteria

| AC | Requirement | Check |
| --- | --- | --- |
| AC1 | R1, R4 | `PostProcessingResolve.*` (engine unit): Global, Box and Sphere weights, priority then entity order, blend distance linear, weight 0 and missing profile skipped, sources reported |
| AC2 | R3, D2 | `PostProcessingResolve.BlendableFieldsNeverChangeThePassSet`: blending each blendable field from default to its range ends, at weights 0 (outside), 0.5 and 1, over four bases (one with a colour LUT), leaves `getPostProcessingTiers` at the pass settings'; every Bool, enum and int field is base-only. `PostProcessingResolve.VolumesTurnTheirEffectsOnInADefaultScene`: the cave on a new scene's settings, one pass set from outside to inside; `DeviceTierVariants.PostProcessingVolumeEffectsShip`: the export collects the volume's variants; `PostProcessingResolve.EverySwitchTurnsItsEffectOnFromItsNeutral` and `PostProcessingVolumeGpu.EveryEffectAtItsNeutralDrawsTheSceneUnchanged`: each effect's switch, its neutral frame, its blend |
| AC3 | R2 | `PostProcessingProfile.*`: parse, canonical write, round trip, unknown keys kept, bad value error, base-only field kept and reported |
| AC4 | R7, R8 | `PostProcessingVolumeGpu.*`: a Global volume's exposure darkens the frame; moving the camera through a Box's blend region bakes at most 15 LUTs a second and the last frame matches the exact resolved values; no volume, no bake after the first; the cave darkens a default scene inside only (`CaveOnADefaultSceneDarkensInsideOnly`); a second view resolves at its own camera with its own LUT and nothing rebakes (`EachViewResolvesAtItsOwnCamera`); a held-back bake is unsettled (`ThrottledBakeKeepsTheLutUnsettled`) |
| AC5 | R5, R9-R11, R12 | MCP `test_post_processing_volumes.py`: `create_entity`, link a preset (copy created), edit with undo, status `volumes`, `volume_passes` and `resolved` follow the game camera's Transform, the base-only and effect-off warnings and the cost in `next`; the Scene view camera and the game camera resolve apart, Weight now naming its camera; the volume Inspector's warnings and ticks, the profile Inspector's ticks and All/None (found by `find_ui_item`, clicked) |
| AC6 | R13 | `LuaPostProcessingVolume.*`: fields, `currentWeight`, `scene.resolvedPostProcessing` |
| AC7 | R14 | `CatalogSnapshot`, `ReflectParity` and RuntimeFields regenerated; an old fixture scene loads and re-saves unchanged (`test_reflection.py::test_golden_resave_*` over every `tools/fixtures` project); `AllComponents.scene` holds a volume (`ReflectFixtures.AllComponentsScene`, `ReflectLocators.AllComponentsScene`, its cooked decode `CookedScene.RoundTripAllComponentsFixture` and `RoundTripEveryComponent`) |
| AC8 | R16-R20 | `RenderTextureCameraGpu.*`: per mode, the count of `"camera rtt"` passes per frame; When Visible renders on the frame its monitor enters the frustum (the read-back shows the new image that frame) and not while it is outside; Interval renders every `updateInterval`; Via Scripting only after `render()` |
| AC9 | R21 | `RenderTextureCameraGpu.RenderShadowsOffDrawsNoShadow`: a caster's shadow shows in the target with it on and not with it off; no shadow pass for that camera |
| AC10 | R22 | MCP `test_render_stats.py`: `render_texture_cameras` rows and skip reasons; the `next` hint after 120 frames with no consumer |
| AC11 | R23, R15 | `LuaCamera` tests of the fields and `render()`; `StreamComponent.CameraUpdateModeRoundTrip` (field round trip, old scenes default Every Frame) |
| AC12 | R25-R29 | `MaterialChannelViewGpu.*`: per mode a golden (`material_view_<key>`), on glcore and Vulkan; Mipmaps blue near, red far; Validate Albedo red/blue/grey for three albedos; a shader without the hook draws slate |
| AC13 | R29 | `ModuleUsage`/player build check: the player library has no `MATERIAL_CHANNEL_VIEW` string; `tools/build.sh web` and `android` build |
| AC14 | R30, R31 | MCP `test_meshes.py`: each key accepted, a screenshot differs from Shaded, `next` names a stand-in shader; workspace keeps the mode by name |
| AC15 | R32-R35, R43 | `DecalGeometry`/`RuntimeDecals.*` (unit): terrain lattice with holes, mesh receivers, refused over skinned-only, InstancedMesh, transparent, sprite and voxel receivers refused (`ExcludedReceiversTakeNoDecal`), 1,024-vertex cap, the clip taken the frame after (`ClipIsTakenTheFrameAfter`); `RuntimeDecalsGpu.AReleasedModel*`: released model bytes read back, or the Read/Write error |
| AC16 | R36-R40 | `RuntimeDecals.*`: recycle oldest non-permanent, all-permanent refusal, overlap replacement, a dropped decal takes nothing (`ADroppedDecalTakesNothing`), lifetime removal and fade alpha written in place, tier cap, a decal or scene gone while its clip runs (`RemovedOrSceneGoneWhileTheClipRuns`) |
| AC17 | R41 | `RuntimeDecals.MovingReceiverDropsItsDecals`, `...TerrainEditDropsDecals`, `RuntimeDecalsTerrainWorld.ATileLeavingMemoryDropsItsDecals` |
| AC18 | R35, R49 | `RuntimeDecalsGpu.*`: a decal on terrain and on a wall is drawn; 256 decals of one material are one draw call |
| AC19 | R39, R44-R46 | MCP `test_decals.py`: `edit_decals` spawn by ray in Play, list, remove, clear (a spawn refused after it as `spawn_error`), error outside Play (`play_mode` only then); `get_render_stats.decals` and its `next`; Max Decals through `set_project_settings`; a scene loaded again in Play drops the old copy's decals |
| AC20 | R32, R39 | `LuaRuntimeDecals.*`: spawn, count, isAlive, remove, clear, nil on no receiver |
| AC21 | R49 | `[bench]` lines in `PostProcessingResolve.Bench` and `RuntimeDecals.Bench` recorded in Deviations |
| AC22 | R12, R45, D10 | `tool_budget.py --check`, `test_tool_conventions.py`, `test_tool_coverage.py`, `gen_tool_docs.py --check`; eval cases for the new tool text in `tools/mcp/eval/cases.py` |

## 8. Dependencies & conflicts

- Builds on S13 (post-processing), S101 (Fog Zones), S15 (`get_render_stats`), S56 (Device Tiers),
  V1 (the view variant), `decal-projector.md` (`DecalGeometry`).
- Merge hotspots: `RenderSystem.cpp`/`.h`, `ViewDrawMode.h` and `SceneDrawModes.cpp` (another spec
  of this batch appends Render Cost: both append, names are what is saved), `AssetType.h` (appended
  values), `DeviceOverride` (appended), `ComponentType`, `RuntimeFields.gen.inc` (regenerated),
  `ProfilerTools.cpp`, `tools/mcp/budget.json`, `docs/features.md`.

## 9. Risks & defaults

- **LUT bake cost on low-end CPUs during long blends**: the 15 Hz cap bounds it; the bake time is
  measured (AC21).
- **A forked Lit shader without the hook**: drawn slate and named, never shown with wrong colours.
- **Decals dropped by a moving receiver** may surprise: documented; a decal that should follow a
  moving object belongs on a Decal Projector child of it.
- **When Visible checks frustum, not occlusion**: a monitor behind a wall still renders; documented.
- **Interval cameras** whose interval exceeds the 120-draw shadow-map release recreate their maps
  on each render; accepted.

## Deviations (implementation)

- **Part B, R17 (b)**: the up-front pre-test checks a mesh's world bounds against the display
  cameras (the scene's, and the editor's Scene views); a Points or UI consumer has no bounds the
  pre-test can use cheaply, so one that is active and visible counts as inside. The stamp also
  covers a material's shader textures (`setShaderTexture`), which `samplesCameraTarget` does not
  look at. The scene's own camera (`getDisplayCamera`/`getFrameCamera`) is never skipped.
- **Part B, AC11**: the field round trip is `StreamComponent.CameraUpdateModeRoundTrip` (the codec
  lives in the editor), not a `CameraFramebuffer` test.
- **Part B, AC8 and R49**: the bookkeeping is timed inside `RenderSystem` (the Update Mode pass
  before the camera loop, pre-test included; `getRenderTextureCameraBookkeepingMs`) and printed by
  `RenderTextureCameraGpu.WhenVisibleBookkeepingBench`.
- **Part C, D8 (thresholds and the hook record)**: the Validate Albedo range and whether the
  material has a base colour texture (Mipmaps' "untextured") travel in the material block's
  `foliageTransmission`, which no channel reads (`includes/material_channel_view.glsl`
  `materialChannelUnpack`); an unlit variant's block has no room, so an unlit material uses the
  default range, counts as textured when it has UVs, and Validate Albedo draws it dark grey (no
  metallic to judge). "Records the shader as lacking it" is one test both sides make:
  `ShaderVariantCompiler::hasMaterialChannelHook` looks for mesh.frag's marker in the fragment
  sources; the compiler then defines `MATERIAL_CHANNEL_VIEW_STANDIN`, and
  `RenderSystem::getMaterialChannelStandIns` lists the scene's custom shaders without it, so R31's
  `next` is right before the first frame draws. The built-in Sprite and other built-in unlit meshes
  run mesh.frag and show their values; only library and custom shaders draw slate.
- **Part C, R30**: the Mipmaps and Validate Albedo legends are drawn in the Scene view's top-left
  corner, under the toolbar's Draw Mode combo (as the LOD Level legend is drawn in a corner).
- **Part C, AC13**: a player built with the runtime shader compiler embeds `engine/shaderlib`
  as text, so mesh.frag's hook and `includes/material_channel_view.glsl` are in it as
  `vertex_color_view.glsl` already is; no player builds or ships the variant. The C++ (the
  compiler's defines, main wrapping and hook test, `RenderSystem`'s view code) compiles only
  under `JE_VIEW_DRAW_MODES` (editor and the unit-test engine, `engine/CMakeLists.txt`), which is
  what is checked, by building `web` and `android`.
- **Part C, API**: `RenderSystem::isVertexColorViewPending` is `isViewVariantPending` (both view
  variants share one cache, `viewVariants`).
- **Part A, R3, R6 and AC2 (owner's decision after review)**: the pass and variant set is the
  scene's settings plus what the enabled volumes' profiles turn on by a ticked strength (R3), so a
  volume darkens a default scene; it is worked out from the volumes' ticked fields, which the
  frame's resolve gathers in the walk it makes anyway (`PostProcessingResolve::volumeFields`), and
  applied again (`applyPostProcessing`) only when they change. A scene with such volumes pays for
  those passes also while the camera is outside them (the guide, `volume_passes` and `next` say
  so); a scene without one pays nothing. A switch ticked on counts as a trigger (it is no blend:
  the effect is on, its strength blends from the neutral of R3's table to the profile's). Depth of
  field has no field that blurs nothing (every focus setting blurs the far plane, radius 0 still
  mixes a half-resolution copy), so its neutral is a strength of the resolve,
  `PostProcessingResolve::depthOfFieldAmount`, scaling the blur's reach in `fillDepthOfField` (1
  whenever the scene's settings run it: unchanged for existing scenes). VHS's wobble, tracking,
  interference and glitches move the UV every later tap reads, so they rest at 0 with its
  intensity. Palette Quantize stays scene-only (no neutral palette), as do `tonemap` (an exposure
  tick runs the plain exposure curve), FXAA and dither (no strength). A scripted `PixelFX.glitch`
  burst shows wherever a volume keeps Glitch's pass. The export collects the same set
  (`PostProcessingScene::passSettings` in `ShaderVariantCollector`, its depth of field and Cavity
  facts included). `PostProcessingVolumeGpu.EveryEffectAtItsNeutralDrawsTheSceneUnchanged` checks
  each effect's neutral frame against the frame without it.
- **Part A, R10**: Pixelate has a group of its own (pixelateSize is blendable); the base-only
  switches without an effect (FXAA, dither, render scale, MSAA, dynamic resolution) are listed under
  "Rendering" when a profile holds them.
- **Part A, R12, R13**: `scene.resolvedPostProcessing` returns the renderer's own resolve of its
  last frame (`RenderSystem::getPostProcessingResolve`, with its colour LUT's gating), the scene's
  settings when no volume has a profile. `get_post_processing_status` reports the Game view's:
  in Play the frame's (the scene's camera, whichever a script made it), at edit time the Game
  view's own resolve (`findPostProcessingResolve` of the game camera: its `drawView`, or the frame
  `keepPostProcessingResolve` kept when the Game view was drawn as the frame); `volumes` and their
  weights come from that same resolve (`PostProcessingResolve::weights`). Until the view has drawn
  the camera's present place (`resolved_at.drawn` false) it reports the resolve the next frame
  draws there.
- **Part A, R2 and R10 (undo of a hand-formatted file)**: an edit's undo writes the canonical form
  of the profile as it was read (as `FogProfileAssetCmd` does for `.fogprofile`): its values and
  unknown keys come back, a hand edit's formatting does not.
- **Part A, R8**: the throttle reads real time (the engine's clocks stand still at edit time and in
  a paused Play): a rebake at most every 1/15 s while the LUT inputs move, so the bake of the final
  values follows the last change within 67 ms plus a frame. `RenderSystem::setPostLutClock` gives
  tests their own clock (`PostProcessingVolumeGpu` steps it 1/60 s a frame). The editor keeps
  drawing while `RenderSystem::isPostLutSettled` is false (a bake of the frame or of a view drawn
  since the last update held back), so an idle editor never rests on a throttled grade. The
  renderer reads a new user LUT before it resolves, so the frame it arrives in is gated with it.
- **Part D, R32 (scene)**: the runtime has no "calling script" a Lua function can ask for its
  scene, so `options.scene` defaults to `Engine.scene` (the main scene), as `VisualEffect.spawn`'s
  does; `Decals.clear` and `Decals.count` take the same default.
- **Part D, R32 (material)**: a `.material` path must be on a mesh of the running scenes
  (`MeshSystem::findLinkedMaterial`, `Material.load`'s rule): a game's build carries only the
  materials its scenes use. Anything else is taken as a texture path on the projector's look.
- **Part D, R32, R33 (refusals)**: the spawn returns nil at once for what the gather knows (no
  receiver in the box, skinned only, a terrain footprint past the vertex cap, Max Decals permanent
  decals, bad values); a clip that covers no facing surface or more than 1,024 vertices is known
  only when the job comes back, so that decal is dropped then with the warning (`isAlive` false),
  having replaced and recycled nothing (R36, R37 run when a clip is accepted). The update takes a
  clip from the frame after its spawn, whenever its job ran, so one spawn a frame recycles once a
  frame (R44's count); until then the decal counts in `Decals.count` and the list (`pending`) but
  not in the pool's `used`. Without a job system the clip runs in the spawn and these return nil
  too. `RuntimeDecals::clipsInFlight` (tests) counts the clip jobs the job system still holds.
- **Part D, R35, D9 (the buffer)**: each material's mesh keeps a power-of-two capacity of vertices
  and 32-bit indices, the tail filled with copies of its first vertex and triangles of no area, so
  a decal coming or going rewrites the DYNAMIC buffers in place once per frame (the mesh rebuilt
  from its decals, not compacted); a mesh outgrowing its capacity is loaded again larger. A fade
  alone writes the fading decals' colours into the CPU vertex buffer at their own range; the upload
  is still the whole vertex and index buffers (`BufferRender::updateBuffer` writes a buffer from its
  start, as sokol's `sg_update_buffer` does), once a frame while one fades. A shader fade was not
  taken: it needs a per-vertex birth stream and a variant of every material a decal uses.
- **Part D, R36 (pool)**: the pool is per scene (each scene holds up to Max Decals). Low tiers get
  Max Decals 64 by default (R49's "Low tiers should cap Max Decals"); the key is `max_decals`, the
  Project Settings key `decals.max_decals`, `project.yaml`'s `maxDecals` and game.json's `maxDecals`
  (written only when not 256).
- **Part D, R41 (terrain edits)**: an edit's texel rectangle (heights or holes; paint and density
  move no surface) is turned into terrain-local x and z with a texel of margin and tested against
  each terrain decal's footprint; a Terrain World's rectangle is taken in its lattice's samples
  (holes in its hole texels). A Terrain World decal keeps the keys of the tiles that answered its
  exact samples (`TerrainWorldRuntime::query`'s tile); each update asks `resident` for each, and one
  gone drops the decal. The first decal on a lone Terrain keeps its height map's CPU pixels
  (`setReleaseDataAfterLoad(false)`), as `raycastTerrain` already does; the cost is in `materials.md`.
- **Part D, R44**: `get_render_stats` reads the decals of the scene it reports (the selected scene,
  the played one in Play); "recycled in each of the last 30 frames" counts MeshSystem updates.
- **Part D, R45**: `edit_decals` lives in its own module ("Runtime decals", `DecalTools.cpp`); its ray
  looks 10,000 units; `normal` defaults to up; a clear, removals and a spawn in one call run in that
  order, after every argument is checked. A spawn the pool or the surfaces refuse is known only once
  tried: after a clear or removals that ran, the call succeeds with `spawn_error`; alone, it fails.
  An error names `play_mode` only when no game runs (a scene the game does not run is the ref's).
- **Part B, R49 (the pre-test's scan)**: walking every mesh's materials each frame cost 0.28 ms for 4
  cameras over 5,000 meshes. The meshes sampling a target are kept between frames and scanned again
  only when a texture came to show a render target (`Texture::getFramebufferLinkRevision`: made,
  set or copied with one), the meshes are not as many, or the targets changed: 0.002 ms a frame.
- **Part C, R29 (a view that cannot be made)**: the material carries the packed view values only
  when the draw really uses the view variant (`ObjectRender::isViewDrawn`); a shaded stand-in drawn
  because the variant failed reads the material as it is (no transmission glow).
- **Part C, D8 (bindings)**: the material view samples the occlusion and emissive maps before the
  lighting does, so its GL texture-sampler pairs come in another order. A pair's place is internal
  to the shader (`SokolShader` binds textures and samplers by slot), so `sameLodFadeBindings`
  compares the pairs as a set; the LOD fade variant's check is the same rule.
- **Part D, R34 (released model bytes)**: a receiver whose cooked model's CPU bytes a player freed is
  read back (`ModelCpuData::ensure`); when the file cannot give them, the spawn logs an error naming
  the fix (Read/Write in the model's import settings) and skips that receiver. The read back is
  synchronous, on the main thread, once per file (the bytes are kept from then on).
- **Part D, R33, R49 (the gather)**: the main thread walks no triangle of a mesh receiver. It leaves
  out the submeshes whose bounds (`Submesh::localBounds`) miss the box, and hands the job each
  remaining submesh's position and index bytes with the mesh's world matrix: a model's bytes (an
  `ExternalBuffer` showing its parse, `hasShareSource`, not its own) are held through the parse's
  `shared_ptr`, which also keeps `ModelCpuData` from releasing them while the job reads; bytes a
  buffer owns (a mesh made by code), which the main thread may change or free, are copied, one
  memcpy a buffer. The job takes the box into the mesh's space, keeps the triangles whose three
  vertices do not all lie past one side of it, brings them to world space and clips them. Terrain
  is still sampled on the main thread (its footprint is capped at 1,024 cells).
- **Part D, D9 (the capacity's tail)**: the unused tail of a material's buffers is at most the live
  part (capacities double): copies of one vertex and zero-area triangles, which cost index fetches
  and primitive set-up but no fragments: for 256 decals of about 60 vertices, at most about 15,000
  vertices (720 KB with 48-byte vertices) and the same number of culled triangles a draw; a fade
  uploads that whole buffer each frame it moves (the buffer's size is in `RuntimeDecals.Bench`).
- **AC21 (measured on the rendering build box, 16 vCPU, release; run 15)**: `PostProcessingScene::resolve`
  of 16 volumes 0.0072 ms (budget 0.05); `RenderTextureCameraGpu.WhenVisibleBookkeeping` 0.0032 ms
  a frame, worst 0.0211 (budget 0.1); `RuntimeDecals.Bench`: a 1 m decal over a 10,000-triangle mesh
  and a terrain, gather 0.028 ms on the main thread (budget 0.5), clip and take 0.176 ms; over a
  200,978-triangle mesh shown as a model shows it (shared bytes), gather 0.013 ms, clip and take
  1.607 ms on a worker; the same mesh owning its bytes (copied), gather 0.387 ms, clip 1.676 ms;
  256 fading decals of one material, 0.015 ms a frame on the main thread (0.159 ms a frame that also
  removes one) and 98,304 + 12,288 bytes uploaded a frame while one fades (about 6.6 MB a second at
  60 Hz; no partial buffer update exists to send less).
- **D10 (the core listing)**: the default listing sat at its 99,000-character limit, so
  `apply_post_processing_preset`'s new `entity` and `unlink` carry no text of their own (the
  description says it), `create_entity`'s description lost a few words for its new type (its limit
  lowered to 2,182), and `list_post_processing_presets`' description lost its list of presets and
  result fields (descriptions hold no result field lists): core is 98,968.
- **Part D, R45 (no 3D physics)**: a game built without 3D physics has no collider raycast, so a
  ray finds Terrain only there.
