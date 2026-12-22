"""S06 AC23, scripted: the Jobs & Memory panel and Project Settings > Player > Threading, driven
with xdotool in the harness's Xvfb (1600x900, default layout), and a texture load storm.

1. Reserved Frame Workers changed in Project Settings: the panel's gate max follows at once,
   and Ctrl+Z in the panel reverts it.
2. Textures load at once: the Background lane runs at the gate's max (Heavy jobs, as texture
   decodes are, take at most heavy_max = max - 2 of it, R9), and the editor's frames keep their
   pace. The benchmark run (JASPER_TEST_PERF_SLACK) loads AC23's 200 and enforces the pace;
   elsewhere four times the Heavy max (at least 16) saturate the gate as surely, in a fraction
   of the time.

The clicks are real (xdotool), aimed where find_ui_item says the control is drawn now (by its
label, scrolling with the wheel until it is), so a layout change does not move them off target.
Screenshots go to $JE_EVIDENCE_DIR (else the scratch directory).
"""

from __future__ import annotations

import os
import statistics
import struct
import zlib
from pathlib import Path

from harness import Editor, find_key
from ui_input import Ui, wait_for_idle

EDITOR = {"xvfb": "harness", "create": True, "name": "Jobs Memory UI",
          "env": {"JASPER_TEST_REPORT_IDLE": "1"}, "stderr_events": True}
CI = True
TIMEOUT = 900

PROJECT_SETTINGS = "Project Settings##ProjectSettingsModal"

TEXTURES = 200
SIZE = 512


def evidence(ed: Editor) -> Path:
    folder = Path(os.environ.get("JE_EVIDENCE_DIR") or ed.scratch.root)
    folder.mkdir(parents=True, exist_ok=True)
    return folder


async def gate(ed: Editor) -> dict:
    return (await ed.call("get_job_system_stats", window_frames=1))["gate"]


async def test_reserved_frame_workers_from_project_settings(ed: Editor):
    ui = Ui(ed, window_name=".")
    out = evidence(ed)
    stats = await ed.call("get_job_system_stats", window_frames=1)
    workers, before = stats["workers"], stats["gate"]
    await ui.focus_window("jobs_memory")
    await ed.screenshot("editor", path=str(out / "ac23-1-before.png"))

    # Edit > Project Settings..., Player > Threading > Reserved Frame Workers: 3, OK
    await ui.click_item("Edit", window="##MainMenuBar")
    await ui.click_item("Project Settings...")
    ok = await ui.find("OK", window=PROJECT_SETTINGS)
    ed.check(ok is not None, "Project Settings opened (its OK button is drawn)")
    page = ok["window_rect"]
    # Each wheel step already drew the next page. A control below it needs another scroll.
    opened = False
    for _ in range(60):
        item = await ui.find("##ReservedFrameWorkers", window=PROJECT_SETTINGS, frames=2)
        if item:
            await ui.click(ui.centre(item["rect"]))
            break
        if not opened:
            header = await ui.find("Threading", window=PROJECT_SETTINGS, frames=2)
            if header:
                await ui.click(ui.centre(header["rect"]))
                opened = True
                continue
        await ui.wheel(ui.centre(page), 3)
    else:
        ed.fail("Reserved Frame Workers never came into view in Project Settings")
    await ui.click_item("3", window="##Combo")     # the open combo's popup
    await ed.screenshot("editor", path=str(out / "ac23-2-settings.png"))
    await ui.click_item("OK", window=PROJECT_SETTINGS)
    applied = await gate(ed)
    ed.check_eq(applied["reserve"], 3, "Reserved Frame Workers 3 set through the dialog")
    ed.check_eq(applied["max"], max(1, workers - 3), "the gate follows the setting at once")
    settings = await ed.call("get_project_settings", keys=["player.threading.reserved_frame_workers"])
    ed.check_eq(settings["settings"]["player.threading.reserved_frame_workers"], 3, "saved in the project")
    await ed.screenshot("editor", path=str(out / "ac23-3-applied.png"))

    # Ctrl+Z in the panel: the project history's step
    panel = (await ui.focus_window("jobs_memory"))["rect"]
    await ui.click(ui.centre(panel))
    # Ctrl held across frames (ui_input.Ui.key)
    await ui.key("ctrl+z")
    reverted = await gate(ed)
    await ed.screenshot("editor", path=str(out / "ac23-4-undone.png"))
    ed.check_eq((reverted["max"], reverted["reserve"]), (before["max"], before["reserve"]), "Ctrl+Z reverts it")
    print(f"gate max {before['max']} -> {applied['max']} (reserve 3) -> {reverted['max']} after Ctrl+Z")


def noise_png(size: int) -> bytes:
    """A PNG of random pixels: it compresses to nothing less, so decoding it takes real time."""
    rows = b"".join(b"\x00" + os.urandom(size * 4) for _ in range(size))

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows, 1)) + chunk(b"IEND", b"")


async def frame_ms(ed: Editor) -> float:
    rate = (await ed.call("eval_lua", code="return Engine.framerate", allow_edit_mode=True))["values"][0]
    return 1000.0 / rate if rate and rate > 0 else 0.0


async def cooks_done(ed: Editor, paths: list[str]) -> None:
    """the editor's desktop cooks of `paths` ended (cooked, failed or read as they are): what a
    screenshot of the textures waits for. The storm's cooks run after its decodes; on a 4-vCPU
    runner they outlast a screenshot's default wait"""
    # Pending cooks and swaps request redraws until their queue drains. Check the
    # actual paths again on idle, including files the watcher picked up later.
    for attempt in range(len(paths) + 1):
        since = len(ed.stderr_text())
        report = await ed.call("get_texture_cook_report", paths=paths, platforms=["desktop"])
        rows = report["textures"]
        ed.check_eq(sorted(row["path"] for row in rows), sorted(paths), "one cook report per texture")
        pending = [row["path"] for row in rows
                   if row["platforms"]["desktop"]["status"] in ("none", "queued", "cooking")]
        if not pending:
            return
        if attempt == len(paths):
            ed.fail(f"the storm's texture cooks did not end: {len(pending)} still pending, e.g. {pending[:5]}")
        await wait_for_idle(ed, after=since)


async def test_texture_storm_saturates_the_gate_and_keeps_frames(ed: Editor):
    out = evidence(ed)
    slack = float(os.environ.get("JASPER_TEST_PERF_SLACK") or 0)
    # the frame pace needs AC23's 200 decodes; the gate's saturation only a backlog past its Heavy max
    heavy_max = (await ed.call("get_job_system_stats", window_frames=1))["gate"]["heavy_max"]
    textures = TEXTURES if slack > 0 else min(TEXTURES, max(16, 4 * heavy_max))
    folder = ed.project / "assets" / "storm"
    folder.mkdir(parents=True, exist_ok=True)
    paths = []
    for k in range(textures):
        (folder / f"noise{k:03d}.png").write_bytes(noise_png(SIZE))
        paths.append(f"assets/storm/noise{k:03d}.png")
    await ed.call("sync_files")
    made = await ed.call("create_scene", name="Storm", type="3D", path="scenes/Storm")
    scene = made["scene"]["id"]
    created = await ed.batch([("create_entity", {"scene": scene, "type": "box", "name": f"Box{k}",
                                                  "position": [k % 20 * 1.5, 0, k // 20 * 1.5]}) for k in range(textures)])
    ed.check_eq(created["succeeded"], textures, "the storm boxes were created")
    ids = [find_key(r, "entity_id", "id") for r in created["results"]]
    await ed.call("focus_window", window="jobs_memory")

    # the editor's own Background work (thumbnails of the new files) first
    for attempt in range(len(paths) + 1):
        since = len(ed.stderr_text())
        s = await ed.call("get_job_system_stats", window_frames=1)
        if s["asset_jobs"] == 0 and s["lanes"]["Background"]["running"] == 0 and s["lanes"]["Background"]["queued"] == 0:
            break
        if attempt == len(paths):
            ed.fail(f"the editor's own asset work never drained: {s}")
        await wait_for_idle(ed, after=since)
    idle = [await frame_ms(ed) for _ in range(40)]

    ed.check_eq((await ed.call("get_job_system_stats", window_frames=1))["gate"]["heavy_max"], heavy_max, "the gate as the storm was sized")
    probe = "return {Engine.framerate, Jobs.getRunningCount(JobLane.Background), Engine.getQueuedResourceCount()}"
    loads = await ed.batch([("set_properties", {"scene": scene, "entity": eid,
                                                "values": {"mesh": {"submeshes[0].material.baseColorTexture": path}}})
                            for eid, path in zip(ids, paths)])
    ed.check_eq(loads["succeeded"], textures, "all texture loads were requested")
    storm, running = [], []
    # Each edit-mode eval samples the frame and requests the next draw. Keep sampling
    # through the drain, allowing two full gate history windows per decode as a hang guard.
    for _ in range(2 * 120 * textures):
        rate, background, queued = (await ed.call("eval_lua", code=probe, allow_edit_mode=True))["values"][0]
        running.append(background)
        storm.append(1000.0 / rate if rate > 0 else 0.0)
        if queued == 0 and len(running) > 5:
            break
    else:
        ed.fail(f"the storm never drained: {queued} asset jobs left")
    # the gate's own high-water mark over the storm (sampled each frame), also in the panel
    peaks = (await ed.call("get_job_system_stats", window_frames=120))["gate"]
    # the storm's images shown raw until the editor's cooks of them swap in (#1144): a screenshot
    # waits for those, so it is taken once they are done, not raced against them
    await cooks_done(ed, paths)
    await ed.screenshot("editor", path=str(out / "ac23-6-after-storm.png"))
    idle_p95 = sorted(idle)[int(len(idle) * 0.95) - 1]
    storm_p95 = sorted(storm)[int(len(storm) * 0.95) - 1]
    print(f"storm of {textures} textures: {len(storm)} samples; Background running max {max(running)} sampled, gate peak {peaks['peak']} (Heavy {peaks['heavy_peak']} of {heavy_max}); "
          f"frame ms idle median {statistics.median(idle):.1f} p95 {idle_p95:.1f}, "
          f"storm median {statistics.median(storm):.1f} p95 {storm_p95:.1f}")
    ed.check_eq(peaks["heavy_peak"], heavy_max, "the decodes ran at the gate's Heavy max")
    ed.check(peaks["peak"] <= peaks["max"], "never above the gate's max")
    # the reference machine's budget is 33 ms; a software renderer's idle frame may already
    # be slower, so the storm may add at most half of the idle p95 there
    budget = 33.0 if idle_p95 <= 22.0 else idle_p95 * 1.5
    # a wall-clock budget: enforced in the benchmark run (JASPER_TEST_PERF_SLACK, on the
    # benchmark-only server E, docs/testing.md); a shared builder's load alone misses it
    if slack > 0:
        ed.check(storm_p95 <= budget * slack,
                 f"frames during the storm: p95 {storm_p95:.1f} ms (idle {idle_p95:.1f}, budget {budget * slack:.1f})")
    else:
        print(f"     [bench] storm frame p95 {storm_p95:.1f} ms against {budget:.1f} (not enforced: JASPER_TEST_PERF_SLACK unset)")
