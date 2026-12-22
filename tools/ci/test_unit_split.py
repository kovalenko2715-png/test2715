#!/usr/bin/env python3
"""Tests of tools/ci/unit_split.py (python3 -I tools/ci/test_unit_split.py; stdlib only, no build).

The compile parts (disjoint, covering, the same in every job), the shuffled order's seed, the
test shards (checked with a googletest filter matcher: the shards of a filter partition what the
filter selects), the ccache pack, the wait for the other part (a fake GitHub API and clock), and
the command line with a fake Ninja and a fake test binary.
"""

from __future__ import annotations

import fnmatch
import json
import os
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import unit_split as us  # noqa: E402

COMMANDS = """\
cd /src/build/linux/editor-tests && /usr/bin/cmake -E echo gen
/usr/bin/python3 /src/tools/gen.py -c config.json -o generated/Out.h
/usr/bin/ccache /usr/bin/cc -DX=1 -I/src -O2 -g -o libs/a/CMakeFiles/a.dir/a.c.o -c /src/libs/a/a.c
/usr/bin/ccache /usr/bin/c++ -DX=1 -I/src -O2 -g -o CMakeFiles/e.dir/editor/B.cpp.o -c /src/editor/B.cpp
/usr/bin/ccache /usr/bin/c++ -DX=1 -I/src -O2 -g -o CMakeFiles/e.dir/editor/A.cpp.o -c /src/editor/A.cpp
/usr/bin/ccache /usr/bin/c++ -x c++-header -o CMakeFiles/e.dir/cmake_pch.hxx.gch -c /src/build/cmake_pch.hxx.cxx
/usr/bin/ccache /usr/bin/c++ -DX=1 -I/src -O2 -g -o CMakeFiles/t.dir/editor/tests/CTest.cpp.o -c /src/editor/tests/CTest.cpp
/usr/bin/ccache /usr/bin/c++ -DX=1 -I/src -O2 -g -o CMakeFiles/e.dir/editor/A.cpp.o -c /src/editor/A.cpp
: && /usr/bin/c++ -O2 -g CMakeFiles/t.dir/editor/tests/CTest.cpp.o -o jasperengine-editor-tests && :
"""

LISTING = """\
Running main() from TestMain.cpp
Vector3.
  Adds
  Scales
Quaternion.
  SlerpReturnsTheEndPoints
  DISABLED_Flaky
Inst/Param.
  Holds/0  # GetParam() = 1
  Holds/1  # GetParam() = 2
Typed/0.  # TypeParam = int
  Works
DISABLED_Off.
  Never
RenderGpu.
  Draws
  Clears
  Reads
TitleGenGpuSlow.
  Deterministic
"""


def matches(name: str, flt: str) -> bool:
    """googletest's filter: positive patterns, then after the first '-' the negative ones."""
    pos, _, neg = flt.partition("-")
    def any_of(patterns: str) -> bool:
        return any(fnmatch.fnmatchcase(name, p) for p in patterns.split(":") if p)
    return any_of(pos or "*") and not any_of(neg)


def names(suites: dict[str, list[str]]) -> list[str]:
    return [f"{s}.{t}" for s, tests in suites.items() for t in tests]


def runnable(name: str) -> bool:
    suite, test = name.split(".", 1)
    return not suite.startswith("DISABLED_") and not test.startswith("DISABLED_")


class Parts(unittest.TestCase):
    def test_compile_objects_are_the_compile_steps(self):
        self.assertEqual(us.compile_objects(COMMANDS), [
            "CMakeFiles/e.dir/editor/A.cpp.o", "CMakeFiles/e.dir/editor/B.cpp.o",
            "CMakeFiles/t.dir/editor/tests/CTest.cpp.o", "libs/a/CMakeFiles/a.dir/a.c.o"])

    def test_parts_are_disjoint_and_cover_every_object(self):
        objects = [f"o/{i:04d}.cpp.o" for i in range(1001)]
        for n in (1, 2, 3):
            parts = [us.take_part(objects, k, n) for k in range(1, n + 1)]
            self.assertEqual(sorted(sum(parts, [])), objects)
            self.assertLessEqual(max(map(len, parts)) - min(map(len, parts)), 1)
        # every job lists the commands in its own order: the parts do not depend on it
        shuffled = list(reversed(objects))
        self.assertEqual(us.take_part(sorted(shuffled), 1, 2), us.take_part(objects, 1, 2))

    def test_a_part_does_not_wait_for_the_libraries(self):
        # CMake makes a target's custom commands (generated headers) wait for its link libraries, and its
        # objects for the executables it depends on (core-tests: the crash test), all order-only: every
        # part would link every library first (the core tree: 1,955 of 2,577 steps for 1/40 of its
        # objects). The part's own build file drops what a linker makes from the order-only inputs
        ninja = (
            "include CMakeFiles/rules.ninja\n"
            "build libs/box2d/libbox2d.a: C_STATIC_LIBRARY_LINKER__box2d_RelWithDebInfo libs/box2d/a.c.o\n"
            "build libs/lua/liblua.a: C_STATIC_LIBRARY_LINKER__lua_RelWithDebInfo libs/lua/b.c.o\n"
            "build tests/crash: CXX_EXECUTABLE_LINKER__crash_RelWithDebInfo c.o | libs/lua/liblua.a || libs/lua/liblua.a\n"
            "build generated/shaderlib.h | ${cmake_ninja_workdir}generated/shaderlib.h: CUSTOM_COMMAND /src/a.frag "
            "/src/embed.cmake || libs/box2d/libbox2d.a libs/lua/liblua.a\n"
            "  COMMAND = cd /src && cmake -P embed.cmake\n"
            "build gen/tool.h: CUSTOM_COMMAND /src/x.in | tests/crash || libs/lua/liblua.a gen/other.h\n"
            "build CMakeFiles/e.dir/A.cpp.o: CXX_COMPILER__e_RelWithDebInfo /src/A.cpp || cmake_object_order_depends_target_e\n"
            "build cmake_object_order_depends_target_e: phony || cmake_object_order_depends_target_box2d "
            "generated/shaderlib.h tests/crash\n")
        self.assertEqual(us.part_ninja(ninja).splitlines(), [
            "include CMakeFiles/rules.ninja",
            "build libs/box2d/libbox2d.a: C_STATIC_LIBRARY_LINKER__box2d_RelWithDebInfo libs/box2d/a.c.o",
            "build libs/lua/liblua.a: C_STATIC_LIBRARY_LINKER__lua_RelWithDebInfo libs/lua/b.c.o",
            "build tests/crash: CXX_EXECUTABLE_LINKER__crash_RelWithDebInfo c.o | libs/lua/liblua.a",
            "build generated/shaderlib.h | ${cmake_ninja_workdir}generated/shaderlib.h: CUSTOM_COMMAND /src/a.frag /src/embed.cmake",
            "  COMMAND = cd /src && cmake -P embed.cmake",
            # a tool the command runs is a real input: it stays
            "build gen/tool.h: CUSTOM_COMMAND /src/x.in | tests/crash || gen/other.h",
            "build CMakeFiles/e.dir/A.cpp.o: CXX_COMPILER__e_RelWithDebInfo /src/A.cpp || cmake_object_order_depends_target_e",
            "build cmake_object_order_depends_target_e: phony || cmake_object_order_depends_target_box2d generated/shaderlib.h"])

    def test_part_syntax(self):
        self.assertEqual(us.parse_part("1/2"), (1, 2))
        for bad in ("0/2", "3/2", "2", "a/b", "1/0", ""):
            with self.assertRaises(ValueError, msg=bad):
                us.parse_part(bad)


class Shards(unittest.TestCase):
    def suites(self):
        return us.parse_listing(LISTING)

    def test_listing(self):
        s = self.suites()
        self.assertEqual(list(s), ["Vector3", "Quaternion", "Inst/Param", "Typed/0", "DISABLED_Off", "RenderGpu",
                                   "TitleGenGpuSlow"])
        self.assertEqual(s["Inst/Param"], ["Holds/0", "Holds/1"])
        self.assertEqual(s["Typed/0"], ["Works"])

    def check_partition(self, base: str | None, n: int, listed: dict[str, list[str]] | None = None):
        listed = listed if listed is not None else self.suites()
        everything = names(listed)
        wanted = [t for t in everything if matches(t, base or "*") and runnable(t)]
        # what `--gtest_list_tests --gtest_filter=<base>` lists (disabled tests included)
        selected = {s: [t for t in tests if matches(f"{s}.{t}", base or "*")] for s, tests in listed.items()}
        selected = {s: tests for s, tests in selected.items() if tests}
        shards = [us.shard_filter(selected, base, k, n) for k in range(1, n + 1)]
        ran = [[t for t in everything if matches(t, f) and runnable(t)] for f in shards]
        return wanted, ran

    def test_shards_partition_everything(self):
        wanted, ran = self.check_partition(None, 2)
        self.assertEqual(sorted(sum(ran, [])), sorted(wanted))
        self.assertTrue(all(ran), ran)
        # balanced by tests: 9 runnable tests over 2 shards
        self.assertLessEqual(abs(len(ran[0]) - len(ran[1])), 1)

    def test_shards_keep_the_planned_filter(self):
        for base in ("Vector3.*:RenderGpu.*:Inst/*.*", "*-*Gpu*", "*Gpu*-RenderGpu.Clears", "Vector3.*:Quaternion.*-Vector3.Adds"):
            wanted, ran = self.check_partition(base, 2)
            self.assertEqual(sorted(sum(ran, [])), sorted(wanted), base)
            self.assertTrue(all(ran), (base, ran))

    def test_fewer_suites_than_shards_splits_the_tests(self):
        wanted, ran = self.check_partition("RenderGpu.*", 2)
        self.assertEqual(sorted(sum(ran, [])), sorted(wanted))
        self.assertTrue(all(ran), ran)

    def test_fewer_tests_than_shards_runs_them_in_every_shard(self):
        # a shard that runs nothing fails its lane; one planned test runs in both
        wanted, ran = self.check_partition("TitleGenGpuSlow.*", 2)
        self.assertEqual(ran, [wanted, wanted])

    def test_nothing_selected_is_an_error(self):
        with self.assertRaises(ValueError):
            us.shard_filter({}, "Nothing.*", 1, 2)

    def test_one_shard_is_the_filter(self):
        self.assertEqual(us.shard_filter(self.suites(), "Vector3.*", 1, 1), "Vector3.*")

    def seconds_of(self, flt: str, seconds: dict[str, float], listed: dict[str, list[str]]) -> float:
        return sum(seconds.get(s, 0) for s, tests in listed.items()
                   if any(matches(f"{s}.{t}", flt) and runnable(f"{s}.{t}") for t in tests))

    def test_recorded_seconds_balance_the_shards(self):
        # the core tests: one GPU suite of a test takes a quarter of the run (TitleArtScenesGpuSlow, 754 of
        # 2,879 s, run 48820313378), the many small suites the rest: by test count one shard took 1,960 s
        # and the other 919; by the suites' recorded seconds each takes half
        listed = {"TitleGenGpuSlow": ["Deterministic"], "RenderGpu": ["Draws", "Clears", "Reads"],
                  **{f"Math{i}": ["A", "B", "C", "D"] for i in range(10)}}
        seconds = {"TitleGenGpuSlow": 600.0, "RenderGpu": 300.0, **{f"Math{i}": 30.0 for i in range(10)}}
        shards = [us.shard_filter(listed, None, k, 2, seconds) for k in (1, 2)]
        took = [self.seconds_of(f, seconds, listed) for f in shards]
        self.assertEqual(sorted(took), [600.0, 600.0])
        ran = [[t for t in names(listed) if matches(t, f)] for f in shards]
        self.assertEqual(sorted(sum(ran, [])), sorted(names(listed)))
        # by count (no timings): the slow suite's shard takes more than its half
        counted = [self.seconds_of(us.shard_filter(listed, None, k, 2), seconds, listed) for k in (1, 2)]
        self.assertGreater(max(counted), 700.0)

    def test_a_suite_without_a_record_lands_in_one_shard_by_its_tests(self):
        # a suite added after the timings were recorded weighs its tests at the recorded mean a test
        # (here 10 s), so every job places it the same, and the recorded ones keep their balance
        listed = {"Slow": ["A"], "Mid": ["A", "B"], "New": ["A", "B", "C"]}
        seconds = {"Slow": 30.0, "Mid": 0.0}
        self.assertEqual(us.suite_weights({s: t for s, t in listed.items()}, seconds),
                         {"Slow": 30000, "Mid": 1, "New": 30000})
        shards = [us.shard_filter(listed, None, k, 2, seconds) for k in (1, 2)]
        ran = [[t for t in names(listed) if matches(t, f)] for f in shards]
        self.assertEqual(sorted(sum(ran, [])), sorted(names(listed)))
        self.assertEqual([t for t in ran[0] if t.startswith("New.")] or [t for t in ran[1] if t.startswith("New.")],
                         ["New.A", "New.B", "New.C"])
        # (whatever order a job lists them in)
        again = [us.shard_filter(dict(reversed(listed.items())), None, k, 2, seconds) for k in (1, 2)]
        self.assertEqual([[t for t in names(listed) if matches(t, f)] for f in again], ran)

    def test_suites_recorded_at_zero_seconds_still_fill_every_shard(self):
        # (a weight of 0 would leave every suite on the first shard and the second would run nothing)
        listed = {"A": ["X"], "B": ["X"], "C": ["X"]}
        wanted, ran = self.check_partition(None, 2, listed)
        for seconds in ({"A": 0.0, "B": 0.0, "C": 0.0}, {"Other": 5.0}, {}):
            shards = [us.shard_filter(listed, None, k, 2, seconds) for k in (1, 2)]
            ran = [[t for t in names(listed) if matches(t, f)] for f in shards]
            self.assertEqual(sorted(sum(ran, [])), sorted(wanted), seconds)
            self.assertTrue(all(ran), (seconds, ran))

    def test_timings_keep_the_planned_filter(self):
        seconds = {"RenderGpu": 50.0, "TitleGenGpuSlow": 200.0, "Vector3": 1.0}
        for base in (None, "Vector3.*:RenderGpu.*:Inst/*.*", "*-*Gpu*", "*Gpu*-RenderGpu.Clears", "RenderGpu.*", "TitleGenGpuSlow.*"):
            listed = self.suites()
            everything = names(listed)
            wanted = [t for t in everything if matches(t, base or "*") and runnable(t)]
            selected = {s: [t for t in tests if matches(f"{s}.{t}", base or "*")] for s, tests in listed.items()}
            selected = {s: tests for s, tests in selected.items() if tests}
            shards = [us.shard_filter(selected, base, k, 2, seconds) for k in (1, 2)]
            ran = [[t for t in everything if matches(t, f) and runnable(t)] for f in shards]
            self.assertEqual(sorted(set(sum(ran, []))), sorted(wanted), base)
            self.assertTrue(all(ran), (base, ran))

    def test_timings_of_a_binary(self):
        self.assertEqual(us.timings_key("build/linux/core-tests/tests/core/jasperengine-core-tests"), "core")
        self.assertEqual(us.timings_key("build/windows/engine-glcore/tests/core/jasperengine-core-tests.exe"), "core")
        self.assertEqual(us.timings_key("/b/htmlui-tests-glcore/tests/htmlui/jasperengine-htmlui-tests"), "htmlui")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "t.json"
            path.write_text('{"core": {"A": 1.5}, "editor": {}}')
            self.assertEqual(us.load_timings(path, "core"), {"A": 1.5})
            # no entry, an empty one, no file or a broken one: balanced by test count
            self.assertIsNone(us.load_timings(path, "editor"))
            self.assertIsNone(us.load_timings(path, "htmlui"))
            self.assertIsNone(us.load_timings(Path(tmp) / "none.json", "core"))
            path.write_text("{")
            self.assertIsNone(us.load_timings(path, "core"))
            self.assertIsNone(us.load_timings(None, "core"))

    def test_the_committed_timings_hold_the_split_suites(self):
        # tools/ci/unit-timings.json: the core and HTML UI tests' suites (UNIT_PARTS, HTMLUI_PARTS)
        doc = json.loads((HERE / "unit-timings.json").read_text())
        for key in ("core", "htmlui"):
            self.assertGreater(len(doc[key]), 100, key)
            self.assertTrue(all(isinstance(v, (int, float)) and v >= 0 for v in doc[key].values()), key)

    def test_args_replace_the_filter_and_keep_the_rest(self):
        rest, flt = us.split_filter(["--gtest_repeat=2", "--gtest_filter=A.*", "--gtest_filter=B.*", "--x"])
        self.assertEqual((rest, flt), (["--gtest_repeat=2", "--x"], "B.*"))
        self.assertEqual(us.split_filter([]), ([], None))


class Order(unittest.TestCase):
    def test_the_seed_is_the_commit_prefix_modulo_99999_plus_1(self):
        # main at 7da3d317f9: 0x7da3d317 = 2107888407 = 21079 * 99999 + 9486
        self.assertEqual(us.order_args("7da3d317f9f32182f71022760f71249e9039bbd4"),
                         "--gtest_shuffle --gtest_random_seed=9487")
        self.assertEqual(us.order_args("7DA3D317"), "--gtest_shuffle --gtest_random_seed=9487")

    def test_the_seed_stays_in_googletests_range(self):
        # 0 would seed from the clock; googletest takes at most 99999
        self.assertEqual(us.order_args("00000000" + "0" * 32), "--gtest_shuffle --gtest_random_seed=1")
        self.assertEqual(us.order_args(f"{99998:08x}" + "0" * 32), "--gtest_shuffle --gtest_random_seed=99999")
        self.assertEqual(us.order_args(f"{99999:08x}" + "0" * 32), "--gtest_shuffle --gtest_random_seed=1")
        self.assertEqual(us.order_args("ffffffff" + "0" * 32), "--gtest_shuffle --gtest_random_seed=10246")

    def test_not_a_sha_is_an_error(self):
        for sha in ("", "7da3d31", "main", "7da3d317 ", "g" * 40):
            with self.assertRaises(ValueError, msg=sha):
                us.order_args(sha)


class Pack(unittest.TestCase):
    def test_pack_takes_what_the_part_wrote(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cache = root / "ccache"
            for rel in ("a/b/oldR", "a/c/oldM", "a/c/grownM"):
                (cache / rel).parent.mkdir(parents=True, exist_ok=True)
                (cache / rel).write_text("old")
            before = us.snapshot(cache)
            # a hit refreshes its result's mtime (ccache's LRU): not this part's object
            os.utime(cache / "a/b/oldR")
            # a miss under a known manifest adds its entry to it
            (cache / "a/c/grownM").write_text("old+entry")
            for rel in ("a/b/newR", "a/b/newM", "c/d/new2R", "a/stats", "a/b/x.lock", "ccache.conf", "tmp/t.tmp"):
                (cache / rel).parent.mkdir(parents=True, exist_ok=True)
                (cache / rel).write_text("new")
            out = root / "part.tar"
            got = us.pack(cache, before, out)
            self.assertEqual(got, {"files": 4, "results": 2})
            with tarfile.open(out) as t:
                self.assertEqual(sorted(t.getnames()), ["a/b/newM", "a/b/newR", "a/c/grownM", "c/d/new2R"])


class Wait(unittest.TestCase):
    """us.wait_for over a scripted API: each poll reads the next state."""

    def run_wait(self, states, budget=600.0, poll=20.0, results=500, objects=1000):
        clock = [1000.0]
        calls = {"n": 0}

        def api(path):
            i = min(calls["n"] // 2, len(states) - 1)
            calls["n"] += 1
            artifact, job = states[i]
            if "/artifacts" in path:
                return {"total_count": 1 if artifact else 0, "artifacts": [{"name": "unit-editor-ccache-2"}] if artifact else []}
            return {"jobs": [{"name": "unit (core)", "status": "completed"}]
                    + ([{"name": "unit (editor-2)", "status": job}] if job else [])}

        def sleep(s):
            clock[0] += s

        found, why = us.wait_for(api, "o/r", "77", "unit-editor-ccache-2", "unit (editor-2)", budget, poll,
                                 results, objects, now=lambda: clock[0], sleep=sleep)
        return found, why, clock[0] - 1000.0

    def test_found_at_once(self):
        found, why, waited = self.run_wait([(True, "in_progress")])
        self.assertEqual((found, waited), (True, 0.0))

    def test_waits_while_the_other_part_compiles(self):
        found, why, waited = self.run_wait([(False, "in_progress")] * 3 + [(True, "in_progress")])
        self.assertTrue(found)
        self.assertEqual(waited, 60.0)

    def test_does_not_wait_for_a_part_that_has_not_started(self):
        for job in ("queued", "waiting", None):
            found, why, waited = self.run_wait([(False, job)])
            self.assertEqual((found, waited), (False, 0.0), job)
            self.assertIn("not started", why)

    def test_stops_when_the_other_part_ended_without_its_objects(self):
        found, why, waited = self.run_wait([(False, "in_progress"), (False, "completed")])
        self.assertFalse(found)
        self.assertIn("ended", why)

    def test_waits_no_longer_than_the_part_took(self):
        found, why, waited = self.run_wait([(False, "in_progress")], budget=100.0)
        self.assertFalse(found)
        self.assertLessEqual(waited, 100.0)
        self.assertIn("compile the rest", why)

    def test_a_warm_part_does_not_wait(self):
        # this part compiled under a tenth of its objects: the other part's hit the restored cache too
        found, why, waited = self.run_wait([(False, "in_progress")], results=50, objects=1000)
        self.assertEqual((found, waited), (False, 0.0))
        self.assertIn("warm", why)

    def test_an_api_error_does_not_wait(self):
        def api(path):
            raise us.ApiError("HTTP 403")
        found, why = us.wait_for(api, "o/r", "77", "a", "j", 600.0, 20.0, 500, 1000, now=lambda: 0.0, sleep=lambda s: None)
        self.assertFalse(found)
        self.assertIn("403", why)


def fake(path: Path, body: str) -> Path:
    path.write_text("#!/usr/bin/env bash\n" + body)
    path.chmod(path.stat().st_mode | stat.S_IXUSR)
    return path


class Cli(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="unit-split-")
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def run_cli(self, *args):
        return subprocess.run([sys.executable, "-I", str(HERE / "unit_split.py"), *args], capture_output=True, text=True)

    def test_objects(self):
        commands = self.dir / "commands.txt"
        commands.write_text(COMMANDS)
        build = self.dir / "build"
        build.mkdir()
        (build / "build.ninja").write_text("build libs/a.a: C_STATIC_LIBRARY_LINKER__a x.o\nbuild g.h: CUSTOM_COMMAND x || libs/a.a\n")
        ninja = fake(self.dir / "ninja", f'[[ "$*" == "-C {build} -t commands jasperengine-editor-tests" ]] || exit 9\ncat "{commands}"\n')
        r = self.run_cli("objects", "--ninja", str(ninja), "--build-dir", str(build), "--target", "jasperengine-editor-tests",
                         "--part", "2/2")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.split(), ["CMakeFiles/e.dir/editor/B.cpp.o", "libs/a/CMakeFiles/a.dir/a.c.o"])
        self.assertEqual((build / "unit-part.ninja").read_text(), "build libs/a.a: C_STATIC_LIBRARY_LINKER__a x.o\nbuild g.h: CUSTOM_COMMAND x\n")

    def test_objects_of_a_tree_without_compile_steps_fail(self):
        ninja = fake(self.dir / "ninja", "echo ': && /usr/bin/c++ -o x'\n")
        r = self.run_cli("objects", "--ninja", str(ninja), "--build-dir", "b", "--target", "t", "--part", "1/2")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no compile step", r.stderr)

    def test_args(self):
        listing = self.dir / "listing.txt"
        listing.write_text(LISTING)
        binary = fake(self.dir / "tests", f'[[ "$1" == --gtest_list_tests ]] || exit 9\n'
                                          f'[[ "$2" == --gtest_filter=*-*Gpu* ]] || exit 8\ncat "{listing}"\n')
        outs = []
        for k in (1, 2):
            r = self.run_cli("args", "--binary", str(binary), "--shard", f"{k}/2", "--", "--gtest_repeat=1",
                             "--gtest_filter=*-*Gpu*")
            self.assertEqual(r.returncode, 0, r.stderr)
            args = r.stdout.split()
            self.assertEqual(args[0], "--gtest_repeat=1")
            self.assertTrue(args[1].startswith("--gtest_filter=*-*Gpu*:"), args)
            outs.append(args[1].split("=", 1)[1])
        everything = names(us.parse_listing(LISTING))
        wanted = [t for t in everything if matches(t, "*-*Gpu*") and runnable(t)]
        ran = [[t for t in everything if matches(t, f) and runnable(t)] for f in outs]
        self.assertEqual(sorted(sum(ran, [])), sorted(wanted))
        self.assertTrue(all(ran))

    def test_args_with_timings(self):
        listing = self.dir / "listing.txt"
        listing.write_text(LISTING)
        binary = fake(self.dir / "jasperengine-core-tests", f'cat "{listing}"\n')
        timings = self.dir / "timings.json"
        timings.write_text(json.dumps({"core": {"TitleGenGpuSlow": 100.0, "RenderGpu": 1.0, "Vector3": 1.0}}))
        outs = []
        for k in (1, 2):
            r = self.run_cli("args", "--binary", str(binary), "--shard", f"{k}/2", "--timings", str(timings))
            self.assertEqual(r.returncode, 0, r.stderr)
            outs.append(r.stdout.split()[0].split("=", 1)[1])
        # the slow suite alone in one shard, every other suite in the other
        everything = names(us.parse_listing(LISTING))
        ran = [[t for t in everything if matches(t, f) and runnable(t)] for f in outs]
        self.assertEqual(sorted(sum(ran, [])), sorted(t for t in everything if runnable(t)))
        self.assertIn(["TitleGenGpuSlow.Deterministic"], ran)

    def test_timings_from_results(self):
        runs = []
        for k, (a, b) in enumerate(((1.0, 3.0), (3.0, 5.0))):
            xml = self.dir / f"run{k}.xml"
            xml.write_text('<?xml version="1.0"?><testsuites><testsuite name="S">'
                           f'<testcase name="A" status="run" result="completed" time="{a}" classname="S"/>'
                           f'<testcase name="B" status="run" result="completed" time="{b}" classname="S"/>'
                           '<testcase name="C" status="run" result="skipped" time="9" classname="S"/>'
                           '<testcase name="DISABLED_D" status="notrun" result="suppressed" time="9" classname="S"/>'
                           '</testsuite><testsuite name="P/T">'
                           '<testcase name="X/0" status="run" result="completed" time="0.04" classname="P/T"/>'
                           '</testsuite></testsuites>' if k == 0 else
                           '<?xml version="1.0"?><testsuites><testsuite name="S">'
                           f'<testcase name="A" status="run" result="completed" time="{a}" classname="S"/>'
                           f'<testcase name="B" status="run" result="completed" time="{b}" classname="S"/></testsuite></testsuites>')
            runs.append(str(xml))
        out = self.dir / "timings.json"
        out.write_text('{"htmlui": {"Kept": 2.0}}')
        r = self.run_cli("timings", "--out", str(out), "--key", "core", *runs)
        self.assertEqual(r.returncode, 0, r.stderr)
        # the mean over the runs a suite ran in; the other binaries' entries kept
        self.assertEqual(json.loads(out.read_text()), {"core": {"P/T": 0.0, "S": 6.0}, "htmlui": {"Kept": 2.0}})

    def test_args_of_a_binary_that_lists_nothing_fail(self):
        binary = fake(self.dir / "tests", "echo 'Running main()'\n")
        r = self.run_cli("args", "--binary", str(binary), "--shard", "1/2", "--", "--gtest_filter=Nope.*")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no test", r.stderr)

    def test_order(self):
        r = self.run_cli("order", "--sha", "7da3d317f9f32182f71022760f71249e9039bbd4")
        self.assertEqual((r.returncode, r.stdout), (0, "--gtest_shuffle --gtest_random_seed=9487\n"), r.stderr)
        r = self.run_cli("order", "--sha", "HEAD")
        self.assertEqual(r.returncode, 2)
        self.assertIn("not a commit SHA", r.stderr)

    def test_snapshot_then_pack_writes_outputs(self):
        cache = self.dir / "ccache"
        (cache / "a").mkdir(parents=True)
        (cache / "a" / "oldR").write_text("x")
        before = self.dir / "before.json"
        r = self.run_cli("snapshot", "--ccache", str(cache), "--out", str(before))
        self.assertEqual(r.returncode, 0, r.stderr)
        (cache / "a" / "xR").write_text("x")
        objects = self.dir / "objects.txt"
        objects.write_text("a.o\nb.o\n")
        out_file = self.dir / "out.txt"
        r = self.run_cli("pack", "--ccache", str(cache), "--before", str(before), "--out", str(self.dir / "p.tar"),
                         "--objects", str(objects), "--github-output", str(out_file))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(out_file.read_text().split(), ["files=1", "results=1", "objects=2"])
        # an empty cache (nothing restored) snapshots as nothing
        r = self.run_cli("snapshot", "--ccache", str(self.dir / "none"), "--out", str(before))
        self.assertEqual((r.returncode, json.loads(before.read_text())), (0, {}))


class RunParallel(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="unit-split-run-")
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def make_fake_gtest(self, tests_by_suite: dict[str, list[str]], *, fail_tests: set[str] = frozenset(),
                        hang: str | None = None, hang_after: Path | None = None,
                        record_log: Path | None = None, hang_child: Path | None = None) -> Path:
        """Creates an executable python script pretending to be a googletest binary. At the test hang it
        prints the test's start and never ends, once the file hang_after exists when given; with
        hang_child it first starts a child that outlives nothing on its own and writes its pid there."""
        script = self.dir / "jasperengine-core-tests"
        body = f"""#!{sys.executable}
import fnmatch, json, os, sys, time
from pathlib import Path

TESTS = {tests_by_suite!r}
FAILS = {sorted(fail_tests)!r}
HANG = {hang!r}
HANG_AFTER = {str(hang_after) if hang_after else None!r}
RECORD = {str(record_log) if record_log else None!r}
HANG_CHILD = {str(hang_child) if hang_child else None!r}

def match(name, flt):
    pos, _, neg = (flt or "*").partition("-")
    def any_of(ps):
        return any(fnmatch.fnmatchcase(name, p) for p in ps.split(":") if p)
    return any_of(pos or "*") and not any_of(neg)

flt = "*"
xml_out = None
list_only = False
for a in sys.argv[1:]:
    if a == "--gtest_list_tests":
        list_only = True
    elif a.startswith("--gtest_filter="):
        flt = a.split("=", 1)[1]
    elif a.startswith("--gtest_output=xml:"):
        xml_out = Path(a.split("xml:", 1)[1])

if list_only:
    for s, ts in TESTS.items():
        picked = [t for t in ts if match(f"{{s}}.{{t}}", flt)]
        if picked:
            print(f"{{s}}.")
            for t in picked:
                print(f"  {{t}}")
    sys.exit(0)

completed = len(Path(RECORD).read_text().splitlines()) if RECORD and Path(RECORD).exists() else 0
ran = []
failed = False
for s, ts in TESTS.items():
    for t in ts:
        full = f"{{s}}.{{t}}"
        if not match(full, flt):
            continue
        if s.startswith("DISABLED_") or t.startswith("DISABLED_"):
            continue
        if HANG == full:
            while HANG_AFTER and not Path(HANG_AFTER).exists():
                time.sleep(0.02)
            print(f"[ RUN      ] {{full}}", flush=True)
            if HANG_CHILD:
                import subprocess
                child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"])
                Path(HANG_CHILD).write_text(str(child.pid))
            while True:
                time.sleep(60)
        ran.append((s, t))
        print(f"[ RUN      ] {{full}}", flush=True)
        if full in FAILS:
            failed = True
            print(f"[  FAILED  ] {{full}}", flush=True)
        else:
            print(f"[       OK ] {{full}}", flush=True)

if RECORD:
    with open(RECORD, "a", encoding="utf-8") as f:
        f.write(json.dumps({{"completed": completed, "lp": os.environ.get("LP_NUM_THREADS"), "tests": [f"{{s}}.{{t}}" for s, t in ran]}}) + "\\n")

if xml_out:
    xml_out.parent.mkdir(parents=True, exist_ok=True)
    suites_xml = []
    by_s = {{}}
    for s, t in ran:
        by_s.setdefault(s, []).append(t)
    for s, ts in by_s.items():
        cases = []
        for t in ts:
            full = f"{{s}}.{{t}}"
            if full in FAILS:
                cases.append(f'<testcase name="{{t}}" status="run" result="completed" time="0.01" classname="{{s}}"><failure message="boom"/></testcase>')
            else:
                cases.append(f'<testcase name="{{t}}" status="run" result="completed" time="0.01" classname="{{s}}"/>')
        suites_xml.append(f'<testsuite name="{{s}}" tests="{{len(ts)}}">' + "".join(cases) + "</testsuite>")
    xml_out.write_text('<?xml version="1.0"?><testsuites>' + "".join(suites_xml) + "</testsuites>", encoding="utf-8")

sys.exit(1 if failed else 0)
"""
        script.write_text(body, encoding="utf-8")
        script.chmod(script.stat().st_mode | stat.S_IXUSR)
        return script

    def run_cli(self, *args, path: str | None = None):
        env = dict(os.environ)
        env.pop("LP_NUM_THREADS", None)
        if path is not None:
            env["PATH"] = path
        # (a bound in case a hung test process is never stopped)
        return subprocess.run([sys.executable, "-I", str(HERE / "unit_split.py"), *args], capture_output=True, text=True,
                              env=env, timeout=120)

    def test_parallel_shards_partition_and_gate_together(self):
        rec = self.dir / "rec.jsonl"
        binary = self.make_fake_gtest(
            {"Alpha": ["One", "Two"], "Beta": ["One", "Two"], "Gamma": ["One"], "Delta": ["One"]},
            record_log=rec,
        )
        prefix = str(self.dir / "res" / "core")
        r = self.run_cli("run", "--binary", str(binary), "--result-prefix", prefix,
                         "--parallel", "3", "--lp-threads", "2", "--min-tests", "6")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        records = [json.loads(line) for line in rec.read_text().splitlines()]
        self.assertEqual(len(records), 3)
        all_ran = sorted(sum((x["tests"] for x in records), []))
        self.assertEqual(all_ran, ["Alpha.One", "Alpha.Two", "Beta.One", "Beta.Two", "Delta.One", "Gamma.One"])
        self.assertTrue(all(x["lp"] == "2" for x in records), records)
        self.assertIn("6 ran, 0 failed, 0 skipped", r.stdout)

    def test_single_test_filter_shrinks_to_one_xml(self):
        rec = self.dir / "rec.jsonl"
        binary = self.make_fake_gtest({"Alpha": ["One", "Two"], "Beta": ["One"]}, record_log=rec)
        prefix = str(self.dir / "res" / "core")
        r = self.run_cli("run", "--binary", str(binary), "--result-prefix", prefix,
                         "--parallel", "4", "--min-tests", "1", "--", "--gtest_filter=Alpha.One")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        records = [json.loads(line) for line in rec.read_text().splitlines()]
        self.assertEqual(len(records), 1)
        self.assertEqual(records[0]["tests"], ["Alpha.One"])
        self.assertTrue(Path(f"{prefix}.xml").is_file())
        self.assertFalse(Path(f"{prefix}-1.xml").exists())

    def test_isolate_perf_runs_sequentially_without_lp_cap(self):
        rec = self.dir / "rec.jsonl"
        binary = self.make_fake_gtest(
            {
                "Render": ["Draw", "Clear"],
                "Layout": ["Flex", "Grid"],
                "EffectPerfTest": ["Steady", "CostTable"],
                "CompatFocusTest": ["Tab", "PerFrameCost"],
            },
            record_log=rec,
        )
        prefix = str(self.dir / "res" / "htmlui")
        r = self.run_cli(
            "run", "--binary", str(binary), "--result-prefix", prefix,
            "--parallel", "2", "--lp-threads", "2",
            "--isolate-perf", "*Perf*.*:CompatFocusTest.PerFrameCost",
            "--min-tests", "8",
        )
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        records = [json.loads(line) for line in rec.read_text().splitlines()]
        self.assertEqual(len(records), 3)
        # Parallel shards ran first with LP_NUM_THREADS=2, perf phase ran last without LP_NUM_THREADS
        par_tests = sorted(records[0]["tests"] + records[1]["tests"])
        perf_tests = sorted(records[2]["tests"])
        self.assertEqual(par_tests, ["CompatFocusTest.Tab", "Layout.Flex", "Layout.Grid", "Render.Clear", "Render.Draw"])
        self.assertEqual(perf_tests, ["CompatFocusTest.PerFrameCost", "EffectPerfTest.CostTable", "EffectPerfTest.Steady"])
        self.assertEqual(records[0]["lp"], "2")
        self.assertEqual(records[1]["lp"], "2")
        self.assertIsNone(records[2]["lp"])
        self.assertEqual(records[2]["completed"], 2)
        self.assertTrue(Path(f"{prefix}-perf.xml").is_file())
        self.assertIn("8 ran, 0 failed, 0 skipped", r.stdout)

    def test_isolate_perf_with_narrow_filter_only_runs_matching_perf(self):
        rec = self.dir / "rec.jsonl"
        binary = self.make_fake_gtest(
            {"Render": ["Draw"], "EffectPerfTest": ["Steady", "CostTable"]},
            record_log=rec,
        )
        prefix = str(self.dir / "res" / "htmlui")
        r = self.run_cli(
            "run", "--binary", str(binary), "--result-prefix", prefix,
            "--parallel", "4", "--isolate-perf", "*Perf*.*",
            "--min-tests", "1", "--", "--gtest_filter=EffectPerfTest.CostTable",
        )
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        records = [json.loads(line) for line in rec.read_text().splitlines()]
        self.assertEqual(len(records), 1)
        self.assertEqual(records[0]["tests"], ["EffectPerfTest.CostTable"])

    def test_failing_shard_fails_the_run(self):
        binary = self.make_fake_gtest({"Alpha": ["One"], "Beta": ["Bad"]}, fail_tests={"Beta.Bad"})
        prefix = str(self.dir / "res" / "core")
        r = self.run_cli("run", "--binary", str(binary), "--result-prefix", prefix, "--parallel", "2")
        self.assertEqual(r.returncode, 1)
        self.assertIn("FAILED:   Beta.Bad", r.stdout)

    def test_a_hung_shard_is_stopped_named_and_waits_for_no_other_shard(self):
        rec = self.dir / "rec.jsonl"
        # Slow (two tests) is shard 1/2 and hangs in its second test once shard 2/2 (Fast) has ended
        binary = self.make_fake_gtest({"Slow": ["One", "Hang"], "Fast": ["One"]}, hang="Slow.Hang",
                                      hang_after=rec, record_log=rec)
        prefix = str(self.dir / "res" / "core")
        r = self.run_cli("run", "--binary", str(binary), "--result-prefix", prefix, "--parallel", "2",
                         "--timeout", "5")
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("unit_split: shard 1/2 stopped after 5 s in Slow.Hang", r.stderr)
        # each shard's output as soon as it ends: the one that ended first, before the hung one's
        fast = r.stdout.index("=== unit_split shard 2/2")
        hung = r.stdout.index("=== unit_split shard 1/2")
        self.assertLess(fast, hung, r.stdout)
        self.assertIn("[ RUN      ] Slow.Hang", r.stdout[hung:])
        self.assertEqual([json.loads(line)["tests"] for line in rec.read_text().splitlines()], [["Fast.One"]])

    @unittest.skipIf(os.name == "nt", "a process group is POSIX's")
    def test_the_timeout_stops_the_whole_process_group(self):
        # a player or an editor the hung test started must not keep the step, or the runner, busy
        pid_file = self.dir / "child.pid"
        binary = self.make_fake_gtest({"Slow": ["Hang"]}, hang="Slow.Hang", hang_child=pid_file)
        r = self.run_cli("run", "--binary", str(binary), "--result-prefix", str(self.dir / "res" / "core"),
                         "--timeout", "2")
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        child = int(pid_file.read_text())
        # (no longer ours to reap: init does, so it is gone, not a zombie, soon after the kill)
        deadline = time.monotonic() + 10
        gone = False
        while not gone and time.monotonic() < deadline:
            try:
                os.kill(child, 0)
                time.sleep(0.1)
            except ProcessLookupError:
                gone = True
        self.assertTrue(gone, f"the hung test's child {child} outlived the timeout")

    @unittest.skipUnless(sys.platform.startswith("linux"), "gdb's thread stacks are taken on Linux only")
    def test_a_hung_perf_phase_is_stopped_with_its_test_processs_thread_stacks(self):
        # a gdb that prints whose stacks it was asked for
        bin_dir = self.dir / "bin"
        bin_dir.mkdir()
        gdb = bin_dir / "gdb"
        gdb.write_text(f"""#!{sys.executable}
import sys
pid = sys.argv[sys.argv.index("-p") + 1]
argv = open(f"/proc/{{pid}}/cmdline", "rb").read().split(b"\\0")
print("Thread 1 of", " ".join(a.decode() for a in argv[:2]), "with", " ".join(sys.argv[1:]))
""", encoding="utf-8")
        gdb.chmod(0o755)
        binary = self.make_fake_gtest({"Render": ["Draw"], "EffectPerfTest": ["Steady", "Hang"]},
                                      hang="EffectPerfTest.Hang")
        prefix = str(self.dir / "res" / "htmlui")
        r = self.run_cli("run", "--binary", str(binary), "--result-prefix", prefix, "--parallel", "2",
                         "--isolate-perf", "*Perf*.*", "--timeout", "2",
                         path=f"{bin_dir}{os.pathsep}{os.environ.get('PATH', '')}")
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("unit_split: perf stopped after 2 s in EffectPerfTest.Hang", r.stderr)
        perf = r.stdout[r.stdout.index("=== unit_split perf"):]
        self.assertIn(f"Thread 1 of {sys.executable} {binary} with -batch -nx -p ", perf)
        self.assertIn("-ex thread apply all bt", perf)


    @unittest.skipUnless(sys.platform.startswith("linux"), "the threads' waits are read on Linux only")
    def test_without_gdb_a_hung_process_lists_its_threads_waits(self):
        empty = self.dir / "no-gdb"
        empty.mkdir()
        binary = self.make_fake_gtest({"Slow": ["Hang"]}, hang="Slow.Hang")
        r = self.run_cli("run", "--binary", str(binary), "--result-prefix", str(self.dir / "res" / "core"),
                         "--timeout", "2", path=str(empty))
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("unit_split: shard 1/1 stopped after 2 s in Slow.Hang", r.stderr)
        threads = r.stdout[r.stdout.index("(no gdb: thread, name, state, kernel wait channel):"):]
        # the fake binary's one thread, asleep (S) in the kernel
        self.assertRegex(threads, r"\n  \d+ \S+ S \S+\n")


if __name__ == "__main__":
    unittest.main(verbosity=2)
