"""Version control (docs/specs/S29-version-control.md R33, AC17): the "vcs" tool group on
tools/fixtures/prefab-runtime committed to a local temp git repository (no remote, no network).

Main Scene.scene's Spawner is edited without a save, diffed semantically (diff_scene source=editor),
reverted to the baseline and undone; then saved, listed by get_vcs_status and committed. The
refusals: commit_files without paths, with a blank message or an unchanged path; revert_files and
sync_remote push/pull without confirm; a path outside the project; an option-like revision.
"""

from __future__ import annotations

import os
import subprocess
from pathlib import Path

import ui_input
from harness import Editor, find_entities, entity_id_of

REPO = Path(__file__).resolve().parents[3]
EDITOR = {"project": REPO / "tools" / "fixtures" / "prefab-runtime"}
CI = True

TOOLS = ("get_vcs_status", "diff_file", "get_vcs_log", "diff_scene", "revert_to_baseline", "lock_files", "unlock_files",
         "commit_files", "revert_files", "sync_remote")
SCENE = "Main Scene.scene"
S: dict = {}


def git(ed: Editor, *args: str) -> str:
    env = dict(os.environ)
    env.update({"HOME": str(ed.scratch.home), "GIT_CONFIG_NOSYSTEM": "1", "GIT_TERMINAL_PROMPT": "0", "LC_ALL": "C"})
    for name in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE"):
        env.pop(name, None)
    done = subprocess.run(["git", *args], cwd=ed.project, env=env, capture_output=True, text=True, timeout=60)
    if done.returncode != 0:
        ed.fail(f"git {' '.join(args)} failed: {done.stderr}")
    return done.stdout


async def setup(ed: Editor) -> dict:
    if S:
        return S
    ed.require_tools(*TOOLS)
    # the project is open once a call is answered; the fixture has no .gitignore, so it gets the
    # editor's *.je-tmp line: "git add -A" must not stat an atomic write's temp as it is renamed away
    await ed.call("editor_status")
    git(ed, "init", "-q")
    git(ed, "config", "user.name", "Agent")
    git(ed, "config", "user.email", "agent@example.com")
    git(ed, "config", "commit.gpgsign", "false")
    ignore = ed.project / ".gitignore"
    lines = ignore.read_text().splitlines() if ignore.exists() else []
    missing = [line for line in (".jasperengine/", "*.je-tmp") if line not in lines]
    if missing:
        with ignore.open("a") as f:
            f.write("\n" + "\n".join(missing) + "\n")
    (ed.project / "notes.txt").write_text("unchanged\n")
    git(ed, "add", "-A")
    git(ed, "commit", "-q", "-m", "initial")
    # the project opened without a repository: a refresh finds it
    status = await ed.call("get_vcs_status", refresh=True)
    ed.check_eq(status.get("state"), "active", f"after git init: {status}")
    ed.check_eq(status.get("provider"), "git", f"{status}")
    await ed.call("open_scene", scene=SCENE)
    found = await ed.call("find_entities", scene="Main Scene", name="Spawner")
    spawner = [e for e in find_entities(found) if e.get("name") == "Spawner"]
    ed.check(spawner, f"Spawner: {found}")
    S["spawner"] = entity_id_of(spawner[0])
    S["commits"] = git(ed, "rev-list", "--count", "HEAD").strip()
    return S


def spawner_diff(diff: dict) -> dict | None:
    for item in diff.get("objects", []):
        if item.get("id") == S["spawner"]:
            return item
    return None


async def test_unsaved_edit_diff_revert_and_undo(ed: Editor):
    await setup(ed)
    await ed.call("set_transform", scene="Main Scene", entity=S["spawner"], position=[9, 8, 7])
    diff = await ed.call("diff_scene", scene="Main Scene", source="editor")
    item = spawner_diff(diff)
    ed.check(item is not None, f"the unsaved edit shows: {diff}")
    paths = [p["path"] for c in item["components"] for p in c["properties"]]
    ed.check_eq(paths, ["transform.position"], f"exactly the edited property: {item}")
    # the saved file has no change yet
    on_disk = await ed.call("diff_scene", scene="Main Scene", source="disk")
    ed.check(spawner_diff(on_disk) is None, f"disk: {on_disk}")

    reverted = await ed.call("revert_to_baseline", scene="Main Scene", entity=S["spawner"], property="transform.position")
    undo_name = (reverted.get("undo") or {}).get("name", "")
    ed.check("Revert transform.position to Baseline" in undo_name, f"{reverted}")
    after = await ed.call("diff_scene", scene="Main Scene")
    ed.check(spawner_diff(after) is None, f"reverted: {after}")
    undone = await ed.call("undo", scope="scene", scene="Main Scene")
    ed.check_eq([u["name"] for u in undone["undone"]], [undo_name], f"one step: {undone}")
    again = await ed.call("diff_scene", scene="Main Scene")
    ed.check(spawner_diff(again) is not None, f"undo brings the edit back: {again}")


async def test_status_lists_the_saved_scene(ed: Editor):
    await setup(ed)
    await ed.call("save_scene", scene="Main Scene")
    status = await ed.call("get_vcs_status", refresh=True)
    entries = {e["path"]: e for e in status["entries"]}
    ed.check(SCENE in entries, f"{SCENE} listed: {status}")
    ed.check_eq(entries[SCENE]["worktree"], "modified", f"{entries[SCENE]}")


async def test_refusals_commit_nothing(ed: Editor):
    await setup(ed)
    await ed.check_error("commit_files", {"message": "no paths"})
    await ed.check_error("commit_files", {"paths": [], "message": "empty paths"})
    await ed.check_error("commit_files", {"paths": [SCENE], "message": "  \n"}, contains="blank")
    await ed.check_error("commit_files", {"paths": ["notes.txt"], "message": "unchanged"}, contains="no changes")
    ed.check_eq(git(ed, "rev-list", "--count", "HEAD").strip(), S["commits"], "nothing was committed")
    await ed.check_error("revert_files", {"paths": [SCENE], "confirm": False}, contains="confirm")
    await ed.check_error("sync_remote", {"action": "push"}, contains="confirm")
    await ed.check_error("sync_remote", {"action": "pull", "confirm": False}, contains="confirm")
    await ed.check_error("lock_files", {"paths": ["../outside"]})
    await ed.check_error("unlock_files", {"paths": []})
    # no remote: nothing to fetch, and nothing waits on a prompt
    fetched = await ed.call_raw("sync_remote", {"action": "fetch", "wait": True, "timeout_seconds": 60})
    ed.check("Fetch" in fetched.text, f"the job answered: {fetched.text[:300]}")
    await ed.check_error("diff_file", {"path": "../outside"})
    await ed.check_error("commit_files", {"paths": ["../outside"], "message": "outside"})
    target = ed.scratch.root / "x"
    await ed.check_error("diff_file", {"path": SCENE, "rev": f"--output={target}"}, contains="not a revision")
    await ed.check_error("diff_scene", {"scene": "Main Scene", "rev": f"--output={target}"}, contains="not a revision")
    # an option-like file name is a path, never an option
    log = await ed.call("get_vcs_log", path="--output=x")
    ed.check_eq(log["entries"], [], f"no history for a file that does not exist: {log}")
    ed.check(not target.exists(), "no option reached git")
    ed.check(git(ed, "status", "--porcelain").strip() != "", "the scene is still modified")


async def test_text_diff_of_the_scene(ed: Editor):
    await setup(ed)
    diff = await ed.call("diff_file", path=SCENE)
    ed.check("--- a/" in diff["diff"] and "+++ b/" in diff["diff"], f"a unified diff: {diff['diff'][:300]}")


async def test_commit_and_log(ed: Editor):
    await setup(ed)
    committed = await ed.call("commit_files", paths=[SCENE], message="Move the spawner")
    revision = committed["revision"]
    ed.check(len(revision) >= 7, f"{committed}")
    ed.check_eq(git(ed, "rev-parse", "HEAD").strip(), revision, "HEAD is the new commit")
    ed.check_eq(git(ed, "show", "--name-only", "--format=", "HEAD").splitlines(), [SCENE], "exactly the scene")
    ed.check_eq(git(ed, "log", "-1", "--format=%B").strip(), "Move the spawner", "the message verbatim")
    log = await ed.call("get_vcs_log", limit=5)
    ed.check_eq(log["entries"][0]["revision"], revision, f"newest first: {log}")
    ed.check_eq(log["entries"][0]["message"], "Move the spawner", f"{log}")
    status = await ed.call("get_vcs_status", refresh=True)
    ed.check(SCENE not in {e["path"] for e in status["entries"]}, f"clean after the commit: {status}")


async def test_detached_and_merge_state(ed: Editor):
    """get_vcs_status names a detached HEAD by its tag and reports a merge left unfinished."""
    await setup(ed)
    branch = git(ed, "rev-parse", "--abbrev-ref", "HEAD").strip()
    git(ed, "tag", "v1")
    git(ed, "checkout", "-q", "--detach", "v1")
    try:
        status = await ed.call("get_vcs_status", refresh=True)
        ed.check_eq(status["branch"].get("detached"), True, f"{status['branch']}")
        ed.check_eq(status["branch"].get("tag"), "v1", f"{status['branch']}")
        ed.check_eq(status["branch"].get("label"), "tag v1", f"{status['branch']}")
    finally:
        git(ed, "checkout", "-q", branch)

    # a merge that stopped on a conflict
    git(ed, "checkout", "-q", "-b", "side")
    (ed.project / "notes.txt").write_text("side\n")
    git(ed, "commit", "-q", "-m", "side", "--", "notes.txt")
    git(ed, "checkout", "-q", branch)
    (ed.project / "notes.txt").write_text("ours\n")
    git(ed, "commit", "-q", "-m", "ours", "--", "notes.txt")
    env = dict(os.environ, HOME=str(ed.scratch.home), GIT_CONFIG_NOSYSTEM="1", LC_ALL="C")
    merged = subprocess.run(["git", "merge", "-q", "side"], cwd=ed.project, env=env, capture_output=True, text=True, timeout=60)
    ed.check(merged.returncode != 0, f"the merge conflicts: {merged.stdout} {merged.stderr}")
    try:
        status = await ed.call("get_vcs_status", refresh=True)
        ed.check_eq(status["branch"].get("operation"), "merge", f"{status['branch']}")
        ed.check(status["branch"]["label"].endswith("| MERGING"), f"{status['branch']}")
        ed.check(status["counts"]["conflicted"] >= 1, f"{status['counts']}")
    finally:
        git(ed, "merge", "--abort")
    status = await ed.call("get_vcs_status", refresh=True)
    ed.check("operation" not in status["branch"], f"the merge is over: {status['branch']}")


async def test_renamed_scene_diffs_against_its_source(ed: Editor):
    """A staged rename compares with the file it came from (its new path is not in HEAD)."""
    await setup(ed)
    text = (ed.project / SCENE).read_text()
    (ed.project / "Level.scene").write_text(text.replace("id: 1\nname: Main Scene\n", "id: 7001\nname: Level\n", 1))
    git(ed, "add", "Level.scene")
    git(ed, "commit", "-q", "-m", "a level", "--", "Level.scene")
    git(ed, "mv", "Level.scene", "Level Moved.scene")
    await ed.call("get_vcs_status", refresh=True)
    diff = await ed.call("diff_scene", scene="Level Moved.scene", source="disk")
    # (the asset guid the editor gives the new path may differ: GameObjects are what must match)
    ed.check((diff.get("added"), diff.get("removed")) == (0, 0), f"the same GameObjects as its source: {diff}")


# ---- lock-on-edit (S29 R12, #990): Main Scene.scene and Second.scene lockable (Git LFS, no lock
# server). Its prompts are about edits already made: they refuse no other edit, the call that made
# the edit says the editor asks and how to answer, and one call over two files asks once.

SECOND = "Second.scene"


async def status_dialog(ed: Editor) -> dict | None:
    return (await ed.call("editor_status")).get("dialog")


async def lockable_scenes(ed: Editor) -> None:
    if S.get("lockable"):
        return
    await setup(ed)
    git(ed, "config", "lfs.url", "http://127.0.0.1:9/repo.git/info/lfs")
    attrs = ed.project / ".gitattributes"
    attrs.write_text((attrs.read_text() if attrs.exists() else "") + "\n*.scene lockable\n")
    text = (ed.project / SCENE).read_text()
    (ed.project / SECOND).write_text(text.replace("id: 1\nname: Main Scene\n", "id: 7002\nname: Second\n", 1))
    await ed.call("save_scene", scene="Main Scene")
    git(ed, "add", "-A")
    git(ed, "commit", "-q", "-m", "lockable scenes")
    status = await ed.call("get_vcs_status", refresh=True)
    ed.check_eq(status.get("locking"), True, f"git-lfs 3.0+ is in the build image: {status}")
    await ed.call("open_scene", scene=SECOND)
    S["lockable"] = True


async def test_lock_prompt_says_so_holds_and_refuses_no_edit(ed: Editor):
    await lockable_scenes(ed)
    moved = await ed.call_raw("set_transform", {"scene": "Main Scene", "entity": S["spawner"], "position": [1, 2, 3]})
    ed.check(not moved.is_error, moved.text)
    nxt = str((moved.structured or {}).get("next", ""))
    for said in (moved.text, nxt):
        ed.check_in('"Lock Main Scene.scene?"', said, "the call that made the edit says the editor asks")
        ed.check_in("edit_without_lock", said, "and how to answer")
    await ui_input.frames(ed)
    prompt = await status_dialog(ed)
    ed.check(prompt and prompt["title"] == "Lock Main Scene.scene?", f"{prompt}")
    ed.check_eq(prompt.get("blocks_edits"), False, f"{prompt}")
    ed.check_in("Lock on Edit", prompt["message"], "the prompt names the preference")

    # an unrelated edit goes on while it is open
    created = await ed.call_raw("create_entity", {"scene": "Main Scene", "name": "WhileAsked", "type": "empty"})
    ed.check(not created.is_error, f"refused by the lock prompt: {created.text}")
    await ui_input.frames(ed)
    still = await status_dialog(ed)
    ed.check(still and still["title"] == "Lock Main Scene.scene?", f"the edit left the prompt open: {still}")
    ed.check_in("undo_the_edit", still.get("disabled_choices", []), "a later edit is on top of the one that asked")
    # Cancel became Undo the Edit: a script still sending cancel is told the choices
    await ed.check_error("respond_dialog", {"choice": "cancel"}, contains="undo_the_edit")

    # every other modal still refuses edits; the prompt comes back once it closes
    await ed.call("run_command", id="assets.prefabs")
    await ui_input.frames(ed)
    other = await status_dialog(ed)
    ed.check(other and other["title"] == "Prefabs", f"{other}")
    await ed.check_error("create_entity", {"scene": "Main Scene", "name": "Refused", "type": "empty"}, contains="Edits are refused")
    await ed.call("respond_dialog", choice="cancel")
    await ui_input.frames(ed)
    again = await status_dialog(ed)
    ed.check(again and again["title"] == "Lock Main Scene.scene?", f"the prompt is back: {again}")

    answered = await ed.call("respond_dialog", choice="edit_without_lock")
    ed.check("dialog" not in answered, f"{answered}")
    # the answer holds: the scene saved and edited again asks nothing
    await ed.call("save_scene", scene="Main Scene")
    moved = await ed.call_raw("set_transform", {"scene": "Main Scene", "entity": S["spawner"], "position": [3, 2, 1]})
    ed.check("Lock Main Scene.scene?" not in moved.text, f"asked again: {moved.text}")
    await ui_input.frames(ed)
    ed.check_eq(await status_dialog(ed), None, "no prompt after the answer")


async def test_one_call_over_two_lockable_files_asks_once(ed: Editor):
    await lockable_scenes(ed)
    await ed.call("save_scene", scene="Main Scene")
    await ed.call("save_scene", scene="Second")
    # a write of the preference forgets the session's answers (Main Scene's edit_without_lock)
    await ed.call("set_project_settings", values={"editor.vcs.lock_on_edit": "ask"})
    result = await ed.batch([("set_transform", {"scene": "Main Scene", "entity": S["spawner"], "position": [5, 5, 5]}),
                             ("create_entity", {"scene": "Second", "name": "Both", "type": "empty"})])
    ed.check_eq(result.get("failed"), 0, f"{result}")
    await ui_input.frames(ed)
    prompt = await status_dialog(ed)
    ed.check(prompt and prompt["title"] == "Lock 2 Files?", f"one prompt for both files: {prompt}")
    for name in (SCENE, SECOND):
        ed.check_in(name, prompt["message"], "it names each file")
    await ed.call("respond_dialog", choice="edit_without_lock")
    await ui_input.frames(ed)
    ed.check_eq(await status_dialog(ed), None, "one answer for both")
    await ed.call("save_scene", scene="Main Scene")
    await ed.call("save_scene", scene="Second")
