"""Dynamic resolution wiring (docs/specs/S13-post-fx.md R8, R9, R16, AC17): in Play the controller drives
the main camera's render scale from the frame cost. set_post_processing_debug feeds it a GPU time:
40 ms at a 60 fps target (after 5 ms) reaches the min scale within 2 s, 5 ms returns it to the max within 10 s;
force_render_scale 0.5 pins the scale the uber pass's source is drawn at (frame stats: the bloom chain's
prefilter, a quarter of that source, halves).
Edit mode never changes the scale, and Play's end releases the pins. Off by default."""

from __future__ import annotations

import os
import re

from harness import Editor

# read at editor start: this file runs in its own process
os.environ["JASPERENGINE_READY_SIGNAL"] = "1"
os.environ["JASPERENGINE_FRAME_STATS"] = "all"

CI = True
EDITOR = {"create": True, "name": "Dynamic Resolution"}
TIMEOUT = 900

# the bloom chain's prefilter target is a quarter of the uber pass's source (the scene at the applied scale)
PREFILTER = re.compile(r"Frame stats \(frame \d+\): .*pass list: .*?bloom prefilter (\d+)x(\d+)")


async def status(ed: Editor, sid: int) -> dict:
    return await ed.call("get_post_processing_status", scene=sid)


async def wait_for(ed: Editor, sid: int, what: str, ok, seconds: float) -> tuple[dict, float]:
    # In this unscaled game with variable frames, Play and the renderer both
    # cap each frame at 0.25 s. Use the session clock, including frames between calls.
    start = (await ed.call("get_play_state"))["time"]["game_time"]
    elapsed = 0.0
    got = await status(ed, sid)
    while not ok(got) and elapsed < seconds:
        tick = await ed.call("wait", game_seconds=0.05, console_limit=0)
        advanced = tick["time"]["game_time"] - start
        ed.check(advanced > elapsed, f"{what}: Play stopped advancing ({tick['reason']})")
        elapsed = advanced
        got = await status(ed, sid)
    ed.check(ok(got), f"{what} within {seconds} s (after {elapsed:.2f} s of game time): "
                      f"scene {got['scene_id']}, playing {got['playing']}, {got['dynamic_resolution']}")
    return got, elapsed


async def wait_status(ed: Editor, sid: int, what: str, ok, frames: int = 300) -> dict:
    # The renderer applies new settings once their uber variant is built. That build runs in the
    # background for several frames; the cap only guards against a hang.
    got = await status(ed, sid)
    for _ in range(frames):
        if ok(got):
            return got
        await ed.call("wait", frames=1)
        got = await status(ed, sid)
    ed.check(ok(got), f"{what} within {frames} frames: {got}")
    return got


def source_sizes(ed: Editor, start: int) -> list[tuple[int, int]]:
    log = ed.scratch.root / "editor.log"
    lines = log.read_text(errors="replace").splitlines()[start:] if log.exists() else []
    return [(int(m.group(1)), int(m.group(2))) for m in (PREFILTER.search(line) for line in lines) if m]


def log_length(ed: Editor) -> int:
    log = ed.scratch.root / "editor.log"
    return len(log.read_text(errors="replace").splitlines()) if log.exists() else 0


async def test_dynamic_resolution_in_play(ed: Editor):
    ed.require_tools("configure_game_view", "focus_window", "create_entity", "set_scene_settings", "play", "wait", "get_post_processing_status",
                     "set_post_processing_debug")
    # the new project's own scene (selected): Play runs it
    listed = await ed.call("list_scenes")
    sid = listed["selected_scene_id"]
    await ed.call("create_entity", scene=sid, name="Ball", type="sphere")
    # a camera of its own, at the Scene view's start pose (no-camera spec)
    await ed.call("create_entity", scene=sid, type="camera", name="Main Camera", position=[10, 4, 10], select=False,
                  values={"camera": {"target": [0, 0, 0], "near": 0.3, "far": 4000}})

    # off by default: nothing runs, the settings' scale applies
    got = await status(ed, sid)
    ed.check_eq(got["dynamic_resolution"]["enabled"], False)
    ed.check_eq(got["render_scale_applied"], 1.0)

    await ed.call("set_scene_settings", scene=sid, settings={"post_processing": {
        "dynamic_resolution_enabled": True, "dynamic_resolution_min_scale": 0.6, "dynamic_resolution_target_fps": 60,
        "bloom_enabled": True}})
    got = await status(ed, sid)
    ed.check(got["uber"] is True and "Bloom" in got["uber_features"], f"the uber pass at scale 1: {got['uber_features']}")

    # edit mode: never runs, never changes the scale (a pin is held for Play)
    await ed.call("set_post_processing_debug", scene=sid, fake_gpu_ms=40)
    def edit_mode(s):
        return s["dynamic_resolution"]["running"] is False and s["dynamic_resolution"]["idle"] == "edit mode" and \
            s["render_scale_applied"] == 1.0
    await wait_status(ed, sid, "edit mode at scale 1", edit_mode)
    for _ in range(5):
        await ed.call("wait", frames=2)
        got = await status(ed, sid)
        ed.check(edit_mode(got), f"edit mode keeps scale 1: {got['dynamic_resolution']}")
    await ed.call("set_post_processing_debug", scene=sid, fake_gpu_ms=None)

    # the game draws in the Game view (the frame's own view while playing)
    await ed.call("configure_game_view", aspect="16:9", scale=1, maximize_on_play=True)
    await ed.call("play", action="start", scene=sid)
    await ed.call("focus_window", window="game")
    try:
        got, _ = await wait_for(ed, sid, "running", lambda s: s["dynamic_resolution"]["running"], 5)
        ed.check_eq(got["dynamic_resolution"]["max_scale"], 1.0)
        ed.check(abs(got["dynamic_resolution"]["target_ms"] - 1000 / 60) < 0.01, f"target {got['dynamic_resolution']}")

        # from the max held a second (a light GPU, 5 ms), whatever this machine's own GPU time did to the
        # scale since Play began: the step below starts from the same place everywhere
        await ed.call("set_post_processing_debug", scene=sid, fake_gpu_ms=5)
        await wait_for(ed, sid, "max scale before the heavy GPU", lambda s: abs(s["dynamic_resolution"]["scale"] - 1.0) < 1e-3, 10.0)
        await ed.call("wait", game_seconds=1.0, console_limit=0)

        # a heavy GPU (40 ms at a 16.7 ms target): the GPU law drops to the min scale fast and stays there,
        # still over the target. (A pinned time ignores the scale, which the response fit would read as a
        # dead lever once the scale had stood at enough positions; a new pin drops what the laws learned,
        # and the emergency drop takes two changes, too few positions for that verdict.)
        await ed.call("set_post_processing_debug", scene=sid, fake_gpu_ms=40)
        got, elapsed = await wait_for(ed, sid, "min scale, saturated",
                                      lambda s: abs(s["dynamic_resolution"]["scale"] - 0.6) < 1e-3 and s["dynamic_resolution"]["saturated_low"],
                                      2.0)
        ed.check_eq(got["dynamic_resolution"]["source"], "gpu")
        ed.check(got["dynamic_resolution"]["ineffective"] is False, f"the scale is not judged useless: {got['dynamic_resolution']}")
        print(f"40 ms: min scale after {elapsed:.2f} s, {got['dynamic_resolution']['accepted_changes']} changes")

        # a light GPU (5 ms): back to the max, slowly
        await ed.call("set_post_processing_debug", scene=sid, fake_gpu_ms=5)
        got, elapsed = await wait_for(ed, sid, "max scale",
                                      lambda s: abs(s["dynamic_resolution"]["scale"] - 1.0) < 1e-3, 10.0)
        print(f"5 ms: max scale after {elapsed:.2f} s, {got['dynamic_resolution']['accepted_changes']} changes")
        ed.check(got["dynamic_resolution"]["accepted_changes"] <= 30, f"rare changes: {got['dynamic_resolution']}")

        # a pinned scale: the uber pass's source is drawn at half the size
        # (pinned at 1 first: with the GPU timer the controller's GPU law follows the software
        # device's real GPU time, over the 16.7 ms target)
        await ed.call("set_post_processing_debug", scene=sid, fake_gpu_ms=None, force_render_scale=1.0)
        await ed.call("wait", frames=10)
        start = log_length(ed)
        full = source_sizes(ed, start - 400 if start > 400 else 0)
        await ed.call("set_post_processing_debug", scene=sid, force_render_scale=0.5)
        # The override is immediate. The pass log below waits for the rendered result.
        got = await status(ed, sid)
        ed.check_eq(got["render_scale_applied"], 0.5)
        ed.check(got["dynamic_resolution"]["overridden"] is True, "pinned")
        # A log batch drained after the pin can still contain full-size frames.
        for _ in range(120):
            half = source_sizes(ed, start)[-5:]
            if not full or (half and half[-1] != full[-1]):
                break
            await ed.call("wait", frames=10)
        ed.check(full and half, f"frame stats show the bloom prefilter ({len(full)}, {len(half)} lines)")
        if full and half:
            (fw, fh), (hw, hh) = full[-1], half[-1]
            ed.check(abs(hw - fw / 2) <= 1 and abs(hh - fh / 2) <= 1, f"the uber source halves (its quarter: {fw}x{fh} -> {hw}x{hh})")
    finally:
        await ed.call("play", action="stop")

    # stopped: the pins are released, edit mode draws at the settings' scale
    # The first edit-mode render clears the pins.
    await wait_status(ed, sid, "Play's end releases the pins",
                      lambda s: s["dynamic_resolution"]["idle"] == "edit mode" and s["render_scale_applied"] == 1.0 and
                      s["dynamic_resolution"]["overridden"] is False and s["debug"]["force_render_scale"] is None and
                      s["debug"]["fake_gpu_ms"] is None)

    # a pin needs a number or null
    await ed.check_error("set_post_processing_debug", scene=sid, force_render_scale=0.25, contains="0.5")
    await ed.check_error("set_post_processing_debug", scene=sid, fake_gpu_ms="fast", contains="number")
