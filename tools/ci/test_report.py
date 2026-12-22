#!/usr/bin/env python3
"""Unit tests of tools/ci/report.py (python3 tools/ci/test_report.py).

Fixtures in tools/ci/fixtures/report/, and where each comes from:
  buildlogs/linux-build.log     a real Ninja build in the linux image (jasperengine/linux-build), sources
                            mounted at /src as tools/build.sh mounts the repository: two GCC errors and
                            an ld undefined reference
  buildlogs/cmake-configure.log a real CMake configure failure in the same image
  buildlogs/web-build.log       real em++ / wasm-ld errors in the web image (jasperengine/web-build)
  gtest/core.xml, unit.log  a real googletest run (libs/googletest) with two failures, a skip and a
                            disabled test, plus tools/ci/gtest-gate.py's verdict
  gtest/core-ctest.xml      a real `ctest --output-junit` of the crash ctests (tools/build.sh UNIT_CTEST=crash),
                            native-crash-journal made to fail
  gtest/crash.log           the same binary segfaulting inside a test: no XML, the gate's message
  gtest/asan-*.log          the same googletest built with -fsanitize=address,undefined: a UBSan runtime
                            error and a LeakSanitizer report after a green run; a heap-use-after-free abort
  gtest/unit-cancelled.log, gtest/asan-cancelled.log
                            trimmed from CI run 43357218922's unit and asan lanes, both cancelled by their
                            timeout mid-test: stdout and stderr interleaved mid-line, and CrashGuard's child
                            process SEGVing under ASan inside a passing test
  gtest/macos-children-cancelled.log
                            trimmed from a CI macOS editor-test run (timestamps cut, ending inside a test as a
                            cancelled job's does): AppSettings.MergeConcurrent and CrashLeftovers.* run
                            themselves again as child processes, killed midway, inside their own output
  gtest/asan-editor-leak.log
                            trimmed from CI run 44989221557's asan (editor) lane: a test's expected
                            "error: ..." line, and the LeakSanitizer report at exit (two of its blocks, the
                            stb_image one moved first)
  gtest/asan-editor-child-crash.log
                            trimmed from CI run 50527469908's asan (editor) lane: a log line spliced into
                            CrashLeftovers.ATemplateCopyKilledMidway's [ OK ] right after its name (the
                            parent's only result line: its child was killed), je_log_crash_helper's
                            deliberate ASan SEGVs inside the passing LoggerCrashFlushTest.*, and the
                            LeakSanitizer report at exit
  mcp/mcp.json, mcp-run.log a real tools/mcp/run_tests.py --suite ci --json run of scratch test files
                            (one failure, one skip, one worker crash, one left-out file); the host's
                            checkout prefix was rewritten to /src/
  mcp/mcp-shard-passing-error.log
                            trimmed from CI run 47773864846's mcp (5) log: a passing test that prints a tool's
                            "error: project_unavailable ..." before its PASS line, a failed test, the gate
  mcp/mcp-nightly-audio-noise.json
                            trimmed from the 2026-12-08 nightly (run 47977589788) mcp (10)'s mcp.json: a failed test
                            whose detail ends in its editor's stderr tail, 40 ALSA/JACK lines
  time/nightly-47977589788.json
                            from the 2026-12-08 nightly (run 47977589788, issue #36): its MCP shards' test seconds
                            (mcp.json) of the files its budget section named or that PR shards never run, each
                            file's declaration then (CI = True, its tests reading JASPER_SLOW_BUILD) and the
                            tools/ci/time-budget.json entries then
  time/heap-check-shard/    trimmed from the nightly of 2026-12-16 (run 49708683653) mcp (8), whose editors ran
                            with JASPER_MCP_HEAP_CHECK=1: its mcp-build-ids.txt as written, and of its mcp.json the
                            test_check_pixel_art.py tests, test_cost's 159.23 s set to 288 s (a heap-check run
                            measured against 28 s at normal speed)
  web/web-gate.log, web/web/sample-project.log
                            a real tools/web/browser_gate.py run in the web image on a page logging
                            a console error
  smoke/smoke-no-editor.log a real tools/smoke-test.sh run without a built editor
  synthetic (no MSVC, Xcode or Android SDK on this host), written from the tools' documented formats:
  buildlogs/windows-editor.log, buildlogs/windows-msbuild.log (cl.exe and link.exe through Ninja and MSBuild),
  buildlogs/macos-xcode.log (xcodebuild, Apple ld), buildlogs/android-build.log (Gradle with the NDK's clang),
  smoke/smoke-*.log (tools/smoke-test.sh's own "== step" and "FAIL:" lines).
"""

from __future__ import annotations

import importlib.util
import io
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import textwrap
import unittest
from unittest import mock
from contextlib import redirect_stdout
from pathlib import Path

HERE = Path(__file__).resolve().parent
FIXTURES = HERE / "fixtures" / "report"
spec = importlib.util.spec_from_file_location("ci_report", HERE / "report.py")
report = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = report
spec.loader.exec_module(report)

UNIT_REPRO = "UNIT_TEST_ARGS='--gtest_filter=*' WERROR=1 tools/build.sh unit-tests"
MCP_REPRO = "tools/ci/mcp_shard.sh 3 build/ci-plan"
# the nightly's (nightly.yml: mcp_shard.sh sets JASPER_SLOW_BUILD=1 for MCP_WEB_BUILD=1)
NIGHTLY_MCP_REPRO = "JASPER_MCP_HEAP_CHECK=1 MCP_WEB_BUILD=1 tools/ci/mcp_shard.sh 10 build/ci-plan"


def titles(failures):
    return [f["title"] for f in failures]


def elf_with_build_id(build_id: bytes, wide: bool = True, little: bool = True) -> bytes:
    """An ELF header, one PT_NOTE program header and its notes: another note, then NT_GNU_BUILD_ID."""
    import struct
    end = "<" if little else ">"
    notes = struct.pack(end + "III", 4, 4, 1) + b"GNU\0" + b"abcd"
    notes += struct.pack(end + "III", 4, len(build_id), 3) + b"GNU\0" + build_id
    if wide:
        header = b"\x7fELF" + bytes([2, 1 if little else 2, 1]) + bytes(9) + struct.pack(end + "HHIQQQIHHHHHH", 3, 62, 1, 0, 64, 0, 0, 64, 56, 1, 0, 0, 0)
        phdr = struct.pack(end + "IIQQQQQQ", 4, 4, 120, 0, 0, len(notes), len(notes), 4)
    else:
        header = b"\x7fELF" + bytes([1, 1 if little else 2, 1]) + bytes(9) + struct.pack(end + "HHIIIIIHHHHHH", 3, 40, 1, 0, 52, 0, 0, 52, 32, 1, 0, 0, 0)
        phdr = struct.pack(end + "IIIIIIII", 4, 84, 0, 0, len(notes), len(notes), 4, 4)
    return header + phdr + notes


def locations(failures):
    return [f["location"] for f in failures]


class PathTest(unittest.TestCase):
    def test_docker_and_runner_prefixes_are_stripped(self):
        cases = {
            "/src/engine/core/Scene.cpp": "engine/core/Scene.cpp",
            r"D:\a\JasperEngine\JasperEngine\editor\window\Inspector.cpp": "editor/window/Inspector.cpp",
            "/home/runner/work/JasperEngine/JasperEngine/editor/Project.h": "editor/Project.h",
            "/Users/runner/work/JasperEngine/JasperEngine/engine/platform/apple/A.mm": "engine/platform/apple/A.mm",
            "../../engine/core/Scene.cpp": "engine/core/Scene.cpp",
            "engine/core/Scene.cpp": "engine/core/Scene.cpp",
            "/usr/include/c++/11/vector": "/usr/include/c++/11/vector",
        }
        for raw, want in cases.items():
            self.assertEqual(report.relative_path(raw), want, raw)

    def test_a_root_of_slash_strips_nothing(self):
        # report.py copied to /tmp/ci/ makes its "repository root" /: no root may eat every slash
        self.assertEqual(report.relative_text("run tools/build.sh linux", roots=["/", ""]), "run tools/build.sh linux")
        self.assertEqual(report.relative_path("/usr/include/x.h", roots=["/", ""]), "/usr/include/x.h")

    def test_workspace_root_is_stripped(self):
        self.assertEqual(report.relative_path("/opt/ws/repo/tools/x.py", roots=["/opt/ws/repo"]), "tools/x.py")


class GtestTest(unittest.TestCase):
    def test_real_xml_failures_counts_and_repro(self):
        tests, failures = report.parse_gtest_xml(FIXTURES / "gtest" / "core.xml", UNIT_REPRO)
        self.assertEqual(tests, {"ran": 4, "failed": 2, "skipped": 1, "disabled": 1})
        self.assertEqual(titles(failures), ["MeshBvh.Refit", "Vector3.Normalise"])
        self.assertEqual(locations(failures), ["engine/tests/core/ReportFixtureTest.cpp:3",
                                               "engine/tests/core/ReportFixtureTest.cpp:7"])
        self.assertIn("Which is: 4", failures[0]["excerpt"])
        self.assertIn("expected 3 tiles after undo", failures[0]["excerpt"])
        self.assertEqual(failures[0]["kind"], "test")
        self.assertEqual(failures[0]["repro"],
                         "UNIT_TEST_ARGS=--gtest_filter=MeshBvh.Refit WERROR=1 UNIT_SUITE=core tools/build.sh unit-tests")

    def test_ctest_junit_failure_counts_and_repro(self):
        # a real `ctest --output-junit` of the crash ctests (tools/build.sh UNIT_CTEST=crash), native-crash-journal
        # made to fail: named by itself, located at the script's assertion, reproduced alone in the built tree
        repro = "UNIT_SUITE=core UNIT_CTEST=crash UNIT_TEST_ARGS='--gtest_filter=CrashReports.*' WERROR=1 tools/build.sh unit-tests"
        tests, failures = report.parse_gtest_xml(FIXTURES / "gtest" / "core-ctest.xml", repro)
        self.assertEqual(tests, {"ran": 4, "failed": 1, "skipped": 0, "disabled": 0})
        self.assertEqual(titles(failures), ["native-crash-journal"])
        self.assertEqual(locations(failures), ["engine/tests/crash/test_crash.py:143"])
        self.assertIn("AssertionError: ('capacity: 16385'", failures[0]["excerpt"])
        self.assertNotIn("/src/", failures[0]["excerpt"])
        self.assertEqual(failures[0]["repro"],
                         "UNIT_SUITE=core WERROR=1 RUN=0 tools/build.sh unit-tests && tools/build.sh exec linux ctest "
                         "--test-dir build/linux/core-tests -R '^native-crash-journal$' --output-on-failure")
        # another tree's (a sanitizer's, Vulkan's) and a dotted name
        self.assertEqual(report.narrow_ctest("SANITIZE=address,undefined UNIT_SUITE=core UNIT_CTEST=crash tools/build.sh unit-tests",
                                             "core-address-undefined-ctest", "crash.symbolicate"),
                         "SANITIZE=address,undefined UNIT_SUITE=core RUN=0 tools/build.sh unit-tests && tools/build.sh exec linux "
                         "ctest --test-dir build/linux/core-tests-address-undefined -R '^crash[.]symbolicate$' --output-on-failure")

    def test_a_shard_reproduces_the_test_alone(self):
        # an editor part's run (UNIT_SHARD): one failing test needs no shard to run
        tests, failures = report.parse_gtest_xml(FIXTURES / "gtest" / "core.xml",
                                                 "UNIT_SHARD=2/2 UNIT_SUITE=editor WERROR=1 tools/build.sh unit-tests")
        self.assertEqual(failures[0]["repro"],
                         "UNIT_SUITE=core WERROR=1 UNIT_TEST_ARGS=--gtest_filter=MeshBvh.Refit tools/build.sh unit-tests")
        # an HTML UI shard's (HTMLUI_SHARD) too
        self.assertEqual(report.narrow_gtest("HTMLUI_SHARD=1/2 JASPER_HTMLUI_PERF_SLACK=3 tools/build.sh htmlui-tests",
                                             "htmlui-glcore", "Golden.Text"),
                         "JASPER_HTMLUI_PERF_SLACK=3 HTMLUI_TEST_ARGS=--gtest_filter=Golden.Text tools/build.sh htmlui-tests")

    def test_a_shuffled_run_reproduces_its_order(self):
        # the advisory run's and the nightly TSan suite's order: the test alone would run without the
        # tests it failed after, so the repro keeps the shard, the filter and the seed
        shuffled = "'--gtest_shuffle --gtest_random_seed=9487'"
        tests, failures = report.parse_gtest_xml(FIXTURES / "gtest" / "core.xml",
                                                 f"UNIT_SHARD=2/2 UNIT_SUITE=editor UNIT_TEST_ARGS={shuffled} WERROR=1 tools/build.sh unit-tests")
        self.assertEqual(failures[0]["repro"],
                         f"UNIT_SHARD=2/2 UNIT_SUITE=core UNIT_TEST_ARGS={shuffled} WERROR=1 tools/build.sh unit-tests")
        tsan = "SANITIZE=thread UNIT_PROCESSES=6 UNIT_TEST_ARGS='--gtest_filter=-*Gpu* --gtest_shuffle --gtest_random_seed=9487' tools/build.sh unit-tests"
        self.assertEqual(report.narrow_gtest(tsan, "editor-tsan-4", "A.B"), tsan.replace(" tools/build.sh", " UNIT_SUITE=editor tools/build.sh"))
        htmlui = f"HTMLUI_TEST_ARGS={shuffled} tools/build.sh htmlui-tests"
        self.assertEqual(report.narrow_gtest(htmlui, "htmlui-glcore", "Golden.Text"), htmlui)

    def test_crash_is_named_from_the_console(self):
        failures = report.parse_log(FIXTURES / "gtest" / "crash.log", "SANITIZE=address,undefined tools/build.sh unit-tests")
        crashed = [f for f in failures if f["title"] == "Crash.Segfaults crashed"]
        self.assertEqual(len(crashed), 1, titles(failures))
        self.assertIn("crash exit 139", crashed[0]["excerpt"])
        self.assertEqual(crashed[0]["repro"], "SANITIZE=address,undefined UNIT_SUITE=editor "
                                              "UNIT_TEST_ARGS=--gtest_filter=Crash.Segfaults tools/build.sh unit-tests")
        # the gate's "missing" line says the same thing: it is not repeated
        self.assertFalse([f for f in failures if "missing" in f["title"]], titles(failures))

    def test_asan_abort_names_the_test_and_the_frame(self):
        failures = report.parse_log(FIXTURES / "gtest" / "asan-uaf.log", "SANITIZE=address,undefined tools/build.sh unit-tests")
        self.assertEqual(titles(failures), ["UseAfterFree.Reads crashed: AddressSanitizer: heap-use-after-free"])
        self.assertEqual(locations(failures), ["engine/tests/core/SanitizerFixtureTest.cpp:6"])
        self.assertTrue(failures[0]["excerpt"].startswith("==22==ERROR: AddressSanitizer: heap-use-after-free"))
        self.assertEqual(failures[0]["repro"], "SANITIZE=address,undefined UNIT_SUITE=editor "
                                               "UNIT_TEST_ARGS=--gtest_filter=UseAfterFree.Reads tools/build.sh unit-tests")

    def test_leak_at_exit_counts_and_a_passing_tests_report_does_not(self):
        # (changed: a UBSan report inside a test that passed was a failure; it is not one now: tools/build.sh
        # halts on UBSan, so a real one kills the binary, and a passing test's report is a child's or expected)
        failures = report.parse_log(FIXTURES / "gtest" / "asan-leak.log", "SANITIZE=address,undefined tools/build.sh unit-tests")
        self.assertEqual(titles(failures), ["LeakSanitizer: detected memory leaks"])
        self.assertEqual(locations(failures), ["engine/tests/core/SanitizerFixtureTest.cpp:5"])
        self.assertEqual(failures[0]["kind"], "test")
        self.assertIn("UNIT_TEST_ARGS=--gtest_filter=Leaks.Allocates", failures[0]["repro"])
        self.assertIn("UNIT_SUITE=core", failures[0]["repro"])
        self.assertIn("SUMMARY: AddressSanitizer: 64 byte(s) leaked", failures[0]["excerpt"])

    def test_interleaved_output_is_no_crash(self):
        # run 43357218922's unit lane: stderr split "[       OK ] " from the test's name, and the job timed out
        # inside the last test; neither is a crash
        self.assertEqual(report.parse_log(FIXTURES / "gtest" / "unit-cancelled.log", UNIT_REPRO), [])

    def test_a_childs_sanitizer_report_in_a_passing_test_is_ignored(self):
        # CrashGuard.WorkerCrashReachesHandler starts jasperengine-crash-test, which SEGVs on purpose under ASan
        failures = report.parse_log(FIXTURES / "gtest" / "asan-cancelled.log", "SANITIZE=address,undefined tools/build.sh unit-tests")
        self.assertEqual(failures, [])

    def test_a_sanitizer_report_in_a_failed_test_counts(self):
        text = (FIXTURES / "gtest" / "asan-cancelled.log").read_text().replace(
            "[       OK ] CrashGuard.WorkerCrashReachesHandler", "[  FAILED  ] CrashGuard.WorkerCrashReachesHandler")
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "asan-core.log"
            log.write_text(text)
            failures = report.parse_log(log, "SANITIZE=address,undefined tools/build.sh unit-tests")
        self.assertEqual(titles(failures), ["AddressSanitizer: SEGV"])
        self.assertIn("--gtest_filter=CrashGuard.WorkerCrashReachesHandler", failures[0]["repro"])

    def test_a_test_that_runs_itself_as_a_child_is_not_in_flight(self):
        # a test re-running itself as a child prints a second header and [ RUN ] inside its own output
        log = FIXTURES / "gtest" / "macos-children-cancelled.log"
        self.assertEqual(report.parse_log(log, "tools/ci/macos.sh tests"), [])
        failure = report.cancelled_failure([log], "tools/ci/macos.sh tests", 600)
        self.assertEqual(failure["title"], "cancelled after 10 min (a job timeout, or the run was cancelled) "
                                           "while running: StagingFolders.OnlyOurMarkerCounts")

    def test_a_test_unit_split_stopped_is_named_as_hung(self):
        # tools/ci/unit_split.py run --timeout: the hung shard's output ends in its test, then its threads
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "unit.log"
            log.write_text("=== unit_split shard 2/2 (1.0s, exit 0) ===\n"
                           "[==========] Running 1 test from 1 test suite.\n[ RUN      ] Fast.One\n"
                           "[       OK ] Fast.One (1 ms)\n[  PASSED  ] 1 test.\n"
                           "=== unit_split shard 1/2 (30.0s, exit 124) ===\n"
                           "[==========] Running 2 tests from 1 test suite.\n[ RUN      ] Slow.One\n"
                           "[       OK ] Slow.One (1 ms)\n[ RUN      ] Slow.Hang\n"
                           "unit_split: threads of 42 (no gdb: thread, name, state, kernel wait channel):\n"
                           "  42 je-main S futex_wait_queue\n"
                           "unit_split: shard 1/2 stopped after 30 s in Slow.Hang\n"
                           "gtest-gate: FAIL: build/test-results/core-1.xml: missing (the test binary crashed, or never ran)\n")
            failures = report.parse_log(log, UNIT_REPRO)
            # the gate's missing XML says the same thing: it is not repeated
            self.assertEqual(titles(failures), ["Slow.Hang hung: stopped after 30 s"])
            self.assertIn("je-main S futex_wait_queue", failures[0]["excerpt"])
            # with an isolated perf phase printed after it (htmlui), the hung test is still the one named
            text = log.read_text().replace("gtest-gate: FAIL", "=== unit_split perf (2.0s, exit 0) ===\n"
                                           "[==========] Running 1 test from 1 test suite.\n[ RUN      ] EffectPerfTest.Steady\n"
                                           "[       OK ] EffectPerfTest.Steady (2 ms)\n[  PASSED  ] 1 test.\ngtest-gate: FAIL")
            log.write_text(text)
            self.assertEqual(titles(report.parse_log(log, UNIT_REPRO)), ["Slow.Hang hung: stopped after 30 s"])

    def test_a_crash_and_a_rerun_of_the_same_test_is_still_a_crash(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "unit.log"
            log.write_text("[==========] Running 2 tests from 1 test suite.\n[ RUN      ] Mesh.Refit\n"
                           "Segmentation fault (core dumped)\n[==========] Running 1 test from 1 test suite.\n"
                           "[ RUN      ] Mesh.Refit\n[       OK ] Mesh.Refit (3 ms)\n")
            self.assertEqual(titles(report.parse_log(log, UNIT_REPRO)), ["Mesh.Refit crashed"])

    def test_a_result_line_with_a_log_line_spliced_in_still_ends_its_test(self):
        # run 50527469908's asan (editor) lane: a parent whose only [ OK ] had another thread's log line
        # spliced in after the name stayed open to the end of the log, so the helper's deliberate SEGVs in
        # later passing tests were its crash, and the leak at exit, the lane's real failure, was hidden
        failures = report.parse_log(FIXTURES / "gtest" / "asan-editor-child-crash.log",
                                    "SANITIZE=address,undefined tools/build.sh unit-tests")
        self.assertEqual(titles(failures), ["LeakSanitizer: detected memory leaks"])
        self.assertEqual(locations(failures), ["editor/util/BackgroundRelease.cpp:27"])
        self.assertIn("--gtest_filter=BackgroundReleaseWait.AJobSystemStartedAgainFreesOffTheCaller", failures[0]["repro"])

    def test_a_childs_failure_after_its_ok_fails_the_parent(self):
        runs = report.gtest_runs(["[ RUN      ] A.B", "[==========] Running 1 test from 1 test suite.",
                                  "[ RUN      ] A.B", "[       OK ] A.B (1 ms)", "[  FAILED  ] A.B (9 ms)"])
        self.assertEqual([r["outcome"] for r in runs], ["failed", "ok"])

    def test_a_leak_names_the_first_frame_of_our_own_code(self):
        # past stb_image (engine/libs) and the test support's malloc wrap and counting operator new
        log = FIXTURES / "gtest" / "asan-editor-leak.log"
        failures = report.parse_log(log, "SANITIZE=address,undefined tools/build.sh unit-tests")
        self.assertEqual(locations(failures), ["engine/core/texture/TextureData.cpp:270"])
        text = log.read_text()
        stb = text.index("Direct leak of 32 byte(s)")
        with tempfile.TemporaryDirectory() as tmp:
            trimmed = Path(tmp) / "asan-editor.log"
            trimmed.write_text(text[:stb] + text[text.index("Direct leak of 16 byte(s)"):])
            failures = report.parse_log(trimmed, "SANITIZE=address,undefined tools/build.sh unit-tests")
        self.assertEqual(locations(failures), ["editor/tests/LogListenerTest.cpp:345"])
        self.assertIn("--gtest_filter=LogListenerTest.SelfRemovalWithAnotherCallRunning", failures[0]["repro"])

    def test_a_tests_own_error_line_is_no_build_failure(self):
        # UnityParticleImportTest.MalformedFileFailsCleanly prints the importer's error and passes
        failures = report.parse_log(FIXTURES / "gtest" / "asan-editor-leak.log", "SANITIZE=address,undefined tools/build.sh unit-tests")
        self.assertEqual(titles(failures), ["LeakSanitizer: detected memory leaks"])

    def test_gate_line_without_xml_failures(self):
        failures = report.parse_log(FIXTURES / "gtest" / "unit.log", UNIT_REPRO)
        # "2 tests failed" repeats the XML; "1 tests skipped" is the gate's own finding
        self.assertEqual(titles(failures), ["gtest-gate: 1 tests skipped, at most 0 allowed"])
        self.assertEqual(failures[0]["kind"], "gate")
        self.assertIn("skipped:  MeshBvh.NeedsGpu", failures[0]["excerpt"])

    def test_htmlui_and_other_commands_narrow(self):
        self.assertEqual(report.narrow_gtest("JASPER_HTMLUI_PERF_SLACK=3 tools/build.sh htmlui-tests", "htmlui-glcore", "Golden.Text"),
                         "JASPER_HTMLUI_PERF_SLACK=3 HTMLUI_TEST_ARGS=--gtest_filter=Golden.Text tools/build.sh htmlui-tests")
        self.assertEqual(report.narrow_gtest("make check", "core", "A.B"), "GTEST_FILTER=A.B make check")

    def test_windows_and_macos_narrow_to_their_tests_step(self):
        # the lanes' JASPER_CI_REPRO is the bare script; the test run is its tests step, one suite
        self.assertEqual(report.narrow_gtest("tools/ci/windows.sh", "editor-windows", "A.B"),
                         "TEST_SUITES=editor GTEST_FILTER=A.B tools/ci/windows.sh tests")
        self.assertEqual(report.narrow_gtest("tools/ci/windows.sh tests", "core-windows", "A.B:C.D"),
                         "TEST_SUITES=core GTEST_FILTER=A.B:C.D tools/ci/windows.sh tests")
        self.assertEqual(report.narrow_gtest("tools/ci/macos.sh", "core-macos", "A.B"),
                         "TEST_SUITES=core GTEST_FILTER=A.B tools/ci/macos.sh tests")


class BuildLogTest(unittest.TestCase):
    def test_real_gcc_and_ld(self):
        failures = report.parse_log(FIXTURES / "buildlogs" / "linux-build.log", "WERROR=1 tools/build.sh linux")
        self.assertEqual(locations(failures), ["engine/core/Link.cpp:2", "engine/core/Broken.cpp:6", "engine/core/Broken.cpp:6"])
        self.assertEqual(titles(failures)[1], "error: invalid use of incomplete type 'struct jasperengine::Transform'")
        self.assertIn("undefined reference to `missing_function(int)'", titles(failures)[0])
        self.assertIn("|             ^~", failures[1]["excerpt"])
        self.assertIn("note: forward declaration", failures[1]["excerpt"])
        self.assertNotIn("/src/", failures[1]["excerpt"])
        self.assertTrue(all(f["kind"] == "build" and f["repro"] == "WERROR=1 tools/build.sh linux" for f in failures))

    def test_real_cmake(self):
        failures = report.parse_log(FIXTURES / "buildlogs" / "cmake-configure.log", "x")
        self.assertEqual(locations(failures), ["CMakeLists.txt:4"])
        self.assertIn("find_package", failures[0]["title"])
        self.assertIn("NoSuchPackageAnywhere", failures[0]["excerpt"])

    def test_real_emcc(self):
        failures = report.parse_log(FIXTURES / "buildlogs" / "web-build.log", "tools/build.sh web")
        self.assertEqual(locations(failures), ["engine/platform/web/WebOnly.cpp:2", "engine/platform/web/WebOnly.cpp:3", ""])
        self.assertIn("undefined symbol: undefined_web_symbol()", failures[2]["title"])
        self.assertFalse([t for t in titles(failures) if "failed (returned 1)" in t])

    def test_msvc_ninja_and_link(self):
        failures = report.parse_log(FIXTURES / "buildlogs" / "windows-editor.log", "tools/ci/windows.sh editor")
        self.assertEqual(locations(failures), ["editor/window/InspectorTerrain.cpp:412", "editor/window/InspectorTerrain.cpp:413",
                                               "editor/window/InspectorLight.cpp:7", "InspectorTerrain.cpp.obj",
                                               "bin/jasperengine-editor.exe", "LINK"])
        self.assertEqual(titles(failures)[0], "error C2027: use of undefined type 'jasperengine::Transform'")
        self.assertTrue(titles(failures)[2].startswith("fatal error C1083"))
        self.assertTrue(titles(failures)[3].startswith("error LNK2019: unresolved external symbol"))
        self.assertIn("see declaration", failures[0]["excerpt"])

    def test_msbuild_suffix_and_column(self):
        failures = report.parse_log(FIXTURES / "buildlogs" / "windows-msbuild.log", "x")
        self.assertEqual(locations(failures), ["editor/window/InspectorTerrain.cpp:412"])
        self.assertNotIn("vcxproj", failures[0]["title"])

    def test_xcode(self):
        failures = report.parse_log(FIXTURES / "buildlogs" / "macos-xcode.log", "tools/ci/macos.sh xcode macos")
        self.assertEqual(locations(failures)[0], "engine/platform/apple/AppleWindow.mm:88")
        self.assertIn('Undefined symbols for architecture arm64: "jasperengine::AppleWindow::missing()"', titles(failures)[1])
        self.assertTrue(titles(failures)[2].startswith("error: Build input file cannot be found"))
        self.assertEqual(len(failures), 3, titles(failures))  # no "linker command failed", no BUILD FAILED

    def test_gradle_with_ndk(self):
        failures = report.parse_log(FIXTURES / "buildlogs" / "android-build.log", "tools/build.sh android")
        self.assertEqual(locations(failures), ["engine/platform/android/AndroidMain.cpp:42"])
        self.assertIn("42 |     ANativeActivity_noSuch", failures[0]["excerpt"])

    def test_gradle_only_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "android-build.log"
            log.write_text("> Task :app:mergeDebugResources FAILED\n\nFAILURE: Build failed with an exception.\n\n"
                           "* What went wrong:\nExecution failed for task ':app:mergeDebugResources'.\n"
                           "> Resource compilation failed. Check logs for details.\n\n* Try:\n> Run with --stacktrace\n")
            failures = report.parse_log(log, "tools/build.sh android")
        self.assertEqual(titles(failures), ["Gradle: Execution failed for task ':app:mergeDebugResources'."])
        self.assertIn("Resource compilation failed", failures[0]["excerpt"])

    def test_first_twenty_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "linux-build.log"
            log.write_text("".join(f"/src/engine/a{i}.cpp:{i + 1}:1: error: bad {i}\n" for i in range(30)))
            failures = report.parse_log(log, "x")
        self.assertEqual(len(failures), 20)
        self.assertEqual(failures[-1]["location"], "engine/a19.cpp:20")

    def test_ansi_and_crlf(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "b.log"
            log.write_bytes(b"\x1b[1m/src/engine/a.cpp:3:1: \x1b[31merror: \x1b[0mbad thing\r\n")
            failures = report.parse_log(log, "x")
        self.assertEqual(titles(failures), ["error: bad thing"])


class McpTest(unittest.TestCase):
    def test_real_mcp_json(self):
        tests, failures, left_out = report.parse_mcp_json(FIXTURES / "mcp" / "mcp.json", MCP_REPRO,
                                                           [FIXTURES / "mcp" / "mcp-run.log"])
        self.assertEqual(tests, {"ran": 2, "failed": 2, "skipped": 1, "disabled": 0})
        self.assertEqual(titles(failures), ["test_tileset.py::test_undo_paint", "test_crashes.py (worker exit 3) crashed"])
        self.assertEqual(locations(failures), ["tools/mcp/tests/test_tileset.py", "tools/mcp/tests/test_crashes.py"])
        self.assertIn("AssertionError: expected 3 tiles after undo, got 4", failures[0]["excerpt"])
        self.assertEqual(failures[0]["repro"],
                         "MCP_TEST_ARGS='-k test_undo_paint' tools/build.sh mcp-tests tools/mcp/tests/test_tileset.py")
        self.assertEqual(failures[1]["repro"], "tools/build.sh mcp-tests tools/mcp/tests/test_crashes.py")
        self.assertEqual(left_out, [{"file": "test_ecs.py", "reason": "long-running: the nightly full suite runs it"}])

    def test_audio_backend_lines_do_not_hide_the_failure(self):
        # the nightly's test_lines_trails.py failure: its excerpt was 30 ALSA/JACK lines and "--- end ---"
        _, failures, _ = report.parse_mcp_json(FIXTURES / "mcp" / "mcp-nightly-audio-noise.json", NIGHTLY_MCP_REPRO)
        excerpt = failures[0]["excerpt"].splitlines()
        self.assertIn('  File "tools/mcp/tests/test_lines_trails.py", line 644, in test_2d_hierarchy_order', excerpt)
        self.assertIn("harness.TestFailure: the 2D trail draws", excerpt)
        self.assertIn("(40 audio backend lines left out: ALSA, JACK)", excerpt)
        for noise in ("ALSA lib", "Cannot connect to server", "jack server", "JackShmReadWritePtr"):
            self.assertFalse([line for line in excerpt if noise in line], noise)
        rendered = report.render_failure(report.sanitise_report({"lane": "mcp-10", "status": "failure",
                                                                 "failures": failures})["failures"][0], "https://run")
        self.assertIn("harness.TestFailure: the 2D trail draws", rendered)

    def test_a_long_output_keeps_the_last_frame_and_the_exception(self):
        frames = [f'  File "/src/tools/mcp/tests/test_x.py", line {n}, in helper_{n}\n    step({n})' for n in range(1, 9)]
        detail = "\n".join(frames + ["harness.TestFailure: the panel is not drawn", "--- editor stderr tail (x) ---"]
                           + [f"editor line {n}" for n in range(1, 41)] + ["ALSA lib pcm.c:2664:(snd_pcm_open_noupdate) Unknown PCM dmix",
                                                                         "--- end ---"])
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "mcp.json"
            path.write_text(json.dumps({"results": [{"name": "test_x.py::test_y", "status": "fail", "detail": detail}]}))
            _, failures, _ = report.parse_mcp_json(path, MCP_REPRO)
        excerpt = failures[0]["excerpt"].splitlines()
        self.assertLessEqual(len(excerpt), report.EXCERPT_LINES)
        self.assertIn('  File "tools/mcp/tests/test_x.py", line 8, in helper_8', excerpt)
        self.assertEqual(excerpt[excerpt.index("harness.TestFailure: the panel is not drawn") - 1], "    step(8)")
        self.assertEqual(excerpt[-2:], ["(1 audio backend line left out: ALSA, JACK)", "--- end ---"])
        self.assertIn("editor line 40", excerpt)
        self.assertNotIn('  File "tools/mcp/tests/test_x.py", line 1, in helper_1', excerpt)

    def test_mcp_run_log_is_not_parsed_twice(self):
        self.assertEqual(report.parse_log(FIXTURES / "mcp" / "mcp-run.log", MCP_REPRO), [])

    def test_a_passing_tests_printed_error_is_not_a_failure(self):
        failures = report.parse_log(FIXTURES / "mcp" / "mcp-shard-passing-error.log", MCP_REPRO)
        self.assertEqual(titles(failures), ["mcp_gate: test_ui_render_stats.py::test_render_stats failed: --- end ---"])
        self.assertEqual([f["kind"] for f in failures], ["gate"])

    def test_output_belongs_to_the_result_line_after_it(self):
        lines = ["$ x", "error: before any test", "== a.py [chunk 1/1]", "error: printed by a.py::t1",
                 "PASS a.py::t1 (1.0s)", "FAIL a.py::t2 (2.5s)", "     error: t2's traceback", "error: printed by t3",
                 "SKIP a.py::t3 (0.0s)  why", "== summary", "FAIL a.py::t2", "error: after the summary"]
        owners, failed = report.mcp_test_owners(lines)
        self.assertEqual(owners, ["", "", "", "a.py::t1", "a.py::t1", "a.py::t2", "a.py::t2", "a.py::t3", "a.py::t3",
                                  "", "", ""])
        self.assertEqual(failed, {"a.py::t2"})


class SmokeAndWebTest(unittest.TestCase):
    def test_compile_failure(self):
        failures = report.parse_log(FIXTURES / "smoke" / "smoke-post-processing.log", "ignored when the log names it")
        self.assertEqual(len(failures), 1, titles(failures))
        self.assertEqual(failures[0]["kind"], "smoke")
        self.assertEqual(failures[0]["title"], "build exported project: FAIL: build of the exported project")
        self.assertEqual(failures[0]["location"], "build/smoke/export/generated/SceneFactories.cpp:120")
        self.assertEqual(failures[0]["repro"], "SMOKE_METHOD=compile tools/smoke-test.sh tools/fixtures/post-processing")
        self.assertIn("'PostProcessVolume' is not a member", failures[0]["excerpt"])

    def test_game_errors(self):
        failures = report.parse_log(FIXTURES / "smoke" / "smoke-unified-lighting.log", "x")
        self.assertEqual(titles(failures), ["run game: FAIL: game logged errors:"])
        self.assertIn("Lua Error: scripts/Sun.lua:14", failures[0]["excerpt"])

    def test_real_no_editor_and_pass(self):
        failures = report.parse_log(FIXTURES / "smoke" / "smoke-no-editor.log", "SMOKE_METHOD=compile tools/smoke-test.sh x")
        self.assertEqual(len(failures), 0)  # no diagnostic in it: collect's fallback reports the tail
        self.assertEqual(report.parse_log(FIXTURES / "smoke" / "smoke-pass.log", "x"), [])

    def test_real_web_gate(self):
        failures = report.parse_log(FIXTURES / "web" / "web-gate.log", "tools/build.sh web && tools/build.sh web-gate",
                                    transcripts=[FIXTURES / "web" / "web" / "sample-project.log"])
        self.assertEqual(titles(failures), ["browser_gate: 1 console errors"])
        self.assertIn("error: (ERROR): Missing precompiled shader 'lit_skinned'", failures[0]["excerpt"])
        self.assertEqual(failures[0]["repro"], "tools/build.sh web && tools/build.sh web-gate")


class CollectTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="report-test-")
        self.root = Path(self.tmp.name)
        self.results = self.root / "test-results"
        self.results.mkdir()
        self.summary = self.root / "summary.md"

    def tearDown(self):
        self.tmp.cleanup()

    def env(self, status, repro):
        return {"JASPER_CI_STATUS": status, "JASPER_CI_REPRO": repro, "GITHUB_SHA": "3f2c1ab" + "0" * 33,
                "GITHUB_STEP_SUMMARY": str(self.summary)}

    def test_unit_lane(self):
        shutil.copy(FIXTURES / "gtest" / "core.xml", self.results / "core.xml")
        shutil.copy(FIXTURES / "gtest" / "unit.log", self.results / "unit.log")
        out = self.results / "ci-report" / "unit.json"
        data = report.collect("unit", self.results, out, self.env("failure", UNIT_REPRO))
        self.assertEqual(json.loads(out.read_text()), data)
        self.assertEqual(set(data), {"lane", "status", "sha", "commands", "tests", "failures", "artifacts", "timings", "disk"})
        self.assertEqual(data["status"], "failure")
        self.assertEqual(data["commands"], [UNIT_REPRO])
        self.assertEqual(data["tests"]["ran"], 4)
        self.assertEqual(titles(data["failures"])[:2], ["MeshBvh.Refit", "Vector3.Normalise"])
        self.assertEqual(data["artifacts"], ["core.xml", "unit.log"])
        self.assertEqual(set(data["failures"][0]), {"kind", "title", "location", "excerpt", "repro"})
        summary = self.summary.read_text()
        self.assertIn("MeshBvh.Refit", summary)
        self.assertIn("Reproduce:", summary)

    def test_mcp_lane_keeps_left_out(self):
        shutil.copy(FIXTURES / "mcp" / "mcp.json", self.results / "mcp.json")
        data = report.collect("mcp-3", self.results, self.results / "ci-report" / "mcp-3.json", self.env("failure", MCP_REPRO))
        self.assertEqual(data["tests"], {"ran": 2, "failed": 2, "skipped": 1, "disabled": 0})
        self.assertEqual(data["left_out"], [{"file": "test_ecs.py", "reason": "long-running: the nightly full suite runs it"}])

    def mcp_repros(self, repro: str, extra_env: dict | None = None) -> dict[str, str]:
        """collect's repro of each failed test of these test files (a file's tests share one editor unless
        TESTS_INDEPENDENT says not; test_export.py's is test_tilemap_export.py's shape)"""
        tests = self.root / "tests"
        tests.mkdir(exist_ok=True)
        slow = '    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):\n        skip("set JASPER_SLOW_BUILD=1")\n'
        files = {
            # (out of name order: the runner runs a file's tests in source order)
            "test_export.py": "import os\nfrom harness import skip\nEDITOR = {\"create\": True}\n\n"
                              "async def test_setup_and_move_the_image(ed):\n    pass\n\n"
                              "async def test_source_export(ed):\n    pass\n\n"
                              f"async def test_desktop_player_draws_the_layer(ed):\n{slow}\n"
                              f"async def test_a_level_plays(ed):\n{slow}",
            "test_split.py": "TESTS_INDEPENDENT = (\"each gate test owns its project\", [\"test_gate_*\"])\n\n"
                             "async def test_setup(ed):\n    pass\n\nasync def test_gate_a():\n    pass\n\n"
                             "async def test_gate_b():\n    pass\n\nasync def test_after(ed):\n    pass\n",
            "test_alone.py": "TESTS_INDEPENDENT = \"each test makes its own scene\"\n\n"
                             "async def test_a(ed):\n    pass\n\nasync def test_b(ed):\n    pass\n",
            "test_cpp.py": "import os\n\nasync def test_cpp(ed):\n    if not os.environ.get(\"JASPER_SLOW_TESTS\"):\n"
                           "        pass\n",
        }
        for name, text in files.items():
            (tests / name).write_text(text)
        failed = ["test_export.py::test_setup_and_move_the_image", "test_export.py::test_desktop_player_draws_the_layer",
                  "test_export.py::test_a_level_plays", "test_split.py::test_after", "test_split.py::test_gate_b",
                  "test_alone.py::test_b", "test_cpp.py::test_cpp", "test_gone.py::test_x"]
        (self.results / "mcp.json").write_text(json.dumps(
            {"results": [{"name": n, "status": "fail", "detail": "AssertionError"} for n in failed]}))
        with mock.patch.object(report, "MCP_TESTS", tests, create=True):
            data = report.collect("mcp-1", self.results, self.results / "ci-report" / "mcp-1.json",
                                  {**self.env("failure", repro), **(extra_env or {})})
        return {f["title"]: f["repro"] for f in data["failures"] if f["kind"] == "test"}

    def test_an_mcp_test_reproduces_after_the_tests_it_shares_an_editor_with(self):
        repros = self.mcp_repros(MCP_REPRO)
        run = "tools/build.sh mcp-tests tools/mcp/tests/"
        self.assertEqual(repros, {
            "test_export.py::test_setup_and_move_the_image": f"MCP_TEST_ARGS='-k test_setup_and_move_the_image' {run}test_export.py",
            "test_export.py::test_desktop_player_draws_the_layer":
                "MCP_TEST_ARGS='-k test_setup_and_move_the_image -k test_source_export -k test_desktop_player_draws_the_layer' "
                f"{run}test_export.py",
            "test_export.py::test_a_level_plays": f"{run}test_export.py",
            "test_split.py::test_after": f"MCP_TEST_ARGS='-k test_setup -k test_after' {run}test_split.py",
            "test_split.py::test_gate_b": f"MCP_TEST_ARGS='-k test_gate_b' {run}test_split.py",
            "test_alone.py::test_b": f"MCP_TEST_ARGS='-k test_b' {run}test_alone.py",
            # every shard runs with JASPER_SLOW_TESTS=1 (tools/ci/mcp_shard.sh)
            "test_cpp.py::test_cpp": f"JASPER_SLOW_TESTS=1 {run}test_cpp.py",
            "test_gone.py::test_x": f"MCP_TEST_ARGS='-k test_x' {run}test_gone.py",
        })

    def test_a_nightly_mcp_test_reproduces_with_its_slow_builds_on(self):
        repros = self.mcp_repros(NIGHTLY_MCP_REPRO)
        run = "tools/build.sh mcp-tests tools/mcp/tests/"
        self.assertEqual(repros["test_export.py::test_desktop_player_draws_the_layer"],
                         "JASPER_SLOW_BUILD=1 MCP_TEST_ARGS='-k test_setup_and_move_the_image -k test_source_export "
                         f"-k test_desktop_player_draws_the_layer' {run}test_export.py")
        self.assertEqual(repros["test_export.py::test_a_level_plays"], f"JASPER_SLOW_BUILD=1 {run}test_export.py")
        # a file that does not read it runs as on a PR
        self.assertEqual(repros["test_split.py::test_after"], f"MCP_TEST_ARGS='-k test_setup -k test_after' {run}test_split.py")
        # the nightly lane named by JASPER_CI_LANE in the job's environment
        repros = self.mcp_repros(MCP_REPRO, {"JASPER_CI_LANE": "nightly"})
        self.assertEqual(repros["test_export.py::test_a_level_plays"], f"JASPER_SLOW_BUILD=1 {run}test_export.py")

    def test_the_opt_ins_an_mcp_lane_ran_with(self):
        self.assertEqual(report.mcp_opt_ins(MCP_REPRO, {}), {"JASPER_SLOW_TESTS": "1"})
        self.assertEqual(report.mcp_opt_ins(NIGHTLY_MCP_REPRO, {}), {"JASPER_SLOW_BUILD": "1", "JASPER_SLOW_TESTS": "1"})
        self.assertEqual(report.mcp_opt_ins("JASPER_SLOW_BUILD=0 " + NIGHTLY_MCP_REPRO, {}), {"JASPER_SLOW_TESTS": "1"})
        self.assertEqual(report.mcp_opt_ins(MCP_REPRO, {"JASPER_SLOW_BUILD": "1"}), {"JASPER_SLOW_BUILD": "1", "JASPER_SLOW_TESTS": "1"})
        self.assertEqual(report.mcp_opt_ins("JASPER_SLOW_BUILD=1 tools/build.sh mcp-tests", {}), {"JASPER_SLOW_BUILD": "1"})
        self.assertEqual(report.mcp_opt_ins("tools/build.sh mcp-tests", {"MCP_WEB_BUILD": "1"}), {})

    def test_mcp_lane_names_its_crash_reports_and_build_ids(self):
        shutil.copy(FIXTURES / "mcp" / "mcp.json", self.results / "mcp.json")
        saved = self.results / "mcp-crash-reports"
        for folder, name in (("test_a.py_test_x-20261206T233618Z-5503", "crash.txt"), ("test_b.py_test_y-20261206T233700Z-77", "hang-000.txt")):
            (saved / folder).mkdir(parents=True)
            (saved / folder / name).write_text("JasperEngine crash report v1\n")
            (saved / folder / "log-tail.txt").write_text("tail\n")
        (self.results / "mcp-build-ids.txt").write_text(
            "e83a7f98f9678ce82e7375161ab74c90a859749a build/linux/editor-install/bin/jasperengine-editor\n"
            "70792d17aab3c76035109bc8a88188280bd4fe4b build/linux/editor-install/bin/libjasperengine.so\n"
            "none build/linux/editor-install/bin/missing.so\n"
            "mesa: libgl1-mesa-dri 23.2.1-1ubuntu3.1~22.04.3\n"
            "renderer: llvmpipe (LLVM 15.0.7, 256 bits)\n"
            "LP_NUM_THREADS: 4\n"
            "cpus: 4 (this run may use 4)\n"
            "heap check: GLIBC_TUNABLES=glibc.malloc.check=3:glibc.malloc.perturb=165 LD_PRELOAD=libc_malloc_debug.so.0\n"
            "unknown: not a key the report shows\n")
        data = report.collect("mcp-4", self.results, self.results / "ci-report" / "mcp-4.json", self.env("failure", MCP_REPRO))
        self.assertEqual(data["crash_reports"], ["mcp-crash-reports/test_a.py_test_x-20261206T233618Z-5503/crash.txt",
                                                 "mcp-crash-reports/test_b.py_test_y-20261206T233700Z-77/hang-000.txt"])
        self.assertEqual(data["build_ids"], [{"id": "e83a7f98f9678ce82e7375161ab74c90a859749a", "file": "jasperengine-editor"},
                                             {"id": "70792d17aab3c76035109bc8a88188280bd4fe4b", "file": "libjasperengine.so"}])
        self.assertEqual([g["key"] for g in data["graphics"]], ["mesa", "renderer", "LP_NUM_THREADS", "cpus", "heap check"])
        summary = self.summary.read_text()
        self.assertIn("The editors rendered with mesa `libgl1-mesa-dri 23.2.1-1ubuntu3.1~22.04.3`, renderer "
                      "`llvmpipe (LLVM 15.0.7, 256 bits)`, LP_NUM_THREADS `4`, cpus `4 (this run may use 4)`, heap check "
                      "`GLIBC_TUNABLES=glibc.malloc.check=3:glibc.malloc.perturb=165 LD_PRELOAD=libc_malloc_debug.so.0`.",
                      summary)
        self.assertIn("Crash reports: `mcp-crash-reports/test_a.py_test_x-20261206T233618Z-5503/crash.txt`, "
                      "`mcp-crash-reports/test_b.py_test_y-20261206T233700Z-77/hang-000.txt`.", summary)
        self.assertIn("`addr2line -f -C -e <module> 0x<offset>`", summary)
        self.assertIn(f"artifact `{report.SYMBOLS_ARTIFACT}` of this run, whose build IDs must be `jasperengine-editor` "
                      "`e83a7f98f9678ce82e7375161ab74c90a859749a`, `libjasperengine.so` `70792d17aab3c76035109bc8a88188280bd4fe4b`.",
                      summary)

    def test_an_editor_crash_at_exit_is_reported_as_a_crash(self):
        # tools/mcp/run_tests.py's row for a file whose editor died by a crash signal as it exited, and what
        # the harness saved under that row's name (harness.exit_crash_test): its crash report and its logs
        name = "test_terrain_holes.py::(editor exit)"
        detail = ("the editor was killed by SIGSEGV as it exited, after its tests had run; its crash report "
                  "(20261210T095706Z-63611/crash.txt):\nJasperEngine crash report v1\nreason: SIGSEGV (invalid memory access)")
        (self.results / "mcp.json").write_text(json.dumps({"results": [
            {"name": "test_terrain_holes.py::test_refresh_after_cut", "status": "pass", "detail": "", "seconds": 2.0},
            {"name": name, "status": "fail", "detail": detail, "seconds": 0.0, "kind": "exit_crash"}]}))
        crash = self.results / "mcp-crash-reports" / "test_terrain_holes.py_editor_exit-20261210T095706Z-63611"
        crash.mkdir(parents=True)
        (crash / "crash.txt").write_text("JasperEngine crash report v1\nreason: SIGSEGV (invalid memory access)\nsignal: 11\n")
        logs = self.results / report.FAILED_LOGS_DIR / "test_terrain_holes.py_editor_exit"
        logs.mkdir(parents=True)
        (logs / "test.txt").write_text(name + "\n")
        (logs / "editor-stderr.txt").write_text("stderr\n")
        data = report.collect("mcp-1", self.results, self.results / "ci-report" / "mcp-1.json", self.env("failure", MCP_REPRO))
        failure = next(f for f in data["failures"] if f["title"] == name)
        self.assertEqual(failure["repro"], "tools/build.sh mcp-tests tools/mcp/tests/test_terrain_holes.py", "the whole file again")
        self.assertIn("killed by SIGSEGV as it exited", failure["excerpt"])
        self.assertEqual(failure["logs"], [f"{report.FAILED_LOGS_DIR}/test_terrain_holes.py_editor_exit/editor-stderr.txt"])
        self.assertEqual(data["crash_reports"], [f"mcp-crash-reports/{crash.name}/crash.txt"])
        summary = self.summary.read_text()
        self.assertIn(name, summary)
        self.assertIn(f"Crash reports: `mcp-crash-reports/{crash.name}/crash.txt`", summary)
        self.assertIn("`addr2line -f -C -e <module> 0x<offset>`", summary)

    def test_a_failed_tests_editor_logs_are_named_with_it(self):
        shutil.copy(FIXTURES / "mcp" / "mcp.json", self.results / "mcp.json")
        for folder, test in (("test_tileset.py_test_undo_paint", "test_tileset.py::test_undo_paint"),
                             ("test_tileset.py_test_undo_paint-2", "test_tileset.py::test_undo_paint"),
                             ("test_tileset.py_test_paint", "test_tileset.py::test_paint")):
            saved = self.results / report.FAILED_LOGS_DIR / folder
            saved.mkdir(parents=True)
            (saved / "test.txt").write_text(test + "\n")
            (saved / "editor-log.txt").write_text("[ERROR] the editor's own error: no build failure\n")
            (saved / "editor-stderr.txt").write_text("stderr\n")
        data = report.collect("mcp-2", self.results, self.results / "ci-report" / "mcp-2.json", self.env("failure", MCP_REPRO))
        undo = next(f for f in data["failures"] if f["title"] == "test_tileset.py::test_undo_paint")
        self.assertEqual(undo["logs"], [f"{report.FAILED_LOGS_DIR}/test_tileset.py_test_undo_paint/editor-log.txt",
                                        f"{report.FAILED_LOGS_DIR}/test_tileset.py_test_undo_paint/editor-stderr.txt",
                                        f"{report.FAILED_LOGS_DIR}/test_tileset.py_test_undo_paint-2/editor-log.txt",
                                        f"{report.FAILED_LOGS_DIR}/test_tileset.py_test_undo_paint-2/editor-stderr.txt"])
        self.assertEqual([f["kind"] for f in data["failures"]], ["test", "test"], "an editor log is no build log")
        self.assertIn(f"Editor logs: `{report.FAILED_LOGS_DIR}/test_tileset.py_test_undo_paint/editor-log.txt`, ",
                      self.summary.read_text())

    def test_a_display_lost_at_shutdown_is_listed_apart_from_the_crashes(self):
        saved = self.results / "mcp-crash-reports"
        for folder, files in (("t.py_a-20261207T080201Z-2174", {"crash.txt": "reason: the X display connection was lost (:0)\n",
                                                                "hang-001.txt": "hang\n",
                                                                "harness.txt": "kind: display lost at shutdown: the harness ...\n"}),
                              ("t.py_b-20261207T080300Z-99", {"crash.txt": "reason: SIGSEGV\nsignal: 11\n"
                                                              "time_utc: 2026-12-07T08:03:00.250Z\nframe: 812\n"})):
            (saved / folder).mkdir(parents=True)
            for name, text in files.items():
                (saved / folder / name).write_text(text)
        data = report.collect("mcp-5", self.results, self.results / "ci-report" / "mcp-5.json", self.env("failure", MCP_REPRO))
        self.assertEqual(data["crash_reports"], ["mcp-crash-reports/t.py_b-20261207T080300Z-99/crash.txt"])
        self.assertEqual(data["display_lost"], ["mcp-crash-reports/t.py_a-20261207T080201Z-2174/crash.txt"])
        summary = self.summary.read_text()
        self.assertIn("Display lost at shutdown (the harness was closing the editor; not a crash): "
                      "`mcp-crash-reports/t.py_a-20261207T080201Z-2174/crash.txt`.", summary)
        self.assertIn("Crash reports: `mcp-crash-reports/t.py_b-20261207T080300Z-99/crash.txt` "
                      "(`time_utc 2026-12-07T08:03:00.250Z, frame 812`).", summary)
        # only a lost display: no crash line, nothing to symbolize
        shutil.rmtree(saved / "t.py_b-20261207T080300Z-99")
        self.summary.write_text("")
        data = report.collect("mcp-5", self.results, self.results / "ci-report" / "mcp-5.json", self.env("failure", MCP_REPRO))
        self.assertNotIn("crash_reports", data)
        summary = self.summary.read_text()
        self.assertIn("Display lost at shutdown", summary)
        self.assertNotIn("Crash reports", summary)
        self.assertNotIn("addr2line", summary)

    def test_a_lane_without_crash_reports_has_no_such_keys(self):
        (self.results / "mcp-build-ids.txt").write_text("e83a7f98f9678ce82e7375161ab74c90a859749a jasperengine-editor\n")
        data = report.collect("mcp-1", self.results, self.results / "ci-report" / "mcp-1.json", self.env("failure", MCP_REPRO))
        self.assertNotIn("crash_reports", data)
        self.assertNotIn("Crash reports", self.summary.read_text())

    def test_build_ids(self):
        build_id = bytes(range(20))
        for wide, little in ((True, True), (False, False)):
            path = self.root / f"elf-{wide}-{little}"
            path.write_bytes(elf_with_build_id(build_id, wide, little))
            self.assertEqual(report.gnu_build_id(path), build_id.hex(), (wide, little))
        (self.root / "text").write_text("not an ELF file")
        self.assertEqual(report.gnu_build_id(self.root / "text"), "")
        out = self.results / "mcp-build-ids.txt"
        with redirect_stdout(io.StringIO()):
            self.assertEqual(report.main(["build-ids", "--out", str(out), str(self.root / "elf-True-True"),
                                          str(self.root / "text"), str(self.root / "gone")]), 0)
        self.assertEqual(out.read_text().splitlines(), [f"{build_id.hex()} {self.root / 'elf-True-True'}",
                                                         f"none {self.root / 'text'}",
                                                         f"none {self.root / 'gone'} (No such file or directory)"])

    def test_failure_without_diagnostics_reports_the_tail(self):
        shutil.copy(FIXTURES / "smoke" / "smoke-no-editor.log", self.results / "smoke.log")
        data = report.collect("smoke", self.results, self.results / "ci-report" / "smoke.json",
                              self.env("failure", "SMOKE_METHOD=compile tools/smoke-test.sh tools/fixtures/post-processing"))
        self.assertEqual(len(data["failures"]), 1)
        self.assertEqual(data["failures"][0]["kind"], "smoke")
        self.assertIn("No editor at build/linux/editor-install", data["failures"][0]["excerpt"])

    def test_cancelled_lane_names_what_it_was_running(self):
        shutil.copy(FIXTURES / "gtest" / "unit-cancelled.log", self.results / "unit-core.log")
        env = self.env("cancelled", UNIT_REPRO) | {"JASPER_CI_STARTED": "1000"}
        with mock.patch.object(report.time, "time", return_value=6412):
            data = report.collect("unit", self.results, self.results / "ci-report" / "unit.json", env)
        self.assertEqual(titles(data["failures"]), [
            "cancelled after 90 min (a job timeout, or the run was cancelled) while running: "
            "TitleArtScenesGpu.ElementVariantsDrawTheWholeProgram"])
        self.assertEqual(data["failures"][0]["kind"], "infra")
        self.assertEqual(data["failures"][0]["repro"], "UNIT_TEST_ARGS=--gtest_filter=TitleArtScenesGpu.ElementVariantsDrawTheWholeProgram "
                         "WERROR=1 UNIT_SUITE=core tools/build.sh unit-tests")
        self.assertIn("[ RUN      ] TitleArtScenesGpu.ElementVariantsDrawTheWholeProgram", data["failures"][0]["excerpt"])

    def test_cancelled_asan_lane(self):
        shutil.copy(FIXTURES / "gtest" / "asan-cancelled.log", self.results / "asan-core.log")
        env = self.env("cancelled", "SANITIZE=address,undefined tools/build.sh unit-tests") | {"JASPER_CI_STARTED": "1000"}
        with mock.patch.object(report.time, "time", return_value=8213):
            data = report.collect("asan", self.results, self.results / "ci-report" / "asan.json", env)
        self.assertEqual(titles(data["failures"]), [
            "cancelled after 120 min (a job timeout, or the run was cancelled) while running: "
            "ProcMatNodeImageGpuSlow.EveryShippedNodeDrawsWhatTheInterpreterDraws"])

    def test_cancelled_before_any_test(self):
        data = report.collect("unit", self.results, self.results / "ci-report" / "unit.json", self.env("cancelled", UNIT_REPRO))
        self.assertEqual(titles(data["failures"]), ["cancelled (a job timeout, or the run was cancelled) before any test ran"])

    def test_failure_with_nothing_is_infra(self):
        data = report.collect("windows", self.results, self.results / "ci-report" / "windows.json",
                              self.env("failure", "tools/ci/windows.sh editor"))
        self.assertEqual([f["kind"] for f in data["failures"]], ["infra"])
        self.assertEqual(data["failures"][0]["repro"], "tools/ci/windows.sh editor")

    def test_success_has_no_failures_and_cancelled_is_kept(self):
        shutil.copy(FIXTURES / "buildlogs" / "linux-build.log", self.results / "linux-build.log")
        ok = report.collect("linux", self.results, self.results / "ci-report" / "linux.json", self.env("success", "x"))
        self.assertEqual(ok["failures"], [])  # a green job's old log is not a failure
        gone = report.collect("linux", self.results, self.results / "ci-report" / "linux.json", self.env("cancelled", "x"))
        self.assertEqual(gone["status"], "cancelled")

    def test_bad_lane_name_is_refused(self):
        with self.assertRaises(SystemExit) as error:
            report.main(["collect", "--lane", "../x", "--results", str(self.results)])
        self.assertEqual(error.exception.code, 2)


def lanes_json(**run):
    lanes = {name: {"run": True, "why": "changed"} for name in
             ("changes", "lint", "linux", "unit", "asan", "htmlui", "mcp", "smoke", "web", "android", "windows", "macos", "ios")}
    for name, value in run.items():
        lanes[name] = {"run": value[0], "why": value[1]}
    return {"event": "pull_request", "full": False, "base": "a" * 40, "head": "b" * 40, "lanes": lanes,
            "unit_filter": {"core": "", "editor": ""}, "htmlui_filter": "",
            "mcp": {"mode": "planned", "files": ["tools/mcp/tests/test_tileset.py"],
                    "not_in_ci": [{"file": "tools/mcp/tests/test_ecs.py", "reason": "needs the fixture project"}],
                    "shards": ["1", "2"]},
            "fallbacks": []}


def lane_report(lane, status="success", ran=0, failures=(), seconds=600):
    return {"lane": lane, "status": status, "sha": "3f2c1ab" + "0" * 33, "commands": ["x"],
            "tests": {"ran": ran, "failed": len(failures), "skipped": 0, "disabled": 0},
            "failures": list(failures), "artifacts": [f"{lane}.log"], "timings": {"seconds": seconds}, "disk": "/dev/root 72G 50G 22G 70% /"}


def open_fence_at_end(lines):
    """The line that opens a code fence never closed (CommonMark: a closing fence is at least as long)."""
    fence = None
    for i, line in enumerate(lines):
        run = len(line) - len(line.lstrip("`"))
        if fence is None and run >= 3:
            fence = (i, run)
        elif fence is not None and run >= fence[1] and not line.strip("`").strip():
            fence = None
    return fence


def failure(title, kind="test", location="", excerpt="", repro="x"):
    return {"kind": kind, "title": title, "location": location, "excerpt": excerpt, "repro": repro}


class RenderTest(unittest.TestCase):
    RUN = "https://github.com/o/r/actions/runs/812"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="render-test-")
        self.dir = Path(self.tmp.name)
        self.reports = self.dir / "reports"
        self.reports.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, *reports, lanes=None, nested=False):
        for r in reports:
            target = self.reports / (f"ci-report-{r['lane']}" if nested else "")
            target.mkdir(exist_ok=True)
            (target / f"{r['lane']}.json").write_text(json.dumps(r))
        path = self.dir / "lanes.json"
        path.write_text(json.dumps(lanes or lanes_json()))
        return path

    def render(self, lanes_path, advisory="", **extra):
        return report.render(report.load_reports(self.reports), report.load_lanes(lanes_path), self.RUN, "3f2c1ab" + "0" * 33,
                             advisory.split(), **extra)

    def green_reports(self):
        names = ["changes", "lint", "linux", "unit", "asan", "smoke", "web", "android", "macos", "ios", "mcp-1", "mcp-2"]
        names += [f"windows-{p}" for p in report.WINDOWS_PARTS] + list(report.TEST_REPORTS)
        return [lane_report(n, ran={"unit": 412, "asan": 400, "mcp-1": 120, "mcp-2": 94, "windows-editor-tests": 900}.get(n, 0))
                for n in names]

    def test_red_layout(self):
        windows = lane_report("windows-editor", "failure", failures=[failure(
            "error C2027: use of undefined type 'jasperengine::Transform'", "build", "editor/window/InspectorTerrain.cpp:412",
            "D:/a/x.cpp(412): error C2027\n410 |   auto& t = scene->getComponent<Transform>(e);", "tools/ci/windows.sh editor")])
        windows["artifacts"] = ["windows-build.log"]
        mcp3 = lane_report("mcp-2", "failure", ran=215, failures=[failure(
            "test_tileset.py::test_undo_paint", location="tools/mcp/tests/test_tileset.py",
            excerpt="AssertionError: expected 3 tiles after undo, got 4",
            repro="MCP_TEST_ARGS='-k test_undo_paint' tools/build.sh mcp-tests tools/mcp/tests/test_tileset.py")])
        others = [r for r in self.green_reports() if r["lane"] not in ("windows-editor", "mcp-2")]
        path = self.write(windows, mcp3, *others, lanes=lanes_json(htmlui=(False, "no HTML UI change")))
        body = self.render(path)
        lines = body.splitlines()
        self.assertEqual(lines[0], "<!-- jasper-ci-report -->")
        self.assertIn("CI failed on `3f2c1ab`", lines[1])
        self.assertIn("2 of 17 jobs", lines[1])
        self.assertIn("[run 812](https://github.com/o/r/actions/runs/812)", lines[1])
        self.assertIn("windows", body)
        self.assertIn("Windows MSVC", body)
        self.assertIn("`editor/window/InspectorTerrain.cpp:412`", body)
        self.assertIn("Reproduce (Windows, x64 Native Tools shell): `tools/ci/windows.sh editor`", body)
        self.assertIn("mcp (2/2)", body)
        self.assertIn("1 failed, 214 passed, 0 skipped", body)
        self.assertIn("Evidence: artifact `test-results-windows-editor`", body)
        self.assertIn("Passed: changes · lint · linux · unit (412 tests)", body)
        self.assertIn("htmlui (skipped: no HTML UI change)", body)
        self.assertIn("Not run in CI: `tools/mcp/tests/test_ecs.py` (needs the fixture project)", body)
        self.assertIn("Machine-readable: `gh run download 812 -p 'ci-report-*'`; per failed lane: `-n ci-report-mcp-2`", body)
        self.assertIn("mcp (1/2, 120 tests)", body)
        self.assertIn("`-n ci-report-windows-editor`", body)
        self.assertLess(body.index("windows"), body.index("Passed:"))

    def test_advisory_is_on_top_and_not_counted(self):
        unit = lane_report("unit", "failure", ran=412, failures=[failure("MeshBvh.Refit", location="engine/tests/core/A.cpp:2")])
        others = [r for r in self.green_reports() if r["lane"] != "unit"]
        body = self.render(self.write(unit, *others, lanes=lanes_json(htmlui=(False, "no HTML UI change"))), advisory="unit asan mcp")
        lines = body.splitlines()
        self.assertIn("CI passed on `3f2c1ab`", lines[1])
        self.assertIn("advisory (rollout): failing", body)
        self.assertLess(body.index("advisory (rollout): failing"), body.index("<details>"))
        self.assertIn("MeshBvh.Refit", body)

    def test_the_affected_tests_count_where_the_plan_says(self):
        # a pull request's and the merge queue's affected tests (lanes.json blocking) fail the report though
        # ADVISORY_LANES names them, and the footer says they count
        unit = lane_report("unit", "failure", ran=412, failures=[failure("MeshBvh.Refit", location="engine/tests/core/A.cpp:2")])
        others = [r for r in self.green_reports() if r["lane"] != "unit"]
        lanes = dict(lanes_json(), blocking=["unit", "htmlui", "mcp"])
        body = self.render(self.write(unit, *others, lanes=lanes), advisory="unit asan htmlui mcp")
        self.assertIn("CI failed on `3f2c1ab`", body.splitlines()[1])
        self.assertNotIn("advisory (rollout): failing", body)
        self.assertIn("Counted though `ADVISORY_LANES` names them", body)
        self.assertIn("unit, htmlui, mcp", body)

    def test_green_is_one_line_and_details(self):
        body = self.render(self.write(*self.green_reports(), lanes=lanes_json(htmlui=(False, "no HTML UI change"))))
        lines = body.splitlines()
        self.assertEqual(lines[0], "<!-- jasper-ci-report -->")
        self.assertRegex(lines[1], r"^✅ CI passed on `3f2c1ab`: 17 jobs, 10 min · \[run 812\]\(https://github.com/o/r/actions/runs/812\)$")
        self.assertEqual(lines[2], "")
        self.assertTrue(lines[3].startswith("<details>"))
        self.assertIn("unit: passed, 412 tests", body)
        self.assertIn("htmlui: skipped (no HTML UI change)", body)
        self.assertTrue(body.rstrip().endswith("</details>"))

    def test_the_advisory_run_names_the_changes_it_tested(self):
        # one advisory run tests every push since the last one: the report says from where
        lanes = lanes_json(lint=(False, "q"), htmlui=(False, "q"), web=(False, "q"), android=(False, "q"), macos=(False, "q"),
                           ios=(False, "q"))
        lanes["event"] = "advisory"
        body = self.render(self.write(*self.green_reports(), lanes=lanes))
        self.assertIn("Advisory tests of the changes since `aaaaaaa`: ✅ CI passed on `3f2c1ab`", body.splitlines()[1])
        lanes["base"] = "not a sha"
        body = self.render(self.write(*self.green_reports(), lanes=lanes))
        self.assertIn("Advisory tests: ✅ CI passed", body.splitlines()[1])
        lanes["event"] = "push"
        self.assertTrue(self.render(self.write(*self.green_reports(), lanes=lanes)).splitlines()[1].startswith("✅"))

    def test_render_counts_what_is_not_green(self):
        # (the advisory run's issue closes only when nothing failed, was cancelled or left no report)
        out = self.dir / "github-output"
        args = ["render", "--reports", str(self.reports), "--lanes", str(self.dir / "lanes.json"), "--run-url", self.RUN,
                "--sha", "3f2c1ab" + "0" * 33, "--advisory", "unit", "--out", str(self.dir / "comment.md"),
                "--github-output", str(out)]
        lanes = lanes_json(htmlui=(False, "no HTML UI change"))
        self.write(*self.green_reports(), lanes=lanes)
        with redirect_stdout(io.StringIO()):
            self.assertEqual(report.main(args), 0)
        self.assertEqual(out.read_text(), "failing=0\n")
        for f in self.reports.glob("*.json"):
            f.unlink()
        unit = lane_report("unit", "failure", ran=412, failures=[failure("MeshBvh.Refit")])
        self.write(unit, *[r for r in self.green_reports() if r["lane"] not in ("unit", "macos")], lanes=lanes)
        out.unlink()
        with redirect_stdout(io.StringIO()):
            self.assertEqual(report.main(args), 0)
        self.assertEqual(out.read_text(), "failing=2\n")

    def test_nested_artifact_dirs_and_missing_report(self):
        reports = [r for r in self.green_reports() if r["lane"] != "macos"]
        path = self.write(*reports, nested=True, lanes=lanes_json(htmlui=(False, "no HTML UI change")))
        body = self.render(path)
        self.assertIn("No report from: macos", body)
        # nothing failed, but a lane left no report: not a pass the comment can claim
        self.assertIn("CI finished on `3f2c1ab`: 17 jobs, 1 without a report (the `Check` status decides)", body.splitlines()[1])
        self.assertNotIn("CI passed", body)
        needs = {"macos": {"result": "failure"}}
        body = self.render(path, needs=needs)
        self.assertIn("CI failed on", body)
        self.assertIn("macos", body.split("Passed:")[0])
        # what ci.yml passes: {"<job>": "<result>"}
        body = self.render(path, needs={"macos": "failure"})
        self.assertIn("CI failed on", body)
        self.assertIn("macos", body.split("Passed:")[0])

    def test_size_limit_and_forty_lines(self):
        # what collect can write at most: 200 failures of 40 clipped lines each (under MAX_JSON_BYTES)
        huge = "\n".join(f"line {i} " + "x" * 230 for i in range(40))
        many = [failure(f"Suite.Test{i}", location=f"engine/a{i}.cpp:{i}", excerpt=huge) for i in range(200)]
        reports = [lane_report(n, "failure", ran=1000, failures=many) for n in ("unit", "asan", "htmlui", "mcp-1", "mcp-2")]
        body = self.render(self.write(*reports))
        self.assertLessEqual(len(body), report.COMMENT_LIMIT)
        self.assertIn("more failures", body)
        lines = body.splitlines()
        self.assertEqual(open_fence_at_end(lines), None)
        # no failure takes more than 40 lines, from its title to its Reproduce line
        starts = [i for i, line in enumerate(lines) if line.startswith("**`")]
        self.assertGreater(len(starts), 5)
        # every failing lane shows up, however long another lane's failures are
        self.assertEqual([l.split(" — ")[0] for l in lines if l.startswith("### ")],
                         ["### unit", "### asan", "### htmlui", "### mcp (1/2)", "### mcp (2/2)"])
        for start in starts:
            end = next(i for i in range(start, len(lines)) if lines[i].startswith("Reproduce:"))
            self.assertLessEqual(end - start + 1, 40)

    def test_untrusted_text_cannot_escape(self):
        evil = failure("<img src=x onerror=alert(1)> @octocat `code`", location="a.cpp:1 @team",
                       excerpt="ok a@b.example ?draw@Foo@@QEAA\n````\n# Injected heading\n<script>alert(1)</script>\n@everyone ping\n```",
                       repro="echo `id` @octocat")
        lanes = lanes_json(htmlui=(False, "[click](https://evil.example) @octocat <b>bold</b>"))
        body = self.render(self.write(lane_report("unit", "failure", ran=1, failures=[evil]), lanes=lanes))
        self.assertNotIn("@octocat", body)
        self.assertNotIn("@everyone", body)
        self.assertIn("a@b.example ?draw@Foo@@QEAA", body)  # not mentions: left as they are
        self.assertNotIn("@team", body)
        lines = body.splitlines()
        self.assertIn("**`` <img src=x onerror=alert(1)> @\u2060octocat `code` ``** · `a.cpp:1 @\u2060team`", lines)
        self.assertNotIn("](https://evil.example)", body)
        self.assertNotIn("<b>", body)
        self.assertIn("Reproduce: ``echo `id` @\u2060octocat``", lines)
        # the excerpt's own fences are shorter than the one around it, so it cannot close it
        heading = lines.index("# Injected heading")
        opening = lines.index("ok a@b.example ?draw@Foo@@QEAA") - 1
        self.assertEqual(lines[opening], "`````text")
        self.assertEqual(lines[opening + 1], "ok a@b.example ?draw@Foo@@QEAA")
        closing = next(i for i in range(heading, len(lines)) if lines[i] == "`````")
        self.assertIn("<script>alert(1)</script>", lines[opening:closing])
        self.assertEqual(open_fence_at_end(lines), None)

    def test_crash_reports_are_named_and_capped(self):
        mcp = lane_report("mcp-1", "failure", ran=3, failures=[failure("test_a.py::test_x")]) | {
            "crash_reports": [f"mcp-crash-reports/f{i}/crash.txt" for i in range(6)] + [7],
            "build_ids": [{"id": "e83a7f98f9678ce82e7375161ab74c90a859749a", "file": "jasperengine-editor"},
                          {"id": "not hex @octocat", "file": "libjasperengine.so"}],
            "graphics": [{"key": "renderer", "value": "llvmpipe `x` @someone"}, {"key": "@zzkey", "value": "y"}, "z"]}
        body = self.render(self.write(mcp))
        self.assertIn("The editors rendered with renderer ``llvmpipe `x` @\u2060someone``.", body)
        self.assertNotIn("zzkey", body)
        self.assertIn("Crash reports: `mcp-crash-reports/f0/crash.txt`, `mcp-crash-reports/f1/crash.txt`, "
                      "`mcp-crash-reports/f2/crash.txt`, `mcp-crash-reports/f3/crash.txt` and 2 more.", body)
        self.assertIn("whose build IDs must be `jasperengine-editor` `e83a7f98f9678ce82e7375161ab74c90a859749a`.", body)
        self.assertNotIn("octocat", body)

    def test_report_times_are_fenced(self):
        mcp = lane_report("mcp-1", "failure", ran=1, failures=[failure("test_a.py::test_x")]) | {
            "crash_reports": ["mcp-crash-reports/f/crash.txt"],
            "report_times": {"mcp-crash-reports/f/crash.txt": "frame 3 @octocat `x`", "other": 5}}
        body = self.render(self.write(mcp))
        self.assertIn("Crash reports: `mcp-crash-reports/f/crash.txt` (`` frame 3 @\u2060octocat `x` ``).", body)

    def test_a_failures_editor_logs_follow_its_repro(self):
        mcp = lane_report("mcp-1", "failure", ran=3, failures=[
            failure("test_a.py::test_x", repro="r") | {"logs": ["mcp-failed-logs/test_a.py_test_x/editor-log.txt", 3]}])
        lines = self.render(self.write(mcp)).splitlines()
        at = lines.index("Reproduce: `r`")
        self.assertEqual(lines[at + 1], "Editor logs: `mcp-failed-logs/test_a.py_test_x/editor-log.txt`")

    def test_bad_input_is_refused(self):
        (self.reports / "big.json").write_text(json.dumps(lane_report("unit") | {"excerpt": "x" * (report.MAX_JSON_BYTES + 1)}))
        (self.reports / "bad-lane.json").write_text(json.dumps(lane_report("../../etc")))
        (self.reports / "list.json").write_text("[1, 2]")
        (self.reports / "deep.json").write_text("[" * 100000 + "]" * 100000)
        (self.reports / "unit.json").write_text(json.dumps(lane_report("unit") | {"status": "exploded"}))
        (self.reports / "lint.json").write_text(json.dumps(lane_report("lint")))
        loaded = report.load_reports(self.reports)
        self.assertEqual(sorted(loaded), ["lint", "unit"])
        self.assertEqual(loaded["unit"]["status"], "failure")  # an unknown status is not a pass


FAKE_GH = """#!/usr/bin/env python3
import json, os, sys
args = sys.argv[1:]
record = {"args": args}
for flag in ("--input", "--body-file"):
    if flag in args:
        record[flag] = open(args[args.index(flag) + 1]).read()
with open(os.environ["FAKE_GH_LOG"], "a") as log:
    log.write(json.dumps(record) + "\\n")
responses = json.load(open(os.environ["FAKE_GH_RESPONSES"]))
joined = " ".join(args)
for match, out, code in responses:
    if match in joined:
        sys.stdout.write(out)
        sys.exit(code)
"""


class WindowsLegsTest(unittest.TestCase):
    """The windows lane runs as parallel jobs: the matrix legs and windows-compile, a report each."""
    RUN = "https://github.com/o/r/actions/runs/812"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="windows-legs-test-")
        self.dir = Path(self.tmp.name)
        self.reports = self.dir / "reports"
        self.reports.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def render(self, reports, lanes, advisory=(), **extra):
        for r in reports:
            (self.reports / f"{r['lane']}.json").write_text(json.dumps(r))
        path = self.dir / "lanes.json"
        path.write_text(json.dumps(lanes))
        return report.render(report.load_reports(self.reports), report.load_lanes(path), self.RUN, "3f2c1ab" + "0" * 33,
                             list(advisory), **extra)

    def test_legs_belong_to_the_windows_lane(self):
        for leg in ("windows-editor", "windows-engine-glcore", "windows-engine-d3d11", "windows-engine-vulkan", "windows-compile"):
            self.assertEqual(report.lane_base(leg), "windows")
        self.assertEqual(report.lane_label("windows-engine-d3d11", []), "windows (engine-d3d11)")
        self.assertEqual(report.lane_base("windows"), "windows")
        self.assertEqual(report.lane_base("mcp-2"), "mcp")

    def test_every_leg_is_expected_and_titled(self):
        names = ["changes", "lint", "linux", "unit", "asan", "htmlui", "smoke", "web", "android", "macos", "ios", "mcp-1", "mcp-2"]
        legs = [f"windows-{p}" for p in report.WINDOWS_PARTS] + list(report.TEST_REPORTS)
        reports = [lane_report(n, ran=5 if n in ("unit", "asan", "htmlui", "mcp-1", "mcp-2", "windows-editor-tests") else 0)
                   for n in names + legs]
        body = self.render(reports, lanes_json())
        self.assertIn(f"{len(names) + len(legs)} jobs", body.splitlines()[1])
        self.assertIn("windows (engine-vulkan)", body)
        # a leg without a report is missing, not passed
        broken = [r for r in reports if r["lane"] != "windows-engine-vulkan"]
        for old in self.reports.glob("*.json"):
            old.unlink()
        body = self.render(broken, lanes_json())
        self.assertIn("No report from: windows (engine-vulkan)", body)
        # a failed leg is titled and reproduced as the windows lane
        failed = lane_report("windows-editor", "failure", failures=[failure("compile smoke", "build", repro="tools/ci/windows.sh compile-smoke x")])
        for old in self.reports.glob("*.json"):
            old.unlink()
        body = self.render([r for r in reports if r["lane"] != "windows-editor"] + [failed], lanes_json())
        self.assertIn("Windows MSVC", body)
        self.assertIn("Reproduce (Windows, x64 Native Tools shell): `tools/ci/windows.sh compile-smoke x`", body)
        for old in self.reports.glob("*.json"):
            old.unlink()
        body = self.render([r for r in reports if r["lane"] != "windows-editor"], lanes_json(),
                           needs={"windows": {"result": "failure"}})
        self.assertIn("CI failed on", body)

    def test_only_the_planned_windows_legs_are_expected(self):
        # tools/ci/plan_lanes.py windows_parts: the backend legs a change does not reach are not built
        names = ["changes", "lint", "linux", "unit", "asan", "htmlui", "smoke", "web", "android", "macos", "ios", "mcp-1", "mcp-2"]
        legs = ["windows-editor", "windows-engine-glcore", *report.TEST_REPORTS]
        reports = [lane_report(n, ran=5 if n in ("unit", "asan", "htmlui", "mcp-1", "mcp-2", "windows-editor-tests") else 0)
                   for n in names + legs]
        planned = dict(lanes_json(), windows_parts=["editor", "engine-glcore"])
        body = self.render(reports, planned)
        self.assertIn(f"CI passed on `3f2c1ab`: {len(names) + len(legs)} jobs", body.splitlines()[1])
        self.assertNotIn("engine-d3d11", body)
        # a planned leg without a report is still missing; a plan without windows_parts expects every leg
        for old in self.reports.glob("*.json"):
            old.unlink()
        body = self.render([r for r in reports if r["lane"] != "windows-engine-glcore"], planned)
        self.assertIn("No report from: windows (engine-glcore)", body)
        for old in self.reports.glob("*.json"):
            old.unlink()
        body = self.render(reports, lanes_json())
        self.assertIn("No report from: windows (engine-d3d11) · windows (engine-vulkan)", body)
        self.assertEqual(report.load_lanes(None).get("windows_parts"), None)

    def test_the_editor_tests_report_is_advisory_when_named(self):
        names = ["changes", "lint", "linux", "unit", "asan", "htmlui", "smoke", "web", "android", "macos", "ios", "mcp-1", "mcp-2"]
        legs = [f"windows-{p}" for p in report.WINDOWS_PARTS]
        reports = [lane_report(n, ran=5 if n in ("unit", "asan", "htmlui", "mcp-1", "mcp-2") else 0) for n in names + legs]
        failed = lane_report("windows-editor-tests", "failure", ran=900, failures=[failure(
            "SafeWrite.WritesNewAndReplacesKeepingPermissions", location="editor/tests/SafeWriteTest.cpp:93")])
        body = self.render(reports + [failed], lanes_json(), advisory=["windows-editor-tests"])
        self.assertIn("CI passed on", body.splitlines()[1])
        self.assertIn("advisory (rollout): failing", body)
        self.assertIn("windows (editor-tests)", body)
        for old in self.reports.glob("*.json"):
            old.unlink()
        body = self.render(reports + [failed], lanes_json())
        self.assertIn("CI failed on", body.splitlines()[1])
        # expected on a pull request: no report is missing, not passed
        for old in self.reports.glob("*.json"):
            old.unlink()
        body = self.render(reports, lanes_json())
        self.assertIn("No report from: windows (editor-tests)", body)

    def test_the_queue_leaves_the_advisory_lanes_out(self):
        # tools/ci/plan_lanes.py plans them off (advisory_off) and the editor leg's test run too (build_only):
        # the comment and the "Removed from the merge queue" report expect nothing of them
        why = "the merge queue: advisory (ADVISORY_LANES), so it cannot block the merge; it runs on the push to main"
        lanes = lanes_json(**{n: (False, why) for n in ("unit", "asan", "htmlui", "mcp", "smoke")})
        lanes.update(event="merge_group", advisory_off=["unit", "asan", "htmlui", "mcp", "smoke", "windows-editor-tests"],
                     build_only=["windows-editor-tests"])
        lanes["mcp"] = {"mode": "none", "files": [], "not_in_ci": [], "shards": []}
        names = ["changes", "lint", "linux", "web", "android", "macos", "ios"] + [f"windows-{p}" for p in report.WINDOWS_PARTS]
        reports = [lane_report(n) for n in names]
        advisory = ["unit", "asan", "htmlui", "mcp", "smoke", "windows-editor-tests"]
        body = self.render(reports, lanes, advisory=advisory)
        self.assertIn(f"CI passed on `3f2c1ab`: {len(names)} jobs", body.splitlines()[1])
        self.assertNotIn("No report from", body)
        self.assertNotIn("editor-tests", body)
        self.assertIn("- unit: skipped (the merge queue: advisory \\(ADVISORY\\_LANES\\)", body)
        # a blocking failure removes the PR, with the advisory lanes still expected of nobody
        for old in self.reports.glob("*.json"):
            old.unlink()
        failed = lane_report("linux", "failure", failures=[failure("editor/App.cpp:3: error: x", "build")])
        body = self.render([r for r in reports if r["lane"] != "linux"] + [failed], lanes, advisory=advisory,
                           prefix="Removed from the merge queue:")
        self.assertIn(f"Removed from the merge queue: ❌ CI failed on `3f2c1ab` — 1 of {len(names)} jobs", body.splitlines()[1])
        self.assertNotIn("No report from", body)
        self.assertIn("unit (skipped: the merge queue", body)

    def test_the_push_expects_the_editor_tests_unless_it_builds_only(self):
        names = ["changes", "linux", "unit", "asan", "htmlui", "smoke", "web", "android", "macos", "ios", "mcp-1", "mcp-2"]
        legs = [f"windows-{p}" for p in report.WINDOWS_PARTS]
        reports = [lane_report(n, ran=5 if n in ("unit", "asan", "htmlui", "mcp-1", "mcp-2") else 0) for n in names + legs]
        lanes = dict(lanes_json(lint=(False, "push to main")), event="push", build_only=[])
        body = self.render(reports, lanes)
        self.assertIn("No report from: windows (editor-tests)", body)
        for old in self.reports.glob("*.json"):
            old.unlink()
        for plan in (dict(lanes, build_only=["unit", "htmlui", "windows-editor-tests"]),
                     {k: v for k, v in lanes.items() if k != "build_only"}):    # (a plan from before build_only)
            body = self.render(reports, plan)
            self.assertNotIn("No report from", body)
            self.assertNotIn("editor-tests", body)

    def test_a_skipped_windows_lane_has_no_legs(self):
        names = ["changes", "lint", "linux", "unit", "asan", "htmlui", "smoke", "web", "android", "macos", "ios", "mcp-1", "mcp-2"]
        reports = [lane_report(n, ran=5 if n in ("unit", "asan", "htmlui", "mcp-1", "mcp-2") else 0) for n in names]
        body = self.render(reports, lanes_json(windows=(False, "no Windows change")))
        self.assertIn(f"{len(names)} jobs", body.splitlines()[1])
        self.assertIn("- windows: skipped (no Windows change)", body)
        self.assertNotIn("No report from", body)


class LaneNameTest(unittest.TestCase):
    def test_matrix_jobs_name_their_lane(self):
        # the unit matrix (one job per test binary) and the MCP shards report under their lane
        self.assertEqual((report.lane_label("unit-core", []), report.lane_base("unit-core")), ("unit (core)", "unit"))
        self.assertEqual((report.lane_label("unit-editor", []), report.lane_base("unit-editor")), ("unit (editor)", "unit"))
        self.assertEqual((report.lane_label("mcp-2", ["1", "2"]), report.lane_base("mcp-2")), ("mcp (2/2)", "mcp"))
        self.assertEqual((report.lane_label("unit", []), report.lane_base("unit")), ("unit", "unit"))

    def test_editor_parts_name_their_lane(self):
        # the editor tests run in two jobs (tools/ci/plan_lanes.py UNIT_PARTS), each its own report
        jobs = ["core", "editor-1", "editor-2"]
        self.assertEqual((report.lane_label("unit-editor-2", [], jobs), report.lane_base("unit-editor-2")),
                         ("unit (editor 2/2)", "unit"))
        self.assertEqual(report.lane_label("unit-core", [], jobs), "unit (core)")
        self.assertEqual(report.lane_jobs("unit", [], jobs), ["unit-core", "unit-editor-1", "unit-editor-2"])
        self.assertEqual(report.lane_jobs("unit", []), ["unit"])

    def test_core_and_htmlui_halves_name_their_lane(self):
        # the core tests in two parts (UNIT_PARTS), the HTML UI tests in two shards (HTMLUI_PARTS)
        jobs = ["core-1", "core-2", "editor-1", "editor-2"]
        self.assertEqual((report.lane_label("unit-core-1", [], jobs), report.lane_base("unit-core-1")),
                         ("unit (core 1/2)", "unit"))
        self.assertEqual((report.lane_label("htmlui-2", []), report.lane_base("htmlui-2")), ("htmlui (2)", "htmlui"))
        self.assertEqual((report.lane_label("htmlui", []), report.lane_base("htmlui")), ("htmlui", "htmlui"))
        self.assertEqual(report.lane_jobs("htmlui", [], htmlui_jobs=["htmlui-1", "htmlui-2"]), ["htmlui-1", "htmlui-2"])
        self.assertEqual(report.lane_jobs("htmlui", []), ["htmlui"])
        # the nightly's HTML UI lanes are lanes of their own
        for nightly in ("htmlui-vulkan", "htmlui-asan"):
            self.assertEqual(report.lane_base(nightly), nightly)

    def test_asan_jobs_name_their_lane(self):
        # one asan job per test binary (tools/ci/plan_lanes.py asan_jobs), each its own report
        self.assertEqual((report.lane_label("asan-core", []), report.lane_base("asan-core")), ("asan (core)", "asan"))
        self.assertEqual((report.lane_label("asan-editor", []), report.lane_base("asan-editor")), ("asan (editor)", "asan"))
        self.assertEqual(report.lane_jobs("asan", [], asan_jobs=["core", "editor"]), ["asan-core", "asan-editor"])
        self.assertEqual(report.lane_jobs("asan", []), ["asan"])
        # the nightly's ASan jobs are lanes of their own, not parts of asan
        for nightly in ("asan-gpu-slow", "htmlui-asan"):
            self.assertEqual((report.lane_label(nightly, []), report.lane_base(nightly)), (nightly, nightly))


class UnitJobsTest(unittest.TestCase):
    RUN = "https://github.com/o/r/actions/runs/812"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="unit-jobs-")
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def lanes(self, **extra):
        path = self.dir / "lanes.json"
        path.write_text(json.dumps(dict(lanes_json(), **extra)))
        return report.load_lanes(path)

    def test_load_lanes_reads_the_unit_jobs(self):
        self.assertEqual(self.lanes(unit_jobs=["core", "editor-1", "editor-2"])["unit_jobs"], ["core", "editor-1", "editor-2"])
        # not a job name: dropped (lanes.json is untrusted)
        self.assertEqual(self.lanes(unit_jobs=["core", "../x", 3, "editor-1"])["unit_jobs"], ["core", "editor-1"])
        # a plan from before the editor's parts: a job per planned binary
        self.assertEqual(self.lanes(unit_run={"core": True, "editor": True})["unit_jobs"], ["core", "editor"])
        self.assertEqual(self.lanes()["unit_jobs"], [])

    def test_load_lanes_reads_the_htmlui_jobs(self):
        self.assertEqual(self.lanes(htmlui_jobs=["htmlui-1", "htmlui-2"])["htmlui_jobs"], ["htmlui-1", "htmlui-2"])
        # not a job name: dropped (lanes.json is untrusted); a plan from before the shards: one job
        self.assertEqual(self.lanes(htmlui_jobs=["htmlui-1", "../x", 3, "unit-core"])["htmlui_jobs"], ["htmlui-1"])
        self.assertEqual(self.lanes()["htmlui_jobs"], [])

    def test_load_lanes_reads_what_the_queue_left_out(self):
        lanes = self.lanes(advisory_off=["unit", "windows-editor-tests", "../x", 3], build_only=["windows-editor-tests"])
        self.assertEqual((lanes["advisory_off"], lanes["build_only"]), (["unit", "windows-editor-tests"], ["windows-editor-tests"]))
        self.assertEqual((self.lanes()["advisory_off"], self.lanes()["build_only"]), ([], []))

    def test_load_lanes_reads_the_asan_jobs(self):
        self.assertEqual(self.lanes(asan_jobs=["core", "editor"])["asan_jobs"], ["core", "editor"])
        # not a job name: dropped (lanes.json is untrusted)
        self.assertEqual(self.lanes(asan_jobs=["core", "editor-1", "../x", 3])["asan_jobs"], ["core"])
        # a plan from before the split: one asan job
        self.assertEqual(self.lanes()["asan_jobs"], [])

    def test_a_missing_asan_job_is_reported(self):
        reports_dir = self.dir / "reports"
        reports_dir.mkdir()
        names = ["changes", "lint", "linux", "unit", "smoke", "web", "android", "macos", "ios", "mcp-1", "mcp-2", "asan-core"]
        names += [f"windows-{p}" for p in report.WINDOWS_PARTS] + list(report.TEST_REPORTS)
        for n in names:
            r = lane_report(n, ran=7 if n.startswith(("unit", "mcp", "asan")) or n in report.TEST_REPORTS else 0)
            (reports_dir / f"{n}.json").write_text(json.dumps(r))
        lanes = self.lanes(asan_jobs=["core", "editor"])
        lanes["lanes"]["htmlui"] = {"run": False, "why": "no HTML UI change"}
        body = report.render(report.load_reports(reports_dir), lanes, self.RUN, "3f2c1ab" + "0" * 33, [])
        self.assertIn("No report from: asan (editor)", body)
        self.assertIn("asan (core): passed, 7 tests", body)
        self.assertNotIn("- asan:", body)

    def test_a_missing_part_is_reported(self):
        reports_dir = self.dir / "reports"
        reports_dir.mkdir()
        names = ["changes", "lint", "linux", "asan", "smoke", "web", "android", "macos", "ios", "mcp-1", "mcp-2",
                 "unit-core", "unit-editor-1"]
        names += [f"windows-{p}" for p in report.WINDOWS_PARTS] + list(report.TEST_REPORTS)
        for n in names:
            r = lane_report(n, ran=7 if n.startswith(("unit", "mcp", "asan")) or n in report.TEST_REPORTS else 0)
            (reports_dir / f"{n}.json").write_text(json.dumps(r))
        lanes = self.lanes(unit_jobs=["core", "editor-1", "editor-2"])
        lanes["lanes"]["htmlui"] = {"run": False, "why": "no HTML UI change"}
        body = report.render(report.load_reports(reports_dir), lanes, self.RUN, "3f2c1ab" + "0" * 33, [])
        self.assertIn("No report from: unit (editor 2/2)", body)
        self.assertIn("unit (editor 1/2): passed, 7 tests", body)
        self.assertNotIn("- unit:", body)

    def test_a_missing_htmlui_shard_is_reported(self):
        reports_dir = self.dir / "reports"
        reports_dir.mkdir()
        names = ["changes", "lint", "linux", "unit", "asan", "smoke", "web", "android", "macos", "ios", "mcp-1", "mcp-2", "htmlui-1"]
        names += [f"windows-{p}" for p in report.WINDOWS_PARTS] + list(report.TEST_REPORTS)
        for n in names:
            r = lane_report(n, ran=7 if n.startswith(("unit", "mcp", "asan", "htmlui")) or n in report.TEST_REPORTS else 0)
            (reports_dir / f"{n}.json").write_text(json.dumps(r))
        lanes = self.lanes(htmlui_jobs=["htmlui-1", "htmlui-2"])
        body = report.render(report.load_reports(reports_dir), lanes, self.RUN, "3f2c1ab" + "0" * 33, [])
        self.assertIn("No report from: htmlui (2)", body)
        self.assertIn("htmlui (1): passed, 7 tests", body)
        self.assertNotIn("- htmlui:", body)


class GhTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="fake-gh-")
        self.dir = Path(self.tmp.name)
        gh = self.dir / "bin" / "gh"
        gh.parent.mkdir()
        gh.write_text(FAKE_GH.replace("#!/usr/bin/env python3", "#!" + sys.executable))
        gh.chmod(gh.stat().st_mode | stat.S_IEXEC)
        self.log = self.dir / "calls.jsonl"
        self.responses = self.dir / "responses.json"
        self.body = self.dir / "comment.md"
        self.body.write_text("<!-- jasper-ci-report -->\n❌ CI failed\n")
        self.env = dict(os.environ, PATH=f"{gh.parent}{os.pathsep}{os.environ['PATH']}", FAKE_GH_LOG=str(self.log),
                        FAKE_GH_RESPONSES=str(self.responses), GITHUB_REPOSITORY="o/r", GH_TOKEN="x")

    def tearDown(self):
        self.tmp.cleanup()

    def run_report(self, responses, *args):
        self.responses.write_text(json.dumps(responses))
        p = subprocess.run([sys.executable, str(HERE / "report.py"), *args], env=self.env, capture_output=True, text=True)
        calls = [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []
        return p, calls

    def test_post_creates(self):
        p, calls = self.run_report([["/comments?per_page=100", "", 0]], "post", "--pr", "7", "--body", str(self.body))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(calls[0]["args"][:3], ["api", "--paginate", "repos/o/r/issues/7/comments?per_page=100"])
        self.assertIn('"github-actions[bot]"', " ".join(calls[0]["args"]))
        self.assertEqual(calls[1]["args"], ["api", "--method", "POST", "repos/o/r/issues/7/comments", "--input", calls[1]["args"][-1]])
        self.assertEqual(json.loads(calls[1]["--input"]), {"body": self.body.read_text()})

    def test_post_updates_the_marked_comment(self):
        p, calls = self.run_report([["/comments?per_page=100", "1234\n5678\n", 0]], "post", "--pr", "7", "--body", str(self.body))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(len(calls), 2)
        self.assertEqual(calls[1]["args"][:4], ["api", "--method", "PATCH", "repos/o/r/issues/comments/1234"])

    def test_post_from_queue_ref_and_fork_head(self):
        p, calls = self.run_report([["/comments?per_page=100", "", 0]], "post", "--pr-from-ref",
                                   "gh-readonly-queue/main/pr-42-0123456789abcdef0123456789abcdef01234567",
                                   "--body", str(self.body))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("repos/o/r/issues/42/comments", calls[-1]["args"])
        self.log.unlink()
        sha = "c" * 40
        p, calls = self.run_report([["pulls?state=open", "9\n", 0], ["/comments?per_page=100", "", 0]], "post",
                                   "--head-sha", sha, "--head-label", "forker:feature/x y", "--body", str(self.body))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("repos/o/r/pulls?state=open&head=forker%3Afeature%2Fx%20y&per_page=100", calls[0]["args"])
        self.assertIn(f'"{sha}"', " ".join(calls[0]["args"]))
        self.assertIn("repos/o/r/issues/9/comments", calls[-1]["args"])

    def test_post_no_matching_fork_pr_posts_nothing(self):
        p, calls = self.run_report([["pulls?state=open", "", 0]], "post", "--head-sha", "c" * 40, "--head-label", "f:b",
                                   "--body", str(self.body))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(len(calls), 1)
        self.assertIn("no open pull request", p.stdout)

    def test_issue_creates_with_label(self):
        p, calls = self.run_report([["label create", "", 1], ["issue list", "", 0]], "issue", "--label", "ci-red",
                                   "--title", "main is red", "--body", str(self.body))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(calls[0]["args"][:3], ["label", "create", "ci-red"])
        self.assertEqual(calls[1]["args"], ["issue", "list", "--repo", "o/r", "--label", "ci-red", "--state", "open",
                                            "--limit", "1", "--json", "number", "--jq", ".[0].number // empty"])
        self.assertEqual(calls[2]["args"][:2], ["issue", "create"])
        self.assertIn("main is red", calls[2]["args"])
        self.assertEqual(calls[2]["--body-file"], self.body.read_text())

    def test_issue_comments_and_links_the_pr(self):
        p, calls = self.run_report([["label create", "", 0], ["issue list", "31\n", 0], ["/pulls", "12\n", 0]],
                                   "issue", "--label", "nightly", "--title", "Nightly failures", "--body", str(self.body),
                                   "--commit", "d" * 40)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(calls[2]["args"][:3], ["issue", "comment", "31"])
        self.assertEqual(calls[3]["args"][:2], ["api", f"repos/o/r/commits/{'d' * 40}/pulls"])
        self.assertEqual(calls[4]["args"][:3], ["pr", "comment", "12"])
        self.assertIn("issues/31", " ".join(calls[4]["args"]))

    def test_issue_closes_when_green(self):
        p, calls = self.run_report([["issue list", "44\n", 0]], "issue", "--label", "advisory-red", "--close",
                                   "--body", str(self.body))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(calls[0]["args"][:7], ["issue", "list", "--repo", "o/r", "--label", "advisory-red", "--state"])
        self.assertEqual(calls[1]["args"][:3], ["issue", "comment", "44"])
        self.assertEqual(calls[1]["--body-file"], self.body.read_text())
        self.assertEqual(calls[2]["args"], ["issue", "close", "44", "--repo", "o/r"])
        self.assertEqual(len(calls), 3)
        # none open: nothing to close, and no label made for it
        self.log.unlink()
        p, calls = self.run_report([["issue list", "", 0]], "issue", "--label", "advisory-red", "--close", "--body", str(self.body))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual([c["args"][:2] for c in calls], [["issue", "list"]])
        self.assertIn("no open advisory-red issue", p.stdout)
        # opening one needs a title
        p, calls = self.run_report([], "issue", "--label", "advisory-red", "--body", str(self.body))
        self.assertEqual(p.returncode, 2)
        self.assertIn("--title", p.stderr)

    def test_issue_label_is_checked(self):
        p, calls = self.run_report([], "issue", "--label", "bug", "--title", "t", "--body", str(self.body))
        self.assertEqual(p.returncode, 2)
        self.assertIn("invalid choice: 'bug'", p.stderr)
        self.assertEqual(calls, [])


def workflow_step(workflow: str, job: str, needle: str) -> tuple[str, str]:
    """The job's text up to its steps, and the text of its step whose text holds needle."""
    text = (HERE.parent.parent / ".github" / "workflows" / workflow).read_text()
    start = text.index(f"\n  {job}:\n")
    end = text.find("\n  ", start + 1)
    while end != -1 and text[end + 3] == " ":
        end = text.find("\n  ", end + 1)
    block = text[start:end if end != -1 else None]
    head, steps = block.split("\n    steps:\n", 1)
    found = [s for s in steps.split("\n      - ") if needle in s]
    if len(found) != 1:
        raise AssertionError(f"{workflow} {job}: {len(found)} steps hold {needle!r}")
    return head, found[0]


class IssueWiringTest(unittest.TestCase):
    """The workflows' issue steps: a red run opens or comments on the issue, a green one closes it. Each step's
    run script, run by bash with GREEN as its env expression would set it, against the fake gh."""
    setUp, tearDown = GhTest.setUp, GhTest.tearDown

    def run_step(self, step: str, green: bool, responses, files=None):
        script = textwrap.dedent(step.split("run: |\n", 1)[1])
        work = self.dir / "work"
        shutil.rmtree(work, ignore_errors=True)
        (work / "tools").mkdir(parents=True)
        (work / "tools" / "ci").symlink_to(HERE)
        for name, text in {"comment.md": "red\n", "build/comment.md": "red\n", **(files or {})}.items():
            (work / name).parent.mkdir(parents=True, exist_ok=True)
            (work / name).write_text(text)
        self.responses.write_text(json.dumps(responses))
        self.log.unlink(missing_ok=True)
        env = dict(self.env, GREEN="true" if green else "false", GITHUB_SHA="e" * 40,
                   RUN_URL="https://github.com/o/r/actions/runs/99")
        p = subprocess.run(["bash", "-eo", "pipefail", "-c", script], cwd=work, env=env, capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        calls = [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []
        return [c["args"] for c in calls], calls

    def test_a_green_push_to_main_closes_the_ci_red_issue(self):
        head, step = workflow_step("ci.yml", "report", "--label ci-red")
        self.assertIn("issues: write", head)
        self.assertIn("if: github.event_name == 'push'\n", step)
        self.assertIn("GREEN: ${{ needs.check.result == 'success' }}", step)
        plan = {"plan/lanes.json": json.dumps({"superseded_by": None})}
        # red: open or comment, and link it on the PR that landed the commit (as before)
        args, _ = self.run_step(step, False, [["issue list", "42\n", 0], ["/pulls", "12\n", 0]], plan)
        self.assertEqual([a[:2] for a in args if a[0] != "label"],
                         [["issue", "list"], ["issue", "comment"], ["api", f"repos/o/r/commits/{'e' * 40}/pulls"], ["pr", "comment"]])
        # green: a comment linking the run, then closed
        args, calls = self.run_step(step, True, [["issue list", "42\n", 0]], plan)
        self.assertEqual([a[:3] for a in args], [["issue", "list", "--repo"], ["issue", "comment", "42"], ["issue", "close", "42"]])
        self.assertIn("https://github.com/o/r/actions/runs/99", calls[1]["--body-file"])
        self.assertIn("`eeeeeee`", calls[1]["--body-file"])
        # green, none open: nothing to close
        args, _ = self.run_step(step, True, [["issue list", "", 0]], plan)
        self.assertEqual([a[:2] for a in args], [["issue", "list"]])
        # green but superseded by a newer push: it built nothing, so it closes nothing
        args, _ = self.run_step(step, True, [["issue list", "42\n", 0]],
                                {"plan/lanes.json": json.dumps({"superseded_by": "f" * 40})})
        self.assertEqual(args, [])

    def test_a_green_nightly_closes_the_nightly_issue(self):
        head, step = workflow_step("nightly.yml", "report", "--label nightly")
        self.assertIn("issues: write", head)
        # the job runs on a green run of main too, not only on a failure; never on one decide skipped
        cond = " ".join(head.split("\n    if: >-\n", 1)[1].split("\n    runs-on:", 1)[0].split())
        self.assertEqual(cond, "${{ always() && !inputs.dry_run && (contains(needs.*.result, 'failure') "
                               "|| contains(needs.*.result, 'cancelled') "
                               "|| github.ref == 'refs/heads/main' && needs.decide.outputs.skip != 'true') }}")
        self.assertIn("GREEN: ${{ !contains(needs.*.result, 'failure') && !contains(needs.*.result, 'cancelled') }}", step)
        self.assertIn("RUN_URL: ${{ github.server_url }}/${{ github.repository }}/actions/runs/${{ github.run_id }}", step)
        args, calls = self.run_step(step, False, [["issue list", "36\n", 0]])
        self.assertEqual([a[:3] for a in args if a[0] != "label"], [["issue", "list", "--repo"], ["issue", "comment", "36"]])
        self.assertTrue(calls[-1]["--body-file"].endswith("\nred\n"))
        args, calls = self.run_step(step, True, [["issue list", "36\n", 0]])
        self.assertEqual([a[:3] for a in args], [["issue", "list", "--repo"], ["issue", "comment", "36"], ["issue", "close", "36"]])
        self.assertIn("is green: https://github.com/o/r/actions/runs/99", calls[1]["--body-file"])
        args, _ = self.run_step(step, True, [["issue list", "", 0]])
        self.assertEqual([a[:2] for a in args], [["issue", "list"]])


class NightlyTimeTest(unittest.TestCase):
    """The nightly's test-time section (run 47977589788): the tests PR and merge-queue shards never run are
    counted in a line, not listed against the PR caps"""

    def test_the_section_lists_the_ci_suite_and_counts_the_rest(self):
        fixture = json.loads((FIXTURES / "time" / "nightly-47977589788.json").read_text())
        with tempfile.TemporaryDirectory(prefix="nightly-time-") as tmp:
            tmp = Path(tmp)
            sources = tmp / "tests"
            sources.mkdir()
            names: dict[str, set[str]] = {}
            for tests in fixture["lanes"].values():
                for name in tests:
                    names.setdefault(name.split("::")[0], set()).add(name.split("::")[1])
            for file, tests in names.items():
                declared = fixture["files"][file]
                lines = ["import os", "CI = True" if declared["ci"] else 'CI_EXCLUDED = "long-running"']
                for test in sorted(tests):
                    gate = 'os.environ.get("JASPER_SLOW_BUILD")' if test in declared["slow"] else "None"
                    lines += [f"async def {test}(ed):", f"    return {gate}"]
                (sources / file).write_text("\n".join(lines) + "\n")
            tb = report.time_budget()
            tb.load_budget = lambda path=None: fixture["budget"]
            tb.MCP_TESTS = sources
            reports = {}
            with mock.patch.object(report, "time_budget", lambda: tb):
                for lane, tests in fixture["lanes"].items():
                    results = tmp / lane
                    results.mkdir()
                    (results / "mcp.json").write_text(json.dumps(
                        {"results": [{"name": n, "status": "pass", "seconds": t} for n, t in tests.items()]}))
                    env = {"JASPER_CI_STATUS": "success", "JASPER_CI_REPRO": f"tools/ci/mcp_shard.sh {lane[4:]} build/ci-plan"}
                    reports[lane] = report.sanitise_report(report.collect(lane, results, results / "out" / f"{lane}.json", env=env))
                section = "\n".join(report.time_section(reports, lambda n: n))
        listed = [line for line in section.splitlines() if line.startswith("- ")]
        self.assertEqual(listed, ["- test `test_cpp_reload.py::test_cpp_reload_keeps_state`: 423 s, budget 95 s"])
        for noise in ("test_build.py", "test_html_ui_examples.py", "test_shader_library.py", "test_post_fx_golden.py"):
            self.assertNotIn(noise, section)
        self.assertIn("183 tests (6,131 s) of files outside the CI suite", section)
        self.assertIn("40 tests (3,871 s) that build a real game", section)


if __name__ == "__main__":
    unittest.main()
