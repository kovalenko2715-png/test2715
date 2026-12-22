# Box2D in JasperEngine

Vendored Box2D 3.1.0 (`src/core.c`), single-threaded worlds (no task system).

## Local patch: surface callbacks

Every hunk is marked `// JASPER PATCH: surface callbacks (upstream 3.1 API)`. It backports the
friction/restitution callbacks of upstream Box2D 3.1 so the engine can apply the per-collider
combine modes of `PhysicsMaterial` (`engine/core/physics/PhysicsMaterial.h`, physics-2d D12):

- `types.h`: `int userMaterialId` in `b2ShapeDef` and `b2ChainDef` (default 0), the
  `b2FrictionCallback` / `b2RestitutionCallback` typedefs.
- `box2d.h`: `b2World_SetFrictionCallback`, `b2World_SetRestitutionCallback`,
  `b2Shape_SetUserMaterial`, `b2Shape_GetUserMaterial`, `b2Chain_SetUserMaterial`.
- `shape.h/.c`: the id stored per shape; chains copy it to their segments.
- `world.h/.c`: the callback pointers (NULL by default: the world mixing rules as before).
- `contact.c`: a new contact mixes friction and restitution through the callbacks when they are set,
  and every contact update mixes them again from its shapes, so a shape's friction, restitution or
  material id changed at run time reaches the contacts it already has (unpatched 3.1 keeps the
  values of when the contact was made; refiltering to remake them sends end / begin events).

With no callback set and no surface changed at run time Box2D behaves exactly as unpatched. When updating Box2D, drop the hunks that
upstream already has (3.1 upstream keeps `userMaterialId` inside `b2SurfaceMaterial`).

## Local patch: max rotation

Every hunk is marked `// JASPER PATCH: max rotation`. Box2D 3.1 caps a body's rotation per step at
the compile-time `B2_MAX_ROTATION` (0.25 pi) unless the body allows fast rotation, and has no way to
change that flag on a live body. The engine's scene settings `physics2DMaxRotation` (Unity's Physics
2D "Max Rotation Speed") and the Rigidbody 2D's `allowFastRotation` need both (docs/specs/S96-physics-gaps.md
REQ-32, REQ-33):

- `types.h` / `types.c`: `float maximumRotation` in `b2WorldDef`, default `B2_MAX_ROTATION`.
- `world.h` / `world.c`: the world's `maxRotation`, made from the def; `b2World_SetMaximumRotation`,
  `b2World_GetMaximumRotation`.
- `solver.c`: the velocity integration caps the angular speed at the world's value instead of the constant.
- `box2d.h` / `body.c`: `b2Body_SetAllowFastRotation` (3.1 has only the body def's field).

With the default the solver computes exactly what unpatched 3.1 does (the same float). When updating
Box2D, carry the hunks over unless upstream has a world setting and a body setter for the same (check
the velocity integration in `solver.c`).

## Local patch: contact offset

Every hunk is marked `// JASPER PATCH: contact offset`. Box2D 3.1 solves contacts to a separation of
zero, so a resting body sits on (with soft contacts slightly in) what holds it; Box2D v2, and Unity's
Default Contact Offset on it, kept a skin between them. The scene setting `physics2DContactOffset`
needs a per-world gap (issues #441, #445):

- `types.h` / `types.c`: `float contactOffset` in `b2WorldDef`, default 0.
- `world.h` / `world.c`: the world's `contactOffset` (clamped to 0 .. 2 * `B2_SPECULATIVE_DISTANCE`,
  the reach the broad-phase margins of static and moving shapes guarantee), `b2World_SetContactOffset`,
  `b2World_GetContactOffset`.
- `box2d.h`: the two functions.
- `contact.c`: with a gap, each contact's manifold is computed with one of its shapes (the first that
  has a radius: circle, capsule or polygon) that much larger, as a rounded polygon is: the solver
  keeps the gap and the speculative reach grows by it. Queries, casts, sensors and continuous
  collision see the shapes as they are.

With the default (0) the contact update runs the unpatched code. When updating Box2D, carry the hunks
over unless upstream has a world setting for the same.

## Local patch: chain continuous

Every hunk is marked `// JASPER PATCH: chain continuous`. Box2D 3.1 skips the time of impact against a chain segment whenever the fast shape's centroid
finishes in front of the segment's line, so a capsule landing fast on a chain (a tile outline) sinks
up to half its height into it for a step and is pushed out over the next ones (issue #445). The patch
skips it only when the centroid finishes more than a quarter of the body's smallest extent in front
and came closer by less than that (sliding along the chain, where a time of impact would pause it at
junctions); a centroid that started behind is still skipped (one-sided chains). Segments shorter than
`B2_LINEAR_SLOP` keep the upstream test. It changes how existing levels play, so a world runs it only
when enabled (the scene setting `physics2DContinuousChains`, off by default):

- `types.h` / `types.c`: `bool enableChainSweep` in `b2WorldDef`, default false.
- `world.h` / `world.c`: the world's `enableChainSweep`, `b2World_EnableChainSweep`,
  `b2World_IsChainSweepEnabled`; `box2d.h`: the two functions.
- `solver.c` (`b2ContinuousQueryCallback`): the test above when enabled.

Disabled, the solver runs the unpatched test. When updating Box2D, drop the hunks if upstream's test
already sweeps a shape that enters the segment.

## Local patch: bullets against bullets

Every hunk is marked `// JASPER PATCH: bullets against bullets`. Box2D 3.1 never sweeps a bullet against another bullet, because with
worker threads the other's sweep is written at the same time; the engine's Continuous collision
detection maps to bullets, and Box2D v2 (Unity) swept bullets against each other, so two Continuous
bodies sank into each other for a step (issue #444). A world with one worker (the engine's) solves
its bullets in order: another bullet is then on its whole sweep or already where its own sweep
stopped, both fixed during this sweep, so it is swept against. With more workers bullets are skipped
as upstream does. It changes how existing levels play, so a world sweeps them only when enabled (the
scene setting `physics2DContinuousPairs`, off by default):

- `types.h` / `types.c`: `bool enableBulletSweep` in `b2WorldDef`, default false.
- `world.h` / `world.c`: the world's `enableBulletSweep`, `b2World_EnableBulletSweep`,
  `b2World_IsBulletSweepEnabled`; `box2d.h`: the two functions.
- `solver.c` (`b2ContinuousQueryCallback`): another bullet is skipped unless enabled on one worker.

Disabled, the solver skips bullets as unpatched 3.1 does. When updating Box2D, carry the hunks over
unless upstream sweeps bullets against bullets.
