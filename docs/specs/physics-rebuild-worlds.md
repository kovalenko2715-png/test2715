# Rebuilding a scene's physics worlds (#463)

**Status: implemented** (`fix/determinism-2`).

## Problem

Box2D and Jolt repeat a run bit for bit only from the same history. Their body and shape ids, free
lists, broad phase and contact caches all change the solve order. A game that rebuilds a level inside
one running scene destroys the last level's GameObjects and makes the new ones. It then simulates in
worlds that remember every earlier level, so the same inputs give a different run from the level's
first load in a fresh Play. The arcade port's Duo levels showed this (issue #463). Each Play already
starts new worlds (#44); a running scene had no way to do the same.

## API

- Lua: `scene:rebuildPhysics([keepVelocity])` returns `true` when done, `false` when deferred.
- C++: `Scene::rebuildPhysics(bool keepVelocities = false)`, which forwards to
  `PhysicsSystem::rebuildWorlds`.

The scene's 2D and 3D worlds are made again from its components, exactly as a Play's start makes them.
The Play start and this call share one path: `restartWorlds`, then `loadBodies(hierarchyOrder)`.

## Decisions

| Question | Answer |
| --- | --- |
| What is rebuilt | Every Rigidbody / Rigidbody 2D body with its colliders, the tilemap colliders' generated shapes, every joint, the character controllers' and vehicles' runtime, in new worlds. A 3D world that still holds bodies of other owners (voxel blocks, terrain worlds) is kept and the scene's own bodies are made again in it. |
| Creation order | The scene's hierarchy order (the Transforms' order), bodies first, then joints. It follows what made the GameObjects, not what came and went before, so two rebuilds of the same scene state are bit-identical. A Play's start uses the same rule. |
| Bodies that stay | Each body is made where its Transform is, with its component's settings (type, mass, materials, constraints). By default it is still: no velocity, awake, no accumulated force, no pending MovePosition, no follow state. `keepVelocity = true` carries each non-static body's linear and angular velocity over. |
| Contact callbacks | The pairs that touched before the rebuild stay known. A pair that still touches after it gets `Stay` (no `Exit`, no second `Enter`). A pair that no longer touches gets its `Exit` at the next step, as without the rebuild. Box2D and Jolt contact caches start empty. |
| Handles | Lua `Rigidbody2D`, `Rigidbody`, `Joint2D` and `Joint3D` objects name a GameObject, not an engine body, so they stay valid. The component holds the new body's id. |
| Queries | Bodies are made inside the call, so a raycast or overlap right after it sees the new worlds. |
| Inside the physics step | A call from the step or its contact callbacks (anywhere inside `PhysicsSystem::fixedUpdate`) is deferred to the end of that `fixedUpdate` and returns `false`. The last call's `keepVelocity` wins. A call from `onFixedUpdate`, `onUpdate` or `init` runs at once. |
| Cost | Nothing unless called. One call costs about one scene load of the physics bodies. |
| Determinism scope | Same build, same platform, same scene state and same inputs per fixed step. Script state and anything outside physics are the game's to reset. |

## Acceptance

- `SimulationDeterminism.ALevelRebuiltInPlaceRunsAsAFreshPlay2D` / `3D`: a level rebuilt in place after
  other levels and after itself is bit-identical, step by step, to its first load in a fresh Play.
- `SimulationDeterminism.ARebuildKeepsWhatScriptsHold`: no `Exit` and no second `Enter` for a resting
  contact, the old handle reads the new body, a raycast in the same frame hits, `keepVelocity` keeps the
  velocity, the default zeroes it, and a call from a contact callback returns `false` and runs after
  the step.
- The arcade port's Duo level replayed in one Play session, calling the API at the level's first
  playable step, gives the same per-step positions as a fresh Play (scratch copy; see the PR).
