# Local patches to JoltPhysics

Jolt is vendored at v5.2.0. Each changed line carries a `JasperEngine patch` comment, and each patch
is listed here, so an update of Jolt knows what to carry over (or drop, once upstream has it).

## 1. The depth of a contact replayed from the cache (upstream v5.4.0)

A body pair that barely moved since the last step reuses its cached manifolds
(`ContactConstraintManager::GetContactsFromCache`) and calls `ContactListener::OnContactPersisted`
with a penetration depth estimated from the cached points. The loop over the points read point 0
every time, so the estimate was the first point's depth, not the deepest one's. A body resting on
an edge whose first cached point was a speculative one (not touching yet) read as apart for as long
as it rested: `PlacementWorld`'s decomposed ring over a peg never fell asleep on Windows (its
"falling" rule waits for a touching contact), and `Contact3D::getPenetrationDepth` (also Lua's)
gave that point's depth. Which point comes first follows the platform's floating point: the ring
rested that way on MSVC builds and not on GCC's.

- `Jolt/Physics/Constraints/ContactConstraintManager.cpp`, `GetContactsFromCache`: the depth of
  point `i`, as upstream's v5.4.0 ("Fixed passing underestimate of penetration depth in
  `ContactListener::OnContactPersisted` when the contact comes from the contact cache").

Drop on an update to v5.4.0 or later. Covered by `JoltContactCache.PersistedDepthIsTheDeepestCachedPoint`
(`engine/tests/core/physics/JoltContactCacheTest.cpp`) and `PlacementWorldColliders.RingOverPeg`
(`editor/tests/engine/physics/PlacementWorldTest.cpp`, on Windows).

## 2. A body out of the world is never activated (not upstream)

`BodyManager::ActivateBodies` asserted that the body was in the broad phase and, in a build without
asserts, put a removed body in the active list anyway. Every `BodyInterface` call that wakes a body
goes through it (`ActivateBody`, `SetLinearVelocity`, `AddForce`, `AddImpulse`, `SetPosition` with
`EActivation::Activate`, `MoveKinematic`, a constraint's `BuildIslands`, a vehicle's step), so a
script driving the body of a switched-off GameObject (`setActive(false)` removes it from the world)
woke it, and the next step updated a broad phase entry it did not have: a crash on a job thread in
`QuadTree::NotifyBodiesAABBChanged` from `PhysicsSystem::CheckSleepAndUpdateBounds`, a heap overflow
under ASan (#432). Upstream (v5.2.0 and its master since) makes it the caller's contract: the same
assert, "Use BodyInterface::AddBody to add the body first!", and no check in a release build. The
engine keeps the guard anyway: a script call must not corrupt the world, and the callers are too many
(Lua's, constraints', vehicles') to guard each one. `Rigidbody` also ignores those calls for a body out
of the simulation, so this guard is what holds for every other path.

- `Jolt/Physics/Body/BodyManager.cpp`, `ActivateBodies`: a body not in the broad phase is skipped (the
  assert goes: it is no longer an error; `AddBody` with `EActivation::Activate` wakes the body).

Carry over on every update, until upstream skips such a body itself. Covered by
`ContactEvents3DTest.BodiesOfSwitchedOffRootsStayAsleepWhateverDrivesThem` and
`ContactEvents3DTest.ScriptCallsOnBodiesOutOfTheSimulationAreIgnored` (`engine/tests/core/physics/ContactEvents3DTest.cpp`).
