# Lighting, ambient occlusion, shadows, transparency and hair

For contact shading that follows a moving object, see [Screen Space Ambient Occlusion](#screen-space-ambient-occlusion).
For contacts that should stay visible from every camera, see [Baked Ambient Occlusion](../baked-lighting.md#baked-ambient-occlusion).

The forward renderer's five features from [Lighting after The Forge](../specs/S57-forge-lighting.md)
are opt-in or follow the device tier. Each costs nothing while off.

| Feature | Where | Turned on by | What it costs when on |
|---|---|---|---|
| Light Mode Tiled | Project Settings > Graphics > Light Mode | Automatic: the Medium tier and above, when the scene has a point or spot light | a CPU job a camera pass, one RGBA32F data texture (48 KB at 16x9, 112 KB at 32x18), 4-6 texel fetches per light per pixel |
| Capsule shadows | Scene settings > Capsule Shadows; the Capsule Shadow Caster component | the scene setting, with a caster and a shadowed directional light | up to 32 capsule tests per lit pixel (culled per object), no pass |
| Contact shadows | Light > Shadows > Contact Shadows | a directional or spot light with Shadows on; off on the Low tier | the depth pre-pass (turned on), a fullscreen R8 pass of 8-16 depth reads a pixel, full resolution on High, half on Medium |
| Order Independent transparency | Camera > Transparency Mode | Order Independent on a camera | one extra pass into RGBA16F + R16F targets sharing the camera's depth, a fullscreen resolve |
| Hair shading model | Material > Shading Model > Hair | the material | a few ALU per light over the Standard model (the `PBR_HAIR` variant) |

## Light Mode: Per Object and Tiled

- **Per Object** (today's forward path): each lit object takes its `Max Lights Per Object` (4, 8
  or 16) most important lights, and folds the rest into its spherical-harmonics ambient. A large
  mesh (terrain, a level block) spends its slots on lights far from most of its pixels.
- **Tiled** (Forward+): the camera's view is cut into a grid of screen tiles (16x9, 32x18 on
  High and Ultra). A job projects every point and spot light's range sphere to the screen and lists
  it in the tiles it covers, up to 32 lights a tile and 256 a view (past that the nearest to the
  camera win). Directional lights and lights of unlimited range are in every tile. Each pixel
  lights itself with its tile's lights, so a light never pops as objects pick other lights.
- **Automatic** (default) is Tiled on the Medium tier and above and Per Object on Low. The tier is
  the platform's until the device tiers (S56) resolve the device's: desktop High, web Medium,
  Android and iOS Low.
- A scene whose lights are all directional keeps Per Object (no texture, no job): the tiles would
  hold the same lights.
- A scene with no more lights reaching an object than its cap lights it identically in both modes:
  the tiles add the same lights in the same (scene) order.
- The vertex lights of a Mixed material stay per object. A light's Culling Mask still leaves out
  the layers it excludes.
- Kept per object: a painted terrain (its variant is at the 16-texture limit), forks written
  before the per-object lights block, and passes drawing meshes outside a camera.

### For shader authors

`includes/lights.glsl` keeps its contract: `pixelLightCount()` and `getLight(i, ...)` read the
tile's lights in a Tiled variant (`USE_TILED_LIGHTS`), and `LIGHT_CAPACITY` (the loop bound) is
the tile's cap, 32. A library shader written against those functions needs no change. The tiles
start on even pixels, so a 2x2 quad never straddles two tiles and the loop's trip count is uniform
per quad (the derivatives `lightShadow` takes stay defined).

A shader near GLES3 and WebGL2's 224 fragment uniform vectors can `#define LIGHTS_FS_RECORDS` with
`LIGHTS_FS` (Per Object only; `library:water` and the built-in Lit's painted Terrain do): the block then holds two floats a pixel light
instead of four vectors, and the lights' data comes from the frame's `u_lightRecords` (four texel
fetches a light, one upload a frame while such a mesh is loaded, and only when a record changed). The
form also reads the frame's capsules and 2D lights from that texture (no 67- and 50-vector blocks), in
the Tiled form too. The engine gives it to any lit variant whose blocks would be over GLES3's 224
fragment vectors or 8 blocks. It draws the same lights the same.

## Capsule shadows

A **Capsule Shadow Caster** holds up to 8 capsules on a character's bones (Bone, Radius, Length,
Offset, Direction; sizes follow the bone's scale, as a Unity collider's). **Fit To Skeleton** finds
the humanoid bones of the GameObject and its children (the same auto-detection as the pose tools)
and fits The Forge's eight capsules: the head (neck to the head's end), the spine (hips to the
upper chest), and each leg's upper leg, lower leg and foot, their radii shares of the body's height.

With Scene settings > Capsule Shadows on, every lit receiver evaluates the main directional
light's soft occlusion by the capsules of the 4 casters nearest the camera: the closest approach of
the ray towards the light to each capsule, smoothstepped over a penumbra that widens by
**Softness** per metre along the ray. **Intensity** fades it. The light must have Shadows on.

**Cast Shadows: Capsules Only** takes the caster's meshes (its GameObject and children) out of
the shadow maps: the capsules are their whole shadow, so a moving character keeps the static
shadow cache (S10) valid and costs no shadow pass. **On** keeps the meshes' own Cast Shadows.

The Scene view draws a selected caster's capsules, with handles on their ends and sides to drag
their length and radius (undoable).

## Screen Space Ambient Occlusion

Ambient occlusion (AO) estimates how much of the surroundings a surface can see. On Lit
surfaces it darkens indirect light and reflections, leaving direct lights and emission
alone. Both real-time methods use the main camera's visible depth. Geometry behind the
camera or hidden by another object can disappear from the result.

1. In a 3D scene, clear the selection. Open **Screen Space Ambient Occlusion (SSAO)** in
   the Inspector and check **Enabled** (off by default). This setting is independent of
   the post-processing stack.
2. Frame a contact, such as a railing meeting a stair. **Classic**, the default **Method**,
   tests 32 points around each pixel. Raise **Bias** (0.025 by default) if flat surfaces
   shade themselves. Try **CORTAO** for thin or angled contacts. Set **Quality** to
   Low, Medium (default) or High for 8, 12 or 16 surface samples per pixel.
3. Set **Radius** to the reach in world units (default 0.5). Increase **Intensity**
   (default 1) to darken partially covered areas. CORTAO needs positive values for both.
4. Choose the Scene or Game view under **In Use** when both are visible. Press **Hold to
   Compare** to see that view without screen AO. Release to restore it. Pan slowly across
   the railing and check the edges for shimmer. Comparison leaves baked AO visible.

**CORTAO** stands for Circular Occluder Ray-Traced Ambient Occlusion. It treats nearby
depth samples as small disks and counts how many of 16 directions they block, counting
each direction once even when disks overlap. An edge-aware filter smooths the estimate.
This works without hardware ray tracing.

### CORTAO advanced settings

Start with all four off. Change one at a time and check the result in motion.

| Advanced | When to try it | What to check |
|---|---|---|
| Bent Normals | Light comes mainly from one side, such as the sky above a ledge. | Diffuse sky and probe lighting favour open directions. Reflections and probes mixed with direct lights keep the surface normal. |
| Temporal Filtering | Fine detail shimmers during camera movement. | A stationary camera uses the current image. Check moving edges for trails during a pan. |
| Half Resolution | The screen AO pass costs too much. | Sampling at half width and height can lose thin contacts even after reconstruction to full size. |
| Depth Pyramid | A large radius reaches across many pixels. | Coarser depth levels add passes. Check narrow gaps and measure the cost in the Profiler. |

### Combining and checking AO

Built-in Lit multiplies the occlusion map, vertex masks and any terrain or voxel occlusion.
**Combine** controls how screen AO joins that result. With material visibility 0.6 and
screen visibility 0.8, **Multiply** (default) gives 0.48. **Minimum** keeps the darker
value, 0.6. Use it when both sources capture the same crease.
If the crease stays too dark, check the material for duplicate masks and compare with
the **Cavity** post-processing effect off.

CORTAO also darkens environment reflections on clearcoat and sheen. Direct highlights
on these layers keep their brightness. Classic keeps its original response.

- **In Use** reports what the selected view drew, including its quality, samples, size and draw
  count, or explains why AO is inactive. Hover for the camera, frame, source of normals and
  number of Lit submeshes submitted with AO. A batch counts each submission it contains.
  Rejected draws count as zero. If Game differs from Scene, check the simulated
  [Device Tier](../device-tiers.md#game-view-device-simulation). Low disables both
  methods by default and Medium caps CORTAO at 12 samples.
- **Inspect AO** opens the Frame Debugger at **Resolved AO**. Switch to **Raw AO** to
  see the input to the filter. **Visibility** displays the red channel in grayscale, white for fully open and
  black for fully occluded. **Inspect AO** and **Hold to Compare** leave the scene
  and undo history unchanged. Use the Profiler for timing.
- **Debug View** shows filtered screen AO on its Lit receivers. It records an undo step
  and resets on reload. Turn it off to return to normal shading. For the material's map and
  vertex mask alone, choose **Material > Ambient Occlusion** in the Scene view.

Custom post-processing passes can read the same screen visibility in each RGB channel
of `u_ssaoTexture`. A fork of Lit keeps the AO calculation in its own shader.

## Contact shadows

A directional or spot light with Shadows on can add **Contact Shadows** (Light > Shadows): after
the depth pre-pass (which they turn on), a fullscreen pass marches from each pixel towards the
light through the depth, as Bend Studio's screen-space shadows do (ported from Sony's
`bend_sss_gpu.h`, Apache-2.0, in `engine/shaderlib/contact_shadows.frag`). Its R8 mask multiplies
the light's shadow term in the opaque pass. One light a frame takes them: the main directional
light when it asks, else the first spot light asking.

- **Length**: metres the march reaches towards the light (0.15).
- **Thickness**: metres a surface is taken to be thick, what it hides behind it (0.05).
- **Sample Count**: 8 to 16 depth samples a pixel, jittered with blue noise (12).
- Full resolution on High and Ultra, half on Medium, off on Low. The main camera only (other cameras
  and reflections take none).

## Order Independent transparency

A camera's **Transparency Mode**: **Sorted** (back to front, one renderer at a time) or **Order
Independent**: its alpha-blended materials go through weighted blended OIT (McGuire and Bavoil,
JCGT 2013), so layered glass, foliage cards and hair look the same whatever their order.

- The accumulation pass draws them into an RGBA16F target (colour times alpha times weight, the
  revealage in its alpha) and an R16F one (the weight), both with one blend state (RGB ONE, ONE;
  alpha ZERO, ONE_MINUS_SRC_ALPHA: GL and GLES3 have no per-target blending), the opaque depth
  loaded and not written. A fullscreen resolve lays their weighted average over the scene.
- **OIT Weight Scale** multiplies the view distances McGuire's depth weight takes: lower it for
  large scenes, raise it for small ones.
- Only straight alpha blending: Additive, Multiply and Premultiplied stay sorted, as do transmissive
  materials, materials with an extra pass, terrains and forks. The built-in Lit and the library
  shaders get the variant (`USE_OIT`: the compiler wraps their `main` and accumulates their
  `g_finalColor`, `includes/oit.glsl`).
- A device without renderable and blendable half-float targets (`sg_query_pixelformat`; with MSAA,
  multisampled ones too) draws the camera Sorted and warns once.

## Hair shading model

**Shading Model: Hair** (the Lit material) lights strands with Kajiya and Kay's model and two
highlights along tangents shifted towards the normal (Scheuermann 2004, as The Forge's UT06): the
**Primary** highlight (its colour, Shift and Width) and the **Secondary** one (tinted by the
albedo). The strands run along the mesh's tangent turned by **Strand Rotation**, or along a **Flow
Map**'s direction (RG in tangent space). Use it with alpha clip, or alpha blending and an Order
Independent camera, for hair cards.

## Area Lights and IES Profiles (S99)

**Type: Area** (GameObject > Light > Area Light) is a **Rectangle** (Width x Height) or a **Disc**
(Radius) in metres, emitting from its front along the light's Direction; the transform's scale does
not size it. Its Intensity is the face's luminance (**Nits** in physical units), so its far-field
brightness is Intensity x area, as a point light's. The Scene view draws the shape and its normal;
with the Move tool, the white crosses on its edges resize it (one undo step a drag).

- The built-in Lit shades it per pixel, per object and from screen tiles, in its `USE_AREA_LIGHTS`
  variants (a scene without an Area Light compiles none). The diffuse is the shape's vector form
  factor clipped by the horizon (a Disc is an octagon of its area, sixteen sides for High's specular). The specular is the most
  representative point with Karis's energy normalisation on Standard and lower, and the GGX LTC
  (Heitz et al. 2016, the tables of `engine/core/render/LtcLut.h`) on High.
- **Shadows** on: one perspective map of 120 degrees along its axis in the shadow atlas, PCSS sized
  by its half extent where the tier has PCSS; a receiver outside the map is lit unshadowed.
- Library shaders, vertex lights and an older fork draw it as a spot of its front hemisphere.

An **IES Profile** (`.ies`, IESNA LM-63-1995 or -2002, `TILT=NONE`, Type C) on a Spot or Point Light
shapes it, turned with the light: vertical angle 0 along its Direction, horizontal angle 0 along its
right. The profile is resampled to 128 x 33 by its symmetry, normalised to a peak of 1 (Intensity
stays the peak), and the scene's profiles share one texture with the LTC tables (`USE_IES`
variants). Selecting the file shows its polar plot, peak candela and lumens. A tilted profile is
refused where it is set.

## Environment Lighting and the HDRI sun (S99)

**Environment Lighting > Source** (the scene's Inspector) is where lit surfaces take their ambient
light from:

- **Color** (the default; scenes saved before it load with it): the **Ambient Color** times
  **Intensity**, which the built-in Lit swaps for the sky's image (image-based lighting) where the
  scene has a sky with an image. Shaders without image-based lighting and particles always take the
  colour.
- **Gradient**: **Sky Color**, **Equator Color** and **Ground Color** (used as they are, as in Unity,
  whose Intensity Multiplier is the Skybox source's; Unity's defaults) by the way a
  surface faces. The gradient is an environment brightening linearly from the horizon to the sky
  above and to the ground below, projected to the L1 spherical harmonics every object already carries
  (`render/AmbientGradient.h`): `E(n) / pi = equator / 2 + (sky + ground) / 4 + n.y (sky - ground) / 3`.
  It adds no shader, variant, texture or uniform. Lit's environment light is then the object's SH whole
  (the frame's flat ambient is 0); the sky's image still gives Lit its reflections but no longer its
  diffuse ambient (its irradiance map is not bound while the scene has lights). Particles and the
  clouds take the gradient's average.

**Extract Sun** (Skybox > Sun, `set_scene_settings` `extract_sun`, `jasperengine-editor call`) reads the
sky's HDR image on the CPU (`editor/lighting/HdriSun.h`): the brightest 3x3 block of a 256 x 128
equirect it is binned into, refused under 20 times the sky's mean luminance ("no distinct sun"),
then the luminance-weighted centroid within 10 degrees of it, and the disc (up to 5 degrees) above the
ring around it, whose radiance times solid angle is the irradiance the sun gives: the engine intensity
of a directional light. Turned and tinted as the sky draws, it creates the scene's main Directional
Light (with shadows) or aligns the brightest one (its direction, colour and intensity, in lux when the
light is). **Remove Sun Disc**, an HDR texture import setting Extract Sun can set in the same undo
step, makes the cook clamp the disc's texels to the ring's colour, so image-based lighting does not
count the sun twice; a sky image without a distinct sun cooks as it is, with a note in its cook record.
A disc across two face files of a six-file sky is removed where each face finds it.

## Lua and MCP

| Inspector | Lua | MCP (`set_properties`, `set_scene_settings`, `set_project_settings`) |
|---|---|---|
| Light > Contact Shadows, Length, Thickness, Sample Count | `light.contactShadows`, `contactShadowLength`, `contactShadowThickness`, `contactShadowSampleCount` | `light`: `contactShadows`, `contactShadowLength`, `contactShadowThickness`, `contactShadowSampleCount` |
| Camera > Transparency Mode, OIT Weight Scale | `camera.transparencyMode` (`TransparencyMode.SORTED`, `ORDER_INDEPENDENT`), `oitWeightScale` | `camera`: `transparencyMode`, `oitWeightScale` |
| Material > Shading Model and the hair values | `material.shadingModel` (`ShadingModel.STANDARD`, `HAIR`), `hairPrimaryColor` ... `hairRotation`, `hairFlowTexture` | the material's `pbr.hair` |
| Capsule Shadow Caster | `CapsuleShadowCaster`: `castShadows`, `addCapsule`, `fitToSkeleton`, ... | `capsuleshadowcaster`: `castShadows`, `capsules` |
| Scene > Capsule Shadows | `scene.capsuleShadowsEnabled`, `capsuleShadowIntensity`, `capsuleShadowSoftness` | `capsule_shadows_enabled`, `capsule_shadow_intensity`, `capsule_shadow_softness` |
| Scene > Screen Space Ambient Occlusion | `scene.ssaoEnabled`, `ssaoMethod` (`SSAOMethod.CLASSIC`, `CORTAO`), `ssaoRadius`, `ssaoIntensity`, `ssaoBias`, `ssaoCombine` (`SSAOCombine.MULTIPLY`, `MINIMUM`), `ssaoDebug` | `ssao_enabled`, `ssao_method`, `ssao_radius`, `ssao_intensity`, `ssao_bias`, `ssao_combine`, `ssao_debug` |
| CORTAO > Quality and Advanced | `scene.ssaoQuality` (`SSAOQuality.LOW`, `MEDIUM`, `HIGH`), `ssaoBentNormals`, `ssaoTemporal`, `ssaoHalfResolution`, `ssaoDepthPyramid` | `ssao_quality`, `ssao_bent_normals`, `ssao_temporal`, `ssao_half_resolution`, `ssao_depth_pyramid` |
| Scene > Environment Lighting > Source, Sky/Equator/Ground Color | `scene.ambientMode` (`AmbientMode.COLOR`, `GRADIENT`), `ambientSkyColor`, `ambientEquatorColor`, `ambientGroundColor` | `ambient_mode`, `ambient_sky_color`, `ambient_equator_color`, `ambient_ground_color` |
| Skybox > Extract Sun; texture importer Remove Sun Disc | (editor only) | `set_scene_settings` `extract_sun: {remove_sun_disc}`; `set_texture_import_settings` `remove_sun_disc` |
| Project Settings > Graphics > Light Mode | (project setting) | `graphics.light_mode`: automatic, per_object, tiled |
| Light > Type Area, Shape, Width, Height, Radius | `light.type` (`LightType.AREA`), `areaShape` (`AreaLightShape.RECTANGLE`, `DISC`), `areaWidth`, `areaHeight`, `areaRadius` | `light`: `type: "area"`, `areaShape`, `areaWidth`, `areaHeight`, `areaRadius` |
| Light > IES Profile | `light.iesProfile` | `light`: `iesProfile` (an `.ies` path) |

For stripped exports, use literal Lua properties such as
`scene.ssaoMethod = SSAOMethod.CORTAO`. The exporter discovers switches by name.
Constructing the property name at runtime can leave its shaders out of the player.

For AO, read `get_render_stats` under `ssao` for the same view. The
[agent guide](../mcp/guide/lighting.md#screen-space-ambient-occlusion-ssao) shows how to
check the method in use and capture its visibility.

`get_render_stats` reports `lighting`: the Light Mode and tier, the tiles' figures (lights in the
view, the most and the average a tile, the lights dropped), the capsules, the contact shadows'
mask size, OIT (whether it draws, the fallback, its draws) and the `contact_shadows_ms` and
`oit_accumulation_ms` GPU times of the pass list (`get_gpu_passes` turns the timing on).
