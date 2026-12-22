#!/usr/bin/env python3
"""Unit tests of tools/ci/time_budget.py and its use by tools/ci/report.py
(python3 -I tools/ci/test_time_budget.py). Fixtures are written by the tests themselves, except
fixtures/report/time/nightly-47977589788.json and fixtures/report/time/heap-check-shard/ (tools/ci/test_report.py
says where they come from)."""

from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import shutil
import tempfile
import textwrap
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
NIGHTLY = HERE / "fixtures" / "report" / "time" / "nightly-47977589788.json"
HEAP_SHARD = HERE / "fixtures" / "report" / "time" / "heap-check-shard"


def load(name: str, file: str):
    spec = importlib.util.spec_from_file_location(name, HERE / file)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


ttb = load("ci_time_budget", "time_budget.py")
report = load("ci_report_for_budget", "report.py")

BUDGET = {
    "tolerance": 1.5,
    "suites": {
        "core": {"test_cap": 10, "total": 100},
        "editor": {"test_cap": 5, "total": 50},
        "mcp": {"test_cap": 60, "file_cap": 120},
    },
    "tests": {
        "core": {"Slow.Big": {"seconds": 40, "reason": "renders every variant"}},
        "mcp": {"test_a.py::test_long": {"seconds": 100, "reason": "a whole library"}},
    },
    "files": {"mcp": {"test_a.py": {"seconds": 200, "reason": "one editor for the library"}}},
}


def gtest_xml(path: Path, cases: dict[str, float], disabled: tuple = ()) -> Path:
    rows = []
    for name, seconds in cases.items():
        suite, test = name.split(".")
        rows.append(f'<testsuite name="{suite}"><testcase name="{test}" classname="{suite}" status="run" result="completed" '
                    f'time="{seconds}"/></testsuite>')
    for name in disabled:
        suite, test = name.split(".")
        rows.append(f'<testsuite name="{suite}"><testcase name="{test}" classname="{suite}" status="notrun" result="suppressed" '
                    f'time="0"/></testsuite>')
    path.write_text('<?xml version="1.0"?><testsuites>' + "".join(rows) + "</testsuites>")
    return path


def mcp_json(path: Path, results: dict[str, tuple[str, float]]) -> Path:
    path.write_text(json.dumps({"results": [{"name": n, "status": s, "seconds": t} for n, (s, t) in results.items()]}))
    return path


class Measure(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def test_suite_follows_the_lane(self):
        self.assertEqual(ttb.suite_of("unit-core"), "core")
        self.assertEqual(ttb.suite_of("unit-editor-2"), "editor")
        self.assertEqual(ttb.suite_of("htmlui"), "htmlui")
        # the core and HTML UI halves (unit-core-<k>, htmlui-<k>); not the nightly's HTML UI lanes
        self.assertEqual(ttb.suite_of("unit-core-2"), "core")
        self.assertEqual(ttb.suite_of("htmlui-1"), "htmlui")
        self.assertIsNone(ttb.suite_of("htmlui-asan"))
        self.assertEqual(ttb.suite_of("mcp-7"), "mcp")
        self.assertEqual(ttb.suite_of("mcp"), "mcp")
        # sanitizer and platform lanes run the same tests slower: no budget of theirs
        self.assertIsNone(ttb.suite_of("asan-core"))
        self.assertIsNone(ttb.suite_of("windows-editor-tests"))

    def test_gtest_times_leave_out_disabled_tests(self):
        xml = gtest_xml(self.tmp / "core.xml", {"Math.Add": 0.5, "Slow.Big": 30.0}, disabled=("Math.DISABLED_Old",))
        self.assertEqual(ttb.measure([xml]), {"Math.Add": 0.5, "Slow.Big": 30.0})

    def test_ctest_times_are_named_by_the_test(self):
        # ctest --output-junit (tools/build.sh UNIT_CTEST): its suite is the build's name, not part of the test's
        xml = self.tmp / "core-ctest.xml"
        xml.write_text('<?xml version="1.0" encoding="UTF-8"?>\n<testsuite name="Linux-c++" tests="3">'
                       '<testcase name="native-crash-reports" classname="native-crash-reports" time="41.5" status="run"/>'
                       '<testcase name="crash.symbolicate" classname="crash.symbolicate" time="0" status="notrun">'
                       '<skipped message="Not Run"/></testcase>'
                       '<testcase name="native-crash-journal" classname="native-crash-journal" time="2" status="fail">'
                       '<failure message="Failed"/></testcase></testsuite>')
        self.assertEqual(ttb.measure([xml]), {"native-crash-reports": 41.5, "native-crash-journal": 2.0})

    def test_mcp_times_leave_out_skips(self):
        js = mcp_json(self.tmp / "mcp.json", {"test_a.py::test_x": ("pass", 2.0), "test_a.py::test_y": ("skip", 0.0),
                                               "test_b.py::test_z": ("fail", 9.0)})
        # the per-test seconds file of the same run is no second source
        (self.tmp / "mcp-test-seconds.json").write_text(json.dumps({"test_a.py::test_x": 2.0}))
        self.assertEqual(ttb.measure([js, self.tmp / "mcp-test-seconds.json"]), {"test_a.py::test_x": 2.0, "test_b.py::test_z": 9.0})


class Check(unittest.TestCase):
    def test_under_every_cap_is_quiet(self):
        self.assertEqual(ttb.check(BUDGET, "core", {"Math.Add": 9.0, "Slow.Big": 59.0}), [])

    def test_a_new_test_over_the_cap_is_named_with_the_way_out(self):
        over = ttb.check(BUDGET, "core", {"Math.Add": 11.0})
        self.assertEqual([(f["kind"], f["name"], f["seconds"], f["budget"]) for f in over], [("test", "Math.Add", 11.0, 10)])

    def test_a_recorded_test_may_grow_by_the_tolerance_only(self):
        self.assertEqual(ttb.check(BUDGET, "core", {"Slow.Big": 60.0}), [])
        over = ttb.check(BUDGET, "core", {"Slow.Big": 61.0})
        self.assertEqual([(f["name"], f["budget"]) for f in over], [("Slow.Big", 40)])

    def test_mcp_files_have_a_cap_of_their_own(self):
        # three quick tests of one file over its cap together
        over = ttb.check(BUDGET, "mcp", {"test_b.py::test_1": 50.0, "test_b.py::test_2": 50.0, "test_b.py::test_3": 50.0})
        self.assertEqual([(f["kind"], f["name"], f["seconds"]) for f in over], [("file", "test_b.py", 150.0)])
        self.assertEqual(ttb.check(BUDGET, "mcp", {"test_a.py::test_long": 140.0, "test_a.py::test_x": 50.0}), [])

    def test_totals_count_only_complete_runs(self):
        # A partial editor run invalidates its suite total even when the complete part alone exceeded the cap.
        lanes = [{"suite": "core", "seconds": 160, "complete": True},
                 {"suite": "editor", "seconds": 80, "complete": True},
                 {"suite": "editor", "seconds": 40, "complete": False}]
        over = ttb.check_totals(BUDGET, lanes)
        self.assertEqual([(f["kind"], f["name"], f["seconds"], f["budget"]) for f in over], [("total", "core", 160, 100)])

    def test_the_editor_parts_add_up_to_its_total(self):
        lanes = [{"suite": "editor", "seconds": 40, "complete": True}, {"suite": "editor", "seconds": 40, "complete": True}]
        self.assertEqual([(f["name"], f["seconds"]) for f in ttb.check_totals(BUDGET, lanes)], [("editor", 80)])

    def test_the_message_says_how_to_raise_a_budget_with_a_reason(self):
        text = "\n".join(ttb.render(ttb.check(BUDGET, "core", {"Math.Add": 11.0}), "core"))
        self.assertIn("Math.Add", text)
        self.assertIn("tools/ci/time_budget.py allow core Math.Add 11", text)
        self.assertIn("--reason", text)


def test_files(directory: Path, files: dict[str, str]) -> Path:
    directory.mkdir(parents=True, exist_ok=True)
    for name, text in files.items():
        (directory / name).write_text(textwrap.dedent(text))
    return directory


def nightly_tests(fixture: dict, directory: Path) -> Path:
    """The fixture's MCP files as they were declared: CI = True or not, and a JASPER_SLOW_BUILD gate in
    the tests that had one"""
    tests: dict[str, set[str]] = {}
    for lane in fixture["lanes"].values():
        for name in lane:
            file, test = name.split("::")
            tests.setdefault(file, set()).add(test)
    files = {}
    for file, names in tests.items():
        declared = fixture["files"][file]
        lines = ["import os", "", "CI = True" if declared["ci"] else 'CI_EXCLUDED = "long-running"', ""]
        for test in sorted(names):
            lines += [f"async def {test}(ed):",
                      '    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):\n        return' if test in declared["slow"]
                      else "    pass", ""]
        files[file] = "\n".join(lines)
    return test_files(directory, files)


class NotJudged(unittest.TestCase):
    """The MCP tests PR and merge-queue shards never run have no PR budget unless an entry names them"""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.tests = test_files(self.tmp / "tests", {
            "test_long.py": """\
                CI_EXCLUDED = "long-running (about an hour); in the nightly"

                async def test_golden(ed):
                    pass
                """,
            "test_export.py": """\
                \"\"\"Set JASPER_SLOW_BUILD=1 to build the players.\"\"\"
                import os

                CI = True
                SLOW_BUILD = os.environ.get("JASPER_SLOW_BUILD", "") not in ("", "0")

                def _slow():
                    return os.environ.get("JASPER_SLOW_BUILD") == "1"

                def _needs_player():
                    if not _slow():
                        raise RuntimeError("skip")

                async def test_inline(ed):
                    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
                        return

                async def test_constant(ed):
                    if not SLOW_BUILD:
                        return

                async def test_helper_of_a_helper(ed):
                    _needs_player()

                async def test_quick(ed):
                    \"\"\"Not the JASPER_SLOW_BUILD=1 build: its docstring only names it.\"\"\"
                """,
        })

    def test_files_outside_the_ci_suite_and_game_builds_are_named_with_why(self):
        names = ["test_long.py::test_golden", "test_export.py::test_inline", "test_export.py::test_constant",
                 "test_export.py::test_helper_of_a_helper", "test_export.py::test_quick", "test_gone.py::test_x"]
        self.assertEqual(ttb.not_judged(names, self.tests), {
            "test_long.py::test_golden": "not_in_ci", "test_export.py::test_inline": "slow_build",
            "test_export.py::test_constant": "slow_build", "test_export.py::test_helper_of_a_helper": "slow_build"})
        # no sources (the report job checks out tools/ci only): nothing is left out
        self.assertEqual(ttb.not_judged(names, self.tmp / "none"), {})

    def test_a_file_runs_in_pr_shards_when_one_of_its_tests_does(self):
        # (tools/check_changed.py's quick sample of common code takes only those)
        export = (self.tests / "test_export.py").read_text()
        self.assertTrue(ttb.runs_in_pr_shards(export))                                    # test_quick
        only_slow = export.replace("async def test_quick(ed):", "def _quick(ed):")
        self.assertFalse(ttb.runs_in_pr_shards(only_slow))
        self.assertFalse(ttb.runs_in_pr_shards((self.tests / "test_long.py").read_text()))   # not in the CI suite
        self.assertFalse(ttb.runs_in_pr_shards("CI = True\nasync def test_x(ed:\n"))      # unparsable

    def test_they_take_no_cap_but_an_entry_of_their_own_still_budgets_one(self):
        tests = {"test_long.py::test_golden": 900.0, "test_export.py::test_inline": 700.0, "test_a.py::test_long": 260.0}
        exempt = {"test_long.py::test_golden": "not_in_ci", "test_export.py::test_inline": "slow_build",
                  "test_a.py::test_long": "slow_build"}
        over = ttb.check(BUDGET, "mcp", tests, exempt)
        self.assertEqual([(f["kind"], f["name"], f["budget"]) for f in over], [("test", "test_a.py::test_long", 100)])

    def test_a_files_cap_counts_its_judged_tests_only(self):
        tests = {"test_export.py::test_inline": 700.0, "test_export.py::test_quick": 59.0}
        self.assertEqual(ttb.check(BUDGET, "mcp", tests, {"test_export.py::test_inline": "slow_build"}), [])
        tests["test_export.py::test_constant"] = 59.0
        tests["test_export.py::test_helper_of_a_helper"] = 10.0
        over = ttb.check(BUDGET, "mcp", tests, {"test_export.py::test_inline": "slow_build"})
        self.assertEqual([(f["kind"], f["name"], f["seconds"]) for f in over], [("file", "test_export.py", 128.0)])

    def test_a_shard_that_ran_them_gives_the_caps_the_tolerance(self):
        # a nightly shard (it ran what PR shards never run) is loaded by those: a CI-suite test there may take
        # its cap times the tolerance, as an entry may; in a PR shard the cap holds
        results = self.tmp / "results"
        results.mkdir()
        js = mcp_json(results / "mcp.json", {"test_export.py::test_quick": ("pass", 85.0), "test_b.py::test_y": ("pass", 95.0)})
        pr = ttb.lane_summary("mcp-3", [js], "tools/ci/mcp_shard.sh 3 build/ci-plan", BUDGET, self.tests)
        self.assertEqual([f["name"] for f in pr["over"]], ["test_b.py::test_y", "test_export.py::test_quick"])
        self.assertNotIn("not_judged", pr)
        mcp_json(js, {"test_export.py::test_quick": ("pass", 85.0), "test_b.py::test_y": ("pass", 95.0),
                      "test_export.py::test_inline": ("pass", 700.0), "test_long.py::test_golden": ("fail", 30.4)})
        nightly = ttb.lane_summary("mcp-3", [js], "tools/ci/mcp_shard.sh 3 build/ci-plan", BUDGET, self.tests)
        self.assertEqual([f["name"] for f in nightly["over"]], ["test_b.py::test_y"])
        self.assertEqual(nightly["not_judged"], {"not_in_ci": {"tests": 1, "seconds": 30}, "slow_build": {"tests": 1, "seconds": 700}})

    def test_the_line_says_how_many_and_why(self):
        line = ttb.render_not_judged({"not_in_ci": {"tests": 183, "seconds": 6130.4}, "slow_build": {"tests": 40, "seconds": 3870}})
        self.assertIn("183 tests (6,130 s) of files outside the CI suite", line)
        self.assertIn("40 tests (3,870 s) that build a real game", line)
        self.assertIn("time-budget.json", line)
        self.assertEqual(ttb.render_not_judged({}), "")


class Nightly1208(unittest.TestCase):
    """The nightly of 2026-12-08 (run 47977589788): its budget section listed 27 findings in 8 shards, 24 of
    them tests PR shards never run (files outside the CI suite, game builds) against the PR caps; of the CI
    suite's three, one took over twice its budget"""

    def setUp(self):
        self.fixture = json.loads(NIGHTLY.read_text())
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.tests = nightly_tests(self.fixture, self.tmp / "tests")

    def test_without_the_rule_the_fixture_is_the_reports_section(self):
        found = sorted((f["kind"], f["name"]) for lane in self.fixture["lanes"].values()
                       for f in ttb.check(self.fixture["budget"], "mcp", lane))
        self.assertEqual(found, [
            ("file", "test_audio_module_compile.py"),
            ("file", "test_build.py"),
            ("file", "test_build_parity.py"),
            ("file", "test_compile_without_modules.py"),
            ("file", "test_html_ui_examples.py"),
            ("test", "test_audio_module_compile.py::test_a_compile_build_without_the_features_leaves_the_module_out"),
            ("test", "test_build.py::test_desktop_build_and_run"),
            ("test", "test_build_parity.py::test_compile_and_prebuilt_match"),
            ("test", "test_compile_without_modules.py::test_a_compile_build_that_needs_no_module_builds_and_runs"),
            ("test", "test_cpp_reload.py::test_cpp_reload_keeps_state"),
            ("test", "test_foliage_export.py::test_prebuilt_lite_player_draws_foliage"),
            ("test", "test_html_ui_effects_export.py::test_desktop_player_draws_the_effects"),
            ("test", "test_html_ui_examples.py::test_dialogue_play_golden"),
            ("test", "test_html_ui_examples.py::test_hud_play_golden"),
            ("test", "test_html_ui_examples.py::test_inventory_play_golden"),
            ("test", "test_html_ui_examples.py::test_loading_play_golden"),
            ("test", "test_html_ui_examples.py::test_main_menu_play_golden"),
            ("test", "test_html_ui_examples.py::test_quest_log_play_golden"),
            ("test", "test_html_ui_examples.py::test_settings_play_golden"),
            ("test", "test_html_ui_examples.py::test_shop_play_golden"),
            ("test", "test_html_ui_examples.py::test_video_menu_play_golden"),
            ("test", "test_html_ui_video_export.py::test_desktop_build_plays_the_video"),
            ("test", "test_hub.py::test_create_from_templates"),
            ("test", "test_physics_2d.py::test_exported_player_runs_the_car"),
            ("test", "test_post_fx_golden.py::test_cavity"),
            ("test", "test_shader_library.py::test_cli_library_matrix_all_backends"),
            ("test", "test_stochastic_tiling.py::test_lit_tiling_and_offset")])

    def test_only_the_ci_suite_test_over_twice_its_budget_is_left(self):
        found, not_judged = [], {}
        for lane, tests in self.fixture["lanes"].items():
            path = self.tmp / "mcp.json"
            mcp_json(path, {n: ("pass", s) for n, s in tests.items()})
            summary = ttb.lane_summary(lane, [path], f"tools/ci/mcp_shard.sh {lane[4:]} build/ci-plan", self.fixture["budget"], self.tests)
            found += [(lane, f["kind"], f["name"], f["seconds"], f["budget"]) for f in summary["over"]]
            for key, count in summary.get("not_judged", {}).items():
                tests_before, seconds_before = not_judged.get(key, (0, 0))
                not_judged[key] = (tests_before + count["tests"], seconds_before + count["seconds"])
        self.assertEqual(found, [("mcp-13", "test", "test_cpp_reload.py::test_cpp_reload_keeps_state", 423.3, 95)])
        self.assertEqual(not_judged, {"not_in_ci": (183, 6131), "slow_build": (40, 3871)})


class HeapCheckShard(unittest.TestCase):
    """A shard whose own record says its editors ran with glibc's heap checks (the nightly's) judges none of the
    tests PR and merge-queue shards run: test_check_pixel_art.py::test_cost took 288 s there against 28 s at
    normal speed, a cost per allocation no tolerance fits, and those shards judge it at normal speed. A
    nightly-only test is judged there against its own entry only."""

    COST = "test_check_pixel_art.py::test_cost"
    # (the committed entry when nightly 49708683653 flagged the test at 159 s: 75 s, times the tolerance)
    BUDGET = {"tolerance": 2.0, "suites": {"mcp": {"test_cap": 120, "file_cap": 600}},
              "tests": {"mcp": {COST: {"seconds": 75, "reason": "baseline"}}}}
    COMMAND = "JASPER_MCP_HEAP_CHECK=1 MCP_WEB_BUILD=1 tools/ci/mcp_shard.sh 8 build/ci-plan"
    WHY = "11 tests (319 s) of shards with heap checks on: `JASPER_MCP_HEAP_CHECK=1`, judged on PR/queue shards"

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.results = self.tmp / "results"
        shutil.copytree(HEAP_SHARD, self.results)
        self.record = self.results / "mcp-build-ids.txt"

    def without_heap_checks(self):
        lines = self.record.read_text().splitlines(keepends=True)
        self.record.write_text("".join(line for line in lines if not line.startswith("heap check:")))

    def summary(self) -> dict:
        return ttb.lane_summary("mcp-8", sorted(self.results.iterdir()), self.COMMAND, self.BUDGET, self.tmp / "none")

    def test_its_tests_are_counted_as_not_judged_with_why(self):
        summary = self.summary()
        self.assertEqual(summary["over"], [])
        self.assertEqual(summary["not_judged"], {"heap_check": {"tests": 11, "seconds": 319}})
        line = ttb.render_not_judged(summary["not_judged"])
        self.assertEqual(line, f"Not judged against the caps: {self.WHY}.")

    def test_the_same_results_without_the_record_are_over(self):
        self.without_heap_checks()
        summary = self.summary()
        self.assertEqual([(f["name"], f["seconds"], f["budget"]) for f in summary["over"]], [(self.COST, 288.0, 75)])
        self.assertNotIn("not_judged", summary)

    def test_check_reads_the_record_given(self):
        budget = self.tmp / "budget.json"
        budget.write_text(json.dumps(self.BUDGET))

        def check(*files):
            return subprocess.run([sys.executable, "-I", str(HERE / "time_budget.py"), "check", "--lane", "mcp-8",
                                   *map(str, files), "--budget", str(budget)], capture_output=True, text=True)
        r = check(self.results / "mcp.json", self.record)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn(self.WHY, r.stdout)
        r = check(self.results / "mcp.json")
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn(self.COST, r.stdout)

    def nightly_only(self, golden: float, player: float) -> dict:
        """The fixture's shard with two tests PR and merge-queue shards never run added: a file outside the CI
        suite and a game build: its lane summary under a budget"""
        tests = test_files(self.tmp / "tests", {
            "test_long.py": 'CI_EXCLUDED = "long-running; in the nightly"\n\nasync def test_golden(ed):\n    pass\n',
            "test_export.py": 'import os\n\nCI = True\n\nasync def test_player(ed):\n'
                              '    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):\n        return\n'})
        results = json.loads((self.results / "mcp.json").read_text())
        results["results"] += [{"name": "test_long.py::test_golden", "status": "pass", "seconds": golden},
                               {"name": "test_export.py::test_player", "status": "pass", "seconds": player}]
        (self.results / "mcp.json").write_text(json.dumps(results))
        return lambda budget: ttb.lane_summary("mcp-8", sorted(self.results.iterdir()), self.COMMAND, budget, tests)

    def test_a_nightly_only_test_is_judged_against_its_own_entry(self):
        # (the entries were measured in the nightly, with heap checks: an entry's tolerance holds there)
        summary = self.nightly_only(golden=900.0, player=500.0)
        budget = json.loads(json.dumps(self.BUDGET))
        budget["tests"]["mcp"].update({"test_long.py::test_golden": {"seconds": 400, "reason": "nightly"},
                                       "test_export.py::test_player": {"seconds": 300, "reason": "nightly"}})
        over = summary(budget)
        self.assertEqual([(f["name"], f["seconds"], f["budget"]) for f in over["over"]], [("test_long.py::test_golden", 900.0, 400)])
        self.assertEqual(over["not_judged"], {"heap_check": {"tests": 11, "seconds": 319}})

    def test_a_nightly_only_test_without_an_entry_is_not_judged_and_says_why(self):
        summary = self.nightly_only(golden=900.0, player=500.0)(self.BUDGET)
        self.assertEqual(summary["over"], [])
        self.assertEqual(summary["not_judged"], {"heap_check": {"tests": 11, "seconds": 319},
                                                 "heap_no_entry": {"tests": 2, "seconds": 1400}})
        self.assertEqual(ttb.render_not_judged(summary["not_judged"]),
                         f"Not judged against the caps: {self.WHY}; 2 tests (1,400 s) of shards with heap checks on, "
                         "nightly-only: no budget entry.")

    def test_the_report_lists_them_as_not_judged_and_the_section_has_no_finding(self):
        def rendered() -> str:
            env = {"JASPER_CI_STATUS": "success", "JASPER_CI_REPRO": self.COMMAND}
            data = report.collect("mcp-8", self.results, self.tmp / "ci-report" / "mcp-8.json", env=env)
            reports = {"mcp-8": report.sanitise_report(data)}
            return report.render(reports, report.load_lanes(None), "https://example.invalid/run", "0123456789abcdef", [])
        text = rendered()
        self.assertIn(f"**Test time**: nothing over budget. Not judged against the caps: {self.WHY}.", text)
        self.assertNotIn("Test time over budget", text)
        self.without_heap_checks()
        text = rendered()
        self.assertIn("Test time over budget", text)
        self.assertIn(self.COST, text)
        self.assertNotIn("heap checks on", text)


class Edit(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.path = self.tmp / "budget.json"
        self.path.write_text(json.dumps(BUDGET))

    def run_cli(self, *args) -> subprocess.CompletedProcess:
        return subprocess.run([sys.executable, "-I", str(HERE / "time_budget.py"), *args, "--budget", str(self.path)],
                              capture_output=True, text=True)

    def test_allow_needs_a_reason(self):
        r = self.run_cli("allow", "core", "Math.Add", "20")
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(json.loads(self.path.read_text()), BUDGET)

    def test_allow_records_the_seconds_and_the_reason(self):
        r = self.run_cli("allow", "core", "Math.Add", "20", "--reason", "sums every matrix")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(self.path.read_text())["tests"]["core"]["Math.Add"], {"seconds": 20, "reason": "sums every matrix"})
        r = self.run_cli("allow", "mcp", "test_c.py", "500", "--reason", "one editor", "--file")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(self.path.read_text())["files"]["mcp"]["test_c.py"]["seconds"], 500)

    def test_ratchet_lowers_what_got_cheaper_and_drops_what_fits_the_cap(self):
        xml = gtest_xml(self.tmp / "core.xml", {"Slow.Big": 8.0})
        r = self.run_cli("ratchet", "--lane", "unit-core", str(xml))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("Slow.Big", json.loads(self.path.read_text())["tests"]["core"])
        self.path.write_text(json.dumps(BUDGET))
        gtest_xml(xml, {"Slow.Big": 16.0})
        self.run_cli("ratchet", "--lane", "unit-core", str(xml))
        self.assertEqual(json.loads(self.path.read_text())["tests"]["core"]["Slow.Big"]["seconds"], 20)
        # what did not get cheaper by half keeps its budget (a noisy runner is no saving)
        self.path.write_text(json.dumps(BUDGET))
        gtest_xml(xml, {"Slow.Big": 30.0})
        self.run_cli("ratchet", "--lane", "unit-core", str(xml))
        self.assertEqual(json.loads(self.path.read_text())["tests"]["core"]["Slow.Big"]["seconds"], 40)

    def test_check_exits_1_on_a_finding(self):
        xml = gtest_xml(self.tmp / "core.xml", {"Math.Add": 11.0})
        self.assertEqual(self.run_cli("check", "--lane", "unit-core", str(xml)).returncode, 1)
        gtest_xml(xml, {"Math.Add": 1.0})
        self.assertEqual(self.run_cli("check", "--lane", "unit-core", str(xml)).returncode, 0)


class CommittedBudget(unittest.TestCase):
    def test_every_entry_has_seconds_and_a_reason(self):
        budget = ttb.load_budget(ttb.BUDGET_FILE)
        self.assertEqual(ttb.problems(budget), [])
        self.assertTrue(budget["suites"]["mcp"]["test_cap"] > 0)

    def test_a_reasonless_entry_is_a_problem(self):
        bad = json.loads(json.dumps(BUDGET))
        bad["tests"]["core"]["Slow.Big"]["reason"] = ""
        self.assertEqual(len(ttb.problems(bad)), 1)


class ReportIntegration(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.results = self.tmp / "results"
        self.results.mkdir()

    def collect(self, lane: str, command: str) -> dict:
        env = {"JASPER_CI_STATUS": "success", "JASPER_CI_REPRO": command}
        return report.collect(lane, self.results, self.results / "ci-report" / f"{lane}.json", env=env)

    def test_collect_keeps_the_lane_total_and_what_went_over(self):
        gtest_xml(self.results / "core.xml", {"Math.Add": 1.0, "Math.Huge": 400.0})
        data = self.collect("unit-core", "UNIT_SUITE=core WERROR=1 tools/build.sh unit-tests")
        self.assertEqual(data["time"]["suite"], "core")
        self.assertEqual(data["time"]["seconds"], 401)
        self.assertTrue(data["time"]["complete"])
        self.assertEqual([f["name"] for f in data["time"]["over"]], ["Math.Huge"])

    def test_a_filtered_run_is_no_total(self):
        gtest_xml(self.results / "core.xml", {"Math.Add": 1.0})
        data = self.collect("unit-core", "UNIT_SUITE=core UNIT_TEST_ARGS='--gtest_filter=Math.*' tools/build.sh unit-tests")
        self.assertFalse(data["time"]["complete"])

    def test_render_shows_the_findings_as_advisory_and_check_ignores_them(self):
        gtest_xml(self.results / "core.xml", {"Math.Huge": 400.0})
        data = self.collect("unit-core", "UNIT_SUITE=core WERROR=1 tools/build.sh unit-tests")
        reports = {"unit-core": report.sanitise_report(data)}
        text = report.render(reports, report.load_lanes(None), "https://example.invalid/run", "0123456789abcdef", [])
        self.assertIn("Test time", text)
        self.assertIn("Math.Huge", text)
        self.assertIn("advisory", text)

    def test_a_malformed_time_block_is_dropped(self):
        data = {"lane": "unit-core", "status": "success", "time": {"suite": "core", "seconds": "x", "over": [{"name": 5}]}}
        clean = report.sanitise_report(data)
        self.assertEqual(clean["time"]["seconds"], 0)
        self.assertEqual(clean["time"]["over"], [])


if __name__ == "__main__":
    unittest.main()
