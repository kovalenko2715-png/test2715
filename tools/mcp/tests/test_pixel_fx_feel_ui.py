"""S48 R42 (docs/specs/S48-pixel-fx.md AC24, the game-feel rows): editor screenshots of the Inspector with Hit
Stop Exempt (Add Component > Pixel Art), the Camera Shaker's Pixel Snap and Tick Rate, and the Pose Frame Rate
combo on an Animation Player (Smooth, then 12 fps). The rows are text cells find_ui_item does not list, so the
screenshots are the evidence (written to $JASPER_EVIDENCE_DIR when set); the values are checked by
test_hit_stop.py and test_camera_shake.py."""

from __future__ import annotations

import os
from pathlib import Path

from harness import Editor
from ui_input import Ui

CI = True
EDITOR = {"xvfb": "harness", "create": True, "name": "Pixel FX Feel"}

S: dict = {}


async def keep_shot(ed: Editor, name: str) -> None:
    folder = os.environ.get("JASPER_EVIDENCE_DIR")
    if folder:
        Path(folder).mkdir(parents=True, exist_ok=True)
        await ed.screenshot("editor", path=Path(folder) / f"{name}.png")


async def test_shaker_rows(ed: Editor):
    scene = (await ed.call("create_scene", name="Feel", type="2D"))["scene"]["id"]
    S["scene"] = scene
    cam = (await ed.call("create_entity", scene=scene, type="camera", name="Pixel Camera"))["entity_id"]
    await ed.call("add_component", scene=scene, entity=cam, component="camerashaker")
    hero = (await ed.call("create_entity", scene=scene, name="Hero"))["entity_id"]
    await ed.call("add_component", scene=scene, entity=hero, component="hitstopexempt")
    await ed.call("add_component", scene=scene, entity=hero, component="animationplayer")
    S.update(cam=cam, hero=hero)
    await ed.call("select_scene", scene=scene)
    ui = Ui(ed)
    await ed.call("select_entities", scene=S["scene"], entities=[S["cam"]])
    await ed.call("focus_window", window="inspector")
    await ui.frames()
    # the rows sit low in the component: scrolled into view, so the screenshot shows them
    await ui.reveal("##input_float_tickRate", "Inspector")
    await ui.reveal("##checkbox_pixelSnap", "Inspector")
    await keep_shot(ed, "s48-camera-shaker-pixel-rows")


async def test_hit_stop_exempt_and_pose_frame_rate(ed: Editor):
    ui = Ui(ed)
    await ed.call("select_entities", scene=S["scene"], entities=[S["hero"]])
    await ed.call("focus_window", window="inspector")
    await ui.frames()
    await keep_shot(ed, "s48-hit-stop-exempt-pose-frame-rate")
    await ed.call("set_properties", scene=S["scene"], entity=S["hero"], values={"animationplayer": {"poseFrameRate": 12}})
    got = await ed.call("get_entity", scene=S["scene"], entity=S["hero"], components=["animationplayer"], properties=["poseFrameRate"])
    ed.check_eq(got["components"]["animationplayer"]["poseFrameRate"], 12, "the selected frame rate")
    await keep_shot(ed, "s48-pose-frame-rate-12")
