"""Tests of tools/ci/plan_inputs.py (python3 -I tools/ci/test_plan_inputs.py; stdlib and git only).

The compact deps dump (what check-changed reads of it selects the same suites), and publish and fetch
against a scratch bare repository standing in for origin: a first publish makes the branch, a second
keeps the files it does not replace, an append keeps the newest lines, a lost race retries, and a
missing branch fetches nothing.
"""

from __future__ import annotations

import gzip
import io
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import plan_inputs as pi  # noqa: E402
import check_changed as cc  # noqa: E402

DEPS = """libs/x/CMakeFiles/x.dir/a.c.o: #deps 2, deps mtime 1 (VALID)
    /src/engine/libs/x/a.c
    /usr/include/stdio.h

engine/tests/CMakeFiles/core.dir/core/FooTest.cpp.o: #deps 4, deps mtime 1 (VALID)
    /src/engine/tests/core/FooTest.cpp
    /usr/include/c++/14/vector
    /src/engine/core/Foo.h
    /src/engine/core/Bar.h

engine/CMakeFiles/engine.dir/core/Foo.cpp.o: #deps 3, deps mtime 1 (VALID)
    /src/engine/core/Foo.cpp
    /src/engine/core/Foo.h
    /usr/include/string.h

"""


def sh(cwd: Path, *args: str) -> str:
    return subprocess.run(list(args), cwd=str(cwd), check=True, capture_output=True, text=True).stdout


class Compact(unittest.TestCase):
    def test_keeps_what_check_changed_reads(self):
        text = pi.compact_deps(DEPS)
        self.assertNotIn("/usr/", text)
        self.assertLess(len(text), len(DEPS))
        root = Path("/nonexistent-root")
        tree = root / "build/linux/core-tests"
        full = cc.parse_ninja_deps(DEPS, tree, root)
        small = cc.parse_ninja_deps(text, tree, root)
        # the test units, with every dependency in the repository
        self.assertEqual(small["engine/tests/CMakeFiles/core.dir/core/FooTest.cpp.o"],
                         ["engine/tests/core/FooTest.cpp", "engine/core/Foo.h", "engine/core/Bar.h"])
        # another object keeps what it includes of the repository (nearest_consumers walks it); a vendored
        # library's object only its source
        self.assertEqual(small["engine/CMakeFiles/engine.dir/core/Foo.cpp.o"], ["engine/core/Foo.cpp", "engine/core/Foo.h"])
        self.assertEqual(small["libs/x/CMakeFiles/x.dir/a.c.o"], ["engine/libs/x/a.c"])
        self.assertEqual(cc.nearest_consumers("engine/core/Foo.cpp", small), cc.nearest_consumers("engine/core/Foo.cpp", full))
        read = lambda p: "TEST(Foo, A) {}\n"
        for changed in (["engine/core/Foo.cpp"], ["engine/core/Bar.h"], ["engine/core/Baz.h"]):
            self.assertEqual(cc.select_units(changed, small, read), cc.select_units(changed, full, read), changed)
        self.assertIn("engine/core/Foo.cpp", text)


class Branch(unittest.TestCase):
    """publish and fetch against a bare repository (origin) from a clone of it."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="plan-inputs-"))
        self.origin = self.tmp / "origin.git"
        sh(self.tmp, "git", "init", "-q", "--bare", "-b", "main", str(self.origin))
        self.work = self.tmp / "work"
        sh(self.tmp, "git", "clone", "-q", str(self.origin), str(self.work))
        sh(self.work, "git", "config", "user.email", "t@example.com")
        sh(self.work, "git", "config", "user.name", "t")
        (self.work / "a.txt").write_text("a\n")
        sh(self.work, "git", "add", "-A")
        sh(self.work, "git", "commit", "-qm", "main")
        sh(self.work, "git", "push", "-q", "origin", "main")
        self.head = sh(self.work, "git", "rev-parse", "HEAD").strip()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def file(self, name: str, text: str) -> Path:
        p = self.tmp / "in" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
        return p

    def run_main(self, *argv: str) -> tuple[int, str]:
        out = io.StringIO()
        with redirect_stdout(out):
            code = pi.main(list(argv))
        return code, out.getvalue()

    def branch_file(self, path: str) -> bytes:
        return subprocess.run(["git", "--git-dir", str(self.origin), "show", f"{pi.BRANCH}:{path}"],
                              check=True, capture_output=True).stdout

    def test_fetch_without_the_branch_fetches_nothing(self):
        code, out = self.run_main("fetch", "--repo", str(self.work), "--out", str(self.tmp / "got"))
        self.assertEqual(code, 0, out)
        self.assertIn("no ci-plan-inputs branch", out)
        self.assertFalse((self.tmp / "got" / "coverage-map.json").exists())

    def test_publish_then_fetch(self):
        cmap = self.file("coverage-map.json", json.dumps({"commit": self.head, "sources": {}}))
        core = self.file("deps/core-tests.deps", DEPS)
        code, out = self.run_main("publish", "--repo", str(self.work), "--commit", self.head, "--run", "11",
                                  "--set", f"coverage-map={cmap}", "--set", f"deps/core-tests={core}")
        self.assertEqual(code, 0, out)
        # stored compressed (the deps compacted), with a manifest of where each came from
        self.assertEqual(json.loads(gzip.decompress(self.branch_file("coverage-map.json.gz")))["commit"], self.head)
        self.assertEqual(gzip.decompress(self.branch_file("deps/core-tests.deps.gz")).decode(), pi.compact_deps(DEPS))
        manifest = json.loads(self.branch_file("manifest.json"))
        self.assertEqual((manifest["coverage-map"]["commit"], manifest["coverage-map"]["run"]), (self.head, "11"))
        # a second publish replaces only what it names, and the branch stays one commit
        editor = self.file("deps/editor-tests.deps", DEPS)
        code, out = self.run_main("publish", "--repo", str(self.work), "--commit", self.head, "--run", "12",
                                  "--set", f"deps/editor-tests={editor}", "--set", f"deps/core-tests={core}")
        self.assertEqual(code, 0, out)
        log = sh(self.origin, "git", "log", "--format=%H", pi.BRANCH).split()
        self.assertEqual(len(log), 1)
        manifest = json.loads(self.branch_file("manifest.json"))
        self.assertEqual((manifest["coverage-map"]["run"], manifest["deps/editor-tests"]["run"]), ("11", "12"))
        got = self.tmp / "got"
        code, out = self.run_main("fetch", "--repo", str(self.work), "--out", str(got))
        self.assertEqual(code, 0, out)
        self.assertEqual(json.loads((got / "coverage-map.json").read_text())["commit"], self.head)
        self.assertEqual((got / "deps" / "editor-tests.deps").read_text(), pi.compact_deps(DEPS))
        self.assertTrue((got / "deps" / "core-tests.deps").is_file())
        self.assertFalse((got / "deps" / "htmlui-tests.deps").exists())
        self.assertEqual(json.loads((got / "manifest.json").read_text())["deps/core-tests"]["run"], "12")

    def test_append_keeps_the_newest_lines(self):
        for i in range(5):
            line = self.file(f"l{i}.json", json.dumps({"run": i}))
            code, out = self.run_main("publish", "--repo", str(self.work), "--commit", self.head, "--run", str(i),
                                      "--append", f"shadow={line}", "--keep", "3")
            self.assertEqual(code, 0, out)
        lines = self.branch_file("shadow.jsonl").decode().splitlines()
        self.assertEqual([json.loads(x)["run"] for x in lines], [2, 3, 4])
        got = self.tmp / "got"
        self.run_main("fetch", "--repo", str(self.work), "--out", str(got))
        self.assertEqual(len((got / "shadow.jsonl").read_text().splitlines()), 3)

    def test_a_lost_race_publishes_on_top_of_the_winner(self):
        a = self.file("coverage-map.json", "{}")
        b = self.file("deps/core-tests.deps", DEPS)
        real = pi.push
        calls = []

        def racing_push(repo, commit, lease, remote="origin"):
            if not calls:
                # another job publishes between this one's read and its push
                calls.append("other")
                pi.publish(Path(repo), {"coverage-map": a}, {}, 500, self.head, "other")
            calls.append("mine")
            return real(repo, commit, lease, remote)

        pi.push = racing_push
        try:
            code, out = self.run_main("publish", "--repo", str(self.work), "--commit", self.head, "--run", "13",
                                      "--set", f"deps/core-tests={b}")
        finally:
            pi.push = real
        self.assertEqual(code, 0, out)
        manifest = json.loads(self.branch_file("manifest.json"))
        self.assertEqual((manifest["coverage-map"]["run"], manifest["deps/core-tests"]["run"]), ("other", "13"))

    def test_unknown_names_are_refused(self):
        p = self.file("x.json", "{}")
        with redirect_stdout(io.StringIO()):
            for bad in (["--set", f"../escape={p}"], ["--set", f"secrets={p}"], ["--append", f"coverage-map={p}"]):
                with self.assertRaises(SystemExit) as error:
                    sys.stderr, saved = io.StringIO(), sys.stderr
                    try:
                        pi.main(["publish", "--repo", str(self.work), "--commit", self.head, "--run", "1", *bad])
                    finally:
                        sys.stderr = saved
                self.assertEqual(error.exception.code, 2, bad)



class EngineLibsOverride(unittest.TestCase):
    """docs/specs/S102-prebuilt-engine-library.md R17, AC10: the flag that makes a pull request's MCP compile tests
    link the last nightly's engine library archives is set only for a change outside engine/ and the toolchain
    files, and only once the gate file the nightly writes reads GATE_NIGHTLIES clean nightlies in a row."""

    def gate(self, clean):
        return {"clean": clean, "history": []}

    def test_only_a_change_outside_the_engine_and_the_toolchain(self):
        ten = self.gate(pi.GATE_NIGHTLIES)
        for event in ("pull_request", "merge_group"):
            on, why = pi.engine_libs_override(event, ["editor/window/Inspector.cpp", "tools/mcp/tests/test_hub.py"], ten)
            self.assertTrue(on, why)
            for f in ("engine/core/Scene.cpp", "engine/cmake/JasperLinuxClang.cmake", "tools/toolchains/linux-clang.json",
                      "docker/linux.Dockerfile"):
                on, why = pi.engine_libs_override(event, ["editor/App.cpp", f], ten)
                self.assertFalse(on, f)
                self.assertIn(f, why)
            self.assertFalse(pi.engine_libs_override(event, None, ten)[0])
        # never a push, an advisory, full or nightly run (the nightly links its own release's)
        for event in ("push", "advisory", "full", "nightly", "workflow_dispatch"):
            self.assertFalse(pi.engine_libs_override(event, ["editor/App.cpp"], ten)[0], event)

    def test_only_after_ten_clean_nightlies(self):
        for clean, on in ((0, False), (9, False), (10, True), (11, True)):
            got, why = pi.engine_libs_override("pull_request", ["editor/App.cpp"], self.gate(clean))
            self.assertEqual(got, on, (clean, why))
        # no gate file, or a garbled one: a count of 0
        with tempfile.TemporaryDirectory() as d:
            bad = Path(d) / "gate.json"
            for text in ("", "[]", '{"clean": "10"}', '{"clean": -3}', '{"clean": true}'):
                bad.write_text(text)
                self.assertEqual(pi.read_gate(bad)["clean"], 0, text)
            self.assertEqual(pi.read_gate(Path(d) / "missing.json")["clean"], 0)
            self.assertEqual(pi.read_gate(None)["clean"], 0)

    def test_the_plan_carries_it_to_the_mcp_lane(self):
        import plan_lanes as pl
        with tempfile.TemporaryDirectory() as d:
            gate = Path(d) / "gate.json"
            gate.write_text(json.dumps({"clean": 12, "history": []}))
            runs = {"lanes": {"mcp": {"run": True, "why": "x"}}}
            self.assertTrue(pl.engine_libs_override("pull_request", {"files": ["editor/App.cpp"]}, runs, gate)["on"])
            self.assertFalse(pl.engine_libs_override("pull_request", {"files": ["engine/a.cpp"]}, runs, gate)["on"])
            self.assertFalse(pl.engine_libs_override("pull_request", {"files": ["editor/App.cpp"]}, runs, None)["on"])
            idle = {"lanes": {"mcp": {"run": False, "why": "x"}}}
            self.assertFalse(pl.engine_libs_override("pull_request", {"files": ["editor/App.cpp"]}, idle, gate)["on"])

    def test_the_nightly_counts_clean_nightlies_and_a_failure_starts_again(self):
        jobs = ["prebuilt-enginelib-linux", "prebuilt-enginelib-windows"]
        files = ["test_hub.py", "test_lifecycle_export.py"]
        ok = {"prebuilt-enginelib-linux": {"result": "success"}, "prebuilt-enginelib-windows": "success", "mcp": "failure"}
        mcp_reports = {"mcp-3": {"failures": [{"title": "test_voxels.py::test_x failed"}]}}
        verdict, why = pi.gate_verdict(ok, mcp_reports, jobs, "mcp", files)
        self.assertTrue(verdict, why)
        gate = pi.next_gate(self.gate(9), verdict, why, "1", "a" * 40)
        self.assertEqual((gate["clean"], gate["history"][-1]["verdict"]), (10, "clean"))
        # an archive-path job red, cancelled or missing, or a file linking the archives failing: back to 0
        for needs, reports in (({**ok, "prebuilt-enginelib-windows": "failure"}, {}),
                               ({**ok, "prebuilt-enginelib-linux": "cancelled"}, {}),
                               ({"prebuilt-enginelib-linux": "success", "mcp": "success"}, {}),
                               ({**ok, "mcp": "cancelled"}, {}),
                               (ok, {"mcp-1": {"failures": [{"title": "test_lifecycle_export.py::test_play failed"}]}})):
            verdict, why = pi.gate_verdict(needs, reports, jobs, "mcp", files)
            self.assertIs(verdict, False, (needs, reports))
            self.assertEqual(pi.next_gate(gate, verdict, why, "2", "b" * 40)["clean"], 0)
        # no release that night: nothing built, the count stands
        verdict, why = pi.gate_verdict({j: "skipped" for j in jobs} | {"mcp": "success"}, {}, jobs, "mcp", files)
        self.assertIsNone(verdict)
        self.assertEqual(pi.next_gate(gate, verdict, why, "3", "c" * 40)["clean"], 10)
        # the history keeps the newest GATE_HISTORY nights
        for i in range(pi.GATE_HISTORY + 5):
            gate = pi.next_gate(gate, True, "x", str(i), "d" * 40)
        self.assertEqual(len(gate["history"]), pi.GATE_HISTORY)

    def test_the_files_linking_the_archives_are_ac8_s(self):
        # every compile test but those that check the compile path itself (harness.compile_env(..., local=True)):
        # test_build.py, test_build_parity.py and test_compile_without_modules.py. The last also
        # checks the engine compiled without the sound layer that every archive variant holds (S102 Deviation (q))
        files = pi.archive_mcp_files(HERE.parent / "mcp" / "tests")
        self.assertEqual(files, ["test_animation_properties_export.py", "test_debug_overlay.py",
                                 "test_html_ui_effects_export.py", "test_hub.py", "test_lifecycle_export.py",
                                 "test_localization_export.py", "test_physics_2d.py", "test_physics_contacts_export.py",
                                 "test_shader_globals.py", "test_ui_canvas_group.py"])

    def test_the_command_writes_the_gate(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            needs = d / "needs.json"
            needs.write_text(json.dumps({"prebuilt-enginelib-linux": {"result": "success"}, "mcp": {"result": "success"}}))
            previous = d / "previous.json"
            previous.write_text(json.dumps({"clean": 4, "history": []}))
            out = d / "gate.json"
            with redirect_stdout(io.StringIO()) as printed:
                code = pi.main(["enginelib-gate", "--previous", str(previous), "--needs", str(needs), "--reports", str(d / "none"),
                                "--jobs", "prebuilt-enginelib-linux", "--run", "9", "--commit", "e" * 40, "--out", str(out)])
            self.assertEqual(code, 0)
            self.assertEqual(json.loads(out.read_text())["clean"], 5)
            self.assertIn("5 clean nightlies in a row", printed.getvalue())
            # and publish stores it as a plan input that fetch gives back
            self.assertIn("enginelib-gate", pi.SETS)

if __name__ == "__main__":
    unittest.main(verbosity=2)
