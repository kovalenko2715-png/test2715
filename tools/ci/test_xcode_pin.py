"""Tests of tools/ci/xcode_pin.sh and the Apple jobs that use it (python3 -I tools/ci/test_xcode_pin.py; stdlib only).

docs/specs/S102-prebuilt-engine-library.md R19, AC5: the script passes only for DEVELOPER_DIR at the platform's
pinned Xcode (macOS 26.1.1, iOS 27.0) whose xcodebuild reads that version (a fake xcodebuild stands in), and fails
for another DEVELOPER_DIR, an image without it, or another version; every workflow job that builds an Apple player
or engine library archive, or links a game against one (AC3's macOS and iOS), sets its platform's DEVELOPER_DIR and
runs the check before it builds. The one job that must use a newer Xcode (AC5) does not.
"""

from __future__ import annotations

import os
import re
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SCRIPT = HERE / "xcode_pin.sh"
PIN = "DEVELOPER_DIR: /Applications/Xcode_26.1.1.app/Contents/Developer"
IOS_DIR = "/Applications/Xcode_27.app/Contents/Developer"
IOS_PIN = f"DEVELOPER_DIR: {IOS_DIR}"
# the jobs that build only for iOS: Xcode 27.0, the iOS 27 SDK (R19's 2026-12-21 deviation)
IOS_JOBS = ("prebuilt-enginelib-ios",)
# what makes a job an Apple build of a player, an archive or an AC3 game
APPLE_BUILD = re.compile(r"tools/ci/players-apple\.sh|enginelib_link\.py[^\n]*--platform (macos|ios)|enginelib_ios\.sh|"
                         r"enginelib_apple\.sh (macos|ios)")
# AC5: a newer Xcode than the floor links the archives (it must not pin)
NEWER_XCODE_JOBS = ("enginelib-floors-macos",)


def jobs(text: str) -> dict[str, str]:
    body = text[text.index("\njobs:\n"):]
    starts = [(m.start(), m.group(1)) for m in re.finditer(r"\n  ([A-Za-z0-9_-]+):\n", body)]
    return {name: body[start:end] for (start, name), (end, _) in zip(starts, [*starts[1:], (len(body), "")])}


class Script(unittest.TestCase):
    def run_pin(self, version: str, developer_dir: str | None, make_app: bool = True,
                pin_for: str | None = None, app_name: str = "Xcode_26.1.1.app") -> subprocess.CompletedProcess:
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            app = d / "Applications" / app_name / "Contents/Developer"
            if make_app:
                app.mkdir(parents=True)
            bin_dir = d / "bin"
            bin_dir.mkdir()
            fake = bin_dir / "xcodebuild"
            fake.write_text(f"#!/bin/sh\nif [ \"$1\" = -version ]; then printf 'Xcode {version}\\nBuild version 17B100\\n'; fi\n")
            fake.chmod(fake.stat().st_mode | stat.S_IEXEC)
            env = dict(os.environ, PATH=f"{bin_dir}:{os.environ['PATH']}", XCODE_PIN_ROOT=str(d / "Applications"))
            env.pop("DEVELOPER_DIR", None)
            env.pop("XCODE_PIN_FOR", None)
            if pin_for is not None:
                env["XCODE_PIN_FOR"] = pin_for
            if developer_dir is not None:
                env["DEVELOPER_DIR"] = developer_dir.replace("@", str(d))
            return subprocess.run(["bash", str(SCRIPT)], env=env, capture_output=True, text=True)

    def test_only_the_pinned_xcode(self):
        ok = self.run_pin("26.1.1", "@/Applications/Xcode_26.1.1.app/Contents/Developer")
        self.assertEqual(ok.returncode, 0, ok.stdout + ok.stderr)
        self.assertIn("ok: Xcode 26.1.1", ok.stdout)
        for version, developer_dir, make_app, text in (
                ("26.6", "@/Applications/Xcode_26.1.1.app/Contents/Developer", True, "reads 'Xcode 26.6'"),
                ("26.1", "@/Applications/Xcode_26.1.1.app/Contents/Developer", True, "reads 'Xcode 26.1'"),
                ("26.1.1", "@/Applications/Xcode.app/Contents/Developer", True, "not "),
                ("26.1.1", None, True, "DEVELOPER_DIR is ''"),
                ("26.1.1", "@/Applications/Xcode_26.1.1.app/Contents/Developer", False, "Namespace dropped Xcode 26.1.1")):
            bad = self.run_pin(version, developer_dir, make_app)
            self.assertEqual(bad.returncode, 1, (version, developer_dir, bad.stdout, bad.stderr))
            self.assertIn(text, bad.stderr)
            self.assertIn("R19", bad.stderr)

    def test_ios_builds_with_xcode_27(self):
        # App Store Connect takes iOS and iPadOS builds made with the iOS 27 SDK only, from April 2027 (ITMS-90725)
        ok = self.run_pin("27.0", "@/Applications/Xcode_27.app/Contents/Developer", pin_for="ios", app_name="Xcode_27.app")
        self.assertEqual(ok.returncode, 0, ok.stdout + ok.stderr)
        self.assertIn("ok: Xcode 27.0", ok.stdout)
        for version, developer_dir, text in (
                ("26.1.1", "@/Applications/Xcode_26.1.1.app/Contents/Developer", "not "),
                ("27.3", "@/Applications/Xcode_27.app/Contents/Developer", "reads 'Xcode 27.3'")):
            bad = self.run_pin(version, developer_dir, pin_for="ios", app_name="Xcode_27.app")
            self.assertEqual(bad.returncode, 1, (version, developer_dir, bad.stdout, bad.stderr))
            self.assertIn(text, bad.stderr)
        # macOS keeps its floor: the image's Command Line Tools (26.6) must still link its archives (R11)
        mac = self.run_pin("27.0", "@/Applications/Xcode_27.app/Contents/Developer", app_name="Xcode_27.app")
        self.assertEqual(mac.returncode, 1, mac.stdout + mac.stderr)
        self.assertEqual(self.run_pin("27.0", "@/Applications/Xcode_27.app/Contents/Developer", pin_for="tvos",
                                      app_name="Xcode_27.app").returncode, 2)


class Workflows(unittest.TestCase):
    def test_every_apple_build_pins_xcode_before_it_builds(self):
        seen = []
        for workflow in ("build-release.yml", "nightly.yml", "ci.yml"):
            for name, block in jobs((ROOT / ".github/workflows" / workflow).read_text()).items():
                steps = block.find("\n    steps:")
                build = APPLE_BUILD.search(block, steps) if steps >= 0 else None
                if not build or name in NEWER_XCODE_JOBS:
                    continue
                seen.append(f"{workflow}:{name}")
                if name in IOS_JOBS:
                    self.assertIn(IOS_PIN, block, f"{workflow}: {name} builds for iOS without Xcode 27.0")
                    self.assertIn("XCODE_PIN_FOR: ios", block, f"{workflow}: {name} checks the macOS pin")
                else:
                    # (a job building both picks the platform's Xcode per matrix target)
                    self.assertTrue(PIN in block or ("Xcode_26.1.1.app" in block and IOS_DIR in block),
                                    f"{workflow}: {name} builds for Apple without the pinned Xcode")
                check = block.find("run: tools/ci/xcode_pin.sh")
                self.assertGreater(check, 0, f"{workflow}: {name} does not check the pinned Xcode")
                self.assertLess(check, build.start(), f"{workflow}: {name} checks the Xcode after it builds")
        self.assertLessEqual({"build-release.yml:players-apple", "nightly.yml:prebuilt-enginelib-macos", "nightly.yml:prebuilt-enginelib-ios"},
                             set(seen))

    def test_the_newer_xcode_job_does_not_pin(self):
        found = jobs((ROOT / ".github/workflows/nightly.yml").read_text())
        for name in NEWER_XCODE_JOBS:
            self.assertNotIn(PIN, found[name], name)


if __name__ == "__main__":
    unittest.main(verbosity=2)
