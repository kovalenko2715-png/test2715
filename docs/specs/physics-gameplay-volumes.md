# Physics gameplay volumes and surfaces

## 1. Goal

Designers build jump pads, fans, wind tunnels, conveyors and surfaces that sound and slide
differently without writing physics code, in 2D and 3D, and agents set them up and check them
through the tools they already use. Three features: a Launch Pad with the ballistic solver behind
it (`Physics.solveLaunch`, `Physics.predictTrajectory`), Unity's Area Effector and Surface Effector
acting on rigidbodies (and, when they opt in, character controllers), and per-part physics
materials (a Mesh Collider's submesh slots, a Terrain Layer's cells) that ray casts, shape casts and
contacts report.

## 2. Scope

**In scope**
- A pure launch solver and a trajectory predictor in `engine/core/physics`, 3D and 2D, with Lua
  (`Physics.solveLaunch`, `Physics.predictTrajectory`, `Physics2D.solveLaunch`,
  `Physics2D.predictTrajectory`) and C++.
- Launch Pad and Launch Pad 2D components; Area Effector, Area Effector 2D, Surface Effector and
  Surface Effector 2D components (Unity's effector components, separate from the particle Force
  Field: owner decision); Affected By Effectors on Character Controller and Character Controller 2D.
- Per-part physics materials: Mesh Collider Physics Materials (one per submesh slot), Terrain Layer
  Physics Material (dominant layer per heightfield cell, kept current when painted); the material of
  the part hit in casts and contacts (C++, Lua, `query_physics`); the physics debug view coloured by
  physics material with a click readout.
- Editor rows with undo, Scene view gizmos, Lua, MCP, docs and tests for all of it.

**Out of scope**
- Extending the particle Force Field (`engine/core/component/ForceFieldComponent.h`) to bodies: the
  owner chose Unity's separate effectors, so particle and physics units stay apart. The Force Field
  keeps acting on particles and foliage only.
- Unity's Point Effector 2D, Platform Effector 2D and Buoyancy Effector 2D (the engine has one-way
  tile colliders and Water Volumes with Buoyancy for those uses), and the Surface Effector's Use
  Friction, Use Bounce and Use Contact Force switches.
- 2D per-tile physics materials: a Tilemap can put tiles needing another material on a separate
  Tilemap Layer with its own Tilemap Collider 2D and collider material. Unity has none either.
- Per-part materials on convex hulls, primitives and voxel volumes (T6 keeps one material per volume).
- A collision-aware arc in the Scene view gizmo: the gizmo draws the analytic arc; the first hit
  comes from `query_physics` mode `trajectory` (which also works in Edit mode) and the Play-time
  debug view.
- Nothing on the do-not-copy list (`docs/specs/README.md`) is involved.

**Decisions reversed.** The physics-3d design (`docs/superpowers/specs/2026-10-31-physics-3d-design.md`
6.1.4, quoted in `engine/core/physics/JoltSurfaceMaterial.h`) made a collider's surface one per
collider. A Mesh Collider with Physics Materials and a Terrain's heightfield now carry one surface per
part; every other collider keeps one.

## 3. Current state (read 2026-12-09, `main` at 6c6a4a6423)

- **No launch or trajectory solver.** Lua `Physics` has casts, overlaps and closest point
  (`engine/core/script/binding/PhysicsQueriesLua.cpp`, stubs
  `engine/core/script/binding/stubs/Physics.lua`); nothing solves an arc. `query_physics`
  (`editor/mcp/tools/PhysicsQueryTools.cpp`) answers in Play only, apart from `dimension: drawn`.
- **No effector.** `ForceFieldComponent` is read by `ParticleSubsystem` and `FoliageSystem` only.
  Volume forces on bodies exist only for water (`Water::applyBuoyancy`, `WaterSystem`), applied before
  the 3D step in `PhysicsSystem::fixedUpdate` (`engine/core/subsystem/PhysicsSystem.cpp`).
- **Contact tracking.** `ContactTracker` (`engine/core/physics/ContactTracker.h`) keeps the collider
  pairs touching after each step, for bodies whose listener mask (`PhysicsCallbacks`, bits 0-11, the
  script contact messages) asks for them; 3D records come from the Jolt contact listener
  (`engine/core/util/JoltPhysicsAux.h`, `ContactRecorder3D`), 2D from Box2D's begin/end events
  (`engine/core/subsystem/PhysicsSystemContacts.cpp`). Pairs need a Rigidbody (2D) on both sides.
- **Character controllers** are moved by scripts only (`CharacterControllerSystem`,
  `CharacterController2DSystem`); after each step `postStep` carries them on platforms and applies
  root motion. They have no velocity of their own beyond `simpleMove`'s gravity.
- **One surface per collider.** `JoltSurfaceMaterial` is set on a collider's leaf; mesh shapes put
  every triangle on material 0 and heightfields have one material
  (`engine/core/physics/JoltShapeBuilder.cpp`, `buildMeshShape`, `buildHeightFieldShape`). Friction
  and restitution combine per contact from the sub-shape's surface (`combineFriction3D`). Hits
  (`RayReturn`, `engine/core/math/Ray.h`) carry the body and collider index only; `Collision` and
  `ContactPoint` (`engine/core/object/physics/Collision.h`) carry colliders, no material.
- **Terrain layers** (`TerrainSurfaceLayer.h`) hold render data only; blend maps weight them
  (`terrain/TerrainLayers.h`, `selectLayers`). Height and hole edits reach the heightfield through
  `JoltTerrainRefresh`; blend map edits mark only the render texture (`TerrainEdit.cpp`,
  `noteTerrainMapEdited`).
- **Physics debug view**: `PhysicsSystem::updateDebugLines` colours colliders by body type
  (`PhysicsSystemDebugDraw.cpp`); Game view toolbar toggle and `configure_game_view physics_debug`.

## 4. Reference

Public concepts only, nothing copied: Unity's manual pages "Area Effector 2D", "Surface Effector 2D"
and "Effectors 2D" (field names and the collider mask), "Physic Material" (per-collider material);
the Valve Developer Community page "trigger_catapult" for the idea of a volume that throws what
enters it at a target (fixed flight time always reaches). The ballistic solve is textbook projectile
motion; the discrete form follows the engine's own integrators: Jolt's
`MotionProperties::ApplyGravityAndDamping` order (velocity += gravity x dt, then x (1 - damping x dt))
and Box2D's sub-stepped integration (velocity x 1 / (1 + damping x h)). Built on:
`ContactTracker`, `PhysicsQueries3D/2D`, `CharacterControllerSystem(2D)`, `JoltShapeBuilder`,
`JoltTerrainRefresh`, `PhysicsMaterial` (`.physicsmaterial`), `PhysicsDebugLines`.

## 5. Requirements

### Launch solver and trajectory (F1)

- **R1. Solve.** `LaunchSolver::solve(from, to, gravity, options)` (`engine/core/physics/LaunchSolver.h`,
  pure, any thread) returns the launch velocity:
  - Fixed Flight Time `T > 0`: always a velocity reaching `to` after `T`.
  - Fixed Speed `s > 0` with Low or High arc: the velocity of magnitude `s` (within 0.1 %) whose arc
    passes `to`, the shorter (Low) or longer (High) flight; when no such velocity exists, no velocity
    and `minSpeed`, the least speed that reaches `to`.
  - It also reports the flight time and the apex.
- **R2. Drag and steps.** Options `drag` (linear damping, 1/s, default 0) and `timeStep` (0: the
  continuous arc; > 0: the integrator's discrete steps, rounding the flight to whole steps) with
  `damping` model Jolt (`1 - drag x h`) or Box2D (`1 / (1 + drag x h)`) and `subSteps` (Box2D's
  sub-steps, Jolt's collision steps). With steps, the body integrated by that rule lands exactly on
  `to` (float error) after the flight. A pad's own solve (the Inspector, its Fix, the readout,
  `query_physics`) is a default Rigidbody's: its linear damping and the world's steps.
  Zero gravity gives a straight line.
- **R3. Predict.** `LaunchSolver::predict` / `PhysicsQueries3D::predictTrajectory` /
  `PhysicsQueries2D::predictTrajectory`: the points of the arc from a position and velocity under
  gravity and drag, one per step (`timeStep`, default the engine's fixed step), up to `maxTime`
  (default 10 s) and at most 1024 points (the step grows to fit), and the first hit of a sphere
  (`radius`, 0: a ray) swept between consecutive points with the casts' query options (layer mask,
  ignore list, triggers); the hit carries the time along the arc.
- **R4. Lua.** `Physics.solveLaunch(from, to, options)` → `velocity, flightTime` or `nil, minSpeed`;
  options `{flightTime=}` or `{speed=, arc="low"|"high"}`, `gravity` (default the scene's), `drag`,
  `timeStep`, `rigidbody` (takes its gravity factor and linear damping and the fixed step).
  `Physics.predictTrajectory(position, velocity, options)` → `points, hit, time`, options `radius`,
  `gravity`, `drag`, `timeStep`, `maxTime`, the query options. `Physics2D.solveLaunch` /
  `Physics2D.predictTrajectory` the same in points (gravity from the 2D world, scaled by
  `pointsPerMeter`; `rigidbody` a Rigidbody2D: gravity scale, damping, sub-steps).

### Launch Pad (F1)

- **R5. Component.** `LaunchPadComponent` (YAML `launchpad`, "Launch Pad") and
  `LaunchPad2DComponent` (`launchpad2d`, "Launch Pad 2D"); fields in the table below. It acts through
  its GameObject's own Rigidbody (2D) colliders, trigger or solid.
- **R6. Launch.** Before each fixed step, every dynamic body (not attached to a parent body)
  touching the pad's colliders (the contact tracker's pairs) on a layer in `layers`, not launched by
  this pad within `refireDelay` seconds, gets its linear velocity set to the solve from its centre of
  mass to the target point, with its gravity factor (scale), its linear damping and the world's
  integrator, so it lands on the point.
- **R7. Characters.** An enabled Character Controller (2D) on a layer in `layers` whose capsule
  overlaps the pad's colliders (grown by its skin width) is launched the same way: its
  `externalVelocity` is set to the solve (centre of the capsule to the point) and `isLaunched` turns
  on (R17).
- **R8. Target.** With `target` set: its world position plus `targetOffset` (world axes); without:
  `targetOffset` in the pad's local space. A target that is gone is "no target".
- **R9. Out of reach.** Fixed Speed with an unreachable target launches at the set speed in the
  direction of the minimum-speed solve (the arc that gets nearest), and logs once per pad
  `Launch Pad '<name>': the target is out of reach at speed S, needs at least M`.
- **R10. Event.** `onLaunched(gameObject, velocity)` after each launch (C++ `FunctionSubscribe`, Lua
  `pad.onLaunched:add(fn)`).

| Field | Type | Default | Inspector label |
| --- | --- | --- | --- |
| `enabled` | Bool | true | (checkbox) |
| `target` | GameObject | none | Target |
| `targetOffset` | Vector3 (2D: Vector2) | (0, 0, 10) / (256, 0) | Target Offset |
| `mode` | FIXED_FLIGHT_TIME, FIXED_SPEED_LOW_ARC, FIXED_SPEED_HIGH_ARC | FIXED_FLIGHT_TIME | Mode |
| `flightTime` | Float, s | 1.5 | Flight Time |
| `speed` | Float, m/s (2D: points/s) | 15 / 960 | Speed |
| `refireDelay` | Float, s | 0.5 | Refire Delay |
| `layers` | Layer mask | all | Layers |

### Area and Surface Effectors (F2)

- **R11. Components.** `AreaEffectorComponent` (`areaeffector`, "Area Effector"),
  `AreaEffector2DComponent` (`areaeffector2d`, "Area Effector 2D"), `SurfaceEffectorComponent`
  (`surfaceeffector`, "Surface Effector"), `SurfaceEffector2DComponent` (`surfaceeffector2d`,
  "Surface Effector 2D"). Each acts through its GameObject's own Rigidbody (2D) colliders.
- **R12. Area Effector.** Before each fixed step, on every dynamic body touching the effector's
  colliders (trigger or solid, the contact tracker's pairs; Collider Mask filtering the other
  GameObject's layer when Use Collider Mask is on): a force `direction x (forceMagnitude + forceVariation
  x u)` (u uniform in [-1, 1], from a hash of the step and the body: repeatable) at the centre of
  mass (Force Target Rigidbody) or at the mean centre of its colliders touching the effector (Force
  Target Collider), and
  drag: linear velocity x `1 / (1 + drag x dt)`, angular x `1 / (1 + angularDrag x dt)`. A body
  touching several of one effector's colliders is pushed once. Direction: `forceDirection` (3D) or
  `forceAngle` degrees from +X (2D), in the effector's local frame unless Use Global Direction / Use
  Global Angle.
- **R13. Surface Effector.** Before each fixed step, on every dynamic body in solid contact with the
  effector's colliders: an impulse `mass x (target - v_t) x forceScale` along the surface tangent,
  where v_t is the body's velocity along it relative to the surface and target is
  `speed + speedVariation x u`. The tangent: 2D, the contact normal (out of the surface) turned
  clockwise (positive speed moves right along a floor); 3D, `direction` (effector-local) projected on
  the contact plane.
- **R14. Fields.**

| Component | Fields (Unity names) and defaults |
| --- | --- |
| Area Effector | `enabled` true, `useColliderMask` false, `colliderMask` all, `useGlobalDirection` false, `forceDirection` (0, 1, 0), `forceMagnitude` 10 N, `forceVariation` 0, `drag` 0, `angularDrag` 0, `forceTarget` RIGIDBODY (RIGIDBODY, COLLIDER) |
| Area Effector 2D | the same with `useGlobalAngle` false and `forceAngle` 90 degrees instead of the direction |
| Surface Effector | `enabled` true, `useColliderMask` false, `colliderMask` all, `speed` 1 m/s, `speedVariation` 0, `forceScale` 0.1 (0-1), `direction` (1, 0, 0) |
| Surface Effector 2D | `enabled`, `useColliderMask`, `colliderMask`, `speed` 64 points/s, `speedVariation` 0, `forceScale` 0.1 |

- **R15. Contact tracking.** The effector's and Launch Pad's bodies set a new listener bit
  (`PhysicsCallbacks::VOLUME_3D`, `VOLUME_2D`), so the backends record their pairs without any script;
  no script message is sent for them. The bit is set only while an enabled effector or pad is on the
  GameObject.
- **R16. Characters opt in.** Character Controller and Character Controller 2D gain
  `affectedByEffectors` (default false, "Affected By Effectors"); Character Controller 2D gains `mass`
  (70 kg, as the 3D one's). An Area Effector acts on an opted-in controller whose capsule overlaps
  its colliders; a Surface Effector on one standing on its collider (`groundEntity`).
- **R17. The push and input (the rule).** A controller has a runtime `externalVelocity` (3D world
  units/s; 2D points/s), Lua read and write, and `isLaunched`. After each world step (in `postStep`):
  an Area Effector adds `force / mass x dt` and its drag scales it; a Surface Effector moves its
  tangential part toward the belt speed by `forceScale`; a launch replaces it. While launched, gravity
  is added to it. The controller then moves by `externalVelocity x dt` with collide-and-slide (as
  `move`), separately from the script's own `move` / `simpleMove`, which add on top. A collision
  removes the part of it going into what was hit; landing (grounded) ends `isLaunched` and removes
  the rest when no effector acts on it; outside every effector in the air, an upward part decays by
  gravity and a downward part is dropped (the script's gravity governs falling). `simpleMove` skips
  its own gravity while `isLaunched`.
- **R18. Readout.** The physics system keeps, per step, the bodies and controllers each effector and
  pad acted on, and per body the effectors acting on it: `get_runtime_entity` lists
  `effector.bodies` on an effector and `physics.effectors` on a body or controller; a pad lists
  `launch_pad` `{target_point, reachable, velocity, min_speed, last_launched}`.

### Per-part physics materials (F3)

- **R19. Mesh Collider.** `Collider3D::physicsMaterials` (YAML `physicsMaterials`, list of
  `.physicsmaterial` paths, omitted when empty): entry i is the material of the triangles of submesh
  slot i (slots numbered over the source's mesh nodes in order; a raw mesh has slot 0); an empty
  entry or one past the list uses the collider's material. Only MESH colliders read it. Jolt's mesh
  holds 32 materials: past that, slots sharing a `.physicsmaterial` share an entry, and slots past
  31 different materials use the collider's with an error naming the fix; the collider is always
  built.
- **R20. Terrain Layer.** `TerrainSurfaceLayer::physicsMaterial` (YAML `physicsMaterial`, "" by
  default). A heightfield collider of a terrain with any layer material gives each cell the material
  of its dominant layer at the cell centre: the strongest layer weight (`selectLayers`), or the base
  (the collider's material) when the base weight is larger. A Terrain World's paged collision does
  the same per fine chunk, from the tile's own blend maps, when the chunk is built from the tile
  (paged in, or a tile edit's rebuild); its base is the World's Rigidbody material.
- **R21. Kept current.** A blend map edit (brush, MCP, Lua runtime paint) marks the terrain-local
  rectangle; before the next step the heightfield's cell materials there are rewritten in place
  (`HeightFieldShape::SetMaterials`), with no rebuild. A layer material change rebuilds the collider.
- **R22. Surfaces.** Each part gets its own `JoltSurfaceMaterial` (friction, bounciness, combine
  modes, trigger, collider index, part index), so the part's friction and bounciness apply to
  contacts.
- **R23. Hits.** `RayReturn` gains `part` (submesh slot or terrain layer, -1 none); Lua `RaycastHit`
  gains `physicsMaterial` (a `PhysicsMaterial`, nil when none) and `part`; resolution order: part's
  material, collider's script material, collider's asset, body's script material, body's asset. 2D
  hits report the collider's material the same way (no parts).
- **R24. Contacts.** `ContactPoint` / `ContactPoint2D` gain `thisMaterial` and `otherMaterial`,
  `Collision` / `Collision2D` gain `otherMaterial` (the deepest point's); `Contact3D` (global events)
  gains `getMaterial1()` / `getMaterial2()`; C++ and Lua.
- **R25. MCP hits.** `query_physics` hit items gain `physics_material` (path, `"(script)"` for a
  script-made one, null when none) and `submesh` or `terrain_layer` when a part answered.
- **R26. Debug view.** `Physics.debugDrawColor` (`BODY_TYPE` default, `PHYSICS_MATERIAL`): colliders
  drawn in a colour per material (hash of its path; grey without), mesh edges per slot, a heightfield
  as a grid (at most 64 x 64 cells) coloured per cell. Game view: the Physics toggle's menu "Color By:
  Body Type / Physics Material" with a legend; Ctrl+click in the Game view while coloured by material
  shows the readout (GameObject, collider, part, material, friction, bounciness) of the collider under
  the cursor. `configure_game_view physics_debug_color: body_type|physics_material`.

### Editor (human)

- **R27.** Add Component > Physics: Launch Pad, Area Effector, Surface Effector; Physics 2D: Launch
  Pad 2D, Area Effector 2D, Surface Effector 2D; rows with the labels above, undoable (PropertyCmd), a
  warning when the GameObject has no Rigidbody (2D) colliders. A Launch Pad shows the solved velocity,
  flight time and a warning "Can't reach the target at this speed: needs at least M" with a Fix
  button (sets Speed to M rounded up, one undo step).
- **R28.** Scene view: a selected Launch Pad draws its arc (analytic, from the pad's position) and the
  target point, red when out of reach; Area Effector draws a direction arrow on its colliders' bounds;
  Surface Effector draws the belt direction.
- **R29.** Mesh Collider rows: "Physics Materials", one asset row per submesh slot labelled with the
  slot's render material name. Terrain layer panel: "Physics Material" asset row per layer. Both one
  undo step per change.

### Agents (MCP, Lua)

- **R30.** Components through the existing routes: `add_component` / `create_entity components`,
  `set_properties`, `get_entity`, `remove_component`; `list_component_types` lists them. No new
  `create_entity` type.
- **R31.** `query_physics mode: "trajectory"`: `origin` and `to` (or `entity`: a Launch Pad, its own
  settings) or `velocity`; `speed` + `arc` or `flight_time`; `radius`; `dimension`; `draw`. Works in
  Play and Edit mode (in Edit mode the tool makes the scene's bodies for the query and releases them,
  as a Play's start and Stop do). Result: `reachable`, `velocity`, `flight_time`, `min_speed`, `apex`,
  `points`, `hit` (with `physics_material`); `next` names the minimum speed when unreachable.
- **R32.** `edit_colliders` accepts and returns `physics_materials` on mesh colliders; terrain layers
  through `set_properties` (`surfaceLayers[i].physicsMaterial`).
- **R33.** Lua classes `LaunchPad`, `LaunchPad2D`, `AreaEffector`, `AreaEffector2D`,
  `SurfaceEffector`, `SurfaceEffector2D` (component properties, `GameObject:get/add/remove...`),
  `CharacterController(2D).affectedByEffectors`, `.externalVelocity`, `.isLaunched`; stubs and
  `docs/mcp/guide/lua-api.md`, `docs/mcp/guide/physics.md`.

### Platform, performance

- **R34.** CPU only, the same on all five backends and six targets (no GPU work; the debug colours
  are line colours).
- **R35. Off costs nothing.** No effector or pad: one component-array size test per step; disabled:
  skipped, its listener bit cleared. No character opted in: no overlap query. No per-part material:
  colliders built as before (one material), no blend-map marking.
- **R36. Budgets.** 64 dynamic bodies inside one Area Effector: the effector pass under 0.05 ms a step
  on the CI runner (`EffectorsBench`, printed, enforced with `perfSlack()`); a `predictTrajectory` of
  600 steps with a sphere under 1 ms. Mobile and web: the same code, budgeted at 16 effectors and 256
  touching bodies.

### Data & compatibility

- **R37.** New components are appended to the registry and `ComponentType`; every new field is
  optional with a default: no version bump, old scenes load unchanged (an empty `physicsMaterials`
  and an empty layer `physicsMaterial` build what they built before). Cooked scenes read them through
  `RuntimeFields.gen.inc`. The `.physicsmaterial` files ship as the colliders' `material` ones do
  (the project's assets).

## 6. Design decisions

- **D1. One solver, two forms.** The continuous closed form (with drag, `v0 = (c (d - g (T/c - (1 -
  e^-cT)/c^2))) / (1 - e^-cT)`, its c → 0 limit without drag) and the discrete sum over the
  integrator's steps share one interface; Fixed Speed searches the flight time (closed form without
  drag, a golden-section minimum then bisection on each side otherwise). Pads use the discrete form so
  bodies land on the point.
- **D2. Effectors act through contact tracking, not their own shapes.** A listener bit records the
  pairs; the effector reads `ContactTracker::getPairsOf` before the next step (one step of latency,
  as Unity's FixedUpdate). Controllers are not bodies in the tracker: one overlap query per opted-in
  controller per step, only while effectors or pads exist.
- **D3. Surface Effector by impulse, not solver surface velocity.** Box2D as vendored has no tangent
  speed in its solver and Jolt's `mRelativeLinearSurfaceVelocity` would serve 3D only; one impulse
  rule works for both worlds and for controllers, with Unity's Force Scale meaning.
- **D4. Separate 2D and 3D components**, as Rigidbody / Rigidbody 2D: fields differ (angle vs
  direction, points vs metres).
- **D5. Parts are surfaces.** A part is a `JoltSurfaceMaterial` in the leaf's material list; the hit's
  sub-shape gives it, so hits, contacts and friction need no extra lookup table. `RayReturn` carries
  the part index (no string per hit); the material is resolved when asked (Lua, MCP).
- **D6. Dominant layer per cell**, at the cell centre: one byte per cell, cheap to rewrite in place.
  It can disagree with the blended look near borders (documented).
- **D7. Edit-mode trajectory** makes the scene's bodies through the same path Play's start uses and
  releases them with `restartWorlds`, so the answer is the one Play would give.

## 7. Acceptance criteria

1. `LaunchSolver.*` (core): flight time reaches the target, continuous and discrete; Fixed Speed low
   and high arcs keep the speed and reach; unreachable returns the minimum speed (equal to the
   closed form `sqrt(g (h + sqrt(h^2 + d^2)))`); drag compensated; zero gravity.
2. `PhysicsVolumesTest.LaunchPad*` (core, physics worlds): a dynamic box on a 3D pad lands within 5 cm of the target
   (Fixed Flight Time and Fixed Speed); the 2D twin within 2 points; a character controller is
   launched and lands near the target; Refire Delay and Layers hold; `onLaunched` fires once per
   launch; unreachable logs once.
3. `PhysicsVolumesTest.PredictTrajectory*` (core): `predictTrajectory` hits a wall at the analytic time within one step,
   in 3D and 2D, with a radius and with a layer mask that skips it.
4. `PhysicsVolumesTest.AreaEffector*`, `SurfaceEffector*`, `Controller*`, `DisabledEffector*`, `ExternalVelocityRule`
   (core): a body in a trigger effector reaches the velocity
   `F/m x t` within 2 %, in 3D and 2D; Collider Mask skips another layer; Drag slows; Force Target
   Collider spins an off-centre body; a box on a Surface Effector approaches the belt speed, 3D and
   2D; an opted-in controller is pushed and one not opted in is not; a disabled effector leaves no
   listener bit and no recorded pair.
5. `EffectorsBench.SixtyFourBodiesInOneArea` prints the pass time.
6. `PhysicsMaterialParts.*` (editor tests, model loads): a ray on submesh 1 of a two-slot Mesh
   Collider reports slot 1's material and slot 0 the collider's; friction follows the slot; a terrain
   with two layers reports the painted layer's material, and after a runtime blend-map paint the new
   one without a rebuild; a contact's `otherMaterial` is the part's; an empty list builds one surface.
7. `LuaPhysicsGameplay.*` (core): the Lua forms of R4, R23, R24 and R33.
8. Serialization: `StreamComponent.*` round-trips the six components, the new collider list and the
   layer field; `ReflectParity.*`, `ReflectRegistry.CatalogSnapshot` regenerated; an old scene without
   the fields loads unchanged.
9. MCP `test_physics_gameplay_volumes.py`: components through `add_component` / `set_properties` with
   undo; `query_physics trajectory` in Edit and Play, `next` names the minimum speed; Play a pad and
   read `launch_pad` and the body near the target; effector readouts; `physics_material` in hits;
   `edit_colliders physics_materials`; `configure_game_view physics_debug_color`.
10. Screenshots from an editor on a scratch project: the Launch Pad arc gizmo and warning, the debug
    view coloured by material with the legend.
11. `tools/mcp/eval/cases.py` cases for the new `query_physics` mode and the readouts.

## 8. Dependencies & conflicts

- Builds on S96 (queries, attached colliders), physics-contacts (tracker), S22 (controllers), T1/T3
  (terrain edits, layers).
- Merge hotspots: `editor/Catalog.h`, `editor/reflect/Registry.cpp`, `EntityRegistry.cpp`,
  `EntityCloner.cpp`, `RuntimeFields.gen.inc`, `catalog_snapshot.json`, `AllComponents.scene`,
  `PhysicsSystem.cpp`, `docs/mcp/guide/physics.md`, `docs/mcp/guide/lua-api.md`.

## 9. Risks & defaults

- Damping beyond linear (angular, contacts on the way) and Box2D's soft contacts make landings
  approximate: pads aim the centre of mass and ignore spin.
- A controller's external velocity is a second motion beside the script's: documented rule R17; a
  script can read or zero `externalVelocity`.
- The dominant-layer cell can differ from the blended look at layer borders (D6).
- Effector pushes have one step of latency (D2).
- Edit-mode trajectory costs a body build of the scene per call (D7); fine for an agent call, not a
  frame.

## Deviations

- R26 2D: Box2D's debug draw takes no colour per shape, so with Physics Material colours the engine
  draws the 2D shapes itself (polygons, circles, capsules, segments, chain segments) and Box2D's draw
  keeps the joints and contacts only.
- R18: the readouts name the effectors and bodies of the last step; a body pushed by two effectors
  lists both. Lua reads the same lists (`effector.bodies`), and a controller's in
  `get_runtime_entity` (`physics.effectors`) though it has no Rigidbody.
- R27: the Fix button reads "Fix: Speed" beside the warning; the solved throw is shown in Edit mode
  too (from the pad's position, the scene's gravity).
- R1: with `timeStep` (every pad launch), Fixed Speed rounds the flight to whole integrator steps so
  the body lands exactly (R2); the speed is then the step-rounded one, which can differ from `s` by
  more than 0.1 % on a short flight. Landing on the target was kept over the exact speed. The high
  arc is capped at `maxFlightTime` (60 s): a speed above what that flight needs throws on the capped
  flight at its own, lower speed (`LaunchSolver.HighArcCappedAtMaxFlightTime`).
- R12: Force Target Collider pushes at the mean centre of the body's colliders touching the
  effector, not one touching collider's: a body with several colliders inside got its push at
  whichever pair came first, so a symmetric body turned one way or the other step to step.
- R31: no `velocity` input. Sweeping an arc from an explicit velocity is Lua
  `Physics.predictTrajectory`; the tool solves a launch (`to` with `speed` or `flight_time`, or a
  pad), which every eval case uses, and the input was cut to keep `query_physics` near its budget.
- AC6: the mesh and model tests are core tests that build a Mesh and a Model's mesh nodes in memory
  (`PhysicsMaterialPartsTest.*`, `ModelSlotsRunThroughItsMeshNodes` for the slot numbering across
  nodes) instead of loading a model file in the editor tests: the slot numbering and materials are
  the engine's, and a loaded model reaches them through the same `meshNodesMapping`.
- AC7: R24's contact fields in Lua are checked in the editor test
  `PhysicsContactsTest.CollisionsCarryEachSidesPhysicsMaterial` (3D and 2D), where scripts receive
  collisions, rather than in `LuaPhysicsGameplay.*`.
- R20 on a Terrain World: the coarse stand-in a subject gets over a tile not in memory yet (built
  from the overview, which keeps heights and a colour, no blend weights) has the World's own
  material until the tile's fine chunks replace it, a few frames later; the fine chunks carry the
  layers. Tests: `TerrainWorldPhysicsMaterial.*`.
- R20/R21: a heightfield built before its blend maps have pixels gives every square the base
  material and asks again each step for up to 600 steps (then logs that the layers' materials do not
  apply); a layer material change marks the terrain (Inspector and Terrain window, through the
  `UpdateFlags_Terrain_Physics` flag), and the colliders are built again when a layer gained, lost or
  changed its material.
