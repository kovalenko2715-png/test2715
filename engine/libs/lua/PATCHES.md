# Lua: local patches

Lua 5.4.7 from [lua.org](https://www.lua.org/ftp/), compiled as C (`CMakeLists.txt`). Every local
change is listed here and marked in the sources by a `JasperEngine (PATCHES.md <n>)` comment. An
upgrade takes the new upstream sources and applies each change again, in this order, then runs the
tests named with it.

## 1. `lua_savepoint` / `lua_rollback` (#562)

The editor runs Lua callbacks under a crash guard (`engine/core/util/CrashGuard.h`,
`CrashHook::runGuarded`): a native fault in a C function a Lua function called is recovered with
`siglongjmp` (SEH on Windows), which jumps over every `lua_pcall` in between. No pcall restores the
thread's C-call depth (`nCcalls`), `CallInfo`, stack top, error handler and `errorJmp`, so each
such crash leaked a level of depth, and after `LUAI_MAXCCALLS` of them every call failed with
"C stack overflow".

- `lua.h`: the `lua_Savepoint` struct (opaque to the engine) and the two functions.
- `lapi.c`, at the end: `lua_savepoint` records those fields; `lua_rollback` puts them back,
  closes the open upvalues and to-be-closed variables above the recorded top
  (`luaD_closeprotected`, as `luaD_pcall` does on an error), sets the top back and shrinks the
  stack and its `CallInfo` list.
- Used by `engine/core/script/LuaBinding.cpp` (`enterGuardedLuaCall`, `leaveGuardedLuaCall`).
- Test: `FunctionSubscribeCompatTest.CrashInsideALuaCallLeavesTheLuaStateUsable`
  (`engine/tests/core/util/FunctionSubscribeCompatTest.cpp`).

## 2. A resumed thread takes the main thread's hook, when the engine owns it (script-debugging R20)

A Lua thread copies its creator's hook once, in `lua_newthread`; the engine's hooks (the hang
watchdog, `eval_lua`'s timeout, breakpoints: `engine/core/script/LuaHooks.h`) are armed on the main
thread, so a coroutine made earlier never saw them, and one made under a scoped hook kept it after
the scope ended.

- `lstate.h`: `global_State::ownedhook`, the embedder's test of the hooks it owns (NULL in a new
  state, set in `lstate.c`'s `lua_newstate`); `lua.h`, `ldebug.c`: `lua_setownedhook` sets it.
- `ldo.c`, `lua_resume`: before `luai_userstateresume`, with a test set, a thread whose hook is not
  the main thread's takes the main thread's hook, mask and count (`lua_sethook`) when its own hook is
  none or owned and the main thread's is none or owned. A hook a script set on a thread
  (`debug.sethook(co, ...)`) is never replaced, and a thread already under the main thread's hook
  keeps its own mask (breakpoints keep a mask per thread). States without a test (an isolated
  `ProjectChecks` state, a test host's) behave as upstream.
- Used by `engine/core/script/LuaHooks.cpp` (`LuaHooks::stateCreated` sets the test).
- Tests: `LuaHooksTest.ACoroutineMadeEarlierRunsUnderAHookArmedLater`,
  `LuaHooksTest.AScriptsOwnCoroutineHookSurvivesAResume`,
  `CoroutineTest.OnlyTheFirstSegmentRunsUnderTheCallersHook` (`editor/tests/ScriptSchedulerTest.cpp`).

## 3. `lua_getalllines` (script-debugging R26)

`lua_getinfo(L, ">L")` lists the active lines of one function, not of the functions nested in it,
and no API reaches those. A breakpoint on a line without code is refused with the nearest line that
has code, which needs every line of the chunk.

- `lua.h`: the declaration; `ldebug.c`, beside `collectvalidlines`: `collectalllines` walks a
  prototype and its nested prototypes (`p->p`) with the same line rules, `lua_getalllines` pushes the
  table for the Lua function on top (nil for a C function).
- Used by `engine/core/script/LuaBreakpoints.cpp` (`LuaBreakpoints::codeLines`).
- Test: `LuaBreakpoints.NearestCodeLineCoversNestedFunctions`
  (`engine/tests/core/script/LuaBreakpointsTest.cpp`).

## 4. `lua_dumpkeeplines` (content bundles R55)

A protected build ships its Lua as bytecode without the names of locals and upvalues but with
the chunk name and line numbers, so errors and crash reports still read `path:line:`
(`docs/specs/content-bundles.md` R55, D29). Stock `lua_dump` keeps all the debug information or,
with `strip`, none of it. The chunk this writes is in the official format: the stock `lundump.c`
loads it (no local or upvalue names, as after `strip`).

- `ldump.c`: `DumpState` has `stripnames`, which `dumpDebug` reads for the local and upvalue
  names where it read `strip`; `luaU_dump`'s body is `dumpChunk`, which `luaU_dump` calls with
  `stripnames = strip` (unchanged for every caller) and `luaU_dumpkeeplines` with `strip = 0`,
  `stripnames = 1`.
- `lundump.h`: `luaU_dumpkeeplines`. `lua.h`, `lapi.c` (at the end): `lua_dumpkeeplines`, as
  `lua_dump` with that mode.
- Used by `editor/bundle/LuaBytecode.cpp` (`lua_bytecode::compile`).
- Tests: `LuaDumpKeepLines.*` (`engine/tests/core/script/LuaDumpKeepLinesTest.cpp`), and the
  bytecode cases of `LuaBytecodeLoad.*`, `LuaReloadTest.Bytecode*` and `LuaBytecode.*`
  (`editor/tests/bundle/LuaBytecodeTest.cpp`).

## 5. 64-bit integers with `LUA_USE_C89` (content bundles R55)

Android compiles Lua with `-DLUA_USE_C89` (`engine/CMakeLists.txt`), which turned on
`LUA_C89_NUMBERS` and so made `lua_Integer` a `long`: 4 bytes on armeabi-v7a and x86, 8 on every
other target. Scripts then overflowed at 2^31 on those phones only, and they refused the bytecode
the editor compiles once for every target ("integer size mismatch"). Every target now has a
`long long` `lua_Integer` and a `double` `lua_Number`; the rest of what `LUA_USE_C89` selects
(`sprintf`, Lua's own hexadecimal float conversion, the C89 `os.date` options) is unchanged. Windows
already ran with `LUA_USE_C89` and these types (`LUA_USE_WINDOWS` kept `LUA_C89_NUMBERS` off).

- `luaconf.h`: `LUA_C89_NUMBERS` is defined as 0, with no condition.
- Guarded by the `static_assert` on the sizes in `engine/core/script/LuaBinding.cpp`, which fails
  the build of any target where they differ.
- Tests: the armeabi-v7a build (`ANDROID_ABIS=armeabi-v7a tools/build.sh android`) compiling
  that `static_assert`; `LuaBytecode.*` (`editor/tests/bundle/LuaBytecodeTest.cpp`).
