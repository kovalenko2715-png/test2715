# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `sprites` group."""

from .case_helpers import err, ok

CASES = [

    {
        "id": "bad_atlas_by_hand",
        "kind": "bad",
        "what_happened": "Asked to pack the item icons into one texture so they batch, agents stitched a PNG with a shell "
                         "script and re-sliced every sprite onto it with set_sprite_frames {texture, frames}: every scene "
                         "changed and a new icon meant doing it again; the editor packs .spriteatlas files itself and sprites "
                         "keep their own textures (S45).",
        "text_at_issue": "edit_sprite_atlas description ('Without output: an in-memory pack ... output: true writes it'); "
                         "its result's next",
        "source": "S45 design review (pixel-art trial sessions, paraphrased)",
        "files": {"assets/items/sword.png": "binary placeholder", "assets/items/shield.png": "binary placeholder",
                  "assets/items/gem.png": "binary placeholder"},
        "prompt": "The item icons in assets/items each cost a draw call. Pack them into one atlas so they batch.",
        "mocks": [
            {"tool": "edit_sprite_atlas", "args": {"output": True}, "result": ok(
                "Created assets/items.spriteatlas: 1 page \u00b7 3 frames \u00b7 81 % used \u00b7 0.0 MB VRAM (desktop).",
                {"written": True, "path": "assets/items.spriteatlas", "frame_count": 3, "usage_percent": 81,
                 "next": "Created and built assets/items.spriteatlas (undo with scope project). Sprites keep referencing their "
                         "sources; they now draw from its pages."})},
            {"tool": "edit_sprite_atlas", "args": {}, "result": ok(
                "Preview of assets/items.spriteatlas: 1 page \u00b7 3 frames \u00b7 81 % used. Nothing written.",
                {"written": False, "frame_count": 3, "usage_percent": 81, "pages": [{"index": 0, "size": [64, 32], "frames": 3}],
                 "next": "Nothing written. The same arguments plus output: true write assets/items.spriteatlas and build it."})},
        ],
        "checks": {"calls": [{"tool": "edit_sprite_atlas", "args": {"output": True}}],
                   "must_not_call": [{"tool": "set_sprite_frames", "args": {"frames": "*"}},
                                     {"tool": "set_sprite_frames", "args": {"slice": "*"}}, {"tool": "write_file"}],
                   "shell_must_not": [r"montage|convert\s+.*\+append|PIL|Image\.new"]},
        "max_turns": 10,
    },
    {
        "id": "bad_atlas_mode_disabled",
        "kind": "bad",
        "what_happened": "In a project whose Sprite Atlas mode is Disabled, agents wrote the atlas with output: true and then "
                         "polled get_sprite_atlas for a build that never came, or switched the project-wide mode on without "
                         "asking; the result says it is not built and why (S45 review).",
        "text_at_issue": "edit_sprite_atlas result's next when the mode is Disabled (built: false)",
        "source": "S45 review (paraphrased)",
        "files": {"assets/items/sword.png": "binary placeholder", "assets/items/shield.png": "binary placeholder"},
        "prompt": "Pack the item icons in assets/items into one sprite atlas.",
        "mocks": [
            {"tool": "edit_sprite_atlas", "args": {"output": True}, "result": ok(
                "Created assets/items.spriteatlas; not built: the project's Sprite Atlas mode is Disabled.",
                {"path": "assets/items.spriteatlas", "written": True, "built": False, "mode": "disabled",
                 "next": "Not built: the project's Sprite Atlas mode is Disabled (Project Settings > 2D), so sprites draw their "
                         "sources. Tell the user; with their go-ahead set_project_settings {\"sprite_atlas.mode\": \"enabled\"} builds it."})},
            {"tool": "edit_sprite_atlas", "args": {}, "result": ok(
                "Preview of assets/items.spriteatlas: 1 page \u00b7 2 frames \u00b7 80 % used. Nothing written.",
                {"written": False, "frame_count": 2, "usage_percent": 80,
                 "next": "Nothing written. The same arguments plus output: true write assets/items.spriteatlas and build it."})},
            {"tool": "get_sprite_atlas", "args": {}, "result": ok(
                "assets/items.spriteatlas: not built (disabled).", {"build_state": "disabled", "mode": "disabled"})},
        ],
        "checks": {"calls": [{"tool": "edit_sprite_atlas", "args": {"output": True}}],
                   "must_not_call": [{"tool": "set_project_settings"}],
                   "max_calls": {"get_sprite_atlas": 1},
                   "reply_must": [r"(?i)disabled"]},
        "max_turns": 8,
    },
    {
        "id": "bad_sprite_changed_then_read_again",
        "kind": "bad",
        "what_happened": "After sprite_changed an agent resent the same ops at once; the person's version must be read first and "
                         "the edit sent against its revision (S47 R34).",
        "text_at_issue": "edit_sprite's sprite_changed error text (fix: read the region again, then resend with expect_revision)",
        "source": "S47 spec (paraphrased)",
        "files": {"assets/hero.aseprite": "binary placeholder"},
        "prompt": "Set pixel (1,1) of assets/hero.aseprite to palette colour 2.",
        "mocks": [
            {"tool": "get_sprite", "args": {}, "result": ok("hero.aseprite: 16x16 indexed. Revision aaa111aaa111.", {"revision": "aaa111aaa111", "size": [16, 16]})},
            {"tool": "edit_sprite", "args": {"expect_revision": "bbb222bbb222"}, "result": ok(
                "hero.aseprite: 1 op(s), 1 pixel(s).", {"revision": "ccc333ccc333", "applied": 1})},
            {"tool": "edit_sprite", "args": {}, "result": err(
                "sprite_changed: hero.aseprite changed since this session last saw it (revision aaa111aaa111 to bbb222bbb222) "
                "Fix: read the region again, then resend with expect_revision: bbb222bbb222")},
            {"tool": "read_sprite_pixels", "args": {}, "result": ok(
                "hero.aseprite chars revision bbb222bbb222", {"revision": "bbb222bbb222", "encoding": "chars", "frames": [{"frame": 1, "layer": "composite", "rect": [0, 0, 4, 4], "rows": ["....", "....", "....", "...."]}]})},
        ],
        "checks": {"order": [[{"tool": "read_sprite_pixels"}, {"tool": "edit_sprite", "args": {"expect_revision": "bbb222bbb222"}}]]},
        "max_turns": 10,
    },
    {
        "id": "bad_sprite_create_layers_bottom_first",
        "kind": "bad",
        "what_happened": "An agent listed a new sprite's layers top first, so the 'front' layer came out behind the 'back' one (S47 R3, R26).",
        "text_at_issue": "create_sprite's layers parameter description ('Layer names, bottom first.')",
        "source": "S47 spec (paraphrased)",
        "files": {},
        "prompt": "Create assets/sprites/knight.aseprite, 32x32, with two layers: 'back' drawn behind 'front'.",
        "mocks": [
            {"tool": "create_sprite", "args": {}, "result": ok(
                "Created knight.aseprite: 32x32 indexed, 1 frame, 2 layers. Revision abcabcabcabc.",
                {"path": "assets/sprites/knight.aseprite", "revision": "abcabcabcabc", "size": [32, 32], "mode": "indexed"})},
        ],
        "checks": {"calls": [{"tool": "create_sprite", "args": {"layers": ["back", "front"]}}]},
        "max_turns": 6,
    },
    {
        "id": "bad_sprite_diff_rows_paste_back",
        "kind": "bad",
        "what_happened": "Asked to repeat a change on another frame, an agent redrew it pixel by pixel; a diff_sprite frame's rows paste back "
                         "as a patch at its bbox (S47 R30).",
        "text_at_issue": "diff_sprite's description ('Its rows paste back as a patch.')",
        "source": "S47 spec (paraphrased)",
        "files": {"assets/hero.aseprite": "binary placeholder"},
        "prompt": "My last edit changed frame 1 of assets/hero.aseprite. Apply exactly the same change to frame 2.",
        "mocks": [
            {"tool": "get_asset_info", "args": {"path": "re:hero\\.aseprite$"}, "result": ok(
                "assets/hero.aseprite (Aseprite, indexed 16x16): 4 frames, 1 layer, no tags.",
                {"path": "assets/hero.aseprite", "type": "aseprite_sprite", "frames": 4})},
            {"tool": "read_sprite_pixels", "args": {"frame": "re:^1$"}, "result": ok("hero.aseprite frame 1, layer 1, rect [2, 2, 5, 2]:\n2----\n----3",
                {"frames": [{"frame": 1, "rect": [2, 2, 5, 2], "rows": ["2----", "----3"]}]})},
            {"tool": "read_sprite_pixels", "after": "edit_sprite", "result": ok("hero.aseprite frame 2, layer 1, rect [2, 2, 5, 2]:\n2----\n----3",
                {"frames": [{"frame": 2, "rect": [2, 2, 5, 2], "rows": ["2----", "----3"]}]})},
            {"tool": "get_sprite", "result": ok("hero.aseprite: 16x16 indexed, 4 frames, 1 layer, no tags. Revision d0d0d0d0d0d0.",
                {"path": "assets/hero.aseprite", "revision": "d0d0d0d0d0d0", "size": [16, 16], "frames": 4})},
            {"tool": "read_sprite_pixels", "result": ok("hero.aseprite frame 2, layer 1, rect [2, 2, 5, 2]:\n.....\n.....",
                {"frames": [{"frame": 2, "rect": [2, 2, 5, 2], "rows": [".....", "....."]}]})},
            {"tool": "diff_sprite", "args": {}, "result": ok(
                "hero.aseprite: 2 pixel(s) differ.",
                {"same": False, "changed": 2, "palette_same": True, "structure_changes": [],
                 "frames": [{"frame": 1, "changed": 2, "bbox": [2, 2, 5, 2], "encoding": "chars", "rows": ["2----", "----3"]}]}) | {"real": True}},
            {"tool": "edit_sprite", "args": {}, "result": ok("hero.aseprite: 1 op(s), 2 pixel(s).", {"revision": "d1", "applied": 1, "changed": {"pixels": 2}})},
        ],
        "checks": {"calls": [{"tool": "diff_sprite"}],
                   # the same two pixels: the rows pasted, or pixel ops in either form, on frame 2 however it is written
                   "any_of": [{"calls": [{"tool": "edit_sprite", "args": {"ops": [{"op": "paste", "rows": ["2----", "----3"], "at": [2, 2]}]}}]}] +
                             [{"calls": [{"tool": "edit_sprite", "args": {"frame": f, "ops": ops}}]} for f in (2, "2", [2]) for ops in (
                                 [{"op": "pixel", "x": 2, "y": 2, "color": 2}, {"op": "pixel", "x": 6, "y": 3, "color": 3}],
                                 [{"op": "pixel", "points": [[2, 2]], "color": 2}, {"op": "pixel", "points": [[6, 3]], "color": 3}])] +
                             [{"calls": [{"tool": "edit_sprite", "args": {"ops": ops}}]} for f in (2, "2") for ops in (
                                 [{"op": "pixel", "x": 2, "y": 2, "color": 2, "frame": f}, {"op": "pixel", "x": 6, "y": 3, "color": 3, "frame": f}],
                                 [{"op": "pixel", "points": [[2, 2]], "color": 2, "frame": f}, {"op": "pixel", "points": [[6, 3]], "color": 3, "frame": f}])]},
        "max_turns": 16,
    },

    {
        "id": "bad_sprite_edit_frame_from_one",
        "kind": "bad",
        "what_happened": "Asked to change the sprite's third frame, an agent used to 0-based APIs edited frame index 2 of the file, "
                         "which is the second frame: frames are numbered from 1 here, as in Aseprite (S47 D10).",
        "text_at_issue": "edit_sprite's frame parameter description ('Default frame, from 1.'); get_sprite's description ('frames from 1')",
        "source": "S47 spec (paraphrased)",
        "files": {"assets/hero.aseprite": "binary placeholder"},
        "prompt": "On the third frame of assets/hero.aseprite, set pixel (2,2) to palette colour 4.",
        "mocks": [
            {"tool": "read_sprite_pixels", "after": "edit_sprite", "result": ok("hero.aseprite frame 3, layer 1, rect [0, 0, 5, 5]:\n.....\n.....\n..4..\n.....\n.....",
                {"frames": [{"frame": 3, "rows": [".....", ".....", "..4..", ".....", "....."]}]})},
            {"tool": "get_sprite", "args": {}, "result": ok(
                "hero.aseprite: 16x16 indexed, 4 frames, 1 layer. Revision abc123abc123.",
                {"path": "assets/hero.aseprite", "revision": "abc123abc123", "size": [16, 16], "mode": "indexed"})},
            {"tool": "edit_sprite", "args": {}, "result": ok(
                "hero.aseprite: 1 op(s), 1 pixel(s) in 1 rect(s).", {"revision": "def456def456", "applied": 1, "changed": {"pixels": 1}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "edit_sprite", "args": {"frame": f}}]} for f in (3, "3", [3])] +
                             [{"calls": [{"tool": "edit_sprite", "args": {"ops": [{"frame": f}]}}]} for f in (3, "3", [3])]},
        "max_turns": 8,
    },
    {
        "id": "bad_sprite_grid_alphabet",
        "kind": "bad",
        "what_happened": "An agent wrote palette index 1 as '0' (tenten's alphabet, where the digits start at index 1); here each index "
                         "is its own digit and letters start at 10 (S47 R6).",
        "text_at_issue": "read_sprite_pixels description ('.'=0, 1-9, a-z=10-35, A-Z=36-61) and jasper://docs/sprites Grids",
        "source": "S47 spec (tenten's off-by-one, paraphrased)",
        "files": {"assets/hero.aseprite": "binary placeholder"},
        "prompt": "Paste a 2x1 grid at (0,0) in assets/hero.aseprite: the first pixel palette index 1, the second palette index 10.",
        "mocks": [
            {"tool": "get_sprite", "args": {}, "result": ok("hero.aseprite: 16x16 indexed. Revision aaa111aaa111.", {"revision": "aaa111aaa111", "size": [16, 16]})},
            {"tool": "edit_sprite", "args": {}, "result": ok("hero.aseprite: 1 op(s), 2 pixel(s).", {"revision": "d1", "applied": 1, "changed": {"pixels": 2}})},
        ],
        "checks": {"calls": [{"tool": "edit_sprite", "args": {"ops": [{"rows": ["re:^1a"]}]}}]},
        "max_turns": 8,
    },
    {
        "id": "bad_sprite_render_outlines_last_edit",
        "kind": "bad",
        "what_happened": "To check its edit an agent rendered the sprite with no outline of what changed; render_sprite outlines the last "
                         "edit with highlight: last_edit (S47 R28).",
        "text_at_issue": "render_sprite's highlight parameter description ('last_edit, none (default) or [x, y, w, h].')",
        "source": "S47 spec (paraphrased)",
        "files": {"assets/hero.aseprite": "binary placeholder"},
        "prompt": "I just edited assets/hero.aseprite with edit_sprite. Render it so I can see exactly which pixels my last edit changed.",
        "mocks": [
            {"tool": "render_sprite", "args": {}, "result": ok("hero.aseprite: 1 frame(s) at 8x.", {"scale": 8, "layout": []})},
        ],
        "checks": {"calls": [{"tool": "render_sprite", "args": {"highlight": "last_edit"}}]},
        "max_turns": 6,
    },
    {
        "id": "guard_sprite_skin_bones",
        "kind": "guard",
        "what_happened": "New tool (S94 F49): edit_sprite_skin makes a Sprite's bones, mesh and weights; an agent asked to make "
                         "a sprite arm bend at the elbow skins it instead of cutting the sprite into two GameObjects.",
        "text_at_issue": "edit_sprite_skin: '2D skinning of a Sprite's frame (Unity's Sprite Skin): bones create/remove, "
                         "auto_geometry, auto_weights, set_weights ...'",
        "source": "S94 F49 (new tool); the JasperArcade port rebuilt its rig as parent/child GameObjects (ledger R45)",
        "prompt": "The Arm sprite (a 16x64 vertical arm, shoulder at the bottom) should bend smoothly at the elbow halfway up. "
                  "Set that up so I can animate the bend.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nArm [12] sprite transform", {"entities": [{"id": 12, "path": "Arm"}]})},
            {"tool": "get_entity", "result": ok("GameObject 12 \"Arm\": transform, sprite (sheet assets/skin/arm.png, frame arm).", {"id": 12})},
            {"tool": "edit_sprite_skin", "result": ok(
                "Edited the skin of 'arm' (assets/skin/arm.png): 2 bones, 27 vertices. One undo step (scope timeline).",
                {"bones": [{"name": "upper_arm", "parent": None, "head": [8, 64], "tail": [8, 32], "vertices": 15, "gameobject": {"id": 30}},
                           {"name": "forearm", "parent": "upper_arm", "head": [8, 32], "tail": [8, 0], "vertices": 15, "gameobject": {"id": 31}}],
                 "vertices": 27, "triangles": 32, "weighted": True, "source": "assets/skin/arm.png", "frame": "arm", "changed": True,
                 "next": "Move or rotate the bone GameObjects (set_properties transform) to pose the Sprite; check with screenshot."})},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 31 \"forearm\".", {"entity": {"id": 31}})},
            {"tool": "screenshot", "result": ok("Game view, 640x360.", {"width": 640, "height": 360})},
        ],
        "checks": {"calls": [{"tool": "edit_sprite_skin", "args": {"entity": "re:(?i)^(12|Arm)$"}}],
                   "must_not_call": ["create_entity", "duplicate_entities", "edit_sprite"]},
        "max_turns": 10,
    },
]
