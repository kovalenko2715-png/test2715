# Particle limits, path binding and skinned emission

Builds on S20 (the particle runtime) and S91 (effect authoring). Owner area:
`engine/core/particles/`, `engine/core/subsystem/ParticleSubsystem.*`,
`engine/core/component/ParticleSystemComponent.h`, `editor/window/InspectorParticles.cpp`,
`editor/mcp/tools/ParticleTools.cpp`, `editor/particles/`, `docs/mcp/guide/particles.md`.

## 1. Goal

Three gaps keep common game effects out of reach of a plain Particle System. Twenty explosions in
one second each play in full and then thin, because nothing caps how many instances of one effect
run. A beam or tether between two moving objects needs a Visual Effect, because only a Visual
Effect layer binds the path a Particle System's Path shape reads. Fire or sparks that stick to a
moving limb need scripts, because no shape emits from an animated mesh. This spec adds a per-effect
instance limit with a cheaper fallback effect, the Visual Effect path binding on the Particle System
component, a per-particle distance-to-path-end curve driver, and a Skinned Mesh Renderer shape with
Follow Bone. Each works in the editor with undo, from Lua and from MCP, and keeps the seeded
simulation deterministic.

## 2. Scope

**In scope**

- **Effect Instance Limit.** Max Instances, When Limited (Skip, Steal Oldest, Use Fallback) and
  Fallback Effect on a `.particles` effect, counted per asset per scene, with the fallback chain,
  diagnostics, stats, Inspector rows, Lua and MCP.
- **Path binding.** `VisualEffectPathBinding` (Authored, Endpoints, Spline) as the Particle System
  component's Path, Endpoints that may follow GameObjects (for Visual Effects too), the
  `path_unbound` warning, the Distance to Path End curve driver, Lua setters, MCP on the edit and
  preview tools.
- **Skinned Mesh Renderer shape** with Emit from Vertex or Triangle, Follow Bone (Strength, Over
  Lifetime), the component's Skinned Mesh Renderer GameObject, Simulated mode only, MCP, Inspector,
  Lua, and the preview on an animated model.

**Out of scope**

- A frame-time soft fallback (switching to the fallback while the last frame's simulation ran over
  a threshold) and fill-rate culling of big effects. Both are separate project settings if wanted.
- Named control points (more than one path, attractors to points). The one path binding covers
  beams and tethers; Visual Effects already have several paths per effect.
- Hitbox emission, a Bone Filter list, Follow Bone in Analytic mode, and emission from a skinned
  mesh's Edge. The skinned shape emits from vertices or triangles.
- A Scene view gizmo for the path binding. The bound path shows through its particles.

**Recorded changes to older decisions.** VFX R29 Endpoints were two world points. This spec lets
each endpoint follow a GameObject, for Visual Effects as well, because the same
`VisualEffectPathBinding` struct is reused rather than a second binding being built. The change is
recorded in `VFX-visual-effects.md` under Deviations.

## 3. Current state

Read on `main` at `6c6a4a6423`.

- **No per-effect instance cap.** `ParticleWorld` shares a particle budget by priority and
  significance (`engine/core/particles/ParticleWorld.cpp`). `ParticleSubsystem::play` and Play On
  Awake (`engine/core/subsystem/ParticleSubsystem.cpp:357`, `update`) start every system. Sound
  Events have the house pattern: `max_instances` 0..255 with a steal policy
  (`engine/core/audio/SoundEvent.h:33,87`, `SoundEventIO.cpp:206,331`).
- **Effect fields are one table.** `ParticleModules::documentFields()`
  (`engine/core/particles/ParticleModules.cpp:969`) drives the codec, the Inspector's Main section
  (`editor/window/InspectorParticles.cpp:957`, also used by the Particle Effect window), MCP patches,
  `get_particle_effect module_fields` and Lua's `ps.main.<field>` (`ParticleClassesLua.cpp:74`).
  `visitAssets` walks `FieldFlag_AssetPath` fields for renames and export.
- **The path exists, the binding does not.** The Path shape and Follow Path read
  `EmitterRuntime::setPath` (`engine/core/particles/EmitterRuntime.h:226-243`). Only a Visual
  Effect layer calls it. `ParticleSystem::setPath` (`engine/core/object/ParticleSystem.h:112`) has
  no Lua binding and no component field, so a plain system runs on the unit segment
  (`docs/mcp/guide/particles.md:79-81`). `VisualEffectPathBinding`
  (`engine/core/component/VisualEffectComponent.h:34`) has Endpoints as world points only.
  `VfxSystem::applyBindings` (`engine/core/subsystem/VfxSystem.cpp:330`) sends a binding when it or
  its spline changed.
- **Curve drivers** are NormalizedAge, Age, Speed, EmitterTime and Random
  (`engine/core/particles/ParticleValues.h:49`). The kernels read them in `Lane`
  (`ParticleKernels.h:158`), the render packing reads the same `Lane` (`ParticleRender.cpp:151`), and
  the scalar twin is `ScalarDriver` (`ParticleEval.h:19`).
- **No skinned emission.** `MeshSourceType` is Primitive, Model, GameObject, read in bind pose
  (`ParticleMeshes.cpp:508`). The skin palette is `MeshComponent::bonesMatrix`;
  `cpuskin::buildSource` and `computeSkinMatrices` (`engine/core/render/CpuSkin.h:160,180`) give
  bind-pose vertices with bone ids and weights and the palette from current transforms, in the core
  runtime. Follow Parent (`EmitterRuntime::followStage`) is the per-tick tracking pattern.
- **Preview.** `preview_particle_effect` builds private scenes of fresh Particle Systems
  (`editor/particles/ParticleEffectPreview.cpp:205`) from `ParticlePreviewSource`, without the
  entity subtree's other GameObjects and without animation.
- **MCP budget.** The `particles` group has 13 tools and measures 9851 of its 10000 chars
  (`tools/mcp/budget.json`).

## 4. Reference

Public concepts only; no other engine's code is read or copied.

- Unity Manual, *Particle System Shape module* (Skinned Mesh Renderer shape, Emit from Vertex,
  Edge, Triangle) and *ParticleSystem.MinMaxCurve*.
- The idea of an effect definition naming a cheaper replacement and a live-instance cap, and of a
  "lock to bone" movement, from public particle-editor documentation of other engines.
- JasperEngine code this builds on: Sound Event instance limits (S37), the VFX path binding (VFX
  R29), Follow Parent (S91 R11), `cpuskin` (vertex animation), `ParticleModules` (S20 D10).

## 5. Requirements

### Functional: Effect Instance Limit

- **R1. Fields.** The effect gains `maxInstances` (whole number 0..255, 0 no limit, default 0),
  `whenLimited` (`skip`, `stealOldest`, `useFallback`; default `stealOldest`, as Sound Events steal
  the oldest by default) and `fallbackEffect` (a `.particles` path, with `fallbackEffectGuid`).
  Labels: Max Instances, When Limited (Skip, Steal Oldest, Use Fallback), Fallback Effect.
- **R2. What counts.** A live instance of an asset is a Particle System whose effect for this play
  is that asset and which is playing, paused or still has particles, in any scene the engine runs
  (the main scene and its layers; a private scene such as the preview's counts only itself). That is
  how Sound Events count their instances, "over every scene", and it is what "per effect asset"
  means for a game with additive scenes: a cap of 4 is 4 on screen, not 4 per layer. It works the
  same in Simulated and Analytic mode (an Analytic system is live while its particles are, as its
  `isAlive` says). Inline effects are not counted and their limit fields do nothing. Visual Effect
  layers are not counted.
- **R3. Admission.** A system is admitted when it starts from not running: Play, Play On Awake, an
  `emit`, a Play trigger or a restart. If its asset has `maxInstances` > 0 and that many live
  instances:
  - Skip: it stays stopped for this play.
  - Steal Oldest: the live instance admitted earliest stops and clears, and its stop action runs;
    then this one plays.
  - Use Fallback: it plays the Fallback Effect for this play when that asset has room. Otherwise
    the fallback's own When Limited applies, down the chain, until an effect has room, one Skips,
    or one Steals.
  - A missing or unreadable fallback, or an effect seen twice in the chain, Skips that play and
    logs once, naming the field. So does a fallback that reads but does not compile: the start is
    skipped, never played as the effect it stands in for.
  - The counts of refusals, steals and fallbacks, and the once-only warnings, start again at Play
    start and stop.
- **R4. A fallback play** keeps the component's seed, transform, playback speed and exposed values
  (names the fallback does not have are ignored without a warning). The next admission starts again
  from the system's own effect.
- **R5. Diagnostics** (each with `code`, `path` and a `fix` that names the field):
  - `fallback_missing` Warning at `fallbackEffect` when When Limited is Use Fallback and it is empty
    (the codec). A warning, not an error: the Inspector sets When Limited before Fallback Effect,
    and every step of that edit must stay a file that loads. Such a start is skipped.
  - `fallback_missing` Warning at `fallbackEffect` when the file does not exist or cannot be read.
  - `fallback_cycle` Error at `fallbackEffect` when following the chain comes back to an effect
    already on it.
  - `fallback_unused` Warning when Fallback Effect is set and When Limited is not Use Fallback.
  - `instances_inline` Warning for a GameObject's inline effect with Max Instances above 0.

### Functional: Path binding

- **R6. Component Path.** `ParticleSystemComponent::path` is a `VisualEffectPathBinding` (its `path`
  id unused). Default Authored: the effect's own path (the unit segment along +X).
- **R7. Endpoints that follow GameObjects.** `VisualEffectPathBinding` gains `fromObject` and
  `toObject` (GameObjects, default none). With an object, the endpoint is the object's world
  transform applied to `from` / `to` (then an offset in its space). Without one, `from` / `to` are
  world points as before. `VfxSystem` resolves objects every frame and resends a binding only when a
  resolved point changed. Lua `VisualEffect:setPathEndpoints(path, from, to)` takes a Vector3 or a
  GameObject for each end, as the Particle System's does.
- **R8. Resolution.** Each frame, for a system whose program reads the path (Path shape, Follow
  Path, or the R11 driver), `ParticleSubsystem` builds the path in the Shape module's space:
  - Endpoints: the unit segment moved, turned and scaled so its ends land on the two points, its
    normal +Y turned the same way.
  - Spline: the Spline GameObject's spline in world space, sampled into that space.
  - It calls `EmitterRuntime::setPath` only when the result differs from the last one sent. A
    change happens when an endpoint, the spline or the emitter moved, or the binding changed.
    Authored sends `clearPath` once when leaving another mode.
- **R9. Analytic.** The Analytic `PathBlock` is rebuilt only by that `setPath`, so a still path
  costs no rebuild. The block is still applied per draw as every uniform block is.
- **R10. `path_unbound`.** A system whose effect has the Path shape or Follow Path (or the R11
  driver) and whose Path is Authored gets a Warning `path_unbound`. Its fix names
  **Inspector > Particle System > Path**.
- **R11. Distance to Path End driver.** `CurveDriver::DistanceToPathEnd` (`distanceToPathEnd`,
  label Distance to Path End) reads each particle's distance in simulation-space units to the bound
  path's end (u = 1; a closed path's end is its start). Driver Min and Max remap it as for Speed.
  It works on per-particle curves and gradients (size, colour, rotation, velocity and the others
  over lifetime) in the tick and in the render packing. A start value reads it as the emitter time,
  as start values read every per-particle driver. Simulated only: Analytic refuses it as it refuses
  every driver but Normalized Age.

### Functional: Skinned Mesh Renderer shape

- **R12. Fields.** `ShapeType::SkinnedMeshRenderer` (`skinnedMeshRenderer`, label Skinned Mesh
  Renderer) is appended. With it, Emit from is Vertex or Triangle (another value, such as the Cone's
  default Base left from before the switch, emits from triangles). The shape gains:
  - `followBone`, label Follow Bone, default false.
  - `followBoneStrength`, label Strength, 0..1, default 1.
  - `followBoneOverLifetime`, label Over Lifetime: a curve over normalized age, default constant 1.
  The component gains `skinnedMeshRenderer` (a GameObject; none means the system's own GameObject).
- **R13. Target.** The GameObject's skinned Mesh, else the first skinned Mesh among its children,
  depth first. Skinned means a MeshComponent with a skinned submesh and a skin palette.
- **R14. Birth.** On each birth, by the particle's seed:
  - Triangle: a triangle by bind-pose area, then a uniform point on it. Vertex: a vertex uniformly.
  - Only those 1 or 3 vertices are skinned on the CPU, with the current palette and the vertex
    shader's linear-blend formula. The result goes to world space by the mesh's world matrix, then
    to simulation space.
  - The direction is the skinned, interpolated normal.
  - The particle's bone is the joint with the largest weight summed over the picked vertices
    (barycentric weights for a triangle).
  - The Shape's Position, Rotation and Scale do not apply. Randomize Position, Spherize and
    Randomize Direction do.
- **R15. Follow Bone.** Each tick, a particle with a bone moves by that bone's motion since the
  last tick: `p += (D p - p) * s`. Here D is the joint's skin matrix in simulation space now, times
  its inverse at the last tick, and `s` = Strength × Over Lifetime(normalized age). The velocity is
  kept. A target with fewer joints than a particle's bone leaves that particle alone.
- **R16. Simulated only.** Analytic refuses the shape with `analytic_unsupported` at
  `modules.shape.shape`, saying it skins the mesh at each birth and moves particles every tick on
  the CPU.
- **R17. Unbound.** With no skinned target, particles are born at the emitter's origin. A Warning
  `skinned_mesh_unbound` names **Inspector > Particle System > Skinned Mesh Renderer**.

### Platform and backends

- **R18.** All three features are CPU code in the core runtime, with no GPU feature, shader variant
  or uniform added: the same on GL 4.1, GLES3/WebGL2, Metal, D3D11 and Vulkan, and on Windows, Linux,
  macOS, Android, iOS and HTML5. No compute, SSBO, bindless, indirect draw or 64-bit atomic.

### Performance

- **R19. Disabled costs nothing.**
  - An effect with Max Instances 0 pays one comparison per admission. A limited one pays one pass
    over the scene's systems per admission, and nothing per frame.
  - A system whose effect does not read the path resolves no binding.
  - An effect without the distance driver adds no work to a kernel.
  - A shape other than Skinned Mesh Renderer allocates no skin data and adds no channel. Without
    Follow Bone there is no bone channel and no per-tick pass.
- **R20. Skinned budgets.**
  - A birth skins at most 3 vertices whatever the mesh size.
  - Per frame, a system using the shape computes one palette (one 4×4 product per joint).
  - With Follow Bone, each live particle costs one 3×4 transform per tick.
  - The bind-pose source (positions, normals, bone ids and weights, triangles, the area table) is
    built once per target mesh and kept until the target or its vertex count changes.
  - Mobile and web: a 60-joint character emitting 200 particles a second adds the palette, 600
    skinned vertices a second, and 200 × lifetime Follow Bone transforms a tick: estimated well
    under 0.1 ms a frame on a phone, inferred from the per-particle costs of
    `docs/perf/particles.md`, not measured.

### Editor UX (human)

- **R21.** The Main section of the Inspector and of the Particle Effect window shows Max Instances,
  When Limited and Fallback Effect (an asset field), each edit one undo step (asset:
  `ParticleEffectAssetCmd`; inline: the component's `inlineEffect` property). A warning row shows
  each R5 diagnostic.
- **R22.** The Particle System Inspector gains a **Path** section, shown when the effect reads the
  path. It has Mode (Authored, Endpoints, Spline), From and To (positions), From Object and To
  Object (GameObject fields), and Spline (a GameObject field). Each edit is one undo step through
  the component's `path` property, and the `path_unbound` warning row shows here.
- **R23.** The Shape module shows Emit from, Follow Bone, Strength and Over Lifetime for the Skinned
  Mesh Renderer shape. The Inspector gains a **Skinned Mesh Renderer** section (a GameObject field,
  one undo step), shown with that shape, with the `skinned_mesh_unbound` warning row. Unity's names
  go in `docs/unity-glossary.md`.

### Agent UX (MCP, Lua)

- **R24. `edit_particle_effect`.**
  - It patches the R1, R11 and R12 fields through the keyed form.
  - New `path_binding` (`{mode, from, to, spline}`, each endpoint a point or a GameObject, `null`
    for Authored) and `skinned_mesh_renderer` (a GameObject, `null` for none) set the component
    fields of an `entity` target, in the same undo step as a patch.
  - `patch` becomes optional when either is given. A `path` target refuses them.
  - A GameObject with no skinned Mesh is an error naming `skinned_mesh_renderer`.
  - A patch closing a fallback cycle is refused with `fallback_cycle`.
  - `get_particle_effect` and `edit_particle_effect` return the R5, R10 and R17 diagnostics.
- **R25. `get_particle_stats`** adds `effect_playing` per system (the fallback while one plays) and
  `instances_by_effect` for the scene: `[{path, live, max_instances, when_limited, skipped, stolen,
  fell_back}]` for every limited effect and every fallback playing in its place.
- **R26. `preview_particle_effect`.**
  - `path_endpoints` `[[x, y, z], [x, y, z]]`, in the effect's space, binds every system of the
    run that reads the path. Without it, an `entity` preview binds each system to its own Path
    resolved at the request.
  - `skinned_model` (a model asset) is loaded into the private scenes with its first animation
    playing from 0 at the preview's time. It is bound to every system with the Skinned Mesh
    Renderer shape and drawn in the cells.
  - A run with a path-reading system and no binding, or a skinned system without a model, says so
    in `scene_context`.
- **R27. Lua.**
  - `ps.main.maxInstances`, `ps.main.whenLimited` (`ParticleSystemWhenLimited.Skip`,
    `.StealOldest`, `.UseFallback`) and `ps.main.fallbackEffect`, read-only: the limit is the
    asset's, and a module write copies the effect inline, which is never counted, so a write would
    switch the limit off for that system. A write logs an error naming the asset as the place to edit.
  - `ps.instanceCount`: the live instances of the asset this system plays (R2's scenes).
  - `ParticleSystem.getInstanceCount(path)`: the same for a path.
  - `ps:setPathEndpoints(from, to)` (each a Vector3 or a GameObject), `ps:setPath(splineGameObject)`
    and `ps:clearPath()`, mirroring `VisualEffect`.
  - `ps.shape.skinnedMeshRenderer` (a GameObject, nil for none), and
    `ParticleSystemShapeType.SkinnedMeshRenderer`.
  - The module fields of R11 and R12.

### Data and compatibility

- **R28.** No version bump. Every new field is optional with a default and is left out when equal
  to it: the effect JSON keys of R1 and R12, the driver value, and the scene keys `path` and
  `skinnedMeshRenderer` of `particlesystem` and `fromObject` / `toObject` of a path binding. Old
  projects load unchanged. `ShapeType` and `CurveDriver` values are appended. The binary runtime
  codec gets the fields through the regenerated `RuntimeFields.gen.inc`. Cloning and prefab
  instancing remap `skinnedMeshRenderer`, `path.spline`, `path.fromObject` and `path.toObject`.
- **R29.** `fallbackEffect` is an asset reference: renames follow it, export ships it, and the
  missing-asset tracker sees it (`visitAssets`, kind Effect).
- **R30. Determinism.** The same seed, transforms, bindings and poses give the same state hash.
  Admission follows the component array's order for Play On Awake and the call order for scripts.
  The hash of an effect using none of these features is unchanged.

## 6. Design constraints and decisions

- **D1. Bindings live on the component, not in the effect.** A `.particles` asset is shared and
  cannot name a scene's GameObjects. The Path and the Skinned Mesh Renderer are component fields,
  as Collision's plane GameObjects already are.
- **D2. Admission, not a per-frame cap.** The limit is decided when a system starts
  (`ParticleSubsystem::admit`). Once admitted, a system plays to its end unless stolen. The state
  keeps `admittedSerial` (oldest first) and `playingFallback` (the asset path this play runs, empty
  for its own). `ensureEffect` binds `playingFallback` when set.
- **D3. Fallback diagnostics need the library.** `ParticleEffectLibrary::fallbackDiagnostics(path,
  document)` follows the chain through `get` and is used by the tools, the Inspector and the
  runtime's one-time log. The codec checks only the document.
- **D4. One path per system.** The path's resolved form is in shape space. The subsystem keeps the
  last sent endpoints, or the spline's version and matrix plus the emitter's matrix, and compares
  before calling `setPath`.
- **D5. Distance to Path End** is a lazily computed `Lane` value from `KernelContext::pathEnd` (the
  path's end in simulation space, set per tick and per pack). `ScalarDriver::pathEndDistance` is
  filled by `driverOf`. The program flag `usesPathEndDistance` makes the runtime compute `pathEnd`,
  and only then.
- **D6. Skinned emission data.** `particles::SkinnedEmitSource` (bind-pose triangles, area table,
  per-vertex positions, normals, four bone ids and weights) is built by the host from
  `cpuskin::buildSource`. Each frame the host hands `EmitterInput::skin` the source and the joints'
  world skin matrices (mesh world × palette, from `cpuskin::computeSkinMatrices`). The spawn kernel
  samples it per lane in scalar code, like the Mesh shape, and writes simulation-space positions.
  The bone is `ChBone` (uint32), declared only with Follow Bone. The runtime keeps the last tick's
  joint matrices in simulation space for R15's D. Follow Bone runs in the emitter's `finishTick`
  (a worker of `ParticleWorld`, one emitter per job) after the chunks update and before the bounds,
  as Follow Parent does; it reads only that emitter's joints, filled in `beginTick`. Another target
  (a new surface) starts the joints' motion again, so nothing jumps; a point without weights follows
  no bone (`0xffffffff`), and the dominant joint is found among the picked vertices' at most 12
  joints, whatever the rig's size.
- **D7. Preview.** `ParticlePreviewSystem` gains a resolved `ParticlePath` (optional) and a
  skinned flag. The private scene loads `skinned_model` through `Model::loadModel`, starts its
  animation 0, and before each step advances it with `ActionSystem::updateAnimationPreview` and
  `cpuskin::updateTransforms`.

API sketch:

```cpp
// ParticleEffect.h
enum class WhenLimited : uint8_t { Skip, StealOldest, UseFallback };
struct ParticleEffectDocument { /* ... */ int maxInstances = 0; WhenLimited whenLimited = WhenLimited::StealOldest;
                                std::string fallbackEffect, fallbackEffectGuid; };
// ParticleSystemComponent.h
VisualEffectPathBinding path; Entity skinnedMeshRenderer = NULL_ENTITY;
// ParticleSubsystem.h
uint32_t getInstanceCount(const std::string& asset) const;
std::vector<ParticleInstanceStats> getInstanceStats() const;
```

```lua
ps:setPathEndpoints(self.hand, self.target)    -- a tether that follows both
ps.shape.shapeType = ParticleSystemShapeType.SkinnedMeshRenderer
ps.shape.skinnedMeshRenderer = self.character
ps.shape.followBone = true
print(ParticleSystem.getInstanceCount("fx/boom.particles"))
```

**MCP budget.** The new text brings `particles` to 10127 chars: `tools/mcp/budget.json` raises the
group's chars to 10500 with that reason. `preview_particle_effect` stays under the 1500 `tool_default`:
its new parameters carry no description (the guide explains them, and the eval cases
`particle_preview_path_effect` and `particle_preview_on_a_model` cover them), and S91 text no eval
case needs went to the guide, which already holds it: "default 6" (the schema says it), "with fix
hints" (the result's `fix_hint`), and the descriptions of `times`, `overdraw_map`, `reference` and
`save_path`. The tool count stays 13.

## 7. Acceptance criteria

| AC | Check | Verified by |
|---|---|---|
| AC1 | Fields round-trip and are left out at defaults; Use Fallback without a fallback is a `fallback_missing` warning and the file reads back; `fallback_unused`; `visitAssets` names the fallback; a range error names `maxInstances` | `ParticleEffectCodecTest.InstanceLimitFields` |
| AC2 | Max 2: a 3rd play Skips; Steal Oldest stops the first admitted; Use Fallback plays the fallback, then the chain, then Skips on a cycle; inline effects are not counted; a fallback that does not compile skips; a steal runs the stop action; counts reset at Play; a layer scene's start counts against the main scene's | `ParticleInstanceLimitTest.*` (ParticleSubsystem in a Scene) |
| AC3 | `fallbackDiagnostics` reports missing and cycle with their codes and the field | `ParticleInstanceLimitTest.FallbackDiagnostics` |
| AC4 | `get_particle_stats` lists `instances_by_effect`; an edit closing a cycle is refused; the Main fields patch and undo | `test_particles_tools.py::test_instance_limit` |
| AC5 | Endpoints bound to two moving GameObjects put Path-shape births on the segment between them; Spline binding samples the spline; an Endpoints binding with still ends calls `setPath` once over 30 frames, and again after one moves | `ParticlePathBindingTest.*` |
| AC6 | A Visual Effect Endpoints binding with `fromObject` follows the object | `VfxSystem.PathBindingsFollowObjects` (VfxSystemTest.cpp) |
| AC7 | Distance to Path End drives Velocity over Lifetime in the kernels (native and scalar give the same hash) and Size over Lifetime in the scalar twin; Analytic refuses it; the driver round-trips | `ParticlePathBindingTest.DistanceToPathEndDrivesVelocity`, `.DriverRoundTrips` |
| AC8 | `path_unbound` and `skinned_mesh_unbound` come with their Inspector rows in the fix; an unbound skinned shape emits at the origin | `ParticlePathBindingTest.UnboundWarning`, `ParticleSkinnedShapeTest.SceneTargetEmitsOnThePosedMesh`, `.UnboundStartsAtTheOrigin` |
| AC9 | Births land on the posed surface (a joint moved: every birth within 1e-4 of the posed triangles; a scene's character with its arm raised 90°: births on the body or the raised arm); 3 vertices skinned per birth; Vertex mode lands on posed vertices | `ParticleSkinnedShapeTest.BirthsLandOnThePosedSurface`, `.VertexModeLandsOnPosedVertices`, `.SceneTargetEmitsOnThePosedMesh`, `.EmitFromIsVertexOrTriangle` |
| AC10 | Follow Bone at Strength 1 keeps a particle at its bone-local point while the bone moves; 0 leaves it; Over Lifetime scales it | `ParticleSkinnedShapeTest.FollowBone*` |
| AC11 | Analytic refuses the skinned shape with `analytic_unsupported` at `modules.shape.shape` | `ParticleSkinnedShapeTest.AnalyticRefuses` |
| AC12 | Same seed and poses give the same state hash twice | `ParticleSkinnedShapeTest.Deterministic` |
| AC13 | Scene YAML round trip of `path`, `skinnedMeshRenderer`, `fromObject`/`toObject`; an old scene loads with defaults; clone remaps them | `StreamComponent.ParticleSystemBindings`, `ParticlePathBindingTest.CloneRemapsTheBindings` |
| AC14 | `edit_particle_effect path_binding` and `skinned_mesh_renderer` set the component in one undo step; an unskinned GameObject is an error naming `skinned_mesh_renderer` | `test_particles_tools.py::test_bindings` |
| AC15 | `preview_particle_effect path_endpoints` gives births between the points (bounds); `skinned_model` on a fixture's animated model gives particles and the same hash twice | `test_particle_preview.py::test_path_and_skinned` |
| AC16 | Lua: `setPathEndpoints` with GameObjects, `ps.shape.skinnedMeshRenderer`, `ps.main.maxInstances`, `ps.instanceCount` | `test_particles_lua.py::test_limits_paths_skinned` |
| AC17 | The Inspector rows exist and edit with undo | `ParticleModuleRows.LimitAndSkinnedRowsAreInTheTables`, `test_bindings` (component rows' undo), and screenshots from an editor on a scratch project |
| AC18 | The new MCP text has an eval case | `tools/mcp/eval/cases.py` (`particle_beam_between_objects`) |

## 8. Dependencies and conflicts

- Builds on S20, S91, S37 (pattern only) and VFX R29. No other spec blocks it.
- Merge hotspots: `ParticleEffect.h`, `ParticleModules.cpp`, `ParticleKernels.h`, `EmitterRuntime.*`,
  `ParticleSubsystem.*`, `InspectorParticles.cpp`, `ParticleTools.cpp`, `StreamComponents.cpp`,
  `RuntimeFields.gen.inc`, `tools/mcp/budget.json`, `docs/mcp/guide/particles.md`.

## 9. Risks and defaults

1. **Steal Oldest and stop actions.** A stolen system's stop action runs (Destroy destroys it).
   Default: yes, it finished early; documented.
2. **One frame of pose lag.** The palette is read from the transforms as they are when particles
   update, which may be the last frame's. Default: accepted; births and Follow Bone may trail the
   drawn mesh by one frame.
3. **Bind-pose area.** Triangles are picked by bind-pose area, not posed area. Default: accepted,
   as stretching is small for most rigs.
4. **Seeks replay the current pose.** A seek runs every tick with the pose as it is now. Default:
   documented; the preview samples the animation per step instead.
5. **Counting over the running scenes.** A private scene (the preview) counts only itself, so a
   preview never refuses a game's start nor the other way. Default: as Sound Events.

## Deviations

- **R12, Emit from.** The spec first made any Emit from other than Vertex or Triangle an error. The
  Shape dropdown keeps the Cone's default Base when a user switches to Skinned Mesh Renderer, so
  that rule refused the first edit of every new skinned effect; the other values now emit from
  triangles, as the Mesh shape already does. The spec text above says so.
- **D5, render packing.** The packing reads Distance to Path End from the particles' positions at the
  last tick, not the interpolated ones the quads are drawn at; the difference is one tick of motion.
- **R15, Follow Bone between ticks.** A frame's first tick takes the joints' whole motion since the
  last tick; further ticks in that frame see the same pose and move nothing. Seeks replay the pose
  as it is now, so they move nothing either (Risk 4).
- **Review fixes.** Use Fallback without a Fallback Effect was an error; the Inspector writes the
  When Limited row first, so the asset became unreadable. It is now a warning and such a start is
  skipped (R5). The limit fields became read-only from Lua (R27), the count runs over every running
  scene as Sound Events' (R2; first written per scene), a fallback that does not compile skips (R3),
  and the counters reset at Play start and stop.
