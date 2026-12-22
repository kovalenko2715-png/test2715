#!/usr/bin/env python3
"""Native crash/overflow/chaining/hang acceptance tests. Every fatal case is a subprocess."""
import argparse
import datetime
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("--symbolicate", type=Path, required=True)
    parser.add_argument("--expect-asan", action="store_true")
    parser.add_argument("--mode", action="append", help="run selected subprocess modes")
    parser.add_argument("--journal", action="store_true",
                        help="only the Gameplay Journal's crash dump: segv after three journal entries")
    args = parser.parse_args()
    if args.journal:
        return journal_crash(args)
    modes = ["segv", "abort", "terminate", "stack_overflow", "worker_segv", "worker_stack_overflow", "fpe", "guard_worker", "concurrent", "recursive"]
    if os.name == "nt":
        modes.extend(["pure_call", "recursive_abort", "cached_thread_name"])
    else:
        modes.extend(["bus", "chain", "chain_after_return", "recursive_chain", "recursive_chain_return"])
    if sys.platform.startswith("linux"):
        # every other thread's stack after the report ("threads:"); heap_smash needs glibc's
        # allocator (ASan's replaces it and does not abort on the smashed links)
        modes.append("threads")
        if not args.expect_asan:
            modes.append("heap_smash")
    expected = {"segv": signal.SIGSEGV, "abort": signal.SIGABRT, "terminate": signal.SIGABRT,
                "stack_overflow": signal.SIGSEGV, "worker_segv": signal.SIGSEGV,
                "worker_stack_overflow": signal.SIGSEGV, "fpe": signal.SIGFPE,
                "guard_worker": signal.SIGSEGV, "concurrent": signal.SIGSEGV, "recursive": signal.SIGSEGV, "chain": signal.SIGSEGV, "chain_after_return": signal.SIGSEGV,
                "threads": signal.SIGSEGV, "heap_smash": signal.SIGABRT}
    if os.name != "nt":
        expected["bus"] = signal.SIGBUS
    for mode in args.mode or modes + ["hang"]:
        with tempfile.TemporaryDirectory(prefix="je-native-crash-") as root:
            env = dict(os.environ, JASPERENGINE_CRASH_REPORT_DIR=root)
            # Let ASan's previous handler print, then die with the original fatal signal.
            env["ASAN_OPTIONS"] = env.get("ASAN_OPTIONS", "") + ":abort_on_error=0:exitcode=77:disable_coredump=1"
            started = datetime.datetime.now(datetime.timezone.utc)
            result = subprocess.run([str(args.binary.resolve()), "--mode", mode, "--out", root],
                                    capture_output=True, text=True, timeout=3 if mode.startswith("recursive") else 12, env=env)
            ended = datetime.datetime.now(datetime.timezone.utc)
            files = list(Path(root).glob("reports/*/" + ("hang-001.txt" if mode == "hang" else "crash.txt")))
            if mode.startswith("recursive"):
                assert result.returncode != 0, result
                if os.name != "nt":
                    assert result.returncode in (-signal.SIGSEGV, 77), result.stderr
                    if mode.startswith("recursive_chain"):
                        assert (Path(root) / "sentinel").is_file(), "recursive fault skipped the saved OS handler"
                        assert (Path(root) / "sentinel").read_text() == "chained\n", result.stderr
                    elif args.expect_asan:
                        assert "AddressSanitizer" in result.stderr, "recursive fault skipped the saved sanitizer handler"
                assert " report=" not in result.stderr, result.stderr
                assert not files, "the recursive test faults before opening its report"
                print(f"PASS native crash: {mode} (immediate termination)")
                continue
            assert len(files) == 1, (mode, result.returncode, result.stderr[-5000:])
            report = files[0].read_text()
            assert len(re.findall(r"^#\d+ ", report, re.M)) >= 3, (mode, report)
            if mode == "hang":
                assert result.returncode == 0, result.stderr
                assert "crashTestStall" in report, report
                assert "recovered after" in result.stderr, result.stderr
                assert re.search(r"^time_utc: \d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z$", report, re.M), report
                assert re.search(r"^time_since_start_ms: \d+$", report, re.M) and re.search(r"^frame: 1234$", report, re.M), report
            else:
                assert result.returncode != 0, mode
                if sys.platform == "darwin" and mode == "bus":
                    # raise(SIGBUS) interrupts __pthread_kill in this image. Shared
                    # cache data segments must not make another image claim its PC.
                    assert re.search(r"^#0 libsystem_kernel\.dylib\+", report, re.M), (mode, report)
                if mode == "cached_thread_name":
                    assert "thread_name: Cached fault" in report or "thread_name: unknown" in report, report
                if mode == "concurrent":
                    assert "modules:" in report and "core:" in report, report
                    assert (files[0].parent / "log-tail.txt").is_file(), report
                    assert "thread_name: First fault" in report or (os.name == "nt" and "thread_name: unknown" in report), report
                if os.name != "nt":
                    fatal_signals = {expected[mode]}
                    # Darwin can deliver SIGBUS for a pthread stack guard fault.
                    if sys.platform == "darwin" and mode in ("stack_overflow", "worker_stack_overflow"):
                        fatal_signals.add(signal.SIGBUS)
                    # glibc either aborts on the smashed links or follows one and faults first
                    if mode == "heap_smash":
                        fatal_signals.add(signal.SIGSEGV)
                    reported_signal = int(re.search(r"^signal: (\d+)$", report, re.M)[1])
                    if mode == "chain_after_return":
                        # The first report is the handled SIGTRAP; the later SIGSEGV
                        # must still chain even though the session already reported.
                        assert reported_signal == signal.SIGTRAP, (mode, report)
                        exit_signal = expected[mode]
                    else:
                        assert reported_signal in fatal_signals, (mode, report)
                        exit_signal = reported_signal
                    assert result.returncode in (-exit_signal, 77), (mode, result.returncode, result.stderr)
                for key in ("product", "version", "build_id", "platform", "backend", "reason", "fault_address",
                            "thread", "pc", "sp", "time_since_start_ms", "session", "time_utc", "frame"):
                    assert re.search(r"^" + key + ": .+", report, re.M), (mode, key, report)
                # its place on the run's timeline: written during this subprocess, at the frame it set
                written = re.search(r"^time_utc: (\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3})Z$", report, re.M)
                assert written, (mode, report)
                when = datetime.datetime.strptime(written[1], "%Y-%m-%dT%H:%M:%S.%f").replace(tzinfo=datetime.timezone.utc)
                assert started - datetime.timedelta(seconds=2) <= when <= ended + datetime.timedelta(seconds=2), (mode, when, started, ended)
                assert re.search(r"^frame: 1234$", report, re.M), (mode, report)
                tail = (files[0].parent / "log-tail.txt").read_text()
                assert "last line before the crash" in tail or mode == "guard_worker", (mode, tail)
                assert "JASPERENGINE CRASH:" in result.stderr, (mode, result.stderr)
                if args.expect_asan and mode == "segv":
                    assert "AddressSanitizer" in result.stderr, "the previous sanitizer handler did not run"
                    assert result.stderr.index("JASPERENGINE CRASH:") < result.stderr.index("AddressSanitizer"), result.stderr
                if mode in ("threads", "heap_smash"):
                    other_threads(args, mode, files[0], report, ended - started)
                if mode in ("chain", "chain_after_return"):
                    assert (Path(root) / "sentinel").read_text() == "chained\n", result.stderr
                if os.name == "nt":
                    assert (files[0].parent / "crash.dmp").stat().st_size > 0
                else:
                    named = subprocess.run([sys.executable, "-I", str(args.symbolicate), str(files[0]),
                                            "--binary-dir", str(args.binary.resolve().parent)],
                                           capture_output=True, text=True, timeout=30)
                    assert named.returncode == 0, (mode, named.stdout, named.stderr)
                    assert "je_crash_posix::" not in named.stdout, named.stdout
                    assert "handleFatalSignal(" not in named.stdout, named.stdout
                    if mode in ("segv", "worker_segv", "guard_worker", "concurrent"):
                        assert sum("=>" in line and "debugSegv(" in line for line in named.stdout.splitlines()) == 1, named.stdout
                    assert "debugSegv" in named.stdout or mode not in ("segv", "worker_segv", "guard_worker"), named.stdout
            print(f"PASS native crash: {mode}")
    return 0


def other_threads(args, mode, crash_file, report, took):
    """the report's "threads:" section: each parked thread under its name with a frame of the function
    it waits in, the signal-blocking one listed with where it waits, and the crash's own frames
    unchanged before it; written in bounded time even with a smashed heap"""
    assert took < datetime.timedelta(seconds=6), (mode, took)
    head, marker, rest = report.partition("\nthreads: ")
    assert marker, (mode, report)
    assert "\ncore: " in head and "\nmodules:" in head, "the crash's own report comes whole before the threads"
    named = subprocess.run([sys.executable, "-I", str(args.symbolicate), str(crash_file), "--json",
                            "--binary-dir", str(args.binary.resolve().parent)], capture_output=True, text=True, timeout=30)
    assert named.returncode == 0, (mode, named.stdout, named.stderr)
    import json
    data = json.loads(named.stdout)
    threads = {thread["name"]: thread for thread in data["threads"]}
    parked = {"Park A": "crashTestParkedA"}
    if mode == "threads":
        parked.update({"Park B": "crashTestParkedB", "Park C": "crashTestParkedC", "Foreign park": "crashTestParkedForeign"})
    for name, function in parked.items():
        assert name in threads, (mode, name, sorted(threads))
        resolved = [frame.get("resolved", "") for frame in threads[name]["frames"]]
        assert any(function in r for r in resolved), (mode, name, resolved)
        assert not any("je_crash_posix::" in r for r in resolved), (mode, name, resolved)
    if mode == "threads":
        blocked = threads.get("Blocked park")
        assert blocked and "blocks signals" in blocked["note"], (mode, sorted(threads), blocked)
        assert blocked["syscall"], ("where an unasked thread waits", blocked)
    # the crash's frames alone are the crash (grouping reads up to "threads:")
    crash_resolved = [frame.get("resolved", "") for frame in data["frames"]]
    assert not any("crashTestParked" in r for r in crash_resolved), crash_resolved


def journal_crash(args):
    """journal.txt in the crash folder (docs/specs/shipped-game-diagnostics.md R7, AC5): written by
    the fatal handler after log-tail.txt, the header prepared at install, then the entries."""
    with tempfile.TemporaryDirectory(prefix="je-native-crash-journal-") as root:
        env = dict(os.environ, JASPERENGINE_CRASH_REPORT_DIR=root)
        env["ASAN_OPTIONS"] = env.get("ASAN_OPTIONS", "") + ":abort_on_error=0:exitcode=77:disable_coredump=1"
        result = subprocess.run([str(args.binary.resolve()), "--mode", "segv", "--journal", "--out", root],
                                capture_output=True, text=True, timeout=12, env=env)
        assert result.returncode != 0, result
        files = list(Path(root).glob("reports/*/journal.txt"))
        assert len(files) == 1, (result.returncode, result.stderr[-3000:], list(Path(root).rglob("*")))
        text = files[0].read_text()
        head, _, body = text.partition("\n---\n")
        assert head.startswith("JasperEngine journal v1\n"), text
        for key in ("product: jasperengine-crash-test", "version: test", "session: ", "started: ", "capacity: 16384", "dropped: 0"):
            assert "\n" + key in head, (key, text)
        entries = body.splitlines()
        assert len(entries) == 3, text
        expected = ["test.one n=1", "test.two name=forest-2 seed=42", "test.three hard=true"]
        for line, want in zip(entries, expected):
            assert re.fullmatch(r"\+\d+\.\d{3} f\d+ " + re.escape(want), line), (line, text)
        assert (files[0].parent / "crash.txt").is_file()
        print("PASS native crash: journal")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
