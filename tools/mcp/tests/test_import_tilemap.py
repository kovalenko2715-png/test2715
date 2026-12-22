"""import_tilemap (docs/specs/S50-grid-tilemap.md R78, R79, R81, AC8 part; docs/specs/S106-level-design.md
AC19; editor/mcp/tools/TilesetTools.cpp, editor/tilemap/import/LevelImportApply.cpp): a preview writes
nothing and reports the plan; output writes the tilesets and GameObjects in one undo step; a parse
failure is typed; a linked map re-imports on a file change and keeps a user's component. S106: a linked
LDtk import re-imports by source id (the file renamed, a level moved and renamed, a layer renamed, an
entity moved, a level added, an entity deleted), keeping what is the user's; a Grid imported under S50
keeps S50's mapping until upgraded.
"""

from __future__ import annotations

import json
import os
import shutil
from pathlib import Path

import pngdiff
from harness import Editor

CI = True
EDITOR = {"create": True, "name": "ImportTilemap"}
TIMEOUT = 300


def tiled_map(data: list[int]) -> dict:
    return {
        "type": "map", "version": "1.10", "orientation": "orthogonal", "renderorder": "right-down",
        "width": 2, "height": 2, "tilewidth": 16, "tileheight": 16, "infinite": False,
        "tilesets": [{"firstgid": 1, "name": "tiles", "image": "tiles.png", "imagewidth": 32, "imageheight": 16,
                      "tilewidth": 16, "tileheight": 16, "tilecount": 2, "columns": 2, "margin": 0, "spacing": 0}],
        "layers": [{"type": "tilelayer", "name": "Ground", "width": 2, "height": 2, "x": 0, "y": 0, "opacity": 1, "visible": True, "data": data}],
    }


def setup_map(ed: Editor) -> str:
    folder = ed.project / "assets/maps"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "tiles.png").write_bytes(pngdiff.encode(32, 16, bytes([200, 100, 50, 255] * (32 * 16))))
    (folder / "level.tmj").write_text(json.dumps(tiled_map([1, 2, 0, 1])))
    return "assets/maps/level.tmj"


async def scene(ed: Editor, name: str) -> int:
    return (await ed.call("create_scene", name=name, type="2d"))["scene"]["id"]


async def test_preview_writes_nothing(ed: Editor):
    await ed.call("tool_groups", enable=["tilemaps"])
    file = setup_map(ed)
    sid = await scene(ed, "Preview")
    report = await ed.call("import_tilemap", file=file, scene=sid)
    ed.check(report["preview"], "a preview")
    ed.check_eq(report["counts"]["grids"], 1, "one Grid")
    ed.check_eq(report["counts"]["layers"], 1, "one layer")
    ed.check_eq(report["counts"]["tiles"], 3, "the cells with a tile")
    ed.check("output: true" in report["next"], f"next: {report['next']}")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Ground"))["count"], 0, "no GameObject")
    ed.check(not list((ed.project / "assets/maps").glob("*.tileset")), "no tileset written")


async def test_output_is_one_undo_step(ed: Editor):
    file = "assets/maps/level.tmj"
    sid = await scene(ed, "Output")
    made = await ed.call("import_tilemap", file=file, scene=sid, output=True)
    ed.check_eq(len(made["grids"]), 1, "the Grid made")
    ed.check_eq(len(made["layers"]), 1, "its layer")
    tilesets = list((ed.project / "assets/maps").glob("*.tileset"))
    ed.check(tilesets, "the tileset was written")
    ed.check(all(ts.name in " ".join(made["tileset_files"]) for ts in tilesets), f"listed: {made['tileset_files']}")
    grid_id = made["grids"][0]["id"]
    read = await ed.call("get_tilemap", scene=sid, entity=grid_id, include_tiles=True)
    ed.check_eq(read["tiles"], 3, "the imported cells read back")
    await ed.call("undo", scene=sid)
    ed.check_eq((await ed.call("find_entities", scene=sid, name=made["grids"][0]["name"]))["count"], 0, "one undo removes the Grid")
    ed.check(not list((ed.project / "assets/maps").glob("*.tileset")), "and the tileset file written in the step")


async def test_parse_error_is_typed(ed: Editor):
    sid = await scene(ed, "Parse")
    (ed.project / "assets/maps/broken.tmj").write_text("{ not json")
    result = await ed.call_raw("import_tilemap", {"file": "assets/maps/broken.tmj", "scene": sid, "output": True}, timeout=60)
    ed.check(result.is_error, result.text[:400])
    errors = (result.structured or {}).get("errors") or []
    ed.check(errors and errors[0]["kind"] == "parse", f"typed parse: {result.text[:400]}")
    ed.check(errors[0].get("fix"), f"the fix: {errors}")


async def test_linked_reimport_keeps_a_user_component(ed: Editor):
    file = "assets/maps/linked.tmj"
    folder = ed.project / "assets/maps"
    (folder / "linked.tmj").write_text(json.dumps(tiled_map([1, 1, 1, 1])))
    sid = await scene(ed, "Linked")
    made = await ed.call("import_tilemap", file=file, scene=sid, output=True, linked=True)
    grid = made["grids"][0]["id"]
    layer = made["layers"][0]["id"]
    await ed.call("add_component", scene=sid, entity=layer, component="tilemapcollider2d")
    await ed.check_error("edit_tilemap", scene=sid, entity=grid, ops=[{"op": "set", "cells": [[0, 0, 0]]}], contains="locked_linked")

    (folder / "linked.tmj").write_text(json.dumps(tiled_map([2, 2, 2, 0])))
    await ed.call("sync_files", paths=[file])
    read = await ed.call("get_tilemap", scene=sid, entity=grid)
    for _ in range(60):
        if read["tiles"] == 3:
            break
        await ed.call("wait", frames=5)
        read = await ed.call("get_tilemap", scene=sid, entity=grid)
    ed.check_eq(read["tiles"], 3, "the file change re-imported the cells")
    kept = await ed.call("get_entity", scene=sid, entity=layer, detail="summary")
    ed.check("tilemapcollider2d" in [c.lower() for c in kept["components"]] or "tilemap_collider_2d" in [c.lower() for c in kept["components"]],
             f"the user's component stays: {kept['components']}")


async def test_linked_map_changed_in_play_reimports_after_stop(ed: Editor):
    """R47: a linked map changed during Play is re-imported once Play stops (Stop would throw away a
    re-import made in Play; it was dropped)"""
    file = "assets/maps/played.tmj"
    folder = ed.project / "assets/maps"
    (folder / "played.tmj").write_text(json.dumps(tiled_map([1, 1, 1, 1])))
    sid = await scene(ed, "Played")
    made = await ed.call("import_tilemap", file=file, scene=sid, output=True, linked=True)
    grid = made["grids"][0]["id"]
    ed.check_eq((await ed.call("get_tilemap", scene=sid, entity=grid))["tiles"], 4, "imported")
    await ed.call("play", action="start", scene=sid)
    try:
        (folder / "played.tmj").write_text(json.dumps(tiled_map([2, 2, 0, 0])))
        await ed.call("sync_files", paths=[file])
        await ed.call("wait", frames=10)
    finally:
        await ed.call("play", action="stop")
    read = await ed.call("get_tilemap", scene=sid, entity=grid)
    for _ in range(60):
        if read["tiles"] == 2:
            break
        await ed.call("wait", frames=5)
        read = await ed.call("get_tilemap", scene=sid, entity=grid)
    ed.check_eq(read["tiles"], 2, "the change made in Play re-imported after Stop")


REPO = Path(__file__).resolve().parents[3]
LDTK = REPO / "editor/tests/fixtures/tilemaps/ldtk_levels.ldtk"


def setup_ldtk(ed: Editor, name: str) -> str:
    folder = ed.project / "assets/maps"
    (folder / "art").mkdir(parents=True, exist_ok=True)
    for image in ("terrain.png", "props.png", "sky.png"):
        (folder / "art" / image).write_bytes(pngdiff.encode(64, 64, bytes([90, 140, 60, 255] * (64 * 64))))
    (folder / name).write_text(LDTK.read_text())
    return f"assets/maps/{name}"


async def poll(ed: Editor, probe, what: str, tries: int = 80):
    for _ in range(tries):
        value = await probe()
        if value:
            return value
        await ed.call("wait", frames=5)
    console = await ed.call("read_console", limit=40)
    ed.fail(what + ": the Console ends with " + json.dumps([e.get("message", "")[:200] for e in console.get("entries", [])][-15:]))


def first(items, what: str, ed: Editor):
    for item in items:
        return item
    ed.fail(what)


async def script_value(ed: Editor, sid: int, entity: int, name: str):
    for script in (await ed.call("list_scripts", scene=sid, entity=entity))["scripts"]:
        for prop in script.get("properties", []):
            if prop["name"] == name:
                return prop.get("value")
    return None


async def components_of(ed: Editor, sid: int, entity: int) -> list[str]:
    return [c.lower() for c in (await ed.call("get_entity", scene=sid, entity=entity, detail="summary"))["components"]]


def edited_map(src: str) -> str:
    """the level Start moved and renamed, its Decor layer renamed, its Player moved with a new life,
    its Door A deleted, and a new level"""
    data = json.loads(src)
    for level in data["levels"]:
        if level["iid"] != "lv-start":
            continue
        level["identifier"] = "Begin"
        level["worldX"] = 16
        for layer in level["layerInstances"]:
            if layer["iid"] == "lv-start-decor":
                layer["__identifier"] = "Detail"
            if layer["iid"] != "lv-start-objects":
                continue
            kept = []
            for entity in layer["entityInstances"]:
                if entity["iid"] == "ent-door-a":
                    continue
                if entity["iid"] == "ent-player":
                    entity["px"] = [40, 40]
                    for field in entity["fieldInstances"]:
                        if field["__identifier"] == "life":
                            field["__value"] = 9
                kept.append(entity)
            layer["entityInstances"] = kept
    cave = [level for level in data["levels"] if level["iid"] == "lv-cave"][0]
    new = json.loads(json.dumps(cave).replace("lv-cave", "lv-new").replace("ent-door-b", "ent-door-new"))
    new["identifier"] = "New"
    new["worldX"] = 200
    data["levels"].append(new)
    return json.dumps(data)


async def test_linked_ldtk_reimport_matches_by_source_id(ed: Editor):
    """S106 AC19 (R68, R80, R143, D12): one re-import after the map file was renamed (its .meta with it)
    and edited keeps the user's components on a renamed layer and a moved object, the user's layer and
    the collision edited in the .tileset; it moves and renames the Level, creates and removes, and
    rewrites the field the file owns while another property of the same script stays. Matching by name
    instead fails it (the renamed Level and layer would be new GameObjects)."""
    await ed.call("tool_groups", enable=["tilemaps"])
    file = setup_ldtk(ed, "world.ldtk")
    await ed.call("sync_files", full=True)
    sid = await scene(ed, "Linked LDtk")
    await ed.check_error("import_tilemap", file=file, scene=sid, linked=True, levels="prefabs", output=True, contains="invalid_value")
    preview = await ed.call("import_tilemap", file=file, scene=sid, linked=True)
    ed.check(preview["preview"], "a preview first")
    ed.check_eq(preview["counts"]["levels"], 3, f"three levels: {preview['counts']}")
    ed.check(any(n["name"] == "Start/Player.icon" for n in preview["not_imported"]), f"R82 names what is left out: {preview['not_imported'][:6]}")
    made = await ed.call("import_tilemap", file=file, scene=sid, linked=True, output=True)
    root = made["root"]["id"]
    levels = {level["name"]: level["id"] for level in made["levels"]}
    layers = {layer["name"]: layer for layer in made["layers"]}
    objects = {obj["name"]: obj["id"] for obj in made["objects"]}
    start, decor, player = levels["Start"], layers["Decor"]["id"], objects["Player"]
    door_a = first([obj["id"] for obj in made["objects"] if "/Start/" in obj["path"] and obj["name"] == "Door"],
                   f"Start's Door among the objects: {made['objects']}", ed)
    script = first([f for f in made["files"] if f.endswith("Player.lua")], f"the generated Player.lua among the files: {made['files']}", ed)
    start_x = (await ed.call("get_entity", scene=sid, entity=start, components=["transform"]))["components"]["transform"]["position"][0]

    # the user's things: components, a layer, a collision shape in the tileset, a property of their own
    await ed.call("add_component", scene=sid, entity=decor, component="audiosource")
    await ed.call("add_component", scene=sid, entity=player, component="audiosource")
    grid_path = layers["Decor"]["path"].rsplit("/", 1)[0]
    await ed.call("create_entity", scene=sid, name="My Layer", parent={"path": grid_path}, components=["tilemaplayer"])
    tileset_file = first([f for f in made["files"] if f.endswith("Terrain.tileset")], f"Decor's tileset among {made['files']}", ed)
    ed.check((ed.project / tileset_file).exists(), f"the import wrote {tileset_file}: {made['files']}")
    await ed.call("edit_tileset", path=tileset_file, tiles=[{"id": 1, "collision": {"mode": "full"}}], output=True)
    lua = ed.project / script
    lua.write_text(lua.read_text().replace("    },\n}", "        {name = \"mine\", type = \"int\", default = 0},\n    },\n}"))
    await ed.call("sync_files", paths=[script])

    # linked: what the file owns is refused; unlinked for a moment, the user changes it and its own
    await ed.check_error("set_script_properties", scene=sid, entity=player, values={"life": 99}, contains="locked_linked")
    await ed.check_error("set_transform", scene=sid, entity=player, position=[5, 5, 0], contains="locked_linked")
    await ed.call("set_properties", scene=sid, entity=root, changes=[{"component": "mapimport", "property": "linked", "value": False}])
    await ed.call("set_script_properties", scene=sid, entity=player, values={"life": 99, "mine": 5})
    await ed.call("set_properties", scene=sid, entity=root, changes=[{"component": "mapimport", "property": "linked", "value": True}])

    # the file renamed with its .meta (R143: the link follows the GUID), then edited
    folder = ed.project / "assets/maps"
    (folder / "moved").mkdir(exist_ok=True)
    source = (folder / "world.ldtk").read_text()
    shutil.move(str(folder / "world.ldtk.meta"), str(folder / "moved" / "renamed.ldtk.meta"))
    (folder / "world.ldtk").unlink()
    (folder / "moved" / "renamed.ldtk").write_text(edited_map(source))
    await ed.call("sync_files", full=True)

    async def renamed():
        found = (await ed.call("find_entities", scene=sid, name="Begin")).get("entities", [])
        return found
    begin = await poll(ed, renamed, "the change re-imported the map (a Level named Begin)")
    ed.check_eq(begin[0]["id"], start, "the Level is the same GameObject, renamed")
    moved_x = (await ed.call("get_entity", scene=sid, entity=start, components=["transform"]))["components"]["transform"]["position"][0]
    ed.check(moved_x > start_x, f"the Level moved: {start_x} -> {moved_x}")
    detail = await ed.call("get_entity", scene=sid, entity=decor, detail="summary")
    ed.check_eq(detail["name"], "Detail", "the layer is the same GameObject, renamed")
    ed.check("audiosource" in await components_of(ed, sid, decor), "the user's component stays on the renamed layer")
    ed.check("audiosource" in await components_of(ed, sid, player), "and on the moved object")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="My Layer"))["count"], 1, "the user's layer stays")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="New"))["count"], 1, "the new level")
    await ed.check_error("get_entity", scene=sid, entity=door_a)
    ed.check_eq(await script_value(ed, sid, player, "life"), 9, "the field the file owns is the file's")
    ed.check_eq(await script_value(ed, sid, player, "mine"), 5, "the user's own property stays")
    stored = json.loads((ed.project / tileset_file).read_text())
    tile = first([t for t in stored.get("tiles", []) if t.get("id") == 1], f"tile 1 in the .tileset: {str(stored)[:300]}", ed)
    ed.check_eq(tile.get("collision", {}).get("mode"), "full", "the collision edited in the .tileset stays")
    mapimport = (await ed.call("get_entity", scene=sid, entity=root, components=["mapimport"]))["components"]["mapimport"]
    ed.check("renamed.ldtk" in json.dumps(mapimport.get("source")), f"the source follows the file: {mapimport.get('source')}")


S50_MAP = "assets/maps/s50.tmj"
S50_SCENE = """id: 9001
name: S50 Import
scene:
  backgroundColor: [0.16, 0.18, 0.24, 1]
sceneType: scene_2d
mainCamera: 0
entities:
  - type: Entity
    entity: 1001
    name: s50
    components:
      transform:
        position: [0, 0, 0]
        rotation: [1, 0, 0, 0]
        scale: [1, 1, 1]
        visible: true
      grid:
        layout: rectangle
        cellSize: [0.16, 0.16]
        importSource: {source}
        linked: true
    children:
      - type: Entity
        entity: 1002
        name: Ground
        components:
          transform:
            position: [0, 0, 0]
            rotation: [1, 0, 0, 0]
            scale: [1, 1, 1]
            visible: true
          tilemaplayer:
            version: 1
            enabled: true
            chunkSize: 32
"""


async def test_an_s50_import_keeps_its_mapping_until_upgraded(ed: Editor):
    """S106 AC19 (R81, R141): a scene imported under S50 re-imports with S50's mapping (no Map Import)
    until import_tilemap upgrade converts the Grid in one undo step, its layer matched by name"""
    folder = ed.project / "assets/maps"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "tiles.png").write_bytes(pngdiff.encode(32, 16, bytes([200, 100, 50, 255] * (32 * 16))))
    (folder / "s50.tmj").write_text(json.dumps(tiled_map([1, 1, 0, 0])))
    # S50 stored the map assets-relative
    assets_dir = "."
    for line in (ed.project / "project.yaml").read_text().splitlines():
        if line.startswith("assetsDir:"):
            assets_dir = line.split(":", 1)[1].strip() or "."
    source = os.path.relpath(ed.project / S50_MAP, ed.project / assets_dir).replace(os.sep, "/")
    (ed.project / "S50 Import.scene").write_text(S50_SCENE.replace("{source}", source))
    await ed.call("sync_files", full=True)
    sid = (await ed.call("open_scene", scene="S50 Import.scene"))["scene"]["id"]
    grid = (await ed.call("find_entities", scene=sid, name="s50"))["entities"][0]["id"]
    loaded = (await ed.call("get_entity", scene=sid, entity=grid, components=["grid"]))["components"]["grid"]
    ed.check(loaded.get("linked") and "s50.tmj" in json.dumps(loaded.get("importSource")), f"the fixture's S50 link loaded: {loaded}")
    (folder / "s50.tmj").write_text(json.dumps(tiled_map([2, 2, 2, 0]), indent=1))
    await ed.call("sync_files", paths=[S50_MAP])

    async def reimported():
        return (await ed.call("get_tilemap", scene=sid, entity=grid))["tiles"] == 3
    await poll(ed, reimported, "the S50 Grid re-imported on the change")
    ed.check("mapimport" not in await components_of(ed, sid, grid), "S50's mapping: no Map Import")
    preview = await ed.call("import_tilemap", file=S50_MAP, scene=sid, upgrade=grid)
    ed.check(preview["preview"] and "output: true" in preview["next"], f"upgrade previews first: {preview.get('next')}")
    ed.check("mapimport" not in await components_of(ed, sid, grid), "a preview changes nothing")

    steps = len((await ed.call("get_undo_history", scene=sid, scope="scene", limit=200))["entries"])
    upgraded = await ed.call("import_tilemap", file=S50_MAP, scene=sid, upgrade=grid, output=True)
    ed.check("Upgraded" in json.dumps(upgraded) or upgraded.get("root"), f"upgraded: {str(upgraded)[:300]}")
    ed.check("mapimport" in await components_of(ed, sid, grid), "the Grid carries the Map Import now")
    ed.check_eq((await ed.call("find_entities", scene=sid, name="Ground"))["count"], 1, "its layer kept, matched by name")
    gridc = (await ed.call("get_entity", scene=sid, entity=grid, components=["grid"]))["components"]["grid"]
    ed.check(not gridc.get("importSource"), f"S50's link moved to the Map Import: {gridc.get('importSource')}")
    ed.check_eq(len((await ed.call("get_undo_history", scene=sid, scope="scene", limit=200))["entries"]), steps + 1, "one undo step")
    await ed.call("undo", scene=sid)
    ed.check("mapimport" not in await components_of(ed, sid, grid), "the undo puts the earlier import back")


SWEEPS = ["physics_2d_continuous_chains", "physics_2d_continuous_pairs"]


async def sweeps(ed: Editor, sid: int) -> list:
    got = (await ed.call("get_scene_settings", scene=sid, names=SWEEPS))["settings"]
    return [bool(got.get(name, False)) for name in SWEEPS]


# physics2d-new-scene-defaults: a Tiled import writes into a scene (or prefabs) and never makes one, so
# the scene's 2D World settings are its own: in a new project's scene both sweeps stay on through an
# import and a re-import, a value the user changed by hand stays as set, and an old project's scene
# stays off. The importers make no scene file (the Unity importer makes prefabs: import_unity_particles)
async def test_an_import_keeps_the_scenes_2d_world_settings(ed: Editor):
    file = setup_map(ed)
    sid = await scene(ed, "Sweeps")
    ed.check_eq(await sweeps(ed, sid), [True, True], "a new project's scene")
    await ed.call("import_tilemap", file=file, scene=sid, output=True)
    ed.check_eq(await sweeps(ed, sid), [True, True], "after the import")
    await ed.call("set_scene_settings", scene=sid, settings={"physics_2d_continuous_chains": False})
    await ed.call("import_tilemap", file=file, scene=sid, output=True)
    ed.check_eq(await sweeps(ed, sid), [False, True], "a value set by hand survives a re-import")

    old = ed.scratch.root / "OldProject"
    shutil.copytree(Path(__file__).resolve().parents[3] / "tools" / "fixtures" / "html-ui", old)
    (old / "assets/maps").mkdir(parents=True, exist_ok=True)
    for name in ("tiles.png", "level.tmj"):
        shutil.copy(ed.project / "assets/maps" / name, old / "assets/maps" / name)
    await ed.call("open_project", path=str(old), unsaved="discard")
    for _ in range(300):
        if Path(str((await ed.call("editor_status")).get("project", {}).get("path", ""))).resolve() == old.resolve():
            break
        await ed.call("wait", frames=1)
    old_sid = await scene(ed, "Old Level")
    await ed.call("import_tilemap", file="assets/maps/level.tmj", scene=old_sid, output=True)
    ed.check_eq(await sweeps(ed, old_sid), [False, False], "an old project's scene, after the import")
