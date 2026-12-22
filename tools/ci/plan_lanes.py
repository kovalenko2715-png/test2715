"""tools/ci/plan_lanes.py: CI's `changes` job. Which lanes of .github/workflows/ci.yml run, with which
unit test filters and which MCP shards (CI design §8.2; contract C1).

    python3 tools/ci/plan_lanes.py --event pull_request --base <sha> --head <sha> --out-dir build/ci-plan \\
        [--deps-from DIR] [--coverage-map FILE] [--test-seconds FILE] [--github-output FILE] \\
        [--advisory "unit asan htmlui mcp smoke windows-editor-tests"] [--affected-tests on|off] \\
        [--newest <sha>] [--previous-runs FILE --run-id N]

It plans through `tools/check_changed.py --plan-json` (the per-commit gate's own selection), then
applies CI's stricter rules:

- every changed path on check-changed's CI_NOTHING_READS list (or no change): no lane runs (D3);
- anything else builds: every platform lane and lint run;
- the website (WEBSITE_PATHS): the website lane alone, which nothing else plans but its job in ci.yml and its
  rule here; the site's deploy workflow (WEBSITE_WORKFLOW) plans lint alone. Not on a push, in the advisory run
  or the nightly;
- smoke runs for what a game's export reads (SMOKE_PATHS);
- asan, on a pull request: the unit lane's selection when a path the sanitizers see changed
  (SANITIZER_INPUTS, a .github/ change included), every test of both binaries when its own settings
  or definition did (ASAN_SETTINGS, ci.yml's asan job or env), else nothing: the advisory run on main
  runs it after the merge;
- macos and ios, on a pull request: only when an Apple-only input changed (APPLE_INPUTS); ios in the
  merge queue too (the nightly builds it for every change); macos in the queue for what the macOS build
  compiles or links (MACOS_PATHS, MACOS_BUILD), on a push, full runs and the nightly for every change
  that builds;
- MCP runs the planned files that are in the CI suite (run_tests.ci_files()); the rest are listed
  under not_in_ci with their reason. A planned whole suite is the CI suite;
- windows_parts, the windows lane's matrix: on a pull request, a dispatch, in the merge queue and the advisory
  run, engine-d3d11 and engine-vulkan only for their own inputs (windows_legs); every leg otherwise;
- merge_group: every lane, unit and HTML UI the change's selection as on a pull request, MCP planned over
  the group's diff (D1), ASan and smoke whole, but the test lanes and test runs --advisory names (ci.yml's
  ADVISORY_LANES) other than the affected ones (AFFECTED_LANES): they cannot block a merge, so the queue
  does not wait for them (listed under advisory_off; a test run of a job that still builds, under
  build_only too). Lint and the platform builds stay whatever the list says;
- affected tests (AFFECTED_LANES, on unless --affected-tests off: AFFECTED_VARIABLE): on a pull request and
  in the merge queue the unit, HTML UI and MCP lanes run check-changed's selection and count in Check
  though ADVISORY_LANES names them (lanes.json `blocking`); an empty selection skips the lane with its
  reason (the queue: queue_off). Off: the queue runs unit and HTML UI whole and defers the advisory ones,
  a pull request follows PR_ADVISORY_VARIABLE for them, as before;
- push: the build lanes (caches and plan inputs), and smoke when a game's export reads the change, so its
  Compile builds' ccache stays warm; not ios, which keeps no cache entry (on push it would take a macOS
  runner for nothing); the test lanes build only (build_only; ASan's two binaries too, each keeping a
  ccache entry). When --advisory names a test lane, dispatch_advisory asks ci.yml to dispatch the
  advisory run, which runs those tests. A push run waits ci.yml's admission delay first, and steps aside
  (no lane) when main moved on by then with a path that builds (--newest: main's head after the delay;
  the newer push's run builds and saves the caches). It plans against the head of the last push run that
  finished (--previous-runs, `gh run list` JSON, without --run-id's own), not github.event.before: a
  push run waiting for the one before it is dropped when a newer one comes, and its change would go
  unbuilt;
- advisory (workflow_dispatch with advisory: true, which a push dispatches): what the merge queue left out
  for being advisory, as the queue would run it, and what that needs (linux for the editor install of
  mcp and smoke, the windows editor leg for its test run); nothing else. Planned against the head of
  the last advisory run that finished (--previous-runs; ADVISORY_TITLE names them), so every merged
  change is tested once however many pushes one run covers; --base is unused. With no such run: every
  advisory lane, the whole MCP CI suite (fail open);
- full (workflow_dispatch with full: true): every lane, the whole MCP CI suite;
- nightly: as full, and MCP also runs the CI_EXCLUDED files CI can run (NIGHTLY_LEFT_OUT says which
  it cannot);
- fail open: no plan, or a .github/ change, runs every lane (MCP: the whole CI suite); check-changed's
  own widenings (a missing deps dump or map) are kept and said, in `fallbacks`.
- shadow (merge_group, advisory, push, full, nightly): lanes.json's `shadow` is what a pull request's
  selection of the run's diff would run (full and nightly: the diff since --shadow-base), which
  tools/ci/shadow.py judges the run's failures against;
- rollback: --full-selection (ci.yml passes it when the repository variable CI_FULL_SELECTION is
  true) runs a PR's, the queue's or the advisory run's every lane whole for any change that builds.
- merge-only update (pull_request, --pr-head): when the new head only merges main into a head whose Check
  passed, plus regenerated files (tools/ci/merge_only.py says how it tells), only changes, lint and Check run,
  and lanes.json's merge_only says why; the merge queue runs the full plan. Anything it cannot tell, and
  --merge-only off (MERGE_ONLY_VARIABLE), is the full plan.

MCP shards: `tools/mcp/shard.py plan` over `run_tests.py --list` of the files, by the committed
timings of CI's PR and merge-queue shards (tools/mcp/ci-timings.json, refitted daily), then for the
files they lack the per-test seconds of earlier runs (--test-seconds, the nightly's
`mcp-test-seconds.json`; the nightly plans by those alone: its shards build the games a PR's skip),
SHARD_WORKERS editors per shard; as many shards as each shorten the lane by more than the setup they
cost (SHARD_SETUP_SECONDS); at most MAX_PLANNED_SHARDS, except for full and nightly.

Writes <out-dir>/lanes.json, <out-dir>/check-changed.json (the plan) and <out-dir>/mcp-plan/
(plan-<shard>.json, tests.txt). Exit 0 whenever lanes.json was written, widened or not; 2 on
unusable arguments.

    python3 tools/ci/plan_lanes.py runners --workflow <nightly|build-release> [--runner-state FILE] \\
        [--namespace on] [--trigger schedule] [--repo R] [--run-attempt N] [--run-id N] [--github-output FILE]

prints (and writes as runs_on) where each job of the nightly or the release build runs (WORKFLOW_JOBS),
routed as ci.yml's jobs are.
"""

from __future__ import annotations

import argparse
import dataclasses
import datetime
import importlib.util
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parent
sys.path.insert(0, str(TOOLS))
import check_changed as cc  # noqa: E402

EVENTS = ("pull_request", "merge_group", "push", "workflow_dispatch", "full", "nightly", "advisory")
LANES = ("changes", "lint", "linux", "unit", "asan", "htmlui", "mcp", "smoke", "web", "android", "windows", "macos", "ios",
         "linux-clang", "prebuilt-enginelib-linux", "website")
PLATFORM_LANES = ("linux", "web", "android", "windows", "macos", "ios")
# what one more MCP shard costs a runner besides its tests: job start to the shard's step and after it
# (checkout, disk, the image, the editor install), median 236 + 6 s over 46 shards of runs 44666496445,
# 44735818671, 44745111854, 44753600317, 44764139781, 44799402546
SHARD_SETUP_SECONDS = 240.0
HOSTED_SHARD_MIN_SAVE_SECONDS = 25.0  # free ubuntu-latest shards run in parallel (~74s setup); worth adding while cutting >=25s wall time
HOSTED_MCP_SPEED = 1.6      # ubuntu-latest per-worker time relative to Namespace 4x8/8x16 (ci-timings.json)
SHARD_WORKERS = 2           # tools/ci/mcp_shard.sh runs -j 2 on a 4-vCPU ubuntu-latest runner
# Namespace 8x16 MCP shards run -j 2: at -j 4 each test took ~1.5x as long (4 editors on 8 vCPU; queue runs
# 50047852296 at -j 2 and 50146986895 at -j 4, the hosted shards' 1.06x as the control), and the lane waits on
# its longest chunk, which only a Namespace shard runs at speed 1 (simulated: 14.4 min at -j 2, 17.4 at -j 4)
SHARD_WORKERS_MQ = 2
MCP_NAMESPACE_SHARDS = 4    # shards 1..4 run on Namespace 8x16 (-j 2); shards 5..20 overflow to free ubuntu-latest (-j 2)
MCP_HOSTED_SHARDS = 16      # up to 16 free GitHub-hosted ubuntu-latest shards alongside Namespace (or standalone in advisory)
CHUNK_SECONDS = 600.0       # an independent file's chunks (shard.py plan --chunk-seconds)
COMMITTED_TIMINGS = "tools/mcp/ci-timings.json"
MAX_PLANNED_SHARDS = MCP_NAMESPACE_SHARDS + MCP_HOSTED_SHARDS  # 4 Namespace 8x16 + up to 16 free ubuntu-latest = 20
MAX_SHARDS = 256            # a workflow's matrix limit: full and nightly take as many as they need
FILTER_LIMIT = 60000        # a longer --gtest_filter runs everything instead (an argument's size)
# Intra-runner parallel GTest execution (tools/ci/unit_split.py run, UNIT_PARALLEL=4 / HTMLUI_PARALLEL=4)
# runs 4 balanced shards inside one 8x16 VM instead of splitting across 2 VMs (which doubled Namespace Linux
# vCPU demand and queue wait). Keep UNIT_PARTS / HTMLUI_PARTS at 1; unit_split.py objects/pack/wait stay
# available if a multi-runner split is ever needed again.
UNIT_PARTS = {"core": 1, "editor": 1}
HTMLUI_PARTS = 1
# Minimum seconds between consecutive advisory dispatches from push runs (3 hours); ci.yml's 4-hour cron
# catches up any commits that landed during a throttled window so no commit is ever missed.
ADVISORY_MIN_INTERVAL = 10800
# the test lanes the merge queue leaves to the advisory run while ADVISORY_LANES names them (and the
# test runs reported apart from their job, report.TEST_REPORTS)
QUEUE_DEFERRABLE = ("unit", "asan", "htmlui", "mcp", "smoke")
# the test lanes whose selection (check-changed's) runs and blocks on a pull request and in the merge queue
# though ADVISORY_LANES names them (the owner, 2026-12-03: a change must not land with the tests it affects
# red; their failures had surfaced only after the merge, in the advisory run). The full suites stay in the
# advisory run and the nightly. Not asan (63-133 min a job in advisory runs 47100423905, 47112853995,
# 47131781189) nor smoke (one job building every game for any engine change, no per-change selection; it
# ended 50-61 min into those runs): they stay advisory
AFFECTED_LANES = ("unit", "htmlui", "mcp")
# the repository variable that turns AFFECTED_LANES off (ci.yml passes --affected-tests off): the rollback,
# which needs no merge (a ci.yml revert would itself run every affected test in the queue)
AFFECTED_VARIABLE = "AFFECTED_TESTS"
# the start of an advisory run's name (ci.yml run-name), by which the next one finds what it tested
ADVISORY_TITLE = "Advisory tests of "
# what a game's export and launch read (the smoke lane): check-changed's compile and saved-output
# families, the engine, the templates and fixtures, the smoke scripts, and what builds everything
SMOKE_PATHS = ("engine/*", *cc.COMPILE_PATHS, *cc.SAVED_OUTPUT_PATHS, "editor/resources/templates/*", "tools/fixtures/*",
               "tools/smoke-test.sh", "tools/ci/smoke_*", "tools/ci/parity.sh", "tools/mcp/nav_smoke.py", *cc.ALL_TRIGGERS)
# the CI_EXCLUDED files the nightly cannot run either (the ones needing the uncommitted default
# fixture are found by run_tests.default_fixture_reason)
NIGHTLY_LEFT_OUT = {
    "test_sound_library_pipeline.py": "needs the pinned download cache (JASPER_SOUND_CACHE), which CI has not",
    "test_sound_library_semantic.py": "needs the semantic model cache (JASPER_SOUND_CACHE), which CI has not",
    "test_pixel_fonts_export.py": "reads a SMOKE_METHOD=compile smoke run of tools/fixtures/pixel-fonts made first on "
                                  "the same machine, which an MCP shard does not make",
    "test_pixel_fx_export.py": "reads SMOKE_METHOD=compile smoke runs of tools/fixtures/pixel-fx-game made first on "
                               "the same machine (PFX_SMOKE_DIRS), which an MCP shard does not make",
}
# the asan lane on a pull request: what the sanitizers can see is compiled code (C/C++, and the .inc
# files it includes) and what builds and runs it (CMake and its presets, the image, tools/build.sh, the
# vendored libraries, the test runner and gate). CI's own scripts, docs, MCP tests, assets and test
# data change no instrumented code: the advisory run on main runs ASan over them after the merge
SANITIZER_INPUTS = (*(f"*{ext}" for ext in (*cc.CXX, ".inc", ".cmake")), "*CMakeLists.txt", "CMakePresets.json",
                    "engine/cmake/*", "docker/*", "tools/build.sh", "tools/with-xvfb.sh", "tools/ci/gtest-gate.py",
                    "libs/*", "engine/libs/*", "editor/libs/*")
# the lane's own settings and definition (ci.yml's asan job and the workflow's env, definition_change):
# no selection sees what they change, so every test of both binaries runs under them
ASAN_SETTINGS = ("tools/sanitizers/*",)
WORKFLOW = ".github/workflows/ci.yml"
ASAN_JOB = "asan"
# the macos and ios lanes on a pull request: what only an Apple build reads. macOS runners are the scarce
# ones (5 for the organization; jobs waited a median of 2 h, up to 10, on 2026-11-23), and the merge queue
# is the gate: it builds macos for whatever the macOS build compiles or links, a push to main, full runs
# and the nightly for every change that builds. A PR runs them for the Apple platform code, the Xcode project and the
# scripts that sync it (lint checks its source lists: tools/test_xcode_sync_sources.py), the Metal shader
# stubs, and the lanes' own scripts (tools/ci/macos.sh, its common part, retry.sh, the report action); not
# for a ci.yml change alone. The merge queue builds ios by the same rule: it is a compile check with the
# Apple compiler the queue's macos lane runs on every C/C++ change, and nightly.yml's ios job builds it every night
APPLE_INPUTS = ("engine/platform/apple/*", "engine/platform/mac/*", "engine/workspaces/xcode/*", "tools/xcode_sync_*",
                "tools/*/xcode_sync_*", "tools/test_xcode_sync_sources.py", "engine/shaders/msl21*", "tools/ci/macos.sh",
                "tools/ci/platform-common.sh", "tools/ci/retry.sh", ".github/actions/report/*")
APPLE_LANES = ("macos", "ios")
# the macos lane in the merge queue, the last gate before main: what an Apple build alone reads
# (MACOS_PATHS: APPLE_INPUTS, Objective-C sources, Mac and Apple named sources and resources, the vendored
# sokol, the lane's ccache actions), whatever else the macOS build compiles or links (MACOS_BUILD: C/C++
# sources and headers, CMake, the vendored libraries, the embedded shader library, the Compile build's
# inputs and fixture), and ci.yml's macos job or env (macos_inputs). Only those: a guard on what an Apple
# macro or CMake setting named let a Linux-pinned hash in a C++ test (#744) and std::to_chars's
# availability (#649) reach main. macOS caps the queue (5 hosted runners and je-mac, a macos job a group),
# so docs, Python tooling, MCP tests and assets leave it out; a push to main then runs the whole lane
# (macos_full), the nightly always
MACOS_PATHS = (*APPLE_INPUTS, "*.mm", "*.m", "*/Mac[A-Z]*", "*Mac.cpp", "*Mac.h", "*/Apple*", "editor/resources/macos/*",
               "engine/libs/sokol/*", "tools/ci/macos.sh", ".github/actions/ccache-restore/*", ".github/actions/ccache-save/*")
MACOS_BUILD = (*(f"*{ext}" for ext in (*cc.CXX, ".inc", ".in")), "*CMakeLists.txt", "*.cmake", "CMakePresets.json",
               "engine/cmake/*", "libs/*", "engine/libs/*", "editor/libs/*", "engine/shaderlib/*", *cc.COMPILE_PATHS,
               "tools/ci/compile-smoke.sh", "tools/fixtures/post-processing/*")
MACOS_JOB = "macos"
# The lanes a path filter plans (docs/specs/S102-prebuilt-engine-library.md R16, §10): on a pull request, in
# the merge queue and on a push to main only for their inputs (a push keeps their cache volumes warm, and is
# the green-on-main record R16's week counts); every lane else (.github/, no plan, full, nightly). The queue
# leaves one out as a planned skip (queue_off), which Check accepts.
# linux-clang: the players' configuration (the full variant, every module) compiled with the pinned Linux
# toolchain (R18) under WERROR=1, blocking. Contributors build with GCC 11 and the players ship Clang's output,
# so both must stay warning-free (§10). Its inputs: the engine, the toolchain description and the image and
# scripts that select it
LINUX_CLANG_INPUTS = ("engine/*", "tools/toolchains/*", "docker/linux.Dockerfile", "tools/build.sh",
                      "tools/players/build_linux_player.sh", "tools/ci/linux_clang.sh")
# prebuilt-enginelib-linux (R16): the Linux full-variant engine library archive built with the pinned toolchain,
# then AC3 on Linux, for a change to the archive path: the R6 unit list, the R7 fingerprint or the
# JASPERENGINE_PREBUILT_ENGINE path (their CMake modules, or engine/CMakeLists.txt lines near ENGINELIB_CMAKE:
# enginelib_inputs), the packaging, the editor's selection code and the R18 toolchain description. Advisory
# until it has been green on main for a week (ci.yml ADVISORY_LANES), but the merge queue runs it: it is not
# QUEUE_DEFERRABLE
ENGINELIB_PATHS = ("tools/players/package_player.py", "tools/players/package_enginelib.py", "tools/players/build_linux_player.sh",
                   "engine/cmake/JasperEngineLib*", "engine/cmake/JasperPrebuilt*", "engine/cmake/JasperLinuxClang*",
                   "editor/ExporterPrebuilt.cpp", "editor/*EngineLibrar*", "tools/toolchains/linux-clang.json",
                   "tools/toolchains/build_linux_toolchain.sh", "tools/tests/enginelib-fingerprint/*", "tools/ci/check_enginelib.py",
                   "tools/ci/enginelib_*", "tools/fixtures/cpp-cube/*")
ENGINELIB_CMAKE = re.compile(r"PREBUILT_ENGINE|PER_GAME|per.game|ENGINELIB|FINGERPRINT", re.I)
ENGINELIB_CMAKE_FILES = ("engine/CMakeLists.txt",)
PATH_LANES = ("linux-clang", "prebuilt-enginelib-linux")
# The website lane: website/ (the project's site, GitHub Pages) is checked by its own lane only, and only it plans
# that lane (the owner, 2026-12-06: a site change runs no engine lane, an engine change no site check), but for
# the lane's own definition: its job in ci.yml (definition_change of the job alone: the workflow's env is the
# engine builds') and its rule here (a changed line of this file naming the website: website_inputs). Not on a
# push to main (.github/workflows/website.yml builds and deploys the site when it changes there, and the lane
# keeps no cache), in the advisory run or the nightly (the engine's tests); in a full run, as every lane
# Precise path-gating for platform lanes that only build a subset of the tree:
# web builds `cmake -S engine` (Emscripten) and runs tools/web/browser_gate.py; editor-only or Python-only
# changes never affect it. android builds `engine/workspaces/androidstudio`; same.
WEB_LANE_INPUTS = ("engine/*", "libs/*", "CMakeLists.txt", "CMakePresets.json", "docker/web.Dockerfile",
                   "tools/build.sh", "tools/web/*", "tools/textures/runtime_size.py", "tools/ci/check-presets.sh")
ANDROID_LANE_INPUTS = ("engine/*", "libs/*", "CMakeLists.txt", "CMakePresets.json", "docker/android.Dockerfile",
                       "tools/build.sh", "tools/android*", "tools/ci/android_*", "tools/ci/check_android_image.sh",
                       "tools/ci/check_gradle_warnings.py")
# windows builds the editor + engine + compile-smoke + unit tests; pure Python/MCP-test/Linux-tool PRs skip it.
WINDOWS_LANE_INPUTS = ("engine/*", "editor/*", "libs/*", "CMakeLists.txt", "CMakePresets.json",
                       "CopyEditorEngine.cmake", "docs/mcp/guide/*", "docs/unity-glossary.md", "docs/editor/*",
                       "NOTICE.md", "LICENSE", "tools/lua_api/*", "tools/ci/windows.sh", "tools/ci/platform-common.sh",
                       "tools/ci/check-notices.py", "tools/ci/check-windows-imports.py", "tools/ci/check-call-cli.py",
                       "tools/ci/compile-smoke.sh", "tools/fixtures/post-processing/*", "tools/ci/gtest-gate.py",
                       "tools/ci/unit_split.py", ".github/actions/report/*", ".github/actions/ccache-*")
# windows engine-glcore builds `cmake -S engine` + core tests (which also compiles editor/procmat/*): an
# editor-only change outside editor/procmat/* cannot affect engine-glcore.
WINDOWS_GLCORE_INPUTS = ("engine/*", "editor/procmat/*", "libs/*", "CMakeLists.txt", "CMakePresets.json",
                         "tools/ci/windows.sh", "tools/ci/platform-common.sh", "tools/ci/gtest-gate.py",
                         "tools/ci/unit_split.py")
# linux builds the editor + engine + checks; pure Python/CI-tooling PRs where neither linux build nor
# mcp/smoke/prebuilt-enginelib-linux is needed skip linux (lint already runs every Python self-test).
LINUX_LANE_INPUTS = ("engine/*", "editor/*", "libs/*", "CMakeLists.txt", "CMakePresets.json",
                     "CopyEditorEngine.cmake", "docker/linux.Dockerfile", "tools/build.sh",
                     "tools/lua_api/*", "docs/mcp/guide/*", "docs/unity-glossary.md", "NOTICE.md", "LICENSE",
                     "tools/ci/editor_install.sh", "tools/ci/check-notices.py", "tools/check_fanout.py",
                     "tools/mcp/tool_budget.py", "tools/mcp/budget.json", "tools/textures/runtime_size.py")
WEBSITE_PATHS = ("website/*",)
WEBSITE_JOB = "website"
# Workflows that ci.yml's engine lanes do not execute: actionlint (the lint lane) checks them, so editing
# them alone runs lint only instead of triggering the every-lane fallback of a .github/ change.
WEBSITE_WORKFLOW = ".github/workflows/website.yml"
LINT_ONLY_WORKFLOWS = (
    WEBSITE_WORKFLOW,
    ".github/workflows/nightly.yml",
    ".github/workflows/build-release.yml",
    ".github/workflows/release.yml",
    ".github/workflows/images.yml",
    ".github/workflows/mcp-timings-refit.yml",
    ".github/workflows/ci-report.yml",
)
PLANNER = "tools/ci/plan_lanes.py"
# the repository variable that runs a pull request's blocking lanes only (off), as the merge queue does, while
# GitHub's 60 concurrent jobs are the bottleneck: its advisory test lanes run on main after the merge anyway
PR_ADVISORY_VARIABLE = "PR_ADVISORY_LANES"
# the repository variable that turns the selection off (ci.yml passes --full-selection when it is "true")
FULL_SELECTION_VARIABLE = "CI_FULL_SELECTION"
# off: a pull request's merge-only update (tools/ci/merge_only.py) runs its full plan too
MERGE_ONLY_VARIABLE = "PR_MERGE_ONLY"
TEST_NAME = re.compile(r"^test_\w+\.py::\w+$")
# run_tests.py --list through uv and the harness's pinned packages (tools/ci/test_plan_lanes.py's
# scratch test files import nothing, and list without them)
LIST_WITH_UV = True


# ---------------------------------------------------------------------------------------- inputs

def load_module(path: Path, name: str):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


# (TEST_REPORTS: the test runs reported apart from their job)
report = load_module(HERE / "report.py", "plan_lanes_report")
plan_inputs = load_module(HERE / "plan_inputs.py", "plan_lanes_plan_inputs")
merge_only = load_module(HERE / "merge_only.py", "plan_lanes_merge_only")


def git(root: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(["git", *args], cwd=str(root), capture_output=True, text=True, errors="replace")


def resolve(root: Path, ref: str) -> str | None:
    r = git(root, "rev-parse", "--verify", "--quiet", f"{ref}^{{commit}}")
    return r.stdout.strip() if r.returncode == 0 and r.stdout.strip() else None


def run_check_changed(root: Path, base: str, out: Path, deps_from: Path | None,
                      coverage_map: Path | None) -> tuple[dict | None, str]:
    """check-changed's plan of root's HEAD against base, or None and why there is none."""
    command = [sys.executable, "-I", str(TOOLS / "check_changed.py"), "--root", str(root), "--base", base,
               "--plan-json", str(out)]
    if deps_from:
        command += ["--deps-from", str(deps_from)]
    # (no --coverage-map: no map, whatever this machine keeps; check-changed then plans the CI suite)
    env = dict(os.environ, JASPER_MCP_COVERAGE_MAP=str(coverage_map or out.parent / "no-coverage-map.json"))
    r = subprocess.run(command, cwd=str(root), env=env, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        return None, f"tools/check_changed.py --plan-json exited {r.returncode}: {(r.stderr or r.stdout).strip()[-300:]}"
    try:
        return json.loads(out.read_text()), ""
    except (OSError, ValueError) as e:
        return None, f"tools/check_changed.py wrote no readable plan ({e})"


def mcp_suites(root: Path) -> tuple[list[str], dict[str, str], dict[str, str]]:
    """The CI suite's files; the files it leaves out with the reason of each; and of those, the ones
    the nightly cannot run either, with the reason."""
    run_tests = load_module(root / "tools" / "mcp" / "run_tests.py", "plan_lanes_run_tests")
    tests = root / "tools" / "mcp" / "tests"
    files, _problems, excluded = run_tests.ci_files(tests)
    left_out = dict(excluded)
    nightly_out = {}
    for name, why in excluded:
        # (ci_files gives a CI_EXCLUDED file's own reason only: it may need the fixture as well)
        fixture = run_tests.default_fixture_reason(tests / name)
        if fixture:
            nightly_out[name] = f"needs the default fixture project, which CI has no copy of ({fixture})"
        elif name in NIGHTLY_LEFT_OUT:
            nightly_out[name] = NIGHTLY_LEFT_OUT[name]
    return [f.name for f in files], left_out, nightly_out


def list_tests(root: Path, files: list[str]) -> tuple[list[str] | None, str]:
    """`run_tests.py --list` of the files (it imports them: some make their tests as they load, which
    no static reading sees), through the harness's pinned packages."""
    paths = [str(root / "tools" / "mcp" / "tests" / f) for f in files]
    uv = shutil.which("uv") or str(Path.home() / ".local" / "bin" / "uv")
    if LIST_WITH_UV and Path(uv).is_file():
        command = [uv, "run", "--quiet", "--no-project", "--with-requirements", str(root / "tools/mcp/requirements.txt"),
                   "python", str(root / "tools/mcp/run_tests.py"), "--list", *paths]
    else:
        command = [sys.executable, str(root / "tools/mcp/run_tests.py"), "--list", *paths]
    r = subprocess.run(command, cwd=str(root), capture_output=True, text=True, errors="replace")
    names = [line.strip() for line in r.stdout.splitlines() if TEST_NAME.match(line.strip())]
    if r.returncode != 0 or not names:
        return None, f"run_tests.py --list exited {r.returncode} with {len(names)} test(s): {r.stderr.strip()[-300:]}"
    return names, ""


def mcp_shard_spec(k: int, *, hybrid: bool = False, hosted_only: bool = False,
                   workers: int = SHARD_WORKERS, ns_workers: int = SHARD_WORKERS_MQ,
                   ns_speed: float = 1.0, hosted_speed: float = HOSTED_MCP_SPEED) -> str:
    """shard.py --shard spec for 1-based shard k: hybrid mixes fast Namespace 8x16 (-j 2) shards 1..4
    with free GitHub-hosted ubuntu-latest (-j 2, speed=1.6) overflow shards 5..20 so all shards finish
    at the same wall-clock time."""
    if hybrid:
        if k <= MCP_NAMESPACE_SHARDS:
            return f"{k}:{ns_workers}" + (f":speed={ns_speed}" if ns_speed != 1.0 else "")
        return f"{k}:{workers}:speed={hosted_speed}"
    if hosted_only:
        return f"{k}:{workers}:speed={hosted_speed}"
    return f"{k}:{workers}"


def shard_count(shard, tests: list[str], times: dict[str, float], tests_dir: Path, cap: int,
                workers: int = SHARD_WORKERS, *, shard_spec=None, setup_for=None) -> int:
    """The fewest shards that no more shards (up to cap) beat by more than the setup the added ones
    cost (SHARD_SETUP_SECONDS on Namespace, HOSTED_SHARD_SETUP_SECONDS on ubuntu-latest): past that a
    shard costs a runner more than it saves the lane, and once the longest chunk sets the length it
    saves nothing."""
    chunks = shard.make_chunks(tests, times, CHUNK_SECONDS, tests_dir)
    total = sum(c.seconds for c in chunks)
    longest = max((c.seconds for c in chunks), default=0.0)
    spec_fn = shard_spec or (lambda k: f"{k}:{workers}")
    cost_fn = setup_for or (lambda _k: SHARD_SETUP_SECONDS)
    if shard_spec is None:
        # (past this many the longest chunk alone is the length)
        upper = max(1, min(cap, math.ceil(total / (workers * max(longest, 1.0))) + 1))
    else:
        # heterogeneous capacities: stop once cumulative effective workers can run total within longest
        cap_sum = 0.0
        upper = 1
        for k in range(1, max(1, cap) + 1):
            s = shard.parse_shard(spec_fn(k))
            cap_sum += s.workers / max(s.speed, 0.01)
            upper = k
            if cap_sum * max(longest, 1.0) >= total:
                upper = min(cap, k + 1)
                break

    def estimate(n: int) -> float:
        shards = [shard.parse_shard(spec_fn(k)) for k in range(1, n + 1)]
        shard.assign([dataclasses.replace(c) for c in chunks], shards)
        return max(max(s.finish) for s in shards)

    estimates = {n: estimate(n) for n in range(1, upper + 1)}
    for n in range(1, upper + 1):
        if all(estimates[n] - estimates[m] <= sum(cost_fn(k) for k in range(n + 1, m + 1))
               for m in range(n + 1, upper + 1)):
            return n
    return upper


def readable(root: Path, paths: list[Path]) -> tuple[list[Path], list[str]]:
    """The timings files that parse, and a fallback for each that does not."""
    good, fallbacks = [], []
    for p in paths:
        try:
            json.loads(p.read_text())
            good.append(p)
        except (OSError, ValueError) as e:
            name = p.relative_to(root) if p.is_relative_to(root) else p
            fallbacks.append(f"MCP timings {name} left out ({type(e).__name__}: {e}): the shards are planned without it")
    return good, fallbacks


def plan_shards(root: Path, tests: list[str], test_seconds: Path | None, cap: int, out: Path,
                committed: bool = True, workers: int = SHARD_WORKERS, *,
                hybrid: bool = False, hosted_only: bool = False) -> tuple[list[str], str, list[str]]:
    """The shards, a note on them, and the fallbacks taken (a timings file left out)."""
    shard = load_module(root / "tools" / "mcp" / "shard.py", "plan_lanes_shard")
    paths, fallbacks = readable(root, [p for p in (test_seconds, root / COMMITTED_TIMINGS if committed else None)
                                       if p and p.is_file()])
    times = shard.load_timings(paths)
    if hybrid:
        spec_fn = lambda k: mcp_shard_spec(k, hybrid=True, workers=workers)
        cost_fn = lambda k: SHARD_SETUP_SECONDS if k <= MCP_NAMESPACE_SHARDS else HOSTED_SHARD_MIN_SAVE_SECONDS
    elif hosted_only:
        spec_fn = lambda k: mcp_shard_spec(k, hosted_only=True, workers=workers)
        cost_fn = lambda _k: HOSTED_SHARD_MIN_SAVE_SECONDS
    else:
        spec_fn = None
        cost_fn = None
    n = shard_count(shard, tests, times, root / "tools" / "mcp" / "tests", cap,
                    workers=workers, shard_spec=spec_fn, setup_for=cost_fn)
    out.mkdir(parents=True, exist_ok=True)
    (out / "tests.txt").write_text("\n".join(tests) + "\n")
    command = [sys.executable, "-I", str(root / "tools/mcp/shard.py"), "plan", "--tests", str(out / "tests.txt"),
               "--out", str(out), "--chunk-seconds", str(CHUNK_SECONDS)]
    if paths:
        command += ["--timings", *map(str, paths)]
    for k in range(1, n + 1):
        command += ["--shard", spec_fn(k) if spec_fn else f"{k}:{workers}"]
    r = subprocess.run(command, cwd=str(root), capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        return [], f"tools/mcp/shard.py plan exited {r.returncode}: {r.stderr.strip()[-300:]}", fallbacks
    estimate = json.loads((out / "plan.json").read_text())["estimate_seconds"]
    sources = " and ".join(([COMMITTED_TIMINGS] if root / COMMITTED_TIMINGS in paths else []) +
                           (["the recorded test seconds"] if test_seconds in paths else []))
    if hybrid:
        ns_n = min(n, MCP_NAMESPACE_SHARDS)
        ho_n = max(0, n - ns_n)
        pool_desc = (f"{ns_n} Namespace 8x16 ({SHARD_WORKERS_MQ}w) + {ho_n} hosted ({workers}w)"
                     if ho_n else f"{ns_n} Namespace 8x16 ({SHARD_WORKERS_MQ}w)")
    else:
        pool_desc = f"{n} shard(s) of {workers} editors"
    return [str(k) for k in range(1, n + 1)], (f"{len(tests)} MCP test(s) in {pool_desc}, "
                                               f"the longest estimated at {estimate / 60:.0f} min, by "
                                               f"{sources or f'no timings ({shard.DEFAULT_SECONDS:.0f} s a test)'}"), fallbacks


# ---------------------------------------------------------------------------------------- the rules

def suite_choice(value) -> tuple[bool, str]:
    """check-changed's selection of one test binary ("all" or suites): whether it runs, its filter."""
    if value == "all":
        return True, ""
    if value:
        return True, cc.suite_filter(list(value))
    return False, ""


def decide(event: str, plan: dict | None, plan_error: str, ci: list[str], left_out: dict[str, str],
           nightly_out: dict[str, str], advisory=(), superseded_by: tuple[str, str] | None = None,
           full_selection: bool = False, asan_definition: str = "", pr_advisory: bool = True,
           macos_inputs: str | None = None, enginelib_inputs: str | None = None, affected: bool = True,
           website_inputs: str | None = None, namespace_on: set[str] | None = None,
           advisory_throttled: str = "", lane_definitions: dict[str, str] | None = None) -> dict:
    """The lanes of an event, from check-changed's plan (None: there is none, plan_error says why),
    in LANES order; advisory: ADVISORY_LANES; superseded_by: a newer push to main, and a path it
    changed that builds (newer_push). full_selection (the rollback switch, FULL_SELECTION_VARIABLE):
    a pull request, the merge queue or the advisory run runs every lane whole for any change that builds.
    asan_definition: the asan lane's definition changed, and where (definition_change). macos_inputs:
    the first input the macOS build reads in the change (macos_inputs; "": none, so the queue leaves macos out; None:
    not known, so it runs). enginelib_inputs: the first input of the prebuilt-enginelib-linux lane
    (enginelib_inputs: a path, or an engine/CMakeLists.txt change near the archive's settings; "": none; None:
    not read, so the paths alone, ENGINELIB_PATHS). pr_advisory
    (PR_ADVISORY_VARIABLE): False runs a pull request's blocking lanes only, as the merge queue does.
    affected (AFFECTED_VARIABLE): a pull request and the merge queue run the AFFECTED_LANES' selection and
    count it in Check (`blocking`), whatever ADVISORY_LANES and pr_advisory say. website_inputs: the first input of
    the website lane (website_inputs; "": none; None: not read, so the paths alone, WEBSITE_PATHS).
    namespace_on: OSes currently routed to Namespace (when non-empty, push skips lanes whose volumes
    merge_group already committed). advisory_throttled: reason push did not dispatch a new advisory run."""
    ns_oses = set(namespace_on or ())
    gated = affected and event in ("pull_request", "merge_group")
    result = _decide("merge_group" if event == "advisory" else event, plan, plan_error, ci, left_out, nightly_out,
                     full_selection, asan_definition, macos_inputs, enginelib_inputs,
                     select=gated and event == "merge_group", namespace_on=ns_oses,
                     lane_definitions=lane_definitions or {})
    result["lanes"][WEBSITE_JOB] = website_lane(event, plan, website_inputs)
    result["queue_off"] = [n for n in result["queue_off"] if n != WEBSITE_JOB]
    if event == "merge_group" and not result["lanes"][WEBSITE_JOB]["run"]:
        result["queue_off"].append(WEBSITE_JOB)
    result["advisory_off"] = []
    result["build_only"] = []
    result["unbuilt"] = []
    result["dispatch_advisory"] = False
    # the ADVISORY_LANES lanes this run counts in Check (check_gate.py, report.py: not advisory here)
    result["blocking"] = [n for n in AFFECTED_LANES if n in advisory] if gated else []
    deferred = set(advisory) - set(result["blocking"])
    if event == "advisory":
        keep_advisory_only(result, set(advisory))
    elif event == "merge_group":
        leave_advisory_out(result, deferred, unbuilt=True)
    elif event == "pull_request" and not pr_advisory:
        leave_advisory_out(result, deferred, f"a pull request while {PR_ADVISORY_VARIABLE} is off")
    elif event == "push" and superseded_by:
        sha, path = superseded_by
        for name in LANES[1:]:
            result["lanes"][name] = {"run": False, "why": f"push to main: superseded by {sha[:7]} ({path} changed), "
                                                          "pushed within the admission delay: its run builds and saves the caches"}
        result["mcp"] = {"mode": "none", "files": [], "not_in_ci": []}
    elif event == "push":
        lanes = result["lanes"]
        result["build_only"] = [n for n in ("unit", "asan", "htmlui") if lanes[n]["run"]]
        result["build_only"] += [t for t, job in report.TEST_REPORTS.items() if lanes[job]["run"]]
        has_building = (plan is None) or any(
            not cc.ci_reads_nothing(f) and not website_path(f) and f not in LINT_ONLY_WORKFLOWS
            for f in (plan.get("files") or [])
        )
        result["dispatch_advisory"] = (
            has_building
            and not advisory_throttled
            and bool(set(advisory) & {*QUEUE_DEFERRABLE, *report.TEST_REPORTS})
        )
    result["lanes"] = {name: result["lanes"][name] for name in LANES}
    result["unit_ctest"] = unit_ctest(plan, result)
    return result


def unit_ctest(plan: dict | None, result: dict) -> str:
    """The unit (core) job's CTest label (tools/build.sh UNIT_CTEST): the crash ctests whenever the job runs
    every core test, or the plan selected them (check-changed's CRASH_CTEST_PATHS and what
    jasperengine-crash-test includes), else none."""
    if not result["unit_run"]["core"]:
        return ""
    if not result["unit_filter"]["core"] or (plan or {}).get("unit_ctest"):
        return cc.CRASH_CTEST_LABEL
    return ""


def website_path(path: str) -> bool:
    """A path of the site or its deploy workflow, which no engine lane reads (WEBSITE_PATHS, WEBSITE_WORKFLOW)."""
    return cc.match(path, WEBSITE_PATHS) or path == WEBSITE_WORKFLOW


def website_lane(event: str, plan: dict | None, inputs: str | None) -> dict:
    """The website lane of an event: for its own inputs (inputs, else the site's paths) on a pull request, a
    dispatch and in the merge queue, in every full run, never on a push, in the advisory run or the nightly."""
    if event == "push":
        return {"run": False, "why": f"push to main: {WEBSITE_WORKFLOW} builds and deploys the site when it changes, "
                                     "and the lane keeps no cache"}
    if event in ("advisory", "nightly"):
        return {"run": False, "why": "the engine's tests only: the site was checked on its pull request and in the merge queue"}
    if event == "full":
        return {"run": True, "why": "workflow_dispatch with full: true: every lane"}
    if plan is None:
        return {"run": True, "why": "no plan: the lane runs (fail open)"}
    found = inputs if inputs is not None else next((f for f in plan["files"] if cc.match(f, WEBSITE_PATHS)), "")
    if found:
        return {"run": True, "why": f"{found} changed: the site's lint, type check, tests and build"}
    return {"run": False, "why": f"nothing of the website changed (WEBSITE_PATHS, its job in ci.yml, its rule in {PLANNER})"}


def leave_advisory_out(result: dict, advisory: set[str], who: str = "the merge queue", unbuilt: bool = False) -> None:
    """The merge queue (or a pull request while PR_ADVISORY_VARIABLE is off): the advisory test lanes and
    test runs planned off, so its Check waits only for what can block the merge (they run in the
    advisory run a push to main dispatches). A plan that runs nothing keeps nothing."""
    lanes = result["lanes"]
    if not any(entry["run"] for name, entry in lanes.items() if name != "changes"):
        return
    for name in QUEUE_DEFERRABLE:
        if name in advisory and lanes[name]["run"]:
            lanes[name] = {"run": False, "why": f"{who}: advisory (ADVISORY_LANES), so it cannot block the "
                                                "merge; it runs in the advisory run a push to main dispatches"}
            result["advisory_off"].append(name)
    if "mcp" in result["advisory_off"]:
        result["mcp"] = {"mode": "none", "files": [], "not_in_ci": []}
    if (lanes["linux"]["run"]
            and lanes["linux"]["why"] == "needed for editor-install (mcp/smoke/prebuilt-enginelib-linux)"
            and not (lanes["mcp"]["run"] or lanes["smoke"]["run"] or lanes["prebuilt-enginelib-linux"]["run"])):
        lanes["linux"] = {"run": False, "why": "no Linux build input changed and no downstream lane (mcp/smoke/prebuilt-enginelib-linux) runs"}
        if who == "the merge queue" and "linux" not in result["queue_off"]:
            result["queue_off"].append("linux")
    for test_run, job in report.TEST_REPORTS.items():
        if test_run in advisory and lanes[job]["run"]:
            result["advisory_off"].append(test_run)
            result["build_only"].append(test_run)
            # unbuilt: its binary is not even built (the merge queue: an MSVC-only compile error in a test
            # shows on main after the merge, in the advisory run, which builds and runs it)
            if unbuilt:
                result["unbuilt"].append(test_run)


def merge_only_plan(result: dict, why: str) -> None:
    """A pull request whose new head only merges main into a head that passed Check (merge_only.detect): lint as
    planned (the lints and the generators' checks), every other lane off with why. The merge queue runs the full
    plan before the change lands."""
    lanes = result["lanes"]
    for name in LANES[1:]:
        if name != "lint":
            lanes[name] = {"run": False, "why": why}
    result.update(unit_run={"core": False, "editor": False}, unit_filter={"core": "", "editor": ""}, unit_ctest="",
                  asan_run={"core": False, "editor": False}, asan_filter={"core": "", "editor": ""}, htmlui_filter="",
                  mcp={"mode": "none", "files": [], "not_in_ci": []}, blocking=[], advisory_off=[], build_only=[],
                  unbuilt=[], queue_off=[])


def keep_advisory_only(result: dict, advisory: set[str]) -> None:
    """The advisory run (result: the merge queue's plan): the advisory test lanes and test runs as the
    queue would run them, linux when mcp or smoke runs (the editor install), a test run's job; the rest
    ran in the queue. A plan that runs nothing keeps its reasons."""
    lanes = result["lanes"]
    if not any(entry["run"] for name, entry in lanes.items() if name != "changes"):
        return
    queue = dict(lanes)
    for name in LANES[1:]:
        lanes[name] = {"run": False, "why": "the advisory run: not advisory (ADVISORY_LANES), so the merge queue ran it"}
    for name in QUEUE_DEFERRABLE:
        if name in advisory:
            lanes[name] = {"run": queue[name]["run"], "why": "the advisory run: advisory (ADVISORY_LANES), so not run in "
                                                             f"the merge queue: {queue[name]['why']}"}
    if "mcp" not in advisory:
        result["mcp"] = {"mode": "none", "files": [], "not_in_ci": []}
    if lanes["mcp"]["run"] or lanes["smoke"]["run"]:
        lanes["linux"] = {"run": True, "why": "the advisory run: the editor install the mcp and smoke lanes run"}
    for test_run, job in report.TEST_REPORTS.items():
        if test_run in advisory and queue[job]["run"]:
            lanes[job] = {"run": True, "why": f"the advisory run: for its test run {test_run}, advisory (ADVISORY_LANES), "
                                              "so not run in the merge queue"}


def _decide(event: str, plan: dict | None, plan_error: str, ci: list[str], left_out: dict[str, str],
            nightly_out: dict[str, str], full_selection: bool = False, asan_definition: str = "",
            macos_inputs: str | None = None, enginelib_inputs: str | None = None, select: bool = False,
            namespace_on: set[str] | None = None, lane_definitions: dict[str, str] | None = None) -> dict:
    """select: the merge queue runs the unit and HTML UI selection, as a pull request (AFFECTED_LANES),
    not every test."""
    ns_oses = set(namespace_on or ())
    defs = lane_definitions or {}
    lanes: dict[str, dict] = {}
    fallbacks: list[str] = []
    result = {"lanes": lanes, "unit_filter": {"core": "", "editor": ""}, "unit_run": {"core": False, "editor": False},
              "asan_filter": {"core": "", "editor": ""}, "asan_run": {"core": False, "editor": False},
              "htmlui_filter": "", "mcp": {"mode": "none", "files": [], "not_in_ci": []}, "fallbacks": fallbacks,
              "queue_off": [], "macos_full": False, "selected": select}

    def lane(name: str, run: bool, why: str) -> None:
        lanes[name] = {"run": run, "why": why}

    def tests_dir_path(name: str) -> str:
        return f"tools/mcp/tests/{name}"

    def mcp_whole(nightly: bool = False) -> None:
        files = sorted(set(ci) | ({n for n in left_out if n not in nightly_out} if nightly else set()))
        out = nightly_out if nightly else left_out
        result["mcp"] = {"mode": "nightly" if nightly else "ci", "files": [tests_dir_path(f) for f in files],
                         "not_in_ci": [{"file": tests_dir_path(n), "reason": w} for n, w in sorted(out.items())]}

    def everything(why: str, nightly: bool = False) -> None:
        for name in LANES:
            lane(name, True, why if name != "changes" else "plans the lanes")
        result["unit_run"] = {"core": True, "editor": True}
        result["asan_run"] = {"core": True, "editor": True}
        mcp_whole(nightly)

    def asan_scope() -> None:
        """A pull request's asan lane: the unit lane's selection when the sanitizers can see the change
        (SANITIZER_INPUTS), every test when the lane's settings or definition changed, else nothing."""
        own = [f for f in files if cc.match(f, ASAN_SETTINGS)] + ([asan_definition] if asan_definition else [])
        seen = [f for f in files if cc.match(f, SANITIZER_INPUTS)]
        if own:
            result["asan_run"], result["asan_filter"] = {"core": True, "editor": True}, {"core": "", "editor": ""}
            lane("asan", True, f"{own[0]} changed (the lane's settings or definition): every unit test under ASan and UBSan")
        elif not seen:
            result["asan_run"], result["asan_filter"] = {"core": False, "editor": False}, {"core": "", "editor": ""}
            lane("asan", False, "no path the sanitizers see changed (C/C++, CMake, the image, tools/build.sh, vendored "
                                "libraries): the advisory run on main runs ASan after the merge")
        elif lanes["unit"]["run"]:
            result["asan_run"], result["asan_filter"] = dict(result["unit_run"]), dict(result["unit_filter"])
            lane("asan", True, f"the unit lane's tests under ASan and UBSan ({seen[0]} changed)")
        else:
            lane("asan", False, lanes["unit"]["why"])

    def queue_macos() -> None:
        """The merge queue's macos lane: only for what the macOS build compiles or links (macos_inputs)."""
        why = macos_inputs if macos_inputs is not None else "(the inputs were not read)"
        why = why or macos_path(files)
        if why:
            lane("macos", True, f"{why} changed: the merge queue builds and tests macOS for it")
        else:
            lane("macos", False, "nothing the macOS build compiles or links changed (C/C++, CMake, vendored libraries, "
                                 "shaders, MACOS_PATHS, ci.yml's macos job): the push to main runs the whole lane, "
                                 "the nightly too")
            result["queue_off"].append("macos")

    def apple_scope(names=APPLE_LANES) -> None:
        """A pull request's macos and ios lanes, the merge queue's ios: only when an Apple-only input
        changed (APPLE_INPUTS)."""
        apple = [f for f in files if cc.match(f, APPLE_INPUTS)]
        for name in names:
            if apple:
                lane(name, True, f"{apple[0]} changed (what only an Apple build reads)")
            elif event == "merge_group":
                lane(name, False, "no Apple-only input changed (APPLE_INPUTS): the macos lane compiles a C/C++ change with "
                                  "the same Apple compiler, and the nightly builds the Xcode project for iOS")
                result["queue_off"].append(name)
            else:
                lane(name, False, "no Apple-only input changed (APPLE_INPUTS): macOS runners are the scarce ones, "
                                  "and the merge queue builds it for every change before it reaches main")

    def path_lanes(prefix: str = "") -> None:
        """The lanes a path filter plans (PATH_LANES): linux-clang for the engine and the pinned toolchain,
        prebuilt-enginelib-linux for the archive path (R16); the merge queue's skip is planned (queue_off)."""
        if files is None:
            for name in PATH_LANES:
                lane(name, True, f"{prefix}no diff to filter: the lane runs (fail open)")
            return
        lib = enginelib_inputs if enginelib_inputs is not None else next((f for f in files if cc.match(f, ENGINELIB_PATHS)), "")
        found = {"linux-clang": next((f for f in files if cc.match(f, LINUX_CLANG_INPUTS)), ""), "prebuilt-enginelib-linux": lib}
        runs = {"linux-clang": "the players' configuration with the pinned Clang toolchain, warnings as errors",
                "prebuilt-enginelib-linux": "the Linux engine library archive, then a game linked against it (R16)"}
        skips = {"linux-clang": "no engine or Linux toolchain input changed (LINUX_CLANG_INPUTS)",
                 "prebuilt-enginelib-linux": "no input of the engine library archive changed (ENGINELIB_PATHS, the R6 "
                                             "list, the R7 fingerprint or the prebuilt path in engine/CMakeLists.txt)"}
        for name in PATH_LANES:
            if found[name]:
                lane(name, True, f"{prefix}{found[name]} changed: {runs[name]}")
            else:
                lane(name, False, f"{prefix}{skips[name]}")
                if event == "merge_group":
                    result["queue_off"].append(name)

    lane("changes", True, "plans the lanes")
    if event in ("full", "nightly"):
        everything(f"{'workflow_dispatch with full: true' if event == 'full' else 'the nightly'}: every lane, "
                   "unit and HTML UI unfiltered, the whole MCP CI suite"
                   f"{' and the CI_EXCLUDED files CI can run' if event == 'nightly' else ''}", event == "nightly")
        return result
    files = plan["files"] if plan else None
    source_only_cmake = set((plan or {}).get("source_only_cmake") or ())
    if plan:
        fallbacks.extend(plan.get("fallbacks", []))
    else:
        fallbacks.append(f"no plan ({plan_error}): every lane")
    building = [f for f in files if not cc.ci_reads_nothing(f) and not website_path(f)
                and f not in LINT_ONLY_WORKFLOWS] if files is not None else ["(no plan)"]
    if not building:
        site = [f for f in files if website_path(f)]
        lint_wf = [f for f in files if f in LINT_ONLY_WORKFLOWS]
        why = ("no file changed" if not files else
               f"only the website changed ({site[0]}): the website lane checks it, no other lane reads it" if site else
               f"only non-CI workflow(s) changed ({lint_wf[0]}): lint checks them with actionlint" if lint_wf else
               f"every changed path ({len(files)}) is one nothing reads (CI_NOTHING_READS): no lane runs")
        for name in LANES[1:]:
            lane(name, False, why)
        if lint_wf and event != "push":
            lane("lint", True, f"{lint_wf[0]} changed: actionlint checks the workflow")
        if (site or lint_wf) and event == "merge_group":
            # (a planned skip, which Check accepts while the website or lint lane runs)
            result["queue_off"] += [n for n in LANES[1:] if not lanes[n]["run"]]
        return result
    first = building[0]

    def match_lane_inputs(patterns, def_key: str) -> str:
        if defs.get(def_key):
            return defs[def_key]
        if files is None:
            return "(no diff)"
        for f in files:
            if f == "CMakeLists.txt" and f in source_only_cmake and def_key in ("web", "android"):
                continue
            if cc.match(f, patterns):
                return f
        return ""

    if event == "push":
        apple = macos_inputs if macos_inputs is not None else "(the inputs were not read)"
        apple = apple or macos_path(files) if files is not None else "(no diff)"
        result["macos_full"] = not apple
        if "linux" in ns_oses:
            for name in ("linux", "web", "android", "asan", "smoke", *PATH_LANES):
                lane(name, False, "push to main: Namespace cache volumes are already committed by merge_group/advisory")
            cxx_changed = files is None or any(
                f.startswith(("engine/", "editor/", "libs/")) or f in ("CMakeLists.txt", "CMakePresets.json")
                for f in files
            )
            for name in ("unit", "htmlui"):
                if cxx_changed:
                    lane(name, True, "push to main: build only (publishes Ninja deps dumps to ci-plan-inputs)")
                else:
                    lane(name, False, "push to main: no C++/CMake file changed, Ninja deps dumps are unchanged")
            result["unit_run"] = {"core": cxx_changed, "editor": cxx_changed}
            result["asan_run"] = {"core": False, "editor": False}
        else:
            for name in ("linux", "macos"):
                lane(name, True, f"push to main: the build keeps the caches warm ({first} changed)")
            for name, patterns in (("web", WEB_LANE_INPUTS), ("android", ANDROID_LANE_INPUTS)):
                hit = match_lane_inputs(patterns, name)
                lane(name, bool(hit), f"push to main: the build keeps the caches warm ({hit} changed)" if hit else
                     f"push to main: no {name} input changed")
            for name in ("unit", "htmlui"):
                lane(name, True, "push to main: build only (the caches and the deps dumps); its tests ran in the merge queue")
            lane("asan", True, "push to main: build only (each binary's ccache entry); its tests ran in the merge queue")
            smoke = [f for f in files if cc.match(f, SMOKE_PATHS)] if files is not None else ["(no diff)"]
            lane("smoke", bool(smoke), f"push to main: the games' builds keep the smoke cache warm ({smoke[0]} changed)"
                 if smoke else "push to main: no path a game's export reads changed")
            path_lanes("push to main: ")
            result["unit_run"] = {"core": True, "editor": True}
            result["asan_run"] = {"core": True, "editor": True}
        if "windows" in ns_oses:
            lane("windows", False, "push to main: Namespace windows cache volumes are already committed by merge_group")
        else:
            win_hit = match_lane_inputs(WINDOWS_LANE_INPUTS, "windows")
            lane("windows", bool(win_hit), f"push to main: the build keeps the caches warm ({win_hit} changed)" if win_hit else
                 "push to main: no Windows input changed")
        if "macos" in ns_oses:
            if result["macos_full"]:
                lane("macos", True, "push to main: merge_group left macos out (non-C++ change), so push runs its tests")
            else:
                lane("macos", False, "push to main: Namespace macos cache volume was already committed by merge_group")
        for name in ("lint", "mcp"):
            lane(name, False, "push to main: its tests ran in the merge queue")
        lane("ios", False, "push to main: keeps no cache entry, so a build would warm nothing; the merge queue ran it")
        return result
    github = [f for f in files if f.startswith(".github/") and f not in LINT_ONLY_WORKFLOWS] if files is not None else []
    if files is None:
        everything("no plan: every lane (fail open)")
        return result
    pr_like = event in ("pull_request", "workflow_dispatch")
    if github:
        fallbacks.append(f"{github[0]} changed: every lane, the whole MCP CI suite")
        everything(f"{github[0]} changed (CI itself): every lane")
        if pr_like and not full_selection:
            asan_scope()
            apple_scope()
        elif event == "merge_group" and not full_selection:
            apple_scope(("ios",))
            queue_macos()
        return result
    if full_selection:
        fallbacks.append(f"the repository variable {FULL_SELECTION_VARIABLE} is true: every lane, every test (the selection's rollback)")
        everything(f"{FULL_SELECTION_VARIABLE} is true: every lane, unfiltered")
        return result
    lane("lint", True, f"{first} changed (anything outside CI_NOTHING_READS lints)")
    queue = event == "merge_group"
    for name, patterns, label in (
        ("web", WEB_LANE_INPUTS, "WEB_LANE_INPUTS"),
        ("android", ANDROID_LANE_INPUTS, "ANDROID_LANE_INPUTS"),
        ("windows", WINDOWS_LANE_INPUTS, "WINDOWS_LANE_INPUTS"),
    ):
        hit = match_lane_inputs(patterns, name)
        if hit:
            lane(name, True, f"{hit} changed")
        else:
            lane(name, False, f"no {name} input changed ({label})")
            if queue:
                result["queue_off"].append(name)
    if pr_like:
        apple_scope()
    elif queue:
        apple_scope(("ios",))
        queue_macos()
    path_lanes()
    # unit and ASan: the gtest suites that see the change (the merge queue: all, unless it selects)
    unit = plan.get("unit", {})
    # (the merge queue's selected lanes say so, and an empty one is a planned skip: queue_off)
    where = "the merge queue: " if queue else ""
    if queue and not select:
        result["unit_run"] = {"core": True, "editor": True}
        lane("unit", True, "the merge queue: every unit test")
    else:
        why = []
        for name in ("core", "editor"):
            run, flt = suite_choice(unit if unit == "all" else unit.get(name, []))
            if len(flt) > FILTER_LIMIT:
                fallbacks.append(f"the {name} filter is {len(flt)} characters: every {name} unit test")
                flt = ""
            result["unit_run"][name] = run
            result["unit_filter"][name] = flt
            if run:
                why.append(f"{name}: {'all' if not flt else str(len(unit[name])) + ' suite(s)'}")
        run = any(result["unit_run"].values())
        lane("unit", run, f"{where}the change's unit tests (" + "; ".join(why) + ")" if run else
             f"{where}no unit test sees the change (tools/check-changed selects none)")
        if queue and not run:
            result["queue_off"].append("unit")
    if queue:
        result["asan_run"] = {"core": True, "editor": True}
        lane("asan", True, "the merge queue: every unit test under ASan and UBSan")
    else:
        asan_scope()
    # HTML UI
    everything_trigger = [f for f in files if cc.match(f, cc.ALL_TRIGGERS) and f not in source_only_cmake]
    if (queue and not select) or everything_trigger:
        lane("htmlui", True, "the merge queue: every HTML UI test" if queue and not select else
             f"{where}{everything_trigger[0]} changed: every HTML UI test")
    else:
        run, flt = suite_choice(unit if unit == "all" else unit.get("htmlui", []))
        if len(flt) > FILTER_LIMIT:
            fallbacks.append(f"the HTML UI filter is {len(flt)} characters: every HTML UI test")
            flt = ""
        result["htmlui_filter"] = flt
        lane("htmlui", run, (f"{where}the change's HTML UI tests" + (" (all)" if not flt else "")) if run else
             f"{where}no HTML UI test sees the change (tools/check-changed selects none)")
        if queue and not run:
            result["queue_off"].append("htmlui")
    # smoke
    smoke = [f for f in files if cc.match(f, SMOKE_PATHS)]
    lane("smoke", queue or bool(smoke), "the merge queue: every game export" if queue else
         f"{smoke[0]} changed (what a game's export reads)" if smoke else "nothing a game's export reads changed")
    # MCP: the plan's files that are in the CI suite
    mcp = plan.get("mcp", [])
    ci_set = set(ci)
    if mcp in ("all", "ci"):
        if mcp == "all":
            fallbacks.append("the plan is the whole MCP suite: in CI, the whole CI suite")
        mcp_whole()
        if mcp == "ci":   # (what the CI suite leaves out of what the plan named)
            named = {s["file"] for s in plan.get("mcp_selected", [])}
            result["mcp"]["not_in_ci"] = [n for n in result["mcp"]["not_in_ci"] if n["file"].rsplit("/", 1)[-1] in named]
        lane("mcp", True, "the whole MCP CI suite" + (" (the plan widened: see fallbacks)" if mcp == "ci" else ""))
    else:
        chosen = [s["file"] for s in mcp if s["file"] in ci_set]
        result["mcp"] = {"mode": "planned" if chosen else "none", "files": [tests_dir_path(f) for f in sorted(chosen)],
                         "not_in_ci": [{"file": tests_dir_path(s["file"]),
                                        "reason": left_out.get(s["file"], "not a test file of this tree")}
                                       for s in mcp if s["file"] not in ci_set]}
        lane("mcp", bool(chosen), f"{where}{len(chosen)} planned MCP file(s) of the CI suite" if chosen else
             f"{where}the planned MCP files are not in the CI suite (not_in_ci)" if mcp else
             f"{where}no MCP test sees the change (tools/check-changed selects none)")
    # linux: runs when the editor/engine builds, or when mcp/smoke/prebuilt-enginelib-linux needs editor-install,
    # or when a Linux lane input changed; pure Python/tooling/doc PRs that need none skip linux.
    linux_hit = match_lane_inputs(LINUX_LANE_INPUTS, "linux")
    linux_needed = (
        bool(linux_hit)
        or "linux" in (plan.get("builds") or ())
        or lanes["mcp"]["run"]
        or lanes["smoke"]["run"]
        or lanes["prebuilt-enginelib-linux"]["run"]
    )
    if linux_needed:
        why_linux = (
            f"{linux_hit} changed" if linux_hit else
            "needed for editor-install (mcp/smoke/prebuilt-enginelib-linux)"
        )
        lane("linux", True, why_linux)
    else:
        lane("linux", False, "no Linux build input changed and no downstream lane (mcp/smoke/prebuilt-enginelib-linux) runs")
        if queue:
            result["queue_off"].append("linux")
    return result


# ---------------------------------------------------------------------------------------- selection

SELECTION_LISTED = 40   # reasons listed per test lane in the job summary (all are in lanes.json)


def _widening(fallbacks: list[str], words: tuple[str, ...], default: str) -> str:
    hits = [f for f in fallbacks if any(w in f for w in words)]
    return "; ".join(hits) or default


def selection(event: str, plan: dict | None, result: dict, ci: list[str]) -> dict:
    """What each test lane runs and why: per unit binary and for MCP, its mode (all, suites or files,
    none) and the reason of each selected suite or file by kind (check_changed.REASON_KINDS); a whole
    suite is `full` (the event runs everything) or a `fallback` (a widening, said why)."""
    # (a merge queue that selects, AFFECTED_LANES, widens as a pull request does)
    pr_style = event == "pull_request" or (event == "merge_group" and bool(result.get("selected")))
    full = event in ("merge_group", "advisory", "full", "nightly", "push") and not pr_style
    fallbacks = result["fallbacks"]
    lanes = result["lanes"]
    reasons = (plan or {}).get("unit_reasons", {})
    unit = {}
    for binary in ("core", "editor", "htmlui"):
        if binary == "htmlui":
            run, flt, lane_why = lanes["htmlui"]["run"], result["htmlui_filter"], lanes["htmlui"]["why"]
            queue_full = event in ("full", "nightly", "merge_group", "advisory") or "every HTML UI test" in lane_why
        else:
            run, flt, lane_why = result["unit_run"][binary], result["unit_filter"][binary], lanes["unit"]["why"]
            queue_full = full
        if not run:
            unit[binary] = {"mode": "none", "kind": "", "why": lane_why if not lanes["unit"]["run"] or binary == "htmlui"
                            else "no unit test sees the change", "suites": []}
        elif not flt:
            unit[binary] = {"mode": "all", "kind": "full" if queue_full and not pr_style else "fallback",
                            "why": lane_why if full else _widening(fallbacks, ("unit test", "HTML UI test", f"{binary} filter",
                                                                               ".github/", "no plan"), lane_why),
                            "suites": []}
        else:
            names = (plan or {}).get("unit", {}).get(binary, []) if isinstance((plan or {}).get("unit"), dict) else []
            known = reasons.get(binary, {})
            unit[binary] = {"mode": "suites", "kind": "", "why": lane_why, "suites": [
                {"suite": n, "kind": known.get(n, ["dependency", ""])[0], "why": known.get(n, ["", "sees the change"])[1]}
                for n in names]}
    if result.get("unit_ctest"):
        unit["core"]["ctest"] = result["unit_ctest"]
    mcp = result["mcp"]
    picked = {f.rsplit("/", 1)[-1] for f in mcp["files"]}
    if mcp["mode"] in ("ci", "nightly"):
        files_sel = {"mode": mcp["mode"], "kind": "full" if event in ("full", "nightly") else "fallback",
                     "why": lanes["mcp"]["why"] if event in ("full", "nightly") else
                     _widening(fallbacks, ("MCP", "CI suite", "map", ".github/", "no plan"), lanes["mcp"]["why"]),
                     "files": []}
    else:
        listed = plan.get("mcp_selected") or (plan.get("mcp") if isinstance(plan.get("mcp"), list) else []) if plan else []
        files_sel = {"mode": mcp["mode"], "kind": "", "why": lanes["mcp"]["why"], "files": [
            {"file": e["file"], "kind": e.get("kind", "dependency"), "why": e.get("reason", "")}
            for e in listed if e["file"] in picked]}
    files_sel["of"] = len(ci)
    return {"unit": unit, "mcp": files_sel}


def _kinds(entries: list[dict]) -> str:
    counts: dict[str, int] = {}
    for e in entries:
        counts[e["kind"]] = counts.get(e["kind"], 0) + 1
    return ", ".join(f"{n} {k}" for k, n in sorted(counts.items(), key=lambda kv: (-kv[1], kv[0])))


def selection_markdown(sel: dict, fallbacks: list[str], manifest: dict) -> str:
    """The job summary's account of the selection: a row per test lane, then each reason."""
    lines = ["### Test selection", "", "| Lane | Selected | Why |", "|---|---|---|"]
    titles = {"core": "unit (core)", "editor": "unit (editor)", "htmlui": "HTML UI"}
    for binary, entry in sel["unit"].items():
        if entry["mode"] == "suites":
            picked, why = f"{len(entry['suites'])} suites", _kinds(entry["suites"])
        else:
            picked, why = entry["mode"], (f"{entry['kind']}: {entry['why']}" if entry["kind"] else entry["why"])
        if entry.get("ctest"):
            picked += f", ctest -L {entry['ctest']}"
        lines.append(f"| {titles[binary]} | {picked} | {why.replace('|', '/')} |")
    m = sel["mcp"]
    if m["mode"] in ("ci", "nightly"):
        picked, why = f"all {m['of']} files", f"{m['kind']}: {m['why']}"
    elif m["mode"] == "planned":
        picked, why = f"{len(m['files'])} of {m['of']} files", _kinds(m["files"])
    else:
        picked, why = "none", m["why"]
    if m.get("tests"):
        picked += f" ({m['tests']} tests)"
    lines.append(f"| MCP | {picked} | {why.replace('|', '/')} |")
    entries = [f"- `{e['file']}` ({e['kind']}): {e['why']}" for e in m["files"]]
    for binary, entry in sel["unit"].items():
        entries += [f"- `{e['suite']}` ({titles[binary]}, {e['kind']}): {e['why']}" for e in entry["suites"]]
    if entries:
        lines += ["", f"<details><summary>Why each was selected ({len(entries)})</summary>", ""]
        lines += entries[:SELECTION_LISTED]
        if len(entries) > SELECTION_LISTED:
            lines.append(f"- ... and {len(entries) - SELECTION_LISTED} more (the `plan` artifact's lanes.json lists all)")
        lines += ["", "</details>"]
    if fallbacks:
        lines += ["", "Widened: " + "; ".join(fallbacks)]
    inputs = []
    for name, label in (("coverage-map", "coverage map"), ("deps/core-tests", "core deps dump"),
                        ("deps/editor-tests", "editor deps dump"), ("deps/htmlui-tests", "HTML UI deps dump")):
        made = manifest.get(name)
        if made:
            inputs.append(f"{label} of {str(made.get('commit', '?'))[:12]} (run {made.get('run', '?')}, "
                          f"published {(time.time() - float(made.get('created', 0))) / 86400:.1f} days ago)")
    if manifest:
        lines += ["", "Plan inputs (ci-plan-inputs): " + ("; ".join(inputs) or "none")]
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------------------- shadow

# the events that run more than a pull request would: their lanes.json carries a PR's selection of
# their diff (tools/ci/shadow.py judges their failures against it)
SHADOW_EVENTS = ("merge_group", "advisory", "push", "full", "nightly")


def shadow_selection(plan: dict, ci: list[str], left_out: dict[str, str], nightly_out: dict[str, str],
                     asan_definition: str = "") -> dict:
    """What a pull request with plan's diff would run: per unit binary "all" or its suites, the same
    under ASan, and the MCP files ("all": the whole CI suite). Without the rollback switch: it measures
    the shortcut."""
    r = decide("pull_request", plan, "", ci, left_out, nightly_out, asan_definition=asan_definition)
    named = plan.get("unit") if isinstance(plan.get("unit"), dict) else {}

    def chosen(run: bool, flt: str, binary: str):
        return [] if not run else "all" if not flt else sorted(named.get(binary, []))

    unit = {}
    for binary in ("core", "editor", "htmlui"):
        run = r["lanes"]["htmlui"]["run"] if binary == "htmlui" else r["unit_run"][binary]
        unit[binary] = chosen(run, r["htmlui_filter"] if binary == "htmlui" else r["unit_filter"][binary], binary)
    asan = {b: chosen(r["lanes"]["asan"]["run"] and r["asan_run"][b], r["asan_filter"][b], b) for b in ("core", "editor")}
    mode = r["mcp"]["mode"]
    mcp = "all" if mode in ("ci", "nightly") else sorted(f.rsplit("/", 1)[-1] for f in r["mcp"]["files"])
    return {"base": plan.get("base", ""), "files": plan.get("files") or [], "fallbacks": r["fallbacks"], "unit": unit,
            "asan": asan, "mcp": mcp}


def plan_shadow(event: str, plan: dict | None, error: str, shadow_base: str | None, compute) -> tuple[dict | None, str]:
    """The PR-style plan a fuller run is judged against: its own diff's (the queue, the advisory run, a
    push), or for a run with no diff of its own (full, nightly) the diff since shadow_base
    (compute(base) plans it)."""
    if event not in SHADOW_EVENTS:
        return None, "a pull request runs its own selection: nothing to shadow"
    if event in ("full", "nightly"):
        if not shadow_base:
            return None, "no --shadow-base: no diff to plan a pull request's selection of"
        plan, error = compute(shadow_base)
    return (plan, "") if plan else (None, f"no PR-style plan ({error})")


def job_blocks(text: str, job: str = ASAN_JOB, env: bool = True) -> list[tuple[int, int]]:
    """The 1-based line ranges of ci.yml that define a lane: its job and, with env, the workflow's env (the
    builds' settings), without the comments and blank lines that close a block (the next one's). Empty
    when the job is not found."""
    lines = text.splitlines()
    blocks = []
    for start_re, end_re in ((rf"^  {job}:\s*(#.*)?$", r"^(  [A-Za-z0-9_-]+:\s*(#.*)?|\S.*)$"),
                             *([(r"^env:\s*(#.*)?$", r"^\S.*$")] if env else [])):
        start = next((i for i, line in enumerate(lines) if re.match(start_re, line)), None)
        if start is None:
            if "env" not in start_re:
                return []
            continue
        end = next((i for i in range(start + 1, len(lines)) if re.match(end_re, lines[i])), len(lines))
        while end > start + 1 and (not lines[end - 1].strip() or lines[end - 1].lstrip().startswith("#")):
            end -= 1
        blocks.append((start + 1, end))
    return blocks


def definition_change(root: Path, base: str, files: list[str], job: str = ASAN_JOB, env: bool = True) -> str:
    """Where the diff since base changes a lane's definition in ci.yml (job_blocks), or "" when it
    does not. A workflow it cannot read counts as changed (fail open)."""
    if WORKFLOW not in files:
        return ""
    changed = f"{WORKFLOW} (the {job} job or the workflow's env)" if env else f"{WORKFLOW} (the {job} job)"
    old = git(root, "show", f"{base}:{WORKFLOW}")
    diff = git(root, "diff", "-U0", "--no-renames", base, "HEAD", "--", WORKFLOW)
    try:
        new = (root / WORKFLOW).read_text()
    except OSError:
        return changed if diff.returncode == 0 else f"{WORKFLOW} (unreadable)"
    if diff.returncode != 0:
        return f"{WORKFLOW} (no diff: {diff.stderr.strip()[-120:]})"
    old_blocks = job_blocks(old.stdout, job, env) if old.returncode == 0 else []
    new_blocks = job_blocks(new, job, env)
    if not new_blocks or (old.returncode == 0 and not old_blocks):
        return f"{WORKFLOW} (no {job} job found)"

    def touches(first: int, count: int, blocks) -> bool:
        return count > 0 and any(first <= end and first + count - 1 >= start for start, end in blocks)

    for o_first, o_count, n_first, n_count in cc.parse_hunks(diff.stdout).get(WORKFLOW, []):
        if touches(o_first, o_count, old_blocks) or touches(n_first, n_count, new_blocks):
            return changed
    return ""


def macos_path(files: list[str]) -> str:
    """The first path of files the macOS build reads, said, or "": an Apple-only one (MACOS_PATHS) first,
    else one it compiles or links (MACOS_BUILD)."""
    apple = next((f for f in files if cc.match(f, MACOS_PATHS)), "")
    if apple:
        return f"{apple} (what an Apple build alone reads)"
    built = next((f for f in files if cc.match(f, MACOS_BUILD)), "")
    return f"{built} (the macOS build compiles or links it)" if built else ""


def macos_inputs(root: Path, base: str, files: list[str]) -> str:
    """The first input of the macOS lane in the diff since base, said, or "": a path its build reads
    (macos_path), or ci.yml's macos job or env (definition_change)."""
    return macos_path(files) or definition_change(root, base, files, MACOS_JOB)


def website_inputs(root: Path, base: str, files: list[str]) -> str:
    """The first input of the website lane in the diff since base, said, or "": a path of the site
    (WEBSITE_PATHS), its job in ci.yml (definition_change, without the workflow's env), or a changed line of
    PLANNER naming the website (its rule). A diff it cannot read counts as one (fail open)."""
    site = next((f for f in files if cc.match(f, WEBSITE_PATHS)), "")
    if site:
        return site
    job = definition_change(root, base, files, WEBSITE_JOB, env=False)
    if job or PLANNER not in files:
        return job
    diff = git(root, "diff", "-U0", "--no-renames", base, "HEAD", "--", PLANNER)
    if diff.returncode != 0:
        return f"{PLANNER} (no diff: {diff.stderr.strip()[-120:]})"
    changed = [line for line in diff.stdout.splitlines() if line[:1] in "+-" and not line.startswith(("+++", "---"))]
    return f"{PLANNER} (the website lane's rule)" if any(re.search("website", line, re.I) for line in changed) else ""


def cmake_statements(text: str) -> list[str]:
    """Each line of a CMake file as the whole command it belongs to (a set() of many lines, one entry a line),
    after the conditions and names of the blocks around it (cmake_scopes)."""
    lines = text.splitlines()
    scopes = cmake_scopes(text)
    out: list[str] = []
    start, depth = 0, 0
    for i, line in enumerate(lines):
        if depth == 0:
            start = i
        depth = max(0, depth + line.split("#", 1)[0].count("(") - line.split("#", 1)[0].count(")"))
        if depth == 0:
            out += [" ".join([scopes[start], *lines[start + 1:i + 1]])] * (i + 1 - start)
    out += [" ".join([scopes[start], *lines[start + 1:]])] * (len(lines) - len(out))
    return out


def enginelib_inputs(root: Path, base: str, files: list[str]) -> str:
    """The first input of the prebuilt-enginelib-linux lane in the diff since base, said, or "": a path
    (ENGINELIB_PATHS), or a changed line of engine/CMakeLists.txt whose command, or a block around it, names
    the archive's settings (ENGINELIB_CMAKE: the R6 list, the R7 fingerprint, JASPERENGINE_PREBUILT_ENGINE).
    A diff it cannot read counts as one (fail open)."""
    for f in files:
        if cc.match(f, ENGINELIB_PATHS):
            return f
    cmake = [f for f in files if f in ENGINELIB_CMAKE_FILES]
    if not cmake:
        return ""
    diff = git(root, "diff", "-U0", "--no-renames", base, "HEAD", "--", *cmake)
    if diff.returncode != 0:
        return f"{cmake[0]} (no diff: {diff.stderr.strip()[-120:]})"
    for f, hunks in cc.parse_hunks(diff.stdout).items():
        old = cmake_statements(git(root, "show", f"{base}:{f}").stdout)
        try:
            new = cmake_statements((root / f).read_text(errors="replace"))
        except OSError:
            new = []
        changed = [*(old[i - 1] for o, oc, _n, _nc in hunks for i in range(o, o + oc) if 0 < i <= len(old)),
                   *(new[i - 1] for _o, _oc, n, nc in hunks for i in range(n, n + nc) if 0 < i <= len(new))]
        m = next((ENGINELIB_CMAKE.search(line) for line in changed if ENGINELIB_CMAKE.search(line)), None)
        if m:
            return f"{f} (a change in a command that names {m.group(0)})"
    return ""


def newer_push(root: Path, head: str, newest: str | None) -> tuple[str, str] | None:
    """main's newer head and the first path after head that builds, when there is one: that push's run
    then builds and saves the caches. None while main is at head, when the newer commits touch only
    paths nothing reads (that run plans nothing, so head's must build), or newest is unknown here."""
    newest_sha = resolve(root, newest) if newest else None
    head_sha = resolve(root, head)
    if not newest_sha or not head_sha or newest_sha == head_sha:
        return None
    r = git(root, "diff", "--name-only", head_sha, newest_sha)
    if r.returncode != 0:
        return None
    building = [f for f in r.stdout.splitlines() if f and not cc.ci_reads_nothing(f) and not website_path(f)]
    return (newest_sha, building[0]) if building else None


def previous_run(runs, run_id: int | None, title: str = "") -> tuple[str, int] | None:
    """The head and id of the newest run in runs (`gh run list --json databaseId,headSha,status,
    conclusion,createdAt,displayTitle`) other than run_id, named starting with title, that ran to its
    end: a cancelled one was dropped while it waited (or stopped), so it planned or tested nothing."""
    if not isinstance(runs, list):
        return None
    done = [r for r in runs if isinstance(r, dict) and r.get("databaseId") != run_id and r.get("status") == "completed"
            and r.get("conclusion") != "cancelled" and str(r.get("displayTitle", "")).startswith(title)
            and isinstance(r.get("headSha"), str)
            and re.fullmatch(r"[0-9a-f]{40}", r["headSha"]) and isinstance(r.get("databaseId"), int)]
    done.sort(key=lambda r: str(r.get("createdAt", "")), reverse=True)
    return (done[0]["headSha"], done[0]["databaseId"]) if done else None


def load_runs(path: Path):
    try:
        return json.loads(path.read_text())
    except (OSError, ValueError):
        return None


def advisory_recent(runs, now: float, min_interval: float = ADVISORY_MIN_INTERVAL) -> str:
    """Reason to throttle a new advisory dispatch from push (active run or one started within
    min_interval seconds), or "" when a new advisory run should be dispatched."""
    if not isinstance(runs, list):
        return ""
    for r in runs:
        if not isinstance(r, dict):
            continue
        title = str(r.get("displayTitle", ""))
        if not title.startswith(ADVISORY_TITLE):
            continue
        status = str(r.get("status", ""))
        conclusion = str(r.get("conclusion", ""))
        if status in ("queued", "in_progress", "waiting", "pending", "requested"):
            return f"advisory run {r.get('databaseId', '?')} is already {status}"
        if conclusion == "cancelled":
            continue
        created = str(r.get("createdAt", ""))
        if created:
            try:
                ts = datetime.datetime.fromisoformat(created.replace("Z", "+00:00")).timestamp()
                age = now - ts
                if 0 <= age < min_interval:
                    return (f"advisory run {r.get('databaseId', '?')} started {int(age // 60)} min ago "
                            f"(throttle {int(min_interval // 60)} min; 4h cron catches up)")
            except ValueError:
                pass
    return ""


# ---------------------------------------------------------------------------------------- the windows legs

# the windows lane's legs that a pull request, a dispatch, the merge queue and the advisory run build only
# for their own inputs. Each compiles the engine and its core tests as engine-glcore does, for one more
# backend, and runs no test (the runner has no GPU), in 56-97 min (merge-queue runs 45115998605 to
# 45216542055; windows-compile waits for every leg): all it can catch is code that compiles for its backend
# alone. Generic engine code rarely breaks one backend alone, and engine-glcore compiles it with the same
# MSVC; the nightly (nightly.yml windows-engine) builds both legs every night, whatever changed. A push and
# a full run keep every leg (on a push engine-vulkan saves the Vulkan SDK's cache)
WINDOWS_BACKEND_LEGS = ("engine-d3d11", "engine-vulkan")
WINDOWS_SCOPED = ("pull_request", "workflow_dispatch", "merge_group", "advisory")
# what every backend leg reads that compiles or translates differently per backend: the sokol renderer and
# its vendored library, the shaders, their stubs, compilers and translators (glslang, SPIRV-Cross), the
# shader data, variants and pools, the Windows platform code, the engine's presets and CMake modules (the
# toolchain), and the lanes' own scripts and report action (their job in ci.yml: definition_change)
WINDOWS_BACKEND_INPUTS = ("engine/renders/*", "engine/libs/sokol/*", "engine/libs/shadercompiler/*", "engine/shaderlib/*",
                          "engine/shaders/*", "engine/core/shader/*", "engine/core/pool/ShaderPool*",
                          "engine/core/render/ShaderRender*", "engine/platform/win/*", "engine/CMakePresets.json",
                          "engine/cmake/*", "tools/ci/windows.sh", "tools/ci/platform-common.sh", ".github/actions/report/*")
WINDOWS_LEG_INPUTS = {"engine-d3d11": (), "engine-vulkan": ("engine/platform/common/VulkanContext*",)}
# and a changed C/C++ file the legs compile (the engine; the procedural material sources the core tests
# build, engine/tests/core/CMakeLists.txt) whose text has code of one backend: a sokol backend guard (its
# other branch is another backend's), or the leg's own API. Read at plan time, so a new backend-specific
# file needs no entry here. The other platforms' code is no Windows leg's (engine/platform/win and
# VulkanContext are inputs above)
BACKEND_GUARD = r"\bSOKOL_(?:GLCORE|GLES3|D3D11|METAL|VULKAN|WGPU|DUMMY_BACKEND)\b"
WINDOWS_LEG_MARKERS = {"engine-d3d11": re.compile(rf"{BACKEND_GUARD}|(?i:d3d1[01]|dxgi)"),
                       "engine-vulkan": re.compile(rf"{BACKEND_GUARD}|(?i:vulkan|spir-?v)|\bVK_|\b[Vv]k[A-Z]")}
MARKED_PATHS = ("engine/*", "editor/procmat/*")
UNMARKED_PATHS = ("engine/platform/*", "engine/workspaces/*")
MARKED_TYPES = tuple(e for e in cc.CXX if e not in (".mm", ".m"))
# a CMake file of those (engine/CMakeLists.txt's source lists change with most features): only a changed
# line that names the backend or Windows, or that an if(), function() or macro() naming one encloses; its
# other lines are every backend's, which engine-glcore configures
CMAKE_TYPES = (".cmake", "CMakeLists.txt")
CMAKE_WINDOWS = re.compile(r"(?i:\bWIN32\b|\bMSVC\b|GRAPHIC_BACKEND|windows)")
CMAKE_BLOCK = re.compile(r"^\s*(if|elseif|else|endif|function|endfunction|macro|endmacro)\s*\((.*)", re.I)
WINDOWS_JOB = "windows"


def cmake_scopes(text: str) -> list[str]:
    """Each line of a CMake file after the conditions and names of the blocks around it."""
    stack: list[str] = []
    out = []
    for line in text.splitlines():
        m = CMAKE_BLOCK.match(line)
        word = m.group(1).lower() if m else ""
        if word in ("if", "function", "macro"):
            stack.append(m.group(2))
        elif word in ("elseif", "else") and stack:
            stack[-1] += " " + m.group(2)
        out.append(" ".join([*stack, line]))
        if word.startswith("end") and stack:
            stack.pop()
    return out


def cmake_changes(root: Path, base: str | None, files: list[str]) -> dict[str, list[str]] | None:
    """The changed lines of each CMake file since base, each after its blocks' conditions (cmake_scopes;
    both sides of the diff), or None when there is no diff to read."""
    if not files:
        return {}
    if not base:
        return None
    diff = git(root, "diff", "-U0", "--no-renames", base, "HEAD", "--", *files)
    if diff.returncode != 0:
        return None
    changed = {}
    for f, hunks in cc.parse_hunks(diff.stdout).items():
        old = git(root, "show", f"{base}:{f}").stdout
        try:
            new = (root / f).read_text(errors="replace")
        except OSError:
            new = ""
        old_lines, new_lines = cmake_scopes(old), cmake_scopes(new)
        changed[f] = [*(old_lines[i - 1] for o, oc, _n, _nc in hunks for i in range(o, o + oc) if 0 < i <= len(old_lines)),
                      *(new_lines[i - 1] for _o, _oc, n, nc in hunks for i in range(n, n + nc) if 0 < i <= len(new_lines))]
    return changed


def windows_inputs(root: Path, files: list[str], definition: str = "", base: str | None = None) -> dict[str, str]:
    """Each backend leg's first changed input (WINDOWS_BACKEND_INPUTS, WINDOWS_LEG_INPUTS, a file
    WINDOWS_LEG_MARKERS marks, a CMake line CMAKE_WINDOWS or the markers mark) and why, or "" for none;
    definition: the windows job's or the workflow's env changed (definition_change), which every leg reads.
    The CMake lines are the diff since base (none: every line of the file, fail open)."""
    texts: dict[str, str] = {}

    def text(f: str) -> str:
        if f not in texts:
            try:
                texts[f] = (root / f).read_text(errors="replace")
            except OSError:   # (deleted: nothing of it is compiled any more)
                texts[f] = ""
        return texts[f]

    ours = [f for f in files if cc.match(f, MARKED_PATHS) and not cc.match(f, UNMARKED_PATHS)]
    marked = [f for f in ours if f.endswith(MARKED_TYPES)]
    cmake = [f for f in ours if f.endswith(CMAKE_TYPES) and not cc.match(f, WINDOWS_BACKEND_INPUTS)]
    lines = cmake_changes(root, base, cmake)
    if lines is None:
        lines = {f: [text(f)] for f in cmake}
    found = {}
    for leg in WINDOWS_BACKEND_LEGS:
        path = next((f for f in files if cc.match(f, (*WINDOWS_BACKEND_INPUTS, *WINDOWS_LEG_INPUTS[leg]))), None)
        names = next((f for f in marked if WINDOWS_LEG_MARKERS[leg].search(text(f))), None)
        names = names or next((f for f in cmake if any(CMAKE_WINDOWS.search(line) or WINDOWS_LEG_MARKERS[leg].search(line)
                                                     for line in lines.get(f, []))), None)
        found[leg] = (f"{definition} changed" if definition else f"{path} changed" if path else
                      f"{names} changed (in code of the backend or of Windows)" if names else "")
    return found


def windows_legs(event: str, plan: dict | None, result: dict, inputs: dict[str, str], full_selection: bool = False,
                 forced=(), definition: str = "") -> list[str]:
    """The windows lane's matrix (WINDOWS_PARTS): without the backend legs whose inputs did not change
    (inputs: windows_inputs) and without engine-glcore when no engine/procmat input changed on a
    WINDOWS_SCOPED event, unless there is no plan (fail open), the rollback switch is on or a dispatch
    forces the leg onto a runner (forced: its jobs); each skipped leg's reason joins the lane's why.
    Empty when the lane does not run."""
    lane = result["lanes"]["windows"]
    if not lane["run"]:
        return []
    if event not in WINDOWS_SCOPED or plan is None or full_selection:
        return list(WINDOWS_PARTS)
    files = plan.get("files") or []
    source_only = set(plan.get("source_only_cmake") or ())
    github_change = any(f.startswith(".github/") and f not in LINT_ONLY_WORKFLOWS for f in files)
    glcore_hit = bool(definition) or github_change or any(
        cc.match(f, WINDOWS_GLCORE_INPUTS) and not (f == "CMakeLists.txt" and f in source_only)
        for f in files
    )
    off = [leg for leg in WINDOWS_BACKEND_LEGS if not inputs.get(leg) and f"windows-{leg}" not in forced]
    if not glcore_hit and "windows-engine-glcore" not in forced:
        off.insert(0, "engine-glcore")
    notes = [f"{leg}: {inputs[leg]}" for leg in WINDOWS_BACKEND_LEGS if inputs.get(leg)]
    if off:
        notes.append(f"not {' or '.join(off)}: no input of theirs changed, the nightly builds them")
    if notes:
        lane["why"] += "; " + "; ".join(notes)
    return [p for p in WINDOWS_PARTS if p not in off]


# ---------------------------------------------------------------------------------------- runners

# where a job runs (ci.yml's runs-on reads lanes.json runs_on by job: a lane's name, or <lane>-<entry> for a
# matrix job: unit-editor-1, asan-core, mcp-3, windows-engine-d3d11): GitHub's hosted runner of its OS,
# unless Namespace's (NAMESPACE_VARIABLE, below) or an overflow runner takes it (docs/testing.md "Overflow runners")
HOSTED = {"linux": "ubuntu-latest", "windows": "windows-latest", "macos": "macos-latest"}
# the overflow runners, by label: their OS and the jobs each may take, best first (each runs one at a
# time). je-win (8 cores, 7 GB) takes the engine legs; the editor's MSVC build does not fit
STATE_MAX_AGE = 300         # a runner state older than this (s) means no overflow runner
OVERFLOW = {
    "je-mac": ("macos", ("macos", "ios")),
    "je-linux": ("linux", ("linux", "asan-editor", "unit-editor-1", "unit-editor-2", "asan-core", "smoke", "htmlui",
                           "htmlui-1", "htmlui-2", "android", "web", "unit-core", "unit-core-1", "unit-core-2", "lint")),
    "je-win": ("windows", ("windows-engine-d3d11", "windows-engine-glcore")),
}
# the jobs of one plan a runner takes (it runs them one after the other): the Mac builds ios in 12 min
# (run 45104498209), so the plan's macos and ios both beat a saturated hosted queue there
TAKES = {"je-mac": 2}
# where tools/ci/runner_dispatch.py publishes the state every minute: a data branch (one parentless commit
# of state.json), which `changes` fetches as it plans. Not a repository variable: a run reads `vars` as it
# is created, and its `changes` job can wait an hour for a hosted runner (run 45109730961 read one 891 s old)
STATE_BRANCH = "ci-runner-state"
DISABLED_VARIABLE = "SELF_HOSTED_DISABLED"
WINDOWS_PARTS = ("editor", "engine-glcore", "engine-d3d11", "engine-vulkan")

# Namespace's runners (docs/testing.md "Namespace runners"): the repository variable NAMESPACE_VARIABLE, `on`
# or the OSes it takes (`linux macos`), puts every job of those OSes on a Namespace machine, labelled here
# (no dashboard profile): nscloud-<os>-<arch>-<vCPU>x<GB>, sized by the job, and the cache volume of its
# lane (the ccache lane's: ccache-restore keeps the cache there), committed by the jobs of a push and of the
# merge queue, which builds what main gets next (PRs restore, as from the Actions cache; a dispatch on main
# too: an advisory run, planned hours earlier, committed its older trees over a newer push's). Unset or
# `off`: today's labels, exactly
NAMESPACE_VARIABLE = "NAMESPACE_RUNNERS"
NAMESPACE_OSES = ("linux", "windows", "macos")
NAMESPACE_MACHINE = {"linux": "nscloud-ubuntu-24.04-amd64", "windows": "nscloud-windows-2022-amd64",
                     "macos": "nscloud-macos-tahoe-arm64"}
NAMESPACE_PREFIXES = ("nscloud-", "namespace-profile-")
NAMESPACE_OS_OF = {"nscloud-ubuntu-": "linux", "nscloud-windows-": "windows", "nscloud-macos-": "macos"}
# the forced dispatch's label (parse_force) for a job's Namespace machine
NAMESPACE_FORCE = "namespace"
# Jobs that have no ccache benefit and run with ~6s queue wait on GitHub's 60 idle ubuntu-latest runners,
# freeing Namespace Linux vCPU quota for C++ builds, GPU tests, and merge-queue MCP shards.
HOSTED_PREFERRED_JOBS = ("lint", "website")
# vCPU x GB by job (a matrix job by its lane's prefix), else its OS's default. Memory is what the plan's
# concurrency runs out of (Linux 320 GB, Windows 160, macOS 112), so no Linux or Windows CI job gets more
# than 16 GB (8x16), nor macOS more than 14 (8x14). merge_group MCP shards run on 8x16 with -j 2 (2 editors
# per shard); PR and advisory MCP shards stay on GitHub-hosted ubuntu-latest (-j 2). Nightly TSan runs on
# 16x32 with UNIT_PARALLEL=2 (safe at 03:17 UTC when CI is idle).
NAMESPACE_SHAPES = {"lint": "4x8", "website": "2x4", "linux": "8x16", "unit-": "8x16", "asan-core": "8x16", "asan-editor": "8x16",
                    "htmlui": "8x16", "htmlui-": "8x16", "smoke": "8x16", "web": "8x16", "android": "8x16", "mcp-": "8x16",
                    "linux-clang": "8x16", "prebuilt-enginelib-linux": "8x16",
                    "windows-editor": "8x16", "windows-engine-glcore": "8x16", "macos": "8x14", "ios": "8x14",
                    # the nightly's and the release build's (WORKFLOW_JOBS)
                    "nightly-": "8x16", "nightly-ios": "8x14", "nightly-prebuilt-enginelib-macos": "8x14",
                    "nightly-prebuilt-enginelib-ios": "8x14", "nightly-enginelib-floors-macos": "8x14",
                    "release-players-linux": "8x16", "release-players-web": "8x16", "release-players-android-": "8x16",
                    "release-players-windows": "8x16", "release-players-apple": "8x14", "release-editor-linux": "8x16",
                    "release-editor-windows": "8x16", "release-editor-macos": "8x14", "release-prebuilt": "8x16",
                    "release-prebuilt-android": "8x16"}
NAMESPACE_DEFAULT_SHAPE = {"linux": "4x8", "windows": "8x16", "macos": "8x14"}
# the jobs with a cache volume, by tag (its ccache lane; mcp's holds the images only). Windows has them too
# (K:\cache; Namespace's docs show only Ubuntu, PR 621 probed it), one per leg as its ccache entry was;
# not ios (its Xcode cache is the nightly's Actions cache entry), nor lint
NAMESPACE_CACHE = {"linux": "linux", "unit-core": "unit-core", "unit-core-": "unit-core", "unit-editor": "unit-editor",
                   "unit-editor-": "unit-editor",
                   "asan-core": "asan-core",
                   "asan-editor": "asan-editor", "htmlui": "htmlui", "htmlui-": "htmlui", "smoke": "smoke", "web": "web", "android": "android",
                   "mcp-": "mcp", "macos": "macos", "windows-editor": "windows-editor",
                   "windows-engine-glcore": "windows-engine-glcore", "windows-engine-d3d11": "windows-engine-d3d11",
                   "windows-engine-vulkan": "windows-engine-vulkan",
                   # the path-filtered lanes' Clang builds share nothing with a GCC lane (the compiler is in every key)
                   "linux-clang": "linux-clang", "prebuilt-enginelib-linux": "prebuilt-enginelib-linux"}
# default volume size; per-tag overrides for volumes that hold large NDK + multi-ABI caches
NAMESPACE_CACHE_GB = 20
NAMESPACE_CACHE_SIZE_OVERRIDES = {"nightly-prebuilt-enginelib-android": 30}
# The jobs of the nightly and the release build (.github/workflows/nightly.yml, build-release.yml) that
# `plan_lanes.py runners` routes as ci.yml's, by workflow: one key per job (a matrix's entries each their
# own where their caches differ) and its OS. Keys of their own: no overflow runner takes one (OVERFLOW names
# ci.yml's jobs: a release is built on clean machines). The release build's have no cache volume (they
# restore the Actions cache as on GitHub's runners) but the Android players' (RELEASE_OWN_CACHE). The
# nightly's builds take a cache volume (NIGHTLY_CI_CACHE, NIGHTLY_OWN_CACHE) and never write into a CI lane's.
# Not routed: their housekeeping jobs (as Check and report), and the nightly's MCP and coverage shards,
# about 40 jobs of a hosted runner's size, which would take Namespace's vCPU from the merge queue while
# GitHub's runners, which CI no longer fills, are free
# The Android release players' jobs (build-release.yml players-android), one per release variant of
# engine/player/variants.json (test_plan_lanes.py keeps the lists equal): one after another on one runner
# they took 2 h 40 min (nightly 46192772195)
ANDROID_RELEASE_VARIANTS = ("full", "ui", "core", "lite3d-bundles", "lite2d-bundles", "lite3d", "lite2d")
WORKFLOW_JOBS = {
    "nightly": {"nightly-htmlui-vulkan": "linux", "nightly-htmlui-asan": "linux", "nightly-asan-gpu-slow": "linux",
                "nightly-tsan": "linux", "nightly-texture-formats-vulkan": "linux", "nightly-draw-range-check": "linux",
                "nightly-unity": "linux",
                "nightly-unity-core-tests": "linux", "nightly-unity-editor-tests": "linux", "nightly-smoke": "linux",
                "nightly-web-threads": "linux", "nightly-parity-1": "linux", "nightly-parity-2": "linux",
                "nightly-windows-engine-d3d11": "windows",
                "nightly-windows-engine-vulkan": "windows", "nightly-mcp-editor": "linux", "nightly-ios": "macos",
                "nightly-export-checks": "linux", "nightly-coverage-editor": "linux",
                # the engine library archives' jobs (S102 AC3-AC6, S103 AC1, AC2, AC4, AC7), after the release
                "nightly-prebuilt-enginelib-linux": "linux", "nightly-enginelib-linux-toolchain": "linux",
                "nightly-prebuilt-enginelib-windows": "windows", "nightly-prebuilt-enginelib-macos": "macos",
                "nightly-prebuilt-enginelib-ios": "macos", "nightly-enginelib-floors-macos": "macos",
                "nightly-prebuilt-enginelib-web": "linux",
                "nightly-prebuilt-enginelib-android": "linux", "nightly-android-compile": "linux",
                "nightly-android-template": "linux"},
    "build-release": {"release-players-linux": "linux", "release-players-web": "linux",
                      **{f"release-players-android-{v}": "linux" for v in ANDROID_RELEASE_VARIANTS},
                      "release-players-windows": "windows", "release-players-apple": "macos",
                      "release-editor-linux": "linux", "release-editor-windows": "windows", "release-editor-macos": "macos",
                      "release-prebuilt": "linux", "release-prebuilt-android": "linux"},
}
# The nightly's jobs that build what a CI lane builds, with CI's flags (nightly.yml's env, the lane's
# command): that lane's volume, by its NAMESPACE_CACHE tag, which they read and never commit
# (nscloud-cache-exp-do-not-commit; ccache-restore's read-only), so a nightly never writes into a CI lane's
# cache. Of parity's build only the editor is (the linux lane's); its player runtimes stay cold (docs/testing.md)
NIGHTLY_CI_CACHE = {"nightly-asan-gpu-slow": "asan-core", "nightly-mcp-editor": "linux",
                    "nightly-parity-1": "linux", "nightly-parity-2": "linux",
                    "nightly-windows-engine-d3d11": "windows-engine-d3d11",
                    "nightly-windows-engine-vulkan": "windows-engine-vulkan"}
# The nightly's builds no CI lane makes: each a volume of its own, tagged with its key (jasperengine-<key>),
# which the nightly on main commits as CI's jobs on main commit theirs, for the next night (as Actions-cache
# entries, about 11 GB together, they would crowd CI's, about 10 GB, out of the repository's 20 GB)
NIGHTLY_OWN_CACHE = ("nightly-htmlui-vulkan", "nightly-htmlui-asan", "nightly-tsan", "nightly-texture-formats-vulkan",
                     "nightly-draw-range-check", "nightly-unity", "nightly-unity-core-tests", "nightly-unity-editor-tests",
                     "nightly-web-threads", "nightly-export-checks", "nightly-coverage-editor",
                     # AC6's shared-tree builds of a C++ game, per platform (the engine compiled once a night)
                     "nightly-prebuilt-enginelib-linux", "nightly-prebuilt-enginelib-windows", "nightly-prebuilt-enginelib-macos",
                     "nightly-prebuilt-enginelib-web", "nightly-prebuilt-enginelib-android")
# The release build's jobs with a volume of their own, tagged with their key as NIGHTLY_OWN_CACHE's, which a
# release of main commits (the nightly's, a stable one): each Android release variant's ccache (of two jobs
# sharing a volume, the last to end overwrites the other's commit). A cached object is the one a clean
# machine would compile: ccache keys it on the compiler's --version (the NDK app/build.gradle pins), every
# flag and the preprocessed source, all inside the same image tag
RELEASE_OWN_CACHE = tuple(f"release-players-android-{v}" for v in ANDROID_RELEASE_VARIANTS)


def by_job(table: dict, job: str):
    """table's entry for job: its own, else the longest prefix (a `-` key) it starts with."""
    if job in table:
        return table[job]
    keys = [k for k in table if k.endswith("-") and job.startswith(k)]
    return table[max(keys, key=len)] if keys else None


def namespace_oses(text: str) -> set[str]:
    """NAMESPACE_VARIABLE's OSes: `on`, all; else the OSes it names; unset, `off` or anything else, none."""
    words = set(text.lower().replace(",", " ").split())
    return set(NAMESPACE_OSES) if "on" in words else words & set(NAMESPACE_OSES)


def namespace_labels(job: str, os_: str, commit: str = "main"):
    """The job's runs-on on Namespace: its machine label, and its lane's cache volume (Linux: with the
    container images), which Namespace commits as the job ends when commit is "main" (a push's, the
    nightly's own: from main only) or "queue" (the merge queue's: each group's branch is its own
    gh-readonly-queue/main/pr-<N>-<sha>, which no allow-commit-from label can name, so none; a job without
    one commits, PR 621's probe), and never when commit is "" (route), for a nightly job that reads a CI
    lane's (NIGHTLY_CI_CACHE), nor for a unit part but the first (UNIT_PARTS), which compiles half the
    objects and runs no ccache-save: the first part's trim holds both halves; nor for an htmlui part
    but the first (HTMLUI_PARTS), which builds what the first does."""
    machine = f"{NAMESPACE_MACHINE[os_]}-{by_job(NAMESPACE_SHAPES, job) or NAMESPACE_DEFAULT_SHAPE[os_]}"
    tag = NIGHTLY_CI_CACHE.get(job) or (job if job in NIGHTLY_OWN_CACHE + RELEASE_OWN_CACHE else by_job(NAMESPACE_CACHE, job))
    if not tag:
        return machine
    size_gb = NAMESPACE_CACHE_SIZE_OVERRIDES.get(tag, NAMESPACE_CACHE_GB)
    labels = [f"{machine}-with-cache", f"nscloud-cache-tag-jasperengine-{tag}", f"nscloud-cache-size-{size_gb}gb"]
    if commit != "queue":
        labels.append("nscloud-cache-allow-commit-from-main")
    if os_ == "linux":
        labels.append("nscloud-container-image-cache")
    part = job.rsplit("-", 1)[-1]
    if not commit or job in NIGHTLY_CI_CACHE or (job.startswith(("unit-", "htmlui-")) and part.isdigit() and part != "1"):
        labels.append("nscloud-cache-exp-do-not-commit")
    return labels


def namespace_os(labels) -> str:
    """The OS of a Namespace job's runs-on labels (nscloud-<os>-...), "" for any other job."""
    for label in labels if isinstance(labels, list) else [labels]:
        for prefix, os_ in NAMESPACE_OS_OF.items():
            if str(label).startswith(prefix):
                return os_
    return ""


def planned_jobs(doc: dict) -> dict[str, str]:
    """Every job the plan runs, with its OS, by its runs_on name."""
    lanes = doc["lanes"]
    jobs: dict[str, str] = {}
    for name in ("lint", "linux", "smoke", "web", "android", *PATH_LANES, WEBSITE_JOB):
        if lanes[name]["run"]:
            jobs[name] = "linux"
    if lanes["htmlui"]["run"]:
        # (a plan without htmlui_jobs: one job)
        jobs.update({j: "linux" for j in doc.get("htmlui_jobs") or ["htmlui"]})
    if lanes["unit"]["run"]:
        jobs.update({f"unit-{j}": "linux" for j in doc["unit_jobs"]})
    jobs.update({f"asan-{j}": "linux" for j in doc["asan_jobs"]})
    if lanes["mcp"]["run"]:
        jobs.update({f"mcp-{k}": "linux" for k in doc["mcp"]["shards"]})
    if lanes["windows"]["run"]:
        # (a plan without windows_parts: every leg; compile-smoke now runs at the end of windows-editor)
        jobs.update({f"windows-{p}": "windows" for p in doc.get("windows_parts", WINDOWS_PARTS)})
    for name in ("macos", "ios"):
        if lanes[name]["run"]:
            jobs[name] = "macos"
    return jobs


def lane_of(job: str) -> str:
    """The lane of a job: its own name, else the longest lane it is an entry of (linux-clang is no linux job)."""
    if job in LANES:
        return job
    return max((n for n in LANES if job.startswith(n + "-")), key=len, default=job)


def trusted(trigger: str, head_repo: str, repo: str) -> str:
    """"" when the run may use an overflow runner, else why not: a push, the merge queue, a dispatch, or
    a pull request from a branch of this repository; never a fork's (its code would run on a person's
    machine)."""
    if trigger in ("push", "merge_group", "workflow_dispatch"):
        return ""
    if trigger == "pull_request":
        return "" if repo and head_repo == repo else f"a pull request from {head_repo or 'an unknown repository'}, not {repo}"
    return f"a {trigger or 'unknown'} event"


def parse_force(text: str) -> tuple[dict[str, str], list[str]]:
    """The self_hosted dispatch input: `<job>=<label> ...`, a label an overflow runner's or NAMESPACE_FORCE
    (the job's Namespace machine); the entries it cannot use, said."""
    force, bad = {}, []
    for item in text.replace(",", " ").split():
        job, _, label = item.partition("=")
        if label in OVERFLOW or label == NAMESPACE_FORCE:
            force[job] = label
        else:
            bad.append(f"{item}: not <job>=<{'|'.join((*OVERFLOW, NAMESPACE_FORCE))}>")
    return force, bad


def restrict_to_forced(result: dict, force: dict[str, str]) -> None:
    """A dispatch that forces jobs onto overflow runners runs only their lanes, and those whatever the
    change (it tests the runners: a PR-like plan leaves macos and ios out without an Apple input)."""
    keep = {lane_of(job) for job in force}
    for name in LANES[1:]:
        if name in keep and not result["lanes"][name]["run"] and name in (*PLATFORM_LANES, "lint"):
            result["lanes"][name] = {"run": True, "why": "workflow_dispatch with self_hosted: a forced job's lane"}
        elif name not in keep and result["lanes"][name]["run"]:
            result["lanes"][name] = {"run": False, "why": "workflow_dispatch with self_hosted: only the forced jobs' lanes run"}
    if "mcp" not in keep:
        result["mcp"] = {"mode": "none", "files": [], "not_in_ci": []}
    if "unit" not in keep:
        result["unit_run"] = {"core": False, "editor": False}
    if "asan" not in keep:
        result["asan_run"] = {"core": False, "editor": False}


def namespace_eligible(job: str, trigger: str, event: str = "") -> bool:
    """Jobs routed to Namespace when NAMESPACE_RUNNERS is on: lint and website stay on free
    ubuntu-latest (no ccache benefit); advisory/schedule MCP shards stay on free ubuntu-latest;
    PR/merge_group/full MCP shards use a hybrid pool: shards 1..MCP_NAMESPACE_SHARDS on Namespace
    8x16 (-j 2) and overflow shards 5..20 on free GitHub-hosted ubuntu-latest (-j 2)."""
    if job in HOSTED_PREFERRED_JOBS:
        return False
    if job.startswith("mcp-"):
        if event == "advisory" or trigger == "schedule":
            return False
        suffix = job.split("-", 1)[1]
        return suffix.isdigit() and int(suffix) <= MCP_NAMESPACE_SHARDS
    return True


def route(jobs: dict[str, str], state, now: float, trigger: str, head_repo: str, repo: str, attempt: int,
          disabled: str = "", force: dict[str, str] | None = None, run_id: str = "",
          namespace: str = "", event: str = "") -> tuple[dict[str, str], list[str]]:
    """runs_on of each planned job and why. A job goes to an overflow runner only when the run may use one
    (trusted), on its first attempt (a rerun, which the watchdog makes when a runner went away, stays
    hosted), when state (STATE_BRANCH's state.json: tools/ci/runner_dispatch.py, at most STATE_MAX_AGE old) says
    the hosted runners of its OS are saturated (the merge queue, the critical path: macOS as soon as a
    hosted macOS job waits) and the runner is online, idle and fit, and it is not in disabled
    (SELF_HOSTED_DISABLED: labels, or `all`); each runner takes TAKES jobs (default one). force (a dispatch's
    self_hosted input, first attempt only) puts those jobs on those runners whatever the state says.
    namespace (NAMESPACE_VARIABLE) puts a trusted run's jobs of its OSes on Namespace instead of GitHub's
    runners, unless the rerun is one the watchdog moved off (hosted_only) or the state says Namespace is
    down for that OS; an overflow runner then takes none of them."""
    runs_on = {job: HOSTED[os_] for job, os_ in jobs.items()}
    why = trusted(trigger, head_repo, repo)
    # (a schedule runs main's code: Namespace's machines may take it, a person's overflow machine not)
    if why and trigger != "schedule":
        return runs_on, [f"hosted only: {why}"]
    # a run the watchdog moved off a runner that went away (the state's hosted_only) stays on GitHub's
    # runners, as does a forced dispatch's rerun; its rerun for an idle runner routes again
    held = {str(r) for r in state.get("hosted_only") or []} if isinstance(state, dict) else set()
    if attempt > 1 and (not run_id or str(run_id) in held or force):
        return runs_on, [f"hosted only: attempt {attempt} (a rerun after a runner went away stays on GitHub's runners)"]
    t = state.get("t") if isinstance(state, dict) else None
    fresh = isinstance(t, (int, float)) and -60 <= now - t <= STATE_MAX_AGE
    notes = []
    # Namespace: the variable decides, a stale or missing state does not stop it (it needs no host of
    # ours); a fresh one that says Namespace is down for an OS keeps that OS's jobs on GitHub's runners
    oses = namespace_oses(namespace)
    down = {o: e for o, e in ((state or {}).get("namespace") or {}).items() if isinstance(e, dict) and e.get("down")} \
        if fresh and isinstance(state, dict) else {}
    for os_ in sorted(oses & set(down)):
        notes.append(f"namespace {os_}: GitHub's runners ({down[os_].get('why') or 'down'}, tools/ci/runner_dispatch.py)")
    on = oses - set(down)
    # advisory on main commits asan-* and smoke volumes since push skips them when Namespace is active
    advisory_commit_jobs = {"asan-core", "asan-editor", "smoke"} if (event == "advisory" or trigger == "schedule") else set()
    for job, os_ in jobs.items():
        if os_ in on and namespace_eligible(job, trigger, event):
            commit = ("main" if trigger == "push" or job in NIGHTLY_OWN_CACHE or job in advisory_commit_jobs
                      else "queue" if trigger == "merge_group" else "")
            runs_on[job] = namespace_labels(job, os_, commit=commit)
    if on:
        notes.append(f"namespace: the {', '.join(o for o in NAMESPACE_OSES if o in on)} build/test jobs on Namespace ({NAMESPACE_VARIABLE}; lint, website, advisory MCP, and MCP overflow shards >{MCP_NAMESPACE_SHARDS} stay on ubuntu-latest)")
    if force:
        for job, label in sorted(force.items()):
            os_ = jobs.get(job)
            if trigger != "workflow_dispatch":
                notes.append(f"{job}={label} ignored: only a workflow_dispatch forces a runner")
            elif label == NAMESPACE_FORCE:
                if os_:
                    runs_on[job] = namespace_labels(job, os_, commit="")
                    notes.append(f"{job} on Namespace: forced (self_hosted)")
                else:
                    notes.append(f"{job}={label} ignored: no job {job} in this plan")
            elif os_ != OVERFLOW[label][0]:
                notes.append(f"{job}={label} ignored: no {OVERFLOW[label][0]} job {job} in this plan")
            else:
                runs_on[job] = label
                notes.append(f"{job} on {label}: forced (self_hosted)")
        return runs_on, notes
    off = set(disabled.replace(",", " ").split())
    lead = "no overflow runner" if on else "hosted only"
    if why:
        return runs_on, notes + [f"{lead}: {why}"]
    if "all" in off:
        return runs_on, notes + [f"{lead}: {DISABLED_VARIABLE} is all"]
    if not fresh:
        return runs_on, notes + [f"{lead}: " + ("no runner state" if t is None else
                                                f"the runner state is {now - t:.0f} s old (over {STATE_MAX_AGE})")]
    for label, (os_, order) in OVERFLOW.items():
        runner = (state.get("runners") or {}).get(label) or {}
        hosted = (state.get("os") or {}).get(os_) or {}
        # (a job on Namespace is not GitHub's to wait for)
        candidates = [j for j in order if j in jobs and runs_on[j] == HOSTED[os_]]
        if not candidates:
            continue
        if label in off:
            notes.append(f"{label}: off ({DISABLED_VARIABLE})")
        elif not (hosted.get("saturated") or (trigger == "merge_group" and os_ == "macos" and hosted.get("queued", 0) > 0)):
            notes.append(f"{label}: hosted {os_} runners not saturated ({hosted.get('running', 0)} running, "
                         f"{hosted.get('queued', 0)} queued)")
        elif not runner.get("online"):
            notes.append(f"{label}: offline")
        elif runner.get("busy"):
            notes.append(f"{label}: busy")
        elif not runner.get("fit", True):
            notes.append(f"{label}: unfit ({runner.get('why', 'no reason given')})")
        else:
            for job in candidates[:TAKES.get(label, 1)]:
                runs_on[job] = label
                notes.append(f"{job} on {label}: hosted {os_} {'saturated' if hosted.get('saturated') else 'has a job waiting'} "
                             f"({hosted.get('running', 0)} running, {hosted.get('queued', 0)} queued), {label} idle")
    return runs_on, notes


def runners_main(argv: list[str]) -> int:
    """`plan_lanes.py runners --workflow <nightly|build-release> ...`: route's runs_on of that workflow's
    WORKFLOW_JOBS (its first job writes them to $GITHUB_OUTPUT; .github/actions/runners)."""
    ap = argparse.ArgumentParser(prog="plan_lanes.py runners", description=runners_main.__doc__)
    ap.add_argument("--workflow", required=True, choices=sorted(WORKFLOW_JOBS))
    ap.add_argument("--runner-state", type=Path, help=f"state.json of the branch {STATE_BRANCH} (tools/ci/runner_dispatch.py)")
    ap.add_argument("--namespace", default="", help=f"{NAMESPACE_VARIABLE}")
    ap.add_argument("--trigger", default="", help="github.event_name")
    ap.add_argument("--repo", default="", help="github.repository")
    ap.add_argument("--run-attempt", type=int, default=1, help="github.run_attempt")
    ap.add_argument("--run-id", default="", help="github.run_id (a rerun the watchdog made stays hosted)")
    ap.add_argument("--github-output", type=Path, help="append runs_on=<JSON> here ($GITHUB_OUTPUT)")
    args = ap.parse_args(argv)
    runs_on, notes = route(WORKFLOW_JOBS[args.workflow], load_state(args.runner_state), time.time(), args.trigger, "",
                           args.repo, args.run_attempt, run_id=args.run_id, namespace=args.namespace)
    for job, label in sorted(runs_on.items()):
        print(f"{job}: {label if isinstance(label, str) else ' '.join(label)}")
    for line in notes:
        print(f"runner: {line}")
    if args.github_output:
        with args.github_output.open("a") as f:
            f.write(f"runs_on={json.dumps(runs_on, separators=(',', ':'))}\n")
    return 0


def load_state(path: Path | None):
    try:
        return json.loads(path.read_text()) if path else None
    except (OSError, ValueError):
        return None


# ---------------------------------------------------------------------------------------- output

def unit_jobs(unit_run: dict, split: bool = True) -> list[dict]:
    """The unit lane's matrix: a job per planned test binary, or per part of one (part K/N, other: the
    part whose compiled objects it waits for; two parts only) when split (all but a push: UNIT_PARTS)."""
    jobs = []
    for suite in ("core", "editor"):
        if not unit_run.get(suite):
            continue
        n = UNIT_PARTS[suite] if split else 1
        if n == 1:
            jobs.append({"job": suite, "suite": suite, "part": "", "other": ""})
            continue
        for k in range(1, n + 1):
            jobs.append({"job": f"{suite}-{k}", "suite": suite, "part": f"{k}/{n}", "other": str(3 - k) if n == 2 else ""})
    return jobs


def unit_job_names(unit_run: dict, split: bool = True) -> list[str]:
    return [j["job"] for j in unit_jobs(unit_run, split)]


def htmlui_jobs(split: bool = True) -> list[dict]:
    """The htmlui lane's matrix: shard K/N of its tests a job (HTMLUI_PARTS), or one job (a push)."""
    if not split or HTMLUI_PARTS == 1:
        return [{"job": "htmlui", "shard": ""}]
    return [{"job": f"htmlui-{k}", "shard": f"{k}/{HTMLUI_PARTS}"} for k in range(1, HTMLUI_PARTS + 1)]


def htmlui_job_names(run: bool, split: bool = True) -> list[str]:
    return [j["job"] for j in htmlui_jobs(split)] if run else []


def asan_jobs(asan_run: dict) -> list[dict]:
    """The asan lane's matrix: a job per planned test binary (in one job the cold core build, its tests
    and the editor's build left the editor's tests no time: merge-queue runs 44582666848, 44487933891)."""
    return [{"job": suite, "suite": suite} for suite in ("core", "editor") if asan_run.get(suite)]


def asan_job_names(asan_run: dict) -> list[str]:
    return [j["job"] for j in asan_jobs(asan_run)]


def planned_asan_run(lanes: dict, asan_run: dict) -> dict:
    """The binaries the asan lane runs (asan_run: the unit lane's, or both for its own settings), when it
    runs at all."""
    return asan_run if lanes.get("asan", {}).get("run") else {}


def github_output(doc: dict, unit_run: dict) -> str:
    lines = [f"full={'true' if doc['full'] else 'false'}"]
    lines += [f"run_{name}={'true' if entry['run'] else 'false'}" for name, entry in doc["lanes"].items()]
    lines += [f"unit_filter_core={doc['unit_filter']['core']}", f"unit_filter_editor={doc['unit_filter']['editor']}",
              f"unit_run_core={'true' if unit_run['core'] else 'false'}",
              f"unit_run_editor={'true' if unit_run['editor'] else 'false'}",
              # the unit (core) job's CTest label (tools/build.sh UNIT_CTEST): "" runs none
              f"unit_ctest={doc.get('unit_ctest', '')}",
              # the unit lane's matrix: one job per planned test binary, the editor's in parts, side by side
              f"unit_jobs={json.dumps(unit_jobs(unit_run, doc.get('event') != 'push'), separators=(',', ':'))}",
              # the asan lane's matrix: one job per test binary it runs
              f"asan_jobs={json.dumps(asan_jobs(planned_asan_run(doc['lanes'], doc['asan_run'])), separators=(',', ':'))}",
              # its filters: the unit lane's, or every test for the lane's own settings and definition
              f"asan_filter_core={doc['asan_filter']['core']}",
              f"asan_filter_editor={doc['asan_filter']['editor']}",
              f"htmlui_filter={doc['htmlui_filter']}",
              # the htmlui lane's matrix: its shards, side by side (one job on a push)
              f"htmlui_jobs={json.dumps(htmlui_jobs(doc.get('event') != 'push'), separators=(',', ':'))}",
              f"mcp_shards={json.dumps(doc['mcp']['shards'], separators=(',', ':'))}",
              # the windows lane's matrix: its legs (windows_legs)
              f"windows_parts={json.dumps(doc.get('windows_parts', []), separators=(',', ':'))}",
              # the jobs that run but skip a test run of theirs (lanes or report.TEST_REPORTS)
              f"build_only={json.dumps(doc.get('build_only', []), separators=(',', ':'))}",
              # the test runs whose binary is not built either (the merge queue's windows-editor-tests)
              f"unbuilt={json.dumps(doc.get('unbuilt', []), separators=(',', ':'))}",
              # push: the queue left macos out, so this run runs its tests too
              f"macos_full={'true' if doc.get('macos_full') else 'false'}",
              # push: ci.yml dispatches the advisory run
              f"dispatch_advisory={'true' if doc.get('dispatch_advisory') else 'false'}",
              # R17: the mcp lane's compile tests link the last nightly's engine library archives
              f"engine_libs_override={'true' if (doc.get('engine_libs_override') or {}).get('on') else 'false'}",
              # each job's runs-on (route)
              f"runs_on={json.dumps(doc.get('runs_on', {}), separators=(',', ':'))}"]
    return "\n".join(lines) + "\n"


def engine_libs_override(event: str, plan: dict | None, result: dict, gate_path: Path | None) -> dict:
    """R17 (tools/ci/plan_inputs.py engine_libs_override): whether the mcp lane's compile tests link the last
    nightly's engine library archives, and why; never when the lane does not run."""
    if not result["lanes"]["mcp"]["run"]:
        return {"on": False, "why": "the mcp lane does not run"}
    on, why = plan_inputs.engine_libs_override(event, plan["files"] if plan else None, plan_inputs.read_gate(gate_path))
    return {"on": on, "why": why}


def write_selection(doc: dict, event: str, plan: dict | None, result: dict, ci: list[str], tests: list[str] | None,
                    manifest_path: Path | None, out: Path) -> None:
    """lanes.json's selection, and <out>/selection.md for the job summary."""
    sel = selection(event, plan, result, ci)
    if tests and doc["mcp"]["shards"]:
        sel["mcp"]["tests"] = len(tests)
    doc["selection"] = sel
    try:
        manifest = json.loads(manifest_path.read_text()) if manifest_path else {}
    except (OSError, ValueError):
        manifest = {}
    (out / "selection.md").write_text(selection_markdown(sel, result["fallbacks"], manifest))


def head_checkout(head: str) -> tuple[Path, Path | None, str]:
    """The checkout of head: this one when it is at head, else a scratch worktree (removed after)."""
    here = resolve(cc.ROOT, "HEAD")
    want = resolve(cc.ROOT, head)
    if want is None:
        return cc.ROOT, None, f"--head {head} is no commit here"
    if want == here:
        return cc.ROOT, None, ""
    scratch = Path(tempfile.mkdtemp(prefix="plan-lanes-")) / "tree"
    r = git(cc.ROOT, "worktree", "add", "--quiet", "--detach", str(scratch), want)
    if r.returncode != 0:
        return cc.ROOT, None, f"no worktree of {head}: {r.stderr.strip()[-200:]}"
    return scratch, scratch, ""


def main(argv: list[str]) -> int:
    if argv[:1] == ["runners"]:
        return runners_main(argv[1:])
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--event", required=True, choices=EVENTS)
    ap.add_argument("--base", required=True, help="the commit the change is against (a PR's base, the queue's base_sha)")
    ap.add_argument("--head", required=True, help="the commit planned (CI: the checkout's HEAD)")
    ap.add_argument("--out-dir", required=True, type=Path)
    ap.add_argument("--deps-from", type=Path, help="the deps dumps of main (tools/ci/dump_deps.sh)")
    ap.add_argument("--coverage-map", type=Path, help="the nightly's coverage map (none: the CI suite for C++ changes)")
    ap.add_argument("--test-seconds", type=Path, help="per-test seconds of earlier runs (mcp-test-seconds.json)")
    ap.add_argument("--github-output", type=Path, help="append the job outputs here ($GITHUB_OUTPUT)")
    ap.add_argument("--advisory", default="", help="ci.yml's ADVISORY_LANES: the test lanes that cannot fail Check")
    ap.add_argument("--shadow-base", help="full and nightly: also plan a pull request's selection of the diff since "
                    "this commit (lanes.json shadow, tools/ci/shadow.py)")
    ap.add_argument("--full-selection", action="store_true",
                    help=f"the rollback switch ({FULL_SELECTION_VARIABLE}): a PR or the queue runs every test of every lane")
    ap.add_argument("--inputs-manifest", type=Path, help="the plan inputs' manifest.json (tools/ci/plan_inputs.py fetch)")
    ap.add_argument("--engine-libs-gate", type=Path, help="the plan inputs' enginelib-gate.json: the clean nightlies of the "
                    "engine library archive path in a row, which R17's override waits for (none: 0)")
    ap.add_argument("--newest", help="push: main's head after the admission delay (a newer push supersedes this one)")
    ap.add_argument("--previous-runs", type=Path, help="push, advisory: `gh run list` JSON of the event's earlier runs on the branch")
    ap.add_argument("--previous-advisory", type=Path, help="push: `gh run list` JSON of recent advisory runs (for 3h throttling)")
    ap.add_argument("--run-id", type=int, help="this run's id, left out of --previous-runs")
    ap.add_argument("--runner-state", type=Path, help=f"state.json of the branch {STATE_BRANCH} (tools/ci/runner_dispatch.py)")
    ap.add_argument("--pr-advisory", default="on", help=f"{PR_ADVISORY_VARIABLE}: off runs a pull request's blocking lanes only")
    ap.add_argument("--affected-tests", default="on", help=f"{AFFECTED_VARIABLE}: off leaves {', '.join(AFFECTED_LANES)} advisory "
                    "on a pull request and in the merge queue (the rollback of their selection blocking there)")
    ap.add_argument("--pr-head", help="pull_request: the pull request's head (the merge commit's second parent), whose "
                    "merge-only update of a head that passed Check runs light (tools/ci/merge_only.py)")
    ap.add_argument("--merge-only", default="on", help=f"{MERGE_ONLY_VARIABLE}: off runs a merge-only update's full plan")
    ap.add_argument("--runner-disabled", default="", help=f"{DISABLED_VARIABLE}: overflow runner labels to leave alone, or all")
    ap.add_argument("--namespace", default="", help=f"{NAMESPACE_VARIABLE}: on, or the OSes ({' '.join(NAMESPACE_OSES)}) whose jobs "
                    "run on Namespace's runners; unset or off, none")
    ap.add_argument("--trigger", default="", help="github.event_name (an overflow runner takes no fork's pull request)")
    ap.add_argument("--head-repo", default="", help="a pull request's head repository (github.event.pull_request.head.repo.full_name)")
    ap.add_argument("--repo", default="", help="github.repository")
    ap.add_argument("--run-attempt", type=int, default=1, help="github.run_attempt (a rerun stays hosted)")
    ap.add_argument("--self-hosted", default="", help="a dispatch's self_hosted input: <job>=<label> ...: those jobs' lanes "
                    f"only, forced onto those runners (or {NAMESPACE_FORCE}: Namespace's) on the first attempt")
    args = ap.parse_args(argv)

    out = args.out_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    root, scratch, head_error = head_checkout(args.head)
    try:
        base = args.base
        notes: list[str] = []
        stage = {"push": ("push", ""), "advisory": ("advisory", ADVISORY_TITLE)}.get(args.event)
        previous = previous_run(load_runs(args.previous_runs), args.run_id, stage[1]) \
            if stage and args.previous_runs else None
        found = bool(previous and resolve(root, previous[0]))
        if found:
            base = previous[0]
            notes.append(f"planned against {base[:7]}, the head of run {previous[1]}, the last {stage[0]} run that finished")
        plan, error = None, head_error
        if args.event == "advisory" and not found:
            error = error or "no earlier advisory run of this branch finished (--previous-runs): every advisory lane"
        elif args.event not in ("full", "nightly") and not head_error:
            plan, error = run_check_changed(root, base, out / "check-changed.json",
                                            args.deps_from.resolve() if args.deps_from else None,
                                            args.coverage_map.resolve() if args.coverage_map else None)
        superseded = newer_push(cc.ROOT, args.head, args.newest) if args.event == "push" else None
        ci, left_out, nightly_out = mcp_suites(root)
        deps_from = args.deps_from.resolve() if args.deps_from else None
        cmap = args.coverage_map.resolve() if args.coverage_map else None
        shadow_plan, shadow_why = plan_shadow(
            args.event, plan, error, None if head_error else args.shadow_base,
            lambda base: run_check_changed(root, base, out / "shadow-check-changed.json", deps_from, cmap))
        def definition(p: dict | None, job: str = ASAN_JOB) -> str:
            return definition_change(root, p.get("base") or base, p.get("files") or [], job) if p else ""

        mac = macos_inputs(root, plan.get("base") or base, plan.get("files") or []) if plan else None
        lib = enginelib_inputs(root, plan.get("base") or base, plan.get("files") or []) if plan else None
        site = website_inputs(root, plan.get("base") or base, plan.get("files") or []) if plan else None
        lane_defs = {j: definition(plan, j) for j in ("linux", "web", "android", "windows")} if plan else {}
        ns_oses = namespace_oses(args.namespace)
        advisory_throttled = ""
        if args.event == "push" and args.previous_advisory:
            advisory_throttled = advisory_recent(load_runs(args.previous_advisory), time.time())
            if advisory_throttled:
                notes.append(f"advisory dispatch throttled: {advisory_throttled}")
        result = decide(args.event, plan, error, ci, left_out, nightly_out, args.advisory.split(),
                        superseded_by=superseded, full_selection=args.full_selection, asan_definition=definition(plan),
                        pr_advisory=args.pr_advisory.strip().lower() != "off", macos_inputs=mac, enginelib_inputs=lib,
                        affected=args.affected_tests.strip().lower() != "off", website_inputs=site,
                        namespace_on=ns_oses, advisory_throttled=advisory_throttled, lane_definitions=lane_defs)
        light = None
        if args.event == "pull_request" and args.pr_head and not head_error:
            light = {"light": False, "why": f"{MERGE_ONLY_VARIABLE} is off: the full plan", "previous": None, "run": None} \
                if args.merge_only.strip().lower() == "off" else \
                merge_only.detect(root, args.pr_head, base, merge_only.github_lookup(args.repo))
            notes.append(f"merge-only: {light['why']}")
            if light["light"]:
                merge_only_plan(result, light["why"])
        force, bad_force = parse_force(args.self_hosted)
        notes += [f"self_hosted {b}" for b in bad_force]
        # (a rerun keeps the lanes, on GitHub's runners: route)
        if force and args.trigger == "workflow_dispatch":
            restrict_to_forced(result, force)
        runner_state = load_state(args.runner_state)
        now_ts = time.time()
        held_runs = {str(r) for r in runner_state.get("hosted_only") or []} if isinstance(runner_state, dict) else set()
        rerun_hosted = args.run_attempt > 1 and (not args.run_id or str(args.run_id) in held_runs or force)
        state_t = runner_state.get("t") if isinstance(runner_state, dict) else None
        state_fresh = isinstance(state_t, (int, float)) and -60 <= now_ts - state_t <= STATE_MAX_AGE
        ns_linux_down = bool(state_fresh and isinstance(runner_state, dict)
                             and ((runner_state.get("namespace") or {}).get("linux") or {}).get("down"))
        ns_linux_active = ("linux" in ns_oses and not trusted(args.trigger, args.head_repo, args.repo)
                           and not rerun_hosted and not ns_linux_down)
        shards: list[str] = []
        tests: list[str] | None = None
        if result["mcp"]["mode"] != "none":
            names = [f.rsplit("/", 1)[-1] for f in result["mcp"]["files"]]
            tests, why = list_tests(root, names)
            hybrid_mcp = ns_linux_active and args.event not in ("advisory", "nightly") and args.trigger != "schedule"
            hosted_only_mcp = (not hybrid_mcp) and args.event != "nightly"
            cap = (MAX_SHARDS if args.event in ("full", "nightly")
                   else (MAX_PLANNED_SHARDS if hybrid_mcp else MCP_HOSTED_SHARDS))
            if tests:
                shards, why, timing_fallbacks = plan_shards(root, tests, args.test_seconds.resolve() if args.test_seconds
                                                            else None, cap, out / "mcp-plan", args.event != "nightly",
                                                            hybrid=hybrid_mcp, hosted_only=hosted_only_mcp)
                result["fallbacks"] += timing_fallbacks
            if shards:
                notes.append(why)
            else:
                # (a shard with no plan file: tools/ci/mcp_shard.sh fails it, and says why: no silent green)
                shards = ["1"]
                result["fallbacks"].append(f"the MCP shards could not be planned ({why}): the mcp lane fails")
        # (an advisory run with no earlier one has no base: --base is a placeholder there)
        doc = {"event": args.event, "full": args.event in ("full", "nightly"),
               "base": None if args.event == "advisory" and not found else resolve(root, base) or base,
               "head": resolve(root, "HEAD") or args.head, "lanes": result["lanes"], "unit_filter": result["unit_filter"],
               "unit_run": result["unit_run"], "unit_jobs": unit_job_names(result["unit_run"], args.event != "push"),
               "unit_ctest": result["unit_ctest"],
               "asan_run": result["asan_run"], "asan_filter": result["asan_filter"],
               "asan_jobs": asan_job_names(planned_asan_run(result["lanes"], result["asan_run"])),
               "htmlui_filter": result["htmlui_filter"],
               "htmlui_jobs": htmlui_job_names(result["lanes"]["htmlui"]["run"], args.event != "push"),
               "windows_parts": windows_legs(args.event, plan, result, windows_inputs(
                   root, plan["files"] if plan else [], definition(plan, WINDOWS_JOB), (plan or {}).get("base") or base),
                   args.full_selection, force if args.trigger == "workflow_dispatch" else (),
                   definition=definition(plan, WINDOWS_JOB)),
               "mcp": dict(result["mcp"], shards=shards), "fallbacks": result["fallbacks"], "notes": notes,
               "macos_full": result.get("macos_full", False),
               "advisory_off": result["advisory_off"], "build_only": result["build_only"], "unbuilt": result["unbuilt"], "queue_off": result["queue_off"],
               # the ADVISORY_LANES lanes that count in this run's Check (AFFECTED_LANES)
               "blocking": result["blocking"],
               "superseded_by": superseded[0] if superseded else None,
               # a pull request's merge-only update (merge_only.detect): light, why, the previous green head and its run
               "merge_only": light,
               "engine_libs_override": engine_libs_override(args.event, plan, result, args.engine_libs_gate),
               "dispatch_advisory": result["dispatch_advisory"],
               "files": plan["files"] if plan else None,
               "self_tests": plan["self_tests"] if plan else [],
               "checks": {"modules_off": plan["modules_off"] if plan else "", "navigation_off": bool(plan and plan["navigation_off"])}}
        doc["runs_on"], doc["routing"] = route(planned_jobs(doc), runner_state, now_ts, args.trigger,
                                               args.head_repo, args.repo, args.run_attempt, args.runner_disabled, force,
                                               run_id=str(args.run_id or ""), namespace=args.namespace, event=args.event)
        write_selection(doc, args.event, plan, result, ci, tests, args.inputs_manifest, out)
        doc["shadow"] = shadow_selection(shadow_plan, ci, left_out, nightly_out, definition(shadow_plan)) if shadow_plan else None
        doc["shadow_why"] = "" if shadow_plan else shadow_why
        tmp = out / "lanes.json.tmp"
        tmp.write_text(json.dumps(doc, indent=1) + "\n")
        os.replace(tmp, out / "lanes.json")
        if args.github_output:
            with args.github_output.open("a") as f:
                f.write(github_output(doc, result["unit_run"]))
        width = max(len(n) for n in doc["lanes"])
        for name, entry in doc["lanes"].items():
            print(f"{name:<{width}}  {'run ' if entry['run'] else 'skip'}  {entry['why']}")
        print(f"mcp: {doc['mcp']['mode']}, {len(doc['mcp']['files'])} file(s), shards {doc['mcp']['shards']}, "
              f"{len(doc['mcp']['not_in_ci'])} not in CI")
        print(f"engine library override (R17): {'on' if doc['engine_libs_override']['on'] else 'off'}: "
              f"{doc['engine_libs_override']['why']}")
        for line in doc["fallbacks"]:
            print(f"fallback: {line}")
        for line in notes:
            print(f"note: {line}")
        for line in doc["routing"]:
            print(f"runner: {line}")
        sh = doc["shadow"]
        print("shadow: " + (f"a PR's selection of {len(sh['files'])} file(s) against {str(sh['base'])[:12]}: "
                            + ", ".join(f"{k} {v if v == 'all' else len(v)}" for k, v in [*sh["unit"].items(), ("mcp", sh["mcp"])])
                            if sh else doc["shadow_why"]))
        return 0
    finally:
        if scratch is not None:
            git(cc.ROOT, "worktree", "remove", "--force", str(scratch))
            shutil.rmtree(scratch.parent, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
