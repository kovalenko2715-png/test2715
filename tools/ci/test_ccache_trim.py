#!/usr/bin/env python3
"""Tests of .github/actions/ccache-save/trim.sh (python3 -I tools/ci/test_ccache_trim.py).

trim.sh runs on a macOS-like runner (the runner's ccache, not an image's) against a fake ccache on PATH
that reports a cache size, logs every call with the CCACHE_MAXSIZE it saw, and writes nothing, and a fake
gh whose `cache list` prints the age (s) of the lane's newest entry: FAKE_GH_AGE, or fails without it.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / ".github" / "actions" / "ccache-save" / "trim.sh"

FAKE_CCACHE = r'''#!/usr/bin/env bash
echo "$* maxsize=${CCACHE_MAXSIZE:-}" >> "$FAKE_CCACHE_LOG"
case "$1" in
    --print-stats) printf 'cache_size_kibibyte\t%s\nstats_updated_timestamp\t1\n' "$FAKE_CCACHE_KIB" ;;
    --show-stats) echo "Summary: (fake)" ;;
esac
exit 0
'''

FAKE_GH = r'''#!/usr/bin/env bash
echo "$*" >> "$FAKE_GH_LOG"
[[ -n "${FAKE_GH_AGE+set}" ]] || { echo "gh: no network" >&2; exit 1; }
echo "$FAKE_GH_AGE"
'''


class CcacheTrim(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        bin_dir = self.root / "bin"
        bin_dir.mkdir()
        for name, text in (("ccache", FAKE_CCACHE), ("gh", FAKE_GH)):
            (bin_dir / name).write_text(text)
            (bin_dir / name).chmod(0o755)
        self.cache = self.root / "build" / ".cache" / "ccache"
        self.cache.mkdir(parents=True)
        self.marker = self.root / "marker"
        self.marker.write_text("")
        os.utime(self.marker, (1, 1))
        (self.cache / "0").mkdir()
        (self.cache / "0" / "abcR").write_text("an object written by this run")
        self.log = self.root / "ccache.log"
        self.gh_log = self.root / "gh.log"
        self.output = self.root / "github_output"

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def trim(self, kib: int, cap: str = "0.95G", event: str = "push", **extra: str) -> list[str]:
        env = {k: v for k, v in os.environ.items() if not k.startswith(("CCACHE_", "GITHUB_", "JASPER_"))}
        env.update(PATH=f"{self.root / 'bin'}{os.pathsep}{os.environ['PATH']}", RUNNER_OS="macOS", LANE="linux",
                   EVENT=event, REF="refs/heads/main", JASPER_CCACHE_LANE="linux", JASPER_CCACHE_CAP=cap,
                   JASPER_CCACHE_MARKER=str(self.marker), JASPER_CCACHE_START="1", JASPER_CCACHE_RESTORED_SIZE="1M",
                   JASPER_CCACHE_PREFIX="ccache-linux-tag-", GITHUB_REPOSITORY="o/r", GITHUB_RUN_ID="4242",
                   GITHUB_RUN_ATTEMPT="1", GITHUB_WORKFLOW="CI", GITHUB_SHA="c0ffee",
                   GITHUB_OUTPUT=str(self.output), FAKE_CCACHE_LOG=str(self.log), FAKE_CCACHE_KIB=str(kib),
                   FAKE_GH_LOG=str(self.gh_log))
        env.update(extra)
        done = subprocess.run(["bash", str(SCRIPT)], cwd=self.root, env=env, capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.stdout = done.stdout
        return self.log.read_text().splitlines()

    def test_a_working_set_under_the_cap_is_saved_whole(self):
        # 828 MiB under 0.95 GB: ccache's cleanup would still cut its fullest subdirectories
        calls = self.trim(828 * 1024)
        self.assertFalse([c for c in calls if c.startswith("--cleanup")], calls)
        self.assertIn("--zero-stats maxsize=0.95G", calls)
        self.assertIn("--recompress 9 maxsize=0.95G", calls)
        self.assertIn("within the cap; nothing cut", self.stdout)
        self.assertEqual(self.output.read_text(), "save=true\n")

    def test_a_working_set_over_the_cap_is_cut_to_it(self):
        calls = self.trim(1000 * 1024)  # 1,000 MiB, over 0.95 GB
        self.assertIn("--cleanup maxsize=0.95G", calls)
        self.assertIn("--zero-stats maxsize=0.95G", calls)
        # after the cut, which evicts by mtime: ccache 4.5's recompression gives each file a new one
        calls = [c.split(" maxsize=")[0] for c in calls]
        self.assertIn("--recompress 9", calls)
        self.assertLess(calls.index("--cleanup"), calls.index("--recompress 9"))
        self.assertLess(calls.index("--recompress 9"), calls.index("--zero-stats"))

    def test_binary_and_bare_caps(self):
        self.assertFalse([c for c in self.trim(1000 * 1024, cap="1Gi") if c.startswith("--cleanup")])
        self.log.unlink()
        # a bare number is in G, as ccache reads it
        self.assertIn("--cleanup maxsize=0.5", self.trim(600 * 1024, cap="0.5"))

    def test_a_pull_request_saves_nothing_and_cuts_nothing(self):
        calls = self.trim(5 * 1024 * 1024, event="pull_request")
        self.assertFalse([c for c in calls if c.startswith(("--cleanup", "--recompress", "--zero-stats"))], calls)
        self.assertEqual(self.output.read_text(), "save=false\n")

    def test_a_namespace_volume_is_cut_in_place_and_never_uploaded(self):
        # (macOS: the volume's own directory, not build/.cache/ccache; Namespace commits it, main's only)
        volume = self.root / "cache" / "ccache" / "macos"
        (volume / "0").mkdir(parents=True)
        (volume / "0" / "abcR").write_text("an object written by this run")
        self.cache.joinpath("0", "abcR").unlink()
        calls = self.trim(1000 * 1024, JASPER_CCACHE_VOLUME="1", CCACHE_DIR=str(volume), FAKE_GH_AGE="3600")
        self.assertIn("--cleanup maxsize=0.95G", calls)
        self.assertIn("--zero-stats maxsize=0.95G", calls)
        self.assertIn("kept on the Namespace cache volume", self.stdout)
        self.assertEqual(self.output.read_text(), "save=false\n")
        # without the volume's directory it finds nothing new there: nothing cut
        self.log.unlink()
        self.output.unlink()
        calls = self.trim(1000 * 1024, JASPER_CCACHE_VOLUME="1", CCACHE_DIR=str(self.cache), FAKE_GH_AGE="3600")
        self.assertIn("nothing new since the restore", self.stdout)
        self.assertFalse([c for c in calls if c.startswith("--cleanup")], calls)

    def volume(self) -> Path:
        volume = self.root / "cache" / "ccache" / "macos"
        (volume / "0").mkdir(parents=True)
        (volume / "0" / "volR").write_text("an object of the volume")
        return volume

    def test_a_push_saves_a_volume_as_the_seed_when_the_lane_has_none(self):
        # the Namespace Macs' Xcode 26.1.1 had no entry (the hosted runners' 26.6 one never matched), so an
        # empty volume built cold: the push uploads the volume's cache, at the entry's path, under its cap
        volume = self.volume()
        self.trim(800 * 1024, JASPER_CCACHE_VOLUME="1", CCACHE_DIR=str(volume), JASPER_CCACHE_CAP="1.4G",
                  JASPER_CCACHE_ENTRY_CAP="0.9G", FAKE_GH_AGE="")
        self.assertIn("holds no seed of ccache-linux-tag-", self.stdout)
        self.assertIn("saving the volume's cache as the lane's Actions-cache seed", self.stdout)
        self.assertEqual(self.output.read_text(), "save=true\n")
        self.assertEqual((self.cache / "0" / "volR").read_text(), "an object of the volume")
        self.assertIn("--key ccache-linux-tag-", self.gh_log.read_text())
        # (and names the run that saved it)
        self.assertTrue((self.cache / "saved-by.txt").read_text().startswith("run 4242 attempt 1 (CI push), commit c0ffee, lane linux, "))

    def test_a_day_old_seed_is_replaced_a_younger_one_kept(self):
        volume = self.volume()
        common = dict(JASPER_CCACHE_VOLUME="1", CCACHE_DIR=str(volume), JASPER_CCACHE_ENTRY_CAP="0.9G")
        self.trim(800 * 1024, FAKE_GH_AGE=str(23 * 3600), **common)
        self.assertIn("seed is 23 h old: kept", self.stdout)
        self.assertEqual(self.output.read_text(), "save=false\n")
        self.output.unlink()
        self.trim(800 * 1024, FAKE_GH_AGE=str(30 * 3600), **common)
        self.assertIn("seed is 30 h old", self.stdout)
        self.assertEqual(self.output.read_text(), "save=true\n")

    def test_no_seed_over_the_entrys_cap_nor_without_the_list_nor_off_main(self):
        volume = self.volume()
        common = dict(JASPER_CCACHE_VOLUME="1", CCACHE_DIR=str(volume), JASPER_CCACHE_CAP="3.5G")
        # 1,000 MiB over a 0.5G entry: the volume stays whole, and no entry
        self.trim(1000 * 1024, FAKE_GH_AGE="", JASPER_CCACHE_ENTRY_CAP="0.5G", **common)
        self.assertIn("over the Actions-cache cap 0.5G: no seed", self.stdout)
        self.assertEqual(self.output.read_text(), "save=false\n")
        self.assertFalse([c for c in self.log.read_text().splitlines() if c.startswith("--cleanup")])
        # the list failed
        self.output.unlink()
        self.trim(800 * 1024, JASPER_CCACHE_ENTRY_CAP="0.9G", **common)
        self.assertIn("could not be listed", self.stdout)
        self.assertEqual(self.output.read_text(), "save=false\n")
        # a pull request keeps nothing: no list, no record
        self.output.unlink()
        self.gh_log.unlink()
        (volume / "saved-by.txt").unlink()
        self.trim(800 * 1024, event="pull_request", FAKE_GH_AGE="", JASPER_CCACHE_ENTRY_CAP="0.9G", **common)
        self.assertEqual(self.output.read_text(), "save=false\n")
        self.assertFalse(self.gh_log.exists())
        self.assertFalse((volume / "saved-by.txt").exists())
        # the merge queue's volume is kept and named, but its seed stays a push's (an entry of its branch
        # would reach no other run)
        self.output.unlink()
        self.trim(800 * 1024, event="merge_group", REF="refs/heads/gh-readonly-queue/main/pr-7-c0ffee",
                  FAKE_GH_AGE="", JASPER_CCACHE_ENTRY_CAP="0.9G", **common)
        self.assertEqual(self.output.read_text(), "save=false\n")
        self.assertFalse(self.gh_log.exists())
        self.assertTrue((volume / "saved-by.txt").read_text().startswith("run 4242 attempt 1 (CI merge_group)"))
        # the nightly's own volume, on a schedule: kept and named, but no Actions-cache entry
        self.output.unlink()
        self.trim(800 * 1024, event="schedule", FAKE_GH_AGE="", JASPER_CCACHE_ENTRY_CAP="0.9G", **common)
        self.assertEqual(self.output.read_text(), "save=false\n")
        self.assertFalse(self.gh_log.exists())
        self.assertTrue((volume / "saved-by.txt").read_text().startswith("run 4242 attempt 1 (CI schedule)"))

    def test_the_merge_queue_keeps_and_cuts_its_volume_and_saves_no_entry(self):
        # the queue builds what main gets next; Namespace commits its volume (tools/ci/plan_lanes.py),
        # without --evict-older-than so multi-commit objects (and editor-tests) stay warm in the 20 GiB volume
        volume = self.volume()
        queue = dict(event="merge_group", REF="refs/heads/gh-readonly-queue/main/pr-7-c0ffee")
        calls = self.trim(1000 * 1024, JASPER_CCACHE_VOLUME="1", CCACHE_DIR=str(volume), **queue)
        self.assertFalse([c for c in calls if c.startswith("--evict-older-than")], calls)
        self.assertFalse([c for c in calls if c.startswith("--recompress")], calls)
        self.assertIn("--cleanup maxsize=0.95G", calls)
        self.assertIn("kept on the Namespace cache volume", self.stdout)
        self.assertIn("kept by run 4242 attempt 1 (CI merge_group)", self.stdout)
        self.assertEqual(self.output.read_text(), "save=false\n")
        # off a volume: restore only
        self.log.unlink()
        self.output.unlink()
        calls = self.trim(1000 * 1024, **queue)
        self.assertFalse([c for c in calls if c.startswith(("--cleanup", "--recompress", "--zero-stats"))], calls)
        self.assertIn("merge_group runs restore only", self.stdout)
        self.assertEqual(self.output.read_text(), "save=false\n")

    def test_a_volume_never_evicts_older_than_and_cuts_only_over_cap(self):
        # Namespace volumes keep multi-commit history on both failed and successful runs; only Actions-cache
        # entries run --evict-older-than to shrink the uploaded archive
        for event, ref in (("push", "refs/heads/main"), ("merge_group", "refs/heads/gh-readonly-queue/main/pr-7-c0ffee")):
            for status in ("failure", "cancelled"):
                volume = self.volume()
                calls = self.trim(1000 * 1024, event=event, REF=ref, JOB_STATUS=status, JASPER_CCACHE_VOLUME="1",
                                  CCACHE_DIR=str(volume), FAKE_GH_AGE="3600")
                self.assertFalse([c for c in calls if c.startswith("--evict-older-than")], (event, status, calls))
                self.assertIn("--cleanup maxsize=0.95G", calls)
                self.assertIn(f"the job's status is {status}", self.stdout)
                self.assertIn(f"untrimmed: the job {status}", (volume / "saved-by.txt").read_text())
                self.log.unlink()
                self.output.unlink()
                shutil.rmtree(self.root / "cache")
        # a successful volume run also skips --evict-older-than (multi-commit cache)
        for extra in ({"JOB_STATUS": "success"}, {}):
            volume = self.volume()
            calls = self.trim(1000 * 1024, JASPER_CCACHE_VOLUME="1", CCACHE_DIR=str(volume), FAKE_GH_AGE="3600", **extra)
            self.assertFalse([c for c in calls if c.startswith("--evict-older-than")], (extra, calls))
            self.assertNotIn("untrimmed", (volume / "saved-by.txt").read_text())
            self.log.unlink()
            shutil.rmtree(self.root / "cache")
        # an Actions-cache entry is no volume: trimmed as before
        calls = self.trim(1000 * 1024, JOB_STATUS="failure")
        self.assertTrue([c for c in calls if c.startswith("--evict-older-than")], calls)

    def test_what_main_keeps_names_its_run(self):
        # an Actions-cache entry too; not a push that saves nothing
        self.trim(828 * 1024)
        self.assertIn("kept by run 4242 attempt 1 (CI push), commit c0ffee", self.stdout)
        self.assertTrue((self.cache / "saved-by.txt").is_file())
        (self.cache / "saved-by.txt").unlink()
        os.utime(self.cache / "0" / "abcR", (1, 1))
        self.trim(828 * 1024)
        self.assertIn("nothing new since the restore", self.stdout)
        self.assertFalse((self.cache / "saved-by.txt").exists())

    def test_a_read_only_cache_gets_its_statistics_and_nothing_else(self):
        # the nightly reading a CI lane's: on a schedule (which saves) and over the cap, on a volume or off it
        for extra in ({}, {"JASPER_CCACHE_VOLUME": "1", "CCACHE_DIR": str(self.cache)}):
            calls = self.trim(5 * 1024 * 1024, event="schedule", JASPER_CCACHE_READONLY="1", **extra)
            self.assertEqual([c.split(" maxsize=")[0] for c in calls], ["--show-stats --verbose"], extra)
            self.assertIn("read-only, the linux lane's cache", self.stdout)
            self.assertEqual(self.output.read_text(), "save=false\n")
            self.log.unlink()
            self.output.unlink()
        # (the same run without it: evicted, cut and saved)
        calls = self.trim(5 * 1024 * 1024, event="schedule")
        self.assertIn("--cleanup maxsize=0.95G", calls)
        self.assertEqual(self.output.read_text(), "save=true\n")


if __name__ == "__main__":
    unittest.main()
