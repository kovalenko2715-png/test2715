# S105 — Baked dynamic lighting: light effects, Mixed lights, light patterns and bounce light

**Wave / Depends on.** Rendering (spec-first). It builds on S10 (shadow slots, the static cache),
S57 (the light records, `lightShadowD`), S53 (the model cook), S06 (jobs), S04 (asset identity),
S03 (atomic writes), S08 (reflection), S56 (device tiers), S99 (job estimates, screenshot
findings), S101 (fog lights) and S31 (the MCP budget). No other spec depends on it.

**Owner area.**
- `engine/core/lighting/` (new): `LightEffects.*`, `LightPresets.*`, `BakedLightingData.*`,
  `BakedLightingRuntime.*`.
- `engine/core/component/LightComponent.h`, `MeshComponent.h`, `engine/core/SceneSettings.h`.
- `engine/core/subsystem/RenderSystem*.cpp`, `MeshSystem.cpp` (the primitives' second UV set).
- `engine/shaderlib/includes/lights.glsl`, `baked_lighting.glsl` (new), `light_patterns.glsl`
  (new), `mesh.vert`, `mesh.frag`, `volumetric_fog.frag`.
- `engine/core/picking/MeshBvh.*` (an any-hit query).
- `editor/lighting/` : `LightBaker.*`, `LightBakeEditor.*`, `LightBakeFindings.*`,
  `LightingWindow.*`; `editor/model/` (Generate Lightmap UVs); `libs/xatlas` (new, vendored).
- `editor/mcp/tools/LightingTools.cpp` (new), `docs/mcp/guide/lighting.md`,
  `docs/baked-lighting.md` (new).

**Origin.** Dynamic Lighting by Henry de Jongh (github.com/Henry00IS/DynamicLighting, MIT, read at
commit `e2a51ad`), a Unity package that modernises the lighting of Unreal Gold and Unreal
Tournament. §4 says what is taken. The data layout, the baker and the shaders are ours; the effect
names, the light pattern math and the preset values are adapted and credited (R88).

## 1. Goal

A level with thirty torches cannot have thirty shadowed lights today: four point lights can cast
shadows at once on every tier, and the rest shine through walls. This spec lets every static
point and spot light keep a shadow at almost no run-time cost. The editor ray-traces, once, what
each light can see, and the game multiplies that stored answer into the light it still evaluates
per pixel. So a baked light can change colour, dim, flicker, strobe, sweep a beam or light a
cookie every frame with correct shadows and no rebake. The same bake stores one bounce of each
light, so a flickering candle also flickers the glow on the ceiling. People get a Mode row, an
effect menu, presets and a Lighting window; agents get the same through three tools that report
in numbers what is baked, what is stale and why.

## 2. Scope

**In scope**

- **Light effects**: 14 animated intensity effects (Candle, Fire, Strobe, Lightning, …) on any
  light, as fields of the Light component. They need no bake.
- **Light presets**: 23 built-in looks that set a few Light fields in one step.
- **Mixed lights**: a Mode on point and spot lights. A Mixed light is evaluated at run time and
  takes its shadows from static geometry out of a baked shadow mask.
- **Contributors**: a per-mesh "Contribute Baked Lighting" switch and "Scale In Lightmap".
- **Lightmap UVs**: "Generate Lightmap UVs" in the model import settings, and a second UV set
  on the built-in primitives.
- **The bake**: an editor job that ray-traces the masks on the CPU, with preview and final
  quality, cancel, progress, an estimate, a report and incremental rebakes of changed lights.
- **The `.lightbake` asset**: one per scene, cooked into every export target.
- **Staleness**: the editor knows which lights and meshes changed since the bake and says why.
- **Moving objects**: characters and other non-lightmapped meshes are shadowed from Mixed
  lights through small baked depth tiles; moving casters cast onto baked surfaces through S10
  slots that draw only them.
- **Light patterns**: 8 per-pixel animated shapes (Rotor, Wave, Disco, Water Shimmer, …).
- **Bounce light**: one baked diffuse bounce per Mixed light, scaled at run time by the light's
  current colour and intensity.
- **Editor**: Light, Mesh and model-import rows, a Lighting window, three Scene view draw modes,
  gizmo badges, a preset menu.
- **Agents**: a `lighting` tool group with `bake_lighting`, `get_lighting_info` and
  `apply_light_preset`; findings with fixes; a screenshot finding; Lua; guide and eval cases.

**Out of scope**

- Ray tracing at run time, DDGI and probe volumes (do-not-copy list, `docs/specs/README.md`).
  This spec ray-traces only in the editor, on the CPU, as V1's `bake_ao` already does.
- Upstream's per-polygon data in compute buffers, its shader family, its custom render pipeline,
  its realtime cube-array shadows, its cookie array and its analytic fog volumes. S10, S12,
  S101, spot masks and IES profiles already cover what those do.
- Mixed **Directional** and **Area** lights. The sun keeps S10's cascades and static cache.
- Fully baked lights (no run-time evaluation), and baked direct colour lightmaps.
- More than one bounce, coloured bounce from the hit surface's texture, and bounce on moving
  objects. A moving object keeps the scene's ambient light.
- Light probes for moving objects.
- Coloured or partial shadows from blended transparent materials. Alpha-tested materials do
  cast baked shadows (R19).
- Baking in a player, and baking in Play mode.
- Auto Generate (rebaking on every edit). Rebakes are asked for.
- Mip maps for the masks.
- Lightmapping terrain, foliage, tilemaps, voxel volumes, spline extrusions and manually
  instanced meshes. They take the moving-object path (R38).

**Anti-goals**

- A scene with no Mixed light, effect or pattern must not gain a pass, a texture binding, a
  uniform, a shader variant or a file in the export.
- A stored shadow must never be shown for a light or a mesh it no longer matches. When in doubt
  the light draws as a Realtime light and the editor says so.
- A bake must never leave a scene with less lighting data than it started with, unless the user
  asked to clear it.

## 3. Current state (read on `main` 3f86234104)

- **`LightComponent`** (`engine/core/component/LightComponent.h:67-225`).
  - Types are Directional, Point, Spot and Area (`:30-36`). There is no realtime/baked mode.
  - Spot lights have a mask texture in a 6-tile atlas (`:107-114`, `Engine.h:33`) and all lights
    an IES profile (`:155`).
  - Shadow fields: `shadows`, `softShadows`, `shadowStrength`, `shadowSourceRadius`,
    `shadowUpdateMode` (`:171-187`).
  - `resolvedIntensity` (`:91`) is the photometric result, kept off the frame path (S11 R14).
  - Nothing animates a light but animation clips and Lua writes to `intensity` and `color`
    (`animation/PropertyBindings.cpp:678-683`, `script/binding/GameObjectClassesLua.cpp:2168-2184`).
- **Shadowed light caps.**
  - 9 projective slots shared by the sun's cascades and spot lights, and 24 point faces, which
    is 4 shadowed point lights on every tier (`Engine.h:65-85`).
  - Low gives point faces 256², Medium and up 512², inside 16, 48 and 192 MB
    (`render/shadow/ShadowTiers.cpp:19-23`).
  - A light that loses the slot plan draws unshadowed (`shadow/ShadowSlotPlanner.h:63-77`).
- **How lights reach a pixel.**
  - Light Mode is Per Object on Low (Android, iOS) and Tiled on Medium and up
    (`render/LightingTiers.h:12-24`).
  - Per Object ranks lights per mesh on the CPU, keeps 4, 8 or 16 and folds the rest into SH
    (`subsystem/RenderSystem.cpp:2365-2454`, `Engine.h:28`).
  - Tiled lists up to 32 lights a tile and 256 a view in one RGBA32F texture
    (`render/TiledLights.h:35-40`).
  - A light's record is four vectors; `spot_shadow.w` packs its shadow slot, mask tile,
    occlusion bits and IES band, with bits 22 and 23 free (`includes/lights.glsl:70-72`,
    `:209-223`). A records form reads them from `u_lightRecords` (`:128-153`, `:205`, `:269`).
  - The lit loop is `mesh.frag:583-640`. Every shadow term enters through `lightShadowD`
    (`lights.glsl:495-501`), where S57's capsule and contact occlusion already multiply in.
  - That call is compiled only under `USE_SHADOWS` (`mesh.frag:577`), which a scene has only
    when some light has `shadows` on.
  - The records keep a fixed layout: 4 texels a light in `u_lightRecords` (`lights.glsl:269`)
    and 5 in the Tiled texture (`TiledLights.h:39`). Both are built once a frame and shared by
    every variant. S57 added its capsules as rows after the lights' (`lights.glsl:92-98`).
- **Binding and variant budgets.**
  - A program may bind 16 fragment textures and 16 samplers over both stages; GLES3 allows 224
    fragment uniform vectors (`shader/ShaderVariantCompiler.cpp:1305-1331`).
  - A variant past the limits is rebuilt without, in order, the PCSS raw view, spot masks, 2D
    shadows and light profiles (`:1896-1930`).
  - MESH property bits 0 to 59 are taken; 60 to 63 are free (`pool/ShaderPool.cpp:976-977`).
- **A second UV set already flows end to end.**
  - glTF `TEXCOORD_1` becomes `AttributeType::TEXCOORD2` (`MeshSystem.cpp:6082`), FBX's second
    set is kept (`editor/util/GlbBuilder.cpp:1022`), `MeshComponent::hasTexCoord2`
    (`MeshComponent.h:420`), the `Uv2` bit and `v_uv2` (`mesh.frag:47-49`).
  - `mesh.vert:351-358` rewrites `v_uv2` with the sprite rect and with
    `InstancedMeshComponent`'s `i_textureRect`.
  - The cook stores a UV set in [0,1] as 16-bit normalised integers rounded to the level's
    bits (`editor/model/ModelCooker.cpp:990-1003`).
  - A texture transform can name any UV set (`engine/core/subsystem/GltfNormalize.cpp:854-912`).
  - LODs are index ranges over one vertex buffer, so a UV set survives them.
  - The built-in primitives have one UV set (`MeshSystem.cpp:4487-5132`).
  - No UV unwrapper is vendored (`libs/`, `engine/libs/`).
- **No baked lighting exists.**
  - There is no lightmap, light probe or shadow mask in `engine/core/render` or the components.
  - S99 lists "baked GI, lightmaps and probe volumes" as out of scope (`S99:33`); S55 reserves a
    per-instance lightmap index (`S55:63`, `:182`).
- **No static flag exists.** `MeshComponent::staticShadowCaster` (`MeshComponent.h:674`) only
  feeds S10's cache.
  - Shadow slots choose their casters by a static or dynamic mask keyed on that flag
    (`RenderSystemShadows.cpp:1750-1834`).
  - A slot request carries no "is a caster in range" input (`shadow/ShadowSlotPlanner.h:21-29`).
- **Auto-instancing** needs ten free vertex attributes of sixteen
  (`RenderSystem.cpp:9143-9151`). A mesh with tangents, two UV sets and vertex colours has
  none to spare, and an instance has two unused floats (`includes/object_params.glsl:16-26`).
- **Fog lights** take their shadow from the light's S10 slot, one tap a step, when the light
  casts shadows and light shafts are on (`volumetric_fog.frag:5-9`, `:115-128`). The fog pass
  has its own shader type and uniform block; its `lightSpot.w` is unused.
- **Identity.** A scene file stores entity numbers and nothing else names an object across
  sessions. NavMesh assets are found through the surface's entity
  (`editor/navigation/NavigationEditor.cpp:91-92`).
- **CPU ray casting exists.**
  - `MeshBvh` (`engine/core/picking/MeshBvh.h:96-187`) is an 8-wide binned-SAH tree with AVX2,
    NEON and scalar paths that give the same hits. It has closest-hit and all-hits, no any-hit.
  - V1's AO bake casts rays through it on jobs, with a cancel flag and a progress callback
    (`engine/core/vertexcolor/VertexColorBake.cpp:511-576`, `VertexColorOps.h:225-231`).
  - `SceneBvhTree` and `MeshRaycast` are main-thread only.
- **The NavMesh bake is the end-to-end template** (`editor/navigation/NavigationEditor.h:6-15`,
  `:58-74`, `:146`): a main-thread snapshot, a Background job, a landing in `update()`, an atomic
  write to `assets/<scene dir>/<SceneName>/NavMesh-<Entity>.navmesh`, input hashes for dirty
  tiles, a kept last result, and `bake_navigation` as a job
  (`editor/mcp/tools/NavigationTools.cpp:256-344`, `:1622`). Its result is not undoable.
- **Editor.**
  - There is no Lighting window; `editor/lighting/` holds only the HDRI sun extraction.
  - `ViewDrawMode` has six values (`engine/core/render/ViewDrawMode.h:22-29`).
  - Lights are created from `HierarchyWindow.cpp:646-647`.
- **Agents.**
  - Lights are authored with `create_entity`, `set_properties` and `get_entity`, off the
    reflection table (`editor/reflect/components/LightingReflect.cpp:61-117`).
  - `screenshot` returns findings in a fixed order (`editor/sceneview/FrameChecks.cpp:46-47`).
  - The core tool group has 31 characters left of 99,000, and `rendering_fx` holds 11 of 12
    tools (`tools/mcp/budget.json`, `docs/mcp/TOOLS.md`).
  - `docs/mcp/guide/lighting.md` has "Setting" and "Checking" sections.

## 4. Reference (Dynamic Lighting, `Henry00IS/DynamicLighting`, MIT, commit `e2a51ad`)

Paths are relative to `AlpacaIT.DynamicLighting/`.

**Take:**

- **The idea.** Bake only what cannot change (who sees the light), and evaluate the rest per
  pixel (`Shaders/Generators/LightProcessor.cginc`, `Scripts/Core/DynamicLightingTracer.cs`).
- **The effect set and what each looks like** (`Scripts/Lighting/DynamicLightEffect.cs`,
  `Scripts/Core/LightEffects/*.cs`).
  - Improve on it: four of its effects depend on frame history and three on an unseeded global
    random generator. Ours are pure functions of time and a seed (R3).
- **The light pattern math**: Wave, Interference, Rotor, Shock, Disco, Discoball and the two
  shimmers (`Shaders/DynamicLighting.cginc:209-328`, `Shaders/Internal/Common.cginc:22-36`).
  - Improve on it: upstream mixes shape and pattern in one "type" enum. Ours keeps Point and Spot
    as the type and adds a separate Pattern.
- **The presets and their colours**
  (`AlpacaIT.DynamicLighting.Editor/Editor/Interface/SpecialLights/*.cs`).
- **Single bounce per light as a grey factor**, so the run-time colour drives it
  (`DynamicLightingTracer.cs:759-785`, `:894-922`).
  - Improve on it: upstream gathers from a GPU cube rendered at the light, blurs across UV
    charts, and uses unseeded samples. Ours gathers with CPU rays, denoises inside a chart and
    is deterministic (R48).
- **Dropping a light from a surface it never reaches** (`DynamicLightingTracer.cs:931`). Ours
  stores it per mesh and uses it in the light selection (R32).
- **Authoring conveniences**: a quick preview bake, a post-bake memory summary, state badges on
  light gizmos, a red gizmo for an invalid cone, fields shown only when they apply.

**Do not take:**

- The `StructuredBuffer` and `SV_PrimitiveID` data path (no SSBOs; no primitive id on
  GLES3/WebGL2), the per-polygon bit masks, the GPU light BVH and the distance cubes.
- The 400-read "High" filter. A hardware-filtered 8-bit mask replaces every quality level.
- Baking against physics colliders, blocking the editor, deleting the old bake before starting,
  and writing a partial result on cancel.
- A moved baked light silently losing its shadows with no report.
- Channel 32 as "realtime", the hidden "new lights use bounce" preference, the far point light
  as a fake Directional light, the timestep field named a frequency.
- **Code with unclear licences inside the package**: the software bilinear filter and the hash
  after Shadertoy `4sBSRK` and `Xt23Ry`, the Unity forum snippets (`snap_direction`,
  `nearest_point_on_finite_line`), the gamedev.net cube lookup in `PhotonCube.cs`, and the
  learnopengl PBR code. Implementers write these parts from the math and do not open those
  functions. Unity's `Mathf.PerlinNoise` is not in the package; ours use `engine/core/noise`.

## 5. Requirements

### Functional: light effects

- **R1** `LightComponent` gains, all optional and omitted when default:
  - `effect` (`LightEffect`, default `NONE`);
  - `effectSpeed` (float, default 1; a multiplier on the effect's own rate; negative is refused);
  - `effectMinimum` (float 0..1, default 0.25; the lowest multiplier the effect reaches);
  - `effectPhase` (float 0..1, default 0; an offset into the effect's cycle or noise);
  - `effectRate` (float 1..120 Hz, default 30; the steps a second of the stepped effects);
  - `effectSeed` (uint32, default 0; 0 derives the seed from the light's entity number, so
    two copies of a light do not move in step).
- **R2** `LightEffect` is stored as an int, append only:

  | Value | What it does | Reads |
  |---|---|---|
  | `NONE` | 1 | none |
  | `PULSE` | a sine between Minimum and 1 | Speed, Minimum, Phase |
  | `FLICKER` | each step: Minimum with probability ½, else a random level above it | Rate, Minimum, Seed |
  | `RANDOM` | each step: a random level | Rate, Minimum, Seed |
  | `STROBE` | alternates Minimum and 1 each step | Rate, Minimum, Phase |
  | `CANDLE` | smooth three-layer noise with rare gusts | Speed, Minimum, Phase, Seed |
  | `FIRE` | faster noise with bursts | Speed, Minimum, Phase, Seed |
  | `GENERATOR` | steady, with smooth random dips | Speed, Minimum, Phase, Seed |
  | `LIGHTNING` | near Minimum, with random bright flashes that decay | Speed, Minimum, Seed |
  | `PULSAR` | dim, with sharp periodic bursts | Speed, Minimum, Phase |
  | `FLUORESCENT_STARTER` | a 3.3 s cycle: 50 Hz ignition flicker, steady, fade | Speed, Minimum, Phase |
  | `FLUORESCENT_CLICKER` | a 6 s cycle of glow-starter flashes, then steady | Speed, Minimum, Phase |
  | `FLUORESCENT_RANDOM` | a broken tube: random runs of the two above and steady | Speed, Minimum, Seed |
  | `CLOUDY` | mostly 1, with slow dips | Speed, Minimum, Phase, Seed |
  | `OVERCAST` | slow layered dimming | Speed, Minimum, Phase, Seed |

- **R3** An effect is a pure function:
  `LightEffects::evaluate(effect, params, seed, seconds)` returns a multiplier in
  [`effectMinimum`, 1].
  - The same inputs give the same value on every platform to within 1e-4.
  - It keeps no state between frames, so the result does not depend on the frame rate, and any
    time can be evaluated in any order.
  - Stepped effects (`FLICKER`, `RANDOM`, `STROBE`) hold their value for `1 / effectRate`
    seconds.
- **R4** The time is the scene's game time: it follows the time scale and stops while the game
  is paused. In edit mode it is 0, unless the Lighting window's Preview Effects is on (R66).
- **R5** The multiplier scales the light's intensity after the photometric resolve and before
  the upload.
  - It reaches everything the intensity reaches: direct light, vertex lights, lights folded into
    SH, fog scattering and bounce light (R49).
  - It is never written back to `intensity`, never saved, and does not make a bake stale, redraw
    a shadow map or invalidate S10's static cache.
  - `Light.effectValue` (R79) reads the current multiplier.
- **R6** Works on every light type and in both bake modes.

### Functional: light presets

- **R7** `LightPresets` is a built-in table: id, name, description, the fields it sets, and
  the milestone its fields need. The ids:
  - M1: `candle`, `fire`, `flicker`, `random`, `strobe`, `pulse`, `pulsar`, `generator`,
    `lightning`, `fluorescent_starter`, `fluorescent_clicker`, `fluorescent_random`, `cloudy`,
    `overcast`;
  - M3: `wave`, `interference`, `rotor`, `shock`, `disco`, `discoball`,
    `rotary_warning_light`, `water_shimmer`, `fire_shimmer`.
- **R8** A preset sets only the fields it lists; every other field keeps its value.
  - Effect, pattern and colour values follow upstream's presets (candle `(0.851, 0.6, 0.357)`,
    lightning `(0.886, 0.424, 1)` with Minimum 0, rotary warning light `(1, 0.5, 0)` with
    Rotor, frequency 2, speed 2, centre −0.02, and so on).
  - Range and intensity are re-tuned for our falloff and units, and a preset sets them only
    when it creates the light (R9).
- **R9** A preset can be applied to an existing light, or create one.
  - Created lights are Point lights named after the preset (`Candle Light`), except
    `rotary_warning_light` and `discoball`, which also set their rotation and cone.
  - Either way it is one undoable step.
  - A preset whose milestone has not landed is not listed.

### Functional: Mixed lights and contributors

- **R10** `LightComponent::bakeMode` (`LightBakeMode`: `REALTIME`, `MIXED`; default `REALTIME`;
  stored as an int, append only). The Inspector labels it **Mode**.
  - `MIXED` is accepted on Point and Spot lights. On Directional and Area lights the row is
    disabled, and a write is refused with an error that names the two types that take it.
  - Changing a light's type to one that cannot be Mixed sets the mode back to `REALTIME` in the
    same undo step.
- **R11** A Mixed light's **bake inputs** are its world position, its `range`,
  `softShadows` with `shadowSourceRadius`, and `bakeBounce` (R45). With `bakeBounce` on, a Spot
  light's direction and outer cone are bake inputs too.
  - Everything else is free at run time with no rebake: colour, colour temperature, intensity
    and unit, spot mask, IES profile, `enabled`, `shadowStrength`, `cullingMask`, the effect,
    the pattern, `indirectMultiplier`, `bounceTint`, and the cone angles and rotation of a
    light without `bakeBounce`.
  - A position within 1 cm of the baked one, and a `range` at or under the baked one, count as
    unchanged.
- **R12** A Mixed light is in one `LightBakeState`:
  - `NOT_BAKED`: the scene's bake has no entry for it;
  - `BAKED`: it has an entry, its bake inputs are unchanged (R11), and no contributor within
    its range changed (R30);
  - `STALE`: it has an entry, and a bake input or such a contributor changed;
  - `OVERFLOW`: the bake found no free channel for it (R22).
  - A Realtime light's state is `NONE`.
  - The editor works the state out by R30. A player takes it from the cook (R86) and from the
    guards of R35; it computes no hashes.
- **R13** Only a `BAKED` light samples baked data. In every other state the light draws exactly
  as a Realtime light does today: its `shadows` flag asks S10 for a slot that draws every
  caster. The editor and an exported game agree on which lights are baked (R86).
- **R14** `MeshComponent` gains `contributeBakedLighting` (bool, default false) and
  `lightmapScale` (float 0.01..16, default 1; the Inspector labels it **Scale In Lightmap**).
  A contributor:
  - **occludes** in the bake when `castShadows` is on;
  - **receives** baked masks when `receiveShadows` is on and it has a valid lightmap UV set
    (R15). Otherwise it takes the moving-object path (R38).
- **R15** A contributor's lightmap UV set is its mesh's second UV set. It is **valid** when
  every triangle lies inside [0,1]² and no two triangles overlap. It comes from:
  - the model file's own second set, used as it is. Nothing changes in how any other mesh or
    material uses a second UV set;
  - **Generate Lightmap UVs** (`ModelSettingValues::generateLightmapUVs`, optional bool, default
    off) in the model import settings: the cook unwraps each mesh with xatlas and writes the
    result as `TEXCOORD_1`, replacing a set the file had. It is refused, with an error that
    names the material, for a model one of whose materials samples the second set;
  - the built-in primitives (R16).
- **R16** Plane, Grid, Wall, Box, Sphere, Cylinder, Capsule and Torus generate a valid lightmap
  UV set with at least 2 texels of padding between charts at 64² when
  `contributeBakedLighting` is on. With it off their vertex layout is unchanged.
- **R17** The texels a target samples are the texels the bake wrote.
  - A generated set (R15) is stored with 16 bits in every platform family and compression
    level, is identical in every family, and no texture transform claims it.
  - For a file's own set the cook's existing rules hold, and the receiver's square (R20) is
    capped at a quarter of the set's quantisation levels in the coarsest family, so one step
    is under a quarter of a texel.

### Functional: the bake

- **R18** A bake covers one scene, runs only in the editor and only in edit mode.
  - The main thread snapshots lights, contributors and settings into an immutable input. The
    work runs on the Background lane. The editor keeps drawing.
  - The result lands on the main thread in the editor's update.
  - It needs no GPU, so it runs in a headless editor.
- **R19** Occlusion is traced on the CPU against the triangles of occluding contributors.
  - Hits are double sided, and a ray stops at the first hit.
  - An alpha-tested material is tested against its cutoff with the base colour's alpha at the
    hit. A blended material does not occlude.
  - The ray offset scales with the texel's world size, not a fixed distance.
  - Physics colliders play no part.
- **R20** Each receiver gets a square of the atlas of
  `clamp(ceil(texelsPerMeter × sqrt(world area) × lightmapScale), 4, maxAtlasSize − 4)` texels,
  with 2 texels of padding on each side.
  - Pages are squares of one power-of-two size up to `maxAtlasSize`, at most 8 pages.
  - Packing happens before any ray is cast. If the receivers do not fit, the bake fails at once
    with `atlas_full` and the largest `texels_per_meter` that would fit.
- **R21** For each receiver texel and each Mixed light within range, the bake stores the
  **coverage**: the fraction of `samples` rays that reach the light, in 8 bits.
  - Sample positions are stratified inside the texel, and aim at points on a disc of
    `shadowSourceRadius` facing the texel when `softShadows` is on, else at the light's centre.
  - `samples` is 16 at final quality and 1 at preview quality.
  - Texels no triangle covers take the value of the nearest covered texel of the same chart,
    out to the padding.
- **R22** Lights share mask channels. Two Mixed lights need different channels only when some
  receiver texel lies within the range of both.
  - Channels are assigned greedily in a fixed order: larger range first, then the entity
    number.
  - At most `maskChannels` (4, 8, 12 or 16; default 8) lights may overlap at a texel.
  - A light that finds no channel becomes `OVERFLOW`. The finding names it, the lights it
    collided with and a world position where they overlap.
- **R23** For each receiver the bake stores the Mixed lights that reach it and, per light, the
  mean coverage over the receiver's texels in 8 bits. A light whose coverage is 0 everywhere on
  a receiver is not in its list.
- **R24** The bake is deterministic: the same input and editor build give a byte-identical
  `.lightbake`, whatever the worker count.
- **R25** Modes:
  - `full`: everything;
  - `dirty` (the default): when only lights changed, it re-traces the stale lights and keeps
    the atlas and every other light's data; when a contributor or a setting changed, it runs a
    full bake. The result says which it did and why;
  - `clear`: removes the scene's `.lightbake` and its reference.
- **R26** Quality:
  - `final`: 16 samples and bounce light;
  - `preview`: 1 sample and no bounce light. The data is marked preview, and
    `get_lighting_info` and the Lighting window say so until a final bake replaces it.
  - Both write the depth tiles (R37).
- **R27** The scene keeps its previous `.lightbake` until a bake succeeds. A cancelled or failed
  bake changes nothing on disk or in the scene.
- **R28** A bake reports progress by phase (collect, pack, direct, depth tiles, bounce, write)
  with a fraction, carries a time estimate at submit (S99 R13), and ends with a report:
  - lights baked, stale lights re-traced, overflowed lights;
  - receivers, texels, pages and page size, channels used of the maximum;
  - bytes in memory per platform family, bytes on disk;
  - rays cast and seconds per phase;
  - the findings of R52.
- **R29** Landing writes the file through `io::writeFileAtomic` to
  `assets/<scene dir>/<SceneName>/LightBake-<SceneName>.lightbake`, imports it for its GUID,
  sets the scene's reference and marks the scene modified. A bake result is not an undo step,
  like a NavMesh bake. A failed bake logs one Console error and keeps its result for the
  session.
- **R30** Staleness.
  - **Lights.** The file stores each light's bake inputs, and a light is compared with them by
    R11's rule.
  - **Contributors and settings.** The file's editor-only part stores a hash of each
    contributor's inputs (world transform, mesh revision, lightmap UV revision, the two
    contributor fields, `castShadows`, `receiveShadows`, the material's alpha mode and cutoff)
    and of the bake settings.
  - The editor compares them at most once a second, and on demand for a tool call.
  - A changed, added or removed contributor makes stale every light whose range reaches its
    bounds. A changed setting makes every light stale.
  - Each stale light carries its reasons: `light_moved`, `light_range`, `light_source_radius`,
    `light_bounce`, `light_rotated`, `mesh_moved`, `mesh_changed`, `mesh_added`,
    `mesh_removed`, `settings_changed`.

### Functional: run time, lightmapped receivers

- **R31** A scene's baked data loads with the scene and unloads with it. The masks and bounce
  layers are one RGBA8 2D array texture, bilinear, clamped, without mips: the mask layers of
  every page first, then the bounce layers.
- **R32** Light selection uses the bake.
  - In Per Object mode a receiver never selects a `BAKED` light that is not in its list (R23).
  - A `BAKED` light folded into SH on a receiver is scaled by that receiver's mean coverage.
- **R33** A receiver samples each mask layer its page uses once per fragment, before the light
  loop, with an explicit level of detail. For each `BAKED` light the **baked term** is
  `mix(1, coverage of its channel, shadowStrength)`.
  - The light's shadow is the minimum of the baked term and its shadow-map term when it has
    one, times the capsule and contact terms as today.
  - The baked term does not need `USE_SHADOWS`: a scene with no shadow-casting light shows
    baked shadows and binds no shadow atlas.
  - Every Lit and library shader inherits it through the light loop of `includes/lights.glsl`.
- **R34** The receiver's place in the atlas (first layer, scale, offset) is per-draw data. The
  lightmap coordinate has its own varying, taken from the second UV set before the sprite rect
  and the instance rect are applied, so neither touches it.
  - A baked receiver is not auto-instanced. S55 leaves a draw unbatched when instance data
    cannot express its lightmap, and no attribute is left for it (§3). The bake report counts
    the receivers.
- **R35** Guards at run time, checked on change and not per frame:
  - a `BAKED` light whose position is more than 1 cm from the baked one, or whose range exceeds
    the baked one, draws as a Realtime light until it is back (R13);
  - a receiver whose world transform differs from the baked one stops sampling the masks and
    takes the moving-object path until it is back;
  - a light whose `bakeMode` is set to `REALTIME` from script stops sampling at once.
- **R36** All LODs of a receiver use the masks: they share its vertex buffer.

### Functional: run time, moving objects

- **R37** For each `BAKED` light the bake also stores a **depth tile**: an octahedral map of
  the distance from the light to the nearest occluder, as a fraction of the baked range.
  - A tile is `depthTileSize` texels square (32, 64 or 128; default 64) with a border that
    wraps the octahedral edges.
  - Tiles live in one R16F atlas of at most 2048². When they do not all fit, the lights with
    the largest range keep theirs, and the rest raise `depth_tile_overflow`.
- **R38** A lit mesh that is not a baked receiver (skinned, morphed, vertex animated, instanced
  by hand, foliage, terrain, a contributor without lightmap UVs, a receiver that moved) takes
  its shadow from a `BAKED` light out of the light's depth tile: one compare on the Low tier,
  four compares blended bilinearly on Medium and up, with a slope-scaled bias and
  `shadowStrength`.
  - A `BAKED` light without a tile (`depth_tile_overflow`) shadows such a mesh as a Realtime
    light does: only through its S10 slot, which then draws every caster.
- **R39** A `BAKED` light that has a depth tile and `shadows` on asks S10 for a slot only while a
  shadow-casting mesh that is not a contributor is within its range.
  - That slot's passes draw only meshes that are not contributors, and it keeps no static
    layer.
  - The light's shadow is the minimum of the baked term (R33, R38) and the slot's term.
  - With no such mesh in range the light holds no slot and issues no shadow draw.
  - S10 gains what this needs: a contributor flag beside `isStatic` in the caster registry, a
    "not contributors" caster set for a slot, and a per-light reach test that feeds the slot
    request.
- **R40** A fog light (S101 R13) that is a `BAKED` light with a depth tile takes its shadow in
  the fog from the tile, one compare a step, whenever light shafts are on, with Dynamic
  Shadows on or off.
  - The fog pass gets the tile in its own light record, and binds the depth atlas only in a
    frame where such a light is selected.
  - So a Mixed light does not scatter through walls, and losing its slot by R39 costs the fog
    nothing.

### Functional: light patterns

- **R41** `LightComponent` gains, all optional and omitted when default: `pattern`
  (`LightPattern`, default `NONE`, stored as an int, append only), `patternSpeed` (default 1;
  negative reverses), `patternFrequency` (≥ 0, default 1), `patternPhase` (0..1, default 0),
  `rotorCenter` (−1..1, default 0.1), `discoVerticalSpeed` (default 1), `shimmerScale` (> 0,
  default 12.25) and `shimmerMinimum` (0..1, default 0.8).
- **R42** The patterns, each a factor in [0,1] on the light's radiance at a pixel:

  | Value | What it does | Reads |
  |---|---|---|
  | `WAVE` | rings moving out from the light | Speed, Frequency, Phase |
  | `INTERFERENCE` | bands moving along the light's up axis | Speed, Frequency, Phase |
  | `ROTOR` | fan blades sweeping around the up axis | Speed, Frequency, Phase, `rotorCenter` |
  | `SHOCK` | a pulsing shell moving out | Speed, Frequency, Phase |
  | `DISCO` | spots circling the up axis and rising | Speed, Frequency, Phase, `discoVerticalSpeed` |
  | `DISCOBALL` | beams every 45°, each with the light's inner and outer cone | the cone fields |
  | `WATER_SHIMMER` | world-space blocks that change smoothly, like caustics | `shimmerScale`, `shimmerMinimum` |
  | `FIRE_SHIMMER` | the same blocks changing 30 times a second | `shimmerScale`, `shimmerMinimum` |

- **R43** A pattern is evaluated per pixel in the light loop, from the pixel's position
  relative to the light, the light's rotation and a phase. The CPU supplies
  `patternPhase + time × patternSpeed` with R4's time. It works on Point and Spot lights, in
  both bake modes, on every receiver, and needs no bake.
- **R44** Vertex-shaded lights, lights folded into SH, fog scattering and bounce light ignore
  the pattern. `DISCOBALL` is refused on a Spot light with an error that says to use a Point
  light.

### Functional: bounce light

- **R45** `LightComponent` gains `bakeBounce` (bool, default false; a bake input; used only by
  Mixed lights), `indirectMultiplier` (float ≥ 0, default 1) and `bounceTint` (linear colour,
  default white). The last two are free at run time.
- **R46** For each `BAKED` light with `bakeBounce`, the bake stores at each receiver texel the
  **bounce factor**: the diffuse irradiance that arrives after exactly one diffuse reflection
  off the contributors, for a light of unit intensity.
  - It uses the light's range attenuation, and for a Spot light its direction and outer cone.
  - The reflecting surface's albedo is the luminance of its material's base colour (the factor
    times the texture's average colour).
  - It gathers `bounceSamples` cosine-weighted rays (16 to 256, default 32) per sample point.
  - It is computed at a quarter of the mask's resolution on each axis and upsampled.
- **R47** Bounce factors are stored in 8 bits as a square root with one scale per light, in
  bounce layers of the same array texture. Lights share bounce channels by R22's rule, with
  their own cap `bounceChannels` (0, 4 or 8; default 4). A light that finds no channel keeps its
  direct light and raises `bounce_channel_overflow`.
- **R48** The gather is deterministic (R24), and its denoise never mixes texels of two UV
  charts.
- **R49** At run time a receiver adds, per `BAKED` light with a bounce channel:

  ```
  diffuse albedo × ambient occlusion × light colour × intensity × effect multiplier
      × indirectMultiplier × bounceTint × bounce factor
  ```

  - It has no specular part and no `N·L` term.
  - It follows `enabled`. It ignores the cone, the mask, the IES profile and the pattern.
  - Only baked receivers get it.

### Functional: diagnostics

- **R50** One source, `LightBakeFindings`, drives the Lighting window, the Inspector help
  boxes, `get_lighting_info`, the bake report and the screenshot finding. A finding is
  `{code, severity, entity?, message, details, fix}`; `fix` names the control and the tool call
  that resolves it.
- **R51** Findings are computed when asked for (a window is open, a tool is called), never per
  frame in a player.
- **R52** The codes:

  | Code | Severity | When |
  |---|---|---|
  | `not_baked` | warning | the scene has Mixed lights and no bake, or a light is `NOT_BAKED` |
  | `bake_stale` | warning | a light is `STALE`; `details.reasons` per R30 |
  | `bake_is_preview` | info | the data came from a preview bake |
  | `no_contributors` | error | Mixed lights exist and no mesh contributes |
  | `mesh_missing_lightmap_uv` | warning | a contributor has no second UV set |
  | `mesh_uv_overlap` | warning | a contributor's second UV set overlaps or leaves [0,1]² |
  | `contributor_can_move` | warning | a contributor has a non-static Rigidbody, an animation or a tween |
  | `channel_overflow` | error | R22 |
  | `bounce_channel_overflow` | warning | R47 |
  | `depth_tile_overflow` | warning | R37 |
  | `atlas_full` | error | R20 |
  | `memory_over_budget` | warning | R59 |
  | `texel_density_low` | info | a receiver's texel is wider than 1/8 of the distance to a light that reaches it |
  | `light_demoted` | info | in Play, a `BAKED` light or a receiver is off its baked place (R35) |
  | `variant_without_baked_lighting` | warning | R55's fallback fired for a material |
  | `effect_flash_rate` | info | `STROBE` or `FLICKER` gives more than 3 flashes a second below half brightness |

### Platform & backends

- **R53** Everything runs on GL 4.1, GLES3/WebGL2, Metal, D3D11 and Vulkan, and in every export
  target.
  - Data reaches the shader in an RGBA8 2D array texture and an R16F 2D texture only. The depth
    tiles are read at texel centres with nearest sampling, so nothing depends on float
    filtering.
  - No integer texture, primitive id, flat varying, compute shader or SSBO is used.
- **R54** A variant binds at most **one** fragment texture and one sampler for this spec: the
  array texture on a baked receiver, the depth atlas on any other mesh. A test counts the units
  of the heaviest Lit variant on GLES3.
- **R55** A variant still past the bind limits is rebuilt without this spec's texture, as the
  last step of the existing fallback chain. Its Mixed lights then light it unshadowed, and
  `variant_without_baked_lighting` names the material.
- **R56** Per-light data. A light with baked data or a pattern carries two more vectors:
  - one with its mask channel, bounce channel, depth tile and pattern packed in a number, and
    `indirectMultiplier × bounceTint × its bounce scale`;
  - one with the pattern's phase, frequency and two parameters.
  - The existing records keep their layout. In `u_lightRecords` and in the Tiled lights texture
    the two vectors are rows after the existing ones, written only in a frame whose scene has
    a `BAKED` light or a pattern. In the uniform-block form they are arrays that exist only in
    variants with R57's bits, and such a variant binds no texture for them.
  - The heaviest GLES3 variant stays within 224 fragment uniform vectors.
- **R57** MESH property bits: a 2-bit field at bits 60 and 61 (0 none, 1 depth tiles, 2 masks,
  3 masks and bounce) and bit 62 for patterns. Bit 63 stays free.

### Performance

Reference machines are S10's: mobile Adreno 640 / Mali-G76 at 1080p, web Iris Xe in Chrome
WebGL2 at 1080p, desktop GTX 1660 at 1440p. The bench scene is
`tools/fixtures/lighting/bench.scene`: 32 Mixed point and spot lights of which at most 8
overlap, 4 with bounce, 200 contributors, 1,000,000 receiver texels, 100,000 occluder
triangles, and 10 skinned characters.

- **R58** Zero cost when unused.
  - A scene without a `.lightbake`, a Mixed light, an effect or a pattern draws the same passes,
    binds the same textures, uploads the same uniforms and compiles the same variants as on
    `main`. Every existing golden is unchanged.
  - An export of such a project contains no S105 variant, texture or file.
  - The effect step does not run when no light has an effect.
- **R59** Memory. The bake reports the array texture and the depth atlas in bytes per platform
  family, and raises `memory_over_budget` over 16 MB on Android and iOS, 32 MB on the web and
  96 MB on desktop. The limits are warnings: the bake still lands.
- **R60** GPU, full-screen baked receivers, added over the same scene with Realtime unshadowed
  lights:

  | | Low (Android, iOS) | Medium (Web) | High (desktop) |
  |---|---|---|---|
  | Masks, 8 channels | ≤ 0.15 ms | ≤ 0.15 ms | ≤ 0.05 ms |
  | Masks and 4 bounce channels | ≤ 0.25 ms | ≤ 0.25 ms | ≤ 0.08 ms |
  | 4 patterned lights | ≤ 0.10 ms | ≤ 0.10 ms | ≤ 0.04 ms |
  | Depth tiles, a quarter of the screen, 4 Mixed lights | ≤ 0.30 ms | ≤ 0.40 ms | ≤ 0.10 ms |

- **R61** CPU per frame, bench scene:
  - effects for 256 lights: ≤ 0.02 ms desktop, ≤ 0.05 ms mobile;
  - baked data adds ≤ 0.02 ms to light selection for 2,000 meshes;
  - R35's guards cost nothing in a frame where no light or receiver moved.
- **R62** Loading the bench scene's `.lightbake` adds ≤ 60 ms on desktop and ≤ 250 ms on the
  mobile reference, off the main thread except the texture upload.
- **R63** Bake wall time, bench scene, on 8 desktop cores:
  - preview: ≤ 5 s;
  - final without bounce: ≤ 30 s;
  - final with bounce at 32 samples: ≤ 90 s;
  - a `dirty` bake after moving one light: ≤ 3 s;
  - peak memory: ≤ 2 GB.
  - The editor's frame time stays under 33 ms during a bake.
- **R64** A Mixed light with `shadows` on and no moving caster in range issues zero shadow draw
  calls (R39).

### Editor UX (human)

- **R65** **Light Inspector.**
  - A **Mode** row (Realtime, Mixed) under Type.
  - When Mixed, a status line: "Baked", "Not baked", "Needs a bake: moved 0.4 m since the
    bake", "No free shadow mask channel", with a **Bake** button that runs a `dirty` bake.
  - An **Effect** group: Effect, then only the rows R2 says the effect reads.
  - A **Pattern** group: Pattern, then only the rows R42 says the pattern reads.
  - A **Bounce** group, shown when Mixed: Bake Bounce, Indirect Multiplier, Bounce Tint.
  - When Mixed, the Shadows checkbox reads **Dynamic Shadows**, with a tooltip saying static
    shadows come from the bake.
  - Rows that need a rebake carry "(needs a bake)" in their tooltip.
  - Every edit is undoable, and multi-edit works.
- **R66** **Lighting window** (Window > Rendering > Lighting).
  - **Settings** (stored in the scene, undoable): Texels Per Meter, Max Atlas Size, Mask
    Channels, Bounce Channels, Bounce Samples, Depth Tile Size.
  - **Generate Lighting** (a `dirty` final bake), with a menu: Bake Preview, Bake Everything,
    Clear Baked Data (asks first). While a bake runs: the phase, a progress bar and **Cancel**.
  - **Status**: when it was baked, preview or final, the report's numbers, memory per platform.
  - **Findings**: the list of R52. A click selects the entity; a finding with a one-step fix
    has a **Fix** button that runs it as an undoable edit.
  - **Preview Effects**: an editor-only toggle, not saved, that runs effect and pattern time in
    edit mode.
- **R67** **Mesh Inspector**: a **Lighting** group with Contribute Baked Lighting and Scale In
  Lightmap. A contributor without lightmap UVs shows a help box with a **Fix** button: it turns
  on Generate Lightmap UVs for a model, and does nothing else for a mesh type that cannot have
  them, where the text says the mesh will occlude and be lit as a moving object.
- **R68** **Model import settings**: a **Generate Lightmap UVs** checkbox, with the usual
  per-model and project-default levels.
- **R69** **Scene view draw modes**, appended to `ViewDrawMode`:
  - **Baked Shadow Mask**: receivers in grey by coverage; with a Mixed light selected, that
    light's coverage; meshes that do not receive are hatched;
  - **Lightmap Texel Density**: a checker one texel wide, tinted from blue (dense) to red
    (sparse);
  - **Baked Bounce**: the summed bounce light alone.
- **R70** **Gizmos and Hierarchy.** A Mixed light's icon carries a badge for its state
  (stale, overflow, not baked) and small marks for an effect, a pattern and bounce. A Spot
  light whose inner cone exceeds its outer cone draws its cone red.
- **R71** **Creation.** GameObject > Light > Presets lists R7's presets. The light is placed
  0.25 m off the surface under the Scene view's centre, or 10 m ahead when nothing is there.
- **R72** **Status bar and Console.** A bake shows in the status bar like any job with an
  estimate. It logs one line on success (lights, texels, memory, seconds) and one error on
  failure.

### Agent UX (MCP, Lua, CLI)

- **R73** A new tool group **`lighting`** ("Baked lighting, light presets and light effect
  checks.") with three tools. Nothing is added to the core group.
- **R74** `bake_lighting {scene?, mode?, quality?, settings?, wait?, timeout_seconds?}`.
  - `mode`: `dirty` (default), `full`, `clear`. `quality`: `final` (default), `preview`.
  - `settings`: any of `texels_per_meter`, `max_atlas_size`, `mask_channels`,
    `bounce_channels`, `bounce_samples`, `depth_tile_size`. They are written to the scene as
    one undoable step before the bake.
  - It is a job: `wait` (default true), `timeout_seconds` (default 120), `job_id`, `get_job`,
    `cancel_job`, an `estimate` at submit.
  - The result is R28's report as structured content, with `ran` (`full` or `dirty`) and why.
  - `next` says how to look (`set_scene_camera` with `display.draw_mode: "baked_shadow_mask"`)
    and how to check (`get_lighting_info`).
  - It is refused in Play, and with `no_contributors` or `atlas_full` before any work, each
    with the call that fixes it.
- **R75** `get_lighting_info {scene?, lights?, sample_effect?}` returns:
  - `scene`: `baked_at`, `quality`, the settings, pages and size, channels used and maximum,
    memory per platform family, counts of lights by state;
  - `lights` (those given, else every light with a Mode of Mixed, an effect or a pattern):
    entity, type, `bake_mode`, `bake_state`, stale reasons, channel, texels reached, mean
    coverage, receivers reached, `effect`, `pattern`, bounce channel;
  - `findings`: R52, each with its fix;
  - with `sample_effect: {seconds}`: per light the effect multiplier's `min`, `max`, `mean` and
    `changes_per_second` over that span from time 0, computed without entering Play;
  - in Play: each light's current `effect_value`, and `light_demoted` findings.
- **R76** `apply_light_preset {preset?, entity?, position?, parent?}`.
  - Without `preset` it lists the presets: id, name, description and the fields each sets.
  - With `entity` it applies the preset to that light. Without, it creates the light at
    `position` (default: R71's placement).
  - The result gives the entity, the fields set and, for a Mixed light, a `next` naming
    `bake_lighting`.
  - An unknown preset errors and lists the ids.
- **R77** Existing tools, with no new listed parameters:
  - `set_properties` and `get_entity` reach every new field through reflection; enums are
    passed by name;
  - when a `set_properties` call changes a bake input of a `BAKED` light or a field of a
    contributor, its result carries `next: "bake_lighting"` and the reason. A change to a free
    field (R11) carries no such line;
  - `set_scene_camera` accepts the three draw modes of R69 in `display.draw_mode`;
  - `screenshot` gains the finding `baked_lighting_stale` when the frame shows a light that is
    `STALE`, `NOT_BAKED` or `OVERFLOW`, with `bake_lighting` as its fix. It is listed after
    `texture_missing`;
  - `set_model_import_settings` accepts `generate_lightmap_uvs`.
- **R78** Every new tool runs from the shell through `jasperengine-editor call`, in a headless
  editor, with `--wait-job`.
- **R79** Lua, on `Light`:
  - read and write: `bakeMode`, `effect`, `effectSpeed`, `effectMinimum`, `effectPhase`,
    `effectRate`, `effectSeed`, `pattern`, `patternSpeed`, `patternFrequency`, `patternPhase`,
    `rotorCenter`, `discoVerticalSpeed`, `shimmerScale`, `shimmerMinimum`,
    `indirectMultiplier`, `bounceTint`;
  - read only: `bakeState`, `effectValue`, `bakeBounce`;
  - `light:applyPreset(id)`;
  - the enums `LightBakeMode`, `LightBakeState`, `LightEffect`, `LightPattern` as namespaces.
  - On `Mesh`, read only: `contributeBakedLighting`, `lightmapScale`.
- **R80** The guide gets a `## Baked lighting` section in `docs/mcp/guide/lighting.md`: which
  edits need a bake and which do not, the order (contributors, lights, bake, check), the
  findings, and how to verify an effect in numbers. The stubs, completion data and
  `docs/mcp/guide/lua-api.md` cover R79.
- **R81** Eval cases in `tools/mcp/eval/cases.py`, each failing without the text it guards:
  - `guard_light_effect_not_script`: "make the lamp flicker like a candle" sets `effect` or
    calls `apply_light_preset`; it must not write a Lua script;
  - `control_color_needs_no_bake`: "make the candle blue" calls `set_properties` and must not
    call `bake_lighting`;
  - `bad_bake_stale_after_move`: after moving a wall, a mocked `bake_stale` leads to
    `bake_lighting`;
  - `guard_bake_job_poll`: a `bake_lighting` that is still running leads to `get_job`, with at
    most one `bake_lighting` call;
  - `bad_no_contributors`: the `no_contributors` error leads to `set_properties` with
    `contributeBakedLighting`, then one bake.

### Data & compatibility

- **R82** Every new field of `LightComponent`, `MeshComponent`, `SceneSettings` and
  `ModelSettingValues` is optional with the defaults above. No scene, asset or settings version
  is bumped, and no migration is needed. Old projects load and draw as before.
- **R83** `SceneSettings` gains `bakedLighting` (an asset reference) and the settings of R66:
  `bakeTexelsPerMeter` (1..256, default 32), `bakeMaxAtlasSize` (512, 1024, 2048 or 4096;
  default 2048), `bakeMaskChannels` (default 8), `bakeBounceChannels` (default 4),
  `bakeBounceSamples` (default 32), `bakeDepthTileSize` (default 64).
- **R84** `AssetType::LightBake` takes the next free value (42 on this `main`), `"light_bake"`,
  extension `.lightbake`, a sidecar asset with its GUID in `.meta`.
- **R85** `.lightbake` is binary with a magic and a version (§6.3). A file with a newer version
  is refused with an error that names both versions; the scene then draws as if it had no bake.
  - Lights and receivers are keyed by the entity numbers the scene file stores. A load that
    renumbers a scene's entities resolves the keys through the same map.
  - An entry whose entity is missing, or is no longer a light or a mesh, is ignored.
- **R86** Cook and export.
  - A scene's `.lightbake` ships only when the scene ships and still references it.
  - The cook writes the same layout for every target, compressed with zstd, and strips the
    editor-only parts (hashes, per-texel statistics).
  - A light that is not `BAKED` when the game is built ships without baked data, so it draws
    in the game as it does in the editor (R13). The build report lists those lights.
  - The bake report and `build_project`'s sizes count it.
- **R87** New reflected keys get rows in the `ReflectParity` goldens and the frozen asset
  reference schema; `RuntimeFields.gen.inc` is regenerated; the S64 shader lists and the
  warm-up include the variants a scene's baked lighting needs, so an exported player never
  compiles one at run time.
- **R88** Attribution. `NOTICE.md` gains a row under "Shader code ported from" for Dynamic
  Lighting (repository, commit, MIT, © Henry de Jongh) naming `LightEffects.cpp`,
  `LightPresets.cpp` and `light_patterns.glsl`. `LICENSE.dynamiclighting.txt` sits beside each
  group of files and is staged into exported games' `licenses/`. xatlas (MIT) gets its NOTICE
  row, its licence file and a `PATCHES.md` ledger in `libs/xatlas`.

## 6. Design constraints & decisions

### 6.1 Decisions

- **A UV-space atlas, not per-polygon data.** Upstream indexes compute buffers by primitive id.
  We have neither on GLES3/WebGL2, and a per-vertex triangle id would unweld every mesh, which
  breaks index-only LODs and the quantised cook. A second UV set already reaches the shader.
- **8-bit coverage, hardware filtered.** One fetch per layer serves every light on the pixel,
  where a shadow map costs 4 to 9 fetches per light. Coverage with a soft edge at 32 texels a
  metre looks better than one bit at 128, and it bakes real penumbrae from Source Radius.
- **The cap on overlapping lights is the price.** Upstream allows 32 a texel; ours is 4 a
  layer, 8 by default, 16 at most. An overflow is an error with a location, never a wrong
  shadow.
- **The baked term is its own entry in the light loop**, beside `lightShadowD` and not inside
  it, so it works without `USE_SHADOWS` and without the shadow atlases. Baked and shadow-map
  terms combine by minimum, because in M2 a slot still draws the static casters the mask
  already holds.
- **Per-light data is appended rows**, as S57 did for capsules. The records' layout, and so
  every scene without this feature, is untouched.
- **Baked receivers are not auto-instanced.** No vertex attribute is free for a per-instance
  atlas placement.
- **Identity is the scene file's entity number**, as for NavMesh data. The guards of R35 catch
  an entry that lands on the wrong object: it is not where the bake says.
- **The cook decides what a player treats as baked.** A player has no hashes; shipping a stale
  light's mask would show a shadow the editor does not.
- **One texture per variant.** Baked receivers read the array; everything else reads the depth
  atlas. Bounce shares the array, so the Lit shader's sixteenth unit is the only one at risk.
- **Fields on the Light, not new components.** One Light to inspect, set and script. The
  effect step is skipped when no light uses one.
- **Mixed means what Unity's Mixed with Shadowmask means.** The data key is `bakeMode`, because
  Project Settings > Graphics already has a "Light Mode".
- **The baker lives in the editor** (`editor/lighting/`) and adds nothing to a player. Only the
  loader, the effects and the presets are engine code.
- **`MeshBvh` gains an any-hit query.** The baker builds its own immutable top-level tree over
  the snapshot, because `SceneBvhTree` is main-thread only.
- **Bake results are derived data, not undo steps**, like NavMesh bakes. The inputs (modes,
  flags, settings) are undoable.
- **Lightmap UVs are made in the model cook**, before quantisation, because unwrapping splits
  vertices and that cannot be patched on at load.
- **Effects are closed-form.** No effect keeps state, so `get_lighting_info` can sample one
  without entering Play, and a recording is repeatable.
- **Bounce is baked per unit intensity with the attenuation inside it**, so the run-time term
  is one multiply and follows the light's colour, intensity and effect.

### 6.2 Run-time data flow

```
bake (editor)                       run time
---------------------------------   -------------------------------------------------
masks   RGBA8 array, mask layers    baked receiver: sample layers once -> coverage[ch]
bounce  RGBA8 array, bounce layers  baked receiver: + albedo * light * factor[ch]
depth   R16F atlas, one tile/light  other meshes, fog: compare distance -> shadow
lists   per receiver: lights, mean  light selection, SH fold
```

### 6.3 `.lightbake` (version 1)

```
"JLBK" u32 version
settings      the six bake settings, quality, bake time
atlas         page size, page count, mask layers per page, bounce layers per page
lights[]      entity number, bake inputs (position, range, source radius, soft, bounce,
              direction, outer cone), channel | none, depth tile | none,
              bounce channel | none, bounce scale, state
receivers[]   entity number, submesh, world transform, first layer, scale, offset,
              lights[] {light index, mean coverage}
contributor hashes, settings hash                                   (editor only)
payload       zstd: array layers (RGBA8), depth atlas (R16F)
```

### 6.4 C++ sketch

```cpp
namespace jasperengine {
    enum class LightBakeMode : int { REALTIME, MIXED };
    enum class LightBakeState : int { NONE, NOT_BAKED, BAKED, STALE, OVERFLOW };
    enum class LightEffect : int { NONE, PULSE, FLICKER, RANDOM, STROBE, CANDLE, FIRE, GENERATOR,
        LIGHTNING, PULSAR, FLUORESCENT_STARTER, FLUORESCENT_CLICKER, FLUORESCENT_RANDOM, CLOUDY,
        OVERCAST };
    enum class LightPattern : int { NONE, WAVE, INTERFERENCE, ROTOR, SHOCK, DISCO, DISCOBALL,
        WATER_SHIMMER, FIRE_SHIMMER };

    struct LightEffectParams { float speed, minimum, phase, rate; };
    namespace LightEffects {
        float evaluate(LightEffect effect, const LightEffectParams& params, uint32_t seed,
                       double seconds);
    }
}
namespace jasperengine::editor {
    struct LightBakeOptions;   // mode, quality, a cancel flag, a progress callback
    class LightBaker {   // pure: input snapshot in, BakedLightingData out; no ECS, no GPU
    public:
        static LightBakeResult bake(const LightBakeInput& input, const LightBakeOptions& options);
    };
}
```

### 6.5 Shader sketch

```glsl
// includes/baked_lighting.glsl, under the bits of R57
vec4 bakedCoverage[BAKED_MASK_LAYERS];              // filled once, before the light loop
float bakedShadow(Light light, vec3 worldPosition); // masks, or the depth tile compare
vec3  bakedBounce(Light light);                     // field value 3 only
// the light loop: shadow = min(bakedShadow, shadow map term) * capsule * contact;
// bakedShadow is compiled without USE_SHADOWS too
```

### 6.6 Lua sketch

```lua
local lamp = scene:find("Hall/Lamp"):getLight()
lamp.effect = LightEffect.FLUORESCENT_STARTER
lamp.color = Vector3(0.8, 0.9, 1.0)          -- free: no bake
if lamp.bakeState ~= LightBakeState.BAKED then print("lamp draws as a realtime light") end
lamp:applyPreset("rotary_warning_light")
```

## 7. Acceptance criteria

Each test below fails on `main`, where the API or the data is absent, and passes with the
change. Goldens are written on glcore and must match on Vulkan.

- **AC1** Effects are pure (R1-R4). `LightEffectsTest.RangeWithinMinimumAndOne` (every effect,
  10,000 times), `.SameInputsSameValue`, `.OrderOfEvaluationDoesNotMatter`,
  `.SteppedEffectsHoldForOneStep`, `.SeedZeroDerivesFromEntityId`, `.NegativeSpeedRefused`.
- **AC2** Effects reach the light and nothing else (R5, R6).
  `LightEffectsCore.MultipliesResolvedIntensity`, `.NeverWritesIntensity`,
  `.DoesNotRedrawStaticShadowCache`, `.NoEffectNoSystemRun`, `.FollowsTimeScaleAndPause`,
  `.EditModeTimeIsZeroWithoutPreview` (R4). Golden `light_effect_strobe_on`
  and `_off` from two fixed times.
- **AC3** Presets (R7-R9). `LightPresetsTest.EveryPresetSetsOnlyListedFields`,
  `.UnknownIdListsIds`, `.OneUndoStep` (editor).
- **AC4** Mode rules (R10-R13). `LightBakeModeTest.MixedRefusedOnDirectionalAndArea`,
  `.TypeChangeResetsModeInOneUndoStep`, `.NotBakedDrawsAsRealtime`.
- **AC5** Lightmap UVs (R15-R17). `LightmapUvTest.PrimitivesAreValidAndPadded` (all eight),
  `.PrimitiveLayoutUnchangedWhenOff`, `.GenerateLightmapUvsIsValid`,
  `.IdenticalInEveryFamily`, `.SixteenBitsAtEveryCompressionLevel`,
  `.TextureTransformDoesNotClaimIt`.
- **AC6** Occlusion (R19). `LightBakerTest.WallBlocksLight`, `.DoubleSided`,
  `.AlphaTestedLeavesPassLight`, `.BlendedDoesNotOcclude`, `.NoSelfShadowAcneOnAFlatFloor`,
  `MeshBvhTest.AnyHitAgreesWithClosestHit` on the three SIMD paths.
- **AC7** Packing and coverage (R20, R21). `LightBakerTest.RectSizeFollowsDensityAndScale`,
  `.AtlasFullFailsBeforeTracingAndSuggestsDensity`, `.SoftEdgeWidensWithSourceRadius`,
  `.UncoveredTexelsTakeTheirChart`.
- **AC8** Channels and lists (R22, R23). `LightBakerTest.DisjointLightsShareAChannel`,
  `.NinthOverlappingLightOverflowsAndIsNamed`, `.ZeroCoverageLightNotInReceiverList`.
- **AC9** Determinism (R24). `LightBakerTest.SameBytesWithOneAndEightWorkers`.
- **AC10** Modes and safety (R25-R27, R29). `LightBakeEditorTest.DirtyRetracesOnlyTheMovedLight`
  (the other lights' texels are byte-identical), `.ContributorChangeRunsFull`,
  `.CancelLeavesFileAndSceneUntouched`, `.FailureKeepsOldData`, `.ClearRemovesFileAndReference`,
  `.PreviewIsMarked`. `python3 tools/check_raw_writes.py` passes.
- **AC11** Staleness (R11, R12, R30).
  `LightBakeEditorTest.EveryBakeInputMakesItsLightStaleWithItsReason` (a table over R30's
  reasons), `.FreeFieldsNeverMakeStale` (a table over R11's free fields),
  `.OneCentimetreAndSmallerRangeStayBaked`, `.ChangedContributorStalesLightsInRange`. The
  tables hold the fields that exist at each milestone.
- **AC12** Rendering of baked receivers (R31-R34, R36). Goldens in `BakedLightingGpu`:
  - `baked_wall_blocks_light`: a room with a wall between a Mixed light and half the floor; the
    far half has no light from it;
  - `baked_matches_realtime`: the same room with the light Realtime and shadowed; the mean
    difference is under 2 % outside a 4-texel band around shadow edges;
  - `baked_eight_lights`, `baked_two_instances_of_one_mesh`, `baked_lod1`;
  - `baked_without_a_shadow_casting_light`: baked shadows show in a scene where no light has
    `shadows` on.
  - `BakedLightingGpu.NoShadowAtlasBoundWithoutShadowCasters`.
  - `BakedLightingCore.PerObjectSkipsUnlistedLights`, `.ShFoldScaledByMeanCoverage`,
    `.ReceiversAreNotAutoInstanced`, `.LightmapCoordinateIgnoresSpriteAndInstanceRects`.
- **AC13** Guards (R35). `BakedLightingCore.MovedLightDrawsRealtimeAndReturns`,
  `.LargerRangeDemotes`, `.SmallerRangeKeeps`, `.MovedReceiverStopsSampling`,
  `.ScriptSettingRealtimeStopsSampling`, `.NoGuardWorkInAStillFrame`.
- **AC14** Moving objects (R37-R40). Goldens `baked_character_behind_wall` (a skinned mesh
  behind the wall is dark), `baked_dynamic_caster_on_baked_floor`, `baked_fog_light_wall`.
  `baked_fog_light_wall` has light shafts on and Dynamic Shadows off.
  `BakedLightingCore.NoSlotWithoutMovingCasterInRange` (zero shadow draws: R64),
  `.ShadowPassDrawsOnlyNonContributors`, `.LightWithoutTileKeepsAFullSlot`.
- **AC15** Patterns (R41-R44). `LightPatternsTest` checks each pattern's CPU reference in
  [0,1]; goldens `light_pattern_<name>` for the eight at a fixed phase;
  `LightPatternsCore.IgnoredByVertexLightsShFogAndBounce`;
  `LightBakeModeTest.DiscoballRefusedOnSpot`.
- **AC16** Bounce (R45-R49). `LightBakerSlow.BounceMatchesReferenceGather` (32 samples against
  4,096 in a box: RMSE under 5 %), `LightBakerTest.BounceDoesNotCrossCharts`,
  `.SpotBounceFollowsItsCone`; goldens `baked_bounce_room` and `baked_bounce_follows_color`
  (the same bake, the light red then blue).
- **AC17** Findings (R50-R52). `LightBakeFindingsTest.EachCodeFiresAndCarriesAFix` (a table over
  R52, holding the codes that exist at each milestone), `.NoneWhenClean`,
  `BakedLightingCore.NoFindingWorkInAPlayerFrame`.
- **AC18** Backends and limits (R53-R57). `ShaderVariantLimitsTest.BakedLitFitsGles3Units` and
  `.BakedLitFitsGles3UniformVectors`; `.FallbackDropsBakedLightingLast`. The web gate
  (`tools/build.sh web-gate`) and an Android build load and draw
  `tools/fixtures/lighting/room`.
- **AC19** Zero cost (R58). `BakedLightingGpu.NoBakeSamePassesAndBindings` over the S15
  pass list; every existing golden unchanged; `ExportTest.NoBakeNoS105VariantOrFile`.
- **AC20** Budgets (R59-R63). `tools/performance/baked_lighting_bench.py` on the bench scene
  prints each row of R60 to R63 with the machine it ran on. Rows that cannot be measured on a
  reference machine are listed under Deviations with what was measured instead.
- **AC21** MCP (R73-R78). `tools/mcp/tests/test_baked_lighting.py` (`CI = True`, a 4-wall room
  at 8 texels a metre):
  - the `lighting` group is hidden until enabled;
  - `bake_lighting` with no contributors is refused with the fix; after the fix it succeeds
    with a report;
  - `get_lighting_info` shows `baked`; moving the light gives `bake_stale` with `light_moved`
    and `set_properties` returned `next`; changing its colour gives neither;
  - a `dirty` bake reports `ran: "dirty"`;
  - `apply_light_preset` lists, creates and applies;
  - `sample_effect` returns `min < max` for `candle` and `min == max` for `none`;
  - `screenshot` carries `baked_lighting_stale` when stale, and not after the bake;
  - `set_scene_camera` takes each draw mode of R69, and the screenshots differ from Shaded;
  - `set_model_import_settings` with `generate_lightmap_uvs` clears
    `mesh_missing_lightmap_uv` for a model without a second UV set;
  - `jasperengine-editor call bake_lighting --wait-job` returns the same report.
  - `tool_budget.py --check tools/mcp/budget.json` passes; `docs/mcp/TOOLS.md` is regenerated.
- **AC22** Lua (R79). `tools/lua_api/tests/test_lua_api.py` doc-tests the new properties;
  `LuaLightTest.EffectAndBakeStateRoundTrip`.
- **AC23** Eval (R80, R81). The five cases pass with the text and each fails with its guarded
  line removed. Recorded in the PR with the accounts used.
- **AC24** Data (R82-R87). `StreamLightingTest.NewFieldsOmitIfDefault`,
  `BakedLightingDataTest.RoundTrip`, `.NewerVersionRefusedWithBothVersions`,
  `.CookStripsEditorOnlyParts`, `.KeysResolveThroughAnEntityRemap`, `.MissingEntityIgnored`;
  `ExportTest.UnreferencedLightBakeNotShipped`, `.StaleLightShipsWithoutBakedData`; the
  `ReflectParity` and `AssetRefSchemaFrozen` suites pass with the new rows; a scene saved on
  `main` loads unchanged
  (`tools/test-projects/upgrade-from-main`); `python3 tools/check_stream_keys.py` passes;
  an exported player of the fixture compiles no shader at run time.
- **AC25** Attribution (R88). `python3 tools/ci/check-notices.py` passes; the exported fixture
  contains `licenses/dynamiclighting-LICENSE.txt`.
- **AC26** Editor UX (R65-R72).
  - `LightReflectTest.EffectRowsFollowTheEffect`, `.PatternRowsFollowThePattern`,
    `.BounceGroupOnlyWhenMixed`, `.ModeDisabledOnDirectionalAndArea`: the reflection table's
    visibility rules against R2 and R42.
  - `LightingWindowTest.FixRunsOneUndoableEdit`, `.SettingsEditsAreUndoable`,
    `ViewDrawModeTest.SavedNamesAppendOnly`.
  - Manual, with `tools/editor-shot.sh` on a scratch copy of `tools/fixtures/lighting/room`,
    screenshots attached to the PR: the Light Inspector for a Realtime light, a stale Mixed
    light and a Candle; the Mesh Inspector's help box; the Lighting window during and after a
    bake; each draw mode; a stale light's gizmo badge; the Presets menu.
- **AC27** End to end. `SMOKE_METHOD=compile tools/smoke-test.sh` on a copy of
  `tools/fixtures/lighting/room` passes, and its screenshot matches the editor's golden.

## 8. Dependencies & conflicts

- **Depends on:** S03, S04, S06, S08, S10, S31, S53, S56, S57, S99, S101. All have landed.
- **Merge hotspots:**
  - `LightComponent.h`, `LightingReflect.cpp`, `GameObjectClassesLua.cpp`;
  - `includes/lights.glsl`, `mesh.vert`, `mesh.frag`, `volumetric_fog.frag`;
  - `ShaderPool.cpp` (bits 60 to 62), `ShaderVariantCompiler.cpp` (the fallback chain);
  - `RenderSystem.cpp` (`updateSceneLights`, `selectMeshLights`), `RenderSystemShadows.cpp`
    (the caster filter of R39), `RenderSystemLighting.cpp`;
  - `MeshSystem.cpp` (the primitives), `ModelCooker.cpp`, `ModelImportSettings.h`;
  - `AssetType.h` (value 42), `SceneSettings.h`, `editor/Stream.cpp`;
  - `ViewDrawMode.h`, `SceneDrawModes.*`, `InspectorWindow.cpp`, `HierarchyWindow.cpp`;
  - `FrameChecks.cpp`, `McpToolGroups.cpp`, `tools/mcp/budget.json`, `docs/mcp/guide/lighting.md`.
- **Takes three of the last four MESH property bits.** A spec that needs two more must free
  bits first.

## 9. Risks & defaults

- **The budgets in R59 to R63 are estimates.** No reference-GPU or phone run exists yet.
  - Default: measure on what is available, scale as S10 and S12 did, and record it.
- **Compressed array textures may not be supported by the texture wrapper.**
  - Default: ship RGBA8 with zstd in the pack. Block compression (ASTC, ETC2, BC7) per family
    is a follow-up that R59's limits make worth doing first on mobile.
- **Eight overlapping lights may be too few for dense interiors.**
  - Default: 8, with 12 and 16 as settings and `channel_overflow` naming the place.
- **No mips: masks may shimmer at a distance.**
  - Default: accept it, as shadow maps do. If the goldens show it, add up to two mip levels
    built inside chart padding, and record it.
- **Baked receivers are not batched**, so a level of many small static meshes costs more draw
  calls than today.
  - Default: accept it; Merge Static Meshes on a model cuts the count. Packing the placement
    into instance data is a follow-up.
- **R39's caster split may not fit S10's cache without a larger change.**
  - Default: if so, a Mixed light with `shadows` on keeps a full slot (R13's rule), and it is
    recorded as a deviation. R38 and R40 do not depend on it.
- **Entity numbers are the only identity.** An object deleted and made again gets a new number.
  - Default: its light is `NOT_BAKED`, or its mesh a new contributor, until the next bake.
- **Light selection on Low folds lights past 4 to 16 per object into SH.** R32 removes lights
  that do not reach a receiver and scales the folded ones.
  - Default: if a golden still shows a leak, a baked receiver's list is capped by coverage
    before distance.
- **xatlas may produce charts that are poor for hard-surface models.**
  - Default: its defaults, with 2 texels of padding at the model's bake size. A file's own
    second UV set always wins when Generate Lightmap UVs is off.
- **Octahedral depth tiles at 64² are coarse**: about 0.1 m at 5 m.
  - Default: 64 with 32 and 128 as settings, a slope-scaled bias, and no promise of contact
    detail on moving objects. Contact shadows (S57) still apply.
- **The fog pass may not have a free unit for the depth atlas on GLES3.**
  - Default: bind it only when a `BAKED` fog light is selected. If the budget fails, such
    lights scatter unshadowed on GLES3, with an info finding. Record it as a deviation.
- **Large `.lightbake` files in git and in the web download.** The web fetches its whole pack
  up front.
  - Default: report the bytes in the bake report and in `build_project`'s sizes; warn through
    `memory_over_budget`.
- **Photosensitivity.** Strobe at the default rate flashes 15 times a second.
  - Default: the `effect_flash_rate` info finding and a tooltip. No hard limit.
- **Bounce albedo ignores texture detail**, so a red carpet bounces grey-red, not red.
  - Default: `bounceTint` per light. Coloured bounce is a later spec.

## Milestones

Each milestone is one PR that leaves `main` shippable.

1. **M1: light effects and presets.** R1-R9 (the M1 presets); R65 (the Effect group), R71;
   the `lighting` group (R73) with `apply_light_preset` (R76) and the effect parts of
   `get_lighting_info` (R75); the effect parts of Lua (R79) and the guide (R80); the first eval
   case (R81). AC1-AC3, and the matching parts of AC21-AC23.
2. **M2: Mixed lights.** R10-R36, R50-R63, R65-R70, R72-R75, R77, R78, the rest of R79-R81,
   R82-R88. AC4-AC13, AC17-AC21, AC24-AC27.
   - It leaves out the depth tile, pattern and bounce parts of R26, R30, R52, R56, R57, R60,
     R65 and R69. They land with M3 and M4, with their rows in the tables of AC11, AC17 and
     AC20.
   - Until M3 no light has a depth tile, so a Mixed light with `shadows` on keeps a full S10
     slot, and one with it off lights moving objects unshadowed, as a Realtime light does.
3. **M3: moving objects and patterns.** R37-R44, R64, the M3 presets, the Pattern group (R65),
   the Lua and guide rows for patterns. AC14, AC15.
4. **M4: bounce light.** R45-R49, the Bounce group (R65), the Baked Bounce draw mode (R69).
   AC16.

## Deviations

- **`LightBakeState::OVERFLOW` is `OVERFLOWED` in C++** (`engine/core/lighting/LightingTypes.h`):
  `OVERFLOW` is a macro of MSVC's `<math.h>`. Tools report it as `overflow`, and Lua keeps
  `LightBakeState.OVERFLOW`.
- **R56's first per-light vector carries `shadowStrength` too.** R33's `mix(1, coverage,
  shadowStrength)` needs each light's strength, which no existing record holds (S10 keeps it per
  shadow slot). The vector is `(ids, shadowStrength, indirectMultiplier × bounceScale × the tint's
  largest component, the tint over that component in 8 bits a channel)`; the ids pack exactly as R56
  says (mask channel + 1 in bits 0-4, bounce channel + 1 in 5-8, pattern in 9-12, depth tile + 1 in
  13-23, so tiles past 2046 cannot be named). `includes/baked_lighting.glsl` holds the layout.
- **R69's Baked Draw Modes draw meshes that do not receive in a flat slate, not hatched.** A hatch
  would need a variant of every non-receiver's shader; the slate is the material tint the LOD Level
  mode already uses.
- **A receiver's record in the `.lightbake` holds its page, block origin and size**
  (`BakedLightingData.h`), not §6.3's "first layer, scale, offset": the runtime derives those from
  the page and the atlas conventions the header fixes. A cooked scene of this feature is format
  1.14 (the scene's `bakedLighting` and bake settings after the Fixed Timestep).
- **The baker's "top-level tree" is one world-space `MeshBvh`** (`editor/lighting/LightBakeGeometry.cpp`):
  the occluding submeshes' triangles are moved to world space once and built into a single tree,
  alpha-tested submeshes last. It is immutable and built per bake, as §6.1 asks; a two-level tree
  would only pay for itself with many instances of one mesh, which a static bake does not need.
- **A lightmap UV set is checked per receiving submesh** (R15): each submesh owns its own square
  (`BakedReceiver::submesh`), so only triangles of one submesh that cover the same texel centre at
  the bake's resolution count as overlapping.
- **The bounce of a Spot light is cut at its outer cone** (R46): the inner cone is not a bake input
  (R11), so the bake cannot follow the shader's smoothstep between the two.
- **`bounce_channels` 0 turns bounce off without a finding** (R47): no light raises
  `bounce_channel_overflow` when the scene asked for no bounce channel.
- **A Discoball Point light changed to a Spot light loses its pattern** (R44). R44 refuses writing
  `DISCOBALL` on a Spot light but says nothing of a type change. Changing the type of a Point light
  whose pattern is `DISCOBALL` to Spot sets the pattern to `NONE` in the same undo step, as R10 does
  for the mode; setting the type and `DISCOBALL` in one call is refused. The Inspector and
  `set_properties` apply both rules (`editor/lighting/LightModeRules.h`); a scene file is read as it
  is, and a Mixed Directional or Area light in a file draws as a Realtime one.
- **`effectValue` is not a reflected field.** It is the frame's multiplier, recomputed every frame and
  never saved (R5), like `resolvedIntensity`; Lua reads it (R79) and `get_lighting_info` reports it in
  Play (R75). `set_properties` and `get_entity` do not list it.
- **The Discoball's cone rows.** R42's "the cone fields" are the Light's `innerConeCos` and
  `outerConeCos`; on a Point light with `DISCOBALL` they show in the Pattern group (a Spot light shows
  them as before).
- **Generate Lightmap UVs has no platform override** (R15, R68): a model sets it, else the one
  project default (Project Settings > Mesh > Generate Lightmap UVs, `mesh.generate_lightmap_uvs`);
  a platform block refuses it, as R17 needs the same set in every family. Its meta key is
  `generateLightmapUvs` (its snake form is `generate_lightmap_uvs`); the C++ field keeps R15's name.
- **Chart padding of a generated set** (R15): charts are 2/64 of the square apart (xatlas packs at
  512² with 17 texels of padding), so 2 texels at the smallest square a receiver gets (64², R20)
  and more at any larger one. A mesh the cook cannot split (vertices shared with another mesh, a
  painted or non-triangle primitive) keeps the file's second set, with a warning in its record.
- **A primitive is rebuilt from its geometry when Contribute Baked Lighting changes** (R16): a scene
  keeps a primitive's buffers, not its shape, so the editor reads the shape back from them
  (`MeshSystem::rebuildPrimitiveLightmap`); geometry no generator gives (edited by hand) is left as
  it is, without a set. The capsule's lit build also leaves out the zero-area triangles its index
  loop adds across each row's seam, which would span its chart.
- **AC2's tests that need a device are in `LightEffectsGpu`** (`engine/tests/core/lighting/LightEffectsGpuTest.cpp`):
  docs/testing.md names a GPU suite `*Gpu`. `LightEffectsGpu.MultipliesResolvedIntensity` draws
  the multiplier against a halved intensity in lumens, the goldens are
  `LightEffectsGpu.StrobeOnAndOffGoldens`, and `LightEffectsGpu.DoesNotRedrawStaticShadowCache`
  counts shadow passes; `LightEffectsCore.*` keeps the CPU checks (`.DoesNotRedrawStaticShadowCache`
  there checks the flags and revision the shadow cache keys on).
- **`mesh_missing_lightmap_uv` and `mesh_uv_overlap` fire only for contributors with Receive Shadows on**
  (R52, `editor/lighting/LightBakeFindings.cpp`): a contributor that only occludes never reads its lightmap
  UV set, so a warning about it would have no fix that changes anything.
- **A bake marks the scene modified only when its `bakedLighting` reference changes** (R29,
  `editor/lighting/LightBakeEditor.cpp`), as the NavMesh bake does: rewriting the same `.lightbake` leaves the
  scene file as it was, so there is nothing to save.
- **A contributor's R30 hash keeps its world transform in its low 32 bits and the rest in its high 32 bits**
  (`editor/lighting/LightBakeCollector.h`), so staleness tells `mesh_moved` from `mesh_changed` from the file
  alone. A moved or removed contributor stales the lights that reach where it was; the editor knows that place
  from the bake it landed or from a check that found the contributor unchanged, else (an edit before the first
  check of a session, of a mesh that is no receiver) it stales every light.
- **The second per-light vector (R56) holds three pattern values and the light's baked range.** No
  pattern reads more than three numbers once the phase, the frequency or the shimmer's scale and one
  parameter are packed (`includes/light_patterns.glsl` lists them per pattern); the fourth slot is the
  depth tile's unit, which no other record carries.
- **A receiver that moved off its baked transform (R35) draws its Mixed lights without baked
  shadows until it is back**, not through the depth tiles: its variant binds the mask array, and one
  baked texture a variant is R54's rule. Its shadows from moving casters still come from the slot.
- **Extra material passes on a baked receiver draw its Mixed lights as Realtime lights**: they bind
  neither the masks nor the depth atlas (`RenderSystem::getExtraPassShaderInputs`).
- **A BAKED fog light with a tile takes its fog shadow from the tile alone** (R40), not the minimum
  with its slot: the slot holds only moving casters (R39) and the fog has one compare a step.
- **R39's tests are `BakedLightingGpu.NoSlotWithoutMovingCasterInRange`,
  `.ShadowPassDrawsOnlyNonContributors` and `.LightWithoutTileKeepsAFullSlot`**: they count shadow
  passes and draws, which need a device (docs/testing.md: a suite needing a GPU ends in `Gpu`).
- **Depth tile and pattern variants are not dynamically batched** (`RenderSystemBatch.cpp` keeps its
  allow-list); they are auto-instanced as before, since they read only per-light and per-frame values.

- **A Fix in the Lighting window is one edit, never a bake** (R66, `editor/lighting/LightingActions.h`): a finding whose fix is a
  setting and a bake (`channel_overflow` asking for more Mask Channels, `atlas_full`, `memory_over_budget`...) gets a Fix that sets
  the setting as one undo step, and the bake stays Generate Lighting's; a finding fixed only by a bake (`not_baked`, `bake_stale`,
  `bake_is_preview`, `light_demoted`) and one whose fix is more than one value has no Fix button.
- **The Hierarchy carries the state badge alone** (R70): a Mixed light's row shows its stale, overflow or not-baked badge on its
  icon, with the status line as its tooltip; the marks of an effect, a pattern and bounce are drawn in the Scene view only, where a
  row's name does not cover them. The badges do not show in Play, where staleness (the edited scene's) does not apply; there the Light
  Inspector's status line says only whether the runtime demoted the light (R35).
- **The bench scene is `tools/fixtures/lighting/bench/bench.scene`**, a project of its own beside `tools/fixtures/lighting/room`
  (the Performance section's `tools/fixtures/lighting/bench.scene` would make `tools/fixtures/lighting` a project holding the room's).
  Both are written by `tools/fixtures/make_lighting_fixtures.py` through the feature's MCP tools; the bench's bake is not committed
  (tens of MB): `tools/performance/baked_lighting_bench.py` makes it. Its 10 skinned characters are copies of the 7 KB
  `skinned_column.gltf` other fixtures already carry.
- **AC20 was measured on no reference machine** (`tools/performance/baked_lighting_bench.py`, two runs on 8-vCPU AMD EPYC build
  instances rendering with llvmpipe, OpenGL 3.3). What was measured instead:
  - R60: the Game view's S15 GPU time on llvmpipe at the editor's 944x488 view, each row against the same scene with its lights
    Realtime and unshadowed, at each Device Tier through the Game view's device simulation. A software rasteriser's milliseconds
    say nothing of a GPU's, and two runs differed by up to 0.45 ms on one row (masks at Medium: 0.14 and 0.60 ms), so these
    rows are no evidence for or against the budgets; the bench prints them for a run on the reference GPUs.
  - R61: the profiler scopes `Lighting.Effects` (256 lights with an effect: 0.027 and 0.030 ms) and `Lighting.ObjectLights`
    (Per Object, the bench's 211 meshes rather than 2,000: the bake added 0.003 and 0.045 ms) in the editor's Play.
  - R62: the editor's open of the bench scene until `get_lighting_info` sees its bake, less the same open without it (24.9 ms);
    no mobile reference.
  - R63: on 8 vCPUs rather than 8 desktop cores: preview 0.4-0.6 s, final without bounce 1.7 s, final with bounce 2.2-2.4 s,
    dirty after one moved light 0.4 s, peak editor memory over the bake's start 0.19 GB. The editor's frames during the final
    bake (median 38-45 ms, max 232-246 ms) are llvmpipe's: the bench prints the frames of the same editor without a bake beside
    them.
- **The guide's "Other areas" has no lighting entry** (R80 allows one): with main's guide text the
  agent guide has 8 bytes left above its required headroom (`tools/mcp/budget.json`), fewer than the
  entry needs. The route is the Tool groups line (`lighting`) and `bake_lighting`'s description,
  which names `jasper://docs/lighting`.
- **Out of scope no longer: light probes, coloured bounce and multiple bounces** (owner request).
  `docs/specs/baked-probes-and-indirect.md` adds Baked Indirect (sky visibility, emissive surfaces and up to four
  coloured bounces in extra layers of this spec's array texture), Light Probes for moving objects, and Baked
  Reflection Probes. This spec's per-light grey bounce (R45-R49) and "a moving object keeps the scene's ambient
  light" (§2) stand only for a bake without them.
