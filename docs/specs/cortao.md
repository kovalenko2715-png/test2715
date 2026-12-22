# Screen Space Ambient Occlusion with CORTAO

**Classic remains the default.** Choose **Scene Inspector → Screen Space Ambient Occlusion
(SSAO) → Method → CORTAO** to try disk-based occlusion. Both methods run per camera.
A separate geometry baker stores view-independent occlusion in vertex colors or an AO map.

[Artist workflow](../rendering/lighting.md#screen-space-ambient-occlusion) ·
[Baking](../baked-lighting.md#baked-ambient-occlusion) ·
[Agent workflow](../mcp/guide/lighting.md#screen-space-ambient-occlusion-ssao) ·
[Engine measurements](#measured-in-the-engine) ·
[Original study](#measured-outside-the-engine) · [Acceptance criteria](#7-acceptance-criteria)

## 1. Goal

Give an artist better contact shading on stairs, thin railings and angled faces, with one way
for both an artist and an agent to answer “What did this camera actually draw?” A project
that already uses AO keeps its look until its author chooses another method.

CORTAO stands for Circular Occluder Ray-Traced Ambient Occlusion. It turns nearby points
in the depth buffer into small disks. A lookup table tells which directions each disk
blocks. When two disks block the same direction it counts only once. The result estimates
how much ambient light reaches the surface. This works without hardware ray tracing.

## 2. Scope

- Keep the existing screen-space visibility texture. White means fully open.
- Low, Medium and High test 8, 12 and 16 nearby disks against the same 16 directions.
  Classic uses a 32-point rotated hemisphere and a box filter.
- Bent normals, temporal filtering, half resolution and a depth pyramid can each be
  switched on separately. Their targets are private to the view.
- Cavity, contact shadows, material AO, baked lighting, vertex painting, Title Art AO
  and Post-processing Volumes remain independent. Switching AO preserves the post stack.

### Pairing with baked AO

[Baked Ambient Occlusion](../baked-lighting.md#baked-ambient-occlusion) traces geometry.
It works with screen AO disabled, including when a caster is behind the camera. Use
vertex colors on a dense mesh. For a sparse mesh, **AO Texture** casts from each
covered texel of one UV set. The baker checks charts for overlap, pads their edges
and can assign the linear PNG in an undoable material edit. Preview before applying.
An export of existing vertex colors still interpolates between vertices.

For a fixed crease shaded by both effects, compare **Multiply** (the existing default)
with **Minimum**. For example, two visibility values of 0.6 give 0.36 with Multiply
and 0.6 with Minimum. This controls how the combined material visibility and screen
visibility interact. It cannot separate individual casters within a texture.

## 3. Runtime path

| Stage | Contract |
| --- | --- |
| [Scene settings](../../engine/core/SceneSettings.h) | Off by default. Classic, Radius 0.5, Intensity 1, Bias 0.025. Method changes preserve hidden controls. |
| [Device policy](../../engine/core/device/DeviceSettings.cpp) | Low disables both methods by default. The separate quality cap limits CORTAO to Low on the Low tier or Medium on the Medium tier. A cap cannot raise an authored setting. |
| [Camera pass](../../engine/core/subsystem/RenderSystem.cpp) | Start with white. Match SSR depth and normals to the camera, viewport and visible geometry, or share an opaque prepass with Cavity. Only the main world camera owns the view's AO history. |
| [CORTAO](../../engine/core/render/CortaoRenderer.cpp) | Prepare all required programs before drawing. Use the complete result or a fresh Classic fallback. Counters describe the last camera pass including incomplete attempts. |
| [Lit](../../engine/shaderlib/mesh.frag) | Apply visibility to indirect diffuse, reflections and baked bounce before adding direct lights and emission. Bent directions affect diffuse sky and pure probe irradiance. Mixed probe and folded-light coefficients keep their shading normal. |
| [SSR](../../engine/shaderlib/composite.frag) | Apply the same rule to the reflection replacement. The G-buffer includes vertex occlusion alongside the material map. Custom post shaders still receive grayscale RGB and alpha 1 through `u_ssaoTexture`. |

## 4. Reference and evidence

### What to reuse

[Daniel Isheden's CORTAO 1.0.3](https://github.com/theagentd/CORTAO/tree/420b168d88dd6f9276077ba62f3711cac9d7b46c)
is [MIT licensed](https://github.com/theagentd/CORTAO/blob/420b168d88dd6f9276077ba62f3711cac9d7b46c/LICENSE).
The [published comparisons](https://github.com/theagentd/CORTAO/blob/420b168d88dd6f9276077ba62f3711cac9d7b46c/README.md#benchmarks)
use GTAO, an RX 7900 XT at 4K and temporal filtering. Upstream supplies no temporal resolver.
No equivalent scene TAA path was found in Jasper. Those timings cannot price this port.

| Reference at `420b168` | Decision |
| --- | --- |
| [CORTAOMainPass.h](https://github.com/theagentd/CORTAO/blob/420b168d88dd6f9276077ba62f3711cac9d7b46c/src/shaders/CORTAOMainPass.h#L185-L339) | Adapt the projected spiral, disk sizing, slope correction, inward offset, tangent-space mask lookup and bit union. Retain the analytic ray test as a development comparison. Quantized table cells need their own exact test. |
| [Occluder tables](https://github.com/theagentd/CORTAO/tree/420b168d88dd6f9276077ba62f3711cac9d7b46c/tables/occluder) | Use only `24x24x16x16_R16_UINT.bin`, 18,432 bytes, SHA-256 `d1796d1b1596f3681745d109940ad5f3d1b74d12ec2c8e81e0b3a077747e23b5`. The generator assigns each ray its nearest cell even at very small radii. Preserve those bits. |
| [Parameters](https://github.com/theagentd/CORTAO/blob/420b168d88dd6f9276077ba62f3711cac9d7b46c/src/CORTAOParameters.h#L130-L179), [prepass](https://github.com/theagentd/CORTAO/blob/420b168d88dd6f9276077ba62f3711cac9d7b46c/src/shaders/CORTAOPrepass.h#L73-L116) | Take the projected pixel bias and screen cap. Use Jasper's projection and explicit sky check. Start at LOD 0. The reference packs normal bits into linear depth and selects a child when reducing mips. Averaging those words destroys them. |
| [Filter](https://github.com/theagentd/CORTAO/blob/420b168d88dd6f9276077ba62f3711cac9d7b46c/src/shaders/CORTAOFilterPass.h#L130-L235) | Reuse the idea of rejecting taps at surface breaks. Its sparse gathers, four outputs per invocation and assumed later temporal filtering do not fit the first port. |

[NOTICE.md](../../NOTICE.md) records the source files and transformations.
The [upstream MIT notice](../../engine/shaderlib/LICENSE.CORTAO.txt) accompanies the
shaders and every player or engine archive that links the table. To regenerate
[CortaoLut.h](../../engine/core/render/CortaoLut.h), use
`python3 -I tools/gen_cortao_lut.py --source <CORTAO checkout at 420b168>`.
The generator verifies the binary hash and license before converting the masks.

### Measured in the engine

**Verified on an RTX 3080 Ti with OpenGL on Linux.** In a scratch editor, capture the
Game view at native resolution in Play. Read linear visibility from Debug View before
lighting. Each row pools 2,048 matching pixel centres per view over two projections
(perspective and orthographic) and two sizes (1280×720 and 1920×1080). Use radius 0.5,
intensity 1, Classic bias 0.025 and SSR off. The corner uses the analytic solution in
AC4. For the other three scenes, trace 1,024 cosine-weighted rays per point against
the boxes, excluding the convex box the point lies on.

| Visibility RMSE, lower is better | Classic | Low | Medium | High | Medium at half resolution |
| --- | ---: | ---: | ---: | ---: | ---: |
| Floor and wall | .0826 | .0109 | .0129 | .0143 | .0132 |
| Thin rails | .0857 | .0296 | .0304 | .0307 | .0308 |
| Stairs | .1439 | .0597 | .0560 | .0554 | .0559 |
| Angled walls | .1240 | .0314 | .0318 | .0308 | .0318 |
| All four | .1121 | .0372 | .0362 | .0359 | .0363 |

Medium reduced the error in each of the 16 views. The open-plane control stayed white.
All 100 conditions repeated byte-for-byte in both Debug View and Lit. The quality
setting controls the number of disk samples. More samples can still increase the
error in a particular scene.

**Brightness matters.** In a second run at 640×360, adjust Medium's intensity separately
for each view until its mean Lit luma is within 0.00031 of Classic on a 0–1 scale.
Medium reduced visibility error in five of six views. On the perspective staircase
it increased from .1586 to .1603. For a half-pixel camera shift, Medium reduced the
change in reprojected Lit luma in five of six views. Perspective rails were the
exception (.00126 with Classic, .00182 with Medium). These comparisons use settled
images with temporal filtering off. Check consecutive frames when choosing a setting
for a moving shot.

**Consecutive frames.** Record the rails, angled walls and stairs with each projection
at 512×288, 60 fixed game ticks per second and intensity 1. Each of the 18 takes has
184 frames. Reproject visible points as the camera moves. The table gives the RMS
change in Lit luma on a 0–1 scale, weighting the six views equally.

| Camera movement | Classic | Medium | Medium with Temporal Filtering |
| --- | ---: | ---: | ---: |
| Stationary | 0 | 0 | 0 |
| Half a pixel per frame | .002234 | .002478 | .001571 |
| One pixel per frame | .001535 | .002159 | .000690 |
| Reverse at one pixel per frame | .001535 | .002159 | .000660 |

Temporal filtering reduced the pooled change by 30% and 55% relative to Classic on
the two forward moves. All three settings matched the settled frame at a camera
cut and in the regions exposed by removing an occluder with the camera still.
These results measure stability at the same intensity. They do not predict the
error against a ray reference or cover simultaneous camera and object motion.

**Open surfaces.** For scalar visibility, five fully open taps always resolve to white.
The [filter](../../engine/shaderlib/cortao_filter.frag) skips the surface checks in
that case. Bent normals still need the guide. On the perspective rails at 1280×720
with Medium, the sum of the two filter medians fell from 1.15 to 0.55 ms. In two
runs per implementation, the full-frame median fell from 2.85–2.86 to 2.25–2.26 ms.
This comparison used 120 valid frames after 90 warm-up frames per condition, reversing
the order on the second run. The GPU reported 210 MHz core and 405 MHz memory in
these captures. Measure again on the target device and scene.

**Frame cost.** On the same perspective rails, record 120 valid frames after 90
warm-up frames per condition. The pairs below give the first run and a second run
in reverse order. GPU time covers the whole frame. For CPU time, sum submissions
for AO and its depth or G-buffer input in each frame before taking the 95th
percentile. Memory counts the resources attributed to SSAO and CORTAO in the
editor. With SSR on, the shared G-buffer is charged to SSR.

| Method | GPU p95 at 720p (ms) | GPU p95 at 1080p (ms) | CPU p95 at 1080p (ms) | AO at 1080p (MiB) |
| --- | ---: | ---: | ---: | ---: |
| Off | 0.521 / 0.528 | 0.745 / 0.745 | 0 / 0 | 0 |
| Classic | 2.108 / 2.117 | 4.197 / 4.207 | 0.510 / 0.454 | 47.46 |
| Medium | 2.431 / 2.420 | 4.756 / 4.765 | 0.471 / 0.454 | 35.63 |
| Medium at half resolution | 1.568 / 1.571 | 2.782 / 2.767 | 0.502 / 0.478 | 33.16 |
| Classic with SSR | 2.360 / 2.353 | 4.737 / 4.768 | 0.479 / 0.464 | 31.64 |
| Medium with SSR | 2.631 / 2.623 | 5.022 / 5.053 | 0.447 / 0.451 | 11.90 |

Full-resolution Medium used less memory and more GPU time than Classic in these
views. Half resolution saved GPU time in both runs. Check thin rails and moving
silhouettes before using it. The card stayed at low clocks during this workload
(210–300 MHz core, median memory clock 405 MHz, driver 595.112.07). These times
describe this scene at those clocks. They do not predict performance on a phone,
in WebGL2 or under a heavier GPU load.

### Measured outside the engine

**Verified in isolated software tests.** A scratch C++ ray caster supplied matched depth, normals
and reference visibility to Chrome 156 WebGL2 on ANGLE/SwiftShader. Jasper's
[shadercompiler](../../engine/libs/shadercompiler/CMakeLists.txt) compiled the actual
`fullscreen.vert`, `ssao.frag` and `ssao_blur.frag` and experimental GLSL 450 passes.
The test bound their emitted ES 300 programs directly. This checks shader arithmetic in
isolation. It does not exercise sokol submission, editor state, a real game's shading or
hardware speed.

- Three arrangements of analytic boxes and spheres, each perspective and orthographic,
  512×288, 666,632 visible pixels total. Single layer of packed RGBA8 depth with near/far
  0.1/100, 8-bit octahedral normal coordinates, RGBA8 intermediate targets. Classic uses the
  GCC kernel sequence seeded with 1337 and its normal-texture path. All main comparisons use
  radius 0.5, intensity 1 and Classic bias 0.025. CORTAO also caps screen radius at 20% of
  height, which can shorten the search in the foreground.
- For each visible point, the reference counts unblocked cosine-weighted directions among
  1,024 deterministic rays up to 0.5 world units against the full geometry. Surfaces are
  convex, so the originating primitive is excluded. Score linear visibility in [0,1] before
  lighting, with sky excluded. Lower root mean square error (RMSE) is better.
- **Classic + edge** keeps the original estimator and uses the centered 5×5 surface filter.
  **C12** uses 12 samples, 16 rays, fixed per-pixel hash and a 3×3 surface filter.
  **Tiled** uses a repeating 4×4 pattern with the centered 5×5 filter. **Split** uses the
  tiled estimator and two five-tap passes. All are experiments.

| View | Classic | Classic + edge | C12 | Tiled | Split |
| --- | ---: | ---: | ---: | ---: | ---: |
| Stairs and spheres | .17003 | .16952 | .12625 | .12383 | .12387 |
| Thin rails | .23210 | .23279 | .14462 | .13914 | .13914 |
| Angled walls | .17434 | .17533 | .08657 | .08314 | .08312 |
| Orthographic stairs | .19498 | .19559 | .13596 | .13186 | .13185 |
| Orthographic rails | .19045 | .19701 | .11395 | .11092 | .11091 |
| Orthographic walls | .18183 | .18560 | .11395 | .11070 | .11070 |

The split prototype reduced still RMSE by 27–52% against default Classic in these views.
A separate art adjustment to Classic (radius 1.5, intensity 1.5) scored .12175 on stairs,
narrowly beating Split there, and .26433 on rails. A single stronger look did not transfer.
An empty plane remained fully open with Split. All 23 shader outputs of the stairs case
repeated byte-for-byte when the camera stayed still.

**Motion is the release risk.** Shift the orthographic camera along its right axis, compare
the same points after reprojection, exclude a 64-pixel border and reject changed primitive IDs
or depth differences above 0.0001. Values are RMS change of visibility, lower is steadier.

| Movement | Matched points | Classic | C12 | Tiled | Split |
| --- | ---: | ---: | ---: | ---: | ---: |
| Stairs, 1 pixel | 61,421 | .00712 | .03749 | .01662 | .01702 |
| Stairs, 3 pixels | 61,418 | .00694 | .05751 | .01674 | .01711 |
| Rails, 1 pixel | 60,190 | .00821 | .05951 | .02420 | .02444 |

A stable seed kept the idle camera steady. Movement still exposes a different pattern at
each point. Contrast explains part of the gap on stairs. Dividing one-pixel RMS change
by mean foreground darkness (1 minus mean visibility) gives .122 for Classic and .149 for
Split on stairs, .101 and .332 on rails. The rails remain the harder case even after that
adjustment. Test matched-brightness results, fractional movement and the finished Lit frame
before judging perceptual shimmer. These small synthetic views cannot predict a production win.

**Verified portability checks.** Eleven shader pairs including the two Classic controls
cross-compiled and reflected for GLSL 410, ES 300, SPIR-V, HLSL 5 and MSL 2.1 for macOS
and iOS, 66/66. Only the ES programs ran in the comparison. A separate table test read
9,216 cells on each of Mesa GL 4.1, Mesa ES 3.0 and WebGL2, with zero RGBA8 mask or
population-count mismatches. The negative control storing normalized masks in R16F on
ES changed 1,753 of 9,216 masks. Backend code generation gives no native device timings or
guarantee that every target driver accepts the output.

## 5. Requirements

The contracts below apply to the engine implementation.

### Rendering and platform

- **R1.** Keep `ssaoEnabled`, Classic key zero and `USE_SSAO` (mesh property `Sao`, bit 21).
  Choose a producer before opaque colour shading in
  [renderCameraPass](../../engine/core/subsystem/RenderSystem.cpp). Lit reads visibility from
  R. A custom post pass always receives `(V,V,V,1)`, even with bent normals enabled.
  Nonparticipating cameras bind white. Count actual draws separately from requested settings.
- **R2.** Resolve dimensions, viewport origin and GL flip consistently for AO, Lit,
  SSR and custom passes. Derive `ssaoViewport` from the colour pass after resolving
  render scale, fixed resolution, render-to-texture and letterboxing. At 0.85 scale
  the centre must still sample 0.5. Dividing by the unscaled width would give 0.425.
- **R3.** Require depth and normals for the same visible geometry, view and dimensions.
  Reuse [Cavity's matching logic](../../engine/core/subsystem/RenderSystem.cpp)
  even when no user shader requests scene depth. Use valid SSR attachments 0 (depth),
  1.rg and 3.gb (view-space `octDecode16`) when no visible G-buffer mismatch exists.
  Otherwise share one opaque depth prepass with the `Cvn` normal attachment. Decode its
  [world-space normals](../../engine/shaderlib/includes/depth_normals.glsl), transform
  by `mat3(view)` and check alpha validity. Rebuild missing normals from the nearer
  valid neighbour on each axis using [cavity.frag](../../engine/shaderlib/cavity.frag).
  Skip unusable occluders and emit white for invalid receivers. Measure a separate normal
  preparation draw if a per-tap fallback becomes expensive.
- **R4.** Share `Cvn` program readiness, prepass demand and release with Cavity through
  [updateCavity and releaseCavityTargets](../../engine/core/subsystem/RenderSystem.cpp).
  A method switch may change depth programs once. A quality switch must leave
  mesh programs alone. Never enable Cavity shading just to request normals. Coordinate
  allocation with the depth readers in [renderPostProcess](../../engine/core/subsystem/RenderSystem.cpp).
  A created framebuffer can contain a previous frame. Track which pass wrote it this frame.
- **R5.** Use fullscreen triangles through sokol on GL 4.1, GLES3/WebGL2, D3D11, Metal and
  Vulkan. Cover Windows, Linux, macOS, Android, iOS and HTML5. Use explicit `textureLod`,
  float-only parameter blocks and high-precision integer locals. No compute, storage image,
  gather, subgroup, push constant, FP16 or temporal history requirement.
- **R6.** On disable or tier suppression, perform no AO draw, allocation, upload, readback
  or per-object work. Retire held AO resources across primary and secondary views. Preserve
  depth or normals still in use elsewhere. Clear stale state on resize, context loss and
  camera replacement. Only switch to a complete, ready producer and filter. While pending,
  redraw using a compatible ready method or use white. On failure report Classic fallback
  if available, otherwise inactive. Never reuse visibility from a previous frame or silently change
  an authored value.

### Performance

- **R7.** At full internal resolution the scalar path uses one evaluation and two
  five-tap filters. The [targets](../../engine/core/render/CortaoRenderer.cpp) are
  unblended and depthless. Two R8 intermediates and one RGBA8 output total 11.87 MiB
  per 1920×1080 view. A scene shares a 36 KiB table across views. Each full-size RGBA8
  attachment, including prepass normals, costs another 7.91 MiB before alignment.
  Bent normals expand both R8 intermediates to RGBA8. Temporal filtering needs two
  colour histories and one packed depth history. Count geometry depth and Z separately.
  Asking for packed depth alone must never allocate Classic's raw and filtered outputs.
- **R8.** Proposed promotion gate at 1280×720 on a mid-tier mobile device and a WebGL2
  laptop, and at 1920×1080 on desktop. Compare against Classic on the same captured path
  with SSR on and off, fixed exposure, fixed scale and warmed shaders. Target no increase
  over Classic in full-frame p95 at a preset that cuts reference RMSE by at least 20% in
  the rails and angled scenes. Budget zero steady-state CPU allocations and at most
  0.1 ms additional CPU submission time per view at p95. Report absolute times and device
  details. A filter tap can fetch depth, normal and visibility separately. Measure
  the whole chain on each class of device before considering a default change.

### Artist workflow

For a staircase, compare the floor at each riser and the open space behind the handrail.
Set the reach with Radius, adjust darkness with Intensity, then pan the camera. Increase
Quality only if the moving image improves at an acceptable cost. Leave the scene on
Classic if its steadier result suits the shot better.

- **R9.** Keep the Scene Inspector section discoverable for a 3D scene, including when
  Lights is Off. Show `Screen Space Ambient Occlusion (SSAO)`, an Enabled checkbox and the
  rows below. Keep the existing reset controls. One drag or preset selection is one undo
  step through [ScenePropertyCmd](../../editor/command/type/ScenePropertyCmd.h).
  Switching methods preserves hidden values. Never change lights, a volume or a tier for
  the artist.

| Inspector row | Artist intent | Scene key and initial value |
| --- | --- | --- |
| Enabled | Pay for the effect only when wanted | `ssao_enabled = false` |
| Method | Classic preserves the current look. CORTAO targets angled contacts and thin geometry. | `ssao_method = classic` |
| Radius | Reach in world units. Larger values include more distant geometry. | `ssao_radius = 0.5` |
| Intensity | Strength of the contact shading | `ssao_intensity = 1` |
| Bias, Classic only | Move the rejection threshold to reduce self-shadowing | `ssao_bias = 0.025` |
| Quality, CORTAO only | Low / Medium / High use 8 / 12 / 16 geometry samples with 16 mask rays. | `ssao_quality = medium` |
| Combine | Multiply or take the darker of material and screen visibility | `ssao_combine = multiply` |
| Bent Normals | Use the mean direction of unblocked rays for diffuse environment light | `ssao_bent_normals = false` |
| Temporal Filtering | Reuse the previous frame where geometry agrees | `ssao_temporal = false` |
| Half Resolution | Reduce the estimator cost and resolve to full size | `ssao_half_resolution = false` |
| Depth Pyramid | Pick a coarser depth sample for distant taps | `ssao_depth_pyramid = false` |
| In Use | Show view, method, resolution and measured activity, or a specific reason | Read-only, from the last matching frame |

- **R10.** Give the artist a momentary **Hold to Compare** that bypasses screen AO in
  that view using neutral white for every consumer. Release, lost focus or a view change
  restores it. Label this a look comparison since it need not save GPU time. **Inspect AO**
  opens the matching raw or resolved pass in the existing Frame Debugger. Neither action
  dirties the scene or records undo. Keep `ssao_debug` compatible. It shows the filtered
  texture on receiving Lit surfaces and is unsaved, though the existing property command
  can dirty the scene. The [Material draw mode](../../editor/render/SceneDrawModes.cpp)
  shows material AO. SSR's Occlusion preview combines occlusion sources.
- **R11.** Explain [Low tier suppression](../../engine/core/device/DeviceSettings.cpp)
  inline, for example “Game · Off on Low · Check Game → Device”. Differentiate an
  unavailable frame from a valid white mask. Only claim “No Lit receiver” if counted.
  If active Cavity valleys also darken a crease, suggest comparing with that effect off.
  Render no advice for unrelated inactive effects.

### Agent workflow and data

- **R12.** Extend the existing scene settings, Lua and CLI. Keep AO at scene scope. Use
  [Catalog.h](../../editor/Catalog.h) for get/default/set, enum options in
  `editor/mcp/McpValues.cpp` and [SceneTools.cpp](../../editor/mcp/tools/SceneTools.cpp)
  for validation and readback. Expose options and applicability through `detail`. Validate
  the whole AO edit before one `MultiPropertyCmd`. Reject bad enum names and nonfinite
  parameters with the offending key and valid choices. Require positive CORTAO radius and
  intensity. Preserve existing Classic values outside slider ranges.
- **R13.** Add `ssao` to [get_render_stats](../../editor/mcp/tools/ProfilerTools.cpp)
  using the view-tag lookup used by LOD. Feed the Inspector from that same snapshot.
  Include frame, camera, requested method, effective method, sample count, actual draws,
  dimensions, normal source, raw and final pass labels, and a reason when suppressed,
  pending or using a fallback. Once the view changes, invalidate its old data. Distinguish
  a ready buffer from an actual Lit draw consuming it. No new MCP tool.
- **R14.** Bind `scene.ssaoMethod = SSAOMethod.CORTAO` and
  `scene.ssaoQuality = SSAOQuality.MEDIUM` beside
  [scene.ssaoEnabled](../../engine/core/script/binding/CoreClassesLua.cpp).
  Preserve the existing properties. Register enums, Lua conversions and API metadata.
  CLI `call` shares the registry. Use a single live editor session or `batch` for a trial.
- **R15.** Add optional `ssaoMethod` and `ssaoQuality` with explicit missing-field resets
  to Classic and Medium on load, including Play restore. Keep the four existing saved
  keys unchanged in [Stream.cpp](../../editor/Stream.cpp). Keep Debug View in the temporary
  Play snapshot only. Register enum keys in `editor/StreamSchema.cpp` and preserve unknown
  values without a YAML version bump.
  The [cooked settings](../../engine/core/serialization/SceneSettingsCodec.cpp)
  are positional. Append bounded enums after the last tail with an `atEnd()` guard on read.
  Never insert between Bias and SSR. The [cooked layout](../../engine/core/serialization/CookedScene.h)
  uses format and content minor 1.16 for this tail. Leave the prefab GUID floor at 1.15.
  Check player metadata and both export modes.

## 6. Design decisions

### Disk estimator and filter

1. Reconstruct view position using the logical inverse projection, `2 × depth − 1` and
   [depth_util.glsl](../../engine/shaderlib/includes/depth_util.glsl). Reject UV outside
   [0,1), background depth ≥1 and invalid homogeneous divides explicitly. Use the direction
   to the camera for perspective and +Z for orthographic. Signed or zero orthographic view
   depth can be valid. Do not copy the sign-based upstream sky inference. Clamp radius for
   both projections and offset the receiver along its normal by the projected half-pixel
   diagonal. Preserve `ssao_bias` exclusively for Classic.
2. Spiral over the projected neighbourhood. For sample `i` of `S`, the ring boundaries
   are `u = (i/S)^1.75` and `v = ((i+1)/S)^1.75`. Dither between them. Reject samples
   behind the receiving plane, at zero separation or beyond the effective world radius
   `R`. Scale the apparent disk radius by
   `R × sqrt(v²−u²) / (distance × sqrt(max(dot(sampleNormal, viewDirection), 0.25)))`.
   Use the reference inward offset with backface threshold 0.5 and boost 0. Guard the
   tangent basis and sphere-map south pole.
3. For each disk, look up the mask using its tangent-space direction and apparent radius.
   Use [createTexture3D](../../engine/renders/sokol/SokolTexture.cpp), linear RGBA8,
   nearest sampling and clamp. Store low and high bytes in R and G, round after multiplying
   by 255, then combine with shifts. OR all masks to count each blocked direction once.
   Use explicit integer population count by shifts and masks on ES 300. Apply the existing
   intensity exponent to saturated `1 − popcount(mask) / 16`. Track the 36 KiB texture
   explicitly in VRAM accounting.
4. Start with the tiled experiment. For local pixel `(x,y)` modulo 4, use `k = x + 4y`.
   The sample rotation (turns), radial dither and ray rotation (turns) use the fractional
   parts of `(7k + 0.5)/16`, `(5k + 0.5)/16` and `(3k + 0.5)/16`. Alternate spiral
   handedness by checkerboard parity in perspective. Filter horizontally then vertically
   with weights `[0.5, 1, 1, 1, 0.5]`. Multiply each by
   `exp2(−2 × e² − 16 × max(0, 1 − dot(n0,n1)))`, where `e` is the larger absolute
   distance to either tangent plane in local pixel widths. Renormalize valid taps.
   Test thin gaps, corners and visible repeating patterns. Keep the one-pass filter
   as a benchmark, since a second pass costs bandwidth on tile GPUs.

### How an agent tries it

Read `get_scene_settings` with explicit names to include defaults.

~~~json
{"names":["ssao_enabled","ssao_method","ssao_quality","ssao_radius","ssao_intensity","ssao_combine"],"detail":true}
~~~

Keep radius and intensity when switching an existing scene. One `set_scene_settings` call
for a trial would take the following arguments.

~~~json
{"settings":{"ssao_enabled":true,"ssao_method":"cortao","ssao_quality":"medium"}}
~~~

After drawing the Game view, inspect `get_render_stats {"view":"game"}`. For example,
the following fields describe a view where the selected tier suppresses AO.

~~~json
{
  "ssao": {
    "frame": 217, "camera": 42, "requested": "cortao", "requested_quality": "medium",
    "effective": "off", "reason": "tier_disabled", "draws": 0,
    "next": "Check get_device_info for the active tier and simulation."
  }
}
~~~

**Verification with existing tools.** Bring the intended view forward with `screenshot`.
Check `get_gpu_passes` for that view. Capture the matching pass, for example
`capture_pass_output {"view":"game","pass":"ssao blur","mode":"visibility"}` for Classic.
Use the reported `ssao.raw_pass` and `ssao.final_pass` for CORTAO. Temporal filtering
changes the final pass.
A preview samples a subsequent draw and can be downscaled. Use full-resolution readback
for pixel scoring. Compare the shaded view too. If the goal was a trial, use the returned
`undo.id` as `expect_top_id` on `undo` with the same scene. If the next step changed,
stop and inspect history. Device simulation applies in Play. Capture and restore the
previous `get_device_info.simulation` when testing multiple tiers. Never silently change
a project's tier policy to force a successful screenshot.

## 7. Acceptance criteria

| ID | Requirements | Check before shipping |
| --- | --- | --- |
| AC1 | R1, R3, R6 | Extend `SSRCompositeGpu.ScreenOcclusionWeighsTheSwap` and terrain-hole coverage. Same visibility for Lit, custom RGB post input and SSR. No change to direct-only light, emission, UI or unrelated cameras. Compare Classic goldens byte-for-byte. |
| AC2 | R2–R6 | Extend `CavityGpu.ScaledAndFixedResolutionsApplyAlongTheWholeEdge` with asymmetric geometry, 0.5 and 0.85 scale, odd sizes, nonzero origins, off-centre and orthographic cameras, RTT and MSAA. Toggle SSR and Cavity, including a mismatching depth fork. One matching prepass, valid normals, no inverted Y or stale frames. |
| AC3 | R4–R8 | Extend `CavityGpu.DisabledCostsNothing` and `PrepassGainsTheNormalsAttachmentOnlyWithCavity` with separate Classic and CORTAO cases. Verify no AO work when off, no duplicate classic allocations, correct cleanup on tier switches, failed shader creation and view destruction. Round-trip all 9,216 masks on hardware. |
| AC4 | R7–R8 | Repeat the table and motion checks in engine using linear readback. Include foreground rails, grazing walls, terrain, foliage, silhouettes, zoom, camera cuts and slow pans. At a floor/wall corner, compare against `1 − (acos(t) − t sqrt(1−t²))/π` for `t = clamp(distance/R,0,1)` away from boundaries. Require unchanged static images, no visible repeating pattern and matched-brightness Lit motion no worse than Classic before promoting a default. |
| AC5 | R7–R8 | Record at least 120 valid frames after warm-up per condition. Use `capture_profile {"frames":120,"gpu":true}`, `get_gpu_passes` with the returned `capture_id` and `get_vram_report {"group_by":"owner"}`. Include added input cost. Preserve unavailable timings as unknown. Metal encoder spans overlap. Check GL/Vulkan goldens, actual GLES/WebGL2, D3D11 and Metal devices, web and Android builds, and prebuilt and Compile smoke exports. |
| AC6 | R9–R14 | In a scratch editor, compare Scene and Game and capture both. Test drag undo, reset, bypass cancellation, Low and a visible fallback. Extend `tools/mcp/tests/test_scene.py`, `test_profiler.py` and `test_device.py` for atomic rejection, active view, pass inspection, tier explanation and guarded undo. Test Lua in Play and a stripped export. |
| AC7 | R14–R15 | Extend `CookedSceneTest.cpp`, `DeviceTierVariantsTest.cpp` and closed-scene shader key tests. Load pre-change and new records, restore Play, round-trip both methods, switch via Lua and C++ with runtime compilation disabled, check credits and unchanged old scenes. |

## 8. Dependencies and compatibility

[Variant keys](../../engine/core/render/SSAOVariants.h) keep zero for both Classic
programs. The estimator has three qualities with independent depth pyramid and bent
normal bits. The auxiliary family selects the filter, depth reduction, temporal
resolve, publication or depth history. The Lit receiver retains the existing Sao bit.
[Collection](../../editor/shader/ShaderVariantCollector.cpp) accounts for closed scenes,
prefabs, script switches, lower tiers, the fallback and both prepass forms. Rebuild
cached shader lists and players with the updated format.

The scene YAML keys are optional. Older scenes keep Classic and Multiply, with all four
advanced switches off. The cooked settings tail is new in 1.16. Older data ends before
the tail and loads the defaults. The prefab GUID compatibility floor stays at 1.15.

## 9. Deviations and default decision

The original study recommended postponing advanced options until after a scalar
prototype. The engine includes them as independent opt-ins. The motion and hardware
thresholds in R8 and AC4 govern promotion to a default. Keep Classic as the compatibility
path. Screen-space methods still miss occluders outside the image or behind nearer
surfaces.

- **Sampling and history.** An orthographic pan translates the four-pixel sampling tile
  with the world in whole texels. The sampling pattern stays fixed while the
  camera is still, including with temporal filtering enabled. The
  [resolver](../../engine/shaderlib/cortao_temporal.frag) reprojects the current surface,
  checks each of four history taps against saved depth and clamps accepted values
  to a 3×3 neighborhood. A stationary camera uses the current image directly and
  refreshes history for the next move. Surfaces jumping more than one eighth of
  the screen width or height ignore their history. Camera cuts, changes of projection, resolution, settings
  that affect estimation, or a gap in history reset the accumulation. There are no
  per-object motion vectors. Similar-depth moving surfaces can leave trails.
- **Directions.** Bent directions use GBA of the internal RGBA8 output. Fully blocked
  and fully open pixels use their surface normal. Sampling from custom post processing
  requests a separate scalar publication when directions occupy those channels.
- **Resolution.** Half resolution rounds each dimension up. The horizontal and vertical
  surface filters restore one axis each. Thin features can miss every receiver at half
  resolution. The optional pyramid keeps the nearest valid depth and its full-resolution
  texel address at 2×, 4× and 8×, so normals stay paired with the winning depth.
- **Backend.** Native bit counting on desktop GL, Metal, D3D11 and Vulkan replaces
  the equivalent low-16-bit arithmetic on GLES3 and WebGL2. The table and estimator
  are shared. Extra passes and bandwidth can cost more than they save on a given device.
