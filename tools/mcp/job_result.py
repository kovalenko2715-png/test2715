"""Follow a tool's running job without issuing the operation a second time."""

import os

import ui_input
from harness import CallResult, Editor, ToolError


async def job_reply(ed: Editor, job_id: str) -> CallResult:
    """Keep the original job's images as well as its structured result."""
    # get_job runs on the editor thread. Pace status reads with the editor's frame
    # barrier, which also works during a build or with Play paused.
    for update in range(3601):
        if update:
            await ui_input.frames(ed)
        reply = await ed.call_raw("get_job", {"job_id": job_id, "log_lines": 10})
        if reply.is_error:
            raise ToolError("get_job", reply.text, reply)
        if reply.structured["status"] not in ("running", "pending"):
            return reply
    ed.fail(f"job {job_id} did not finish in 3600 editor updates: {reply.structured}")


async def wait_job(ed: Editor, job: dict) -> dict:
    if job["status"] in ("running", "pending"):
        return (await job_reply(ed, job["job_id"])).structured
    return job


async def wait_build(ed: Editor, job: dict, cursor: int) -> dict:
    """Follow a compile from its pre-build console cursor through staging and the manifest."""
    if job["status"] not in ("running", "pending"):
        return job
    # Cancelled builds can finish silently. Follow the same receipt on each quiet
    # interval, bounded by the existing build budget even if the editor still responds.
    interval = 5
    budget = int(os.environ.get("JASPER_BUILD_TIMEOUT", "7200"))
    for _ in range((budget + interval - 1) // interval):
        event = await ed.call("wait_for_log", since=cursor, regex="Build (completed|failed):", timeout_ms=1000 * interval)
        if not event["timed_out"]:
            # The export line can precede staging and the final manifest.
            return await wait_job(ed, job)
        cursor = event["next_cursor"]
        job = await ed.call("get_job", job_id=job["job_id"], log_lines=10)
        if job["status"] not in ("running", "pending"):
            return job
    ed.fail(f"build {job['job_id']} never finished: {job}")
