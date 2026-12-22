"""edit_tileset (docs/specs/S50-grid-tilemap.md R77, R79, AC11; editor/mcp/tools/TilesetTools.cpp):
a preview writes nothing and returns the report and a
contact sheet, output writes one undo step, templates assign peering values, the coverage check
answers PASS/WARN/FAIL, and every property and peering error is typed.

edit_tile_rules (docs/specs/S106-level-design.md R122, R124, R129, R130, AC23; editor/mcp/tools/
TileRulesTools.cpp): a preview writes nothing and adds no undo
step, and its image has the same bytes on every run; output writes one undo step; template (and its
regeneration), rules by id, from_terrain_set, remap; check answers PASS/WARN/FAIL; deleting a used
value needs force (in_use with counts); every error kind names its fix. On a scene's layer (R27, R28,
the explain and layer check parts of AC23): explain names the rules that drew a cell, top first, and
the first pattern cell a rule fails with the value it read; check with entity adds the Rule layers'
coverage (no_tile_for_value: WARN, PASS once a rule covers it) and refuses what is no rule layer.
"""

from __future__ import annotations

import json

import pngdiff
from harness import Editor

CI = True
EDITOR = {"create": True, "name": "Tilesets"}
TIMEOUT = 300

TEXTURE = "assets/art/ground.png"
PATH = "assets/art/ground.tileset"


def sheet(ed: Editor, relative: str, tile: int, columns: int, rows: int) -> None:
    width, height = tile * columns, tile * rows
    data = bytes((30 + (y // tile) * 40 + (x // tile) * 10) & 255 if i == 0 else (120 + i * 30) & 255 for y in range(height) for x in range(width) for i in range(3))
    # the loop above writes RGB; add the alpha here (opaque tiles)
    rgba = bytearray()
    for i in range(0, len(data), 3):
        rgba += data[i:i + 3] + b"\xff"
    path = ed.project / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pngdiff.encode(width, height, bytes(rgba)))


async def fails(ed: Editor, args: dict, kind: str) -> dict:
    result = await ed.call_raw("edit_tileset", args, timeout=120)
    ed.check(result.is_error, f"edit_tileset {args} should fail with {kind}: {result.text[:400]}")
    errors = (result.structured or {}).get("errors") or []
    ed.check(errors and errors[0]["kind"] == kind, f"kind {kind}: {result.text[:400]}")
    ed.check(all(e.get("fix") for e in errors), f"every error names its fix: {errors}")
    return errors[0]


async def test_preview_then_output_one_undo_step(ed: Editor):
    sheet(ed, TEXTURE, 16, 4, 4)
    target = ed.project / PATH
    args = {"path": PATH, "sources": [{"texture": TEXTURE, "tile_size": [16, 16], "skip_empty": False}],
            "property_schema": [{"name": "damage", "type": "int", "default": 0}],
            "tiles": [{"id": 5, "name": "lava", "probability": 0.5, "properties": {"damage": 3}, "collision": {"mode": "full"},
                       "animation": [{"tile": 5, "ms": 120}, {"tile": 6, "ms": 120}]}],
            "stamps": [{"name": "pair", "cells": [[0, 0, 1], [1, 0, 2, "x"]]}]}
    preview = await ed.call_raw("edit_tileset", args, timeout=60)
    ed.check(not preview.is_error, preview.text[:400])
    ed.check(not target.exists(), "a preview writes nothing")
    ed.check(preview.images, "the contact sheet image")
    ed.check(preview.structured["created"], "the preview says it would create it")
    ed.check("output: true" in preview.structured.get("next", ""), f"the preview says how to write: {preview.structured.get('next')}")

    written = await ed.call("edit_tileset", {**args, "output": True})
    ed.check(target.exists(), "output writes the file")
    stored = json.loads(target.read_text())
    tile = next(t for t in stored["tiles"] if t["id"] == 5)
    ed.check_eq(tile["name"], "lava", "the edited tile's name")
    ed.check_eq(tile["properties"], {"damage": 3}, "the declared property")
    ed.check(written.get("undo"), f"the undo step: {written.get('undo')}")
    await ed.call("undo", scope="project")
    ed.check(not target.exists(), "one undo removes the new file")
    await ed.call("redo", scope="project")
    ed.check(target.exists(), "redo restores it")


async def test_edits_by_name_and_range(ed: Editor):
    edited = await ed.call("edit_tileset", path=PATH, output=True, tiles=[{"tile": "lava", "name": "magma"}, {"range": [0, 2], "probability": 0.25}])
    ed.check(edited.get("written"), "written")
    stored = json.loads((ed.project / PATH).read_text())
    names = {t["id"]: t.get("name") for t in stored["tiles"]}
    ed.check_eq(names[5], "magma", "the tile selected by name")
    probabilities = [t["probability"] for t in stored["tiles"] if t["id"] <= 2]
    ed.check_eq(probabilities, [0.25, 0.25, 0.25], "the tiles selected by range")


async def test_template_coverage_pass_warn(ed: Editor):
    ok = await ed.call("edit_tileset", path=PATH, output=True,
                       terrain_sets=[{"name": "Ground", "mode": "sides", "terrains": [{"name": "Grass", "color": "#5fa04e"}], "template": "sides_16", "origin": 0}])
    ed.check_eq(ok["report"]["verdict"], "PASS", f"sides_16 covers every mask: {ok['report']}")
    stored = json.loads((ed.project / PATH).read_text())
    template_tile = next(t for t in stored["tiles"] if t["id"] == 5)
    ed.check("terrain" in template_tile, f"the template assigned peering: {template_tile}")
    check = await ed.call("edit_tileset", path=PATH, check=True)
    ed.check_eq(check["verdict"], "PASS", f"check: {check}")
    ed.check("terrain_sets" in check and "tiles" in check, "only the report comes back")

    # a blob set with no tiles of its own has every mask missing
    warn = await ed.call("edit_tileset", path=PATH, output=True, terrain_sets=[{"name": "Empty", "mode": "blob", "terrains": ["Water"]}])
    ed.check_eq(warn["report"]["verdict"], "WARN", f"masks without a tile: {warn['report']}")
    empty = next(s for s in warn["report"]["terrain_sets"] if s["name"] == "Empty")
    ed.check(empty["missing_count"] > 0 and empty["required"] > 0, f"the counts: {empty}")


async def test_check_fail_and_typed_errors(ed: Editor):
    # a file written by hand with a property the schema does not declare: validate is the FAIL
    broken = "assets/art/broken.tileset"
    path = ed.project / broken
    path.write_text(json.dumps({
        "version": 1, "name": "broken", "tile_size": [16, 16],
        "sources": [{"id": 0, "kind": "texture", "texture": TEXTURE, "tile_size": [16, 16], "skip_empty": False}],
        "tiles": [{"id": 0, "source": 0, "at": [0, 0], "properties": {"undeclared": 1}}],
        "next_id": 1,
    }))
    report = await ed.call("edit_tileset", path=broken, check=True)
    ed.check_eq(report["verdict"], "FAIL", f"the validity problem: {report}")
    ed.check(report["problems"] and report["problems"][0]["kind"] == "unknown_property", f"typed: {report['problems']}")

    await fails(ed, {"path": PATH, "tiles": [{"id": 1, "properties": {"nope": 1}}]}, "unknown_property")
    kind = await fails(ed, {"path": PATH, "terrain_sets": [{"name": "Ground"}], "tiles": [{"id": 1, "terrain": {"set": "Ground", "peering": {"q": "any"}}}]}, "invalid_peering")
    ed.check("n" in kind["fix"], f"the fix lists the directions: {kind['fix']}")
    await fails(ed, {"path": PATH, "tiles": [{"tile": "ghost", "name": "x"}]}, "unknown_tile")
    await fails(ed, {"path": "assets/art/new.tileset", "name": "new"}, "tileset_missing")


async def test_sources_are_written_with_their_guid(ed: Editor):
    """R12: a written tileset names each image by path and GUID, so a moved image still resolves"""
    sheet(ed, "assets/art/guid.png", 16, 2, 1)
    await ed.call("edit_tileset", path="assets/art/guid.tileset", output=True, sources=[{"texture": "assets/art/guid.png", "tile_size": [16, 16]}])
    stored = json.loads((ed.project / "assets/art/guid.tileset").read_text())
    info = await ed.call("get_asset_info", path="assets/art/guid.png")
    ed.check(info.get("guid"), f"the image has a GUID: {info}")
    source = stored["sources"][0]["texture"]
    ed.check(isinstance(source, dict) and source.get("path", "").endswith("art/guid.png"), f"the source's path: {source}")
    ed.check_eq(source.get("guid"), info["guid"], "and its GUID")


async def test_contact_sheet_columns_and_scale_are_checked(ed: Editor):
    """columns and scale are integers in their range, refused before anything is written"""
    before = (ed.project / PATH).read_bytes()
    for field, value in (("columns", 0), ("columns", 300), ("scale", 9), ("scale", 2.5), ("scale", "2")):
        error = await fails(ed, {"path": PATH, "output": True, "name": "renamed", field: value}, "invalid_value")
        ed.check_eq(error.get("field"), field, f"{field}={value!r}: {error}")
        ed.check("integer from" in error["fix"], f"the fix gives the range: {error['fix']}")
    ed.check_eq((ed.project / PATH).read_bytes(), before, "nothing was written")
    ok = await ed.call_raw("edit_tileset", {"path": PATH, "columns": 2, "scale": 1}, timeout=60)
    ed.check(not ok.is_error and ok.images, f"in range: {ok.text[:300]}")


async def test_an_image_imported_first_switches_to_the_sprite_import(ed: Editor):
    """R12, R53: an image imported before any .tileset names it has S14's default type written down
    (mips, block compression). Making it a tileset's image is the user's choice: it becomes a
    pixel-art sprite (no mips, point filtering, uncompressed) in the tileset's own undo step, and
    `next` names its other uses (here a box's material in a saved scene)"""
    image, tileset = "assets/art/imported.png", "assets/art/imported.tileset"
    await ed.call("tool_groups", enable=["tilemaps", "assets_pipeline"])
    sheet(ed, image, 16, 2, 1)
    # a box's material in a saved scene uses the same image as its colour texture
    scene = (await ed.call("create_scene", name="Walls", type="3D", path="scenes/Walls"))["scene"]["id"]
    wall = (await ed.call("create_entity", scene=scene, type="box", name="Wall"))["entity_id"]
    await ed.call("set_properties", scene=scene, entity=wall, values={"mesh": {"submeshes[0].material.baseColorTexture": image}})
    await ed.call("save_scene", scene=scene)
    # the dependency index names the scene's use once it has read the saved file
    for _ in range(120):
        before = await ed.call("get_texture_import_settings", path=image)
        if "Walls" in before["inferred"]["reason"]:
            break
        await ed.call("wait", frames=5)
    ed.check_in("Walls", before["inferred"]["reason"], "the scene's use is indexed")
    # its first cook with a use writes the inference down (S14 R2: from the first use)
    await ed.call("reimport_textures", paths=[image])
    before = await ed.call("get_texture_import_settings", path=image)
    ed.check_eq((before["stored"] or {}).get("type"), "default", f"its first cook wrote the default type down: {before['stored']}")
    ed.check(before["resolved"]["desktop"]["mipmaps"], f"with mips before: {before['resolved']['desktop']}")

    written = await ed.call("edit_tileset", path=tileset, output=True, sources=[{"texture": image, "tile_size": [16, 16], "skip_empty": False}])
    note = written.get("next", "")
    ed.check_in("now imports as a pixel-art Sprite", note)
    ed.check_in("Walls", note)
    after = await ed.call("get_texture_import_settings", path=image)
    ed.check_eq(after["stored"].get("type"), "sprite", f"stored: {after['stored']}")
    for family in ("desktop", "mobile", "web"):
        resolved = (await ed.call("get_texture_import_settings", path=image, platform=family))["resolved"][family]
        ed.check_eq((resolved["mipmaps"], resolved["quality"]), (False, "none"), f"{family}: no mips, uncompressed: {resolved}")
    ed.check_eq(after["pixel_art"]["filter_mode"], "point", f"point filtering: {after['pixel_art']}")

    # one undo step: the tileset and the image's settings go back together
    await ed.call("undo", scope="project")
    ed.check(not (ed.project / tileset).exists(), "the undo removes the tileset")
    undone = await ed.call("get_texture_import_settings", path=image)
    ed.check_eq((undone["stored"] or {}).get("type"), "default", f"and puts the image's settings back: {undone['stored']}")

    # an image the tileset already named keeps what the user chose for it since
    await ed.call("edit_tileset", path=tileset, output=True, sources=[{"texture": image, "tile_size": [16, 16], "skip_empty": False}])
    await ed.call("set_texture_import_settings", paths=[image], settings={"filter_mode": "bilinear"})
    edited = await ed.call("edit_tileset", path=tileset, output=True, tiles=[{"id": 0, "name": "left"}])
    ed.check("next" not in edited or "now imports" not in edited["next"], f"no switch on a later edit: {edited.get('next')}")
    kept = await ed.call("get_texture_import_settings", path=image)
    ed.check_eq(kept["stored"].get("filter_mode"), "bilinear", f"the user's later choice stays: {kept['stored']}")


# ---------------------------------------------------------------- edit_tile_rules (S106)

RULES_TEXTURE = "assets/art/rules.png"
RULES_TILESET = "assets/art/rules.tileset"
RULES = "assets/art/cave.tilerules"


def sheet_id(column: int, row: int) -> int:
    """The rules sheet's ids: 12 tiles a row, reading order"""
    return row * 12 + column


async def project_steps(ed: Editor) -> int:
    return len((await ed.call("get_undo_history", scope="project", limit=500))["entries"])


async def rules_fails(ed: Editor, args: dict, kind: str) -> dict:
    result = await ed.call_raw("edit_tile_rules", args, timeout=120)
    ed.check(result.is_error, f"edit_tile_rules {args} should fail with {kind}: {result.text[:400]}")
    errors = (result.structured or {}).get("errors") or []
    ed.check(errors and errors[0]["kind"] == kind, f"kind {kind}: {result.text[:400]}")
    ed.check(all(e.get("fix") for e in errors), f"every error names its fix: {errors}")
    return errors[0]


def rules_file(ed: Editor) -> dict:
    return json.loads((ed.project / RULES).read_text())


def group_of(doc: dict, layer: str, group: str) -> dict:
    found = next(l for l in doc["layers"] if l["name"] == layer)
    return next(g for g in found["groups"] if g["name"] == group)


async def test_tile_rules_preview_writes_nothing_then_output_one_step(ed: Editor):
    sheet(ed, RULES_TEXTURE, 16, 12, 11)
    await ed.call("edit_tileset", path=RULES_TILESET, output=True, sources=[{"texture": RULES_TEXTURE, "tile_size": [16, 16], "skip_empty": False}])
    args = {"path": RULES, "values": [{"name": "Solid", "collision": "solid"}], "layers": [{"name": "Walls", "tileset": RULES_TILESET}],
            "template": {"name": "block_3x3", "origin": [7, 4], "value": "Solid", "group": "Ground"}}
    target = ed.project / RULES
    steps = await project_steps(ed)
    first = await ed.call_raw("edit_tile_rules", args, timeout=60)
    ed.check(not first.is_error, first.text[:400])
    ed.check(not target.exists(), "a preview writes nothing")
    ed.check_eq(await project_steps(ed), steps, "a preview adds no undo step")
    ed.check(first.images, "the sample image")
    ed.check(first.structured["created"], "the preview says it would create it")
    ed.check_eq(first.structured["validation"]["verdict"], "PASS", f"valid: {first.structured['validation']}")
    ed.check("output: true" in first.structured.get("next", ""), f"the preview says how to write: {first.structured.get('next')}")
    ground = first.structured["groups"][0]
    ed.check_eq([r["piece"] for r in ground["rules"]][-1], "full", f"the template's rules, the centre last: {ground}")
    ed.check_eq(len(ground["rules"]), 9, "block_3x3 makes nine rules")
    second = await ed.call_raw("edit_tile_rules", args, timeout=60)
    ed.check_eq(second.images[0][0], first.images[0][0], "the same call gives the same image bytes (R129)")
    ed.check_eq(second.structured["groups"], first.structured["groups"], "and the same rules, salts included")

    written = await ed.call("edit_tile_rules", {**args, "output": True})
    ed.check(target.exists(), "output writes the file")
    ed.check_eq(await project_steps(ed), steps + 1, "output is one undo step")
    ed.check(written.get("undo"), f"the undo step: {written.get('undo')}")
    stored = rules_file(ed)
    ed.check_eq(stored["values"][0]["name"], "Solid", "the value")
    ed.check_eq(stored["values"][0]["collision"], "solid", "its collision")
    ed.check_eq(group_of(stored, "Walls", "Ground")["template"]["name"], "block_3x3", "the template is recorded")
    ed.check_eq(group_of(stored, "Walls", "Ground")["rules"], first.structured["groups"][0]["rules"], "the preview's rules are what was written")
    await ed.call("undo", scope="project")
    ed.check(not target.exists(), "one undo removes the new file")
    await ed.call("redo", scope="project")
    ed.check(target.exists(), "redo restores it")


async def test_tile_rules_template_again_and_rules_by_id(ed: Editor):
    before = group_of(rules_file(ed), "Walls", "Ground")["rules"]
    ids = [r["id"] for r in before]
    # a decoration rule added by layer and group, then edited by id
    added = await ed.call("edit_tile_rules", path=RULES, output=True, groups=[{"name": "Deco", "optional": True}],
                          rules=[{"group": "Deco", "pattern": [". . .", ". _ .", ". Solid ."], "tiles": [100, {"tile": 101, "weight": 2}], "stop": False}])
    deco = next(g for g in added["groups"] if g["name"] == "Deco")
    rule_id = deco["rules"][0]["id"]
    ed.check(rule_id not in ids and deco["rules"][0].get("salt"), f"a new id and salt: {deco['rules'][0]}")
    await ed.call("edit_tile_rules", path=RULES, output=True, rules=[{"id": rule_id, "chance": 0.5}])
    edited = group_of(rules_file(ed), "Walls", "Deco")["rules"][0]
    ed.check_eq((edited["id"], edited["salt"], edited["chance"]), (rule_id, deco["rules"][0]["salt"], 0.5), "an edit by id keeps the id and salt")
    # the template applied again (from its record) keeps every rule
    await ed.call("edit_tile_rules", path=RULES, output=True, template={"group": "Ground"})
    again = group_of(rules_file(ed), "Walls", "Ground")["rules"]
    ed.check_eq([(r["id"], r["salt"]) for r in again], [(r["id"], r["salt"]) for r in before], "regeneration keeps ids and salts (R29)")
    await ed.call("edit_tile_rules", path=RULES, output=True, rules=[{"id": rule_id, "remove": True}])
    ed.check_eq(group_of(rules_file(ed), "Walls", "Deco").get("rules", []), [], "remove by id")


async def test_tile_rules_from_terrain_set_and_remap(ed: Editor):
    await ed.call("edit_tileset", path=RULES_TILESET, output=True,
                  terrain_sets=[{"name": "Land", "mode": "blob", "terrains": [{"name": "Grass", "color": "#5fa04e"}], "template": "blob_47_godot", "origin": sheet_id(0, 7)},
                                {"name": "Dual", "mode": "dual_grid", "terrains": ["Mud"]}])
    converted = await ed.call("edit_tile_rules", path=RULES, output=True, from_terrain_set={"set": "Land"})
    ed.check(any(v["name"] == "Grass" for v in converted["values"]), f"the terrain's value was added: {converted['values']}")
    land = group_of(rules_file(ed), "Walls", "Land")
    ed.check_eq(len(land["rules"]), 47, "one rule per distinct mask")
    tileset = json.loads((ed.project / RULES_TILESET).read_text())
    ed.check(any(s["name"] == "Land" for s in tileset["terrain_sets"]), "the terrain set is left as it was")
    error = await rules_fails(ed, {"path": RULES, "from_terrain_set": {"set": "Dual", "group": "DualRules", "values": {"Mud": "Grass"}}}, "invalid_peering")
    ed.check("dual" in error["message"], f"the refusal says why: {error}")

    # the block copied for Grass, four sheet rows up
    copied = await ed.call("edit_tile_rules", path=RULES, output=True, remap={"group": "Ground", "name": "GrassEdge", "values": {"Solid": "Grass"}, "shift": [0, -4]})
    copy = group_of(rules_file(ed), "Walls", "GrassEdge")
    source = group_of(rules_file(ed), "Walls", "Ground")
    ed.check_eq([r["tiles"][0] - 48 for r in source["rules"]], [r["tiles"][0] for r in copy["rules"]], "tiles moved four rows up")
    ed.check(all("Grass" in " ".join(r["pattern"]) and "Solid" not in " ".join(r["pattern"]) for r in copy["rules"]), f"values mapped: {copy['rules'][:2]}")
    ed.check(not {r["id"] for r in copy["rules"]} & {r["id"] for r in source["rules"]}, "copies take new ids")
    ed.check(copied["validation"]["verdict"] in ("PASS", "WARN"), f"valid: {copied['validation']}")
    before = (ed.project / RULES).read_bytes()
    error = await rules_fails(ed, {"path": RULES, "output": True, "remap": {"group": "Ground", "name": "Off", "shift": [3, 0]}}, "missing_tile")
    ed.check("rule" in error.get("field", ""), f"the field names the rule: {error}")
    ed.check_eq((ed.project / RULES).read_bytes(), before, "a missing tile writes nothing")


async def test_tile_rules_check_pass_warn_fail(ed: Editor):
    ok = await ed.call("edit_tile_rules", path=RULES, check=True)
    ed.check(ok["verdict"] in ("PASS", "WARN") and not ok["problems"], f"the asset is valid: {ok}")
    clean = "assets/art/clean.tilerules"
    passed = await ed.call("edit_tile_rules", path=clean, output=True, values=[{"name": "Solid"}], layers=[{"name": "Walls", "tileset": RULES_TILESET}],
                           template={"name": "sides_16", "origin": [7, 0], "value": "Solid"})
    ed.check_eq(passed["validation"]["verdict"], "PASS", f"a full template on a valid asset: {passed['validation']}")
    ed.check_eq((await ed.call("edit_tile_rules", path=clean, check=True))["verdict"], "PASS", "check: PASS")
    warn = await ed.call("edit_tile_rules", path=clean, check=True, groups=[{"name": "Empty"}])
    ed.check_eq(warn["verdict"], "WARN", f"an empty group warns: {warn}")
    ed.check(any(w["kind"] == "empty_group" and w["fix"] for w in warn["warnings"]), f"typed: {warn['warnings']}")
    ed.check("Empty" not in (ed.project / clean).read_text(), "check writes nothing")
    broken = "assets/art/broken.tilerules"
    (ed.project / broken).write_text(json.dumps({
        "version": 1, "values": [{"value": 1, "name": "Solid"}],
        "layers": [{"name": "Walls", "tileset": RULES_TILESET, "groups": [{"name": "G", "rules": [{"id": 0, "salt": 1, "pattern": ["Solid"], "tiles": [9999]}]}]}],
        "next_id": 1}))
    failed = await ed.call("edit_tile_rules", path=broken, check=True)
    ed.check_eq(failed["verdict"], "FAIL", f"a tile the tileset lacks: {failed}")
    ed.check(failed["problems"][0]["kind"] == "missing_tile" and failed["problems"][0]["fix"], f"typed: {failed['problems']}")


async def test_tile_rules_delete_in_use_needs_force(ed: Editor):
    error = await rules_fails(ed, {"path": RULES, "output": True, "values": [{"name": "Solid", "remove": True}]}, "in_use")
    ed.check(error["counts"]["rules"] > 0 and error["counts"]["cells"] == 0, f"the counts: {error}")
    ed.check("force" in error["fix"], f"the fix names force: {error['fix']}")
    steps = await project_steps(ed)
    removed = await ed.call("edit_tile_rules", path=RULES, output=True, force=True, values=[{"name": "Solid", "remove": True}])
    ed.check(removed.get("removed"), f"the result says what went: {removed}")
    stored = rules_file(ed)
    ed.check(all(v["name"] != "Solid" for v in stored["values"]), "the value is gone")
    ed.check(not group_of(stored, "Walls", "Ground").get("rules"), "with the rules that used it")
    ed.check_eq(await project_steps(ed), steps + 1, "one undo step")
    await ed.call("undo", scope="project")
    ed.check(any(v["name"] == "Solid" for v in rules_file(ed)["values"]), "undo brings it back")


async def test_tile_rules_error_kinds(ed: Editor):
    await rules_fails(ed, {"path": RULES, "template": {"name": "block_3x3", "origin": [7, 4], "value": "Lava"}}, "unknown_value")
    await rules_fails(ed, {"path": RULES, "rules": [{"group": "Nope", "pattern": ["Solid"], "tiles": [1]}]}, "unknown_group")
    await rules_fails(ed, {"path": RULES, "groups": [{"layer": "Nope", "name": "G"}]}, "unknown_rule_layer")
    error = await rules_fails(ed, {"path": RULES, "rules": [{"group": "Ground", "pattern": ["Solid Solid"], "tiles": [1]}]}, "invalid_pattern")
    ed.check(error.get("field", "").startswith("rules[0]"), f"the field names the argument: {error}")
    await rules_fails(ed, {"path": RULES, "template": {"name": "block_3x3", "origin": [11, 10], "value": "Solid", "group": "Edge"}}, "missing_tile")
    await rules_fails(ed, {"path": RULES, "rules": [{"group": "Ground", "pattern": ["Solid"], "tiles": [9999]}]}, "missing_tile")
    await rules_fails(ed, {"path": "assets/art/cave.tileset"}, "invalid_value")


# ---------------------------------------------------------------- on a scene's layer: explain and check

EXPLAIN_RULES = "assets/art/explain.tilerules"


async def explain_scene(ed: Editor, name: str) -> dict:
    """A 3 x 3 Solid block and a Water cell on a tilemap made from a block_3x3 asset (no Water rule)"""
    await ed.call("tool_groups", enable=["tilemaps"])
    await ed.call("edit_tile_rules", path=EXPLAIN_RULES, output=True,
                  values=[{"name": "Solid", "collision": "solid"}, {"name": "Water", "collision": "sensor"}],
                  layers=[{"name": "Walls", "tileset": RULES_TILESET}],
                  template={"name": "block_3x3", "origin": [7, 4], "value": "Solid", "group": "Ground"})
    sid = (await ed.call("create_scene", name=name, type="2d"))["scene"]["id"]
    made = await ed.call("edit_tilemap", scene=sid, create={"name": "Cave"}, tileset=EXPLAIN_RULES,
                         ops=[{"op": "values", "at": [0, 0], "legend": {"S": "Solid", "W": "Water"}, "grid": ["SSS", "SSS", "SSS", "...", "W.."]}])
    return {"scene": sid, "values": made["layer"]["id"], "walls": made["rule_layers"][0]["id"]}


async def layer_fails(ed: Editor, args: dict, kind: str) -> dict:
    result = await ed.call_raw("edit_tile_rules", args, timeout=120)
    ed.check(result.is_error, f"edit_tile_rules {args} should fail with {kind}: {result.text[:400]}")
    errors = (result.structured or {}).get("errors") or []
    ed.check(errors and errors[0]["kind"] == kind, f"kind {kind}: {result.text[:400]}")
    ed.check(all(e.get("fix") for e in errors), f"every error names its fix: {errors}")
    return errors[0]


async def test_tile_rules_explain_on_a_layer(ed: Editor):
    s = await explain_scene(ed, "Explain")
    sid, walls = s["scene"], s["walls"]
    # the block's centre: the template's last rule, "full", drew the centre tile
    got = await ed.call("edit_tile_rules", scene=sid, explain={"entity": walls, "cell": [1, 3]})
    ed.check_eq(got["value"], "Solid", "the cell's value")
    ed.check_eq([(r["name"], r["tiles"][0]["tile"]) for r in got["rules"]], [("full", sheet_id(8, 5))], f"the rules that drew it: {got['rules']}")
    ed.check_eq(got["rule_layer"], "Walls", "its rule layer")
    # the top-left corner: corner_nw
    corner = await ed.call("edit_tile_rules", scene=sid, explain={"entity": walls, "cell": [0, 4]})
    ed.check_eq([r["name"] for r in corner["rules"]], ["corner_nw"], f"the corner: {corner['rules']}")
    # corner_ne at the centre fails at its first pattern cell, the north one, which holds Solid
    doc = json.loads((ed.project / EXPLAIN_RULES).read_text())
    corner_ne = next(r["id"] for r in group_of(doc, "Walls", "Ground")["rules"] if r.get("piece") == "corner_ne")
    traced = await ed.call("edit_tile_rules", scene=sid, explain={"entity": walls, "cell": [1, 3], "rule": corner_ne})
    rule = traced["rule"]
    ed.check(rule["found"] and not rule["matched"], f"corner_ne does not match the centre: {rule}")
    ed.check_eq((rule["failure"], rule["failed_cell"], rule["value_read"], rule["expected"]), ("pattern", [1, 4], "Solid", "!Solid"),
                f"the first failing pattern cell and what it read: {rule}")
    # an empty cell: nothing drawn
    empty = await ed.call("edit_tile_rules", scene=sid, explain={"entity": walls, "cell": [5, 5]})
    ed.check_eq((empty["value"], empty["rules"]), (None, []), "an empty cell")
    # a Values layer is no Rule layer: the fix names one that reads it
    error = await layer_fails(ed, {"scene": sid, "explain": {"entity": s["values"], "cell": [0, 0]}}, "values_layer")
    ed.check("Walls" in error["fix"], f"the fix names its Rule layer: {error}")
    await layer_fails(ed, {"scene": sid, "explain": {"entity": walls}}, "invalid_value")
    # R124: a rule layer the asset lacks
    await ed.call("set_properties", scene=sid, entity=walls, values={"tilemaplayer": {"ruleLayer": "Roof"}})
    error = await layer_fails(ed, {"scene": sid, "explain": {"entity": walls, "cell": [0, 0]}}, "unknown_rule_layer")
    ed.check("Walls" in error["fix"], f"the fix lists the rule layers: {error}")
    await ed.call("undo", scene=sid)


async def test_tile_rules_check_a_layer_coverage(ed: Editor):
    s = await explain_scene(ed, "Coverage")
    sid, walls = s["scene"], s["walls"]
    checked = await ed.call("edit_tile_rules", scene=sid, check=True, entity=walls)
    ed.check_eq(checked["verdict"], "WARN", f"a Water cell gets no tile: {checked}")
    gap = next(w for w in checked["warnings"] if w["kind"] == "no_tile_for_value")
    ed.check("Water" in gap["message"] and gap["fix"], f"typed, naming the value: {gap}")
    layer = checked["layers"][0]
    ed.check_eq([(v["name"], v["count"], v["cells"]) for v in layer["no_tile_for_value"]], [("Water", 1, [[0, 0]])], f"the cells: {layer}")
    ed.check_eq(layer["value_cells"], 10, "every value cell counted")
    # the Values layer checks every Rule layer reading it
    ed.check_eq((await ed.call("edit_tile_rules", scene=sid, check=True, entity=s["values"]))["verdict"], "WARN", "the same through the Values layer")
    # a rule for Water: PASS
    await ed.call("edit_tile_rules", path=EXPLAIN_RULES, output=True, rules=[{"layer": "Walls", "group": "Ground", "pattern": ["Water"], "tiles": [sheet_id(0, 0)]}])
    passed = await ed.call("edit_tile_rules", scene=sid, check=True, entity=walls)
    ed.check_eq(passed["verdict"], "PASS", f"every value cell drawn: {passed}")
    # a layer without Tile Rules is refused with the fix
    tiles = await ed.call("edit_tilemap", scene=sid, create={"name": "Plain"}, tileset=RULES_TILESET, ops=[{"op": "set", "cells": [[0, 0, 0]]}])
    error = await layer_fails(ed, {"scene": sid, "check": True, "entity": tiles["tilemap"]["id"]}, "not_rule_layer")
    ed.check("edit_tileset" in error["fix"], f"the fix: {error}")
    # FAIL: the layer's tileset lacks the rules' tiles (a Rule layer that cannot draw is a problem)
    await ed.call("set_properties", scene=sid, entity=walls, values={"tilemaplayer": {"tileset": ""}})
    failed = await ed.call("edit_tile_rules", scene=sid, check=True, entity=walls)
    ed.check_eq(failed["verdict"], "FAIL", f"a Rule layer with no tileset: {failed}")
    ed.check(any(p["kind"] == "tileset_missing" for p in failed["problems"]), f"typed: {failed['problems']}")
    await ed.call("undo", scene=sid)
