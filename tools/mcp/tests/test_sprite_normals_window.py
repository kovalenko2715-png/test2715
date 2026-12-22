"""The Sprite Normal Map window in the real editor (sprite normals Phase 4 spec 9.3), on a fresh project with a
32x32 shaded disk hero.png and a 4-frame 128x32 walk.png (written by a pure-Python PNG writer below), a 2D scene with
the Sprites Hero and Walker and a Light 2D built through MCP, driven by REAL X input (xdotool on the harness' Xvfb,
widgets found through the UI probe, Editor(ui_probe=True)) and the public MCP tools. The window's model (presets,
debounce, save and its undo steps, the GIF animation, the warnings and their fixes, Play, the lit preview) is the
editor unit test editor/tests/SpriteNormalsWindowTest.cpp.

Covered here, where the App's wiring, focus and real input matter:
- focus_window "sprite_normals" opens the window (its Lit view radio drawn);
- the Project window: a real right-click on hero.png > "Generate Normal Map..." opens the window on it, a real click
  on Save writes hero_normal.png, undo {scope: project} removes it;
- the Inspector: a real Shift-click on Hero's Normal Texture wand generates, saves and assigns hero_normal.png (one
  scene undo step: undo {scope: scene} clears the Normal Texture);
- real keys 3 then 1 switch the views (the selected radio's probe), and the editor screenshot is not flat;
- hero.png overwritten on disk then sync_files: the Project window's badge of hero_normal.png turns stale; a real
  right-click > "Regenerate Normal Map" makes it fresh again;
- while the scene plays the wand is disabled: a Shift-click writes nothing;
- Toon steps: real clicks on the Toon preset and the Toon steps buttons (their selected probes, the preview changes).
Set JASPER_SN_SHOTS=<dir> to keep the editor screenshots taken on the way.
"""

from __future__ import annotations

import os
import struct
import zlib
from pathlib import Path

import harness
import ui_input
from harness import Editor

EDITOR = {"create": True, "xvfb": "harness", "ui_probe": True}
CI_EXCLUDED = ("long-running (about 4 minutes on a loaded server: 10 tests of the window with real X input); "
               "in the full suite (MCP_SUITE=all) on the build servers")
TIMEOUT = 900

SHOTS = os.environ.get("JASPER_SN_SHOTS")


# ---------------------------------------------------------------------------- images

def png_bytes(width: int, height: int, pixels: list[tuple[int, int, int, int]]) -> bytes:
    """An RGBA8 PNG (zlib, filter 0 per row)."""
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        for x in range(width):
            raw.extend(pixels[y * width + x])

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


def disks(width: int, height: int, cells: int = 1, tint: int = 0) -> bytes:
    """Shaded disks (brighter up-left), one per cell, transparent around them."""
    pixels = []
    cw = width // cells
    for y in range(height):
        for x in range(width):
            c = x // cw
            cx, cy, r = c * cw + cw / 2.0, height / 2.0, min(cw, height) * 0.42
            dx, dy = x + 0.5 - cx, y + 0.5 - cy
            if dx * dx + dy * dy > r * r:
                pixels.append((0, 0, 0, 0))
                continue
            shade = max(0.15, min(1.0, 0.65 - (dx + dy) / (4.0 * r)))
            pixels.append((int(200 * shade + 40) ^ tint, int(120 * shade + 30), int(60 * shade + 20), 255))
    return png_bytes(width, height, pixels)


# ---------------------------------------------------------------------------- helpers

def center(ui: ui_input.Ui, rect):
    # A probe gives both corners in window pixels.
    return ui.at(rect, ((rect[2] - rect[0]) / 2, (rect[3] - rect[1]) / 2))


async def click(ui: ui_input.Ui, name: str, button: str = "1", modifier: str | None = None) -> None:
    await ui.click(center(ui, await ui.wait_probe(name)), button, modifier)


async def preview_ready(ui: ui_input.Ui) -> None:
    # Save stays disabled until the current settings have a finished preview.
    for _ in range(60):
        save = await ui.find("##primary", "Sprite Normal Map", frames=2)
        if save and save["enabled"]:
            return
    ui.ed.fail("the preview never enabled Save")


async def wait_for_map(ui: ui_input.Ui, path: Path) -> None:
    for _ in range(120):
        if path.is_file():
            return
        await ui.frames(4)
    ui.ed.fail(f"the normal map was never written: {path}")


async def reveal_wand(ui: ui_input.Ui):
    if not ui_input.probe_drawn(ui.ed, "inspector.normalMapWand.0"):
        await click(ui, "inspector.materialToggle.submeshes[0].material")
    return await ui.wait_probe("inspector.normalMapWand.0")


async def shot(ed: Editor, name: str) -> bytes:
    data = await ed.screenshot("editor", path=(Path(SHOTS) / f"{name}.png") if SHOTS else None)
    return data


async def open_assets_folder(ui: ui_input.Ui) -> None:
    await ui.focus_window("project")
    opened = ui_input.project_folder_open(ui.ed, "assets")
    if not await opened():
        folder = await ui.wait_probe("project.file.assets")
        await ui.double_click(center(ui, folder), until=opened)
    await ui.wait_probe("project.file.hero.png")


async def normal_texture(ed: Editor, entity: str) -> str:
    got = await ed.call("get_entity", entity=entity, detail="full")
    found = harness.find_key(got, "submeshes[0].material.normalTexture")
    if found is None:
        text = str(got)
        return "hero_normal.png" if "hero_normal.png" in text else ""
    return str(found)


# ---------------------------------------------------------------------------- the window

async def test_focus_window_opens_it(ed: Editor):
    ed.require_tools("focus_window", "sync_files", "create_scene", "create_entity", "set_properties", "set_sprite_frames",
                     "select_entities", "undo", "get_entity", "screenshot", "play")
    assets = ed.project / "assets"
    assets.mkdir(parents=True, exist_ok=True)
    (assets / "hero.png").write_bytes(disks(32, 32))
    (assets / "walk.png").write_bytes(disks(128, 32, 4))
    await ed.call("sync_files")
    await ed.call("create_scene", name="Normals", type="2D", path="normals.scene", unsaved="discard")
    await ed.call("create_entity", type="sprite", name="Hero", position=[0, 0, 0],
                  values={"mesh": {"submeshes[0].material.baseColorTexture": "assets/hero.png"}, "sprite": {"width": 32, "height": 32}})
    await ed.call("set_sprite_frames", create={"name": "Walker", "position": [80, 0, 0]}, texture="assets/walk.png",
                  slice={"tile_size": [32, 32]})
    await ed.call("create_entity", type="light_2d", name="Light 2D", position=[-40, 40, 0])
    await ed.call("save_scene")

    ui = ui_input.for_editor(ed)
    await ui.focus_window("sprite_normals")
    await ui.wait_probe("spriteNormals.view.Lit")
    await ui.wait_probe("spriteNormals.source")
    await shot(ed, "p4-empty")


async def test_project_window_generate_then_save(ed: Editor):
    ui = ui_input.for_editor(ed)
    await open_assets_folder(ui)
    await click(ui, "project.file.hero.png", button="3")
    item = await ui.wait_probe("project.menu.generateNormalMap")
    await shot(ed, "p4-project-menu")
    await ui.click(center(ui, item))
    await ui.wait_probe("spriteNormals.canvas")
    # live: the preview arrives without Save; then a real click on Save
    out = ed.project / "assets" / "hero_normal.png"
    ed.check(not out.exists(), "nothing written before Save")
    await preview_ready(ui)
    await shot(ed, "p4-window-lit")
    await click(ui, "spriteNormals.primary")
    await wait_for_map(ui, out)
    ed.check(out.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n", "a PNG")
    ed.check(b"jasper.spritenormals" in out.read_bytes()[:4096], "with its recipe")
    await ed.call("undo", scope="project")
    await ed.call("wait", frames=6)
    ed.check(not out.exists(), "project undo removed it")


async def test_views_switch_with_keys(ed: Editor):
    ui = ui_input.for_editor(ed)
    await ui.focus_window("sprite_normals")
    canvas = await ui.wait_probe("spriteNormals.canvas")
    # hover the window so it keeps the keyboard (a click on the canvas would move the light)
    await ui.move(center(ui, canvas))
    await ui.key("3")
    await ui.wait_probe("spriteNormals.viewSelected.Lit")
    await ui.key("1")
    await ui.wait_probe("spriteNormals.viewSelected.Color")
    await ui.key("2")
    await ui.wait_probe("spriteNormals.viewSelected.Normal")
    await ed.call("wait", frames=10)
    await shot(ed, "p4-window-normal")
    await ui.key("4")
    await ui.wait_probe("spriteNormals.viewSelected.Split")
    await ed.call("wait", frames=10)
    data = await shot(ed, "p4-window-split")
    ed.check(len(set(data[100:4000])) > 16, "the editor screenshot is not flat")
    await ui.key("3")
    await ui.wait_probe("spriteNormals.viewSelected.Lit")


async def test_inspector_wand_shift_click_assigns(ed: Editor):
    ui = ui_input.for_editor(ed)
    await ed.call("select_entities", entities=["Hero"])
    await ui.focus_window("inspector")
    # the Mesh's Material section opened (its arrow), then the Normal Texture row's wand
    wand = await reveal_wand(ui)
    await shot(ed, "p4-inspector-wand")
    await ui.click(center(ui, wand), modifier="shift")
    out = ed.project / "assets" / "hero_normal.png"
    await wait_for_map(ui, out)
    for _ in range(40):
        if "hero_normal.png" in await normal_texture(ed, "Hero"):
            break
        await ed.call("wait", frames=5)
    ed.check("hero_normal.png" in await normal_texture(ed, "Hero"), "Hero's Normal Texture is the generated map")
    await ed.call("undo", scope="scene")
    await ed.call("wait", frames=6)
    ed.check("hero_normal.png" not in await normal_texture(ed, "Hero"), "one scene undo step clears it")
    ed.check(out.exists(), "the file stays until the project undo")


async def test_no_wand_on_a_lit_3d_mesh(ed: Editor):
    """A Lit box with a texture: its Normal Texture row has no wand (sprite normal maps are for Sprites, Tilemaps and
    Polygons, as check --normals)"""
    ui = ui_input.for_editor(ed)
    await ed.call("create_entity", type="box", name="Crate", position=[200, 0, 0],
                  values={"mesh": {"submeshes[0].material.baseColorTexture": "assets/hero.png"}})
    await ed.call("select_entities", entities=["Crate"])
    await ui.focus_window("inspector")
    toggle = await ui.wait_probe("inspector.materialToggle.submeshes[0].material")
    # The section's previous state is sticky. Check both states, including clipped controls.
    ed.check(not ui_input.probe_drawn(ed, "inspector.normalMapWand.0"), "no wand on a 3D mesh's Normal Texture row")
    await ui.click(center(ui, toggle))
    await ui.wait_probe("inspector.materialToggle.submeshes[0].material")
    ed.check(not ui_input.probe_drawn(ed, "inspector.normalMapWand.0"), "no wand after toggling the material")
    await ed.call("delete_entities", entities=["Crate"])
    await ed.call("select_entities", entities=["Hero"])


async def test_stale_badge_and_regenerate(ed: Editor):
    ui = ui_input.for_editor(ed)
    out = ed.project / "assets" / "hero_normal.png"
    ed.check(out.exists(), "hero_normal.png from the Shift-click")
    await open_assets_folder(ui)
    await ui.wait_probe("project.generated.hero_normal.png")
    ed.check(not ui_input.probe_drawn(ed, "project.generatedStale.hero_normal.png"), "fresh at first")
    (ed.project / "assets" / "hero.png").write_bytes(disks(32, 32, tint=0x55))
    await ed.call("sync_files")
    await ui.wait_probe("project.generatedStale.hero_normal.png", frames=640)
    await shot(ed, "p4-project-stale")
    # the Inspector's asset view of the stale map
    await click(ui, "project.file.hero_normal.png")
    # (the Inspector keeps the scroll the wand's row took, test_inspector_wand_shift_click_assigns)
    await ui.wait_probe("snAsset.stale")
    await shot(ed, "p4-inspector-asset")
    await click(ui, "project.file.hero_normal.png", button="3")
    await click(ui, "project.menu.regenerateNormalMap")
    for _ in range(80):
        await ed.call("wait", frames=10)
        items = ed.ui_items()
        if "project.generated.hero_normal.png" in items and "project.generatedStale.hero_normal.png" not in items:
            break
    else:
        ed.fail("the normal map never showed a fresh badge after Regenerate")


async def test_playing_disables_the_wand(ed: Editor):
    ui = ui_input.for_editor(ed)
    out = ed.project / "assets" / "hero_normal.png"
    before = out.read_bytes() if out.exists() else b""
    selected = await ed.call("select_entities", entities=["Hero"])
    # Play otherwise prefers the project's open start scene over Hero's scene.
    await ed.call("play", action="start", scene=selected["scene_id"])
    try:
        await ed.call("wait", frames=20)
        # Hero may already be selected behind the generated map's Inspector.
        # A Hierarchy click returns to the GameObject even on a repeated selection.
        await ui.focus_window("hierarchy")
        await click(ui, "hierarchy.node.Hero")
        await ui.focus_window("inspector")
        await reveal_wand(ui)
        button = await ui.find("##normalMapWand0", "Inspector")
        ed.check(button and not button["enabled"], "the wand is disabled during Play")
        await ui.click(ui.centre(button["rect"]), modifier="shift")
        await ed.call("wait", frames=40)
        after = out.read_bytes() if out.exists() else b""
        ed.check(after == before, "nothing written while playing")
    finally:
        await ed.call("play", action="stop")
    await ed.call("wait", frames=20)


async def test_sprite_frames_button_opens_on_the_sprite(ed: Editor):
    """Inspector > Sprite > Sprite Frames: "Normal Map..." opens the window on Walker (its 4 frames), Assign on."""
    ui = ui_input.for_editor(ed)
    await ed.call("select_entities", entities=["Walker"])
    await ui.focus_window("inspector")
    await click(ui, "inspector.spriteNormalMap")
    await ui.wait_probe("spriteNormals.assign")
    await ui.wait_probe("spriteNormals.grid")
    await ui.wait_probe("spriteNormals.play")
    # the Advanced foldout and a region, drawn for real
    await click(ui, "spriteNormals.advanced")
    await click(ui, "spriteNormals.addRegion")
    await ui.wait_probe("spriteNormals.region.0.pick")
    await ed.call("wait", frames=30)
    await shot(ed, "p4-window-advanced")


async def test_batch_from_the_project_window(ed: Editor):
    """Two images selected (Ctrl+click), right-click > "Generate Normal Maps (2)...": the batch list."""
    ui = ui_input.for_editor(ed)
    await open_assets_folder(ui)
    await click(ui, "project.file.hero.png")
    walk = await ui.wait_probe("project.file.walk.png")
    await ui.click(center(ui, walk), modifier="ctrl")
    await ui.click(center(ui, walk), button="3")
    await ed.call("wait", frames=6)
    await click(ui, "project.menu.generateNormalMaps")
    # Settings keeps its scroll from Advanced. A fully clipped Sources table
    # submits no rows, so scroll up from Frames just below it.
    if "spriteNormals.batch.hero.png" not in ed.ui_items():
        frames = await ui.wait_probe("spriteNormals.frames.Auto")
        await ui.wheel(center(ui, frames), -3)
    await ui.wait_probe("spriteNormals.batch.hero.png")
    await ui.wait_probe("spriteNormals.batch.walk.png")
    await ed.call("wait", frames=40)
    await shot(ed, "p4-window-batch")


async def test_toon_steps(ed: Editor):
    """Settings > Toon: a real click on the preset selects Toon steps 8 and changes the preview; a click on "4" and
    "Off" moves the selection (the Advanced foldout draws Tilt rings, Flat below, Rotation)"""
    ui = ui_input.for_editor(ed)
    await open_assets_folder(ui)
    hero = await ui.wait_probe("project.file.hero.png")
    await ui.click(center(ui, hero))   # only hero.png selected (the batch test selected two)
    await ui.click(center(ui, hero), button="3")
    await click(ui, "project.menu.generateNormalMap")
    await ui.wait_probe("spriteNormals.canvas")
    await ui.wait_probe("spriteNormals.preset")
    if not ui_input.probe_drawn(ed, "spriteNormals.presetsSelected.Default"):
        await click(ui, "spriteNormals.presets.Default")
    await ui.wait_probe("spriteNormals.toonStepsSelected.Off")
    await preview_ready(ui)
    before = await shot(ed, "q-window-off")
    await click(ui, "spriteNormals.presets.Toon")
    await ui.wait_probe("spriteNormals.presetsSelected.Toon")
    await ui.wait_probe("spriteNormals.toonStepsSelected.8")
    await preview_ready(ui)
    after = await shot(ed, "q-window-wide")
    ed.check(before != after, "the preview changed")
    await click(ui, "spriteNormals.toonSteps.4")
    await ui.wait_probe("spriteNormals.toonStepsSelected.4")
    await preview_ready(ui)
    await shot(ed, "q-window-4")
    # the Advanced values (Directions, Tilt rings, Flat below, Rotation), scrolled into view
    if not ui_input.probe_drawn(ed, "spriteNormals.toonTilts"):
        await click(ui, "spriteNormals.advanced")
    await ui.wait_probe("spriteNormals.toonTilts")
    await ed.call("wait", frames=10)
    await shot(ed, "q-window-advanced")
    # 6 and 12 (only in the Advanced Directions combo) show as an extra, selected button on the Toon steps row
    for d in ("6", "12"):
        await click(ui, "spriteNormals.toonDirections")
        await click(ui, f"spriteNormals.toonDirections.{d}")
        await ui.wait_probe(f"spriteNormals.toonStepsSelected.{d}")
        row = [n for n in ed.ui_items() if n.startswith("spriteNormals.toonSteps")]
        ed.check(sorted(row) == sorted(["spriteNormals.toonSteps.Off", "spriteNormals.toonSteps.4", "spriteNormals.toonSteps.8",
                                        "spriteNormals.toonSteps.16", f"spriteNormals.toonStepsSelected.{d}"]), f"five buttons with {d}: {row}")
        await shot(ed, f"q-window-{d}")
    await click(ui, "spriteNormals.toonSteps.4")
    await ui.wait_probe("spriteNormals.toonStepsSelected.4")
    ed.check("spriteNormals.toonSteps.6" not in ed.ui_items() and "spriteNormals.toonSteps.12" not in ed.ui_items(), "back to four buttons")

    def toon_rows() -> tuple[float, float]:
        items = ed.ui_items()
        off, last = items.get("spriteNormals.toonSteps.Off"), items.get("spriteNormals.toonSteps.16")
        ed.check(off and last, f"the Toon steps buttons are drawn: {off} {last}")
        return off[1], last[1]

    await ui.wait_probe("spriteNormals.toonSteps.16")
    await ui.wait_probe("spriteNormals.toonSteps.Off")
    wide_off, wide_last = toon_rows()
    ed.check(abs(wide_off - wide_last) < 1, f"one Toon steps row at the default width: Off y {wide_off}, 16 y {wide_last}")
    # a narrower settings column (its border dragged left): the six presets wrap to rows instead of clipping
    area = await ui.wait_probe("spriteNormals.settings")
    narrow = area
    for offset in (6, 10, 14, 18, 22, 3):   # the table's column border, just right of the panel's scroll area
        start = ui.at(area, (area[2] - area[0] + offset, 40))
        await ui.drag(start, (start[0] - 96, start[1]), steps=8)
        narrow = await ui.wait_probe("spriteNormals.settings")
        if narrow[2] < area[2] - 30:
            break
    ed.check(narrow[2] < area[2] - 30, f"the column is narrower: {area} -> {narrow}")
    await ui.wait_probe("spriteNormals.presets.Soft")
    soft, chunky = ed.ui_items().get("spriteNormals.presets.Soft"), ed.ui_items().get("spriteNormals.presets.Chunky")
    ed.check(soft and chunky and chunky[1] > soft[3] - 1, f"the presets wrap to a second row: {soft} {chunky}")
    await ui.wait_probe("spriteNormals.toonSteps.16")
    await ui.wait_probe("spriteNormals.toonSteps.Off")
    narrow_off, narrow_last = toon_rows()
    ed.check(narrow_last > narrow_off + 1, f"the Toon steps buttons wrap to a second row: Off y {narrow_off}, 16 y {narrow_last}")
    await ed.call("wait", frames=10)
    await shot(ed, "q-window")
    await click(ui, "spriteNormals.toonSteps.Off")
    await ui.wait_probe("spriteNormals.toonStepsSelected.Off")
    await click(ui, "spriteNormals.presets.Default")
