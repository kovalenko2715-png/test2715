#!/usr/bin/env python3
"""Whether a scheduled run skips itself: GitHub's `schedule` is best effort (a nightly fired 10 h late, the next
not at all), so a cron job on the CI host dispatches nightly.yml, mcp-timings-refit.yml and images.yml at their
scheduled times, and their `schedule:` stays as the backup. A scheduled run that comes after a run already
happened would run the whole workflow twice.

    python3 tools/ci/scheduled_guard.py --window-hours <h>

Only a `schedule` event can skip; a dispatch, by that cron job or a person, never does. It skips when another
run of the same workflow on main, a `workflow_dispatch` or a `schedule` one, was created in the last <h> hours;
a scheduled run that skipped itself (its MARKER step succeeded) does not count, so a late schedule never stands
in for the run it skipped. Writes skip=true|false to $GITHUB_OUTPUT and why to $GITHUB_STEP_SUMMARY; the
workflow's other jobs are skipped on skip=true, and the MARKER step says so on the run's page. An API error runs
the workflow (skip=false and a warning): a duplicate run costs time, a missing one a day. docs/testing.md,
"The nightly and releases".
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import subprocess
import sys

# the step a run that skipped itself ran (its `if: steps.scheduled.outputs.skip == 'true'`), the same name in
# every workflow that calls this (tools/ci/test_scheduled_guard.py)
MARKER = "Skipped: another run of this workflow ran"
EVENTS = ("workflow_dispatch", "schedule")


def gh_json(*args: str) -> dict:
    out = subprocess.run(["gh", "api", *args], capture_output=True, text=True, timeout=120)
    if out.returncode != 0:
        raise RuntimeError(f"gh api {' '.join(args)}: {out.stderr.strip() or out.returncode}")
    return json.loads(out.stdout)


def skipped_itself(repo: str, run_id: int) -> bool:
    # one page: a run that skipped itself has one job per job of the workflow, far under 100
    jobs = gh_json(f"repos/{repo}/actions/runs/{run_id}/jobs?filter=latest&per_page=100").get("jobs", [])
    return any(step.get("name") == MARKER and step.get("conclusion") == "success"
               for job in jobs for step in job.get("steps") or [])


def a_run_that_counts(repo: str, workflow: str, run_id: int, since: str) -> dict | None:
    """Another run of the workflow on main created since `since` that counts: a dispatch, else a scheduled run
    that did not skip itself (a dispatch first, so the jobs of a scheduled one are read only when needed)."""
    runs = gh_json("-X", "GET", f"repos/{repo}/actions/workflows/{workflow}/runs", "-f", "branch=main",
                   "-f", f"created=>={since}", "-f", "per_page=100").get("workflow_runs", [])
    others = [run for run in runs if run.get("id") != run_id and run.get("event") in EVENTS]
    others.sort(key=lambda run: run["event"] != "workflow_dispatch")
    return next((run for run in others
                 if run["event"] == "workflow_dispatch" or not skipped_itself(repo, run["id"])), None)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--window-hours", type=int, required=True)
    args = parser.parse_args(argv)
    env = os.environ
    event = env.get("GITHUB_EVENT_NAME", "")
    skip, why = False, f"{event or 'no'} event: this guard skips only a scheduled run"
    if event == "schedule":
        repo, run_id = env["GITHUB_REPOSITORY"], int(env["GITHUB_RUN_ID"])
        # owner/repo/.github/workflows/<file>@<ref>
        workflow = env["GITHUB_WORKFLOW_REF"].split("@")[0].rsplit("/", 1)[-1]
        now = dt.datetime.now(dt.timezone.utc)
        since = (now - dt.timedelta(hours=args.window_hours)).strftime("%Y-%m-%dT%H:%M:%SZ")
        try:
            run = a_run_that_counts(repo, workflow, run_id, since)
        except (RuntimeError, OSError, ValueError, subprocess.TimeoutExpired) as e:
            print(f"::warning::scheduled_guard: could not list {workflow}'s runs ({e}); running", file=sys.stderr)
            run = None
            why = f"could not list {workflow}'s runs, so this scheduled run goes ahead: {e}"
        else:
            why = f"no other run of {workflow} on main since {since}: this scheduled run goes ahead"
        if run:
            skip = True
            why = (f"Skipped: {workflow} already ran on main in the last {args.window_hours} h, run "
                   f"[{run['id']}]({run.get('html_url', '')}) ({run['event']}, created {run.get('created_at', '?')}); "
                   f"this late scheduled run would repeat it")
    print(f"skip={str(skip).lower()}: {why}")
    if env.get("GITHUB_OUTPUT"):
        with open(env["GITHUB_OUTPUT"], "a", encoding="utf-8") as f:
            f.write(f"skip={str(skip).lower()}\n")
    if env.get("GITHUB_STEP_SUMMARY"):
        with open(env["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as f:
            f.write(why + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
