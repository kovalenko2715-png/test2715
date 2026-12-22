# Visual Effects (`.vfx`) with the `vfx` group

A **Visual Effect** is one asset holding a short clip of timed layers on embedded paths: a slash,
a projectile, a blast, an aura. Every frame is a function of time, so any moment renders on
demand. Enable the group with `tool_groups {enable: ["vfx"]}`. Five tools:

| Tool | What for |
|---|---|
| `list_vfx_library` | starters, kits, layer presets and types, surface styles, color schemes, gradients, path templates, looks, lettering templates; `sheet` renders up to 9 to pick by seeing |
| `get_vfx` | the document (`rev`, layers, markers, paths, roles, exposed), the timing table, problems; `layer_fields` lists a kind's fields |
| `edit_vfx` | ops, all or nothing, one undo step; `create` makes the file |
| `preview_vfx` | the filmstrip, the effect report and its checks, `try` rows, `compare`; changes nothing |
| `bake_vfx` | sprite sheet, sequence, still, Baked data, video |

## The document and its units

- `duration` (seconds), `loop`, `seed`; `markers` name times (`impact: 0.12`); `paths` (a
  `template` with parameters, or `knots`); `gradients` are colour **roles** (`main`, `accent`,
  `smoke`) that layers name; `exposed` are values a game overrides per instance; `preview` holds
  what only previews use (camera, background, Figure, `look`).
- `layers` are keyed by id and drawn in `order` (0 at the back). Every layer has `name`,
  `enabled`, `start`, `duration`; every kind but Screen a `placement`.
- **Two clocks.** `start` and `duration` are **seconds of the clip**. A layer's curves (Size
  Curve, Visibility Curve, Flash curve...) run over its own **layer time u** = (t - start) /
  duration, 0 to 1. A Width Curve runs over the ribbon's length instead.
- `start` is seconds, or `{at: "<marker>", offset: <seconds>}`: moving the marker moves every
  layer attached to it.
- A Particles layer holds one emitter (`inline`, the `.particles` form, or `effect`, a file);
  without a `duration` its emitter decides when it ends, and it lives until its last particle dies.
  It has two paths: its `path` field (Emitter Path) is what the emitter's Path shape and Follow
  Path read; `placement.path` is where the emitter itself sits (pinned at `at`, or travelling).
  A new Particles layer, and a path drawn for one, set its Emitter Path to the active path; its
  placement moves onto that path only when it already sits on a path.
- Kinds: `particles`, `ribbon` (a strip along a path between a head and a tail), `mesh` (ring,
  disc, sphere, spikes...), `screen` (flash and shake), `lettering` (a `.titleart` word), `overlay`
  (focus, speed lines, sunburst, screentone, impact frame), `occluder`, `media`.
  `get_vfx {layer_fields: "ribbon"}` lists a kind's fields, defaults, ranges and enum tokens.

## Ops

`edit_vfx {path, ops: [...]}` runs the ops on a copy and writes only when all succeed: one undo
step, attributed to you. `expect_rev` (from `get_vfx`) refuses an edit made on a stale read;
`dry_run` validates and writes nothing. A refusal names the op, the member, the valid names and
the nearest one, and ends "Nothing was applied." Layers are named by id (`id:b1` or `b1`) or by
a unique name.

| Op | Members |
|---|---|
| `set` | `{layer?, values}`: a layer's fields, placement members (`path`, `at`, `from`, `to`, `ease`, `align`, `position`, `rotation`) and `name`, `enabled`, `start`, `duration`, `order`; without `layer`, the effect's `duration`, `loop`, `seed` |
| `add_layer` | `{type \| preset, name?, after?, values?}`; Lettering from text: `{type: "lettering", text, template}` writes a `.titleart` beside the effect in the same step |
| `remove_layer` | `{layer}` |
| `duplicate_layer` | `{layer, name?}` |
| `move_layer` | `{layer, to \| before \| after}` |
| `retime` | `{layer, start?, duration?, scale?}` |
| `add_path` | `{id?, template, params?}`, `{knots, type?, closed?}` or `{stroke: {points, tolerance?, smooth?, closed?}}` (edit_spline's stroke) |
| `set_path` | `{id, ...}` as add_path |
| `remove_path` | `{id}` |
| `set_marker` | `{id, time?, sound?}` (`sound`: a `.soundevent`) |
| `remove_marker` | `{id}` |
| `set_gradient` | `{id, gradient \| preset}` (a role) |
| `remove_gradient` | `{id}` |
| `set_exposed` | `{id, value}` |
| `remove_exposed` | `{id}` |
| `set_preview` | `{values}` (`look`, `background`, `figure`, `camera`) |
| `use` | `{starter \| kit, at?, path?, scale?, role?}`: merges its layers with fresh ids at a marker or a time |
| `apply_style` | `{layer, style}`: a Surface Style on a Ribbon or Mesh |
| `apply_color_scheme` | `{scheme \| hue, saturation?, include_ink?}`: recolours every role, inline gradient and flash at once; twice changes nothing |
| `randomize` | `{seed, amount?, fields?, locked?}`: seeded jitter of motion and shape, never colour or timing |

`create` makes the file in the same step: `true` (two seconds on an arc, no layers), a whole
document, or `{from: "<starter id>"}`. `preview: true` (or `{frames | times}`) adds a small
filmstrip of the result.

## The loop

1. Pick a starting point by seeing it: `list_vfx_library {kind: "starters", query: "slash"}`,
   then `list_vfx_library {kind: "starters", sheet: {ids: [...]}}` (numbered rows; row n is id n).
2. `edit_vfx {path: "assets/fx/hit.vfx", create: {from: "<id>"}}`.
3. `preview_vfx {path, frames: 0}`: the report alone, fast. Read the worst row.
4. A FAIL row's `fix_hint` is one edit, and `fixes[]` holds it as a ready op: send it with
   `edit_vfx {path, ops: [op]}`. Then preview again. Never loosen a threshold (`vfx.qa.*` are
   project settings, not arguments).
5. `preview_vfx {path, frames: 6}` and look at the filmstrip: a metric cannot judge the look.
6. Variants without saving: `preview_vfx {path, try: [[{op: "apply_color_scheme", scheme: "frost"}],
   [{op: "randomize", seed: 7}]]}` renders one row each; apply the one that reads best.
   `compare: "rev:<n>"` puts an earlier revision of this session beside the current one.
7. `bake_vfx {path}` shows the sheet; add `output` to write it.

`preview_vfx {entity, mode: "scene"}` renders a GameObject's Visual Effect through its scene's
camera and post-processing; nothing in the scene or the undo history changes.

## Checks

Rows in the S35 shape (`status`, `measured`, `threshold`, `limited_by`, `fix_hint`, `round`).
Pixel checks SKIP with `frames: 0`.

| Check | FAIL/WARN when |
|---|---|
| `invisible` | nothing draws (no enabled layer, or blank frames) |
| `empty_window` | a layer is live but draws nothing |
| `layer_out_of_range` | a layer never plays inside the clip |
| `one_shot_end` | a non-looping effect still draws at its end (a layer outlives `duration`) |
| `loop_seam` | a looping effect jumps across the wrap |
| `degenerate_path` | a path too short to follow |
| `missing_marker`, `missing_asset` | a start or a reference names nothing |
| `simulated_layer` | a Simulated emitter: seeks re-simulate (prefer Analytic) |
| `capacity_hit` | an emitter's Max Particles refused births |
| `blown_out` | too much of the effect sits at display white |
| `overdraw_budget`, `draw_call_budget`, `platform_budget` | the estimate passes the platform's budget |
| `overlay_budget` | more overlays than draw in one frame |
| `flash_rate` | more than 3 flashes (and Impact Frames) a second: a photosensitivity guard |
| `shake_amplitude` | a shake stronger than the threshold |
| `video_not_exact` | a video card on the web, where video is not frame-exact |
| `module_off` | a layer needs a player module the export leaves out |
| `scene_reader_off` | Soft Intersection where scene depth is off |
| `stale_bake`, `bake_size` | the Baked data is older than the effect, or over its budget |
| `determinism` | two runs of one request differ |

## Recipes

Build from the layer presets (`list_vfx_library {kind: "layer_presets"}`) and kits, around one
impact marker. Timing rules that make effects read:

- Anticipation is short: 0.1-0.15 s before the impact for slashes and blasts, about 0.3 s for a
  manga punch or a sky strike, 1-1.2 s for projectiles and charged beams.
- Everything that hits starts **at the impact marker** (`start: {at: "impact"}`); secondary
  pieces (smoke, embers, glints, a second ring) 0.04-0.1 s later (`offset`).
- Burst emitters emit for 0.1 s. Impact pieces live: screen 0.2-0.5 s, spikes 0.3-0.4 s, core
  flash 0.3-0.4 s, shockwave 0.5-0.85 s, decal 1.4-2 s; the clip ends 1.5-2.2 s after the impact.
- Sustained effects (aura, shield): every layer from 0 for the whole clip, `loop: true`, a fade
  in over the first 10-15 % of u and out from about 80 %.
- One `main` role carries the colour; small accents use `accent`.

| Effect | Layers (presets) |
|---|---|
| Slash | an `arc` path; `blade` and `edge_line` ribbons ending at the impact; `spark_burst` at the impact; `glints` +0.08 s; `hit_flash` at the impact |
| Projectile | a `line` path; a `core_flash` sphere travelling it (placement from 0 to 1); a tail ribbon and `helix_threads`; trail sparks; at the end: `hit_flash`, `shockwave`, `spike_burst`, `spark_burst`, `smoke_puff` +0.05 s |
| Sky strike | a `line` path from above to the ground; a ribbon (`lightning` for bolts) with `pathEase: in` reaching the ground at the impact; then the blast set and a `ground_decal` |
| Blast | `hit_flash`, `shockwave`, `core_flash`, `spike_burst`, `debris` and `spark_burst` at the impact; `smoke_puff` +0.05 s |
| Charge and release | `converge` particles and a shrinking `pulse_ring` during the anticipation; at the release `hit_flash`, then the payload; a `pulse_ring` +0.1 s |
| Aura | `ground_seal`, `fire_column` (or a shell), `helix_threads`, `orbiters`; all looping |
| Shield | `shell` with a rim, a `pulse_ring` base, hit ripples (`pulse_ring` at markers) |
| Status pop | rings rising on a `rise` path 0.22 s apart, then `spike_burst`, `glints` at the top |
| Manga punch | `impact_frame` (0.08-0.1 s) and `focus_lines` at the impact; `screentone`; Lettering from text (`template: "sfx/impact"`) +0.02-0.05 s; `tremor` |

`use {kit}` adds a kit's layers at a marker in one op; `use {starter}` merges a whole starter.

## Playing an effect from Lua

A placed effect is a GameObject with a Visual Effect component (`add_component`, then
`set_properties`). In a script:

```lua
local fx = self.gameObject:getVisualEffect()
fx:setFloat("power", 1.5)
fx:setPathEndpoints("flight", muzzle.position, target.position)
-- or ends that follow GameObjects: fx:setPathEndpoints("flight", muzzle, target)
fx:onMarker("impact", function() self:applyHit(target) end)
fx:play()
```

A one-shot hit needs no GameObject and no prefab: `VisualEffect.spawn` plays it, and the system
frees it when it ends (instances are recycled per asset):

```lua
VisualEffect.spawn("Effects/blast.vfx", {position = hit.point, scale = 1.5})
```

Its options: `position`, `rotation`, `scale`, `parent` (follow and end with it), `from`, `to` (a
path's endpoints), `seed`, `overrides`. `VisualEffect.reduceFlashing` (0 to 1) scales every
flash for players who ask for it.

## Common mistakes

- **PASS is not "looks good".** The checks measure; the filmstrip shows. Look at it, or show it
  to the user, before calling the effect done.
- **Cost is an estimate.** `estimate_from_bench_table` numbers are never measured on a device:
  report them as estimates, never as "runs on mobile".
- **Seconds vs u.** `start` and `duration` are seconds of the clip; curve keys are layer time u
  (0 to 1). A Visibility Curve key at 0.5 is the middle of the layer, not 0.5 s.
- **Screen layers need context.** Flashes, shakes and overlays draw in a 16:9 band in the asset
  preview; to see them over a level use `preview_vfx {entity, mode: "scene"}`.
- **Recolouring** is one `apply_color_scheme` op (or a `try` row), not a `set_gradient` per role.
- **Screenshots and Play** show whatever the view shows at an unknown time; `preview_vfx` renders
  exact times apart from the scene.
