#!/usr/bin/env python3
"""The test-time budget: what a test, an MCP file and a whole suite may cost in CI (tools/ci/time-budget.json).

    python3 tools/ci/time_budget.py check --lane unit-core build/test-results/core.xml   # exit 1 on a finding
    python3 tools/ci/time_budget.py allow <suite> <test or file> <seconds> --reason "<why>" [--file] [--total]
    python3 tools/ci/time_budget.py ratchet --lane mcp-3 build/test-results/mcp.json     # lower what got cheaper

Suites follow the CI lane: unit-core and unit-core-<k> are core, unit-editor-<k> editor, htmlui and htmlui-<k>
htmlui, mcp and mcp-<k> mcp;
a sanitizer or platform lane runs the same tests slower and has no budget. A test may take its suite's
`test_cap`, an MCP file `file_cap`, unless tests/files lists it with its measured seconds and a reason;
a listed one may grow by `tolerance` (a runner's noise) before it is over. A suite's `total` (and
`total_tolerance`) is checked on a complete run only (no filter: the merge queue's unit and HTML UI lanes; a suite's parts add up).
The MCP tests PR and merge-queue shards never run (a file without CI = True; a test that reads
JASPER_SLOW_BUILD, which builds a real game) take no cap: only an entry of their own budgets one, and the
report counts them in a line. A shard that ran them (the nightly's) is loaded by them, so its other tests
may take their cap times `tolerance` too. A shard whose own record (mcp-build-ids.txt: tools/mcp/harness.py
graphics_record; `check` reads it when given) says its editors ran with glibc's heap checks
(JASPER_MCP_HEAP_CHECK=1, the nightly's) judges a test only where its timing is representative: those checks
cost per allocation, so no factor scales a test PR and merge-queue shards run (they judge it at normal speed),
and a nightly-only test is judged against its own entry alone (the entries were measured in the nightly with
heap checks), none without one; no file is judged there. The report counts what took no cap in that line.
tools/ci/report.py puts what is over in each lane's report and the PR comment, marked advisory: it never
fails Check. Raising a budget is a reviewed change of the JSON with its reason (`allow`); `ratchet`
lowers an entry whose test now measures under half of it, and drops it once it fits the cap.
Standard library only.
"""

from __future__ import annotations

import argparse
import ast
import importlib.util
import json
import math
import os
import re
import shlex
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

BUDGET_FILE = Path(__file__).resolve().parent / "time-budget.json"
LANE_SUITES = ((re.compile(r"^unit-core(-\d+)?$"), "core"), (re.compile(r"^unit-editor(-\d+)?$"), "editor"),
               (re.compile(r"^htmlui(-\d+)?$"), "htmlui"), (re.compile(r"^mcp(-[A-Za-z0-9_]+)?$"), "mcp"))
SHOWN = 15          # findings a lane's report keeps
MCP_TESTS = Path(__file__).resolve().parent.parent / "mcp" / "tests"
RUN_TESTS = MCP_TESTS.parent / "run_tests.py"   # (its is_ci_file says what the CI suite is)
SLOW_BUILD = "JASPER_SLOW_BUILD"
# why an MCP test that ran takes no cap: PR and merge-queue shards never run it (the nightly does)
NOT_JUDGED = {"not_in_ci": "of files outside the CI suite (no `CI = True`)",
              "slow_build": "that build a real game (`JASPER_SLOW_BUILD=1`)"}
# why a test took no cap on a shard whose record says its editors ran with glibc's heap checks: PR and
# merge-queue shards run it, or it is nightly-only with no entry of its own (the caps assume no heap checks)
HEAP_CHECK = "heap_check"
HEAP_CHECK_WHY = "heap checks on: `JASPER_MCP_HEAP_CHECK=1`, judged on PR/queue shards"
HEAP_NO_ENTRY = "heap_no_entry"
HEAP_NO_ENTRY_WHY = "heap checks on, nightly-only: no budget entry"
HEAP_CHECK_LINE = "heap check: "    # (tools/mcp/harness.py graphics_record, in the shard's mcp-build-ids.txt)


def suite_of(lane: str) -> str | None:
    return next((suite for pattern, suite in LANE_SUITES if pattern.match(lane)), None)


def load_budget(path: Path = BUDGET_FILE) -> dict:
    return json.loads(Path(path).read_text(encoding="utf-8"))


def problems(budget: dict) -> list[str]:
    """What makes the file unusable: a suite without a positive cap, an entry without seconds or a reason"""
    out = []
    if not isinstance(budget.get("tolerance"), (int, float)) or budget["tolerance"] < 1:
        out.append("tolerance: a number of at least 1")
    for suite, caps in (budget.get("suites") or {}).items():
        if not isinstance(caps.get("test_cap"), (int, float)) or caps["test_cap"] <= 0:
            out.append(f"suites.{suite}.test_cap: a positive number of seconds")
    for section in ("tests", "files"):
        for suite, entries in (budget.get(section) or {}).items():
            for name, entry in entries.items():
                if not isinstance(entry, dict) or not isinstance(entry.get("seconds"), (int, float)) or entry["seconds"] <= 0:
                    out.append(f"{section}.{suite}.{name}: no seconds")
                elif not str(entry.get("reason") or "").strip():
                    out.append(f"{section}.{suite}.{name}: no reason")
    return out


def measure(files: list[Path]) -> dict[str, float]:
    """{test: seconds} of the tests that ran, from googletest XML, CTest's JUnit XML (a test named by
    itself: tools/build.sh UNIT_CTEST) and run_tests.py --json results"""
    tests: dict[str, float] = {}
    for path in files:
        path = Path(path)
        if path.suffix == ".xml":
            try:
                root = ET.parse(path).getroot()
            except (ET.ParseError, OSError):
                continue
            ctest = root.tag == "testsuite"
            for suite in root.iter("testsuite"):
                for case in suite.iter("testcase"):
                    if case.get("status") in ("notrun", "disabled") or case.get("result") in ("suppressed", "skipped") or case.find("skipped") is not None:
                        continue
                    name = case.get("name", "?") if ctest else f"{suite.get('name', '?')}.{case.get('name', '?')}"
                    try:
                        tests[name] = float(case.get("time") or 0)
                    except ValueError:
                        continue
        elif path.suffix == ".json" and path.name.startswith("mcp") and "seconds" not in path.name:
            try:
                data = json.loads(path.read_text(encoding="utf-8"))
            except (OSError, ValueError):
                continue
            for r in data.get("results") or [] if isinstance(data, dict) else []:
                if isinstance(r, dict) and r.get("status") in ("pass", "fail") and isinstance(r.get("seconds"), (int, float)):
                    tests[str(r.get("name", "?"))] = float(r["seconds"])
    return tests


def _slow_build_tests(tree: ast.Module) -> set[str]:
    """The module's tests that read JASPER_SLOW_BUILD, themselves or through module-level names that do"""
    defs: dict[str, ast.AST] = {}
    for node in tree.body:
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            defs[node.name] = node
        elif isinstance(node, ast.Assign):
            defs.update({t.id: node for t in node.targets if isinstance(t, ast.Name)})

    def reads(node: ast.AST, names: set[str]) -> bool:
        body = getattr(node, "body", None)
        doc = body[0].value if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)) and isinstance(body[0], ast.Expr) else None
        for sub in ast.walk(node):
            if sub is not doc and isinstance(sub, ast.Constant) and isinstance(sub.value, str) and SLOW_BUILD in sub.value:
                return True
            if isinstance(sub, ast.Name) and sub.id in names:
                return True
        return False

    slow: set[str] = set()
    while more := {name for name, node in defs.items() if name not in slow and reads(node, slow)}:
        slow |= more
    return {name for name in slow if name.startswith("test_") and isinstance(defs[name], ast.AsyncFunctionDef)}


def not_judged(tests, tests_dir: Path | None = None) -> dict[str, str]:
    """The MCP tests among `tests` that PR and merge-queue shards never run, each with its NOT_JUDGED key.
    Empty without their sources (the report job checks out tools/ci only)."""
    tests_dir = Path(tests_dir or MCP_TESTS)
    spec = importlib.util.spec_from_file_location("time_budget_run_tests", RUN_TESTS) if RUN_TESTS.is_file() else None
    if spec is None or not tests_dir.is_dir():
        return {}
    run_tests = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(run_tests)
    by_file: dict[str, list[str]] = {}
    for name in tests:
        by_file.setdefault(name.split("::")[0], []).append(name)
    out = {}
    for file, names in by_file.items():
        path = tests_dir / file
        if not re.match(r"^test_\w+\.py$", file) or not path.is_file():
            continue
        try:
            in_ci = run_tests.is_ci_file(path)
            slow = _slow_build_tests(ast.parse(path.read_text(encoding="utf-8"), str(path)))
        except (OSError, SyntaxError, ValueError):
            continue
        for name in names:
            if not in_ci:
                out[name] = "not_in_ci"
            elif name.partition("::")[2] in slow:
                out[name] = "slow_build"
    return out


def heap_checked(files: list[Path]) -> bool:
    """Whether the shard's own record (a *build-ids.txt among `files`, tools/ci/mcp_shard.sh) says its
    editors ran with glibc's heap checks"""
    for path in files:
        path = Path(path)
        if not path.name.endswith("build-ids.txt"):
            continue
        try:
            lines = path.read_text(encoding="utf-8", errors="replace").splitlines()[:40]
        except OSError:
            continue
        if any(line.startswith(HEAP_CHECK_LINE) and line[len(HEAP_CHECK_LINE):].strip() for line in lines):
            return True
    return False


def runs_in_pr_shards(source: str) -> bool:
    """Whether an MCP test file (its text) has a test PR and merge-queue shards run: it is in the CI
    suite (`CI = True`, as run_tests.is_ci_file reads it) and has a test that does not read JASPER_SLOW_BUILD."""
    try:
        tree = ast.parse(source)
    except SyntaxError:
        return False
    ci = None
    for node in tree.body:
        if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and t.id == "CI" for t in node.targets):
            ci = node.value
    if not (isinstance(ci, ast.Constant) and ci.value is True):
        return False
    slow = _slow_build_tests(tree)
    return any(isinstance(node, ast.AsyncFunctionDef) and node.name.startswith("test_") and node.name not in slow
               for node in tree.body)


def _limit(budget: dict, section: str, suite: str, name: str, cap_key: str) -> tuple[float | None, bool]:
    entry = ((budget.get(section) or {}).get(suite) or {}).get(name)
    if isinstance(entry, dict) and isinstance(entry.get("seconds"), (int, float)):
        return entry["seconds"], True
    return (budget.get("suites") or {}).get(suite, {}).get(cap_key), False


def _over(seconds: float, limit: float | None, recorded: bool, tolerance: float) -> bool:
    return limit is not None and seconds > (limit * tolerance if recorded else limit)


def check(budget: dict, suite: str, tests: dict[str, float], exempt: dict[str, str] | None = None,
          loaded: bool = False) -> list[dict]:
    """The tests (and, for MCP, the files) over their budget, the costliest first. A test in `exempt`
    (not_judged) counts only with an entry of its own, in its file's sum too unless the file has one;
    `loaded` (a shard that ran such tests) gives the caps the entries' tolerance."""
    tolerance = float(budget.get("tolerance", 1.5))
    exempt = exempt or {}
    found = []
    judged: dict[str, float] = {}
    for name, seconds in tests.items():
        limit, recorded = _limit(budget, "tests", suite, name, "test_cap")
        if name in exempt and not recorded:
            continue
        judged[name] = seconds
        if _over(seconds, limit, recorded or loaded, tolerance):
            found.append({"kind": "test", "name": name, "seconds": round(seconds, 1), "budget": limit})
    if suite == "mcp":
        files: dict[str, float] = {}
        counted: dict[str, float] = {}
        for name, seconds in tests.items():
            file = name.split("::")[0]
            files[file] = files.get(file, 0.0) + seconds
            if name in judged:
                counted[file] = counted.get(file, 0.0) + seconds
        for name, seconds in files.items():
            limit, recorded = _limit(budget, "files", suite, name, "file_cap")
            if not recorded and name not in counted:
                continue
            seconds = seconds if recorded else counted[name]
            if _over(seconds, limit, recorded or loaded, tolerance):
                found.append({"kind": "file", "name": name, "seconds": round(seconds, 1), "budget": limit})
    return sorted(found, key=lambda f: -f["seconds"])


def check_totals(budget: dict, lanes: list[dict]) -> list[dict]:
    """Each suite's total over the complete runs among `lanes` ({suite, seconds, complete})"""
    tolerance = float(budget.get("total_tolerance", budget.get("tolerance", 1.5)))
    totals: dict[str, float] = {}
    incomplete = {lane["suite"] for lane in lanes if not lane.get("complete")}
    for lane in lanes:
        if lane.get("complete") and lane["suite"] not in incomplete:
            totals[lane["suite"]] = totals.get(lane["suite"], 0) + lane["seconds"]
    found = []
    for suite, seconds in sorted(totals.items()):
        limit = (budget.get("suites") or {}).get(suite, {}).get("total")
        if isinstance(limit, (int, float)) and seconds > limit * tolerance:
            found.append({"kind": "total", "name": suite, "seconds": seconds, "budget": limit})
    return found


def complete_run(command: str) -> bool:
    """A lane command that runs its whole suite: no gtest filter, no MCP selection (UNIT_SHARD and HTMLUI_SHARD halves add up)"""
    return "--gtest_filter" not in command and "mcp_shard" not in command and "mcp-tests" not in command


def _not_judged_counts(tests: dict[str, float], exempt: dict[str, str]) -> dict[str, dict]:
    counts: dict[str, dict] = {}
    for key in (*NOT_JUDGED, HEAP_CHECK, HEAP_NO_ENTRY):
        names = [name for name, why in exempt.items() if why == key]
        if names:
            counts[key] = {"tests": len(names), "seconds": int(round(sum(tests[name] for name in names)))}
    return counts


def judge(budget: dict, suite: str, tests: dict[str, float], files: list[Path],
          tests_dir: Path | None = None) -> tuple[list[dict], dict[str, str]]:
    """check's findings and the tests that took no cap ({test: NOT_JUDGED key, HEAP_CHECK or HEAP_NO_ENTRY}).
    On a shard whose record says heap checks were on only a nightly-only test with an entry of its own is
    judged, against that entry."""
    if suite != "mcp":
        return check(budget, suite, tests), {}
    exempt = not_judged(tests, tests_dir)
    if heap_checked(files):
        tolerance = float(budget.get("tolerance", 1.5))
        found, heap = [], {}
        for name, seconds in tests.items():
            limit, recorded = _limit(budget, "tests", suite, name, "test_cap")
            if name not in exempt:
                heap[name] = HEAP_CHECK
            elif not recorded:
                heap[name] = HEAP_NO_ENTRY
            elif _over(seconds, limit, True, tolerance):
                found.append({"kind": "test", "name": name, "seconds": round(seconds, 1), "budget": limit})
        return sorted(found, key=lambda f: -f["seconds"]), heap
    return check(budget, suite, tests, exempt, loaded=bool(exempt)), exempt


def lane_summary(lane: str, files: list[Path], command: str, budget: dict | None = None,
                 tests_dir: Path | None = None) -> dict | None:
    suite = suite_of(lane)
    if suite is None:
        return None
    budget = budget if budget is not None else load_budget()
    tests = measure(files)
    over, exempt = judge(budget, suite, tests, files, tests_dir)
    summary = {"suite": suite, "seconds": int(round(sum(tests.values()))), "complete": complete_run(command) and suite != "mcp",
               "over": over[:SHOWN]}
    if exempt:
        summary["not_judged"] = _not_judged_counts(tests, exempt)
    return summary


def _allow_command(finding: dict, suite: str) -> str:
    flag = {"file": " --file", "total": " --total"}.get(finding["kind"], "")
    seconds = int(math.ceil(finding["seconds"]))
    return f"python3 tools/ci/time_budget.py allow {suite} {shlex.quote(finding['name'])} {seconds} --reason '<why it must cost this>'{flag}"


def render(findings: list[dict], suite: str) -> list[str]:
    """Markdown lines: each finding, and the two ways out"""
    if not findings:
        return []
    lines = []
    for f in findings:
        what = {"test": "test", "file": "MCP file", "total": "suite total"}[f["kind"]]
        lines.append(f"- {what} `{f['name']}`: {f['seconds']:.0f} s, budget {f['budget']:.0f} s")
    lines.append(f"Make it cheaper (docs/testing.md, \"Writing load-robust tests\"), or raise its budget with a reason: "
                 f"`{_allow_command(findings[0], suite)}`")
    return lines


def render_not_judged(counts: dict[str, dict]) -> str:
    """The line that says what took no cap, and why ({NOT_JUDGED key, HEAP_CHECK or HEAP_NO_ENTRY: {tests, seconds}},
    lanes added up)"""
    def count(key: str) -> str:
        return f"{counts[key]['tests']} tests ({counts[key]['seconds']:,.0f} s)"

    groups = [f"{count(key)} of shards with {why}" for key, why in ((HEAP_CHECK, HEAP_CHECK_WHY), (HEAP_NO_ENTRY, HEAP_NO_ENTRY_WHY))
              if counts.get(key, {}).get("tests")]
    parts = [f"{count(key)} {why}" for key, why in NOT_JUDGED.items() if counts.get(key, {}).get("tests")]
    if parts:
        groups.append(" and ".join(parts) + ". PR and merge-queue shards never run them; an entry in "
                      "`tools/ci/time-budget.json` budgets one. The shards that ran them judged their other tests "
                      "with `tolerance` on the caps too")
    return "Not judged against the caps: " + "; ".join(groups) + "." if groups else ""


def _write(budget: dict, path: Path) -> None:
    tmp = path.with_suffix(".json.tmp")
    tmp.write_text(json.dumps(budget, indent=1, ensure_ascii=False, sort_keys=False) + "\n", encoding="utf-8")
    os.replace(tmp, path)


def main(argv: list[str] | None = None) -> int:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--budget", type=Path, default=BUDGET_FILE)
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="cmd", required=True)
    for name in ("check", "ratchet"):
        p = sub.add_parser(name, parents=[common])
        p.add_argument("--lane", required=True)
        p.add_argument("files", nargs="+", type=Path)
    p = sub.add_parser("allow", parents=[common])
    p.add_argument("suite")
    p.add_argument("name")
    p.add_argument("seconds", type=float)
    p.add_argument("--reason", required=True)
    p.add_argument("--file", action="store_true", help="an MCP file's budget")
    p.add_argument("--total", action="store_true", help="the suite's total")
    args = parser.parse_args(argv)
    budget = load_budget(args.budget)
    if args.cmd == "allow":
        if not args.reason.strip():
            print("time_budget: a budget needs its reason", file=sys.stderr)
            return 2
        seconds = int(math.ceil(args.seconds))
        if args.total:
            budget.setdefault("suites", {}).setdefault(args.suite, {})["total"] = seconds
        else:
            section = "files" if args.file else "tests"
            budget.setdefault(section, {}).setdefault(args.suite, {})[args.name] = {"seconds": seconds, "reason": args.reason.strip()}
        _write(budget, args.budget)
        return 0
    suite = suite_of(args.lane)
    if suite is None:
        print(f"time_budget: lane {args.lane} has no budget (a sanitizer or platform lane)", file=sys.stderr)
        return 2
    tests = measure(args.files)
    if args.cmd == "check":
        findings, exempt = judge(budget, suite, tests, args.files)
        print("\n".join(render(findings, suite)) or f"time_budget: {len(tests) - len(exempt)} {suite} tests within budget")
        if exempt:
            print(render_not_judged(_not_judged_counts(tests, exempt)))
        return 1 if findings else 0
    cap = budget["suites"][suite]["test_cap"]
    entries = (budget.get("tests") or {}).get(suite, {})
    for name in list(entries):
        if name in tests and tests[name] * 2 <= entries[name]["seconds"]:
            lowered = int(math.ceil(tests[name] * 1.25))
            if lowered <= cap:
                del entries[name]
                print(f"time_budget: {name} fits the cap of {cap} s now: entry dropped")
            else:
                print(f"time_budget: {name}: {entries[name]['seconds']} s -> {lowered} s")
                entries[name]["seconds"] = lowered
    _write(budget, args.budget)
    return 0


if __name__ == "__main__":
    sys.exit(main())
