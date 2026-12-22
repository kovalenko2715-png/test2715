# Lua bulk transforms

Issue #104: 10,000 GameObjects whose small Lua script moves them every frame run at about 3.4 FPS
in editor Play. A profile at 1,600 objects showed Update at 41.7 ms, 17.6 ms of it Lua (about 11 us
per script: one `onUpdate` dispatch and a few bound calls), and Draw at 54.8 ms against 31 ms when
the same objects stand still.

## 1. Goal

One script can move thousands of objects each frame for the cost of one bound call. Today every
moved object costs a script dispatch and at least one bound call, and many of those calls make a
userdata.

## 2. Scope

In scope:

- `Scene` methods that write the local positions, rotations and scales of many entities from flat
  number arrays, and read their positions back.
- Numeric getters on `GameObject` (`getPositionXYZ`, `getScaleXYZ`, `getWorldPositionXYZ`) so that
  per-object code that still reads poses leaves no garbage (#415).

Out of scope:

- The Draw cost of the objects themselves. The profile of the issue's scene
  (`tools/mcp/tests/test_many_moving_objects.py`, 10,000 coins, RTX 3080 Ti) shows it is not the shadow
  cache's invalidation (already per slot the moved bounds touch) but the per-draw path every coin
  walks before the render layer merges the coins into one instanced draw: 15 to 26 ms a frame,
  moving or not, and again per shadow cascade when the casters move. The instance fast path that
  removes it is its own spec and change.
- A query or system object that iterates a component set inside the engine. `findEntitiesWith`
  already gives the entity list once, and the scripts keep it.
- Parallel or job-based Lua: the Lua state belongs to the main thread.

## 3. Current state

- Per-object writes: `GameObject.position`, `setPosition(x, y [, z])`, `setRotation(x, y, z)` and
  `setScale` (`engine/core/script/binding/GameObjectClassesLua.cpp`). Each call is a LuaBridge
  dispatch plus a `Transform` lookup. A `position` read makes a `Vector3` userdata.
- Bulk Lua APIs exist only for `SpriteBatch:setPositions`, `LineRenderer` points and mesh
  instances. Nothing writes the Transforms of many GameObjects in one call.
- `Scene:findEntitiesWith({"Transform", ...})` returns the entity ids
  (`engine/core/script/binding/CoreClassesLua.cpp`).

## 4. Reference

No outside engine. Unity's closest equivalent is `TransformAccessArray` with jobs, which this
engine does not copy (the Lua state is single threaded).

## 5. Requirements

Functional:

- R1 `scene:setPositions(entities, values)`, `scene:setRotations(entities, values)` and
  `scene:setScales(entities, values)`. `entities` is a list of entity ids. `values` holds x, y, z
  per entity in the same order. Rotations are Euler degrees, as `GameObject:setRotation`. Each
  returns the count it set.
- R2 Each write does what the matching `GameObject` setter does: it sets the local value, sets
  `needUpdate`, and stamps the Transform changed when the value differs (`findChangedEntities`
  sees it). The same value changes nothing.
- R3 `scene:getPositions(entities, out)` writes x, y, z per entity into `out` and returns the
  count.
- R4 Errors name the argument and the entry: an entity without a Transform, an entry that is not
  an integer, a value that is not a number, `values` too short. The entries before the bad one
  have been written.
- R5 `GameObject:getPositionXYZ()`, `getScaleXYZ()` and `getWorldPositionXYZ()` return three
  numbers, and nothing (nil) on an entity without a Transform, as the properties do.

Performance:

- R6 None of these calls leaves Lua garbage once `out` has grown.
- R7 Setting 10,000 positions in one call is at least twice as fast as a Lua loop of
  `GameObject:setPosition` over cached wrappers. The benchmark run enforces this; other runs only
  print it.

Agent UX: the methods are listed in `docs/mcp/guide/lua-api.md` (2.9 Scene, 4.2 GameObject) and
in the generated Lua stubs (`tools/lua_api` overrides).

Data and compatibility: no stored data changes.

Platform: plain Lua C API and ECS writes, so they work on every backend and export target.

## 6. Design constraints and decisions

- lua_CFunctions on `Scene` in `CoreClassesLua.cpp`. The work runs in a helper that raises no Lua
  error while a C++ object is alive. Lua is built as C, so `luaL_error` longjmps.
- The Transform array is looked up once per call. `findComponent` and `markChanged` are used per
  entity, with no settle.
- Flat arrays rather than tables of Vector3: they read with `lua_rawgeti`, and a script fills
  them without making userdata.

## 7. Acceptance criteria

- AC1 (R1 to R5) `LuaAllocation.SceneBulkTransforms` and
  `LuaAllocation.GameObjectNumericGettersMakeNoGarbage` (`engine/tests/core/script/LuaAllocationTest.cpp`):
  the values reach the Transforms and wrappers, the change stamps, every error message, nil
  without a Transform.
- AC2 (R6) The same tests measure `collectgarbage("count")` over 1,000 calls with the collector
  stopped: 0 bytes.
- AC3 (R7) `LuaBindingBench.BulkTransforms` prints both timings and their ratio, and enforces
  R7 when `JASPER_TEST_PERF_SLACK` is set.

## 8. Dependencies and conflicts

The touched files are `CoreClassesLua.cpp` and `GameObjectClassesLua.cpp`, which every Lua API
change touches.

## 9. Risks and defaults

- A script that moves objects with bodies still fights the physics the same way a per-object
  `setPosition` does. Nothing new.
- Partial writes on an error (R4) keep the call to one pass. Checking everything first would read
  every value twice.
