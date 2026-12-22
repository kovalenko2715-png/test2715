# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Calls that arrive while a person's scene save runs (agent-authoring): they wait for the save
and then run, saying so (waited_for_save_ms); read-only calls answer at once; past the hold they
fail with the save named. Red before the change: "This tool is not available while a scene is
playing. Stop Play mode first" with nothing playing, and edits refused as "saving before Play".

The background save waits for the harness to release its scratch lock.
JASPER_TEST_SAVE_HOLD_MS shortens the wait for the timeout test."""

import asyncio
import os
import time
from contextlib import contextmanager
from pathlib import Path

from harness import Editor, over_budget

FIXTURE = Path(__file__).resolve().parents[3] / "tools" / "fixtures" / "stochastic-tiling"
CI = True
# A project under the temp directory is a temporary project, whose Ctrl+S asks where to save it:
# the scratch copy is under /tmp, so the editor's temp directory is elsewhere
SAVE_ENV = {"TMPDIR": "/var/tmp", "JASPER_TEST_SCENE_SAVE_DELAY_MS": "until-unlock"}
EDITOR = {"project": str(FIXTURE), "env": SAVE_ENV}


@contextmanager
def hold_save(ed: Editor):
    # Match io::ScopedFileLock. Closing the handle unlocks even if an assertion fails.
    with (ed.scratch.root / "scene-save.lock").open("a+b") as lock:
        if os.name == "nt":
            import msvcrt
            lock.seek(1 << 30)  # the byte past owner text locked by ScopedFileLock on Windows
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


async def edit_during_save(ed: Editor, sid: int, tool: str, **args):
    edit = None
    try:
        with hold_save(ed):
            await ed.call("run_command", id="file.save")
            edit = asyncio.create_task(ed.call_raw(tool, {"scene": sid, **args}))
            # A read-only status goes through the main thread while the edit waits.
            for _ in range(60):
                started = time.monotonic()
                status = await ed.call("editor_status")
                elapsed = time.monotonic() - started
                if status["waiting_calls"] or edit.done():
                    break
            over = over_budget("editor_status during a save", {"read": elapsed}, 2.0)
            ed.check(not over, f"a read-only call answers at once: {over}")
            states = {s["id"]: s.get("play_state") for s in status.get("scenes", [])}
            ed.check_eq(states.get(sid), "saving", f"the scene is saving: {status.get('scenes')}")
            ed.check(status["waiting_calls"] > 0 and not edit.done(), f"{tool} did not wait for the save")
    except BaseException:
        if edit is not None:
            edit.cancel()
            await asyncio.gather(edit, return_exceptions=True)
        raise
    return await edit


async def saved_scene(ed: Editor, name: str) -> int:
    """The fixture's scene, selected and changed, so Ctrl+S saves it in the background"""
    sid = (await ed.call("list_scenes"))["scenes"][0]["id"]
    await ed.call("select_scene", scene=sid)
    await ed.call("create_entity", scene=sid, name=name, type="box")
    return sid


async def test_edits_wait_for_a_save(ed: Editor):
    sid = await saved_scene(ed, "Held")
    made = await edit_during_save(ed, sid, "create_entity", name="DuringSave", type="box")
    ed.check(not made.is_error, f"create_entity waited instead of refusing: {made.text[:300]}")
    ed.check(made.structured.get("waited_for_save_ms", 0) > 0, f"the result says it waited: {made.structured}")
    ed.check_in("Waited", made.text, "and the text says so")
    ed.check("Stop Play mode" not in made.text, made.text)
    moved = await edit_during_save(ed, sid, "set_properties", entity="DuringSave", values={"transform": {"position": [1, 2, 3]}})
    ed.check(not moved.is_error, f"set_properties (allowed while playing) waited too: {moved.text[:300]}")
    ed.check(moved.structured.get("waited_for_save_ms", 0) > 0, f"{moved.structured}")


async def test_the_hold_times_out(ed: Editor):
    async with Editor(str(FIXTURE), name="Save Hold Timeout",
                      env={**SAVE_ENV, "JASPER_TEST_SAVE_HOLD_MS": "1500"}) as short:
        sid = await saved_scene(short, "Slow")
        with hold_save(short):
            await short.call("run_command", id="file.save")
            err = await short.call("create_entity", scene=sid, name="TooLate", type="box", expect_error=True)
        short.check_in("scene save started in the editor is still running", err, "the save is named")
        short.check("Stop Play mode" not in err, err)
