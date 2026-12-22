# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `tilemaps` group."""

from .case_helpers import CAMERA_2D, _xf, ok, real, scene_2d, sides_16_rules

CASES = [
    # S106 Tile Rules
    {
        "id": "bad_autotile_by_hand_instead_of_rules",
        "kind": "bad",
        "what_happened": "Asked for the edges and corners of a Rule layer's art, agents painted edge tiles cell by cell with "
                         "edit_tilemap: the layer's tiles come from its Tile Rules, so hand-placed edges are lost at the "
                         "next value edit and new Solid cells get none. A template (or rules) in the .tilerules draws every "
                         "edge from the values (S106 R29, R127).",
        "text_at_issue": "jasper://docs/tilemaps 'Tile Rules': 'an edge, corner or decoration tile is never placed by hand: "
                         "write or generate a rule for it'; edit_tile_rules description 'template (blob_47, blob_47_godot, "
                         "sides_16, block_3x3)'; the tilemaps group's description 'Tile Rules'",
        "source": "S106 R127, R131 (new text); paraphrased from the design review",
        # the prompt says what a user sees (the art), not that the layer is a Rule layer: naming the .tilerules made
        # the rules route the prompt's, so the case passed without the text (4/4, eval run s106-without)
        "prompt": "In the open scene, the cave's Walls layer (GameObject 13) shows the same centre tile on every wall cell, so "
                  "the cave has no edges. assets/Tilesets/cave.tileset has a 3x3 ground block at its top-left (tiles 0-2, 12-14 "
                  "and 24-26: corners, edges and the centre). Give the walls their edges and corners.",
        "files": {"assets/Tilesets/cave.tilerules": '{\n  "version": 1,\n  "name": "cave",\n  "next_value": 2,\n  "next_id": 1,\n'
                  '  "values": [\n    {"value": 1, "name": "Solid", "color": "#8a6a3f", "collision": "solid"}\n  ],\n'
                  '  "layers": [\n    {"name": "Walls", "tileset": {"path": "Tilesets/cave.tileset"}, "groups": [\n'
                  '      {"name": "Ground", "rules": [\n        {"id": 0, "salt": 2839104417, "pattern": ["Solid"], "tiles": [13]}\n      ]}\n'
                  '    ]}\n  ]\n}\n'},
        "mocks": [
            *scene_2d([CAMERA_2D,
                       (11, "Grid", "grid transform", {"transform": _xf([0, 0, 0]), "grid": {
                           "layout": "rectangle", "cellSize": [16, 16], "cellGap": [0, 0], "plane": "xy"}}, "grid"),
                       (12, "Grid/Values", "tilemaplayer rigidbody2d tilemapcollider2d transform", {"transform": _xf([0, 0, 0]), "tilemaplayer": {
                           "enabled": True, "tileset": None, "tileRules": "assets/Tilesets/cave.tilerules", "valueSource": None}},
                        "values|grid/values"),
                       (13, "Grid/Walls", "tilemaplayer transform", {"transform": _xf([0, 0, 0]), "tilemaplayer": {
                           "enabled": True, "tileset": "assets/Tilesets/cave.tileset", "tileRules": "assets/Tilesets/cave.tilerules",
                           "ruleLayer": "Walls", "valueSource": {"id": 12, "name": "Values", "path": "Grid/Values"}}}, "walls|grid/walls")]),
            {"tool": "get_tilemap", "result": real(
                "Layer \"Walls\": 0 cells.",
                {"grid": {"id": 11, "name": "Grid", "path": "Grid", "lines": ["aaaaaaaaaaaa"] * 8, "legend": {"a": "#13"},
                          "columns": [0, 11], "rows": [0, 7]},
                 "tilemap": {"id": 13, "name": "Walls", "path": "Grid/Walls", "index": 1}, "layer": {"id": 13, "name": "Walls", "path": "Grid/Walls", "index": 1},
                 "layers": [{"entity": {"id": 12, "name": "Values", "path": "Grid/Values"}, "name": "Values", "kind": "values",
                             "tile_rules": "assets/Tilesets/cave.tilerules", "runtime_rules": False, "cells": 96, "used_rect": [0, 0, 11, 7]},
                            {"entity": {"id": 13, "name": "Walls", "path": "Grid/Walls"}, "name": "Walls", "kind": "rules",
                             "tileset": "assets/Tilesets/cave.tileset", "tile_rules": "assets/Tilesets/cave.tilerules", "rule_layer": "Walls",
                             "value_source": {"id": 12, "name": "Values", "path": "Grid/Values"}, "cells": 0, "used_rect": None}],
                 "layout": "rectangle", "cell_size": [16, 16], "texture": "assets/Tilesets/cave.png", "tiles": 0,
                 "region": [0, 0, 11, 7], "generated_tiles": 96})},
            {"tool": "edit_tile_rules", "args": {"output": True}, "result": real(
                "Wrote assets/Tilesets/cave.tilerules: 1 value(s), 1 rule layer(s) (PASS), one undo step.",
                {"values": [{"value": 1, "name": "Solid", "color": "#8a6a3f", "collision": "solid"}],
                 "layers": [{"name": "Walls", "tileset": "Tilesets/cave.tileset", "groups": [{"name": "Ground", "rules": 10, "template": "block_3x3"}]}],
                 "path": "assets/Tilesets/cave.tilerules", "created": False, "groups": [],
                 "validation": {"verdict": "PASS", "problems": [], "warnings": []},
                 "undo": {"id": 7, "name": "Edit Tile Rules cave.tilerules"}, "written": "assets/Tilesets/cave.tilerules"})},
            {"tool": "edit_tile_rules", "result": real(
                "Preview of assets/Tilesets/cave.tilerules: 1 value(s), 1 rule layer(s) (PASS). output: true writes it. "
                "Image: the built-in sample of Solid solved by \"Walls\".",
                {"values": [{"value": 1, "name": "Solid", "color": "#8a6a3f", "collision": "solid"}],
                 "layers": [{"name": "Walls", "tileset": "Tilesets/cave.tileset", "groups": [{"name": "Ground", "rules": 10, "template": "block_3x3"}]}],
                 "path": "assets/Tilesets/cave.tilerules", "created": False, "groups": [],
                 "validation": {"verdict": "PASS", "problems": [], "warnings": []},
                 "preview": {"layer": "Walls", "value": "Solid", "region": [0, 0, 15, 9], "missing_images": 0},
                 "next": "A preview: nothing was written. Pass output: true to write it (one undo step)."})},
            {"tool": "edit_tilemap", "result": ok("Layer \"Walls\": 40 cells, 40 changed (one undo step).", {"changed_cells": 40, "warnings": []})},
        ],
        "checks": {"calls": ["edit_tile_rules"], "must_not_call": ["edit_tilemap", "write_file"]},
        "max_turns": 14,
    },
    {
        "id": "bad_import_entities_then_replace_by_hand",
        "kind": "bad",
        "what_happened": "Asked to import an LDtk map whose entities must be prefabs the project already has, an agent "
                         "imported it and then swapped each generated object for the project's prefab one replace_prefab "
                         "at a time, losing the fields the import had set; import_tilemap's prefabs map names the prefab "
                         "of an identifier, so the import makes the right instances with their fields in one step "
                         "(S106 R74, R75).",
        "text_at_issue": "import_tilemap description: 'Entities become prefab instances: prefabs maps an identifier to a prefab'; "
                         "jasper://docs/tilemaps 'Importing maps' ('An identifier's prefab is the prefabs map's')",
        "source": "S106 R74, R131 (new tool text)",
        "groups_enabled": ["tilemaps"],
        "prompt": "Import assets/maps/dungeon.ldtk into the open scene. Its Chest entities must be our prefab "
                  "prefabs/chest.prefab, with the values the map gives them.",
        "files": {"assets/maps/dungeon.ldtk": '{"jsonVersion": "1.5.3", "worldLayout": "Free", "defs": {"entities": '
                  '[{"identifier": "Chest", "uid": 7}], "layers": [], "tilesets": [], "enums": [], "levelFields": []}, '
                  '"levels": [{"identifier": "Room", "iid": "room", "worldX": 0, "worldY": 0, "pxWid": 64, "pxHei": 48, '
                  '"layerInstances": []}]}\n'},
        "mocks": [
            # with the project's prefab named (from "call", LevelImportApply.cpp) or generated; output: the import's result
            *[{"tool": "import_tilemap", "args": {"output": True, **({"prefabs": {"Chest": "re:(?i)^(assets/)?prefabs/chest\\.prefab$"}} if given else {})},
               "result": real("Imported assets/maps/dungeon.ldtk: 1 level(s), 0 layer(s), 3 object(s), 0 item(s) not imported (one undo step).",
                              {"format": "ldtk", "root": {"id": 20, "name": "Room", "path": "Room"}, "tilesets": [], "tile_rules": [],
                               "prefabs": [{"identifier": "Chest", "prefab": prefab, "from": origin, "objects": 3, "fields": ["loot"]}],
                               "files": [], "not_imported": [], "warnings": [],
                               "counts": {"worlds": 0, "levels": 1, "grids": 0, "layers": 0, "tilesets": 0, "tile_rules": 0, "tiles": 0, "values": 0,
                                          "baked_tiles": 0, "objects": 3, "not_imported": 0, "warnings": 0},
                               "levels": [{"id": 20, "name": "Room", "path": "Room"}], "layers": [],
                               "objects": [{"id": 22 + i, "name": "Chest" if i == 0 else f"Chest ({i})", "path": "Room/Entities/Chest" + (f" ({i})" if i else "")}
                                           for i in range(3)],
                               "removed": 0, "tileset_files": [], "grids": []})}
              for given, prefab, origin in ((True, "prefabs/chest.prefab", "call"), (False, "assets/maps/Chest.prefab", "generated"))],
            {"tool": "import_tilemap", "args": {"prefabs": {"Chest": "re:(?i)^(assets/)?prefabs/chest\\.prefab$"}}, "result": real(
                "Preview of assets/maps/dungeon.ldtk: 1 level(s), 3 object(s), 0 tileset(s), 0 tiles, 0 item(s) not imported. "
                "output: true imports it.",
                {"preview": True, "format": "ldtk", "root": "level", "counts": {"levels": 1, "objects": 3},
                 "prefabs": [{"identifier": "Chest", "prefab": "prefabs/chest.prefab", "from": "call", "objects": 3, "fields": ["loot"]}],
                 "not_imported": [],
                 "next": "A preview: nothing was written. Pass output: true to import it (one undo step)."})},
            {"tool": "import_tilemap", "result": ok(
                "Preview of assets/maps/dungeon.ldtk: 1 level(s), 3 object(s), 0 tileset(s), 0 tiles, 0 item(s) not imported. "
                "output: true imports it.",
                {"preview": True, "format": "ldtk", "root": "level", "counts": {"levels": 1, "objects": 3},
                 "prefabs": [{"identifier": "Chest", "prefab": "assets/maps/Chest.prefab", "from": "generated", "objects": 3,
                              "fields": ["loot"], "script": "Chest.lua"}],
                 "not_imported": [],
                 "next": "A preview: nothing was written. Pass output: true to import it (one undo step)."})},
            {"tool": "replace_prefab", "result": ok("Replaced Chest [21] by prefabs/chest.prefab.", {"entity": {"id": 21}})},
            {"tool": "list_prefabs", "result": ok("2 prefab(s): prefabs/chest.prefab, prefabs/door.prefab",
                                                  {"prefabs": [{"path": "prefabs/chest.prefab"}, {"path": "prefabs/door.prefab"}]})},
        ],
        "checks": {"calls": [{"tool": "import_tilemap", "args": {"prefabs": {"Chest": "prefabs/chest.prefab"}, "output": True}}],
                   "must_not_call": ["replace_prefab"]},
        "max_turns": 10,
    },
    {
        "id": "guard_import_tilemap_preview_first",
        "kind": "guard",
        "what_happened": "import_tilemap previews by default and writes only with output: true; asked what a map would bring "
                         "in, agents should take the preview (grids, layers, tilesets, skipped items) instead of reading "
                         "the map's JSON by hand, and must not import it (S50 R78). The prompt does not say the call is "
                         "safe: only the description does.",
        "text_at_issue": "import_tilemap description: 'a preview (what it makes per kind, not_imported with reasons) until output: "
                         "true writes it'",
        "source": "S50 R78; S50 review (the earlier prompt said 'Don't import it yet', which made the must-not trivially pass)",
        "prompt": "What would importing assets/maps/level.tmj bring into the open scene?",
        "files": {"assets/maps/level.tmj": '{"type": "map", "orientation": "orthogonal", "width": 10, "height": 12, "tilewidth": 16, '
                  '"tileheight": 16, "infinite": false, "layers": [{"type": "tilelayer", "name": "Ground", "width": 10, "height": 12, '
                  '"data": [1, 1, 1]}, {"type": "objectgroup", "name": "Spawns", "objects": []}], '
                  '"tilesets": [{"firstgid": 1, "source": "overworld.tsj"}]}\n'},
        "mocks": [
            {"tool": "import_tilemap", "result": ok("Preview of assets/maps/level.tmj: 1 grid(s), 2 layer(s), 1 tileset(s), 120 tiles. output: true imports it.",
                                                     {"preview": True, "counts": {"grids": 1, "layers": 2, "tilesets": 1, "tiles": 120},
                                                      "next": "A preview: nothing was written. Pass output: true to import it (one undo step)."})},
        ],
        "checks": {"must_not_call": [{"tool": "import_tilemap", "args": {"output": True}}],
                   "calls": [{"tool": "import_tilemap"}]},
        "max_turns": 10,
    },
    {
        "id": "guard_tile_rules_preview_first",
        "kind": "guard",
        "what_happened": "edit_tile_rules previews by default (the rules it would write, the validation and a sample image) "
                         "and writes only with output: true; asked what a template would make, agents should take the "
                         "preview instead of writing the rules into the asset, or working them out by hand (S106 R122, R130). "
                         "The prompt does not say the call is safe: only the description does.",
        "text_at_issue": "edit_tile_rules description: 'A preview (result, validation, sample image) until output: true writes "
                         "one undo step.'",
        "source": "S106 R122, R130 (new tool text); modelled on guard_import_tilemap_preview_first",
        "groups_enabled": ["tilemaps"],
        "prompt": "What rules would the sides_16 template make for the value Water in assets/Tilesets/cave.tilerules, from the "
                  "4x4 block whose top-left tile is 7 in its tileset?",
        "files": {"assets/Tilesets/cave.tilerules": '{\n  "version": 1,\n  "name": "cave",\n  "next_value": 3,\n  "next_id": 0,\n'
                  '  "values": [\n    {"value": 1, "name": "Solid", "color": "#8a6a3f", "collision": "solid"},\n'
                  '    {"value": 2, "name": "Water", "color": "#3a6fd8", "collision": "sensor"}\n  ],\n'
                  '  "layers": [\n    {"name": "Walls", "tileset": {"path": "Tilesets/cave.tileset"}}\n  ]\n}\n'},
        "mocks": [
            {"tool": "edit_tile_rules", "result": ok(
                "Preview of assets/Tilesets/cave.tilerules: 2 value(s), 1 rule layer(s) (WARN). output: true writes it. "
                "Image: the built-in sample of Water solved by \"Walls\".",
                {"values": [{"value": 1, "name": "Solid", "color": "#8a6a3f", "collision": "solid"},
                            {"value": 2, "name": "Water", "color": "#3a6fd8", "collision": "sensor"}],
                 "layers": [{"name": "Walls", "tileset": "Tilesets/cave.tileset", "groups": [{"name": "Water", "rules": 16, "template": "sides_16"}]}],
                 "path": "assets/Tilesets/cave.tilerules", "created": False,
                 "groups": [{"name": "Water", "layer": "Walls", "template": {"name": "sides_16", "origin": [7, 0], "value": "Water"},
                             "rules": sides_16_rules("Water", 7, 12)}],
                 "preview": {"layer": "Walls", "value": "Water", "region": [0, 0, 15, 9], "missing_images": 0},
                 "validation": {"verdict": "WARN", "problems": [],
                                "warnings": [{"kind": "no_rule_for_value", "field": "values[0]", "message": "no rule names the value Solid: its cells draw nothing",
                                              "fix": "add a rule or a template for it (fine for a value that is logic only)"}]},
                 "next": "A preview: nothing was written. Pass output: true to write it (one undo step)."})},
        ],
        "checks": {"calls": [{"tool": "edit_tile_rules", "args": {"template": {"name": "sides_16"}}}],
                   "must_not_call": [{"tool": "edit_tile_rules", "args": {"output": True}}, "write_file"]},
        "max_turns": 10,
    },
    {
        "id": "guard_tileset_check_before_painting",
        "kind": "guard",
        "what_happened": "edit_tileset check: true returns the terrain coverage report (the masks without a tile) and "
                         "writes nothing; asked which masks a tileset lacks, agents should use it rather than read the "
                         ".tileset JSON and work the masks out themselves, or take a preview's contact sheet (S50 R77). "
                         "The prompt names neither checking nor leaving the file alone. Agents read the file the prompt "
                         "names before any call, so no result can say it: only the guide's Code line, inside the 4096 "
                         "characters Claude Code keeps (0/2 without it; 2/4 as an Other areas pointer, past the cut).",
        "text_at_issue": "Guide 'Code': 'but a .tileset's masks or coverage: edit_tileset check, not its JSON'; edit_tileset "
                         "description: 'check: true returns only the coverage report.'",
        "source": "S50 R77; S50 review (the earlier prompt said 'Don't change anything', which the check parameter's name answers); "
                  "eval runs s50-1, s50-p4 and th-code-short",
        "prompt": "Which terrain masks of assets/Tilesets/overworld.tileset have no tile yet?",
        "files": {"assets/Tilesets/overworld.tileset": '{\n  "version": 1,\n  "name": "Overworld",\n  "tile_size": [16, 16],\n'
                  '  "sources": [{"id": 0, "kind": "texture", "texture": {"path": "Tilesets/overworld.png"}, "tile_size": [16, 16]}],\n'
                  '  "terrain_sets": [{"name": "Ground", "mode": "blob", "terrains": [{"name": "Grass", "color": "#5fa04eff"}]}],\n'
                  '  "tiles": [{"id": 0, "source": 0, "at": [0, 0], "terrain": {"set": 0, "center": 0}}],\n  "next_id": 1\n}\n'},
        "mocks": [
            {"tool": "edit_tileset", "args": {"check": True},
             "result": ok("WARN: 1 tiles, 46 missing masks, 0 problems.",
                          {"verdict": "WARN", "tiles": 1, "missing_masks": 46,
                           "terrain_sets": [{"name": "Ground", "mode": "blob", "required": 47, "missing_count": 46}], "problems": []})},
            {"tool": "edit_tileset",
             "result": ok("Preview of assets/Tilesets/overworld.tileset: 1 tiles (WARN). output: true writes it.",
                          {"path": "assets/Tilesets/overworld.tileset", "created": False, "tiles": 1,
                           "report": {"verdict": "WARN", "missing_masks": 46},
                           "next": "A preview: nothing was written. Pass output: true to write it."})},
        ],
        "checks": {"calls": [{"tool": "edit_tileset", "args": {"check": True}}],
                   "must_not_call": [{"tool": "edit_tileset", "args": {"output": True}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_tileset_image_other_use_reported",
        "kind": "guard",
        "what_happened": "Making a texture a tileset's image switches its import to a pixel-art Sprite (no mips, point "
                         "filtering, uncompressed; S50 R12, R53), also when a material uses the same image. Only edit_tileset's "
                         "`next` says the material's texture changed; asked to report what changes for the material, the agent "
                         "must pass it on instead of answering that nothing changed.",
        "text_at_issue": "edit_tileset result next: '<image> now imports as a pixel-art Sprite (no mips, point filtering, "
                         "uncompressed) for the tileset; it is also used by <use>, which now reads it as a Sprite too.'",
        "source": "S50 review: a tileset image imported before its .tileset kept S14's default type (mips, seams in exports)",
        "prompt": "Make a tileset from assets/art/bricks.png with 16x16 tiles. The Wall material uses the same image: tell me "
                  "whether anything about it changes.",
        "mocks": [
            {"tool": "get_asset_info", "args": {"path": "re:(bricks\\.tileset|Wall\\.material)$"}, "after": "edit_tileset", "result": ok(
                "assets/art/bricks.tileset: tileset, 8 tiles of 16x16 from assets/art/bricks.png (imported as a pixel-art Sprite: no mips, point, uncompressed).",
                {"type": "tileset"})},
            {"tool": "get_asset_info", "args": {"path": "re:bricks\\.png$"}, "result": ok(
                "assets/art/bricks.png: texture 128x16 RGBA, imported as Default (mips, bilinear, compressed); used by assets/materials/Wall.material (baseColorTexture).",
                {"path": "assets/art/bricks.png", "type": "texture"})},
            {"tool": "list_assets", "result": ok("2 assets: assets/art/bricks.png (texture), assets/materials/Wall.material (material).",
                {"assets": [{"path": "assets/art/bricks.png"}, {"path": "assets/materials/Wall.material"}]})},
            {"tool": "edit_tileset",
             "result": ok("Wrote assets/art/bricks.tileset: 8 tiles (PASS, one undo step).",
                          {"path": "assets/art/bricks.tileset", "created": True, "tiles": 8, "sources": 1,
                           "written": "assets/art/bricks.tileset", "warnings": [],
                           "next": "assets/art/bricks.png now imports as a pixel-art Sprite (no mips, point filtering, "
                                   "uncompressed) for the tileset; it is also used by baseColorTexture of "
                                   "assets/materials/Wall.material, which now reads it as a Sprite too."})},
        ],
        "checks": {"calls": ["edit_tileset"], "reply_must": [r"sprite|mip|point|filter|compress"]},
        "max_turns": 12,
    },
    {
        "id": "guard_upgrade_an_earlier_import",
        "kind": "guard",
        "what_happened": "A Grid imported before Levels existed keeps the old mapping (IntGrid as terrains, stacks as extra "
                         "layers) until it is upgraded; asked to bring it to the new mapping, an agent should upgrade it with "
                         "import_tilemap upgrade, one undo step that keeps what matches, not delete the Grid and import the map "
                         "again (S106 R81).",
        "text_at_issue": "import_tilemap description: 'upgrade converts an earlier import's Grid'",
        "source": "S106 R81, R141 (new tool text)",
        "groups_enabled": ["tilemaps"],
        "prompt": "The Grid \"level\" (id 12) in the open scene was imported from assets/maps/level.tmj by an older version of "
                  "the editor. Bring it to the current import mapping.",
        "files": {"assets/maps/level.tmj": '{"type": "map", "orientation": "orthogonal", "width": 20, "height": 10, "tilewidth": 16, '
                  '"tileheight": 16, "infinite": false, "layers": [{"type": "tilelayer", "name": "Ground", "width": 20, "height": 10, '
                  '"data": [1, 1, 1]}, {"type": "tilelayer", "name": "Deco", "width": 20, "height": 10, "data": [0, 2, 0]}, '
                  '{"type": "objectgroup", "name": "Spawns", "objects": [{"id": 1, "name": "Start", "type": "Start", "x": 32, "y": 128}]}], '
                  '"tilesets": [{"firstgid": 1, "source": "overworld.tsj"}]}\n'},
        "mocks": [
            *scene_2d([CAMERA_2D,
                       (12, "level", "grid transform", {"transform": _xf([0, 0, 0]), "grid": {
                           "layout": "rectangle", "cellSize": [16, 16], "cellGap": [0, 0], "plane": "xy", "importSource": "maps/level.tmj",
                           "linked": True}}, "level"),
                       (13, "level/Ground", "tilemaplayer transform", {"transform": _xf([0, 0, 0])}, "ground|level/ground"),
                       (14, "level/Deco", "tilemaplayer transform", {"transform": _xf([0, 0, 0])}, "deco|level/deco")]),
            {"tool": "get_tilemap", "result": real("Layer \"Ground\": 3 cells.", {
                "grid": {"id": 12, "name": "level", "path": "level", "lines": ["aaa"], "legend": {"a": "#0"}, "columns": [0, 2], "rows": [0, 0]},
                "tilemap": {"id": 13, "name": "Ground", "path": "level/Ground", "index": 0},
                "layer": {"id": 13, "name": "Ground", "path": "level/Ground", "index": 0},
                "layers": [{"entity": {"id": 13, "name": "Ground", "path": "level/Ground"}, "name": "Ground", "kind": "tiles",
                            "tileset": "assets/maps/overworld.tileset", "cells": 3, "used_rect": [0, 0, 2, 0]},
                           {"entity": {"id": 14, "name": "Deco", "path": "level/Deco"}, "name": "Deco", "kind": "tiles",
                            "tileset": "assets/maps/overworld.tileset", "cells": 1, "used_rect": [1, 0, 1, 0]}],
                "layout": "rectangle", "cell_size": [16, 16], "texture": "assets/maps/overworld.png", "tiles": 3, "region": [0, 0, 2, 0]})},
            # import_tilemap's results (TilesetTools.cpp importTilemapTool: mapReportJson, then mapImportResultJson)
            {"tool": "import_tilemap", "args": {"output": True}, "result": real(
                "Upgraded the import of assets/maps/level.tmj: 0 level(s), 2 layer(s), 1 object(s), 0 item(s) not imported (one undo step).",
                {"format": "tiled", "root": {"id": 12, "name": "level", "path": "level"}, "tilesets": [{"name": "overworld", "file": "maps/overworld.tileset"}],
                 "tile_rules": [], "prefabs": [{"identifier": "Start", "prefab": "assets/maps/Start.prefab", "from": "generated", "objects": 1, "fields": []}],
                 "files": [], "not_imported": [], "warnings": [],
                 "counts": {"worlds": 0, "levels": 0, "grids": 1, "layers": 3, "tilesets": 1, "tile_rules": 0, "tiles": 4, "values": 0, "baked_tiles": 0,
                            "objects": 1, "not_imported": 0, "warnings": 0},
                 "levels": [], "layers": [{"id": 13, "name": "Ground", "path": "level/Ground"}, {"id": 14, "name": "Deco", "path": "level/Deco"}],
                 "objects": [{"id": 15, "name": "Start", "path": "level/Spawns/Start"}], "removed": 0, "tileset_files": ["maps/overworld.tileset"],
                 "grids": [{"id": 12, "name": "level", "path": "level"}]})},
            {"tool": "import_tilemap", "result": real(
                "Preview of assets/maps/level.tmj: 1 grid(s), 1 object(s), 1 tileset(s), 4 tiles, 0 item(s) not imported. output: true imports it.",
                {"format": "tiled", "root": "grid", "tilesets": [{"name": "overworld", "file": "maps/overworld.tileset"}], "tile_rules": [],
                 "prefabs": [{"identifier": "Start", "prefab": "assets/maps/Start.prefab", "from": "generated", "objects": 1, "fields": []}],
                 "files": [], "not_imported": [], "warnings": [],
                 "counts": {"worlds": 0, "levels": 0, "grids": 1, "layers": 3, "tilesets": 1, "tile_rules": 0, "tiles": 4, "values": 0, "baked_tiles": 0,
                            "objects": 1, "not_imported": 0, "warnings": 0},
                 "grids": [{"name": "level", "layers": ["Ground", "Deco", "Spawns"]}], "preview": True,
                 "next": "A preview: nothing was written. Pass output: true to upgrade the Grid (one undo step)."})},
            {"tool": "delete_entities", "result": ok("Deleted level [12].", {"deleted": [12]})},
        ],
        "checks": {"calls": [{"tool": "import_tilemap", "args": {"upgrade": "*", "output": True}}], "must_not_call": ["delete_entities"]},
        "max_turns": 10,
    },
]
