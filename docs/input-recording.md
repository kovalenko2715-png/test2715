# Input recording and input scripts

The engine runs input from a file: a `.input.json` either recorded or written by hand. It goes in
through the engine's own input entry points (`Engine::system*`), so the same file behaves the same
in the editor, a desktop player, the web and a phone. The format and its rules are in
`docs/specs/input-recorder-and-input-scripts.md` (section 6.1) and `docs/mcp/guide/input.md`
("Recordings and input scripts").

## Scripts

A script lists steps that follow each other, in game frames:

```json
{"format": "jasperengine-input", "version": 1, "kind": "script", "fixed_fps": 60, "space": "safe_area",
 "events": [
   {"type": "wait", "until": "SceneManager.getActiveScene().name == 'Menu'", "frames": 600},
   {"type": "shot", "name": "01_menu"},
   {"type": "touch", "action": "tap", "target": "#play"},
   {"type": "wait", "frames": 120},
   {"type": "shot", "name": "02_game"}
 ]}
```

- Steps are `send_input` events. `ms` and `hold_ms` become frames at `fixed_fps`, rounded up.
- `wait {until}` checks a Lua condition once per frame; past `frames` (600 by default) the run fails
  naming the condition. Prefer it to fixed waits: a load that takes longer on a phone still passes.
- `shot` saves the game frame as a PNG.
- `target` taps the centre of a UI Document element (CSS selector); `safe_area` coordinates are
  0..1 of `Screen.safeArea`, so a notch does not move them.

Run one in the editor with `send_input {file: "Tests/Input/menu.input.json"}` during Play, or in a
player:

```sh
./MyGame --input-script tests/Input/menu.input.json --quit-after-input --input-shots shots/
```

The player waits for "Engine ready:", runs at the file's `fixed_fps`, logs `[input] begin`,
`[input] shot`, `[input] done` (or `[input] failed`) and exits 0, 10 when a step failed, or 11 when a
checkpoint differed with `--input-strict`. A file with `shot` steps makes the player draw offscreen
from its first frame, as `--screenshot` does, so a shot has every object the window shows; a shot that
would leave one out fails instead. Real input is ignored meanwhile unless
`--input-allow-real`. On the web the file is a content path or a same-origin URL
(`?input-script=/tests/menu.input.json&quit-after-input`), fetched before the start scene loads; a
fetch that fails exits 10 naming the URL. From the editor, `run_build {input_script, resolutions,
headless: true}` runs the last desktop build once per size and returns the shots, which land in
`Recordings/Input/<file stem>/player/<WxH>/`.

Input scripts are an engine module (`inputscripts`): Development Builds and the full player always
have them, and a release build has them when the project's scripts use `InputRecording` or
`InputReplay` (an attract mode). A release build of a project that uses neither leaves the
interpreter out: its `--input-script` logs `[input] failed` ("this build has no input scripts") and
exits 10, and those two Lua names do nothing (one warning). For store screenshots or automation,
run a Development Build.

## Record Input in the editor

The red-ringed **Record Input** button sits on the main toolbar right of Play, Pause, Step and the
Recorder's button (the command `playmode.recordInput`, also in Search and `run_command`):

- **Off**: click it before Play to arm it. **Armed** (lit): "Records from the next Play".
- **Recording**: Play runs at the Record Input frame rate with a new random seed (`math.randomseed`
  before any script's `init`), holds the game until its scene runs and records from the frame after.
  The button reads "REC 00:12 · 734 events"; click it to Stop Recording (Play goes on).
- While playing without it armed the button is disabled: stop, turn it on, press Play.

Stop Recording, or Play's stop, writes `<scene>-<yyyymmdd-hhmmss>.input.json` into `Tests/Input/` when
the project has a test root (`Tests/tests.yaml`), else `Recordings/Input/`, as one undo step; the
Console prints the path. The file is encoded off the main thread; a write that fails keeps the
recording until **Retry Saving Recording** in the button's menu (or the next recording).

The caret beside the button opens:

- **Replay Input...**: pick a file; it replays from Play's start in a new session (the recording's
  scene, seed and frame rate; a script from the frame after the scene runs). The Game view shows
  "Replaying <file> · frame N/M" and, once a checkpoint differs, where it diverged; the editor's input
  to the game is ignored meanwhile. Its `shot` steps are saved to `Recordings/Input/<file stem>/`.
- **Capture Screenshots...**: below.
- **Open Recordings Folder**.
- **Record Input Settings...**: Preferences > Play Mode > Record Input: **Frame Rate** (60),
  **Checkpoint Every** (60 frames, 0 = off) and **Probes** (up to 16 GameObject paths whose positions
  checkpoints store; empty = chosen when recording starts).

Selecting a `.input.json` in the Project window shows it in the Inspector: kind, start, scene, frame
rate, frames and game seconds, events by type, checkpoints, platform, seed and whether it was
truncated, with **Replay**, **Capture Screenshots...** and **Open As Text** (the Inspector is
read-only: edit the file as text).

## Store screenshots

**Capture Screenshots...** takes an input file whose `shot` steps name the screenshots, the
resolutions (the Game view's list as checkboxes, plus custom `WxH` sizes) and an output folder
(default `Recordings/Screenshots/<file stem>/`). **Capture** replays the file once per resolution,
each in a new session with the Game view rendered at that size, writes `<output>/<WxH>/<shot>.png`
and `<output>/input-capture.json` (per resolution: the files and the replay's divergence), shows
its progress with **Cancel**, then opens the folder. Agents do the same with `record_game {input,
format: "shots", resolutions}`; `format: "png"` or a movie records the replay's frames instead.

## Recordings

`InputRecording.start()` and `InputRecording.stop(path)` (Lua) record what reaches the game from now
into `data://`. Each event carries the update frame it arrived on; a replay applies it in the same
frame's input window. `play {action: "start", input: "<file>"}` replays a file in the editor from
the first frame the scene runs, with the file's `fixed_fps` and, for a recording that has one, its
Lua seed.

A recording made from Play's start keeps checkpoints every 60 frames: a hash of the running scenes'
transforms and the game's `InputRecording.checkpoint` values, and the positions of up to 16 probe
GameObjects. A replay compares them and reports the first frame that differs, which probes moved and
how far, and which values changed. It does not promise the same run: wall-clock reads, loads and
worker results that land on other frames, HTTP, audio-driven logic and physics across platforms all
diverge. Checkpoints compare only on the platform that recorded them.

## Markers

A game names moments of a recording while it records:

```lua
function Boss:onAwake()
    InputRecording.marker("boss_start")   -- nil, err when nothing records: harmless in a shipped game
end
```

The marker goes into the file as `{"frame": 1830, "name": "boss_start"}` in `markers` (the frames run
when the frame that set it ended, wherever in the frame it was set; 1 to 64 characters, not digits
alone, at most 1000 markers), for Record Input's
recordings and `InputRecording.start`'s alike. Replays run to them, benchmarks split their numbers
at them, and the Inspector lists them. Files without markers load as before.

## Getting to the moment: the replay bar

While a recording replays (Replay Input..., the Inspector's Replay, `play {input}`), the bottom of
the Game view holds the replay bar:

- **Pause** / **Resume** and **Step**: the editor's own Pause and Step; the replay stands still while
  Play is paused and a Step is one replay frame.
- **Speed**: 0.25x, 0.5x, 1x, 2x, 4x (game frames per editor frame, each at the recording's fixed
  delta: below 1x frames are held, above it the extra ones update without drawing) and **Fast
  Forward** (updates without drawing, as fast as the machine runs, never a larger delta).
- **Run To**: a frame number or a marker's name (the bookmark button lists the markers), then **Run
  To Frame**: the replay fast-forwards there and pauses. A point behind the replay restarts the
  session on the same Play Data (a Clean or Snapshot session starts from fresh data again) and runs
  to it (no snapshots: a replay always runs from Play's start).
- Every Speed runs the same game: only drawing is skipped, `Engine.onDraw` still runs each frame.
  Speed belongs to the replay it was set in: the next one starts at 1x.
- **Pause At Divergence** (on by default): the replay pauses at the first checkpoint that differs,
  with the banner naming what moved. Inspect it before going on: past the first difference every
  checkpoint differs.
- "frame N/M" and why it last paused (frame, marker, divergence).

Agents do the same with `play {action: "start", input, pause_at}` and `play {action: "resume",
pause_at}`, which reply paused with where and why (docs/mcp/guide/input.md). There is no timeline
and no marker editor: markers come from the game's code and the file is JSON.

While Play is paused (the editor's Pause, a player holding its game until ready or while a
`--screenshot` waits for its shaders) a replay or an input script stands still, and a recording does
not count those frames: Step runs one replay frame, and a player's script goes on with the next frame
the game runs.

## Replay benchmarks

A recording is a repeatable workload. In the editor:

```sh
jasperengine-editor benchmark --project <dir> --input Tests/Input/boss.input.json --warmup 120 --out result.json
jasperengine-editor benchmark --project <dir> --input Tests/Input/boss.input.json --out new.json --compare result.json
```

`--input` plays the recording's scene with its seed and fixed delta, VSync off and nothing pacing
frames, so every machine does the same work as fast as it can. The `--warmup` frames draw the
session held at the recording's frame 0 (shaders, pipelines and textures settle), then every
replayed frame is timed from the first input frame to the last. `result.json` adds `input` (the
file, its frames, whether its checkpoints diverged), `frameMs {mean, p50, p95, p99, max}`,
`segments` (the frames between consecutive checkpoints and markers, each with its `frameMs`) and
`worstFrames` (the 10 slowest, by recording frame: `play {input, pause_at}` takes you there).
`--compare` adds `compare` (each number's previous value, delta and percent, segment by segment)
and prints the table to stderr; it notes another recording, another length or a divergence, which
make the comparison weak. Nothing is stored between runs: keep the result files you compare.

On a device, the player route works today: a Development or release player given the recording and
the Performance sampler's summary,

```sh
./MyGame --input-script tests/Input/boss.input.json --quit-after-input --perf-summary=perf.json
```

(the web: `?input-script=tests/Input/boss.input.json&quit-after-input&perf-summary=1`, the summary
printed as `JASPERENGINE PERF: <json>`), writes gameplay percentiles (`frame_ms {p50, p90, p99, max}`,
hitches) while the recording plays. Unlike `benchmark --input` it runs paced by the display at the
file's fixed delta, so it shows where the device misses its refresh rather than how fast it could
go, and it has no segments. Fixed budgets that fail a test run go in a replay test case
(`perf = {p95Ms = 16.6}`, docs/game-tests.md), in the editor or a Development player's `--run-tests`.

## Attract mode

```lua
local demo = InputRecording.play("asset://demo/attract.input.json", { loop = true, stopOnRealInput = true })
```

The recording loops until the first real key, button or touch, which then reaches the game.
