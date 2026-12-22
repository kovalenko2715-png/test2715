# What a scene script's onUpdate costs

Issue #104, stage 2. 10,000 coins, each with its own Lua `onUpdate`, cost about 30 ms a frame on the RTX
machine: 3 us a call, where a bare Lua method call is about a twentieth of that. This records where the
3 us goes and what of it the engine removes.

## 1. Measured

`LuaBindingBench.SceneScriptUpdateCosts` makes 10,000 scene scripts as a scene does (ScriptComponent entries,
`initializeLuaScripts`, the starts flushed) and times one `Engine.onUpdate` dispatch. The handler goes from
empty to the issue's coin, call by call. `LuaBindingBench.DISABLED_SceneScriptDispatchForAMinute` dispatches
the coin for a minute for a sampling profiler.

On a quiet build server, one run, ns per handler (the forward and backward orders agree within about 15%):

| handler | ns |
|---|---:|
| a bare Lua method call (reference) | 111 |
| empty `onUpdate` (the engine's dispatch and guard) | ~1060 |
| + `Time.time` | +500 |
| + `self.go:setRotation(0, t * 90, 0)` | +440 |
| + `self.go.position = Vector3(...)` | +1420 |
| the coin | ~3600 |

`perf record` with DWARF call stacks over the coin's dispatch, inclusive share of a handler:

| part | share |
|---|---:|
| the Lua body (`luaV_execute`) | 62% |
| the subscription's closure outside the body: the guard (`self.scene`, `self.entity`, `__scriptRef`, `isScriptActive`), the method looked up by name (S95 REQ-7), its protected call | 25% |
| `FunctionSubscribe` and the outer protected call (`LuaFunctionBase::call`) | about 5% |
| in the body: member overload dispatch (`setRotation`, the `position` setter) | 19% |
| in the body: `Vector3(x, y, z)`, its userdata allocation | 11% |
| in the body: `Time.time` (a static property's `__index`) | 7% |
| LuaBridge's type check of `self` and userdata arguments (`Userdata::getClass`) | 12% |
| `isScriptActive` | 3% |
| the garbage collector's steps | 3.5% |

## 2. Requirements

- R1 LuaBridge confirms an object of exactly the class asked for (or its const table, where a const object is
  allowed) from its metatable's own key, without the registry lookup (`engine/libs/luabridge3/PATCHES.md`,
  change 10). Anything else takes the unchanged walk, with its results and messages.
- R2 `JASPER_LUA_CLASS_IDENTITY=0` turns R1 off (benchmarks).
- R3 No change to script semantics or error messages:
  - the handler is still looked up by name at each call (S95 REQ-7);
  - a failing script still logs its own error and the others still run;
  - `Time.deltaTime` still follows a Hit Stop exemption per object and the fixed step.

## 3. Acceptance criteria

- AC1 (R1) `LuaBridgePatches.ClassIdentityConfirmsOnlyTheExactClass`. An exact-class object, a derived one, a
  const one where allowed are accepted. A const one where not allowed, an unrelated object and a class table
  are refused.
- AC2 (R1) In the profile of the coin, `Userdata::getClass` falls from 12% to 7% of a handler.

## Deviations

- Not done, because each would change what a script sees:
  - **A cached handler per instance.** S95 REQ-7 looks it up by name at each call, so `self.onUpdate = f` takes
    effect at the next call.
  - **`Time` fields as plain values cached per frame.** `Time.deltaTime` differs per object inside a Hit Stop
    exempt GameObject and inside the fixed step. `Time.time` differs inside the fixed step.
  - **One protected call per batch of same-script instances.** The outer protected call is about 2% of a
    handler, and batching changes how an error leaves a handler (the guard's scopes are restored by the
    inner call).
- What remains is the scripts' own calls through LuaBridge: overload dispatch, argument conversion, the
  `Vector3` userdata each `Vector3(...)` makes, and the GameObject refusal check (#417) on each member call.
  An engine-side change there is LuaBridge's call path for every bound function, not a case for one script.
