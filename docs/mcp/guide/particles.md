# Particles

A **Particle System** (`ParticleSystemComponent`, Unity's ParticleSystem) lives on a GameObject
with a Transform and renders itself. What it emits is an **effect**: a `.particles` asset (JSON,
shared by every system that plays it) or the system's own **inline effect** (the same schema,
for one-off emitters and migrated scenes). The simulation runs on SIMD kernels over the job
system at a fixed tick (30 Hz by default) and is interpolated per frame, so it is deterministic
for a given seed and frame-rate independent.

## Creating one

- `create_particles {preset: fire|smoke|sparks|explosion|snow|rain|magic|none, position, ...}`
  makes a Particle System GameObject with an inline effect (the overrides `rate`, `life`,
  `size`, `velocity`, `color`, `gradient`, `bursts`, `emitter {shape...}` work as before).
  Given `entity`, it reconfigures that system's effect; `emitter_entity` puts the system on that
  GameObject (a Mesh one emits from its mesh, the MeshComponent disabled); `duration`, `speed` and
  `modules` (a merge patch of the effect's modules, as edit_particle_effect's) set the effect.
- `create_particle_effect {path: "assets/fx/fire.particles", preset}` writes an asset;
  `set_particle_effect {entity, effect: "fx/fire.particles"}` plays it (`effect: "inline"` goes
  back to an inline copy).
- The editor: GameObject > Effects > Particle System; the Inspector's Save as Asset / Make
  Inline buttons move an effect between the two forms.

## The effect JSON

`get_particle_effect {entity | path}` returns the keyed form, defaults left out:

```json
{
  "version": 1, "duration": 2, "looping": true, "tickRate": 30, "maxParticles": 500,
  "simulationSpace": "world",
  "modules": {
    "main": {"startLifetime": {"mode": "twoConstants", "constant": 1, "constantMax": 2}, "startSpeed": 3,
             "startColor": [1, 0.6, 0.2, 1], "gravityModifier": 0.5},
    "emission": {"rateOverTime": 40, "bursts": [{"time": 0, "count": 30}]},
    "shape": {"shape": "cone", "angle": 20, "radius": 0.3},
    "colorOverLifetime": {"color": {"mode": "gradient",
                                    "gradient": {"colorKeys": [[0, 1, 1, 1], [1, 1, 0.3, 0.1]], "alphaKeys": [[0, 1], [1, 0]]}}},
    "sizeOverLifetime": {"size": {"mode": "curve", "curve": [[0, 1], [1, 0]]}},
    "renderer": {"renderMode": "stretchedBillboard", "texture": "fx/spark.png", "blend": "additive"}
  },
  "subEmitters": [{"trigger": "death", "effect": "fx/pop.particles", "emitCount": 5}],
  "exposed": [{"name": "Intensity", "path": "emission.rateOverTime", "type": "float"}],
  "triggers": [{"name": "ignite", "action": "play", "soundEvent": "sfx/whoosh.soundevent"}]
}
```

- A **curve value** (MinMaxCurve) is a number, or `{mode: twoConstants, constant, constantMax}`,
  `{mode: curve, curve: [[time, value(, inTangent, outTangent)], ...], multiplier}` or
  `twoCurves` with `curveMax`; `driver` (normalizedAge, age, speed, emitterTime, random,
  distanceToPathEnd) with `driverMin`/`driverMax` and `wrap` picks what the time axis follows.
  `distanceToPathEnd` is each particle's distance in units to the bound path's end: a beam that
  thins or fades towards its target. Simulated only.
- `{mode: ease, ease: quadOut, constant: 0, constantMax: 2}` eases from `constant` to `constantMax`
  along a preset (linear, quadIn ... bounceInOut, step). It is stored as `mode: curve` with its
  `curve` and the `ease` preset, so an older engine reads it as that curve; a patch of `ease`,
  `constant` or `constantMax` makes the curve again.
- A **colour value** (MinMaxGradient) is `[r, g, b, a]` (sRGB), or `{mode: twoColors | gradient |
  twoGradients, color, colorMax, gradient, gradientMax}`; a gradient is
  `{colorKeys: [[t, r, g, b]], alphaKeys: [[t, a]]}` (at most 8 of each).
- Modules (Unity's names and order): main, emission, shape, startVelocity,
  velocityOverLifetime, limitVelocity, forceOverLifetime, colorOverLifetime, colorBySpeed,
  sizeOverLifetime, sizeBySpeed, rotationOverLifetime, rotationBySpeed, externalForces, noise,
  orbit, followPath, collision, subEmitters, textureSheetAnimation, trails, customData, setOverAge, renderer.
  Main and Renderer are always there; the others are present or not, each with `enabled`.
- Limit Velocity's defaults are `limit` 1 and `dampen` 1 (clamped): every particle is held at 1
  unit/s. For drag only, set `dampen: 0` (the effect's diagnostics warn otherwise).
- Renderer `textureFilter` (default, point, bilinear, trilinear) samples the texture; assigning a
  texture takes its import Filter Mode.
- Unity's fields origin/main's systems had are S20's too: the effect's `startDelay` (a number or
  a random range picked per play), `useUnscaledTime`, `stopAction` (none, disable, destroy,
  callback: `onParticleSystemStopped` in scripts), `emitterVelocityMode` (transform, rigidbody);
  Main's `gravitySource` (physics3D, physics2D) and `inheritVelocityMode` (initial, current);
  Shape's `radiusMode`/`arcMode` (random, loop, pingPong, burstSpread) with their `Spread` and
  `Speed`, `alignToDirection`; Velocity over Lifetime's `offsetX/Y/Z` (the orbit's centre, curves);
  Limit Velocity's `separateAxes` (`limit` is X, `limitY`, `limitZ`) and `space`; Rotation by
  Speed's `separateAxes` (`angularVelocityX/Y`); the noise's `scrollSpeed` curve and up to 4
  `octaves`; Texture Sheet `flipU`/`flipV`; burst counts as curves over the emitter's time; the
  gradient mode `randomColor`; Renderer `velocityAligned` billboards, `meshAlignment`
  (simulation, view, world, local, facing, velocity) and `textureTiling` [x, y, offset x, offset y].
- Shape `shape: path` emits along the effect's path. A Particle System binds it with its Path:
  `edit_particle_effect {entity, path_binding: {mode: endpoints, from, to}}` (each end `[x, y, z]`
  in world space or a GameObject it follows: a beam or tether between two moving objects) or
  `{mode: spline, spline}`; `null` goes back to the effect's own. A Visual Effect layer binds its
  own. Unbound, an effect runs on the unit segment from the origin along +X and its diagnostics
  say `path_unbound`. `radius` and `radiusThickness` make a ring around the path (particles leave
  outward); `arcMode` picks where along it: random, `loop`/`pingPong` at `arcSpeed` path lengths a
  second (the phase of the birth in the cycle: a loop repeats when speed x duration is whole), or
  `burstSpread`; `arcSpread` holds it to steps. The **Follow Path** module (`followPath`) moves each
  particle along the path over its life: `travel` (path lengths by normalized age, added to where
  it was born; default 0 to 1), `radius` (units from the path, by normalized age) and `orbit`
  (turns around it over the life), on top of its own motion. Both work in Analytic mode (`travel`
  and `radius` a constant or a curve over normalized age).
- Renderer `renderMode: ring` draws a flat ring as a mesh particle (`ringOuterRadius`,
  `ringInnerRadius` (0: a disc), `ringArc` degrees, `ringSegments`; `meshAlignment: view` faces the
  camera); the particle's size, rotation and colour apply as on any mesh.
- Shape `shape: skinnedMeshRenderer` emits from an animated mesh's surface as it is posed now
  (`emitFrom` vertex or triangle). Bind the GameObject with `edit_particle_effect {entity,
  skinned_mesh_renderer}` (a skinned Mesh, or a model's root: the first one in its children; none:
  the system's own GameObject; unbound: `skinned_mesh_unbound`). `followBone` with
  `followBoneStrength` (0 to 1) and `followBoneOverLifetime` (over normalized age) keeps each
  particle on the bone it was born on: fire or sparks that stay on a moving limb. Simulated only.
- A sub-emitter entry's `followParent` keeps its children moving with the particle that spawned
  them (`followRotation`, `followScale` also turn and scale them with it): trails and halos on
  moving particles.
- `triggers` name what `sendTrigger(name)` does to the emitter: `action` play (the default),
  pause, stop, stopAndClear or none. Trigger sub-emitters of that name fire as well, from each live
  particle or, with none, once from the emitter (a stopped system then runs to spawn them).
- `soundEvent` (a `.soundevent`) on a burst, a sub-emitter entry or a trigger plays it where that
  fires (Audio.play's free voices; the event's own cooldown and instance limits apply).
- Distortion: Renderer `shaderFeatures: ["DISTORTION"]` with a `u_distortionTexture` (red and green,
  0.5 shifts nothing) and `distortionStrength`. It shows the scene colour, which holds the opaque
  objects and the sky only, so transparent objects behind it vanish where it is whole; use the
  alpha blend. A camera without a scene colour copy (reflection probes) draws it undistorted.

## Instance limits

- `maxInstances` (1 to 255; 0: no limit) caps the Particle Systems playing one `.particles` asset
  at once, over every running scene (as Sound Events); an inline effect is never counted. A start past it (play, Play On
  Awake, emit, a play trigger) does what `whenLimited` says: `skip` (it stays stopped),
  `stealOldest` (the default: the one that started first stops and clears, its stop action runs) or
  `useFallback` (it plays `fallbackEffect`, a cheaper `.particles`, whose own limit applies in turn).
- A chain that comes back is refused as `fallback_cycle`; a fallback missing, unreadable or not
  compiling is `fallback_missing` and skips that start. Both name `fallbackEffect`.
- `get_particle_stats` lists `instances_by_effect` (live, limit, skipped, stolen, fell_back) and
  each system's `effect_playing`; spawn the effect N times in Play and read them to check a limit.

## Editing

- `edit_particle_effect {entity | path, patch}`: an RFC 7386 merge patch of the keyed form,
  one undo step. `null` removes a key (a module: removes it); arrays are replaced whole. A patch
  that leaves the effect invalid is refused with its diagnostics `[{severity, path, message}]`.
- `add_particle_module {module, fields}` / `remove_particle_module {module}`.
- `edit_particle_effect {dry_run: true}` validates a patch and returns the effect it would make,
  changing nothing. `get_particle_effect {module_fields: ["emission", "effect"]}` lists a module's
  fields with their defaults and ranges (no path or entity needed).
- A GameObject with an asset edits the **asset**: every system playing it changes. Make it
  inline first (`set_particle_effect effect: "inline"`) to change one GameObject only.
- An edit that changes values only keeps the live particles (the system rebinds); one that
  changes the structure (modules, capacity, trails) or the seed restarts it.

## Playing and checking

- In Play, a system with `playOnAwake` (create_particles `autoplay`) starts with the scene.
- `control_particles {entity, action: play|pause|stop|clear|restart|emit|seek|step|trigger}` works in
  Play and in Edit mode, where the Scene view's Particle Effect preview runs the system (the
  selected systems play there too; the panel's Playback Time slider scrubs). `trigger` takes
  `name`: the effect's triggers and Trigger sub-emitters of that name.
- `get_particle_stats` reports particle_count (sub-emitter children included), time, ticks, the world budget, simulate/render µs,
  culled, `instances_by_effect`; `capture_particles {entity, time, camera: scene|game}` seeks and returns an image.
- Both report `seed` (the one in use, also what a seedless effect drew for this play) and `state_hash`:
  put the seed in the effect (`edit_particle_effect {patch: {seed}}`) and the same time gives the
  same hash, which is how to tell that two runs are the same one.
- A seek replays the ticks with the bindings (path, skinned pose) as they are now.
- `with_children: true` on `control_particles` and `capture_particles` acts on every Particle System
  of the GameObject's subtree, so a multi-system effect plays, seeks and captures as a whole.
- `get_particle_migration_report` lists the old particle systems (Points + Particle System action)
  the documents read were converted from; saving writes the new format.

## Previewing and checking an effect

`preview_particle_effect {path | entity}` is how to look at an effect and check it: it runs the
effect (an asset, or a GameObject's whole subtree) in a private scene from a fixed seed, changing
nothing, and returns a filmstrip (`frames`, default 6, or `times`; one framing from the whole run's
bounds; labels `t=<seconds> <live particles>`), metrics and checks. Use `capture_particles` only to
see the effect in its scene, from its camera.

- The same request gives the same image bytes and `state_hash` on one device. Seeds: `seed` (plus
  the system's index in a subtree), else each system's pinned one, else its effect's, else 1 plus its
  index; the result lists them. Each cell is the middle of its share of the run.
- `frames: 0` returns the metrics and checks only (no graphics needed, and fewer tokens).
- Checks share S35's row: `{id, kind, status, round, measured, threshold, threshold_source,
  limited_by, at, fix_hint, method}`. `capacity_hit` (FAIL: Max Particles refused births; a run
  with it lifted counts them), `overdraw_budget` (peak layers per platform, WARN over
  `particles.qa.overdraw_<platform>`, FAIL over twice), `invisible` (FAIL: nothing visible in any
  cell), `blown_out` (WARN: additive layers clip to white; needs cells), `pop` (WARN: particles
  dying at full alpha), `never_ends` (WARN: a one-shot still running at the end), `platform_budget`.
- Fix what `fix_hint` says and preview again. `fixes` holds the single edits (a patch) the Particle
  Effect window's Fix button applies. After `particles.qa.fix_rounds` failures in a row of one
  check, stop and report the numbers. Never loosen a `particles.qa.*` threshold to pass: a result
  lists every changed one in `thresholds.changed`.
- **Cost is an estimate** from the bench table of docs/perf/particles.md (`cost.method:
  estimate_from_bench_table`; mobile has no measured row). Never report it as measured, and never
  say an effect runs on a phone from it: device sign-off is manual.
- `scene_context` lists what the private scene does not have: colliders, force fields, the world
  budget, triggers. Preview the effect in its scene (Play, `capture_particles`) for those.
- A path-reading effect runs on `path_endpoints: [[x, y, z], [x, y, z]]` (the effect's space), an
  entity preview on each system's own Path, else on the unit segment (`scene_context.path`). The
  Skinned Mesh Renderer shape needs `skinned_model` (a model with a skin and an animation, its
  first one playing from 0 and drawn in the cells; `scene_context.skinned_mesh`).
- `overdraw_map: true` adds a GPU heat row under the cells (layers as a ramp) and
  `metrics.overdraw.heat`, a cross-check of the analytic layers.
- `fail_on: fail|warn` makes the result an error at that verdict (`jasperengine-editor call` exits
  1). Longer runs are jobs: `wait: false` returns `job_id`; `get_job` has the metrics, not the
  image, so pass `save_path` to keep it. Do not batch previews: `batch` drops images.
- `jasperengine-editor check --project <dir> --particles [--fail-on warn]` reports the checks of
  every `.particles` (or `--files`) at its default seed, compiler style; a FAIL is an error (exit 1).

### Bake Sprite Sheet

`bake_particle_sheet {path | entity, columns, rows, cell_size, seconds}` runs the same preview and
draws `columns x rows` frames (each the middle of its share of the run) into one PNG with straight alpha (additive light
keeps its brightest channel as alpha). Without `output` nothing is written; with `output:
"assets/fx/smoke_sheet"` it writes `smoke_sheet.png` and `smoke_sheet.particles` (one particle the
size of the frame playing the sheet through Texture Sheet Animation) as one undo step
`undo {scope: "project"}` removes. `set_particle_effect` then plays it.

## Lua

```lua
local ps = self.fire           -- a script property of type ParticleSystem, or ParticleSystem(scene, entity)
ps:play()
ps:emit(20, {position = Vector3(0, 1, 0), color = Vector4(1, 0.5, 0.2, 1)})  -- born at the next tick, on that point
ps:emit(20, {position = Vector3(0, 1, 0), applyShapeToPosition = true})     -- spread over the Shape around it
ps:seek(1.5)
ps:stop(true)                  -- true also clears the particles
ps:setFloat("Intensity", 3)    -- an exposed parameter of the effect
ps:sendTrigger("boom")         -- the effect's triggers named "boom" (play, pause, stop) and its Trigger sub-emitters
ps.main.startSize = MinMaxCurve.ease(0.2, 1.5, EaseType.QUAD_OUT)
ps.renderer.renderMode = "ring"
ps:onCollision(function(events)
    for i = 1, #events do
        local e = events[i]    -- position, normal, velocity, particleId, killed
        print(e.position.y)
    end
end)
```

Unity's module access works on the effect (inline: the GameObject's own; an asset: copied inline
first, said once): `ps.main.startSpeed = 4` (any curve value: a number, `MinMaxCurve`, `{min = 2, max = 5}`),
`ps.main.cullingMode = ParticleSystemCullingMode.AlwaysSimulate`,
`ps.emission.rateOverTime`, `ps.shape.radius`, `ps.noise.enabled = true`; Unity's names map
(`startLifetime`, `startRotation` in radians as in Unity, `...Multiplier` suffixes,
`emission:getBurst(i)` / `setBurst(i, {time, count, cycles, interval, probability})` /
`burstCount`); the enums are tables of the effect's names (`ParticleSystemShapeType.Cone`,
`ParticleSystemSimulationSpace.World`, ...). `ps:play(true)` / `ps:stop(true, ParticleSystemStopBehavior.StopEmittingAndClear)` /
`ps:clear(true)` take the children too; `GameObject:getParticleSystemsInChildren()`.

`ps:setPathEndpoints(from, to)` (each a Vector3 or a GameObject it follows), `ps:setPath(splineObject)`
and `ps:clearPath()` bind the Path as VisualEffect's do; `ps.shape.skinnedMeshRenderer = character`;
`ps.main.maxInstances`, `ps.main.whenLimited` (`ParticleSystemWhenLimited.UseFallback`),
`ps.main.fallbackEffect` (read-only: the limit is the asset's); `ps.instanceCount` (live instances of the asset it plays) and
`ParticleSystem.getInstanceCount("fx/boom.particles")`.

Properties: `isPlaying`, `isPaused`, `isEmitting`, `particleCount` (with its sub-emitter children), `time`, `playbackSpeed`,
`seed` (0: a new seed each play), `playOnAwake`, `effect` (asset path, "" inline),
`useUnscaledTime` (the GameObject's own Unscaled Time, beside the effect's: it plays at
`Engine.timeScale` 0; UI particles, jasper://docs/ui).
`setFloat`, `setVector3` and `setColor` on a curve or colour value (a number, a constant, a
multiplier, a colour) write into the running effect without compiling it, so they can change
every frame; one that changes what the effect does (a zero becoming a value that adds a module's
work, a mode) or a plain number field recompiles, keeping the particles.
`onCollision`, `onParticleDeath`, `onSubEmit` deliver one batch per frame on the main thread
(collisions capped by the Collision module's `maxCollisionEvents`). The old setters
(`rate`, `setLifeInitializer`, `addBurst`, `start()`...) still work on the inline effect and
log a deprecation warning once.
An old script's wrappers of a migrated scene keep working: `ParticleSystem(scene, e)` of the
old system's GameObject is the moved system, and `Points(scene, target)` on the GameObject the
system moved to (its empty Points is gone) sends `addSpriteFrame` / `removeSpriteFrame` to the
effect's `textureSheetAnimation` sprites (UV rects; a pixel rect is refused) and `blendMode` /
`depthWrite` to its Renderer, with one deprecation note per GameObject. New scripts use
`ps.textureSheetAnimation` and `ps.renderer`.

## From origin/main and Unity

- **origin/main's version 2 systems** (its Unity-shaped `particlesystem: {version: 2, main: ...}`
  on a GameObject drawing its own quads) become S20 effects when their scene or prefab loads, with
  every module value (radians to degrees, linear colours to sRGB, the shape's rotation order) and
  their quad material in the Renderer (base map, base colour as `tint`, tiling, soft particles,
  blend); the quad MeshComponent and InstancedMesh go (a Mesh-mode system keeps its MeshComponent,
  disabled, as its mesh). Prefab instance overrides convert the same way. What does not carry over
  is in the load report (`get_particle_migration_report`, the log).
- **import_unity_particles {path, object?, dest?, dry_run?, overwrite?}** (the particles group; and the CLI
  `import-unity-particles <file> --project <dir>`, Assets > Import Unity Particle System...)
  turns a Unity `.prefab` / `.unity`'s ParticleSystems into prefabs of S20 systems (inline
  effects; the renderer's material in the Renderer module, its texture copied) and a report:
  per module imported / approximated / unsupported, notes with codes (`shader-approximated`,
  `noise-pattern`, `mesh-missing`, ...). The Unity project is only read; undo removes the files.

## Force fields

A **Force Field** GameObject (`create_entity type: force_field`; shapes sphere, box, cylinder,
infinite; kinds directional, radial, vortex, turbulence, drag; a falloff curve) pushes the
particles of systems whose External Forces module shares one of its layers.

## Performance

Budgets: the world keeps at most its particle budget alive, sub-emitter children included (higher
`priority` effects keep more; `particles.world_budget` in `set_project_settings`, 0 for the platform's default),
Automatic culling pauses off-screen emitters and catches up when they come back, Distance LOD
thins far ones. Collision against the world (`collision.collisionType: world`) is the costly module:
Medium quality caches planes and caps the ray casts per tick (`maxQueriesPerTick`). Sorting
(`renderer.sortMode`) costs a sort per view; additive particles need none.

## Pixel particles

For pixel-art games (docs/particles-pixel.md has the walkthrough).

- `create_particle_effect {path, preset: pixel_spark | pixel_smoke | pixel_fire | pixel_ember |
  pixel_grit | pixel_debris | pixel_light_flash | pixel_smoke_loop | pixel_ember_loop}`: pixelfx's
  tuned effects, scaled by the project's Pixels Per Unit, their colours ramps of the project's copy
  of `builtin:pixelfx-effects` (made on first use); a sub-emitter's effect is written beside it.
  Then `set_particle_effect`.
- The **Pixel Art module** (`modules.pixelArt`): `snap` (the box's lower-left corner on the pixel
  grid), `pixelSizes` (sizes in base pixels), `integerSize`, `fade` (`dither` | `cutout` |
  `alpha`) with `ditherSize` 2/4/8 and `ditherSpace` (`screen` | `particle`), `fadeOverLifetime`,
  `holdFrameRate` (Hz, 0 every frame), `secondary` (`rampOffset` with `secondaryOffset`, or `color`
  with `secondaryColor`), `wobbleAmplitude`/`wobbleFrequency` ([x, y] base px and Hz),
  `flickerBelow`/`flickerRate`.
- **Render Mode Pixel**: `{"renderer": {"renderMode": "pixel", "pixelShape": "streak"}}`; shapes
  dot, cross, disc, ring, streak, puff, shard, chunk, glow, each with its own fields
  (`streakLengthScale`, `streakMaxLength`, `streakHeadFraction`, `streakWidth`, `discRim`,
  `ringWidth`, `dotShadeBottom`, `glowBands`, `rotationSteps`).
- A **Palette Ramp** colour: `{"mode": "ramp", "ramp": "palettes/fx.palette#ramp:fire", "rampSteps":
  0, "rampReverse": false, "rampBias": 0.62}` (or `rampColors: ["#rrggbb", ...]`), exact palette
  steps, never blended; in Start Color a random step.
- `collision.settleSpeed`: a hit slower than it rests the particle until it dies.
- `{"simulationMode": "analytic"}`: every particle computed on the GPU from its slot and the time
  (exact loops and seeks, no CPU cost per particle). It takes constant start values, constant
  rate, at most 4 bursts, the simple shapes and the Path shape (every arc mode; a moved binding
  rebuilds its path block, a still one does not), constant velocity,
  force and drag, colour and size over lifetime, constant rotation speed, Follow Path, a Grid sheet,
  Pixel Art and the billboard and Pixel renderers; anything else is refused as
  `analytic_unsupported` with its path. No events.
- `preview_particle_effect {path or entity, view: "pixel", scale}`: the run on the project's
  base-pixel grid from the front, cells at an integer scale; its checks add `off_grid` (base pixels
  drawn between grid lines) and S48's `off_palette`, `partial_alpha`, `spill`, `one_shot_end`,
  `loop_seam`, `determinism` (SKIP until S48 lands). `bake_particle_sheet {view: "pixel", scale,
  aseprite: true, output}` also writes the frames' Aseprite JSON.
- `get_particle_stats` adds `simulation_mode`, `pixel` and `analytic_slots`.
