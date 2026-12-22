"""A tileset map in exports (docs/specs/S50-grid-tilemap.md R12, R53, AC15): the .tileset names its
image by GUID, so the image can move; the editor still draws the layer after the move; the image,
imported before the tileset named it, switches to the pixel-art Sprite import when the tileset is made
(no mips, uncompressed, as the export cooks it); and a source export ships the image and a .tileset that names
it at its new path with no GUID (a game loads by path), with the scene's layer referencing it. With
JASPER_SLOW_BUILD=1 a Desktop game built with the prebuilt glcore player draws the layer (the
player's own screenshot).

Oracles: the exported files read by Python, get_tilemap's CPU image and get_texture_import_settings
in the editor, the player's screenshot. The asset index's .tileset edges (editor/asset/AssetIndex.cpp)
are what the inferred type and the export's texture list come from.

S106 AC28 (R84, R138) on tools/fixtures/level-design (a Values layer, two Rule layers of one
.tilerules, baked tiles, a Values collider, an Object Layer with two prefab instances, a Level World
with two Levels): a source export ships no .tilerules while Runtime Rules is off, and with it on
ships the asset with its rule layers' tilesets by path; with JASPER_SLOW_BUILD=1 the prebuilt
Desktop player draws the cooked entries, reads the cooked value table, its Values collider holds
the crates, and a Lua value write re-tiles only with Runtime Rules on (the fixture's LevelProbe.lua
and CrateCheck.lua log it).
"""

from __future__ import annotations

import json
import os
from pathlib import Path

import build_cache
import pngdiff
from harness import Editor, skip
from htmlui_pixels import count_near
from job_result import wait_job

PREBUILT_PLAYERS = ["glcore-release"]
EDITOR = {"create": True, "name": "TilemapExport", "env": build_cache.player_env("glcore", "release")}
TIMEOUT = int(os.environ.get("JASPER_BUILD_TIMEOUT", "1800"))
CI = True

LEVEL_DESIGN = Path(__file__).resolve().parents[3] / "tools" / "fixtures" / "level-design"
LEVEL_RULES = "assets/tiles/world.tilerules"
LEVEL_TILESET = "assets/tiles/world.tileset"
TEXTURE = "assets/art/tiles.png"
MOVED = "assets/moved/tiles.png"
TILESET = "assets/art/world.tileset"
RED, GREEN = (255, 0, 0), (0, 200, 0)


def write_tiles(ed: Editor) -> None:
    """two 16 x 16 tiles: red, green"""
    data = bytearray()
    for _y in range(16):
        for x in range(32):
            data.extend([*(RED if x < 16 else GREEN), 255])
    path = ed.project / TEXTURE
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pngdiff.encode(32, 16, bytes(data)))


def cooked_at(assets: Path, rel: str) -> bool:
    """the texture ships cooked: an index.json of assets/je-cooked/<family>/ (S14) names it"""
    return any(rel in index.read_text(errors="replace") for index in (assets / "je-cooked").rglob("index.json"))


async def test_setup_and_move_the_image(ed: Editor):
    await ed.call("tool_groups", enable=["tilemaps", "assets_pipeline"])
    write_tiles(ed)
    # the image is imported before any .tileset names it (dropped in, then made a tileset): nothing uses
    # it, so its first cook keeps S14's inference in memory (Deviations 30), the default type with mips
    await ed.call("sync_files", paths=[TEXTURE])
    await ed.call("reimport_textures", paths=[TEXTURE])
    first = await ed.call("get_texture_import_settings", path=TEXTURE)
    ed.check_eq(first["stored"], None, "imported before the tileset: nothing written")
    ed.check_eq(first["inferred"]["type"], "default", f"inferred before the tileset: {first['inferred']}")
    ed.check(first["resolved"]["desktop"]["mipmaps"], f"with mips until a tileset names it: {first['resolved']['desktop']}")
    made = await ed.call("edit_tileset", path=TILESET, output=True, sources=[{"texture": TEXTURE, "tile_size": [16, 16], "skip_empty": False}])
    ed.check_in("now imports as a pixel-art Sprite", made.get("next", ""))
    made = await ed.call("create_scene", name="Map", type="2d", path="scenes/Map", in_build=True)
    sid = made["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    # the exported game draws its world through a camera of its own (no-camera spec, #798): without
    # one the player shows nothing
    await ed.call("create_entity", scene=sid, type="camera", name="Main Camera", select=False)
    painted = await ed.call("edit_tilemap", scene=sid, create={"name": "World"}, tileset=TILESET,
                            ops=[{"op": "fill", "tile": 0, "from": [-80, -50], "to": [80, 50]}], return_grid=False)
    layer = painted["tilemap"]["id"]
    await ed.call("save_scene", scene=sid)
    await ed.call("save_project")
    await ed.call("edit_build_scenes", action="set_start", scene=sid)

    await ed.call("create_folder", path=str(Path(MOVED).parent))
    moved = await ed.call("move_asset", path=TEXTURE, to=MOVED)
    ed.check(not (ed.project / TEXTURE).exists() and (ed.project / MOVED).exists(), f"the image moved: {moved}")
    ed.check(TEXTURE in (ed.project / TILESET).read_text(), "the .tileset still has the old path hint")
    image = await ed.call_raw("get_tilemap", {"scene": sid, "entity": layer, "image": True, "region": [0, 0, 1, 0]}, timeout=60)
    ed.check(not image.is_error and image.images, f"the layer still draws after the move: {image.text[:400]}")
    ed.check_eq(image.structured["image"].get("missing_cells", 0), 0, "every cell found its tile image by the image's GUID")
    ed.check(count_near(image.images[0][0], RED, step=1) >= 2 * 16 * 16, "in the tile's colour")

    settings = await ed.call("get_texture_import_settings", path=MOVED)
    ed.check_eq(settings["inferred"]["type"], "sprite", f"a tileset's image imports as a sprite sheet: {settings['inferred']}")
    ed.check_eq((settings["stored"] or {}).get("type"), "sprite", f"the tileset's choice is written down: {settings['stored']}")
    ed.check_eq(settings["resolved"]["desktop"]["mipmaps"], False, "without mips")


async def test_source_export_ships_the_image_and_a_resolved_tileset(ed: Editor):
    out = ed.scratch.root / "export-tilemap"
    r = await ed.call("build_project", mode="source", output_dir=str(out), platform="linux", backends=["opengl"],
                      overwrite=True)
    r = await wait_job(ed, r)
    ed.check_eq(r["status"], "succeeded", f"{str(r)[:2000]}")
    project = out / "project"
    assets = project / "assets"
    # paths below are relative to the exported assets root, as the editor's references hold them
    shipped = assets / TILESET
    ed.check(shipped.is_file(), f"the .tileset ships: {sorted(p.relative_to(assets).as_posix() for p in assets.rglob('*.tileset'))}")
    source = json.loads(shipped.read_text())["sources"][0]["texture"]
    ed.check_eq(source, {"path": MOVED}, "the image at its current path, no GUID")
    ed.check((assets / MOVED).is_file() or cooked_at(assets, MOVED), "the image ships")
    # cooked as a pixel-art sprite: one level (mips blend the next tile in at a minifying zoom, the
    # seams of R35) and no block compression
    for index in sorted((assets / "je-cooked").rglob("index.json")):
        entry = json.loads(index.read_text()).get("textures", {}).get(MOVED)
        ed.check(entry, f"{index.parent.name}: the image is cooked: {index.read_text()[:300]}")
        ed.check_eq(entry["levels"], 1, f"{index.parent.name}: one mip level: {entry}")
        ed.check(not any(entry["format"].startswith(codec) for codec in ("BC", "ETC", "ASTC")), f"{index.parent.name}: uncompressed: {entry}")
    ed.check(not (assets / TEXTURE).exists() and not cooked_at(assets, TEXTURE), "nothing at the old path")
    referrers = [p for p in project.rglob("*") if p.is_file() and p != shipped and p.suffix not in (".png", ".ktx2")
                 and b"world.tileset" in p.read_bytes()]
    ed.check(referrers, "the exported scene's layer references the tileset")


async def test_desktop_player_draws_the_layer(ed: Editor):
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real Desktop game (the run builds its prebuilt runtime once)")
    runtime = await build_cache.player_runtime(ed, "glcore", "release")
    out = ed.scratch.root / "export-tilemap-desktop"
    r = await ed.call("build_project", mode="desktop", output_dir=str(out), method="prebuilt")
    job = await wait_job(ed, r)
    ed.check_eq(job["status"], "succeeded", f"{str(job)[:2000]}")
    ed.check_eq((job["result"]["method_used"], job["result"]["player_id"]), ("prebuilt", runtime.name), f"{job}")
    raw = await ed.call_raw("run_build", {"after_ready": True, "fixed_fps": 60, "quit_after": 60})
    ed.check(not raw.is_error, raw.text)
    ed.check(not raw.value["crashed"], f"the player crashed: {raw.value}")
    ed.check(raw.images, f"the player's own screenshot: {raw.text[:2000]}")
    png = raw.images[0][0]
    evidence = os.environ.get("JASPER_TILEMAP_EVIDENCE")
    if evidence:
        Path(evidence).mkdir(parents=True, exist_ok=True)
        (Path(evidence) / "desktop-tilemap.png").write_bytes(png)
    ed.check(count_near(png, RED) > 500, f"the player draws the layer's tiles: {count_near(png, RED)} red samples")
    ed.check_eq(raw.value.get("exit_code"), 0, f"the player got ready and quit after its frames: {raw.value}")


async def level_design_runtime_rules(level: Editor, on: bool) -> None:
    """the fixture's Values layer's Runtime Rules, saved"""
    await level.call("set_properties", scene="Level", entity="Values", values={"tilemaplayer": {"runtimeRules": on}})
    await level.call("save_scene", scene="Level")


def shipped_rules(project: Path) -> list:
    return sorted(p.relative_to(project).as_posix() for p in project.rglob("*.tilerules"))


async def test_level_design_source_export_ships_tile_rules_only_for_runtime_rules(ed: Editor):
    async with Editor(LEVEL_DESIGN, label="level-design-export") as level:
        await level.call("open_scene", scene="scenes/Level.scene")
        off = level.scratch.root / "export-level-off"
        r = await level.call("build_project", mode="source", output_dir=str(off), platform="linux", backends=["opengl"],
                             overwrite=True)
        r = await wait_job(level, r)
        level.check_eq(r["status"], "succeeded", f"{str(r)[:2000]}")
        assets = off / "project" / "assets"
        level.check((assets / LEVEL_TILESET).is_file(), "the Rule layers' tileset ships")
        level.check_eq(shipped_rules(off / "project"), [], "R91, R138: Runtime Rules off: no .tilerules ships")

        await level_design_runtime_rules(level, True)
        on = level.scratch.root / "export-level-on"
        r = await level.call("build_project", mode="source", output_dir=str(on), platform="linux", backends=["opengl"],
                             overwrite=True)
        r = await wait_job(level, r)
        level.check_eq(r["status"], "succeeded", f"{str(r)[:2000]}")
        assets = on / "project" / "assets"
        level.check_eq(shipped_rules(on / "project"), [f"assets/{LEVEL_RULES}"], "R138: Runtime Rules on: the asset the layers read ships")
        document = json.loads((assets / LEVEL_RULES).read_text())
        tilesets = [layer.get("tileset") for layer in document["layers"]]
        level.check_eq(tilesets, [{"path": LEVEL_TILESET}, {"path": LEVEL_TILESET}], "each rule layer's tileset at its path, no GUID (a game loads by path)")


async def run_level_design(level: Editor, out: Path, runtime) -> list:
    """the prebuilt Desktop game of the fixture, run 120 frames at 60 fps; its log"""
    r = await level.call("build_project", mode="desktop", output_dir=str(out), method="prebuilt")
    job = await wait_job(level, r)
    level.check_eq(job["status"], "succeeded", f"{str(job)[:2000]}")
    level.check_eq((job["result"]["method_used"], job["result"]["player_id"]), ("prebuilt", runtime.name), f"{job}")
    raw = await level.call_raw("run_build", {"after_ready": True, "fixed_fps": 60, "quit_after": 120, "log_lines": 400})
    level.check(not raw.is_error, raw.text)
    level.check(not raw.value["crashed"], f"the player crashed: {raw.value}")
    level.check_eq(raw.value.get("exit_code"), 0, f"the player got ready and quit after its frames: {raw.value}")
    log = raw.value["log"] if isinstance(raw.value["log"], list) else str(raw.value["log"]).split("\n")
    evidence = os.environ.get("JASPER_TILEMAP_EVIDENCE")
    if evidence and raw.images:
        Path(evidence).mkdir(parents=True, exist_ok=True)
        (Path(evidence) / f"{out.name}.png").write_bytes(raw.images[0][0])
    return log


async def test_level_design_desktop_player_plays_the_cooked_level(ed: Editor):
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real Desktop game (the run builds its prebuilt runtime once)")
    async with Editor(LEVEL_DESIGN, label="level-design-player", env=build_cache.player_env("glcore", "release")) as level:
        runtime = await build_cache.player_runtime(level, "glcore", "release")
        await level.call("open_scene", scene="scenes/Level.scene")
        log = "\n".join(await run_level_design(level, level.scratch.root / "level-desktop-off", runtime))
        for line in ("[gate] level-design values: Solid:solid,Water:sensor", "[gate] level-design cooked tiles: walls=1 decor=1",
                     "[gate] level-design crate rests on the values collider: Crate A",
                     "[gate] level-design crate rests on the values collider: Crate B"):
            level.check_in(line, log, "R138: the cooked entries and value table, and the Values collider, with no .tilerules")
        level.check_in("[gate] level-design retile at (9,2): 0 -> 0", log, "R9: Runtime Rules off: a value write re-tiles nothing")

        await level_design_runtime_rules(level, True)
        log = "\n".join(await run_level_design(level, level.scratch.root / "level-desktop-on", runtime))
        level.check_in("[gate] level-design retile at (9,2): 0 -> 1", log, "R33: Runtime Rules on: setValue re-tiles in the player")
        level.check_in("[gate] level-design crate rests on the values collider: Crate B", log, "the collider still holds")

