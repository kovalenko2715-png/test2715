# Baked lighting, ambient occlusion, Mixed lights, light effects, patterns, bounce light, Baked Indirect, light probes and reflection probes

A level with thirty torches cannot have thirty shadowed lights: four point lights can cast shadows at
once, and the rest shine through walls. Baked lighting lets every static point and spot light keep its
shadow at almost no run-time cost. The editor traces, once, what each light can see from the static
geometry, and the game multiplies that stored answer into the light it still shades every frame. So a
baked light can change colour, dim, flicker, strobe or sweep a patterned beam every frame, with correct
shadows and no rebake, and the one bounce of light it stores follows it.

The same bake also stores the light of the sky and of glowing materials, bounced in colour off the static
geometry (**Baked Indirect**), carries it to moving objects through **Light Probes**, and captures
**Baked Reflection Probes** once in the editor instead of at every load.

The design and acceptance records are `docs/specs/S105-baked-dynamic-lighting.md` and
`docs/specs/baked-probes-and-indirect.md`; the agent reference
is the Baked lighting section of `docs/mcp/guide/lighting.md` (`jasper://docs/lighting`). The idea,
the effect set, the pattern shapes and the presets come from Dynamic Lighting by Henry de Jongh (MIT,
credited in `NOTICE.md`).

## Baked ambient occlusion

In a stopped 3D scene, search for **baked AO** or open **Window > Rendering > Lighting >
Baked Ambient Occlusion**. The **Baked Ambient Occlusion...** button under **Mesh Renderer >
Lighting**, **Model** or the scene's **Screen Space Ambient Occlusion (SSAO)** opens the same controls.

Ambient occlusion (AO) darkens creases and contacts in ambient light and reflections.
A bake traces rays against geometry, so a wall can still shade a floor when the wall is
out of view. White means fully exposed, black fully occluded.

- Use **Vertex Colors** (default) for a detailed mesh or a mesh without usable UVs.
  Detail depends on vertex spacing.
- Use **AO Texture** for detail between vertices, like a post touching the middle of a
  two-triangle floor. Each covered texel gets its own rays.
- For moving contacts, use [Screen Space Ambient Occlusion](rendering/lighting.md#screen-space-ambient-occlusion).
  Classic and CORTAO both run per frame. If they darken a baked crease twice, try
  **Combine > Minimum**.

Both bakes use **Scope > Object** for each mesh part alone. Choose **Scene** to include nearby
static meshes with **Contribute Baked Lighting** and **Cast Shadows** enabled. Set **Max
Distance** in world units. More **Rays** reduce noise. Keep the **Seed** to repeat the
sampling. Bake again after changing geometry or moving a scene caster. **Generate Lighting**
and **Clear Baked Data** leave both AO outputs alone.

For a receiver with **Instanced Mesh** enabled, choose **Object**. Every copy shares the
same vertex mask or AO texture. Use separate meshes for **Scene** contacts that differ
by placement. Visible instances can still cast AO on other meshes in **Scene** scope
when both contributor flags are on.

If a contact looks too dark, check the selected parts' **Material > Occlusion Texture**
and **Material > Vertex Color** channels mapped to **Occlusion**. Lit multiplies these
two inputs before combining them with screen AO. Bake each contact into one input.

### Vertex Colors

1. Select the meshes or models in the Hierarchy. For a fresh Lit mesh, **Use A for
   Occlusion** maps vertex alpha to Occlusion and keeps RGB tint. This changes the
   material in its own undo step. If alpha already controls opacity, if a material is
   shared, or if you have existing paint or custom masks,
   choose a free channel in **Material > Vertex Color > Use > Masks** and set it to
   **Occlusion**. Check any other uses of that channel first.
2. **Bake AO** replaces the mapped channel on each selected mesh in one undo step.
3. When the selected meshes use the same channel, **Show Mask** displays it in the
   Scene view. **Show Shaded** returns to the lit scene.

For partial selections, blending or custom shaders, open **Vertex Paint > Generate & Bake >
Ambient Occlusion** and check **Output**. **Material Occlusion** follows each Lit material's
mask. **Vertex Paint** writes the displayed brush channels. Opening the generator from
Lighting with a mapped mask selects **Material Occlusion** and leaves the brush unchanged.

### AO Texture

1. Select one Mesh or Model. Choose **AO Texture** and, for a model with several parts,
   pick the **Target** that should receive the map. The bake uses the mesh in its bind pose.
2. Choose **UV Set** (UV0 or UV1). Keep the charts inside 0..1, with no overlapping or
   collapsed faces. Leave space between islands for **Padding** (4 pixels by default).
   On a built-in primitive, keep **Contribute Baked Lighting** on while using generated
   UV1. Turning it off rebuilds the primitive without that UV set.
3. To capture a post on a floor, bake the floor with **Scope > Scene** and check the
   post's **Contribute Baked Lighting** and **Cast Shadows** flags. Start at
   **Resolution** 512 and 64 **Rays**. **Preview AO** shows the map, UV coverage and
   visibility without writing a file. Hover over the map to enlarge it. If a thin island
   misses all the texel centres, raise the resolution or repack the UVs. Preview again
   after changes. While a map is visible, **Refresh Preview** traces it again.
4. After preview, enter a new **Path** relative to the assets folder, such as
   `textures/FloorAO.png`. Existing files stay untouched.
   With **Assign to Material** on, click **Apply Texture**. To write only the file, turn
   off **Assign to Material** and click **Export PNG**. Both trace again and save only
   if the result matches the preview. Undoing assignment restores the previous material
   binding and keeps the linear grayscale PNG.
5. In the Scene view choose **Material > Ambient Occlusion** to check the map together
   with any vertex mask. Switch back to **Shaded** to judge the lighting.

For automatic assignment, enable **Receive Lights** on the target mesh. Use a local
built-in Lit material with an empty **Occlusion Texture** and **Stochastic Tiling** off.
Keep the default full texture rectangle on every instance, since those rectangles remap
both UV sets. For UV0, also use the default tiling, offset and submesh texture rectangle
with **Hex Tiling** off. If the material is linked,
uses a custom shader or already has an occlusion map, export the PNG to keep the current
binding.

## Mixed lights

Inspector > Light > **Mode**: **Realtime** (the default) or **Mixed** (Unity's Mixed with
Shadowmask). Only Point and Spot lights can be Mixed; on Directional and Area lights the row is
disabled, and changing a Mixed light's type to one of those sets it back to Realtime.

A Mixed light is still shaded per pixel every frame. Its shadow from static geometry comes from the
scene's bake instead of a shadow map:

- **Use it** for lights that stay where they are: torches, lamps, windows, neon, a candle on a
  table. Any number of them can have shadows, on every platform, and their colour, intensity,
  effect and pattern stay free.
- **Keep Realtime** a light that moves (a flashlight, a car's headlights, a projectile's glow) and
  the sun: the Directional light keeps its cascades and static cache (`docs/rendering/shadows.md`).

When Mixed, the Light Inspector shows a status line (Baked, Not baked, "Needs a bake: moved 0.4 m
since the bake", No free shadow mask channel) with a **Bake** button, and the Shadows checkbox reads
**Dynamic Shadows**: it only adds the shadows of moving objects (see "Moving objects").

A Mixed light that is not baked, or no longer matches its bake, draws exactly as a Realtime light: a
stored shadow is never shown for a light or a mesh it no longer fits.

## The workflow

1. **Contributors.** Mesh Inspector > Lighting > **Contribute Baked Lighting** on the static
   meshes: floors, walls, props that never move. A contributor blocks light in the bake (with Cast
   Shadows on) and receives the baked shadows (with Receive Shadows on). **Scale In Lightmap** (0.01
   to 16) gives a mesh more or fewer texels than its size would.
2. **Lightmap UVs.** A receiver needs a second UV set laid out without overlaps inside [0,1]²:
   - the built-in primitives (Plane, Grid, Wall, Box, Sphere, Cylinder, Capsule, Torus) make one
     when Contribute Baked Lighting is on;
   - a model's own second UV set is used as it is;
   - otherwise turn on **Generate Lightmap UVs** in the model's import settings (or for every model
     in Project Settings > Mesh). The cook unwraps each mesh with xatlas. It is refused for a model
     whose materials already sample the second UV set.
   A contributor without lightmap UVs still blocks light, and is lit as a moving object.
3. **Lights.** Set Mode to Mixed on the point and spot lights that stay put, and give each a Range
   that covers what it lights: the range is the bake's reach.
4. **Bake.** Window > Rendering > Lighting > **Generate Lighting**. The bake runs in the background
   (the editor keeps drawing; the status bar shows its phase, progress and an estimate) and can be
   cancelled. It writes `assets/<scene folder>/<Scene>/LightBake-<Scene>.lightbake` and points the
   scene at it. A cancelled or failed bake changes nothing.
5. **Check.** The Lighting window's Status and Findings, the Scene view's draw modes, and in the
   Hierarchy and Scene view a badge on any light that needs a bake.

## What needs a bake

| Needs a bake again | Free at run time, no bake |
|---|---|
| moving a Mixed light more than 1 cm | colour, colour temperature, intensity and its unit |
| raising its Range (lowering it does not) | enabled, Shadow Strength, Culling Mask |
| Soft Shadows and Source Radius | the spot mask and the IES profile |
| Bake Bounce; with it on, a Spot light's direction and outer cone | the effect and all its fields |
| moving, changing, adding or removing a contributor | the pattern and all its fields |
| the bake settings | Indirect Multiplier and Bounce Tint |
| | a Spot light's cone and rotation without Bake Bounce |

The editor checks at most once a second and names the reasons (`light_moved`, `light_range`,
`light_source_radius`, `light_bounce`, `light_rotated`, `mesh_moved`, `mesh_changed`, `mesh_added`,
`mesh_removed`, `settings_changed`). **Generate Lighting** runs a dirty bake: when only lights
changed it traces those lights again and keeps everything else; when a contributor or a setting
changed it bakes everything. **Bake Everything** always bakes everything.

## Light effects and presets

Inspector > Light > **Effect**: an animated multiplier on the light's intensity, on any light,
Realtime or Mixed. It needs no bake and no script, runs from the game time (it follows the time
scale and stops while paused), and reaches everything the intensity reaches: direct light, lights
folded into the ambient, fog scattering and bounce light. It is never written to Intensity.

| Effect | Looks like |
|---|---|
| Pulse | a sine between Minimum and full |
| Flicker | random steps: at Minimum half the time, else a random level above it |
| Random | a random level each step |
| Strobe | Minimum and full in turn each step |
| Candle | smooth, layered flicker with rare deep gusts |
| Fire | faster flicker with bursts |
| Generator | steady with smooth random dips |
| Lightning | near Minimum with bright decaying flashes |
| Pulsar | dim with sharp periodic bursts |
| Fluorescent Starter | a 3.3 s cycle: ignition flicker, steady, fade |
| Fluorescent Clicker | a 6 s cycle of starter flashes, then steady |
| Fluorescent Random | a broken tube: random runs of the two above |
| Cloudy | mostly full, with slow dips |
| Overcast | slow layered dimming |

The fields shown are the ones the effect reads: **Speed** (a multiplier on its rate), **Minimum** (the
lowest multiplier), **Phase**, **Rate** (steps a second of Flicker, Random and Strobe), **Seed** (0
derives it from the light, so two copies do not move in step). Effects are pure functions of the time,
so they look the same on every platform and at any frame rate. In edit mode an effect holds its value
at time 0; the Lighting window's **Preview Effects** runs effects and patterns in edit mode (it is not
saved).

**Photosensitivity**: a Strobe or Flicker that drops below half brightness more than 3 times a second
raises the `effect_flash_rate` finding. Strobe at its default rate flashes 15 times a second.

**Presets** (GameObject > Light > Presets, or applied to a selected light) set a few fields in one
undo step: `candle`, `fire`, `flicker`, `random`, `strobe`, `pulse`, `pulsar`, `generator`,
`lightning`, `fluorescent_starter`, `fluorescent_clicker`, `fluorescent_random`, `cloudy`,
`overcast`, and with patterns `wave`, `interference`, `rotor`, `shock`, `disco`, `discoball`,
`rotary_warning_light`, `water_shimmer`, `fire_shimmer`. A preset sets only the fields it lists; a new
light made from one is a Point light named after it (the rotary warning light and the discoball also
get their rotation and cone), placed 0.25 m off the surface under the Scene view's centre.

## Light patterns

Inspector > Light > **Pattern**: an animated shape across the light's beam, evaluated per pixel, on
Point and Spot lights in both modes, with no bake.

| Pattern | Looks like | Reads |
|---|---|---|
| Wave | rings moving out from the light | Speed, Frequency, Phase |
| Interference | bands moving along the light's up axis | Speed, Frequency, Phase |
| Rotor | fan blades sweeping around the up axis | Speed, Frequency, Phase, Rotor Center |
| Shock | a pulsing shell moving out | Speed, Frequency, Phase |
| Disco | spots circling the up axis and rising | Speed, Frequency, Phase, Disco Vertical Speed |
| Discoball | beams every 45°, each with the light's inner and outer cone (Point lights only) | the cone |
| Water Shimmer | world-space blocks changing smoothly, like caustics | Shimmer Scale, Shimmer Minimum |
| Fire Shimmer | the same blocks changing 30 times a second | Shimmer Scale, Shimmer Minimum |

Lights shaded per vertex, lights folded into the ambient, fog scattering and bounce light ignore the
pattern.

## Bounce light

Inspector > Light > **Bounce** (Mixed lights): **Bake Bounce** stores one diffuse bounce of the light
off the contributors. At run time it is scaled by the light's current colour, intensity and effect,
and by **Indirect Multiplier** and **Bounce Tint**, so a flickering candle also flickers the glow on
the ceiling, and a light turned red bounces red. Bounce has no specular part, ignores the cone, mask,
IES profile and pattern, and lights only baked receivers. It takes the colour of the surfaces it
bounces off (a lamp beside a red wall bounces red onto the floor), and with Baked Indirect on it bounces
Indirect Bounces more times; Bounce Tint still tints it per light. The colour of the lights reaching one
texel is shared: it costs one more texture layer a page (4 bytes a texel), and each bounce light its byte
a texel as before. Preview bakes skip it.

## Baked Indirect

Lighting window > **Baked Indirect** (off by default). A final bake then stores, for every receiver
texel, the light that reaches it from the sky and from emissive materials, after up to four bounces that
take the colour of the surfaces they hit, and how much of the sky the texel sees:

- **The sky** is the scene's ambient as Lit shows it: Environment Lighting's Color (colour times
  intensity), its Gradient (sky, equator, ground), or a skybox that lights the scene. Under an open sky a
  room's floor takes only the part of the sky its window shows, so interiors darken.
- **Emissive materials** light the bake when their Material > Emission > **Global Illumination** is
  **Baked** (the default; **None** keeps a material glowing without lighting anything). Their emission is
  the Emissive Factor times Emission Intensity times the emissive texture, on the side the mesh draws.
- **Lamps and the sun**: the light every enabled light reflects off the contributors, at its colour and
  intensity when baked (a bounce light's own bounce stays live, above).
- **Bounces** take each surface's base colour (its factor times its texture; metals reflect none
  diffusely): a red wall beside a white floor tints the floor red.

On a receiver drawn by the built-in Lit the baked indirect light replaces the scene ambient (and the
skybox's irradiance), and the sky visibility dims its environment reflections, so a floor indoors stops
reflecting the open sky. A receiver drawn by a library or custom shader keeps the scene ambient.

| Setting | Range | Default | What it does |
|---|---|---|---|
| Baked Indirect | on, off | off | bake the sky's and emissive light into the receivers |
| Indirect Bounces | 0 to 4 | 2 | reflections after the sky or the emission |
| Sky Samples | 16 to 1024 | 128 | paths a gather point (and twice that a light probe) |
| Indirect Resolution | 0.5 to 32 | 4 | gather points a metre; smoothed between them, never across a UV chart |

The indirect light lives in one more layer per atlas page of the same texture array: no texture unit is
added, and a scene without it pays nothing. A preview bake traces none: it keeps the last bake's when
nothing it depends on changed.

## Light Probes

Moving objects (characters, props, anything that is not a baked receiver) take their ambient from
**light probes**: points where the bake stores the light arriving from every direction (the sky, emissive
materials, the lights' bounce, as Baked Indirect has them) in the same spherical-harmonics form the lit
shader already receives per object. A mesh blends the probes within reach of the centre of its bounds when
it moves, each fading out at the edge of reach, so the light never jumps; leaving the probes it fades to the
scene ambient. A still mesh costs nothing. A mesh larger than twice the probes' reach (a terrain, a foliage
batch) keeps the scene ambient. Probes do not dim reflections.

- Lighting window > **Light Probes**: **Off**, **Groups** (only in Light Probe Groups) or **Auto** (a
  sparse grid over every contributor, **Probe Spacing** metres apart, plus the groups). **Max Light
  Probes** caps them: the automatic grid spreads out to fit.
- Probes inside geometry are dropped, and a probe its neighbours already reproduce (within 5 %, there
  and wherever a probe was pruned before it) is pruned, so open spaces keep fewer.
- **GameObject > Light > Light Probe Group**: a box (Size, and Spacing between its probes) where the bake
  places more probes, never pruned: a corridor, a doorway, a room with dramatic light.
- Mesh Inspector > Lighting > **Light Probes**: **Blend Probes** (the default) or **Off**. A receiver of
  Baked Indirect takes its texels' light instead.
- **Scene view > Draw Mode > Light Probes** draws every probe as a small sphere in its light, and the
  groups' boxes.

Probes reach every lit shader through its ambient (terrain, instanced meshes, library shaders and the
legacy lighting block too). Particles and sprites keep the scene's ambient. A material with Lighting
Vertex can brighten but not darken below the scene's ambient Color (Gradient mode follows the probes
fully).

## Baked Reflection Probes

Reflection Probe > Mode > **Baked**: the bake captures the probe from the static scene and writes it as a
cube texture, so a game loads it instead of rendering six faces when the level starts.

- The capture sees the contributors that have **Render In Probes** on and are in the probe's Culling
  Mask, between its near and far clip, and the sky when **Include Sky** is on. Each surface shows its
  emission, its diffuse light (the bake's indirect light, else the probes or the scene's ambient, plus
  every light's direct light at its effect's time-0 value, with traced shadows) and, from the second pass,
  its reflection of the probes around it. **Reflection Bounces** (Lighting window, 1 to 3) is the number
  of passes. Fog, post-processing, patterns and transparent materials are not captured.
- It is written beside the `.lightbake` as `ReflectionProbe-<entity>.png` (a 4:3 cross) with import
  settings Texture Shape **Cube**, **Convolution Type: Specular** (the cook makes its mips a prefiltered
  glossy chain, which the probe binds as it is) and Max Size its Resolution (at least 32), half of it on
  Mobile, Android ETC2 and Web (at least 32). Change those per platform like any texture's; a rebake keeps your changes.
- The Inspector shows the probe's state (Baked, Not baked, Needs a bake: moved 0.4 m) with **Bake**, and
  its Baked Texture (read only). **Generate Lighting > Bake Reflection Probes** captures the probes alone.
- A probe is stale when it moved, its capture settings or Reflection Bounces changed, a light or the
  ambient changed, or a contributor changed. A dirty bake captures only the stale ones (all of them with
  more than one pass, as they see each other).
- A Baked probe with no texture is not used, and never captures at run time.

## Moving objects

Meshes that are not baked receivers (skinned and morphed characters, vertex-animated meshes,
instanced meshes, foliage, terrain, contributors without lightmap UVs, a receiver that moved) still
get the static shadows of a baked Mixed light: the bake stores a small depth map per light (a depth
tile), and they compare against it, once on the Low tier and four times blended from Medium up.

Their own shadows on the baked world come from **Dynamic Shadows**: a baked light with it on takes a
shadow map slot only while a shadow-casting mesh that is not a contributor is in its range, and that
map draws only such meshes. With none in range it draws no shadow at all. A light whose depth tile did
not fit (`depth_tile_overflow`) keeps a full shadow map instead. A Mixed fog light (volumetric fog with
light shafts) takes its shadow in the fog from its depth tile, so it does not scatter through walls.

## The Lighting window

Window > Rendering > Lighting, for the selected 3D scene.

- **[Baked Ambient Occlusion](#baked-ambient-occlusion)** writes contact shading into a
  vertex channel on the selection or a texture for one mesh part.
- **Settings** (saved in the scene, undoable): **Texels Per Meter** (1 to 256, default 32),
  **Max Atlas Size** (512, 1024, 2048 or 4096), **Mask Channels** (4, 8, 12 or 16: how many Mixed
  lights may overlap at one point, default 8), **Bounce Channels** (0, 4 or 8, default 4), **Bounce
  Samples** (16 to 256, default 32), **Depth Tile Size** (32, 64 or 128, default 64); then the
  **Baked Indirect**, **Light Probes** and **Reflection Probes** sections above.
- **Generate Lighting** and its menu: **Bake Preview** (one sample a texel, no bounce: fast, marked
  preview until a final bake replaces it), **Bake Everything**, **Clear Baked Data...** (asks first;
  the Mixed lights then draw as Realtime lights). While a bake runs: its phase, a progress bar and
  **Cancel**. Bakes run in edit mode only.
- **Status**: when it was baked, preview or final, lights, receivers, texels, channels used, memory
  per platform family, bytes on disk, the indirect layers, the probes kept, dropped and pruned, the
  baked reflection probes, the bake's time and seconds per phase.
- **Findings**: what is wrong and how to fix it. A click selects the entity; a finding whose fix is
  one edit has a **Fix** button (an undoable edit; the bake stays Generate Lighting's).
- **Preview Effects**: run effects and patterns in edit mode.

**Draw modes** (Scene view > Draw Mode): **Baked Shadow Mask** shows each receiver's coverage in
grey (with a Mixed light selected, that light's alone), **Lightmap Texel Density** a checker one
texel wide tinted blue (dense) to red (sparse), **Baked Bounce** the bounce light alone. Meshes that
do not receive draw in a flat slate.

### Findings

| Finding | Means | Fix |
|---|---|---|
| `not_baked` | Mixed lights and no bake, or a light new since it | Generate Lighting |
| `bake_stale` | a light no longer matches its bake (its reasons listed) | Generate Lighting |
| `bake_is_preview` | the data came from a preview bake | Generate Lighting (final) |
| `no_contributors` | Mixed lights but no mesh contributes | Contribute Baked Lighting on the static meshes |
| `mesh_missing_lightmap_uv` | a receiving contributor has no second UV set | Generate Lightmap UVs on its model; for a mesh that cannot have them, Receive Shadows off (it then occludes and is lit as a moving object) |
| `mesh_uv_overlap` | its second UV set overlaps or leaves [0,1]² | fix the UVs, or Generate Lightmap UVs |
| `contributor_can_move` | a contributor has a non-static Rigidbody, an animation or a tween | Contribute Baked Lighting off |
| `channel_overflow` | more lights overlap at a point than Mask Channels; names them and where | more Mask Channels, or a smaller Range |
| `bounce_channel_overflow` | too many bouncing lights overlap; that light keeps its direct light | more Bounce Channels, or Bake Bounce off on one |
| `depth_tile_overflow` | the depth tiles do not fit; the smallest lights keep a full shadow map | a smaller Depth Tile Size, or a smaller Range |
| `atlas_full` | the receivers do not fit; gives the largest density that would | lower Texels Per Meter, or a larger Max Atlas Size |
| `memory_over_budget` | the bake is over 16 MB on Android and iOS, 32 MB on the web or 96 MB on desktop | lower Texels Per Meter |
| `texel_density_low` | a receiver's texel is too wide for a light close to it | a larger Scale In Lightmap |
| `light_demoted` | in Play, a baked light or receiver moved off its baked place and draws as Realtime | move it back, or bake again |
| `variant_without_baked_lighting` | a material's shader had no texture unit left for the bake: its Mixed lights light it unshadowed | one texture map fewer (the finding proposes its Occlusion texture) |
| `effect_flash_rate` | a Strobe or Flicker flashes more than 3 times a second | a lower Rate, or a higher Minimum |
| `indirect_stale` | Baked Indirect or Light Probes are on and the bake has none, or a contributor, material, the ambient or a setting changed since | Generate Lighting |
| `reflection_probe_stale` | a Baked Reflection Probe has no texture, moved, or what it sees changed | its Bake, or Generate Lighting |
| `probe_coverage_gap` | meshes that take light probes have none within reach (twice the spacing) | a Light Probe Group over them, or a smaller Probe Spacing |
| `probes_over_max` | the Light Probe Groups alone place more probes than Max Light Probes | a higher Max Light Probes, or a group's Spacing |

## Limits

- **Overlap.** At most Mask Channels Mixed lights (16 at most) may reach any one point; Bounce
  Channels caps the bouncing ones. An overflowing light is never shown with a wrong shadow: it draws
  as a Realtime light and the finding says where.
- **Point and spot lights only.** No Mixed Directional or Area lights; no fully baked lights or colour
  lightmaps of lights.
- **A Mixed light's live bounce is on baked receivers only**; moving objects take the lights' bounce from
  the light probes at its bake-time colour.
- **Receivers are not auto-instanced** (no vertex attribute is free for their place in the atlas), so
  many small baked meshes cost a draw call each; Merge Static Meshes on a model cuts the count.
- **Identity is the entity number** the scene file stores, as for NavMesh bakes. A deleted and
  recreated light or mesh is a new one until the next bake. At run time, a baked light or receiver
  that is not where its bake says (moved more than 1 cm, or a larger range) draws as Realtime until it
  is back.
- **No baking in Play or in a game**, and no automatic rebakes: bakes are asked for.
- Transparent (blended) materials do not block the bake's light; alpha-tested ones do, by their
  cutoff. Masks have no mip maps, so they may shimmer at a great distance, as shadow maps do.

## Memory and export

The masks, bounce and indirect light are one RGBA8 texture array (bilinear, no mips), the depth tiles one
R16F texture. Their size is about `page size² × 4 bytes × layers`: at 8 mask channels a page has 2 mask
layers, 4 bounce channels add 1 and Baked Indirect 1. A light probe takes 64 bytes; a Baked Reflection
Probe's cube is a texture, counted with the textures. The bake report and the Status give the bytes per platform
family; `memory_over_budget` warns over the limits above, and the bake still lands.

The `.lightbake` is an asset with its GUID in a `.meta`. Exports cook it with zstd into every target
and strip its editor-only parts. It ships only with a scene that ships and still references it. A light
that is not baked when the game is built (stale, new, overflowed) ships without baked data, so it draws
in the game as in the editor, and the build report lists it. Exported games carry
`licenses/dynamiclighting-LICENSE.txt`. A scene without a bake, a Mixed light, an effect or a pattern
costs nothing: no pass, no texture, no shader variant and no file.

## Scripting and agents

Lua: `LightProbes.sample(scene, position [, normal])` gives the light the probes give a surface of that
normal (default up) at a point, or the scene ambient where none reaches, and `LightProbes.count(scene)`;
`Mesh.lightProbeUsage` (`LightProbeUsage.BLEND_PROBES`, `OFF`) and `ReflectionProbeMode.BAKED`.

Lua, on `Light` (`docs/mcp/guide/lua-api.md`): read and write `bakeMode`, the effect fields
(`effect`, `effectSpeed`, `effectMinimum`, `effectPhase`, `effectRate`, `effectSeed`), the pattern
fields (`pattern`, `patternSpeed`, `patternFrequency`, `patternPhase`, `rotorCenter`,
`discoVerticalSpeed`, `shimmerScale`, `shimmerMinimum`), `indirectMultiplier` and `bounceTint`; read
`bakeState`, `effectValue` and `bakeBounce`; `light:applyPreset(id)`. The enums `LightBakeMode`,
`LightBakeState`, `LightEffect` and `LightPattern`. On `Mesh`, read only: `contributeBakedLighting`
and `lightmapScale`. Setting `bakeMode` to `REALTIME` from a script stops the light sampling its bake
at once.

```lua
local lamp = Light(self.scene, self.scene:findEntity("Hall Lamp"))
lamp.effect = LightEffect.FLUORESCENT_STARTER
lamp.color = Vector3(0.8, 0.9, 1.0)          -- free: no bake
if lamp.bakeState ~= LightBakeState.BAKED then print("the lamp draws as a realtime light") end
```

For baked AO, the `meshes` MCP group offers `edit_mesh_colors` with `op:"bake_ao"` for
vertex colors and `bake_mesh_colors` with `output:"ambient_occlusion"` for a texture.
See the [preview and apply examples](mcp/guide/lighting.md#baked-ambient-occlusion).

MCP (the `lighting` tool group, `tool_groups enable: ["lighting"]`):

- `bake_lighting {scene?, mode?, quality?, settings?, reflection_probes?}`: a job (`dirty`, `full`,
  `reflection_probes` or `clear`; `final` or `preview`) whose result is the bake report, with its
  `indirect`, `probes` and `reflection_probes` blocks; settings also take `indirect`,
  `indirect_bounces`, `sky_samples`, `indirect_resolution`, `light_probes` (`off`, `groups`, `auto`),
  `probe_spacing`, `max_probes`, `reflection_bounces`. `jasperengine-editor call --project P
  bake_lighting` runs it from a shell in a headless editor.
- `get_lighting_info {scene?, lights?, sample_effect?, sample_probe?, sample_lightmap?}`: the scene's
  bake (with its indirect layers, probes, reflection probes, bake time and memory against the budgets),
  each light's state with its stale reasons, and the findings with their fixes; `sample_effect:
  {seconds}` gives an effect's minimum, maximum, mean and changes a second without Play;
  `sample_probe: {position | entity}` the probes' light there for six normals and the probes weighed in;
  `sample_lightmap: {entity, position | uv}` a receiver's baked texel (indirect light, sky visibility,
  each Mixed light's coverage and bounce).
- `apply_light_preset {preset?, entity?, position?}`: lists the presets, applies one, or creates its
  light.
- `set_properties` and `get_entity` reach every field (Mesh `lightProbeUsage`, Reflection Probe `mode:
  "baked"`, the Light Probe Group, a material's `emissionGI`); `set_scene_camera` takes the draw modes
  (`baked_shadow_mask`, `lightmap_texel_density`, `baked_bounce`, `light_probes`); `screenshot` reports
  `baked_lighting_stale` when a light in view needs a bake; `set_texture_import_settings` takes
  `convolution` (`none`, `specular`) for a cube.

Examples: `tools/fixtures/lighting/room` (a two-light room with its bake) and
`tools/fixtures/lighting/bench` (the performance bench's scene, `tools/performance/baked_lighting_bench.py`).
