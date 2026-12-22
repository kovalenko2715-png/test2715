#!/usr/bin/env python3
"""Tests of tools/build.sh players' output directory (python3 -I tools/ci/test_players_out.py).

PLAYERS_OUT (#526) puts the runtimes elsewhere than build/players: a directory outside the checkout
is mounted into the container and the build writes there; one inside it is named relative to the
checkout. A fake docker records what the build hands the image.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

FAKE_DOCKER = """\
#!/usr/bin/env bash
# a file per call: its arguments, NUL-terminated
printf '%s\\0' "$@" > "$(mktemp "$FAKE_DOCKER_LOG/call.XXXXXX")"
"""


class PlayersOutTest(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="players-out-"))
        self.addCleanup(shutil.rmtree, self.dir, True)
        bin_dir = self.dir / "bin"
        bin_dir.mkdir()
        docker = bin_dir / "docker"
        docker.write_text(FAKE_DOCKER)
        docker.chmod(0o755)
        self.bin = bin_dir

    def build(self, players_out: str | None):
        """(returncode, output, [argv of each docker run])"""
        log = Path(tempfile.mkdtemp(dir=self.dir))
        env = {k: v for k, v in os.environ.items() if k not in ("PLAYERS_OUT", "PLAYER_ZIP", "PLAYER_VARIANTS")}
        env.update(PATH=f"{self.bin}{os.pathsep}{env['PATH']}", FAKE_DOCKER_LOG=str(log), JASPER_DOCKER_IMAGE="fake-image",
                   PLAYER_PLATFORM="linux", PLAYER_FLAVOURS="development", PLAYER_BACKENDS="glcore")
        if players_out is not None:
            env["PLAYERS_OUT"] = players_out
        r = subprocess.run([str(ROOT / "tools/build.sh"), "players"], capture_output=True, text=True, env=env,
                           stdin=subprocess.DEVNULL, cwd=self.dir)
        runs = []
        for call in sorted(log.iterdir(), key=lambda p: p.stat().st_mtime_ns):
            argv = call.read_text().split("\0")[:-1]
            if argv[:1] == ["run"]:
                runs.append(argv)
        return r.returncode, r.stdout + r.stderr, runs

    def test_a_directory_outside_the_checkout_is_mounted_and_written(self):
        out = self.dir / "runtimes"
        code, output, runs = self.build(str(out))
        self.assertEqual(code, 0, output)
        self.assertEqual(len(runs), 1, output)
        argv = runs[0]
        self.assertIn(f"{out.resolve()}:/players-out", argv, "the directory is mounted")
        self.assertIn(" /players-out", argv[-1], "the player build writes into the mount")
        self.assertNotIn("build/players ", argv[-1], "nothing goes to the checkout's build/players")
        self.assertTrue(out.is_dir())

    def test_a_relative_directory_is_the_callers(self):
        code, output, runs = self.build("rel/runtimes")
        self.assertEqual(code, 0, output)
        self.assertIn(f"{(self.dir / 'rel/runtimes').resolve()}:/players-out", runs[0])

    def test_by_default_the_runtimes_go_to_build_players(self):
        code, output, runs = self.build(None)
        self.assertEqual(code, 0, output)
        argv = runs[0]
        self.assertFalse([a for a in argv if a.endswith(":/players-out")], argv)
        self.assertIn(" build/players --", argv[-1])

    def test_a_path_docker_cannot_mount_stops_before_the_build(self):
        code, output, runs = self.build(str(self.dir / "a:b"))
        self.assertEqual(code, 2, output)
        self.assertIn("PLAYERS_OUT cannot hold ':'", output)
        self.assertEqual(runs, [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
