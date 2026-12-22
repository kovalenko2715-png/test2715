# Script debugging: Debug Draw, the events log and Lua breakpoints

Scripting follow-up. Builds on S09 (the logger and its categories), S23 (scripting: hot reload,
click-to-source), S28 (the hang watchdog), cancellable-prioritised-events (Lua `Event` and
`CancellableEvent`), spatial-queries (the physics query debug ring) and the debug overlay's Project
Settings > Debug. Paths are relative to the repository root. Nothing here is a game mechanic: every
feature serves any genre's scripts.

## 1. Goal

A script author today debugs with `print` and `eval_lua`: nothing shows a script's maths in the
world, nothing says which `Event` fired and who heard it, and nothing stops the game at a line. This
spec adds three tools that share one new Lua global, `Debug`:

1. **Debug Draw**: `Debug.drawLine`, `drawRay`, `drawWireBox`, `drawWireSphere`, `drawText` and
   `clear` (Unity's `Debug.DrawLine` and Gizmos vocabulary), drawn in Play and in development
   players, listed for agents with the Lua line that drew each shape.
2. **The `events` log category**: one line per Lua `Event`/`CancellableEvent` dispatch and per engine
   event a script registered for, read with `read_console`, filtered in the Console, optionally drawn
   in the views as sender-to-listener lines.
3. **Lua breakpoints and logpoints**: `Debug.breakPlay()` (Unity's `Debug.Break`), gutter breakpoints
   with a condition and a hit count that snapshot locals, upvalues and the traceback and pause Play
   after the frame, and logpoints. They need one Lua debug hook shared by every user of the hook.

Each costs one branch when off and allocates nothing until used.

## 2. Scope

**In scope**

- `engine/core/debug/DebugDraw`: a capped per-scene ring of shapes made on first use, drawn through
  two runtime `LineRenderer`s (depth tested, and always on top), its C++ API and the Lua `Debug.draw*`.
- A runtime-only depth test on `LineRendererComponent` (not serialized) for the on-top lines.
- A built-in stroke font for `drawText` (line segments; no font asset).
- Project Settings > Debug > Debug Draw (`debug.draw`: never / development / always) and > Log Events
  (`debug.log_events`); `game.json` carries both; ModuleUsage counts `Debug.draw*`.
- Game view **Gizmos** toggle with an **Event Lines** item; `configure_game_view {debug_draw,
  event_lines}`; read-only `list_debug_draws`.
- The `events` log category (default level Warn: a dispatch line is Info, failures are Warn or
  Error), its trace of `ScriptEvent` dispatches and of the `RegisterEvent`/`RegisterEngineEvent`
  closure of component events; the Console's **Events** toggle, click-to-select; event lines.
- `get_play_state` lists pending timers and delayed calls, and breakpoint hits.
- `engine/core/script/LuaHooks`: one Lua debug-hook multiplexer used by the hang watchdog, the
  `eval_lua` timeout, the `render_ui_frames` timeout, the coroutine scheduler, the project test
  runner and breakpoints. Two local Lua patches (PATCHES.md 2, 3).
- `engine/core/script/LuaBreakpoints`: breakpoints, logpoints, hits and their snapshots;
  `engine/core/debug/PlayBreak`: the end-of-frame pause request of `Debug.breakPlay()` and of a hit.
- Code Editor gutter breakpoints (per user, in `.jasperengine/user/workspace.yaml`); `edit_breakpoints`.

**Out of scope (decisions)**

- **Stepping and true suspension** (step over, step into, a paused Lua stack): a hit snapshots the
  frame and Play pauses after the frame ends. Suspending inside Lua would need the editor loop to
  re-enter; a DAP server is still out of scope.
- **Edit-mode drawing and `onDrawGizmos`**: Debug Draw records only while the game runs (Play,
  players); S106 D9 (editor gizmos come from data, no game Lua in edit mode) stays as written.
- **Inspector-authored persistent calls** (UnityEvent's serialized listeners): they do not exist
  today; the trace covers the events that do.
- **Engine events with only C++ subscribers** (`FunctionSubscribe` without a Lua listener) and the
  per-frame `Engine.on*` lifecycle callbacks (`onUpdate`, `onDraw`, ...): not traced (one line per
  frame per script is noise, and C++ subscribers have no Lua sender or arguments to show).
- **Breakpoints in exported players and in C++ scripts.** Players have no breakpoint API; C++ scripts
  use a native debugger.
- **Breakpoints that follow edits**: a breakpoint stays on its stored line number; a line that no
  longer has code is reported (`verified: false`) instead of moved.
- **A `trace_events` or `get_breakpoint_hits` tool**: `read_console` and `get_play_state` carry them.
- **Moving Physics.debugDraw onto the new ring**: it keeps its own lines.

**Reversal recorded.** S23 lists "a Lua debugger/DAP" as a non-goal (`docs/specs/S23-scripting.md`
line 53). The owner asked for breakpoints, logpoints and snapshots, which reverses that line for the
snapshot debugger described here (a DAP stays out). S23's Deviations names this spec.

## 3. Current state

Read from the code at the worktree's base commit (not run):

- **No debug drawing API.** No `Debug` global exists (`engine/core/script/binding/*`); the only
  runtime debug lines are physics': `PhysicsSystem::updateDebugLines`
  (`engine/core/subsystem/PhysicsSystemDebugDraw.cpp`) fills a `LineRenderer` on a system entity of
  the scene each frame from the bodies, and from `PhysicsQueryDebug`'s lazily created ring of 256
  query entries that live 1 unscaled second (`engine/core/physics/PhysicsQueryDebug.h`).
- **Line depth.** `LineRendererComponent` has `blendMode`, `depthWrite`, `stencil` but no depth test;
  `RenderSystem::resolveComponentRenderState` passes `MaterialDepthTest::AUTO` (only a library
  shader's manifest can change it) (`engine/core/subsystem/RenderSystem.cpp:4275`).
- **Debug overlay gate.** Project Settings > Debug > Overlay is `DebugSettings::Mode` (never /
  development / always, `editor/DebugSettings.h`), reflected in `editor/reflect/DebugReflect.cpp`,
  written to `game.json` (`editor/cook/GameConfig.cpp`, `engine/core/player/PlayerConfig.cpp`),
  applied by `GameRunner::applySettings` and `Project::applyDebugSettingsForPlay`.
- **Module detection.** `editor/players/ModuleUsage.cpp` adds `runtimeshaders` for any Lua name of
  a class that `editor/players/ShaderNeutralApi.cpp` does not list as neutral;
  `Physics.debugDraw*` are left out of Physics' neutral members on purpose
  (`editor/tests/players/ModuleUsageTest.cpp:521`).
- **Game view.** Toolbar toggles for Physics, Culling and Physics Queries
  (`editor/window/GameWindow.cpp:1141-1166`); `configure_game_view` sets `physics_debug*` and
  `culling_debug` (`editor/mcp/tools/ViewTools.cpp:2637`).
- **Logger.** Categories with a level each (`engine/core/log/LogCategory.h`, `Logger.cpp`); built-ins
  register at Info; `Logger::setDefaultLevel` sets every category, so a global `set_log_level info`
  would turn any opt-in category on. `read_console {categories}` and `set_log_level {category}` exist
  (`editor/mcp/tools/ConsoleTools.cpp`). The Console has a category filter menu
  (`editor/window/ConsoleWindow.h:80`).
- **Events.** `ScriptEvent::dispatch` (`engine/core/script/ScriptEvent.cpp`) calls the listeners; a
  failing listener logs `Log::error("Lua Event listener ... failed")` in the `engine` category; a
  listener of a released owner is dropped silently. `RegisterEvent` on an engine/component event wraps
  the method in one C closure (`LuaBinding.cpp`, `luaRegisterEventImpl`), which every delivery to a
  Lua listener goes through. Nothing records a dispatch.
- **Timers.** `get_play_state` reports `coroutines` and `timers` as counts only
  (`editor/mcp/tools/PlayTools.cpp:847`); `ScriptScheduler::timersOf(owner)` lists one owner's;
  `list_timers` (group diagnostics) lists the C++ `Scheduler`'s.
- **Lua hooks.** Five users call `lua_sethook` directly and each saves or overwrites the others:
  `LuaWatchdog.cpp` (from the watchdog thread, only when no other hook is set),
  `PlayTools.cpp` (`eval_lua`'s timeout, restored after), `UiFrameTools.cpp` (`render_ui_frames`),
  `TestRunner.cpp` (the project test runner's interrupt), `ScriptScheduler.cpp:1375` (clears the hook
  a new coroutine inherited from `eval_lua`). `editor/util/ProjectChecks.cpp` hooks its own isolated
  state (not the game's) and stays as is.
- **No debugger.** S23 line 53. Console Error Pause pauses Play after an error
  (`editor/window/ConsoleWindow.cpp:575`) through `Project::pause`. The Code Editor
  (`editor/window/CodeEditor.cpp`, `widget/CustomTextEditor`) draws line numbers and VCS diff marks
  in its gutter. Per-user editor state is `.jasperengine/user/workspace.yaml` (`editor/Workspace.cpp`).
- **Chunk names.** Scene scripts load as `@<path under the Lua root>`, required modules as
  `@lua/<module>` (`LuaBinding.cpp`, `lua_reload::chunkName`).

## 4. Reference

Public concepts only: Unity's Scripting API pages *Debug.DrawLine*, *Debug.DrawRay*, *Debug.Break*,
*Gizmos.DrawWireCube*, *Gizmos.DrawWireSphere*, *Handles.Label* (names and argument order), the Game
view's *Gizmos* button; Visual Studio and VS Code's *conditional breakpoints*, *hit counts* and
*logpoints* (`{expression}` interpolation); the debug overlay idea of a zero lifetime that lasts one
simulation tick so shapes stay visible while paused. The JasperEngine code built on is listed in
section 3.

## 5. Requirements

### Functional: Debug Draw

- **R1** `Debug.drawLine(from, to [, color] [, duration] [, depthTest])`,
  `Debug.drawRay(origin, direction, ...)` (the ray is `direction` long),
  `Debug.drawWireBox(center, size [, rotation] [, color] [, duration] [, depthTest])`,
  `Debug.drawWireSphere(center, radius, ...)`, `Debug.drawText(position, text, ...)` and
  `Debug.clear()`. `color` is a `Vector4` or `Vector3` (alpha 1), default white; `rotation` a
  `Quaternion`. Bad arguments raise an error naming the function and the argument.
- **R2** Duration: `0` (default) drawn in a fixed step (`onFixedUpdate`) lasts until the next fixed
  step starts; drawn anywhere else (`onUpdate`, a coroutine, `eval_lua`) it lasts until the next
  frame's game update starts. Both survive a pause, and a call made every frame or step never piles
  up copies, whatever the frame rate or time scale (0 included); `> 0` is unscaled seconds; `-1` lasts until the scene unloads or `Debug.clear()`.
  Any other negative value is an error.
- **R3** `depthTest` defaults to `true` for shapes and `false` for text; `false` draws on top of the
  scene.
- **R4** The shapes go to the scene of the calling script (its GameObject's scene), else the main
  scene. `Debug.clear()` empties every scene's shapes.
- **R5** Each scene's ring holds at most `DebugDraw::CAPACITY` (2,048) shapes, made by the scene's
  first shape; a full ring replaces its oldest shape and counts it in `overflow`. A ring with nothing
  live for 10 s is freed. The lines one frame emits are capped at 65,536 (`lineOverflow` counts the
  shapes cut).
- **R6** A shape keeps the Lua source and line of the call that drew it (the nearest Lua frame) and
  the calling script's GameObject; C++ callers pass their own source.
- **R7** Debug Draw is **active** only while the game runs: the editor's Play (development) and
  players whose `debug.draw` resolves on (R16). Not active (Edit mode, a release player with
  `development`, `never`), a `Debug.draw*` call returns after one branch, allocates nothing, records
  nothing. `Debug.drawEnabled` (read-only) says whether calls record now.
- **R8** The Game view's **Gizmos** toggle (default on) shows or hides the shapes; hidden, shapes are
  still recorded (agents still list them) and no line is emitted. The same flag is
  `DebugDraw::setVisible` and `configure_game_view {debug_draw}`.
- **R9** Text is drawn with a built-in stroke font (printable ASCII; other bytes as `?`; lowercase as
  small capitals), facing the scene's camera, about 2.5 % of the view's height tall, at most 63 bytes.
- **R10** C++: `DebugDraw::line/ray/wireBox/wireSphere/text(Scene* scene, ..., const Style&)`,
  `DebugDraw::clear()`, `DebugDraw::isActive()`, `DebugDraw::forEachShape(scene, visit)`; `scene == nullptr` is
  the main scene.

### Functional: events log

- **R11** A built-in log category `events` registers at level Warn and is **opt-in**:
  `Logger::setDefaultLevel` (a global level, `--log-level info`, `set_log_level` without a category)
  never changes it; only a level set for `events` itself does. `set_log_level {category: "events",
  level: "info"}` is all an agent needs to turn tracing on (no Project Setting, no Console button),
  and `"warn"` turns it off; `set_log_level {level: "debug"}` with no category leaves `events` at Warn.
- **R12** With `events` at Info (and the build a development one, R18), every `Event:invoke` and
  `CancellableEvent:invoke` with at least one listener logs one Info line in category `events`:
  game time; the sender (the invoking script instance as `Class` and its GameObject `Name (#id)`,
  else the call site `file:line`); the event's field name on the sender (found by value), else
  `Event`; each listener run (`Class:method (Name #id)` or `function file:line`); a shallow argument
  summary (numbers, booleans, nil, strings cut at 24 bytes, `Vector2/3/4` values, tables as `{n}`,
  script instances as `Class (#id)`, other userdata by type; never a metamethod call); for a
  `CancellableEvent` who cancelled it. One line per dispatch, at most 1 KB.
- **R13** Component and engine events a script registered for with `RegisterEvent` log one Info line
  per delivery to a Lua listener: `engine event <method> -> Class:method (Name #id)` and the arguments.
  The `Engine.on*` lifecycle callbacks of `RegisterEngineEvent` are not traced.
- **R14** Failures log whatever the `events` level, in `events` (in `lua` with an `[events]` prefix
  when `events` is set above their level or off): a listener that raises (Error, as
  today, now in `events`); a listener skipped because its script instance was released or its method
  is gone (Warn); an engine-event method that is not a function (Warn, once per subscription, as today).
- **R15** Event lines: with tracing on and **Event Lines** on (the Gizmos menu, `configure_game_view
  {event_lines}`), each dispatch whose sender and listener are GameObjects of one scene draws a 1 s
  Debug Draw line from sender to listener (green ran, yellow cancelled, red failed) and the event name
  at the sender, through R1's ring (so only while Debug Draw is active).
- **R16** Project Settings > Debug > **Debug Draw** (`debug.draw`, Development Builds by default)
  and > **Log Events** (`debug.log_events`, off): the editor applies them at Play start and when
  changed during Play (Log Events sets `events` to Info, or back to Warn); a player applies them at
  start from `game.json`.
- **R17** `get_play_state` lists `pending_timers`: the script timers and delayed calls
  (`self:invoke`, `ScriptBase::invoke`, `Timer.after/every` on the game scheduler), nearest first, at
  most 50, each `{id, kind, callback, remaining, interval?, unscaled?, game_object?}`, and
  `pending_timers_total`.
- **R18** Release players: the trace and the event lines are off whatever `debug.log_events` or
  `--log-level` say (`Engine::isDevelopmentBuild()` false): one branch per dispatch.

### Functional: breakpoints and the shared hook

- **R19** `LuaHooks`: every user of the game's Lua debug hook registers a client (watchdog, eval
  timeout, UI frame timeout, test runner, breakpoints) with a mask and a count; one dispatch hook is
  installed with the union of the masks and the smallest count, and calls each client at its own
  rate. Arming or disarming one client never removes another's. The watchdog arms from its own thread
  (asynchronous, as `lua_sethook` allows); its request is never lost to a concurrent main-thread
  re-arm. No client armed: no hook.
- **R20** Every Lua thread runs under the main thread's hook: a coroutine takes the current hook when
  it is resumed (PATCHES.md 2), so a breakpoint set during Play hits inside long-lived coroutines, and
  a scoped client (eval timeout) does not outlive its scope in a coroutine (#513 keeps passing).
- **R21** `Debug.breakPlay()` requests a pause of the editor's Play at the end of the current frame
  and logs an Info line `Debug.breakPlay() at <file>:<line>` (click-to-source). It does nothing in
  players and outside Play.
- **R22** A breakpoint is `{file, line, condition?, log_message?, hit_count?, enabled}`. Only while
  Play runs and with at least one enabled breakpoint is the hook armed, with the call and return masks;
  a function gets line events only when its chunk is a breakpoint's file (the file is tested first, at
  the call), and at each line event the line is tested in a bitset before anything else.
- **R23** On a match: the hit counter increments; a `condition` (a Lua expression) is evaluated with
  the frame's locals, upvalues and globals in scope, and a false or nil result skips the hit; with a
  `hit_count` N the hit only acts from the Nth counted hit on. A condition or log expression runs
  under a budget of 1,000,000 instructions; one that raises, does not compile or runs past it turns
  its breakpoint off with a Warn naming why (`edit_breakpoints` lists `turned_off`). Side effects of
  an expression are not blocked.
- **R24** A **logpoint** (`log_message` set) logs its message with each `{expression}` evaluated as
  in R23 (Info, category `lua`, the source file:line attached) and does not pause.
- **R25** A **breakpoint** hit records a snapshot: file, line, function name, hit number, game time,
  frame, the locals (at most 32), the upvalues (at most 32), the fields of `self` when a local is a
  script instance (at most 16), each value summarised as in R12 (tables one level, 8 entries), and
  the traceback (at most 2 KB); it logs a Warn line in category `lua` naming the file:line with the
  snapshot, and requests Play's pause at the end of the frame (R21). Hits are kept in a ring of 64.
- **R26** A breakpoint on a line without code is refused with an error naming the nearest line that
  has code ("line 7 has no code; the nearest line with code is 9"), computed from every function of
  the chunk (PATCHES.md 3). A line past the end names the last line with code.
- **R27** Breakpoints are stored per user in `.jasperengine/user/workspace.yaml` (`breakpoints:`),
  never in the project; they load with the project and apply to every Play. Each keeps its line's
  text: when the file changes (Code Editor edits, a save outside, Play start) it follows that text to
  the nearest line holding it, and is shown unverified when no line does.

### Platform & backends

- **R28** Debug Draw uses hairline `LineRenderer` segments and pipeline depth state only: GL 4.1,
  GLES3/WebGL2, Metal, D3D11, Vulkan; Windows, Linux, macOS, Android, iOS, HTML5. No compute, SSBO or
  new shader.
- **R29** ModuleUsage treats `Debug.draw*` (`drawLine`, `drawRay`, `drawWireBox`, `drawWireSphere`,
  `drawText`) like `Physics.debugDraw`: they need `runtimeshaders` when Debug Draw is on in that build
  (`debug.draw` always, or development and a development build); `Debug.clear`, `breakPlay` and
  `drawEnabled` are neutral. A player built without `runtimeshaders` keeps the calls (no error) and
  draws nothing.
- **R30** The hook multiplexer, the event trace and breakpoints are CPU-only and in every build; in
  players nothing arms breakpoints.

### Performance

- **R31** Off (not active, or tracing off, or no breakpoint): a `Debug.draw*` call, an `Event:invoke`
  and a Lua line cost at most one branch more than before and allocate nothing (`LuaAllocation`-style
  counting test).
- **R32** Recording a shape allocates nothing after the ring exists. Filling 2,048 live shapes
  (spheres, boxes and lines mixed) into the line buffers takes under 2 ms on the build server
  (`DebugDrawBench`, enforced with `perfSlack()`); the ring is at most 320 KB per scene (2,048 shapes
  of 152 bytes, a `static_assert`; mobile and web budget: 2,048 shapes, 65,536 lines).
- **R33** With one breakpoint set in another file, a Lua loop of 10^6 lines runs at most 4x slower
  than with none (`LuaBreakpointsBench`, enforced without slack: the cost is per call and return,
  not per line); with none, or outside Play, no hook is installed.

### Editor UX (human)

- **R34** Game view toolbar: **Gizmos** toggle (debug draw shown) and a drop-down arrow with
  **Debug Draw** and **Event Lines** check items; saved with the Game view settings.
- **R35** Project Settings > Debug: **Debug Draw** (Never / Development Builds / Always) in a
  "Scripts" group, **Log Events** under "Log"; undoable like every row.
- **R36** Console: an **Events** toolbar toggle shows only the `events` lines and, while on, turns
  the category on (Info); clicking an `events` line selects the first GameObject it names in the
  running scene that has it (the line's id and, when it gives one, the GameObject's name: ids repeat
  across additive scenes; the played scene first).
- **R37** Code Editor: clicking the gutter left of the line numbers of a `.lua` file toggles a
  breakpoint (a red dot; a hollow dot when disabled; a diamond for a logpoint; grey when unverified);
  right-click on a dot opens its settings: **Enabled**, **Condition**, **Log Message**, **Hit Count**,
  **Apply** and **Remove**, per open file. Refused lines show the R26 message in the editor's status. The gutter edits are per-user
  state with no undo, as Unity's and Visual Studio's breakpoints are.
- **R38** A hit's Console line carries the snapshot in its detail pane and opens the file at the line
  on click (S23 click-to-source).

### Agent UX (MCP, Lua, CLI)

- **R39** `configure_game_view` takes `debug_draw` and `event_lines` (booleans) and reports them
  with `debug_draw_shapes` (live shapes of the playing scenes).
- **R40** `list_debug_draws {scene?, max_items?}` (group `scripting`, read-only): the live shapes of
  a running scene, newest first (default 100, at most 500): `{kind, points, color, depth_test,
  remaining (seconds, or "step", "frame" or "scene"), text?, source: {file, line}, game_object?}`, with
  `total`, `overflow`, `active`, `visible`. Empty with Debug Draw off, its `next` says to set
  `debug.draw` or start Play; empty with it on, `next` says no script drew this frame.
- **R41** `edit_breakpoints {action: set|clear|list, file?, line?, condition?, log_message?,
  hit_count?, enabled?}` (group `scripting`): set adds or updates one; clear removes one (file, line),
  a file's (file) or all (none); every action returns the list `{id, file, line, condition?,
  log_message?, hit_count?, enabled, verified, hits}`. A line without code fails with R26's message;
  a file that is not a project `.lua` names the file to use. Works with Play running or stopped.
- **R42** `get_play_state` adds `breakpoint_hits` (the 10 newest, oldest first, each with id, kind
  `break|log|break_play`, file, line, function, hit, game_time, frame, locals, upvalues, self,
  traceback, message) and `breakpoint_hits_total`, and its `next` says Play is paused at a hit with
  `play {action: "resume"}` to go on.
- **R43** `read_console {categories: ["events"]}` reads the trace; `set_log_level` lists `events`
  among the categories; no new tool for events.
- **R44** Lua: the `Debug` class with R1's functions, `Debug.breakPlay()`, `Debug.drawEnabled`;
  stubs, `docs/mcp/guide/lua-api.md` and the Lua API data list them.

### Data & compatibility

- **R45** New optional fields with defaults, no version bump: `debug.draw` (YAML `draw`, omitted at
  the default), `debug.logEvents`; `game.json` `debug.draw`, `debug.logEvents` (absent: development,
  false); workspace `breakpoints` (absent: none); Game view settings `debug_draw` (absent: true),
  `event_lines` (absent: false). Old projects load unchanged and re-save byte-identical.

## 6. Design constraints & decisions

- **D1 One `Debug` class.** Bound as a LuaBridge class `Debug` with static raw `lua_CFunction`s (the
  argument parsing is type-sniffing: an optional `Quaternion` before the colour); signatures in
  `tools/lua_api/parser.py` OVERRIDES. Distinct from Lua's `debug` library (lower case), which
  ModuleUsage treats as a dynamic access.

  ```lua
  Debug.drawLine(a, b, Vector4(1, 0, 0, 1), 2.0)   -- red, 2 unscaled seconds
  Debug.drawWireSphere(self.target, 0.5)            -- white, one fixed step
  Debug.drawText(pos, "hp " .. hp, nil, -1)         -- until the scene unloads
  if Debug.drawEnabled then ... end
  Debug.breakPlay()
  ```

- **D2 Ring per scene, on the Scene.** `Scene` owns `std::unique_ptr<DebugDrawBuffer>`, made by the
  first shape and freed with the scene. `Engine::runFrame` calls `DebugDraw::beginFixedStep()` in the
  fixed loop and `DebugDraw::prepare(scene)` for each scene before it draws (pruning expired shapes,
  then refilling the two system `LineRenderer`s "Debug Draw" and "Debug Draw (On Top)"; cleared and
  hidden when there is nothing). A step-lived shape stores the fixed-step counter it was made in and
  expires once a later step starts. Timed shapes use `Engine::getUnscaledTime()` (it stops while the
  editor's Play is paused, so they stay visible too).
- **D3 On-top lines** use a runtime-only `LineRendererComponent::depthTest`
  (`MaterialDepthTest`, `AUTO` by default; not reflected or serialized) applied by
  `resolveComponentRenderState` for lines; `ALWAYS` with depth writes off. No new shader.
- **D4 Activation.** `DebugDraw::setActive` is set by `Project` at Play start and stop (with the
  resolved `debug.draw`, development) and by `GameRunner::applySettings` in players. The editor's
  Edit mode never sets it, so S106 D9 holds.
- **D5 Source capture.** `lua_getstack(L, 1)` + `lua_getinfo("Sl")` of the calling Lua frame, interned
  into a per-process table of source strings (an id per chunk name), so a shape stores a 16-bit
  source id and a line.
- **D6 Events trace** lives in `engine/core/debug/EventTrace.{h,cpp}`: `EventTrace::enabled()`
  (`Logger::shouldLog(Info, logCategoryEvents())` and the development flag) is the one branch;
  formatting uses a fixed 1 KB buffer per line. The sender's field name is found by a raw walk of
  the sender instance's own fields (only with tracing on). `LuaValueSummary` formats values without
  calling metamethods (Lua is built as C: an error there would longjmp over C++ frames).
- **D7 Opt-in categories.** `Logger::registerCategory(name, level, optIn = true)`; opt-in
  categories keep their level under `setDefaultLevel` and `applyLevelSpec`'s default item
  (`Logger::isOptIn`).
- **D8 Hook multiplexer.**

  ```cpp
  namespace jasperengine::LuaHooks {
      enum class Client : uint8_t { Watchdog, EvalTimeout, UiFrameTimeout, TestRunner, Breakpoints, Count };
      using Callback = void (*)(lua_State* L, lua_Debug* ar);
      void arm(Client client, int mask, int count, Callback callback);   // main thread
      void disarm(Client client);                                         // main thread, also from a callback
      bool armed(Client client);
      void armAsync(Client client, Callback callback);                    // the watchdog thread: count 1, once
      void sync(lua_State* thread);   // the main thread's hook into a thread run with lua_pcall
      void stateCreated();            // LuaBinding: the armed clients go on a new state
      void stateClosing();
  }
  ```

  The installed hook is `dispatch`; count events credit each count client `basecount` instructions
  and call it when its own count is reached; line, call and return events go to the clients with that
  mask. The state is the game state `LuaBinding::getLuaState()` (and its threads); an armed
  client survives a Lua state reset only if re-armed (`LuaBinding` disarms all at close). The
  scheduler stops clearing new coroutines' hooks: PATCHES.md 2 makes `lua_resume` copy the main
  thread's hook into the resumed thread when they differ.
- **D9 Breakpoint matching.** The editor turns a project path into the chunk names it can load as
  (`@<path under the Lua root>`, `@<project-relative path>`); the engine compares the hook's
  `ar->source` with them only after the line bitset matched, and caches the last matching source
  pointer per breakpoint.
- **D10 Valid lines.** PATCHES.md 3 adds `lua_getalllines(L)` (the active lines of the function on top
  and of every function nested in it, as a table `{[line] = true}`); the editor loads the file
  (no run) in a scratch state to verify a breakpoint and find the nearest code line.
- **D11 Snapshot and evaluation in the hook.** Conditions and log expressions compile once per
  breakpoint (`return (<expr>)`), run with `pcall` in an environment table filled from the frame's
  locals and upvalues (its `__index` is `_G`), with the hook's other clients not re-entered (Lua
  disables hooks inside a hook). A breakpoint hit inside `eval_lua` or a test runner call records the
  snapshot but does not pause (no Play).
- **D12 PlayBreak.** `PlayBreak::request(file, line, reason)` sets a flag when enabled (the editor
  enables it while Play runs); the editor's frame takes it after the engine frame and calls
  `Project::pause` on the playing scenes, as Console Error Pause does.
- **D13 Storage.** `Project` holds `std::vector<editor::Breakpoint>`; `Workspace` encodes them;
  `Project::applyBreakpoints()` pushes them to `LuaBreakpoints` at Play start and on every change.
- **D14 MCP module.** `editor/mcp/tools/ScriptDebugTools.cpp` registers `list_debug_draws` and
  `edit_breakpoints` in a "Script debugging" module of group `scripting`.

## 7. Acceptance criteria

- **AC1** (R1-R4, R7) `DebugDrawTest.*` (`engine/tests/core/debug/DebugDrawTest.cpp`): inactive calls
  record nothing and leave the scene without a ring; active, a 0-duration shape lives until the next
  fixed step starts, a 0.5 s shape until 0.5 unscaled seconds pass, a -1 shape until `clear`; Lua
  argument errors name the argument (`DebugDrawTest.LuaArgumentErrorsNameTheArgument`,
  `DebugDrawTest.LuaShapesKeepTheirSourceLineAndScene`).
- **AC2** (R5, R6) ring overflow replaces the oldest and counts it; the shape's source is the Lua
  file and line of the call; the ring is freed after 10 s idle.
- **AC3** (R31, R32) `DebugDrawTest.InactiveCallsAllocateNothing`,
  `DebugDrawTest.RecordingAllocatesNothingOnceTheRingExists` and `EventTraceTest.OffDispatchAllocatesNothing`
  count allocations (`AllocationCounter.h`, Linux); `DebugDrawBench.*` prints and enforces 2 ms.
- **AC4** (R3, R8, R9, R28) `DebugDrawGpu.*` (`engine/tests/core/render/DebugDrawGpuTest.cpp`): a red
  depth-tested line behind a quad is hidden, a green on-top one is drawn; a wire sphere and a text
  label draw pixels where projected; a golden `debug_draw.png` (glcore, matched on Vulkan).
- **AC5** (R8, R34, R39, R40) MCP `test_script.py::test_debug_draw` (and `::test_groups`: hidden until
  `tool_groups` enables scripting): play a script that draws;
  `list_debug_draws` returns the shapes with `source.file` and `line`; `configure_game_view
  {debug_draw: false}` hides them (the Game view screenshot loses the line's colour) and they are
  still listed; the empty-list `next` says to enable Debug Draw when `debug.draw` is never.
- **AC6** (R16, R35, R45) `DebugReflect.DebugDrawAndLogEventsRoundTrip`: the new rows round-trip,
  defaults write nothing, each row is one undo step; `GameConfig.CarriesDebugDrawAndLogEvents`:
  `game.json` carries `draw` and `logEvents` away from their defaults only.
- **AC7** (R29) `ModuleUsage.DebugDrawNeedsRuntimeShaders`: `Debug.drawLine` needs runtimeshaders when
  debug draw is in builds, not otherwise; `Debug.breakPlay()` never.
- **AC8** (R11, R12, R14) `EventTraceTest.*` (`engine/tests/core/debug/EventTraceTest.cpp`): with `events`
  at Info, one invoke logs one line naming sender, field, listeners, arguments and the canceller;
  a global `setDefaultLevel(Info)` does not turn it on; a failing listener logs an `events` Error with
  the category at Warn; a released owner logs a Warn.
- **AC9** (R13) the RegisterEvent closure logs an `engine event` line for a component event and none
  for `Engine.onUpdate` (`EventTraceTest.EngineEventsOfScripts`).
- **AC10** (R11, R15, R43) MCP `test_script.py::test_events`: `set_log_level` events info alone,
  play, `read_console {categories: ["events"]}` returns the dispatch line from one GameObject to
  another; `configure_game_view {event_lines: true}` makes `list_debug_draws` list a green line from
  the sender's position to the listener's; a global level leaves `events` at Warn. (R36)
  `ConsoleWindow.EventLinesSelectTheGameObjectTheyName`: a line's GameObjects, and the name picking
  between additive scenes sharing an id.
- **AC11** (R17) MCP `test_script.py::test_events`: `self:invoke` and `Timer.after`
  appear in `get_play_state.pending_timers` with their callbacks.
- **AC12** (R18) `EventTraceTest.ReleaseBuildNeverTraces`: development flag off, category at Info: no line.
- **AC13** (R19, R20) `LuaHooksTest.*` (`engine/tests/core/script/LuaHooksTest.cpp`): two count clients at
  10,000 and 1 both fire at their rates; disarming one keeps the other; an async arm during a main-
  thread re-arm is not lost; a coroutine created before a client was armed hits it when resumed; the
  eval timeout's hook does not run in a coroutine after its scope (#513). The existing
  `CoroutineTest.OnlyTheFirstSegmentRunsUnderTheCallersHook`, `TestRunnerCore.*` and `test_play.py`'s
  eval timeout keep passing.
- **AC14** (R22-R26) `LuaBreakpointsTest.*` (`engine/tests/core/script/LuaBreakpointsTest.cpp`): a hit
  records locals, upvalues, self fields and traceback; a false condition skips; hit count 3 acts on
  the third; a logpoint logs `{x}` evaluated; a breakpoint in a coroutine resumed later hits; the
  nearest-code-line message; `Debug.breakPlay()` requests a pause with its file:line.
- **AC15** (R21, R25, R41, R42) MCP `test_script.py::test_breakpoints`: `edit_breakpoints`
  set on a line without code fails naming the nearest line; set a valid one, play: Play pauses after
  the frame, `get_play_state.breakpoint_hits[-1]` has the locals and `next` names resume; a logpoint
  logs without pausing, and a Pause of the user's after it names no breakpoint (`paused_by` absent);
  `list` reports hits; clear all.
- **AC16** (R26, R27, R37) `ScriptBreakpoints.*` (`editor/tests/util/ScriptBreakpointsTest.cpp`): set on
  a line with code, refused on one without naming the nearest, toggled, unverified when the file
  changed, chunk names under the Lua root, read back from `workspace.yaml`, following its line's text
  (`ScriptBreakpoints.BreakpointsFollowTheirLineWhenTheFileChanges`), the gutter popup's settings
  (`ScriptBreakpoints.GutterPopupDraftAppliesItsSettings`);
  `CustomTextEditor.BreakpointGutterClicksCallBackWithTheLine`: a gutter click calls back with its
  line (left toggles, right opens the settings) and leaves the caret.
- **AC17** (R33) `LuaBreakpointsBench` enforces the slowdown ratio; with no breakpoint, or not in
  Play, no hook is set (`LuaBreakpointsTest.NoBreakpointNoHook`, `.NotActiveNoHookAndNoHit`); a
  condition that loops or raises turns its breakpoint off
  (`LuaBreakpointsTest.AConditionThatLoopsOrFailsTurnsTheBreakpointOff`); a script's own
  `debug.sethook` on a coroutine survives its resume (`LuaHooksTest.AScriptsOwnCoroutineHookSurvivesAResume`).
- **AC18** (R40-R44) `test_tool_conventions.py`, `test_tool_budget.py`, `test_docs.py` (TOOLS.md
  regenerated), the eval case in `tools/mcp/eval/cases.py`, `tools/lua_api/tests/test_lua_api.py`.

## 8. Dependencies & conflicts

- Depends on landed S09, S23, S28, cancellable-prioritised-events, spatial-queries, debug overlay.
- No other spec of this batch depends on the Debug Draw ring or the hook multiplexer.
- Merge hotspots: `editor/mcp/tools/PlayTools.cpp` (get_play_state, eval_lua),
  `editor/mcp/tools/ViewTools.cpp`, `editor/window/GameWindow.cpp`, `editor/window/ConsoleWindow.cpp`,
  `editor/DebugSettings.*`, `editor/reflect/DebugReflect.cpp`, `engine/core/Engine.cpp` (runFrame),
  `engine/core/Scene.h`, `engine/core/script/LuaBinding.cpp`, `engine/core/log/Logger.cpp`,
  `engine/libs/lua` (PATCHES.md), `tools/lua_api/parser.py`, `docs/mcp/TOOLS.md`,
  `tools/mcp/budget.json`, `docs/specs/README.md` (index row after S31).

## 9. Risks & defaults

- **Stale snapshots.** A snapshot is the state at the line; the frame runs on before Play pauses.
  *Default:* the hit's log line says so; no suspension (scope).
- **Hook cost.** A line hook slows every Lua line while a breakpoint exists. *Default:* the bitset
  test first, the hook only with an enabled breakpoint, R33's bound.
- **Event trace volume.** A busy game logs many lines. *Default:* off; the logger's rate limit and
  ring apply; the Console's Events toggle is the way to look.
- **Text quality.** A stroke font is plain. *Default:* readable at the chosen size, on every backend,
  with no asset; a nicer label is a later change.
- **Gizmos in the Scene view.** The lines belong to the scene, so the toggle hides them in both views,
  and text faces and is sized for the game camera in the Scene view too. *Default:* one toggle
  (recorded here and in the guide; Unity has one per view).
- **Watchdog in a coroutine.** The watchdog arms the main thread; a stall inside a coroutine is
  reached only at the coroutine's next resume (as before). *Default:* unchanged.

## Deviations

Recorded after the implementation and its review; the requirements above say what is true now.

- **R2, step and frame lifetimes.** The first design kept every duration-0 shape until the next fixed
  step. A shape drawn in `onUpdate` then piled up whenever frames outran steps (and without limit at
  time scale 0), so a duration-0 shape drawn outside a fixed step now lasts one frame
  (`DebugShapeLifetime::Frame`, `DebugDraw::beginFrame` with the scheduler's frame start), and
  `list_debug_draws` reports `remaining: "frame"` for it.
- **R11, wording.** It now says outright that `set_log_level` naming `events` turns tracing on by
  itself and a global level never does (the behaviour was already so).
- **R14, failures.** A raising listener logs an Error, as it did before this spec (the owner's
  "failures log as warnings" covers the skipped listeners); with `events` set above a failure's level
  or off, the failure goes to `lua` with an `[events]` prefix instead of being dropped.
- **R22, R33, the line hook.** Armed only in Play (D13 below), and per function: the dispatcher-free
  direct mode installs the breakpoints' hook itself when it is the only client, call and return
  events give each Lua function a line mask only when its chunk is a breakpoint's file, and the
  source match compares the content after the pointer (a freed chunk's address can be reused).
  `LuaBreakpointsBench` enforces 4x without slack instead of printing it.
- **R23, conditions.** An erroring condition no longer counts as true: it, a log expression past
  the budget, or one that does not compile turns the breakpoint off (it would otherwise stop the game
  at every pass or hang it in the hook). Expressions run on a thread of their own with a count hook
  (Lua turns hooks off inside a hook), 1,000,000 instructions at most.
- **R25, snapshot strings.** Values are cut at 64 bytes, not R12's 24: a snapshot is read once, a
  trace line every dispatch.
- **R27, following edits.** Breakpoints keep their line's text (`text:` in the workspace, optional)
  and follow it; the spec first left them on their line number.
- **R40, fields.** `points` is given for lines and rays; boxes give `center`, `size` and `rotation`,
  spheres `center` and `radius`, text `position`.
- **D6.** The trace line is built with `std::string` and cut at 1 KB, not formatted into a fixed
  buffer: it runs only with tracing on, and the off path allocates nothing (AC3).
- **D8.** `stateClosing` removes the hook from the closing state but keeps the clients armed, and
  `stateCreated` puts them on the new state: a client armed for the editor's session (the watchdog)
  survives a Lua state reset without its owner re-arming. PATCHES.md 2 copies the main thread's hook
  into a resumed coroutine only when both hooks are the engine's (`lua_setownedhook`), so a script's
  own `debug.sethook(co, ...)` is kept.
  The watchdog's `armAsync` is the one `lua_sethook` made from another thread; every `lua_sethook`
  of the main thread's `lua_State` (and every read of its hook settings) in `LuaHooks` holds one
  mutex, never held while Lua runs, so the two threads never write those fields together (TSan,
  `LuaHooksTest.AnAsyncArmDuringReArmsIsNeverLost`); a coroutine compares its hook with the settings
  `installHooks` recorded, not with the main thread's fields.
- **R11, the logging preferences.** Applying the editor's logging preferences (at every start and
  settings reload) put every category back to Info, `events` included, so every editor traced. They
  now leave an opt-in category as it is unless the preferences name it: the trace is off by
  default, and a level set at run time (`set_log_level`, the Console's Events button) survives a
  reload.
- **D11.** Conditions and log expressions compile once per breakpoint and Lua state (registry refs),
  with one environment table reused per hit, as written; the first implementation recompiled them.
- **D13.** `ScriptBreakpoints` (not a vector on `Project`) holds the list and applies it on every
  change, but the engine watches lines only while Play runs (`LuaBreakpoints::setActive`, set at Play
  start and stop): no cost and no hits in Edit mode.
- **D14, a new list tool.** `get_play_state` sits in the core group, which is at its byte budget
  (98,997 of 99,000), so it cannot take `scene` and `max_items` parameters; `configure_game_view`
  is the Game view's settings tool (it reports only the shape count). `list_debug_draws` lives in
  the opt-in `scripting` group, so it costs nothing to agents that do not enable it.
- **AC5, AC10, AC11, AC15, the MCP file.** The checks live in `tools/mcp/tests/test_script.py`
  rather than a new file (every file costs shard time); its screenshots go to the scratch directory,
  or to `JASPER_MCP_SCRIPT_DEBUG_SHOTS` when set.
