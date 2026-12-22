"""Window > Audio > Captures and the Game view's banner, driven like a human (docs/specs/S35-agent-audio.md R30, R31; AC15):
it lists the sessions, shows the lanes and the listen banner, Enter plays a moment (a preview voice; the session list does
not change), Escape stops. Real X input in the harness's Xvfb; set $JASPER_SHOTS_DIR to capture screenshots.
"""

import os
import shutil
from pathlib import Path

import ui_input
from audio_refs import capture_sessions, write_tone
from harness import Editor

EDITOR = {"xvfb": "harness", "create": True, "name": "Captures", "ui_probe": True}
CI = True
TIMEOUT = 900

STATE = {}


async def keep_shot(ed: Editor, name: str) -> None:
    if not os.environ.get("JASPER_SHOTS_DIR"):
        return
    folder = Path(os.environ["JASPER_SHOTS_DIR"]) / "s35-captures-shots"
    folder.mkdir(parents=True, exist_ok=True)
    await ed.screenshot(view="editor", path=folder / f"{name}.png", max_width=0)


async def test_banner_while_capturing(ed: Editor):
    if not shutil.which("xdotool"):
        ed.fail("xdotool is needed for this real-input UI test (the linux image has it)")
    write_tone(ed.project / "sounds/tone.wav", seconds=2.0, frequency=800.0, rate=48000)
    await ed.call("sync_files")
    await ed.call("tool_groups", enable=["audio"])
    scene = (await ed.call("create_scene", name="Tone", type="2D", path="scenes/Tone.scene"))["scene"]["id"]
    await ed.call("create_entity", scene=scene, name="Source", type="audio_source")
    await ed.call("set_properties", scene=scene, entity="Source", values={"audiosource": {"filename": "sounds/tone.wav", "state": "playing"}})
    await ed.call("save_scene", scene=scene)
    STATE["scene"] = scene

    await ed.call("play", action="start", scene=STATE["scene"], fixed_fps=60)
    ui = ui_input.for_editor(ed)
    await ui.wait_probe("game.capturingAudio", notches=0)
    await keep_shot(ed, "banner")
    await ed.call("run_command", id="window.audioCaptures")
    await ed.call("wait", frames=60)
    ed.check(any(name.startswith("audioCaptures.session.") for name in ed.ui_items()), f"it opened: {sorted(ed.ui_items())[:20]}")
    await ed.call("play", action="stop")
    await ui.frames()
    ed.check(not ui_input.probe_drawn(ed, "game.capturingAudio"), "the banner goes with the capture")


async def test_lists_the_session_shows_the_lanes_and_plays_a_moment(ed: Editor):
    sessions = capture_sessions(ed.project)
    ed.check_eq(len(sessions), 1, f"{sessions}")
    await ed.call("audio_session", action="check", session=sessions[0].name)
    # once the check's findings are drawn, the lanes are in view whole without scrolling: the
    # findings go in a region of their own under the lanes (main's layout put them above, and they
    # pushed the lanes past the window's bottom edge). The findings' rows are scrolled into that
    # region's view before they are used (a clipped item is no UIProbe item)
    ui = ui_input.for_editor(ed)
    await ui.wait_probe("audioCaptures.verdict", frames=600, notches=0)
    await ui.wait_probe("audioCaptures.timeline", notches=0)
    await keep_shot(ed, "captures-lanes")
    await ui.wait_probe("audioCaptures.session." + sessions[0].name)
    await ui.wait_probe("audioCaptures.listenBanner")
    await ui.wait_probe("audioCaptures.moment.2")
    await keep_shot(ed, "captures")

    ui.focus()
    # The timeline can finish rendering and move the listen rows below it.
    await ui.wait_probe("audioCaptures.moment.0", hover=True)
    await ui.click()
    await ui.wait_probe("audioCaptures.previewPlaying", frames=600)
    await keep_shot(ed, "moment-playing")
    await ui.key("Escape")
    await ui.frames(10)
    ed.check(not ui_input.probe_drawn(ed, "audioCaptures.previewPlaying"), "Escape stops it")
    await ui.key("Down")
    await ui.key("Return")
    await ui.wait_probe("audioCaptures.previewPlaying", frames=600)
    await ui.key("Escape")
    await ui.frames(5)
    ed.check_eq(capture_sessions(ed.project), sessions, "a moment is not a capture")
