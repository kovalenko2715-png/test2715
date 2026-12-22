# Depth of field

## 1. Goal

A built-in depth of field a game can switch on: what lies away from a focus distance blurs, what
is at it stays sharp. It runs on all five backends and every export target, costs nothing when
off, and is driven from the Inspector, Lua and MCP. Issue #74: users wrote a custom gather pass
reading `u_depthTexture`, with no editor UI and a halo around sharp objects.

## 2. Scope

**In scope**
- One mode, the cheap one mobile and web can afford (Unity URP's "Gaussian" depth of field is the
  analogue): a blur of the scene at a quarter of its resolution, mixed in per pixel by how far the
  pixel lies from the focus.
- Far and near blur, the near blur behind a switch.
- Settings rows in `PostProcessingSettings`, an Inspector group, Lua properties, MCP keys, docs and
  tests.

**Out of scope (follow-ups)**
- A bokeh (scatter-as-gather disk) mode with highlight shapes, and a near blur that spreads past
  a near object's outline. Both need full-resolution gathers of 30 taps or more per pixel.
- Autofocus on a point or an entity, and physical camera units (aperture, focal length).
- Per-camera settings: like every post setting, it is the scene's, on its main camera.

**Anti-goals**
- A halo of a sharp object's colour on the blurred background around it.
- Any cost while off: no pass, draw, target, program or variant in exports.

## 3. Current state (read 2026-11-29, `main` at 3f86234104)

- The blur chain (`RenderSystem::renderBlurChain`, `bloom.frag`) makes a dual-filter blur of the
  uber pass's source from a quarter of its resolution; `UBER_BLUR` mixes it in by a constant.
- The scene depth (packed RGBA8) of the main camera exists when an effect asks for it: the SSR
  G-buffer, SSAO's pre-pass, or a depth pre-pass a reader asks for (`ensureSceneInputTarget`,
  `renderOpaqueDepth`), shared through `sharedSceneDepth`.
- No depth of field exists (`grep -ri "depth of field\|bokeh"` finds nothing in `engine` or
  `editor`). The other half of #74 (custom passes after the HTML UI) is fixed: Screen Space -
  Overlay documents composite after post-processing, and Overlay is the default.

## 4. Reference

Nothing is copied. The technique (a reduced-resolution blur weighted by each pixel's circle of
confusion, mixed in by the pixel's own) is the long-standing "Gaussian" depth of field of game
engines.

## 5. Requirements

### Functional
- **R1.** The blur of a pixel is `clamp((|d - focus| - range / 2) / falloff, 0, 1)`, `d` its
  view-space distance from the scene depth; nearer than the focus it is that times Near Blur (0 or
  1). The background (no depth written) is at the far plane.
- **R2.** The chain's prefilter weights each scene tap by its blur and keeps the weight in alpha
  (premultiplied); the down and up passes filter all four channels; a composite pass divides the
  weight out and alpha-blends the result over the scene target by the pixel's blur, before the
  custom passes and the uber pass. A sharp pixel adds nothing to the blur around it (no halo).
- **R3.** Radius as `blur_radius`: 0..4, each step a dual-filter level (doubling the reach).
- **R4.** The main camera of the base layer, as the other post settings; a camera without depth
  test gets no blur. Screen Space - Overlay documents and layer scenes are drawn after it, so they
  stay sharp; UI the camera draws is blurred with the scene.
- **R5.** The scene depth is the pass's shared one (SSR's G-buffer where it draws every visible
  opaque mesh as the colour pass does, SSAO's pre-pass, another reader's); otherwise a depth
  pre-pass of the opaque meshes of its own, which the scene inputs then share.

### Settings (`PostProcessingSettings` rows, optional with defaults, no version bump)

| Field | Snake key | Type | Default | Range | Inspector label |
| --- | --- | --- | --- | --- | --- |
| `depthOfFieldEnabled` | `depth_of_field_enabled` | Bool | false | | Depth of Field (group checkbox) |
| `depthOfFieldFocusDistance` | `depth_of_field_focus_distance` | Float | 10 | 0.1-1000 m | Focus Distance |
| `depthOfFieldFocusRange` | `depth_of_field_focus_range` | Float | 2 | 0-1000 m | Focus Range |
| `depthOfFieldFalloff` | `depth_of_field_falloff` | Float | 10 | 0.01-1000 m | Falloff |
| `depthOfFieldRadius` | `depth_of_field_radius` | Float | 2 | 0-4 | Radius |
| `depthOfFieldNearBlur` | `depth_of_field_near_blur` | Bool | true | | Near Blur |

### Platform & backends
- GL 4.1, GLES3/WebGL2, Metal, D3D11, Vulkan; no compute, float targets or integer textures (the
  chain's SRGB8A8 targets, the packed RGBA8 depth).
- Exports ship the bloom programs 'Pre,Coc' (prefilter) and 'Coc' (composite) and every mesh's depth
  program when a scene enables it, or a script may switch it (`depthOfFieldEnabled` joins the
  scriptable effect switches).

### Performance

| State | Cost |
| --- | --- |
| Off | Nothing. |
| On | The uber pass (its upscale variant at least); the chain: 1 + 2 x ceil(radius) passes from a quarter of the resolution (5 at radius 2, about 0.09 of a screen); one full-resolution composite pass (2 taps a pixel, a load and store of the scene target); a depth pre-pass of the opaque meshes when nothing else draws one, every mesh keeping a depth program while it is on. |

### Editor, agents, Lua
- Inspector > Post-processing > Blur > **Depth of Field**, beside Blur; undo through the
  existing `ScenePropertyCmd` path; the cost estimate counts its chain.
- MCP: the `post_processing.depth_of_field_*` keys of `set_scene_settings` / `get_scene_settings`
  (the field table); `get_post_processing_status` says `depth_of_field` and counts its passes. Guide: the
  fields line in `docs/mcp/guide/post-processing.md`.
- Lua: a `PostProcessingSettings` property per field.

## 6. Design decisions

- **D1. The blur chain, not a gather in the uber pass.** A full-resolution gather wide enough to
  read as out of focus costs tens of taps per pixel; the quarter-resolution chain costs about a
  tenth of a screen.
- **D2. Premultiplied by the blur (R2)**, not a plain blur mixed by the blur: that one spreads a
  sharp foreground's colour over the blurred background around it.
- **D3. A composite pass of its own, not the uber pass.** The uber pass's worst case is held to 8
  samplers and 24 vec4 (S13 R12, `UberBudget.SampleCounts`), its budget on mobile and web; the
  depth of field image and the depth would take two samplers and two vec4 more in every variant's
  block. Its own pass exists only while it is on. It blends into the scene target before the
  custom passes and the uber pass, so a blurred highlight still blooms and the custom passes read
  the blurred scene.

## 7. Acceptance criteria

1. `DepthOfFieldGpu.BlursAwayFromTheFocus`: far stripes lose at least half their contrast; a box
   at the focus keeps its edge.
2. `DepthOfFieldGpu.SharpObjectLeavesNoHaloOnTheBackground`: the background 4-12 px outside a
   sharp black box stays white, where the whole-screen blur darkens it (the control).
3. `DepthOfFieldGpu.NearBlurFollowsItsSwitch`.
4. `PostProcessingTiers.DepthOfFieldTier`: nothing while off; on, the uber pass with no bit of its
   own (no uber variant grows); the ranges clamp. `UberVariants.CompileForEveryBackend` compiles every bit on every backend.
5. MCP: the keys round-trip through `set_scene_settings`, the scene file and undo
   (`test_post_fx_settings.py`).
6. `ReflectParity.PostProcessingMatchesFrozen` with the rows added.

## 8. Dependencies

- Shares the blur chain's programs (`bloom.frag`) and the depth pre-pass scheduling with SSAO,
  contact shadows, Cavity and the atmosphere.

## 9. Risks & defaults

- The near blur stays inside a near object's outline (D1): documented.
- An 8-bit weight: where only a few blurred pixels surround a pixel, the division loses precision;
  the mix fades out under a weight of 1/64.

## Deviations (implementation)

- The first build mixed depth of field in the uber pass ('Dof' bit); it put the all-bits variant
  at 10 samplers and 26 vec4, over S13 R12's budget, so it became the composite pass (D3).
- Meshes keep a depth program while depth of field is on (`updateSceneInputPrograms`), as for a
  scene-depth reader: without one a mesh is left out of the pre-pass and reads as background.
