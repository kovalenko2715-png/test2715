#!/usr/bin/env python3
"""Tests of tools/ci/build_jobs.py (python3 -I tools/ci/test_build_jobs.py): the compiles at once when JOBS
is unset are what the memory holds, 4 GB a unity or sanitizer unit and 2.5 another, never more than the
cores. Ninja's default (cores + 2) ran 10 unity compiles on a Namespace 8x16 runner and the kernel killed
the build (nightly 46187736762, job 141111432170: exit 137 at [1241/2310]).
"""

from __future__ import annotations

import io
import os
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_jobs as bj  # noqa: E402


class Rule(unittest.TestCase):
    def test_namespace_and_hosted_shapes(self):
        # (cores, GB) -> (plain, unity, sanitizer)
        for (cores, gb), want in {(8, 16): (6, 4, 4), (4, 16): (4, 4, 4), (4, 8): (3, 2, 2), (8, 14): (5, 3, 3),
                                  (16, 32): (12, 8, 8), (24, 94): (24, 23, 23)}.items():
            got = (bj.build_jobs(cores, gb), bj.build_jobs(cores, gb, unity=True), bj.build_jobs(cores, gb, sanitize=True))
            self.assertEqual(got, want, (cores, gb))

    def test_the_memory_a_kernel_reports(self):
        # a 16 GB machine's kernel reports less (MemTotal 15.6 GiB): still 4 unity compiles, not 3
        self.assertEqual(bj.build_jobs(8, 15.6, unity=True), 4)
        # and 6 plain ones: 8 at 2 GB each were killed on a Namespace 8x16 runner (queue run 49565878966)
        self.assertEqual(bj.build_jobs(8, 15.6), 6)

    def test_at_least_one(self):
        self.assertEqual(bj.build_jobs(2, 1.5, unity=True), 1)
        self.assertEqual(bj.build_jobs(1, 64), 1)

    def test_the_command_reads_unity_and_sanitize(self):
        # Ignoring either flag would let six compiles run instead of four on this 8-core, 16 GB runner.
        with patch.object(bj.os, "cpu_count", return_value=8), patch.object(bj, "memory_gb", return_value=16):
            for env, want in (({}, 6), ({"UNITY": "1"}, 4), ({"SANITIZE": "address,undefined"}, 4),
                              ({"UNITY": "0", "SANITIZE": ""}, 6)):
                with self.subTest(env=env), patch.dict(os.environ, env, clear=True), redirect_stdout(io.StringIO()) as out:
                    self.assertEqual(bj.main(), 0)
                    self.assertEqual(out.getvalue(), f"{want}\n")


if __name__ == "__main__":
    unittest.main()
