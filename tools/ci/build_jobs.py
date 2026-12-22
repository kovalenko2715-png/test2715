#!/usr/bin/env python3
"""The build parallelism when JOBS is unset (tools/build.sh, tools/ci/platform-common.sh): as many compiles
as the machine's memory holds, never more than its cores. Prints the number.

    python3 -I tools/ci/build_jobs.py

A unity unit (UNITY=1: 16 sources a compile) or a sanitizer build's (SANITIZE set) takes about
UNITY_GB at its peak, another unit about GB. Ninja's default (cores + 2) is for the cores alone: on a
Namespace 8x16 runner it ran 10 unity compiles and the kernel killed the build at [1241/2310]
(nightly 46187736762), where GitHub's 4x16 had run 6. At 2 GB a plain unit, 8 editor compiles on that
runner were killed from 2026-12-15 13:54Z on (exit 137 mid editor objects: queue runs 49559291095,
49565878966, 49568899123 and more): a plain unit now counts 2.5 GB, 6 compiles there.
"""

from __future__ import annotations

import ctypes
import os
import sys

GB = 2.5        # a unit's peak memory, GB
UNITY_GB = 4    # a unity or sanitizer unit's


def build_jobs(cores: int, memory_gb: float, unity: bool = False, sanitize: bool = False) -> int:
    """min(cores, memory / a unit's memory), at least 1; memory to the nearest GB (a 16 GB machine
    reports 15.6 GiB to its kernel)."""
    per_job = UNITY_GB if unity or sanitize else GB
    return max(1, min(cores, int(round(memory_gb) // per_job)))


def memory_gb() -> float:
    """The machine's physical memory, GiB (Linux, macOS; Windows through GlobalMemoryStatusEx)."""
    if hasattr(os, "sysconf") and "SC_PHYS_PAGES" in os.sysconf_names:
        return os.sysconf("SC_PHYS_PAGES") * os.sysconf("SC_PAGE_SIZE") / 2**30

    class Status(ctypes.Structure):
        _fields_ = [("length", ctypes.c_ulong), ("load", ctypes.c_ulong), ("total", ctypes.c_ulonglong),
                    ("avail", ctypes.c_ulonglong), ("total_page", ctypes.c_ulonglong), ("avail_page", ctypes.c_ulonglong),
                    ("total_virtual", ctypes.c_ulonglong), ("avail_virtual", ctypes.c_ulonglong),
                    ("avail_extended", ctypes.c_ulonglong)]
    status = Status(length=ctypes.sizeof(Status))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
    return status.total / 2**30


def main() -> int:
    print(build_jobs(os.cpu_count() or 1, memory_gb(), os.environ.get("UNITY", "0") == "1",
                     bool(os.environ.get("SANITIZE", ""))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
