# Lighting, ambient occlusion (Classic, CORTAO, baked AO), tiles, capsule and contact shadows, OIT, hair, area lights, IES profiles, sky and light effects

For agents: what to set and how to check it. The full reference is `docs/rendering/lighting.md`.

## Setting

- Aim: a directional, spot or area `light`'s `direction` is local, the way the light travels; the
  GameObject's rotation turns it. `create_entity` gives `[0, -1, 0]` (straight down, not Unity's
  forward +Z), so a rotation such as `{"euler": [-35, 35, 0]}` tilts that down vector:
  `get_entity` still reads `direction [0, -1, 0]`. Aim with one of them: a slanted key light is
  `direction [0.4, -0.8, -0.4]` at no rotation. A light whose world direction points up (from below the floor) casts no
  shadow on it; Lua `Light:getWorldDirection()` reads the result.

- Light Mode: `set_project_settings` `graphics.light_mode` automatic (default: Tiled on the Medium
  tier and above, Per Object on Low), per_object, tiled. Tiled draws every point and spot light per
  pixel from screen tiles (up to 32 a tile, 256 a view); a scene of directional lights alone stays
  per object.
- Capsule shadows: add a `capsuleshadowcaster` component to the character's root
  (`add_component`), give it `capsules` with `set_properties` or run `eval_lua`
  `CapsuleShadowCaster(scene, entity):fitToSkeleton()` on a humanoid; `castShadows`:
  `capsules_only` takes its meshes out of the shadow maps. Turn them on with `set_scene_settings`
  `capsule_shadows_enabled: true` (`capsule_shadow_intensity`, `capsule_shadow_softness`). The main
  directional light needs `shadows: true`.
- Contact shadows: `set_properties` on a directional or spot `light` with `shadows: true`:
  `contactShadows: true`, `contactShadowLength` (metres), `contactShadowThickness` (metres),
  `contactShadowSampleCount` 8..16. Off on the Low tier.
- Order Independent transparency: `set_properties` on the `camera`:
  `transparencyMode: "order_independent"`, `oitWeightScale`. Only alpha-blended materials take it.
- Area Light (a soft panel, window or screen): a `light` with `type: "area"` (`add_component` then
  `set_properties`), `areaShape` `rectangle` (`areaWidth`, `areaHeight`) or `disc` (`areaRadius`),
  in metres: the transform's scale does not size it. It lights only in front of its face, along
  `direction`. `intensity` is the face's brightness: `intensityUnit: "nits"` (or `set_light_unit`
  `nits`) for physical units; 1 m x 1 m at 1 lights like a point light of 1 far in front. `shadows:
  true` draws one 120 degree map. Lit Quality Standard approximates the highlight; High is exact
  (LTC).
- IES Profile (a real luminaire's beam): copy the `.ies` file in with `import_files`, then
  `set_properties` `iesProfile: "assets/lights/name.ies"` on a spot or point light; it turns with the
  light (vertical angle 0 along `direction`) and `intensity` stays its peak (the asset Inspector shows
  the file's peak candela). Files with `TILT=INCLUDE`, a tilt file or a photometric type other than C
  are refused, and the error names which.
- Hair: the material's `pbr.hair.enabled: true` (the Inspector's Shading Model: Hair) and its
  `primaryColor`, `primaryShift`, `primaryWidth`, `secondaryColor`, `secondaryShift`,
  `secondaryWidth`, `rotation`, `flowMap`.
- A Skybox with an HDR image (.hdr, .exr) whose sun casts no shadow: `set_scene_settings`
  `extract_sun: {remove_sun_disc: true}` creates or aligns the main Directional Light (direction,
  colour, intensity; lux when the light is in lux) and clamps the sun out of the sky's lighting.
  Refused when the sky has no distinct sun (its brightest spot under 20x its mean): place the light
  by hand.
- Ambient light by facing (sky above, ground below) instead of the sky image: `set_scene_settings`
  `ambient_mode: "gradient"` with `ambient_sky_color`, `ambient_equator_color`,
  `ambient_ground_color` (sRGB). The default `color` lights with `global_illumination_color` /
  `_intensity`, and Lit under a sky image with the image.

- Sky: a hidden sky (`skybox.visible` false, Lua `Skybox.visible`) or one on an inactive entity
  draws nothing and feeds no reflection probe; a hidden one keeps lighting the scene. It draws
  after the opaque objects (only the pixels they leave are shaded), first under a camera without
  `depthTest`. On mobile and web, `library:panoramic_sky` with the `VERTEX_MAPPING` feature
  (Per-Vertex Mapping) costs one texture read a pixel. Unity's rotations: `docs/unity-glossary.md`.
- Sky images: `set_properties` `skybox.texture` takes one image holding the six faces
  (`{"cube": "assets/sky.png"}`) or six by name: `{"cube": {"px": ..., "nx": ..., "py": ..., "ny": ...,
  "pz": ..., "nz": ...}}` (+X right, +Y up, +Z front; the Inspector's Positive X ... Negative Z; `""` for an
  empty face). `get_entity` shows them so.

## Checking

- `get_render_stats` `lighting`: `light_mode`, `tier`, `tiles` (`active`, `lights`,
  `max_per_tile`, `average_per_tile`, `dropped_from_view`, `dropped_from_tiles`),
  `capsule_shadows` (`casters`, `capsules`), `contact_shadows` (`width`, `height` of the mask),
  `oit` (`active`, `fallback`: the device lacks half-float targets and the camera draws Sorted,
  `draws`), `passes` (`contact_shadows_ms`, `oit_accumulation_ms`; null until `get_gpu_passes`
  turns GPU timing on).
- A capsule character's moves leave `get_shadow_stats` `passes` at 0 with `capsules_only`.
- Look at it: `screenshot`.

## Screen space ambient occlusion (SSAO)

For moving contacts, use `ssao_*` scene settings outside `post_processing`. Both methods
use visible depth and shade indirect light on Lit surfaces. For offscreen walls, bake AO.

1. Read `get_scene_settings` with explicit `names` and `detail:true` for defaults, options
   and `applies_when`. To try CORTAO in one undo step, call `set_scene_settings` in edit
   mode. Keep the existing `ssao_radius` (world units) and `ssao_intensity` if positive.
   Otherwise include positive values in the same call.

   ```json
   {"settings":{"ssao_enabled":true,"ssao_method":"cortao","ssao_quality":"medium"}}
   ```

2. Take a `screenshot` of `view:"game"`, then read `get_render_stats {view:"game"}` in
   `profiling`. Check `ssao.valid`, `active` and `receivers`. Each Lit submesh submitted with
   AO counts, even within a batch. Rejected draws do not count.
   Compare `requested` with `effective` and `requested_quality` with `quality` and
   `samples`. If inactive, read `reason`. For `tier_disabled`, check `get_device_info`
   (Low turns off both methods by default). Simulation applies in Play. Restore the
   original `simulation` after a device trial.
3. If AO drew, inspect screen visibility alone with `capture_pass_output` in the same `view`,
   `pass` set to the returned `ssao.final_pass` and `mode:"visibility"`. White is open
   and black is fully occluded.
   Compare `ssao.raw_pass` before filtering. The Scene draw mode `ambient_occlusion`
   shows material AO.
4. To revert a trial that made an undo step, pass the edit's `undo.id` to `undo` as
   `expect_top_id` in the same scene.

If a baked crease gets too dark, set `ssao_combine:"minimum"` (default `"multiply"`).
If `ssao.next` mentions Cavity, compare with `post_processing.cavity_enabled` off.
`ssao_bias` applies only to `"classic"` (default method). With CORTAO, `ssao_quality`
low/medium/high requests 8/12/16 samples. Try `ssao_temporal` for shimmer,
`ssao_half_resolution` to reduce the pixel count, `ssao_depth_pyramid` for a wide radius
and `ssao_bent_normals` for directional sky lighting.

## Baked ambient occlusion

For static contacts from any camera, enable `meshes` with `tool_groups` in edit mode.
Use `scope:"self"` for the target alone or `"scene"` to include static meshes with both
`contributeBakedLighting` and `castShadows` enabled. Set `distance` in world units.
Repeat after moving a wall. `bake_lighting` and its clear mode leave both AO outputs alone.

For a receiver with Instanced Mesh enabled, use `scope:"self"` for a shared vertex mask
or AO texture. Use separate meshes for distinct world contacts. In `"scene"` scope,
visible instances with both flags enabled can cast AO on other receivers.

To check for duplicate AO, read `vertex_colors[].occlusion_channels` in `get_entity`.
On that target's `mesh`, read `submeshes[0].material` with `get_entity` (replace 0 with
`mesh_submesh`) and check `occlusionTexture`. Lit multiplies the map and vertex mask
before applying `ssao_combine`. Avoid baking the same contact into both.

### Vertex colors

1. Read `get_entity` in edit mode. Each `vertex_colors` target lists the Lit mask in
   `occlusion_channels`. For one channel, use it. If several are mapped, check which to
   replace. For an empty string, A is available for automatic setup only when
   `can_use_alpha_for_occlusion` is true. Otherwise check the material and existing paint.
   A preview needs no material changes. To set up A for display, use `set_properties`
   on the target's `mesh` with these `values`, replacing 0 with `mesh_submesh`. RGB keeps its tint.

   ```json
   {"mesh":{"submeshes[0].material.pbr.vertexColor.use":"masks","submeshes[0].material.pbr.vertexColor.a":"occlusion"}}
   ```

2. Preview the mapped channel with `edit_mesh_colors` on the original entity. Use the
   target's `index` and replace `a` with its channel. Inspect `targets[].stats.after` before
   applying the same call without `dry_run`.

   ```json
   {"entity":"Floor","targets":[0],"dry_run":true,"ops":[{"op":"bake_ao","channels":"a","scope":"scene","distance":1,"rays":64,"seed":0}]}
   ```

3. Check `sample_mesh_colors` stats. A value of 1 is open, 0 fully occluded. For a visual check,
   set `set_scene_camera` display to `{"draw_mode":"vertex_color","vertex_color_channel":"a"}`
   for channel A, take a Scene screenshot and restore the previous display.

### AO texture

For a sparse floor, trace per UV texel with `bake_mesh_colors`. Pick one
`vertex_colors` target by `index` from `get_entity`. Use UV0 or UV1 with non-overlapping
charts inside 0..1. If a built-in primitive uses generated UV1, keep its
`contributeBakedLighting` on to retain that UV set. Preview without writing a file
or changing the material.

```json
{"entity":"Floor","target":0,"output":"ambient_occlusion","uv_set":0,"size":512,"padding":4,"scope":"scene","distance":1,"rays":64,"seed":0,"dry_run":true,"wait":true}
```

1. Check the image, `covered` texels and `stats` (visibility before padding). If all white,
   check the nearby meshes' flags and `distance`.
2. Keep the same bake settings and repeat with `dry_run:false`, `expected_hash` set to the
   preview's `hash` and a new project-relative `.png` `path` inside the assets folder (e.g.
   `"assets/textures/FloorAO.png"` if the folder is `assets/`). Set `assign:false` to keep
   the material unchanged. A hash mismatch needs a fresh preview.
3. Default assignment needs `receiveLights: true` on the target mesh, local built-in Lit, an empty
   occlusion slot, Stochastic Tiling off and full texture rectangles on all instances.
   With UV0, also use untransformed UVs and disable Hex Tiling. Check `assigned` in the result.
   Undoing assignment leaves the PNG.

## Baked lighting

- A Mixed light (`light` `bakeMode: "mixed"`, point and spot lights only) takes its shadows from
  static geometry from the scene's bake. The order: the static meshes contribute (`set_properties`
  `mesh` `contributeBakedLighting: true`; a model without a second UV set needs
  `set_model_import_settings` `generate_lightmap_uvs: true`), then the lights, then
  `bake_lighting`, then `get_lighting_info`: every Mixed light `bake_state: "baked"` and no
  findings. Look at it with `set_scene_camera` `display: {draw_mode: "baked_shadow_mask"}`.
- What needs a bake again: moving a Mixed light, its `range`, `shadowSourceRadius` or `bakeBounce`,
  and moving, changing, adding or removing a contributor or the bake settings. `set_properties`
  says so in `next`, and `get_lighting_info` lists the light as `stale` with its reasons. Colour,
  intensity, effect, pattern, `indirectMultiplier` and `bounceTint` need no bake: never call
  `bake_lighting` for them.
- A `bake_lighting` result with `status: "running"` and a `job_id`: poll `get_job` with that id;
  calling `bake_lighting` again does not make it faster.
- A `bake_lighting` error or a finding names its fix (the `set_properties` or `bake_lighting
  settings` call): make it, then bake once.
- A light that should flicker, pulse, strobe or flash (a candle, fire, torch, failing fluorescent
  tube, lightning, passing clouds): `apply_light_preset` with the look's id (no `preset`: the list
  with what each sets), with `entity` on an existing Light, without to create one. It sets the
  Light's `effect`, an animated multiplier on its intensity that runs from the game time on every
  platform: it needs no bake and no script, so never animate `intensity` from Lua for it.
- An effect's speed, depth or step rate: `set_properties` on the `light`: `effectSpeed`,
  `effectMinimum` (the lowest multiplier), `effectPhase`, `effectRate` (steps a second of
  `flicker`, `random`, `strobe`), `effectSeed`.
- In edit mode an effect holds its value at time 0, so a screenshot shows no flicker. Verify it in
  numbers: `get_lighting_info` `sample_effect: {seconds: 5}` gives each light's `min`, `max`,
  `mean` and `changes_per_second` without Play (`min` equal to `max`: it does not move). In Play,
  `effect_value` is the multiplier now.
- A finding `effect_flash_rate`: a `strobe` or `flicker` light dims below half brightness more than
  3 times a second, a seizure risk: tell the user, with its `fix`.

## Baked indirect light, light probes and baked reflection probes

- Interiors too bright under an open sky, a glowing sign lighting nothing, a red wall not tinting the
  floor: `bake_lighting {settings: {indirect: true}}` (with static meshes contributing). It bakes the sky's
  and emissive materials' light, bounced in colour (`indirect_bounces` 0-4, `sky_samples`,
  `indirect_resolution`), into the receivers; never fake it with extra lights or a darker ambient. A
  material lights it when its `emissionGI` is `baked` (the default; `none` only glows).
- Characters or props that glow in a dark baked room: light probes,
  `bake_lighting {settings: {light_probes: "auto"}}` (`probe_spacing`, `max_probes`). A
  `probe_coverage_gap` finding names meshes with no probe near: create a GameObject with a
  `LightProbeGroup` component (`size`, `spacing`) over them, then bake again. A mesh opts out with
  `mesh` `lightProbeUsage: "off"`.
- A reflection that must not re-render when the level loads: `reflectionprobe` `mode: "baked"`, then
  `bake_lighting` (`mode: "reflection_probes"` captures the probes alone; `reflection_bounces` 2-3 lets
  shiny surfaces show other probes). Keep `dynamic` for reflections of moving things.
- Check in numbers: `get_lighting_info` `sample_probe: {position}` (light for six normals: inside a
  room it should be darker than outside), `sample_lightmap: {entity, position}` (`indirect`,
  `sky_visibility`), and the findings `indirect_stale` and `reflection_probe_stale`, whose fix is
  `bake_lighting`. Look with `set_scene_camera` `display: {draw_mode: "light_probes"}`.
