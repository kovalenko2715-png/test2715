---@meta _
-- Hand-written shapes of the Level World events (engine/core/script/binding/LevelClassesLua.cpp,
-- docs/tilemaps.md "Levels and Level Worlds"), appended to the generated stubs.

---LevelWorld.onLevelEntered: the first focus moved into `level`; `previous` is the Level it entered
---before (nil the first time). Raised in Play while the world follows its focuses, after the
---activations of the same change.
---@alias LevelEnteredHandler fun(level: WorldLevel, previous: WorldLevel?)

---LevelWorld.onLevelActivated and onLevelDeactivated: the world's streaming switched `level` on
---or off (setActive). A Level saved inactive is never activated by it.
---@alias LevelActivationHandler fun(level: WorldLevel)
