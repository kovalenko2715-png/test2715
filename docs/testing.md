# Testing JasperEngine

Every change ships with tests, and every suite runs the same way on any machine: inside the Docker images under `docker/`, through `tools/build.sh`. This page lists
the suites, how to run them, where a new test goes, and the rules that keep a green run honest.
The design and acceptance record is `docs/specs/S02-build-ci-tests.md`.

## The suites

| Suite | What it covers | Run it | Results |
|---|---|---|---|
| `jasperengine-core-tests` | engine code (`engine/core`, `engine/renders`) against the static engine: ECS, math, registry, shaders, render state, utilities, the job system, allocators, asset I/O, the pose animation core (`pose/`) and the animation clips core (`animation/`: clip IO, sampling, binding, the clip pool and the Animation Player, on a temporary asset root around each of its tests); `*Gpu` suites render into a headless device | `tools/build.sh unit-tests` | `build/test-results/core.xml` |
| `jasperengine-editor-tests` | editor logic (`editor/`): scene serialization (`Stream`), undo (`CommandHistory`, the S24 suites `CommandHistoryTests`, `UndoTimelineTests`, `PrefabUndoTests`, `PlayChangeReviewTests`, `CommandHistoryBench`), the asset database, Physics Placement, FBX import, texture synthesis, the Pose Animation window's logic and templates (`pose/`), animation clip documents, the clip controller, Record and the converters (`animation/`); and in `editor/tests/engine/` engine code driven through the editor's shared engine (physics sync and shapes, placement worlds, convex decomposition, actions, shader and texture keys, water, terrain) | `tools/build.sh unit-tests` | `build/test-results/editor.xml` |
| `jasperengine-htmlui-tests` | the HTML/CSS UI, with its golden images | `tools/build.sh htmlui-tests` (`HTMLUI_BACKEND=vulkan`) | `build/test-results/htmlui-<backend>.xml` |
| `jasperengine-htmlui-editor-tests` | the HTML UI importers against a local HTTP fixture server | `tools/build.sh htmlui-editor-tests` | `build/test-results/htmlui-editor.xml` |
| MCP tests | the editor's MCP server, driven like an agent (`tools/mcp/tests/test_*.py`) | `tools/build.sh linux`, then `tools/build.sh mcp-tests -j 2` | `build/test-results/mcp.json` |
| Benchmarks | the job system's and the allocators' budgets (S06 R23-R26): `je-bench-jobs`, `je-bench-memory`, gated by `tools/perf/check_bench.py` against `tools/perf/bench-thresholds.json` | `docs/jobs-memory.md` (on an otherwise idle machine) | their `--json` files |
| Foliage (T5) | placement, cull, tree store, rules (`Foliage*`, `TreeStore*`: core CPU), the system (`FoliageSystemCore`, `FoliageTreesCore`, `FoliageRuntime`), the draws (`FoliageGpu`: goldens in `engine/tests/core/render/golden/foliage_*`), `je-bench-foliage`, `tools/mcp/tests/test_foliage*.py`; `docs/specs/checklists/T5.md` by hand | `UNIT_SUITE=core UNIT_TEST_ARGS=--gtest_filter='Foliage*:TreeStore*' tools/build.sh unit-tests`; `MCP_SUITE=all tools/build.sh mcp-tests -k foliage -j 2` | `docs/perf/foliage.md` |
| Terrain budgets (T1) | the stamps, whole-map ops, queries, refit and runtime edits (`je-bench-terrain`, gated by `tools/perf/check_bench.py`), the delta step (`TerrainDeltaBench`: editor, budgets under `JASPER_TEST_PERF_SLACK`), the player's growth (`tools/perf/terrain_size.py`); pen tablets by hand, `docs/specs/checklists/T1.md` | `cmake --build <core-tests tree> --target je-bench-terrain`, run it with `--json`, then `check_bench.py`; `UNIT_SUITE=editor UNIT_TEST_ARGS=--gtest_filter='TerrainDeltaBench.*' tools/build.sh unit-tests` | `docs/perf/terrain.md` |
| Animator benchmark on WebAssembly | `je-bench-anim` under node in the web image, with and without `-msimd128` (S77 R11); `tools/perf/check_bench.py` gates the owner's budgets as `je-bench-anim-wasm` | `tools/perf/bench-anim-wasm.sh`, results read in `docs/perf/animator.md` | `build/test-results/anim-wasm/` |
| Smoke test | export, build and run a project, then open it in the editor; screenshots | `tools/smoke-test.sh tools/fixtures/post-processing` | `build/smoke/` |
| Upgrade from origin/main | a game an origin/main editor made (`tools/test-projects/upgrade-from-main`) opened, migrated, played, exported for Linux and the web in this editor, against the old editor's transcripts ([upgrading-from-main.md](upgrading-from-main.md)) | `tools/build.sh linux`, then `tools/ci/upgrade_from_main/check.sh` (the editor part also in the MCP suite: `test_upgrade_from_main.py`) | `build/upgrade-from-main/check/report.md` |
| Web gate | the web build in headless Chrome (WebGL2 on SwiftShader) | `tools/build.sh web`, then `tools/build.sh web-gate` | `build/test-results/web/` |
| Android render gate | an APK on the Android emulator: logcat, GLES errors, and the screen against goldens (a lit 3D scene, 2D/UI, HTML UI) | `ANDROID_PROJECT=render-gate ANDROID_ABIS=x86_64 tools/build.sh android`, then `tools/android-emulator-test.sh` (below; KVM servers A and C) | `build/android-emulator/<scene>/` |
| Crash diagnostics | the crash handler's report folders, sessions, hook and ring, the hang watchdog (`HangWatchdog.*`, `Crash*` in `jasperengine-core-tests`, which start `jasperengine-crash-test`, `engine/tests/crash/CrashTestMain.cpp`), the symbolication tool, the web crash hooks | `tools/build.sh unit-tests`; `UNIT_CTEST=crash UNIT_SUITE=core tools/build.sh unit-tests` (the child-process ctests, below); `WEB_PROJECT=crash-diagnostics tools/build.sh web`, then `GATE=crash-diagnostics tools/build.sh web-gate` | as above |
| Android packaging | what Build makes for Android, run for real: APK and App Bundle from the prebuilt player, the bundletool download (real URL), the debug and release keys, wrong passwords, `publish prepare`, then both installed on the emulator and their screens compared with the golden | `tools/ci/android_packaging.sh` (needs `tools/build.sh linux`, the Android player; KVM: server A) | `build/android-packaging/` |
| iOS packaging | what Build makes for iOS on a Mac: the Xcode project through `xcodebuild`, installed and launched on a simulator device of its own (no window), a device build as far as signing, the IPA path without a developer account, `publish prepare` | `tools/ci/ios_packaging.sh` (needs the editor on a Mac with Xcode, `tools/players/ios_player.sh`; `IOS_PACKAGING_GOLDEN=1` compares the screen with `tools/fixtures/unified-lighting/golden/ios/screen.png`, from an iPhone 17 simulator) | `build/ios-packaging/` |
| Tool checks | the shader lint, the CI scripts' own tests, the presets, the HTML UI golden ledger, the exported projects' `jasperengine.py`, C++ scripts linking Box2D and Jolt (run it on Windows and macOS by hand: nothing else checks those), the Android Gradle files | `python3 tools/ci/test_check_shader_lod.py` (with `python3 tools/check_shader_lod.py`: no implicit derivatives in a shader loop with a per-fragment exit or branch), `python3 tools/ci/test_gtest_gate.py`, `python3 -I tools/ci/test_pr_evidence.py`, `python3 tools/ci/test_smoke_jit_hangs.py`, `python3 tools/ci/test_android_screen_check.py`, `python3 tools/ci/test_check_notices.py`, `python3 tools/ci/test_jasperengine_py.py`, `python3 tools/ci/check-script-physics-link.py <editor>`, `python3 tools/ci/test_check_gradle_warnings.py` (and `tools/build.sh android` runs `check_gradle_warnings.py` on its Gradle log: a deprecation in our Gradle files fails the build), `python3 tools/ci/test_check_golden_ledger.py`, `python3 tools/htmlui/check_golden_ledger.py`, `python3 tools/check-editor-modals.py` (`--self-test`), `tools/build.sh exec linux tools/ci/check-presets.sh`, `python3 tools/procmat/test_import_mm_nodes.py` (S90's node importer: licences, the deny-list, what is data) | stdout |

The only host requirement is Docker. Builds go to `build/<target>/`, a ccache shared by every
worktree of a checkout makes rebuilds cheap.
Each image is tagged `jasperengine/<target>-build:<hash>`, the first 12 hex digits of a sha256 over
its Dockerfile and what that COPYs or ADDs from `docker/`; `:latest` names the newest build.
Worktrees with different Dockerfiles therefore keep one image each instead of retagging one name
back and forth (a rebuild on every switch, and an untagged image that `docker image prune` deletes
under a job still running it by id). The containers run the image by id.

### Unit tests: `tools/build.sh unit-tests`

Builds `jasperengine-core-tests` in the standalone engine tree (`build/linux/core-tests`, preset
`engine-linux-tests`, RelWithDebInfo) and `jasperengine-editor-tests` in the editor tree
(`build/linux/editor-tests`, preset `linux-ci`), runs both under Xvfb, and puts each result
through the gate (below). The test targets start their X server with `tools/with-xvfb.sh`, not
`xvfb-run`: xvfb-run waits forever when Xvfb signals ready before its `wait` starts (a loaded
builder), whereas the helper reads the display from `Xvfb -displayfd` within `XVFB_TIMEOUT`
seconds (30). An unfiltered run must execute at least 300 core and 150 editor tests,
with none skipped.

```sh
tools/build.sh unit-tests                                   # both binaries
UNIT_SUITE=core tools/build.sh unit-tests                   # one of them (core or editor)
UNIT_TEST_ARGS='--gtest_filter=Matrix4.*' tools/build.sh unit-tests
GRAPHIC_BACKEND=vulkan UNIT_SUITE=core tools/build.sh unit-tests   # GPU suites on lavapipe
GRAPHIC_BACKEND=gles3 UNIT_SUITE=core tools/build.sh unit-tests    # GPU suites in an OpenGL ES 3.2 context (llvmpipe, linux-backends image)
WERROR=1 tools/build.sh unit-tests
RUN=0 tools/build.sh unit-tests                             # build only
UNIT_SHARD=1/2 UNIT_SUITE=editor tools/build.sh unit-tests  # shard 1 of 2 of the selected tests
UNIT_PROCESSES=6 tools/build.sh unit-tests                  # each binary in 6 processes, one after another
UNIT_BUILD_PART=1/2 UNIT_SUITE=editor tools/build.sh unit-tests  # compile part 1 of 2 of the objects, then stop
UNIT_CTEST=crash UNIT_SUITE=core tools/build.sh unit-tests  # then the core tree's ctests labelled crash (below)
```

`UNIT_SHARD=K/N` runs whole suites, balanced by test count, out of what the filter selects (the filter
minus the other shards' suites; single tests when there are fewer suites than shards, all of them in
every shard when there are fewer tests), so no shard runs nothing; an unfiltered shard must reach its
share of the counts above. `UNIT_PROCESSES=N` runs each binary's tests as N such shards, one process
after another, each with its own `<result>-<k>.xml` (the nightly's TSan lane: its runtime keeps
everything a process ever allocated and every stack it recorded, so one process over the whole editor
suite reached 15 GB where none of the suite needs more than 1.7 GB without TSan).
With `UNIT_PROCESSES` or `UNIT_PARALLEL` (and `HTMLUI_PARALLEL`), each process's output prints when that
process ends, and a process still running after `UNIT_TIMEOUT` seconds (`HTMLUI_TIMEOUT`; default 3600,
7200 with `SANITIZE`, over three times the longest CI ran; `0`: no limit) is stopped and fails the run:
`unit_split: shard <k>/<n> stopped after <s> s in <test>` names the test it was in, after its threads'
stacks (gdb's; where there is no gdb, as in the Linux image, each thread's name, state and kernel wait).
`UNIT_BUILD_PART=K/N` compiles every Nth object of the binary's compile
steps (`ninja -t commands`, sorted), the same part in every tree of one configure, through
`unit-part.ninja`: `build.ninja` without the libraries and executables CMake makes compiles and code
generators wait for (order-only), so a part links nothing. CI's editor parts share them through ccache
(below, "CI"). Both are `tools/ci/unit_split.py`
(`python3 -I tools/ci/test_unit_split.py`).

The binaries also register with CTest (`ctest --preset linux-ci` in an IDE build), labelled
`unit`, `gpu` and `slow` by suite name.

Picking (S26): `JASPER_PICK_SIMD=scalar|avx2|neon` forces the mesh BVH's slab test path; `MeshPose.MatchesGpuSkinning` is a GPU suite (the
CPU pose against the skinned shaders, glcore and Vulkan). `JASPER_PICK_BUILD_DELAY_MS=<ms>` holds
every background mesh BVH build pending that long (the wait runs on a blocking thread, so it holds no
Background gate slot other loads queue for). With `JASPER_PICK_BUILD_DELAY_MS=until-wait`, only
a blocking ray can claim the queued build. The MCP tests use this for the Scene view's waiting
click and refused drop (`tools/mcp/tests/test_scene_view*.py`).
`JASPER_TEXTURE_LOAD_DELAY_MS=<ms>` holds every async texture decode that long: a screenshot must
then wait for the texture, never show its stand-in (`tools/mcp/tests/test_screenshot_waits.py`).
`JASPER_TEST_CAPTURE_LOAD_LIMIT_MS=<ms>` replaces the 30 s a contact sheet capture waits for its target's
sprites and models to load before it fails naming them (same test).
`JASPER_COVERED_FRAMES=none|fixed` turns the creation budget of frames under a held screen transition cover off, or
keeps its 50 ms floor alone (the adaptive budget by default; spec S32 deviation 8), for
`ScreenTransitionGpu.DISABLED_BenchAHiddenLoadOfManyPrograms` (with `JASPER_ASYNC_SHADERS=deferred MESA_SHADER_CACHE_DISABLE=true`,
`JASPER_COVER_BENCH_PROGRAMS=<n>`, 300 by default, and `JASPER_COVER_BENCH_LAYERS=<n>` screen-filling transparent layers at
1920x1080 for a slow raster); `JASPER_ASYNC_SHADERS_PUBLISH_MS=<ms>` makes each publish of a deferred program take that
long, as a driver that compiles when the link status is read.
`JASPER_SHADER_LIST_SYNC_MS=<ms>` is the time `get_build_info` may read closed scenes before it hands
the rest to a job; 0 always hands them over (`tools/mcp/tests/test_shader_lists.py`).
`JASPER_SHADER_LIST_WRITE_HOLD_FILE=<path>` holds the write of that cache while the file exists, up to 20 s (same test).
`JASPER_TEST_RECORDER_FAIL=<list>` forces Recorder failures (`editor/recorder/RecorderSettings.h`): `audio@N`,
`audio-header`, `video@N`, `encoder-kill@N`, `mux`, `png@N`, `publish` (they read as a full disk),
`hold-limit=<ms>` (the wait for a frame's loads), `stall-limit=<ms>` (the wait for a game frame) and `free=<MB>`
(the free space seen); read once per
recording, nothing when unset (`tools/mcp/tests/test_recorder_integrity.py`).
`JASPER_MESH_LOAD_HOLD_FILE=<path>` holds the first load (the binding) of the meshes of a scene that
loaded a model in the background while that file exists, so what else loads the same model meanwhile
(a Project window thumbnail's preview) comes first (`tools/mcp/tests/test_model_texture_bind.py`).
`JASPER_TEST_MCP_LOG_MAX_BYTES=<bytes>` lowers the MCP call log's 16 MB rotation size (`test_call_log` in `tools/mcp/tests/test_protocol.py`).
`JASPER_TEST_MATERIAL_THUMBNAIL_STUCK=<project-relative file>` keeps a material thumbnail loading while that file exists (`test_material_thumbnail.py`).
`JASPER_TEST_JOB_HOLD=<project-relative file>` keeps a VAT bake, a texture synthesis and a sprite atlas build from finishing while that file exists, so a test cancels one or outlasts a timeout on any machine (`test_bake_vertex_animation.py`, `test_synthesize_texture_tool.py`, `test_sprite_atlas.py`).
`JASPER_TEST_TRANSITION_TWIN_SKEW=<coverage>` shifts the CPU evaluation a transition capture's `transition_edges` compares the frames with, for the lint's red path (`tools/mcp/tests/test_contact_sheet.py`).
`JASPER_TEST_STAGING_HOLD=<path>` holds a Project Hub import or template copy with part of its files in
its staging folder while that file exists, after creating `<path>.held`: the tests kill the editor
there (`CrashLeftovers.*` in `editor/tests/hub/HubTest.cpp`, `tools/mcp/tests/test_crash_leftovers.py`).
`JASPER_UI_LAYOUT_AUDIT=<file>` has the editor write, each time they change, the layout findings of its last frame
(`editor/util/UiLayoutAudit.h`): text drawn over other text, text cut off by its box and labels wider than their
widget, read from the frame's glyphs and ImGui's label hooks; a UI sweep opens each surface at several UI scales and
window sizes and reads them (`UiLayoutAudit.*` in `editor/tests/util/UiLayoutAuditTest.cpp`).

### HTML UI, MCP, smoke, web

- `tools/build.sh htmlui-tests`: about 3,300 tests, 74 of them skipped on purpose (the gate allows
  exactly those). `HTMLUI_TEST_ARGS` filters, `JASPER_HTMLUI_PERF_SLACK` relaxes the performance
  targets on a loaded host; `MarkdownHtml.Perf20KB` and the CPU budgets of `HtmlUIRenderPerf.B1Examples`
  and `GatherCost` are enforced only when it is set (below, Writing load-robust tests). CI's htmlui
  lanes set it to 3 and build with `WERROR=1`: run `JASPER_HTMLUI_PERF_SLACK=3 WERROR=1 tools/build.sh htmlui-tests`
  to see what they see.
- The HTML UI rendering suites of S16 (`docs/specs/S16-ui-render-text.md`): `RenderBatch.*`,
  `RenderClip.*`, `RenderPrimitive.*`, `TextSharpness.*`, `TestFontEngine.AtlasBudget*` and, in
  Release builds, the benchmark `HtmlUIRenderPerf.*` (`fixtures/bench/`; results in
  `build/linux/htmlui-render-bench[-vulkan].json`, the table in `docs/html-ui/render-benchmark.md`;
  its timings are judged on an otherwise idle machine). Changed HTML UI goldens need a row in
  `docs/html-ui/goldens-S16.md`: `python3 tools/htmlui/check_golden_ledger.py` (tested by
  `tools/ci/test_check_golden_ledger.py`) fails on a changed golden without one and on any change
  of a Chromium reference (`golden/browser/**`).
- `tools/build.sh mcp-tests` runs `tools/mcp/run-tests.sh` in the Linux image against
  `build/linux/editor-install`. `MCP_SUITE=ci` (the default) runs the files that declare
  `CI = True` (`tools/ci/check-mcp-ci-suite.py`, run by check-changed: every file is classified,
  docs/mcp/README.md); `MCP_SUITE=all` runs every file and needs the default fixture project, which is
  not in git: `JASPER_FIXTURE`, else `build/fixture-unity` of the checkout or the main checkout,
  else `~/je/fixture-unity` (the build servers' copy), mounted at `/fixture`. The harness looks in
  the same places (`harness.default_fixture()`); without a fixture, the tests that need it skip
  and say where they looked. `MCP_SUITE=all` first builds the mesh-raycast web test project
  (`build/web-mesh-raycast`, the web image; up to date after the first time) for
  `test_mesh_raycast.py`'s web latency gate. The Linux image carries the suite's test tools
  (lua-language-server, clangd, FFmpeg with AV1, chrome-headless-shell), so none of their tests
  skips there. See `docs/mcp/README.md` for writing MCP tests. A project the harness creates
  (`Editor(create=True)`) keeps the flat layout the tests are written against, its assets and
  scripts at its root: the harness sets `JASPER_TEST_FLAT_NEW_PROJECT=1` unless the test passes
  `env={"JASPER_TEST_FLAT_NEW_PROJECT": "0"}`, which gives a new project's real layout (`assets/`,
  `scripts/`, `test_asset_stripping.py`).
  No test editor asks GitHub for a newer nightly: the harness sets `JASPER_NO_UPDATE_CHECK=1`, and
  `tools/build.sh` sets it in every container (and a CI runner's `CI` stops it too);
  `test_update_notice.py` turns the check on with a recorded answer (`JASPER_UPDATE_CHECK_RESPONSE`).
- `test_audio_meter.py` takes no editor: it compiles `engine/tests/core/audio/AudioMeterProbe.cpp` with
  `AudioMeter.cpp` and `TruePeak.cpp` alone (so it needs a C++ compiler; FFmpeg decodes the fixtures)
  and compares the meter with pyloudnorm (`uv run --with`, pinned in the test).
- An MCP test asserts behaviour; a wall-clock budget (a CLI start in 300 ms, a reload frame under
  16 ms, ...) goes through `harness.over_budget(what, measures, budget)`, which prints a `[bench]`
  line and fails only when `JASPER_MCP_PERF_SLACK` is set: a shared build server's load alone
  misses those budgets. The benchmark run enforces them on a quiet machine, with nothing else running:
  `JASPER_MCP_PERF_SLACK=1 tools/build.sh mcp-tests tools/mcp/tests/test_call_cli.py
  tools/mcp/tests/test_hot_reload.py tools/mcp/tests/test_checks.py`.
- Compiled and prebuilt game builds: see the next section.
- With `-j N` the runner starts the longest files first. It orders them by each file's wall time
  in the last unfiltered run (`build/test-results/mcp-file-seconds.json`); files with no time yet
  go first. So no long file starts last and alone. Each file has its own process, editor and
  scratch directory, so the order changes nothing a test sees.
- `SMOKE_METHOD=build SMOKE_PLAY=1 tools/smoke-test.sh tools/fixtures/title3d-fixed`: a Compile build with only the engine modules the project needs (`jasperengine-editor build --method compile`): a fixed-text Realtime 3D title without the mesher, checked against the editor's frame.
- `tools/smoke-test.sh <project>`: see its header. It also checks that the exported project
  configures as a user's game does: no presets file, no warnings as errors, no sanitizer.
  A hang watchdog report fails it, with one exception: on a project's first editor open, when every
  report's stack is llvmpipe's JIT inside a draw (`tools/ci/smoke_jit_hangs.py`), it opens the editor
  again with the Mesa disk cache warm, and that open must have no hang at all. A software GL compiles
  a program's variant at its first draw on the render thread (S32 deviation 6), and a scene of many Lit
  variants holds that frame 7-9 s (`tools/fixtures/pbr-extended-export`; S32, Progress).
- `tools/build.sh web-gate` serves `build/web` with cross-origin isolation, opens
  `jasperengine-project.html?jasperengine_ready_signal=1` in the web image's pinned Chrome for
  Testing headless shell, and fails on an uncaught exception, a console error, an engine error
  line, a missing ready line, or a centre pixel or `crossOriginIsolated` that differ from
  `tools/web/gates/sample-project.json`. `GATE=sample-project-threads` checks the pthreads build
  (`WEB_THREADS=1 tools/build.sh web`). `tools/web/serve.py` serves a build the same way for a
  look in a desktop browser.
- A gate baseline can also list `console` lines (`{"text", "level"}`, `"ordered": true`): each must
  appear at that console level (log, info, warning, error), in order; an error listed there is
  expected and fails nothing. `GATE=core-utilities` (after `BUILD_TYPE=Release WEB_PROJECT=core-utilities
  tools/build.sh web`) checks the logger's browser console sink and a Lua `Timer` that way, and the
  Culling Group and Simulation Culling evaluation p99 against their release web budgets.
- `GATE=mesh-raycast` (after `BUILD_TYPE=Release WEB_PROJECT=mesh-raycast tools/build.sh web`: its budgets are release figures) times 10,000
  MeshRaycast rays against 1,000 meshes in WebAssembly and fails on a p99 over 4 ms (S26 AC17), then
  10,000 overlap queries of each kind against 0.04 ms (spatial-queries AC15).
- The other test projects with a gate: `atmosphere` (S12), `post-fx` (S13), `pcss` (PCSS's two views
  of the shadow atlas in one WebGL2 draw, the Ultra tier's contact hardening) and `terrain`, a
  terrain displaced by a 16-bit heightmap, which WebGL2 and GLES3 cannot sample as R16 (the
  renderer uploads it as R32F or R16F there). `terrain-edit` runs the op sequences of
  `TerrainGolden.*` in WebAssembly and fails when their digest differs from the one the native
  core suite pins (T1 AC5). `foliage` hashes T5's placement fixture the same way, then fills a new
  ring after a camera jump with one thread, within 4 ms a frame at the p99 (T5 AC1, AC4).
- `GATE=web-keys-audio` (after `WEB_PROJECT=web-keys-audio tools/build.sh web`) runs Chrome with the
  desktop autoplay policy (`chrome_flags` in the baseline): the page's audio is suspended until the
  first key press (`keys`: trusted CDP key events, `eval_before_input` before them, `eval` after),
  and Meta, ContextMenu and events without a code reach the game as their engine keys.
- `GATE=web-pointer` (after `WEB_PROJECT=web-pointer tools/build.sh web`) drags mouse presses off a
  canvas smaller than the window (`drags`: trusted CDP mouse events): each release reaches the game
  once, clamped to the canvas (S93 R2).
- `GATE=pixel-perfect` (after
  `WEB_PROJECT=pixel-perfect tools/build.sh web`) runs at a device scale factor of 2 and checks that
  a Pixel Perfect Camera sizes the canvas backing store at its CSS size times `devicePixelRatio` and
  draws it pixelated (S41 AC13).

### Compiled and prebuilt game builds (MCP, `JASPER_SLOW_BUILD=1`)

Compiling a game (Build Method Compile: CMake, then the engine with the game) takes 20 to 60
minutes on a build server. Building one with a prebuilt player runtime (S30, `docs/shipping.md`)
takes about a second. So an MCP test compiles only when the compile path is what it checks:

- **(a) Compiled** (`build_project ... method="compile"`, and it checks `method_used` is
  `compile`). A deliberate, minimal set, at least one for each target and backend the suite
  compiles (Linux desktop, glcore):

  | Test | Why it compiles |
  |---|---|
  | `test_build.py::test_desktop_build_and_run` | the compile path end to end (CMake, the engine, the link, a player that runs), and a broken C++ source's errors parsed as `file:line` (only a compiler produces them) |
  | `test_html_ui_effects_export.py::test_desktop_player_draws_the_effects` | `graphics.runtime_shaders: false`: a compiled game ships without the runtime shader compiler whatever its scripts do (a prebuilt variant leaves it out only when no script can need it, S34), so it shows the exported UI effect variants are all the game needs |
  | `test_build.py::test_cancel_desktop_build`, `test_busy.py::test_export_job_refusals` | a compile runs long enough to cancel, and to refuse other tools while it runs (a prebuilt build ends first); both are cancelled within seconds |
  | `test_localization_export.py::test_compiled_game_loads_the_manifest` | the generated main of a compiled game loads `l10n/manifest.json` (a prebuilt player reads it from `game.json`): the String Tables reach a compiled game |
  | `test_lifecycle_export.py::test_play_and_export_log_the_same_lifecycle` | a C++ script's lifecycle in an exported player: C++ scripts ship only in a compiled game |

- **(b) Prebuilt** (`method="prebuilt"`, and it checks `method_used` and the `player_id` it
  used). The test needs a real game that runs, not the compile:
  `test_build.py::test_development_build_crash_report` (the Development runtime crashes on
  purpose and writes its report), `test_html_ui_export.py::test_desktop_build_runs_the_document`,
  `test_html_ui_video_export.py::test_desktop_build_plays_the_video`,
  `test_navigation_export.py::test_desktop_export_ships_navmesh` (a baked `.navmesh` in the
  build's `content.jpak`, an agent of the headless player reaching its destination from Lua, and
  the preflight's stale-navmesh warning after static geometry moved; S19 AC27, S74 AC29) and
  `test_call_cli.py::test_wait_job_build` (the CLI's `--wait-job` on a build job) and
  `test_bundles_runtime.py::test_bundles_in_a_real_player` (content bundles in the release player:
  a downloaded bundle mounted and played, newest wins in either order, a module's own copy and a
  single-copy refusal, an unsigned bundle refused, a base that fails twice disabled;
  docs/content-bundles.md). The runtime is
  the one `tools/build.sh players` builds, from the same engine sources as the editor under
  test.

- **(c) Shared** builds: a runtime is built once per suite run for each backend and flavour, and
  every test and `-j` worker shares it (`tools/mcp/build_cache.py`). A file declares the runtimes
  its tests use (`PREBUILT_PLAYERS = ["glcore-release"]`). With `JASPER_SLOW_BUILD=1` and no
  `-k`, the runner starts building them as the run starts. It starts a file that needs one only
once that runtime is built, and runs the other files meanwhile; when only such files are left, the workers wait
  for it outside them, so no test's time or `TIMEOUT` holds the wait. A file whose own tests compile (C++
  scripts or plugins built for Play, the shader library's compile matrix) declares
  `AFTER_PLAYER_BUILDS = "why"`: it starts only while no runtime is being built or still to come, so its
  compiles do not share the CPUs with that build (in the nightly's shards they took up to 4.6 times as long
  beside it). A runtime that only waits for the release's archive builds nothing and holds nothing back;
  a run without the builds (PR and merge-queue shards, `-k`) holds no file. A file whose tests name a runtime its
  `PREBUILT_PLAYERS` leaves out stops the CI suite. A test gets one
  with `await build_cache.player_runtime(ed, "glcore", "release")` (it waits under `ed.busy()`
  while another worker builds it) and points its editor at it with
  `env=build_cache.player_env("glcore", "release")` (`JASPER_PLAYERS_DIR`; set it for the editors
  that build with it only: a players directory changes what Build Method Auto picks).

The cache cannot hide a bug:

- Its key covers everything a runtime is built from. That is the content (not the commit or the
  file times) of every file under `engine/`, `tools/players/` and `tools/performance/`, plus
  `tools/ci/check-notices.py`, `NOTICE.md`, `LICENSE`, the Linux image's `docker/linux.Dockerfile`
  and the cache's own source. It also covers the exact CMake arguments, the compiler, linker,
  CMake and Ninja versions, the compiler environment (`CC`, `CXX`, `CFLAGS`, ...), and the editor
  version the runtime is locked to. `python3 tools/mcp/build_cache.py key glcore release` prints it.
- The runtimes are a test's: no GCC link-time optimisation (`-DJASPERENGINE_RELEASE_LTO=OFF`, in
  the key); the rest of the release link (sections, hidden visibility, split symbols) is as
  shipped. LTO was most of a release runtime's build (its link alone a quarter of an hour on a
  loaded server) and changes nothing a test of the game checks. The suite keeps one LTO check:
  `test_build.py::test_desktop_build_and_run` compiles a shipped game's release link with LTO, runs
  the player and checks its compile tree was configured with `JASPERENGINE_RELEASE_LINK` and
  `JASPERENGINE_RELEASE_LTO` on; `tools/build.sh players` and `tools/build.sh linux`'s sample
  project (the gate's WERROR build) link with LTO too.
- **Shared per machine** (`JASPER_MCP_SHARED_BUILD_CACHE=<dir>`, which `tools/build.sh mcp-tests` mounts at
  `/mcp-build-cache`):
  one entry per runtime and key, `<dir>/v1/<runtime id>/<key>/`, used by every worktree, stream and
  run of the machine. One process builds a key (an exclusive lock), every other one that needs it
  waits for that build; the build goes to a staging directory renamed into place complete, so no
  reader sees half an entry. A run holds a shared lock on each entry it uses for as long as it
  runs; the size limit (`JASPER_MCP_BUILD_CACHE_MAX_GB`, default 15) evicts the least recently
  used entries nobody holds, and the staging directories of builds that died.
  `python3 tools/mcp/build_cache.py list` (or `evict`) shows them; `status` says whether this
  checkout's runtimes are built. The run's `build/linux/mcp-build-cache/<runtime id>/players` is a
  link to its entry's.
- Without a shared cache it lives under the run's build directory, next to the editor under test:
  `build/linux/mcp-build-cache/<runtime id>/` (`players/`, `key.json`, `build.log`;
  `JASPER_MCP_BUILD_CACHE` moves it), and an entry whose key differs from the current one is
  deleted before anything is built.
- Either way a runtime of other sources (another commit, an uncommitted edit) is never reused.
- Each build starts from an empty CMake tree at a fixed path (`build/linux/mcp-build-cache/<runtime
  id>/tree`, `/src/...` in the image whatever the worktree), through
  `tools/players/build_linux_player.sh` (what `tools/build.sh players` runs). Below it, ccache
  (`CCACHE_DIR`, as for the editor itself) keys each object on its preprocessed source, compiler,
  flags and directory; the build's hits and misses go in its `key.json` and in the run's output.
- A failed build fails every test that needs it, with its log, for the rest of the run. The next
  run tries again.
- **The nightly's shards build none of a release's runtimes.** When the nightly's `decide` job names a
  release of the same commit (this run's, or the published one when main did not move), the shards'
  editor is stamped with its version (`JASPERENGINE_VERSION`). `tools/ci/mcp_shard.sh` with
  `MCP_RELEASE_PLAYERS` then fetches that release's `linux-x64-glcore-release` archive in the background
  (`tools/ci/nightly-mcp-players.sh`, which waits for build-release.yml's players-linux job to upload it: that
  job builds and uploads the full release runtime alone first, about 20 min in, then its other runtimes). With
  `JASPER_MCP_RELEASE_PLAYERS=<dir>`, `build_cache.py` waits for it, installs it with the editor's
  `players install`, and uses it in place of a build, but only when its `engineVersion` is the
  editor's. Such a runtime is linked with LTO, as shipped. A runtime the release lacks (a development
  flavour) or one that did not come is built as above. The runtime's engine library archive comes with it
  (uploaded with the full release runtime), unpacked into `<dir>/engine-libs`, the editors'
  `JASPER_ENGINE_LIBS_DIR`; with archives the shard also points `JASPER_LINUX_TOOLCHAIN_DIR` at the image's
  pinned Linux toolchain, which a prebuilt Linux link needs (S102 R8).
- The compiled games (`method="compile"`) build through ccache too: their editors get
  `harness.compile_env(name)`, a user cache (where the kit's compile tree goes) at the fixed path
  `build/mcp-compile-home/<file>/`, emptied as the file's first editor starts (not as the file loads:
  any run's `-k` listing loads every file), and ccache as CMake's compiler
  launcher. Each run still configures and compiles a fresh tree and links; an object comes from
  ccache only when its preprocessed source, flags and directory are those it was made from. They
  link without LTO (`JASPERENGINE_RELEASE_LTO=OFF` in the editor's environment, which an exported
  game's first configure takes as the option's default) except `test_build.py`'s (`lto=True`).
- **The engine library** (S102 AC8): the files that check the compile path itself (`test_build.py`,
  `test_compile_without_modules.py`, `test_build_parity.py`:
  `compile_env(..., local=True)`) always compile the
  engine (`JASPER_ENGINE_LIBRARY=local`). The other compile tests link the run's engine library archives when it
  names them in `JASPER_ENGINE_LIBS_DIR`, strictly (`prebuilt`: a fallback fails the build with its reasons), or
  with a fallback for another version's archives (R17's override, `JASPER_ENGINE_LIBS_ANY_VERSION=1`:
  `auto`); without archives the editor chooses (`tools/mcp/build_cache.py` `engine_library_env`). In the nightly a
  compile test's editor waits as it starts for the release's archive, and compiles the engine when it did not come
  (`build_cache.release_engine_library_env`).

A new test that needs a game that runs builds it prebuilt. One that needs what only a compiled
game has (C++ scripts, `ProjectBuild.cmake`, capacities above the player's, native plugins a player cannot carry, no runtime
shader compiler, compiler output) compiles, and joins the table above with its reason.

### The noise golden tool

`jasperengine-noise-golden` (`tools/noise/golden`: noise, graph and the table, no engine) is the self-check of
T2's one golden table: `cmake -S tools/noise/golden -B build/noise-golden -G Ninja -DCMAKE_BUILD_TYPE=Release`,
then `build/noise-golden/jasperengine-noise-golden --all-backends --report -`. It prints
`noise-golden <target> <backend> <cases> pass|FAIL table=<hash>`, exits 1 on any mismatch, and `--self-test` must
exit 1. `tools/build.sh exec android tools/noise/cross_check.sh` runs it on the four Android ABIs (ARM under
qemu-user); `--red-contract` must fail. `WEB_PROJECT=noise tools/build.sh web`, then `GATE=noise tools/build.sh web-gate`,
runs the same table on the web, also with `WASM_SIMD=0`. `python3 tools/noise/check_kernels.py [--self-test]` is
the lint for this area, which `tools/check-changed` does not run. A difference is a kernel bug, never a new
table; record each platform's report in `docs/perf/noise.md`.

### Linked folders in a web game (S68 AC2)

`tools/mcp/tests/test_linked_folders_export.py` builds and runs a Desktop game with
`JASPER_SLOW_BUILD=1`. A web game needs the web image, which has no editor, so it takes two steps:
`JASPER_LINKED_WEB_EXPORT=build/linked-web tools/mcp/run-tests.sh tools/mcp/tests/test_linked_folders_export.py -k web_export` leaves
the source export there (the links resolved into real files), then `tools/web/linked_folder_game.sh build/linked-web`, in the web
image, builds it and runs `tools/web/browser_gate.py` on it with `tools/web/gates/linked-folder-game.json`:
the centre pixel is the linked texture's red and the console has the linked Lua module's line.

### Test projects

`tools/test-projects/<name>/` are small engine projects (`main.cpp`, `lua/`, `assets/`) that a
platform test builds instead of `engine/project`: `WEB_PROJECT=<name> tools/build.sh web`
(`build/web-<name>`, checked by `GATE=<name> tools/build.sh web-gate` with
`tools/web/gates/<name>.json`) and `ANDROID_PROJECT=<name> tools/build.sh android`
(`build/android-<name>/app-debug.apk`, checked by the emulator runner below). Keep one project per
behaviour under test, with its expectations next to it.

### Android emulator: `tools/android-emulator-test.sh`

Installs an APK on a headless Android emulator, launches it with its LAUNCHER intent and checks
its logcat. It needs KVM: run it on a Linux host with `/dev/kvm`.

```sh
ANDROID_PROJECT=core-utilities tools/build.sh android
tools/android-emulator-test.sh build/android-core-utilities/app-debug.apk --ordered \
    --expect-file tools/test-projects/core-utilities/android-expect.txt
tools/android-emulator-test.sh build/android/app-debug.apk --seconds 30 --forbid 'E/JasperEngine'
```

- The image is `docker/android-emulator.Dockerfile`: the Android build image plus the emulator and
  an x86_64 Automated Test Device system image (`EMULATOR_API` 34, `EMULATOR_TAG` aosp_atd, build
  arguments). The first run builds it (about 2 GB). The APK needs the x86_64 ABI, which
  `tools/build.sh android` builds with the others.
- Each run boots from wiped user data (`-no-window -no-snapshot -wipe-data`, `-gpu
  $EMULATOR_GPU`: see "The emulator's GPU" below),
  installs the APK with every permission granted, clears logcat, launches the app and polls
  logcat until every `--expect` line is there, the app crashes, or `--timeout` (120 s) passes.
- `--view-loss` sends the app to the background once it is ready (Home), calls `am send-trim-memory
  <package> COMPLETE` (APP_CMD_LOW_MEMORY without a window drops the EGL context) and launches it
  again; the run needs a new view and its expectations from both sides of the return. `--once TEXT`
  fails on a second line containing TEXT. `tools/test-projects/app-lifecycle` uses both (S95 AC-17:
  an HTML UI document keeps its DOM through the loss); its `main.cpp` says how to lose and restore
  the WebGL context of its web build by hand.
- `--task-relaunch clear-task|stack|launcher` (repeatable) starts the activity again while it lives:
  `am start -W -f 0x10008000` (NEW_TASK | CLEAR_TASK: the old instance finishes; the new one waits
  with no native side and recreates, so the engine run ends and starts again), `-f 0x18000000 -d
  jasperengine-test://relaunch` (NEW_TASK | MULTIPLE_TASK) or, after `--plain-start` (a start without
  the launcher intent), Home and the launcher's `-a MAIN -c LAUNCHER -f 0x10200000`: a second instance
  over a running one, which yields, so the running game goes on with one engine run and gets the
  stacked start's intent. `--task-relaunch-at TEXT` waits for a game state first (a focused field the
  keyboard then types into). The run needs one MainActivity left, the same process, the cold start's
  rotation turns reporting a rotation on the survivor too and its screen (after clear-task, the cold
  start's first scene, and its audio not paused by the old run's pause: the last `[android] lifecycle`
  line); the nightly's
  Android emulator check (tools/ci/enginelib_link.py) runs all three.
- `--rotation-check` on `tools/fixtures/cpp-cube` turns the emulator to 90°, 270° and back to 0°.
  After each turn it waits for Android (`dumpsys window displays`), the engine and the game's
  `Screen.orientation` and view dimensions to agree. `rotation-check.txt` records each reading.
  The nightly runs this on the prebuilt APK after the task relaunches.
- `--quit-relaunch new-process|same-process` presses Back once the game is ready (the
  `tools/test-projects/app-quit` fixture quits on it: `Engine.quit`), waits for its engine run to end,
  then starts it from the launcher. new-process (Player > Android > End Process On Quit, the
  default) needs the process gone within 10 s and not started again by itself in the next 10 s,
  `dumpsys activity exit-info` recording `reason=1 (EXIT_SELF)` with `status=0`, no crash or ANR dialog
  in the window focus, and the relaunch in a new process drawing what the first run drew;
  same-process (the setting off: `ANDROID_END_PROCESS_ON_QUIT=false tools/build.sh android`) needs
  the relaunch in the old process. Both need one engine run at a time and a new view.
  `--process-stays config|dont-keep` destroys the activity the ways that must keep the process: a
  configuration change the manifest does not handle (bold text) and "Don't keep activities" with Home
  and the launcher.

  ```sh
  ANDROID_PROJECT=app-quit ANDROID_ABIS=x86_64 tools/build.sh android
  tools/android-emulator-test.sh build/android-app-quit/app-debug.apk --quit-relaunch new-process --ordered \
      --expect-file tools/test-projects/app-quit/android-expect.txt \
      --forbid '[quit] init 2' --forbid 'Component added to same entity more than once'
  ```
- `--notify-leave` leaves the game by a tap on another app's notification (its own opening Settings,
  else the system's keyboard-layout one, which opens Settings: shade pulled, the notification found
  with `uiautomator dump`; when no tap opens it, a simulated notification click: the shade down, `am
  start` of the other app, the shade collapsed, SystemUI's order, said in the result) and back through the launcher: while the other app is in
  front the engine's last `[android] lifecycle` line must say it is paused with its audio and the
  scripts must hear no resume; back, one resume. The round trip's lifecycle lines go in
  notify-leave.txt, the system's activity and focus events in notify-events.txt. It needs a system image
  with SystemUI: `EMULATOR_TAG=default` (the Automated Test Device the other checks use has no shade).
- `--expect` matches a `logcat -v tag` line: `W/JasperEngine: [render] text` checks the priority,
  the tag and the text. `--ordered` requires the order given, `--forbid` fails on a line,
  `--expect-file` reads expectations one per line. A `FATAL EXCEPTION`, a native crash of the
  package or `Fatal signal` fails the run.
- Results in `--out` (default `build/android-emulator/`): `result.txt` (each expectation, found or
  missing, then PASS/FAIL), `logcat.txt` (`-v tag`), `logcat-full.txt` (`-v threadtime`),
  `screen.png` and `emulator.log`. Exit 0 pass, 1 fail, 2 could not run (no KVM, no boot, the
  install failed).
- The AVD lives on a tmpfs inside the container (`EMULATOR_TMPFS_GB`, default 10; only the pages
  the run writes use memory), so a run leaves nothing on the host disk but `--out`. A boot takes
  about 40 s; a whole run about 70 s.
- `EMULATOR_BOOT_TIMEOUT`, `EMULATOR_MEMORY`, `EMULATOR_CORES` and `JASPER_DOCKER_IMAGE` (a
  prebuilt emulator image) tune it. `EMULATOR_GPU` is passed to `-gpu` (below).
- `--setprop NAME=VALUE` sets a system property before each launch. VALUE may hold spaces and
  `: , =` (it reaches the device's shell double-quoted; quotes, `$`, backquotes, backslashes and
  `; | & < > ( )` are refused): the player arguments of a Development build go in
  `debug.jasperengine.args`. `tools/android-emulator-test.sh --self-test` checks that rule. The
  project test runner's check (docs/game-tests.md, AC13):

  ```sh
  ANDROID_PROJECT=game-tests tools/build.sh android
  tools/android-emulator-test.sh build/android-game-tests/app-debug.apk \
      --setprop "debug.jasperengine.args=--run-tests --test-filter tag:smoke" \
      --expect-file tools/test-projects/game-tests/android-expect.txt
  ```
- `--ime TEXT` waits for a logcat line containing TEXT (the game focused a text field), saves
  `dumpsys input_method` as `ime.txt`, types `abcdefgh` and presses Enter; `--ime-editor-info` names
  what `ime.txt` must show. The soft keyboard check of text-entry-gamepad-cursor-back-button AC7:

  ```sh
  ANDROID_PROJECT=input ANDROID_ABIS=x86_64 tools/build.sh android
  tools/android-emulator-test.sh build/android-input/app-debug.apk --two-finger-tap \
      --expect-file tools/test-projects/input/android-expect.txt \
      --ime '[gate] form focused' --ime-editor-info 'inputType=0x21 imeOptions=0x12000004' \
      --expect-file tools/test-projects/input/android-ime-expect.txt
  ```
- Every run also fails on what the GLES path logs when it goes wrong, expected or not: an
  `OpenGL error` (NativeEngine reads `glGetError` after every frame; a debug build's sokol also
  asserts on one after each GL call, which the crash check catches), a shader that did not compile
  or link (sokol's GL backend, the runtime shader compiler), an incomplete framebuffer, an EGL
  error or a failed swap, a sokol panic, and libEGL's "call to OpenGL ES API with no current
  context".

#### Patch And Run: `tools/ci/android_patch_run.sh`

Build And Run and Patch And Run on the same headless emulator (docs/specs/build-and-run-on-device.md
AC10): a Development Build of a copy of `tools/fixtures/tween-curve` through
`jasperengine-editor build --run-device emulator-5554`, a Lua string edit, the same command again.
It checks the second run patched (`installed: patched`), logcat has the new string, the installed
APK's SHA-256 did not change, and prints the patch's time against its 15 s budget as a `[bench]`
line (`JASPER_MCP_PERF_SLACK` enforces it). It builds the `android-universal-gles3-development`
runtime (x86_64) when `build/players` lacks it, and runs the editor of `tools/build.sh linux` inside
the emulator image (its SDK and JDK make the APK). `test_device_run.py` covers the same flow with a
stand-in adb on every MCP run.

#### Rendering gate: `--scene` and `--golden`

The logcat says the engine started; only the screen says it drew. `--golden DIR` makes each run
wait for `I/JasperEngine: Engine presented: 30 frames since ready` (NativeEngine reports every
successful swap, `Engine::systemFramePresented`, and the engine counts them from its ready line),
then screenshots the device (`adb exec-out screencap`) and checks it with
`tools/android-screen-check.py`:

- **content**: a screen where one colour (within 8 per channel) covers all but 2 % of the pixels
  fails as BLANK: a black screen, or a frame that is only the clear colour;
- **golden**: the screenshot, box-filtered to 270 pixels wide (270 x 600 for the emulator's
  Pixel 6, 1080 x 2400), is compared with `DIR/<scene>.png` by `tools/mcp/pngdiff.py`: at most 0.25 %
  of the pixels (405) may differ by more than 24 in a channel (the gate's missing caption is
  1.3 %; two runs, and the two GPU modes, differ by none). `<scene>.scaled.png` and
  `<scene>.diff.png` (differing pixels in red) are written next to the screenshot.
  `JASPER_UPDATE_GOLDEN=1` writes the goldens instead (the content check still applies); look at
  them before committing.

`--scene NAME` (repeatable) launches the app once per scene with the property
`debug.jasperengine.scene` set to it (a test project reads it, `JASPERENGINE_SCENE` elsewhere),
each run checked on its own in `--out/<scene>/`; `{scene}` in an expectation is the run's scene.
The gate's project is `tools/test-projects/render-gate`: a lit 3D scene (`lit3d`), 2D and UI
(`ui2d`: a textured Image, Polygons, a Text), an HTML UI document (`htmlui`), the JasperArcade port's
scaled list of filtered rows clipped by its viewport (`htmlui-u27`, S92 R11) and Title Art
Renderers (`titleart`, S81; run it also with `--setprop debug.jasperengine.titleart_rgba8=1` against
the same golden), goldens in its `golden/`:

```sh
ANDROID_PROJECT=render-gate ANDROID_ABIS=x86_64 tools/build.sh android
tools/android-emulator-test.sh build/android-render-gate/app-debug.apk \
    --expect-file tools/test-projects/render-gate/android-expect.txt \
    --scene lit3d --scene ui2d --scene htmlui --scene htmlui-u27 --scene titleart --golden tools/test-projects/render-gate/golden
```

`ANDROID_ABIS=x86_64` builds only the emulator's ABI (a third of the build).

#### The emulator's GPU

The emulator renders on the CPU. `EMULATOR_GPU` defaults to `swangle_indirect`: ANGLE on
SwiftShader's Vulkan, GLES 3.1, the path Google maintains; the goldens are made there.
`EMULATOR_GPU=swiftshader_indirect` runs the emulator's older GLES 3.0 translator on legacy
SwiftShader (the runner's only mode before BF3); the render gate passes there too.

That translator is why Android "never rendered" in the emulator (BF3). It decides texture
completeness without `GL_TEXTURE_IMMUTABLE_LEVELS`: a texture made with `glTexStorage2D(levels =
1)` and sampled with a mipmapped min filter (sokol's samplers always use one) counts as
incomplete unless its `GL_TEXTURE_MAX_LEVEL` is 0, and samples (0, 0, 0, 0). Mip-chained textures
(an Image's) drew; every one-level texture did not: the text font atlas, every HTML UI layer and
post-processing input, so a scene showed its clear colour (or black) with untextured geometry
and Images over it. No GL error, no shader log: per-draw readbacks found the font atlas full and
the draw writing alpha 0. sokol now states the levels as the max level
(`_sg_gl_texstorage`, `SokolGlTextureLevels` in the core tests), which conformant GL ignores. A
real device is affected only if its driver has the same completeness bug; the emulator gate
checks both modes. Neither mode can show what depends on a real GPU: driver shader compilers and
precision, tiler bandwidth, ASTC/ETC2 hardware decode (the emulator decodes in software), and
frame timing (SwiftShader draws a frame in tens to hundreds of milliseconds).

### Native crash diagnostics

`jasperengine-crash-test` is built with core tests. The ctests labelled `crash`
(`native-crash-reports`, `native-crash-journal`, `posix-crash-signal-safety`, `crash.symbolicate`)
run each deliberate fatal mode in a child,
checks registers, frames, log tail, the Gameplay Journal's `journal.txt`, signal chaining and overflow reporting, and checks the POSIX
object for allocation/stdio/mutex imports. It also verifies a main-thread hang frame, and
`tools/crash/symbolicate.py` against the binary. `UNIT_CTEST=crash UNIT_SUITE=core tools/build.sh
unit-tests` runs them after the core gtests (`ctest -L '^crash$'`, CTest's JUnit in
`build/test-results/core-ctest.xml`, through the gtest gate: a failed, skipped or missing one fails);
alone, in a built tree: `tools/build.sh exec linux ctest --test-dir build/linux/core-tests -L '^crash$'
--output-on-failure`. These checks work in the ASan/UBSan tree too (`core-tests-address-undefined`).
Windows/macOS desktop CTest builds register the child-process checks (`crash.symbolicate` not on
Windows, `posix-crash-signal-safety` on Linux only); Windows additionally requires a minidump. CI runs
them on Linux only: in the `unit (core-1)` job whenever it runs every core test (the merge queue
without a selection, the advisory run, `full=true` runs, a change that selects everything),
and on a pull request or a selecting queue when `tools/check-changed` selects them
(`CRASH_CTEST_PATHS`: `engine/core/diag/`, `engine/tests/crash/`, `tools/crash/`; or a change a source
of `jasperengine-crash-test` includes), with the gtest suites of `engine/tests/core/diag/` so the job
runs. A failed one is in the lane's report with its own repro command.

For Android, build `ANDROID_PROJECT=crash-diagnostics tools/build.sh android`,
then `tools/android-emulator-test.sh build/android-crash-diagnostics/app-debug.apk
--expect-native-crash --expect 'JASPERENGINE CRASH:'`. This fixture segfaults at frame 10.
The opt-in flag requires the engine report **and** a matching debuggerd tombstone, saves both
under the emulator result directory, and accepts that deliberate crash. Ordinary emulator tests
continue to fail on any native crash.
The fixture's Lua logs the Gameplay Journal entry `gate.ready` first, so the pulled report folder
also holds `journal.txt` with it (`native-crash-journal` checks the same on the desktop:
`jasperengine-crash-test --mode segv --journal`).

## Gates: per commit, then CI

- **Per commit of a stream: `tools/check-changed`**. It builds and runs what the change can affect: the Linux editor and the
  unit and HTML UI test binaries for C++ under `engine/` or `editor/` (web for the engine, Android for its own
  code), the gtest suites whose test units include a changed file (Ninja's dependency database:
  a changed `Foo.cpp` counts through `Foo.h` and everything that includes it), and the MCP test
  files the coverage map ties to the change (below). Everything for the root CMake, `docker/`,
  `tools/build.sh`, the toolchain and the lockfiles; the whole MCP suite for a change of its harness
  (`harness.py`, `run_tests.py`, `build_cache.py`); nothing for docs. A header under `engine/core` or
  `engine/CMakeLists.txt` also builds the engine with every optional module off
  (`tools/check-physics-off.sh all-off`): the editor's engine has every module, so only this shows a
  source that got a header through a module's code, which breaks Compile builds and the smaller players.
- **CI owns the full suite** (below, "CI"): a PR runs the lanes its diff needs, the merge queue
  every lane that can block the merge, the advisory run a push to `main` dispatches the advisory test
  lanes the queue left out, the nightly the whole MCP CI suite. Nobody dispatches the full or advisory
  run by hand (`full=true`, `advisory=true`): one takes more runner capacity than the quota. check-changed is
  a selection and says so in every summary. The MCP files outside the CI suite (`MCP_SUITE=all`)
  run only where someone runs them.
- **check-changed runs the area lints** by the paths they read (`AREA_LINTS`): `tools/check_raw_writes.py` and
  `tools/check_stream_keys.py` (file writes, decoders), `tools/check_content_reads.py` (content reads
  around `ContentFiles`, `Data` and `File`), `tools/check_event_clears.py` (engine events),
  `tools/check_job_names.py` (every engine and editor job is named, so a job left in flight names its owner),
  `tools/check_text_encoding.py` (code-page conversions, Win32 `-A` calls, Apple string encodings, vswhere)
  and `tools/ci/check-hardcoded-shortcuts.py` (editor keys). `tools/ci/check-notices.py` (vendored
  libraries and `NOTICE.md`) runs in the lint lane. `tools/ci/check_stripped.py` checks built binaries,
  so only its `--self-test` runs here, when it, `engine/platform/release-exports.txt`, the Android
  `exports.map` or `editor/tests/fixtures/binary-symbols/` change (and in the lint lane).

### `tools/check-changed`

```sh
tools/check-changed                           # build and test what the change touches
tools/check-changed --dry-run                 # the plan only
tools/check-changed --base main               # another base (default: the merge base with oe-port, else main, origin/main)
tools/check-changed --no-mcp                  # builds and unit tests only, said so in the summary and not cached
tools/check-changed --json                    # the plan, step results, logs and fix commands as one JSON document
tools/check-changed --red-control             # then the selected tests without the change: some must fail
tools/check-changed --red-control --restore   # the tree an interrupted red control left reverted
tools/build.sh exec linux tools/check-changed # inside the Linux image (no web or Android build there)
```

- The area lints run first, each when a path it reads changes: what it scans (editor and engine
  C++ outside tests and vendored libraries, the decoders and reflection tables for
  `check_stream_keys.py`) or its allow-list. A change of the lint, or of its self-test's fixtures,
  also runs its `--self-test`. `tools/check_event_clears.py` runs for any engine source outside
  `engine/libs`, `engine/tests` and `engine/workspaces`: every `FunctionSubscribe` member is in its
  holder's `forEachEvent`, every component holder in `ComponentEvents.h`, every other holder in the
  lint's `WALKS` or `TRANSIENT`, and every static event in Engine's clears, so the clears at Stop
  reach it; `Ease` members count; `tools/build.sh linux` runs it too.
- Tool tests: a changed `tools/<dir>/<x>.py` runs `tools/<dir>/test_<x>.py` beside it (and a changed
  test itself), unless it takes arguments only its lane has (`SELF_TESTS_ELSEWHERE`); `SELF_TESTS`
  names the rest. CI's lint lane runs every tool test that needs no build (`tools/ci/lint.sh`).
- Other checks with triggers: a changed MCP test file runs `tools/ci/check-mcp-ci-suite.py`.
- The change: committed since the base, staged, unstaged and untracked files. A checkout without
  the stream's history reads its diff from `build/.rb-changes.json` (with every file's sha256: a
  diff that does not match the files is refused).
- Unit tests: the gtest suites (`TEST`, `TEST_F`, `TEST_P`, typed) of the test units that see the
  change, in `jasperengine-core-tests` and `jasperengine-editor-tests` (`--gtest_filter`, through
  `tools/build.sh unit-tests` and its no-silent-green gate), and in `jasperengine-htmlui-tests` by
  its own tree's database, for any C++ change, not only the HTML UI's: it links the whole engine, and
  its tests run Lua, scenes and the renderer (PR #891 changed `Scene.h` and the Lua runtime, which
  no HTML UI path rule named, and broke `IntegrationTest`); a changed test file always runs; a
  CMake change (the engine's, for the HTML UI tests), a test's data, or test trees not built yet,
  run them all. The crash ctests run with the core tests
  (`UNIT_CTEST=crash`) when every unit test runs or a crash path selects them ("Native crash diagnostics"). A changed source the tree links but no test
  unit includes (a `.cpp` whose functions only other sources call) runs the units that include its
  nearest consumers: the sources that include it, through their own headers, a step at a time until a
  test unit includes one (`nearest_consumers`; on `main`'s dumps of 2026-11-20 it takes the core
  tree's sources that selected nothing from 620 of 2,175 to 240, the editor tree's from 1,659 of
  4,333 to 600; what is left registers itself, as the Lua bindings do, and no include reaches it).
  A change inside a vendored library (`libs/<lib>/`, `engine/libs/<lib>/`, `editor/libs/<lib>/`) is
  not walked through the library: the sources outside it that include any of its files stand for it,
  and their units run as above (PR #1257's `libs/vorbis` patch had selected nothing).
  What `tools/lua_api` reads (the bindings, their stub fragments, the `engine/core` headers, its
  scripts) also runs the units that read the Lua API data it generates: those that include
  `lua_api_data.h` or `engine_api_suggestions.h`, or the header of a source that does
  (`LUA_API_DATA_HEADERS`: `ShaderNeutralApi` hashes the bound classes' members, the completion).
- MCP tests: the files that executed the functions the diff's hunks touch (coverage map: the whole
  file when a changed line is outside every function, a declaration or a type; a header then also
  through its `.cpp`; only new lines outside the functions touch nothing old: a new function counts
  through its callers' changes and selects the files that run the rest of its file; the lines reach
  the map's through the diff from its commit; a function nearly every editor runs selects the 10
  quickest files that run it of those a PR shard runs a test of: in the CI suite, not only tests that
  build a game with `JASPER_SLOW_BUILD`, whose recorded seconds are their skips'), the changed test files, the files that call a
  changed MCP tool (by its tool names), that load a changed fixture, test project, Lua script,
  shader, HTML, scene or material (by path), and, for an engine change, the files that run a prebuilt
  game (`GAME_BUILD_FILES`: it runs engine code no editor coverage sees), those that compile a
  game when what the compile path reads changes (`COMPILE_PATHS`), and the guard of what a save
  writes (`test_saved_output_determinism.py`, spec S63) when serialization or code generation
  changes (`SAVED_OUTPUT_PATHS`).
  No map, a map older than 3 days or 60 merges on `main`, or a changed source the map does not know (new
  code), or a file no test names adds the CI suite; code the map knows that no test executes
  selects nothing, and the summary says so. A selected test that skips
  could not run: that fails the check.
- The diff is the stream's, so a long or wide stream selects most of the suite (a tool like
  `create_entity` or the frame reaches most test files). `--base HEAD~1` checks one commit, when the
  one before it passed.
- A pass is cached in `build/.cache/check-changed.json`, keyed by the base, the content of every
  changed and untracked file, the images' Dockerfiles, the coverage map's version and the script
  itself: the same inputs reprint the last summary (`--no-cache` runs again); a run during which
  the files changed caches nothing. Exit 1 when a step fails or a selected test cannot run.
- Output: the plan, then each step as it ends. Each step's whole output goes to
  `build/check-changed/<step>.log` (`CHECK_CHANGED_VERBOSE=1`: to the terminal too). A failed step
  prints its parsed failures, at most 40 lines (googletest, unittest and pytest failures, the MCP
  results, and build diagnostics, crashes and gate verdicts through `tools/ci/report.py`'s
  parsers; else a lint's `file:line` findings), then its log. The run ends with one line per step,
  `ok|FAIL|skip|cached  <step>  <seconds>`; a FAIL carries `fix:`, the command that reruns it,
  narrowed to the failed googletest tests or MCP files.
- Independent steps go on after a failure. A step whose build failed is `skip` with the reason
  (the unit tests after their build, the header gates and MCP tests after the editor's). `--json`
  prints one document on stdout (the plan, the steps with their status, log, fix, failures and
  failed tests, and the red control's verdicts); the progress goes to stderr.
- `--red-control` proves the selected tests pin the change. It refuses a dirty tree, and any run
  refuses while an interrupted one's marker (`build/red-control/in-progress.json`) is there,
  printing `tools/check-changed --red-control --restore`. After the normal run passes (or its
  cached pass), it saves the branch's diff from the base over the paths outside the tests
  (everything but `engine/tests`, `editor/tests`, `tools/mcp/tests`, `tools/fixtures`, `golden`
  folders, `docs/`, and the tools' own tests and fixtures) to `build/red-control/patch.diff` and
  reverse-applies it in place. It then rebuilds and reruns the same selected tests (logs in
  `build/red-control/logs/`) and restores the tree in a `finally`, SIGTERM and Ctrl-C included.
  It then checks that the tree is byte-identical to before (status, diff, untracked files). Each
  test step is `red` (with the tests that failed), `red (build)` (its build failed), `green` (it
  does not pin the change) or `not run`. It exits 1 when none went red. The red run is never
  cached, and it reverts the shared worktree it runs in: do not edit it meanwhile.
- Inside the Linux image `tools/build.sh` has no Docker to call and runs the image's own targets
  directly, with the same environment; a target of another image (web, Android) exits 3; check-changed there leaves those
  builds out, says so in its summary and caches no pass.
- Navigation's runtime and the engine's CMake (`NAVIGATION_OFF_PATHS`: `engine/core/navigation/`,
  `engine/libs/recastnavigation/`, `NavigationSystem.*`, `engine/core/object/navigation/`,
  `engine/core/component/Nav*`, `engine/CMakeLists.txt`, the navigation tests and the script) also
  plan `navigation-off`: `tools/check-navigation-off.sh` in the Linux image (below, "Navigation
  OFF").
- Its tests: `python3 -I tools/test_check_changed.py` (the diff and its fallbacks, the build plan,
  the suites from a synthetic `ninja -t deps`, the MCP selection from a synthetic map, the gcda
  reader, the cache and its invalidation, the area lints by path, the exit codes, keep-going, the
  logs, summary and fix lines, `--json`, and the red control on scratch repositories).

**The coverage map** (`tools/mcp/coverage_map.py`): for each MCP test file, the engine and editor
sources its editors executed. A full run of a coverage-instrumented editor records it, off the
critical path (a full suite run, a quiet machine); it is stored with its commit in the machine's
`~/je/mcp-build-cache/coverage-map.json` (check-changed finds it there, or
`JASPER_MCP_COVERAGE_MAP`):

```sh
COVERAGE=1 SKIP_ENGINE=1 tools/build.sh linux          # build/linux/editor-coverage-install
JASPER_MCP_SHARED_BUILD_CACHE=~/je/mcp-build-cache tools/build.sh exec linux bash -c 'JASPER_EDITOR=/src/build/linux/editor-coverage-install/bin/jasperengine-editor \
  JASPER_MCP_COVERAGE_DIR=/src/build/coverage/runs JASPER_SLOW_TESTS=1 \
  dbus-run-session -- tools/mcp/run-tests.sh -j 4 --split-seconds 900; \
  python3 tools/mcp/coverage_map.py collect build/coverage/runs build/linux/editor-coverage \
  --commit <the commit> --out /mcp-build-cache/coverage-map.json'
```

Each test file's (and chunk's) editors write their GCC counts under their own `GCOV_PREFIX`; a
function counts for a test file when a counter of it is above zero; the object's `.gcno` says which file
and lines it is written in (a header's for an inline function), which takes check-changed from a
diff's hunks to functions. The run leaves out the slow builds
(no `JASPER_SLOW_BUILD`): what a compile or a prebuilt game runs is not the editor's code, and the
files that build games are selected by path (`GAME_BUILD_FILES`, `COMPILE_PATHS`).

### Splitting the full suite

A file's tests share an editor and run in order, so a file is one piece of work, unless it declares
`TESTS_INDEPENDENT = "why"` (each test sets up what it needs and runs in an editor of its own, in
any order) or `TESTS_INDEPENDENT = ("why", ["test_x_*"])` for some of its tests (those use nothing
the file's other tests leave, nor do the others use theirs): their tests may be split into chunks,
each with its own worker process and editor (`run_tests.py --split-seconds N`). `test_html_ui_examples.py` (each example's golden), the
Khronos models of `test_materials_pbr.py` (`test_khronos_<Model>`) and the parts of the Title Art
library's gate (`test_title_library.py`, `test_gate_<k>_of_8`) declare it.

### Setup cost

The runner prints `== setup` before its summary and writes `setup` into `--json`: each chunk's wall
time and its tests' time, and each editor's `scratch` (its directory and project copy), `start` (to
the tool list), `first_call` (the first tool call, which waits for the project to load), `close`, and
`shared` for the file's editor (the others are started by its tests). Measured:

- This split's first CI run, 44838269359 (the CI suite in 7 shards: 438 chunks, 2,649 tests): 8.79 h
  of chunk time, 8.59 h of it inside the tests. 693 editors, 409 of them the files' and 284 started by
  tests in 56 files (`test_saved_output_determinism.py` 36, `test_post_fx_settings.py` 35,
  `test_reflection.py` 34, `test_project_audio_defaults.py` 29); medians: start 0.37 s, first call
  1.93 s, close 0.58 s. Outside the tests a median 1.3 s a chunk (the worker's start, 0.5 s of it
  importing the harness, and the file's editor close). Setup at most 0.77 h (8.7%): the files' editors
  0.36 h, the tests' own 0.31 h.
- The load, in the Linux image on llvmpipe at 2 to 4 CPUs: 1.5 s, the same for `create` and a
  `tools/fixtures` copy; 0.6 s of it is the engine API the editor syncs into
  `.jasperengine/engine-api` (3,554 files).
- Fixture copies take milliseconds (23 s for the whole run): of the CI files, 343 start on `create`, 21
  on `pose-animation`, 15 on `html-ui`, none on `build/fixture-unity`; the largest `tools/fixtures`
  project is `reflection-parity` (14 MB, 2 files), the next 1.5 MB. A file's first test takes as long
  whatever its fixture (CI median: `create` 6.0 s, `pose-animation` 4.5 s, `html-ui` 6.9 s).

So each file keeps a worker process and an editor of its own: a reset between files in one editor
(`create_project` with `unsaved: "discard"`) takes 1.6 s against 2.3 s for a new editor's start,
load and close, under 1% of the suite, and would hand the editor's process state (settings, layout,
Lua, tool groups, console) to the next file. A pre-synced engine API cannot help `create`
(`--create` takes an empty directory only). For shard planning: a chunk costs about 1.3 s outside
its tests plus 2 to 3 s for its editor inside its first test, not the 20 s of `shard.py`'s
`CHUNK_OVERHEAD`.

### Caches and CPU caps

- **ccache** is shared by every worktree of a machine (`<main checkout>/build/.cache/ccache`), and
  every worktree is `/src` in the image, so a tree another worktree built is a hit:
  an editor build of oe-port in a new worktree on A, 2,144 direct hits of 2,150 compiles, 158 s.
  What a merge changes is compiled once per machine.
- **The prebuilt player runtimes**: once per content key per machine (above).
- **Mesa's shader cache**: llvmpipe and lavapipe compile every shader to machine code; the editors
  keep that cache (`MESA_SHADER_CACHE_DIR`) in the server's shared MCP cache (or the checkout's
  `build/.cache/mesa-shader-cache`) instead of a fresh one in every scratch HOME. It is Mesa's own
  cache, keyed by the shader and the driver build, on by default for every Mesa user.
- **`LP_NUM_THREADS`**: Mesa's llvmpipe gives every editor a rasterizer thread per CPU of the host,
  not of the container's quota; at `-j N` that is N times the host's CPUs inside the quota, which
  throttles them all at once, main threads included (the 3-13 s stalls on A). The harness gives
  each editor (and the players it runs) 4 threads (`harness.render_threads()`: fewer, down to 2,
  only at under half a CPU per thread; `JASPER_MCP_RENDER_THREADS`, or `LP_NUM_THREADS` in the
  run's environment, overrides). Measured on A, the same 36 tests at `-j 4` in an 8-CPU container
  (the host shared with other jobs; the last run's host was the busiest):

  | `LP_NUM_THREADS` | Wall | Median s per frame | Host load, median / peak | Result |
  |---|---|---|---|---|
  | Mesa's default (16) | 2,009 s | 1.63 | 21 / 53 | 36 passed |
  | 4 | 1,772 s | 1.46 | 12 / 23 | 36 passed |
  | 2 | 2,517 s | 2.22 | not sampled | 35 passed, a screenshot timed out |

  An editor averages about 2 CPUs and holds 1 to 2.4 GB (seven at once: 6.8 GB), so memory does not
  bound `-j`: CPUs do, at about one editor per 2 CPUs of quota (`-j 4` on 8, `-j 7` on 16).

### The real-GPU lane

The GPU lane runs the tests whose checks hold on any renderer on an NVIDIA GPU, through headless
NVIDIA X servers in their own containers (`tools/gpu/xorg-headless.sh`, `JE_GPU_SCREEN=1600x900`,
the size of an editor's own Xvfb; the desktop session is never touched): `DOCKER_GPU=1
tools/build.sh mcp-tests --plan ...` sources `tools/gpu/env.sh`, and the runner gives a chunk of
the lane `gpu` the NVIDIA display (one display per chunk at a time, `JASPER_MCP_GPU_DISPLAYS`; the
harness's own X server is that display too, for the xdotool tests) and every other chunk llvmpipe
as anywhere. Each editor checks it renders where its chunk says (`JASPER_MCP_EXPECT_DEVICE`:
NVIDIA, or llvmpipe), so a lane test never runs on llvmpipe unnoticed and no golden test runs on
the GPU. `tools/mcp/gpu_lane.json` classes every graphics test file:

| Class | Files | What |
|---|---|---|
| (a) `gpu` | 43 | relative or structural checks (a change between two renders, no black or NaN pixels, values, undo, saved files); each passed twice on the RTX; BF16's 34 together 7,259 s of test time on llvmpipe under load, 1,223 s on the RTX: `animation_clip`, `animation_inspector`, `animation_record`, `animation_window`, `animator`, `async_shaders`, `atmosphere`, `atmosphere_editor`, `autosync`, `bake_vertex_animation`, `buoyancy`, `core_utilities`, `ecs`, `ecs_collision`, `fluid_agent`, `fluid_fixed`, `hot_reload`, `html_ui_docs`, `html_ui_tools`, `html_ui_video`, `html_ui_widgets`, `play`, `play_stop_gizmos`, `pose_animation`, `pose_runtime`, `post_fx_settings`, `scene_view_ui`, `shader_library_phase2_review`, `shadows_ui`, `stochastic_tiling`, `undo_ui`, `vat_baker_window`, `vat_inspector`, `water`; since BF20: `fluid_effect`, `fluid_inspector`, `html_ui_effects`, `lattice_bake`, `place_with_physics`, `pose_render`, `pose_window`, `reflection`, `upgrade_from_main` |
| (b) `llvmpipe` | 8 | compare with goldens drawn by llvmpipe, and the MCP suite has no per-renderer goldens (the unit tests' `isReferenceRenderer` and `hardwareTolerance` are C++ only), so they stay the reference: `html_ui_examples`, `lattice`, `materials_pbr`, `navigation`, `particles_tools`, `post_fx_golden`, `scene_view`, `shadows` |
| (c) `other`, not on the lane | 77 | budgets or frame times of the software renderer, game builds, no renderer in use, or under a minute with nothing to gain (not validated) |

Lane files run on one display per chunk, two at a time; a file holding one test that is not GPU-OK stays on llvmpipe whole, because its tests share an editor. Files not listed render nothing that matters and stay on llvmpipe.

## Where a test goes

| Code under test | Test file | Target |
|---|---|---|
| `engine/core/<area>/X.cpp` | `engine/tests/core/<area>/XTest.cpp` | `jasperengine-core-tests` |
| `engine/renders/...` | `engine/tests/core/render/...Test.cpp` | `jasperengine-core-tests` |
| `editor/<area>/X.cpp` | `editor/tests/<area>/XTest.cpp` | `jasperengine-editor-tests` |
| the HTML UI | `engine/tests/htmlui/` | `jasperengine-htmlui-tests` |
| `engine/core/<area>/X.cpp` that a test drives through editor scenes (the editor's static `App`, physics worlds, model loads) | `editor/tests/engine/<area>/XTest.cpp` | `jasperengine-editor-tests` |
| editor code that needs a GPU device (S90's evaluator, `editor/procmat/`) | `engine/tests/core/procmat/*GpuTest.cpp`, the editor sources listed in `engine/tests/core/CMakeLists.txt` | `jasperengine-core-tests` (only that tree has a headless device) |
| an MCP tool or agent-facing behaviour | `tools/mcp/tests/test_<area>.py`, with `CI = True` | MCP suite |

Both unit-test targets glob `*Test.cpp` under their directory, so a new file needs no CMake
change: add it and rebuild. Test data goes in `engine/tests/core/fixtures/` or
`editor/tests/fixtures/` (the asset root of `TestSystem` for that target), golden images in
`engine/tests/core/golden/`. `engine/tests` is excluded from the engine SDK copy and
`editor/tests` is never installed.

### Naming

- Files are `<Subject>Test.cpp`. Suites are `<Subject>`, tests `TEST(Subject, VerbPhrase)` or
  `TEST_F(SubjectTest, VerbPhrase)` in CamelCase: `TEST(Quaternion, SlerpReturnsTheEndPoints)`.
- A suite that needs a GPU ends in `Gpu` (`RenderGpu`) and starts each test with
  `JASPER_REQUIRE_GPU()`: without a device it fails, it never skips. GPU suites run on Linux
  (Xvfb) and on macOS (the default Metal device: `HeadlessContextMetal.mm`, `ReadbackMetal.mm`);
  Run only the CPU suites where no device exists with `--gtest_filter=-*Gpu*`.
- A suite whose tests take more than 5 s each ends in `Slow`. Any other test stays under 1 s, and
  both binaries' CPU suites together under 60 s on 4 cores.
- A GPU test that takes more than 5 minutes under ASan goes in a suite ending in `GpuSlow` (a fixture
  of its own, `class TitleGenGpuSlow : public TitleGenGpu {};`): the PR ASan lane leaves `*GpuSlow*` to
  the nightly's ASan job, and every other lane runs it as a `*Gpu*` suite (`-*Gpu*` leaves it out too).
- CTest labels follow the names: `gpu`, `slow`, else `unit`.
- `ReflectParity.*` compares the reflection codec against frozen data
  (`editor/tests/reflect/parity_golden/`): a field added to a reflection table adds its key there,
  and `JASPER_TEST_UPDATE_GOLDEN=1` rewrites the files. `AssetRefSchemaFrozen.*` holds what the hand
  table of asset references gave (`editor/tests/asset/asset_ref_*_frozen.txt`); those files are not
  rewritten, a new reference field only adds rows.

### What the support library gives a test

`engine/tests/support/` is `jasperengine-test-support`, linked into every test target, with a
shared `main()` (`TestMain.cpp`) that initialises the engine without a GPU:

- `TestSystem::get()`: the engine's `System` for tests; every log line is recorded.
- `LogCapture` and `EXPECT_NO_ENGINE_ERRORS()`: assert on what the engine logged since the test
  (or the capture) started: `LogCapture log; ...; EXPECT_EQ(log.count(D_LOG_WARN, "missing"), 1u);`.
- `PhysicsJobsWait` (installed by `TestMain.cpp`): each test ends with the Jolt job envelopes its 3D
  worlds' steps left queued (`PhysicsSystem::waitForPhysicsJobs`; nothing before a world made the shared
  job system); one left after 10 s fails the test.
- `HeapTrimWait` (installed by `TestMain.cpp`): each test ends with the heap trim its scene loads asked
  for (`test::waitForHeapTrim`, unit-test trees); one pending after 10 s fails the test. In the editor
  suite, `editor::test::waitForBackgroundReleases` does the same for what the test handed to
  `BackgroundRelease`.
- `PoolLeftoversCheck` (installed by `TestMain.cpp`): a test that ends with loads it added to
  `TextureDataPool` (first loads, a finished one nobody claimed too, replacements, stopped loads,
  Basis transcodes) or `SoundPool` fails, with what it left: a later test would count them as its
  own. Wait for them and claim or remove them.
- `CrashStack` (installed by `TestMain.cpp`, Linux): a fatal signal (SIGSEGV, SIGBUS, SIGILL, SIGFPE,
  SIGABRT) prints `[ CRASH    ] <signal> ... in <Suite.Test>` and the crashing thread's stack, named by
  `addr2line`, to stderr and to `<xml>.crash.txt` beside `--gtest_output`'s XML (CI keeps
  `build/test-results` as the lane's `test-results-<lane>` artifact), then the process dies of that signal.
  Not under a sanitizer, which reports these signals itself, nor in a death test's child. The engine's
  crash handler (`diag/CrashHandler.h`) stays out of the test binaries: the `Crash*` tests check its
  report folders. stdout is line-buffered, so a crash loses at most the line it cut.
- `TempDir`: a fresh directory under `<build>/test-tmp` for each test. The name ends in
  `<pid>-<n>` and includes `<Suite>.<Test>-` outside Windows. Set `JASPER_TEST_KEEP_TEMP=1` to
  keep the directory after it goes out of scope.
- `GpuEnvironment::ensure()` / `JASPER_REQUIRE_GPU()`: the headless device (Xvfb with GLX, or
  lavapipe for Vulkan), frames rendered into `GpuEnvironment::target()`.
- `ImageCompare`: `EXPECT_GOLDEN("name")` compares the target with `golden/name.png`; on a
  mismatch `<build>/test-output/` gets `name.actual.png` and `name.diff.png`.
- googletest 1.17 and googlemock (`libs/googletest/`, tests only).
- `engine/tests/core/support/AllocationCounter.h` (core tests and the S06 benches): counts heap
  allocations at `malloc` (wrapped by GNU ld, so on Linux; elsewhere `countsAllocations()` is
  false and the counts stay 0). `AllocationCountScope` counts the whole process,
  `ThreadAllocationCount` only the calling thread (for code that must not allocate while the
  logger's drain thread or the workers may); `perfSlack()` is the factor wall-clock budgets are
  enforced with: `JASPER_TEST_PERF_SLACK`, unset (0) by default and under a sanitizer, where the
  budgets are only printed. `*Bench` suites (`LoggerBench`, `SchedulerBench`, `SignalBench`, S10's
  `ShadowBench`, S03's `AtomicFileBench` Document write), `SchedulerTest.Process10kUnder2ms`, `JobsPriority.BackgroundProgressGuarantee`'s latency and S12's `AtmosphereNoise` bake budgets check
  their budgets that way and print `[bench]` lines (S34's `LuaBindingBench` prints the cost of a call
  through the Lua bindings, with no budget: builds are compared with it on the benchmark server); the
  editor suite's `editor::test::perfSlack()` does the same for `CommandHistoryBench` (S24),
  `AutosaveEncodeBench` (S03), `VcsBench` (S29: status poll, snapshot swap, scene diff; the
  main-thread encode is reported), `ChangedUpdateFlagsBench` (S71: 50 us a call per component) and
  `ReflectCodecBench`/`ReflectResolveBench` (S08; its MCP R19 frame
  cost, `test_reflection.py::test_inspector_frame_cost`, reads the same variable) (ratios such as a report's overhead stay checked everywhere). The MCP
  texture storm's frame budget (`test_jobs_memory_ui.py`, S06 AC23) reads the same variable; it assumes
  a machine whose decode workers and software renderer do not share cores (8+ hardware threads):
  E's 4 vCPU measure a storm p95 of 1.7x the idle frame against the 1.5x budget, so it runs there
  only with a slack above that. A
  shared build server's load alone misses them (10k timers in 20 ms instead of 2), so an ordinary
  unit test run never fails on wall-clock time; the benchmark run enforces them on a
  quiet machine, with nothing else running:

  ```bash
  JASPER_TEST_PERF_SLACK=1 \
      UNIT_TEST_ARGS='--gtest_filter=*Bench*:SchedulerTest.Process10kUnder2ms:JobsPriority.BackgroundProgressGuarantee:AtmosphereNoise.*' tools/build.sh unit-tests
  ```

### Golden images

`JASPER_TEST_UPDATE_GOLDEN=1` rewrites the goldens a run compares (the HTML UI suite also takes
`JASPER_HTMLUI_UPDATE_GOLDEN=1`); goldens are only written on glcore, and Vulkan has to match
them. The goldens are renders of Mesa's llvmpipe (glcore) and lavapipe (Vulkan), the test image's
devices (`GpuEnvironment::isReferenceRenderer`); a comparison a hardware GPU draws differently gets
its looser limits from `test::hardwareTolerance(hardware)` (a browser-parity fixture from
`tolerance.hardware`), measured on that GPU, while the reference renderers keep the strict one. Re-baseline one suite at a time, look at every changed image before committing it, and say
in the commit why it changed:

```sh
JASPER_TEST_UPDATE_GOLDEN=1 UNIT_SUITE=core UNIT_TEST_ARGS='--gtest_filter=RenderGpu.*' tools/build.sh unit-tests
GRAPHIC_BACKEND=vulkan UNIT_SUITE=core UNIT_TEST_ARGS='--gtest_filter=RenderGpu.*' tools/build.sh unit-tests
```

An HTML UI frame that records what the last drawn one did is not replayed (S92 R1). A test that
counts a replay's passes, draws or caches frame after frame turns that off for its scope
(`FrameReuseMode replayed(false)`, `TestRenderCommon.h`). `JASPER_HTMLUI_VERIFY_KEPT=1` makes the
golden harnesses draw a second frame and compare every kept frame with a fresh replay; a
difference fails the comparison and logs `[HTML UI] kept frame differs`:

```sh
JASPER_HTMLUI_VERIFY_KEPT=1 HTMLUI_TEST_ARGS='--gtest_filter=*Golden*:RenderP1*:RenderPrimitive.*:RenderClip.*:RenderFilter*' tools/build.sh htmlui-tests
```

The cooked fixtures of the texture format test (`engine/tests/core/fixtures/texture_formats/`, S14
AC8: every `GpuTextureFormat` as a cooked 32 px KTX2 with the CPU decode of each level, which
`TextureFormatsGpu` compares the GPU's sampling with) come from the editor's encoders and
decoders. `JASPER_TEST_UPDATE_FIXTURES=1` rewrites them; otherwise `TextureFormatFixtures` checks
that they are complete and that the editor still decodes them the same:

```sh
JASPER_TEST_UPDATE_FIXTURES=1 UNIT_SUITE=editor UNIT_TEST_ARGS='--gtest_filter=TextureFormatFixtures.*' tools/build.sh unit-tests
```

The cooked families of `tools/test-projects/texture-formats` (the web gate and the Android
emulator run) are rewritten with `tools/test-projects/texture-formats/make_assets.sh` after
`tools/build.sh linux`.

The post FX goldens (`tools/mcp/tests/test_post_fx_golden.py`, S13) live in
`tools/mcp/tests/golden/post_fx/` and are rewritten with `JASPER_POST_FX_UPDATE_GOLDEN=1`, except
`defaults.png`: the post-processing fixture with every field at its default, captured by that test
on the editor before S13 (oe-port `8d78ae763`, after S10 and S12), which the S13 editor must match exactly. Re-capture
it only from an editor without S13's changes.

## No silent green

- `tools/ci/gtest-gate.py` reads the googletest XML of every run and fails when the file is
  missing (the binary crashed), when no test ran (a filter that matches nothing is not a pass),
  when fewer tests ran than expected, when a test failed, or when more tests were skipped than
  allowed (0, except the HTML UI suite's recorded 74). It lists every disabled test. The test targets
  go through it; `tools/ci/test_gtest_gate.py` tests it.
- Declared tests are the tests that ran plus the disabled ones. A test that flakes twice in a week
  is quarantined with a `DISABLED_` prefix and a tracking issue; the gate's list keeps it visible.
  Opt-in tests that need what the repository does not hold (`VatImportSideFx.*`: the SideFX VAT 3
  tutorial exports, `JASPER_VAT_SIDEFX_EXAMPLES`) or are measurements to run by hand
  (`EntityDestroyScaling.Profile`, `JASPER_DESTROY_PROFILE`) are `DISABLED_` too, never a skip:
  `--gtest_also_run_disabled_tests` with the filter runs them.
- A behavioural claim needs a red control: revert the behaviour locally, show the test failing
  (paste the output into the pull request), restore it. A bug fix shows the test red before the
  fix and green after.
- The XML stays in `build/test-results/`.
- The first tests of an area are characterization tests: they pin today's behaviour. A change
  that alters that behaviour on purpose updates those tests in the same commit and says so.

## Writing load-robust tests

The suites can run on shared machines, next to builds and other suites (`-j 3`): there a frame
of a software-rendered editor or player takes 0.1 to 0.3 s, a background job seconds, the main
thread misses a 1 s watchdog threshold on its own. A test that passes only on a quiet machine
hides real regressions behind re-runs. So (BF12):

- **Wait for the state, not for time.** Ask for the condition until it holds; the deadline is only
  a hang guard, never the expected duration. `test_crash.py::test_health_off_main` asks
  `get_editor_health` until it reports the hang, where a fixed sleep missed its start.
- **Game time, not wall time.** In Play, `play start` with `fixed_fps` and `auto_pause` runs the
  game only inside `wait` / `send_input`, each frame exactly 1/N s, and
  `wait {"until": ..., "frames": cap}` bounds it in frames. A probe that samples a window of game
  time narrower than a frame step skips it at a low frame rate (Engine caps a frame at 0.25 s):
  `test_lattice_anim.py` sampled clip time 0.3 to 0.5 s, which 4 fps stepped over. A player:
  `run_build` with `after_ready`, `fixed_fps` and `quit_after` (or `screenshot_frame`) captures
  the player's own frame N frames after it got ready, not a window N seconds after the launch.
- **A screenshot is of loaded content.** The editor's `screenshot`, the player's `--screenshot`
  and the readiness line wait for shaders being made and textures loading (a frame drawn while a
  texture loads shows a stand-in for it) and fail naming them past their timeout, so a golden
  comparison never meets a stand-in.
- **Make preconditions explicit.** Background work a test relies on finishes first:
  `HotReloadServiceTests.ExternalRenameKeepsTheGuidThroughTheWatcher` calls
  `AssetDatabase::waitForBackgroundWork()` before the rename, because R5 matches a file moved
  without its meta by the content hash the background hasher computes.
- **Pick records by what identifies them.** A loaded machine produces real events of its own (a
  stall past the threshold is a real hang report): find the debug hang's report by its phase, not
  as the first or the newest.
- **Keep random parts out of assertions.** Match file names, not full paths under a random temp
  folder (`FileWatcherTests`: `je-watch-<random>` holds "4913", vim's probe name, one time in 600).
- **A budget is a benchmark.** MCP tests report wall-clock budgets with `harness.over_budget`,
  units with `perfSlack()` (`JASPER_TEST_PERF_SLACK`); both are enforced by the benchmark run
  (C, `RB_SLOTS=2`). The HTML UI gates take the least of several CPU-time measurements of the calling
  thread (`PerfFixtures.h`: `gatedCpuMs`); one whose budget is near the step's cost on a build
  server (`MarkdownHtml.Perf20KB`: 1.3 ms of 2 there, 0.27 ms on a quiet one) is enforced only when
  `JASPER_HTMLUI_PERF_SLACK` is set (`benchmarkPerfSlack()`):
  `JASPER_HTMLUI_PERF_SLACK=1 HTMLUI_TEST_ARGS='--gtest_filter=MarkdownHtml.Perf20KB' tools/build.sh htmlui-tests`.
  Scaling a timeout with a load factor is the last resort, and a test never asserts less to pass.
- **Prove it under load.** Run the test where it failed, under deliberate load, before and after:
  `--gtest_repeat=50` for a unit test, 20 runs for an MCP test, in parallel lanes next to busy
  loops in the image (`tools/build.sh exec linux ...`; the container's `--cpus` keeps the load off
  other jobs) or next to a full build. The run on the unchanged branch is the red control.

## How a spec adds tests

1. Put unit tests where the table above says, named as above. Use `TempDir` for files and
   `EXPECT_NO_ENGINE_ERRORS()` where the engine logs.
2. Rendering changes add a `*Gpu` test with a golden in `engine/tests/core/golden/`, created on
   glcore and matched on Vulkan.
3. Agent-facing features add MCP tests, CI-capable (`CI = True`, own project).
4. Run `tools/build.sh unit-tests` (and the suites of the touched area); record
   the red control.
5. Code must build warning-free with `WERROR=1` (below).

## Build options and presets

`CMakePresets.json` (editor tree) and `engine/CMakePresets.json` (standalone engine tree, never
copied into the editor install or an export) hold the standard configurations:

| Tree | Presets |
|---|---|
| editor | `linux-release`, `linux-debug`, `linux-vulkan-release`, `linux-asan`, `linux-tsan`, `linux-unity`, `linux-ci`, `windows-msvc-release`, `windows-msvc-debug`, `windows-msvc-asan`, `windows-vs2022`, `macos-release`, `macos-universal-release`, `macos-asan` |
| engine | `engine-linux-release`, `engine-linux-debug`, `engine-linux-tests`, `engine-linux-tests-vulkan`, `engine-linux-asan`, `engine-linux-tsan`, `engine-windows-msvc-tests`, `engine-macos-tests`, `engine-web-debug`, `engine-web-release`, `engine-web-threads` |

```sh
cmake --preset linux-ci && cmake --build --preset linux-ci && ctest --preset linux-ci
cmake -S engine --preset engine-linux-tests && cmake --build --preset engine-linux-tests   # (from engine/)
```

Presets build into `build/presets/<name>`; `tools/build.sh` uses them with its historical
directories (`-B build/linux/editor`, ...) and adds the ccache launcher, which presets never set.
The Windows MSVC presets need the developer environment (`vcvars64`); Android stays on Gradle and
iOS on the Xcode workspace. `tools/ci/check-presets.sh` configures every Linux preset and checks
the option errors.

| Option | Default | Effect |
|---|---|---|
| `JASPERENGINE_TESTS` | OFF | the tree's unit-test target (`jasperengine-core-tests` in `engine/`, `jasperengine-editor-tests` in the editor tree) |
| `JASPERENGINE_SANITIZE` | empty | `address;undefined` or `thread` on every target of the tree (below) |
| `JASPERENGINE_WARNINGS` | ON (editor tree), OFF (`engine/`) | the warning set on our own targets |
| `JASPERENGINE_WERROR` | OFF | warnings of our targets are errors (needs `JASPERENGINE_WARNINGS`) |
| `JASPERENGINE_UNITY_BUILD` | OFF | unity builds of our own targets, 16 sources per unit |
| `JASPERENGINE_PCH` | ON (editor tree), OFF (`engine/`) | precompiled headers of our own targets, GCC and Clang (below) |
| `JASPERENGINE_LINKER` | AUTO | lld for Debug and RelWithDebInfo builds that ship nothing; `DEFAULT`, `LLD`, `MOLD`, `GOLD` |
| `JASPERENGINE_DEBUG_INFO` | `full` (a first configure: the environment's `JASPERENGINE_DEBUG_INFO`) | `lines`: line tables only wherever the tree has debug information (below) |
| `JASPERENGINE_VENDORED_UNITY` | ON, OFF for a shipped game | Jolt unity-built |

`engine/CMakeLists.txt` is also the top-level file of every exported game, so all of these default
to off there, and the exporter never sets them: a game configures and builds exactly as before.

### Navigation OFF: `tools/check-navigation-off.sh`

A project with Project Settings > Navigation > Include In Builds off exports with
`JASPERENGINE_NAVIGATION=OFF`: Recast/Detour is not compiled, every navmesh bake, query and agent
fails and logs once, and Nav Grids keep working. `NavStubTest` checks that, and it is compiled only
in such a build, which no other suite makes (S74 R28):

```sh
tools/build.sh exec linux tools/check-navigation-off.sh     # build/navigation-off, build/test-results/navigation-off.xml
```

It configures the standalone engine (`engine-linux-tests`, `-DJASPERENGINE_NAVIGATION=OFF`, warnings
not errors), builds `jasperengine-core-tests`, runs `NavStubTest.*:NavGridTest.*` through the
no-silent-green gate, and fails unless at least two `NavStubTest` tests passed (a tree that still
compiles navigation in runs none). The first run builds the whole engine (the switch is a public
define); later runs are incremental. `tools/check-changed` plans it for a navigation or engine CMake
change; nothing else runs it, CI included.

### Dialogue OFF: `tools/check-physics-off.sh dialogue-off`

A project with no `.dialogue`, Dialogue Runner or script naming `Dialogue` exports with
`JASPERENGINE_DIALOGUE=OFF` (dialogue-graphs.md R15): `engine/core/dialogue` is not compiled and the
Lua names `Dialogue` and `DialogueRunner` are stubs that log once. The module-off variant of
`tools/check-physics-off.sh` builds that engine (`build/physics-off-dialogue-off`); the stubs'
test, `DialogueStubTest.LogsOnceWhenNotCompiled`, binds them on a Lua state of its own, so it runs in
every core build:

```sh
tools/build.sh exec linux tools/check-physics-off.sh dialogue-off
```

### Sanitizers

```sh
SANITIZE=address,undefined tools/build.sh unit-tests   # build/linux/core-tests-address-undefined, Debug
SANITIZE=thread UNIT_PROCESSES=6 UNIT_TEST_ARGS='--gtest_filter=-*Gpu*' tools/build.sh unit-tests
SANITIZE=address,undefined tools/build.sh linux        # an instrumented editor: build/linux/editor-address-undefined(-install)
SANITIZE=address,undefined tools/build.sh mcp-tests tools/mcp/tests/test_protocol.py   # MCP tests on that install
SANITIZE=address,undefined HTMLUI_TEST_ARGS='--gtest_filter=-*Golden*' tools/build.sh htmlui-tests
```

`engine/cmake/JasperSanitizers.cmake` adds `-fsanitize=<list> -fno-omit-frame-pointer` to every
target of the tree, vendored libraries included (uninstrumented code gives TSan false positives),
plus `-fno-sanitize-recover=undefined -fno-sanitize=vptr,pointer-overflow` with `undefined` (`function` too on
Clang), `-O1` in Debug (at `-O0` the editor test binary's instrumentation data alone passed the
2 GB that x86-64's small code model reaches, and it did not link; GCC's ASan pads and describes
every UBSan check's record, and the pointer-overflow checks, about a third of them, took it past again
at `-O1`), and defines `JASPERENGINE_SANITIZE_ADDRESS`, `_UNDEFINED` and `_THREAD` so tests can relax time budgets.
`thread` with `address` is a configure error, as are `thread` and `undefined` on MSVC and any
sanitizer on Emscripten, Android or iOS. On MSVC, `address` switches to the DLL runtime, drops `/RTC1`,
links with `/INCREMENTAL:NO`, defines `_DISABLE_STL_ANNOTATION`, and copies
`clang_rt.asan_dynamic-x86_64.dll` next to every executable so they start from a plain shell.

A sanitizer `linux` build installs like a normal one, unstripped (the reports need the symbols),
into `build/linux/editor-<sanitizers>-install`: its build type is Debug by default, so the install
rules' configurations (`JASPERENGINE_INSTALL_CONFIGURATIONS`) add Debug and RelWithDebInfo when
`JASPERENGINE_SANITIZE` is on. `SANITIZE=... tools/build.sh mcp-tests` runs the harness on that install
(`JASPER_EDITOR` names it, with TSan's `setarch` wrapper); a sanitizer report ends the editor, and so the test.
Leak checking is off in that run: the editor's exit reports what Xvfb's unloaded GL driver kept, frames of an
unmapped module that no suppression can name. The unit tests hold the leak check.

`tools/build.sh` passes these runtime options on every run:
`ASAN_OPTIONS=abort_on_error=1:detect_leaks=1:strict_string_checks=1`,
`UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:suppressions=tools/sanitizers/ubsan.supp`,
`LSAN_OPTIONS=suppressions=tools/sanitizers/lsan.supp`,
`TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1:suppressions=tools/sanitizers/tsan.supp`.
The suppression files list third-party code only (Mesa, X11, fontconfig, vendored libraries),
each entry with its reason. Engine and editor code is never suppressed: fix it.

GCC 11's TSan (the Linux image) does not intercept `pthread_cond_clockwait` or
`pthread_mutex_clocklock`, which libstdc++ calls for every steady-clock wait
(`std::condition_variable::wait_for`, `wait_until` on `steady_clock`, `std::timed_mutex::try_lock_for`):
it misses the unlock inside the wait, reports double locks there, and, since a `std::mutex` never
tells TSan it is gone, breaks the next mutex at its address (reports of races under a mutex both sides
hold). Nor does it intercept `__longjmp_chk`, which `longjmp`, `_longjmp` and `siglongjmp` compile to
under `_FORTIFY_SOURCE` (Ubuntu's GCC defines it from `-O1`): it never unwinds its shadow stack on a
jump, so every Lua error and coroutine yield grew the stacks it records (`CoroutineTest`'s 10,000
suspended coroutines held 15 GB) until the shadow stack ran past its end (a SEGV inside TSan), and a
handler left by `siglongjmp` (`CrashGuard`) stayed "inside a signal". So a GCC TSan build on Linux links
`engine/cmake/TsanInterceptors.c` into every executable and shared library (`JasperSanitizers.cmake`
compiles it at configure time and adds it to the link options): its definitions come before libc's and
call the intercepted `pthread_cond_timedwait`, `pthread_mutex_timedlock` (the deadline on the realtime
clock) and `longjmp`. `TsanInterceptors.*` fails under TSan without it. Engine and editor code waits
and jumps as it would anywhere; `jobs::detail::timedWait` (`jobs/detail/TimedWait.h`) and the
`try_lock` loops of `Logger.cpp` (`lockUntil`) and `io/watch/backends/Backends.h` (`lockWithin`)
predate the shim. `Crash*` and `HangWatchdog.*` run under TSan with the rest. The GPU suites run
with `halt_on_error=1` too: `tsan.supp` has Mesa's `swrast_dri.so`, whose reports are about its own mutexes. A budget
in wall clock is printed under a sanitizer, never enforced there: `perfSlack()`, or the build's
`JASPERENGINE_SANITIZE_*` where a test's own limit is unconditional.

### Warnings

`jasperengine_target_warnings()` (`engine/cmake/JasperWarnings.cmake`) puts
`-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare`
(MSVC: `/W3 /wd4244 /wd4267 /wd4305`) on `jasperengine`, the editor executables, the project
executable and the test targets; `JASPERENGINE_WERROR` adds `-Werror -Wno-error=deprecated-declarations`
(MSVC `/WX`). Vendored libraries keep `-w`/`/w` and `SYSTEM` includes. `tools/ci/warning-summary.py` counts
a build log's warnings per target.

Werror is enforced with GCC in CI's `linux` and `unit` lanes (`WERROR=1`). It is never enforced on
Emscripten, the Android NDK, the Xcode workspace or exported projects: those compilers move under
us and compile user code. Code from any stream must build warning-free with GCC.

**The ratchet.** These groups are off today; turning one on is a change of its own, with its
cleanup: `-Wsign-compare` (GCC/Clang), and MSVC's `C4244`, `C4267` and `C4305` (conversions
that lose data). `-Wunused-parameter` and `-Wmissing-field-initializers` stay off by design.

### Unity build

`JASPERENGINE_UNITY_BUILD=ON` (`UNITY=1 tools/build.sh linux`, preset `linux-unity`) merges the
sources of our own targets 16 at a time (`UNITY_BATCH=<n>` for another size, in a tree of its own);
Objective-C++ and generated sources are always compiled alone, and a source that cannot share a unit
is listed in `jasperengine_skip_unity_build(REASON ... SOURCES ...)`: today the sources that include
Xlib (macros such as `None` and `Status`), the two that replace the global `operator new`, and whole
trees (the HTML UI, the MCP tools, Title Art...) that keep one generic helper set per file. Which
sources share a unit moves whenever a source is added or removed, so nothing at file scope may reach
the next source:

- A test source (`engine/tests`, `editor/tests`) keeps its code, its `using namespace` lines and its
  helpers in a namespace of its own, `namespace <FileStem>_cpp { ... }` (`<dir>_<FileStem>_cpp` when
  another source has the same name), with the tests inside it: an anonymous namespace at global
  scope, or inside a namespace other files open too, is the same one for the whole batch. Tests that
  live in the namespace they test nest it: `namespace jasperengine::editor::unity::UnityYamlTest_cpp`.
  Only named namespaces (definitions of what a header declares, `*TestAccess` friends) and macro
  calls stand outside it.
- In an engine or editor source, a `using namespace` at namespace scope names only `jasperengine` or
  `jasperengine::editor` at global scope, or sits inside a namespace no other file opens; a test source
  has none outside its own namespace, a header none at global scope but `jasperengine`. A source
  that implements a namespace puts its code in `namespace jasperengine::x { ... }`; one that uses
  another namespace's names qualifies them (`terraincore::TileCoord`).
- A global alias (`using Json = ...`) gets a name of the file's own, and a macro is `#undef`ined at
  the end of its file.
- Each header's include guard is its own: a unit that includes two headers with one guard loses the
  second.
- A name two namespaces in sight both declare is spelled out: an engine header's and an editor
  one's (`SelectionState`, `pixelart`, `cook`, `test`), or two namespaces a source opens
  (`pixelart::RgbaImage` and `pixelart::cleanup::RgbaImage`). Which of them a unit has seen depends
  on its neighbours' includes, so a batch of other sizes finds what 16 does not.

`tools/unity_wrap.py [file...]` puts a test source in that layout (`--check` lists what it would
wrap). `tools/check_unity_scope.py` (the lint lane) checks the first two rules and the include guards; its
`NOT_UNITY` list names the trees that are never unity-built. The others need a compiler: the nightly
builds `tools/build.sh linux` and both `unit-tests` trees with `UNITY=1`, and a build at another
batch size (`UNITY=1 UNITY_BATCH=23`) moves every boundary.

### Build speed

`docs/specs/S33-build-speed.md` has the measurements behind these and the tools to repeat them:
`tools/perf/build-bench.sh <label> <scenario>` (in the build image: clean, warm-cache, no-op and
edit rebuilds of one tree, with the host's load recorded) and `tools/perf/build_stats.py` (where a
`.ninja_log`'s time goes, header fan-out from `ninja -t deps`, header parse costs, `-ftime-report`).

- **Precompiled headers** (`JASPERENGINE_PCH`): `engine/cmake/JasperPch.h` (standard headers) for
  the engine, test and project targets, `editor/EditorPch.h` (plus `json.hpp` and yaml-cpp) for the
  editor's. Only our own C++ sources get them; a source with compile options of its own
  (`-mavx2`, `-ffp-contract=off`, ...) and the vendored sources compiled inside our targets do not.
  Nothing of ours goes in a precompiled header: it would make every unit depend on it. On in the
  editor tree and in `tools/build.sh`'s Linux development and test trees; off for exports, web,
  Android and players, which therefore check that every source includes what it uses. Not on MSVC
  (sources define `_USE_MATH_DEFINES` before `<cmath>`) or with the Xcode generator. CI turns them
  off everywhere (`JASPERENGINE_PCH=OFF` in `ci.yml`, which `tools/build.sh` and
  `tools/ci/macos.sh` pass to every tree; set it to reproduce a lane exactly).
- **ccache** needs `sloppiness = pch_defines,time_macros` to cache a unit that uses a precompiled
  header; `tools/build.sh` sets it in the Linux images (no Linux unit uses `__DATE__`/`__TIME__`).
  A fresh tree at the same path then hits every unit while the cache holds the header's own entry:
  a unit hashes the `.gch`, and two GCC builds of one header differ in their bytes, so once that
  entry is evicted every unit built on it misses (a cache cut to 58 % of a core-tests build gave
  15 % hits). Measured on the core-tests tree (6 CPUs, 1,900 units, host load 11-23): cold 1,403-1,575 s with
  precompiled headers, 1,460 s without; warm 126-141 s with, 90 s without. Hence CI's `OFF`. In the
  Android image ccache names the compiler by `--version`: the NDK is unpacked in each container, so
  its mtime changes every run.
  `base_dir` is not set: it would hand the compiler relative paths and change `__FILE__`.
- **Debug information** (`JASPERENGINE_DEBUG_INFO`, `engine/cmake/JasperDebugInfo.cmake`): `lines`
  turns every `-g` a tree gets (Debug and RelWithDebInfo, a shipped game's split symbols) into GCC's
  `-g1` or Clang's `-gline-tables-only` (Emscripten included); a Release tree without debug
  information gets none, and MSVC keeps `/Z7` (it has no such level). Backtraces, crash reports and
  sanitizer reports still name each frame's function, file and line (the logger's backtraces use the
  dynamic symbols, `dladdr`); a debugger sees no types or local variables. CI builds every tree with
  it (`JASPERENGINE_DEBUG_INFO=lines` in `ci.yml`; `tools/build.sh` passes `-DJASPERENGINE_DEBUG_INFO`
  to each tree it configures, `full` when unset, and the variable into the image, where the games the
  editor configures take it as their default; `tools/smoke-test.sh` passes it too), so the lanes'
  ccache entries fit the budget ("CI"). Nothing else sets it: local builds, `build-release.yml`'s
  editors and players, and the games users export keep full debug information. Set it to reproduce
  a lane exactly.
- **Linker** (`JASPERENGINE_LINKER=AUTO`): lld (the Linux image installs it) for Debug and
  RelWithDebInfo builds that ship nothing, where GNU ld spent 20-53 s per link; Release builds,
  the editor release and every shipped game keep the toolchain's linker.
- **Editor objects once**: `jasperengine-editor-objects` holds the editor's sources but `main.cpp`;
  the editor, its Windows command-line twin and the editor test targets link it.
- **Vendored libraries**: Jolt is unity-built where nothing ships (`JASPERENGINE_VENDORED_UNITY`);
  the others build source by source, and ccache serves them to every tree of a configuration.
- **Header fan-out** (S72): `JASPERENGINE_EXPLICIT_COMPONENT_INCLUDES`, defined on the engine's and
  the editor's targets (and the editor's tests, through the editor's definitions), turns off the
  includes `registry/EntityRegistry.h` and `object/GameObject.h` keep for code
  outside the engine: a source there includes each component and object it uses
  (`component/Transform.h`, `object/Mesh.h`), and a header that only names them takes
  `ecs/ComponentFwd.h` or a forward declaration. A game's code, the exported template and the core
  tests build without it and see everything as before. `tools/check_fanout.py` (run by
  `tools/check-changed` and CI's `linux` lane; `--table` prints the numbers) fails when a component
  header rebuilds more than 150 editor units, or the median one more than 80, from the tree's
  `ninja -t deps`.
  `tools/check_headers.py` compiles each header alone, without the precompiled header; `tools/check-changed`
  runs it on the headers a change edits. "Incomplete type" in a new source of `editor/` or `engine/core/`
  means an include this file used to get by accident: add it there, not to a hub.

- **C++-script games** (S30's Compile builds) build in a compile tree per kit in the user cache
  (`<cache>/jasperengine/compile-builds/<key>/`), shared by every project of that kit: the engine
  is compiled once and a game compiles its own units. A project's runtime settings (window,
  logging, crash options) are definitions of its executable only and reach the engine through
  `PlatformConfig`, so changing them recompiles a few units.

## CI

GitHub Actions (`.github/workflows/`) runs on every pull request to `main`, in the merge queue, on
every push to `main` and in the advisory run it dispatches, every night and for a release. Each step is a one-line call to a script in this
repository, in the same Docker images `tools/build.sh` builds, so every lane reproduces locally with
the command its report prints. The design is `docs/superpowers/specs/2026-11-12-ci-design.md`.

### Lanes

Jobs of `ci.yml`; a lane's command is also its repro.

| Lane | Runs |
|---|---|
| `changes` | `tools/ci/plan_lanes.py`: `tools/check-changed`'s plan for the diff, widened by CI's rules below; uploads it as the artifact `plan` |
| `lint` | the repository's and the workflows' lints |
| `linux` | `WERROR=1 tools/build.sh linux`; its editor install feeds `mcp` and `smoke` |
| `unit` (two jobs per test binary: `core-1`, `core-2`; `editor-1`, `editor-2`) | `UNIT_SHARD=<k>/2 UNIT_SUITE=<suite> UNIT_TEST_ARGS='--gtest_filter=<f>' WERROR=1 tools/build.sh unit-tests`, plus in `core-1` the scalar picking rerun and, when planned, the crash ctests (`UNIT_CTEST=crash`: "Native crash diagnostics"); each part after compiling half the objects (`UNIT_BUILD_PART=<k>/2`) and taking the other half from the other part (below); in the advisory run with `--gtest_shuffle --gtest_random_seed=<seed>` added (below) |
| `asan` (one job per test binary: `core`, `editor`) | `SANITIZE=address,undefined UNIT_SUITE=<suite> UNIT_TEST_ARGS='--gtest_filter=<f>-*GpuSlow*' tools/build.sh unit-tests`, the unit lane's filter (on a PR: below) without the `*GpuSlow*` suites (the nightly runs them under ASan); the editor job prints how much of x86-64's 2 GiB relocation reach its test binary uses (`tools/ci/reloc_reach.py`), with a warning annotation past 90 % |
| `htmlui` | `HTMLUI_PARALLEL=4 JASPER_HTMLUI_PERF_SLACK=3 WERROR=1 tools/build.sh htmlui-tests`: runs 4 balanced shards in parallel on one VM (perf suites isolated sequentially afterwards) |
| `mcp` (one job per shard) | `tools/ci/mcp_shard.sh <k> build/ci-plan`: the CI suite's planned files (hybrid pool on PRs/`merge_group`/`full`: shards `1..4` with `-j 2` on Namespace 8x16 + up to 16 overflow shards with `-j 2` on free `ubuntu-latest`; `advisory` up to 16 shards on `ubuntu-latest`), without the fixture project |
| `smoke` | `SMOKE_METHOD=compile tools/smoke-test.sh tools/fixtures/post-processing`, the prebuilt `tools/fixtures/unified-lighting` and a project from each template |
| `web` | `tools/build.sh web && tools/build.sh web-gate`; the queue and full runs also the `core-utilities` and `texture-formats` gate projects, which a push builds without their gates; path-gated to `WEB_LANE_INPUTS` |
| `android` | `tools/build.sh android` (`ANDROID_ABIS=arm64-v8a` on a PR; every ABI on a push, in the queue and full runs); path-gated to `ANDROID_LANE_INPUTS` |
| `windows` (parallel jobs: `windows-editor`, `windows-engine-glcore`, `-d3d11`, `-vulkan`) | `tools/ci/windows.sh <step>` on `windows-latest` with MSVC: the editor with its CPU unit tests (`TEST_SUITES=editor`, `TEST_PARALLEL=4`, reported as `windows-editor-tests`, stopped after `TEST_TIMEOUT`), the call CLI, and the Compile build of `tools/fixtures/post-processing`; the engine on each backend, OpenGL's with the core tests (`TEST_SUITES=core`, `TEST_PARALLEL=4`), each engine leg on a PR and in the queue only for its inputs (below). Each job keeps its own ccache entry |
| `macos`, `ios` | `tools/ci/macos.sh <step>` on `macos-latest`: the editor (arm64), the engine, the CPU unit tests, a Compile build of a fixture; `XCODE_CAS=build/.cache/xcode-cas tools/ci/macos.sh xcode ios` (and `macos`) for the Xcode project, through Xcode's compilation cache |
| `linux-clang` | `WERROR=1 tools/ci/linux_clang.sh`: `tools/toolchains/test_linux_toolchain.py` `NinjaRebuildTest` in the image (a second Ninja build of a C and C++ probe with nothing changed does no work, a touched source rebuilds its unit alone; skipped on a host without the toolchain, a failure here), then the Linux players' configuration (the full variant, every module, release) with the pinned Clang toolchain (S102 R18, R20), warnings as errors, and the player's `.comment` must name Clang and LLD; blocking, for an engine or Linux toolchain change (below) |
| `prebuilt-enginelib-linux` | S102 R16: the Linux full-variant engine library archive (`PLAYER_VARIANTS=full PLAYER_ZIP=1 tools/build.sh players`), its checks (`tools/ci/check_enginelib.py`: R14's size, no per-game unit, its toolchain record), then `tools/ci/enginelib_link.py --platform linux --compare-local` (AC3, AC6) with the `linux` lane's editor; for an archive-path change (below); advisory until it has been green on `main` for a week |
| `website` | `cd website && npm ci && npm run check && npm run build` (the site's lint, type check, tests and build), Node from `website/.nvmrc`; only for the site and the lane's own definition (below) |
| `report` | writes the PR comment (below) |
| `check` | the one required status, `Check` (`tools/ci/check_gate.py`): green only when every lane that had to run passed |

`Check` treats a skipped lane as passed only when `changes` said the lane was not needed. A test lane
that ran no test, an MCP shard that ran no file, a unit job (`unit-core-<k>`, `unit-editor-<k>`), an
HTML UI job (`htmlui-<k>`) or an ASan job (`asan-core`, `asan-editor`) without a report or that ran no
test, or a merge-queue or full run that skipped a lane turns it red. The skips the queue may make are of an advisory lane or test
run that `changes` planned off for being advisory (`lanes.json` `advisory_off`), and the planned ones
(`queue_off`): an affected-test lane whose selection is empty, `ios`, `macos` and the path lanes by their rules (below).

**The halves.** The core tests' run is most of their lane (48 of 64 min, run 48820313378), as are the
HTML UI tests' (58 of 69 min): each job runs half the suites a filter selects (`tools/ci/unit_split.py
args`), balanced by the suites' seconds in `tools/ci/unit-timings.json` (the mean of whole runs' XML,
`unit_split.py timings`; a suite it does not hold weighs its tests at the recorded mean; the editor's
halves by test count). Every selected test runs in exactly one half; a selection of one test runs in
both, so no half runs nothing. A push builds each tree in one job.

**The editor parts.** The editor tests' build is most of their lane (runs 43737549764 and 43773511699:
the build 110 and 137 min, the 5,268 tests 7 min). Each part (`tools/ci/plan_lanes.py` `UNIT_PARTS`)
compiles every other object into the restored ccache, uploads the files that added
(`unit-editor-<k>-ccache`, a day), and waits for the other part's (`tools/ci/unit_split.py wait`): no
longer than its own part took, not at all when that part has not started or ended without them, or
when its own part compiled under a tenth of its objects (a warm cache: the other part's hit too). It
then builds the binary from the cache, compiling whatever it did not get, and runs its shard. A push
runs no test and builds the editor tests in one job (`unit-editor`), which makes the deps dump and
keeps the cache: a second part there compiled up to 2,083 objects (10 min) into a volume it never
committed while the first went on without them (push runs 46205691910, 46210728723). The core parts
do the same. The hits need a configure whose objects do not depend on a precompiled header built in
the job: a GCC `.gch` is not the same bytes twice, so a unit built on the other part's misses. A skipped MCP test fails its shard unless `tools/ci/mcp-allowed-skips.txt` lists it
with the reason and the lane where it does run; a new entry is reviewed like any change.
PR and merge-queue shards run without `JASPER_SLOW_BUILD`: the tests that build a real game (an hour
or more each, cold) skip there and run in the nightly, and the smoke lane builds and launches games
on every change a game's build reads.

**Advisory lanes during rollout.** `ci.yml`'s `ADVISORY_LANES` holds `unit asan htmlui mcp smoke`
until `main` is green through CI, and `windows-editor-tests` (the Windows editor job's test run,
reported apart from the job, until the suite passes on Windows): `Check` ignores their failures and
does not wait for them (its `needs` are `report`'s without them, which `tools/ci/test_check_gate.py`
checks), and the report, which waits for every lane, shows them first, marked advisory. Lint and the platform builds always block, the
Windows jobs' builds and the core tests' run included. Since an advisory lane cannot block a merge,
the merge queue does not run it (`tools/ci/plan_lanes.py --advisory "$ADVISORY_LANES"`): of `unit`
(every job of it), `asan`, `htmlui`, `mcp`, `smoke` and `windows-editor-tests` (the editor leg still
builds), the ones the list names; taking a lane off the list puts it back in the queue, and the lane
(a job) must join `check`'s `needs` too. Lint and the platform lanes run in the queue whatever the list says. The advisory run a push to
`main` dispatches runs what the queue left out instead, as the queue would have (below), so every
merged change still gets their results, in that run's report and the `advisory-red` issue. The one
exception is the affected tests (below): `unit`, `htmlui` and `mcp` run their selection and block on a
pull request and in the queue though the list names them, so they are in `check`'s `needs`.

### How the MCP shards are balanced

`changes` plans the `mcp` lane's shards (`tools/ci/plan_lanes.py`, `tools/mcp/shard.py plan`): each
file is one chunk (one editor, its tests in order), a `TESTS_INDEPENDENT` file's tests are cut into
chunks of about 10 min, and the chunks go longest first to whichever of a shard's workers ends first
(its plan file's `workers`, 2 on every kind of runner). The lane ends with its slowest shard,
so the times have to be right:

- **Committed timings first**: `tools/mcp/ci-timings.json` holds each CI-suite file's seconds (its
  tests summed) and each test of a `TESTS_INDEPENDENT` file, medians of PR and merge-queue shards. A
  file's tests without a time of their own share what its seconds leave (a test split since the
  refit keeps the file's total), at least the file's default when some are timed. Then the nightly's
  per-test seconds (the `mcp-timings` cache) for the files it lacks, then its default a test (the
  suite's mean). The nightly plans by its own seconds alone: its shards build the games a PR's skip.
  An unreadable file is left out, and the report's fallbacks say so.
- **The refit**: `mcp-timings-refit.yml`, daily and on demand, runs `tools/ci/mcp_timings.py fetch`
  (the `mcp.json` of the newest 20 ci.yml runs of this repository's own branches) and `refit`: one
  sample per run of each file, the median after dropping samples over 3 times or under a third of it,
  nothing from a single sample, and a new value only outside 25 % (at least 15 s) of the committed one.
  When an entry moved, it force-pushes `ci/mcp-timings-refit` and opens or updates its pull request
  (`tools/mcp/ci-timings.json` is on `CI_NOTHING_READS`: its PR runs only `changes` and `Check`).
  The GitHub App `jasper-ci-bot` (secrets `CI_BOT_APP_ID`, `CI_BOT_APP_PRIVATE_KEY`) pushes, opens
  the PR and turns on auto-merge: the workflow token may not open pull requests here, its push starts
  no pull_request run (whose `Check` the ruleset requires) and its auto-merge does not enqueue. The
  App's push runs CI as any PR's, and the merge queue lands the PR once `Check` is green.
- **The shard count**: the fewest shards that no larger count (up to 8 on a PR and in the queue) beats
  by more than the 4 min of setup each added shard costs (checkout, image, editor install: median
  236 s over 46 shards). Once the longest chunk sets the length, more shards save nothing.
- **A long test** is a piece no plan splits: the Title Art library's gate (52 to 103 min as one test)
  runs as `test_gate_<k>_of_8`.

From the PR and merge-queue runs of 2026-11-19/20 (`tools/ci/mcp_timings.py fetch`, then each plan
replayed on the measured medians): planned without timings (15 of 20 runs: the cache was gone) the 8
shards took 23 to 99 min; by the nightly's seconds (its game builds an hour each, a PR's skip them)
18 to 81 min in 7 shards; by the committed timings, 7 shards of 38 to 42 min.

### What each event runs

| | PR push | merge queue | push to `main` | advisory run | `full=true` dispatch |
|---|---|---|---|---|---|
| `changes`, `Check` | yes | yes | yes | yes | yes |
| `lint` | unless every path is one nothing reads | same | no | no | yes |
| `linux`, `web`, `android`, `windows` | when anything that builds changed | yes | yes, to warm the caches (`windows`: the editor leg's build only) | `linux` when `mcp` or `smoke` runs (their editor install); `windows` for `windows-editor-tests` (the editor leg only) | yes |
| `windows (engine-d3d11)`, `windows (engine-vulkan)` | with `windows`, when one of their inputs changed (below) | the same; the nightly builds both every night | yes (no build; `engine-vulkan` saves the Vulkan SDK's cache) | the same as the queue | yes |
| `macos` | when an Apple-only input changed (below) | when the macOS build compiles or links the change (below) | yes, to warm its cache | no | yes |
| `ios` | when an Apple-only input changed (below) | the same; the nightly builds it every night | no (no cache) | no | yes |
| `unit`, `htmlui` | the suites the plan selects, blocking (affected tests, below) | the same | build only (the caches, the deps dumps) | while advisory all, unfiltered; `unit` shuffled (below) | all |
| `asan` | the unit lane's suites when a path the sanitizers see changed; every test when the lane's settings did; else no (below) | all, unfiltered; not while advisory | build only (each binary's cache) | while advisory all | all |
| `mcp` | the planned CI-suite files, blocking (affected tests, below) | the planned files, over the group's diff against `main`, blocking | no | while advisory the planned files, over the diff since the last advisory run | the whole CI suite |
| `smoke` | when a game-building path changed | yes; not while advisory | when a game-building path changed (its cache) | while advisory yes | yes |
| `windows-editor-tests` | with the Windows editor leg | the same; not while advisory | no | while advisory yes | yes |
| `linux-clang`, `prebuilt-enginelib-linux` | for their inputs (below) | the same | for their inputs (their volumes) | no | yes |
| `website` | for the site or the lane's definition (below) | the same | no (`website.yml` deploys) | no | yes |

- **Nothing reads it**: a change only under `docs/specs/`, `docs/superpowers/`, `docs/engine-gaps/`,
  `docs/openengine-analysis/`, `docs/test-cleanup/`, `.claude/`, a root `*-LEDGER.md`, `README.md` or
  `tools/mcp/ci-timings.json` runs only `changes` and `Check`, on a PR and in the queue. The rest of `docs/` counts as building:
  the editor embeds the MCP guide, and tests read other docs.
- **Ledgers** ride in the PR of the work they record, so they cost no run of their own.
- **A merge-only update** of a pull request runs only `changes`, `lint` and `Check`
  (`tools/ci/merge_only.py`, `lanes.json` `merge_only`, the report's "Light run" line): when the new head
  only merges `main` into an earlier head whose `Check` passed in a pull_request run, optionally followed by
  commits that change only regenerated files. Each such merge must be git's own merge of its parents
  (`git merge-tree --write-tree`) but on regenerated paths, and conflict only on those. Regenerated
  (`merge_only.py` `REGENERATED`): the outputs of `AGENTS.md`'s "Generated files", `tools/mcp/budget.json`,
  the Xcode project's `project.pbxproj` and `docs/**/*.md`. Any other change, an API or git error, or no
  earlier green head runs the full plan, and the plan's output says why. The merge queue runs the full plan
  before the change lands. To run a PR's full plan anyway, push an empty commit; the repository variable
  `PR_MERGE_ONLY=off` turns the light runs off.
- **Shuffled unit tests**: the advisory run's `unit` jobs and the nightly's TSan suite add
  `--gtest_shuffle --gtest_random_seed=<seed>` to `UNIT_TEST_ARGS`, the seed fixed by the tested commit
  (`python3 -I tools/ci/unit_split.py order --sha <sha>`; an editor part shuffles its own shard). The job's
  summary and each failure's Reproduce give the command that runs that order again. Every other run keeps
  googletest's order, as does `htmlui` (`InputTest.PointersOutsideTheCanvasFocusLossAndPauseReleaseControls`
  fails with seed 13).
- **The website** (`tools/ci/plan_lanes.py` `WEBSITE_PATHS`): a change under `website/` runs only the
  `website` lane, which nothing else plans but its own definition (its job in `ci.yml`, its rule in
  `plan_lanes.py`); in the queue every other lane is a planned skip (`queue_off`). A change to
  `.github/workflows/website.yml`, which builds the site and deploys it to GitHub Pages when it changes on
  `main`, runs only `lint` (actionlint). A push of those paths alone starts no `ci.yml` run (`paths-ignore`);
  the nightly and the advisory run leave the site out.
- **Affected tests block** (`tools/ci/plan_lanes.py` `AFFECTED_LANES`): a change must not land with the
  tests it affects red. On a pull request and in the merge queue, `unit`, `htmlui` and `mcp` run
  `tools/check-changed`'s selection (the unit and HTML UI suites it names, as `--gtest_filter`; the MCP
  CI-suite files it plans, in shards) and count in `Check` though `ADVISORY_LANES` names them
  (`lanes.json` `blocking`; `check_gate.py` and the report hold them not advisory there, and the report
  says so). A lane whose selection is empty is skipped with its reason ("no unit test sees the change
  (tools/check-changed selects none)"; in the queue a planned skip, `queue_off`). A selection that is
  everything (a `.github/` change, `CMakeLists.txt`, `tools/build.sh`, the MCP harness, a header half the
  tree includes, a missing deps dump) runs the three suites whole, still blocking: the unit editor
  tests in their two parts, the MCP CI suite in at most `MAX_PLANNED_SHARDS` shards. Splitting core or HTML UI
  into more jobs would not shorten such a run, as `mcp` starts after `linux` and ends about as late.
  ASan and smoke stay advisory, deferred to the advisory run: ASan takes 63-133 min a job, and smoke is
  one job that builds every game for any engine change (no per-change selection) and ended 50-61 min
  into advisory runs 47100423905, 47112853995 and 47131781189. The advisory run and the nightly still run the whole suites.
  - Cost, modelled on the merge queue's 27 groups of 2026-11-30 to 12-03 (their PR-style selections,
    `lanes.json` `shadow`), each lane's times in advisory runs 47100423905, 47112853995 and 47131781189
    (unit core 46-53 min whole, 47 of them its tests; the editor parts 18-33 min, mostly the build; HTML
    UI 49-73 min whole, its tests 58 min, its build 7), each group's own `linux` end and the MCP shards
    `tools/mcp/ci-timings.json` plans: 14 groups gain 0-8 min (their selection ends inside the queue's
    `windows (compile)`), one 13, and 12 gain 21-47 min: the 8 that select everything (CMake, `tools/build.sh`,
    the MCP harness, a `.github/` change; HTML UI whole about 68 min, MCP about 39 min after `linux`) and 4
    that plan 213-475 MCP files. The median group goes from 41 to about 56 min (median added 8, mean 14).
    A pull request costs the same, on its own runners.
  - The rollback needs no merge: `gh variable set AFFECTED_TESTS --body off` plans them as before (the
    queue runs `unit` and `htmlui` whole and defers every advisory lane, a pull request follows
    `PR_ADVISORY_LANES`); `gh variable delete AFFECTED_TESTS` turns them back on. A `ci.yml` revert would
    itself run every affected test in the queue.
  - A test red on `main` blocks every change that selects it, a whole-suite one included (every `.github/`
    change): fix it first, or quarantine it as `AGENTS.md` says (a flaky gtest: `DISABLED_` and an issue).
- **Blocking lanes only, while GitHub's runners are the bottleneck**: with the repository variable
  `PR_ADVISORY_LANES` set to `off`, a pull request plans as the merge queue does: its advisory test
  lanes and test runs (`ADVISORY_LANES`: ASan, smoke, the Windows editor tests; and unit, HTML UI and MCP
  only while `AFFECTED_TESTS` is `off`) are planned off (`advisory_off`; the editor leg still builds), and
  its `Check` waits for lint, the platform builds and the affected tests only. They run on `main` after the merge, in the advisory run a push dispatches, as
  for the queue. The default (`on`, or no variable) runs them. Set it while the organization's 60
  concurrent hosted jobs are saturated, delete it when the backlog clears:
  `gh variable set PR_ADVISORY_LANES --body off`, `gh variable delete PR_ADVISORY_LANES`.
- **Stricter than check-changed**: any building change runs every platform lane, Web and Android
  included; a `.github/` change runs everything (ASan as below); a plan error, a missing deps dump or a missing or
  stale coverage map widens that lane to everything, and the report says why.
- **ASan on a PR** (2.5 to 5 runner-hours a run) runs the unit lane's selection only when a path the
  sanitizers see changed (`tools/ci/plan_lanes.py` `SANITIZER_INPUTS`): C/C++ sources and headers
  (`.inc` included), CMake files and presets, `docker/`, `tools/build.sh`, `tools/with-xvfb.sh`, the
  gtest gate, and the vendored libraries (`libs/`, `engine/libs/`, `editor/libs/`). When the lane's
  own settings or definition changed (`tools/sanitizers/`, `ci.yml`'s `asan` job or the workflow's
  `env`, found from the diff's lines), it runs every test of both binaries (`asan_filter_*`), since no
  selection sees them. Anything else, such as CI's other jobs and scripts, docs, MCP tests, shaders,
  assets and a test's data, skips it on the PR. The advisory run on `main` runs it after the merge, and
  shadow mode judges an ASan failure there against the PR's ASan selection.
- **macOS and iOS on a PR** build only when an Apple-only input changed (`tools/ci/plan_lanes.py`
  `APPLE_INPUTS`): the Apple and Mac platform code (`engine/platform/apple/`, `engine/platform/mac/`),
  the Xcode project (`engine/workspaces/xcode/`) and the scripts that sync its source lists
  (`tools/xcode_sync_*`, `tools/*/xcode_sync_*`, `tools/test_xcode_sync_sources.py`), the Metal shader stubs it compiles
  (`engine/shaders/msl21*`), and what the lanes run (`tools/ci/macos.sh`, `platform-common.sh`,
  `retry.sh`, the report action). A `ci.yml` change alone does not count, even one to their own jobs.
  The reason is capacity: the organization has 5 macOS runners, and on 2026-11-23 macOS jobs waited a
  median of 2 h (up to 10) while the merge queue stalled behind them. The queue is the gate: it builds
  `macos` for any change the macOS build compiles or links (below), so a macOS break still stops the
  merge, one queue run later than a PR would have shown it.
- **The path lanes** (`tools/ci/plan_lanes.py` `PATH_LANES`, S102 R16 and §10) run on a pull request, in the
  merge queue and on a push to `main` only for their own inputs, and in every run that runs everything (a
  `.github/` change, no plan, full runs, the nightly). `linux-clang` for `LINUX_CLANG_INPUTS`: the engine, the
  toolchain description (`tools/toolchains/`), the Linux image, `tools/build.sh`, the Linux player script and
  its own. `prebuilt-enginelib-linux` for the archive path: `ENGINELIB_PATHS` (the archive's CMake modules, the
  packaging scripts, the editor's selection code `editor/ExporterPrebuilt.cpp` and `*EngineLibrar*`, the R18
  description and build script, its check scripts) and a changed line of `engine/CMakeLists.txt` whose whole
  command, or a block around it, names the R6 list, the R7 fingerprint or `JASPERENGINE_PREBUILT_ENGINE`
  (`enginelib_inputs`, `ENGINELIB_CMAKE`); not an engine change elsewhere. The queue's skip of one is a
  planned one (`queue_off`). A push builds them for their cache volumes and for R16's record: the archive
  lane turns blocking once it has been green on `main` for a week (take it off `ADVISORY_LANES` and add it
  to `check`'s `needs`). It is in `ADVISORY_LANES` but no `QUEUE_DEFERRABLE` lane, so the queue still runs it.
  `tools/ci/test_plan_lanes.py` `PathLanes` (AC9).
- **The Windows editor leg in the merge queue** builds the editor and its call CLI (what `windows
  (compile)` and the CLI check use), not the editor-tests binary: its test run is advisory there
  (`lanes.json` `unbuilt`; `tools/ci/windows.sh editor` with `EDITOR_TESTS_BUILD=0`). The tree is
  still configured with its tests, so every object is the one the ccache entry holds. The binary was
  558 of the step's 3,957 build steps, about a quarter of its 110 min (run 45291112468). A pull
  request, a push to `main`, the advisory run and full runs build it. An MSVC-only compile error in an
  editor test therefore shows on `main` after the merge, in the advisory run, not in the queue.
- **macOS in the merge queue** builds and tests for any change the macOS build compiles or links
  (`tools/ci/plan_lanes.py` `macos_inputs`), and the lane's reason names the first such path:
  - `MACOS_PATHS`, what an Apple build alone reads: `APPLE_INPUTS`, Objective-C sources (`*.mm`, `*.m`),
    Mac and Apple named sources and resources (`*/Mac[A-Z]*`, `*Mac.cpp`, `*/Apple*`,
    `editor/resources/macos/`), the vendored sokol, `tools/ci/macos.sh` and the ccache actions it runs;
  - `MACOS_BUILD`: any C/C++ source or header (`.inc` and configured `*.in` files too), any CMake file
    (`CMakeLists.txt`, `*.cmake`, `CMakePresets.json`), the vendored libraries, the embedded shader
    library (`engine/shaderlib/`), what a Compile build reads (check-changed's `COMPILE_PATHS`,
    `tools/ci/compile-smoke.sh`) and the fixture it compiles (`tools/fixtures/post-processing/`);
  - `ci.yml`'s `macos` job or `env`.

  An earlier rule took a plain C/C++ or CMake change only when it named an Apple macro or setting, and
  two mac-only breaks reached `main` past it: a Linux-pinned physics hash in a C++ test (#744) and
  `std::to_chars`'s availability (#649). macOS still caps the queue (5 hosted runners and `je-mac`, a
  `macos` job a group), so a change the macOS build does not read (docs, Python tooling, MCP tests,
  other assets, a workflow change outside the `macos` job) leaves the lane planned off (`queue_off`).
  The push to `main` runs the whole lane then (`macos_full`: its CPU tests, the call CLI and the
  compile smoke, which a push otherwise skips because the queue ran them), and the nightly builds it
  every night.
- **iOS in the merge queue** follows a pull request's rule, `APPLE_INPUTS` (`lanes.json` `queue_off`, which
  `Check` accepts as a planned skip). `ios` is a compile check of the Xcode project with the same Apple
  Clang the queue's `macos` lane builds every C/C++ change with, and macOS capacity is the bottleneck. `nightly.yml`'s `ios`
  job builds the project for iOS and macOS every night, whatever changed, so an iOS-only break shows
  there within a day; the nightly's report opens or updates its issue. Full runs build it, a push
  does not (it keeps no cache). There are no iOS
  CMake toolchain files: `ios` builds the Xcode project, not CMake.
- **A merge-queue entry plans the whole group**: its diff is `git merge-base origin/main <group head>`..head,
  every PR ahead of it plus its own, not `merge_group.base_sha` (the previous entry), so the run of the
  group's last entry covers everything the queue lands with it.
- **MCP in the merge queue** is planned from the coverage map, not the whole suite: a regression the
  map misses is the nightly's to find. A planned file outside the CI suite (it needs the fixture
  project, or is `CI_EXCLUDED`) is listed under "not run in CI"; `MCP_SUITE=all` locally covers it.
- **The Windows D3D11 and Vulkan legs** (56-97 min each in merge-queue runs 45115998605 to 45216542055,
  and `windows-compile` waits for every leg, so they set the queue's floor) build on a PR, a dispatch,
  in the merge queue and the advisory run only when one of their inputs changed (`tools/ci/plan_lanes.py`
  `windows_legs`, `lanes.json` `windows_parts`, the `windows` matrix): the sokol renderer
  (`engine/renders/`) and its vendored library (`engine/libs/sokol/`), the shaders (`engine/shaderlib/`,
  their stubs in `engine/shaders/`), the shader compilers and translators (`engine/libs/shadercompiler/`:
  glslang, SPIRV-Cross), the shader data, variants and pools (`engine/core/shader/`, `ShaderPool`,
  `ShaderRender`), the Windows platform code (`engine/platform/win/`; `VulkanContext` for Vulkan), the
  engine's presets and CMake modules, `tools/ci/windows.sh`, `platform-common.sh`, the report action, and
  `ci.yml`'s `windows` job or the workflow's `env`. Also a changed C/C++ file the legs compile (the engine,
  `editor/procmat/`) whose text has backend code: a `SOKOL_<backend>` guard, D3D11 or DXGI for D3D11,
  Vulkan, SPIR-V or the `vk` API for Vulkan; and a changed CMake line that names a backend or Windows, or
  sits in an `if()`, `function()` or `macro()` that does (a source list's line is every backend's). The
  reason: the two legs compile the engine and its core tests as `engine-glcore` does, with the same MSVC,
  for one more backend, and run no test (no GPU on the runner), so all they catch is code that compiles
  for that backend alone. Generic engine code rarely breaks one backend alone; backend and shader paths
  still trigger them; and `nightly.yml`'s `windows-engine` builds both every night, whatever changed, so
  a break the rule missed shows within a day in the `nightly` issue. A push, full runs and the rollback
  (`CI_FULL_SELECTION`) keep every leg. `windows (engine-glcore)` runs whenever the lane does.
- **Push to `main`** builds what keeps a cache and nothing else (`tools/ci/plan_lanes.py` `build_only`
  lists what builds without its tests): it saves the caches (ccache per lane), and a PR restores what
  `main` saved, never what the queue did; and it publishes the deps dumps `changes` plans from (below,
  "Plan inputs"). The queue built and tested the same commit, so a push runs no check, nor any step
  the queue ran (`MAIN_STAGE` in `ci.yml`). ASan builds both binaries for their entries, the Windows
  engine legs build without their tests and `windows (compile)` and macOS make their Compile builds,
  for theirs, and `smoke` runs when a game-building path changed, for its
  entry. `android` builds every ABI and `web` the queue's two extra gate projects, as the queue does: a
  push that built only what a PR builds left the queue cold there (0-25 % and 33 % hits, 18-24 and 13-15
  min, main's runs of 2026-11-28).
- **One push run at a time.** Merge-queue groups land one push each, some minutes apart (2026-11-15
  to 20: 21 pushes, gaps of 62 s, 3 and 4 min among 20). Push runs share one concurrency group without
  cancel-in-progress: one runs, the newest waits, and GitHub drops an older waiting run before it takes
  a runner. A push run's `changes` job first waits `ADMISSION_SECONDS` (300) and steps aside, running
  no lane (`superseded_by` in `lanes.json`), when `main` moved on by then with a path that builds: the
  newer run builds and saves. A newer push that touches only paths nothing reads does not supersede it.
  Each push run plans against the head of the last push run that finished (`gh run list`), so a dropped
  run's change is still built.
- **The advisory run.** A push that builds dispatches `ci.yml` with `advisory: true` on `main`. That
  run, named "Advisory tests of main at <sha>", runs the tests of the `ADVISORY_LANES` lanes the queue
  left out, as the queue would have, plus the jobs they need (above). Advisory runs share their own
  concurrency group: one at a time, the newest waiting. Each is planned against the head of the last
  advisory run that finished, so one run tests every push since that one, and its report starts
  "Advisory tests of the changes since <sha>". With no earlier run, it runs every advisory lane and
  the whole MCP CI suite. `Check` stays green on an advisory failure, so the run keeps one issue,
  labelled `advisory-red`: opened or commented on by each run with a failing, cancelled or missing job,
  closed by the first green one. A run takes about 4.5 h (ASan). Over the pushes of 2026-11-15 to 20,
  a model with 270 min runs gives each merged change its results 5.7 h after it lands on average (at
  most 8.8 h), in 15 runs instead of 21, never two at once. Running them in every push run took 4.5 h
  but up to three runs at a time (five or six at two to four times the pushes); an hourly schedule
  averaged 5.9 h (7.5 to 7.9 h at two to four times the pushes). The unit, ASan and HTML UI jobs build
  again in the advisory run, from the entries the push runs saved (an advisory run saves none).
- **ccache in CI**: a build runs with no size limit (a cleanup in the middle of a build evicts the
  restored entries it has not reached yet, and each miss then evicts more: a PR that changed one test
  file hit 5 of 5,279 compiles). `ccache-save` then evicts every entry the run neither used nor wrote
  and prints the rest, the lane's working set, on every run; on `main` it cuts a working set over the
  lane's cap (`max-size` in `ci.yml`) to it, oldest-used first, and keeps one under it whole (ccache's
  cleanup evicts from each of its 16 subdirectories past a 16th of the cap, so under the cap it still
  cost the next linux build 238 of 5,284 compiles), recompresses it from the zstd level 1 a build
  writes to level 9 (14 % smaller: a linux sample of 296 MB took 23 s on 2 CPUs; level 12 gave 15 %,
  19 22 % in 277 s), saves it and deletes the lane's older entry (`prune`;
  the `caches` job, after every lane, deletes them again). Each lane's old and new entries would
  otherwise both live until the push's slowest lane ended, and past the 10 GB GitHub evicts the least
  recently used entries of any lane: during push run 44629653601 the repository held 11.7 GB, two
  entries of linux, unit-core and Android, and the plan inputs, the coverage map and the Vulkan SDK
  were gone. A cap below the working set loses the start of the build, not all of it. The caches
  share the repository's 20 GB (`max_cache_size_gb`, raised from GitHub's default 10 on 2026-11-24); working sets from each
  lane's `ccache-save` (no precompiled headers, line tables only: `JASPERENGINE_DEBUG_INFO=lines`,
  "Build speed"), in decimal GB (ccache's caps are decimal; `du -h` prints binary), from PR 131's
  runs 44775260806 and 44806837004:

  | Cache | Working set (GB) | With full debug information | Cap | Entry |
  |---|---|---|---|---|
  | linux | 0.87 | 1.5 | 0.95G | yes |
  | unit-core | 0.37 (0.43 on 2026-11-28, below) | 1.34 | 0.5G | yes |
  | unit-editor | 0.80 (0.89) | 4.0 | 1.0G | yes |
  | asan-core | 0.74 (0.86) | 2.1 | 1.0G | yes |
  | asan-editor | 1.58-1.62 (the whole build: 7,721 entries of 3,863 compiles; runs 44934269450, 44959473600, 44970821863 and a local build) | 4.6 | 2.2G | yes |
  | htmlui | 0.78 (2,176 compiles, Release; 0.87 of 2,305) | 1.66 | 1.0G | yes |
  | macOS | 0.81 with the Compile build, which a push makes for it (PR run 45075106333) | 1.30-1.37 | 0.9G | yes |
  | Windows editor | 0.92 (MSVC: `/Z7` as before) | 0.91 | 0.95G | yes |
  | Windows OpenGL | 1.50 (1.4 GiB; `/Z7`: its core tests' reports name frames), 1.29 recompressed; PR 176's run 45274919394 | | 1.6G | yes |
  | Windows D3D11, Vulkan | 0.35 each (337 MiB; Release, no debug information), 0.31 recompressed; same run | | 0.4G each | yes |
  | Windows Compile | 0.45 (425 MiB), 0.38 recompressed; same run | | 0.5G | yes |
  | iOS and macOS Xcode (`xcode-cas`, Xcode's compilation cache, no debug symbols) | 1.14-1.23 raw, 0.35-0.38 compressed (both SDKs, five builds of two commits 36 apart, on the Mac); saved by the nightly's `ios` job on `main` (a push would take a macOS runner for a lane the queue mostly leaves out), and it only grows, so a nightly that restores over 2 GB starts it afresh (`COMPILATION_CACHE_LIMIT_SIZE=1600M` held it at 1.78 GB with 92 % hits on a commit seen before, against 100 % without) | iOS alone 0.89 compressed | 2 GB raw (`fresh-over`) | yes |
  | Android | 0.27 (arm64-v8a); 0.88 every ABI (2026-11-28, below) | 0.63 | 1.0G | yes |
  | web | 0.24; 0.62 with the queue's two gate projects | 0.48 | 0.7G | yes |
  | smoke | 1.93 (the player runtime and two Compile builds, which share nothing: each its own directory) | 3.5 | 0.5G | yes, the last-used part: the second Compile build |
  | Gradle, Vulkan SDK, MCP timings, uv | 0.73, 0.21, under 0.01 each | | | yes |

  The caps add up to 13.6 GB in ccache's sizes; a saved entry is recompressed to about 0.86 of its
  working set (the Windows legs: 0.85-0.89), and GitHub counts the saved archives, about 0.96 of that
  again (asan-editor: 1,526 MB for its 1.59 GB). At these working sets the ccache entries come to
  about 8.6 GB and the rest (Gradle, the Vulkan SDK, `xcode-cas`, MCP timings, uv) to 1.3 GB: main's
  entries hold about 10 GB, and caps full everywhere about 11 GB, which leaves the 20 GB room for a
  push's old and new entries side by side and for the other branches' caches (the Vulkan SDK of a PR,
  the merge queue's Gradle) without GitHub evicting one of main's. A cap a few percent above its working set still cuts it: ccache 4.5 (the image's) empties
  each of its 16 subdirectories that is over a sixteenth of the cap down to 80 % of that
  (`limit_multiple`), whatever the total, and the largest subdirectory runs about a quarter above the
  mean. asan-editor's whole build (1.58 GB, the largest subdirectory 123 MB) lost 415 of its 7,721
  entries to a 1.7G cut (1.8G: 214, 1.9G: 131, 2.0G: none; `ccache --cleanup` on a copy), and the
  push run restored from it hit 93.8 % of its compiles; restored from a 1.6G cut of its 1.61 GB, it
  hit 88.9 % against 96.4 % uncut. Hence its 2.2G: 16 times that subdirectory, and a tenth to grow.
  The other lanes' caps, about 5 % above their working sets, lose a few percent of their entries the
  same way; unit-core, unit-editor, asan-core and htmlui outgrew theirs (below: cut on every push, 64-83 %
  hits after a cut) and take 0.5G, 1.0G, 1.0G and 1.0G, 12-16 % above. Smoke,
  last in line (the slowest cold lanes that run on every PR came first: unit-editor, then ASan),
  keeps its last-used part in 0.5G: its whole 2.25 GB would take another 1.7 GB of the budget for an
  advisory lane, which its Namespace volume holds whole anyway. A cache with no entry builds cold, its job still
  reusing what an earlier step of the same job compiled. A cancelled job saves nothing (the Windows
  and macOS lanes): its working set lacks what it had not reached. A lane that
  gives its entry up has its prefix in the `caches` job's second list, so its last entry goes at
  once instead of holding the budget for 7 days.
- **ccache on a Namespace volume**: the caps above fit GitHub's budget; a lane's cache volume shares
  none, so it takes `volume-max-size` instead: its whole build's working set at zstd level 1 (a cold
  build's, or the largest seen) and half again, never below `max-size` (`tools/ci/test_plan_lanes.py`
  `Namespace`). Working sets of main's runs of 2026-11-28 (46169358098 to 46199605386), in decimal GB,
  with the hits of a run on unchanged sources after the old cap's cut and after an uncut commit:

  | Cache | Compiles | Working set | Cap | Volume cap | Hits after a cut, uncut |
  |---|---|---|---|---|---|
  | linux | 5,617 | 0.95 (never cut) | 0.95G | 1.6G | 99-100 % |
  | unit-core | 2,704 | 0.43 (cut) | 0.5G | 0.7G | 81 %, 100 % |
  | unit-editor | 4,166 | 0.89 (cut) | 1.0G | 1.4G | 64 %, 99 % |
  | asan-core | 2,713 | 0.86 (cold, cut) | 1.0G | 1.3G | |
  | asan-editor | 4,166 | 1.83 (cold) | 2.2G | 2.8G | |
  | htmlui | 2,305 | 0.87 (cut) | 1.0G | 1.4G | 83 %, 100 % |
  | smoke | 6,351 | 2.25 (cut) | 0.5G | 3.5G | 17-20 %, 99.8 % |
  | web | 1,976; 5,914 the queue's | 0.27 (cold); 0.62 (cold, queue) | 0.7G | 0.95G | 99.9 % |
  | Android | 2,102; 8,407 every ABI | 0.22; 0.88 (cold, queue) | 1.0G | 1.35G | 99.9 % |
  | macOS | 7,815 | 0.88 (never cut) | 0.9G | 1.4G | 99.4-99.6 % |
  | Windows editor | | 0.92 (cold, PR 176's run 45274919394) | 0.95G | 1.4G | |
  | Windows OpenGL | 2,703 | 1.50 (cold, same run) | 1.6G | 2.3G | 100 % (PR 621) |
  | Windows D3D11, Vulkan | | 0.35 each (cold, same run) | 0.4G | 0.55G | |
  | linux-clang | about 2,200 (one player) | not measured (Clang's objects are no GCC lane's) | 0.6G | 1.0G | |
  | prebuilt-enginelib-linux | the player and a game's shared tree | not measured | 0.8G | 1.4G | |

  A volume holds the committed cache (at most its cap), a build's uncapped growth on top (at most one
  build) and the images and Gradle (at most 5.4 GB before a job, android's), so twice the largest cap
  (smoke's) and that come to 12.4 of its 20 GB. A push and the merge queue commit a CI lane's volume; a
  pull request and an advisory run do not: the advisory run, planned hours before it ends, committed older
  trees over a newer push's (`nscloud-cache-exp-do-not-commit` on those events, `tools/ci/plan_lanes.py`
  `namespace_labels`; the nightly's own volumes, below, are the nightly's to commit). The queue builds
  what `main` gets next, so the next group misses only its own change; with pushes alone committing (many
  are cancelled), the linux lane's restores lagged `main` by several merges and hit 54-64 % instead of
  93-99 % (2026-11-29 to 12-01, its build 3.8 to 22.6 min). The queue's branch
  (`gh-readonly-queue/main/pr-<N>-<sha>`) is not `main`, so its jobs carry no
  `nscloud-cache-allow-commit-from-main` (PR 621's probe: a job without one commits); the second editor
  unit part commits nothing (the first part's trim holds both halves). A job that failed or was cancelled
  (`ccache-save`'s `status`, the job's `job.status`) keeps its volume whole, cut to the cap only: its
  working set lacks what the build did not reach, all of it when a step before the build failed, and
  Namespace commits a job whose runner exits cleanly, a failed one too. Concurrent committers do not
  shrink a volume: Namespace keeps the last commit, which holds one whole build's working set. A push
  only, not the queue nor the nightly, refreshes a seed (an entry of the queue's branch reaches no other
  run).
- **Seeds**: an empty volume (6 of 105 restores of main's runs on 2026-11-28, each a cold build:
  asan-editor 75-102 min) starts from the lane's Actions-cache entry. A push refreshes that entry from
  the volume when it is missing or a day old (`ccache-save`: one upload a day per lane), and when the
  volume's cache fits the lane's `max-size`, which smoke's does not; the Namespace Macs' Xcode 26.1.1
  had no entry before (the hosted runners' 26.6 one never matched). What main keeps carries
  `saved-by.txt` (run, commit, time), which `ccache-restore` prints: `restored <size>, saved by run ...`.
  Every lane's entry (and Gradle, the Vulkan SDK, `xcode-cas`) comes to about 11.5 GB of the
  repository's 20.
- **ccache in the nightly** (`nightly.yml`): its `env` sets ci.yml's `JASPERENGINE_PCH=OFF`,
  `JASPERENGINE_DEBUG_INFO=lines` and `KEEP_GOING=1`, which go into ccache's key or keep a failed build's
  working set whole; the release it calls (`build-release.yml`) inherits none and keeps full debug
  information. A build that is a CI lane's, with that lane's command (`WERROR=1` where it has it), reads
  that lane's volume (`tools/ci/plan_lanes.py` `NIGHTLY_CI_CACHE`), mounted with
  `nscloud-cache-exp-do-not-commit` and restored `read-only`, so `ccache-save` prints its statistics and
  changes nothing, on the volume or off it: the editor of the MCP shards and of parity (linux), the slow
  GPU suites under ASan (asan-core), and the Windows engine on D3D11 and Vulkan (windows-engine-d3d11,
  windows-engine-vulkan). A build no CI lane makes has a volume of its own, tag
  `jasperengine-nightly-<id>` (`NIGHTLY_OWN_CACHE`), which the nightly on `main` commits for the next night,
  the schedule's `ccache-save` trimming and cutting it as a push's does; its cap is its `max-size`, since
  it has no Actions-cache entry. Off Namespace those builds run cold and save nothing: as entries (about
  11 GB together, by the table below) they would crowd CI's out of the 20 GB. Their working sets are not
  measured yet, so each cap is the nearest CI lane's whole build and half again, within the volume as
  above; the first nightly's `ccache-save` lines give the real ones:

  | Cache | Build | Nearest CI lane (working set, GB) | Cap |
  |---|---|---|---|
  | nightly-htmlui-vulkan | HTML UI tests on Vulkan | htmlui (0.87) | 1.4G |
  | nightly-htmlui-asan | HTML UI tests, ASan and UBSan (Debug) | htmlui, twice as asan-core is unit-core (1.7) | 2.7G |
  | nightly-tsan | both unit-test trees under TSan (Debug) | asan-core and asan-editor (2.69) | 4G |
  | nightly-texture-formats-vulkan | the core tests on Vulkan | unit-core (0.43) | 0.7G |
  | nightly-draw-range-check | the core tests with `JASPERENGINE_DRAW_RANGE_CHECK=ON` | unit-core (0.43) | 0.7G |
  | nightly-unity | unity build of the editor and the engine | linux (0.95) | 1.6G |
  | nightly-unity-core-tests | unity build of the core tests | unit-core (0.43) | 0.7G |
  | nightly-unity-editor-tests | unity build of the editor tests | unit-editor (0.89) | 1.4G |
  | nightly-web-threads | the pthreads web build | web (0.27) | 0.45G |
  | nightly-coverage-editor | the editor with `--coverage` | linux's editor, 3,603 of its 5,617 compiles, and the notes files (1.0) | 1.6G |
  | nightly-export-checks | two Compile builds (pixel fonts, Pixel FX) | smoke's two Compile builds (1.5 of its 2.25) | 2.3G |
  | nightly-prebuilt-enginelib-linux | AC6's shared-tree build of a C++ game (the engine, Clang) | linux (0.95) | 1.6G |
  | nightly-prebuilt-enginelib-web, -android | the same for the web and one Android ABI | web (0.27), Android (0.22) | 0.45G, 0.6G |
  | nightly-prebuilt-enginelib-windows, -macos | the same with MSVC and Apple Clang | Windows OpenGL (1.50), macOS (0.88) | 1.6G, 1.4G |

  Parity reads the linux lane's cache for its editor; its player runtimes (ten trees of about 2,175
  compiles each) stay cold: by smoke's working set they and the editor would come to about 8 GB, past the
  7.3 GB cap a 20 GB volume allows. The MCP shards, on GitHub's runners, restore nothing: their player
  runtimes, the games of the slow builds and the web project are no CI lane's build (the linux entry
  they restored hit 0 of 2,099 compiles, nightly 46192772195).
- **ccache in the release build** (`build-release.yml`): the Android players are one job per release
  variant (`players-android`, `tools/ci/plan_lanes.py` `ANDROID_RELEASE_VARIANTS`; the full variant's also
  builds the stable channel's development flavour), each with a volume of its own, tag
  `jasperengine-release-players-android-<variant>` (`RELEASE_OWN_CACHE`), which a release of `main` (the
  nightly's, a stable one) commits as the nightly's own; off Namespace they build cold and save nothing.
  The release keeps full debug information, so its objects are no CI lane's. Its cap, 5G for every
  variant (its `max-size`), comes from lite2d's three ABIs: 2,859 compiles, 1.42 GB at zstd level 1 (1.16
  at level 9), and 99.9 % hits (2,856) on a second build of the same tree, 305 s against 819 s cold; the
  full variant, about twice lite2d's compiles by its build time, half again within the cap, and twice the
  cap and the images within the 20 GB volume as above.
- **Full run**: the nightly runs the whole suite on `main`; never dispatch `full=true` by hand.

### Plan inputs

`changes` plans a PR from two inputs made on `main`: the Ninja deps dumps of the three test trees
(`tools/ci/dump_deps.sh`, by the unit and htmlui lanes on every push) and the MCP coverage map (the
nightly's coverage shards). They live on the data branch `ci-plan-inputs`, not in the cache: GitHub
evicted the cache entries of both for days at a time (of the 135 PR and merge-queue runs from
2026-11-14 to 2026-11-20, 11 had a map; of the 67 PR runs after the first deps dump was saved, 11 had
none), and each missing input widened its lane to everything. `tools/ci/plan_inputs.py`:

- `publish` replaces the branch with one parentless commit holding `manifest.json` (each input's
  `main` commit and run), `coverage-map.json.gz`, `deps/<tree>.deps.gz` and `shadow.jsonl` (below),
  over what the branch held; a push another job won is retried on top of it. The deps dumps are
  compacted first (every object with its dependencies inside the repository, a vendored library's
  with its source: 152 MB of dumps become 34 MB, 1.6 MB compressed), and select the same suites
  (`tools/ci/test_plan_inputs.py`; 150 sampled sources of the real dumps, 0 differences).
- Writers: the `plan inputs` job of a push to `main` (the deps dumps) and the nightly's `Coverage
  map` job on `main`, the only jobs with `contents: write`, running `main`'s code. The branch is
  outside the `main` ruleset; a PR, a fork or another branch's run never writes it.
- `fetch` (the `changes` job, read-only) writes what the branch has into `build/ci-inputs`; no
  branch or no input fetches nothing, and the plan widens as before. Locally:
  `python3 tools/ci/plan_inputs.py fetch --out /tmp/inputs`, then `tools/check-changed --deps-from
  /tmp/inputs/deps` with `JASPER_MCP_COVERAGE_MAP=/tmp/inputs/coverage-map.json`.
- Freshness: the map is remade every night and a map older than 3 days or 60 merges still widens
  (`MAP_MAX_AGE_DAYS`, `MAP_MAX_MERGES`): at today's rate one missed nightly stays inside both.
  The merges are `git rev-list --first-parent --count <map commit>..HEAD`: `main` gets about 25
  merges and 230 commits a day, so a count of commits passed its limit after one missed nightly. A
  branch that merged `main` in has `main`'s merges off its first-parent line; the age limit covers
  it. The deps dumps are remade on every push to `main`.

### Why a test runs

The plan records a reason for every suite and MCP file it selects (`check_changed.REASON_KINDS`), in
`check-changed.json` (`unit_reasons`, `mcp_selected[].kind`) and `lanes.json` (`selection`), and the
`changes` job prints it in its summary (`selection.md`: a row per test lane, the first 40 reasons,
what widened the plan and the plan inputs' commits and when they were published):

| Kind | A suite or file runs because |
|---|---|
| `owner` | its own source changed (a test unit, an MCP test file) |
| `dependency` | it includes what changed (Ninja's deps), or runs, calls or loads it (the coverage map, a tool's name, a path) |
| `policy` | a rule watches the changed path: a shader's `*Gpu` suites, the compile and game-build files, the save guard, the agent-docs and guide checks |
| `smoke` | it is one of the 10 quickest files that run code nearly every editor runs, of those a PR shard runs a test of |
| `full` | the event runs the whole suite (merge queue and advisory run units, a full run, the nightly) |
| `fallback` | a widening ran the whole suite, and says which (no map, a stale map, a new source, CMake, a test's data, `.github/`) |

**Shadow mode** measures what the selection would miss before anyone trusts it further. A run that
runs more than a PR would (every unit test: the merge queue's, or the advisory run's while the unit
lane is advisory; a `full=true` run; the nightly: the whole MCP suite) carries in `lanes.json` a `shadow`: what a PR's selection of its diff would run
(`plan_lanes.py shadow_selection`; the nightly's diff is the one since the coverage map's commit,
`--shadow-base`, planned with the inputs a PR would have had). `tools/ci/shadow.py check` judges each
failed test of a scope the run ran whole (unit core, editor, HTML UI, MCP) against it, an ASan job's
against the PR's ASan selection (`shadow.asan`):

- **caught**: the PR selection runs it; **miss**: it leaves it out; **pre-existing or flaky**: left
  out, but the history saw it fail within 7 days; **no change to blame**: the diff is empty.
- `ci.yml`'s `shadow` job (merge queue, push, dispatch, the advisory run included; read-only) prints the record in its summary
  and uploads it as the artifact `shadow`; the nightly's `Shadow selection` job judges its own MCP
  run, gathers the `shadow` artifacts of CI's runs since its last record, appends them to
  `shadow.jsonl` on `ci-plan-inputs` (the tracked report, the newest 500 records) and prints
  `shadow.py report` of it. `python3 tools/ci/plan_inputs.py fetch --out /tmp/i && python3
  tools/ci/shadow.py report --history /tmp/i/shadow.jsonl` reads it anywhere.
- A miss is a selection gap until shown otherwise: find why the selection left the test out (a
  dependency no input records), and fix the rule with a test in `tools/test_check_changed.py`.
- Replayed over the 50 merge-queue runs with plans from 2026-11-16 to 2026-11-20 (their
  `check-changed.json` against their unit, HTML UI and MCP reports): 422 failures caught, 91
  pre-existing or flaky, 6 misses: five HTML UI tests at their first failure in run 43871305894 (a
  change with no HTML UI file; they failed in every later run that ran them, so `main` had broken
  them), and `PhysicsContactsTest.ContactProcessingCostIsSmall` (a cost budget, failed again two days
  later on an unrelated change).

**The engine library override (S102 R17)**: once the archive path has been clean in 10 nightlies in a row, a
pull request's (and the merge queue's) MCP compile tests link the last nightly's Linux engine library archives
instead of compiling the engine, when the change touches nothing under `engine/`, `tools/toolchains/` or the
Linux image (R7's fingerprint could not match). The count is `enginelib-gate.json` on `ci-plan-inputs`, which
the nightly's `enginelib-gate` job writes on `main` (`tools/ci/plan_inputs.py enginelib-gate`): one more when
every archive-path job passed and no MCP test of a file linking the archives failed, back to 0 otherwise, the
same after a night without a release. `changes` reads it (`--engine-libs-gate`) and says why in `lanes.json`
`engine_libs_override`; the `mcp` lane then fetches the newest published nightly's archives
(`tools/ci/enginelib_fetch.py nightly`, each against its `SHA256SUMS`) and passes `JASPER_ENGINE_LIBS_DIR` with
`JASPER_ENGINE_LIBS_ANY_VERSION=1`, the CI-only flag that lifts a dev editor's version lock (a release editor
ignores it); a fingerprint mismatch compiles. `tools/ci/test_plan_inputs.py` `EngineLibsOverride` (AC10).

**Rollback**: the repository variable `CI_FULL_SELECTION` set to `true` turns the selection off: a PR
or merge-queue run whose change builds runs every lane whole (unit and HTML UI unfiltered, the whole
MCP CI suite), an advisory run its lanes so, and its plan says so in `fallbacks`; prose nothing reads
still runs nothing.
`gh variable set CI_FULL_SELECTION --body true` sets it, `gh variable delete CI_FULL_SELECTION` lifts
it; the next run's `changes` reads it.

### The nightly and releases

- **Nightly** (`nightly.yml`, 03:17 UTC, or dispatched): the slow configurations (HTML UI on Vulkan
  and under ASan, TSan, texture formats on lavapipe, the core GPU tests with the draw range check
  (`docs/crash-diagnostics.md`), the unity builds of the editor, the engine and
  both unit-test trees, the pthreads web gate, prebuilt player parity, the Windows engine and its core tests built on
  D3D11 and Vulkan, `windows-engine`) and the whole MCP CI suite, which also refreshes the coverage map (below, "Plan
  inputs") and the nightly's own shard timings (the `mcp-timings` cache). Its MCP shards' editors run with glibc's heap
  checks (`JASPER_MCP_HEAP_CHECK=1`: the `glibc.malloc.check=3` and `perturb` tunables, `libc_malloc_debug.so`
  preloaded; `tools/mcp/harness.py` `heap_check_env`), so heap damage aborts where it happens; no other run has them. A failure opens or updates the issue
  labelled `nightly`, and the first green run of `main` closes it. When `main` moved, it publishes the prerelease `nightly-YYYYMMDD` (the newest 5
  are kept); the slow lanes do not hold it back.
- **Who starts the scheduled workflows**: GitHub's `schedule` is best effort (a 03:17 nightly fired 10 h late,
  the next not at all), so a cron job on the CI host (`trigger-scheduled.sh`, outside the repository) dispatches
  `nightly.yml` (03:17 UTC), `mcp-timings-refit.yml` (05:43 UTC) and `images.yml` (Mondays 04:41 UTC) on `main` at
  those times, unless a dispatched or scheduled run of it was created in the last 20 h (120 h for `images.yml`).
  Each keeps its `schedule:` as the backup, guarded: a `schedule` run first runs `tools/ci/scheduled_guard.py`
  (`nightly.yml`'s `decide` job, the others' `scheduled` job, with `actions: read`), which skips the run when
  another `workflow_dispatch` or `schedule` run of the same workflow on `main` was created in that window; a
  scheduled run that skipped itself does not count. Then every other job is skipped, the run stays green, and
  its summary and the step `Skipped: another run of this workflow ran` say why. A dispatch, by the cron job or
  a person, is never skipped; an API error runs the workflow. `tools/ci/test_scheduled_guard.py` tests the
  guard and that a skip leaves every other job skipped.
- **The engine library archives** (S102 AC3-AC6, S103 AC1, AC2, AC4, AC7, AC12), after the nightly's release,
  with its archives (the `enginelib-archives-*` artifacts) and its editors: `prebuilt-enginelib-<platform>`
  for Linux, Windows, macOS, iOS, web and Android builds `tools/fixtures/cpp-cube` (a C++ script on a lit cube) against the archive
  (`tools/ci/enginelib_link.py`: `engine_library: prebuilt <id>`, a build log with only the game's units, the
  game run headless, through the browser gate, on the emulator or the simulator), then with
  `--engine-library local` (the shared tree) and compares them (AC6: the frame at S30 AC5's bar, the exported
  symbols, the linker, sections within 1 %); `enginelib-linux-toolchain` (`tools/ci/enginelib_ac4.sh`) links it
  with the pinned toolchain alone in the no-compiler image, checks the refusals and builds the toolchain twice;
  `enginelib-floors-macos` links the Apple archive with a newer Xcode (Namespace's image has 26.2 and 26.3 beside
  26.1.1) and with the Command Line Tools alone; `android-compile` and `android-template` are S103's routes, `export-parity` its
  old projects' exports; `enginelib-gate` counts R17's clean nightlies. The Apple jobs run after the release's
  Apple jobs, so the nightly queues behind itself within the 48-vCPU macOS quota. **Xcode 26.1.1 for macOS, 27.0 for
  iOS** (S102 R19, deviation (w)): every Apple job that builds a player or an archive, or links AC3's game, sets
  `DEVELOPER_DIR=/Applications/Xcode_26.1.1.app/Contents/Developer` (iOS: `Xcode_27.app`, with `XCODE_PIN_FOR=ios`) and
  runs `tools/ci/xcode_pin.sh` first,
  which fails when the image no longer has it or its `xcodebuild -version` reads another
  (`tools/ci/test_xcode_pin.py`).
- **Nightly smoke**: every fixture's smoke on OpenGL, GLES3 and Vulkan (`tools/ci/nightly-smoke.sh`), each game built
  with a prebuilt player in the no-compiler image. It builds no editor or player: it waits for the nightly's release
  and installs that release's Linux editor and players (`tools/ci/nightly-smoke-players.sh run`); when no release was
  built, the newest published nightly's if it is of the same commit (`published`, checked against its `SHA256SUMS`),
  else it skips and says why. Fixtures with C++ scripts or `ProjectBuild.cmake` need Compile and are left out, and so is
  `reflection-parity` (here and in `tools/ci/parity.sh`): it holds every component's values and names assets it does not
  have, so it is no game (`tools/ci/test_player_cli.py` runs it through a release player with `--allow-missing-assets`).
- **Stable** (`release.yml`, dispatched with a `vX.Y.Z` version, an optional commit that defaults to
  the newest nightly's, and `dry_run`): tags the commit, checks the tag
  (`tools/ci/check-release-tag.sh`) and builds it.
- Both build through `build-release.yml`: every player variant of `engine/player/variants.json`, each with
  its engine library archives (`ENGINELIB=1`, S102 R1, R2: Android one per ABI, Windows a second compile
  without `/Z7`), checked in its job (`tools/ci/enginelib_check.sh`, AC2) and uploaded apart
  (`enginelib-archives-*`); each job also checks that its release runtimes' binaries have no symbols
  (`tools/ci/check_stripped.py`, content-bundles R60; macOS, not the iOS static libraries), as do the
  smoke lane for its Linux player and AC7 for the Android packages; `player-hashes` checks that every release player has its archive
  (`tools/ci/check_enginelib.py`) and hashes both kinds; then the editors embedding their hashes, launch checks,
  `SHA256SUMS`, and a draft release that is published once every asset is attached.
- **Signing**: `tools/ci/macos.sh package` signs the macOS editor's `.app` (in the zip and the dmg)
  with Developer ID and the hardened runtime, notarizes and staples the `.app` and the dmg, and
  checks both with `spctl`, when the repository secrets `MACOS_SIGN_P12_BASE64`,
  `MACOS_SIGN_P12_PASSWORD`, `MACOS_SIGN_TEAM_ID`, `APPLE_API_KEY_P8_BASE64`, `APPLE_API_KEY_ID` and
  `APPLE_API_ISSUER_ID` are set (only `nightly.yml` and `release.yml` pass them on). With none set it
  signs ad-hoc and logs `ad-hoc signed: Developer ID secrets not set`; with only some set it fails.
  The one entitlement (`editor/resources/macos/JasperEngine.entitlements`) lets the editor load the
  C++ scripts that a user's toolchain signs ad-hoc. The player archives stay ad-hoc signed, because an
  export re-signs the player's bundle (`editor/platform/MacBundle.cpp`: the user's identity, else
  ad-hoc) and Xcode signs an iOS game. The Windows and Linux editors are unsigned.
- **A nightly's dry run**: `gh workflow run nightly.yml --ref <branch> -f dry_run=true` builds only the
  release of the branch's head and stops at a complete draft of its own, `nightly-YYYYMMDD-dry-run-<run id>`
  (its assets keep the version's names): no suite, no pruning, no issue, and no wait for another run of
  the version. Delete the draft afterwards (`gh release delete <tag> --yes`, as the publish step's log
  says). A run that finds a failed run's draft of its version takes it at its own commit.

### The report

- **On a PR**: one comment, marked `<!-- jasper-ci-report -->` and updated by every run. It names the
  commit, every failed lane with its failing build lines or tests, the repro command, the evidence,
  and what did not run and why; when green it is one line. `report` in `ci.yml` writes it;
  `ci-report.yml` writes it for a pull request from a fork, whose run cannot.
- **Merge queue**: a group that fails removes the PR and posts the same report on it, prefixed
  "Removed from the merge queue". The commit it names is the queue's merge commit.
- **Advisory run**: its report heads the job summary; a failing, cancelled or missing job opens or
  comments on the issue labelled `advisory-red`, and the first green run closes it (above).
- **`main`**: a failed push opens or updates the issue labelled `ci-red`, and comments on the PR that
  made the commit; the first green push closes it with a link to its run (not a push a newer one
  superseded, which built nothing).
- **Each run**: the same text in the job summaries; per lane the artifacts `ci-report-<lane>` (JSON:
  failures, test counts, commands, timings, disk) and `test-results-<lane>`, kept 14 days.
- **A crashed editor** (MCP shards): its report folder (`<scratch>/reports/<session>/`: `crash.txt` with
  every frame and the faulting address, `log-tail.txt`, `journal.txt`) would die with the shard's
  container, so the harness copies it as the editor closes into `mcp-crash-reports/` of
  `test-results-mcp-<k>` (`JASPER_MCP_CRASH_DIR`, `tools/mcp/harness.py` `save_crash_reports`): every
  report of an editor that failed, and a crash of one that passed unless `debug_crash` made it; text
  files only, 512 KiB each, 10 folders a shard. `mcp-build-ids.txt` beside it holds the GNU build IDs
  of the editor and `libjasperengine.so` that ran, then what the editors render with (the Mesa package, glxinfo's
  renderer and version, `LP_NUM_THREADS`, `GALLIUM_DRIVER`, the CPUs, the heap checks: `harness.graphics_record`),
  which the comment shows after the build IDs. The comment lists the reports and how to symbolize
  them: the install is stripped (frames read `<module>+0x<offset>`), so the `linux` job uploads
  `editor-symbols` (4.3 MB, 14 days): the build tree's symbol tables of both (`objcopy --only-keep-debug`,
  `tools/ci/editor_install.sh symbols`; function names, no file:line, as a Release build has no DWARF),
  and `addr2line -f -C -e <module> 0x<offset>` on its file names the frame. A report's `time_utc` and `frame`, when it has them,
  follow its name. A `crash.txt` with no signal (`stack: none (no signal: ...)`, or no `signal:` line)
  that says the X display was lost, written after the harness began closing that editor, is no crash:
  the harness marks it (`harness.txt`) and the comment lists it apart, as "display lost at shutdown".
  (The harness stops an editor that outlives its client's grace with SIGTERM, then SIGKILL, to the
  editor alone, and its process group, which holds the Xvfb it forked, only once it has exited.)
- **An editor that crashes as it exits** (SIGSEGV, SIGABRT, SIGBUS, SIGILL or SIGFPE once its client has
  closed, after its tests passed) fails: the file's editor adds the result `<file>::(editor exit)`, with the
  head of its `crash.txt` (`run_tests.py`; its crash report and logs are saved under that name, and its
  Reproduce runs the whole file), and a test's own editor fails its test (`harness.exit_crash`). The
  SIGTERM and SIGKILL of a slow exit, a `debug_crash`'s report and a display lost at shutdown are none.
- **A test's own output** in an MCP shard's log (what it prints before its `PASS`/`FAIL`/`SKIP` line)
  is never read as a build error: a passing test that prints an expected `error: ...` is no failure.
- **A failed MCP test**: the last 256 KiB of its editor's `editor.log` and `editor.stderr.log` go to
  `mcp-failed-logs/<test>/` of `test-results-mcp-<k>` (`editor-log.txt`, `editor-stderr.txt`, and
  `test.txt` naming the test; `JASPER_MCP_LOG_DIR`, `save_failed_logs`), saved when the test fails on the
  file's editor or as the test's own editor closes; at most 16 MiB a shard. A passing test keeps nothing.
  The comment names them under the failure. Its excerpt leaves out the lines the audio backends print on a
  runner with no sound card (ALSA, JACK: `tools/ci/report.py` `AUDIO_NOISE_RE`, one line counts them) and,
  when still long, keeps the traceback's last frame and the exception line, then the end of the editor's
  stderr tail.
- **An MCP test's Reproduce** runs it as it ran: after the tests of its file before it (one `-k` each, in
  source order; they share its editor), unless the file's `TESTS_INDEPENDENT` covers it; with no `-k` when
  that is the whole file; and with each of `JASPER_SLOW_BUILD`, `JASPER_SLOW_TESTS` the file reads that the
  lane ran with (`tools/ci/mcp_shard.sh` sets `JASPER_SLOW_TESTS=1`, and `JASPER_SLOW_BUILD=1` in the
  nightly).

```sh
gh pr checks <N> --watch                       # wait for Check
gh pr view <N> --comments                      # the report
gh run download <run> -p 'ci-report-*'         # its JSON, per lane
```

### Test time budget

`tools/ci/time-budget.json` holds what CI time a test may cost: per suite (`core`, `editor`, `htmlui`,
`mcp`, by lane) a cap for one test, for MCP also for one file, and the suite's total on a complete run
(no filter: the merge queue's unit and HTML UI lanes, the editor's two parts added up); the tests and
files above a cap are listed with their measured seconds and a reason. `report.py collect` measures
each lane's tests against it and the PR comment lists what is over, marked advisory: `Check` does not
count it. A listed test may grow by `tolerance` (2: one runner measured the same tests 1.4 to 1.7 times another), a total by `total_tolerance` (1.5).
The MCP tests PR and merge-queue shards never run (a file without `CI = True`, a test that reads
`JASPER_SLOW_BUILD`: the nightly's long-running ones) take no cap: only an entry of their own budgets one,
and the report counts them in one line. A shard that ran them (the nightly's) is loaded by their builds,
so its other tests may take their cap times `tolerance` too.
A shard whose `mcp-build-ids.txt` has a `heap check:` line (`JASPER_MCP_HEAP_CHECK=1`, the nightly's) judges a test only where its timing is representative: a test PR and merge-queue shards run is not judged there (glibc's heap checks cost per allocation, so no factor fits; those shards judge it at normal speed); a nightly-only test is judged against its own entry alone (the entries were measured in the nightly, with heap checks), and without one it is not judged; no file is judged there; the line counts what was not.
What is over gets cheaper (above, "Writing load-robust tests"; one owner per contract, a smaller check
where it covers the same contract) or its budget raised in the PR, with the reason a reviewer reads:

```sh
python3 tools/ci/time_budget.py check --lane mcp-3 build/test-results/mcp.json      # what the report would list
python3 tools/ci/time_budget.py allow mcp test_x.py::test_y 300 --reason "why it must cost this"
python3 tools/ci/time_budget.py ratchet --lane unit-core build/test-results/core.xml # lower what got cheaper
```

Its tests: `python3 -I tools/ci/test_time_budget.py`.

### Reproducing a lane

- Run the printed command. It is the lane's command narrowed to the failure, for example
  `UNIT_SUITE=core UNIT_TEST_ARGS='--gtest_filter=MeshBvh.Refit' WERROR=1 tools/build.sh unit-tests`
  or `MCP_TEST_ARGS='-k test_undo_paint' tools/build.sh mcp-tests tools/mcp/tests/test_tileset.py`.
- Linux, Web and Android lanes run `ghcr.io/<owner>/jasperengine-<target>-build:<hash>`, where
  `<hash>` is `tools/build.sh image-tag <target>`, the hash a local build tags its own image with;
  `JASPER_DOCKER_IMAGE=<that name>` runs CI's copy.
- An MCP shard: `tools/build.sh linux`, download the run's `plan` artifact into `build/ci-plan`, then
  `tools/ci/mcp_shard.sh <k> build/ci-plan`.
- Windows: `tools/ci/windows.sh <step>` in Git Bash inside an x64 Native Tools prompt. macOS:
  `tools/ci/macos.sh <step>` with Xcode. A unit test's line is the `tests` step narrowed to it
  (`TEST_SUITES=<suite> GTEST_FILTER=<test> tools/ci/windows.sh tests`), after the `editor` or `engine`
  step built that suite.

### Job setup

What a job does before its build or test step, paid by every job of a run (about 30 Linux jobs on a
PR or in the queue, about 100 in the nightly).

- **Free disk** (`.github/actions/free-disk`): an `ubuntu-latest` runner starts with about 87 GB
  free of 145 (2026-11-20). The action removes the preinstalled Android SDK, .NET, GHC, CodeQL and
  Docker images (about 26 GB, 1-2.5 min) only when `/` has less free than the job's `need`: its
  largest use of `/` seen in its reports' `disk` line (the build tree, the image and the caches), plus
  a quarter and 10 GB. Measured use in GB (2026-11-20, PR, queue and nightly runs) and the `need`
  set:

  | Job | Use | `need` |
  |---|---|---|
  | `asan` (editor; core 30) | 55 | 80 |
  | `android` (every ABI, queue) | 44 | 65 |
  | `unit` (editor; core 19) | 40 | 60 |
  | `smoke` | 33 | 55 |
  | `web` | 17 | 35 |
  | `linux`, `htmlui` | 14, 13 | 30 |
  | `mcp` | 5 | 20 |
  | nightly `slow` (TSan; the others 5-30) | 56 | 80 |
  | nightly MCP and coverage shards | 23 | 40 |
  | nightly `parity` | 87 | none: always frees |
  | release players Linux, Android, web | 44, 49, 12 | 65, 75, 25 |

  A job without `need` always frees. A job whose `need` is not met after the removal gets a warning
  in its log; raise its `need` when its reported use grows.
- **Image** (`.github/actions/image`): pulls `ghcr.io/<owner>/jasperengine-<target>-build:<tag>`
  anonymously (the packages are public) and logs `image: pulled <ref> in <n> s`. A tag the registry
  does not have (a PR that changes `docker/`, until its merge runs `images.yml`) is built in the job
  from the registry's layer cache and logs `is not in the registry; building it`, then
  `image: built <ref> in <n> s`; a missing tag is asked for once, any other pull failure twice.
  On a Namespace runner the build runs on Namespace's remote builder (the runner's current buildx
  builder), which the run's jobs share; elsewhere on a `docker-container` builder of the job's own
  (the `docker` driver cannot read a registry cache).
  `images.yml` pushes zstd layers, which unpack about 4 times as fast as gzip (Docker 23 or later
  pulls them; `JASPER_DOCKER_IMAGE=<ref>` needs one locally); tags pushed before that stay gzip until
  the weekly rebuild.
- **Editor install** (artifact `editor-install`, from `linux` to `mcp` and `smoke`; the nightly's
  `nightly-editor-install`): `tools/ci/editor_install.sh pack` leaves out the folders the install copies
  unchanged from the checkout (the Title Art HDRIs, fonts and thumbnails, the sound library: half the
  archive, already compressed), and `unpack` copies them back from the job's checkout of the same
  commit: 199 MB to 100 MB. A folder the build changed travels in the archive.
- **Checkout**: depth 1, except `changes` (every commit, `filter: blob:none`), `mcp` (depth 2: the
  title golden ledger compares the merge commit with its base) and the nightly's and the release's
  build jobs (every commit and tag for `git describe`, `filter: blob:none`: the history without the
  old file contents).

### Overflow runners

Three machines of the project's owner take CI jobs when GitHub's runners of their OS are all taken:
`je-mac` (Apple Silicon), `je-linux` (x86-64, Docker) and `je-win` (x86-64, 8 cores and 7 GB). Each is
one repository runner (one job at a time), labelled `self-hosted`, its OS and arch, and its `je-*`
label, running as the machine's normal user under its runner folder (`~/je-runner`, `C:\je-runner`) as
a service that starts with the machine (macOS: with the user's login) and reconnects after sleep.
`tools/ci/self-hosted/` installs it (`install-runner.sh`, `install-runner.ps1`, `windows-tools.ps1`).
With Namespace on for an OS (below), its jobs are Namespace's and no overflow runner takes them.

**Hosted first.** `changes` routes a job (`tools/ci/plan_lanes.py` `route`; `ci.yml` reads
`runs_on.<job>`, the hosted label when it is missing) to an overflow runner only when all of these hold:

- the run may use one: a push, the merge queue, a dispatch, or a pull request whose head repository is
  this one, never a fork's;
- it is not the rerun of a run the watchdog moved off a runner that went away (the state's
  `hosted_only`, below), nor of a forced dispatch: those stay on GitHub's runners, so they never wait
  for the same machine again. A rerun for an idle runner (below) routes as a first attempt does;
- the runner state (`state.json` of the data branch `ci-runner-state`, fetched as the plan starts; not a
  repository variable, which a run reads as it is created, up to an hour before `changes` gets a
  runner) is under 5 min old (`STATE_MAX_AGE`), and says the hosted
  runners of the job's OS are saturated: a job of that OS waits while its limit is used up (macOS: 5
  running; any OS: 60 hosted jobs of the organization), or has waited 5 min. The merge queue, the
  critical path, takes the Mac as soon as any hosted macOS job waits;
- the runner is online, idle (no job running or queued for it) and fit (its disk has `min_free_gb`),
  and `SELF_HOSTED_DISABLED` does not name it;
- the job is on the runner's list (`OVERFLOW`, best first), within what the runner takes of one plan
  (`TAKES`, one by default): `je-mac` takes `macos` and `ios` (it builds `ios` in 12 min, run
  45104498209), one after the other; `je-linux` `linux` (the MCP and smoke lanes wait for it), else the
  longest build; `je-win` the D3D11 or OpenGL engine leg. The Windows editor leg's MSVC build does not
  fit in 7 GB in its time. The box reset itself 19 min into the D3D11 leg once (run 45104498209;
  Kernel-Power 41, its sixth such reset in two days, five of them before it ran CI); the watchdog
  reroutes a job it loses that way.

The `changes` job's summary and `lanes.json` (`routing`) say where each job went and why.

**The planner overflows too.** `changes` cannot route itself, and on 2026-11-23 it waited up to an
hour for a hosted Linux runner (79 Linux jobs queued, the oldest for 4 h), so no plan ran at all. The
dispatcher sets the repository variable `SELF_HOSTED_PLANNER` to `je-linux` while hosted Linux is
saturated and `je-linux` is online, fit, idle (no job running or queued for it) and not disabled, and
deletes it otherwise: runs created while it plans go hosted, so planners never queue behind each other
or a build. A run reads
`vars` as it is created, which is when its `changes` job is queued, so the value is current where it
is used. `changes` runs there on a first attempt of a trusted event other than a push (a push waits
`ADMISSION_SECONDS` first). While it plans, `je-linux` takes no lane (the state marks it unfit,
"reserved for `changes`"): every run's `changes` would otherwise queue behind a build. A non-queue run's `changes`
queued 5 min for a busy runner anyway (`PLANNER_WAIT`) is rerouted as for a lost runner: cancelled and
rerun on GitHub's runners. A merge-queue run's is not (a cancel fails its group). If the runner goes away, the watchdog reroutes the run as below, and the rerun
plans on GitHub's runners.

**The state and the watchdog** (`tools/ci/runner_dispatch.py`): a cron job runs it every minute on an
always-on host whose `gh` is a repository admin, from a sparse clone of `main` refreshed hourly. It
reads the runners (GitHub's status, and an ssh probe of each machine's listener and free disk, since
GitHub reports a listener that takes jobs as offline at times) and the jobs of the queued and running
runs, and force-pushes the state to `ci-runner-state` as one parentless commit. Then, for runs that have a job on a `je-*` label only (it never
touches a run it did not route): a job queued 10 min for a runner that is offline or gone, or running
on one offline for 3 min, or failed because its runner went away ("lost communication", "shutdown
signal", read as soon as the job ends), gets its run cancelled and, once stopped, rerun whole (`gh run rerun`): the rerun plans on
GitHub's runners only. A pull request's run that a newer push superseded is not rerun.

**A merge-queue run is cancelled only when its job cannot finish.** A cancel fails its `Check`: the
queue removes the pull request, and every group behind it restarts (run 45310250691, #153's group:
about 2 h lost for a job that would have waited). So the dispatcher cancels a queue run only:

- when one of its jobs already failed because its runner went away (the group is red anyway);
- or when a job has been queued for a runner gone 30 min (`QUEUE_OFFLINE_LIMIT`), not 10.

It does not cancel one for a runner that went offline mid-job, since GitHub fails that job itself
and the first case follows. It never cancels one for an idle runner, a busy planner or anything that
only makes it wait. After such a cancel the pull request goes back to the front of the queue
(`enqueuePullRequest` with `jump: true`, unless it is queued already): a rerun of a removed group
builds nothing.

**Re-routing a waiting job.** A plan routes once, so a job queued on a hosted label stays there even
when an overflow runner becomes idle. When a trusted run's job has waited 15 min
(`IDLE_REROUTE_WAIT`) for a hosted runner while an overflow runner that would take it (`OVERFLOW`) is
online, idle, fit and not disabled, the dispatcher cancels the run and reruns it, so its plan routes
it there, one run per idle runner a minute. Never a merge-queue run's (above). The runs moved off a runner that went away are listed in the state's `hosted_only` for a day,
and their reruns plan hosted only. Each run gets at most one reroute of each kind, and none for an idle
runner after one for a lost runner: never a loop. All of it shares the limit of 6 actions an hour, each
logged to the host's `je-runner-dispatch.log`. With no state for 5 min (the host, `gh` or the cron is down) every
job goes hosted, so an offline machine never holds a run.

**Taking a machine out**: `gh variable set SELF_HOSTED_DISABLED --body je-win` (labels, or `all`);
the next plan leaves it alone, and `gh variable delete SELF_HOSTED_DISABLED` brings it back. A job
already on it finishes; stopping the runner service instead lets the watchdog reroute what waits.
**Testing one**: `gh workflow run ci.yml --ref <branch> -f self_hosted='macos=je-mac windows-engine-d3d11=je-win'`
runs only those jobs' lanes, those jobs on those runners whatever the state says (its rerun: hosted).

**Safe on a person's machine.**

- Each runner's job-started hook (`tools/ci/self-hosted/job-started.sh`, `.ps1`) fails any job that is
  not this repository's push, merge queue, dispatch or same-repository pull request before its first
  step: a pull request runs its own `ci.yml`, so the routing alone cannot keep a fork's code off the
  machine. GitHub also asks a maintainer to approve the workflows of every outside contributor's pull
  request (the repository's fork approval policy).
- The jobs get their own `HOME` and git global config inside the runner folder, so nothing a job
  writes there (Xcode's DerivedData, `brew`'s and `uv`'s caches, `git config --global`) reaches the
  user's own. `free-disk` does nothing there; `brew` and `choco` install only what is missing.
- The job-completed hook empties the job's workspace (only a folder under the runner's `_work`), so
  build trees never pile up. Linux lanes restore ccache from the Actions cache as on GitHub's runners
  (their image mounts the workspace's); on macOS and Windows a runner keeps its own ccache per lane in
  its tool cache, capped at 3 GB (`ccache-restore`; `ccache-save` saves none of it): the hosted entry
  hit 0 of 3,834 compiles on the Mac (other paths, though the same Xcode 26.6) and took 7.5 min to
  download (run 45104498209), where the Mac built the editor cold in 11 min. On Linux it removes the Docker
  images CI pulled (`.github/actions/image` notes them in the runner's tool cache) that no job used
  for 3 days, or every one but the newest of each when under 100 GB is free, and cuts the CI image
  builder's cache to 10 GB; on macOS it empties the runner's home's caches past 20 GB.
- The Mac stays awake (`caffeinate`) while a job runs; a closed lid still sleeps it, and the watchdog
  reroutes.
- Jobs build with `JOBS` (and on Linux `CPUS`) from the runner's `.env`, under the machine's cores, so
  the user's own work stays usable.

### Namespace runners

[Namespace](https://namespace.so) gives the project Linux, Windows and macOS runners. They are off
unless the repository variable `NAMESPACE_RUNNERS` says otherwise:

- **On**: `gh variable set NAMESPACE_RUNNERS --body on` (every OS), or the OSes it takes
  (`--body 'linux macos'`). **Off**: `gh variable set NAMESPACE_RUNNERS --body off`, or delete it. A run
  reads it as it is created; a run already planned keeps its runners. Unset or `off`, every job's
  `runs-on` is the GitHub-hosted label it always was (`tools/ci/test_plan_lanes.py` `Namespace`).
- **Where jobs run**: on a first attempt (and any rerun the watchdog did not make), `changes` gives each
  job of those OSes a Namespace machine, labelled in the workflow, so no dashboard profile is needed:
  `nscloud-ubuntu-24.04-amd64-<vCPU>x<GB>`, `nscloud-windows-2022-amd64-...`, `nscloud-macos-tahoe-arm64-...`.
  The shapes are in `tools/ci/plan_lanes.py` `NAMESPACE_SHAPES`: no Linux or Windows job gets more than
  16 GB, the memory of GitHub's hosted runner where every lane passed, and no macOS job more than 14, since
  memory is what the plan's concurrency limit (Linux 160 vCPU and 320 GB, Windows 80 and 160, macOS 48 and
  112) runs out of first. So 8x16 for every build and test lane (`linux`, `unit`, `asan`, `htmlui`,
  `smoke`, `web`, `android`, MCP shards `1..4` with `-j 2`, every Windows leg), and 8x14
  for `macos` and `ios`. `changes`, `lint`, `website`, `advisory` MCP shards, and MCP overflow shards
  `5..20` (`-j 2`, weighted for `ubuntu-latest` CPU speed in `shard.py`) run on GitHub's free
  `ubuntu-latest` pool so PRs and `merge_group` combine both pools for maximum parallelism while keeping
  Namespace Linux vCPU free.
  The disk comes with the shape (32 GB plus 8 GB per vCPU or per 2 GB of memory,
  whichever is more: 96 GB at 8x16), and `free-disk` does nothing there, so each Linux shape holds its
  job's measured use (Job setup). A build without `JOBS` runs as many compiles as the memory holds, 4 GB
  a unity or sanitizer unit and 2 another (`tools/ci/build_jobs.py`, read by `tools/build.sh` and
  `tools/ci/platform-common.sh`): Ninja's default, cores + 2, ran an 8x16 unity build out of memory. Namespace queues a job past the concurrency limit, so a larger shape
  costs parallelism, not failures. A fork's pull request stays on GitHub's runners. `Check`, `report`
  and the housekeeping jobs always do, so a Namespace outage cannot hold the required status. An
  overflow runner takes no job that is on Namespace, and the dispatcher counts none of them as GitHub's.
- **The nightly and the release build**: their long jobs are routed the same way, by
  `tools/ci/plan_lanes.py runners` (`WORKFLOW_JOBS`, through `.github/actions/runners` in `nightly.yml`'s
  `runners` job and `build-release.yml`'s `check-inputs`), on a schedule too. Their keys are their own (one
  per slow suite and Windows leg of the nightly, and per Android release variant), so no overflow runner
  takes one. The release build's have no cache volume (they restore the Actions cache and commit nothing)
  but the Android players' ("ccache in the release build"). The nightly's builds read a CI lane's volume
  without committing it, or commit one of their own ("ccache in CI", "ccache in the nightly"). Their
  Linux and Windows jobs get 8x16 and their Apple ones 8x14, under the same caps. The nightly's MCP and
  coverage shards (about 40 jobs) and the housekeeping jobs stay on GitHub's runners.
- **Caches**: each Linux lane, `macos` and each Windows leg has its own cache
  volume (tag `jasperengine-<lane>`, 20 GB; `nightly-prebuilt-enginelib-android` 30 GB; Windows mounts it at `K:\cache`),
  backed by Namespace's shared remote build cache (`nsc cache sccache` via `tools/ci/ccache_remote_proxy.py` and
  ccache 4.14.3's `CCACHE_REMOTE_STORAGE`), so any runner sees objects compiled by any other runner even across
  cold volumes or stale nodes.
  Namespace forks the volume for each job and commits it from the jobs of a push
  (`nscloud-cache-allow-commit-from-main`), the merge queue (no branch label: "ccache in CI"), and `advisory`
  on `main` for `asan-*`/`smoke`, with
  `nscloud-cache-exp-do-not-commit` on every other event: pull requests read it, as
  with the Actions cache. On Namespace volumes `ccache-save` does not run `--evict-older-than` or `--recompress 9`
  (only `--cleanup` when above `volume-max-size`, which is sized to 3.0G-6.5G inside the 20 GB volume). A volume
  with no cache of its lane yet is seeded from
  the lane's Actions-cache entry, so a new volume does not start
  cold. The Linux volumes also hold the Docker images (`nscloud-container-image-cache`), and `android`'s
  holds the Gradle caches. A nightly job that reads a CI lane's volume commits nothing either
  (`nscloud-cache-exp-do-not-commit`).
  `ios` (the nightly's Xcode cache entry) and `lint` keep the Actions cache.
  Namespace's docs show cache volumes on Ubuntu only; PR 621 probed Windows: the volume mounts at
  `K:\cache` (`NSC_CACHE_PATH`), and a rerun of `windows-engine-glcore` started from what the first run
  committed.
- **Setup on Namespace** (measured by NS probe runs 46476128091, 46478579543 and 46480815159 on a
  probe branch, 2026-11-30):
  - Image builds: the image action builds an unpublished tag on Namespace's remote builder, not on a
    builder of its own, which would bypass it (Namespace's docs: no `docker/setup-buildx-action` on
    their runners). With every layer changed, the linux image took 211 s there and 18 s in the next job
    of the run, against 270 s in each job on a `docker-container` builder. `images.yml` stays on
    GitHub's runners, so it keeps `docker/setup-buildx-action` and the registry's layer cache, which the
    remote builder reads too.
  - Homebrew: the macOS jobs install their tools in one `brew install`, with
    `HOMEBREW_NO_INSTALL_CLEANUP`: 10 s against 19 s. `namespacelabs/nscloud-cache-action`'s `brew`
    mode is not used: it hides the image's Homebrew cache, so brew fetched a newer formula index and
    then failed to pour `ca-certificates` (`undefined method '[]' for nil`).
  - Not used: the git mirror (`nscloud-git-mirror-<N>gb` with `namespacelabs/nscloud-checkout-action`).
    The mirror needs a cache volume (`changes` and `lint` have none), a checkout with it must
    `dissociate` or git in the build images cannot read the objects, and none of 8 jobs on 3 OSes found
    a mirror an earlier job had committed. A cold mirror cost 22-28 s on Linux (`actions/checkout`: 14 s),
    46-50 s on Windows (17) and 19 s on macOS (12); a warm one saved 5 s on a depth-1 checkout and 15 s
    on `changes`' full history.
  - Not needed: action downloads take 0.1-0.2 s each on Namespace, with or without a cache volume
    (about 1 s on GitHub's runners), and the jobs' `uv` installs take 1-2 s. No job runs apt on the runner.
- **When Namespace is down**: `tools/ci/runner_dispatch.py` calls an OS down when one of its Namespace
  jobs has waited 10 min (`NAMESPACE_DOWN_WAIT`) while none of that OS runs there: an outage, the app
  uninstalled, or a plan not enabled. A full concurrency limit is not down, since jobs are running. The
  verdict lasts until a job runs there, or 30 min (`NAMESPACE_HOLD`) after it was last seen, after which
  plans try Namespace again. While it lasts:
  - plans put that OS's jobs on GitHub's runners (`lanes.json` `routing`: `namespace <os>: GitHub's
    runners`);
  - `SELF_HOSTED_PLANNER` is `ubuntu-latest`, so new runs plan there;
  - the watchdog cancels a run waiting on Namespace and reruns it on GitHub's runners (the state's
    `hosted_only`). A merge-queue run is cancelled only after 30 min (`QUEUE_OFFLINE_LIMIT`), and its pull
    request goes back to the front of the queue.

  Without the dispatcher (its host down), nothing falls back by itself. Switch the variable off, then
  cancel the waiting runs and start new ones (a push, a dispatch, a re-enqueue), which plan on GitHub's
  runners.
- **Testing it**: `gh workflow run ci.yml --ref <branch> -f self_hosted='linux=namespace windows-engine-d3d11=namespace macos=namespace'`
  runs only those jobs' lanes, with those jobs on Namespace whatever the variable says (with it on, the
  planner and the lanes' other jobs too). Each job's "Set up job" step names its runner, and
  `ccache-restore` logs `the Namespace cache volume at <path>`.

### Measured lane times

Warm-cache times are not measured yet: the first runs after CI lands on `main` fill this table, and
set each job's `timeout-minutes` to about 1.5 times its p95.

| Lane | p50 | p95 | Runs |
|---|---|---|---|

Cold builds on a GitHub-hosted `ubuntu-latest` runner (4 vCPU), ccache off, 2026-11-13 (one run each):

| Build | Minutes |
|---|---|
| `UNIT_SUITE=core RUN=0 tools/build.sh unit-tests` | 43 |
| `UNIT_SUITE=editor RUN=0 tools/build.sh unit-tests` | 111 |
| `SKIP_ENGINE=1 tools/build.sh linux` | 73 |
| the same three with `UNITY=1` | not measured on a runner; on a 16-core host, "Unity build (R25)" below |

From the first PR runs (cold): the core tests ran in 65 min on llvmpipe, the editor tests' share is
in the editor leg; under ASan the `*GpuSlow` suites took 135 of 167 test minutes (hence their
nightly job); an MCP shard of about 330 tests took 24 to 86 min without the game builds, and four
game-building tests took 18 to 91 min each, cold.

`unit (editor)` in one job, ccache restored but missing (2026-11-15/16): run 43737549764 123 min (setup
4, build 110, all 5,268 tests 7), run 43773511699 141 min (setup 4, build 137, 39 tests 5 s). The tests
spread evenly (the longest 31 s), so only splitting the build halves the lane: two parts, about
65 min each cold (setup, half the build, the merge and links, half the tests), and about the one job's
time warm.

The ASan lane (`-*GpuSlow*`): CI's core runs stopped at 2,760 tests (`VoxelPhysics.BudgetPerTick`), so
the rest is estimated from the non-ASan times (GPU tests 1.9 times slower under ASan, CPU tests 7.0,
from the tests both measured): the core tests about 132 min, of which five GPU tests 37 min, now
`*GpuSlow` (a full local ASan run, a loaded host: 74 of 222 min); `VoxelSoakSlow.IncrementalEqualsRebuild`
(about 10 min, CPU) stays. The editor tests under ASan: 62 min for the 4,308 a local run reached.

The editor's ASan build with line tables only (`JASPERENGINE_DEBUG_INFO=lines`), cold: 120 and 133 min
for its 3,863 compiles (runs 44934269450, 44959473600), the editor's own sources at 17-19 a minute;
warm, 15 min (run 44970821863). With full debug information a cold run reached 1,555 of them in its
300 min (run 44923917704), the editor's at about 2 a minute. Memory is not what limits the line-tables
build: its heaviest units peak at 3.2-3.7 GB (`WorldTools.cpp`, `InspectorWindow.cpp`, `Project.cpp`;
4.3-5.6 GB with full debug information, the objects 2.3-2.6 times larger) and its compiles average
about 0.7 GB, so Ninja's default 6 jobs fit the runner's 16 GB; the lane sets no `JOBS`.
In one job (merge-queue runs 44416194181, 44487933891, 44582664923, 44582666848) the cold core build took
79-116 min, the core tests 90 and the editor's build 168-175, so the 270-min step ended before the
editor tests: hence a job per binary, cold about 3-3.5 h for core and 3.7-4.6 h for the editor (its
tests estimated).

### Pins

Third-party notices are credits, not a gate: `tools/ci/check-notices.py` stages whatever licence
files and `NOTICE.md` rows exist into the editor install and exported games; CI does not fail on a
library without them.

The Chrome for Testing headless shell in `docker/web.Dockerfile`, and `uv` and Kitware's CMake in
`docker/linux.Dockerfile`, are pinned by version and sha256 and bumped by hand, as are the MCP
harness's packages (`tools/mcp/requirements.txt`). Every workflow action is pinned by its full commit
SHA, with its version in a comment.

### Downloads retry, builds and tests do not

A one-off network failure while fetching something does not fail a job: the images' apt
(`docker/apt-retries.conf`), `wget` and `curl` retry with their own flags, `sdkmanager` in a loop;
Gradle retries through `systemProp.org.gradle.internal.*` in
`engine/workspaces/androidstudio/gradle.properties` (Gradle 9.6 ignores the keys without
`systemProp.`), and the NDK is installed before Gradle with a retry; a workflow's download commands
(`brew`, `choco`, `curl`, `gh release download`) run through `tools/ci/retry.sh`, and the Vulkan SDK
action gets a second step when the first fails. Windows ccache comes from its release zip
(`tools/ci/ccache_windows.sh`: pinned version and sha256, cached, `ccache --version` checked), not
Chocolatey, which exited 0 with nothing installed during an outage. Nothing else is retried: a flaky test gets `DISABLED_`
and an issue.

## Known gaps

What the suites do not cover today, and what closing each gap would take. Each needs money, a
device or a decision; recorded by BF23 (`docs/specs/BF23-authoring-audit-fixes.md`, section 4).

| Gap | Evidence | What it would take |
|---|---|---|
| No native compile check for generated HLSL and MSL | The `windows` and `macos` CI lanes build and run CPU tests only, and `tools/check-changed` has no `fxc`, `dxc` or `metal` step | A step in those lanes that compiles them |
| Particle goldens run on glcore and Vulkan only | `docs/specs/S20-particles.md`, "Goldens" under Deviations | Devices for Metal, D3D11 and GLES3 |
| Mobile particle performance rows are unmeasured | `docs/perf/particles.md`, "Not measured here" | A person with reference phones |
| S20's "Web: est. X ms" hint was never built | `docs/specs/S20-particles.md` (Risks), no match in `editor/window/InspectorParticles.cpp` | Delivered by S91's `cost` table |
| The agent guide has 451 bytes free above its headroom, and S35, S90 and S91 all want some | `tool_budget.py --check`, measured 2026-11-04: 6,241 of 8,192 bytes, 1,951 left, 1,500 required | The second to land moves its own detail out, per `docs/mcp/conventions.md`. Measure with `tool_budget.py --groups all` |

## Record (S02)

Measured on build server B (Docker, GCC 11.4) while S02 landed. Later specs append their own
records to their spec files, not here.

### First batch counts (AC8)

From the run's googletest output; a suite is a googletest test suite.

| Area | Suites | Tests | Minimum |
|---|---|---|---|
| ECS + registry | `ComponentArray`, `EntityManager`, `ComponentManager`, `Signature`, `EntityRegistryTest`, `TagManagerTest`, `LayerCollisionMatrix`, `Physics` | 95 | 60 |
| Math | `Vector2/3/4`, `Quaternion`, `Matrix3`, `Matrix4`, `AABB`, `OBB`, `Ray`, `Plane`, `Sphere`, `Rect` | 179 | 80 |
| Stream | `StreamEnum` (every enum pair), `StreamComponent` (every component type), `StreamValue`, `StreamScene`, `Fixtures/StreamFixtureScene` (17 scenes) | 140 | 100 |
| CommandHistory | `CommandHistoryTest` | 42 | 25 |
| AssetDatabase | `AssetDatabaseTest`, `AssetDatabaseGuid` | 36 | 25 |
| Renderer CPU | `PipelineState`, `ShaderManifest`, `ShaderReference`, `ShaderDataSerializer`, `ShaderKey`, `ShaderVariantCollection` | 51 | 30 |
| `RenderGpu` | `render_unlit_plane`, `render_lit_cube` goldens | 2, glcore and Vulkan (lavapipe) | 2 |

Totals: `jasperengine-core-tests` 356 (utilities included), `jasperengine-editor-tests` 218.

### Red controls (AC9)

Each behaviour was reverted in a scratch worktree, `tools/build.sh unit-tests` run, and restored:

| Area | Reverted | Failing test (first assertion) |
|---|---|---|
| Math | `Matrix4::transpose` copies instead of swapping | `Matrix4.TransposeSwapsRowsAndColumns`: `t.get(col, row)` 1, `m.get(row, col)` 0 |
| ECS | `EntityRegistry::destroyEntity` skips `componentManager.entityDestroyed` | `EntityRegistryTest.DestroyEntityDropsEveryComponent`: `hasEntity(entity)` true |
| Renderer | `ShaderManifest` keeps colour defaults in sRGB | `ShaderManifest.ColourDefaultsAreStoredLinear`: 0.5 vs `pow(0.5, 2.2)` |
| Stream | `lightTypeToString(SPOT)` writes `"point"` | `StreamEnum.LightTypeRoundTrips`: 1 vs 2 for `'point'` |
| CommandHistory | `canRedo()` is `index <= list.size()` | `CommandHistoryTest.StartsWithNothingToUndoOrRedo` and 6 more |
| AssetDatabase | `refresh()` never finds the moved file's old entry | `AssetDatabaseTest.RefreshSeesMovedFiles`: 2 changes, expected 1 |

The run: core 356 ran, 3 failed; editor 218 ran, 9 failed; `gtest-gate` exit 1 for both.

Sanitizer red controls (a scratch test, not committed): a read of a deleted `std::vector`'s
buffer under `SANITIZE=address,undefined` stops the run with `ERROR: AddressSanitizer:
heap-use-after-free ... SanitizerRedControlTest.cpp:10`, and two threads incrementing one `int`
under `SANITIZE=thread` with `WARNING: ThreadSanitizer: data race ... SanitizerRedControlTest.cpp:17`;
in both runs the binary aborts and `gtest-gate` fails on the missing XML.

### Sanitizer and warning runs

| Run | Result |
|---|---|
| `SANITIZE=address,undefined tools/build.sh unit-tests` | core 356 ran (GPU suites included), editor 218 ran, 0 failed, no leak report |
| `SANITIZE=thread UNIT_SUITE=core UNIT_TEST_ARGS='--gtest_filter=-*Gpu*' tools/build.sh unit-tests` | 354 ran, 0 failed, no race report |
| `WERROR=1 tools/build.sh unit-tests` | both trees build with `-Werror`; 356 + 218 ran, 0 failed |

What the first ASan runs found, and the fixes: ThorVG replaced the global `operator new`/`delete`
but not the sized `delete`, so ASan's sized `delete` freed ThorVG's `malloc` blocks
(alloc-dealloc-mismatch in the first static initializer); the vendored ThorVG no longer replaces
them at all (`engine/libs/thorvg/CMakeLists.txt` lists the local patch), and the core tests'
allocation counter replaces the plain forms in the test binary only. The editor leaked the default sky's six decoded
faces (about 7 MB) every time a scene with `useDefaultTexture` was decoded after the first
(`ProjectUtils::setDefaultSkyTexture` now reuses the pooled faces). A `CameraComponent` value owns
a `Framebuffer` that only `RenderSystem` frees, when its entity is destroyed; the tests free the
ones they make. The headless GL context stays open until exit under ASan, or Mesa's driver
allocations show up as `<unknown module>` leaks. Later (BF5), about 1 MB of V-HACD hulls leaked
whenever Physics Placement's convex decomposition was cancelled while V-HACD handed its merged
hulls over: its finalize loop stopped and cleared the map that owned the rest. The vendored
header now frees them (`engine/libs/vhacd/README.jasper.md`);
`ConvexDecomposition.CancelWhileFinalizingFreesTheHulls` cancels at that point and measures the
heap. With it the editor tree under ASan + UBSan ran 871 tests with no leak report. A loaded
`Project` frees its scenes and their renders in its destructor only while the engine runs (the
editor's is destroyed after `Engine::systemShutdown`): a test file's static Project registers with
`editor::test::releaseAtExit` (`editor/tests/support/EditorTestSupport.h`), or every scene and its
render leaks at exit, and `editor::test::closeProject` also drops a loaded project's scene histories.

### Unity build (R25)

`UNITY=1 tools/build.sh linux` and `UNITY=1 tools/build.sh unit-tests` (both suites) build. On a
16-core host shared with other builds, `JOBS=8 CPUS=8 WERROR=1`, ccache off, precompiled headers
on, 2026-11-17, one run each (seconds):

| Tree | Cold | Cold, unity | Scene.cpp edited | unity | Project.cpp edited | unity |
|---|---|---|---|---|---|---|
| `SKIP_ENGINE=1 tools/build.sh linux` (Release) | 1,517 | 960 (-37 %) | 16 | 18 | 31 | 68 |
| `UNIT_SUITE=core RUN=0 tools/build.sh unit-tests` | 954 | 738 (-23 %) | 69 | 82 | | |
| `UNIT_SUITE=editor RUN=0 tools/build.sh unit-tests` | 2,910 | 1,910 (-34 %) | 52 | 50 | 78 | 138 |

An edit rebuilds the 16 sources of its unit, and with ccache a unit misses whenever any of them
changes, or when a source added to or removed from the target moves the batch boundaries after it.
No PR lane builds unity: `tools/check_unity_scope.py` and the nightly's unity jobs keep the trees unity-safe.

### MCP, smoke (after the S01 merge)

- `dbus-run-session -- tools/mcp/run-tests.sh tools/mcp/tests/test_protocol.py` in the Linux
  image: 12 passed.
- `MCP_SUITE=ci tools/build.sh mcp-tests -j 2` (AC13): 24 files, 121 passed, 0 failed, 1 skipped,
  346 s.
- `tools/smoke-test.sh tools/fixtures/post-processing` (AC14): PASS in 227 s, with the AC6 check
  of the exported tree (no presets file, no warning or sanitizer options in its cache).
- `WERROR=1 tools/build.sh linux`: 0 warnings on our targets.

### Web gate, Android, presets (after the S01 merge)

- `tools/build.sh web` then `tools/build.sh web-gate`: PASS (0 errors, ready line, centre pixel
  (255, 254, 254), `crossOriginIsolated` true). With a planted `Log::error` in
  `engine/project/main.cpp` the gate fails (red control, before the merge).
- `WEB_THREADS=1 tools/build.sh web`, `GATE=sample-project-threads tools/build.sh web-gate`:
  **fails, on a real engine problem**: 19 console errors "Tried to spawn a new thread, but the
  thread pool is exhausted". `engine/CMakeLists.txt` links threaded builds with
  `PTHREAD_POOL_SIZE=4`, while `Engine::systemInit` starts `hardware_concurrency() - 1` pool
  threads (plus Jolt's). The page still reaches the ready line and renders. The nightly
  `web-threads` job stays red until the pool size follows the engine's thread count. Served without
  COOP/COEP (`GATE_ARGS=--no-isolation`) the gate fails as it should (no isolation, no ready line).
- `tools/build.sh android`: builds.
- `tools/ci/check-presets.sh linux` and `web` (in their images), `check-notices.py`,
  `test_gtest_gate.py` (14), `test_check_notices.py` (10), `check-release-tag.sh` cases
  (`v1.2.3` at the commit passes; `v1.2.3-bad`, another commit, `v1.2` fail), actionlint 1.7.12
  on both workflows: pass.
- `tools/build.sh htmlui-tests` (AC11, on `libs/googletest` and `engine/tests/support`): 3,237 ran,
  74 skipped (3,311 declared), 0 failed, no golden changed. `tools/build.sh htmlui-editor-tests`:
  72 ran, 1 skipped (the live Google Fonts test), 73 declared.

### After the S03 merge

S03's tests (`engine/tests/core/io`, `editor/tests/data_safety`) run in the same binaries:
`jasperengine-core-tests` 381, `jasperengine-editor-tests` 247.

- `WERROR=1 tools/build.sh unit-tests`: 381 + 247 ran, 0 failed.
- `SANITIZE=address,undefined tools/build.sh unit-tests`: 381 + 247 ran, 0 failed, no leak report.
- `WERROR=1 tools/build.sh linux`, `tools/build.sh web` + `web-gate` (PASS), `tools/build.sh android`: pass.
- `test_protocol.py` and `test_data_safety.py`: 15 passed. `MCP_SUITE=ci tools/build.sh mcp-tests -j 2`:
  124 passed, 0 failed, 1 skipped. `tools/smoke-test.sh tools/fixtures/post-processing`: PASS.
- The unit job's lints: `check_raw_writes.py --self-test` and the tree pass, `check_stream_keys.py`
  (58 tables) passes; notices, presets and actionlint pass.

### S16 (HTML UI rendering cost and text)

Round 2, on oe-port 50c7afd3d (S11, S17 merged; server B with `JASPER_HTMLUI_PERF_SLACK=3`, timings
on the benchmark host E):

- `tools/build.sh htmlui-tests` (glcore, without the perf suites and `EffectLifecycleTest.Hundred*`):
  3,379 ran, 0 failed, 74 skipped. `BrowserParity` (the 277 Chromium references, unchanged) and the
  batching equivalence pass.
- `HTMLUI_BACKEND=vulkan`, the whole suite twice: 3,379 ran, 0 failed each. The earlier
  order-dependent `RenderPrimitive.MatchesTheMeshPath` failures were 8-sample layer targets on
  lavapipe (it has 1 and 4): invalid Vulkan usage that drew into foreign memory; HTML UI targets now
  take the device's highest count up to the asked one, and the comparison skips 8 there.
- `JASPER_HTMLUI_S16_OFF=1` against the pre-S16 goldens (AC1): see the spec's Deviations
  (`p1/texture_effects` traced and fixed).
- `HTMLUI_TEST_ARGS=--gtest_filter=HtmlUIRenderPerf.*` on the benchmark host: 9 passed
  (`docs/html-ui/render-benchmark.md`; B2 44 % of the baseline engine time, B6 43 %).
- Gate on 592d8ed28 (B): `WERROR=1 tools/build.sh linux`, `tools/build.sh htmlui-editor-tests`,
  `tools/build.sh unit-tests` (core and editor), `tools/htmlui/run-rmlui-tests.sh --docker`,
  `tools/build.sh web` + `web-gate`, `tools/build.sh android`, `tools/smoke-test.sh
  tools/fixtures/post-processing` (glcore and Vulkan): pass. `docs/mcp/TOOLS.md` regenerated with
  `gen_tool_docs.py` (195 tools).
- MCP (`test_html_ui_*.py`, `test_ui_render_stats.py`, `test_protocol.py`, `test_profiler.py`,
  `test_tool_budget.py`): S16's failures fixed (`inspect_ui` over its 1792-char budget; the render
  stats test counting the cards the list's scrollport culls; S17's example play goldens
  `inventory`/`server_browser` predating S16, updated with ledger rows). The others failing on this
  oe-port (`test_html_ui_component` S04 asset type, `test_html_ui_phase2`/`_integration` S17 patch
  reload, `test_html_ui_effects` "Loading" dialog under load, `test_html_ui_export`,
  `test_html_ui_agent_sim`) are fixed on BF2's branch, whose run on oe-port passes them.

Final tree (oe-port 64d735104, S20 and S28, merged; f6c0639f0 and the docs after it):

- `tools/build.sh htmlui-tests` (glcore): 3,480 ran, 0 failed, 75 skipped. `JASPER_HTMLUI_S16_OFF=1`
  against the pre-S16 goldens (AC1): 3,480 ran, 0 failed. `HTMLUI_BACKEND=vulkan`, twice: 3,480
  ran, 0 failed each (server B).
- `HtmlUIRenderPerf.*` on the benchmark host E: 9 passed (B2 41 % of the baseline engine time).
- Gate on C: `WERROR=1 tools/build.sh linux`; `gen_tool_docs.py` (225 tools, no change); MCP
  (`test_html_ui_*.py`, `test_ui_render_stats.py`, `test_protocol.py`, `test_profiler.py`,
  `test_tool_budget.py`, `test_tool_conventions.py`, `test_search_organisation.py`): 345 passed,
  3 failed, the three failing without S16 too: `test_html_ui_checks::test_cli_default_includes_ui`
  (S14's `texture_imports` in the check summary; the test is updated on the origin/main sync
  branch) and `test_html_ui_video_export`'s two export tests (the exported `poster.png`, S14).
- On 14dcdfed6 (the S20 merge, C): `tools/build.sh unit-tests` core 1,331 and editor 881 ran,
  0 failed; `htmlui-editor-tests` 76 ran, 0 failed; `run-rmlui-tests.sh --docker` 37,670
  assertions pass; web + web-gate and android pass.
- Smoke on a build directory made before S20: the export copied the old
  `core/action/ParticleSystem.*` that `build/linux/editor-install/bin/engine` still held (S20
  moved them to `core/object`), and the exported build failed; removing those installed engine
  copies before the build fixes it: `tools/smoke-test.sh tools/fixtures/post-processing` (glcore
  and Vulkan), web + web-gate pass on the final tree.

Landing gate (oe-port 6f47d2c48, S22 and S14b, merged; d32267af6 and the docs after it):
`WERROR=1 tools/build.sh linux`; `gen_tool_docs.py` (229 tools, no change); htmlui glcore and Vulkan
3,480 ran, 0 failed each (B); unit tests core 1,419 and editor 883 ran, 0 failed (B); MCP
(the files above): 345 passed, 3 failed, the same three that fail without S16;
`test_html_ui_phase2::test_mistakes_are_reported` (four copies at once, five rounds) 0 of 20
failed with the screenshot's HTML document wait, 3 of 20 without it; smoke (glcore and Vulkan,
the installed engine copies removed first), web + web-gate pass (C).

Landing gate on oe-port 424925911 (S26, BF5, S08 merged, 7dc3a625e and after): the Xcode project
parses with no dangling reference or duplicate id and every `xcode_sync_*.py --check` passes (its
msdfgen core group had lost its closing lines in the S17 merge; `xcode_sync_s16.py --check` now
parses the file); `WERROR=1 tools/build.sh linux`; htmlui glcore and Vulkan 3,480 ran, 0 failed
each, unit tests core 1,452 and editor 1,029 ran, 0 failed (B); MCP (the files above with
`test_docs.py` and `test_reflection.py`): the three failures without S16, and two of S16 fixed
since: the default listing 22 characters over its 100,000 with S26's and S08's tools (`inspect_ui`
44 shorter) and S08's reflection goldens without S16's project settings, generated
`setHtmlUiRenderOptions` and `htmluiprim` shader key (updated, nothing else in them changed);
their rerun (`test_reflection`, `test_tool_budget`, `test_html_ui_tools`, `test_tool_conventions`,
`test_docs`, `test_protocol`): 73 passed, 0 failed; `gen_tool_docs.py` 236 tools; smoke (glcore
and Vulkan, on the host), web + web-gate pass (C).

### BF9 (compiled and prebuilt game builds in the MCP suite)

The full suite (`MCP_SUITE=all JASPER_SLOW_BUILD=1 JASPER_SLOW_TESTS=1 tools/build.sh mcp-tests
-j 2`) on server D (16 cores, the container capped at 8 CPUs, the host shared with other runs).

| Run | Runner wall | Test time | Result |
|---|---|---|---|
| before (S30 0ece8c33f) | 9,427 s (2.62 h) | 5.16 h | 1045 passed, 9 failed: S29's 7 `test_pose_runtime`, `test_build.py::test_desktop_build_and_run` (S30: the compiled game's job had no `executable`), `test_data_safety.py::test_crash_recovery` (once) |
| after, first (aa400ead2; both runtimes built cold, 3,627 s, host load 35 to 43) | 10,001 s (2.78 h) | 5.46 h | 1046 passed, 8 failed (the same, without `test_crash_recovery`) |
| after (e910cc237; runtimes rebuilt with ccache, 557 and 913 s, at nice 15; longest files first) | 8,161 s (2.27 h) | 4.47 h | 1047 passed, 7 failed (S29's `test_pose_runtime` only) |
| after the oe-port merge (dc6eb4f2d: S29's fix, S32, SYNC#3; tested at b95489ae6 with TOOLS.md regenerated) | 7,705 s (2.14 h) | 4.22 h | 1107 passed, 3 failed: `test_reflection.py::test_golden_resave` and `test_codegen_golden` (S32's goldens want the 2D scene's points transparent; `feat/s30-shipping` alone fails them the same way on B, without SYNC#3 or BF9), `test_vat_inspector.py::test_move_and_delete_keep_the_pair` (builds not done in 120 s on the loaded host; it passes on B) |

The files that build games went from 8,891 s of test time to 4,667 s (4,394 s after the merge). Per file, before and after:

| File | Before | After |
|---|---|---|
| `test_build.py` | 4,971 s | 2,788 s |
| `test_html_ui_video_export.py` | 1,272 s | 33 s |
| `test_call_cli.py` | 950 s | 17 s |
| `test_html_ui_export.py` | 813 s | 23 s |
| `test_html_ui_effects_export.py` | 877 s | 1,799 s |

Before, `test_build.py` stopped right after its compile, on the missing executable. After, it
also runs the compiled player and compiles the broken source. `test_html_ui_effects_export.py`
is still a compile; it took longer under that run's load. The files that build nothing ran 1.18
times slower in the last run than before (the host's load). At the earlier run's load the
suite's test time comes to about 3.8 h, about 1.9 h of wall time at `-j 2`.

What is left is not builds. Two compiles remain (about 1.3 h of test time, see the table above
for why), and the software-rendered golden and shader tests make up the rest
(`test_materials_pbr`, `test_html_ui_examples`, `test_shader_library`, `test_post_fx_*`,
`test_reflection`, `test_shadows`).

The compiled tests then lost their fixed 3 and 2 build jobs. They build with the container's CPU
allowance (`harness.build_jobs()`: `JOBS`, else the `--cpus` quota from cgroup `cpu.max`, 8 on D),
because Docker's cap is what shares the host. Re-run alone on D, at `-j 2` and load 9 to 23
(165c2b31e): `test_build.py` 2,675 s to 1,515 s (its compile 1,216 s),
`test_html_ui_effects_export.py` 1,638 s to 1,139 s, `test_busy.py` unchanged; 17 passed.

The compile path's missing executable is fixed: the Compile fallback holds its finish until the
content manifest and the executable are set. S30 made the same fix (9d854d51e, `holdFinish`),
which this branch now uses.

### BF16 (test speed, tools/check-changed)

The baseline is `int-mcp-a6701ba45` on A: 5.2 h of tests at `-j 2` in an 8-CPU container (10.3
test-hours, A at load 30 to 52), after 2.2 h of builds.

Where the 2.2 h went: S34's merge changed flags and widely included headers on a server that had not
compiled them, so the editor (2,238 steps), the sample project (1,646, a 19-minute LTO link, 976 s
on A at load 15 to 24) and the mesh-raycast web build (1,482) all missed. ccache across worktrees
already works: every worktree is `/src` in the image, so `base_dir` is not needed. An editor build of
oe-port in a new worktree: 2,144 direct hits of 2,150 compiles, 158 s.

What the slow tests spent ("now": the coverage run below, or the warm run of the files that build games):

| Test | Before | Now | What it was |
|---|---|---|---|
| `test_html_ui_effects_export::test_desktop_player_draws_the_effects` | 3,977 s | 302 s | a compile without ccache and an LTO link; ccache 1,237 hits, 8 misses, no LTO |
| `test_build::test_desktop_build_and_run` | 2,476 s | 929 s | a compile without ccache; now 601 hits, 8 misses; keeps LTO (the suite's LTO check) |
| `test_hub::test_create_from_templates` | 1,542 s | 177 s | a compile at 3 jobs; now 593 hits, 6 misses, no LTO |
| `test_materials_pbr::test_khronos_models` | 2,310 s | 13 tests, 19 to 491 s | polling every mesh, each call a frame; now a test per model, in chunks of their own |
| `test_shader_library::test_cli_library_matrix_all_backends` | 1,639 s | 249 s | one process compiling one variant at a time; now a process per backend |
| `test_fluid_inspector::test_preview_bar_on_a_play_created_fluid` | 1,815 s | 642 s | 3 to 5 s frames: a software-rendered fluid in the Inspector |

The seven files that build games, warm, `-j 4` in an 8-CPU container on A: 1,038 s, 42 passed, both
runtimes reused from the shared cache. The same files with a new runtime key: 5,284 s, of which 3,744
and 4,223 s of runtime builds at nice 15 (172 and 254 misses). The prebuild does not wait for its
turn: when only files that need a runtime are left, a worker builds the second one at once.

A runtime build with an empty ccache, no LTO, both at once at nice 15 in an 8-CPU container: 2,414 s
(Development) and 2,388 s (release), against 6,624 s and 4,816 s (with LTO) in the baseline.

The coverage run (the suite without the slow builds, an instrumented editor, `-j 4` in an 8-CPU
container, H at load 30 to 37): 4,822 s, 5.2 test-hours, longest test 642 s, 1,181 passed, 1 failed (below),
7 skipped by design (the slow builds; the web latency gate).

Editors on the RTX 3080 Ti: the 34 lane files, 7,259 s of test time on llvmpipe under load, take
1,223 s, two at a time. `test_fluid_inspector.py`'s 2,296 s took 53 s there, and one absolute dye
threshold keeps it on llvmpipe.

`tools/check-changed` on past streams, each its own tree and diff, with this tool (`--root`), in 8-CPU
containers. The trees predate the caps and the caches, so their MCP times are not this branch's.

| Stream | Changed | Selected | Result |
|---|---|---|---|
| fix/mac-test-engine-dir | 1 header | 10 of 188 MCP files, 16 tests; 19 editor suites | passed: units 25 s, MCP 164 s (of which the web build 148 s) |
| BF12 fix/screenshot-texture-wait | 15 files | 160 files, 1,055 tests; 113 core and 211 editor suites | units passed; MCP 8,986 s, 1,048 passed, 7 failed: frame or preview timeouts and a 4.5 s hang report at high load, no Mesa thread cap in that tree. Its red test (`test_screenshot_waits.py`) and `GltfTexturePixels` were selected and passed |
| BF13 fix/bf13-editor-dataloss | 63 files | 187 files, 1,174 tests; 72 core and 211 editor suites | MCP 8,055 s, 1,173 passed, 1 failed (a 3.7 s hang report at load 40 to 54). The tests that failed in its logs (`test_camera_texture_cost.py`) were selected and passed. `NavAgentTest` failed: below |
| S34 feat/s34-player-size (dry run) | 75 files | everything: the root `CMakeLists.txt` | not run |

So a narrow change selects few tests and a stream that touches `create_entity`, `screenshot` or the
frame selects most of the suite (of 1,189 tests, the CI suite alone is 1,131, so its fallback is
nearly the full suite too).

Found on the way:

- `test_reflection.py::test_codegen_golden` is flaky on oe-port, on llvmpipe and on the RTX:
  `RigidbodyComponent::solidBoxDensity` has no initialiser, so the generated C++ prints garbage
  (`-95312802931886636396528534812354412544.000000f`). BF14 gives it one.
- The same test failed once on the RTX on `clouds.weatherMap.setPath(...)`: whether a generated scene
  sets a texture's path depends on when its load finished. Fixed in `Factory::formatTexture` (BF20).
- Nine files failed on the RTX (BF20 has them all on the lane now):
  - Pipelines are made off the render thread on a GPU and at once on llvmpipe, so whatever draws
    once and keeps the result must wait for them. A stateful UI effect ran its passes without the
    ones whose pipeline was not ready (`test_html_ui_effects.py`'s fog, `test_fluid_effect.py`'s
    burst): the passes now start over until each has its pipeline. A pose sheet read back a target
    the model had not been drawn into (`test_pose_render.py`): it now waits for `getWaitingDrawCount`
    to stand still. `MeshSystem::loadGLTF` left a reload's `vertexCount`s to `RenderSystem::loadMesh`,
    seconds later on a GPU, and a save meanwhile wrote those of the reversed slots
    (`test_pose_window.py`).
  - Tests: `test_fluid_inspector.py`'s dye amount follows how many frames a drag takes, and
    `test_place_with_physics.py` raced a job against a CPU and frames faster than llvmpipe's.
  - Not reproduced on af184d8f1: `test_upgrade_from_main.py`'s rewritten `Level1.scene` and
    `test_lattice_bake.py`'s 1.9%; BF16's runs predate BF15's late image binds.
- `tools/build.sh linux`'s LTO link prints 11 `-Wodr` warnings about `spv::` enums, the two vendored
  copies of `spirv.hpp` (glslang, spirv-cross), since S34. No warning from our own targets.
- `NavAgentTest.CharacterControllerDriver` depended on the order of the tests: `NavSceneTest::step()` ran
  outside the fixed phase, where a CharacterController moves by `Engine::getDeltatime()`, the last frame
  of whatever earlier test ran one. A selection (with `AnimatorGpu.ThreeControllerPosesAndARetargetedWalk`)
  failed it every time, alone it passed. The fixture now steps in the fixed phase. A filtered run can
  show such a test up; a full run's order hides it.
