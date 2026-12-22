#!/usr/bin/env python3
"""Tests of tools/ci/scheduled_guard.py (python3 -I tools/ci/test_scheduled_guard.py), against a stand-in gh on PATH
that serves a workflow's runs and a run's jobs from a scratch directory: a scheduled run skips itself when a dispatch
or a scheduled run that did not skip itself was created in the window, never for another event, and goes ahead on an
API error. And the wiring of nightly.yml, mcp-timings-refit.yml and images.yml: the guard runs first, with
`actions: read`, and when it says skip every other job is skipped, whatever its `if`.
"""

from __future__ import annotations

import datetime as dt
import io
import json
import os
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
import scheduled_guard as sg  # noqa: E402

# state/runs.json: the workflow's runs; state/jobs/<run>.json: a run's jobs; state/fail: every call fails
FAKE_GH = r"""#!/usr/bin/env python3
import json, os, sys
S = os.environ["FAKE_STATE"]
with open(os.path.join(S, "calls.log"), "a") as f:
    f.write(json.dumps(sys.argv[1:]) + "\n")
if os.path.exists(os.path.join(S, "fail")):
    sys.exit("HTTP 502: Bad Gateway")
path = next(a for a in sys.argv[2:] if a.startswith("repos/"))
if "/actions/workflows/" in path:
    print(open(os.path.join(S, "runs.json")).read())
elif "/jobs?" in path:
    run = path.split("/actions/runs/")[1].split("/")[0]
    print(open(os.path.join(S, "jobs", run + ".json")).read())
else:
    sys.exit("fake gh: unhandled " + " ".join(sys.argv[1:]))
"""

SELF = 900
NOW = dt.datetime(2025, 6, 2, 15, 30, tzinfo=dt.timezone.utc)


def ago(hours: float) -> str:
    return (NOW - dt.timedelta(hours=hours)).strftime("%Y-%m-%dT%H:%M:%SZ")


def run(run_id: int, event: str, hours_ago: float = 1) -> dict:
    return {"id": run_id, "event": event, "created_at": ago(hours_ago),
            "html_url": f"https://github.com/o/r/actions/runs/{run_id}"}


def jobs(marker: str) -> dict:
    """A run's jobs, its guard's marker step concluded `marker` (success: the run skipped itself)."""
    return {"jobs": [{"name": "Skip a late scheduled run", "steps": [
        {"name": "Skip a late scheduled run", "conclusion": "success"},
        {"name": sg.MARKER, "conclusion": marker}]}, {"name": "Refit", "steps": []}]}


class GuardTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="scheduled-guard-test-"))
        (self.tmp / "bin").mkdir()
        gh = self.tmp / "bin" / "gh"
        gh.write_text(FAKE_GH)
        gh.chmod(0o755)
        self.state = self.tmp / "state"
        (self.state / "jobs").mkdir(parents=True)
        self.output = self.tmp / "output"
        self.summary = self.tmp / "summary"

    def tearDown(self):
        import shutil
        shutil.rmtree(self.tmp, ignore_errors=True)

    def guard(self, runs: list[dict], event: str = "schedule", hours: int = 20) -> str:
        (self.state / "runs.json").write_text(json.dumps({"total_count": len(runs), "workflow_runs": runs}))
        environ = dict(os.environ, PATH=f"{self.tmp / 'bin'}:{os.environ['PATH']}", FAKE_STATE=str(self.state),
                       GITHUB_EVENT_NAME=event, GITHUB_REPOSITORY="o/r", GITHUB_RUN_ID=str(SELF),
                       GITHUB_WORKFLOW_REF="o/r/.github/workflows/nightly.yml@refs/heads/main",
                       GITHUB_OUTPUT=str(self.output), GITHUB_STEP_SUMMARY=str(self.summary))
        with patch.dict(os.environ, environ), patch.object(sg.dt, "datetime", wraps=dt.datetime) as clock:
            clock.now.return_value = NOW
            with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()) as errors:
                self.assertEqual(sg.main(["--window-hours", str(hours)]), 0, errors.getvalue())
        return errors.getvalue()

    def skip(self) -> str:
        return self.output.read_text()

    def calls(self) -> list[list[str]]:
        log = self.state / "calls.log"
        return [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []

    def test_a_dispatch_in_the_window_skips_the_scheduled_run(self):
        self.guard([run(SELF, "schedule", 0), run(42, "schedule", 15), run(41, "workflow_dispatch", 10)])
        self.assertEqual(self.skip(), "skip=true\n")
        summary = self.summary.read_text()
        self.assertIn("Skipped: nightly.yml already ran on main in the last 20 h", summary)
        self.assertIn("[41](https://github.com/o/r/actions/runs/41) (workflow_dispatch", summary)
        # this workflow's runs on main since the window's start, and no run's jobs: a dispatch counts as it is
        (call,) = self.calls()
        self.assertEqual(call[:4], ["api", "-X", "GET", "repos/o/r/actions/workflows/nightly.yml/runs"])
        self.assertIn("branch=main", call)
        self.assertIn("created=>=2025-06-01T19:30:00Z", call)

    def test_alone_in_the_window_it_goes_ahead(self):
        self.guard([run(SELF, "schedule", 0)])
        self.assertEqual(self.skip(), "skip=false\n")
        self.assertIn("no other run of nightly.yml on main since", self.summary.read_text())

    def test_a_scheduled_run_counts_unless_it_skipped_itself(self):
        (self.state / "jobs" / "42.json").write_text(json.dumps(jobs("skipped")))
        self.guard([run(SELF, "schedule", 0), run(42, "schedule", 15)])
        self.assertEqual(self.skip(), "skip=true\n")
        # one that skipped itself stood in for no run: it does not count
        self.output.unlink()
        (self.state / "jobs" / "42.json").write_text(json.dumps(jobs("success")))
        self.guard([run(SELF, "schedule", 0), run(42, "schedule", 15)])
        self.assertEqual(self.skip(), "skip=false\n")
        self.assertIn(["api", "repos/o/r/actions/runs/42/jobs?filter=latest&per_page=100"], self.calls())

    def test_other_events_do_not_count(self):
        # A mistaken job lookup must succeed. An API error would also make the scheduled run go ahead.
        for run_id in (43, 44):
            (self.state / "jobs" / f"{run_id}.json").write_text(json.dumps(jobs("skipped")))
        self.guard([run(SELF, "schedule", 0), run(43, "push", 2), run(44, "pull_request", 3)])
        self.assertEqual(self.skip(), "skip=false\n")

    def test_a_dispatch_is_never_skipped(self):
        for event in ("workflow_dispatch", "push"):
            self.output.unlink(missing_ok=True)
            self.guard([run(SELF, event, 0), run(41, "workflow_dispatch", 1), run(42, "schedule", 2)], event=event)
            self.assertEqual(self.skip(), "skip=false\n", event)
        self.assertEqual(self.calls(), [])

    def test_an_api_error_runs_the_workflow(self):
        (self.state / "fail").write_text("")
        errors = self.guard([run(41, "workflow_dispatch", 1)])
        self.assertEqual(self.skip(), "skip=false\n")
        self.assertIn("::warning::scheduled_guard: could not list nightly.yml's runs", errors)
        self.assertIn("HTTP 502", errors)


# --------------------------------------------------------------------------------------- the wiring ---
def job_blocks(workflow: str) -> dict[str, str]:
    """Each job's text, from its key to the next job's."""
    body = workflow[workflow.index("\njobs:\n") + len("\njobs:\n"):]
    starts = [(m.group(1), m.start()) for m in re.finditer(r"^  ([a-z][a-z0-9-]*):\n", body, re.M)]
    return {name: body[start:(starts[i + 1][1] if i + 1 < len(starts) else len(body))]
            for i, (name, start) in enumerate(starts)}


def needs_of(block: str) -> list[str]:
    m = re.search(r"^    needs: (\[[^\]]*\]|\S+)", block, re.M)
    return re.findall(r"[a-z][a-z0-9-]*", m.group(1)) if m else []


def condition(block: str) -> str:
    m = re.search(r"^    if: (>-\n(?:      .*\n)+|.*)", block, re.M)
    return " ".join(m.group(1).replace(">-\n", "").split()) if m else ""


def skipped_on_skip(workflow: str, guard: str) -> set[str]:
    """The jobs a guard that said skip=true leaves skipped, by their `needs` and `if`: one that tests the guard's
    skip; one without always() or !cancelled() (an implicit success()) that needs a skipped job; one that wants a
    skipped job's success; one that wants another guard output, set only by a step the guard skipped; the
    failure report, when nothing it needs ran."""
    blocks = job_blocks(workflow)
    guard_block = blocks[guard]
    unset = set()
    for name, step in re.findall(r"^      ([a-z_]+): \$\{\{ steps\.([a-z_-]+)\.outputs\.", guard_block, re.M):
        step_block = guard_block[guard_block.index(f"id: {step}\n"):]
        step_block = step_block[:step_block.find("\n      - ") if "\n      - " in step_block else None]
        if "if: steps.scheduled.outputs.skip != 'true'" in step_block:
            unset.add(name)
    skipped: set[str] = set()
    while True:
        before = len(skipped)
        for name, block in blocks.items():
            if name == guard or name in skipped:
                continue
            cond, needs = condition(block), needs_of(block)
            if (f"needs.{guard}.outputs.skip != 'true'" in cond
                    or ("always()" not in cond and "!cancelled()" not in cond and set(needs) & skipped)
                    or any(f"needs.{j}.result == 'success'" in cond for j in skipped)
                    or any(f"needs.{guard}.outputs.{o} == '" in cond for o in unset)
                    or ("contains(needs.*.result, 'failure')" in cond and set(needs) <= skipped | {guard})):
                skipped.add(name)
        if len(skipped) == before:
            return skipped


class WiringTest(unittest.TestCase):
    # workflow: (the guard's job, its window)
    WORKFLOWS = {"nightly.yml": ("decide", 20), "mcp-timings-refit.yml": ("scheduled", 20),
                 "images.yml": ("scheduled", 120)}
    # ci.yml's 4h advisory catch-up schedule is self-guarded by plan_lanes.py (--previous-runs: no-op when main did not move)
    SELF_GUARDED = {"ci.yml"}

    def test_every_scheduled_workflow_has_the_guard(self):
        scheduled = {p.name for p in (ROOT / ".github/workflows").glob("*.yml") if "\n  schedule:\n" in p.read_text()}
        self.assertEqual(scheduled - self.SELF_GUARDED, set(self.WORKFLOWS))

    def test_the_guard_runs_on_a_schedule_with_actions_read(self):
        for workflow, (guard, hours) in self.WORKFLOWS.items():
            block = job_blocks((ROOT / ".github/workflows" / workflow).read_text())[guard]
            self.assertIn("github.event_name == 'schedule'", block, workflow)
            self.assertRegex(block, r"permissions:\n      contents: read\n      actions: read", workflow)
            self.assertIn("skip: ${{ steps.scheduled.outputs.skip }}", block, workflow)
            self.assertIn(f"        id: scheduled\n", block, workflow)
            self.assertIn(f"run: python3 tools/ci/scheduled_guard.py --window-hours {hours}\n", block, workflow)
            # the step a run that skipped itself shows (scheduled_guard.py MARKER), by that exact name
            self.assertIn(f'      - name: "{sg.MARKER}"\n        if: steps.scheduled.outputs.skip == \'true\'\n',
                          block, workflow)

    def test_skip_leaves_every_other_job_skipped(self):
        for workflow, (guard, _) in self.WORKFLOWS.items():
            text = (ROOT / ".github/workflows" / workflow).read_text()
            others = set(job_blocks(text)) - {guard}
            self.assertEqual(others - skipped_on_skip(text, guard), set(), workflow)

    def test_the_model_sees_a_job_that_would_run(self):
        # the red control of the test above, kept: a job with always() that does not test the guard runs
        text = (ROOT / ".github/workflows/images.yml").read_text().replace(
            "if: always() && github.event_name != 'push' && needs.scheduled.outputs.skip != 'true'",
            "if: always() && github.event_name != 'push'")
        self.assertEqual(set(job_blocks(text)) - {"scheduled"} - skipped_on_skip(text, "scheduled"), {"prune"})

    def test_the_nightly_publishes_nothing_on_skip(self):
        decide = job_blocks((ROOT / ".github/workflows/nightly.yml").read_text())["decide"]
        compare = decide[decide.index("id: decide\n"):]
        self.assertTrue(compare.startswith("id: decide\n        if: steps.scheduled.outputs.skip != 'true'\n"))
        self.assertLess(decide.index("id: scheduled"), decide.index("id: decide"))


if __name__ == "__main__":
    unittest.main()
