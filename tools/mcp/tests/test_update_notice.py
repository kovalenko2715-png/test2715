"""A newer published nightly (editor/util/UpdateCheck.h): what an agent and the user are told.

An editor that runs as nightly-20261201 (JASPER_UPDATE_CHECK_VERSION) and reads the website's
recorded GET /releases answer (JASPER_UPDATE_CHECK_RESPONSE: no request is made) reports
nightly-20261206 in editor_status (update, next) and draws the notice under the menu bar (the
screenshot goes to $JE_EVIDENCE_DIR, else the scratch directory); Preferences > General > Network >
Check for Updates off takes both away. With JASPER_NO_UPDATE_CHECK=1, which the harness sets for
every other test, the editor never checks: no state file, no update.
"""

import json
import os
from pathlib import Path

import ui_input
from harness import REPO, Editor

CI = True

FIXTURE = REPO / "website" / "src" / "lib" / "__fixtures__" / "releases-2026-12-06.json"
CHECK_ENV = {"JASPER_NO_UPDATE_CHECK": "0", "JASPER_UPDATE_CHECK_VERSION": "nightly-20261201",
             "JASPER_UPDATE_CHECK_RESPONSE": str(FIXTURE)}
EDITOR = {"create": True, "name": "Update Notice CI", "env": CHECK_ENV}

UPDATE = {"current": "nightly-20261201", "latest": "nightly-20261206", "url": "https://jaspergameengine.com/download/",
          "release_notes": "https://github.com/Arakuma-Studio/JasperEngine/releases/tag/nightly-20261206"}


def state_file(ed: Editor) -> Path:
    return ed.scratch.home / ".config" / "jasperengine" / "update_check.json"


async def status_until(ed: Editor, holds, what: str) -> dict:
    for _ in range(120):
        status = await ed.call("editor_status")
        if holds(status):
            return status
        await ed.call("wait", frames=4)
    ed.fail(f"{what}, last update={status.get('update')!r}")


async def test_a_newer_nightly_is_reported_until_the_preference_turns_it_off(ed: Editor):
    status = await status_until(ed, lambda s: "update" in s, "editor_status reports the newer nightly")
    ed.check_eq(status["update"], UPDATE, "the update object")
    ed.check("nightly-20261206" in status.get("next", "") and UPDATE["url"] in status["next"],
             f"next tells the agent what to say: {status.get('next')!r}")
    state = json.loads(state_file(ed).read_text())
    ed.check(state["checked_at"] > 0 and state["latest"] == "nightly-20261206", f"the 24 h state file: {state}")

    evidence = Path(os.environ.get("JE_EVIDENCE_DIR") or ed.scratch.root)
    await ed.call("wait", frames=4)
    await ed.screenshot("editor", path=str(evidence / "update-notice.png"))

    await ed.call("set_project_settings", values={"preferences.network.check_for_updates": False})
    try:
        status = await status_until(ed, lambda s: "update" not in s, "Check for Updates off hides the update")
        ed.check("next" not in status, f"no hint either: {status.get('next')!r}")
        await ed.call("wait", frames=4)
        await ed.screenshot("editor", path=str(evidence / "update-notice-off.png"))
    finally:
        await ed.call("set_project_settings", values={"preferences.network.check_for_updates": True})
    await status_until(ed, lambda s: s.get("update") == UPDATE, "back on, the notice is back")


async def test_the_opt_out_variable_never_checks():
    async with Editor(create=True, name="No Update Check CI", env=dict(CHECK_ENV, JASPER_NO_UPDATE_CHECK="1")) as ed:
        # the enabled editor above writes its state file in the first frames it draws with a project
        await ui_input.frames(ed, 30)
        status = await ed.call("editor_status")
        ed.check("update" not in status and "next" not in status, f"no update: {status.get('update')!r}")
        ed.check(not state_file(ed).exists(), "no check ran: no state file")
