"""S42 AC12 (docs/specs/S42-pixel-art-mode.md R1, R25): Pixel Art Mode. With the mode off (the red control)
an imported PNG gets no pixelArt, a new 2D scene has no camera of its own and nothing is logged. With
it on, an added PNG under sprites/ or small with few colours gets pixelArt: true written with its
type, an added photo-like PNG does not, an image the project already had gets nothing from the cook
queue while nothing uses it (S14 R2, Deviations 30: no pixelArt, no inferred settings), a new 2D scene has a Main Camera with a Pixel Perfect Camera, the
import's check logs one Console warning naming a finding, and Play start logs one summary line.
"""

from __future__ import annotations

import ui_input
from harness import Editor
import pngdiff

CI = True
TIMEOUT = 900
EDITOR = {"create": True, "name": "Pixel Art Mode"}


def png(color: tuple[int, int, int]) -> bytes:
    return pngdiff.encode(8, 8, bytes((*color, 255)) * 64)


async def meta_text(ed: Editor, path: str) -> str:
    for _ in range(200):
        meta = ed.project / f"{path}.meta"
        if meta.exists() and "textureImporter" in meta.read_text():
            return meta.read_text()
        await ui_input.frames(ed, 10)
    return (ed.project / f"{path}.meta").read_text() if (ed.project / f"{path}.meta").exists() else ""


async def settled_meta(ed: Editor, path: str) -> str:
    """the meta once the cook queue imported the image again: it writes nothing for an image nothing uses"""
    await ed.call("reimport_textures", paths=[path], wait=True, timeout_s=300)
    meta = ed.project / f"{path}.meta"
    return meta.read_text() if meta.exists() else ""


async def summaries(ed: Editor, since: int, *, wait: bool = True) -> list[str]:
    # Fetch two so the one-summary checks see a duplicate.
    got = await ed.call("wait_for_log" if wait else "read_console", since=since, limit=2, contains="Pixel Art Check:")
    return [e["message"] for e in got.get("entries", []) if e["message"].startswith("Pixel Art Check:")]


async def cursor(ed: Editor) -> int:
    return (await ed.call("read_console", limit=1))["next_cursor"]


async def import_png(ed: Editor, path: str, data: bytes | None = None) -> None:
    (ed.project / path).parent.mkdir(parents=True, exist_ok=True)
    (ed.project / path).write_bytes(data if data is not None else png((200, 40, 40)))
    await ed.call("sync_files", paths=[path], full=False)


def photo() -> bytes:
    """64 x 64, every texel its own colour: no pixel art"""
    return pngdiff.encode(64, 64, b"".join(bytes((x * 4, y * 4, (x * y) % 256, 255)) for y in range(64) for x in range(64)))


def few_colours() -> bytes:
    """32 x 32 in 4 colours: pixel art wherever it lies"""
    colours = [(20, 20, 30), (200, 60, 60), (240, 220, 120), (60, 140, 80)]
    return pngdiff.encode(32, 32, b"".join(bytes((*colours[(x // 8 + y // 8) % 4], 255)) for y in range(32) for x in range(32)))


async def test_mode_off_does_nothing(ed: Editor):
    await ed.call("get_project_summary")
    since = await cursor(ed)
    await import_png(ed, "sprites/off.png")
    text = await settled_meta(ed, "sprites/off.png")
    ed.check("pixelArt" not in text, f"the mode off writes no pixelArt: {text}")
    made = await ed.call("create_scene", name="Off", type="2D")
    tree = await ed.call("get_scene_tree", scene=made["scene"]["id"], format="json")
    ed.check("Main Camera" not in str(tree), "no camera added with the mode off")
    await ui_input.frames(ed, 120)
    ed.check_eq(await summaries(ed, since, wait=False), [], "nothing logged with the mode off")


async def test_mode_on(ed: Editor):
    # an image the project has before the mode is on
    await import_png(ed, "art/before.png")
    before = await settled_meta(ed, "art/before.png")
    # the mode alone: the project keeps its letterbox canvas, so pixel_art_mode warns
    await ed.call("set_project_settings", values={"pixel_art.enabled": True})
    since = await cursor(ed)
    await import_png(ed, "sprites/on.png")
    text = await meta_text(ed, "sprites/on.png")
    ed.check("pixelArt: true" in text and "type: sprite" in text, f"the first import writes pixelArt: true: {text}")
    made = await ed.call("create_scene", name="On", type="2D", path="scenes/On")
    scene = made["scene"]["id"]
    camera = await ed.call("get_entity", scene=scene, entity="Main Camera")
    ed.check("pixelperfectcamera" in camera["components"], f"a new 2D scene has a Pixel Perfect Camera: {list(camera['components'])}")
    await ed.call("save_scene", scene=scene)
    lines = await summaries(ed, since)
    ed.check_eq(len(lines), 1, f"one Console line for the import batch: {lines}")
    ed.check(lines and ("FAIL" in lines[0] or "WARN" in lines[0]) and " - " in lines[0], f"it names a finding: {lines}")

    since = await cursor(ed)
    await ed.call("play", action="start", scene=scene)
    try:
        lines = await summaries(ed, since)
        ed.check_eq(len(lines), 1, f"Play start logs one summary line: {lines}")
    finally:
        await ed.call("play", action="stop")

    # R1 for an image nothing uses yet: few colours anywhere is pixel art, a photo is not
    await import_png(ed, "art/small.png", few_colours())
    text = await meta_text(ed, "art/small.png")
    ed.check("pixelArt: true" in text, f"a small image of 4 colours imports as pixel art: {text}")
    await import_png(ed, "backgrounds/photo.png", photo())
    text = await settled_meta(ed, "backgrounds/photo.png")
    ed.check("pixelArt" not in text, f"a photo-like image keeps the usual import: {text}")
    # the image the project had, its import settings gone and imported again: nothing uses it, so the
    # cook queue writes nothing (S14 Deviations 30), no pixelArt either
    guid = next(line for line in before.splitlines() if line.startswith("guid:"))
    (ed.project / "art" / "before.png.meta").write_text(guid + "\n")
    await ed.call("sync_files", paths=["art/before.png.meta"], full=False)
    text = await settled_meta(ed, "art/before.png")
    ed.check("textureImporter" not in text and "pixelArt" not in text, f"an unused image the project had keeps its meta: {text}")
    await ed.call("set_project_settings", values={"pixel_art.enabled": False})
