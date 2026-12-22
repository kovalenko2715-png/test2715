# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT

"""A Visual Effect in the Project window and the Inspector (docs/specs/VFX-visual-effects.md R59-R61; AC55), driven like a
person (xdotool in the harness's Xvfb, aimed where ui_probe says a control is drawn now):

- Assets > Create > Visual Effect writes a .vfx that loads with no problem; the Project window lists it and the .vfx
  files of its folder get their thumbnails;
- a double click on a .vfx opens the Visual Effect Designer on it;
- the Inspector's asset page shows Duration, Loop and Seed; its preview scrubs, and Reroll changes the preview alone:
  the file, the effect's Seed and the undo histories stay;
- the Visual Effect component's test strip plays and scrubs the instance in the Scene without entering Play, and the
  component's values are as authored afterwards.

Runs in one new empty project; tests run in order and share the editor.
"""

from __future__ import annotations

from pathlib import Path

import pngdiff
import ui_input
from harness import Editor

CI = True
EDITOR = {"create": True, "name": "Visual Effect Inspector", "xvfb": "harness", "ui_probe": True}
TIMEOUT = 900

FOLDER = "vfxui"
INSPECTED = f"{FOLDER}/Inspected.vfx"
STARTER = "slash/moon_arc_cut"

S: dict = {}


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        return S
    S.clear()
    S["ed"] = ed
    S["ui"] = ui_input.for_editor(ed)
    await ed.call("tool_groups", enable=["vfx", "editor_ux"])
    made = await ed.call("create_scene", name="VfxInspector", type="3D", path="scenes/VfxInspector")
    S["scene"] = made["scene"]["id"]
    await ed.call("select_scene", scene=S["scene"])
    await ed.call("edit_vfx", path=INSPECTED, create={"from": STARTER})
    return S


async def steps(ed: Editor, scope: str = "project") -> int:
    return len((await ed.call("get_undo_history", scope=scope, limit=500))["entries"])


async def lua(ed: Editor, code: str) -> list:
    return (await ed.call("eval_lua", code=code, allow_edit_mode=True))["values"]


def thumbnails(ed: Editor) -> set[str]:
    thumbs = ed.project / ".jasperengine" / "thumbs"
    return {p.name for p in thumbs.glob("*")} if thumbs.exists() else set()


async def project_entry(ed: Editor, name: str) -> list[float]:
    """The Project window's entry `name` (probe project.file.<name>), with the effect's folder shown"""
    await ed.call("focus_window", window="project")
    rect = await ed.ui_rect("project.file." + name, timeout=20.0)
    ed.check(rect is not None, f"the Project window lists {name}: {sorted(k for k in ed.ui_items() if k.startswith('project.file.'))}")
    return rect


def centre(ui: ui_input.Ui, rect: list[float]) -> tuple[int, int]:
    return ui.at(rect, ((rect[2] - rect[0]) / 2, (rect[3] - rect[1]) / 2))


async def stage_image(ed: Editor, ui: ui_input.Ui):
    """The Inspector preview's pixels (probe vfx.stage) once two shots in a row agree (it renders when it is ready)"""
    last = None
    for _ in range(20):
        await ui.frames(4)
        rect = ed.ui_items().get("vfx.stage")
        if not rect:
            continue
        shot = pngdiff.decode(await ed.screenshot("editor", focus=False, max_width=0))
        x0, y0, x1, y1 = (int(round(v)) for v in rect)
        image = pngdiff.crop(shot, x0 + 2, y0 + 2, x1 - x0 - 4, y1 - y0 - 4)
        if last is not None and image[2] == last[2]:
            return image
        last = image
    ed.check(last is not None, f"the preview is drawn: {sorted(ed.ui_items())[:40]}")
    return last


async def test_create_lists_and_thumbnails_a_visual_effect(ed: Editor):
    """AC55: Assets > Create > Visual Effect in the folder the Project window shows; the new file loads clean; the
    folder's .vfx files are listed and get their thumbnails"""
    await setup(ed)
    before = thumbnails(ed)
    await ed.call("edit_bookmarks", action="add", ref=INSPECTED)
    await ed.call("edit_bookmarks", action="navigate", ref=INSPECTED)
    await ed.call("focus_window", window="project")
    await ed.call("run_command", id="assets.createVisualEffect")
    await ed.call("respond_dialog", choice="cancel")  # keep the name it was made with
    created = sorted((ed.project / FOLDER).glob("New Visual Effect*.vfx"))
    ed.check(created, f"Create > Visual Effect writes a .vfx in {FOLDER}: {sorted(p.name for p in (ed.project / FOLDER).iterdir())}")
    S["created"] = created[0]
    rel = created[0].relative_to(ed.project).as_posix()
    got = await ed.call("get_vfx", path=rel)
    ed.check_eq(got["problems"], [], "the new effect loads with no problem")
    ed.check_eq(got["layers"], [], "and starts empty")

    await project_entry(ed, created[0].name)
    await project_entry(ed, Path(INSPECTED).name)
    made = set()
    for _ in range(120):
        made = thumbnails(ed) - before
        if made:
            break
        await ui_input.frames(ed, 4)
    ed.check(made, "the folder's Visual Effects get their thumbnails (the Project window's thumbnail files)")


async def test_double_click_opens_the_designer(ed: Editor):
    """AC55 (R59): a double click on a .vfx opens the Visual Effect Designer on it"""
    s = await setup(ed)
    ui = s["ui"]
    entry = await project_entry(ed, Path(INSPECTED).name)
    designer = {}

    async def opened() -> bool:
        nonlocal designer
        designer = (await ed.call("editor_status"))["ui"]["vfx_designer"]
        return bool(designer.get("open") and designer.get("path") == INSPECTED)

    ed.check(await ui.double_click(centre(ui, entry), until=opened, effect_frames=60), f"the Designer opens on the effect: {designer}")
    # its stage would draw a second vfx.stage: back to the Default layout, which closes it
    await ed.call("edit_layout_presets", action="apply", name="Default")
    for _ in range(3):
        status = await ed.call("editor_status")
    ed.check(not status["ui"]["vfx_designer"]["open"], "the Default layout closes the Designer")


async def test_asset_page_scrubs_and_rerolls_the_preview_only(ed: Editor):
    """AC55 (R60): Duration, Loop and Seed rows; the scrub slider moves the preview; Reroll gives the preview another
    seed while the file, the effect's Seed and the undo histories stay as they were"""
    s = await setup(ed)
    ui = s["ui"]
    entry = await project_entry(ed, Path(INSPECTED).name)
    await ui.click(centre(ui, entry))
    await ed.call("focus_window", window="inspector")
    for probe in ("asset.vfx.duration", "asset.vfx.loop", "asset.vfx.seed", "asset.vfx.preview.scrub", "asset.vfx.preview.reroll"):
        ed.check(await ed.ui_rect(probe, timeout=20.0), f"the asset page draws {probe}")

    # the slider spans the run (a one-shot's last particle included): the sparks live just after the impact marker
    doc = await ed.call("get_vfx", path=INSPECTED)
    run_end = doc["duration"] if doc["loop"] else max(doc["duration"], doc["timing"]["span"])
    sparks = next(r for r in doc["timing"]["rows"] if r["type"] == "particles")
    busy = min(0.95, (sparks["start"] + 0.06) / run_end)
    scrub = ed.ui_items()["asset.vfx.preview.scrub"]
    width, height = scrub[2] - scrub[0], scrub[3] - scrub[1]
    await ui.click(ui.at(scrub, (width * 0.02, height / 2)))
    early = await stage_image(ed, ui)
    await ui.click(ui.at(scrub, (width * busy, height / 2)))
    lively = await stage_image(ed, ui)
    ed.check(early[2] != lively[2], "scrubbing moves the preview")

    held = (ed.project / INSPECTED).read_bytes()
    seed = doc["seed"]
    project_steps, timeline_steps = await steps(ed), await steps(ed, "timeline")
    reroll = ed.ui_items()["asset.vfx.preview.reroll"]
    await ui.click(centre(ui, reroll))
    rerolled = await stage_image(ed, ui)
    ed.check(rerolled[2] != lively[2], "Reroll shows the effect with another preview seed")
    ed.check((ed.project / INSPECTED).read_bytes() == held, "Reroll writes nothing")
    ed.check_eq((await ed.call("get_vfx", path=INSPECTED))["seed"], seed, "the effect's Seed is unchanged")
    ed.check_eq(await steps(ed), project_steps, "Reroll makes no project undo step")
    ed.check_eq(await steps(ed, "timeline"), timeline_steps, "nor any on the undo timeline")


async def strip_buttons(ed: Editor) -> dict:
    items = (await ed.call("find_ui_item", label="##vfx_strip", window="Inspector"))["items"]
    return {("Stop" if "Stop" in item["label"] else "Play"): item for item in items if item.get("visible", True)}


async def instance_time(ed: Editor) -> float:
    return (await lua(ed, "return object('FxStrip'):getVisualEffect().time"))[0]


async def test_component_strip_plays_and_scrubs_without_play(ed: Editor):
    """AC55 (R61): the Visual Effect component's test strip plays the instance in the Scene and scrubs it, all in
    Edit mode; the component's values are as authored afterwards and no undo step is made"""
    s = await setup(ed)
    ui = s["ui"]
    host = (await ed.call("create_entity", scene=s["scene"], name="FxStrip"))["entity_id"]
    await ed.call("add_component", scene=s["scene"], entity=host, component="visualeffect",
                  values={"visualeffect": {"effect": INSPECTED, "playOnAwake": False}})
    await ed.call("select_entities", scene=s["scene"], entities=[host])
    await ed.call("focus_window", window="inspector")
    authored = await ed.call("get_entity", scene=s["scene"], entity=host, detail="yaml")
    scene_steps = await steps(ed, "scene")
    slider = await ui.reveal("##vfx_strip_time", "Inspector")
    buttons = await strip_buttons(ed)
    ed.check("Play" in buttons and "Stop" in buttons, f"the strip draws Play and Stop: {list(buttons)}")

    await ui.click(ui.centre(buttons["Play"]["rect"]))
    first = await instance_time(ed)
    later = first
    for _ in range(30):
        await ui.frames(4)
        later = await instance_time(ed)
        if later > first:
            break
    ed.check(later > first, f"Play advances the instance: {first} -> {later}")
    ed.check_eq((await ed.call("editor_status"))["playing"], False, "without entering Play")

    rect = slider["rect"]
    await ui.click(ui.at(rect, (rect["width"] * 0.5, rect["height"] / 2)))
    held = await instance_time(ed)
    await ui.frames(8)
    duration = (await lua(ed, "return object('FxStrip'):getVisualEffect().duration"))[0]
    ed.check(0.0 < held < duration, f"the scrub shows a time inside the clip: {held} of {duration}")
    ed.check_eq(await instance_time(ed), held, "a scrubbed instance holds its time")

    await ui.click(ui.centre((await strip_buttons(ed))["Stop"]["rect"]))
    await ui.frames(4)
    ed.check_eq(await ed.call("get_entity", scene=s["scene"], entity=host, detail="yaml"), authored,
                "the component's values are as authored")
    ed.check_eq(await steps(ed, "scene"), scene_steps, "the strip makes no undo step")
    ed.check_eq((await ed.call("editor_status"))["playing"], False, "still in Edit mode")
