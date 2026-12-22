#!/usr/bin/env python3
"""Splits a unit test binary's build and run over CI jobs (docs/testing.md "CI", the unit lane).

    python3 tools/ci/unit_split.py objects --build-dir DIR --target TARGET --part K/N [--ninja NINJA]
        the object files of part K of N of TARGET's compile steps (`ninja -t commands`), one a line:
        sorted and dealt round-robin, so every job of the same configure gets the same parts; and
        DIR/unit-part.ninja to build them with: build.ninja without the libraries and executables CMake
        makes compiles and custom commands wait for (order-only), which would link everything first
    python3 tools/ci/unit_split.py args --binary BIN --shard K/N [--timings JSON] [-- TEST_ARGS...]
        TEST_ARGS with --gtest_filter narrowed to shard K of N of the tests it selects: whole suites,
        balanced by the suites' recorded seconds in JSON's entry for the binary (jasperengine-<key>-tests),
        else by test count (single tests when there are fewer suites than shards; every shard runs them
        all when there are fewer tests), so no shard runs nothing
    python3 tools/ci/unit_split.py run --binary BIN --result-prefix PREFIX [--parallel N] [--shards M]
            [--timings JSON] [--min-tests K] [--max-skipped S] [--allow-skip-reason R ...]
            [--xvfb] [--lp-threads T] [--isolate-perf FILTER] [--timeout S] [--wrapper CMD]
            [-- TEST_ARGS...]
        runs BIN across M shards (default N) with up to N concurrent processes on one machine, each
        writing PREFIX-<k>.xml (or PREFIX.xml when one shard and no isolated perf phase); with
        --isolate-perf, tests matching those patterns run sequentially in one process (PREFIX-perf.xml)
        after the parallel shards finish so wall-clock budgets see no CPU contention; gates all XMLs
        together through tools/ci/gtest-gate.py. Each process's output prints when that process ends;
        one still running after --timeout seconds is stopped and fails, named by the test it was in,
        after its test process's thread stacks (Linux: gdb's, without gdb each thread's kernel wait)
    python3 tools/ci/unit_split.py timings --out JSON --key KEY XML [XML...]
        JSON's entry KEY (the others kept): each suite's seconds in googletest XML results of whole runs,
        the mean over the runs it ran in (tools/ci/unit-timings.json, AGENTS.md "Generated files")
    python3 tools/ci/unit_split.py order --sha SHA
        googletest's arguments for a shuffled order the commit fixes (the advisory run's and the
        nightly TSan suite's): a rerun of the same commit, shard and filter runs the same order
    python3 tools/ci/unit_split.py snapshot --ccache DIR --out JSON
        the cache's files and sizes before the part compiles
    python3 tools/ci/unit_split.py pack --ccache DIR --before JSON --out TAR [--objects LIST] [--github-output F]
        the ccache files the part added or grew (not those a hit only touched) into an uncompressed
        tar; outputs files, results (compiled objects) and objects (LIST's lines)
    python3 tools/ci/unit_split.py wait --repo R --run-id ID --artifact NAME --job NAME --started EPOCH
            --results N --objects M [--poll S] [--github-output F]
        waits for the other part's artifact (GitHub API through gh): found=true when it is there;
        found=false (compile the rest here) when that part has not started, ended without it, or
        is still compiling after as long as this part took, or when this part was warm (it compiled
        under a tenth of its objects: the other part's objects hit the restored cache here too)

A shard's filter is the planned filter (or *) minus the other shards' suites, so it never runs a
test the plan left out. A suite the timings do not hold yet (a new one) weighs its tests at the
recorded suites' mean seconds a test: every job lists the same tests, so it lands in the same shard. Standard library only; exit 1 on a failure, 2 on unusable arguments.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import fnmatch
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tarfile
import tempfile
import time
import xml.etree.ElementTree as ET
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]

OUTPUT_RE = re.compile(r"(?:^|\s)-o\s+(\S+\.o)(?=\s|$)")
SUITE_RE = re.compile(r"^([A-Za-z_][A-Za-z0-9_/]*)\.(?:\s+#.*)?$")
TEST_RE = re.compile(r"^  ([A-Za-z_][A-Za-z0-9_/]*)(?:\s+#.*)?$")
# ccache's own files, not cached objects
NOT_OBJECTS = re.compile(r"(^|/)(stats|ccache\.conf|CACHEDIR\.TAG)$|\.lock$|(^|/)tmp/")
WARM_SHARE = 10            # a part that compiled under 1/10 of its objects was warm
RUN_RE = re.compile(r"^\[ RUN      \] (\S+)", re.M)
GDB_SECONDS = 120          # gdb's limit for a stopped process's thread stacks
NOT_STARTED = ("queued", "waiting", "pending", "requested")


class ApiError(Exception):
    pass


def parse_part(text: str) -> tuple[int, int]:
    m = re.fullmatch(r"([0-9]+)/([0-9]+)", text or "")
    if not m or not 1 <= int(m.group(1)) <= int(m.group(2)):
        raise ValueError(f"'{text}' is not K/N with 1 <= K <= N")
    return int(m.group(1)), int(m.group(2))


def compile_objects(commands: str) -> list[str]:
    """The object files the compile steps of `ninja -t commands` write (not the PCH, links or generators)."""
    out = set()
    for line in commands.splitlines():
        if " -c " not in line:
            continue
        m = OUTPUT_RE.search(line)
        if m:
            out.add(m.group(1))
    return sorted(out)


def part_ninja(build_ninja: str) -> str:
    """build.ninja whose edges wait for no library or executable they do not read: what a linker makes
    goes from every order-only input list (a target's custom commands wait for its link libraries, its
    objects for the executables it depends on); a tool a command runs is a real input and stays."""
    lines = build_ninja.splitlines()
    linked = set()
    for line in lines:
        if line.startswith("build ") and ": " in line:
            outs, _, rest = line[6:].partition(": ")
            if "_LINKER__" in rest.split(" ", 1)[0]:
                linked.update(o for o in outs.split() if o != "|")
    out = []
    for line in lines:
        if line.startswith("build ") and " || " in line:
            head, _, order = line.partition(" || ")
            keep = [n for n in order.split() if n not in linked]
            line = f"{head} || {' '.join(keep)}" if keep else head
        out.append(line)
    return "\n".join(out) + "\n"


def take_part(items: list[str], k: int, n: int) -> list[str]:
    return items[k - 1::n]


def parse_listing(text: str) -> dict[str, list[str]]:
    """`--gtest_list_tests`: suite -> its tests, in the binary's order (disabled ones included)."""
    suites: dict[str, list[str]] = {}
    suite = None
    for line in text.splitlines():
        m = SUITE_RE.match(line)
        if m:
            suite = m.group(1)
            suites.setdefault(suite, [])
            continue
        m = TEST_RE.match(line)
        if m and suite is not None:
            suites[suite].append(m.group(1))
    return {s: tests for s, tests in suites.items() if tests}


def order_args(sha: str) -> str:
    """--gtest_shuffle with a seed of the commit: its first 8 hex digits modulo 99999, plus 1
    (googletest's seeds are 1..99999; 0 seeds from the clock)."""
    if not re.fullmatch(r"[0-9a-fA-F]{8,40}", sha or ""):
        raise ValueError(f"'{sha}' is not a commit SHA")
    return f"--gtest_shuffle --gtest_random_seed={int(sha[:8], 16) % 99999 + 1}"


def split_filter(args: list[str]) -> tuple[list[str], str | None]:
    """The args without their --gtest_filter, and its value (googletest takes the last one)."""
    rest, flt = [], None
    for a in args:
        if a.startswith("--gtest_filter="):
            flt = a.split("=", 1)[1]
        else:
            rest.append(a)
    return rest, flt


def suite_weights(runnable: dict[str, list[str]], seconds: dict[str, float] | None) -> dict[str, int]:
    """Each suite's weight: its recorded seconds in ms (at least 1, so the first n suites go to n
    shards), a suite without a record its tests at the recorded suites' mean a test; no record of
    any listed suite (or no timings), its test count. Integers: every job sums them the same."""
    known = {s: seconds[s] for s in runnable if seconds and isinstance(seconds.get(s), (int, float))}
    if not known:
        return {s: len(tests) for s, tests in runnable.items()}
    per_test = sum(known.values()) / sum(len(runnable[s]) for s in known)
    return {s: max(1, round(1000 * (known[s] if s in known else per_test * len(tests))))
            for s, tests in runnable.items()}


def shard_filter(suites: dict[str, list[str]], base: str | None, k: int, n: int,
                 seconds: dict[str, float] | None = None) -> str:
    """The filter of shard k of n over the tests `--gtest_filter=<base>` listed (suites), its suites
    balanced by seconds (suite -> recorded seconds) or, without them, by test count."""
    runnable = {s: [t for t in tests if not t.startswith("DISABLED_")]
                for s, tests in suites.items() if not s.startswith("DISABLED_")}
    runnable = {s: tests for s, tests in runnable.items() if tests}
    total = sum(len(tests) for tests in runnable.values())
    if total == 0:
        raise ValueError(f"the filter {base or '*'} selects no test")
    pos, _, neg = (base or "*").partition("-")
    if n == 1 or total < n:
        return base or "*"
    if len(runnable) >= n:
        weight = suite_weights(runnable, seconds)
        loads = [0] * n
        owner: dict[str, int] = {}
        for s in sorted(runnable, key=lambda s: (-weight[s], s)):
            i = min(range(n), key=lambda i: (loads[i], i))
            owner[s] = i
            loads[i] += weight[s]
        exclude = [f"{s}.*" for s in runnable if owner[s] != k - 1]
    else:
        tests = sorted(f"{s}.{t}" for s, ts in runnable.items() for t in ts)
        mine = set(take_part(tests, k, n))
        exclude = [t for t in tests if t not in mine]
    negative = [p for p in neg.split(":") if p] + exclude
    return f"{pos or '*'}-{':'.join(negative)}"


def timings_key(binary: str) -> str:
    """The timings entry of a test binary: jasperengine-core-tests(.exe) -> core."""
    name = Path(binary).name
    if name.lower().endswith(".exe"):
        name = name[:-4]
    m = re.fullmatch(r"jasperengine-(.+)-tests", name)
    return m.group(1) if m else name


def split_perf_suites(suites: dict[str, list[str]], perf_patterns: list[str]) -> tuple[dict[str, list[str]], list[str]]:
    """Splits listed suites into (non_perf_suites, runnable_perf_test_names). Disabled tests stay out
    of runnable_perf_test_names and stay in non_perf_suites only when they do not match perf_patterns."""
    if not perf_patterns:
        return suites, []
    non_perf: dict[str, list[str]] = {}
    perf_tests: list[str] = []
    for s, tests in suites.items():
        keep = []
        for t in tests:
            full = f"{s}.{t}"
            if any(fnmatch.fnmatchcase(full, p) for p in perf_patterns):
                if not s.startswith("DISABLED_") and not t.startswith("DISABLED_"):
                    perf_tests.append(full)
            else:
                keep.append(t)
        if keep:
            non_perf[s] = keep
    return non_perf, perf_tests


def runnable_count(suites: dict[str, list[str]]) -> int:
    return sum(
        1
        for s, tests in suites.items()
        if not s.startswith("DISABLED_")
        for t in tests
        if not t.startswith("DISABLED_")
    )


def build_run_plan(
    suites: dict[str, list[str]],
    base: str | None,
    shards: int,
    result_prefix: str,
    seconds: dict[str, float] | None = None,
    isolate_perf: str | None = None,
) -> tuple[list[tuple[str, str, Path]], tuple[str, str, Path] | None]:
    """Builds (parallel_jobs, perf_job) where each job is (label, gtest_filter, xml_path).
    Shrinks shard count to min(shards, parallel_runnable) so small filters never duplicate tests."""
    perf_patterns = [p for p in (isolate_perf or "").split(":") if p]
    parallel_suites, perf_tests = split_perf_suites(suites, perf_patterns)
    parallel_total = runnable_count(parallel_suites)
    if parallel_total + len(perf_tests) == 0:
        raise ValueError(f"the filter {base or '*'} selects no test")

    parallel_jobs: list[tuple[str, str, Path]] = []
    if parallel_total > 0:
        if perf_tests:
            pos, _, neg = (base or "*").partition("-")
            neg_parts = [p for p in neg.split(":") if p] + perf_patterns
            parallel_base: str | None = f"{pos or '*'}-{':'.join(neg_parts)}"
        else:
            parallel_base = base
        num_shards = min(max(1, shards), parallel_total)
        if num_shards == 1 and not perf_tests:
            parallel_jobs.append(("1/1", parallel_base or "*", Path(f"{result_prefix}.xml")))
        else:
            for k in range(1, num_shards + 1):
                flt = shard_filter(parallel_suites, parallel_base, k, num_shards, seconds)
                parallel_jobs.append((f"{k}/{num_shards}", flt, Path(f"{result_prefix}-{k}.xml")))

    perf_job: tuple[str, str, Path] | None = None
    if perf_tests:
        perf_job = ("perf", ":".join(sorted(perf_tests)), Path(f"{result_prefix}-perf.xml"))
    return parallel_jobs, perf_job


def _terminate_proc(proc: subprocess.Popen) -> None:
    if os.name == "nt":
        proc.kill()
        return
    try:
        os.killpg(proc.pid, signal.SIGTERM)
    except ProcessLookupError:
        return
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass


def running_test(out: str) -> str | None:
    """The test the output started last and did not end (googletest's [ RUN ] line without its result)."""
    started = RUN_RE.findall(out)
    if not started:
        return None
    last = started[-1]
    tail = out[out.rindex(f"[ RUN      ] {last}"):]
    ended = re.search(rf"^\[ +(OK|FAILED|SKIPPED) +\] {re.escape(last)}\b", tail, re.M)
    return None if ended else last


def binary_process(session: int, binary: str) -> int | None:
    """The topmost process of the session running binary: argv[0] (argv[1] under a script's
    interpreter), not the wrappers whose arguments name it."""
    procs: dict[int, tuple[int, list[str]]] = {}
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            stat = (entry / "stat").read_text(errors="replace")
            argv = (entry / "cmdline").read_bytes().decode(errors="replace").split("\0")
        except OSError:
            continue
        # after the command name: state, ppid, pgrp, session
        fields = stat[stat.rindex(")") + 2:].split()
        if int(fields[3]) == session:
            procs[int(entry.name)] = (int(fields[1]), argv)
    running = {pid for pid, (_, argv) in procs.items() if binary in argv[:2]}
    top = [pid for pid in running if procs[pid][0] not in running]
    return min(top) if top else None


def thread_waits(pid: int) -> str:
    """Each thread of pid: its name, state and kernel wait channel (what it blocks in, without ptrace)."""
    lines = []
    for task in sorted(Path(f"/proc/{pid}/task").glob("*"), key=lambda t: int(t.name)):
        try:
            name = (task / "comm").read_text(errors="replace").strip()
            state = (task / "stat").read_text(errors="replace").rsplit(")", 1)[1].split()[0]
            wchan = (task / "wchan").read_text(errors="replace").strip() or "-"
        except (OSError, IndexError):
            continue
        lines.append(f"  {task.name} {name} {state} {wchan}\n")
    return "".join(lines)


def thread_stacks(gdb: str | None, session: int, binary: str) -> str:
    """gdb's backtrace of every thread of the session's test process; without gdb, its threads' waits."""
    pid = binary_process(session, binary)
    if pid is None:
        return f"unit_split: no thread stacks: no process of {binary} is left\n"
    if gdb is None:
        return f"unit_split: threads of {pid} (no gdb: thread, name, state, kernel wait channel):\n{thread_waits(pid)}"
    try:
        r = subprocess.run([gdb, "-batch", "-nx", "-p", str(pid), "-ex", "thread apply all bt"],
                           stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, errors="replace", timeout=GDB_SECONDS)
    except subprocess.TimeoutExpired:
        return f"unit_split: no thread stacks: gdb took over {GDB_SECONDS} s\n"
    except OSError as e:
        return f"unit_split: no thread stacks: {e}\n"
    return f"unit_split: thread stacks of {pid} (gdb):\n{r.stdout}"


def _exec_one(
    cmd: list[str],
    env: dict[str, str],
    timeout: float | None,
    stacks: tuple[str | None, str] | None = None,
) -> tuple[int, str, float, bool]:
    """Runs one gtest shard capturing merged output; returns (returncode, output, elapsed_s, timed_out).
    On a timeout, with stacks (gdb or None, binary), the thread stacks of the binary's process follow
    the output. (A file, not a pipe: a process the shard left behind holding it open delays nothing.)"""
    start = time.monotonic()
    with tempfile.TemporaryFile() as log:
        popen_kwargs: dict = {"stdout": log, "stderr": subprocess.STDOUT, "env": env}
        if os.name != "nt":
            popen_kwargs["start_new_session"] = True
        proc = subprocess.Popen(cmd, **popen_kwargs)
        timed_out = False
        trace = ""
        try:
            proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            timed_out = True
            if stacks is not None:
                trace = thread_stacks(stacks[0], proc.pid, stacks[1])
            _terminate_proc(proc)
            proc.wait()
        log.seek(0)
        out = log.read().decode(errors="replace")
    if trace:
        out = (out if not out or out.endswith("\n") else out + "\n") + trace
    elapsed = time.monotonic() - start
    rc = 124 if timed_out else proc.returncode
    return rc, out, elapsed, timed_out


def run_parallel_gtest(
    binary: str,
    result_prefix: str,
    test_args: list[str],
    *,
    parallel: int = 1,
    shards: int | None = None,
    timings_path: Path | None = None,
    min_tests: int = 1,
    max_skipped: int = 0,
    allow_skip_reasons: list[str] = (),
    xvfb: bool = False,
    xvfb_script: str | None = None,
    lp_threads: int | None = None,
    isolate_perf: str | None = None,
    timeout: float | None = None,
    wrapper: list[str] = (),
) -> int:
    if parallel < 1:
        raise ValueError(f"--parallel must be >= 1 (got {parallel})")
    timeout = timeout or None  # 0: no limit
    n_shards = parallel if shards is None else shards
    if n_shards < 1:
        raise ValueError(f"--shards must be >= 1 (got {n_shards})")

    rest, base = split_filter(test_args)
    list_cmd = [*wrapper, binary, "--gtest_list_tests"] + ([f"--gtest_filter={base}"] if base is not None else [])
    r = subprocess.run(list_cmd, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        print(f"unit_split: {' '.join(list_cmd)} failed ({r.returncode}): {r.stderr.strip()[-2000:]}", file=sys.stderr)
        return 1

    suites = parse_listing(r.stdout)
    timings = load_timings(timings_path, timings_key(binary))
    try:
        parallel_jobs, perf_job = build_run_plan(
            suites, base, n_shards, result_prefix, timings, isolate_perf=isolate_perf
        )
    except ValueError as e:
        print(f"unit_split: no test to run: {e}", file=sys.stderr)
        return 1

    all_xmls = [j[2] for j in parallel_jobs] + ([perf_job[2]] if perf_job else [])
    for xml_path in all_xmls:
        xml_path.parent.mkdir(parents=True, exist_ok=True)
        if xml_path.exists():
            xml_path.unlink()

    prefix_cmd: list[str] = []
    if xvfb:
        prefix_cmd.append(xvfb_script or str(REPO_ROOT / "tools/with-xvfb.sh"))
    prefix_cmd.extend(wrapper)

    # the thread stacks of a process the timeout stops (Linux): gdb's, else each thread's wait from /proc
    linux_timeout = bool(timeout) and sys.platform.startswith("linux")
    gdb = shutil.which("gdb") if linux_timeout else None
    stacks = (gdb, binary) if linux_timeout else None

    def make_cmd(flt: str, xml_path: Path) -> list[str]:
        return [*prefix_cmd, binary, f"--gtest_output=xml:{xml_path}", *rest, f"--gtest_filter={flt}"]

    def report(title: str, rc: int, out: str, elapsed: float, timed_out: bool) -> int:
        print(f"=== unit_split {title} ({elapsed:.1f}s, exit {rc}) ===", flush=True)
        if out:
            sys.stdout.write(out)
            if not out.endswith("\n"):
                sys.stdout.write("\n")
            sys.stdout.flush()
        if timed_out:
            test = running_test(out)
            where = f" in {test}" if test else ", between tests"
            print(f"unit_split: {title} stopped after {timeout:g} s{where}", file=sys.stderr, flush=True)
        return 1 if rc != 0 else 0

    overall_rc = 0
    if parallel_jobs:
        workers = min(parallel, len(parallel_jobs))
        worker_env = dict(os.environ)
        if workers > 1 and lp_threads is not None and lp_threads > 0:
            worker_env["LP_NUM_THREADS"] = str(lp_threads)
        # each shard's output as soon as that shard ends: a hung one holds back none of the others'
        with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
            futs = {
                pool.submit(_exec_one, make_cmd(flt, xml_path), worker_env, timeout, stacks): label
                for label, flt, xml_path in parallel_jobs
            }
            for fut in concurrent.futures.as_completed(futs):
                overall_rc |= report(f"shard {futs[fut]}", *fut.result())

    if perf_job is not None:
        label, flt, xml_path = perf_job
        # Isolated perf phase: full CPU without LP_NUM_THREADS throttling from parallel workers.
        perf_env = dict(os.environ)
        overall_rc |= report(label, *_exec_one(make_cmd(flt, xml_path), perf_env, timeout, stacks))

    gate_cmd = [sys.executable, "-I", str(HERE / "gtest-gate.py")]
    for xml_path in all_xmls:
        gate_cmd.extend(["--xml", str(xml_path)])
    gate_cmd.extend(["--min-tests", str(max(1, min_tests)), "--max-skipped", str(max_skipped)])
    for reason in allow_skip_reasons:
        gate_cmd.extend(["--allow-skip-reason", reason])
    gate_rc = subprocess.run(gate_cmd).returncode
    if gate_rc != 0:
        overall_rc = 1
    return overall_rc


def load_timings(path: Path | None, key: str) -> dict[str, float] | None:
    """The suites' seconds of key in path, or None (count balance) when there is none."""
    if path is None:
        return None
    try:
        entry = json.loads(path.read_text(encoding="utf-8")).get(key)
    except (OSError, ValueError, AttributeError) as e:
        print(f"unit_split: no timings from {path} ({e}): shards balanced by test count", file=sys.stderr)
        return None
    return entry if isinstance(entry, dict) and entry else None


def run_seconds(xml: Path) -> dict[str, float]:
    """A googletest XML result's seconds per suite, over the tests that ran."""
    out: dict[str, float] = {}
    for case in ET.parse(xml).getroot().iter("testcase"):
        if case.get("status", "run") != "run" or case.get("result") in ("skipped", "suppressed"):
            continue
        suite = case.get("classname") or ""
        out[suite] = out.get(suite, 0.0) + float(case.get("time") or 0)
    return out


def mean_seconds(runs: list[dict[str, float]]) -> dict[str, float]:
    """Each suite's mean over the runs it ran in, to a tenth of a second, sorted by name."""
    suites = sorted({s for run in runs for s in run})
    return {s: round(sum(run[s] for run in runs if s in run) / sum(1 for run in runs if s in run), 1) for s in suites}


def snapshot(ccache: Path) -> dict[str, int]:
    """The cache's object files and their sizes (relative paths)."""
    out = {}
    for path in sorted(ccache.rglob("*")) if ccache.is_dir() else []:
        rel = path.relative_to(ccache).as_posix()
        if path.is_file() and not path.is_symlink() and not NOT_OBJECTS.search(rel):
            out[rel] = path.stat().st_size
    return out


def pack(ccache: Path, before: dict[str, int], out: Path) -> dict[str, int]:
    """The cache files added since the snapshot before, or grown (a manifest that took an entry), into
    out. Not by mtime: a hit refreshes its files' mtimes (ccache's LRU)."""
    files = [rel for rel, size in snapshot(ccache).items() if before.get(rel) != size]
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_name(out.name + ".tmp")
    with tarfile.open(tmp, "w") as t:
        for rel in files:
            t.add(ccache / rel, arcname=rel, recursive=False)
    os.replace(tmp, out)
    return {"files": len(files), "results": sum(1 for rel in files if rel.endswith("R"))}


def wait_for(api, repo: str, run_id: str, artifact: str, job: str, budget: float, poll: float,
             results: int, objects: int, now=time.time, sleep=time.sleep) -> tuple[bool, str]:
    """Whether artifact appeared (api(path) -> parsed JSON of a GitHub REST path), and why."""
    if objects > 0 and results * WARM_SHARE < objects:
        return False, (f"warm: this part compiled {results} of its {objects} objects, so the other part's "
                       "hit the restored cache here too: no wait")
    start = now()
    while True:
        waited = int(now() - start)
        try:
            found = api(f"repos/{repo}/actions/runs/{run_id}/artifacts?name={artifact}")
            if int(found.get("total_count", 0)) > 0:
                return True, f"{artifact} is there (waited {waited} s)"
            status = None
            page = 1
            while status is None:
                jobs = api(f"repos/{repo}/actions/runs/{run_id}/jobs?filter=latest&per_page=100&page={page}").get("jobs", [])
                status = next((j.get("status") for j in jobs if j.get("name") == job), None)
                if len(jobs) < 100:
                    break
                page += 1
        except (ApiError, ValueError, TypeError, AttributeError) as e:
            return False, f"the GitHub API failed ({e}): compile the rest here"
        if status is None or status in NOT_STARTED:
            return False, f"{job} has not started (waited {waited} s): compile the rest here"
        if status == "completed":
            return False, f"{job} ended without {artifact} (waited {waited} s): compile the rest here"
        if waited + poll > budget:
            return False, f"{job} is still compiling after {waited} s, about as long as this part took: compile the rest here"
        sleep(poll)


def gh_api(path: str) -> dict:
    r = subprocess.run(["gh", "api", path], capture_output=True, text=True)
    if r.returncode != 0:
        raise ApiError((r.stderr or r.stdout).strip().splitlines()[-1] if (r.stderr or r.stdout).strip() else f"gh exit {r.returncode}")
    return json.loads(r.stdout or "{}")


def write_outputs(path: Path | None, values: dict) -> None:
    if path:
        with path.open("a") as f:
            f.write("".join(f"{k}={v}\n" for k, v in values.items()))


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="cmd", required=True)
    o = sub.add_parser("objects")
    o.add_argument("--build-dir", required=True)
    o.add_argument("--target", required=True)
    o.add_argument("--part", required=True)
    o.add_argument("--ninja", default="ninja")
    a = sub.add_parser("args")
    a.add_argument("--binary", required=True)
    a.add_argument("--shard", required=True)
    a.add_argument("--timings", type=Path, help="recorded seconds per suite (tools/ci/unit-timings.json)")
    a.add_argument("test_args", nargs="*")
    rn = sub.add_parser("run")
    rn.add_argument("--binary", required=True)
    rn.add_argument("--result-prefix", required=True)
    rn.add_argument("--parallel", type=int, default=1)
    rn.add_argument("--shards", type=int, default=None)
    rn.add_argument("--timings", type=Path, default=None)
    rn.add_argument("--min-tests", type=int, default=1)
    rn.add_argument("--max-skipped", type=int, default=0)
    rn.add_argument("--allow-skip-reason", action="append", default=[])
    rn.add_argument("--xvfb", action="store_true")
    rn.add_argument("--xvfb-script", default=None)
    rn.add_argument("--lp-threads", type=int, default=None)
    rn.add_argument("--isolate-perf", default=None)
    rn.add_argument("--timeout", type=float, default=None, help="each process's limit in seconds (0: none)")
    rn.add_argument("--wrapper", default="")
    rn.add_argument("test_args", nargs="*")
    tm = sub.add_parser("timings")
    tm.add_argument("--out", type=Path, required=True)
    tm.add_argument("--key", required=True, help="the binary's entry: core for jasperengine-core-tests")
    tm.add_argument("xml", type=Path, nargs="+", help="googletest XML results of whole runs")
    od = sub.add_parser("order")
    od.add_argument("--sha", required=True)
    sn = sub.add_parser("snapshot")
    sn.add_argument("--ccache", type=Path, required=True)
    sn.add_argument("--out", type=Path, required=True)
    p = sub.add_parser("pack")
    p.add_argument("--ccache", type=Path, required=True)
    p.add_argument("--before", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--objects", type=Path)
    p.add_argument("--github-output", type=Path)
    w = sub.add_parser("wait")
    w.add_argument("--repo", required=True)
    w.add_argument("--run-id", required=True)
    w.add_argument("--artifact", required=True)
    w.add_argument("--job", required=True)
    w.add_argument("--started", type=float, required=True, help="epoch seconds this part started compiling")
    w.add_argument("--results", type=int, default=0)
    w.add_argument("--objects", type=int, default=0)
    w.add_argument("--poll", type=float, default=20.0)
    w.add_argument("--github-output", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.cmd == "objects":
            k, n = parse_part(args.part)
            r = subprocess.run([args.ninja, "-C", args.build_dir, "-t", "commands", args.target], capture_output=True, text=True)
            if r.returncode != 0:
                print(f"unit_split: ninja -t commands {args.target} failed: {r.stderr.strip()}", file=sys.stderr)
                return 1
            objects = compile_objects(r.stdout)
            if not objects:
                print(f"unit_split: {args.target} in {args.build_dir} has no compile step", file=sys.stderr)
                return 1
            build = Path(args.build_dir)
            tmp = build / "unit-part.ninja.tmp"
            tmp.write_text(part_ninja((build / "build.ninja").read_text()))
            os.replace(tmp, build / "unit-part.ninja")
            print("\n".join(take_part(objects, k, n)))
            print(f"unit_split: part {k}/{n} of {args.target}: {len(take_part(objects, k, n))} of {len(objects)} objects",
                  file=sys.stderr)
            return 0
        if args.cmd == "args":
            k, n = parse_part(args.shard)
            rest, base = split_filter(args.test_args)
            listing = [args.binary, "--gtest_list_tests"] + ([f"--gtest_filter={base}"] if base is not None else [])
            r = subprocess.run(listing, capture_output=True, text=True)
            if r.returncode != 0:
                print(f"unit_split: {' '.join(listing)} failed ({r.returncode}): {r.stderr.strip()[-2000:]}", file=sys.stderr)
                return 1
            try:
                flt = shard_filter(parse_listing(r.stdout), base, k, n,
                                   load_timings(args.timings, timings_key(args.binary)))
            except ValueError as e:
                print(f"unit_split: no test to shard: {e}", file=sys.stderr)
                return 1
            print(" ".join(rest + [f"--gtest_filter={flt}"]))
            return 0
        if args.cmd == "run":
            wrapper = shlex.split(args.wrapper) if args.wrapper else []
            return run_parallel_gtest(
                args.binary,
                args.result_prefix,
                args.test_args,
                parallel=args.parallel,
                shards=args.shards,
                timings_path=args.timings,
                min_tests=args.min_tests,
                max_skipped=args.max_skipped,
                allow_skip_reasons=args.allow_skip_reason,
                xvfb=args.xvfb,
                xvfb_script=args.xvfb_script,
                lp_threads=args.lp_threads,
                isolate_perf=args.isolate_perf,
                timeout=args.timeout,
                wrapper=wrapper,
            )
        if args.cmd == "timings":
            doc = json.loads(args.out.read_text(encoding="utf-8")) if args.out.is_file() else {}
            doc[args.key] = mean_seconds([run_seconds(x) for x in args.xml])
            tmp = args.out.with_name(args.out.name + ".tmp")
            tmp.write_text(json.dumps(doc, indent=1, sort_keys=True) + "\n", encoding="utf-8")
            os.replace(tmp, args.out)
            print(f"unit_split: {len(doc[args.key])} suites of {args.key} from {len(args.xml)} run(s) into {args.out}")
            return 0
        if args.cmd == "order":
            print(order_args(args.sha))
            return 0
        if args.cmd == "snapshot":
            files = snapshot(args.ccache)
            args.out.write_text(json.dumps(files))
            print(f"unit_split: {len(files)} cache files before the part")
            return 0
        if args.cmd == "pack":
            got = pack(args.ccache, json.loads(args.before.read_text()), args.out)
            got["objects"] = len(args.objects.read_text().split()) if args.objects and args.objects.is_file() else 0
            print(f"unit_split: packed {got['files']} cache files ({got['results']} compiled objects of the part's "
                  f"{got['objects']}) into {args.out} ({args.out.stat().st_size // (1 << 20)} MiB)")
            write_outputs(args.github_output, got)
            return 0
        budget = max(0.0, time.time() - args.started)
        found, why = wait_for(gh_api, args.repo, args.run_id, args.artifact, args.job, budget, args.poll,
                              args.results, args.objects)
        print(f"unit_split: {why}")
        write_outputs(args.github_output, {"found": "true" if found else "false"})
        return 0
    except ValueError as e:
        print(f"unit_split: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
