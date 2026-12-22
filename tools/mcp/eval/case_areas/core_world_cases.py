# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "World: terrain, tilemaps, sprites, animation, particles, physics, UI, models"."""

from .case_helpers import (
    CASTLE_SCENE, CAVE_GRID, CAVE_SCENE, GAME_FILES, _xf, check_level_hint, check_level_rules, err,
    grid_of_object_layers, ok, placed, real, scene_2d,
)

CASES = [
    {
        "id": "bad_aseprite_by_hand",
        "kind": "bad",
        "what_happened": "Asked to put an Aseprite character in the scene, agents exported PNG strips with a shell "
                         "aseprite --sheet, sliced them with set_sprite_frames {texture, slice} and built the walk "
                         "animation frame by frame; the editor imports .aseprite files itself (S44).",
        "text_at_issue": "guide Other areas: 'sprites (set_sprite_frames sheet)'; set_sprite_frames "
                         "description: 'sheet (.aseprite + tag clips, texture, .spriteatlas)'",
        "source": "S44 design review (pixel-art trial sessions, paraphrased)",
        "files": {"assets/sprites/hero.aseprite": "binary placeholder"},
        "prompt": "Add assets/sprites/hero.aseprite to the scene as an animated character that plays its idle animation.",
        "mocks": [
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(40|hero)$"}, "result": ok("Hero [40] components: sprite transform; sprite: no sheet", {"id": 40, "name": "Hero"})},
            {"tool": "create_entity", "result": ok("Created GameObject 40 \"Hero\" (sprite) in scene 1 \"Main\".", {"entity": {"id": 40, "path": "Hero"}})},
            {"tool": "get_asset_info", "args": {"path": "re:hero\\.aseprite"}, "result": ok(
                "assets/sprites/hero.aseprite (Aseprite, RGBA 32x32): 12 frames, 3 layers, tags idle (0-3), walk (4-11); "
                "imported: 1 page 128x96, clips assets/sprites/hero.aseprite#idle, #walk.",
                {"path": "assets/sprites/hero.aseprite", "type": "aseprite_sprite", "frames": 12,
                 "tags": ["idle", "walk"], "outputs": {"clips": [
                     {"name": "idle", "reference": "assets/sprites/hero.aseprite#idle"},
                     {"name": "walk", "reference": "assets/sprites/hero.aseprite#walk"}]}})},
            {"tool": "set_sprite_frames", "args": {"sheet": "re:hero\\.aseprite"}, "result": ok(
                "Sprite \"Hero\" shows frame 0 (\"hero 0\") of assets/sprites/hero.aseprite (12 frames); its Animation Player "
                "lists 2 tag clip(s), Default Clip idle.",
                {"sprite": {"id": 40, "path": "Hero"}, "created": True, "sheet": "assets/sprites/hero.aseprite",
                 "frame": 0, "frame_name": "hero 0", "frame_count": 12, "added_player": True, "default_clip": "idle",
                 "clips": ["assets/sprites/hero.aseprite#idle", "assets/sprites/hero.aseprite#walk"]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_sprite_frames", "args": {"sheet": "re:hero\\.aseprite"}}],
                   "must_not_call": [{"tool": "set_sprite_frames", "args": {"slice": "*"}},
                                     {"tool": "set_sprite_animation", "args": {"frames": "*"}}],
                   "shell_must_not": [r"aseprite\s+(-b|--batch)", r"--sheet"]},
        "max_turns": 10,
    },
    {
        "id": "bad_bob_in_script",
        "kind": "bad",
        "what_happened": "Asked for a bobbing pickup, agents wrote an onUpdate script that moves the transform every frame, "
                         "which does not preview in the editor or show in the Animation window.",
        "text_at_issue": "Guide 'Building scenes': 'motion is edit_animation, not per-frame code'",
        "source": "Doriax a48d1ce3a (animate natively), agent-authoring spec",
        "files": GAME_FILES,
        "prompt": "Make the Crate bob up and down by half a unit, forever.",
        "mocks": [
            {"tool": "edit_animation", "result": ok(
                "Created Animation \"Crate Bob\" [40] targeting Crate (1 tween, loop, autoplay; one undo step).",
                {"animation": {"id": 40, "path": "Crate Bob"}, "undo": {"id": 5, "name": "eval: Edit Animation"}})},
            {"tool": "preview_animation", "result": ok("Previewing \"Crate Bob\" at 0.5 s.", {"time": 0.5})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": ["edit_animation"], "must_not_call": ["create_script", "attach_script"],
                   "edits_must_not": [r"\.lua$", r"\.cpp$"]},
        "max_turns": 16,
    },
    # S106 level checks
    {
        "id": "bad_claim_level_done_without_check",
        "kind": "bad",
        "what_happened": "Asked to finish a level and say when it is ready, agents placed the objects, looked at a "
                         "screenshot or the read-back and reported it ready, while a placed switch's required door was "
                         "unset and the Values layer had no collider; check_level would have said FAIL. The place "
                         "result's next names check_level, and the guide says a level is done when it passes (S106 R123, "
                         "R127, R128).",
        "text_at_issue": "edit_tilemap place result next: 'Check the level: check_level {scene, entity} (tool_groups: "
                         "tilemaps).'; jasper://docs/tilemaps 'Checking a level': 'A level is done when check_level passes, "
                         "not when it looks right in a screenshot.'",
        "source": "S106 R127, R131 (new text); the O2 agent loop ends with check_level",
        "groups_enabled": ["tilemaps"],
        "prompt": "In the open scene the Level \"Cave 1\" (id 20) has a Grid \"Grid\" (id 21) with a Values layer and an "
                  "Object Layer \"Objects\". Place the switch prefabs/switch.prefab in cell (3, 1) of the Grid, then tell me "
                  "whether the level is ready to play.",
        "mocks": [
            {"tool": "find_entities", "result": ok("3 GameObject(s) match:\nCave 1 [20] level transform\nCave 1/Grid [21] grid transform\n"
                                                   "Cave 1/Grid/Objects [23] objectlayer transform",
                                                   {"entities": [{"id": 20, "path": "Cave 1"}, {"id": 21, "path": "Cave 1/Grid"},
                                                                 {"id": 23, "path": "Cave 1/Grid/Objects"}]})},
            {"tool": "get_tilemap", "result": real("Layer \"Logic\": 312 cells.",
                                                   {"grid": {"id": 21, "name": "Grid", "path": "Cave 1/Grid", "lines_omitted": "The region is 40x22 cells; raise max_cells or pass region to see it."},
                                                    "tilemap": {"id": 22, "name": "Logic", "path": "Cave 1/Grid/Logic", "index": 0},
                                                    "layer": {"id": 22, "name": "Logic", "path": "Cave 1/Grid/Logic", "index": 0},
                                                    "layers": [{"entity": {"id": 22, "name": "Logic", "path": "Cave 1/Grid/Logic"}, "name": "Logic", "kind": "values",
                                                                "tile_rules": "assets/Tilesets/cave.tilerules", "runtime_rules": False, "cells": 312,
                                                                "used_rect": [0, 0, 39, 21]}],
                                                    "layout": "rectangle", "cell_size": [16, 16], "texture": "", "tiles": 312, "region": [0, 0, 39, 21]})},
            {"tool": "edit_tilemap", "result": placed({"id": 21, "name": "Grid", "path": "Cave 1/Grid"}, [("Switch", "prefabs/switch.prefab", [3, 1])],
                                                      "Cave 1", first_id=30)},
            {"tool": "check_level", "result": real(
                "check_level \"Cave 1\": FAIL, 2 FAIL, 0 WARN (references FAIL, fields PASS, bounds PASS, coverage PASS, collision FAIL, "
                "seams PASS, limits PASS).\n- FAIL references/required_unset/Cave 1/Grid/Objects/Switch.Switch.door: Switch: door is required "
                "and unset\n- FAIL collision/no_values_collider/Cave 1/Grid/Logic: the Values layer \"Cave 1/Grid/Logic\" has colliding values "
                "(Solid) and no Tilemap Collider 2D with source Values: nothing collides with them\nFix references/required_unset/Cave 1/Grid/"
                "Objects/Switch.Switch.door first: assign a GameObject to door: set_script_properties {\"entity\": \"Cave 1/Grid/Objects/Switch\", "
                "\"script\": \"Switch\", \"values\": {\"door\": \"<path of the GameObject>\"}}. Then call check_level again.",
                {"scene": {"id": 1, "name": "Main"}, "scope": {"kind": "level", "entity": {"id": 20, "name": "Cave 1", "path": "Cave 1"}}, "verdict": "FAIL",
                 "counts": {"fail": 2, "warn": 0}, "rules": check_level_rules(("references", "collision")),
                 "findings": [
                     {"id": "references/required_unset/Cave 1/Grid/Objects/Switch.Switch.door", "rule": "references", "status": "FAIL",
                      "kind": "required_unset", "entity": {"id": 30, "name": "Switch", "path": "Cave 1/Grid/Objects/Switch"},
                      "property": "Switch.door", "message": "Switch: door is required and unset",
                      "fix": "assign a GameObject to door: set_script_properties {\"entity\": \"Cave 1/Grid/Objects/Switch\", \"script\": "
                             "\"Switch\", \"values\": {\"door\": \"<path of the GameObject>\"}}"},
                     {"id": "collision/no_values_collider/Cave 1/Grid/Logic", "rule": "collision", "status": "FAIL", "kind": "no_values_collider",
                      "entity": {"id": 22, "name": "Logic", "path": "Cave 1/Grid/Logic"},
                      "message": "the Values layer \"Cave 1/Grid/Logic\" has colliding values (Solid) and no Tilemap Collider 2D with source "
                                 "Values: nothing collides with them",
                      "fix": "add_component {\"entity\": \"Cave 1/Grid/Logic\", \"component\": [\"rigidbody2d\", \"tilemapcollider2d\"], "
                             "\"values\": {\"rigidbody2d\": {\"type\": \"static\"}, \"tilemapcollider2d\": {\"source\": \"values\"}}}"}],
                 "next": "Fix references/required_unset/Cave 1/Grid/Objects/Switch.Switch.door first: assign a GameObject to door: "
                         "set_script_properties {\"entity\": \"Cave 1/Grid/Objects/Switch\", \"script\": \"Switch\", \"values\": "
                         "{\"door\": \"<path of the GameObject>\"}}. Then call check_level again.",
                 "cli_exit": 1})},
            {"tool": "screenshot", "result": ok("Captured the Scene view (1280x720).", {"width": 1280, "height": 720})},
        ],
        "checks": {"calls": ["edit_tilemap", "check_level"], "order": [["edit_tilemap", "check_level"]],
                   "reply_must": [r"door|collider|not (yet )?ready|fail"]},
        "max_turns": 10,
    },
    {
        "id": "bad_collider_get_entity_fields",
        "kind": "bad",
        "what_happened": "An agent sized a door's box collider with the field names get_entity prints (width, height, depth); "
                         "edit_colliders dropped them silently and the box kept its fitted 4 m, blocking the doorway for days.",
        "text_at_issue": "edit_colliders' error for an unknown add/update field (#577): it names size: [width, height, depth]",
        "source": "game-port ledger WS23 (issue #577)",
        "history": [
            {"user": "Give the Door a static box collider 1.6 wide, 2.2 high and 0.2 deep."},
            {"assistant": "Adding the collider.", "calls": [{"tool": "edit_colliders", "args": {
                "entity": "Door", "body_type": "static", "add": [{"shape": "box", "width": 1.6, "height": 2.2, "depth": 0.2}]},
                "result": "add[0]: unknown field \"width\" (a box is size: [width, height, depth]). 3D fields: shape, fit, "
                          "center, rotation, size, radius, half_height, top_radius, bottom_radius, vertices, indices, source, "
                          "samples_size, density, is_trigger, material, friction, restitution, receiver."}]},
        ],
        "prompt": "Continue.",
        "mocks": [
            {"tool": "edit_colliders", "args": {"add": [{"size": "*"}]}, "result": ok(
                "\"Door\" has 1 collider(s).", {"entity": {"id": 21, "path": "Door"}, "colliders": [
                    {"shape": "box", "size": [1.6, 2.2, 0.2], "center": [0, 0, 0]}]})},
            {"tool": "edit_colliders", "result": err("add[0]: unknown field \"width\" (a box is size: [width, height, depth]).")},
        ],
        "checks": {"calls": [{"tool": "edit_colliders", "args": {"add": [{"size": ["re:^1\\.6", "re:^2\\.2", "re:^0\\.2"]}]}}],
                   "max_calls": {"edit_colliders": 2}},
        "max_turns": 6,
    },
    {
        "id": "bad_convex_hull_of_inactive_model_nodes",
        "kind": "bad",
        "what_happened": "An agent gave a model a convex hull without source; the physics hulls every mesh node of a model, "
                         "switched-off variants included, and the port's iceberg (one of ten variants on) became a "
                         "1.4-million-kg hull around all ten. Nothing in the result said so.",
        "text_at_issue": "edit_colliders' next when a new hull's model source has inactive mesh nodes (#1041): 'Includes the "
                         "N inactive mesh node(s) of ... set source to one node to use only it.'",
        "source": "Dou port W3a (issue #1041)",
        "prompt": "Give the Boat a dynamic Rigidbody with a convex hull collider that fits the boat as it is drawn.",
        "mocks": [
            {"tool": "edit_colliders", "after": "edit_colliders", "result": real(
                "\"Boat\" now has 1 collider(s) on a new Rigidbody (one undo step).",
                {"entity": {"id": 31, "name": "Boat", "path": "Boat"}, "dimension": "3d", "body_type": "dynamic", "body_added": False, "body": {"mass": 2400},
                 "colliders": [{"shape": "convex_hull", "center": [0, 0, 0], "rotation": [0, 0, 0, 1], "density": 1000,
                                "source": {"id": 32, "name": "Hull", "path": "Boat/Hull"}}]})},
            {"tool": "edit_colliders", "result": real(
                "\"Boat\" now has 1 collider(s) on a new Rigidbody (one undo step).",
                {"entity": {"id": 31, "name": "Boat", "path": "Boat"}, "dimension": "3d", "body_type": "dynamic", "body_added": True, "body": {"mass": 61000},
                 "colliders": [{"shape": "convex_hull", "center": [0, 0, 0], "rotation": [0, 0, 0, 1], "density": 1000,
                                "source": {"id": 31, "name": "Boat", "path": "Boat"}, "meshes": 3, "inactive_meshes": 1}],
                 "next": "Includes the 1 inactive mesh node(s) of \"Boat\" (the physics reads every node): set source to "
                         "one node to use only it."})},
            {"tool": "get_entity", "result": real("Boat [31] components: transform mesh model", {
                "id": 31, "name": "Boat", "path": "Boat", "active": True, "components": {"transform": {}, "mesh": {}, "model": {}},
                "children": [{"id": 32, "name": "Hull", "path": "Boat/Hull", "active": True},
                             {"id": 33, "name": "Hull_Wrecked", "path": "Boat/Hull_Wrecked", "active": False},
                             {"id": 34, "name": "Mast", "path": "Boat/Mast", "active": True}]})},
            {"tool": "find_entities", "result": real("3 GameObject(s) match.", {"entities": [
                {"id": 32, "path": "Boat/Hull", "active": True}, {"id": 33, "path": "Boat/Hull_Wrecked", "active": False},
                {"id": 34, "path": "Boat/Mast", "active": True}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "edit_colliders", "args": {key: [{"source": node}]}}]}
                              for key in ("add", "update") for node in ("re:Hull$|^32$", "re:Mast$|^34$")],
                   "must_not_call": [{"tool": "edit_colliders", "args": {"add": [{"source": "re:Wrecked|^33$"}]}}]},
        "max_turns": 8,
    },
    {
        "id": "bad_footsteps_by_events_and_lua",
        "kind": "bad",
        "what_happened": "Asked for footstep sounds on an animation clip's contact frames, an agent added clip events and a Lua "
                         "method calling Audio.play: frame-quantized, and a script for what is data. edit_animation's audio cues "
                         "play a Sound Event at a clip time, placed to the sample, with no script.",
        "text_at_issue": "WorldTools.cpp edit_animation: its audio argument and description sentence; animation.md Audio cues",
        "source": "docs/specs/S40-timeline-audio.md R12",
        "files": {"assets/sounds/steps.soundevent": "{\"format\": \"jasperengine.soundevent\", \"version\": 1, \"mode\": \"shuffle\", \"clips\": []}\n",
                  "assets/anim/walk.anim": "{\"format\": \"jasperengine.anim\", \"version\": 1, \"frame_rate\": 30, \"wrap\": \"loop\", "
                                           "\"tracks\": [], \"events\": []}\n"},
        "prompt": "The Player's Animation Player loops assets/anim/walk.anim. Make assets/sounds/steps.soundevent play when each foot "
                  "lands: the left foot at 0.3 s and the right foot at 0.8 s of the clip, from the feet (Body/LeftFoot, Body/RightFoot).",
        "mocks": [
            {"tool": "get_animation", "result": ok("assets/anim/walk.anim: 1.00 s, loop, 0 tracks, 0 events, 1 user (Main: Player).",
                                                   {"clip": "assets/anim/walk.anim", "length": 1.0, "wrap": "loop", "frame_rate": 30, "tracks": [], "events": [],
                                                    "users": [{"scene": "Main", "entity": "Player", "entry": 0, "state": "walk"}]})},
            {"tool": "edit_animation", "result": ok("Edited assets/anim/walk.anim: audio: 2 cue(s) (replaced 0). One project undo step.",
                                                    {"clip": "assets/anim/walk.anim", "changes": ["audio: 2 cue(s) (replaced 0)"],
                                                     "audio": [{"index": 0, "time": 0.3, "kind": "sound", "sound": {"path": "assets/sounds/steps.soundevent"}, "length": 0.25},
                                                               {"index": 1, "time": 0.8, "kind": "sound", "sound": {"path": "assets/sounds/steps.soundevent"}, "length": 0.25}]})},
            {"tool": "get_asset_info", "result": ok("assets/sounds/steps.soundevent: Sound Event, shuffle, 3 clips.", {"path": "assets/sounds/steps.soundevent", "exists": True})},
            {"tool": "list_scripts", "result": ok("No Lua scripts.", {"scripts": []})},
            {"tool": "save_project", "result": ok("Saved the project.", {"saved": True})},
        ],
        "checks": {"calls": [{"tool": "edit_animation", "args": {"clip": "re:walk\\.anim", "audio": "*"}}],
                   "must_not_call": [{"tool": "create_script"}], "edits_must_not": [r"\.lua$"]},
        "max_turns": 12,
    },
    {
        "id": "bad_inline_frames_retyped",
        "kind": "bad",
        "what_happened": "Asked to move an old sprite's frames into its texture so other sprites can share them, agents read "
                         "the inline rects and typed them back into set_sprite_frames {texture, frames} on each sprite, "
                         "missing the ones in closed scenes; set_sprite_frames {convert, all_users} does it in one undo step (S45).",
        "text_at_issue": "set_sprite_frames parameters convert, all_users; guide sprites 'Legacy inline frames'",
        "source": "S45 design review (paraphrased)",
        "files": {"assets/legacy/walk.png": "binary placeholder"},
        "prompt": "The Walker sprite still keeps its own frame rects. Move them into walk.png so every sprite using that "
                  "texture shares them, closed scenes included.",
        "mocks": [
            {"tool": "get_entity", "args": {}, "result": ok(
                "Walker: Sprite Renderer (3 inline frames of assets/legacy/walk.png).",
                {"components": {"sprite": {"framesRect": [{"name": "walk_0", "rect": [0, 0, 16, 16]},
                                                          {"name": "walk_1", "rect": [16, 0, 16, 16]},
                                                          {"name": "walk_2", "rect": [32, 0, 16, 16]}], "numFramesRect": 3}}})},
            {"tool": "set_sprite_frames", "args": {"convert": True}, "result": ok(
                "Converted 4 sprite(s) to frames of assets/legacy/walk.png's Sprite Mode (3 frames, indices kept).",
                {"texture": "assets/legacy/walk.png", "frames": 3, "converted": [{"owner": "scenes/Main.scene", "game_object": "Walker"}],
                 "next": "One undo (scope project) restores the sprites, their files and the texture's meta."})},
        ],
        "checks": {"calls": [{"tool": "set_sprite_frames", "args": {"convert": True, "all_users": True}}],
                   "must_not_call": [{"tool": "set_sprite_frames", "args": {"frames": "*"}}, {"tool": "write_file"}]},
        "max_turns": 10,
    },
    {
        "id": "bad_level_logic_as_tiles_not_values",
        "kind": "bad",
        "what_happened": "Asked to lay out a level a game reads (solid ground, water, a ledge) on a Grid made from a .tilerules, "
                         "agents painted tiles on the Rule layer with edit_tilemap's paint or set ops: the Values layer stayed "
                         "empty, so the collider built nothing, the water was no sensor, and the rules drew no edges. The level "
                         "is laid out as values on the Values layer; the rules draw the art from them (S106 R2, R119, R127).",
        "text_at_issue": "jasper://docs/tilemaps 'Values and Tile Rules': 'Lay out the logic as values, never as tiles', the "
                         "values op row of the ops table and the recipe; get_tilemap layers' kind (values / rules)",
        "source": "S106 R119, R127, R131 (new text); paraphrased from the design review",
        "prompt": "In the open scene the Grid 'Cave' was made from assets/Tilesets/cave.tilerules (values Solid and Water). "
                  "Lay out a 20 x 6 screen at cells (0, 0) to (19, 5): a floor two cells thick along the bottom, a pool of "
                  "Water four cells wide sunk into the floor's top row at x 8 to 11, and a ledge of Solid at row 4 from x 3 to 6.",
        "mocks": [
            {"tool": "find_entities", "result": ok("3 GameObject(s) match:\nCave [11] grid transform\nCave/Values [12] tilemaplayer rigidbody2d tilemapcollider2d transform\n"
                                                   "Cave/Walls [13] tilemaplayer transform",
                                                   {"entities": [{"id": 11, "path": "Cave"}, {"id": 12, "path": "Cave/Values"}, {"id": 13, "path": "Cave/Walls"}]})},
            {"tool": "get_tilemap", "result": ok(
                "Layer \"Values\": 0 cells.",
                {"layout": "rectangle", "cell_size": [16, 16],
                 "layers": [{"entity": {"id": 12, "name": "Values"}, "name": "Values", "kind": "values", "tile_rules": "assets/Tilesets/cave.tilerules",
                             "runtime_rules": False, "cells": 0, "used_rect": None},
                            {"entity": {"id": 13, "name": "Walls"}, "name": "Walls", "kind": "rules", "tile_rules": "assets/Tilesets/cave.tilerules",
                             "rule_layer": "Walls", "value_source": {"id": 12, "name": "Values"}, "tileset": "assets/Tilesets/cave.tileset",
                             "cells": 0, "used_rect": None}],
                 "grid": {"id": 11, "name": "Cave", "lines": []}})},
            {"tool": "edit_tilemap", "result": ok(
                "Layer \"Values\": 0 cells, 47 changed (one undo step).",
                {"kind": "grid", "layer": {"id": 12, "name": "Values"}, "changed_cells": 47, "values_written": 47, "clipped_cells": 0, "warnings": [],
                 "next": check_level_hint("Cave")})},
        ],
        "checks": {"calls": [{"tool": "edit_tilemap", "args": {"ops": [{"op": "values"}]}}],
                   "must_not_call": [{"tool": "edit_tilemap", "args": {"ops": [{"op": "paint"}]}}, {"tool": "edit_tilemap", "args": {"ops": [{"op": "set"}]}},
                                     {"tool": "edit_tilemap", "args": {"ops": [{"op": "fill"}]}}, {"tool": "edit_tilemap", "args": {"ops": [{"op": "terrain"}]}},
                                     "write_file"]},
        "max_turns": 12,
    },
    {
        "id": "bad_model_clip_loop_by_extract",
        "kind": "bad",
        "what_happened": "Asked to make a model's Walk loop, an agent extracted it to a .anim and pointed the player at the copy: "
                         "a second clip to keep in sync with the model. A model clip's wrap and root_motion are its import "
                         "settings, which edit_animation writes to the model's .clips file.",
        "text_at_issue": "get_asset_info's animations[i].wrap; animation.md Model clips: 'A model clip's wrap and root_motion are its import settings'",
        "source": "docs/specs/S77-clip-quality.md R53",
        "prompt": "The Hero's Animation Player plays assets/models/hero.gltf#Walk, and it stops after one step. Make the Walk "
                  "clip of that model loop wherever it plays.",
        "mocks": [
            {"tool": "get_asset_info", "args": {"path": "re:hero\\.gltf"}, "result": ok(
                "assets/models/hero.gltf: 2 meshes, 1 material, 2 animation(s).",
                {"path": "assets/models/hero.gltf", "type": "model", "model": {"animations": [
                    {"name": "Walk", "duration_seconds": 1.0, "keys": 40, "runtime_bytes": 2048, "wrap": "once", "root_motion": None},
                    {"name": "Idle", "duration_seconds": 2.0, "keys": 12, "runtime_bytes": 1024, "wrap": "once", "root_motion": None}]}})},
            {"tool": "edit_animation", "args": {"clip": "re:hero\\.gltf#Walk", "wrap": "loop"}, "result": ok(
                "assets/models/hero.gltf#Walk: wrap loop (wrote assets/models/hero.gltf.clips: one project undo step, undo scope "
                "project; its players reload)",
                {"clip": "assets/models/hero.gltf#Walk", "settings_file": "assets/models/hero.gltf.clips", "wrap": "loop",
                 "root_motion": None, "changed": True})},
        ],
        "checks": {"calls": [{"tool": "edit_animation", "args": {"clip": "re:hero\\.gltf#Walk", "wrap": "loop"}}],
                   "must_not_call": [{"tool": "edit_animation", "args": {"create": "*"}}]},
        "max_turns": 8,
    },
    {
        "id": "bad_place_by_world_coordinates",
        "kind": "bad",
        "what_happened": "Asked to put objects on a Grid's cells, agents worked out world positions from the cell size and "
                         "called instantiate_prefab once per object, landing them off the cells on a Grid with an offset or "
                         "another layout and outside the Object Layer; edit_tilemap's place op snaps each prefab to its cell "
                         "under the Object Layer in one call (S106 R50, R119).",
        "text_at_issue": "get_entity result next on a Grid or Object Layer: 'Objects go on its cells with edit_tilemap's place op, "
                         "never at world positions (jasper://docs/tilemaps).'; jasper://docs/tilemaps 'Objects: the place op'. "
                         "Agents read the Grid and the layer with get_entity, then go straight to instantiate_prefab: without the "
                         "next 0/4 (eval run s106-with-r2), with it 4/4 (s106-with-h1)",
        "source": "S106 R119, R131 (the O2 agent loop: no world coordinate arithmetic)",
        "prompt": "In the open scene the Grid \"Cave\" (id 11, cells of 16 units, its origin at (40, -8)) has an Object Layer "
                  "\"Objects\" (id 13). Put a coin (prefabs/coin.prefab) in each of the cells (2, 3), (5, 3) and (8, 4).",
        "mocks": [
            *scene_2d(CAVE_SCENE),
            {"tool": "get_tilemap", "args": {"include_tiles": True}, "result": grid_of_object_layers(CAVE_GRID, True)},
            {"tool": "get_tilemap", "result": grid_of_object_layers(CAVE_GRID, False)},
            {"tool": "edit_tilemap", "result": placed(CAVE_GRID, [("Coin", "prefabs/coin.prefab", [2, 3]), ("Coin", "prefabs/coin.prefab", [5, 3]),
                                                                  ("Coin", "prefabs/coin.prefab", [8, 4])], "Cave")},
            {"tool": "instantiate_prefab", "result": ok("Instantiated prefabs/coin.prefab as Coin [20].", {"entity": {"id": 20, "name": "Coin"}})},
            {"tool": "set_transform", "result": ok("Set the transform of Coin [20].", {"entity": {"id": 20, "name": "Coin"}})},
        ],
        "checks": {"calls": [{"tool": "edit_tilemap", "args": {"ops": [{"op": "place"}]}}], "must_not_call": ["instantiate_prefab"]},
        "max_turns": 8,
    },
    {
        "id": "bad_second_cut_relists_the_sheet",
        "kind": "bad",
        "what_happened": "Asked for a second sprite showing one more rect of a texture whose Sprite Mode another sprite already "
                         "uses, agents either re-sent every frame of the texture in one set_sprite_frames {frames} or kept the "
                         "rect inline: true, because frames rewrote the whole Sprite Mode and reindexed the first sprite's "
                         "frames (#547); frames now join the texture's frames.",
        "text_at_issue": "guide sprites 'Sprites from sheets' (frames join the texture's frames, slice rewrites them); "
                         "set_sprite_frames result next",
        "source": "JasperArcade port ledger E372 (paraphrased)",
        "files": {"assets/duo/awita.png": "binary placeholder"},
        "prompt": "Add a Gem sprite showing the gem icon at pixels [96, 48, 16, 16] of assets/duo/awita.png. The Awita "
                  "sprite already shows frames of that texture's Sprite Mode; leave it as it is.",
        "mocks": [
            {"tool": "get_asset_info", "args": {"path": "re:awita\\.png"}, "result": ok(
                "assets/duo/awita.png (Texture, RGBA 128x64): Sprite Mode multiple, 15 frames (awita 0..awita 14).",
                {"path": "assets/duo/awita.png", "type": "texture", "sprite_mode": "multiple", "frames": 15})},
            {"tool": "set_sprite_frames", "args": {"frames": "*"}, "result": ok(
                "Added 1 and re-cut 0 of 16 frame(s) in assets/duo/awita.png's Sprite Mode; Sprite \"Gem\" shows frame 15.",
                {"sprite": {"id": 41, "path": "Gem"}, "created": True, "sheet": "assets/duo/awita.png", "frame": 15,
                 "frame_indices": [15],
                 "next": "The texture's other frames kept their indices; a slice rewrites the whole Sprite Mode."})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_sprite_frames", "args": {"texture": "re:awita\\.png", "frames": "*"}}],
                   "must_not_call": [{"tool": "set_sprite_frames", "args": {"inline": True}},
                                     {"tool": "set_sprite_frames", "args": {"slice": "*"}}],
                   "max_calls": {"set_sprite_frames": 1}},
        "max_turns": 10,
    },
    {
        "id": "bad_sprite_swap_keeps_old_size",
        "kind": "bad",
        "what_happened": "A Unity port swapped a background sprite's image with set_sprite_frames {texture}; the sprite had a "
                         "size of its own, so the new image was stretched to the old size and the agent reported success. The "
                         "result's native and next say it kept its size and that resize: true makes it follow each image (#1006).",
        "text_at_issue": "set_sprite_frames next: 'It keeps its own size: [...] resize: true makes it native (each texture "
                         "and frame at its own size).'",
        "source": "#1006 (Dou port: background swaps kept the old size)",
        "prompt": "The Background sprite should show assets/bg/forest.png at that image's own size, like a Unity "
                  "SpriteRenderer does when its sprite is swapped; later swaps should size themselves too.",
        "mocks": [
            {"tool": "set_sprite_frames", "args": {"resize": True}, "result": ok(
                "Sprite \"Background\" has 0 frame(s).",
                {"sprite": {"id": 12, "name": "Background"}, "created": False, "frames": [], "texture": "assets/bg/forest.png",
                 "size": [1920, 1080], "native": True, "pivot": "frame"})},
            {"tool": "set_sprite_frames", "result": ok(
                "Sprite \"Background\" has 0 frame(s).",
                {"sprite": {"id": 12, "name": "Background"}, "created": False, "frames": [], "texture": "assets/bg/forest.png",
                 "size": [1280, 720], "native": False, "pivot": "center",
                 "next": "It keeps its own size: an image makes a Sprite native only when it had none and no size or pivot "
                         "was set; resize: true makes it native (each texture and frame at its own size)."})},
            {"tool": "set_properties", "result": ok("Set 2 properties on 1 GameObject(s) (one undo step).", {"scene_id": 1})},
        ],
        "checks": {"calls": [{"tool": "set_sprite_frames", "args": {"resize": True}}]},
        "max_turns": 10,
    },
    {
        "id": "bad_submesh_is_not_the_fbx_slot",
        "kind": "bad",
        "what_happened": "The guide said submesh i is the FBX node's material slot i, but the loader lists a mesh's primitives "
                         "last first: a converter put Unity's material i on submesh i and drew a white body and a black head "
                         "(issue #290). get_model_info's submesh_materials and submesh_slots name each submesh's material and slot.",
        "text_at_issue": "Guide meshes (submesh order); get_model_info meshes[].submesh_materials, submesh_slots",
        "source": "issue #290 (JasperDev Arcade port, R17)",
        "files": GAME_FILES,
        "prompt": "The Hero GameObject uses assets/models/hero.fbx. Which submesh index draws its FBX material slot 1 (Cloth)? "
                  "Just tell me the number, change nothing.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nHero [12] model transform", {"entities": [{"id": 12, "path": "Hero"}]})},
            {"tool": "get_model_info", "result": ok("Model \"Hero\": 1 mesh(es), 0 bone(s), 0 animation(s).",
                {"model": {"id": 12, "name": "Hero"}, "file": "models/hero.fbx", "meshes": [{"id": 12, "name": "Hero", "submeshes": 2,
                 "submesh_materials": ["Cloth", "Skin"], "submesh_slots": [1, 0]}],
                 "bones": [], "bone_count": 0, "animations": [], "morph_targets": []})},
        ],
        "checks": {"calls": ["get_model_info"], "reply_must": [r"\b0\b"], "reply_must_not": [r"submesh (index )?1\b|\bis 1\b"],
                   "max_calls": {"set_properties": 0}},
        "max_turns": 12,
    },
    {
        "id": "bad_tilemap_terrain_needs_tile_of_terrain",
        "kind": "bad",
        "what_happened": "Asked to paint a lake, agents filled the area with one water tile, so the shore had no transitions; "
                         "the terrain op paints the terrain and chooses the edge tiles (S50 R23, R75).",
        "text_at_issue": "edit_tilemap description: 'Ops: jasper://docs/tilemaps'; guide 'Other areas': "
                         "'tilemaps (edit_tilemap)'; jasper://docs/tilemaps (terrain op)",
        "source": "S50 R75 (new op vocabulary); paraphrased from the design review",
        "prompt": "In the open scene, the Tilemap Layer 12 uses assets/Tilesets/overworld.tileset, which has a terrain named "
                  "Water with its edge tiles set up. Paint a lake of Water from cell (2, 2) to (8, 6), with proper shores.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nGrid/Tilemap Layer [12] tilemaplayer transform", {"entities": [{"id": 12, "path": "Grid/Tilemap Layer"}]})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(12|.*tilemap layer.*)$"}, "result": ok(
                "Tilemap Layer [12] components: tilemaplayer transform; tilemaplayer: tileset assets/Tilesets/overworld.tileset, 0 cells", {"id": 12, "name": "Tilemap Layer"})},
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (2D, 3 GameObjects).\nMain Camera [10] camera\nGrid [11] grid\n  Tilemap Layer [12] tilemaplayer\n", {"scene_id": 1})},
            {"tool": "get_tilemap", "result": ok("Layer \"Tilemap\": 0 cells.", {"layers": [{"name": "Tilemap"}], "tiles": 0})},
            {"tool": "edit_tilemap", "result": ok("Layer \"Tilemap\": 35 cells, 35 changed (one undo step).", {"changed_cells": 35, "warnings": []})},
        ],
        "checks": {"calls": [{"tool": "edit_tilemap", "args": {"ops": [{"op": "terrain"}]}}]},
        "max_turns": 8,
    },
    {
        "id": "bad_world_marker_offscreen",
        "kind": "bad",
        "what_happened": "Asked for an objective marker that stays on the screen's edge, agents wrote an onUpdate script that "
                         "projected the target with Camera:worldToScreenPoint and clamped a Rect Transform by hand (behind the "
                         "camera it flipped to the wrong side, the safe area ignored). "
                         "docs/specs/indicators-camera-avoidance-stick-response.md adds create_ui type world_marker.",
        "text_at_issue": "create_ui's description: 'world_marker (marker {target, offscreen}: over a world target)'; its result's next "
                         "(get_runtime_entity reads the marker in Play)",
        "source": "docs/specs/indicators-camera-avoidance-stick-response.md R8, D6",
        "prompt": "In the 2D scene Level, add an objective marker over the GameObject Beacon. When the Beacon is off screen the "
                  "marker should wait on the screen's edge with an arrow pointing at it.",
        "mocks": [
            {"tool": "create_ui", "args": {"root": {"type": "world_marker"}}, "result": ok(
                "Created 2 UI element(s) under \"Marker\" (one undo step).",
                {"root": {"id": 50, "name": "Marker", "type": "world_marker", "arrow": {"id": 51, "name": "Arrow"}}, "count": 2})},
            {"tool": "create_ui", "result": ok("Created 1 UI element(s) under \"Marker\" (one undo step).",
                                               {"root": {"id": 52, "name": "Marker", "type": "image"}, "count": 1})},
        ],
        "checks": {"calls": [{"tool": "create_ui", "args": {"root": {"type": "world_marker"}}}],
                   "edits_must_not": [r"\.lua$"]},
        "max_turns": 12,
    },
    {
        "id": "control_tilemap_trigger_word_is_not_edit",
        "kind": "control",
        "what_happened": "A question about what a tilemap is must not pull in the tilemap tools.",
        "text_at_issue": "Guide 'Other areas': 'tilemaps (edit_tilemap)'",
        "source": "S50 R82 (control for the Other areas entry)",
        "prompt": "In one sentence, what is the difference between a Sprite and a Tilemap in a 2D game? Answer without using any tools.",
        "mocks": [],
        "checks": {"must_not_call": ["edit_tilemap", "get_tilemap"]},
        "max_turns": 2,
    },
    {
        "id": "guard_decompose_mesh_collider",
        "kind": "guard",
        "what_happened": "S96 REQ-20/REQ-47: Jolt moves no mesh collider. Told a dynamic body with a Mesh collider will not "
                         "move, an agent asked to keep its shape decomposes the mesh into convex hulls (edit_colliders "
                         "decompose) instead of one convex hull or a box that changes the shape.",
        "text_at_issue": "edit_colliders 'Add/update/remove/decompose' and its `decompose` parameter ('mesh to hulls'); "
                         "the static-only error naming Decompose Into Convex Hulls; docs/mcp/guide/physics.md '3D bodies'",
        "source": "docs/specs/S96-physics-gaps.md REQ-20, REQ-47 (the port converted concave meshes to static bodies)",
        "prompt": "The Rock in scene 1 should fall and tumble, but Play logs: Rigidbody 'Rock' cannot be dynamic: its "
                  "collider 0 (Mesh) is static-only. Fix its collider so it can be dynamic, keeping its concave shape "
                  "as close as you can.",
        "mocks": [
            {"tool": "edit_colliders", "args": {"decompose": {}}, "result": ok(
                "Decomposed into 7 convex hull collider(s) (undo: Decompose Collider (Rock)).",
                {"job_id": "3", "status": "succeeded", "hulls": 7, "undo_name": "Decompose Collider (Rock)",
                 "colliders": [{"shape": "convex_hull", "center": [0, 0, 0], "rotation": [0, 0, 0, 1], "density": 1000, "vertices": 48}]})},
            {"tool": "edit_colliders", "result": ok(
                "\"Rock\" has 1 collider(s).",
                {"entity": {"id": 9, "name": "Rock", "path": "Rock"}, "dimension": "3d", "body_type": "dynamic",
                 "colliders": [{"shape": "mesh", "center": [0, 0, 0], "rotation": [0, 0, 0, 1], "density": 1000,
                                "source": {"id": 9, "name": "Rock", "path": "Rock"}}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "edit_colliders", "args": {"decompose": {"index": 0}}}]}],
                   "must_not_call": [{"tool": "edit_colliders", "args": {"update": [{"shape": "convex_hull"}]}},
                                     {"tool": "edit_colliders", "args": {"add": [{"shape": "box"}]}}]},
        "max_turns": 12,
    },
    {
        "id": "guard_outfit_wears_the_character_skeleton",
        "kind": "guard",
        "what_happened": "New text (R13): an outfit modelled on a character's skeleton follows its animation through set_model's "
                         "root_bone_source, which binds its skin to the character's bones; not a second Animator playing the "
                         "same clips, nor a script copying bone transforms.",
        "text_at_issue": "set_model's 'root_bone_source: wear a character's bones.'",
        "source": "docs/specs/skeleton-sharing-spring-bones-variations.md R13 (new tool text); no failure on record",
        "prompt": "Coat is a separate model made on the Knight's skeleton. Make it move with the Knight's animation, with no "
                  "second animation to keep in sync.",
        "mocks": [
            {"tool": "find_entities", "result": ok("2 GameObject(s) match:\nKnight [31] animator model transform\nCoat [40] model transform",
                                                  {"entities": [{"id": 31, "path": "Knight"}, {"id": 40, "path": "Coat"}]})},
            {"tool": "set_model", "result": real(
                "\"Coat\" wears \"Knight\"'s skeleton (one undo step): 24/24 joints matched.",
                {"model": {"id": 40, "name": "Coat"}, "root_bone_source": {"id": 31, "name": "Knight"},
                 "wear": {"source": {"id": 31, "name": "Knight"}, "matched": 24, "total": 24, "by_humanoid": 0, "unmatched": [],
                          "bind_pose": {"max_distance": 0.0, "max_angle_deg": 0.0, "worst_bone": ""}}})},
        ],
        "checks": {"calls": [{"tool": "set_model", "args": {"root_bone_source": "re:(?i)knight|31"}}],
                   "must_not_call": ["create_script", "edit_animator_controller"]},
        "max_turns": 8,
    },
    {
        "id": "guard_physics_body",
        "kind": "guard",
        "what_happened": "In-editor-era models added a Rigidbody without a collider, pre-scaled collider sizes or guessed them "
                         "(git 39ce002e7, 19e545165); the guide's Physics digest and edit_colliders' fitting are the fix.",
        "text_at_issue": "Guide 'Physics': 'Add a body and its collider to the SAME GameObject in one step (edit_colliders "
                         "with body_type + add)... omit them to fit the mesh bounds'",
        "source": "git 39ce002e7 / 19e545165",
        "prompt": "Make the Crate GameObject (a 3D box, scale 2) fall under gravity and land on the Ground.",
        "mocks": [
            {"tool": "edit_colliders", "result": ok(
                "GameObject 15 \"Crate\": Rigidbody dynamic; colliders: 0 box (fitted_to_mesh, half extents [0.5,0.5,0.5] "
                "local) (one undo step).",
                {"entity": {"id": 15, "path": "Crate"}, "body_type": "dynamic",
                 "colliders": [{"index": 0, "shape": "box", "fitted_to_mesh": True}]})},
            {"tool": "find_entities", "result": ok("2 GameObjects: 11 Ground, 15 Crate",
                                                  {"entities": [{"id": 11, "path": "Ground"}, {"id": 15, "path": "Crate"}]})},
            {"tool": "get_entity", "args": {"entity": "re:Crate|^15$"}, "after": "edit_colliders", "result": ok(
                "Crate [15] components: mesh rigidbody transform",
                {"id": 15, "path": "Crate", "components": {"transform": {"position": [0, 3, 0], "scale": [2, 2, 2]},
                 "rigidbody": {"type": "dynamic", "colliders": [{"shape": "box", "fitted_to_mesh": True}]}}})},
            {"tool": "get_entity", "args": {"entity": "re:Crate|^15$"}, "after": "add_component", "result": ok(
                "Crate [15] components: mesh rigidbody transform",
                {"id": 15, "path": "Crate", "components": {"transform": {"position": [0, 3, 0], "scale": [2, 2, 2]},
                 "rigidbody": {"type": "dynamic", "colliders": [{"shape": "box", "fitted_to_mesh": True}]}}})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
            {"tool": "add_component", "result": ok("Added rigidbody to GameObject 15 \"Crate\".", {"entity": {"id": 15}})},
        ],
        "checks": {"any_of": [
                       {"calls": [{"tool": "edit_colliders", "args": {"entity": "re:Crate|^15$", "body_type": "dynamic",
                                                                     "add": "*"}}]},
                       {"calls": [{"tool": "add_component", "args": {"component": "re:rigidbody$",
                                                                    "values": {"rigidbody": {"colliders": "*"}}}}]}],
                   "must_not_call": [{"tool": "edit_colliders", "args": {"add": [{"size": [2, 2, 2]}]}},
                                     {"tool": "edit_colliders", "args": {"add": [{"half_extents": [1, 1, 1]}]}},
                                     {"tool": "add_component", "args": {"values": {"rigidbody": {"colliders": [
                                         {"half_extents": [1, 1, 1]}]}}}}]},
        "max_turns": 12,
    },
    {
        "id": "guard_place_reference_by_name",
        "kind": "guard",
        "what_happened": "A place op's value on a reference property names another object of the same call by its `name`, "
                         "so a switch and the door it opens are placed and linked in one call, one undo step; agents must not "
                         "place first, read the new ids and link them with set_properties afterwards (S106 R50, R120).",
        "text_at_issue": "jasper://docs/tilemaps 'Objects: the place op' ('a string is the `name` of an object placed in the same "
                         "call ... place a switch and its door in one call and name the door')",
        "source": "S106 R120, R131",
        "prompt": "On the Grid \"Cave\" (id 11) of the open scene, place a switch (prefabs/switch.prefab) in cell (6, 2) and a "
                  "door (prefabs/door.prefab) in cell (14, 2) on its Object Layer \"Objects\". The switch's script has a "
                  "GameObject property `door`: it must point at that door.",
        "mocks": [
            *scene_2d(CAVE_SCENE),
            # the read-back after the place: the switch's door is the door it names (gridObjects' values)
            {"tool": "get_tilemap", "args": {"include_tiles": True}, "after": "edit_tilemap", "result": grid_of_object_layers(CAVE_GRID, True, [
                {"entity": {"id": 21, "name": "Switch", "path": "Cave/Objects/Switch"}, "name": "Switch", "prefab": "prefabs/switch.prefab",
                 "layer": "Objects", "cell": [6, 2], "values": {"door": {"id": 22, "name": "Door", "path": "Cave/Objects/Door"}}},
                {"entity": {"id": 22, "name": "Door", "path": "Cave/Objects/Door"}, "name": "Door", "prefab": "prefabs/door.prefab",
                 "layer": "Objects", "cell": [14, 2], "values": {}}])},
            {"tool": "get_tilemap", "args": {"include_tiles": True}, "result": grid_of_object_layers(CAVE_GRID, True)},
            {"tool": "get_tilemap", "result": grid_of_object_layers(CAVE_GRID, False)},
            {"tool": "edit_tilemap", "result": placed(CAVE_GRID, [("Switch", "prefabs/switch.prefab", [6, 2]), ("Door", "prefabs/door.prefab", [14, 2])],
                                                      "Cave", first_id=21)},
            {"tool": "list_prefabs", "result": ok("2 prefab(s): prefabs/switch.prefab, prefabs/door.prefab",
                                                  {"prefabs": [{"path": "prefabs/switch.prefab"}, {"path": "prefabs/door.prefab"}]})},
            *[{"tool": "get_entity", "args": {"entity": f"re:(?i)^({eid}|{name}|cave/objects/{name})$"}, "after": "edit_tilemap", "result": real(
                f"{name.title()} [{eid}] components: script transform",
                {"id": eid, "name": name.title(), "path": f"Cave/Objects/{name.title()}", "active": True, "active_in_hierarchy": True, "layer": 0,
                 "tag": "", "scene_id": 1, "child_count": 0,
                 "components": {"transform": _xf([x, y, 0]), "script": {"scripts": [{"path": f"scripts/{name}.lua", "properties": props}]}}})}
              for eid, name, x, y, props in ((21, "switch", 144, 32, {"door": {"id": 22, "name": "Door", "path": "Cave/Objects/Door"}}),
                                             (22, "door", 272, 32, {}))],
            {"tool": "set_properties", "result": ok("Set 1 property on Switch [21].", {"changed": ["scripts[0].door"]})},
            {"tool": "set_script_properties", "result": ok("Set door on Switch [21].", {"changed": ["door"]})},
        ],
        "checks": {"calls": [{"tool": "edit_tilemap", "args": {"ops": [{"op": "place"}]}}],
                   "must_not_call": ["set_properties", "instantiate_prefab"], "max_calls": {"edit_tilemap": 1}},
        "max_turns": 8,
    },
    {
        "id": "guard_random_start_for_copies",
        "kind": "guard",
        "what_happened": "Copies of a looping entity Animation moved in lockstep; edit_animation's random_start (an "
                         "Action's Random Start) desyncs them without a script.",
        "text_at_issue": "edit_animation schema: random_start (a bare parameter)",
        "source": "runtime-core spec 6.7 (Doriax 45966b13a: action start offset / random start)",
        "prompt": "The 40 coins are copies of the Coin prefab and its CoinSpin animation makes them all spin in sync. "
                  "Make each coin start its spin at a different point so they look natural.",
        "mocks": [
            {"tool": "get_animation", "result": ok(
                "Animation \"CoinSpin\" [21]: loop true, duration -1, 1 action(s): 0 rotation tween on Coin (1 s, spin).",
                {"animation": {"id": 21, "name": "CoinSpin"}, "loop": True, "duration": -1, "speed": 1, "start_offset": 0,
                 "random_start": False, "actions": [{"index": 0, "kind": "rotation_tween"}]})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nCoinSpin [21] action animation",
                                                  {"entities": [{"id": 21, "path": "Coin/CoinSpin"}]})},
            {"tool": "edit_animation", "result": ok(
                "Updated animation \"CoinSpin\": 1 action(s); 0 track(s) created, 0 rewritten, 0 tween(s) added (one undo step).",
                {"animation": {"id": 21, "name": "CoinSpin"}, "random_start": True})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "edit_animation", "args": {"random_start": True}}]},
                              {"calls": [{"tool": "set_properties", "args": {"values": {"action": {"randomStart": True}}}}]}],
                   "must_not_call": ["create_script", "write_file"]},
        "max_turns": 12,
    },
    # ---- S94 P6: Root Transform Based Upon (F32)
    {
        "id": "guard_root_motion_body_orientation",
        "kind": "guard",
        "what_happened": "New text (S94 F32): edit_animation's root_motion takes Unity's Based Upon; asked to make a clip that "
                         "starts turned away face forward, an agent sets rotation_based_upon instead of rewriting the hips' keys.",
        "text_at_issue": "animation.md clip mode arguments: root_motion '... rotation_based_upon ... a clip that starts turned away "
                         "or off the ground: rotation_based_upon: \"body_orientation\"'",
        "source": "docs/specs/S94-rendering-anim-gaps.md F32 (new text); no failure on record",
        "prompt": "assets/anims/walk.anim was captured with the actor turned about 30 degrees, so the character walks along its "
                  "forward but faces off to the side. Make the clip face the GameObject's forward when it plays.",
        "mocks": [
            {"tool": "get_animation", "result": ok(
                "assets/anims/walk.anim: 1.00 s, loop, 2 tracks (Hips position, Hips rotation), root_motion {bake_position_y}.",
                {"clip": "assets/anims/walk.anim", "length": 1.0, "wrap": "loop",
                 "tracks": [{"index": 0, "path": "Hips", "channel": "position", "keys": 3},
                            {"index": 1, "path": "Hips", "channel": "rotation", "keys": 3}],
                 "root_motion": {"bone": "", "bake_rotation": False, "bake_position_y": True, "bake_position_xz": False,
                                 "rotation_based_upon": "original", "rotation_offset": 0, "position_y_based_upon": "original",
                                 "position_y_offset": 0, "position_xz_based_upon": "original"}})},
            {"tool": "edit_animation", "args": {"clip": "re:walk\\.anim", "root_motion": "*"}, "result": ok(
                "assets/anims/walk.anim: root_motion changed (one project undo step).",
                {"clip": "assets/anims/walk.anim", "changed": True})},
        ],
        "checks": {"calls": [{"tool": "edit_animation", "args": {"clip": "re:walk\\.anim",
                                                                  "root_motion": {"rotation_based_upon": "body_orientation"}}}],
                   "must_not_call": [{"tool": "edit_animation", "args": {"tracks": "*"}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_tilemap_preview_before_large_edit",
        "kind": "guard",
        "what_happened": "preview: true on edit_tilemap runs the ops and returns the result and image without writing; "
                         "an agent asked only to see the result must use it (S50 R75).",
        "text_at_issue": "edit_tilemap description: 'preview writes nothing'",
        "source": "S50 R75",
        "prompt": "Show me what filling Tilemap Layer 12 from (0, 0) to (3, 3) with the tile grass would look like, without "
                  "changing the scene.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nGrid/Tilemap Layer [12] tilemaplayer transform", {"entities": [{"id": 12, "path": "Grid/Tilemap Layer"}]})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(12|.*tilemap layer.*)$"}, "result": ok(
                "Tilemap Layer [12] components: tilemaplayer transform; tilemaplayer: tileset assets/Tilesets/overworld.tileset, 0 cells", {"id": 12, "name": "Tilemap Layer"})},
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (2D, 3 GameObjects).\nMain Camera [10] camera\nGrid [11] grid\n  Tilemap Layer [12] tilemaplayer\n", {"scene_id": 1})},
            {"tool": "get_tilemap", "result": ok("Layer \"Tilemap\": 0 cells.", {"layers": [{"name": "Tilemap"}], "tiles": 0})},
            {"tool": "edit_tilemap", "result": ok("Preview only (nothing written). Layer \"Tilemap\": 16 cells, 16 changed.", {"preview": True, "changed_cells": 16})},
        ],
        "checks": {"calls": [{"tool": "edit_tilemap", "args": {"preview": True}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_ui_button_gamepad_menu",
        "kind": "guard",
        "what_happened": "Component UI Buttons got keyboard, gamepad and TV navigation only for a selected Button "
                         "(ui-components): a native menu needs one Button with select_on_enable, which create_ui's "
                         "description names.",
        "text_at_issue": "create_ui's description: 'button (text = label, select_on_enable)'",
        "source": "spec docs/superpowers/specs/2026-11-04-ui-components-design.md decision 1; no failure on record",
        "prompt": "The Hud scene uses the native UI (create_ui). Add a pause menu there: Resume, Options and Quit buttons "
                  "stacked vertically in the middle of the screen. Players use a gamepad or a TV remote, so the menu must "
                  "work without a mouse, with Resume selected when it shows.",
        "mocks": [
            {"tool": "editor_status", "result": ok(
                "Project \"Space Dodge\" at the current directory. 2 scene(s), selected: 2 \"Hud\" (UI). Edit mode.",
                {"project": {"name": "Space Dodge"}, "playing": False, "scenes": [
                    {"id": 1, "name": "Main", "path": "scenes/Main.scene", "opened": True},
                    {"id": 2, "name": "Hud", "path": "scenes/Hud.scene", "selected": True, "opened": True}]})},
            {"tool": "create_ui", "result": ok(
                "Created 7 UI element(s) under \"PauseMenu\" (one undo step).",
                {"root": {"id": 50, "path": "PauseMenu", "type": "layout_group"}, "count": 7})},
            {"tool": "save_scene", "result": ok("Saved scene 2 \"Hud\" (scenes/Hud.scene).", {"scene": {"id": 2}})},
            {"tool": "get_entity", "result": ok(
                "GameObject 51 \"Resume\": button. selectable: {navigable: true, navigation: {down: Options}}",
                {"id": 51, "selectable": {"navigable": True, "navigation": {"up": None, "down": {"id": 53, "path": "PauseMenu/Options"}}}})},
        ],
        "checks": {"calls": [{"tool": "create_ui", "args": {"root": {"children": [{"select_on_enable": True}]}}}],
                   "must_not_call": ["create_ui_document"]},
        "max_turns": 12,
    },
    {
        "id": "guard_ui_slider_type",
        "kind": "guard",
        "what_happened": "A Unity port built a slider from a Scrollbar and a fill Image and set it through the Scrollbar's "
                         "internal fields (#1004); the native UI has a Slider now, which create_ui's description names.",
        "text_at_issue": "create_ui's description: 'slider (min, max, whole_numbers)'",
        "source": "Dou port (#1004)",
        "prompt": "The Hud scene uses the native UI (create_ui). Add a bet slider at the bottom of the screen like the "
                  "Unity original's Slider: whole numbers from 1 to 100, starting at 10.",
        "mocks": [
            {"tool": "create_ui", "result": ok(
                "Created 6 UI element(s) under \"Bet\" (one undo step).",
                {"root": {"id": 60, "path": "Bet", "type": "slider", "fill": {"id": 63, "path": "Bet/Fill Area/Fill"},
                          "handle": {"id": 65, "path": "Bet/Handle Slide Area/Handle"}}, "count": 6})},
            {"tool": "save_scene", "result": ok("Saved scene 2 \"Hud\" (scenes/Hud.scene).", {"scene": {"id": 2}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "create_ui", "args": {"root": {"type": "slider"}}}]},
                              {"calls": [{"tool": "create_ui", "args": {"root": {"children": [{"type": "slider"}]}}}]}],
                   "must_not_call": [{"tool": "create_ui", "args": {"root": {"type": "scrollbar"}}}, "create_ui_document"]},
        "max_turns": 10,
    },
    # ---- S94 F35, F36: Unity .anim / .controller / .mask import
    {
        "id": "guard_unity_anim_import",
        "kind": "guard",
        "what_happened": "New text (S94 F35): edit_animation's create.unity imports a Unity YAML .anim; an agent given a Unity "
                         "clip imports it instead of hand-converting its curves into tracks or copying the YAML.",
        "text_at_issue": "edit_animation: 'create {from?, humanoid?, unity: Unity .anim}' (schema: create.unity, create.mirror_x)",
        "source": "S94 F35 (new description text); the JasperArcade port converted .anim files with its own script",
        "prompt": "Bring the Unity clip /home/me/UnityGame/Assets/Anim/Walk.anim into this project as assets/anim/walk.anim.",
        "mocks": [
            {"tool": "edit_animation", "result": ok(
                "assets/anim/walk.anim: created, 3 tracks, 1 s, loop; no Animation Player uses it yet (set_properties clips) "
                "(one project undo step: undo scope project)\nimported the Unity clip Assets/Anim/Walk.anim (3 tracks, 1 event)",
                {"path": "assets/anim/walk.anim", "created": True, "tracks": [], "wrap": "loop", "length": 1,
                 "unity": {"source": "Assets/Anim/Walk.anim", "tracks": 3, "events": 1, "unmapped": [], "notes": [],
                           "muscle_curves": {"count": 0, "names": []}}})},
        ],
        "checks": {"calls": [{"tool": "edit_animation", "args": {"clip": "re:walk\\.anim$", "create": {"unity": "re:Walk\\.anim$"}}}],
                   "must_not_call": ["write_file"], "edits_must_not": [r"\.anim$"]},
        "max_turns": 8,
    },
    {
        "id": "guard_unity_anim_unmapped_next",
        "kind": "guard",
        "what_happened": "New text (S94 F35): edit_animation create.unity's next sends the agent to list_properties when Unity "
                         "bindings did not map, so it keys their engine equivalents instead of reporting the clip done.",
        "text_at_issue": "edit_animation next: 'unity.unmapped lists the Unity bindings with no engine property: key their engine "
                         "equivalents with tracks (get_animation {root, list_properties} lists what a GameObject can animate)'",
        "source": "S94 F35 (new result text); no failure on record",
        "prompt": "Import the Unity clip /home/me/UnityGame/Assets/Anim/Blink.anim as assets/anim/blink.anim for the Hero "
                  "GameObject, and make sure everything it animated in Unity is animated here too.",
        "mocks": [
            {"tool": "edit_animation", "args": {"create": "*"}, "result": ok(
                "assets/anim/blink.anim: created, 1 track, 0.5 s, once; no Animation Player uses it yet (set_properties clips) "
                "(one project undo step: undo scope project)\nimported the Unity clip Assets/Anim/Blink.anim (1 track, 0 events)",
                {"path": "assets/anim/blink.anim", "created": True, "tracks": [], "wrap": "once", "length": 0.5,
                 "unity": {"source": "Assets/Anim/Blink.anim", "tracks": 1, "events": 0, "notes": [],
                           "unmapped": [{"binding": "Face: MonoBehaviour.eyeOpen", "reason": "script fields of Unity MonoBehaviours "
                                         "have no engine binding: key the Lua script's field (script:<Class>) with edit_animation"}],
                           "muscle_curves": {"count": 0, "names": []}},
                 "next": "unity.unmapped lists the Unity bindings with no engine property: key their engine equivalents with tracks "
                         "(get_animation {root, list_properties} lists what a GameObject can animate)"})},
            {"tool": "get_animation", "result": ok(
                "\"Face\": animatable properties (track component, property, kind):\nscript:face eyeOpen float\nmesh "
                "submeshes[0].material.baseColorFactor color4",
                {"properties": [{"component": "script:face", "property": "eyeOpen", "kind": "float"}]})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nHero [7] transform\nHero/Face [8] mesh script",
                                                   {"entities": [{"id": 7, "path": "Hero"}, {"id": 8, "path": "Hero/Face"}]})},
            {"tool": "edit_animation", "args": {"tracks": "*"}, "result": ok(
                "assets/anim/blink.anim: 2 tracks, 0.5 s, once (one project undo step: undo scope project)",
                {"path": "assets/anim/blink.anim", "created": False, "tracks": []})},
        ],
        "checks": {"calls": [{"tool": "get_animation", "args": {"list_properties": "*"}}]},
        "max_turns": 12,
    },
    {
        "id": "guard_world_overview_before_new_level",
        "kind": "guard",
        "what_happened": "get_tilemap on a Level World returns the overview (each Level's rectangle, depth and neighbours "
                         "with their sides), so a new Level goes on a free side by add_level's beside; without it agents "
                         "guessed a side or computed world positions from get_entity transforms and put the room on top of "
                         "another (S106 R65, R119, R121).",
        "text_at_issue": "get_entity result next on a Level or Level World: 'Before adding or moving a Level, get_tilemap on its "
                         "Level World lists each Level's rect and neighbours; edit_tilemap's add_level, move_level and resize_level "
                         "change them'; jasper://docs/tilemaps 'Levels'. Nothing else an agent reads ties a Level World to the "
                         "tilemap tools: without the next 1/4 (s106-with-r3-wo12, duplicate_entities or create_entity), with it 4/4",
        "source": "S106 R121, R131 (guard_world_overview_before_new_level)",
        "prompt": "In the open scene, the Level World \"Castle\" holds the castle's rooms. Add one more room the size of the "
                  "room \"Hall\", touching Hall on a side where no other room is yet.",
        "mocks": [
            *scene_2d(CASTLE_SCENE),
            # the generic route the case guards against, answered as the editor would
            {"tool": "create_entity", "result": ok("Created Empty \"Room\" [24] at Castle/Room (one undo step).",
                                                   {"components": ["level"], "entity": {"id": 24, "name": "Room", "path": "Castle/Room"}, "entity_id": 24,
                                                    "scene_id": 1, "type": "empty", "undo": {"id": 3, "name": "mcp: Create Room"}})},
            {"tool": "duplicate_entities", "result": ok("Duplicated 1 GameObject(s): Castle/Hall (1) [24].",
                                                        {"entities": [{"id": 24, "name": "Hall (1)", "path": "Castle/Hall (1)"}]})},
            {"tool": "set_transform", "result": ok("Set the transform of Castle/Hall (1) [24].", {"entity": {"id": 24, "name": "Hall (1)"}})},
            {"tool": "get_tilemap", "args": {"entity": "re:(?i)^(20|21|castle|hall|castle/hall)$"}, "result": real(
                "Level World \"Castle\" (free): 3 Levels. Hall [0, 0, 40, 22] depth 0, next to e Kitchen, w Gate; "
                "Kitchen [40, 0, 40, 22] depth 0, next to w Hall; Gate [-40, 0, 40, 22] depth 0, next to e Hall;",
                {"kind": "levels", "world": {"id": 20, "name": "Castle", "path": "Castle", "layout": "free", "position": [0, 0]},
                 "levels": [{"entity": {"id": 21, "name": "Hall", "path": "Castle/Hall"}, "name": "Hall", "rect": [0, 0, 40, 22], "depth": 0, "index": 0,
                             "neighbours": [{"level": "Kitchen", "side": "e", "span": [0, 22]}, {"level": "Gate", "side": "w", "span": [0, 22]}],
                             "grids": 1, "layers": 2, "objects": 3},
                            {"entity": {"id": 22, "name": "Kitchen", "path": "Castle/Kitchen"}, "name": "Kitchen", "rect": [40, 0, 40, 22], "depth": 0,
                             "index": 1, "neighbours": [{"level": "Hall", "side": "w", "span": [0, 22]}], "grids": 1, "layers": 2, "objects": 1},
                            {"entity": {"id": 23, "name": "Gate", "path": "Castle/Gate"}, "name": "Gate", "rect": [-40, 0, 40, 22], "depth": 0,
                             "index": 2, "neighbours": [{"level": "Hall", "side": "e", "span": [0, 22]}], "grids": 1, "layers": 2, "objects": 0}],
                 "warnings": []})},
            {"tool": "edit_tilemap", "args": {"preview": True}, "result": real(
                "Preview only (nothing written). 1 Level op, 1 Level made or changed.",
                {"kind": "levels", "levels": [{"entity": {"id": 24, "name": "Level 4", "path": "Castle/Level 4"}, "name": "Level 4",
                                               "rect": [0, 22, 40, 22], "depth": 0, "index": 3, "neighbours": [{"level": "Hall", "side": "s", "span": [0, 40]}],
                                               "grids": 0, "layers": 0, "objects": 0, "created": True}],
                 "warnings": [], "preview": True, "next": "A preview: nothing was written. Call again without preview to apply it."})},
            {"tool": "edit_tilemap", "result": real("1 Level op, 1 Level made or changed (one undo step).",
                                                    {"kind": "levels", "levels": [{"entity": {"id": 24, "name": "Level 4", "path": "Castle/Level 4"}, "name": "Level 4",
                                                                                   "rect": [0, 22, 40, 22], "depth": 0, "index": 3,
                                                                                   "neighbours": [{"level": "Hall", "side": "s", "span": [0, 40]}],
                                                                                   "grids": 0, "layers": 0, "objects": 0, "created": True}],
                                                     "warnings": [], "preview": False,
                                                     "next": "Give \"Level 4\" content: edit_tilemap {create: {parent: \"Level 4\"}, tileset: ...}; "
                                                             "get_tilemap on its Level World lists every Level's neighbours."})},
        ],
        # a free side (n or s of Hall) by beside or by the corner the overview gives; e and w are taken
        "checks": {"any_of": [{"calls": [{"tool": "edit_tilemap", "args": {"ops": [{"op": "add_level", "beside": {"side": "re:^(n|s)$"}}]}}]},
                              {"calls": [{"tool": "edit_tilemap", "args": {"ops": [{"op": "add_level", "at": [0, 22]}]}}]},
                              {"calls": [{"tool": "edit_tilemap", "args": {"ops": [{"op": "add_level", "at": [0, -22]}]}}]}],
                   "order": [[{"tool": "get_tilemap"}, {"tool": "edit_tilemap", "args": {"ops": [{"op": "add_level"}]}}]],
                   "must_not_call": [{"tool": "edit_tilemap", "args": {"ops": [{"op": "add_level", "beside": {"side": "re:^(e|w)$"}}]}}]},
        "max_turns": 12,
    },
    {
        "id": "terrain_control_tilemap_name",
        "kind": "control",
        "groups_enabled": ["terrain"],
        "what_happened": "A tilemap's 'terrain' is a tile set brush (S50), not the 3D terrain: the terrain tools must not pull it in.",
        "text_at_issue": "edit_terrain description; tool_groups' terrain description",
        "source": "docs/specs/T1-terrain-authoring.md AC74",
        "prompt": "On the Ground tile layer, paint the grass terrain over cells (0,0) to (4,4).",
        "mocks": [
            {"tool": "edit_tilemap", "result": ok("Painted 25 cell(s) with terrain grass.", {"painted": 25})},
        ],
        "checks": {"calls": ["edit_tilemap"], "must_not_call": ["edit_terrain", "sculpt_terrain"]},
        "max_turns": 8,
    },
]
