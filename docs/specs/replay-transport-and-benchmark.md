# Replay transport and replay benchmarks: get to the moment of interest in a recording, and measure a recording's frames

Spec-first. Builds on `input-recorder-and-input-scripts.md` (the `.input.json` format, its
interpreter, checkpoints and the editor's Replay Input), `project-test-runner.md` (replay cases,
the results document, `run_tests`) and the `benchmark` command line (`docs/profiling.md`). Paths are
relative to the repository root unless they start with `<project>/`.

## 1. Goal

A recording replays from Play's start and runs to its end at the speed it was played; when it
diverges or a bug shows at minute four, a person or an agent has to watch the first four minutes
and catch the moment by hand. This spec adds a transport to replays: pause at a frame, at a named
marker the game set while recording, or at the first checkpoint that differs (on by default), with
the report of where and why; a replay bar in the Game view (Pause, Step, Speed, Run To Frame, Pause
At Divergence); and a fast-forward that runs the recording at its own fixed delta without drawing.
The same recordings become performance tests: `benchmark --input` replays one unpaced so every
machine does the same work as fast as it can and reports per-segment numbers and the worst frames
by frame number, `benchmark --compare` prints the change against an earlier result, and a replay
test case can declare fixed frame-time budgets that `run_tests` reports as their own failure.

## 2. Scope

**In scope**
- `play {action: "start", input, pause_at, pause_on_divergence}` and `play {action: "resume",
  pause_at}`; the pause report (`paused {frame, reason, marker, diverged_probes}`) in `play`,
  `wait` and `get_play_state`, with `next` naming the inspection and the resume.
- The editor transport (Replay Input, the Inspector's Replay, `play {input}`): pause points,
  Pause At Divergence, Speed (0.25x to 4x), Fast Forward (update without drawing, unpaced, at the
  recording's fixed delta), Run To (a frame or a marker; backward is a restart plus a run to it).
- The Game view replay bar, shown only while a recording replays.
- Markers: an optional `markers` list in recordings, added by Lua `InputRecording.marker(name)`
  while recording (Record Input and `InputRecording.start` both), listed by `get_play_state`, the
  `.input.json` Inspector and the errors that name a missing marker.
- `jasperengine-editor benchmark --input <recording>`: unpaced replay at the fixed delta, warm-up
  before the first input frame, measured from it; `segments` split at checkpoints and markers;
  `worstFrames`; `benchmark --compare <previous result.json>`.
- Fixed performance budgets on replay test cases (`Test.case{replay, perf = {p95Ms = ...}}`),
  failure kind `perf_budget`, the measured numbers in the results document and in `run_tests`,
  whose `next` points to a replay paused before the worst frame and a profile capture.
- Documentation of the device route that already works: a player given `--input-script` and
  `--perf-summary`.

**Out of scope (default decisions)**
- A scrub timeline and a marker editor. The input recorder spec rules out a timeline editor
  (its §2, "A timeline editor for recordings"), and that stays: markers come from game code, the
  file is JSON, the Inspector lists them.
- State snapshots to seek backward: seeking backward restarts the session and runs to the point
  (the recorder spec's "no snapshots" decision stands).
- A Lua transport (`replay:runTo`, `setSpeed`) and a player `--input-pause-at`: the transport is an
  editor debugging tool; the runtime part of this spec is the marker.
- Per-device result history, sparklines, baselines that accept themselves, budgets derived from
  measurements: budgets are fixed numbers the author writes (`release-performance-and-gpu-quirks.md`
  §2 rejects self-adjusting budgets for the same reason). `--compare` reads one file the user keeps.
- A benchmark MCP tool: agents reach budgets through `run_tests` and the CLI through the shell.
- Nothing from the do-not-copy list of `docs/specs/README.md` is involved.

**Reversal recorded.** `project-test-runner.md` §2 put "Benchmarks and frame-time budgets" out of
scope. The owner asked for budgets on replay cases, which reverses that line for replay cases only
(benchmarks of scenes stay the `benchmark` command's); its Deviations section records it.

## 3. Current state

Read from the code (not run).

- **Replays run to the end.** `RecordInput` (`editor/recorder/RecordInput.h:114-251`) prepares a
  replay before Play (`prepareReplay`, seed and fixed delta in `playStarting`), holds the game until
  the scene runs and starts an `input::Replay` (`engine/core/input/InputReplay.h:36-66`) on the
  `ScriptRunner` (`engine/core/input/InputScriptRunner.h:24-40`). Nothing pauses it; the Game view
  shows a banner "Replaying <file> · frame N/M" and the divergence text
  (`editor/window/GameWindow.cpp:1672-1683`).
- **Divergence is reported, not acted on.** `ScriptPlayer::afterUpdate`
  (`engine/core/input/InputScript.cpp:1987-2012`) compares a checkpoint at its frame, sets
  `divergedAtFrame` and `differences` (probes and values), logs `[input] diverged` and goes on unless
  `stopOnDivergence` (which fails the run, used by players' `--input-strict`).
- **The editor's Pause does not pause a replay.** The editor's Pause holds the play scenes and
  `Engine::pauseGameEvents(true)` (`editor/Project.cpp:12630-12662`), but `Engine::runFrame` still
  runs its update block, so `ScriptRunner::beforeFrame(true)` applies the replay's due events and
  counts its frames while the game stands still (`engine/core/Engine.cpp:2895-2904`, `:3059-3060`):
  pausing a replay desynchronises it.
- **The agent's tools.** `play` has `start|stop|restart|pause|resume|step|set`, `input`, `frames`
  for `step` (1..600), `time_scale`, `fixed_fps`, `auto_pause`, `render`
  (`editor/mcp/tools/PlayTools.cpp:3853-3881`); its start result's `next` is a `wait {until: "not
  InputRecording.isReplaying()"}` (`:1527-1548`). `render: false` updates without drawing but paced
  at the hidden-window rate (`editor/App.cpp:5171-5196`, `Engine::getHiddenUpdateFps`, at most 60).
  `get_play_state.input.replaying` has `file, kind, frame, last_frame, events_left, comparable,
  compared, diverged_at_frame, differences` (`RecordInput::replayingJson`, `RecordInput.cpp:592-609`).
- **No markers.** The file has `checkpoints` (state samples, compared) but nothing names a moment.
  `InputRecording.checkpoint(name, value)` is a compared value, not a position
  (`engine/core/script/binding/InputRecordingClassesLua.cpp:305-335`). The header parser keeps
  unknown keys in `ScriptHeader::extra` (`InputScript.cpp:1071-1077`).
- **benchmark** (`editor/App.cpp:3631-3718` arguments, `:5411-5821` the run) measures a scene, or
  with `--play` the playing scene, for `--frames` after `--warmup`, writing `result.json` (fps,
  `cpuMs`, `renderCpuMs`, `render`, `device`, optionally `gpu`); VSync is off
  (`project.setVSyncEnabled(false)`, `:3935`). It has no `--input`, its `cpuMs` reads the 600-sample
  `FrameTimes` ring (`engine/core/profiler/FrameTimes.h:22-74`) so a longer run keeps only its last
  600 frames, and it has no comparison.
- **The test runner** measures nothing about time: replay cases feed the recording and report
  `divergence` (`engine/core/test/TestRunner.cpp:1119-1141`, `:1409-1435`); case options are parsed
  in `engine/core/test/TestOptions.cpp:30-111`; failures carry a `kind`
  (`engine/core/test/TestTypes.h:82-88`); `run_tests` builds `failures` and `next`
  (`editor/mcp/tools/TestTools.cpp:92-176`). The project test runner spec rules frame-time budgets
  out (`docs/specs/project-test-runner.md:50`).
- **The device route.** Players take `--input-script` (with `--quit-after-input`) and
  `--perf-summary=<path>` (`docs/input-recording.md`, `docs/profiling.md:152-155`); together they
  give a recording's frame times on a device today, paced by its display.

## 4. Reference

**Unity.** Play Mode's Pause and Step buttons; the Input System's `InputEventTrace` and
`ReplayController` (`PlayAllFramesOneByOne`, `PlayAllEvents`, paused and resumed by the caller);
the Profiler's frame selection; Unity Test Framework's `[Performance]` package (measured groups,
`Measure.Frames()`, samples reported per test). Names taken: Pause, Step, Run To (as debuggers'
Run To Cursor), Speed, Fast Forward, Markers. No code.

**Public engine vocabulary.** "Timedemo" (a recording replayed with the clock ignored, every
rendered frame consuming exactly one recorded frame, warm-up frames skipped before timing) and
demo playback with "go to tick" and "pause at tick": the concepts only.

**JasperEngine code it builds on.** `engine/core/input/InputScript.{h,cpp}` (format, ScriptPlayer,
ScriptRunner), `engine/core/input/InputRecorder.{h,cpp}` (recorder, checkpoints),
`engine/core/input/InputReplay.{h,cpp}`, `editor/recorder/RecordInput.{h,cpp}`,
`editor/recorder/InputRecordingInspector.cpp`, `editor/window/GameWindow.cpp`,
`editor/mcp/tools/PlayTools.cpp`, `editor/App.cpp` (benchmark), `engine/core/test/*`,
`editor/mcp/tools/TestTools.cpp`.

## 5. Requirements

### Functional: markers

- **R1 Format.** A recording may hold `markers`: an array of `{"frame": N, "name": "<text>"}`,
  frames non-decreasing, names 1 to 64 characters, at most 1,000 entries. `frame` counts the frames
  run, as a checkpoint's does: a marker at frame N is reached once N update frames ran. Optional,
  default none, no version bump; a file without it loads as before; a reader of an older engine
  keeps it as an unknown key. A script (kind `script`) with `markers` is refused: "markers belong to
  recordings: a script's steps have no fixed frames". A bad entry is refused naming its index
  ("markers[2]: ...").
- **R2 Writing.** `writeScript` writes `markers` after `checkpoints`, one marker per line, and a
  rewrite keeps them (round trip).
- **R3 Recording a marker.** `InputRecorder::marker(name)` while a recording runs stores `{frame,
  name}` with `frame` = the frames run when the current frame ends (the frame the call happens in
  counts); refused when no recording runs ("no recording runs (InputRecording.start or Record
  Input first)"), for an empty or longer name, and past 1,000 markers ("at most 1000 markers").
  `RecordedInput` carries them into the file. A truncated recording keeps the markers it reached.
- **R4 Lua.** `InputRecording.marker(name) -> true | nil, err`. Without the input scripts module
  the stub's rule applies (one warning, nothing done).

### Functional: the transport (editor)

- **R5 Pause points.** A replay of a recording in the editor has at most one pending pause point:
  a frame (N frames run) or a marker (its frame). When the replay's frames run reach it, the
  simulation is held at once (no further update) and Play is paused with the editor's Pause on the
  next editor frame: the Game view shows frame N, the toolbar shows Paused, `play step` and the
  bar's Step advance one frame. A point at frame 0 pauses before the first frame. A point past the
  recording's last frame is refused naming the last frame.
- **R6 Pause At Divergence.** On by default for `play {input}`, Replay Input and the Inspector's
  Replay; off for `record_game {input}`, Capture Screenshots and benchmarks (they need the whole
  run). With it on, the first checkpoint that differs pauses the replay at that checkpoint's frame
  with reason `divergence` and its differences. A replay whose checkpoints are not comparable never
  pauses for divergence.
- **R7 The report.** Each pause records `{frame, reason: "frame" | "marker" | "divergence", marker
  (its name, for marker), diverged_probes [{probe, recorded, replayed, distance}], differences}` and
  increments a pause count. `diverged_probes` are the probe entries of the checkpoint's
  differences; `differences` holds them all (values included).
- **R8 The replay stays in step while paused.** While the editor's Play is paused the replay applies
  no event and counts no frame; a Step frame counts as one (fixes §3's desynchronisation in
  `Engine::runFrame`: the runner is skipped while the game's events are paused).
- **R9 Speed.** 0.25x, 0.5x, 1x (default), 2x, 4x: game frames per editor frame at the recording's
  fixed delta (a fraction holds the frames between; above 1, the extra frames update without
  drawing before the drawn one). Never by scaling the delta: every frame advances exactly
  `1/fixed_fps` game seconds, as recorded.
- **R10 Fast Forward.** A Speed choice and the mode of every Run To: frames update without drawing,
  unpaced (as many as fit in 25 ms of each editor frame), at the fixed delta; a `shot` step being
  taken draws first (a shot is never of a stale image). Only the GPU work is skipped: `onDraw`, which
  scripts subscribe to, runs on every simulated frame, so a replay compares the same at every Speed.
  Reaching a pause point ends it and the paused frame is drawn.
- **R11 Run To.** Run To a frame or a marker name: ahead of the replay, the point is set, the
  replay resumes and fast-forwards to it; at or behind the replay (or once it ended), the session
  restarts (Play stops, the same file replays from Play's start with its seed, on the session's Play
  Data profile again, so a clean or snapshot session's saves start over) and runs to it. A
  marker name is the first marker of that name after the replay's frame, else the first one (a
  restart). An unknown marker is refused listing the file's markers ("No marker \"boss\" in
  <file>; its markers: intro (120), boss_start (1830)." or "...; it has none: add them with
  InputRecording.marker(name) while recording.").

### Functional: Replay Benchmark

- **R12 `benchmark --input <file>`** (implies `--play`): plays the recording's scene (or `--scene`)
  with its seed and fixed delta, VSync off and nothing pacing frames, one game frame drawn per
  editor frame; `--warmup N` (default 90) frames draw with the simulation held at the recording's
  frame 0 once nothing loads (shaders, pipelines, textures warm), then the replay starts and every
  replayed frame is measured, from the first input frame to the recording's last. `--frames` is
  refused with `--input` ("--input measures the whole recording"). A script, a bad file or a
  missing scene fails with exit 1 naming the fix.
- **R13 Result.** `result.json` keeps its keys and adds `input {file, frames, fixedFps,
  warmupFrames, comparable, compared, divergedAtFrame}`, `frameMs {mean, p50, p95, p99, max}` over
  the measured frames (wall time between consecutive game frames), `segments [{from, to, label,
  frames, frameMs {mean, p50, p95, p99, max}}]` (frames `from` to `to - 1`, split at every
  checkpoint and marker frame inside the run; `label` "start", a marker's name, or "checkpoint N")
  and `worstFrames [{frame, ms}]` (the 10 slowest, slowest first, by recording frame number). A
  divergence is printed to stderr ("the replay diverged at frame N: the timed work differs from the
  recording's") and kept in `input.divergedAtFrame`.
- **R14 `--compare <previous result.json>`.** After the run, `result.json` gains `compare {file,
  metrics [{name, previous, current, delta, percent}], segments [{label, from, to, previous,
  current, delta, percent}], notes []}` over the metrics both files have (`avgMs`, `wallFps`,
  `cpuMs.median`, `cpuMs.p95`, `renderCpuMs.median`, `frameMs.p50`, `frameMs.p95`, `frameMs.max`,
  `gpu.frameMs.median`), segments matched by label and frames; the notes name what makes the
  comparison weak (another recording or scene, another frame count, a divergence in either run).
  The table is printed to stderr; stdout stays the result JSON. A missing or unreadable previous
  file fails with exit 1 before the run.

### Functional: budgets in tests

- **R15 `perf`.** A Play Mode case with `replay` may give `perf = {p50Ms, p95Ms, p99Ms, maxMs,
  meanMs, warmupFrames}` (each optional, budgets > 0, `warmupFrames` ≥ 0, default 0). `perf` without
  `replay`, an unknown key or a bad value is refused as an option error naming the fix.
- **R16 Measuring.** For such a case the runner measures each replay frame from `warmupFrames` to the
  recording's end: the host's wall time between the runner's frames, attributed to the replay frame
  that ran in between. Measured frames: the recording's frames minus the warm-up (exactly, when the
  case outlives the replay by one frame; the runner waits that frame for a perf case).
- **R17 Verdict.** Each budget the numbers exceed is a failure of kind `perf_budget`: "frame time p95
  23.4 ms over the budget 16.6 ms (frames 120-1799, worst frame 1834: 41.2 ms)". The case's result
  gains `perf {frames, warmup_frames, frame_ms {mean, p50, p95, p99, max}, budget {...}, worst_frames
  [{frame, ms}] (5)}`, whether it passed or not. A replay that diverged still reports its numbers
  and its `divergence` failure.
- **R18 `run_tests`.** Failures carry `perf_budget`; the result's `next` gains, for the first
  `perf_budget` failure: "Profile it: play {action: \"start\", input: \"<Tests/...input.json>\",
  pause_at: <worst - 2>}, then play {action: \"resume\"} with capture_profile {frames: 30}; the
  worst frame is <frame> (<ms> ms)." JUnit gives `<failure type="perf_budget">`.
- **R19 Fixed numbers.** Nothing writes a budget, stores a measurement between runs or adjusts a
  limit; a budget is what the test file says.

### Platform & backends

- **R20** Markers and budgets run wherever recordings and the test runner run (Windows, Linux, macOS,
  Android, iOS, the web; every backend: nothing touches the GPU). The transport and the benchmark are
  editor features (Windows, Linux, macOS) on every editor backend.
- **R21 Device route.** `docs/input-recording.md` and `docs/profiling.md` document
  `./Game --input-script tests/Input/boss.input.json --quit-after-input --perf-summary=perf.json`
  (and the web query form) beside `benchmark --input`, and say how they differ (paced by the display
  versus unpaced; gameplay-sampler percentiles versus per-frame numbers).

### Performance

- **R22** Disabled costs nothing: no replay, no transport work (the bar is not drawn, no per-frame
  callback runs); a replay without a pause point or Pause At Divergence does one null check per
  frame; a test case without `perf` measures nothing; markers cost nothing unless called.
- **R23** `InputRecording.marker` takes at most 2 µs on desktop (a lock and a vector append); a perf
  case adds at most 0.01 ms per frame (one clock read and one append into storage reserved for the
  recording's frames).
- **R24** Fast Forward reaches at least 4x real time on a scene whose update takes under 2 ms on
  desktop (measured, not gated: shared build machines vary).

### Editor UX (human)

- **R25 Replay bar.** While a recording replays (from Replay Input, the Inspector or `play
  {input}`), a strip at the bottom of the Game view holds: **Pause** (Resume while paused), **Step**,
  **Speed** (0.25x, 0.5x, 1x, 2x, 4x, Fast Forward), **Run To** (a field taking a frame number or a
  marker name, a **Markers** menu listing the file's markers, the **Run To Frame** button),
  **Pause At Divergence** (checkbox), and "frame N/M" with the last pause's reason. Hidden for
  scripts and when nothing replays; the banner stays.
- **R26 No undo.** The bar changes the running session, not the project: nothing to undo (as Play,
  Pause and Step). Markers are written by the game's code into the recording.
- **R27 Inspector.** The `.input.json` Inspector lists the markers (name and frame, the first 50)
  below the checkpoints count.

### Agent UX (MCP, Lua, CLI)

- **R28 `play`.** `pause_at` (a frame number or a marker name) on `start` with `input` and on
  `resume` during a replay; `pause_on_divergence` (boolean, default true with `input`) on `start`.
  With `pause_at`, `start` and `resume` reply when the replay pauses (or ends, or Play ends), with
  `paused` and `next`; the run to it fast-forwards. Refused, naming the fix: without `input`
  ("pause_at needs input: play {action: \"start\", input: \"<file>\", pause_at: N}"), with a script,
  with `auto_pause` ("pause_at runs the replay to its frame: turn auto_pause off"), past the end,
  an unknown marker (R11's text). `resume` with a point behind the replay restarts the session as
  R11 does (same Play Data) and replies when it pauses there.
- **R29 `wait`.** A wait that is running when the replay pauses ends at once with `reason:
  "replay_paused"`, `replay_paused` (R7's object) and `next`.
- **R30 `next`.** "Inspect: get_entity {entity: \"<first diverged probe>\"} or screenshot; then play
  {action: \"resume\"} (or step)." (without a probe: "get_play_state / screenshot").
- **R31 `get_play_state.input.replaying`** gains `paused` (R7's object while paused there, else
  null), `pause_at`, `pause_on_divergence`, `speed`, `pauses` (count) and `markers` (the first 50
  `{frame, name}`).
- **R32 Lua stubs.** `InputRecording.marker` in `engine/core/script/binding/stubs/InputRecording.lua`;
  `perf` in `TestCaseOptions` of `stubs/Test.lua`; `docs/mcp/guide/lua-api.md` documents both.
- **R33 Guide.** `docs/mcp/guide/input.md` ("Recordings and input scripts") gains the transport,
  markers and budgets; `docs/mcp/guide/testing.md` gains budgets. No agent-guide line.
- **R34 CLI help.** `benchmark --help` lists `--input` and `--compare`.

### Data & compatibility

- **R35** New optional data only: `markers` in `.input.json` (R1), `perf` in `Test.case` options and
  results (an optional key in the results document v1 and the ledger's copies). No version bump; old
  recordings, test files and results load unchanged. A results document with `perf` read by an older
  editor ignores the key.

## 6. Design constraints & decisions

### 6.1 File

```json
{"format": "jasperengine-input", "version": 1, "kind": "recording", "start": "play", "fixed_fps": 60,
 "seed": 3141592653, "scene": "Scenes/Level1.scene", "frames": 3600,
 "events": [ ... ],
 "checkpoints": [ ... ],
 "markers": [
   {"frame": 1830, "name": "boss_start"},
   {"frame": 2400, "name": "boss_dead"}
 ]}
```

```lua
function Boss:onAwake()
    InputRecording.marker("boss_start")   -- nil, err when nothing records: harmless in a shipped game
end
```

### 6.2 Engine

```cpp
// engine/core/input/InputScript.h
struct Marker { uint32_t frame = 0; std::string name; bool operator==(const Marker&) const = default; };
struct ScriptHeader { ... std::vector<Marker> markers; };   // recordings only (R1)
inline constexpr size_t SCRIPT_MAX_MARKERS = 1000;
inline constexpr size_t MARKER_MAX_NAME = 64;
// the first marker named `name` after `afterFrame`, else the first of that name; nullptr when none
JASPERENGINE_API const Marker* findMarker(const ScriptHeader&, std::string_view name, uint32_t afterFrame);

struct PlayerHost { ...
    // after each frame's update and its checkpoint (R5, R6): the frames run so far
    std::function<void(uint64_t framesRun)> frameDone;
};

// engine/core/input/InputRecorder.h
static bool marker(const std::string& name, std::string& error);   // R3
```

- The transport's pause is decided in `frameDone`, inside the frame, so no further update runs: the
  editor holds the simulation there (`RecordInput::applyHold`) and turns the hold into the editor's
  Pause on its next tick. Pausing through the hold first is what makes the paused frame exact;
  pausing only on the next tick would let the editor's loop run another frame.
- `Engine::runFrame` calls `ScriptRunner::beforeFrame` and `afterUpdate` only when the game's events
  are not paused (R8); the editor's Step unpauses them for its frame, so a step is one replay frame.

### 6.3 Editor

```cpp
// editor/recorder/RecordInput.h
enum class ReplaySpeed : uint8_t { Quarter, Half, Normal, Double, Quadruple, FastForward };
struct TransportOptions { bool pauseOnDivergence = false; std::optional<uint32_t> pauseAt; std::string pauseMarker; };
struct PauseReport { uint32_t frame = 0; std::string reason, marker; Json differences, divergedProbes; };
// RecordInput
void prepareReplay(script, file, shotFolder, shots, TransportOptions transport = {});
bool resolvePausePoint(const std::string& frameOrMarker, uint32_t& frame, std::string& marker, std::string& error) const;
bool runTo(const std::string& frameOrMarker, std::string& error);   // R11 (forward or restart)
void setSpeed(ReplaySpeed); ReplaySpeed speed() const;
void setPauseOnDivergence(bool); bool pauseOnDivergence() const;
bool fastForwarding() const;          // App: update without drawing, unpaced (R10)
int extraUpdates() const;             // App: update-only frames before the drawn one (R9)
std::optional<PauseReport> pausedAt() const; uint64_t pauseCount() const;
```

- One transport per editor, owned by `RecordInput` (which owns the replay); `PlayTools`, the bar and
  the Inspector call it. Its decisions per editor frame (`tick`): convert a pending pause into the
  editor's Pause, pace Speed (a credit per editor frame; below one, the frame is held), restart for
  a backward Run To once Play has stopped.
- App: `renderRunningScene` runs `extraUpdates()` `Engine::systemUpdate()` calls before its
  `systemDraw`; `runHiddenGameFrame` serves Fast Forward (the hidden-frame path) without its pacing
  clock, looping updates for up to 25 ms while the replay runs and no pause is pending;
  `idleWaitSeconds` returns 0 while fast-forwarding.

### 6.4 MCP

```text
play  + pause_at?: integer | string   "Replay: pause at a frame or marker."
      + pause_on_divergence?: boolean (no text: the name says it; the handler applies true with input)
```

`play` is a core tool at its `budget.json` exception (1,677): its new bytes come first from its
description; what remains raises the exception by the measured bytes, with this spec's reason and
eval cases (`guard_replay_pause_at_marker`, `bad_replay_divergence_resume`). `wait` and
`get_play_state` change results only. No new tool.

| Situation | Text |
|---|---|
| `pause_at` without `input` on start | "pause_at needs input: play {action: \"start\", input: \"<file>\", pause_at: N}." |
| unknown marker | "No marker \"boss\" in Tests/Input/x.input.json; its markers: intro (120), boss_start (1830)." |
| past the end | "pause_at 99999 is past the recording's last frame (3600)." |
| paused (`next`) | "Inspect: get_entity {entity: \"Player\"} or screenshot; then play {action: \"resume\"} (or step)." |

### 6.5 Shared timing code

`engine/core/test/ReplayTimings.{h,cpp}` (compiled with the test runner, so the editor and
development players have it, release players do not): `timeStats(ms)` (mean, and p50/p95/p99 by
linear interpolation between ranks, as the benchmark's existing `stat`), `segmentsOf(frames,
boundaries, from, to)`, `worstFrames(frames, n)` (slowest first, ties by frame), `Budget` parse and
verdict, and `compareResults(previous, current)` for `--compare`. Pure functions: unit-tested with
made-up numbers, so no test depends on how fast the machine is.

### 6.6 Benchmark flow

`App::parseBenchmarkArgs` takes `--input` and `--compare`; `selectBenchmarkScene` uses the
recording's scene; Play starts through `RecordInput::startSession` (seed, fixed delta, hold until the
scene runs) with a start gate that keeps the replay from starting until the warm-up's frames drew;
`tickBenchmark` samples one frame per editor frame (the wall time since the previous one, labelled
with the replay frame that ran) until the replay is done, then writes the result with
`ReplayTimings`. Its existing `cpuMs`, `renderCpuMs` and `render` keep their meaning.

## 7. Acceptance criteria

Every test asserts structure, order and determinism (frame counts, segment bounds, which budget
fails), never a wall-clock threshold. Red runs are named per criterion.

- **AC1 Markers round trip.** `InputScriptFormat.MarkersRoundTripAndValidate` (core gtest,
  `engine/tests/core/input/InputScriptTest.cpp`): a recording with markers parses, writes and parses
  equal; a decreasing frame, an empty or 65-character name, 1,001 markers and markers in a script
  are refused naming the index or the rule; a file without `markers` has none; `findMarker` picks
  the first after a frame, else the first. Red: the writer without markers.
- **AC2 Recording markers.** `InputRecorderTest.MarkersCarryTheirFrame`: markers set during frames
  3 and 7 of a recording have frames 4 and 8 (frames run at the end of that frame) and reach the file;
  refused when idle and past the cap. Red: the frame taken before the frame's count.
- **AC3 Frame hook and paused runner.** `InputRecorderTest.FrameDoneSeesEveryFrameAndDivergence`: a
  recording's `frameDone` gets 1, 2, 3...; at a differing checkpoint it is called after
  `divergedAtFrame` is set. `InputFrameLoopGpu.ReplayHoldsWhileGameEventsArePaused` (core gtest
  driving `Engine::systemDraw` frames on the test GPU): with `Engine::pauseGameEvents(true)` five
  frames run no event and count no replay frame; unpaused they do. Red: the runner called while paused (R8).
- **AC4 Transport decisions.** `RecordInputTransport.*` (editor gtest,
  `editor/tests/recorder/RecordInputTest.cpp`): a pause point at frame N pauses at N with reason
  `frame` (marker: reason `marker` and its name); divergence pauses only with the option on and
  lists the diverged probes; frame 0 pauses before the first frame; Speed 0.5 runs every other
  editor frame and 4x three extra updates; a Run To behind the replay asks for a restart; unknown
  markers list the file's. Red: each against the transport with that rule removed.
- **AC5 Agent pause at a frame.** `tools/mcp/tests/test_input_recording.py::test_replay_pause_at`:
  `play {start, input, pause_at: 30}` replies paused with `paused.frame == 30`, reason `frame`,
  `get_play_state` says paused and `replaying.frame == 30`; `play step` gives 31; `play {resume,
  pause_at: "second"}` (a marker) replies paused at the marker's frame with reason `marker`; resume
  behind is refused with the restart text; an unknown marker lists the markers. Red: the base tree
  (`pause_at` unknown).
- **AC6 Pause on divergence.** Same file, `test_replay_pauses_on_divergence`: a recording made with
  Record Input whose seed is then changed diverges at its first checkpoint; `play {input}` then the
  start's `wait` ends with `reason: "replay_paused"`, `replay_paused.reason == "divergence"` at the
  first checkpoint's frame, `next` naming get_entity or screenshot and resume; with
  `pause_on_divergence: false` the replay runs to the end. Red: R6 off by default.
- **AC7 Replay bar.** Same file, `test_replay_bar`: while a recording replays, `find_ui_item` finds
  Run To Frame, Pause At Divergence, Step and Speed in the Game view; after the replay ends, none; a
  screenshot of the bar paused at a marker is PR evidence.
- **AC8 Timing maths.** `ReplayTimings.*` (core gtest, `engine/tests/core/test/ReplayTimingsTest.cpp`):
  percentiles match hand-computed values; segments split exactly at checkpoint and marker frames
  inside the measured range (labels, frame counts); worst frames come slowest first with their frame
  numbers; budgets parse and give one failure per exceeded key; `compareResults` gives deltas and
  percents and the notes for another recording, another frame count and a divergence. Red: segments
  split one frame late.
- **AC9 Budgets in the runner.** `TestRunnerCore.PerfBudgetsFailAsTheirOwnKind`: a fake host whose
  wall clock gives 10 ms per frame and 50 ms at replay frame 7: a case with `maxMs = 20` fails
  `perf_budget` naming frame 7; `p95Ms = 1000` passes; both report `perf.frames` = recording frames
  minus `warmupFrames`, and `worst_frames[0].frame == 7`; `perf` without `replay` is an option
  error. Red: the verdict skipped.
- **AC10 Budgets in the editor.** `tools/mcp/tests/test_project_tests.py::test_replay_perf_budgets`:
  a replay case with `perf = {p95Ms = 0.001}` fails with kind `perf_budget` and a `next` naming
  `pause_at` and `capture_profile`; the same with `p95Ms = 100000` passes; both results carry
  `perf.frames` equal to the recording's frames. Red: the base tree (the option unknown: error).
- **AC11 Benchmark.** `tools/mcp/tests/test_profiler.py::test_benchmark_input_segments` (CLI through
  `subprocess`, scratch project): `benchmark --input` on a 120-frame recording with markers at 40
  and 80 and a checkpoint at 60 exits 0; `input.frames == 120`, `segments` bounds are
  `[0,40) [40,60) [60,80) [80,120)` with labels, frame counts summing to 120, `worstFrames` 10
  entries sorted slowest first with frames in range; `--compare` against the first result gives
  `compare.metrics` with `frameMs.p95`; `--frames` with `--input` exits 1. Red: the base tree
  (unknown argument).
- **AC12 Docs and budgets.** `tool_budget.py --check`, `gen_tool_docs.py --check`,
  `test_tool_conventions.py`; eval cases `guard_replay_pause_at_marker` (an agent asked to look at
  the boss fight in a recording uses `pause_at` with the marker) and `bad_replay_divergence_resume`
  (an agent whose wait ended `replay_paused` inspects then resumes instead of restarting), each
  failing without its text; `tools/lua_api/tests/test_lua_api.py` with the stubs.

## 8. Dependencies & conflicts

- **Depends on** `input-recorder-and-input-scripts.md` (landed), `project-test-runner.md` (landed),
  `release-performance-and-gpu-quirks.md` (the sampler of the device route, landed).
- **Merge hotspots**: `editor/mcp/tools/PlayTools.cpp` (`play`, `wait`, `get_play_state`),
  `editor/recorder/RecordInput.*`, `editor/window/GameWindow.cpp`, `editor/App.cpp` (benchmark,
  frame loop), `engine/core/Engine.cpp` (`runFrame`), `engine/core/input/InputScript.*`,
  `engine/core/test/TestRunner.*`, `tools/mcp/budget.json`, `docs/mcp/TOOLS.md`,
  `tools/mcp/eval/cases.py`, `docs/specs/README.md` (one index row).

## 9. Risks & defaults

- **Fast-forward changes the simulation.** Default: never; every frame is a normal update at the
  fixed delta, only drawing is skipped; a game whose logic reads draw results (a render texture read
  back) may differ: the divergence check says so.
- **Pausing changes what a replay sees** (the editor's Pause holds systems). Default: the replay holds
  too (R8), so the frames after a resume are the recorded ones.
- **Editor numbers include the editor.** Default: budgets in editor runs measure the editor's whole
  frame (its UI included) and are meant as regression guards with headroom; the device route and a
  Development player's `--run-tests` measure the game alone. The docs say so.
- **Wall time on shared machines.** Default: tests never assert a measured time; budgets in projects
  are the authors' choice.
- **Markers in a long attract recording.** Default: capped at 1,000; the cap is an error from
  `marker`, the recording goes on.
- **Run To behind restarts the session.** Default: yes, a replay restarts from Play's start (no
  snapshots); Fast Forward makes it quick.

## Deviations

- **play's text paid for its new parameters.** `pause_at` and `pause_on_divergence` would have taken the
  default listing over 99,000 characters, so `play` gave up bytes of its own: the description's "waits"
  and "Script errors stop play.", the listed defaults of `frames`, `time_scale`, `fixed_fps` and `auto_pause` (the
  handler applies them as before), and shorter notes on `scene`, `keep_changes` and `data`.
  `pause_on_divergence` has no description: its name says it, and the handler applies true with
  `input`. The `play` exception went from 1,677 to the 1,671 measured.
- **The run to a point.** `play {start|resume, pause_at}` fast-forwards to the point (R10) and replies
  once the replay pauses there. `resume` with a point behind the replay restarts like the bar's Run To
  (R11, the same Play Data) instead of refusing (the review's finding 3: the agent route lost the
  session's data). `pause_on_divergence` without `input` names itself in the error.
- **AC7's widgets.** `BeginCombo` reports no item to `find_ui_item`; the bar reports the Speed combo
  itself (`IMGUI_TEST_ENGINE_ITEM_INFO`), so the test checks all four.
- **Speed is the session's.** A new replay session starts at 1x: the bar's Speed never reaches a
  later `record_game {input}`, Capture Screenshots or an agent's `play {input}`. A Run To behind keeps
  the restarted session's Speed.
- **Markers' frames wherever they are set (R3).** The engine says whether the running frame has
  counted itself yet (`Engine::isGameFrameCounted`): a marker from the input latch's callbacks (an
  action, `onButtonDown`) or a scene load at the frame's start gets the count plus one, as one from
  the update does. Frames of the editor's Pause are not a recording's frames either (they were
  stamped before): a recording paused for a while replays without them, as a replay holds through them.
- **Markers' names.** Characters are UTF-8 code points; a name of digits alone is refused (pause_at
  reads it as a frame). A marker at frame 0 is the first one on `start` (nothing ran yet). A script's
  own `markers` key stays an unknown key kept on rewrite, so old files load.
- **R8 on players.** The runner holds wherever the game's events are paused, players included: a
  player's `--input-script` stands still while `RunControl` holds the game until ready or while a
  `--screenshot` waits for GPU creation, and goes on with the next frame that runs, so its events land
  on the frames the recording had. Before, the script advanced during those held frames and its
  events piled into one window. Kept on purpose; `InputFrameLoopGpu.ReplayHoldsWhileGameEventsArePaused`
  and `MarkersBelongToTheFrameThatSetsThem` cover the mechanism (`Engine::pauseGameEvents`, which
  RunControl uses).
- **AC10's thresholds.** 0.001 ms and 100,000 ms per frame are not wall-clock budgets a machine can
  miss or meet by its speed: no frame of a real editor takes under a microsecond or over 100 s. The
  verdict's rules are AC9's, on a fake clock.
- **AC12's eval cases** are written (`tools/mcp/eval/cases.py`) but not run: the eval runs only on
  Orquester accounts the owner lends.
