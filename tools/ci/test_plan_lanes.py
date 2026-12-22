"""Tests of tools/ci/plan_lanes.py (python3 -I tools/ci/test_plan_lanes.py; stdlib only, no build).

The lane rules on synthetic check-changed plans (docs only, a building change, unit and HTML UI
filters, smoke paths, MCP restricted to the CI suite, merge_group, push, full, nightly, .github and
no plan), the job outputs, the shard count, and whole runs on a scratch repository with its own
run_tests.py and shard.py.
"""

from __future__ import annotations

import io
import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import plan_lanes as pl  # noqa: E402

CI = ["test_a.py", "test_b.py", "test_c.py"]
LEFT_OUT = {"test_fixture.py": "needs the default fixture project, which CI has no copy of (x)",
            "test_long.py": "long-running (an hour)", "test_cache.py": "needs a download cache"}
NIGHTLY_OUT = {"test_fixture.py": LEFT_OUT["test_fixture.py"], "test_cache.py": "needs a download cache"}


def plan(files, builds=("linux",), unit=None, mcp=(), fallbacks=(), selected=None):
    mcp_list = mcp if isinstance(mcp, str) else [{"file": f, "reason": "r"} for f in mcp]
    return {"files": list(files), "builds": list(builds), "unit": unit or {"core": [], "editor": [], "htmlui": []},
            "mcp": mcp_list, "mcp_selected": [{"file": f, "reason": "r"} for f in (selected or [])],
            "fallbacks": list(fallbacks), "self_tests": [], "modules_off": "", "navigation_off": False}


# ci.yml's ADVISORY_LANES during the rollout
ADVISORY = ("unit", "asan", "htmlui", "mcp", "smoke", "windows-editor-tests")


def decide(event, p, error="", advisory=(), **extra):
    return pl.decide(event, p, error, CI, LEFT_OUT, NIGHTLY_OUT, **({"advisory": advisory} if advisory else {}), **extra)


def runs(result):
    return {name for name, entry in result["lanes"].items() if entry["run"]}


class Rules(unittest.TestCase):
    def test_lint_only_workflows_and_advisory_throttling_and_push_trim(self):
        # Non-ci.yml workflows plan lint alone (not the full .github/ fallback)
        for wf in (".github/workflows/nightly.yml", ".github/workflows/build-release.yml", ".github/workflows/images.yml"):
            r = decide("pull_request", plan([wf], builds=()), advisory=ADVISORY)
            self.assertEqual(runs(r), {"changes", "lint"}, wf)
            rq = decide("merge_group", plan([wf], builds=()), advisory=ADVISORY)
            self.assertEqual(runs(rq), {"changes", "lint"}, wf)
            self.assertIn("linux", rq["queue_off"])
        # Advisory throttling: active or recent (<3h) advisory run suppresses dispatch; >3h or cancelled allows it
        recent_iso = "2025-12-06T03:00:00Z"
        old_iso = "2025-12-05T20:00:00Z"
        import datetime
        now_ts = datetime.datetime.fromisoformat(recent_iso.replace("Z", "+00:00")).timestamp() + 1800
        self.assertTrue(pl.advisory_recent([{"databaseId": 1, "displayTitle": "Advisory tests of main at abc",
                                             "status": "in_progress", "conclusion": "", "createdAt": old_iso}], now_ts))
        self.assertTrue(pl.advisory_recent([{"databaseId": 2, "displayTitle": "Advisory tests of main at abc",
                                             "status": "completed", "conclusion": "success", "createdAt": recent_iso}], now_ts))
        self.assertEqual(pl.advisory_recent([{"databaseId": 3, "displayTitle": "Advisory tests of main at abc",
                                              "status": "completed", "conclusion": "cancelled", "createdAt": recent_iso}], now_ts), "")
        self.assertEqual(pl.advisory_recent([{"databaseId": 4, "displayTitle": "Advisory tests of main at abc",
                                              "status": "completed", "conclusion": "success", "createdAt": old_iso}], now_ts), "")
        # Push with Namespace skips merge_group-committed lanes, keeps unit/htmlui for deps-dump, still dispatches advisory
        p = plan(["engine/core/Foo.cpp"], unit="all")
        rp = decide("push", p, advisory=ADVISORY, namespace_on={"linux", "windows", "macos"})
        self.assertEqual(runs(rp), {"changes", "unit", "htmlui"})
        self.assertTrue(rp["dispatch_advisory"])
        rp_throttled = decide("push", p, advisory=ADVISORY, namespace_on={"linux", "windows", "macos"},
                              advisory_throttled="started 30 min ago")
        self.assertFalse(rp_throttled["dispatch_advisory"])

    def test_every_lane_is_decided(self):
        for event in pl.EVENTS:
            for p in (plan(["engine/core/Foo.cpp"]), plan(["docs/specs/S1.md"]), None):
                r = decide(event, p, "no plan")
                self.assertEqual(set(r["lanes"]), set(pl.LANES), (event, p))
                self.assertTrue(all(entry["why"] for entry in r["lanes"].values()))

    def test_nothing_reads_runs_no_lane_on_a_pr_and_in_the_queue(self):
        for event in ("pull_request", "merge_group", "push", "workflow_dispatch"):
            for files in (["docs/specs/S1.md", "PIXEL-ART-LEDGER.md", "README.md"], []):
                r = decide(event, plan(files, builds=()))
                self.assertEqual(runs(r), {"changes"}, (event, files))
                self.assertEqual(r["mcp"]["mode"], "none")
                self.assertFalse(any(r["unit_run"].values()))
        self.assertIn("nothing reads", decide("pull_request", plan(["README.md"]))["lanes"]["lint"]["why"])

    def test_a_guide_doc_builds_every_platform(self):
        r = decide("pull_request", plan(["docs/mcp/guide/code.md"], mcp=["test_a.py"]))
        # guide docs are embedded in the editor (linux, windows, mcp), not in Emscripten/Android engine builds
        self.assertEqual(runs(r), {"changes", "lint", "linux", "windows", "mcp"})
        self.assertEqual(r["mcp"], {"mode": "planned", "files": ["tools/mcp/tests/test_a.py"], "not_in_ci": []})

    def test_a_pr_filters_the_unit_tests(self):
        r = decide("pull_request", plan(["engine/core/Foo.cpp"], builds=("linux", "unit-tests", "web"),
                                        unit={"core": ["Foo", "Bar"], "editor": [], "htmlui": []}))
        self.assertEqual(r["unit_run"], {"core": True, "editor": False})
        self.assertEqual(r["unit_filter"]["core"], "Foo.*:*/Foo.*:Foo/*.*:Bar.*:*/Bar.*:Bar/*.*")
        self.assertTrue(r["lanes"]["unit"]["run"] and r["lanes"]["asan"]["run"])
        self.assertFalse(r["lanes"]["htmlui"]["run"])
        self.assertTrue(r["lanes"]["smoke"]["run"])            # engine/: what a game's export reads
        r = decide("pull_request", plan(["editor/App.cpp"], unit={"core": [], "editor": [], "htmlui": []}))
        self.assertFalse(r["lanes"]["unit"]["run"] or r["lanes"]["asan"]["run"])
        self.assertFalse(r["lanes"]["smoke"]["run"])            # (not the export path)
        r = decide("pull_request", plan(["engine/x.cpp"], unit="all"))
        self.assertEqual((r["unit_run"], r["unit_filter"], r["htmlui_filter"], r["lanes"]["htmlui"]["run"]),
                         ({"core": True, "editor": True}, {"core": "", "editor": ""}, "", True))
        r = decide("pull_request", plan(["engine/core/htmlui/A.cpp"], unit={"core": [], "editor": [], "htmlui": ["Css"]}))
        self.assertEqual((r["lanes"]["htmlui"]["run"], r["htmlui_filter"]), (True, "Css.*:*/Css.*:Css/*.*"))

    def test_a_filter_too_long_runs_everything(self):
        suites = [f"Suite{i:05d}LongName" for i in range(3000)]
        r = decide("pull_request", plan(["engine/a.h"], unit={"core": suites, "editor": [], "htmlui": []}))
        self.assertEqual((r["unit_run"]["core"], r["unit_filter"]["core"]), (True, ""))
        self.assertTrue(any("core filter" in f for f in r["fallbacks"]))

    def test_smoke_paths(self):
        for f in ("editor/Exporter.cpp", "editor/resources/templates/2d/project.yaml", "tools/fixtures/x/a.scene",
                  "tools/smoke-test.sh", "CMakeLists.txt", "docker/linux.Dockerfile", "editor/stream/Scene.cpp"):
            self.assertTrue(decide("pull_request", plan([f]))["lanes"]["smoke"]["run"], f)
        self.assertFalse(decide("pull_request", plan(["editor/window/Inspector.cpp"]))["lanes"]["smoke"]["run"])

    def test_linux_path_gating_always_runs_for_engine_and_editor(self):
        # linux builds the editor and runs the fan-out check: any change under engine/ or editor/
        # must always plan linux on PRs and in the merge queue, even when check-changed lists no builds.
        for event in ("pull_request", "merge_group"):
            adv = ADVISORY if event == "merge_group" else ()
            for f in ("engine/core/Foo.cpp", "engine/platform/android/Bar.cpp", "editor/App.cpp", "editor/window/Inspector.cpp"):
                r = decide(event, plan([f], builds=()), advisory=adv)
                self.assertTrue(r["lanes"]["linux"]["run"], (event, f))
                self.assertNotIn("linux", r["queue_off"], (event, f))
            # pure tooling edits without downstream editor-install consumers skip linux
            r_tool = decide(event, plan(["tools/ci/report.py"], builds=()), advisory=adv)
            self.assertFalse(r_tool["lanes"]["linux"]["run"], event)
            if event == "merge_group":
                self.assertIn("linux", r_tool["queue_off"])

    def test_root_cmake_runs_html_ui_too(self):
        r = decide("pull_request", plan(["CMakeLists.txt"], unit="all", mcp="all"))
        self.assertTrue(r["lanes"]["htmlui"]["run"])
        self.assertEqual(r["mcp"]["mode"], "ci")

    def test_mcp_is_the_ci_suite(self):
        r = decide("pull_request", plan(["editor/a.cpp"], mcp=["test_a.py", "test_fixture.py", "test_gone.py"]))
        self.assertEqual(r["mcp"]["files"], ["tools/mcp/tests/test_a.py"])
        self.assertEqual(r["mcp"]["not_in_ci"], [
            {"file": "tools/mcp/tests/test_fixture.py", "reason": LEFT_OUT["test_fixture.py"]},
            {"file": "tools/mcp/tests/test_gone.py", "reason": "not a test file of this tree"}])
        r = decide("pull_request", plan(["editor/a.cpp"], mcp=["test_fixture.py"]))
        self.assertEqual((r["mcp"]["mode"], r["lanes"]["mcp"]["run"]), ("none", False))
        self.assertIn("not in the CI suite", r["lanes"]["mcp"]["why"])
        # the plan's CI suite: the whole of it, and what it named that CI leaves out
        r = decide("pull_request", plan(["editor/a.cpp"], mcp="ci", selected=["test_long.py", "test_a.py"],
                                        fallbacks=["no coverage map: the CI suite"]))
        self.assertEqual(r["mcp"]["mode"], "ci")
        self.assertEqual(len(r["mcp"]["files"]), 3)
        self.assertEqual([n["file"] for n in r["mcp"]["not_in_ci"]], ["tools/mcp/tests/test_long.py"])
        self.assertIn("no coverage map: the CI suite", r["fallbacks"])
        # the whole suite planned: the CI suite, everything it leaves out listed
        r = decide("pull_request", plan(["tools/mcp/harness.py"], mcp="all"))
        self.assertEqual((r["mcp"]["mode"], len(r["mcp"]["not_in_ci"])), ("ci", 3))

    def test_merge_group_runs_every_lane_unfiltered_and_plans_mcp_while_affected_tests_are_off(self):
        # the rollback (AFFECTED_TESTS=off): the queue's rule before the affected tests blocked
        r = decide("merge_group", plan(["editor/App.cpp"], unit={"core": ["Foo"], "editor": [], "htmlui": []},
                                       mcp=["test_b.py"]), affected=False)
        # editor-only skips web, android, ios, path lanes, website (all planned in queue_off)
        self.assertEqual(runs(r), set(pl.LANES) - {"web", "android", "ios", *pl.PATH_LANES, "website"})
        self.assertEqual((r["unit_filter"], r["htmlui_filter"]), ({"core": "", "editor": ""}, ""))
        self.assertEqual(r["unit_run"], {"core": True, "editor": True})
        self.assertEqual(r["mcp"]["files"], ["tools/mcp/tests/test_b.py"])
        # no MCP file planned: the lane stays off, every other runs
        r = decide("merge_group", plan(["editor/App.cpp"]), affected=False)
        self.assertEqual(runs(r), set(pl.LANES) - {"mcp", "web", "android", "ios", *pl.PATH_LANES, "website"})

    def test_the_queue_runs_and_blocks_the_affected_tests(self):
        # the owner's rule (2026-12-03): a change must not land with the tests it affects red. The queue runs
        # check-changed's selection of unit, HTML UI and MCP, and Check counts them though ADVISORY_LANES
        # names them; ASan and smoke stay advisory (the advisory run on main runs them, and the whole suites)
        p = plan(["engine/core/Foo.cpp"], builds=("linux", "unit-tests"),
                 unit={"core": ["Foo"], "editor": ["Inspector"], "htmlui": ["Css"]}, mcp=["test_a.py", "test_long.py"])
        r = decide("merge_group", p, advisory=ADVISORY)
        self.assertEqual(runs(r) & {"unit", "htmlui", "mcp", "asan", "smoke"}, {"unit", "htmlui", "mcp"})
        self.assertEqual(r["blocking"], ["unit", "htmlui", "mcp"])
        self.assertEqual(r["advisory_off"], ["asan", "smoke", "windows-editor-tests"])
        self.assertEqual(r["unit_run"], {"core": True, "editor": True})
        self.assertEqual(r["unit_filter"], {"core": "Foo.*:*/Foo.*:Foo/*.*", "editor": "Inspector.*:*/Inspector.*:Inspector/*.*"})
        self.assertEqual(r["htmlui_filter"], "Css.*:*/Css.*:Css/*.*")
        self.assertEqual(r["mcp"]["files"], ["tools/mcp/tests/test_a.py"])
        self.assertEqual(r["queue_off"], ["ios", "prebuilt-enginelib-linux", "website"])
        for name in ("unit", "htmlui", "mcp"):
            self.assertIn("the merge queue: ", r["lanes"][name]["why"], name)
            self.assertNotIn("ADVISORY_LANES", r["lanes"][name]["why"], name)
        self.assertEqual(r["lanes"]["unit"]["why"], "the merge queue: the change's unit tests (core: 1 suite(s); editor: 1 suite(s))")
        # a lane the selection leaves empty is a planned skip that says why (queue_off: Check accepts it)
        r = decide("merge_group", plan(["editor/App.cpp"], unit={"core": [], "editor": ["App"], "htmlui": []}), advisory=ADVISORY)
        self.assertEqual((r["unit_run"], r["lanes"]["htmlui"]["run"], r["lanes"]["mcp"]["run"]),
                         ({"core": False, "editor": True}, False, False))
        self.assertIn("htmlui", r["queue_off"])
        self.assertNotIn("unit", r["queue_off"])
        self.assertEqual(r["lanes"]["htmlui"]["why"], "the merge queue: no HTML UI test sees the change (tools/check-changed selects none)")
        self.assertEqual(r["lanes"]["mcp"]["why"], "the merge queue: no MCP test sees the change (tools/check-changed selects none)")
        r = decide("merge_group", plan(["tools/foo.py"]), advisory=ADVISORY)
        self.assertEqual([n for n in r["queue_off"] if n in pl.AFFECTED_LANES], ["unit", "htmlui"])
        self.assertIn("no unit test sees the change", r["lanes"]["unit"]["why"])
        # everything (a widely included header, CMake, tools/build.sh, .github/workflows/ci.yml): every test of
        # the three, the whole MCP CI suite (its shards capped at MAX_PLANNED_SHARDS, main), still blocking
        # (non-ci.yml workflows like nightly.yml are lint-only)
        for q in (plan(["engine/core/Scene.h"], unit="all", mcp="all"), plan(["CMakeLists.txt"], unit="all", mcp="ci"),
                  plan([".github/workflows/ci.yml"], builds=())):
            r = decide("merge_group", q, advisory=ADVISORY)
            self.assertEqual((r["unit_run"], r["unit_filter"], r["htmlui_filter"], r["mcp"]["mode"]),
                             ({"core": True, "editor": True}, {"core": "", "editor": ""}, "", "ci"), q["files"])
            self.assertTrue(r["lanes"]["htmlui"]["run"] and r["lanes"]["mcp"]["run"], q["files"])
            self.assertEqual(r["blocking"], ["unit", "htmlui", "mcp"], q["files"])
            sel = pl.selection("merge_group", q, r, CI)
            self.assertEqual((sel["unit"]["core"]["mode"], sel["unit"]["core"]["kind"]), ("all", "fallback"), q["files"])
        # what nothing reads (docs): none of them, nor anything else
        for event in ("merge_group", "pull_request"):
            r = decide(event, plan(["docs/specs/S1.md"], builds=()), advisory=ADVISORY)
            self.assertEqual(runs(r), {"changes"}, event)
            self.assertIn("nothing reads", r["lanes"]["unit"]["why"])
        # the advisory run still runs the whole unit and HTML UI suites, and none of it blocks
        r = decide("advisory", p, advisory=ADVISORY)
        self.assertEqual((r["unit_filter"], r["htmlui_filter"], r["blocking"]), ({"core": "", "editor": ""}, "", []))
        self.assertEqual(r, decide("advisory", p, advisory=ADVISORY, affected=False))
        for event in ("push", "full", "nightly", "workflow_dispatch"):
            self.assertEqual(decide(event, p, advisory=ADVISORY)["blocking"], [], event)

    def test_a_pr_plans_the_queues_selection_of_the_affected_tests(self):
        # authors see before they queue what the queue will run of unit, HTML UI and MCP, blocking alike
        for p in (plan(["engine/core/Foo.cpp"], unit={"core": ["Foo"], "editor": [], "htmlui": ["Css"]}, mcp=["test_b.py"]),
                  plan(["editor/App.cpp"], unit={"core": [], "editor": ["App"], "htmlui": []}),
                  plan(["engine/core/Scene.h"], unit="all", mcp="all"), plan(["tools/foo.py"]),
                  plan([".github/workflows/ci.yml"], builds=())):
            q = decide("merge_group", p, advisory=ADVISORY)
            for kw in ({}, {"pr_advisory": False}):
                r = decide("pull_request", p, advisory=ADVISORY, **kw)
                for key in ("unit_run", "unit_filter", "htmlui_filter", "mcp", "blocking"):
                    self.assertEqual(r[key], q[key], (p["files"], kw, key))
                for name in pl.AFFECTED_LANES:
                    self.assertEqual(r["lanes"][name]["run"], q["lanes"][name]["run"], (p["files"], kw, name))
                    self.assertNotIn(name, r["advisory_off"], (p["files"], kw))

    def test_the_queue_builds_no_editor_tests_binary_on_windows(self):
        # their run is advisory in the queue, and the binary was a quarter of the editor leg's 110 min (run
        # 45291112468); a pull request, a push to main, the advisory run and full runs build it
        p = plan(["editor/App.cpp"], unit="all", mcp=["test_b.py"])
        r = decide("merge_group", p, advisory=ADVISORY)
        self.assertEqual(r["unbuilt"], ["windows-editor-tests"])
        self.assertTrue(r["lanes"]["windows"]["run"])
        for event, kw in (("pull_request", {}), ("pull_request", {"pr_advisory": False}), ("push", {}), ("advisory", {}),
                          ("full", {}), ("workflow_dispatch", {})):
            self.assertEqual(decide(event, p, advisory=ADVISORY, **kw)["unbuilt"], [], (event, kw))
        # a test run taken off ADVISORY_LANES blocks the queue: it is built and run there again
        r = decide("merge_group", p, advisory=("unit", "mcp"))
        self.assertEqual((r["unbuilt"], r["build_only"]), ([], []))
        # ci.yml's editor step reads it; windows.sh builds the same tree without the binary
        text = (HERE.parent.parent / pl.WORKFLOW).read_text()
        self.assertIn("EDITOR_TESTS_BUILD: ${{ contains(fromJSON(needs.changes.outputs.unbuilt || '[]'), 'windows-editor-tests') && '0' || '1' }}", text)
        self.assertIn("unbuilt: ${{ steps.plan.outputs.unbuilt }}", text)
        script = (HERE / "windows.sh").read_text()
        self.assertIn('elif [[ "${EDITOR_TESTS_BUILD:-1}" != 0 ]]; then\n        targets+=(jasperengine-editor-tests)', script)

    def test_merge_group_leaves_the_advisory_lanes_out(self):
        # an advisory lane cannot block a merge, so the queue does not wait hours for it (queue runs
        # of #124-#126: 217-276 min, ASan the longest, the slowest blocking job 96-137)
        # (with AFFECTED_TESTS off: the affected tests' lanes go too; test_the_queue_runs_and_blocks_the_affected_tests)
        p = plan(["editor/App.cpp"], unit={"core": ["Foo"], "editor": [], "htmlui": []}, mcp=["test_b.py"])
        r = decide("merge_group", p, advisory=ADVISORY)
        self.assertEqual(runs(r), {"changes", "lint", "unit", "mcp", *pl.PLATFORM_LANES} - {"web", "android", "ios"})
        self.assertEqual(r["advisory_off"], ["asan", "smoke", "windows-editor-tests"])
        r = decide("merge_group", p, advisory=ADVISORY, affected=False)
        self.assertEqual(runs(r), {"changes", "lint", *pl.PLATFORM_LANES} - {"web", "android", "ios"})
        self.assertEqual(r["advisory_off"], ["unit", "asan", "htmlui", "mcp", "smoke", "windows-editor-tests"])
        # the windows editor leg still builds, without its advisory test run
        self.assertEqual(r["build_only"], ["windows-editor-tests"])
        for name in ("unit", "asan", "htmlui", "mcp", "smoke"):
            self.assertIn("ADVISORY_LANES", r["lanes"][name]["why"], name)
        self.assertEqual(r["mcp"], {"mode": "none", "files": [], "not_in_ci": []})
        # it follows the list: a lane taken off it runs in the queue again
        r = decide("merge_group", p, advisory=("unit", "htmlui", "mcp", "smoke"), affected=False)
        self.assertEqual(runs(r), set(pl.LANES) - {"unit", "htmlui", "mcp", "smoke", "web", "android", "ios", *pl.PATH_LANES, "website"})
        self.assertEqual((r["advisory_off"], r["build_only"]), (["unit", "htmlui", "mcp", "smoke"], []))
        self.assertEqual(pl.asan_job_names(pl.planned_asan_run(r["lanes"], r["asan_run"])), ["core", "editor"])
        self.assertEqual(decide("merge_group", p, advisory=()), decide("merge_group", p))
        self.assertEqual(runs(decide("merge_group", p, affected=False)), set(pl.LANES) - {"web", "android", "ios", *pl.PATH_LANES, "website"})
        # only the lanes the push to main runs instead: lint and the platform builds stay in the queue
        r = decide("merge_group", p, advisory=("lint", "linux", "windows", "mcp"), affected=False)
        self.assertEqual(runs(r), set(pl.LANES) - {"mcp", "web", "android", "ios", *pl.PATH_LANES, "website"})
        self.assertEqual(r["advisory_off"], ["mcp"])
        # however the queue widened: a .github change (no Apple-only input: no ios), no plan (fail open: ios and
        # the website too); the path lanes too, which are not QUEUE_DEFERRABLE
        for q, more in ((plan([".github/workflows/ci.yml"], builds=()), set()), (None, {"ios", "website"})):
            r = decide("merge_group", q, "exit 2", advisory=ADVISORY, affected=False)
            self.assertEqual(runs(r), {"changes", "lint", *pl.PLATFORM_LANES, *pl.PATH_LANES} - {"ios"} | more, q)
            r = decide("merge_group", q, "exit 2", advisory=ADVISORY)
            self.assertEqual(runs(r), {"changes", "lint", *pl.PLATFORM_LANES, *pl.PATH_LANES, *pl.AFFECTED_LANES} - {"ios"} | more, q)
        # a group nothing reads runs nothing, and leaves nothing out for being advisory
        r = decide("merge_group", plan(["README.md"], builds=()), advisory=ADVISORY)
        self.assertEqual((runs(r), r["advisory_off"], r["build_only"]), ({"changes"}, [], []))

    def test_advisory_lanes_change_no_pull_request_and_no_full_run(self):
        for event, p in (("pull_request", plan(["engine/core/Foo.cpp"], unit="all", mcp=["test_a.py"])),
                         ("pull_request", plan([".github/workflows/ci.yml"])), ("full", None), ("nightly", None),
                         ("workflow_dispatch", plan(["editor/App.cpp"], mcp=["test_a.py"]))):
            r = decide(event, p, advisory=ADVISORY)
            # (but which of them a pull request counts: its affected tests, blocking)
            self.assertEqual(r["blocking"], ["unit", "htmlui", "mcp"] if event == "pull_request" else [], event)
            self.assertEqual(dict(r, blocking=[]), decide(event, p), event)
            self.assertEqual((r["advisory_off"], r["build_only"]), ([], []), event)

    def test_push_runs_the_builds_only(self):
        r = decide("push", plan(["engine/core/Foo.cpp"], mcp=["test_a.py"]))
        # (linux-clang: an engine change, its volume; test_the_path_lanes_run_for_their_inputs)
        self.assertEqual(runs(r), {"changes", "unit", "asan", "htmlui", "smoke", "linux-clang", *pl.PLATFORM_LANES} - {"ios"})
        self.assertIn("build only", r["lanes"]["unit"]["why"])
        self.assertEqual(r["mcp"]["mode"], "none")
        # ASan keeps a ccache entry per binary (line tables only fit them in the budget), which only main saves
        self.assertIn("build only", r["lanes"]["asan"]["why"])
        self.assertEqual(pl.asan_job_names(pl.planned_asan_run(r["lanes"], r["asan_run"])), ["core", "editor"])
        self.assertEqual(r["build_only"], ["unit", "asan", "htmlui", "windows-editor-tests"])

    def test_push_builds_and_leaves_the_advisory_tests_to_the_advisory_run(self):
        # the advisory tests take 4.5 h (ASan): in the push run, every push held about 14 Linux jobs that
        # long and bursts overlapped (3 runs at once on 2026-11-20); the advisory run the push dispatches
        # takes them one at a time, the newest waiting
        p = plan(["editor/window/InspectorX.cpp"], unit={"core": ["Foo"], "editor": [], "htmlui": ["Css"]},
                 mcp=["test_a.py"])
        r = decide("push", p, advisory=ADVISORY)
        self.assertEqual(runs(r), {"changes", "unit", "asan", "htmlui", *pl.PLATFORM_LANES} - {"web", "android", "ios"})
        self.assertEqual((r["build_only"], r["advisory_off"]), (["unit", "asan", "htmlui", "windows-editor-tests"], []))
        self.assertEqual(r["mcp"]["mode"], "none")
        self.assertIn("build only", r["lanes"]["unit"]["why"])
        self.assertTrue(r["dispatch_advisory"])
        # no advisory test lane (ADVISORY_LANES emptied, or naming only lint), nothing that builds, or a
        # newer push supersedes it: no advisory run
        for q, adv, sup in ((p, (), None), (p, ("lint", "linux"), None), (plan(["README.md"], builds=()), ADVISORY, None),
                            (p, ADVISORY, ("c" * 40, "engine/a.cpp"))):
            self.assertFalse(decide("push", q, advisory=adv, superseded_by=sup)["dispatch_advisory"], (q["files"], adv, sup))
        self.assertTrue(decide("push", p, advisory=("windows-editor-tests",))["dispatch_advisory"])
        for event in ("pull_request", "merge_group", "full", "advisory"):
            self.assertFalse(decide(event, p, advisory=ADVISORY)["dispatch_advisory"], event)

    def test_the_advisory_run_runs_what_the_queue_left_out(self):
        p = plan(["editor/window/InspectorX.cpp"], unit={"core": ["Foo"], "editor": [], "htmlui": ["Css"]},
                 mcp=["test_a.py", "test_fixture.py"])
        r = decide("advisory", p, advisory=ADVISORY)
        # linux: the editor install the mcp and smoke lanes run; windows: the editor leg's test run
        self.assertEqual(runs(r), {"changes", "linux", "unit", "asan", "htmlui", "mcp", "smoke", "windows"})
        self.assertEqual((r["build_only"], r["advisory_off"]), ([], []))
        self.assertEqual((r["unit_run"], r["unit_filter"], r["htmlui_filter"]),
                         ({"core": True, "editor": True}, {"core": "", "editor": ""}, ""))
        self.assertEqual(r["mcp"], decide("merge_group", p)["mcp"])
        self.assertEqual(r["mcp"]["files"], ["tools/mcp/tests/test_a.py"])
        for name in ("unit", "asan", "htmlui", "mcp", "smoke"):
            self.assertIn("ADVISORY_LANES", r["lanes"][name]["why"], name)
        self.assertIn("every game export", r["lanes"]["smoke"]["why"])
        self.assertIn("windows-editor-tests", r["lanes"]["windows"]["why"])
        self.assertIn("editor install", r["lanes"]["linux"]["why"])
        for name in ("lint", "web", "android", "macos", "ios"):
            self.assertIn("the merge queue ran it", r["lanes"][name]["why"], name)
        # it follows the list
        for adv, want in ((("mcp",), {"changes", "linux", "mcp"}), (("unit",), {"changes", "unit"}),
                          (("windows-editor-tests",), {"changes", "windows"}), ((), {"changes"})):
            r = decide("advisory", p, advisory=adv)
            self.assertEqual(runs(r), want, adv)
            if "mcp" not in adv:
                self.assertEqual(r["mcp"]["mode"], "none", adv)
        # nothing that builds changed since the last advisory run: nothing runs
        self.assertEqual(runs(decide("advisory", plan(["README.md"], builds=()), advisory=ADVISORY)), {"changes"})
        # no plan (no earlier advisory run to diff against): every advisory lane, the whole MCP CI suite
        r = decide("advisory", None, "no earlier advisory run of main finished", advisory=ADVISORY)
        self.assertEqual(runs(r), {"changes", "linux", "unit", "asan", "htmlui", "mcp", "smoke", "windows"})
        self.assertEqual(r["mcp"]["mode"], "ci")
        self.assertTrue(any("no earlier advisory run" in f for f in r["fallbacks"]), r["fallbacks"])

    def test_the_previous_run_of_a_stage(self):
        def run(i, conclusion="success", title="CI", status="completed"):
            return {"databaseId": i, "headSha": f"{i:x}" * 40 if i < 16 else "e" * 40, "status": status,
                    "conclusion": conclusion, "displayTitle": title, "createdAt": f"2026-11-20T{i:02d}:00:00Z"}
        adv = pl.ADVISORY_TITLE + "main at " + "0" * 40
        runs_ = [run(9, "", adv, "in_progress"), run(8, "cancelled", adv), run(7), run(6, "failure", adv), run(5, "success", adv),
                 {"databaseId": 4, "headSha": "not a sha", "status": "completed", "conclusion": "success"}, "junk"]
        self.assertEqual(pl.previous_run(runs_, 9), ("7" * 40, 7))
        self.assertEqual(pl.previous_run(runs_, 9, title=pl.ADVISORY_TITLE), ("6" * 40, 6))
        self.assertIsNone(pl.previous_run(runs_[:2], 9))
        self.assertIsNone(pl.previous_run({"not": "a list"}, 9))

    def test_a_newer_push_that_builds_supersedes_this_one(self):
        # pushes to main come one per merge-queue group, some minutes apart (2026-11-15..20: 62 s, 3 and
        # 4 min of 20 gaps): the newest push's run builds and saves the caches, an older one steps aside
        p = plan(["engine/core/Foo.cpp"], mcp=["test_a.py"])
        r = decide("push", p, advisory=ADVISORY, superseded_by=("c" * 40, "editor/App.cpp"))
        self.assertEqual(runs(r), {"changes"})
        self.assertEqual(r["build_only"], [])
        for name in pl.LANES[1:]:
            self.assertIn("superseded by ccccccc", r["lanes"][name]["why"], name)
            self.assertIn("editor/App.cpp", r["lanes"][name]["why"], name)
        # only a push steps aside
        for event in ("pull_request", "merge_group", "workflow_dispatch", "full"):
            self.assertEqual(decide(event, p, superseded_by=("c" * 40, "a")), decide(event, p), event)

    def test_push_runs_no_lane_that_keeps_no_cache(self):
        # a push run is for the caches PRs restore: ios keeps no entry, so on push it would take a macOS
        # runner (of 5) for nothing; the merge queue ran it
        for files in (["engine/core/Foo.cpp"], ["editor/window/InspectorX.cpp"]):
            r = decide("push", plan(files, mcp=["test_a.py"]))
            self.assertFalse(r["lanes"]["ios"]["run"], files)
            self.assertIn("no cache", r["lanes"]["ios"]["why"])

    def test_push_warms_the_smoke_cache_when_an_export_reads_the_change(self):
        # only main saves caches, so a smoke lane that never runs on push never warms its ccache
        r = decide("push", plan(["engine/core/Foo.cpp"], mcp=["test_a.py"]))
        self.assertTrue(r["lanes"]["smoke"]["run"], r["lanes"]["smoke"])
        self.assertIn("cache", r["lanes"]["smoke"]["why"])
        r = decide("push", plan(["editor/window/InspectorX.cpp"], mcp=["test_a.py"]))
        self.assertFalse(r["lanes"]["smoke"]["run"], r["lanes"]["smoke"])

    def test_full_and_nightly(self):
        r = decide("full", None)
        self.assertEqual(runs(r), set(pl.LANES))
        self.assertEqual((r["mcp"]["mode"], len(r["mcp"]["files"])), ("ci", 3))
        self.assertEqual(len(r["mcp"]["not_in_ci"]), 3)
        r = decide("nightly", None)
        self.assertEqual(runs(r), set(pl.LANES) - {"website"})
        self.assertEqual(r["mcp"]["mode"], "nightly")
        self.assertEqual(r["mcp"]["files"], [f"tools/mcp/tests/{f}" for f in ("test_a.py", "test_b.py", "test_c.py", "test_long.py")])
        self.assertEqual(r["mcp"]["not_in_ci"], [{"file": f"tools/mcp/tests/{n}", "reason": w} for n, w in sorted(NIGHTLY_OUT.items())])

    def test_fail_open(self):
        for event in ("pull_request", "merge_group", "workflow_dispatch"):
            r = decide(event, None, "exit 2: no merge base")
            self.assertEqual(runs(r), set(pl.LANES), event)
            self.assertEqual(r["mcp"]["mode"], "ci")
            self.assertTrue(any("no merge base" in f for f in r["fallbacks"]))
        r = decide("push", None, "exit 2")
        self.assertNotIn("mcp", runs(r))
        self.assertNotIn("website", runs(r))
        # CI itself: every lane but ASan, which a workflow change outside its own job does not reach, the
        # Apple lanes, which a ci.yml change alone does not (the merge queue builds them), and the website
        r = decide("pull_request", plan([".github/workflows/ci.yml"], builds=()))
        self.assertEqual(runs(r), set(pl.LANES) - {"asan", "macos", "ios", "website"})
        self.assertEqual(r["mcp"]["mode"], "ci")
        self.assertTrue(any(".github/workflows/ci.yml" in f for f in r["fallbacks"]))

    def test_the_rollback_variable_selects_every_test(self):
        # CI_FULL_SELECTION=true (a repository variable): the selection is not trusted, every lane runs whole
        p = plan(["engine/core/Foo.cpp"], builds=("linux", "unit-tests"), unit={"core": ["Foo"], "editor": [], "htmlui": []},
                 mcp=["test_a.py"])
        for event in ("pull_request", "merge_group"):
            r = pl.decide(event, p, "", CI, LEFT_OUT, NIGHTLY_OUT, full_selection=True)
            self.assertEqual(runs(r), set(pl.LANES) - {"website"}, event)
            self.assertEqual((r["unit_run"], r["unit_filter"], r["htmlui_filter"]),
                             ({"core": True, "editor": True}, {"core": "", "editor": ""}, ""))
            self.assertEqual((r["mcp"]["mode"], len(r["mcp"]["files"])), ("ci", 3))
            self.assertTrue(any("CI_FULL_SELECTION" in f for f in r["fallbacks"]), r["fallbacks"])
        # the advisory run: its lanes whole, the whole MCP CI suite
        r = pl.decide("advisory", p, "", CI, LEFT_OUT, NIGHTLY_OUT, advisory=ADVISORY, full_selection=True)
        self.assertEqual((r["unit_filter"], r["htmlui_filter"], r["mcp"]["mode"]), ({"core": "", "editor": ""}, "", "ci"))
        # prose nothing reads still runs nothing; push stays the build lanes
        r = pl.decide("pull_request", plan(["docs/specs/S1.md"], builds=()), "", CI, LEFT_OUT, NIGHTLY_OUT, full_selection=True)
        self.assertEqual(runs(r), {"changes"})
        r = pl.decide("push", p, "", CI, LEFT_OUT, NIGHTLY_OUT, full_selection=True)
        self.assertEqual(r["mcp"]["mode"], "none")

    def test_the_core_job_runs_the_crash_ctests_when_selected_or_whole(self):
        # tools/build.sh UNIT_CTEST=crash: the crash diagnostics' child-process ctests, which no gtest filter reaches
        crash = dict(plan(["engine/core/diag/CrashHandlerPosix.cpp"], builds=("linux", "unit-tests"),
                          unit={"core": ["CrashReports"], "editor": [], "htmlui": []}), unit_ctest="crash")
        other = plan(["engine/core/Foo.cpp"], builds=("linux", "unit-tests"), unit={"core": ["Foo"], "editor": [], "htmlui": []})
        for event in ("pull_request", "workflow_dispatch"):
            self.assertEqual(decide(event, crash)["unit_ctest"], "crash", event)
            self.assertEqual(decide(event, other)["unit_ctest"], "", event)
        # every core test runs: the ctests too (the merge queue whole, the advisory run, full runs, a .github/ change)
        self.assertEqual(decide("merge_group", other, affected=False)["unit_ctest"], "crash")
        self.assertEqual(decide("advisory", other, advisory=ADVISORY)["unit_ctest"], "crash")
        self.assertEqual(decide("full", None)["unit_ctest"], "crash")
        self.assertEqual(decide("pull_request", plan([".github/workflows/ci.yml"], builds=()))["unit_ctest"], "crash")
        # no core job, no ctests
        editor = plan(["editor/App.cpp"], builds=("linux", "unit-tests"), unit={"core": [], "editor": ["App"], "htmlui": []})
        self.assertEqual(decide("pull_request", dict(editor, unit_ctest="crash"))["unit_ctest"], "")
        r = decide("pull_request", crash)
        doc = {"full": False, "lanes": r["lanes"], "unit_filter": r["unit_filter"], "htmlui_filter": r["htmlui_filter"],
               "asan_run": r["asan_run"], "asan_filter": r["asan_filter"], "mcp": dict(r["mcp"], shards=[]),
               "unit_ctest": r["unit_ctest"]}
        self.assertIn("unit_ctest=crash", pl.github_output(doc, r["unit_run"]).splitlines())
        sel = pl.selection("pull_request", crash, r, CI)
        self.assertEqual(sel["unit"]["core"]["ctest"], "crash")
        self.assertIn("1 suites, ctest -L crash", pl.selection_markdown(sel, [], {}))
        # ci.yml: the output reaches the core job's command and its repro
        text = (HERE.parent.parent / ".github/workflows/ci.yml").read_text()
        self.assertIn("unit_ctest: ${{ steps.plan.outputs.unit_ctest }}", text)
        unit = text[text.index("\n  unit:"):text.index("\n  asan:")]
        # (the core lead only: both parts would run them)
        self.assertIn("CTEST: ${{ matrix.suite == 'core' && env.UNIT_LEAD == 'true' && needs.changes.outputs.unit_ctest || '' }}", unit)
        self.assertIn('[[ -n "$CTEST" ]] && args="UNIT_CTEST=$CTEST $args"', unit)
        self.assertIn("matrix.suite == 'core' && (matrix.part == '' || startsWith(matrix.part, '1/')) && "
                      "needs.changes.outputs.unit_ctest && format('UNIT_CTEST={0} ', needs.changes.outputs.unit_ctest)", unit)

    def test_github_output(self):
        r = decide("pull_request", plan(["engine/core/Foo.cpp"], unit={"core": ["Foo"], "editor": [], "htmlui": []}))
        doc = {"full": False, "lanes": r["lanes"], "unit_filter": r["unit_filter"], "htmlui_filter": r["htmlui_filter"],
               "asan_run": r["asan_run"], "asan_filter": r["asan_filter"], "mcp": dict(r["mcp"], shards=["1", "2"])}
        lines = pl.github_output(doc, r["unit_run"]).splitlines()
        keys = [line.split("=", 1)[0] for line in lines]
        self.assertEqual(keys, ["full", *[f"run_{n}" for n in pl.LANES], "unit_filter_core", "unit_filter_editor",
                                "unit_run_core", "unit_run_editor", "unit_ctest", "unit_jobs", "asan_jobs", "asan_filter_core",
                                "asan_filter_editor", "htmlui_filter", "htmlui_jobs", "mcp_shards", "windows_parts",
                                "build_only", "unbuilt", "macos_full", "dispatch_advisory", "engine_libs_override", "runs_on"])
        self.assertIn("dispatch_advisory=false", lines)
        self.assertIn("engine_libs_override=false", lines)
        self.assertIn("engine_libs_override=true", pl.github_output(dict(doc, engine_libs_override={"on": True, "why": "x"}),
                                                                     r["unit_run"]).splitlines())
        self.assertIn('unbuilt=["windows-editor-tests"]',
                      pl.github_output(dict(doc, unbuilt=["windows-editor-tests"]), r["unit_run"]).splitlines())
        self.assertIn('runs_on={"macos":"je-mac"}', pl.github_output(dict(doc, runs_on={"macos": "je-mac"}), r["unit_run"]).splitlines())
        self.assertIn("dispatch_advisory=true", pl.github_output(dict(doc, dispatch_advisory=True), r["unit_run"]).splitlines())
        self.assertIn("unit_filter_core=Foo.*:*/Foo.*:Foo/*.*", lines)
        self.assertIn('mcp_shards=["1","2"]', lines)
        self.assertIn("unit_run_editor=false", lines)
        # the unit lane's matrix: one job per planned test binary (parallel shards run inside one VM)
        self.assertIn('unit_jobs=[{"job":"core","suite":"core","part":"","other":""}]', lines)
        # the htmlui lane's matrix: one job (HTMLUI_PARALLEL=4 runs shards inside one VM)
        self.assertIn('htmlui_jobs=[{"job":"htmlui","shard":""}]', lines)
        # the asan lane's matrix: one job per planned test binary
        self.assertIn('asan_jobs=[{"job":"core","suite":"core"}]', lines)
        self.assertIn("asan_filter_core=Foo.*:*/Foo.*:Foo/*.*", lines)
        doc["mcp"]["shards"] = []
        self.assertIn("mcp_shards=[]", pl.github_output(doc, r["unit_run"]).splitlines())
        # the windows matrix (fromJSON in ci.yml: a list even when the lane does not run)
        self.assertIn("windows_parts=[]", pl.github_output(doc, r["unit_run"]).splitlines())
        self.assertIn('windows_parts=["editor","engine-glcore"]',
                      pl.github_output(dict(doc, windows_parts=["editor", "engine-glcore"]), r["unit_run"]).splitlines())
        # the jobs that build but skip a test run (fromJSON in ci.yml: a list even when empty)
        self.assertIn("build_only=[]", pl.github_output(doc, r["unit_run"]).splitlines())
        self.assertIn('build_only=["windows-editor-tests"]',
                      pl.github_output(dict(doc, build_only=["windows-editor-tests"]), r["unit_run"]).splitlines())
        both = [line for line in pl.github_output(doc, {"core": True, "editor": True}).splitlines() if line.startswith("unit_jobs=")]
        self.assertEqual(json.loads(both[0].split("=", 1)[1]), [
            {"job": "core", "suite": "core", "part": "", "other": ""},
            {"job": "editor", "suite": "editor", "part": "", "other": ""}])
        doc["asan_run"] = {"core": True, "editor": True}
        both = [line for line in pl.github_output(doc, {"core": True, "editor": True}).splitlines() if line.startswith("asan_jobs=")]
        self.assertEqual(json.loads(both[0].split("=", 1)[1]), [{"job": "core", "suite": "core"}, {"job": "editor", "suite": "editor"}])
        # a push: the editor's build in one job (UNIT_PARTS)
        both = [line for line in pl.github_output(dict(doc, event="push"), {"core": True, "editor": True}).splitlines()
                if line.startswith("unit_jobs=")]
        self.assertEqual(json.loads(both[0].split("=", 1)[1]), [{"job": "core", "suite": "core", "part": "", "other": ""},
                                                                 {"job": "editor", "suite": "editor", "part": "", "other": ""}])
        # and the HTML UI tree in one job, which saves the cache
        self.assertIn('htmlui_jobs=[{"job":"htmlui","shard":""}]',
                      pl.github_output(dict(doc, event="push"), r["unit_run"]).splitlines())
        # a lane that does not run has no jobs
        doc["lanes"] = dict(doc["lanes"], asan={"run": False, "why": "no unit test sees the change"})
        self.assertIn("asan_jobs=[]", pl.github_output(doc, {"core": True, "editor": True}).splitlines())

    def test_a_pr_runs_asan_only_for_what_the_sanitizers_see(self):
        # the asan lane costs 2.5-5 runner-hours a run; the advisory run on main still runs it after the merge.
        # The unit lane runs for these, ASan does not: CI's scripts, docs, MCP tests, a test's data, assets
        for f in ("tools/ci/report.py", "tools/mcp/requirements.txt", "tools/mcp/tests/test_a.py", "docs/testing.md",
                  "editor/tests/fixtures/titleart/fonts/Oswald-wght.woff2", "engine/shaderlib/lit.glsl",
                  "editor/resources/icons/play.png", "engine/core/script/binding/stubs/Physics.lua"):
            r = decide("pull_request", plan([f], unit="all", mcp=["test_a.py"]))
            self.assertTrue(r["lanes"]["unit"]["run"], f)
            self.assertFalse(r["lanes"]["asan"]["run"], f)
            self.assertIn("advisory run", r["lanes"]["asan"]["why"])
            self.assertEqual(pl.asan_job_names(pl.planned_asan_run(r["lanes"], r["asan_run"])), [], f)
        suites = {"core": ["Foo"], "editor": ["Bar"], "htmlui": []}
        for f in ("engine/core/Foo.cpp", "editor/window/Inspector.h", "engine/core/serialization/RuntimeFields.gen.inc",
                  "libs/woff2/src/woff2_common.cc", "engine/libs/sokol/sokol_gfx.h", "editor/libs/draco/README.md",
                  "engine/CMakeLists.txt", "engine/cmake/JasperSanitizers.cmake", "CMakePresets.json",
                  "docker/linux.Dockerfile", "tools/build.sh", "tools/ci/gtest-gate.py"):
            for event in ("pull_request", "workflow_dispatch"):
                r = decide(event, plan([f, "docs/testing.md"], unit=suites))
                self.assertTrue(r["lanes"]["asan"]["run"], (f, event))
                self.assertEqual((r["asan_run"], r["asan_filter"]), (r["unit_run"], r["unit_filter"]), f)
        # a C++ change no unit test sees: neither
        r = decide("pull_request", plan(["editor/App.cpp"]))
        self.assertFalse(r["lanes"]["asan"]["run"])
        self.assertEqual(r["lanes"]["asan"]["why"], r["lanes"]["unit"]["why"])

    def test_the_asan_lanes_own_settings_run_every_test_under_it(self):
        # no selection sees a suppression file or the lane's job: both binaries, every test
        for p, definition in ((plan(["tools/sanitizers/ubsan.supp"], builds=()), ""),
                              (plan(["tools/sanitizers/lsan.supp", "editor/App.cpp"], unit={"core": [], "editor": ["App"], "htmlui": []}), ""),
                              (plan([".github/workflows/ci.yml"], builds=()), ".github/workflows/ci.yml (the asan job)")):
            r = decide("pull_request", p, asan_definition=definition)
            self.assertTrue(r["lanes"]["asan"]["run"], p["files"])
            self.assertEqual((r["asan_run"], r["asan_filter"]), ({"core": True, "editor": True}, {"core": "", "editor": ""}))
            self.assertIn("the lane's settings or definition", r["lanes"]["asan"]["why"])
            self.assertEqual(pl.asan_job_names(pl.planned_asan_run(r["lanes"], r["asan_run"])), ["core", "editor"])
        self.assertFalse(decide("pull_request", plan(["tools/sanitizers/ubsan.supp"], builds=()))["lanes"]["unit"]["run"])

    def test_a_pr_builds_macos_and_ios_only_for_an_apple_only_input(self):
        # macOS runners are the scarce ones, and the merge queue builds both before anything reaches main
        for f in ("engine/core/Foo.cpp", "editor/App.cpp", "engine/platform/linux/Window.cpp", "engine/shaderlib/lit.glsl",
                  "engine/CMakeLists.txt", "tools/ci/windows.sh", "docs/testing.md", ".github/actions/image/image.sh",
                  ".github/workflows/ci.yml"):
            for event in ("pull_request", "workflow_dispatch"):
                r = decide(event, plan([f], unit="all"))
                for name in pl.APPLE_LANES:
                    self.assertFalse(r["lanes"][name]["run"], (f, event, name))
                    self.assertIn("merge queue", r["lanes"][name]["why"])
                if f not in ("docs/testing.md", "tools/ci/windows.sh"):
                    self.assertTrue(r["lanes"]["linux"]["run"] and r["lanes"]["windows"]["run"], f)
        for f in ("engine/platform/apple/Renderer.mm", "engine/platform/apple/ios/Foo.mm", "engine/platform/mac/MacViewMetal.mm",
                  "engine/workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj", "engine/workspaces/xcode/ios/Info.plist",
                  "tools/xcode_sync_sources.py", "tools/particles/xcode_sync_particles.py", "tools/test_xcode_sync_sources.py",
                  "engine/shaders/msl21ios.h",
                  "tools/ci/macos.sh", "tools/ci/platform-common.sh", ".github/actions/report/action.yml"):
            r = decide("pull_request", plan([f, "editor/App.cpp"]))
            for name in pl.APPLE_LANES:
                self.assertTrue(r["lanes"][name]["run"], (f, name))
                self.assertIn(f, r["lanes"][name]["why"])
        # the merge queue builds macos for any change that builds (ios: below); a full run, the nightly and
        # the rollback both; a push macos (its cache)
        self.assertTrue(decide("merge_group", plan(["editor/App.cpp"]))["lanes"]["macos"]["run"])
        for name in pl.APPLE_LANES:
            self.assertTrue(decide("full", None)["lanes"][name]["run"], name)
            self.assertTrue(decide("nightly", None)["lanes"][name]["run"], name)
            for files in (["editor/App.cpp"], [".github/workflows/ci.yml"]):
                self.assertTrue(decide("pull_request", plan(files), full_selection=True)["lanes"][name]["run"], (files, name))
        self.assertTrue(decide("push", plan(["editor/App.cpp"]))["lanes"]["macos"]["run"])

    def test_the_queue_builds_macos_for_what_its_build_compiles_or_links(self):
        # macOS caps the queue (5 hosted runners and je-mac, a macos job a group): a change the macOS build
        # does not read leaves it out
        for mac in ("", None):
            r = decide("merge_group", plan(["tools/mcp/tests/test_a.py"], unit="all"), macos_inputs=mac)
            self.assertEqual(r["lanes"]["macos"]["run"], mac is None, mac)           # (None: not read: it runs)
            self.assertEqual("macos" in r["queue_off"], mac == "")
        for f in ("editor/util/ClipboardMac.mm", "engine/platform/mac/MacViewMetal.mm", "editor/platform/MacBundle.cpp",
                  "editor/util/ApplePrivacy.cpp", "engine/libs/sokol/sokol_gfx.h", "editor/resources/macos/Info.plist",
                  "engine/workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj", "tools/ci/macos.sh",
                  ".github/actions/ccache-save/trim.sh"):
            r = decide("merge_group", plan([f, "editor/App.cpp"]), macos_inputs="")
            self.assertTrue(r["lanes"]["macos"]["run"], f)
            self.assertNotIn("macos", r["queue_off"])
        # anything else the macOS build compiles or links: a mac-only break in plain C++ reached main while
        # the queue left those out (#744: a Linux-pinned hash in a test; #649: std::to_chars's availability)
        for f in ("editor/App.cpp", "engine/core/Foo.h", "engine/tests/core/physics/TilemapColliderLanding.cpp",
                  "engine/core/Foo.inc", "libs/lua/lua.c", "engine/libs/dav1d/src/x86/mc.asm", "CMakeLists.txt",
                  "engine/cmake/JasperSanitizers.cmake", "CMakePresets.json", "engine/shaderlib/lit.glsl",
                  "engine/project/main.cpp.in", "tools/fixtures/post-processing/Main Scene.scene"):
            r = decide("merge_group", plan([f]), macos_inputs="")
            self.assertTrue(r["lanes"]["macos"]["run"], f)
            self.assertIn(f, r["lanes"]["macos"]["why"])
            self.assertNotIn("macos", r["queue_off"])
        self.assertIn("compiles or links", decide("merge_group", plan(["editor/App.cpp"]), macos_inputs="")["lanes"]["macos"]["why"])
        # what it does not read: docs, Python tooling, MCP tests, another fixture's assets
        for files in (["docs/specs/S1.md"], ["docs/testing.md", "tools/ci/report.py", "tools/mcp/tests/test_a.py"],
                      ["tools/fixtures/pixel-fonts/assets/font.png"]):
            r = decide("merge_group", plan(files), macos_inputs="")
            self.assertFalse(r["lanes"]["macos"]["run"], files)
            if r["lanes"]["linux"]["run"]:
                self.assertIn("nothing the macOS build compiles or links", r["lanes"]["macos"]["why"])
                self.assertIn("macos", r["queue_off"])
        # a push: the whole lane when the queue left it out; its build only when the queue ran it
        self.assertTrue(decide("push", plan(["tools/mcp/tests/test_a.py"]), macos_inputs="")["macos_full"])
        self.assertFalse(decide("push", plan(["editor/Mac.mm"]), macos_inputs="")["macos_full"])
        self.assertFalse(decide("push", plan(["editor/App.cpp"]), macos_inputs="")["macos_full"])
        # a pull request keeps its own rule (APPLE_INPUTS), full runs and the nightly build it
        for f in ("engine/core/Engine.cpp", "CMakeLists.txt"):
            self.assertFalse(decide("pull_request", plan([f]), macos_inputs="x")["lanes"]["macos"]["run"], f)
        for event in ("full", "nightly"):
            self.assertTrue(decide(event, None)["lanes"]["macos"]["run"])
        # ci.yml runs the push's tests and the call CLI then (its Compile build on every push: the macos
        # ccache entry holds its objects)
        text = (HERE.parent.parent / pl.WORKFLOW).read_text()
        self.assertEqual(text.count("needs.changes.outputs.macos_full == 'true'"), 2)

    def test_a_push_builds_what_the_queue_builds(self):
        # PRs restore what a push saved and the queue only restores: with a push building what a PR builds,
        # the queue compiled Android's other three ABIs (6,306 of 8,407 compiles, 18-24 min) and web's two
        # extra gate projects (3,939 of 5,914, 13-15 min) cold in every run (main's runs of 2026-11-28)
        text = (HERE.parent.parent / pl.WORKFLOW).read_text()
        android = text[text.index("\n  android:\n"):text.index("\n  # ---", text.index("\n  android:\n"))]
        self.assertIn("ABIS: ${{ github.event_name == 'pull_request' && 'ANDROID_ABIS=arm64-v8a ' || '' }}", android)
        web = text[text.index("\n  web:\n"):text.index("\n  # ---", text.index("\n  web:\n"))]
        self.assertIn("EXTRA_BUILDS: ${{ github.event_name == 'merge_group' || github.event_name == 'push' "
                      "|| needs.changes.outputs.full == 'true' }}", web)
        self.assertIn("EXTRA_GATES: ${{ github.event_name == 'merge_group' || needs.changes.outputs.full == 'true' }}", web)
        # each extra project builds whenever the queue builds it, its gate runs only where the queue's does
        for project in ("core-utilities", "texture-formats"):
            step = web[web.rindex("\n      - name:", 0, web.index(f"web-{project}-build")):]
            step = step[:step.index("\n      - ", 1)]
            self.assertIn("if: env.EXTRA_BUILDS == 'true'", step, project)
            self.assertIn('if [[ "$EXTRA_GATES" == true ]]; then', step[:step.index(f"web-{project}-gate")], project)

    def test_the_macos_inputs_are_read_from_the_change(self):
        root = Path(tempfile.gettempdir())     # (no ci.yml in the change: definition_change reads nothing)
        self.assertIn("compiles or links", pl.macos_inputs(root, "base", ["docs/a.md", "engine/core/Plain.cpp"]))
        self.assertIn("compiles or links", pl.macos_inputs(root, "base", ["CMakeLists.txt"]))
        self.assertIn("Apple build alone", pl.macos_inputs(root, "base", ["engine/core/Plain.cpp", "editor/Mac.mm"]))
        self.assertEqual(pl.macos_inputs(root, "base", ["tools/ci/report.py", "tools/mcp/tests/test_a.py"]), "")

    def test_the_queue_builds_ios_only_for_an_apple_only_input(self):
        # a compile check with the Apple compiler the queue's macos lane runs on every change; macOS runners
        # are the bottleneck, and the nightly builds the Xcode project for iOS every night
        for files, expected_off in (
            (["editor/App.cpp"], ["web", "android", "ios", "website"]),
            (["engine/core/Foo.cpp", "engine/shaderlib/lit.glsl"], ["ios", "website"]),
            ([".github/workflows/ci.yml"], ["ios", "website"]),
        ):
            r = decide("merge_group", plan(files, unit="all"))
            self.assertFalse(r["lanes"]["ios"]["run"], files)
            self.assertIn("nightly", r["lanes"]["ios"]["why"])
            self.assertEqual([n for n in r["queue_off"] if n not in pl.PATH_LANES], expected_off, files)
            self.assertTrue(r["lanes"]["macos"]["run"], files)
        for f, expected_off in (
            ("engine/platform/apple/Renderer.mm", ["website"]),
            ("engine/workspaces/xcode/ios/Info.plist", ["website"]),
            ("tools/ci/macos.sh", ["web", "android", "website"]),
        ):
            r = decide("merge_group", plan([f, "editor/App.cpp"]))
            self.assertTrue(r["lanes"]["ios"]["run"] and r["lanes"]["macos"]["run"], f)
            self.assertEqual([n for n in r["queue_off"] if n not in (*pl.PATH_LANES, *pl.AFFECTED_LANES)], expected_off, f)
        # push keeps no ios (no cache); full and nightly build it; the rollback runs everything
        self.assertFalse(decide("push", plan(["editor/App.cpp"]))["lanes"]["ios"]["run"])
        for event in ("full", "nightly"):
            self.assertTrue(decide(event, None)["lanes"]["ios"]["run"], event)
        r = decide("merge_group", plan(["editor/App.cpp"]), full_selection=True)
        self.assertTrue(r["lanes"]["ios"]["run"])
        self.assertEqual(r["queue_off"], ["website"])
        # nightly.yml builds the Xcode project for iOS every night, whatever changed
        nightly = (HERE.parent.parent / ".github/workflows/nightly.yml").read_text()
        start = nightly.index("\n  ios:\n")
        end = re.search(r"\n  [A-Za-z0-9_-]+:\n", nightly[start + 1:])
        job = nightly[start:start + 1 + end.start()] if end else nightly[start:]
        self.assertIn("run: tools/ci/macos.sh xcode ios", job)
        # (but a dry run's, which builds the release only)
        self.assertNotIn("if:", job.split("steps:")[0].replace("\n    if: ${{ !inputs.dry_run }}", ""))

    def test_a_pr_runs_its_blocking_lanes_only_while_the_variable_is_off(self):
        # PR_ADVISORY_LANES=off while GitHub's 60 concurrent jobs are the bottleneck: as the merge queue,
        # the advisory test lanes are left to main's advisory run
        p = plan(["engine/core/Foo.cpp", "engine/platform/apple/Renderer.mm"], unit="all", mcp=["test_a.py"])
        on = decide("pull_request", p, advisory=ADVISORY)
        self.assertTrue(all(on["lanes"][n]["run"] for n in ("unit", "asan", "htmlui", "mcp", "smoke")))
        off = decide("pull_request", p, advisory=ADVISORY, pr_advisory=False, affected=False)
        self.assertEqual(runs(off), {"changes", "lint", "linux-clang", *pl.PLATFORM_LANES})
        self.assertEqual(off["advisory_off"], ["unit", "asan", "htmlui", "mcp", "smoke", "windows-editor-tests"])
        # the affected tests run and block whatever the variable says (AFFECTED_TESTS, unless off)
        blocking = decide("pull_request", p, advisory=ADVISORY, pr_advisory=False)
        self.assertEqual(runs(blocking), {"changes", "lint", "linux-clang", *pl.PLATFORM_LANES, *pl.AFFECTED_LANES})
        self.assertEqual((blocking["advisory_off"], blocking["blocking"]), (["asan", "smoke", "windows-editor-tests"],
                                                                            ["unit", "htmlui", "mcp"]))
        self.assertEqual(off["build_only"], ["windows-editor-tests"])
        self.assertIn(pl.PR_ADVISORY_VARIABLE, off["lanes"]["unit"]["why"])
        self.assertEqual(off["mcp"]["mode"], "none")
        # only a pull request: the queue, a push, the advisory run and full runs as before
        for event in ("merge_group", "push", "advisory", "full"):
            self.assertEqual(decide(event, p, advisory=ADVISORY, pr_advisory=False), decide(event, p, advisory=ADVISORY), event)
        # a lane taken off ADVISORY_LANES blocks, so it runs
        self.assertTrue(decide("pull_request", p, advisory=("mcp",), pr_advisory=False, affected=False)["lanes"]["unit"]["run"])

    def test_the_queue_the_advisory_run_and_the_rollback_keep_asan(self):
        p = plan(["tools/ci/report.py"], unit="all")
        # the merge queue: unchanged, every unit test under ASan unless it is advisory
        r = decide("merge_group", p)
        self.assertTrue(r["lanes"]["asan"]["run"])
        self.assertEqual(r["asan_run"], {"core": True, "editor": True})
        self.assertIn("asan", decide("merge_group", p, advisory=ADVISORY)["advisory_off"])
        # the advisory run covers what a PR left out
        r = decide("advisory", p, advisory=ADVISORY)
        self.assertTrue(r["lanes"]["asan"]["run"])
        self.assertEqual(pl.asan_job_names(pl.planned_asan_run(r["lanes"], r["asan_run"])), ["core", "editor"])
        # the rollback switch and no plan: every lane
        self.assertTrue(decide("pull_request", p, full_selection=True)["lanes"]["asan"]["run"])
        self.assertTrue(decide("pull_request", None, "exit 2")["lanes"]["asan"]["run"])
        self.assertTrue(decide("pull_request", plan([".github/workflows/ci.yml"], builds=()), full_selection=True)["lanes"]["asan"]["run"])

    def test_the_windows_backend_legs_build_only_for_their_inputs(self):
        # engine-d3d11 and engine-vulkan (60-97 min each) set the merge queue's floor, and only catch code that
        # compiles for their backend alone: a PR, a dispatch, the queue and the advisory run build them for
        # their own inputs; the nightly builds both every night
        both, glcore = list(pl.WINDOWS_PARTS), ["editor", "engine-glcore"]
        tmp = Path(tempfile.mkdtemp(prefix="plan-lanes-windows-"))
        self.addCleanup(shutil.rmtree, tmp, True)
        texts = {"engine/core/Guarded.cpp": "#if defined(SOKOL_GLCORE)\nint a;\n#else\nint b;\n#endif\n",
                 "engine/core/render/Readback.cpp": "ID3D11Texture2D* staging;\n",
                 "engine/core/texture/Formats.h": "VkFormat format = VK_FORMAT_R8_UNORM;\n",
                 "engine/tests/support/Context.cpp": "// the lavapipe Vulkan device\n",
                 "editor/procmat/Device.cpp": "#ifdef SOKOL_D3D11\n#endif\n",
                 "engine/core/Generic.cpp": "int generic; // sg_make_buffer\n",
                 "engine/platform/mac/View.mm": "#if defined(SOKOL_METAL)\n#endif\n",
                 "engine/platform/linux/Window.cpp": "#if defined(SOKOL_VULKAN)\n#endif\n",
                 "editor/backend/BackendWin.cpp": "ID3D11Device* device;\n",
                 "engine/core/Notes.md": "D3D11 and Vulkan\n",
                 "engine/CMakeLists.txt": "if(WIN32)\n  add_definitions(-DSOKOL_D3D11)\nendif()\n",
                 "engine/tests/core/CMakeLists.txt": "add_executable(core-tests a.cpp)\n"}
        for rel, text in texts.items():
            (tmp / rel).parent.mkdir(parents=True, exist_ok=True)
            (tmp / rel).write_text(text)

        def legs(event, files, definition="", **extra):
            p = plan(files, unit="all") if files is not None else None
            # (the advisory run: for windows-editor-tests)
            r = decide(event, p, "exit 2", advisory=ADVISORY)
            return pl.windows_legs(event, p, r, pl.windows_inputs(tmp, files or [], definition), **extra), r

        for event in pl.WINDOWS_SCOPED:
            # editor-only changes outside editor/procmat/ skip engine-glcore too (only editor leg runs)
            for files in (["editor/App.cpp"], ["editor/backend/BackendWin.cpp"]):
                parts, r = legs(event, files)
                self.assertEqual(parts, ["editor"], (event, files))
                self.assertIn("not engine-glcore or engine-d3d11 or engine-vulkan", r["lanes"]["windows"]["why"])
            for files in (["engine/core/Generic.cpp", "engine/core/Gone.cpp"], ["engine/platform/mac/View.mm"],
                          ["engine/platform/linux/Window.cpp"], ["engine/core/Notes.md"],
                          ["engine/core/render/LightingTiers.cpp", "engine/core/ecs/World.cpp", "tools/ci/macos.sh"],
                          ["engine/tests/core/CMakeLists.txt"]):
                parts, r = legs(event, files)
                self.assertEqual(parts, glcore, (event, files))
                self.assertIn("not engine-d3d11 or engine-vulkan", r["lanes"]["windows"]["why"])
                self.assertIn("nightly", r["lanes"]["windows"]["why"])
        # their inputs: every backend's, then each one's own
        for files, expect in ((["engine/renders/sokol/SokolSystem.cpp"], both), (["engine/libs/sokol/sokol_gfx.h"], both),
                              (["engine/libs/shadercompiler/libs/spirv-cross/spirv_hlsl.cpp"], both),
                              (["engine/shaderlib/lit.frag"], both), (["engine/shaders/hlsl5.h"], both),
                              (["engine/core/shader/ShaderVariantCompiler.cpp"], both), (["engine/core/pool/ShaderPool.cpp"], both),
                              (["engine/platform/win/D3D11Context.cpp"], both), (["engine/CMakePresets.json"], both),
                              # (a CMake file without a diff: every line of it)
                              (["engine/CMakeLists.txt"], both),
                              (["engine/cmake/JasperWarnings.cmake"], both), (["tools/ci/windows.sh"], both),
                              (["tools/ci/platform-common.sh"], both), ([".github/actions/report/action.yml"], both),
                              (["engine/platform/common/VulkanContext.cpp"], [*glcore, "engine-vulkan"]),
                              # what a changed file's code says
                              (["engine/core/Guarded.cpp"], both), (["editor/procmat/Device.cpp"], both),
                              (["engine/core/render/Readback.cpp"], [*glcore, "engine-d3d11"]),
                              (["engine/core/texture/Formats.h", "editor/App.cpp"], [*glcore, "engine-vulkan"]),
                              (["engine/tests/support/Context.cpp"], [*glcore, "engine-vulkan"])):
            for event in ("pull_request", "merge_group"):
                parts, r = legs(event, files)
                self.assertEqual(parts, expect, (event, files))
                self.assertIn(files[0], r["lanes"]["windows"]["why"])
        # the windows job or the workflow's env (definition_change)
        parts, r = legs("merge_group", [pl.WORKFLOW], f"{pl.WORKFLOW} (the windows job or the workflow's env)")
        self.assertEqual(parts, both)
        # every leg: a push (the Vulkan SDK's cache), a full run, the nightly, no plan, the rollback
        for event, files in (("push", ["editor/App.cpp"]), ("full", None), ("nightly", None), ("pull_request", None),
                             ("merge_group", None)):
            self.assertEqual(legs(event, files)[0], both, (event, files))
        self.assertEqual(legs("merge_group", ["editor/App.cpp"], full_selection=True)[0], both)
        # a dispatch that forces a leg onto a runner builds it
        self.assertEqual(legs("workflow_dispatch", ["engine/core/Generic.cpp"], forced={"windows-engine-d3d11": "je-win"})[0],
                         [*glcore, "engine-d3d11"])
        # no lane, no legs
        self.assertEqual(legs("pull_request", ["docs/specs/S1.md"])[0], [])

    def test_the_backend_markers_find_the_real_backend_code(self):
        # this tree's backend-specific files are found by their text, and a generic one is not
        root = HERE.parent.parent
        for f, legs in (("engine/core/Engine.cpp", ("engine-d3d11", "engine-vulkan")),
                        ("engine/core/render/FrameReadback.cpp", ("engine-d3d11", "engine-vulkan")),
                        ("engine/core/render/VulkanRobustness.h", ("engine-vulkan",)),
                        ("engine/core/render/FramebufferRender.cpp", ("engine-d3d11",)),
                        ("engine/tests/support/HeadlessContext.cpp", ("engine-d3d11", "engine-vulkan")),
                        ("editor/procmat/ProceduralGpuEvaluator.cpp", ("engine-vulkan",)),
                        ("engine/core/component/Transform.h", ())):
            self.assertTrue((root / f).is_file(), f)
            found = pl.windows_inputs(root, [f])
            self.assertEqual(tuple(leg for leg in pl.WINDOWS_BACKEND_LEGS if found[leg]), legs, (f, found))

    def test_unit_jobs(self):
        # Intra-runner parallel GTest (UNIT_PARALLEL=4) runs inside one VM per test binary
        self.assertEqual(pl.unit_job_names({"core": True, "editor": True}), ["core", "editor"])
        self.assertEqual(pl.unit_job_names({"core": False, "editor": True}), ["editor"])
        self.assertEqual(pl.unit_job_names({"core": True, "editor": False}), ["core"])
        self.assertEqual(pl.unit_job_names({"core": False, "editor": False}), [])
        self.assertEqual(pl.unit_job_names({"core": True, "editor": True}, split=False), ["core", "editor"])

    def test_htmlui_jobs(self):
        # Intra-runner parallel GTest (HTMLUI_PARALLEL=4) runs inside one VM
        self.assertEqual(pl.htmlui_job_names(True), ["htmlui"])
        self.assertEqual(pl.htmlui_job_names(True, split=False), ["htmlui"])
        self.assertEqual(pl.htmlui_job_names(False), [])

    def test_asan_jobs(self):
        # one job per test binary: in one job the cold core build, its tests and the editor's build left
        # the editor's tests no time (merge-queue runs 44582666848, 44487933891)
        self.assertEqual(pl.asan_job_names({"core": True, "editor": True}), ["core", "editor"])
        self.assertEqual(pl.asan_job_names({"core": False, "editor": True}), ["editor"])
        self.assertEqual(pl.asan_job_names({"core": False, "editor": False}), [])


SITE = ["website/src/App.tsx", "website/package-lock.json", "website/public/CNAME"]
ENGINE = ["engine/core/Foo.cpp"]


class Website(unittest.TestCase):
    """The website lane (the owner, 2026-12-06): website/ plans it alone, nothing else plans it but its own
    definition, a push to main, the advisory run and the nightly never run it."""

    def test_website_only_plans_the_website_lane_alone(self):
        for event in ("pull_request", "merge_group", "workflow_dispatch"):
            r = decide(event, plan(SITE, builds=()), advisory=ADVISORY)
            self.assertEqual(runs(r), {"changes", "website"}, event)
            self.assertIn("website/src/App.tsx changed", r["lanes"]["website"]["why"])
            self.assertIn("only the website changed", r["lanes"]["linux"]["why"])
            self.assertEqual((r["mcp"]["mode"], r["unit_run"]), ("none", {"core": False, "editor": False}), event)
        # the queue's Check accepts every other lane's skip (check_gate.py: the queue skips no lane else)
        r = decide("merge_group", plan(SITE, builds=()), advisory=ADVISORY)
        self.assertEqual(sorted(r["queue_off"]), sorted(n for n in pl.LANES[1:] if n != "website"))
        # a push to main: nothing (website.yml deploys the site), so no advisory run; the advisory run and the nightly neither
        r = decide("push", plan(SITE, builds=()), advisory=ADVISORY)
        self.assertEqual(runs(r), {"changes"})
        self.assertIn(pl.WEBSITE_WORKFLOW, r["lanes"]["website"]["why"])
        self.assertFalse(r["dispatch_advisory"])
        self.assertEqual(runs(decide("advisory", plan(SITE, builds=()), advisory=ADVISORY)), {"changes"})

    def test_engine_only_plans_no_website_lane(self):
        for event in ("pull_request", "merge_group", "workflow_dispatch", "push"):
            r = decide(event, plan(ENGINE, unit="all", mcp=["test_a.py"]), advisory=ADVISORY)
            self.assertFalse(r["lanes"]["website"]["run"], event)
            self.assertTrue(r["lanes"]["linux"]["run"], event)
            self.assertEqual("website" in r["queue_off"], event == "merge_group", event)
        self.assertIn("nothing of the website changed", decide("pull_request", plan(ENGINE))["lanes"]["website"]["why"])

    def test_a_mixed_change_plans_both(self):
        for event in ("pull_request", "merge_group"):
            engine = decide(event, plan(ENGINE, unit="all", mcp=["test_a.py"]), advisory=ADVISORY)
            mixed = decide(event, plan(ENGINE + SITE, unit="all", mcp=["test_a.py"]), advisory=ADVISORY)
            self.assertEqual(runs(mixed), runs(engine) | {"website"}, event)
            self.assertNotIn("website", mixed["queue_off"], event)
            self.assertEqual(mixed["mcp"], engine["mcp"], event)
        # a push builds the engine's lanes, never the site's
        r = decide("push", plan(ENGINE + SITE))
        self.assertEqual(runs(r), runs(decide("push", plan(ENGINE))))

    def test_its_own_definition_plans_it(self):
        # ci.yml's website job or its rule in plan_lanes.py (website_inputs reads them: Runs)
        for files, found in (([pl.WORKFLOW], f"{pl.WORKFLOW} (the website job)"),
                             ([pl.PLANNER], f"{pl.PLANNER} (the website lane's rule)")):
            r = decide("pull_request", plan(files, builds=()), website_inputs=found)
            self.assertTrue(r["lanes"]["website"]["run"], files)
            self.assertIn(found, r["lanes"]["website"]["why"])
            r = decide("merge_group", plan(files, builds=()), website_inputs=found)
            self.assertTrue(r["lanes"]["website"]["run"], files)
            self.assertNotIn("website", r["queue_off"])
            self.assertFalse(decide("pull_request", plan(files, builds=()), website_inputs="")["lanes"]["website"]["run"])

    def test_the_deploy_workflow_plans_lint_alone(self):
        # actionlint is all that reads .github/workflows/website.yml: not every lane, as another .github/ change
        for event in ("pull_request", "merge_group"):
            r = decide(event, plan([pl.WEBSITE_WORKFLOW], builds=()))
            self.assertEqual(runs(r), {"changes", "lint"}, event)
            self.assertIn("actionlint", r["lanes"]["lint"]["why"])
        r = decide("merge_group", plan([pl.WEBSITE_WORKFLOW], builds=()))
        self.assertEqual(sorted(r["queue_off"]), sorted(n for n in pl.LANES[1:] if n != "lint"))
        self.assertEqual(runs(decide("push", plan([pl.WEBSITE_WORKFLOW], builds=()))), {"changes"})
        # and with the site: lint and the website lane
        self.assertEqual(runs(decide("pull_request", plan([pl.WEBSITE_WORKFLOW, *SITE], builds=()))), {"changes", "lint", "website"})

    def test_ci_yml_runs_the_lane_as_planned(self):
        text = (HERE.parent.parent / pl.WORKFLOW).read_text()
        job = text[text.index("\n  website:\n"):]
        job = job[:job.index("\n  # ---")]
        self.assertIn("if: needs.changes.outputs.run_website == 'true'", job)
        self.assertIn("node-version-file: website/.nvmrc", job)
        self.assertIn("hashFiles('website/package-lock.json')", job)
        for command in ("npm ci", "npm run check", "npm run build"):
            self.assertIn(f"cd website && {command}'", job, command)
        self.assertIn("run_website: ${{ steps.plan.outputs.run_website }}", text)
        # a push of the site alone starts no run; the deploy workflow runs for exactly those paths
        self.assertIn('paths-ignore: ["website/**", ".github/workflows/website.yml"]', text)
        deploy = (HERE.parent.parent / pl.WEBSITE_WORKFLOW).read_text()
        self.assertIn('paths: ["website/**", ".github/workflows/website.yml"]', deploy)


TEST_FILE = """CI = True
EDITOR = {{"create": True}}
{extra}
async def test_one():
    pass

async def test_two():
    pass

for _i in range(2):
    async def _made():
        pass
    globals()[f"test_made_{{_i}}"] = _made
    _made.__name__ = f"test_made_{{_i}}"
"""


def sh(cwd: Path, *args: str) -> str:
    return subprocess.run(list(args), cwd=str(cwd), check=True, capture_output=True, text=True).stdout


NOW = 1_800_000_000.0
REPO = "Arakuma-Studio/JasperEngine"


def state(age=30, saturated=("macos", "linux", "windows"), **runners):
    """A runner state (state.json of plan_lanes.STATE_BRANCH): every overflow runner online and idle unless given."""
    r = {label: {"online": True, "busy": False, "fit": True} for label in pl.OVERFLOW}
    for label, entry in runners.items():
        r[label.replace("_", "-")].update(entry)
    return {"t": NOW - age, "os": {o: {"saturated": o in saturated, "running": 5, "queued": 3} for o in ("macos", "linux", "windows")},
            "runners": r}


JOBS = {"lint": "linux", "linux": "linux", "unit-core": "linux", "unit-editor-1": "linux", "asan-editor": "linux",
        "mcp-1": "linux", "windows-editor": "windows", "windows-engine-glcore": "windows", "windows-engine-d3d11": "windows",
        "windows-engine-vulkan": "windows", "windows-compile": "windows", "macos": "macos", "ios": "macos"}


def route(st, trigger="pull_request", head=REPO, attempt=1, disabled="", force=None, jobs=JOBS, run_id="42", namespace=""):
    return pl.route(jobs, st, NOW, trigger, head, REPO, attempt, disabled, force, run_id=run_id, namespace=namespace)


def overflowed(runs_on):
    return {job: label for job, label in runs_on.items() if label not in pl.HOSTED.values()}


class PathLanes(unittest.TestCase):
    """The lanes a path filter plans (docs/specs/S102-prebuilt-engine-library.md R16, AC9, §10): linux-clang for
    an engine or Linux toolchain change, prebuilt-enginelib-linux for the archive path; neither for the rest."""

    # one change to each R16 input (a CMake module of the archive's, its packaging, the editor's selection code,
    # the R18 toolchain description); engine/CMakeLists.txt by content: test_the_archive_settings_are_read_from_cmake
    R16 = ("engine/cmake/JasperEngineLib.cmake", "engine/cmake/JasperPrebuiltEngine.cmake", "tools/players/package_player.py",
           "tools/players/package_enginelib.py", "editor/ExporterPrebuilt.cpp", "editor/players/EngineLibrary.cpp",
           "tools/toolchains/linux-clang.json")

    def test_the_path_lanes_run_for_their_inputs(self):
        for event in ("pull_request", "merge_group", "push", "workflow_dispatch"):
            for f in self.R16:
                r = decide(event, plan([f]))
                self.assertTrue(r["lanes"]["prebuilt-enginelib-linux"]["run"], (event, f))
                self.assertIn(f, r["lanes"]["prebuilt-enginelib-linux"]["why"])
            # an unrelated engine change: linux-clang only (and its why names the file)
            r = decide(event, plan(["engine/core/Foo.cpp"]))
            self.assertEqual((r["lanes"]["linux-clang"]["run"], r["lanes"]["prebuilt-enginelib-linux"]["run"]), (True, False), event)
            self.assertIn("engine/core/Foo.cpp", r["lanes"]["linux-clang"]["why"])
            self.assertIn("ENGINELIB_PATHS", r["lanes"]["prebuilt-enginelib-linux"]["why"])
            # the toolchain description is both lanes' input; an editor-only change neither's
            r = decide(event, plan(["tools/toolchains/linux-clang.json"]))
            self.assertTrue(r["lanes"]["linux-clang"]["run"] and r["lanes"]["prebuilt-enginelib-linux"]["run"], event)
            r = decide(event, plan(["editor/window/Inspector.cpp"]))
            self.assertFalse(r["lanes"]["linux-clang"]["run"] or r["lanes"]["prebuilt-enginelib-linux"]["run"], event)
        # what the plan read of engine/CMakeLists.txt decides there (enginelib_inputs), not its path
        r = decide("pull_request", plan(["engine/CMakeLists.txt"]), enginelib_inputs="")
        self.assertEqual((r["lanes"]["linux-clang"]["run"], r["lanes"]["prebuilt-enginelib-linux"]["run"]), (True, False))
        r = decide("pull_request", plan(["engine/CMakeLists.txt"]), enginelib_inputs="engine/CMakeLists.txt (a change in a "
                                                                                     "command that names PER_GAME)")
        self.assertIn("names PER_GAME", r["lanes"]["prebuilt-enginelib-linux"]["why"])

    def test_the_queue_plans_their_skip(self):
        # Check fails a lane the merge queue skips unless the plan says it meant to (queue_off)
        r = decide("merge_group", plan(["editor/App.cpp"]), advisory=ADVISORY)
        self.assertLessEqual(set(pl.PATH_LANES), set(r["queue_off"]))
        r = decide("merge_group", plan(["engine/core/Foo.cpp", "tools/players/package_player.py"]), advisory=ADVISORY)
        self.assertFalse(set(pl.PATH_LANES) & set(r["queue_off"]))
        # advisory while it proves itself (ADVISORY_LANES), but no QUEUE_DEFERRABLE lane: the queue still runs it
        self.assertTrue(decide("merge_group", plan(["tools/players/package_player.py"]),
                               advisory=(*ADVISORY, "prebuilt-enginelib-linux"))["lanes"]["prebuilt-enginelib-linux"]["run"])
        self.assertNotIn("prebuilt-enginelib-linux", pl.QUEUE_DEFERRABLE)

    def test_every_lane_else(self):
        for event, p in (("full", None), ("nightly", None), ("pull_request", plan([".github/workflows/ci.yml"])),
                         ("pull_request", None), ("merge_group", None), ("push", None)):
            r = decide(event, p, "no plan")
            self.assertTrue(all(r["lanes"][n]["run"] for n in pl.PATH_LANES), (event, p))
        r = decide("pull_request", plan(["editor/App.cpp"]), full_selection=True)
        self.assertTrue(all(r["lanes"][n]["run"] for n in pl.PATH_LANES))
        # a path nothing reads runs neither
        self.assertFalse(any(decide("pull_request", plan(["docs/specs/S102.md"]))["lanes"][n]["run"] for n in pl.PATH_LANES))

    def test_the_lane_of_a_job(self):
        self.assertEqual([pl.lane_of(j) for j in ("linux", "linux-clang", "prebuilt-enginelib-linux", "unit-editor-1",
                                                  "windows-engine-d3d11", "mcp-3")],
                         ["linux", "linux-clang", "prebuilt-enginelib-linux", "unit", "windows", "mcp"])

    def test_the_archive_settings_are_read_from_cmake(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            sh(root, "git", "init", "-q", "-b", "main")
            def commit(path, text):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(text)
                sh(root, "git", "add", "-A")
                sh(root, "git", "-c", "user.email=a@b", "-c", "user.name=a", "commit", "-qm", path)
                return sh(root, "git", "rev-parse", "HEAD").strip()
            units = "".join(f"    core/x/Unit{i}.cpp\n" for i in range(30))
            cm = ("cmake_minimum_required(VERSION 3.20)\n" + "".join(f"set(A{i} {i})\n" for i in range(40))
                  + "set(JASPERENGINE_PER_GAME_UNITS\n" + units + ")\n" + "".join(f"set(B{i} {i})\n" for i in range(40))
                  + "if(JASPERENGINE_PREBUILT_ENGINE)\n  set(IMPORTED_LIBS a b)\nendif()\n")
            base = commit("engine/CMakeLists.txt", cm)
            self.assertEqual(pl.enginelib_inputs(root, base, ["engine/CMakeLists.txt"]), "")
            # an entry deep in the R6 list (no marker within 10 lines of it), and a line inside the prebuilt path's block
            for old, new in (("core/x/Unit20.cpp", "core/x/Unit20b.cpp"), ("set(IMPORTED_LIBS a b)", "set(IMPORTED_LIBS a c)")):
                head = commit("engine/CMakeLists.txt", cm.replace(old, new))
                self.assertIn("engine/CMakeLists.txt (a change in a command that names", pl.enginelib_inputs(root, base, ["engine/CMakeLists.txt"]), new)
                commit("engine/CMakeLists.txt", cm)
            # an unrelated line of the same file, and a path of the archive's
            head = commit("engine/CMakeLists.txt", cm.replace("set(B2 2)", "set(B2 3)"))
            self.assertEqual(pl.enginelib_inputs(root, base, ["engine/CMakeLists.txt"]), "")
            self.assertEqual(pl.enginelib_inputs(root, base, ["engine/CMakeLists.txt", "tools/players/package_enginelib.py"]),
                             "tools/players/package_enginelib.py")
            self.assertTrue(head)


class Routing(unittest.TestCase):
    def test_hosted_first_an_idle_runner_only_when_hosted_is_saturated(self):
        runs_on, notes = route(state(saturated=()))
        self.assertEqual(runs_on, {job: pl.HOSTED[os_] for job, os_ in JOBS.items()})
        self.assertTrue(any("je-mac: hosted macos runners not saturated" in n for n in notes), notes)
        # saturated: each runner its best job (the Mac both macOS jobs: TAKES)
        runs_on, notes = route(state())
        self.assertEqual(overflowed(runs_on), {"macos": "je-mac", "ios": "je-mac", "linux": "je-linux",
                                               "windows-engine-d3d11": "je-win"})
        self.assertEqual((runs_on["windows-editor"], runs_on["mcp-1"]), ("windows-latest", "ubuntu-latest"))
        # only the saturated OS
        self.assertEqual(overflowed(route(state(saturated=("macos",)))[0]), {"macos": "je-mac", "ios": "je-mac"})
        # the next job of its list when the best one is not planned
        self.assertEqual(overflowed(route(state(saturated=("macos",)), jobs={"ios": "macos", "linux": "linux"})[0]), {"ios": "je-mac"})
        self.assertEqual(overflowed(route(state(saturated=("linux",)), jobs={"lint": "linux", "web": "linux"})[0]), {"web": "je-linux"})

    def test_the_merge_queue_takes_the_mac_as_soon_as_a_hosted_macos_job_waits(self):
        # the queue is the critical path: no need for all five hosted macOS runners busy
        st = state(saturated=())
        st["os"]["macos"].update(running=2, queued=1)
        self.assertEqual(overflowed(route(st, trigger="merge_group")[0]), {"macos": "je-mac", "ios": "je-mac"})
        # a pull request keeps the stricter rule; other OSes too
        self.assertEqual(overflowed(route(st, trigger="pull_request")[0]), {})
        st["os"]["linux"].update(running=2, queued=4)
        self.assertNotIn("je-linux", overflowed(route(st, trigger="merge_group")[0]).values())
        # nothing waits: hosted
        st["os"]["macos"].update(queued=0)
        self.assertEqual(overflowed(route(st, trigger="merge_group")[0]), {})
        # a runner never takes a job it cannot do: the Windows editor leg, an MCP shard
        self.assertEqual(overflowed(route(state(), jobs={"windows-editor": "windows", "mcp-1": "linux"})[0]), {})

    def test_an_offline_busy_unfit_or_disabled_runner_takes_nothing(self):
        for st, disabled, why in ((state(je_mac={"online": False}), "", "je-mac: offline"),
                                  (state(je_mac={"busy": True}), "", "je-mac: busy"),
                                  (state(je_mac={"fit": False, "why": "12 GB free"}), "", "je-mac: unfit (12 GB free)"),
                                  (state(), "je-mac", "je-mac: off (SELF_HOSTED_DISABLED)"),
                                  (state(), "je-win,je-mac", "je-mac: off")):
            runs_on, notes = route(st, disabled=disabled)
            self.assertEqual(runs_on["macos"], "macos-latest", why)
            self.assertTrue(any(why in n for n in notes), (why, notes))
        self.assertEqual(overflowed(route(state(), disabled="all")[0]), {})
        self.assertTrue(route(state(je_mac={"busy": True}))[0]["linux"] == "je-linux")

    def test_nothing_paid_github_first_then_the_users_machines(self):
        # (the Blacksmith tier was removed: a deep backlog with every machine busy still waits for GitHub)
        st = state(je_mac={"busy": True}, je_linux={"busy": True}, je_win={"busy": True})
        for o in st["os"].values():
            o.update(queued=500, running=60)
        for trigger in ("merge_group", "push", "pull_request", "workflow_dispatch"):
            runs_on, notes = route(st, trigger=trigger)
            self.assertEqual(set(runs_on.values()) - set(pl.HOSTED.values()), set(), trigger)
        allowed = set(pl.HOSTED.values()) | set(pl.OVERFLOW)
        self.assertTrue(set(route(state(), trigger="merge_group")[0].values()) <= allowed)
        force, bad = pl.parse_force("macos=blacksmith-6vcpu-macos-26 linux=blacksmith-4vcpu-ubuntu-2404")
        self.assertEqual((force, len(bad)), ({}, 2))

    def test_a_stale_or_missing_state_means_no_overflow_runner(self):
        for st, why in ((None, "no runner state"), ({}, "no runner state"), ("garbage", "no runner state"),
                        (state(age=301), "301 s old"), (state(age=-3600), "-3600 s old")):
            runs_on, notes = route(st)
            self.assertEqual(overflowed(runs_on), {}, why)
            self.assertTrue(any(why in n for n in notes), (why, notes))
        self.assertEqual(overflowed(route(state(age=299))[0])["macos"], "je-mac")

    def test_never_a_forks_pull_request(self):
        for trigger, head in (("pull_request", "someone/JasperEngine"), ("pull_request", ""), ("pull_request_target", REPO),
                              ("schedule", REPO), ("workflow_run", REPO), ("", REPO)):
            runs_on, notes = route(state(), trigger=trigger, head=head)
            self.assertEqual(overflowed(runs_on), {}, (trigger, head))
            self.assertTrue(notes[0].startswith("hosted only:"), notes)
        for trigger in ("pull_request", "push", "merge_group", "workflow_dispatch"):
            self.assertEqual(overflowed(route(state(), trigger=trigger)[0])["macos"], "je-mac", trigger)
        # a fork cannot force one either
        self.assertEqual(overflowed(route(state(), head="someone/JasperEngine", force={"macos": "je-mac"})[0]), {})

    def test_a_rerun_after_a_runner_went_away_stays_hosted(self):
        # the watchdog reruns a run whose runner went away and lists it in the state's hosted_only: the
        # rerun must not wait for it again; a forced dispatch's rerun, or a rerun of an unknown run, neither
        held = dict(state(), hosted_only=["42", 7])
        for st, force, run_id in ((held, None, "42"), (held, None, "7"), (state(), {"macos": "je-mac"}, "42"), (state(), None, "")):
            runs_on, notes = route(st, trigger="workflow_dispatch", attempt=2, force=force, run_id=run_id)
            self.assertEqual(overflowed(runs_on), {}, (force, run_id))
            self.assertIn("attempt 2", notes[0])
        # its rerun to reach an idle runner (the watchdog's other reroute) routes as a first attempt does
        runs_on, notes = route(held, trigger="workflow_dispatch", attempt=2, run_id="43")
        self.assertEqual(overflowed(runs_on)["macos"], "je-mac")

    def test_a_dispatch_forces_a_runner_whatever_the_state(self):
        force, bad = pl.parse_force("macos=je-mac, lint=je-linux windows-engine-glcore=je-win ios=je-pi linux")
        self.assertEqual(force, {"macos": "je-mac", "lint": "je-linux", "windows-engine-glcore": "je-win"})
        self.assertEqual(len(bad), 2)
        for st in (None, state(saturated=(), je_mac={"online": False})):
            runs_on, notes = route(st, trigger="workflow_dispatch", force=force)
            self.assertEqual(overflowed(runs_on), force)
        # only a dispatch, only a job of the plan on a runner of its OS
        self.assertEqual(overflowed(route(None, trigger="push", force=force)[0]), {})
        runs_on, notes = route(None, trigger="workflow_dispatch", force={"macos": "je-win", "web": "je-linux"})
        self.assertEqual(overflowed(runs_on), {})
        self.assertEqual(len(notes), 2)

    def test_a_forced_dispatch_runs_only_the_forced_lanes(self):
        r = decide("workflow_dispatch", plan(["engine/core/Foo.cpp"], unit="all", mcp=["test_a.py"]))
        pl.restrict_to_forced(r, {"macos": "je-mac", "windows-engine-d3d11": "je-win"})
        # (macos too, though no Apple input changed: the dispatch tests the runner)
        self.assertEqual(runs(r), {"changes", "macos", "windows"})
        self.assertEqual((r["mcp"]["mode"], r["unit_run"], r["asan_run"]["core"]), ("none", {"core": False, "editor": False}, False))

    def test_the_planned_jobs_are_ci_yml_s_jobs(self):
        r = decide("merge_group", plan(["engine/core/Foo.cpp", "engine/platform/apple/Renderer.mm"], unit="all",
                                       mcp=["test_a.py"]))
        doc = dict(r, unit_jobs=pl.unit_job_names(r["unit_run"]), asan_jobs=pl.asan_job_names(r["asan_run"]),
                   htmlui_jobs=pl.htmlui_job_names(r["lanes"]["htmlui"]["run"]), mcp=dict(r["mcp"], shards=["1", "2"]))
        jobs = pl.planned_jobs(doc)
        self.assertEqual(set(jobs), {"lint", "linux", "htmlui", "smoke", "web", "android", "unit-core",
                                     "unit-editor", "asan-core", "asan-editor", "mcp-1", "mcp-2", "windows-editor",
                                     "windows-engine-glcore", "windows-engine-d3d11", "windows-engine-vulkan",
                                     "macos", "ios", "linux-clang"})
        # the windows legs the plan builds (windows_parts); compile-smoke runs inline in windows-editor
        jobs_without = pl.planned_jobs(dict(doc, windows_parts=["editor", "engine-glcore"]))
        self.assertEqual(set(jobs) - set(jobs_without), {"windows-engine-d3d11", "windows-engine-vulkan"})
        # every job an overflow runner may take is one of them (or of a split plan's), on its OS
        push = pl.planned_jobs(dict(doc, unit_jobs=["core-1", "core-2", "editor-1", "editor-2"],
                                    htmlui_jobs=["htmlui-1", "htmlui-2"]))
        for label, (os_, order) in pl.OVERFLOW.items():
            for job in order:
                self.assertEqual(jobs.get(job, push.get(job)), os_, (label, job))
        # and ci.yml reads runs_on by these names, with the hosted label as its fallback
        text = (HERE.parent.parent / pl.WORKFLOW).read_text()
        # the plan gets the PR switch and its run's id (the state's hosted_only)
        self.assertIn('--pr-advisory "${PR_ADVISORY:-on}"', text)
        self.assertIn("PR_ADVISORY: ${{ vars.PR_ADVISORY_LANES }}", text)
        self.assertIn('--run-attempt "$GITHUB_RUN_ATTEMPT" --run-id "$GITHUB_RUN_ID"', text)
        # the planner runs on GitHub's idle ubuntu-latest pool
        changes = text[text.index("\n  changes:"):text.index("\n  lint:")]
        self.assertIn("runs-on: ubuntu-latest", changes)
        for key in ("'linux'", "'macos'", "'ios'", "'linux-clang'", "'prebuilt-enginelib-linux'", "'website'", "format('unit-{0}', matrix.job)", "format('asan-{0}', matrix.job)",
                    "format('mcp-{0}', matrix.shard)", "format('windows-{0}', matrix.part)"):
            self.assertIn(f"fromJSON(needs.changes.outputs.runs_on)[{key}] ||", text, key)
        # the windows matrix is the plan's legs
        windows = text[text.index("\n  windows:"):text.index("\n  # ---", text.index("\n  windows:"))]
        self.assertIn("part: ${{ fromJSON(needs.changes.outputs.windows_parts) }}", windows)
        self.assertIn("windows_parts: ${{ steps.plan.outputs.windows_parts }}", changes)
        # and the nightly builds both backend legs every night, as the lane's command
        nightly = (HERE.parent.parent / ".github/workflows/nightly.yml").read_text()
        job = nightly[nightly.index("\n  windows-engine:\n"):]
        job = job[:job.index("\n  # ---")]
        self.assertIn("backend: [d3d11, vulkan]", job)
        self.assertIn('run: tools/ci/windows.sh engine "$BACKEND"', job)
        self.assertNotIn("\n    if:", job.replace("\n    if: ${{ !inputs.dry_run }}", ""))
        self.assertIn("windows-engine,", nightly[nightly.index("\n  report:"):])


EVERY_JOB = {**JOBS, "unit-editor-2": "linux", "unit-core-1": "linux", "unit-core-2": "linux", "asan-core": "linux",
             "htmlui": "linux", "htmlui-1": "linux", "htmlui-2": "linux", "smoke": "linux", "web": "linux",
             "android": "linux", "mcp-2": "linux", "website": "linux"}


# the shapes Namespace's docs list (namespace.so/docs/architecture/compute/machine-shapes) at no more memory
# than a job may take: GitHub's hosted runner's 16 GB, where every lane passed, and 14 on macOS. More memory
# filled the plan's concurrency (Linux 320 GB) while its vCPU sat unused, and jobs queued for hours
NAMESPACE_LISTED = {"linux": {"1x2", "2x4", "2x8", "4x8", "4x16", "8x16"}, "windows": {"1x2", "2x4", "2x8", "4x8", "4x16", "8x16"},
                    "macos": {"4x7", "6x14", "8x14"}}


def on_namespace(runs_on):
    return {job: pl.namespace_os(labels) for job, labels in runs_on.items() if pl.namespace_os(labels)}


class Namespace(unittest.TestCase):
    """NAMESPACE_RUNNERS: off changes nothing; on (or the OSes it names) puts the jobs of those OSes on
    Namespace's machines, which no overflow runner then takes, unless the run is a fork's, a rerun the
    watchdog moved off, or the state says Namespace is down for the OS."""

    def test_off_changes_nothing(self):
        for value in ("", "off", "OFF", "false", "no", "ubuntu-latest"):
            for st in (None, state(), state(saturated=()), dict(state(), namespace={"linux": {"down": True}})):
                for trigger in ("pull_request", "merge_group", "push", "workflow_dispatch"):
                    for attempt in (1, 2):
                        self.assertEqual(route(st, trigger=trigger, attempt=attempt, namespace=value, jobs=EVERY_JOB),
                                         route(st, trigger=trigger, attempt=attempt, jobs=EVERY_JOB), (value, trigger, attempt))
            force = {"macos": "je-mac", "lint": "je-linux"}
            self.assertEqual(route(None, trigger="workflow_dispatch", force=force, namespace=value),
                             route(None, trigger="workflow_dispatch", force=force))
        # and every label stays GitHub's or an overflow runner's (ci.yml: a string)
        for label in route(state(), jobs=EVERY_JOB)[0].values():
            self.assertIn(label, (*pl.HOSTED.values(), *pl.OVERFLOW))

    def test_on_puts_every_job_of_its_oses_there(self):
        # (hosted saturated, every overflow runner idle: Namespace takes build/test jobs and MCP shards 1..4
        # on 8x16 with -j 2; lint, website, advisory MCP, and MCP overflow shards >4 stay on ubuntu-latest)
        expected_pr = {j: o for j, o in EVERY_JOB.items() if pl.namespace_eligible(j, "pull_request")}
        for st in (state(), state(saturated=()), None):
            runs_on, notes = route(st, namespace="on", jobs=EVERY_JOB)
            self.assertEqual(on_namespace(runs_on), expected_pr)
            if st is None or not (st.get("os") or {}).get("linux", {}).get("saturated"):
                self.assertEqual(runs_on["lint"], "ubuntu-latest")
            self.assertEqual(runs_on["website"], "ubuntu-latest")
            self.assertEqual(runs_on["mcp-1"][:2], ["nscloud-ubuntu-24.04-amd64-8x16-with-cache", "nscloud-cache-tag-jasperengine-mcp"])
            self.assertTrue(any("NAMESPACE_RUNNERS" in n for n in notes), notes)
        # hybrid MCP pool: shards 1..4 on Namespace 8x16, overflow shards 5+ on ubuntu-latest; advisory MCP all on ubuntu-latest
        hybrid_jobs = {f"mcp-{k}": "linux" for k in range(1, 7)}
        hybrid_runs = route(state(saturated=()), trigger="pull_request", namespace="on", jobs=hybrid_jobs)[0]
        for k in range(1, 5):
            self.assertEqual(hybrid_runs[f"mcp-{k}"][:2], ["nscloud-ubuntu-24.04-amd64-8x16-with-cache", "nscloud-cache-tag-jasperengine-mcp"])
        for k in (5, 6):
            self.assertEqual(hybrid_runs[f"mcp-{k}"], "ubuntu-latest")
        adv_runs = pl.route(hybrid_jobs, state(saturated=()), NOW, "workflow_dispatch", REPO, REPO, 1, namespace="on", event="advisory")[0]
        for k in range(1, 7):
            self.assertEqual(adv_runs[f"mcp-{k}"], "ubuntu-latest")
        # merge_group puts mcp shards 1..4 on Namespace 8x16 (with -j 2) while lint/website stay off Namespace
        mq_runs = route(state(saturated=()), trigger="merge_group", namespace="on", jobs=EVERY_JOB)[0]
        self.assertEqual(mq_runs["mcp-2"][:2], ["nscloud-ubuntu-24.04-amd64-8x16-with-cache", "nscloud-cache-tag-jasperengine-mcp"])
        self.assertEqual(mq_runs["lint"], "ubuntu-latest")
        runs_on = route(state(saturated=()), trigger="push", namespace="on", jobs=EVERY_JOB)[0]
        # each job's shape, and its lane's cache volume that only main's jobs commit (a push's: below)
        volume = ["nscloud-cache-size-20gb", "nscloud-cache-allow-commit-from-main"]
        self.assertEqual(runs_on["linux"], ["nscloud-ubuntu-24.04-amd64-8x16-with-cache", "nscloud-cache-tag-jasperengine-linux",
                                            *volume, "nscloud-container-image-cache"])
        self.assertEqual(runs_on["asan-editor"][:2], ["nscloud-ubuntu-24.04-amd64-8x16-with-cache",
                                                      "nscloud-cache-tag-jasperengine-asan-editor"])
        self.assertEqual(runs_on["macos"], ["nscloud-macos-tahoe-arm64-8x14-with-cache", "nscloud-cache-tag-jasperengine-macos", *volume])
        self.assertEqual(runs_on["lint"], "ubuntu-latest")
        self.assertEqual(runs_on["ios"], "nscloud-macos-tahoe-arm64-8x14")
        # each Windows leg its own volume, as its own ccache entry before
        for part in pl.WINDOWS_PARTS:
            self.assertEqual(runs_on[f"windows-{part}"], ["nscloud-windows-2022-amd64-8x16-with-cache",
                                                          f"nscloud-cache-tag-jasperengine-windows-{part}", *volume], part)
        # both editor parts share the editor's volume, as does a push's one editor job (UNIT_PARTS); the
        # second commits none (the first one's trim holds both halves)
        self.assertEqual(runs_on["unit-editor-1"][1], "nscloud-cache-tag-jasperengine-unit-editor")
        self.assertEqual(runs_on["unit-editor-2"][1:], [*runs_on["unit-editor-1"][1:], "nscloud-cache-exp-do-not-commit"])
        self.assertEqual(route(state(), trigger="push", namespace="on", jobs={"unit-editor": "linux"})[0]["unit-editor"],
                         runs_on["unit-editor-1"])
        # so do the core parts the core's, and the htmlui shards the htmlui volume, a push's one job too
        for lane, first, second in (("unit-core", "unit-core-1", "unit-core-2"), ("htmlui", "htmlui-1", "htmlui-2")):
            self.assertEqual(runs_on[first][:2], ["nscloud-ubuntu-24.04-amd64-8x16-with-cache", f"nscloud-cache-tag-jasperengine-{lane}"])
            self.assertEqual(runs_on[second], [*runs_on[first], "nscloud-cache-exp-do-not-commit"])
            self.assertEqual(runs_on[lane], runs_on[first])
        # only the OSes it names; the others route as before (je-win takes its leg of a saturated Windows,
        # and lint stays off Namespace so je-linux can take it when hosted Linux is saturated)
        runs_on, notes = route(state(), namespace="linux, macos", jobs=EVERY_JOB)
        self.assertEqual(set(on_namespace(runs_on).values()), {"linux", "macos"})
        self.assertEqual(overflowed({j: l for j, l in runs_on.items() if not pl.namespace_os(l)}),
                         {"lint": "je-linux", "windows-engine-d3d11": "je-win"})
        self.assertEqual(set(on_namespace(route(state(), namespace="Windows", jobs=EVERY_JOB)[0]).values()), {"windows"})

    def test_a_push_and_the_queue_commit_a_volume(self):
        no_commit, main_only = "nscloud-cache-exp-do-not-commit", "nscloud-cache-allow-commit-from-main"
        for trigger, commits, branch in (("push", True, True), ("merge_group", True, False),
                                         ("workflow_dispatch", False, True), ("pull_request", False, True)):
            runs_on = route(state(), trigger=trigger, namespace="on", jobs=EVERY_JOB)[0]
            volumes = {j: l for j, l in runs_on.items() if isinstance(l, list)}
            expected = [j for j in EVERY_JOB if pl.by_job(pl.NAMESPACE_CACHE, j) and pl.namespace_eligible(j, trigger)]
            self.assertEqual(len(volumes), len(expected), trigger)
            for job, labels in volumes.items():
                self.assertEqual(no_commit not in labels, commits and job not in ("unit-editor-2", "unit-core-2", "htmlui-2"),
                                 (trigger, job))
                self.assertEqual(main_only in labels, branch, (trigger, job))
        # advisory on main commits asan-* and smoke volumes since push skips them on Namespace
        adv_runs = pl.route(EVERY_JOB, state(), NOW, "workflow_dispatch", "", REPO, 1, namespace="on", event="advisory")[0]
        for job in ("asan-core", "asan-editor", "smoke"):
            self.assertNotIn(no_commit, adv_runs[job], job)
        self.assertIn(no_commit, adv_runs["linux"])
        # nor a forced dispatch
        runs_on = route(None, trigger="workflow_dispatch", force={"linux": "namespace"})[0]
        self.assertIn(no_commit, runs_on["linux"])
        # the nightly (a schedule, or dispatched) commits its own volumes and never a CI lane's it reads;
        # nightly-prebuilt-enginelib-android gets a 30 GiB volume override
        for trigger in ("schedule", "workflow_dispatch"):
            runs_on = pl.route(pl.WORKFLOW_JOBS["nightly"], state(), NOW, trigger, "", REPO, 1, namespace="on")[0]
            for job in pl.NIGHTLY_OWN_CACHE:
                self.assertNotIn(no_commit, runs_on[job], (trigger, job))
            for job in pl.NIGHTLY_CI_CACHE:
                self.assertIn(no_commit, runs_on[job], (trigger, job))
            self.assertIn("nscloud-cache-size-30gb", runs_on["nightly-prebuilt-enginelib-android"])

    def test_never_a_forks_pull_request_nor_a_rerun_the_watchdog_moved_off(self):
        for trigger, head in (("pull_request", "someone/JasperEngine"), ("pull_request", ""), ("pull_request_target", REPO)):
            self.assertEqual(on_namespace(route(state(), trigger=trigger, head=head, namespace="on")[0]), {}, (trigger, head))
        held = dict(state(), hosted_only=["42"])
        runs_on, notes = route(held, attempt=2, namespace="on")
        self.assertEqual(on_namespace(runs_on), {})
        self.assertIn("attempt 2", notes[0])
        # anyone else's rerun stays where the variable puts it
        self.assertEqual(on_namespace(route(held, attempt=2, run_id="43", namespace="on")[0]),
                         {j: o for j, o in JOBS.items() if pl.namespace_eligible(j, "pull_request")})
        for trigger in ("pull_request", "push", "merge_group", "workflow_dispatch", "schedule"):
            self.assertEqual(on_namespace(route(state(), trigger=trigger, namespace="on")[0]),
                             {j: o for j, o in JOBS.items() if pl.namespace_eligible(j, trigger)}, trigger)
        # a schedule (the nightly: main's code) on Namespace's machines, never on a person's overflow one
        runs_on, notes = route(state(), trigger="schedule", namespace="linux")
        self.assertEqual(overflowed({j: l for j, l in runs_on.items() if not pl.namespace_os(l)}), {})
        self.assertIn("no overflow runner: a schedule event", notes)

    def test_down_for_an_os_keeps_its_jobs_on_github(self):
        st = dict(state(saturated=("windows",)), namespace={"windows": {"down": True, "why": "a job waited 10 min"},
                                                            "linux": {"down": False}})
        runs_on, notes = route(st, namespace="on", jobs=EVERY_JOB)
        self.assertEqual(set(on_namespace(runs_on).values()), {"linux", "macos"})
        self.assertEqual(runs_on["windows-editor"], "windows-latest")
        # GitHub's, or an overflow runner while those are saturated
        self.assertEqual(runs_on["windows-engine-d3d11"], "je-win")
        self.assertTrue(any("namespace windows: GitHub's runners (a job waited 10 min" in n for n in notes), notes)
        # the verdict of a stale state counts for nothing: the variable decides
        stale = dict(st, t=NOW - pl.STATE_MAX_AGE - 1)
        self.assertEqual(on_namespace(route(stale, namespace="on", jobs=EVERY_JOB)[0]),
                         {j: o for j, o in EVERY_JOB.items() if pl.namespace_eligible(j, "pull_request")})

    def test_a_dispatch_forces_namespace(self):
        force, bad = pl.parse_force("linux=namespace windows-engine-d3d11=namespace macos=namespace ios=nowhere")
        self.assertEqual((force, len(bad)), ({"linux": "namespace", "windows-engine-d3d11": "namespace", "macos": "namespace"}, 1))
        for st in (None, state()):
            runs_on, notes = route(st, trigger="workflow_dispatch", force=force)
            self.assertEqual(on_namespace(runs_on), {"linux": "linux", "windows-engine-d3d11": "windows", "macos": "macos"})
            self.assertEqual(overflowed({j: l for j, l in runs_on.items() if not pl.namespace_os(l)}), {})
        # with the variable on, eligible jobs too; never on a push, never a job the plan lacks
        self.assertEqual(on_namespace(route(None, trigger="workflow_dispatch", force=force, namespace="on")[0]),
                         {j: o for j, o in JOBS.items() if pl.namespace_eligible(j, "workflow_dispatch")})
        self.assertEqual(on_namespace(route(None, trigger="push", force=force)[0]), {})
        runs_on, notes = route(None, trigger="workflow_dispatch", force={"web": "namespace"})
        self.assertEqual((on_namespace(runs_on), notes), ({}, ["web=namespace ignored: no job web in this plan"]))

    def test_every_label_is_one_namespace_schedules(self):
        # one machine label (Namespace schedules no job with two), of a shape its docs list, and tags of
        # [a-z0-9.-]; each lane's volume its own tag (a shared one would mix the lanes' ccache)
        machine = re.compile(r"nscloud-(ubuntu-24\.04-amd64|windows-2022-amd64|macos-tahoe-arm64)-(\d+)x(\d+)(-with-cache)?")
        tags = {}
        for job, os_ in EVERY_JOB.items():
            labels = pl.namespace_labels(job, os_)
            labels = labels if isinstance(labels, list) else [labels]
            machines = [l for l in labels if machine.fullmatch(l)]
            self.assertEqual(len(machines), 1, (job, labels))
            m = machine.fullmatch(machines[0])
            self.assertIn(f"{m.group(2)}x{m.group(3)}", NAMESPACE_LISTED[os_], job)
            self.assertEqual(bool(m.group(4)), any(l.startswith("nscloud-cache-tag-") for l in labels), job)
            for label in labels:
                self.assertRegex(label, r"^(nscloud|namespace)-[a-z0-9.-]+$")
                if label.startswith("nscloud-cache-tag-"):
                    tags.setdefault(label, set()).add(pl.by_job(pl.NAMESPACE_CACHE, job))
            self.assertEqual(pl.namespace_os(labels), os_)
        self.assertTrue(all(len(lanes) == 1 for lanes in tags.values()), tags)
        # a hosted or overflow label is no Namespace one
        for label in (*pl.HOSTED.values(), *pl.OVERFLOW, "ubuntu-slim", "self-hosted"):
            self.assertEqual(pl.namespace_os(label), "")

    def test_every_volume_lane_caps_ccache_within_its_volume(self):
        # a lane with a cache volume (mcp's holds images only) takes its own cap there, never below its
        # Actions-cache one; the volume holds the committed cache (at most the cap), a build's own growth
        # on top of it (uncapped while building, at most one build: the cap's size or less) and the rest:
        # the images and Gradle, at most 5.4 GB used before a job (android's, its ccache included, main's
        # runs of 2026-11-28)
        rest_gb = 5.4
        text = (HERE.parent.parent / pl.WORKFLOW).read_text()
        tags = set(pl.NAMESPACE_CACHE.values()) - {"mcp"}
        covered = set()
        for block in text.split("uses: ./.github/actions/ccache-restore\n")[1:]:
            block = block[:block.index("\n      - ")]
            lane = re.search(r"^ +lane: (.+)$", block, re.M).group(1)
            prefix = lane.split("${{")[0]
            lanes = {t for t in tags if t == lane or ("${{" in lane and t.startswith(prefix))}
            covered |= lanes
            volume = re.search(r"^ +volume-max-size: (.+)$", block, re.M)
            self.assertEqual(bool(volume), bool(lanes), lane)
            if not volume:
                continue
            caps = [float(c) for c in re.findall(r"(\d+(?:\.\d+)?)G\b", volume.group(1))]
            actions = [float(c) for c in re.findall(r"(\d+(?:\.\d+)?)G\b", re.search(r"^ +max-size: (.+)$", block, re.M).group(1))]
            self.assertEqual(len(caps), len(actions), lane)
            for cap, actions_cap in zip(caps, actions):
                self.assertGreaterEqual(cap, actions_cap, lane)
                self.assertLessEqual(2 * cap + rest_gb, pl.NAMESPACE_CACHE_GB, lane)
        self.assertEqual(covered, tags)

    def test_ci_yml_reads_the_variable(self):
        text = (HERE.parent.parent / pl.WORKFLOW).read_text()
        self.assertIn("NAMESPACE: ${{ vars.NAMESPACE_RUNNERS }}", text)
        self.assertIn('--namespace "$NAMESPACE"', text)
        # the planner stays on GitHub's idle ubuntu-latest pool (~6s queue, zero Namespace vCPU)
        changes = text[text.index("\n  changes:"):text.index("\n    timeout-minutes", text.index("\n  changes:"))]
        self.assertIn("runs-on: ubuntu-latest", changes)
        # Check and the report stay on GitHub's runners: a Namespace outage must not hold the required status
        for job in ("check", "report"):
            block = text[text.index(f"\n  {job}:"):]
            self.assertIn("runs-on: ubuntu-slim", block[:block.index("steps:")], job)


class WorkflowRunners(unittest.TestCase):
    """`plan_lanes.py runners`: the nightly's and the release build's jobs (WORKFLOW_JOBS) routed as ci.yml's.
    Before it they named GitHub's labels only, so NAMESPACE_RUNNERS moved none of them: the release's
    Apple players waited up to 293 min behind GitHub's 5 macOS runners (nightly 45999497506)."""

    def runs(self, workflow, st=None, trigger="schedule", namespace="on", attempt=1):
        return pl.route(pl.WORKFLOW_JOBS[workflow], st, NOW, trigger, "", REPO, attempt, run_id="42", namespace=namespace)

    def test_off_is_github_and_on_is_namespace(self):
        for workflow, jobs in pl.WORKFLOW_JOBS.items():
            for trigger in ("schedule", "workflow_dispatch", "push"):
                runs_on = self.runs(workflow, state(), trigger, namespace="")[0]
                self.assertEqual(runs_on, {job: pl.HOSTED[os_] for job, os_ in jobs.items()}, (workflow, trigger))
                runs_on = self.runs(workflow, state(), trigger)[0]
                self.assertEqual(on_namespace(runs_on), jobs, (workflow, trigger))
            # a fork's pull request never calls these, but would stay on GitHub's runners
            self.assertEqual(on_namespace(self.runs(workflow, trigger="pull_request")[0]), {})
            # down for an OS: its jobs on GitHub's runners; a rerun the watchdog moved off, all of them
            down = dict(state(), namespace={"macos": {"down": True, "why": "a job waited 10 min"}})
            runs_on = self.runs(workflow, down)[0]
            self.assertEqual(set(on_namespace(runs_on).values()), set(jobs.values()) - {"macos"})
            self.assertTrue(all(runs_on[j] == "macos-latest" for j, o in jobs.items() if o == "macos"))
            self.assertEqual(on_namespace(self.runs(workflow, dict(state(), hosted_only=["42"]), attempt=2)[0]), {})

    def test_labels_are_machines_of_listed_shapes(self):
        machine = re.compile(r"nscloud-(ubuntu-24\.04-amd64|windows-2022-amd64|macos-tahoe-arm64)-(\d+)x(\d+)(-with-cache)?")
        for workflow, jobs in pl.WORKFLOW_JOBS.items():
            for job, os_ in jobs.items():
                # (no overflow runner may take one: a release is built on clean machines)
                self.assertFalse(any(job in order for _os, order in pl.OVERFLOW.values()), job)
                labels = pl.namespace_labels(job, os_)
                labels = labels if isinstance(labels, list) else [labels]
                m = machine.fullmatch(labels[0])
                self.assertTrue(m, (job, labels))
                self.assertEqual(pl.namespace_os(labels), os_)
                self.assertTrue(pl.by_job(pl.NAMESPACE_SHAPES, job), job)
                self.assertIn(f"{m.group(2)}x{m.group(3)}", NAMESPACE_LISTED[os_], job)
                # a release job has no cache volume but its own (RELEASE_OWN_CACHE); a nightly job's is its own
                # or a CI lane's it never commits
                tags = [l for l in labels if l.startswith("nscloud-cache-tag-")]
                if job in pl.NIGHTLY_CI_CACHE:
                    self.assertEqual(tags, [f"nscloud-cache-tag-jasperengine-{pl.NIGHTLY_CI_CACHE[job]}"], job)
                    self.assertIn("nscloud-cache-exp-do-not-commit", labels, job)
                elif job in pl.NIGHTLY_OWN_CACHE + pl.RELEASE_OWN_CACHE:
                    self.assertEqual(tags, [f"nscloud-cache-tag-jasperengine-{job}"], job)
                    self.assertNotIn("nscloud-cache-exp-do-not-commit", labels, job)
                    self.assertIn("nscloud-cache-allow-commit-from-main", labels, job)
                else:
                    self.assertEqual(labels, [m.group(0)], job)
                    self.assertFalse(m.group(4), job)
        # the CI lanes' tags, and the nightly's own apart from every CI lane's
        self.assertLessEqual(set(pl.NIGHTLY_CI_CACHE.values()), set(pl.NAMESPACE_CACHE.values()))
        self.assertFalse(set(pl.NIGHTLY_OWN_CACHE) & set(pl.NAMESPACE_CACHE.values()))
        self.assertLessEqual({*pl.NIGHTLY_CI_CACHE, *pl.NIGHTLY_OWN_CACHE}, set(pl.WORKFLOW_JOBS["nightly"]))
        self.assertFalse(set(pl.RELEASE_OWN_CACHE) & set(pl.NAMESPACE_CACHE.values()))
        self.assertLessEqual(set(pl.RELEASE_OWN_CACHE), set(pl.WORKFLOW_JOBS["build-release"]))

    def test_the_workflows_read_every_key_with_their_hosted_fallback(self):
        root = HERE.parent.parent
        for workflow, (path, producer) in {"nightly": (".github/workflows/nightly.yml", "runners"),
                                           "build-release": (".github/workflows/build-release.yml", "check-inputs")}.items():
            text = (root / path).read_text()
            read = dict(re.findall(r"fromJSON\(needs\." + producer + r"\.outputs\.runs_on\)\['([a-z0-9-]+)'\] \|\| '([a-z-]+)'", text))
            # a matrix's entries by their own keys
            for name, entries in workflow_jobs(text).items():
                for entry in entries:
                    if entry["key"]:
                        read[entry["key"]] = entry["fallback"]
            self.assertEqual(read, {job: pl.HOSTED[os_] for job, os_ in pl.WORKFLOW_JOBS[workflow].items()}, workflow)
            self.assertIn(f"uses: ./.github/actions/runners\n        id: runners\n        with:\n          workflow: {workflow}\n"
                          "          namespace: ${{ vars.NAMESPACE_RUNNERS }}", text)
            self.assertIn("runs_on: ${{ steps.runners.outputs.runs_on }}", text)

    @patch.object(pl, "time")
    def test_the_command_writes_runs_on(self, clock):
        clock.time.return_value = 1700000000
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "out"
            st = Path(d) / "state.json"
            st.write_text(json.dumps(dict(state(), t=clock.time())))
            with redirect_stdout(io.StringIO()) as printed:
                code = pl.main(["runners", "--workflow", "build-release", "--runner-state", str(st), "--namespace", "on",
                                "--trigger", "workflow_dispatch", "--repo", REPO, "--run-id", "7", "--github-output", str(out)])
            self.assertEqual(code, 0)
            line = out.read_text()
            self.assertTrue(line.startswith("runs_on=") and line.endswith("\n"), line)
            runs_on = json.loads(line[len("runs_on="):])
            self.assertEqual(runs_on["release-players-apple"], "nscloud-macos-tahoe-arm64-8x14")
            self.assertEqual(runs_on["release-editor-windows"], "nscloud-windows-2022-amd64-8x16")
            self.assertIn("release-players-linux: nscloud-ubuntu-24.04-amd64-8x16", printed.getvalue())


def workflow_jobs(text: str) -> dict[str, list[dict]]:
    """Each job of a workflow's text, as its runs-on entries: one per matrix entry where its runs-on key is a
    format() of the matrix (nightly.yml's slow suites and Windows legs), else one; each with its routing key
    (None: a literal key, or not routed), hosted fallback, block, and the matrix's values to substitute."""
    jobs = {}
    body = text[text.index("\njobs:\n"):]
    starts = [(m.start(), m.group(1)) for m in re.finditer(r"\n  ([A-Za-z0-9_-]+):\n", body)]
    for (start, name), (end, _) in zip(starts, [*starts[1:], (len(body), "")]):
        block = body[start:end]
        routed = re.search(r"runs-on: \$\{\{ fromJSON\(needs\.[a-z-]+\.outputs\.runs_on\)\[(.+?)\] \|\| '([a-z-]+)' \}\}", block)
        literal = re.fullmatch(r"'([a-z0-9-]+)'", routed.group(1)) if routed else None
        entries = [{}]
        if routed and not literal:
            fmt = re.fullmatch(r"format\('([a-z0-9-]+)\{0\}', matrix\.([a-z.-]+)\)", routed.group(1))
            prefix, path = fmt.group(1), fmt.group(2)
            if path.startswith("suite."):
                suites = block[block.index("        suite:\n"):block.index("\n    env:")]
                entries = [dict(re.findall(r"^\s+-? ?([a-z-]+): (.+)$", item, re.M))
                           for item in suites.split("          - ")[1:]]
                entries = [{f"matrix.suite.{k}": v for k, v in e.items()} | {"key": prefix + e[path[len("suite."):]]}
                           for e in entries]
            else:
                values = re.search(r"^ +" + re.escape(path) + r": \[(.+)\]$", block, re.M).group(1).split(", ")
                entries = [{f"matrix.{path}": v, "key": prefix + v} for v in values]
        for entry in entries:
            entry.setdefault("key", literal.group(1) if literal else None)
            entry.update(block=block, fallback=routed.group(2) if routed else None)
        jobs[name] = entries
    return jobs


def restore_inputs(entry: dict) -> dict[str, str] | None:
    """ccache-restore's inputs in a job entry, its matrix's values substituted; None without one."""
    block = entry["block"]
    if "uses: ./.github/actions/ccache-restore\n" not in block:
        return None
    step = block.split("uses: ./.github/actions/ccache-restore\n")[1]
    step = step[:step.index("\n      - ")]
    inputs = dict(re.findall(r"^ {10}([a-z-]+): (.+)$", step, re.M))
    def value(text):
        def one(m):
            expr = m.group(1).strip()
            if expr.endswith(" == true"):
                return "true" if entry.get(expr[:-len(" == true")]) == "true" else "false"
            return entry.get(expr, m.group(0))
        return re.sub(r"\$\{\{ (.+?) \}\}", one, text)
    return {k: value(v) for k, v in inputs.items()}


class NightlyCaches(unittest.TestCase):
    """nightly.yml's builds (tools/ci/plan_lanes.py NIGHTLY_CI_CACHE, NIGHTLY_OWN_CACHE): one that is a CI
    lane's, with CI's flags, reads that lane's cache volume and never writes it; one no CI lane makes keeps a
    volume of its own that the nightly on main commits. Before them every nightly build restored a frozen
    or missing Actions-cache entry of another build, with other flags, and saved nothing: cold every night
    (the unity build hit 1,040 of 7,458 compiles, the MCP shards' player runtimes 0 of 2,099)."""

    root = HERE.parent.parent
    nightly = (root / ".github/workflows/nightly.yml").read_text()
    ci = (root / pl.WORKFLOW).read_text()
    # a CI lane's cache by the ci.yml job that builds it
    CI_JOB = {"linux": "linux", "asan-core": "asan", "windows-engine-d3d11": "windows", "windows-engine-vulkan": "windows"}

    def entries(self):
        return [(name, entry) for name, entries in workflow_jobs(self.nightly).items() for entry in entries]

    def test_ci_flags(self):
        # the variables ccache's key sees (precompiled headers, debug information) as in ci.yml's env
        top = lambda text: text[text.index("\nenv:\n"):text.index("\n\n", text.index("\nenv:\n"))]
        for name in ("JASPERENGINE_PCH", "JASPERENGINE_DEBUG_INFO", "KEEP_GOING"):
            line = re.search(rf"^  {name}: .+$", top(self.ci), re.M).group(0)
            self.assertIn(line, top(self.nightly), name)

    def test_a_ci_lanes_cache_is_read_only(self):
        seen = set()
        for name, entry in self.entries():
            key, inputs = entry["key"], restore_inputs(entry)
            if key not in pl.NIGHTLY_CI_CACHE:
                continue
            seen.add(key)
            lane = pl.NIGHTLY_CI_CACHE[key]
            self.assertEqual((inputs["lane"], inputs.get("read-only")), (lane, "true"), key)
            # its statistics only (trim.sh), on success or failure
            self.assertRegex(entry["block"], r"uses: \./\.github/actions/ccache-save\n        if: (always\(\)|\$\{\{ !cancelled\(\) && \(matrix\.suite\.read-only)", key)
            # the CI lane's command: WERROR=1 where it has it, which goes into the objects
            ci_job = self.ci[self.ci.index(f"\n  {self.CI_JOB[lane]}:\n"):]
            ci_job = ci_job[:re.search(r"\n  [a-z-]+:\n", ci_job[1:]).start()]
            build = entry.get("matrix.suite.run") or entry["block"]
            self.assertEqual("WERROR=1" in build, "WERROR=1" in ci_job, key)
        self.assertEqual(seen, set(pl.NIGHTLY_CI_CACHE))

    def test_a_nightly_build_has_its_own_volume_within_the_volume(self):
        # as ci.yml's volume lanes (Namespace.test_every_volume_lane_caps_ccache_within_its_volume): the
        # committed cache, a build's growth on top and the images in the volume's 20 GB; its cap is max-size,
        # since it has no Actions-cache entry: saved on its volume only, never off it
        rest_gb = 5.4
        seen = set()
        for name, entry in self.entries():
            key, inputs = entry["key"], restore_inputs(entry)
            if key not in pl.NIGHTLY_OWN_CACHE:
                continue
            seen.add(key)
            self.assertEqual(inputs["lane"], key)
            self.assertNotEqual(inputs.get("read-only"), "true", key)
            self.assertNotIn("volume-max-size", inputs, key)
            cap = float(re.fullmatch(r"(\d+(?:\.\d+)?)G", inputs["max-size"]).group(1))
            self.assertLessEqual(2 * cap + rest_gb, pl.NAMESPACE_CACHE_GB, key)
            self.assertRegex(entry["block"], r"uses: \./\.github/actions/ccache-save\n        if: \$\{\{ !cancelled\(\) && "
                                             r"(\(matrix\.suite\.read-only \|\| )?env\.JASPER_CCACHE_VOLUME == '1'", key)
        self.assertEqual(seen, set(pl.NIGHTLY_OWN_CACHE))

    def test_every_cache_a_nightly_job_restores_is_routed(self):
        # a ccache-restore only where the job's key routes it to that cache: no other job reads one (the MCP
        # shards compiled nothing their linux entry held: 0 of 2,099)
        for name, entry in self.entries():
            inputs = restore_inputs(entry)
            routed = entry["key"] in pl.NIGHTLY_CI_CACHE or entry["key"] in pl.NIGHTLY_OWN_CACHE
            if name == "ios":  # its Xcode cache (xcode-cache-restore), the one ci.yml's ios restores
                continue
            self.assertEqual(inputs is not None, routed, (name, entry["key"]))
        self.assertNotIn("ccache", workflow_jobs(self.nightly)["mcp"][0]["block"].replace("no ccache entry", ""))


class ReleaseCaches(unittest.TestCase):
    """build-release.yml's Android players (tools/ci/plan_lanes.py ANDROID_RELEASE_VARIANTS, RELEASE_OWN_CACHE):
    one job per release variant, each with a ccache volume of its own that a release of main commits. Before
    them one runner built the five variants one after another, nearly cold, in 2 h 40 min (nightly
    46192772195)."""

    root = HERE.parent.parent
    release = (root / ".github/workflows/build-release.yml").read_text()

    def test_android_variants_are_variants_json_and_the_matrix(self):
        names = tuple(v["name"] for v in json.loads((self.root / "engine/player/variants.json").read_text())["variants"])
        self.assertEqual(pl.ANDROID_RELEASE_VARIANTS, names)
        self.assertEqual([e["key"] for e in workflow_jobs(self.release)["players-android"]],
                         [f"release-players-android-{v}" for v in names])
        job = workflow_jobs(self.release)["players-android"][0]["block"]
        # the development flavour (stable) is the full player: its variant's job alone builds it
        self.assertIn("PLAYER_FLAVOURS: ${{ matrix.variant == 'full' && inputs.channel == 'stable' && 'release development' "
                      "|| 'release' }}", job)
        self.assertIn("name: player-archives-android-${{ matrix.variant }}", job)
        # every consumer takes every variant's archives
        self.assertNotIn("name: player-archives-android\n", self.release)
        self.assertIn("pattern: player-archives-android-*\n          path: build/player-archives\n          merge-multiple: true",
                      self.release)

    def test_a_release_build_has_its_own_volume_within_the_volume(self):
        # as the nightly's own (NightlyCaches): its cap is max-size, saved on its volume only, never off it
        rest_gb = 5.4
        seen = set()
        for name, entries in workflow_jobs(self.release).items():
            for entry in entries:
                key, inputs = entry["key"], restore_inputs(entry)
                if key not in pl.RELEASE_OWN_CACHE:
                    continue
                seen.add(key)
                self.assertEqual(inputs["lane"], key)
                self.assertNotIn("volume-max-size", inputs, key)
                cap = float(re.fullmatch(r"(\d+(?:\.\d+)?)G", inputs["max-size"]).group(1))
                self.assertLessEqual(2 * cap + rest_gb, pl.NAMESPACE_CACHE_GB, key)
                self.assertRegex(entry["block"], r"uses: \./\.github/actions/ccache-save\n        if: \$\{\{ !cancelled\(\) && "
                                                 r"env\.JASPER_CCACHE_VOLUME == '1' \}\}\n        with:\n          lane: "
                                                 + re.escape("release-players-android-${{ matrix.variant }}"), key)
        self.assertEqual(seen, set(pl.RELEASE_OWN_CACHE))


class Selection(unittest.TestCase):
    """lanes.json's selection: what each test lane runs, and why (the job summary prints it)."""

    def test_reasons_of_a_planned_change(self):
        p = plan(["engine/core/Foo.cpp", "tools/mcp/tests/test_b.py"], builds=("linux", "unit-tests"),
                 unit={"core": ["Foo", "FooGpu"], "editor": [], "htmlui": []}, mcp=["test_a.py", "test_b.py", "test_long.py"])
        p["unit_reasons"] = {"core": {"Foo": ["dependency", "engine/tests/core/FooTest.cpp includes engine/core/Foo.h"],
                                      "FooGpu": ["policy", "a shader changed: the suites that draw (*Gpu)"]},
                             "editor": {}, "htmlui": {}}
        p["mcp"] = [{"file": "test_a.py", "reason": "runs engine/core/Foo.cpp (the changed functions)", "kind": "dependency"},
                    {"file": "test_b.py", "reason": "the test file changed", "kind": "owner"},
                    {"file": "test_long.py", "reason": "runs engine/core/Foo.cpp", "kind": "dependency"}]
        r = decide("pull_request", p)
        sel = pl.selection("pull_request", p, r, CI)
        self.assertEqual(sel["unit"]["core"]["mode"], "suites")
        self.assertEqual(sel["unit"]["core"]["suites"], [
            {"suite": "Foo", "kind": "dependency", "why": "engine/tests/core/FooTest.cpp includes engine/core/Foo.h"},
            {"suite": "FooGpu", "kind": "policy", "why": "a shader changed: the suites that draw (*Gpu)"}])
        self.assertEqual(sel["unit"]["editor"], {"mode": "none", "kind": "", "why": "no unit test sees the change", "suites": []})
        # MCP: the CI suite's planned files only, each with its reason
        self.assertEqual(sel["mcp"]["mode"], "planned")
        self.assertEqual(sel["mcp"]["files"], [
            {"file": "test_a.py", "kind": "dependency", "why": "runs engine/core/Foo.cpp (the changed functions)"},
            {"file": "test_b.py", "kind": "owner", "why": "the test file changed"}])
        self.assertEqual(sel["mcp"]["of"], 3)
        md = pl.selection_markdown(sel, r["fallbacks"], {})
        self.assertIn("| unit (core) | 2 suites |", md)
        self.assertIn("1 dependency, 1 policy", md)
        self.assertIn("`test_b.py` (owner): the test file changed", md)

    def test_a_widening_says_it_is_a_fallback_and_why(self):
        p = plan(["engine/CMakeLists.txt"], unit="all", mcp="ci", fallbacks=["no coverage map: the CI suite for the C++ change"])
        r = decide("pull_request", p)
        sel = pl.selection("pull_request", p, r, CI)
        self.assertEqual((sel["unit"]["core"]["mode"], sel["unit"]["core"]["kind"]), ("all", "fallback"))
        self.assertEqual((sel["mcp"]["mode"], sel["mcp"]["kind"]), ("ci", "fallback"))
        self.assertIn("no coverage map", sel["mcp"]["why"])
        md = pl.selection_markdown(sel, r["fallbacks"], {"coverage-map": {"commit": "abcdef1234567", "run": "9", "created": 0}})
        self.assertIn("| MCP | all 3 files |", md)
        self.assertIn("fallback: no coverage map", md)
        self.assertIn("coverage map of abcdef123456 (run 9", md)
        # the merge queue selects as a pull request (its affected tests); with them off, and a full run: the
        # whole suites by rule, not by a fallback
        q = plan(["engine/core/Foo.cpp"], unit={"core": ["Foo"], "editor": [], "htmlui": []})
        sel = pl.selection("merge_group", q, decide("merge_group", q), CI)
        self.assertEqual((sel["unit"]["core"]["mode"], sel["unit"]["editor"]["mode"]), ("suites", "none"))
        sel = pl.selection("merge_group", q, decide("merge_group", q, affected=False), CI)
        self.assertEqual((sel["unit"]["editor"]["mode"], sel["unit"]["editor"]["kind"]), ("all", "full"))
        sel = pl.selection("full", None, decide("full", None), CI)
        self.assertEqual((sel["mcp"]["mode"], sel["mcp"]["kind"]), ("ci", "full"))


class Shadow(unittest.TestCase):
    """lanes.json's shadow: what a pull request's selection would run for a fuller run's diff."""

    def test_the_pr_selection_of_a_plan(self):
        p = plan(["engine/core/Foo.cpp"], builds=("linux", "unit-tests"), unit={"core": ["Foo"], "editor": [], "htmlui": ["Css"]},
                 mcp=["test_a.py", "test_long.py"])
        p["base"] = "b" * 40
        self.assertEqual(pl.shadow_selection(p, CI, LEFT_OUT, NIGHTLY_OUT), {
            "base": "b" * 40, "files": ["engine/core/Foo.cpp"], "fallbacks": [],
            "unit": {"core": ["Foo"], "editor": [], "htmlui": ["Css"]}, "asan": {"core": ["Foo"], "editor": []},
            "mcp": ["test_a.py"]})
        # what a PR widens to, it widens to here too; the rollback switch does not apply (it measures the shortcut)
        sh = pl.shadow_selection(plan(["engine/x.cpp"], unit="all", mcp="ci", fallbacks=["no coverage map"]), CI, LEFT_OUT, NIGHTLY_OUT)
        self.assertEqual((sh["unit"], sh["mcp"]), ({"core": "all", "editor": "all", "htmlui": "all"}, "all"))
        self.assertIn("no coverage map", sh["fallbacks"])
        sh = pl.shadow_selection(plan([".github/workflows/ci.yml"], builds=()), CI, LEFT_OUT, NIGHTLY_OUT)
        self.assertEqual((sh["mcp"], sh["asan"]), ("all", {"core": [], "editor": []}))
        sh = pl.shadow_selection(plan([".github/workflows/ci.yml"], builds=()), CI, LEFT_OUT, NIGHTLY_OUT,
                                 ".github/workflows/ci.yml (the asan job or the workflow's env)")
        self.assertEqual(sh["asan"], {"core": "all", "editor": "all"})
        sh = pl.shadow_selection(plan(["docs/specs/S1.md"], builds=()), CI, LEFT_OUT, NIGHTLY_OUT)
        self.assertEqual((sh["unit"], sh["mcp"]), ({"core": [], "editor": [], "htmlui": []}, []))


class Shards(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="plan-lanes-shards-"))
        self.tests = self.tmp / "tests"
        self.tests.mkdir()
        self.shard = pl.load_module(HERE.parent / "mcp" / "shard.py", "test_plan_lanes_shard")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_more_shards_while_each_saves_more_than_its_setup(self):
        tests = [f"test_f{i}.py::test_x" for i in range(100)]
        # 100 files of 10 min, 2 workers a shard: 10 shards of 5 files a worker; 11 or 12 take as long,
        # and 13 save 10 min for 3 more setups (12 min)
        times = {t: 600.0 for t in tests}
        self.assertEqual(self.shard_count(tests, times, 256), 10)
        self.assertEqual(self.shard_count(tests, times, 8), 8)
        self.assertEqual(self.shard_count(tests[:1], {}, 8), 1)
        # 8 files of 5 min: a second shard halves 20 min, more than its 4 min setup
        self.assertEqual(self.shard_count(tests[:8], {t: 300.0 for t in tests}, 8), 2)
        # 4 files of 100 s: a second shard would save less than its setup
        self.assertEqual(self.shard_count(tests[:4], {t: 100.0 for t in tests}, 8), 1)
        # one file longer than all the rest: it alone sets the length, no more shards for it
        self.assertEqual(self.shard_count(tests[:3], {tests[0]: 7200.0}, 256), 1)

    def test_hybrid_pool_uses_namespace_8x16_then_hosted_overflow(self):
        tests = [f"test_f{i}.py::test_x" for i in range(60)]
        times = {t: 300.0 for t in tests}
        spec_fn = lambda k: pl.mcp_shard_spec(k, hybrid=True)
        cost_fn = lambda k: pl.SHARD_SETUP_SECONDS if k <= pl.MCP_NAMESPACE_SHARDS else pl.HOSTED_SHARD_MIN_SAVE_SECONDS
        n = pl.shard_count(self.shard, tests, times, self.tests, pl.MAX_PLANNED_SHARDS,
                           shard_spec=spec_fn, setup_for=cost_fn)
        # 60 x 300s = 18000s: overflows past the 4 Namespace 8x16 shards into free hosted shards
        self.assertGreater(n, pl.MCP_NAMESPACE_SHARDS)
        self.assertLessEqual(n, pl.MAX_PLANNED_SHARDS)
        # 2 editors: at 4 each test took 1.5x as long on 8 vCPU, and the lane waits on its longest chunk
        self.assertEqual(spec_fn(1), "1:2")
        self.assertEqual(spec_fn(4), "4:2")
        self.assertEqual(spec_fn(5), f"5:{pl.SHARD_WORKERS}:speed={pl.HOSTED_MCP_SPEED}")

    def shard_count(self, tests, times, cap):
        return pl.shard_count(self.shard, tests, times, self.tests, cap)


class Runs(unittest.TestCase):
    """Whole runs on a scratch repository: its own run_tests.py and shard.py, two CI test files."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="plan-lanes-run-"))
        self.root = root = self.tmp / "repo"
        (root / "tools/mcp/tests").mkdir(parents=True)
        for name in ("run_tests.py", "shard.py"):
            shutil.copy(HERE.parent / "mcp" / name, root / "tools/mcp" / name)
        (root / "tools/mcp/requirements.txt").write_text("")
        (root / "tools/mcp/tests/test_a.py").write_text(TEST_FILE.format(extra=""))
        (root / "tools/mcp/tests/test_b.py").write_text(TEST_FILE.format(extra=""))
        (root / "tools/mcp/tests/test_slow.py").write_text(TEST_FILE.format(extra="").replace("CI = True", "CI_EXCLUDED = 'long-running'"))
        (root / "engine/core").mkdir(parents=True)
        (root / "engine/core/Foo.cpp").write_text("int foo;\n")
        (root / "docs/specs").mkdir(parents=True)
        (root / "docs/specs/S1.md").write_text("a\n")
        (root / ".gitignore").write_text("build/\n__pycache__/\n")
        sh(root, "git", "init", "-q", "-b", "main")
        sh(root, "git", "config", "user.email", "t@example.com")
        sh(root, "git", "config", "user.name", "t")
        sh(root, "git", "add", "-A")
        sh(root, "git", "commit", "-qm", "base")
        self.base = sh(root, "git", "rev-parse", "HEAD").strip()
        self.real_root = pl.cc.ROOT
        pl.cc.ROOT = root
        pl.LIST_WITH_UV = False
        self.shard = pl.load_module(HERE.parent / "mcp" / "shard.py", "test_plan_lanes_runs_shard")

    def tearDown(self):
        pl.cc.ROOT = self.real_root
        pl.LIST_WITH_UV = True
        shutil.rmtree(self.tmp, ignore_errors=True)

    def commit(self, rel: str, text: str) -> str:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
        sh(self.root, "git", "add", "-A")
        sh(self.root, "git", "commit", "-qm", rel)
        return sh(self.root, "git", "rev-parse", "HEAD").strip()

    def run_main(self, *argv) -> tuple[int, dict, str]:
        out = io.StringIO()
        with redirect_stdout(out):
            code = pl.main(list(argv))
        lanes = self.tmp / "out" / "lanes.json"
        return code, (json.loads(lanes.read_text()) if lanes.exists() else {}), out.getvalue()

    def test_docs_only_runs_nothing(self):
        head = self.commit("docs/specs/S1.md", "b\n")
        gh = self.tmp / "gh.txt"
        code, doc, out = self.run_main("--event", "pull_request", "--base", self.base, "--head", head,
                                       "--out-dir", str(self.tmp / "out"), "--github-output", str(gh))
        self.assertEqual(code, 0, out)
        self.assertEqual([n for n, e in doc["lanes"].items() if e["run"]], ["changes"])
        self.assertEqual((doc["head"], doc["base"], doc["files"]), (head, self.base, ["docs/specs/S1.md"]))
        self.assertIn("run_lint=false", gh.read_text().splitlines())
        self.assertIn("mcp_shards=[]", gh.read_text().splitlines())

    @patch.object(pl, "time")
    def test_the_runner_state_routes_the_jobs(self, clock):
        clock.time.return_value = 1700000000
        head = self.commit("tools/mcp/tests/test_a.py", TEST_FILE.format(extra="# changed"))
        st = self.tmp / "state.json"
        gh = self.tmp / "gh.txt"
        common = ("--base", self.base, "--head", head, "--out-dir", str(self.tmp / "out"), "--github-output", str(gh),
                  "--runner-state", str(st), "--repo", REPO, "--head-repo", REPO)
        # the runner state as ci.yml fetches it, fresh: macOS saturated, je-mac idle
        st.write_text(json.dumps(dict(state(saturated=("macos",)), t=clock.time() - 30)))
        # (the merge queue with no input of the macOS build runs neither macOS lane)
        code, doc, out = self.run_main("--event", "merge_group", "--trigger", "merge_group", *common)
        self.assertEqual(code, 0, out)
        self.assertEqual(overflowed(doc["runs_on"]), {}, doc["routing"])
        self.assertEqual(doc["queue_off"], ["web", "android", "windows", "ios", "macos", *pl.PATH_LANES, "unit", "htmlui", "website"])
        # with one, macos runs there, on the Mac
        head = self.commit("engine/platform/mac/Window.mm", "// mac\n")
        common = ("--base", self.base, "--head", head, *common[4:])
        code, doc, out = self.run_main("--event", "merge_group", "--trigger", "merge_group", *common)
        self.assertEqual(overflowed(doc["runs_on"]).get("macos"), "je-mac", (doc["lanes"]["macos"], doc["routing"]))
        self.assertEqual(doc["runs_on"]["mcp-1"], "ubuntu-latest")
        self.assertIn("runner: macos on je-mac", out)
        self.assertIn('"macos":"je-mac"', [l for l in gh.read_text().splitlines() if l.startswith("runs_on=")][-1])
        # an empty variable (ci.yml writes it as it is): hosted
        st.write_text("")
        code, doc, out = self.run_main("--event", "pull_request", "--trigger", "pull_request", *common)
        self.assertEqual(overflowed(doc["runs_on"]), {})
        # a dispatch that forces a runner runs only that job's lane, on it
        code, doc, out = self.run_main("--event", "workflow_dispatch", "--trigger", "workflow_dispatch",
                                       "--self-hosted", "lint=je-linux", *common)
        self.assertEqual([n for n, e in doc["lanes"].items() if e["run"]], ["changes", "lint"], out)
        self.assertEqual(doc["runs_on"], {"lint": "je-linux"})
        # its rerun (the watchdog's, when the runner went away) runs the same lane, hosted
        code, doc, out = self.run_main("--event", "workflow_dispatch", "--trigger", "workflow_dispatch",
                                       "--self-hosted", "lint=je-linux", "--run-attempt", "2", *common)
        self.assertEqual(doc["runs_on"], {"lint": "ubuntu-latest"})

    def test_namespace_routes_the_jobs_through_the_output(self):
        head = self.commit("tools/mcp/tests/test_a.py", TEST_FILE.format(extra="# changed"))
        gh = self.tmp / "gh.txt"
        common = ("--event", "pull_request", "--trigger", "pull_request", "--base", self.base, "--head", head,
                  "--out-dir", str(self.tmp / "out"), "--github-output", str(gh), "--repo", REPO, "--head-repo", REPO)
        code, hosted, out = self.run_main(*common)
        self.assertEqual(code, 0, out)
        self.assertTrue(hosted["runs_on"], hosted["lanes"])
        # off: the same runs-on, word for word
        code, doc, out = self.run_main(*common, "--namespace", "off")
        self.assertEqual(doc["runs_on"], hosted["runs_on"])
        # on: build/test jobs and MCP shards 1..4 go to Namespace while lint stays on ubuntu-latest
        code, doc, out = self.run_main(*common, "--namespace", "on")
        self.assertEqual(code, 0, out)
        self.assertEqual(set(doc["runs_on"]), set(hosted["runs_on"]))
        self.assertEqual(pl.namespace_os(doc["runs_on"]["linux"]), "linux")
        self.assertEqual(doc["runs_on"]["lint"], "ubuntu-latest")
        self.assertEqual(pl.namespace_os(doc["runs_on"]["mcp-1"]), "linux")
        line = [l for l in gh.read_text().splitlines() if l.startswith("runs_on=")][-1]
        self.assertEqual(json.loads(line[len("runs_on="):]), doc["runs_on"])
        self.assertIn("runner: namespace: the linux", out)

    def test_a_test_change_plans_its_shard_from_the_listed_tests(self):
        head = self.commit("tools/mcp/tests/test_a.py", TEST_FILE.format(extra="# changed"))
        code, doc, out = self.run_main("--event", "pull_request", "--base", self.base, "--head", head,
                                       "--out-dir", str(self.tmp / "out"))
        self.assertEqual(code, 0, out)
        self.assertEqual((doc["mcp"]["mode"], doc["mcp"]["files"], doc["mcp"]["shards"]),
                         ("planned", ["tools/mcp/tests/test_a.py"], ["1"]), out)
        shard = json.loads((self.tmp / "out/mcp-plan/plan-1.json").read_text())
        # (the tests the file makes as it loads too: run_tests.py --list imports it)
        self.assertEqual(sorted(t for c in shard["chunks"] for t in c["tests"]),
                         ["test_made_0", "test_made_1", "test_one", "test_two"])
        # MCP test change needs linux (editor-install for mcp) and skips windows/web/android
        self.assertTrue(doc["lanes"]["linux"]["run"])
        self.assertFalse(doc["lanes"]["windows"]["run"])
        # the reasons, in lanes.json and as the job summary's Markdown
        self.assertEqual(doc["selection"]["mcp"]["files"], [{"file": "test_a.py", "kind": "owner", "why": "the test file changed"}])
        self.assertEqual(doc["selection"]["mcp"]["tests"], 4)
        self.assertIn("`test_a.py` (owner): the test file changed", (self.tmp / "out/selection.md").read_text())

    def plan_with_timings(self, event, committed: str, cache: dict | None = None):
        head = self.commit("tools/mcp/ci-timings.json", committed)
        args = ["--event", event, "--base", self.base, "--head", head, "--out-dir", str(self.tmp / "out")]
        if cache is not None:
            (self.tmp / "cache.json").write_text(json.dumps(cache))
            args += ["--test-seconds", str(self.tmp / "cache.json")]
        code, doc, out = self.run_main(*args)
        self.assertEqual(code, 0, out)
        plan = json.loads((self.tmp / "out/mcp-plan/plan.json").read_text())
        return doc, {c["file"]: c["seconds"] for s in plan["shards"].values() for c in s["chunks"]}

    COMMITTED = json.dumps({"format": 1, "default_test_seconds": 20.0, "runs": [], "tests": {},
                            "files": {"test_a.py": {"seconds": 1200.0, "tests": 4}}})

    def test_the_committed_timings_first_the_cache_for_the_rest(self):
        cache = {"test_a.py::test_one": 5.0, "test_b.py::test_one": 100.0}
        doc, seconds = self.plan_with_timings("full", self.COMMITTED, cache)
        overhead = self.shard.CHUNK_OVERHEAD
        self.assertEqual(seconds["test_a.py"], 1200.0 + overhead)                       # committed, not the cache's 5 s
        self.assertEqual(seconds["test_b.py"], 100.0 + 3 * 20.0 + overhead)              # the cache, else its default
        self.assertTrue(any("tools/mcp/ci-timings.json" in n for n in doc["notes"]), doc["notes"])

    def test_the_nightly_plans_by_its_own_seconds(self):
        # its shards build the games a PR's skip: the committed PR timings would misjudge them
        doc, seconds = self.plan_with_timings("nightly", self.COMMITTED, {"test_a.py::test_one": 500.0})
        self.assertEqual(seconds["test_a.py"], 500.0 + 3 * self.shard.DEFAULT_SECONDS + self.shard.CHUNK_OVERHEAD)

    def test_an_unreadable_committed_file_is_said_and_left_out(self):
        doc, seconds = self.plan_with_timings("full", "{", {"test_a.py::test_one": 5.0})
        self.assertEqual(seconds["test_a.py"], 5.0 + 3 * self.shard.DEFAULT_SECONDS + self.shard.CHUNK_OVERHEAD)
        self.assertTrue(any("tools/mcp/ci-timings.json" in f and "left out" in f for f in doc["fallbacks"]),
                        doc["fallbacks"])

    def test_an_older_head_is_planned_in_a_worktree_of_its_own(self):
        old = self.commit("engine/core/Foo.cpp", "int foo = 1;\n")
        self.commit("docs/specs/S1.md", "c\n")                      # HEAD is past it
        code, doc, out = self.run_main("--event", "pull_request", "--base", self.base, "--head", old,
                                       "--out-dir", str(self.tmp / "out"))
        self.assertEqual((code, doc["head"], doc["files"]), (0, old, ["engine/core/Foo.cpp"]), out)
        self.assertEqual(len(sh(self.root, "git", "worktree", "list").splitlines()), 1)

    def test_nightly_runs_the_excluded_files_ci_can_run(self):
        code, doc, out = self.run_main("--event", "nightly", "--base", self.base, "--head", self.base,
                                       "--out-dir", str(self.tmp / "out"))
        self.assertEqual(code, 0, out)
        self.assertEqual(doc["mcp"]["files"], [f"tools/mcp/tests/test_{n}.py" for n in ("a", "b", "slow")])
        self.assertTrue(doc["full"])
        self.assertEqual(doc["mcp"]["shards"], ["1"])
        # what check_gate and the report expect a report from (intra-runner parallel shards inside 1 VM per binary)
        self.assertEqual(doc["unit_jobs"], ["core", "editor"])
        self.assertEqual(doc["htmlui_jobs"], ["htmlui"])
        self.assertEqual(doc["asan_jobs"], ["core", "editor"])

    def test_fuller_runs_carry_the_pr_selection_as_their_shadow(self):
        head = self.commit("tools/mcp/tests/test_a.py", TEST_FILE.format(extra="# changed"))
        code, doc, out = self.run_main("--event", "merge_group", "--base", self.base, "--head", head,
                                       "--out-dir", str(self.tmp / "out"))
        self.assertEqual(code, 0, out)
        self.assertEqual((doc["shadow"]["files"], doc["shadow"]["mcp"]), (["tools/mcp/tests/test_a.py"], ["test_a.py"]))
        # the nightly has no diff of its own: the PR selection of the one since --shadow-base
        code, doc, out = self.run_main("--event", "nightly", "--base", head, "--head", head, "--shadow-base", self.base,
                                       "--out-dir", str(self.tmp / "out"))
        self.assertEqual(code, 0, out)
        self.assertEqual((doc["mcp"]["mode"], doc["shadow"]["mcp"], doc["shadow"]["base"]), ("nightly", ["test_a.py"], self.base))
        code, doc, out = self.run_main("--event", "nightly", "--base", head, "--head", head, "--out-dir", str(self.tmp / "out"))
        self.assertEqual(doc["shadow"], None)
        self.assertIn("--shadow-base", doc["shadow_why"])
        # a pull request runs its selection: nothing to shadow
        code, doc, out = self.run_main("--event", "pull_request", "--base", self.base, "--head", head, "--out-dir", str(self.tmp / "out"))
        self.assertEqual(doc["shadow"], None)

    def test_no_plan_fails_open_and_an_unlistable_suite_fails_the_lane(self):
        head = self.commit("engine/core/Foo.cpp", "int foo = 2;\n")
        (self.root / "tools/mcp/tests/test_b.py").write_text("CI = True\nraise ImportError('broken')\n")
        code, doc, out = self.run_main("--event", "pull_request", "--base", "no-such-base", "--head", head,
                                       "--out-dir", str(self.tmp / "out"))
        self.assertEqual(code, 0, out)
        self.assertTrue(all(e["run"] for e in doc["lanes"].values()))
        self.assertTrue(any("check_changed.py --plan-json exited 2" in f for f in doc["fallbacks"]), doc["fallbacks"])
        # the suite cannot be listed: one shard with no plan file, which tools/ci/mcp_shard.sh fails
        self.assertEqual(doc["mcp"]["shards"], ["1"])
        self.assertFalse((self.tmp / "out/mcp-plan/plan-1.json").exists())
        self.assertTrue(any("could not be planned" in f for f in doc["fallbacks"]), doc["fallbacks"])

    def test_a_workflow_change_runs_asan_only_in_its_own_job_or_env(self):
        workflow = ("name: CI\nenv:\n  JASPERENGINE_PCH: \"OFF\"\n\njobs:\n  unit:\n    runs-on: ubuntu-latest\n"
                    "    steps:\n      - run: echo unit\n\n  # one job per test binary\n  asan:\n    runs-on: ubuntu-latest\n"
                    "    steps:\n      - uses: ./.github/actions/ccache-restore\n        with:\n          max-size: 1.7G\n\n"
                    "  # the HTML UI lane\n  htmlui:\n    runs-on: ubuntu-latest\n")
        base = self.commit(pl.WORKFLOW, workflow)
        self.assertEqual(pl.job_blocks(workflow), [(12, 17), (2, 3)])
        for old, new, runs_asan in (("echo unit", "echo unit2", False), ("# the HTML UI lane", "# HTML UI", False),
                                    ("# one job per test binary", "# a job per test binary", False),
                                    ("max-size: 1.7G", "max-size: 2.2G", True), ('"OFF"', '"ON"', True)):
            head = self.commit(pl.WORKFLOW, workflow.replace(old, new))
            gh = self.tmp / "gh.txt"
            gh.write_text("")
            code, doc, out = self.run_main("--event", "pull_request", "--base", base, "--head", head,
                                           "--out-dir", str(self.tmp / "out"), "--github-output", str(gh))
            self.assertEqual(code, 0, out)
            self.assertEqual(doc["lanes"]["asan"]["run"], runs_asan, (old, doc["lanes"]["asan"]["why"]))
            self.assertTrue(doc["lanes"]["unit"]["run"], old)
            lines = gh.read_text().splitlines()
            self.assertIn('asan_jobs=[{"job":"core","suite":"core"},{"job":"editor","suite":"editor"}]' if runs_asan
                          else "asan_jobs=[]", lines)
            if runs_asan:
                self.assertIn("asan_filter_editor=", lines)
                self.assertIn("the asan job or the workflow's env", doc["lanes"]["asan"]["why"])
            base = head
        # a workflow without the job cannot be read for it: the lane runs (fail open)
        head = self.commit(pl.WORKFLOW, "name: CI\njobs:\n  unit:\n    runs-on: ubuntu-latest\n")
        self.assertIn("no asan job", pl.definition_change(self.root, base, [pl.WORKFLOW]))
        self.assertEqual(pl.definition_change(self.root, base, ["engine/core/Foo.cpp"]), "")

    def test_a_workflow_change_alone_builds_no_apple_lane_on_a_pr(self):
        # not even a change to their own jobs: the merge queue builds them before anything reaches main
        workflow = ("name: CI\nenv:\n  KEEP_GOING: 1\n\njobs:\n  macos:\n    runs-on: macos-latest\n"
                    "    steps:\n      - run: tools/ci/macos.sh editor\n\n  ios:\n    runs-on: macos-latest\n"
                    "    steps:\n      - run: tools/ci/macos.sh xcode ios\n\n  check:\n    runs-on: ubuntu-slim\n")
        base = self.commit(pl.WORKFLOW, workflow)
        for old, new in (("macos.sh editor", "macos.sh engine"), ("xcode ios", "xcode ios --x"), ("KEEP_GOING: 1", "KEEP_GOING: 0")):
            head = self.commit(pl.WORKFLOW, workflow.replace(old, new))
            code, doc, out = self.run_main("--event", "pull_request", "--base", base, "--head", head,
                                           "--out-dir", str(self.tmp / "out"))
            self.assertEqual(code, 0, out)
            for name in pl.APPLE_LANES:
                self.assertFalse(doc["lanes"][name]["run"], (old, name, doc["lanes"][name]["why"]))
            self.assertTrue(doc["lanes"]["linux"]["run"], old)
            base = head
        # the lanes' own script does
        head = self.commit("tools/ci/macos.sh", "#!/bin/sh\n")
        code, doc, out = self.run_main("--event", "pull_request", "--base", base, "--head", head, "--out-dir", str(self.tmp / "out"))
        self.assertTrue(doc["lanes"]["macos"]["run"] and doc["lanes"]["ios"]["run"], out)

    def test_the_windows_backend_legs_in_a_whole_run(self):
        workflow = ("name: CI\nenv:\n  KEEP_GOING: 1\n\njobs:\n  linux:\n    runs-on: ubuntu-latest\n"
                    "    steps:\n      - run: tools/build.sh linux\n\n  windows:\n    runs-on: windows-latest\n"
                    "    steps:\n      - run: tools/ci/windows.sh engine\n\n  windows-compile:\n    runs-on: windows-latest\n"
                    "    steps:\n      - run: tools/ci/windows.sh compile-smoke\n")
        base = self.commit(pl.WORKFLOW, workflow)
        gh = self.tmp / "gh.txt"
        for rel, text, legs in (("engine/core/Foo.cpp", "int foo2;\n", ["editor", "engine-glcore"]),
                                ("engine/core/Foo.cpp", "#ifdef SOKOL_VULKAN\nint foo3;\n#endif\n", list(pl.WINDOWS_PARTS)),
                                (pl.WORKFLOW, workflow.replace("compile-smoke", "compile-smoke x"), ["editor", "engine-glcore"]),
                                (pl.WORKFLOW, workflow.replace("windows.sh engine", "windows.sh engine d3d11"), list(pl.WINDOWS_PARTS)),
                                (pl.WORKFLOW, workflow.replace("KEEP_GOING: 1", "KEEP_GOING: 0"), list(pl.WINDOWS_PARTS))):
            head = self.commit(rel, text)
            for event in ("pull_request", "merge_group"):
                gh.write_text("")
                code, doc, out = self.run_main("--event", event, "--base", base, "--head", head,
                                               "--out-dir", str(self.tmp / "out"), "--github-output", str(gh))
                self.assertEqual(code, 0, out)
                self.assertEqual(doc["windows_parts"], legs, (rel, text, event, doc["lanes"]["windows"]["why"]))
                self.assertIn(f"windows_parts={json.dumps(legs, separators=(',', ':'))}", gh.read_text().splitlines())
            base = head

    def test_a_cmake_change_reaches_the_backend_legs_only_in_backend_or_windows_code(self):
        # engine/CMakeLists.txt's source lists change with most features, the same for every backend
        cmake = ("set(CORE_SOURCES\n    core/A.cpp\n    core/B.cpp\n)\n"
                 "if(GRAPHIC_BACKEND STREQUAL \"vulkan\")\n    list(APPEND PLATFORM_SOURCES\n        platform/common/Ctx.cpp\n"
                 "    )\nelseif(GRAPHIC_BACKEND STREQUAL \"glcore\")\n    set(GL ON)\nelse()\n    set(OTHER ON)\nendif()\n"
                 "if(WIN32)\n    set(WIN_LIBS ws2_32)\nendif()\n"
                 "macro(find_sdk option)\n    find_package(SDK QUIET)\nendmacro()\n"
                 "if(APPLE)\n    set(APPLE_LIBS x)\nendif()\n")
        base = self.commit("engine/CMakeLists.txt", cmake)
        both, glcore = list(pl.WINDOWS_PARTS), ["editor", "engine-glcore"]
        for old, new, legs in (("    core/B.cpp\n", "    core/B.cpp\n    core/C.cpp\n", glcore),
                               ("    core/A.cpp\n", "", glcore),
                               ("set(APPLE_LIBS x)", "set(APPLE_LIBS y)", glcore),
                               ("        platform/common/Ctx.cpp\n", "        platform/common/Ctx.cpp\n        platform/common/Ctx2.cpp\n", both),
                               ("    set(OTHER ON)\n", "", both),
                               ("ws2_32", "ws2_32 dbghelp", both),
                               ("find_package(SDK QUIET)", "find_package(SDK REQUIRED)", both)):
            head = self.commit("engine/CMakeLists.txt", cmake.replace(old, new))
            code, doc, out = self.run_main("--event", "merge_group", "--base", base, "--head", head, "--out-dir", str(self.tmp / "out"))
            self.assertEqual(code, 0, out)
            self.assertEqual(doc["windows_parts"], legs, (old, new, doc["lanes"]["windows"]["why"]))
            base = head
        self.assertEqual(pl.cmake_scopes("if(A)\nx\nelse()\ny\nendif()\nz\n"), ["A) if(A)", "A) x", "A) ) else()", "A) ) y",
                                                                                   "A) ) endif()", "z"])

    def test_the_queue_reads_the_advisory_lanes(self):
        # tools/mcp/tests/test_a.py alone skips windows (not a Windows input); with docs/editor/ it builds windows too
        head = self.commit("tools/mcp/tests/test_a.py", TEST_FILE.format(extra="# changed"))
        head = self.commit("docs/editor/keyboard-shortcuts.md", "# shortcuts\n")
        gh = self.tmp / "gh.txt"
        code, doc, out = self.run_main("--event", "merge_group", "--base", self.base, "--head", head,
                                       "--out-dir", str(self.tmp / "out"), "--github-output", str(gh),
                                       "--advisory", " ".join(ADVISORY), "--affected-tests", "off")
        self.assertEqual(code, 0, out)
        self.assertEqual(doc["advisory_off"], ["unit", "asan", "htmlui", "mcp", "smoke", "windows-editor-tests"])
        self.assertEqual((doc["mcp"]["mode"], doc["mcp"]["shards"], doc["asan_jobs"], doc["blocking"]), ("none", [], [], []))
        lines = gh.read_text().splitlines()
        for line in ("run_unit=false", "run_asan=false", "run_mcp=false", "run_linux=false", "asan_jobs=[]", "mcp_shards=[]",
                     'build_only=["windows-editor-tests"]'):
            self.assertIn(line, lines)
        # the affected tests (the default): the planned MCP file runs, in its shard, and counts in Check
        gh.unlink()
        code, doc, out = self.run_main("--event", "merge_group", "--base", self.base, "--head", head,
                                       "--out-dir", str(self.tmp / "out"), "--github-output", str(gh),
                                       "--advisory", " ".join(ADVISORY))
        self.assertEqual(code, 0, out)
        self.assertEqual((doc["advisory_off"], doc["blocking"]), (["asan", "smoke", "windows-editor-tests"], ["unit", "htmlui", "mcp"]))
        self.assertEqual((doc["mcp"]["mode"], doc["mcp"]["files"], doc["mcp"]["shards"]), ("planned", ["tools/mcp/tests/test_a.py"], ["1"]))
        lines = gh.read_text().splitlines()
        for line in ("run_unit=false", "run_htmlui=false", "run_mcp=true", "run_linux=true", 'mcp_shards=["1"]', "run_asan=false"):
            self.assertIn(line, lines)
        self.assertEqual([n for n in doc["queue_off"] if n in pl.AFFECTED_LANES], ["unit", "htmlui"])

    def test_a_push_steps_aside_for_a_newer_push_that_builds(self):
        head = self.commit("engine/core/Foo.cpp", "int foo = 3;\n")
        docs = self.commit("docs/specs/S1.md", "newer\n")
        out_dir = str(self.tmp / "out")
        # the newer push changed only what nothing reads: its run plans nothing, so this one builds
        code, doc, out = self.run_main("--event", "push", "--base", self.base, "--head", head, "--newest", docs,
                                       "--out-dir", out_dir)
        self.assertEqual((code, doc["superseded_by"]), (0, None), out)
        self.assertTrue(doc["lanes"]["linux"]["run"], out)
        # main is still at head, or the newer commit is unknown here: it builds
        for newest in (head, "f" * 40):
            code, doc, out = self.run_main("--event", "push", "--base", self.base, "--head", head, "--newest", newest,
                                           "--out-dir", out_dir)
            self.assertTrue(doc["lanes"]["linux"]["run"], (newest, out))
        newer = self.commit("engine/core/Bar.cpp", "int bar;\n")
        gh = self.tmp / "gh.txt"
        code, doc, out = self.run_main("--event", "push", "--base", self.base, "--head", head, "--newest", newer,
                                       "--out-dir", out_dir, "--github-output", str(gh))
        self.assertEqual((code, doc["superseded_by"]), (0, newer), out)
        self.assertEqual([n for n, e in doc["lanes"].items() if e["run"]], ["changes"])
        self.assertIn("engine/core/Bar.cpp", doc["lanes"]["linux"]["why"])
        self.assertIn("run_linux=false", gh.read_text().splitlines())

    def test_the_website_lane_is_planned_from_the_diff(self):
        workflow = ("name: CI\nenv:\n  KEEP_GOING: 1\n\njobs:\n  lint:\n    runs-on: ubuntu-latest\n\n"
                    "  website:\n    runs-on: ubuntu-latest\n    steps:\n      - run: npm ci\n\n"
                    "  check:\n    runs-on: ubuntu-slim\n")
        self.commit(pl.WORKFLOW, workflow)
        base = self.commit(pl.PLANNER, "WEBSITE_PATHS = ('website/*',)\nOTHER = 1\n")
        # the website job is its definition; the workflow's env and another job are not
        for path, old, new, want in ((pl.WORKFLOW, "npm ci", "npm ci --no-audit", True), (pl.WORKFLOW, "KEEP_GOING: 1", "KEEP_GOING: 0", False),
                                     (pl.WORKFLOW, "ubuntu-slim", "ubuntu-latest", False),
                                     (pl.PLANNER, "('website/*',)", "('website/*', 'site/*')", True),
                                     (pl.PLANNER, "OTHER = 1", "OTHER = 2", False)):
            text = (self.root / path).read_text()
            head = self.commit(path, text.replace(old, new))
            gh = self.tmp / "gh.txt"
            gh.write_text("")
            code, doc, out = self.run_main("--event", "pull_request", "--base", base, "--head", head,
                                           "--out-dir", str(self.tmp / "out"), "--github-output", str(gh))
            self.assertEqual(code, 0, out)
            self.assertEqual(doc["lanes"]["website"]["run"], want, (path, old, doc["lanes"]["website"]["why"]))
            self.assertIn(f"run_website={'true' if want else 'false'}", gh.read_text().splitlines())
            base = head
        # a site path is its input, and nothing else's
        head = self.commit("website/src/main.ts", "export {};\n")
        code, doc, out = self.run_main("--event", "pull_request", "--base", base, "--head", head, "--out-dir", str(self.tmp / "out"))
        self.assertEqual([n for n, e in doc["lanes"].items() if e["run"]], ["changes", "website"], out)
        self.assertEqual(pl.website_inputs(self.root, base, ["website/src/main.ts"]), "website/src/main.ts")
        self.assertEqual(pl.website_inputs(self.root, base, ["engine/core/Foo.cpp"]), "")
        # a newer push of the site alone does not supersede a push that builds
        engine = self.commit("engine/core/Foo.cpp", "int foo = 4;\n")
        site = self.commit("website/src/main.ts", "export const a = 1;\n")
        self.assertIsNone(pl.newer_push(self.root, engine, site))

    def test_a_push_is_planned_against_the_last_push_run_that_finished(self):
        # a push run waiting for the one before it is replaced by a newer push's and never runs: the newer
        # one's diff (from github.event.before) would leave its change unbuilt
        built = self.commit("engine/core/Foo.cpp", "int foo = 4;\n")
        skipped = self.commit("engine/core/Bar.cpp", "int bar;\n")
        head = self.commit("docs/specs/S1.md", "head\n")
        runs_json = self.tmp / "runs.json"
        runs_json.write_text(json.dumps([
            {"databaseId": 30, "headSha": head, "status": "in_progress", "conclusion": "", "displayTitle": "docs",
             "createdAt": "2026-11-20T18:00:00Z"},
            {"databaseId": 29, "headSha": skipped, "status": "completed", "conclusion": "cancelled", "displayTitle": "bar",
             "createdAt": "2026-11-20T17:00:00Z"},
            {"databaseId": 28, "headSha": built, "status": "completed", "conclusion": "failure", "displayTitle": "foo",
             "createdAt": "2026-11-20T16:00:00Z"}]))
        code, doc, out = self.run_main("--event", "push", "--base", skipped, "--head", head, "--out-dir", str(self.tmp / "out"),
                                       "--previous-runs", str(runs_json), "--run-id", "30")
        self.assertEqual((code, doc["base"]), (0, built), out)
        self.assertEqual(doc["files"], ["docs/specs/S1.md", "engine/core/Bar.cpp"])
        self.assertTrue(doc["lanes"]["linux"]["run"], out)
        self.assertTrue(any("run 28" in n for n in doc["notes"]), doc["notes"])
        # no earlier run finished, or the list is unreadable: the push's own diff
        for text in ("[]", "not json"):
            runs_json.write_text(text)
            code, doc, out = self.run_main("--event", "push", "--base", skipped, "--head", head,
                                           "--out-dir", str(self.tmp / "out"), "--previous-runs", str(runs_json), "--run-id", "30")
            self.assertEqual((code, doc["base"], doc["files"]), (0, skipped, ["docs/specs/S1.md"]), (text, out))

    def test_the_advisory_run_is_planned_against_the_last_advisory_run_that_finished(self):
        tested = self.commit("engine/core/Foo.cpp", "int foo = 5;\n")
        head = self.commit("tools/mcp/tests/test_a.py", TEST_FILE.format(extra="# changed"))
        title = pl.ADVISORY_TITLE + "main at "
        runs_json = self.tmp / "runs.json"

        def write(*entries):
            runs_json.write_text(json.dumps([{"databaseId": i, "headSha": sha, "status": status, "conclusion": conclusion,
                                              "displayTitle": t, "createdAt": f"2026-11-20T{i:02d}:00:00Z"}
                                             for i, sha, status, conclusion, t in entries]))

        def run_advisory():
            return self.run_main("--event", "advisory", "--base", head, "--head", head, "--out-dir", str(self.tmp / "out"),
                                 "--advisory", " ".join(ADVISORY), "--previous-runs", str(runs_json), "--run-id", "20")
        # (a full dispatch is no advisory run; a cancelled one never ran or stopped)
        write((20, head, "in_progress", "", title + head), (19, self.base, "completed", "success", "CI"),
              (18, self.base, "completed", "cancelled", title + self.base), (17, tested, "completed", "failure", title + tested))
        code, doc, out = run_advisory()
        self.assertEqual((code, doc["event"], doc["base"], doc["head"]), (0, "advisory", tested, head), out)
        self.assertEqual(doc["files"], ["tools/mcp/tests/test_a.py"])
        self.assertEqual((doc["mcp"]["files"], doc["mcp"]["shards"]), (["tools/mcp/tests/test_a.py"], ["1"]), out)
        self.assertTrue(any("run 17" in n for n in doc["notes"]), doc["notes"])
        # it runs the advisory tests the queue left out, unfiltered: judged against a PR's selection of its diff
        self.assertEqual((doc["shadow"]["files"], doc["shadow"]["mcp"]), (["tools/mcp/tests/test_a.py"], ["test_a.py"]))
        # main is still at the last tested head: nothing runs
        write((20, head, "in_progress", "", title + head), (17, head, "completed", "success", title + head))
        code, doc, out = run_advisory()
        self.assertEqual([n for n, e in doc["lanes"].items() if e["run"]], ["changes"], out)
        # no advisory run finished yet: every advisory lane (fail open)
        write((20, head, "in_progress", "", title + head))
        code, doc, out = run_advisory()
        self.assertTrue(all(doc["lanes"][n]["run"] for n in ("linux", "unit", "asan", "htmlui", "mcp", "smoke", "windows")), out)
        self.assertEqual(doc["mcp"]["mode"], "ci")
        self.assertTrue(any("no earlier advisory run" in f for f in doc["fallbacks"]), doc["fallbacks"])
        # (no base: --base is a placeholder, and the report must not say "the changes since" it)
        self.assertIsNone(doc["base"])

    def test_unusable_arguments_exit_2(self):
        with self.assertRaises(SystemExit) as e, redirect_stdout(io.StringIO()):
            sys.stderr, saved = io.StringIO(), sys.stderr
            try:
                pl.main(["--event", "tag", "--base", "a", "--head", "b", "--out-dir", str(self.tmp)])
            finally:
                sys.stderr = saved
        self.assertEqual(e.exception.code, 2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
