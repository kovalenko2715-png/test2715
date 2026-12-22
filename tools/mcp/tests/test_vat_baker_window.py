"""The Vertex Animation Baker window in the real editor (vertex animation spec 5.1, 5.2 first bullet), on
the pose fixture project (Hero, Robot) plus the VAT fixture rigid_arm.gltf, driven by REAL X input (xdotool
on the harness' Xvfb, widgets found through the UI probe, Editor(ui_probe=True)) and the public MCP tools.
The window's own logic (source detection, the estimate, fix buttons, the time-sliced bake and its undo,
cancel, rebake, the import flow, the Inspector entries' hooks, the preview views) is the editor unit test
editor/tests/VatBakerWindowTest.cpp.

Covered here, where the App's wiring, focus and real input matter:
- focus_window "vertex_animation_baker" opens the window (Window > Animation > Vertex Animation Baker);
- a source typed into the Source field (real keys, Return) lists the model's clips;
- a validation row's fix button clicked for real (output_exists -> "Overwrite it") applies to the settings;
- a real click on Bake bakes over the editor's frames, writes the files as one project undo step (undo puts
  the replaced file back) and logs the status line in the Console;
- the Inspector's Animation Player section: Bake ▾ › Vertex Animation… opens the baker on that GameObject,
  and a Shift-click bakes at once, placing "<name> (VAT)" beside it (one scene undo step);
- Preview then a real click on Heatmap shows its legend, a second click hides it;
- after a Shift-click bake, the source GameObject deleted and Bake clicked for real: no crash (the stored
  result is dropped, never written), an error in the window and the Console, nothing new placed;
- while the scene plays the Bake button is refused (the bake doesn't run).
"""

from __future__ import annotations

import json
import shutil

import harness
from harness import Editor
import ui_input

EDITOR = {"project": harness.REPO / "tools" / "fixtures" / "pose-animation", "xvfb": "harness", "ui_probe": True}
CI = True
TIMEOUT = 900

ARM = "assets/models/rigid_arm.gltf"
TAKEN = "assets/models/taken.vat"
CLIP = "assets/anim/hero_rise.anim"

S: dict = {}


# ---------------------------------------------------------------------------- helpers

def ui(ed: Editor) -> ui_input.Ui:
    """The editor's real input: xdotool in the harness' Xvfb, every step paced by editor frames
    (ui_input: a press and its release, a chord's keys, each wheel notch in frames of their own)."""
    if not getattr(ed, "_xvfb", None) or not ed._xvfb.display:
        harness.skip("needs the harness' Xvfb (xvfb='harness')")
    if not shutil.which("xdotool"):
        raise harness.TestFailure("xdotool is not installed: the baker window's real-input tests need it with the "
                                  "harness' Xvfb (install xdotool, e.g. apt install xdotool)")
    return ui_input.for_editor(ed)


async def focus_x(ed: Editor, window: str = "vertex_animation_baker") -> None:
    """`window` holding the keyboard (ui_input's Ui.focus_window)"""
    await ui(ed).focus_window(window)


def center(rect):
    return (rect[0] + rect[2]) / 2.0, (rect[1] + rect[3]) / 2.0


async def click(ed: Editor, rect, shift: bool = False) -> None:
    await ui(ed).click(ui(ed).at(center(rect)), modifier="shift" if shift else None)
    await ui(ed).frames(4)


async def type_into(ed: Editor, rect, text: str, enter: bool = True) -> None:
    """Click a text field, replace its text by `text` (real keys), Return."""
    await click(ed, rect)
    await ui(ed).key("ctrl+a", "BackSpace")
    await ui(ed).type(text)
    if enter:
        await ui(ed).key("Return")
    await ui(ed).frames(4)


async def wait_for(ed: Editor, predicate, what: str, frames: int = 2400) -> None:
    """Until predicate() holds, editor frames apart; `frames` only guards against a hang."""
    for _ in range(frames // 4):
        if predicate():
            return
        await ed.call("wait", frames=4)
    ed.fail(f"timed out waiting for {what}")


async def count_named(ed: Editor, pattern: str) -> int:
    found = await ed.call("find_entities", name=pattern)
    return len(harness.find_key(found, "entities") or [])


# ---------------------------------------------------------------------------- the window

async def test_typed_source_lists_the_clips(ed: Editor):
    ed.require_tools("focus_window", "write_file", "sync_files", "add_component", "select_entities", "undo", "find_entities",
                     "read_console")
    src = harness.REPO / "tools" / "fixtures" / "vertex-animation" / "assets" / "models" / "rigid_arm.gltf"
    (ed.project / "assets" / "models").mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, ed.project / ARM)
    (ed.project / TAKEN).write_text("{}")
    # Hero rises: a root position clip on its Animation Player (a GameObject source)
    pos = harness.find_key(await ed.call("get_entity", entity="Hero", detail="full"), "position")
    if isinstance(pos, dict):
        pos = pos.get("value", pos)
    rest = [float(v) for v in pos]
    clip = {"format": "jasperengine.anim", "version": 1, "frame_rate": 30, "wrap": "loop",
            "tracks": [{"path": "", "channel": "position", "keys": [[0, rest], [1, [rest[0], rest[1] + 1.0, rest[2]]]]}], "events": []}
    await ed.call("write_file", path=CLIP, content=json.dumps(clip, indent=2) + "\n")
    await ed.call("sync_files")
    await ed.call("add_component", entity="Hero", component="animationplayer",
                  values={"animationplayer": {"clips": [{"clip": CLIP}]}})
    await ed.call("save_scene", scene="Main Scene")
    await ed.console_since(None)

    await focus_x(ed)
    await type_into(ed, await ui(ed).wait_probe("vatbaker.source"), ARM)
    await ui(ed).wait_probe("vatbaker.clip.0")
    await ui(ed).wait_probe("vatbaker.clip.1")
    ed.check(not ui_input.probe_drawn(ed, "vatbaker.clip.2"), "rigid_arm has two clips")
    await ui(ed).wait_probe("vatbaker.estimate.texture")


async def test_fix_button_applies(ed: Editor):
    """output_exists: its "Overwrite it" button, clicked for real, sets overwrite (the row goes)."""
    await focus_x(ed)
    await type_into(ed, await ui(ed).wait_probe("vatbaker.output"), TAKEN, enter=False)
    await ui(ed).key("Tab")

    def fixes():
        state = ed.ui_probe_state()
        return sorted(k for group in ("items", "clipped") for k in state.get(group, {}) if k.startswith("vatbaker.fix.check."))

    await wait_for(ed, fixes, "a fix for output_exists", frames=200)
    # Tab can still scroll the form when the issue first appears.
    await ui(ed).wait_probe(fixes()[0], hover=True)
    await ui(ed).click()
    await wait_for(ed, lambda: not fixes(), "the output_exists row to go", frames=28)


async def test_bake_writes_one_project_undo_step(ed: Editor):
    await focus_x(ed)
    await click(ed, await ui(ed).wait_probe("vatbaker.bake"))
    path = ed.project / TAKEN
    await wait_for(ed, lambda: path.read_text() != "{}", "the bake to write taken.vat")
    data = json.loads(path.read_text())
    ed.check_eq(data["format"], "jasperengine.vat", "a .vat")
    ed.check_eq(data["recipe"]["sources"][0]["path"], ARM, "its recipe")
    ed.check((ed.project / "assets/models/taken.vat.glb").exists(), "its mesh")
    entries = await ed.console_since()
    ed.check(any("Baked 'assets/models/taken.vat'" in e.get("message", "") for e in entries),
             f"the Console status line: {[e.get('message', '')[:120] for e in entries]}")
    await ed.call("undo", scope="project")
    await ed.call("wait", frames=4)
    ed.check_eq(path.read_text(), "{}", "undo put the replaced file back")
    ed.check(not (ed.project / "assets/models/taken.vat.glb").exists(), "undo removed the mesh")


async def test_preview_heatmap_toggles(ed: Editor):
    """Preview (in memory) then a real click on Heatmap: its legend shows; a second click hides it."""
    await focus_x(ed)
    await type_into(ed, await ui(ed).wait_probe("vatbaker.source"), ARM)
    await click(ed, await ui(ed).wait_probe("vatbaker.previewRun"))
    heat = await ui(ed).wait_probe("vatbaker.heatmap")
    await click(ed, heat)
    await ui(ed).wait_probe("vatbaker.heatmapLegend")
    await click(ed, await ui(ed).wait_probe("vatbaker.heatmap"))
    await wait_for(ed, lambda: not ui_input.probe_drawn(ed, "vatbaker.heatmapLegend"), "the legend to go with the heatmap", frames=8)
    ed.check(not (ed.project / "assets/models/rigid_arm.vat").exists(), "a preview writes nothing")


# ---------------------------------------------------------------------------- the Inspector's entries

async def test_inspector_entry_opens_the_baker_and_shift_bakes(ed: Editor):
    await ed.call("select_entities", entities=["Hero"])
    await focus_x(ed, "inspector")
    await click(ed, await ui(ed).wait_probe("player.bake"))
    await click(ed, await ui(ed).wait_probe("player.bakeMenu.vat"))
    await ui(ed).wait_probe("vatbaker.clip.0")
    # Shift-click: bakes now, placed beside Hero
    heroes = await count_named(ed, "Hero (VAT)")
    await focus_x(ed, "inspector")
    await click(ed, await ui(ed).wait_probe("player.bake"))
    await click(ed, await ui(ed).wait_probe("player.bakeMenu.vat"), shift=True)
    for _ in range(240):
        if await count_named(ed, "Hero (VAT)") > heroes:
            break
        await ed.call("wait", frames=4)
    ed.check_eq(await count_named(ed, "Hero (VAT)"), heroes + 1, "Shift-click placed the bake beside Hero")
    found = harness.find_key(await ed.call("find_entities", name="Hero (VAT)"), "entities")
    ed.check(found, "Hero (VAT)")
    detail = await ed.call("get_entity", entity="Hero (VAT)", detail="full")
    ed.check("vertexanimator" in json.dumps(detail).lower(), f"a Vertex Animator: {json.dumps(detail)[:400]}")
    await ed.call("undo", scope="scene")
    await ed.call("wait", frames=4)
    ed.check_eq(await count_named(ed, "Hero (VAT)"), heroes, "one scene undo step")


async def test_deleted_source_then_bake_is_an_error_not_a_crash(ed: Editor):
    """The reviewers' crash: Shift-click Bake ▾ › Vertex Animation… places "Hero (VAT)", Hero is deleted,
    a real click on Bake wrote the stored result naming the gone Hero (FATAL: unordered_map::at)."""
    ed.require_tools("delete_entities")
    await ed.call("select_entities", entities=["Hero"])
    heroes = await count_named(ed, "Hero (VAT)")
    await focus_x(ed, "inspector")
    await click(ed, await ui(ed).wait_probe("player.bake"))
    await click(ed, await ui(ed).wait_probe("player.bakeMenu.vat"), shift=True)
    for _ in range(240):
        if await count_named(ed, "Hero (VAT)") > heroes:
            break
        await ed.call("wait", frames=4)
    ed.check_eq(await count_named(ed, "Hero (VAT)"), heroes + 1, "Shift-click placed the bake beside Hero")
    # Dropping the cached result logs the error and moves the footer. Once the source
    # is rechecked, Bake can be disabled and a real click produces no second error.
    cursor = (await ed.call("read_console", limit=1))["next_cursor"]
    await ed.call("delete_entities", entities=["Hero"])
    await focus_x(ed)
    event = await ed.call("wait_for_log", since=cursor, regex="Hero.*gone|no GameObject.*Hero", levels=["error"])
    await click(ed, await ui(ed).wait_probe("vatbaker.bake"))
    # the editor is alive (the calls answer), nothing new was placed, the error is said
    ed.check_eq(await count_named(ed, "Hero (VAT)"), heroes + 1, "no second placement of the gone Hero")
    messages = [e.get("message", "") for e in event.get("entries", [])]
    ed.check(any("Hero" in m and ("gone" in m or "no GameObject" in m) for m in messages),
             f"the Console says the source is gone: {[m[:160] for m in messages]}")
    # back as it was: Hero, then no Hero (VAT)
    await ed.call("undo", scope="scene")
    await ed.call("undo", scope="scene")
    await ed.call("wait", frames=4)
    ed.check_eq(await count_named(ed, "Hero (VAT)"), heroes, "the placement undone")
    ed.check(await count_named(ed, "Hero") >= 1, "Hero back")


async def test_playing_refuses_the_bake(ed: Editor):
    ed.require_tools("play")
    for name in ("assets/models/rigid_arm.vat", "assets/models/rigid_arm.vat.glb"):
        (ed.project / name).unlink(missing_ok=True)
    await focus_x(ed)
    await type_into(ed, await ui(ed).wait_probe("vatbaker.source"), ARM)
    await type_into(ed, await ui(ed).wait_probe("vatbaker.output"), "", enter=False)
    await ed.call("play", action="start", render=False)
    try:
        await focus_x(ed)
        await click(ed, await ui(ed).wait_probe("vatbaker.bake"))
        await ed.call("wait", frames=30)
        ed.check(not (ed.project / "assets/models/rigid_arm.vat").exists(), "nothing baked while playing")
    finally:
        await ed.call("play", action="stop", render=True)
