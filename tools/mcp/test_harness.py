"""The harness's report of a lost editor connection (#706), against tools/mcp/fake_server.py.

    python3 -I tools/mcp/test_harness.py      (re-runs itself with the harness's packages)

A lost connection used to fail as a bare "JSON-RPC error -32000: Connection closed". Each case
makes the fake editor go away during a call (go_away) and checks that the error names how:
an exit code, a signal (with the crash line when one was printed), an editor that still runs
with its protocol stream closed, a call the editor did not answer in time, and an editor the
harness itself was stopping; with the tails of its stderr and editor.log.
"""

from __future__ import annotations

import asyncio
import io
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
from contextlib import redirect_stdout
from pathlib import Path

HERE = Path(__file__).resolve().parent

try:
    import mcp  # noqa: F401
except ImportError:
    # tools/check-changed runs the owner tests with the system Python: take the harness's packages
    uv = os.environ.get("UV") or "uv"
    sys.exit(subprocess.call([uv, "run", "--quiet", "--no-project", "--with-requirements", str(HERE / "requirements.txt"),
                              "python", str(Path(__file__).resolve()), *sys.argv[1:]]))

sys.path.insert(0, str(HERE))

import harness  # noqa: E402
from harness import Editor, ProtocolError  # noqa: E402


async def lost(how: str, timeout: float | None = None) -> str:
    async with Editor(fake=True, create=True, name="Lost") as ed:
        await ed.call("editor_status")
        owner = ed.scratch.root / "original-home"
        (ed.scratch.root / "editor.log").write_text(f"scratch: {ed.scratch.home}/probe\nowner: {owner}/probe\n")
        try:
            with unittest.mock.patch.dict(os.environ, {"HOME": str(owner)}):
                await ed.call("go_away", how=how, timeout=timeout)
        except ProtocolError as error:
            return str(error)
        raise AssertionError(f"go_away {how} answered")


class LostConnection(unittest.TestCase):
    def check(self, how: str, *needles: str, timeout: float | None = None) -> str:
        text = asyncio.run(lost(how, timeout))
        for needle in needles:
            self.assertIn(needle, text, f"{how}: {needle!r} missing from:\n{text}")
        self.assertIn("go_away", text, "names the call in flight")
        self.assertIn("--- editor stderr tail", text)
        self.assertIn(f"going away: {how}", text, "quotes the stderr tail")
        self.assertIn(f"fake editor log: going away ({how})", text, "quotes the editor.log tail")
        self.assertNotIn(os.path.expanduser("~") + "/", text.replace("~/", ""), "no home path")
        self.assertIn("scratch: <scratch home>/probe", text)
        self.assertIn("owner: ~/probe", text)
        return text

    def test_exit_code(self):
        self.check("exit", "Connection closed", "it exited with code 3")

    def test_killed_by_a_signal(self):
        self.check("signal", "it was killed by SIGKILL", "out-of-memory killer")

    def test_crash_line(self):
        self.check("crash", "it was killed by SIGSEGV", "JASPERENGINE CRASH: SIGSEGV (fake) report=")

    def test_stdout_closed_while_running(self):
        self.check("close_stdout", "it is still running (pid", "without the editor exiting")

    def test_no_answer_in_time(self):
        self.check("hang", "did not answer tools/call go_away within 2 s", "it is still running", timeout=2)

    def test_stopped_by_the_harness(self):
        async def run() -> str:
            async with Editor(fake=True, create=True, name="Stopped", env={"FAKE_HANG_STARTED": "started"}) as ed:
                receipt = ed.scratch.root / "started"
                os.mkfifo(receipt)
                fd = os.open(receipt, os.O_RDWR | os.O_NONBLOCK)
                received = asyncio.Event()
                loop = asyncio.get_running_loop()
                loop.add_reader(fd, received.set)
                try:
                    call = asyncio.create_task(ed.call("go_away", how="hang"))
                    call.add_done_callback(lambda _: received.set())
                    await received.wait()
                    if call.done():
                        await call
                        self.fail("the hung call answered")
                    self.assertEqual(os.read(fd, 5), b"ready")
                finally:
                    loop.remove_reader(fd)
                    os.close(fd)
                await ed.close()
                try:
                    await call
                except ProtocolError as error:
                    return str(error)
                raise AssertionError("the hung call answered")
        text = asyncio.run(run())
        self.assertIn("by the harness", text, text)


class CrashReports(unittest.TestCase):
    """An editor's report folders outlive its scratch dir (JASPER_MCP_CRASH_DIR: CI's shard results)."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="jasper-crash-reports-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.reports, self.dest = self.tmp / "reports", self.tmp / "saved"

    def folder(self, name: str, files: dict[str, str]) -> None:
        folder = self.reports / name
        folder.mkdir(parents=True)
        for file, text in files.items():
            (folder / file).write_text(text)

    def saved(self) -> list[str]:
        return sorted(p.name for p in self.dest.iterdir()) if self.dest.exists() else []

    def test_a_crashed_editor_leaves_its_report(self):
        os.environ["JASPER_MCP_CRASH_DIR"] = str(self.dest)
        self.addCleanup(os.environ.pop, "JASPER_MCP_CRASH_DIR", None)
        lost_text = asyncio.run(lost("crash"))
        names = self.saved()
        self.assertEqual(len(names), 1, f"{names}\n{lost_text}")
        self.assertTrue(names[0].startswith("editor-fake-"), names)
        self.assertIn("reason: SIGSEGV (fake)", (self.dest / names[0] / "crash.txt").read_text())

    def test_which_folders(self):
        self.folder("1-real", {"crash.txt": "reason: SIGSEGV\n", "log-tail.txt": "tail\n", "crash.dmp": "dump"})
        self.folder("2-debug-crash", {"crash.txt": "reason: SIGSEGV\ndeliberate: true\n"})
        self.folder("3-hang", {"hang-000.txt": "hang: 0\n"})
        self.assertEqual([p.name for p in harness.save_crash_reports(self.reports, self.dest, "t.py::test_x", False)],
                         ["t.py_test_x-1-real"], "a passing editor: only a crash that was not a debug_crash")
        self.assertEqual(sorted(p.name for p in (self.dest / "t.py_test_x-1-real").iterdir()), ["crash.txt", "log-tail.txt"],
                         "no dump")
        harness.save_crash_reports(self.reports, self.dest, "t.py::test_x", True)
        self.assertEqual(self.saved(), ["t.py_test_x-1-real", "t.py_test_x-2-debug-crash", "t.py_test_x-3-hang"],
                         "a failed editor: every folder")

    def test_bounded(self):
        self.folder("big", {"crash.txt": "x" * (harness.CRASH_REPORT_FILE_BYTES + 100)})
        for i in range(harness.CRASH_REPORT_FOLDERS + 2):
            self.folder(f"f{i:02d}", {"crash.txt": "reason: SIGSEGV\n"})
        harness.save_crash_reports(self.reports, self.dest, "", False)
        self.assertEqual(len(self.saved()), harness.CRASH_REPORT_FOLDERS)
        big = (self.dest / "editor-big" / "crash.txt").read_bytes()
        self.assertLess(len(big), harness.CRASH_REPORT_FILE_BYTES + 100)
        self.assertTrue(big.endswith(b"[harness: cut at %d bytes]\n" % harness.CRASH_REPORT_FILE_BYTES))

    def test_nothing_to_save(self):
        self.assertEqual(harness.save_crash_reports(self.reports, self.dest, "x", True), [])
        self.assertFalse(self.dest.exists())

    def test_a_display_lost_while_closing_is_marked_and_no_crash(self):
        display = "reason: the X display connection was lost (:0)\nproduct: JasperEngine Editor\nversion: x\n"
        self.folder("1-lost-at-close", {"crash.txt": display, "hang-001.txt": "hang: 1\n"})
        self.folder("2-lost-before-close", {"crash.txt": display})
        self.folder("3-segv", {"crash.txt": "reason: SIGSEGV\nsignal: 11\n"})
        self.folder("4-lost-at-close-v837", {"crash.txt": "reason: the X display connection was lost (:0)\n"
                                             "time_utc: 2026-12-07T08:02:01.123Z\nframe: 812\n"
                                             "stack: none (no signal: the editor ends itself when the X display is lost, by design)\n"})
        closing = 1700000000
        for crash in self.reports.glob("*/crash.txt"):
            os.utime(crash, (closing, closing))
        os.utime(self.reports / "2-lost-before-close" / "crash.txt", (closing - 60, closing - 60))
        harness.save_crash_reports(self.reports, self.dest, "t", False, closing)
        marked = [p.parent.name for p in self.dest.glob("*/harness.txt")]
        self.assertEqual(sorted(marked), ["t-1-lost-at-close", "t-4-lost-at-close-v837"])
        self.assertIn(harness.DISPLAY_LOST_AT_SHUTDOWN, (self.dest / "t-1-lost-at-close" / "harness.txt").read_text())
        self.assertEqual(self.saved(), ["t-1-lost-at-close", "t-2-lost-before-close", "t-3-segv", "t-4-lost-at-close-v837"],
                         "all kept")
        # an editor the harness was not closing: a lost display is a crash like any
        other = self.tmp / "other"
        harness.save_crash_reports(self.reports, other, "t", False, None)
        self.assertEqual(list(other.glob("*/harness.txt")), [])


class Shutdown(unittest.TestCase):
    """An editor busy as its client closes is stopped before its display (its process group) goes."""

    def test_the_display_outlives_a_slow_editor(self):
        async def run() -> Editor:
            async with Editor(fake=True, create=True, name="Slow", keep=True, env={"FAKE_SLOW_EXIT": "1"}) as ed:
                await ed.call("editor_status")
            return ed
        ed = asyncio.run(run())
        root = ed.scratch.root
        self.addCleanup(shutil.rmtree, root, True)
        log = (root / "editor.log").read_text() if (root / "editor.log").exists() else ""
        self.assertIn("display alive at exit: True", log, (root / "editor.stderr.log").read_text()[-2000:])
        self.assertIn("SIGTERM: stopping after the draw", (root / "editor.stderr.log").read_text(),
                      "the grace ran out: the editor alone got SIGTERM")
        self.assertEqual(ed._process.returncode, 0, "the editor exited without a SIGKILL")


class ExitCrash(unittest.TestCase):
    """An editor that dies by a crash signal as it exits, after its tests passed, fails (FAKE_EXIT_CRASH): the
    file's editor gets the result `<file>::(editor exit)` (run_tests.py), a test's own editor fails its test.
    Not a debug_crash's report, nor a display lost while the harness was closing the editor (#838)."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="jasper-exit-crash-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def closed(self, how: str) -> Editor:
        async def run() -> Editor:
            ed = Editor(fake=True, create=True, name="Exit", env={"FAKE_EXIT_CRASH": how} if how else None)
            await ed.__aenter__()
            await ed.call("editor_status")
            await ed.close()
            return ed
        ed = asyncio.run(run())
        self.addCleanup(shutil.rmtree, ed.scratch.root, True)
        return ed

    def test_a_crash_at_exit_fails_the_editor(self):
        ed = self.closed("segv")
        self.assertTrue(ed.failed, "its scratch and logs are kept")
        self.assertIn("the editor was killed by SIGSEGV as it exited, after its tests had run", ed.exit_crash)
        self.assertIn("reason: SIGSEGV (fake, at exit)", ed.exit_crash, "the head of its crash report")
        self.assertNotIn("fake maps", ed.exit_crash, "not its modules")

    def test_no_crash_at_exit(self):
        for how in ("", "deliberate", "display"):
            ed = self.closed(how)
            self.assertEqual((how, ed.exit_crash, ed.failed), (how, "", False))

    def test_a_tests_own_editor_fails_the_test(self):
        async def run() -> None:
            async with Editor(fake=True, create=True, name="Own", env={"FAKE_EXIT_CRASH": "segv"}) as ed:
                self.addCleanup(shutil.rmtree, ed.scratch.root, True)
                await ed.call("editor_status")
        with self.assertRaises(harness.TestFailure) as raised:
            asyncio.run(run())
        self.assertIn("killed by SIGSEGV as it exited", str(raised.exception))

    def test_the_runner_reports_it_as_the_files_editor_exit(self):
        test = self.tmp / "test_exit.py"
        test.write_text('EDITOR = {"create": True}\n\nasync def test_ping(ed):\n    await ed.ping()\n')
        out = self.tmp / "mcp.json"
        env = dict(os.environ, FAKE_EXIT_CRASH="segv", JASPER_MCP_CRASH_DIR=str(self.tmp / "crashes"),
                   JASPER_MCP_LOG_DIR=str(self.tmp / "logs"))
        r = subprocess.run([sys.executable, str(HERE / "run_tests.py"), "--fake", "--json", str(out), str(test)],
                           capture_output=True, text=True, env=env, timeout=120)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("1 passed, 1 failed, 0 skipped", r.stdout, r.stdout[-2000:])
        self.assertIn("FAIL test_exit.py::(editor exit)", r.stdout)
        rows = {row["name"]: row for row in json.loads(out.read_text())["results"]}
        self.assertEqual(rows["test_exit.py::test_ping"]["status"], "pass")
        self.assertEqual((rows["test_exit.py::(editor exit)"]["status"], rows["test_exit.py::(editor exit)"]["kind"]),
                         ("fail", "exit_crash"))
        self.assertIn("reason: SIGSEGV (fake, at exit)", rows["test_exit.py::(editor exit)"]["detail"])
        # saved under the result's name, where tools/ci/report.py looks for them
        self.assertEqual([p.name.split("-fake-exit-")[0] for p in (self.tmp / "crashes").iterdir()], ["test_exit.py_editor_exit"])
        self.assertEqual((self.tmp / "logs" / "test_exit.py_editor_exit" / "test.txt").read_text(), "test_exit.py::(editor exit)\n")


class FailedLogs(unittest.TestCase):
    """A failed test's editor logs outlive its scratch dir (JASPER_MCP_LOG_DIR); a passing one's do not."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="jasper-failed-logs-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.dest = self.tmp / "saved"
        os.environ["JASPER_MCP_LOG_DIR"] = str(self.dest)
        self.addCleanup(os.environ.pop, "JASPER_MCP_LOG_DIR", None)
        harness.current_test = "test_x.py::test_y"
        self.addCleanup(setattr, harness, "current_test", "")

    def saved(self) -> list[str]:
        return sorted(p.name for p in self.dest.iterdir()) if self.dest.exists() else []

    def test_the_tails_named_by_the_test(self):
        root = self.tmp / "scratch"
        root.mkdir()
        (root / "editor.log").write_bytes(b"old\n" + b"x" * harness.LOG_TAIL_BYTES + b"\nthe end\n")
        (root / "editor.stderr.log").write_text("stderr\n")
        out = harness.save_failed_logs(root, self.dest, "test_x.py::test_y")
        self.assertEqual(out, self.dest / "test_x.py_test_y")
        self.assertEqual(sorted(p.name for p in out.iterdir()), ["editor-log.txt", "editor-stderr.txt", "test.txt"])
        self.assertEqual((out / "test.txt").read_text(), "test_x.py::test_y\n")
        log = (out / "editor-log.txt").read_bytes()
        self.assertTrue(log.startswith(b"[harness: the last %d of " % harness.LOG_TAIL_BYTES), log[:80])
        self.assertTrue(log.endswith(b"the end\n"))
        self.assertNotIn(b"old", log)
        self.assertEqual(harness.save_failed_logs(root, self.dest, "test_x.py::test_y").name, "test_x.py_test_y-2",
                         "the test's other editor")
        with unittest.mock.patch.object(harness, "SAVED_LOG_BYTES", 1):
            self.assertIsNone(harness.save_failed_logs(root, self.dest, "test_x.py::test_z"), "the cap")
        self.assertEqual(self.saved(), ["test_x.py_test_y", "test_x.py_test_y-2"])

    def test_a_failed_editor_saves_its_logs_once_and_a_passing_one_none(self):
        async def run(fail: bool, runner_saved: bool) -> None:
            async with Editor(fake=True, create=True, name="Logs") as ed:
                await ed.call("editor_status")
                if runner_saved:   # (run_tests.py, for a failed test on the file's editor)
                    ed.save_failed_logs("test_x.py::test_earlier")
                if fail:
                    raise RuntimeError("the test failed")
        asyncio.run(run(False, False))
        self.assertEqual(self.saved(), [])
        with self.assertRaises(RuntimeError):
            asyncio.run(run(True, False))
        self.assertEqual(self.saved(), ["test_x.py_test_y"])
        self.assertIn("editor-stderr.txt", [p.name for p in (self.dest / "test_x.py_test_y").iterdir()])
        with self.assertRaises(RuntimeError):
            asyncio.run(run(True, True))
        self.assertEqual(self.saved(), ["test_x.py_test_earlier", "test_x.py_test_y"], "not again as it closes")


def _glibc() -> tuple[int, ...]:
    try:
        return tuple(int(x) for x in os.confstr("CS_GNU_LIBC_VERSION").split()[1].split(".")[:2])
    except (AttributeError, ValueError, OSError, IndexError):
        return ()


GLIBC = _glibc()


class HeapCheck(unittest.TestCase):
    """JASPER_MCP_HEAP_CHECK=1 (the nightly): the editors' environment turns glibc's heap checks on, and
    this glibc acts on it: a one-byte overrun past an allocation aborts at its free."""

    # (C: Python's ctypes reaches glibc's own malloc, not the preloaded checking one)
    OVERRUN = '#include <stdio.h>\n#include <stdlib.h>\n' \
              'int main(void) { char *p = malloc(13); p[13] = 0x42; free(p); puts("survived"); return 0; }\n'

    def editor_env(self, on: bool) -> dict[str, str]:
        scratch = harness.Scratch.make(create=True)
        self.addCleanup(shutil.rmtree, scratch.root, True)
        with unittest.mock.patch.dict(os.environ, {"JASPER_MCP_HEAP_CHECK": "1" if on else "", "GLIBC_TUNABLES": "glibc.rtld.x=1"}):
            return harness.launch_spec(scratch, create=True, command=["jasperengine-editor"])[1]

    def test_the_editors_get_it_only_when_asked(self):
        env = self.editor_env(True)
        self.assertEqual(env["GLIBC_TUNABLES"], "glibc.rtld.x=1:" + harness.HEAP_CHECK_TUNABLES, "kept what was there")
        self.assertTrue(env["LD_PRELOAD"].startswith(harness.HEAP_CHECK_PRELOAD))
        env = self.editor_env(False)
        self.assertEqual(env["GLIBC_TUNABLES"], "glibc.rtld.x=1")
        self.assertNotIn(harness.HEAP_CHECK_PRELOAD, env.get("LD_PRELOAD", ""))

    @unittest.skipUnless(GLIBC >= (2, 34) and shutil.which("cc"), "a C compiler and glibc 2.34's libc_malloc_debug.so "
                         "(the Linux image has both)")
    def test_glibc_aborts_at_an_overrun(self):
        tmp = Path(tempfile.mkdtemp(prefix="jasper-heap-check-"))
        self.addCleanup(shutil.rmtree, tmp, True)
        (tmp / "overrun.c").write_text(self.OVERRUN)
        subprocess.run(["cc", "-O0", "-o", str(tmp / "overrun"), str(tmp / "overrun.c")], check=True, timeout=120)

        def run(on: bool) -> subprocess.CompletedProcess:
            return subprocess.run([str(tmp / "overrun")], env=self.editor_env(on), capture_output=True, text=True, timeout=60)
        off = run(False)
        self.assertEqual((off.returncode, off.stdout.strip()), (0, "survived"), off.stderr)
        on = run(True)
        self.assertEqual(on.returncode, -signal.SIGABRT, f"{on.stdout}\n{on.stderr}")
        self.assertIn("free(): invalid pointer", on.stderr)


class GraphicsRecord(unittest.TestCase):
    """What the editors render with (JASPER_MCP_GRAPHICS_RECORD): lines tools/ci/report.py shows."""

    def test_every_line_is_one_the_report_shows(self):
        sys.path.insert(0, str(HERE.parent / "ci"))
        import report
        with unittest.mock.patch.dict(os.environ, {"JASPER_MCP_HEAP_CHECK": "1"}):
            lines = harness.graphics_record()
        keys = [line.partition(": ")[0] for line in lines]
        self.assertLessEqual(set(keys), set(report.GRAPHICS_KEYS), lines)
        for key in ("mesa", "renderer", "LP_NUM_THREADS", "cpus", "heap check"):
            self.assertIn(key, keys, lines)

    def test_one_record_a_run(self):
        import run_tests
        tmp = Path(tempfile.mkdtemp(prefix="jasper-graphics-record-"))
        self.addCleanup(shutil.rmtree, tmp, True)
        record = tmp / "mcp-build-ids.txt"
        with unittest.mock.patch.dict(os.environ, {"JASPER_MCP_GRAPHICS_RECORD": str(record)}), redirect_stdout(io.StringIO()):
            run_tests.write_graphics_record(True)
            # (a runner a test of the run starts: test_runner_filter.py)
            run_tests.write_graphics_record(True)
        self.assertEqual([line.startswith("mesa: ") for line in record.read_text().splitlines()].count(True), 1)


class AfterPlayerBuilds(unittest.TestCase):
    """run_tests.py -j 2 with the run's prebuilt player runtimes (JASPER_SLOW_BUILD=1): a file that declares
    AFTER_PLAYER_BUILDS (its tests compile) starts once the runtime build is over, the other files meanwhile;
    a runtime the release brings (only an archive to wait for) and a run without builds hold nothing back."""

    # tools/players/build_linux_player.sh's arguments, held on the same FIFOs as test_build_cache.py
    FAKE_BUILD = """#!/bin/sh
while [ "${1#--}" != "$1" ]; do shift 2; done
echo ready > "$FAKE_BUILD_GATE.started"
read -r release < "$FAKE_BUILD_GATE.release"
mkdir -p "$4/linux-x64-$1-$2"
echo '{"id": "linux-x64-'$1-$2'"}' > "$4/linux-x64-$1-$2/player-info.json"
"""
    # the runner, with build_cache's sources and build script swapped for the fakes
    DRIVER = """import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
import build_cache, run_tests
build_cache.REPO, build_cache.BUILD_SCRIPT = Path(sys.argv[2]), Path(sys.argv[3])
sys.argv = ["run_tests.py", "-j", "2", *sys.argv[4:]]
sys.exit(run_tests.main())
"""

    def setUp(self):
        import build_cache
        from test_build_cache import FAKE_EDITOR
        self.tmp = Path(tempfile.mkdtemp(prefix="jasper-after-builds-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        for root in build_cache.SOURCE_ROOTS:
            (self.tmp / "repo" / root).mkdir(parents=True)
        for name, text in (("build.sh", self.FAKE_BUILD), ("editor.sh", FAKE_EDITOR), ("driver.py", self.DRIVER)):
            (self.tmp / name).write_text(text)
            (self.tmp / name).chmod(0o755)
        self.gate = self.tmp / "gate"
        self.cache = self.tmp / "cache"
        self.env = dict(os.environ, JASPER_SLOW_BUILD="1", JASPER_EDITOR=str(self.tmp / "editor.sh"),
                        JASPER_MCP_BUILD_JOBS="1", FAKE_BUILD_GATE=str(self.gate), JASPER_MCP_BUILD_CACHE=str(self.cache),
                        JASPER_MCP_SHARED_BUILD_CACHE="", JASPER_MCP_FILE_SECONDS=str(self.tmp / "file-seconds.json"),
                        JASPER_MCP_TEST_SECONDS=str(self.tmp / "test-seconds.json"))
        for name in ("JASPER_MCP_RELEASE_PLAYERS", "JASPER_MCP_GRAPHICS_RECORD", "CCACHE_DIR"):
            self.env.pop(name, None)

    def write(self, name: str, text: str) -> str:
        (self.tmp / name).write_text(text)
        return str(self.tmp / name)

    def run_files(self, *files: str, **env: str) -> subprocess.CompletedProcess:
        return subprocess.run([sys.executable, str(self.tmp / "driver.py"), str(HERE), str(self.tmp / "repo"),
                               str(self.tmp / "build.sh"), *files], env={**self.env, **env}, capture_output=True,
                              text=True, timeout=180)

    def test_a_compiling_file_starts_once_the_build_is_over(self):
        built = self.cache / "linux-x64-glcore-development" / "players" / "linux-x64-glcore-development" / "player-info.json"
        for event in (".started", ".release"):
            os.mkfifo(self.gate.with_suffix(event))
        r = self.run_files(
            self.write("test_compiles.py", f'AFTER_PLAYER_BUILDS = "compiles"\n\nasync def test_after_the_build():\n'
                                           f'    assert __import__("pathlib").Path({str(built)!r}).is_file(), '
                                           f'"started while the runtime was being built"\n'),
            # (the other worker's file lets the build end once it has started)
            self.write("test_meanwhile.py", f'from pathlib import Path\n\nasync def test_lets_the_build_end():\n'
                                            f'    assert Path({str(self.gate) + ".started"!r}).read_text().strip() == "ready"\n'
                                            f'    Path({str(self.gate) + ".release"!r}).write_text("go\\n")\n'),
            self.write("test_needs.py", 'from pathlib import Path\nPREBUILT_PLAYERS = ["glcore-development"]\n\n'
                                        f'async def test_started_with_it():\n    assert Path({str(built)!r}).is_file()\n'))
        self.assertIn("3 passed, 0 failed, 0 skipped", r.stdout, r.stdout[-3000:] + r.stderr[-1000:])
        self.assertIn("test_compiles.py start(s) while no prebuilt player runtime is being built", r.stdout)

    def test_no_wait_for_a_release_archive_or_without_builds(self):
        import zipfile
        rid = "linux-x64-glcore-release"
        release = self.tmp / "release"
        (release / "archives").mkdir(parents=True)
        with zipfile.ZipFile(release / "archives" / f"{rid}.zip", "w") as z:
            z.writestr("player-info.json", f'{{"id": "{rid}", "engineVersion": "selftest"}}')
        (release / "pending").write_text(rid + "\n")
        status = f'{{"version": "nightly-1", "from": "run 1", "why": "", "archives": {{"{rid}": "archives/{rid}.zip"}}}}'
        started = self.tmp / "compiles.started"
        os.mkfifo(started)
        runtime = self.cache / rid / "players" / rid / "player-info.json"
        compiles = self.write("test_compiles.py", f'AFTER_PLAYER_BUILDS = "compiles"\n\nasync def test_starts():\n'
                                                  f'    __import__("pathlib").Path({str(started)!r}).write_text("ready")\n')
        r = self.run_files(
            compiles,
            # Needs is next in line while compiles waits for brings. Dropping the runtime gate would
            # start it before the other worker could publish the release.
            self.write("test_needs.py", 'from pathlib import Path\nPREBUILT_PLAYERS = ["glcore-release"]\n\n'
                                        f'async def test_started_with_it():\n    assert Path({str(runtime)!r}).is_file()\n'),
            self.write("test_brings.py", f'from pathlib import Path\n\nasync def test_the_archive_comes():\n'
                                         f'    assert Path({str(started)!r}).read_text() == "ready"\n'
                                         f'    Path({str(release / "status.json")!r}).write_text({status!r})\n'),
            JASPER_MCP_RELEASE_PLAYERS=str(release))
        self.assertIn("3 passed, 0 failed, 0 skipped", r.stdout, r.stdout[-3000:] + r.stderr[-1000:])
        self.assertFalse(self.gate.with_suffix(".started").exists(), "nothing was built")
        started.unlink()
        r = self.run_files(compiles, JASPER_SLOW_BUILD="")
        self.assertIn("1 passed, 0 failed, 0 skipped", r.stdout, r.stdout[-3000:] + r.stderr[-1000:])
        self.assertNotIn("AFTER_PLAYER_BUILDS", r.stdout, "a run without the builds holds no file back")


if __name__ == "__main__":
    unittest.main()
