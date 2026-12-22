# Reflections

How JasperEngine reflects the world on 3D surfaces: the environment (the sky), reflection probes
and screen-space reflections (SSR), and how they combine. The design record is
`docs/superpowers/specs/2026-11-04-ssr-probes-design.md`; the agent reference is
`docs/mcp/guide/reflections.md` (`jasper://docs/reflections`).

## The three sources

| Source | What it reflects | Where it comes from |
|---|---|---|
| Environment | the sky, prefiltered by roughness | the scene's Skybox (its maps are the scene's IBL) |
| Reflection Probe | a cubemap of the scene around a point, box-projected inside its volume | a Reflection Probe component: an authored cubemap, or a capture (Static: once; Dynamic: on move or on an interval; Baked: once, by the editor's bake) |
| Screen Space Reflections | what is on screen, exactly where the reflected ray meets it | Inspector > Scene > Reflections (SSR), the main camera only |

The built-in Lit material reflects the environment, or the probe whose box holds the mesh (the
highest priority, then the nearest; blended over the sky by the probe's Blend Distance). Without a
sky and a probe it reflects the scene's ambient colour (Global Illumination).

**Baked** probes (Mode: Baked) are captured by Window > Rendering > Lighting > Generate Lighting from the
static scene (the Contribute Baked Lighting meshes with Render in Probes), and written as a cube texture
whose import prefilters it (Convolution Type: Specular): a game binds it as it loads, with no capture at
load and nothing moving in it. A receiver of Baked Indirect dims its probe and sky reflections where it
sees no sky. See `docs/baked-lighting.md`, Baked Reflection Probes.

## Screen Space Reflections

Inspector > Scene > **Reflections (SSR)**:

| Setting | | Lua (`Scene`) | MCP (`set_scene_settings`) |
|---|---|---|---|
| Enabled | on/off | `ssrEnabled` | `ssr_enabled` |
| Max Distance | metres a reflected ray travels | `ssrMaxDistance` | `ssr_max_distance` |
| Thickness | how thick the depth buffer counts as (metres) | `ssrThickness` | `ssr_thickness` |
| Intensity | 1 is physical; above 1 strengthens the reflection | `ssrIntensity` | `ssr_intensity` |
| Glossy Blur | 0 sharp, up to 1 for rough surfaces | `ssrBlur` | `ssr_blur` |
| Debug View | see below | `ssrDebugMode` | `ssr_debug_mode` |

**SSR replaces the reflection a surface already has, it never adds to it** (Unity HDRP's model).
Where SSR finds what the reflected ray hits, it takes the place of the environment, probe or
ambient reflection by its confidence; where it misses (off screen, behind something) that
reflection stays. So a polished floor in a room with a reflection probe shows the probe's capture
everywhere and the pillars' exact reflection where SSR sees them, never both on top of each other.

The swap is weighed as the surface's own reflection is:

- by its **ambient occlusion**. The material uses the occlusion map on its chosen UV set
  (through Stochastic Tiling when enabled), vertex masks and any terrain or voxel occlusion.
  The scene's [Combine](lighting.md#combining-and-checking-ao) setting applies screen AO
  with Multiply or Minimum. A crevice that is dark without SSR stays dark with it.
- by the **fog** in front of it (distance fog, or the height fog): a reflection far away fades with
  the surface into the fog.

Surfaces that get no SSR:

- unlit materials (Lighting None, or the mesh does not receive lights), as Unity's Unlit;
- planar mirrors (a Mirror's reflection already is the reflection);
- rough surfaces (roughness 0.6 and above; SSR fades out from 0.3).

Shader-library shaders with lighting, and the built-in Lit drawn in a scene with neither lights
nor a sky, have no environment reflection the composite can rebuild: SSR is added to them.

### Reflection probes and SSR: four per view

The SSR composite rebuilds the probe reflection of each pixel from a slot that holds the probe's
cubemap. A view has **four probe slots**. They go to the probes of the meshes drawn this frame
(culled meshes, transparent ones and those without IBL do not count), the ones covering the most
screen first; a probe that held a slot keeps it unless another covers clearly more (1.25x), so
SSR does not flicker between two probes of a similar size.

A surface under a fifth probe keeps its probe reflection **without SSR** (never a doubled
reflection). The Console says it once per scene:
`SSR: 6 reflection probes in view, 4 have SSR slots; surfaces under 'Probe Attic', 'Probe Stair'
keep their probe reflection without SSR`, and `get_render_stats` lists the probes and their slots.
Fewer, larger probes per view avoid it.

### Debug views

Debug View (`ssr_debug_mode`):

| Value | View | Shows |
|---|---|---|
| 0 | Off | the frame |
| 1 | Reflection | the SSR reflection times its confidence |
| 2 | Normal | the G-buffer's view-space normal |
| 3 | Roughness | the G-buffer's roughness |
| 4 | Metallic | the G-buffer's metallic |
| 5 | Albedo | the G-buffer's base colour |
| 6 | Environment Specular | the reflection SSR swaps out (sky, probe or ambient), rebuilt per pixel |
| 7 | Reflection Source | what SSR swaps against, by colour (below) |
| 8 | Occlusion | the combined visibility that weights the swap, including screen AO |

Reflection Source colours: **blue** the sky, **red, green, yellow, cyan** a probe in slot 0, 1,
2, 3 (darker where the probe blends into the sky at its box edge), **orange** a probe without a
slot (no SSR there), **grey** the scene ambient, **magenta** SSR added only, **black** no SSR.

### What is approximate

The swap rebuilds the reflection from the G-buffer, which keeps less than the colour pass. These
leave a small difference where SSR is confident:

- normal maps: the swap uses the vertex normal, so the normal map's detail in the environment
  reflection stays faintly under a sharp SSR reflection;
- hex tiling of the occlusion map, Lit Quality's specular anti-aliasing, and the extended lobes
  (anisotropy bends the reflection; specular and IOR change its strength); clearcoat keeps its own
  environment reflection, which is right;
- the frame SSR composites is 8 bits a channel, clipped at white: where the surface is already clipped
  (a bright probe or the sun on chrome) SSR leaves it as drawn, and it fades in from just below white;
- lights beyond a mesh's light cap, which Lit folds into its ambient, stay under SSR as direct light does;
- the probe blend weight is stored in 62 steps;
- the volumetric fog's marched part is approximated by the analytic height fog over the whole ray;
- with post-processing's exposure, tone curve or colour grade on, the opaque objects and the sky are
  kept in linear light until SSR composites them (8 bits a channel in the tone curve's range,
  dithered so gradients do not band), and the composite applies the post-processing colour to
  every pixel: next to the same frame without SSR a pixel differs by a step of dither noise,
  nothing on average. The clear colour is kept as the value the post-processing colour turns back
  into it, so it shows as set (a grade that cannot reach it gives the nearest), with the vignette
  over it as under the uber pass. A far-plane video keeps the display colour and the swap is made
  in it (the reflection's brightness then follows the curve only roughly).

### What SSR reflects and what it covers

SSR runs in the main camera's colour pass after the opaque objects and the sky, and before the
atmosphere's clouds and volumetric fog, the transparent objects, trails, particles, near-plane
videos, screen fluids and the UI (the order of Unity's pipelines). So a glass pane is not
reflected and its colour does not smear into reflections; a transparent object over a reflective
floor covers its reflection as it covers the floor; and glass or water reading the scene colour
sees the reflections. The debug views are drawn over the whole frame after it, so they show SSR's
buffers alone.

A camera with Transparent Sort off draws everything in hierarchy order; there SSR composites after
the whole pass, so what it draws is reflected and takes the swap of the surface behind it.

## Cost

SSR off costs nothing. On, it draws a G-buffer pass of the opaque meshes (four targets: depth,
normal/roughness/metallic, albedo and reflection source, occlusion and the normal's last 8 bits:
16 bytes a pixel, plus its depth buffer), the reflection march, an optional blur, and the
composite. Pixels SSR does not reflect on (most of a frame) cost the composite two texture reads
(and, under the post-processing colour, its lookup); the march skips surfaces that get no SSR.
The rest of the colour pass continues in the camera's destination (the view's target, a camera
texture, the fixed-resolution target, the post-process chain, the uber pass's input). Only where
that cannot take the scene's depth, the screen of an exported build without uber-pass effects or
a camera texture of another size, it draws into a second scene colour target (4 bytes a pixel)
copied there at the end.

## Changes in 2026-11

Scenes look different, correctly, where:

- a reflection probe and SSR met: the doubled reflection is gone;
- an occlusion map or SSAO darkened a reflective surface: SSR no longer brightens it;
- fog covered a reflective surface: its reflection fades with it;
- an unlit material or a planar mirror was under SSR: it no longer reflects twice;
- a material's base colour or metallic-roughness map is on the second UV set: SSR now sees it there;
- transparent objects, particles and UI were reflected and took the swap of the floor under them:
  they are drawn after SSR now;
- a tone curve or exposure was on: reflections now have the brightness of what they reflect;
- curved polished surfaces showed fine bands in their reflections (the G-buffer's 8-bit normal):
  the normal is kept in 16 bits.
