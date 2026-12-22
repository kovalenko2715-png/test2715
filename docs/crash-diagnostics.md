# Crash and hang diagnostics

When the editor or a game dies or freezes, JasperEngine keeps evidence you can act on: a report
folder per session with the reason, the last log lines and (where the platform backend is in the
build) a backtrace and a Windows minidump; and a main-thread **hang watchdog** that turns "it
froze" into a report naming what the main thread was doing and what every job worker ran. The
design and acceptance record is `docs/specs/S28-robustness.md`.

Nothing is ever sent anywhere. A game decides what to do with its reports through a hook at the
next start (below).

## Platform status

| | Report folders, session markers, abnormal-exit detection, log tail ring | Native crash handler (crash.txt with frames, minidump) | Hang watchdog stack capture |
|---|---|---|---|
| Linux, Android | yes | alternate-stack signal handler, text report; chains to sanitizers/debuggerd | main-thread signal capture, 250 ms deadline |
| macOS, iOS | yes | alternate-stack signal handler; OS `.ips` remains authoritative | main-thread signal capture (SIGUSR2 by default), 250 ms deadline |
| Windows | yes | unhandled exceptions and CRT fatal paths; minidump/text writer started at install, WER preserved | suspended context walked on a helper; watchdog resumes within its 250 ms budget |
| Web | no files (the browser has no user folder) | the page hooks: `JASPERENGINE CRASH:` in the console, `window.jasperengine.onCrash`, the overlay | the browser owns the main thread: no watchdog |

The engine owns installation on every platform. The editor compatibility class forwards to it;
normal editor startup installs it once through `EditorDiagnostics`. Thread creation through
`thread::spawnNamed` prepares an alternate signal stack (POSIX) or stack guarantee (Windows).

Hang capture uses `SIGRTMIN+5` on Linux/Android and `SIGUSR2` on Apple. Set
`JASPERENGINE_HANG_SIGNAL` to a free signal number when another library reserves the default;
existing custom handlers are never replaced. A capture timeout disables stack capture for that
session and leaves phase and occupancy reporting active. On Windows, the faulting thread waits
at most eight seconds for the prestarted writer; a blocked DbgHelp/loader lock cannot prevent
OS exception handling. A busy DbgHelp lock yields a text report with saved PC/SP and no dump.

**The other threads (Linux desktop).** Once `crash.txt`, `log-tail.txt`, `journal.txt` and the log's
FATAL block are written, the fatal handler appends every other thread's stack to `crash.txt`: so a
heap corruption caught in one thread shows what the others (the job workers, a GPU driver's
threads) were doing, and a failure in this part loses nothing written before it. The threads come
from `/proc/self/task` through raw syscalls (the heap may be corrupt: nothing is allocated); each is
asked with `SIGRTMIN+6` to write its frames into a preallocated slot of its own (a late answer
cannot overwrite another thread's), at most 100 ms each and 1.5 s for all, well inside the eight
seconds another faulting thread waits. A thread made by `thread::spawnNamed` answers on its
alternate stack; a foreign one (Mesa's) on its own stack, where the handler only unwinds. A thread
that blocks signals (Mesa blocks them in its threads), does not answer in time, or faulted too and
waits for this report is listed without frames: with its state and, when not asked, where it
waits (`/proc/<tid>/syscall`, its PC as a frame). When a library has a handler on `SIGRTMIN+6`,
threads are listed without stacks. macOS, Android, iOS and Windows report the faulting thread
only (no `/proc`; Android's unwinder and Windows' minidump are left as they are).

`JASPERENGINE_CRASH_CORE=1` raises the POSIX core limit to its hard limit at installation.
Linux reports include `/proc/self/maps` and the core pattern (or a `coredumpctl` hint). Apple
reports record the main module UUID; use the matching dSYM and the authoritative OS `.ips`.

## The report folder

```
<root>/reports/<yyyymmddThhmmssZ>-<pid>/     one folder per session that had something to report
    crash.txt        "JasperEngine crash report v1", key: value lines, then the frames
    crash.dmp        Windows only
    log-tail.txt     the last log lines (the crash ring)
    journal.txt      the Gameplay Journal: the game's last events (crashes and hangs)
    hang-001.txt …   hang watchdog reports
    session.json     a session that ended without a report (its marker, kept)
    handled          the notice was dismissed, or a game's hook took the report
<root>/reports/<session>-user<N>/             a player's "Report a Problem" (kind user)
    user.txt         "JasperEngine user report v1", key: value lines, the tags, field.<key> lines, then note:
    device.json      the device: product, version, build_id, platform, backend, os_version, gpu, device_tier ...
    journal.txt      the Gameplay Journal when the report was made
    log-tail.txt     the last log lines (unless logTail = false)
    screenshot.jpg   the frame Crash.beginReport captured (at most 1280 px wide, 600 KiB)
<root>/sessions/<pid>.json                    this session is running
```

Kinds: `crash` (a `crash.txt`), `user` (a `user.txt`), `hang` (a `hang-NNN.txt`), else
`abnormal_exit`. An editor or engine older than the user reports lists a user folder as an
abnormal exit.

| | Root |
|---|---|
| Editor | the folder of `settings.yaml` and `editor.log` (keeps the newest 20 folders, at most 2 GiB; an unhandled folder younger than 7 days is not removed by the size limit alone) |
| Desktop game | `<user data>/crash` (keeps 5 folders, at most 50 MiB) |
| Android | the app's internal files directory, `crash/` |
| iOS | `Library/Caches/crash` |
| Web | none |

`JASPERENGINE_CRASH_REPORT_DIR` overrides the root (tests, CI).

`crash.txt` keys: `product, version, build_id, platform, backend, reason, signal | exception_code,
fault_address, thread, pc, sp, time_since_start_ms, time_utc, frame, session`, then frames as
`#N <module>+0x<offset> [<symbol>]`, then the module list. `time_utc` is when the report was
written (ISO 8601 UTC to the millisecond, `2026-12-07T09:41:05.123Z`) and `frame` the engine's
drawn frame then (0 before the first): with `time_since_start_ms` they place a report on a run's
timeline. The fatal handlers format them without allocating (`clock_gettime` / `GetSystemTimeAsFileTime`);
the frame is one relaxed atomic store a frame. A report written without a signal (the editor's lost X
display) says `stack: none (no signal: ...)` instead of frames. Readers accept v1 and ignore keys
they do not know. A Linux desktop `crash.txt` then has `threads: <count>` and per other thread
`--- thread <tid> <name> (state <R|S|D|...>)[: <why it has no frames>]`, its frames, and for one not
asked `syscall: <nr> <args> <sp> <pc>` (or `running`): grouping and the editor's signature read
the crash's frames only (up to `threads:`), `symbolicate.py` names the other threads' frames too
(`--json`: `threads`). A hang report has `stalled_ms, threshold_ms, phase, busy_scopes, time_utc,
time_since_start_ms, frame, last_frame_ms, play_state, scene, lua` (in a Lua phase),
`main_thread_cpu_ms` (the main thread's CPU time since its last beat, and whether that is computing
or waiting), on Linux `main_thread` (its state, kernel wait and whether it masks the capture signal),
`main_thread_syscall` and `main_thread_pc` (where it waits in the kernel, read from `/proc` without
its help), `stack`, and what each job thread runs (the main thread: `no job`). The editor frame
names its phases (`Frame Start`, `Scene Views`, `Main-Thread Tasks`, `Editor UI`, `Editor Render`,
`Present/Wait`), so a stall outside every busy scope still has one. A stack capture the main thread
does not answer in 250 ms is withdrawn and tried again on a later report (1, 2, 4 ... 16 reports
apart while they keep timing out), never turned off for the session.

**Sessions.** Each run writes `sessions/<pid>.json` and removes it on a clean exit. At the next
start, a marker whose process is gone means that session ended abnormally: with `crash.txt` it
crashed, with a hang report but no crash it was killed while not responding, with neither it
ended without a report (killed, out of memory, power loss); the last kind gets a folder with its
`session.json`, so it is listed too.
The editor (Linux, macOS) takes SIGTERM, SIGINT and SIGHUP as a request for that clean exit:
nothing is saved, the auto-saved copies of unsaved scenes are kept for the next open, and a second
signal while the exit runs ends the process at once.

## The editor

- **The notice.** After an abnormal session the editor shows, under the menu bar (after any
  "Recover Unsaved Changes" question), `JasperEngine closed unexpectedly last time (SIGSEGV at
  14:32). A crash report was saved.`, or "…while it was not responding (hang report saved)", or
  "…no report was saved". **Open Report**, **Show in Folder**, **Copy Report Path**, **Dismiss**
  (writes `handled`). The Console gets the same line.
- **The toast.** After the editor recovers from a stall, the footer shows `The editor was not
  responding for 7.4 s (Importing model.glb). Details saved.` for 8 s, with **Open** (at most
  one per minute). The Console gets the line too.
- **Preferences › Diagnostics**: Hang Watchdog (on), Report After (s) (3, 1–60), Interrupt
  Runaway Lua In Play After (s) (10, 0 = never), Show Crash Notice On Startup (on), **Open Crash
  Reports Folder**. They apply at OK, like every preference, and are not undo steps.

## The hang watchdog

A thread named "Hang Watchdog" polls every 250 ms. The main loop beats once per iteration
(`diag::heartbeat()`, one relaxed increment); the watchdog arms on the first beat. When the
main thread has not beaten for longer than the threshold (editor 3 s, development games 5 s, the
shutdown window 15 s) it writes `hang-NNN.txt`, prints `JASPERENGINE HANG: …` to stderr, re-reports
every 5 s while the stall lasts, and prints one "recovered after X s" line when it ends.

- **Busy scopes** raise the threshold for known long work, never silence it:
  `diag::BusyScope busy("Importing model.glb", 120'000);` (budget 0 = no limit, 16 nest, the
  report lists them outermost first). The editor marks project loading, native file dialogs
  (no limit), scene saves, Play start and stop, synchronous shader compiles.
- **Phase scopes** only label: `diag::PhaseScope phase("lua");` (a string literal). Every Lua
  call is in the `lua` phase; a report then names the running function (`lua: player.lua:12
  update`).
- **Runaway Lua (editor Play only).** Past Interrupt Runaway Lua In Play After, the watchdog
  makes the function raise `script interrupted: player.lua:12 update ran for 10.0 s without
  returning (hang watchdog)`: a script crash in the Console, and Play goes on. Games never do this.
  The limit counts the Lua call's own time (from the first poll that saw it, in the main thread's
  CPU time where the OS gives it), not the frame's stall: editor work before the call and a host
  that did not run the editor are not the script's.
- Games run the watchdog in Development Builds only (Project Settings › Player › Crash Handling).
  Mobile backgrounding pauses it.
- Environment: `JASPERENGINE_HANG_WATCHDOG=0|1`, `JASPERENGINE_HANG_WATCHDOG_MS`,
  `JASPERENGINE_HANG_WATCHDOG_SHUTDOWN_MS`.

## Games

**Project Settings › Player › Crash Handling**: Enabled (on), Include Log Tail (on), Windows Dump
Type (Small | With Heap), Hang Watchdog In Development Builds (on) and Hang Threshold (s) (5),
Web › Show Crash Overlay (on). Old projects load with these defaults (`project.yaml`
`playerCrash`, written only when changed).

**The report hook.** At the next start a game can look at what earlier sessions left:

```lua
if Crash.lastSessionEndedAbnormally() then
    Log.warn("the last session did not end cleanly")
end
Crash.setTag("level", "forest-2")          -- a key: value line of this session's crash.txt
Crash.setReportHook(function(report)       -- once per pending report, now
    -- report = {id, kind = "crash"|"hang"|"abnormal_exit", reason, time, version, product, files}
    -- ask the player first; then upload report.files with your own code
    return true                            -- true: handled, not offered again
end)
```

C++: `diag::crash::setReportHook`, `pendingReports`, `markHandled`, `lastSessionEndedAbnormally`,
`setTag` (`engine/core/diag/CrashHandler.h`).

**Privacy.** Reports hold file paths, log lines and (Windows With Heap) memory of the game. Get
the player's consent before your hook sends one anywhere. What a game writes into the Gameplay
Journal, a user report's note and its fields goes into reports too: keep player names, emails and
other personal data out of them, or clear the journal (`Journal.clear()`). None of the engine's
own journal entries name a player.

## The Gameplay Journal

A fixed-size ring of one-line game events, kept in memory and saved as `journal.txt` with every
crash report (written by the fatal handler itself), beside a hang report, and in every user
report. Events, not frames: a level start, a boss phase, a purchase, a menu opened. A crash report
then says what the player was doing, not only where the code died.

```lua
Journal.log("level.start", {name = "forest-2", seed = 42, hard = true})
local on = Journal.enabled   -- read-only: false when Gameplay Journal (KiB) is 0
Journal.getEntries(20)       -- the newest 20: {{time = 412.031, frame = 24718, kind = "level.start", text = "..."}, ...}
Journal.getText()            -- journal.txt as a report would hold it now
Journal.clear()              -- a new run of a level, a privacy reset
```

An entry is `+<seconds since start> f<frame> <kind> <key>=<value>...`, its fields sorted by key:
`+412.031 f24718 level.start hard=true name=forest-2 seed=42`. A kind is `[A-Za-z0-9_.:-]{1,48}`
(another is written as `invalid kind="..."` with one warning: a diagnostics call never raises);
at most 12 fields; strings print bare when they are `[A-Za-z0-9_.:/+-]+`, else quoted; an entry
longer than 256 bytes ends in `~`. `journal.txt` is `JasperEngine journal v1`, then `product`,
`version`, `session`, `started`, `capacity`, `dropped` lines, `---` and the entries oldest first.

**Project Settings › Player › Crash Handling › Gameplay Journal (KiB)** (32, 0–256; 0 turns it
off and allocates nothing) and **Journal Engine Events** (on): the engine's own entries,
`engine.start` (version, backend, gpu, tier), `engine.scene_loaded` (name, ms),
`engine.scene_unloaded`, `engine.pause`, `engine.resume` (after_s), `engine.focus`,
`engine.low_memory`, `engine.thermal`, `engine.tier` (tier, source), `engine.guard_recovered`,
`engine.user_report` (id), and in the editor `engine.play` (state start, pause, resume, stop). The
editor keeps 64 KiB, and its Console shows every entry in the `journal` category (pick it in the
**Category** menu; `read_console categories: ["journal"]`).

A write costs about what a log line's copy does (≤ 250 ns with four fields, no allocation); the
journal is separate from the log tail, so a log storm does not push the game's events out.
C++: `diag::journal::log(kind, fields)` (`engine/core/diag/Journal.h`), any thread.

## Report a Problem

A game's own "Report a Problem" form, with what the engine gives it: a screenshot of the frame the
player saw, the journal, the log tail and the device, written as a report folder of kind `user`.
The engine never sends it: the game uploads the files with `Http` after asking the player.

```lua
-- the pause menu's button: capture first, then open the form (so the form is not in the image)
Crash.beginReport(function(ok, err)      -- ok: a screenshot is in the draft
    openReportForm()
end)
-- the form's Send
local report, err = Crash.createReport{note = text, category = "gameplay", fields = {level = "forest-2"}}
if report then
    Http.post(url, Crash.readReportFile(report.id, "user.txt"), function(response)
        if response.ok then Crash.markHandled(report.id) end   -- else offered again at the next start
    end)
end
Crash.cancelReport()                     -- the form's Cancel
```

- `Crash.beginReport(fn [, {maxWidth, maxBytes}])` draws the next frame offscreen and reads it
  (nothing is drawn offscreen otherwise); while shaders or pipelines are still being made, it reads
  a later frame, for up to 30 frames, then `fn(false, "screenshot_unavailable: shaders still
  building")`. A job scales it to at most 1280 px wide and encodes a JPEG at quality 80, then 70,
  60, 50, 40 until it fits 600 KiB (else once at half the width, else no screenshot,
  `screenshot_too_large`); the web encodes on the main thread in the frame after.
- `Crash.createReport{note, category, fields, screenshot, logTail, done}` writes
  `<session>-user<N>/` and returns the report table (`kind = "user"`, `category`); with `done`,
  the files are written on a job and `done(report, err)` runs on the main thread after. `note` is
  required (at most 4000 bytes), `category` is `[a-z0-9_]{1,32}` (`other`), at most 16 fields.
- At most 3 unhandled user reports: a 4th returns `nil, "too_many_pending: upload a report or
  Crash.markHandled(id) first"`. They count in the folder retention.
- A user report is not pending in the session that made it; at the next start an unhandled one is
  offered to `Crash.setReportHook` (`kind = "user"`): a draft kept until it was sent.
- `Crash.readReportFile(id, name)` returns a report file's bytes (at most 8 MiB), else `nil,
  "not_found"`.
- **Web**: no folders; user reports live in memory for the session (same limit, `markHandled`
  frees one) and do not survive a reload: upload at once.

**Development builds** also take `JASPERENGINE_DEBUG_CRASH=<mode>[@<frame>]` (segv, abort,
terminate, stack_overflow, worker_segv, fpe, pure_call, hang; without a frame: 30 frames after
every scene loaded) and on the web `?jasperengine_debug_crash=<mode>[@<frame>]`, to check the
whole path once.

## The web

`engine/platform/emscripten/crash_pre.js` is linked with `--pre-js`, so custom page shells keep
it. The first fatal event (an abort, an uncaught error, an unhandled rejection) logs
`JASPERENGINE CRASH: <message>`, the stack and the last 200 console lines with `console.error`,
calls `window.jasperengine.onCrash(report)` when the page defines it (`report = {message, stack,
logTail, buildHash, product, userAgent, time, journal}`, `journal` being `journal.txt`'s text read
from the Gameplay Journal's ring in the wasm heap, also logged after the log tail), and shows "The
game stopped working. [Reload]" unless Show Crash Overlay is off.

## Symbolication

```sh
python3 -I tools/crash/symbolicate.py <report folder or crash.txt> --binary-dir <the build> [--symbols <symbols dir>]
```

POSIX fatal handlers keep raw module offsets and the saved fault PC. They skip the reporting
handler and signal trampoline by locating the interrupted PC in the captured unwind. If that
boundary cannot be found, only the saved PC is retained. Symbol names are resolved **after the
crash**, so the fatal path never calls `dladdr` or a symbol loader. The raw maps copy also places
frames from libraries loaded after installation.

Another faulting thread waits up to eight seconds for the first report to finish before chaining
to its previous handler. A recursive fault on the reporting thread (or Windows writer) terminates
immediately; a damaged reporter cannot wait for itself. Windows obtains the faulting thread's
name with dynamically resolved `GetThreadDescription`, or writes `unknown` when unavailable.

It names each frame with `llvm-symbolizer` (else `addr2line`, `atos` on macOS) against the
module (from `--binary-dir`, the S30 layout `symbols/<platform>/<build_id>/`, or the path the
report lists), maps web frames with the emscripten symbol map (`--symbol-map`), and for a Windows
report prints the steps: `cdb -z crash.dmp -y <symbols> -c "!analyze -v; .ecxr; k; q"`, or open the
`.dmp` in Visual Studio with the symbol path set. Keep the symbols of every build you ship
(`build_id` matches the binary: ELF build id, Mach-O UUID as `dwarfdump --uuid` prints it, the
PDB GUID and age).

## Grouping reports

Many report folders (a game's, pulled from testers' devices, or the editor's) are merged into
groups of the same problem. A report's **signature** is:

| Kind | Signature |
|---|---|
| crash | `crash`, the signal or exception (`SIGSEGV`, `EXCEPTION_ACCESS_VIOLATION`, `abort`, `terminate`), and the first 3 frames of the game's executable or `libjasperengine*` (else of any module) |
| hang | `hang`, the phase, the innermost busy scope, and the stack's first 3 frames as above |
| user | `user` and the category |
| abnormal_exit | `abnormal_exit` |

Frames resolved to `abort`, `raise`, `__pthread_kill*`, `std::terminate`, `__cxa_*`,
`jasperengine::diag::*` or `jasperengine::CrashGuard*` are skipped. A frame is its short name
(`std::vector<int>::push_back(int const&)` is `std::vector::push_back`, a lambda
`game::World::tick::<lambda>`), else `<module>+0x<offset>`. A frame without a name holds only
within one build, so such a group also keys on the build id and is marked **unresolved**: add
symbols. Each group has its count, versions, platforms, first and last seen, and its reports.

```sh
python3 -I tools/crash/symbolicate.py --group <folder> [--symbols <dir>]... [--binary-dir <dir>]... \
    [--by version|platform] [--kinds crash,hang,abnormal_exit,user] [--since 2026-11-01] [--json] [--top N]
```

`<folder>` is searched to depth 3 for report folders (a folder holding `crash.txt`, `hang-*.txt`,
`user.txt` or `session.json`). Each group prints its count, signature, versions, platforms, first
and last seen, up to 3 example folders and the newest report's top frames; `--by` splits groups by
version or platform. `--symbols` takes any tree (S28's `<platform>/<build_id>/`, a release's
`symbols/` from `publish prepare`): its ELF and Mach-O files are indexed by build id, and a frame
is named only from a file whose build id is the report's. A file of another build is never used,
even under the same name. One symbolizer runs per module file. Exit 0 when a report was read, 1
when none, 2 on a bad argument.

The editor groups the same way without a symbolizer (names only where the report has them, as
Windows reports do): **Window > Analysis > Crash Reports** shows the editor's reports or a game's
(**Open Folder...**, remembered per project), one row per report or per group (**Group
Similar**), filtered by **Kinds** and a search, with the selected report's Report, Journal, Log
Tail, Device and Screenshot. **Mark Handled** writes `handled` (a group: every report in it);
**Copy Symbolicate Command** copies the command above for the selection, with the **Symbols
Folder...** chosen there. Both follow the cases of `tools/crash/fixtures/group/expected.json`.

## GPU crashes: the draw range check

A crash inside the graphics driver (a fault in its code, a device lost, garbage triangles) can come
from a draw that reads past a buffer: more vertices, indices or instances than the bound buffers
hold, an upload larger than its buffer or image, a skinned vertex naming a joint past its palette, a
uniform block applied shorter than the shader declares it. The draw range check finds those before
the driver sees them. It is a build option, off by default; off, none of it is compiled.

```bash
# the editor and the unit tests (tools/build.sh passes the variable into the image)
JASPERENGINE_DRAW_RANGE_CHECK=ON tools/build.sh linux
# a game the editor builds with Compile: set it in the editor's environment; the engine must be
# compiled from source (not the prebuilt engine library): the configure prints
# "-- JasperEngine: draw range check ON"
JASPERENGINE_DRAW_RANGE_CHECK=ON jasperengine-editor ...
```

The build records each buffer's size and index bytes, each pipeline's vertex layout and each image's
size through sokol's trace hooks, and checks every draw and upload against them. What it writes
(the log; on Android also logcat, at once, so a process that dies on the next call still leaves it):

- `Draw range check: on` at start: the option is compiled in.
- `[DrawRangeCheck] #n ...`: a violation, with the buffer and pipeline labels, the slot's inputs
  and the pipeline's whole layout, the pass and the entity (and model file) drawn last. The first
  8 in full, then a count. `SystemRender::getDrawRangeViolations()` counts them all.
- `[DrawRangeCheck] scene '<name>' 2 s into the load: ...` and `... when the load stalled: ...`:
  the first 40 resources not loaded yet, each with its load state.
- A heartbeat line a second: frames, draws and violations so far (how far a crashing run got).

`JASPERENGINE_DRAW_RANGE_SKIP=1` at run time skips each violating draw: whether the crash goes with
it. The check costs a hash lookup per draw and a copy of every index buffer: a diagnostic build,
not a shipping one.

## Agents (MCP)

The `diagnostics` tool group: `get_editor_health` (answered off the main thread, so it replies
while the editor is hung), `get_crash_reports`, `dismiss_crash_notice`, `set_hang_watchdog`,
`debug_crash` (refused unless the editor started with `--allow-debug-crash` or
`JASPERENGINE_ALLOW_DEBUG_CRASH=1`). `get_crash_reports` reads a game's reports with `folder`,
filters `kinds`, inlines `files` and returns groups with `group: true`. `run_build` adds `crash_report` when the player printed a
`JASPERENGINE CRASH:` line. See `jasper://docs/crash-diagnostics`.

## Budgets

`je-bench-diag` (built with the core tests) measures what the diagnostics cost a running
program, gated by `tools/perf/check_bench.py` against `tools/perf/bench-thresholds.json`: the
heartbeat (≤ 5 ns), a 120-byte crash-ring write (≤ 150 ns), the install (≤ 3 ms), the idle
watchdog thread (≤ 0.1 % of one core) and a Gameplay Journal entry with four fields (≤ 250 ns).
The core tests' `CrashUserBench` prints a user report's write (≤ 10 ms), its capture's main-thread
share (≤ 2 ms) and its encode at 1920x1080 (≤ 60 ms); `JournalBench` the journal write; both
enforce them with `JASPER_TEST_PERF_SLACK`. Run it on a quiet machine:

```bash
tools/build.sh exec linux bash -c 'cmake -S engine -B build/linux/bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DJASPERENGINE_TESTS=ON \
    && cmake --build build/linux/bench --target je-bench-diag \
    && build/linux/bench/tests/core/je-bench-diag --json build/linux/bench/diag.json \
    && python3 tools/perf/check_bench.py build/linux/bench/diag.json'
```
