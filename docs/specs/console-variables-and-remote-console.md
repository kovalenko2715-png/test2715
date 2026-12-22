# Console Variables and the Remote Console: typed runtime tunables on the dev console, and console lines into a running development build

Builds on `dev-console-for-agents.md` (the registry, typed arguments, results, the gate) and
`build-and-run-on-device.md` (Run Devices, `run_build device`, the Console's device strip, the web
server). Paths are relative to the repository root. Every path of section 3 was read for this spec.

## 1. Goal

Designers tune feel (a jump height, a camera lag, a spawn rate) by editing a script and playing again,
and on a phone they cannot tune at all. Agents can run console commands only in the editor's Play.
This spec adds **Console Variables**: typed, runtime-only values on the existing console registry,
declared from Lua or C++ with a default, a range or choices, a description, a cheat flag and a
change callback, read and set by typing their name, found by `find`, listed by `differences`, put back
by `reset`, flipped by `toggle`, and shown in a **Variables** tab of the debug overlay. It also adds
the **Remote Console**: the same console lines reach a development build running on this computer,
an Android device or emulator, an iOS Simulator or a browser, from the Console window and from
`eval_lua {command, device}`, and come back as the console's structured result.

## 2. Scope

**In scope**
- Variables on the console registry (`engine/core/debug/ConsoleCommands.{h,cpp}`): types `string`,
  `int`, `float`, `bool`, `enum`, `vector3`; default; `min`/`max` (clamped on set, and said); `choices`;
  description; `cheat`; owner; `onChanged`. Registered from C++ (`console::addVariable`) and Lua
  (`DebugOverlay.addVariable`).
- Built-in commands `find`, `differences`, `reset`, `toggle`; `help` lists variables.
- Cheat variables revert to their defaults when Console Commands turns off and when the session ends
  (Play stop).
- The debug overlay's **Variables** tab, grouped by dotted prefix, with Reset and Reset All.
- `eval_lua {command}`: a clamped set returns `next` naming `help <name>`.
- The Remote Console: a loopback-only, per-run-token channel in development players (desktop, Android
  through `adb forward`, iOS Simulator), and a `console` kind on the web dev server's command queue.
- `eval_lua` gains `device` (the active `run_build` run); `run_build device: "host"` runs this
  computer's player through the same device runner, so `keep_running` covers it.
- The Console window's device strip gains a command field with the overlay's completion and history.
- Lua stubs, docs, the MCP guide, `docs/features.md`, tests, an eval case.

**Out of scope (decisions)**
- **Persisted variables.** No saved flag, no user-config store: values live for the process (the
  owner's decision; `dev-console-for-agents.md` ruled persistence out and that stays). A game that
  wants a stored value saves it itself.
- An editor window or Game view popover for variables: the overlay's tab is the human UI, in the Game
  view during Play and on the device (as `dev-console-for-agents.md` R24 kept commands in the overlay).
- Undo of variable values: they are runtime state that reverts (cheats) or ends with the process,
  as Inspector edits during Play; **Reset** is the way back.
- Physical iOS devices: not a Run Device kind (`build-and-run-on-device.md` §2), so not here.
- Remote access from another machine: every channel binds or connects to loopback only.
- A remote Lua prompt beyond the console's existing `lua` command (which keeps its own setting).
- Engine-defined variables (render scale, shadows...): games and later specs register them.

**Reversed decisions (owner-approved by asking for this feature)**
- `dev-console-for-agents.md` §2 ruled out "console variables (CVars)" and, with them, a variable
  registry, and §2 ruled out a remote console into a running device. Both come in here; persistence
  stays out. Recorded in that spec's Deviations.
- `build-and-run-on-device.md` §2 ruled out "a remote Lua console or command channel". The command
  channel comes in here (no remote Lua beyond `lua`). Recorded in that spec's Deviations.

## 3. Current state

- **Registry.** `engine/core/debug/ConsoleCommands.h` has `ArgType`, `ArgSpec`, `Status`, `Source
  {Game, Overlay, Agent, LaunchOption}`, `Call`, `CommandSpec`, `Result`, `Completion`; `add`,
  `remove`, `removeByTag`, `removeOwned`, `find`, `list`, `describe`, `execute(line, source)`,
  `complete`, `setCommandsEnabled`, `cheatsUsed`, `endSession`. Built-ins `help`, `clear`, `stats`,
  `timescale`, `scene`, `lua` (`ConsoleCommands.cpp` `addBuiltIns`). `help <prefix>*` filters names
  only (`runHelp`). There is no variable of any kind, no `find`, `differences`, `reset` or `toggle`.
- **Cheats.** A cheat command ending `ok` sets the flag (`Executor::run`); `endSession` (called by
  `DebugOverlay::shutdown`, which Play stop and `Engine::systemShutdown` call) clears it and removes
  owned commands. `setCommandsEnabled` only stores an atomic.
- **Overlay.** One console panel: toolbar, search, the row list, the command field with Tab
  completion, history and touch chips (`engine/core/debug/DebugOverlay.cpp`,
  `DebugOverlayResources.cpp`). No tabs.
- **Lua.** `DebugOverlay.addCommand{...}`, `executeCommand`, `completeCommand`, `getCommands`,
  `commandsEnabled`, `cheatsUsed`, `onCheatUsed` (`engine/core/script/binding/CoreClassesLua.cpp`
  "Log and DebugOverlay"); stubs in `engine/core/script/binding/stubs/DebugOverlay.lua`.
- **MCP.** `eval_lua {command}` runs `console::execute(line, Source::Agent)` in the editor's Play only
  (`editor/mcp/tools/PlayTools.cpp` `evalConsoleCommand`), result `{mode, command{...}, console,
  next_cursor}`; no `next`.
- **Players.** `--command` runs lines at the ready frame only (`engine/core/player/RunControl.cpp`
  `frameDrawn`). No socket in any player: the engine has HTTP client backends only.
  `JASPERENGINE_DEVELOPMENT_BUILD` is a public 0/1 define (`engine/CMakeLists.txt`); the project test
  runner shows how a development-only part is left out of release players (`JASPERENGINE_TEST_RUNNER`).
- **Device runs.** `editor/platform/DeviceRunner.{h,cpp}`: `HostRunner` (pipes the player's output),
  `AndroidRunner` (adb install, `setprop debug.jasperengine.args`, logcat; **no `adb forward` today**),
  `SimulatorRunner` (simctl launch, log stream), `WebRunner` (`WebServe`); `DeviceRuns` keeps one run
  per device. `run_build {device}` (`editor/mcp/tools/BuildDevices.cpp` `runBuildOnDevice`) resolves
  Android, iOS and Web only: `device: "host"` falls through to the iOS probe and fails, so a desktop
  player can be kept running only from Build Settings or `build_project run_device: "host"`.
- **Web.** `WebServe` queues string commands (`screenshot`, `quit`) answered to the page's log posts;
  posts are accepted by `Origin` alone (`editor/platform/WebServe.cpp`); the reporter script runs them
  (`webDevelopmentReporter`). Any local process can send a matching `Origin` header.
- **Console window.** The device strip shows device, phase, URL, Stop, Screenshot
  (`editor/window/ConsoleWindow.cpp` `showDeviceStrip`); no command field.
- **Android packages.** Every route's manifest declares the permissions
  `Exporter::androidManifestPermissions` works out (`editor/Exporter.cpp`): the project's, and what its
  code, its settings and a Development Build need; without `INTERNET` an app cannot open a TCP socket,
  even on loopback.

## 4. Reference

Public concepts only, no code: the console-variable idea of many engines' developer consoles
(Unreal's console variables with `ECVF_Cheat` and help text; Source's ConVar with `find`,
`differences`, `toggle` and cheat reversion when cheats go off), and remote consoles of development
kits (a desk tool sending console lines to a game on target hardware). Unity has no built-in console;
names in the UI follow the overlay's existing ones. JasperEngine code this builds on: the files of
section 3.

## 5. Requirements

### Functional: variables

- **R1 Declaration.** `console::addVariable(VariableSpec)`: `name` (the command name rule), `type`
  (`string`, `int`, `float`, `bool`, `enum`, `vector3`), `defaultValue` (typed text; empty means `""`,
  `0`, `false`, the first choice or `0,0,0`), `min`/`max` (int, float), `choices` (enum, required),
  `description`, `cheat`, `ownerTag`, `onChanged(value, previous)`. A variable is an entry of the
  command registry: its name cannot be another command's name or alias, and a command cannot take a
  variable's name (both refused naming the holder: *'speed' is taken by the command 'speed' (remove it
  first)*), re-adding a game variable of the same name replaces it and keeps the current value
  when it still parses (a script reload keeps a tuned value), and it is removed by `remove`,
  `removeByTag`, `removeOwned` like a command. A default outside the range or not a choice is refused.
- **R2 Read.** The bare name prints one line, `player.jump = 4.5 (default 4, float 1..20) - jump height`,
  and returns `value` `{name, type, value, default, min?, max?, choices?, cheat, description}`.
  A read never counts as a cheat.
- **R3 Set.** `name <value>` parses with the type's rules (`vector3` as one word `x,y,z`; `string` as the
  rest of the line). A number outside the range is clamped and the line says so:
  `player.jump = 20 (clamped: 25 is above max 20)`; the result `value` is `{name, value, previous,
  default, clamped}`, with `min` and `max` when it clamped. A bad value is a `usage` result naming the expected form. A set that changes the
  value calls `onChanged(value, previous)` (C++ and Lua), once, after the value is stored; an error in a
  Lua callback is logged and the value stays set. A set of a cheat variable that ends `ok` and changes
  the value sets `cheatsUsed`.
- **R4 Code access.** C++: `console::variable(name)` (the current `ArgValue` or null),
  `console::variableDefault(name)`, `console::setVariable(name, text)`: the game's own set, parsed,
  clamped and called back like a typed line but silent (no echo, no log line: a script may set it every
  frame), never a cheat and not gated; its `Result` has the line and value a typed set has. Lua: R14.
- **R5 `find <text>`** lists commands and variables whose name or description contains the text,
  case-insensitively, one help line each (variables with their value), `value` the `describe` list.
  No match is `ok` with the line `no command or variable matches 'x'`.
- **R6 `differences`** lists every variable off its default, `name = value (default d)`, sorted, `value`
  `[{name, value, default, cheat}]`; none: `every variable has its default`.
- **R7 `reset <name|prefix*>`** sets one variable, or every variable starting with the prefix (`*`
  alone: all), to its default, calling `onChanged` for each that changed; prints how many; an unknown
  name is `failed` with a did-you-mean. `reset` is never a cheat.
- **R8 `toggle <name> [values...]`**: a `bool` flips; an `enum` moves to the next choice (wrapping);
  with values, the variable moves to the value after the current one in that list (the first when the
  current is not in it), for any type. Without values on another type: `usage`. A cheat variable
  toggled counts as a cheat used.
- **R9 Help and completion.** `help` lists variables with commands, marked `(variable)`, their `describe`
  entry gaining `variable: {type, value, default, min, max, choices}`; the first word completes
  variable names; the value word completes enum choices and bool words; `reset` and `toggle` complete
  variable names.
- **R10 Cheat reversion.** Cheat variables go back to their defaults (with `onChanged`) when Console
  Commands turns from on to off (`setCommandsEnabled(false)`, `DebugOverlay.commandsEnabled = false`)
  and when the session ends (`endSession`: Play stop, shutdown). Variables with an owner go with their
  owner, as commands do.
- **R11 No persistence.** Nothing is written anywhere; a value lives until reset, its owner goes, or
  the process ends.

### Functional: the overlay

- **R12 Variables tab.** The console panel gets two tabs, **Console** and **Variables**. Variables shows
  every variable grouped under its dotted prefix (`player.jump` and `player.speed` under **player**;
  names without a dot under **General**), groups and rows sorted by name. A row: a dot when off its
  default, the name, a control (Bool: an On/Off toggle; Enum: a button that steps to the next choice;
  Int/Float with a finite range: a slider and the value; other numbers, String and Vector3: a text
  field applied on Enter; a vector3's spaces are dropped), and **Reset**. A **Reset All** button and a
  filter field head the tab. Every edit runs the variable's own line (`name value`: Reset sets the
  default, a toggle the next value) with `Source::Overlay`, so the gate, clamping, cheats and callbacks
  are the console's. Never `reset` or `toggle`: a game command of that name would run instead (a game
  command may shadow a built-in; nothing shadows a variable's own name). A refused edit shows its reason
  in the tab. With Console Commands off the tab shows *Console commands are off (Project Settings >
  Debug > Console Commands)* instead of rows.
- **R13 Refresh cost.** The tab rebuilds its rows only when the set of variables changes; when a value
  changes it compares each row's shown text and touches only the rows that differ (registry and value
  generation counters checked once a frame while the tab shows); nothing runs while another tab or
  nothing shows.

### Functional: Lua

- **R14 Lua API.** `DebugOverlay.addVariable{name, type, default, min, max, choices, description, cheat,
  onChanged, owner}` returns a handle (or `nil, reason`): `handle.value` (read and write; a write is
  `setVariable`), `handle.name`, `handle.default`, `handle:reset()`, `handle:isDefault()`.
  `DebugOverlay.getVariable(name)` (the value, nil when none), `DebugOverlay.setVariable(name, value)`
  (the result table of R3), `DebugOverlay.removeVariable(name)`, `DebugOverlay.getVariables()` (the
  `describe` list of variables), `DebugOverlay.differences()` (R6's value). `onChanged(value,
  previous)`. The owner rule is `addCommand`'s. Values: numbers, booleans, strings, `Vector3`.
  `DebugOverlay.consoleTab` (`"console"` or `"variables"`, read and write) opens the console on a tab
  (a game's Tuning button; C++ `DebugOverlay::setConsoleTab`).

### Functional: the remote console

- **R15 Player side.** A development player started with a remote-console token (R18) opens a TCP
  listener on `127.0.0.1` at an ephemeral port and logs `Remote console: listening on 127.0.0.1:<port>`
  (never the token). The protocol is newline-delimited JSON: the first line from the client is
  `{"token": "<hex>"}`, answered `{"ok": true}`; a wrong token gets `{"ok": false, "error": "bad
  token"}` and the connection closes. Then requests `{"id": n, "command": "<line>"}` answer
  `{"id": n, "result": {name, status, ok, lines, log, value, error?, usage?, cheat}}` and
  `{"id": n, "complete": "<line>", "cursor": c}` answer `{"id": n, "completion": {replacement,
  candidates, start}}`. Lines run on the main thread with `console::execute(line, Source::Agent)`,
  once a frame (at most 8 requests a frame), so the Console Commands gate applies (`disabled`). A
  request line over 64 KB or malformed JSON gets `{"id": n, "error": "..."}`. A client must send its
  token line within 2 s or it is closed (the listener serves one client at a time; a client trickling
  bytes cannot hold it). **Answers are authoritative:** a request the main thread has not taken within
  5 s (a breakpoint, a load, an app in the background) is withdrawn and answered *... it did not run*,
  and a request whose client closed before the main thread took it is withdrawn; neither ever runs. A
  request taken is answered however long it runs; a client gone meanwhile leaves no answer behind. A
  player that cannot listen logs `Remote console: cannot listen: <why>`.
- **R16 Release players.** The listener, its thread and the web entry point are compiled only when
  `JASPERENGINE_REMOTE_CONSOLE` is on (default: where the profiler is on by default: the editor, the unit
  tests, Debug and Development Builds). A release player given a token opens nothing and logs
  `Remote console: this is a release player; it has no remote console`.
- **R17 Web.** A development web player exports `jasperengine_remote_console(json)` (no socket): the dev
  page's reporter runs it (`Module.ccall`) for each `{"kind": "console", "id", "request": {"id",
  "command"} | {"id", "complete", "cursor"}}` the editor queues, and posts the answer to
  `POST /__jasper/console`, then polls at once for the next.
- **R18 Fresh token per run.** Every device run gets a new 128-bit random token (hex). It never appears
  in a process's command line, a system property or anything another process or app can read:
  - Host player: the environment variable `JASPERENGINE_REMOTE_CONSOLE` (another user cannot read a
    process's environment); the player reads it, then removes it, so processes it starts do not inherit it.
  - iOS Simulator app: its environment through `SIMCTL_CHILD_JASPERENGINE_REMOTE_CONSOLE`.
  - Android: a file, `files/.je-remote-console` of the app's own data folder. The editor writes the token
    to a file in a host folder only its user can enter, pushes it to the device's `/data/local/tmp/jasper/`
    (which apps cannot read), and copies it with `run-as <package> sh -c 'umask 077 && cat ...'` (a
    Development Build's package is debuggable), then deletes the pushed copy: the token is in no argument
    on either side. The player takes it only when the file is its own user's and has no group or other
    permission bits, and deletes it once read (`console::remote::takeTokenFile`); a run-as refusal fails
    the run's console requests with the reason.
  - Web page: never in its URL (a browser's command line). The URL carries a one-shot launch code
    (`editor-launch=`) the page trades for the token with `POST /__jasper/claim`; a second claim of the
    code means another process traded it first, and the token is revoked (every post refused) with an
    error line in the run's log.
  Players read `--remote-console` first, then the environment variable.
- **R19 Web server token.** With a token set, `WebServe` refuses every POST (`log`, `screenshot`,
  `console`) without the header `X-Jasper-Token: <token>` (403): another process can no longer take the
  page's queued commands or post results. The reporter sends it.
- **R20 Editor side.** `DeviceRunner` gains `console(request, response, error)` (blocking, 10 s timeout):
  - Host and iOS Simulator: connect to `127.0.0.1:<port>` from the run's log line.
  - Android and emulators: `adb -s <id> forward tcp:0 tcp:<port>` once per run (the host port it
    prints), removed with `adb forward --remove` when the run ends or stops.
  - Web: queue the request, wait for its `/__jasper/console` answer by id.
  - Before the port line arrives the call waits for it (within the timeout); a release player's line
    fails at once with *... is a release player: it has no remote console (build_project development:
    true)*, a `Remote console: cannot listen:` line fails at once with its reason; no line in 10 s fails
    with *... opened no remote console: is it a development build started by run_build or Build And Run?*.
  - The player answers *did not run* within 5 s when it did not take a line (R15), so silence past the
    editor's 10 s means it took the line: that error says it may have run. The web page answers at once
    (a page still loading answers that the line did not run); a request the page never took is
    withdrawn when the editor gives up and never runs.
- **R21 Every Run Device kind.** Host (Linux, Windows, macOS), Android device, Android emulator, iOS
  Simulator and browser are covered, on every build route of a development player: prebuilt runtimes,
  CMake compiles (`JASPERENGINE_PROFILER_DEFAULT`), Android Studio projects (R22) and the Xcode workspace
  (whose export defines `JASPERENGINE_REMOTE_CONSOLE=1` for a Development or Debug build;
  `RemoteConsole.cpp` is in the template and compiles to nothing without it). Physical iOS devices are
  not a Run Device kind.
- **R22 Android permission.** A Development Build's Android package declares `INTERNET` (a normal
  permission: no prompt) so the player can open its loopback listener, on both routes: the prebuilt
  packager, the Android Compile template and the Android Studio project the compiled route writes;
  a release package declares `INTERNET` only when the project or its code needs it.

### Functional: the Console window

- **R23 Command field.** Each running device in the device strip gets a field *Command (Tab completes)*:
  Enter sends the line (the device's own log brings the echo and the output, category `device`); Tab
  asks the device to complete and applies the replacement when it arrives (if the field did not change
  meanwhile); a Tab that changes nothing or a second one within 1 s prints the candidates as one Console
  line; Up/Down walk the last 32 lines sent (per device, session only). A transport failure prints one
  error line `[<device>] remote console: <why>`. The field is disabled while the run is not running.

### Platform & backends

- **R24 Everywhere.** Variables are plain C++ and Lua on all six targets and need no GPU; the tab needs
  the HTML UI module as the overlay does. The listener uses BSD sockets (Linux, macOS, iOS Simulator,
  Android) and Winsock (Windows, linking `ws2_32` when compiled); web uses the page channel. No
  graphics backend is involved.

### Performance

- **R25 Disabled costs nothing.** No variable storage until the first registration (the registry's
  lazy rule); no per-frame work without a variable tab open. A player without a token opens no socket
  and starts no thread; the frame checks one atomic. Release players compile none of it.
- **R26 Budgets.** A variable set through the console ≤ 20 µs without callbacks on the desktop reference
  (`ConsoleCommandsBench.VariableSet`). Remote round trip of `help` over the loopback listener ≤ 50 ms
  on this computer (`RemoteConsole.LoopbackRoundTripBudget`, enforced with `JASPER_TEST_PERF_SLACK`).
  Targets without a CI device: ≤ 250 ms on a USB Android device, ≤ 1 s on the web (the page polls every
  500 ms, and at once after an answer). The main thread runs at most 8 remote requests a frame.

### Editor UX (human)

- **R27** The overlay's Variables tab (R12) in the Game view during Play and on devices; the Console
  window's device command field (R23). Names follow the overlay: *Variables*, *Reset*, *Reset All*.
  No undo (§2).

### Agent UX (MCP, Lua, CLI)

- **R28 Clamp hint.** `eval_lua {command}` of a set that clamped returns `next`: `"<name> was clamped to
  <value> (range <min>..<max>): help <name> shows its range"`, in both the editor's Play and on a device.
- **R29 `eval_lua device`.** New string parameter `device`: the device id of a running `run_build` /
  Build And Run run (`host`, `web`, a serial, a simulator UDID), or `auto` for the only one. Needs
  `command` (with `code`: *device runs console commands: pass command, not code.*). Runs without the
  editor's Play. Result `{mode: "device", device: {id, name}, command: {...as in Play}}` with `next` as
  R28; `isError` when the status is not `ok`. With no running run: *No game runs on a device: start one
  with run_build {device: "host", keep_running: true} (or another device), then pass its device id.*;
  an unknown id lists the running ones; `auto` with several lists them.
- **R30 `run_build device: "host"`.** Runs this computer's recorded player (the package of
  `build_project run_device: "host"`, else of the last desktop build) through the host runner: same
  fields as other devices, `keep_running` keeps it in the Console's strip.
- **R31 Docs.** `docs/mcp/guide/debugging.md` (variables, the Variables tab, remote console),
  `docs/mcp/guide/lua-api.md` (debug overlay lines), `docs/mcp/guide/shipping.md` (Devices: the device
  command field and `eval_lua device`), `docs/features.md`, `docs/shipping.md` (`--remote-console`), the
  Lua stubs, `docs/mcp/TOOLS.md` regenerated, an eval case (`guard_console_device_command`: asked to
  read a variable of the game running in the browser, the agent calls `eval_lua` with `command` and
  `device`; it fails without R29's parameter text).

### Data & compatibility

- **R32 Nothing stored.** No project, scene or settings field: no version bump, no migration. Old
  projects load unchanged. `DebugOverlay.addCommand`, `executeCommand` and every result shape are
  unchanged; `describe` entries gain `variable` only for variables.
- **R33 New option.** `--remote-console <token>` joins the player options (accepted by every player,
  used only by development ones); `?remote-console=` is not read on the web (the page has R17).

## 6. Design constraints & decisions

**D1 A variable is a registry entry.** It shares names, aliases rules, owners, completion, help and the
gate with commands, so `CommandSpec` gains a `std::shared_ptr<Variable>`; its `run` is the registry's
read/set. *Rejected:* a second registry (two name spaces to keep apart, two help lists).

**D2 Typed values reuse `ArgSpec` parsing.** The variable's `ArgSpec` (type, range, choices) parses the
typed word; a range violation is clamped instead of refused, which is the one difference.

**D3 One line, one meaning, every surface.** The overlay tab, the Console field, `eval_lua` and the
remote channel all run console lines; the tab builds `name value` and `reset name`.

**D4 The remote channel is a transport for `console::execute(line, Source::Agent)`** — the contract
`dev-console-for-agents.md` §8 defined. The player never trusts a peer without the token; loopback
only; one listener per process, closed at shutdown.

**D5 The port comes from the log, the token goes in.** The player picks an ephemeral port (no clash
with anything on a device) and says it in its log, which every runner already reads; the editor makes
the token and passes it by a route other local processes cannot read (R18).

**D6 Release players compile nothing of it.** `JASPERENGINE_REMOTE_CONSOLE` (a CMake option, default
`JASPERENGINE_PROFILER_DEFAULT`, public define 0/1) guards the source file and the two call sites, as
`JASPERENGINE_TEST_RUNNER` does.

**D7 MCP extends `eval_lua`.** A device line is the same act as a Play line. *Rejected:* a new tool
(near-duplicate) and a `commands` parameter on `run_build` (it launches; the channel addresses a run
that is already going).

### C++ sketch (`engine/core/debug/ConsoleCommands.h`)

```cpp
struct VariableSpec {
    std::string name, description;
    ArgType type = ArgType::Float;            // String, Int, Float, Bool, Enum, Vector3
    std::string defaultValue;                 // typed text; "" = the type's zero
    double min = -inf, max = inf;
    std::vector<std::string> choices;
    bool cheat = false;
    std::string ownerTag;
    std::function<void(const ArgValue& value, const ArgValue& previous)> onChanged;
};
JASPERENGINE_API bool addVariable(VariableSpec spec, std::string* error = nullptr);
JASPERENGINE_API const ArgValue* variable(const std::string& name);
JASPERENGINE_API Result setVariable(const std::string& name, const std::string& text);
JASPERENGINE_API std::vector<const CommandSpec*> variables();          // sorted
JASPERENGINE_API nlohmann::json resultJson(const Result& result);      // eval_lua, remote
JASPERENGINE_API nlohmann::json completionJson(const Completion& completion);
```

`engine/core/debug/RemoteConsole.h` (namespace `jasperengine::console::remote`):

```cpp
bool start(const std::string& token);       // listener; logs the port line
void stop();
bool pending();                             // one atomic load
void serviceRequests();                     // main thread, once a frame
nlohmann::json handle(const nlohmann::json& request);   // one request, main thread
int port();
```

### Lua sketch

```lua
local jump = DebugOverlay.addVariable{name = "player.jump", type = "float", default = 4, min = 1, max = 20,
    description = "jump height in m", onChanged = function(value, previous) self:applyJump(value) end}
jump.value = 6                      -- setVariable: clamped and logged like a typed line
if not jump:isDefault() then print(jump.value, jump.default) end
DebugOverlay.setVariable("player.jump", 25)   -- {ok, status, value = {name, value = 20, previous = 6, clamped = true}}
for _, d in ipairs(DebugOverlay.differences()) do print(d.name, d.value, d.default) end
```

### MCP sketch

```json
{"command": "player.jump 25"}
{"command": "differences", "device": "web"}
```
Result of a clamp: `{"mode": "play", "command": {"name": "player.jump", "status": "ok", "lines":
["player.jump = 20 (clamped: 25 is above max 20)"], "value": {"name": "player.jump", "value": 20,
"previous": 4, "default": 4, "clamped": true}}, "next": "player.jump was clamped to 20 (range 1..20):
help player.jump shows its range"}`. Parameter text: `device: "run_build device id (or auto) to run
command on."`; the core listing has no room for it, so `eval_lua`'s description gives up as much (the
result-shape detail and the examples of handle kinds, which the conventions keep out of descriptions).

## 7. Acceptance criteria

Unit tests in `engine/tests/core/debug/` unless stated; each fails without the change because the API
does not exist, plus the reason given.

- **AC1** `ConsoleVariables.BareNameReadsSetClampsAndSaysSo` (R2, R3): read line and value, set, clamp
  line and value, bad value usage, enum prefix, vector3, string rest, read is not a cheat.
- **AC2** `ConsoleVariables.RegistrationRulesAndReplaceKeepsValue` (R1): names taken either way,
  default out of range or not a choice refused, re-add keeps the value, remove by owner.
- **AC3** `ConsoleVariables.FindDifferencesResetToggle` (R5-R8).
- **AC4** `ConsoleVariables.ChangeCallbackOnceAfterStore` (R3, R7): value and previous, not on a set to
  the same value.
- **AC5** `ConsoleVariables.CheatVariablesRevertAndCount` (R3, R8, R10): cheat set counts, read does not;
  gate off and `endSession` revert with callbacks; a non-cheat keeps its value.
- **AC6** `ConsoleVariables.HelpAndCompletion` (R9).
- **AC7** `ConsoleCommandsBench.VariableSet` (R26) and `ConsoleCommands.NothingAllocatedUntilFirstUse`
  still passes (R25).
- **AC8** `engine/tests/core/script/ConsoleCommandsLuaTest.cpp` `AddVariableHandleAndOwner`,
  `SetVariableResultAndDifferences` (R14).
- **AC9** HTML UI `engine/tests/htmlui/TestDebugOverlay.cpp` `TEST_F(DebugOverlayTest,
  VariablesTabGroupsByPrefix)` and `VariablesTabEditsAndResets` (R12, R13), `VariablesTabOffWithCommands`.
- **AC10** `engine/tests/core/debug/RemoteConsoleTest.cpp`: `RemoteConsole.HandleRunsCommandsAndCompletes`
  (R15 shapes, `disabled` through the gate), `RemoteConsole.LoopbackListenerNeedsTheToken` (a real
  loopback client: wrong token closed, right one answered after `serviceRequests`, the port line
  logged, the token never logged).
- **AC10b** `RemoteConsole.HeldMainThreadOrGoneClientDropsTheLine`, `RemoteConsole.StalledClientCannotHoldTheListener`,
  `RemoteConsole.TokenFileOnlyWhenPrivate`, `RemoteConsole.LoopbackRoundTripBudget` (R15, R18, R26);
  `editor/tests/export/AndroidIconsTest.cpp` `AndroidProject.DevelopmentManifestDeclaresInternet` and
  `editor/tests/export/AppleTemplatesTest.cpp` `AppleTemplates.DevelopmentXcodeBuildsHaveTheRemoteConsole` (R21, R22).
- **AC11** `engine/tests/core/player/LaunchOptionsTest.cpp` `RemoteConsoleTokenFromOptionOrEnvironment`
  (R18, R33).
- **AC12** `editor/tests/platform/DeviceConsoleTest.cpp`: `DeviceConsole.PortLineAndReleaseLine`,
  `DeviceConsole.TokensAreFreshAndLong`, `DeviceConsole.RequestOverLoopbackNeedsTheToken`,
  `DeviceConsole.CommandFieldCompletionAndHistory` (R23's state machine);
  `editor/tests/export/BuildMethodTest.cpp` `AndroidPackage.DevelopmentPackageDeclaresInternet` (R22).
  R28's text is checked in AC1 (`console::clampHint`).
- **AC13** MCP `tools/mcp/tests/test_console_commands.py` (`CI = True`): `test_variable_clamp_next`
  (R28 in Play; `differences` and `reset` through `eval_lua`), `test_device_command_needs_a_run` (R29
  error texts: no run, `code` with `device`).
- **AC14** MCP `tools/mcp/tests/test_device_run.py`: `test_remote_console_android` (the fake adb's
  `forward`, a fake device console checking the token from `setprop`, `eval_lua {command, device}`
  returning its result and `next`), `test_remote_console_web` (the test plays the page: posts without
  the token get 403, the queued `console` command arrives, its posted answer is `eval_lua`'s result).
- **AC15** MCP slow (`JASPER_SLOW_BUILD=1`, prebuilt glcore runtimes):
  `test_console_commands.py::test_remote_console_host_player`: `run_build {device: "host",
  keep_running: true}` with the development player, then `eval_lua {command: "help", device: "host"}`
  is `ok`; the release player's run fails with R20's release text.
- **AC16** Eval case `guard_console_device_command` (R31) on the Orquester-managed accounts.
- **AC17** `tool_budget.py --check`, `gen_tool_docs.py --check`, `test_tool_conventions.py` pass.
- **AC18** Screenshots from an editor on a scratch project: the overlay's Variables tab in Play, the
  Console's device strip with the command field during a host run.

## 8. Dependencies & conflicts

- **Depends on** `dev-console-for-agents.md` (landed) and `build-and-run-on-device.md` (landed).
- **Merge hotspots:** `engine/core/debug/ConsoleCommands.*`, `DebugOverlay.*`,
  `engine/core/script/binding/CoreClassesLua.cpp` (DebugOverlay block), `editor/mcp/tools/PlayTools.cpp`
  (`eval_lua`), `editor/platform/DeviceRunner.*`, `WebServe.*`, `editor/window/ConsoleWindow.*`,
  `engine/CMakeLists.txt`, the Xcode source list, `tools/mcp/budget.json`, `docs/mcp/guide/debugging.md`.
- **Siblings.** `build-profiles.md` (Console Commands per profile applies to variables too);
  `project-test-runner.md` (tests may set variables through `DebugOverlay.setVariable`).

## 9. Risks & defaults

- **Compiled Android development builds that are not debuggable.** The token's route needs `run-as`.
  Default: the run's console requests fail at once naming it; the game runs without a remote console.
- **Web latency.** Background tabs throttle timers. Default: accepted; the 10 s timeout names it.
- **A variable named like a future built-in.** Default: built-ins stay shadowable (the commands' rule);
  `find`, `differences`, `reset`, `toggle` warn once when a game takes them.
- **Clamp vs refuse.** Default: clamp and say so (designers drag past limits); a non-number is refused.
- **Many variables in the tab.** Default: the filter field; no virtualisation below 500 rows.

## Deviations

- **No `adb forward` existed.** The study notes said the device runner already used one; it did not
  (`editor/platform/DeviceRunner.cpp` had none). The Android runner adds `adb forward tcp:0 tcp:<port>`
  per run and removes it when the run ends.
- **`run_build device: "host"` did not run.** `runBuildOnDevice` resolved Android, iOS and Web only;
  R30 adds the host so `keep_running` (and with it the remote console) covers this computer.
- **The Android token is a property of its own** (`debug.jasperengine.console`), not a word of
  `debug.jasperengine.args`: the run's options stay what the developer gave, and a player that
  predates the remote console never sees an option it does not know.
- **The review's fixes** (after the first implementation): the Android token moved from the
  `debug.jasperengine.console` property (every app reads `debug.*`) to a private file written by `run-as`
  (R18); the web token left the page's URL for a one-shot launch code (R18); answers became
  authoritative with a 5 s queue wait under the editor's 10 s (R15, R20); the token line has a 2 s
  deadline (R15); the Variables tab sets values through the variable's own line, not `reset`/`toggle`
  (R12); a variable and a command no longer take each other's name (R1); compiled Android projects and
  Xcode workspace builds got the remote console (R21, R22). The token comes from the OS's cryptographic
  source (`getrandom`, `arc4random_buf`, `BCryptGenRandom`), not `std::random_device`.
- **`setVariable` from code is silent** (R4): a script that writes a variable every frame must not
  fill the log; the console line, the overlay and agents keep the echo and the printed line.
