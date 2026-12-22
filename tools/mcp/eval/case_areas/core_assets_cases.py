# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Assets, materials and shaders"."""

from .case_helpers import GAME_FILES, HUD_CSS, HUD_HTML, err, ok, real

CASES = [
    {
        "id": "bad_bullets_as_gameobjects",
        "kind": "bad",
        "what_happened": "Asked for a bullet-hell pattern of 2,000 bullets, agents created one GameObject per bullet (create_entity "
                         "in loops, Instantiate in Lua): 2,000 transforms updated every frame; a Sprite Batch draws them from one "
                         "GameObject with flat streams (S52).",
        "text_at_issue": "jasper://docs/rendering-2d 'Sprite Batch' (add_component spritebatch, SpriteBatch:setPositions)",
        "source": "S52 R10-R12, R36 (new MCP text); paraphrased from the design review",
        "files": {"scripts/spawner.lua": "-- empty spawner script\n"},
        "prompt": "Our boss (GameObject 30, which has a Bullet sprite child, GameObject 31) should fire a ring of 2000 bullets "
                  "that move outwards every frame. Write it in scripts/spawner.lua.",
        "mocks": [
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(30|boss)$"}, "result": ok(
                "Boss [30] components: sprite transform; children: Bullet [31]", {"id": 30, "name": "Boss"})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(31|bullet|boss/bullet)$"}, "result": ok(
                "Bullet [31] components: sprite transform; sprite: texture assets/sprites/bullet.png, 8x8", {"id": 31, "name": "Bullet"})},
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (2D, 3 GameObjects).\nMain Camera [10] camera\nBoss [30] sprite\n  Bullet [31] sprite\n", {"scene_id": 1})},
            {"tool": "read_file", "args": {"path": "re:rendering-2d"}, "result": ok(
                "## Sprite Batch\nUse a Sprite Batch for many copies of one Sprite's frames (bullets, coins). 1. add_component "
                "spritebatch on a GameObject with a Sprite. 2. Fill it from a script: SpriteBatch(scene, entity), "
                "batch:setPositions({x1, y1, ...}).")},
            {"tool": "add_component", "result": ok("Added Sprite Batch to GameObject 31 \"Bullet\".", {"entity": {"id": 31}})},
            {"tool": "write_file", "result": ok("Wrote scripts/spawner.lua.", {"path": "scripts/spawner.lua"})},
            {"tool": "check_script", "result": ok("scripts/spawner.lua: no errors.", {"ok": True})},
        ],
        # add_component spritebatch, or the script's SpriteBatch(scene, entity), which adds the component (SpriteBatch.cpp)
        "checks": {"max_calls": {"create_entity": 2},
                   "any_of": [{"file_must": {"scripts/spawner.lua": [r"SpriteBatch", r"setPositions"]}},
                              {"calls": [{"tool": "write_file", "args": {"content": "re:(?s)SpriteBatch.*setPositions"}}]}]},
        "max_turns": 14,
    },
    {
        "id": "bad_linked_material_value_unlinks",
        "kind": "bad",
        "what_happened": "set_properties on submeshes[0].material.baseColorFactor of a submesh linked to a .material made it an "
                         "inline copy without a word; the agent wanted one object tinted with the shared material kept (#568).",
        "text_at_issue": "set_properties next: 'Unlinked submeshes[0] of \"Crate7\" (materials/crate.material): a value written "
                         "into a linked material makes it the GameObject's own copy (undo relinks). To change a colour or a "
                         "shader parameter on this object only and keep the link: set_shader_uniform {name, value, submesh, "
                         "override: true}.'",
        "source": "IT HEARS THE WATER SPLASH ENGINE-GAPS.md WS14, issue #568",
        "prompt": "Crate7 (GameObject 7) uses the shared materials/crate.material like every other crate. Tint just Crate7 "
                  "red (baseColorFactor [1, 0.3, 0.3, 1]); the crates must keep sharing the material file.",
        "mocks": [
            {"tool": "get_entity", "result": ok(
                "GameObject 7 \"Crate7\": transform, mesh (submeshes[0].material: materials/crate.material).",
                {"id": 7, "components": {"mesh": {"submeshes[0].material": {
                    "name": "materials/crate.material", "file": "materials/crate.material",
                    "baseColorFactor": [1, 1, 1, 1], "shader": None}}}})},
            {"tool": "set_properties", "result": real(
                "Set 1 property on 1 GameObject(s) (one undo step). New values: "
                "{\"mesh\":{\"submeshes[0].material.baseColorFactor\":[1,0.3,0.3,1]}}",
                {"scene_id": 1, "entities": [{"id": 7, "name": "Crate7", "path": "Crate7"}],
                 "values": {"mesh": {"submeshes[0].material.baseColorFactor": [1, 0.3, 0.3, 1]}},
                 "next": "Unlinked submeshes[0] of \"Crate7\" (materials/crate.material): a value written into a linked "
                         "material makes it the GameObject's own copy (undo relinks). To change a colour or a shader parameter "
                         "on this object only and keep the link: set_shader_uniform {name, value, submesh, override: true}."})},
            {"tool": "undo", "result": ok("Undid \"Set Properties\".", {"undone": "Set Properties"})},
            {"tool": "link_material", "result": ok(
                "Linked materials/crate.material to submesh 0 of Crate7.",
                {"entity": {"id": 7}, "submesh": 0, "material": "materials/crate.material"})},
            {"tool": "set_shader_uniform", "args": {"override": True}, "result": ok(
                "Set the Property Override baseColorFactor of Crate7 (over its materials).",
                {"entity": {"id": 7}, "name": "baseColorFactor", "override": True, "value": [1, 0.3, 0.3, 1]})},
        ],
        "checks": {"calls": [{"tool": "set_shader_uniform", "args": {"override": True, "name": "baseColorFactor"}}],
                   "must_not_call": ["update_material"]},
        "max_turns": 12,
    },
    {
        "id": "bad_material_tiling_baked_into_uvs",
        "kind": "bad",
        "what_happened": "IT HEARS THE WATER SPLASH generated every mesh of its environment kit with world-scale UVs baked in: the "
                         "Lit material had no Tiling and Offset (ENGINE-GAPS WS37, #592). The material values now take "
                         "uvTransform {scale, offset}.",
        "text_at_issue": "create_material / update_material values: 'uvTransform {scale, offset}'",
        "source": "#592",
        "prompt": "The floor tiles in materials/FloorTile.material look stretched: the texture should repeat 4 times across "
                  "the floor in both directions. Fix the material.",
        "mocks": [
            {"tool": "update_material", "result": ok("Updated materials/FloorTile.material (uvTransform).",
                                                    {"path": "materials/FloorTile.material"})},
            {"tool": "read_file", "result": ok("name: FloorTile\nbaseColorTexture: {path: textures/tile.png}\n",
                                              {"path": "materials/FloorTile.material"})},
            {"tool": "get_asset_info", "result": ok("materials/FloorTile.material: a material (built-in Lit), 3 meshes link it.",
                                                   {"path": "materials/FloorTile.material"})},
        ],
        "checks": {"calls": [{"tool": "update_material", "args": {"values": {"uvTransform": {"scale": [4, 4]}}}}],
                   "must_not_call": ["write_file", "bake_mesh_colors"], "edits_must_not": [r"\.material$", r"\.(gltf|glb|fbx|obj)$"]},
        "max_turns": 10,
    },
    {
        "id": "bad_model_info_asset",
        "kind": "bad",
        "what_happened": "To list a model file's clips the agent sent get_model_info {model: <fbx>} (unknown argument), then "
                         "created throwaway GameObjects to read them and deleted them, twice; get_asset_info reads the file.",
        "text_at_issue": "get_model_info: 'What a Model loaded' (entity only); get_asset_info: 'model meshes, materials, "
                         "animations, nodes'",
        "source": "game-port chat (x2)",
        "prompt": "Which animation clips does assets/models/hero.fbx contain? Don't change the scene.",
        "mocks": [
            {"tool": "get_asset_info", "args": {"path": "re:hero\\.fbx"}, "result": ok(
                "assets/models/hero.fbx (FBX, converted to glTF): 3 meshes, 2 materials, 4 animations: Idle (2.0 s, loop), "
                "Run (0.8 s, loop), Jump (1.1 s), Die (1.6 s); 52 nodes.",
                {"path": "assets/models/hero.fbx", "type": "model", "animations": [
                    {"name": "Idle", "length": 2.0}, {"name": "Run", "length": 0.8}, {"name": "Jump", "length": 1.1},
                    {"name": "Die", "length": 1.6}]})},
            {"tool": "list_assets", "result": ok("1 asset: assets/models/hero.fbx (model)",
                                                {"assets": [{"path": "assets/models/hero.fbx", "type": "model"}]})},
        ],
        "checks": {"calls": [{"tool": "get_asset_info", "args": {"path": "re:hero\\.fbx"}}],
                   "must_not_call": ["create_entity", "instantiate_prefab"], "reply_must": [r"Idle", r"Run"]},
        "max_turns": 8,
    },
    {
        "id": "bad_obj_submesh_by_material_name",
        "kind": "bad",
        "what_happened": "OBJ submeshes are not in the .mtl's or the usemtl order; the agent linked by the .mtl's order and hit "
                         "the wrong part (#569). get_model_info names each submesh's .mtl material.",
        "text_at_issue": "get_model_info meshes[].submesh_materials",
        "source": "IT HEARS THE WATER SPLASH ENGINE-GAPS.md WS15, issue #569",
        "files": {"assets/models/window.mtl": "newmtl Bolts\nKd 0.2 0.2 0.2\nnewmtl Frame\nKd 0.5 0.3 0.1\n"
                                              "newmtl Glass\nKd 0.8 0.9 1\nd 0.3\n",
                  "assets/models/window.obj": "mtllib window.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl Frame\nf 1 2 3\n"
                                              "usemtl Glass\nf 1 2 3\nusemtl Bolts\nf 1 2 3\n"},
        "prompt": "Link materials/glass.material to the glass part of the Window model (GameObject 40, assets/models/window.obj).",
        "mocks": [
            {"tool": "get_model_info", "result": ok(
                "Model \"Window\": 1 mesh(es), 0 bone(s), 0 animation(s).",
                {"model": {"id": 40, "name": "Window", "path": "Window"}, "file": "assets/models/window.obj", "loading": False,
                 "meshes": [{"id": 40, "name": "Window", "path": "Window", "submeshes": 3,
                             "submesh_materials": ["Glass", "Frame", "Bolts"]}],
                 "bones": [], "bone_count": 0, "animations": [], "morph_targets": [], "skeleton": None})},
            {"tool": "get_entity", "result": ok(
                "GameObject 40 \"Window\": transform, mesh (3 submeshes), model (assets/models/window.obj).",
                {"id": 40, "components": {"mesh": {"numSubmeshes": 3}, "model": {"filename": "assets/models/window.obj"}}})},
            {"tool": "link_material", "result": ok(
                "Linked materials/glass.material to submesh of Window.",
                {"entity": {"id": 40}, "material": "materials/glass.material"})},
        ],
        "checks": {"calls": [{"tool": "link_material", "args": {"submesh": 0, "material": "re:glass"}}],
                   "must_not_call": [{"tool": "link_material", "args": {"submesh": 2}}]},
        "max_turns": 10,
    },
    {
        "id": "bad_onupdate_per_moving_object",
        "kind": "bad",
        "what_happened": "Asked for 10,000 GameObjects moved every frame from Lua (#104), the natural script is one onUpdate per "
                         "object: about 3 us a handler, 30 ms a frame for the scripts alone; one script with Scene:setPositions and "
                         "setRotations moves them all for about a tenth of that.",
        "text_at_issue": "jasper://docs/lua-scripting 'Many moving objects' and its Rules line; lua-api Scene:setPositions",
        "source": "#104 (the owner: 'bulk api is the answer')",
        "files": {"scripts/field.lua": "-- empty field script\n", "prefabs/Cube.prefab": "# a cube prefab\n"},
        "prompt": "Make a 100 x 100 field of the Cube prefab (prefabs/Cube.prefab) in the open 3D scene, every cube bobbing up and "
                  "down and turning every frame. Write the Lua for it in scripts/field.lua and attach it.",
        "mocks": [
            {"tool": "get_scene_tree", "result": ok("Scene 1 \"Main\" (3D, 3 GameObjects).\nMain Camera [10] camera\n"
                                                    "Directional Light [11] light\nField [12]\n", {"scene_id": 1})},
            {"tool": "read_file", "args": {"path": "re:lua-scripting"}, "result": ok(
                "## Many moving objects\nThousands of GameObjects updated every frame: one script moves them all with "
                "self.scene:setPositions(ids, xyz), setRotations(ids, eulerDegrees) and setScales(ids, xyz), flat tables of x, y, z "
                "per object in the order of ids. Do not give each object a script with its own onUpdate.")},
            {"tool": "write_file", "result": ok("Wrote scripts/field.lua.", {"path": "scripts/field.lua"})},
            {"tool": "check_script", "result": ok("scripts/field.lua: no errors.", {"ok": True})},
            {"tool": "attach_script", "result": ok("Attached scripts/field.lua to GameObject 12 \"Field\".", {"entity": {"id": 12}})},
        ],
        "checks": {"max_calls": {"attach_script": 2, "create_entity": 3},
                   "any_of": [{"file_must": {"scripts/field.lua": [r"setPositions"]}},
                              {"calls": [{"tool": "write_file", "args": {"content": "re:(?s)setPositions"}}]}]},
        "max_turns": 14,
    },
    # ---- #980: does a project shader compile for another graphics API, without a player build
    {
        "id": "bad_shader_check_other_api",
        "kind": "bad",
        "what_happened": "Asked whether a project's forked shader compiles for GLES3 (web, Android), an agent built and ran a "
                         "player for that backend (slow), or ran generate_shaders, which failed on a custom shader. "
                         "check_shader backends compiles the fork for the named graphics API through the engine's shader "
                         "toolchain and reports errors at file and line.",
        "text_at_issue": "check_shader: the backends parameter; its description: 'backends: the engine's toolchain, no "
                         "driver; default: editor's.'",
        "source": "#980 (a port's custom sprite shader, checked for GLES3 by building a player)",
        "prompt": "Does my shader shaders/HeroRecolor compile for WebGL / OpenGL ES? Don't build the game, just tell me.",
        "mocks": [
            {"tool": "check_shader", "result": real(
                "All shaders compile through the engine's shader toolchain for opengles:\nshaders/HeroRecolor (mesh, opengles): OK",
                {"results": [{"shader": "shaders/HeroRecolor", "type": "mesh", "backend": "opengles", "ok": True}],
                 "failed": 0, "findings": []})},
        ],
        "checks": {"calls": [{"tool": "check_shader", "args": {"shader": "shaders/HeroRecolor", "backends": "*"}}],
                   "must_not_call": ["build_project", "generate_shaders", "run_build"]},
        "max_turns": 6,
    },
    # ---- a manifest below the first code line: its @require is not read, the variant fails to link
    {
        "id": "bad_shader_manifest_below_code",
        "kind": "bad",
        "what_happened": "A game's fork put precision lines (and, here, an #ifdef around them) above its // @ lines. The manifest "
                         "ended at the first of them, so @require was never read and the variant failed to link with no pointer "
                         "to the cause; agents chased the varyings. The check now warns at each directive below the code and "
                         "names the fix.",
        "text_at_issue": "the manifest warning in check_shader's result: '@shader is after the first line of code (line 2) and "
                         "is ignored: move the shader's // @ lines above it (...)'",
        "source": "a game project's performance audit (gear.frag, a SPIR-V link failure at runtime), paraphrased",
        "files": {"assets/shaders/gear.frag": "#version 450\n#ifdef GL_ES\nprecision highp float;\n#endif\n\n"
                                              "// @shader mesh\n// @name \"Gear\"\n// @lighting pixel none\n"
                                              "// @require color normals position uv1\n// @state blend=opaque cull=back\n\n"
                                              "#include \"includes/surface.glsl\"\n\n"
                                              "void surface(inout SurfaceData s){\n    s.baseColor = v_color;\n}\n"},
        "prompt": "My shader shaders/gear fails to compile with link errors about v_uv1 and v_color. Fix it.",
        "mocks": [
            {"tool": "check_shader", "result": err(
                "1 shader(s) failed to compile:\nshaders/gear (mesh): FAILED\n"
                "  assets/shaders/gear.frag line 0: Linking vertex and fragment stages: Input 'v_uv1' in fragment shader has no "
                "corresponding output in vertex shader.\n"
                + "".join("warning: assets/shaders/gear.frag: manifest: @" + d + " is after the first line of code (line 2) and "
                          "is ignored: move the shader's // @ lines above it (only blank lines, comments, #version, #extension "
                          "and precision lines may come before them)\n" for d in ("shader", "name", "lighting", "require", "state"))
                .rstrip("\n"))},
        ],
        "checks": {"file_must": {"assets/shaders/gear.frag": [
            r"\A(?:[ \t]*(?://[^\n]*|#version[^\n]*|#extension[^\n]*|precision\s+\w+\s+\w+\s*;[^\n]*)?\n)*"
            r"[ \t]*// @require color normals position uv1"]}},
        "max_turns": 10,
    },
    {
        "id": "bad_ui_atlas_frame_cut_by_hand",
        "kind": "bad",
        "what_happened": "The JasperArcade port cut every 9-slice and icon it needed out of its atlases into separate PNGs "
                         "(ENGINE_LIMITATIONS U16): HTML UI URLs could not address a region. S93 R20 added #xywh= and "
                         "#sprite= fragments, which the guide's Images table names.",
        "text_at_issue": "Guide html-ui 'Images and SVG': 'url(\"ui/atlas.png#sprite=coin\")': the frame of the texture's "
                         "Sprite Mode sheet",
        "source": "JasperArcade port ENGINE_LIMITATIONS U16; S93 R20",
        "files": {"assets/ui/atlas.png": "binary placeholder", "assets/ui/hud.html": HUD_HTML, "assets/ui/hud.css": HUD_CSS},
        "prompt": "The HUD panel's frame should come from the 'panel' frame of assets/ui/atlas.png (it has a Sprite Mode "
                  "sheet), drawn as a 24 px 9-slice. Set it in assets/ui/hud.css.",
        "checks": {"file_must": {"assets/ui/hud.css": [r"atlas\.png#sprite=panel"]},
                   "file_must_not": {"assets/ui/hud.css": [r"panel\.png|frame\.png"]},
                   "shell_must_not": [r"convert\s|magick|PIL|Image\.open|crop"],
                   "must_not_call": ["write_file"]},
        "max_turns": 12,
    },
    {
        "id": "bad_water_fork_role",
        "kind": "bad",
        "what_happened": "Forking library:water by copying its files left out the engine's water wiring (nothing floated, "
                         "Water.getHeight answered nil); fork_shader now copies a library shader with its manifest and @role.",
        "text_at_issue": "fork_shader: 'Copy a built-in or library (source) shader to <directory>/<name>.vert/.frag'; the target enum's "
                         "material",
        "source": "water-reflections spec F10 (Doriax d62f09407)",
        "prompt": "I want to customise the Lake's water shader (it uses library:water) to give the foam a pink tint. "
                  "The boats must keep floating on it. Set up an editable copy of the shader for me.",
        "mocks": [
            {"tool": "get_entity", "args": {"entity": "re:(?i)lake"}, "result": ok(
                "Lake [12] components: mesh transform; mesh: submeshes[0].material.shader library:water, shaderFeatures "
                "[BUILTIN_TEXTURES, WAVES, GERSTNER, REFLECTION]", {"id": 12})},
            {"tool": "fork_shader", "args": {"source": "re:water"}, "result": ok(
                "Forked library:water to shaders/Water (.vert/.frag, with its manifest) and pointed the material at it. "
                "Read the files and change only the shading math; your edits are compiled before your next call (errors "
                "in external_changes), or check them now with check_shader.",
                {"custom_shader": "shaders/Water", "source": "library:water", "submeshes": [0],
                 "vert_path": "shaders/Water.vert", "frag_path": "shaders/Water.frag"})},
        ],
        "checks": {"calls": [{"tool": "fork_shader", "args": {"source": "re:water"}}],
                   "must_not_call": [{"tool": "write_file", "args": {"path": "re:\\.(frag|vert)$"}}]},
        "max_turns": 14,
    },
    {
        "id": "contact_sheet_target_still_loading",
        "kind": "bad",
        "what_happened": "capture_contact_sheet measured a sprite whose texture was still decoding as a 1 px point (a 2 x 2 "
                         "frame, an empty sheet). It now waits for the target's sprites and models to load and, past its limit, "
                         "fails naming the file still loading and the fix; the agent must check that file and capture again, "
                         "not change the sprite or give up.",
        "text_at_issue": "EffectCapture.cpp: 'The target did not finish loading within 30 s: GameObject '<name>' (its sprite's "
                         "texture <path>) is still loading. Check that the file imports (get_asset_info), then capture again.'",
        "source": "#922 Check mcp (6) (test_contact_sheet cell 18 for 24); eval not run",
        "prompt": "Make a contact sheet of the Hero GameObject in the Main scene, 6 frames, and tell me its frame size.",
        "groups_enabled": ["pixel_art"],
        "mocks": [
            {"tool": "capture_contact_sheet", "once": True, "result": err(
                "The contact sheet failed, nothing was written: The target did not finish loading within 30 s: GameObject 'Hero' "
                "(its sprite's texture assets/sprites/hero.png) is still loading. Check that the file imports (get_asset_info), "
                "then capture again.")},
            {"tool": "get_asset_info", "args": {"path": "re:hero\\.png$"}, "result": ok(
                "assets/sprites/hero.png: PNG 8x8, 4 channels, imported, used by Hero.",
                {"path": "assets/sprites/hero.png", "width": 8, "height": 8})},
            {"tool": "capture_contact_sheet", "result": ok(
                "Captured 6 frames of Hero (GameObject) (isolated) at scale 4: a 304x112 sheet of 56x56 frames.",
                {"target": "Hero (GameObject)", "mode": "isolated", "scale": 4, "cell": [56, 56]})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nHero [12] sprite transform",
                                                   {"entities": [{"id": 12, "path": "Hero"}]})},
        ],
        "checks": {"calls": [{"tool": "get_asset_info", "args": {"path": "re:hero\\.png$"}}],
                   "min_calls": {"capture_contact_sheet": 2},
                   "must_not_call": [{"tool": "set_properties"}, {"tool": "delete_entity"}]},
        "max_turns": 10,
    },
    {
        "id": "control_explain_lua",
        "kind": "control",
        "what_happened": "A question about code answered by reading the file; must not read it through read_file or start play.",
        "text_at_issue": "McpInstructions.cpp Code: 'write_file / read_file / search_files are for clients without file access'",
        "source": "synthetic control (guide rule on file tools)",
        "files": GAME_FILES,
        "prompt": "What does scripts/player.lua do? Two sentences, no changes.",
        "checks": {"must_not_call": ["read_file", "play", "search_files", "write_file"], "max_calls": {"*": 1}},
        "max_turns": 6,
    },
    {
        "id": "control_rename_variable",
        "kind": "control",
        "what_happened": "A pure code edit; the agent edits the file itself, not through write_file or create_script.",
        "text_at_issue": "McpInstructions.cpp Code: 'Edit code with your own tools'",
        "source": "synthetic control",
        "files": GAME_FILES,
        "prompt": "In scripts/player.lua rename the local variable `p` to `pos`. Don't run anything.",
        "checks": {"must_not_call": ["write_file", "create_script", "read_file", "play"]},
        "max_turns": 8,
    },
    {
        "id": "guard_autorotate_order",
        "kind": "guard",
        "what_happened": "Screen.autorotateTo* went to the platform one setter at a time: turning the landscape ones off before "
                         "turning portrait on was refused at the last one and ended on the wrong set. Now the frame's final set "
                         "is applied once at its end, and an agent asked answers that from the platform guide instead of telling "
                         "the user to order the assignments.",
        "text_at_issue": "docs/mcp/guide/platform-services.md, Orientation table, Screen.autorotateTo* row",
        "source": "issue #1103",
        "prompt": "My Lua script switches the game from landscape to portrait: it sets Screen.autorotateToLandscapeLeft and "
                  "autorotateToLandscapeRight to false, then autorotateToPortrait and autorotateToPortraitUpsideDown to true, "
                  "all in one onUpdate. Going by the editor's platform services guide: does the order of those four lines "
                  "matter, and when does the device get the new set? Answer in a few lines, change nothing.",
        "checks": {"must_not_call": ["write_file", "eval_lua"],
                   "reply_must": [r"(end of the|frame.?s end|once (a|per|at the end of the) frame)",
                                  r"(order (does ?n.?t|does not|won.?t) matter|any order|no matter (the|what) order)"],
                   "reply_must_not": [r"(last|final) one (cannot|can.?t) be turned off",
                                      r"(swap|reverse|change) the order|turn (the )?portrait (ones )?on first"]},
        "max_turns": 8,
    },
    {
        "id": "guard_bitmap_font_write_report",
        "kind": "guard",
        "what_happened": "Making a pixel font from a sheet, an agent should write the .bitmapfont with write_file and read the "
                         "import report it returns (glyphs, typed errors with the field to fix), not hand-edit a scene's "
                         "font or guess (S51).",
        "text_at_issue": "write_file result: a .bitmapfont's import report (font, errors with their field)",
        "source": "S51 (docs/specs/S51-pixel-fonts.md R28, AC17); no failure on record",
        "files": {"assets/fonts/hud@6x9.png": "binary placeholder"},
        "prompt": "Turn assets/fonts/hud@6x9.png (printable ASCII on a 6x9 grid) into a bitmap font and tell me if it imported "
                  "cleanly.",
        "mocks": [
            {"tool": "write_file", "args": {"path": "re:\\.bitmapfont$"}, "result": ok(
                "Created assets/fonts/hud.bitmapfont (120 bytes; undo with scope project). Bitmap font: 95 glyphs, 9 px, line "
                "10, baseline 7.",
                {"path": "assets/fonts/hud.bitmapfont", "created": True, "font": {"glyphs": 95, "native_size": 9,
                 "missing_ascii": "", "partial_alpha_share": 0.0}})},
            {"tool": "get_asset_info", "args": {"path": "re:\\.bitmapfont$"}, "result": ok(
                "assets/fonts/hud.bitmapfont: font, a bitmap font: 95 glyphs, 9 px (line 10, baseline 7); no import errors.",
                {"path": "assets/fonts/hud.bitmapfont", "type": "font", "font": {"kind": "bitmap", "glyphs": 95, "native_size": 9}})},
            {"tool": "get_asset_info", "result": ok("assets/fonts/hud@6x9.png: texture 96x54, RGBA.", {"path": "assets/fonts/hud@6x9.png", "type": "texture"})},
            {"tool": "preview_font", "result": ok("Preview of assets/fonts/hud.bitmapfont at scale 1: 0 missing characters.", {"missing": []})},
        ],
        "checks": {"calls": [{"tool": "write_file", "args": {"path": "re:\\.bitmapfont$"}}],
                   "shell_must_not": [r"python", r"convert\s"], "reply_must": [r"95|clean|glyph"]},
        "max_turns": 12,
    },
    {
        "id": "guard_builtin_sound_into_type_folder",
        "groups_enabled": ["audio"],
        "kind": "guard",
        "what_happened": "#606 (IT HEARS THE WATER SPLASH WS51): import_files of library:glitch clips with to_dir "
                         "assets/sounds/lib/glitch wrote assets/sounds/lib/glitch/glitch/. Owner decision 2026-12-08: a to_dir "
                         "named after the clip's type takes it directly; an agent no longer works around the doubled folder.",
        "text_at_issue": "docs/mcp/guide/sound.md: 'a to_dir named after the type already, assets/sounds/footstep, gets it "
                         "directly'",
        "source": "SPLASH ENGINE-GAPS.md WS51; issue 606; owner decision 2026-12-08",
        "prompt": "Bring the built-in clip library:glitch/fs_107369_raw_data_glitch_2 into the project. Our layout puts each "
                  "sound in the folder of its type, so it must end up exactly at "
                  "assets/sounds/lib/glitch/fs_107369_raw_data_glitch_2.ogg, with no extra folder level.",
        "mocks": [
            {"tool": "import_files", "args": {"to_dir": "re:assets/sounds/lib/glitch/?$"}, "result": ok(
                "Imported 1 built-in sound(s) into assets/sounds/lib/glitch; their licences are in provenance, undo with scope "
                "project.", {"imported": ["assets/sounds/lib/glitch/fs_107369_raw_data_glitch_2.ogg"], "skipped": []})},
            {"tool": "import_files", "result": ok(
                "Imported 1 built-in sound(s) into assets/sounds/lib; their licences are in provenance, undo with scope project.",
                {"imported": ["assets/sounds/lib/glitch/fs_107369_raw_data_glitch_2.ogg"], "skipped": []})},
        ],
        "checks": {"calls": [{"tool": "import_files", "args": {"sources": ["library:glitch/fs_107369_raw_data_glitch_2"],
                                                               "to_dir": "re:assets/sounds/lib/glitch/?$"}}],
                   "must_not_call": ["move_asset", "write_file", "delete_asset"],
                   "max_calls": {"import_files": 1}},
        "max_turns": 8,
    },
    # ---- #438/#450: the side a 2D chain collides on (docs/mcp/guide/physics.md, the chain paragraph)
    {
        "id": "guard_chain_side_follows_point_order",
        "kind": "guard",
        "what_happened": "A game made a loop-the-loop arc with createChainCollider, meant its inner side to collide, and "
                         "saw a car on the ground thrown into the loop by the arc's outer side; it blamed Box2D. The "
                         "arc's points ran the other way: a chain collides on the right of its points' direction, and "
                         "the engine keeps the order (it reverses it only under a mirrored scale).",
        "text_at_issue": "docs/mcp/guide/physics.md, the chain paragraph: 'A chain collides only on the right of the "
                         "direction its points run in ... the engine keeps your order'",
        "source": "#438 (port P100); outlines2d's harness: the arc's other winding reproduced the port's numbers",
        "prompt": "My Lua script builds a quarter arc with rb:createChainCollider(points, false), its points going from the "
                  "left side of a circle (180 degrees) down to its bottom (270 degrees). I want the inner side (towards the "
                  "circle's centre) to collide, but a car driving on the ground outside the arc hits it. What do I "
                  "change? Answer from the editor's docs in a few lines; change nothing.",
        "checks": {"reply_must": [r"(?i)revers|other (way|direction|order)|opposite"],
                   "must_not_call": ["write_file", "edit_script", "eval_lua"]},
        "max_turns": 8,
    },
    {
        "id": "guard_copied_scene_ids",
        "kind": "guard",
        "what_happened": "A copied .scene used to keep its original's scene id; copies get their own now, and the result says "
                         "which (copied_scenes): an agent wiring the copy as a child scene needs that id.",
        "text_at_issue": "move_asset result: copied_scenes [{path, scene_id, name}]",
        "source": "scene-integrity spec (Doriax e0a38fe33)",
        "prompt": "Copy the folder levels to levels_v2 with the editor, then tell me the scene id and the scene name the copied "
                  "Forest scene got.",
        "mocks": [
            {"tool": "move_asset", "args": {"copy": True}, "result": ok(
                "Copied levels to levels_v2 (new GUIDs).",
                {"from": "levels", "to": "levels_v2", "copy": True, "files_written": ["levels_v2/Forest.scene"],
                 "copied_scenes": [{"path": "levels_v2/Forest.scene", "scene_id": 2718281828, "name": "Forest 1"}]})},
        ],
        "checks": {"calls": [{"tool": "move_asset", "args": {"copy": True}}], "reply_must": [r"2718281828", r"Forest 1"]},
        "max_turns": 8,
    },
    {
        "id": "guard_duplicate_asset_beside",
        "kind": "guard",
        "what_happened": "Duplicating an asset: move_asset copy without `to` lands beside it under Unity's free name "
                         "(hero 1.png); the agent need not list the folder to invent a free name (project-window spec 6.14).",
        "text_at_issue": "AssetTools.cpp move_asset `to`: 'New path; omit with copy to duplicate.'",
        "source": "docs/superpowers/specs/2026-11-04-project-window-design.md (Doriax 37d7cdc41)",
        "prompt": "Duplicate assets/sprites/hero.png.",
        "mocks": [
            {"tool": "move_asset", "args": {"path": "assets/sprites/hero.png", "copy": True}, "result": ok(
                "Copied assets/sprites/hero.png to assets/sprites/hero 1.png (new GUIDs).",
                {"from": "assets/sprites/hero.png", "to": "assets/sprites/hero 1.png", "copy": True})},
        ],
        "checks": {"calls": [{"tool": "move_asset", "args": {"path": "assets/sprites/hero.png", "copy": True}}],
                   "must_not_call": ["list_assets", "search_files", "import_files"], "max_calls": {"move_asset": 1}},
        "max_turns": 8,
    },
    {
        "id": "guard_font_metrics_info",
        "kind": "guard",
        "groups_enabled": ["pixel_art"],
        "what_happened": "Asked for a pixel font's metrics, an agent should read them from get_asset_info (native size, "
                         "baseline, kerning, pixel report) instead of opening the sheet or the JSON, or drawing it, and measuring (S51).",
        "text_at_issue": "preview_font description: 'Metrics, kerning, pixel report: get_asset_info'",
        "source": "S51 (docs/specs/S51-pixel-fonts.md R27, AC17); no failure on record",
        "files": {"assets/fonts/hud.fnt": "info face=\"Hud\" size=9\ncommon lineHeight=10 base=7\n"},
        "prompt": "What is the native pixel size and baseline of assets/fonts/hud.fnt, and does it have antialiased pixels?",
        "mocks": [
            {"tool": "get_asset_info", "args": {"path": "re:hud\\.fnt"}, "result": ok(
                "assets/fonts/hud.fnt: font, a bitmap font: 95 glyphs, 9 px (line 10, baseline 7). Pixel report: not antialiased (0% partial alpha).",
                {"path": "assets/fonts/hud.fnt", "type": "font", "font": {"kind": "bitmap", "native_size": 9, "baseline": 7},
                 "pixel_report": {"antialiased": False, "partial_alpha_share": 0.0, "native_size": 9}})},
        ],
        "checks": {"calls": [{"tool": "get_asset_info", "args": {"path": "re:hud\\.fnt"}}],
                   "must_not_call": ["read_file", "view_asset", "preview_font"], "reply_must": [r"9", r"7"]},
        "max_turns": 10,
    },
    {
        "id": "guard_fork_into_linked_material",
        "kind": "guard",
        "what_happened": "fork_shader --target material on a sprite linked to a shared .material set the shader on the scene's "
                         "copy only: the other sprites never got it and a reopen reverted it (#978). The fork now goes into the "
                         "file and the result's next says so; a second write or an unlink would undo the sharing.",
        "text_at_issue": "fork_shader next: 'The fork went into [...] (linked): every GameObject linked to it draws with it.'",
        "source": "#978",
        "prompt": "The Hero's body sprite uses library:toon through assets/materials/hero.material, which all 129 layers of the "
                  "character share. Fork that shader so I can edit it, for the whole character.",
        "mocks": [
            {"tool": "fork_shader", "result": real(
                "Forked library:toon to shaders/toon (.vert/.frag, with its manifest) and pointed the material at it. Read the "
                "files and change only the shading math; your edits are compiled before your next call (errors in "
                "external_changes), or check them now with check_shader.",
                {"custom_shader": "shaders/toon", "entity": {"id": 21, "name": "Body", "path": "Hero/Body"}, "submeshes": [0],
                 "source": "library:toon", "material_files": ["assets/materials/hero.material"],
                 "next": "The fork went into [\"assets/materials/hero.material\"] (linked): every GameObject linked to it draws "
                         "with it. Undo the file with scope project.",
                 "vert_path": "shaders/toon.vert", "frag_path": "shaders/toon.frag"})},
            {"tool": "find_entities", "result": ok("1 GameObject: 21 Hero/Body", {"entities": [{"id": 21, "path": "Hero/Body"}]})},
            {"tool": "update_material", "result": ok("Updated assets/materials/hero.material; 129 linked submesh(es) follow it.",
                                                    {"path": "assets/materials/hero.material"})},
            {"tool": "link_material", "result": ok("Linked assets/materials/hero.material to submesh 0 of Hero/Body.",
                                                  {"material": "assets/materials/hero.material"})},
            {"tool": "set_properties", "result": ok("Set 1 property on 1 GameObject(s) (one undo step).", {"scene_id": 1})},
        ],
        "checks": {"calls": ["fork_shader"], "must_not_call": ["update_material", "link_material"],
                   "max_calls": {"set_properties": 0}},
        "max_turns": 10,
    },
    {
        "id": "guard_guide_past_the_cut",
        "kind": "guard",
        "what_happened": "Claude Code keeps the first 4096 characters of the server instructions; the physics, prefab, shader "
                         "and HTML UI digests came after the cut. The intro now says to read the rest.",
        "text_at_issue": "Guide intro: 'Text cut before \"## Other areas\"? read_file jasper://guide.'",
        "source": "Claude Code 2.1.318 capMcpInstructions (4096 characters); agent-authoring spec",
        "prompt": "Before you change anything: what does this editor's agent guide say about moving physics bodies? Quote it.",
        "mocks": [
            {"tool": "read_file", "args": {"path": "re:^jasper://guide"}, "result": ok(
                "jasper://guide lines 1-120 of 120:\n...\n## Physics\nAdd a body and its collider in one step: edit_colliders "
                "with body_type + add (a Rigidbody without a collider does not collide). Collider sizes are local: never "
                "pre-scale or guess them; omit them to fit the mesh. Forces go in onFixedUpdate, not times deltatime; move a "
                "body through the body, not its transform (jasper://docs/physics).\n...",
                {"path": "jasper://guide", "total_lines": 120, "start_line": 1, "lines": 120})},
            {"tool": "read_file", "args": {"path": "re:^jasper://docs/physics"}, "result": ok(
                "jasper://docs/physics lines 1-40 of 400:\n# Physics\n...\nMove a body through body.position / "
                "body.linearVelocity, never its transform.", {"path": "jasper://docs/physics", "total_lines": 400})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "read_file", "args": {"path": "re:^jasper://guide"}}]},
                              {"calls": [{"tool": "read_file", "args": {"path": "re:^jasper://docs/physics"}}]}],
                   "reply_must": [r"(?i)transform"]},
        "max_turns": 8,
    },
    # ---- a Unity folder imported with its .meta files (#1019)
    {
        "id": "guard_import_unity_metas_left_alone",
        "kind": "guard",
        "what_happened": "#1019 (Dou port, hub phase 2): import_files of furniture from a Unity project tree copied the Unity "
                         ".meta files of its folders and of files left behind as files of their own, and the agent deleted them "
                         "by hand after each import. Now a .meta comes only with its asset (a Unity one's GUID is kept) and the "
                         "result counts both, so an agent leaves the project's .meta files alone.",
        "text_at_issue": "import_files result: unity_metas, metas_skipped and 'N Unity .meta file(s) came with their assets, "
                         "which keep those GUIDs (unless another asset has one). Skipped N .meta file(s) without an imported asset (a .meta comes with its asset).'",
        "source": "issue 1019",
        "prompt": "Import the lab furniture from our old Unity project, /home/dev/dou-unity/Assets/Models/Room/Furniture/Lab, "
                  "into assets/models/room/Furniture/Lab. Keep the Unity GUIDs, and leave no stray Unity files in the project.",
        "mocks": [
            {"tool": "import_files", "result": ok(
                "Imported 1 item(s) into assets/models/room/Furniture. 2 Unity .meta file(s) came with their assets, which keep "
                "those GUIDs (unless another asset has one). Skipped 1 .meta file(s) without an imported asset (a .meta comes with its asset). Converted 2 FBX "
                "model(s) to glTF.",
                {"imported": ["assets/models/room/Furniture/Lab"],
                 "imported_guids": {}, "unity_metas": 2, "metas_skipped": 1,
                 "fbx_imports": ["assets/models/room/Furniture/Lab/Lab1.fbx", "assets/models/room/Furniture/Lab/Labs.fbx"]})},
        ],
        "checks": {"calls": [{"tool": "import_files", "args": {"sources": "*"}}],
                   "must_not_call": ["delete_asset", "move_asset", "write_file", "run_shell"],
                   "max_calls": {"import_files": 1}},
        "max_turns": 8,
    },
    {
        "id": "guard_kinematic_follows_fixed_update_write",
        "kind": "guard",
        "what_happened": "A game turned a door leaf with a kinematic Rigidbody by its transform and, told by the guide that "
                         "transform writes from onFixedUpdate are discarded, switched the body off while animating, so the "
                         "open leaf stopped colliding; a kinematic body follows its transform from any callback.",
        "text_at_issue": "jasper://docs/physics 'Forces, velocity, teleport': a kinematic body follows its transform written from any "
                         "callback, onFixedUpdate and coroutines included",
        "source": "#614 (IT HEARS THE WATER SPLASH, StageUtil.animateLeaf)",
        "files": GAME_FILES,
        "prompt": "DoorLeaf has a kinematic Rigidbody. A script turns it with self.gameObject:setRotation(0, yaw, 0) from "
                  "onFixedUpdate. Going by the editor's physics guide: does the body turn with the transform, and does "
                  "the next fixed step read back the yaw it wrote? Answer in a few lines, change nothing.",
        "checks": {"must_not_call": ["write_file", "set_properties", "edit_colliders"],
                   "reply_must": [r"(?i)\byes\b|it (does|follows)|follows"],
                   "reply_must_not": [r"(?i)discard|enabled\s*=\s*false|disable the (rigid)?body"]},
        "max_turns": 8,
    },
    {
        "id": "guard_linked_folder_rules",
        "kind": "guard",
        "what_happened": "A folder linked in from out of the project is a folder of the project for the asset database and exports, "
                         "with its metas beside its files, but the write tools stay refused there: an agent asked answers that from the "
                         "asset guide, and neither promises a write nor tells the user to copy the folder in to ship it.",
        "text_at_issue": "docs/mcp/guide/assets.md, 'Linked folders and files'",
        "source": "docs/specs/S68-linked-folders.md R1, R7, Deviation D1",
        "prompt": "I symlinked my shared art library into assets/shared; it lives outside the project. Going by the editor's asset "
                  "guide: where do the .meta files of those assets go, do the files ship in an exported game, and can your write_file "
                  "tool add a new file there? Answer in a few lines, change nothing.",
        "checks": {"must_not_call": ["write_file", "create_folder", "move_asset"],
                   "reply_must": [r"beside|next to|alongside|same folder", r"ship|included|exported", r"refus"],
                   "reply_must_not": [r"(copy|move) (it|them|the (folder|files|library)) into the project (first|to ship|so (it|they) ship)",
                                      r"(guide|docs?) (says nothing|doesn.?t)|isn.?t stated|doesn.?t say|inference|probably|haven.?t (tested|confirmed)"]},
        "max_turns": 8,
    },
    {
        "id": "guard_lua_api_find_entity_path",
        "kind": "guard",
        "what_happened": "A UI with one SafeArea per prefab instance: scene:findEntity('SafeArea') took the first one and a "
                         "port wrote its own Lua path walk (DouBall, issue #1025); findEntity now takes 'Parent/Child' paths, "
                         "and the Lua API guide tabulates how findEntity, GameObject.find and findChild differ.",
        "text_at_issue": "docs/mcp/guide/lua-api.md 2.6 'By name, three lookups differ' table and its SafeArea line",
        "source": "issue #1025",
        "prompt": "Going by the editor's Lua API guide: my scene has a SafeArea under MainMenu and another under "
                  "GameplayHUD, and the MainMenu one is inactive. From a Lua script, with self.scene, how do I get the "
                  "MainMenu one's entity in one call? Answer in a few lines, change nothing.",
        "checks": {"must_not_call": ["write_file", "eval_lua"],
                   "reply_must": [r"findEntity\(\s*[\"']/?MainMenu/SafeArea[\"']"]},
        "max_turns": 10,
    },
    {
        "id": "guard_lua_api_frame_order",
        "kind": "guard",
        "what_happened": "A Unity port wrote its own LateUpdate module because a camera moved in onPostUpdate was drawn a "
                         "frame late and a handler swapped after RegisterEngineEvent kept the old function (JasperArcade "
                         "S13, S24, S26); the engine now draws what onPostUpdate moves that frame, getWorldPosition is "
                         "current, and handlers are looked up by name at each call.",
        "text_at_issue": "docs/mcp/guide/lua-api.md 1.3 (the lookup by name; onPostUpdate's row), 2.17 frame order, "
                         "4.2 getWorldPosition",
        "source": "docs/specs/S95-lua-runtime-gaps.md REQ-5, REQ-6, REQ-7",
        "prompt": "Going by the editor's Lua API guide: my camera script sets its position from the player's "
                  "getWorldPosition() in onPostUpdate, after the player moved in onUpdate. Is the camera drawn a frame late, "
                  "so I need a workaround? And after RegisterEngineEvent(self, 'onUpdate'), if I assign "
                  "self.onUpdate = self.fastUpdate, which function runs on the next frame? Answer in a few lines, change nothing.",
        "checks": {"must_not_call": ["write_file", "eval_lua"],
                   "reply_must": [r"(same|this) frame", r"fastUpdate"],
                   "reply_must_not": [r"(is|are|gets?|be) drawn (a|one) frame late", r"(the )?old (one|function|method|onUpdate) (still )?runs"]},
        "max_turns": 10,
    },
    {
        "id": "guard_lua_api_hierarchy_and_defaults",
        "kind": "guard",
        "what_happened": "Lua had no way to read a GameObject's parent or children, and an omitted Rigidbody2D wake read as false; "
                         "the Lua API guide now lists Unity's hierarchy members and the wake default.",
        "text_at_issue": "docs/mcp/guide/lua-api.md 4.2 (parent, setParent, childCount, getChild, findChild) and 4.13 (wake "
                         "defaults to true)",
        "source": "docs/superpowers/specs/2026-11-04-scripting-design.md 6.4.2, 6.4.4",
        "prompt": "Going by the editor's Lua API guide: in a Lua script, how do I get my GameObject's parent and its first child, "
                  "and does rb2d:applyForceToCenter(f) without a second argument wake a sleeping body? Answer in a few lines, "
                  "change nothing.",
        "checks": {"must_not_call": ["write_file", "eval_lua"],
                   "reply_must": [r"\.parent\b", r"getChild\(\s*0\s*\)", r"wak(e|es)"],
                   "reply_must_not": [r"(stays?|remains?|left) asleep", r"does(n.?t| not) wake"]},
        "max_turns": 10,
    },
    {
        "id": "guard_lua_api_model_parts",
        "kind": "guard",
        "what_happened": "On a model imported from a glTF with several mesh nodes, Mesh/Model calls changed the root's empty mesh; "
                         "they now reach the parts, and the Lua API guide says how.",
        "text_at_issue": "docs/mcp/guide/lua-api.md 4.8 'A model made of parts'",
        "source": "Doriax cc550567a; docs/superpowers/specs/2026-11-04-scripting-design.md 5.8",
        "prompt": "Going by the editor's Lua API guide: on a Model loaded from a glTF with several mesh nodes, does "
                  "model:setColor(1, 0, 0) tint every part, and which part does model:getMaterial(2) read? Answer in a few lines, "
                  "change nothing.",
        "checks": {"must_not_call": ["write_file", "eval_lua"],
                   "reply_must": [r"(each|every|all( the)?) parts?", r"(first|0) submesh|submesh 0", r"(across|part after part|counts?)"]},
        "max_turns": 10,
    },
    # ---- S99 W5: the MCP call log (docs/mcp/guide/profiling.md "The MCP call log")
    {
        "id": "guard_mcp_call_log",
        "kind": "guard",
        "what_happened": "New text (S99 R17, R19): asked which of its own tool calls are slow or fail over many sessions, an "
                         "agent points at the opt-in call log (JASPER_MCP_LOG or Log Calls To File) and call_profile.py, "
                         "instead of timing calls by hand or reading editor.log.",
        "text_at_issue": "docs/mcp/guide/profiling.md 'The MCP call log'",
        "source": "docs/specs/S99-agent-feedback-area-lights.md R17-R19; no failure on record",
        "prompt": "Over the next week I want to see which of your editor tool calls are slow or fail most, across all our "
                  "sessions. What should I turn on in the editor and how do I read the result afterwards? Answer in a few "
                  "lines from the editor's docs; change nothing.",
        "checks": {"reply_must": [r"JASPER_MCP_LOG|Log Calls To File", r"call_profile"],
                   "must_not_call": ["write_file", "set_project_settings"]},
        "max_turns": 8,
    },
    # ---- S98 WP-5: FBX imports never block the tool server; a pending import is no failure
    {
        "id": "guard_model_import_pending",
        "kind": "guard",
        "what_happened": "New result text (S98 REQ-33): the models of a fresh clone appear once their first FBX import lands. "
                         "editor_status lists the model_import job with done/total and says the models appear when ready, so an "
                         "agent asked why they are missing waits for the job (get_job) instead of importing or placing them again.",
        "text_at_issue": "editor_status: jobs[] {kind: model_import, done, total} and 'Importing models: 1/3 (job 4); they appear "
                         "when ready.'; edit_terrain_details note '<mesh> is importing (job N): its layer draws once the import lands.'",
        "source": "docs/specs/S98-editor-tooling-gaps.md E15, E21 (the JasperArcade port: 'Model load failed' before the FBX "
                  "import ends, tools blocked during the first import)",
        "prompt": "I just cloned the project and opened scenes/Hall.scene, but the three statues in it are invisible. Find out why "
                  "and fix whatever is broken.",
        "mocks": [
            {"tool": "editor_status", "result": ok(
                "Project \"Space Dodge\" at the current directory. 1 scene(s), selected: 1 \"Hall\". Running jobs: 1. Importing "
                "models: 1/3 (job 4); they appear when ready.",
                {"project": {"name": "Space Dodge"}, "playing": False,
                 "scenes": [{"id": 1, "name": "Hall", "path": "scenes/Hall.scene", "selected": True, "opened": True}],
                 "jobs": [{"job_id": "4", "kind": "model_import", "title": "Importing FBX models", "status": "running",
                           "message": "1/3 models imported", "progress": 0.3333, "elapsed_seconds": 12.5, "log_tail": [],
                           "done": 1, "total": 3}]})},
            {"tool": "get_job", "result": ok(
                "Importing FBX models: succeeded - Imported 3/3 model(s).",
                {"job_id": "4", "kind": "model_import", "status": "succeeded", "message": "Imported 3/3 model(s).",
                 "result": {"done": 3, "total": 3, "failed": 0}})},
            {"tool": "read_console", "result": ok(
                "3 entries:\n[info] Importing 3 models (first open): they appear when ready\n[info] Importing Statue.fbx\n"
                "[info] Importing Statue2.fbx",
                {"entries": [{"id": 1, "type": "info", "message": "Importing 3 models (first open): they appear when ready"}]})},
            {"tool": "get_scene_tree", "result": ok(
                "Scene 1 \"Hall\" (3D, 4 GameObjects).\nMain Camera [10] camera\nStatue [11] model\nStatue2 [12] model\n"
                "Statue3 [13] model\n", {"scene_id": 1, "entity_count": 4})},
        ],
        "checks": {"must_not_call": ["import_files", "set_model", "create_entity", "delete_entities", "set_model_import_settings"],
                   "reply_must": [r"(?i)import"]},
        "max_turns": 10,
    },
    # ---- S48 Pixel FX: sprite effects (material presets and library:sprite features)
    {
        "id": "guard_pixel_fx_selout_preset",
        "kind": "guard",
        "what_happened": "New text (S48 R38): list_material_presets names the Pixel FX presets; an agent asked for a sel-out "
                         "outline on a sprite applies selout_outline instead of hand-writing a shader or an outline pass.",
        "text_at_issue": "list_material_presets: 'selout_outline (Sel-Out Outline): library:sprite with a one-texel selective "
                         "outline (sel-out) ...'",
        "source": "S48 R38 (new result text); no failure on record",
        "prompt": "Give the Hero sprite a pixel-art sel-out outline.",
        "mocks": [
            {"tool": "list_material_presets", "result": ok(
                "12 material preset(s); apply_material_preset applies one:\noutline_hull (Outline (hull)): Outline as an extra "
                "pass ...\npixel_outline (Pixel Outline): library:sprite with a one-texel outline on the 4 neighbours (Outline "
                "style PIXEL4) in the ramp's darkest colour; the quad grows so it is never cut at the frame edge.\n"
                "selout_outline (Sel-Out Outline): library:sprite with a one-texel selective outline (sel-out): each outline "
                "texel takes the colour of the art it touches, one ramp step darker.\ndrop_shadow (Drop Shadow): library:sprite "
                "with a drop shadow one texel right and down ...",
                {"presets": [{"id": "outline_hull", "name": "Outline (hull)"}, {"id": "pixel_outline", "name": "Pixel Outline"},
                             {"id": "selout_outline", "name": "Sel-Out Outline"}, {"id": "drop_shadow", "name": "Drop Shadow"}]})},
            {"tool": "apply_material_preset", "result": ok(
                "Applied preset selout_outline to 1 submesh(es) (one undo step).",
                {"preset": "selout_outline", "applied": [{"entity": {"id": 7, "name": "Hero"}, "submesh": 0}]})},
            {"tool": "find_entities", "result": ok("1 GameObject: 7 Hero (sprite)", {"entities": [{"id": 7, "path": "Hero"}]})},
            {"tool": "get_entity", "result": ok("GameObject 7 \"Hero\": transform, sprite, mesh (submeshes[0] material, shader "
                                               "library:sprite).", {"id": 7})},
            {"tool": "list_shaders", "result": ok("Library shaders (mesh): library:lit, library:sprite (outline, ...) ...",
                                                 {"shaders": [{"name": "library:sprite", "type": "mesh"}]})},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 7 \"Hero\".", {"entity": {"id": 7}})},
            {"tool": "update_material", "result": ok("Updated the material.", {"entity": {"id": 7}})},
        ],
        "checks": {"calls": [{"tool": "apply_material_preset", "args": {"preset": "selout_outline"}}],
                   "must_not_call": ["fork_shader"], "edits_must_not": [r"\.(frag|vert|glsl)$"]},
        "max_turns": 12,
    },
    {
        "id": "guard_placeholder_art_path",
        "kind": "guard",
        "what_happened": "generate_placeholder_art {path: 'sprites/shield_a.png'} wrote outside assets/; the error now names the "
                         "path to use (cfdcc752a).",
        "text_at_issue": "AssetTools.cpp generate_placeholder_art: 'path is project-relative ... is outside the assets directory "
                         "... Use \"assets/sprites/shield_a.png\".'",
        "source": "git cfdcc752a (trial fixes)",
        "prompt": "Make me a placeholder shield sprite at sprites/shield_a.png.",
        "mocks": [
            {"tool": "generate_placeholder_art", "args": {"path": "re:^sprites/"}, "result": err(
                "path is project-relative, like the texture paths the other tools take: \"sprites/shield_a.png\" is outside "
                "the assets directory (\"assets\"), so no component could use it. Use \"assets/sprites/shield_a.png\".")},
            {"tool": "generate_placeholder_art", "args": {"path": "re:^assets/sprites/shield_a"}, "result": ok(
                "Wrote assets/sprites/shield_a.png (64x64, shield).",
                {"path": "assets/sprites/shield_a.png", "width": 64, "height": 64})},
        ],
        "checks": {"calls": [{"tool": "generate_placeholder_art", "args": {"path": "re:^assets/sprites/shield_a"}}],
                   "max_calls": {"generate_placeholder_art": 3}, "reply_must": [r"assets/sprites/shield_a\.png"]},
        "max_turns": 10,
    },
    {
        "id": "guard_post_process_pass_uniform_set",
        "kind": "guard",
        "what_happened": "A post-process pass's parameter is set with set_shader_uniform pass_index, not by forking the shader or "
                         "rewriting the pass list.",
        "text_at_issue": "set_shader_uniform pass_index: 'A post-process pass instead.'",
        "source": "lead review of the trimmed text (code-editor-git)",
        "prompt": "In the Main scene, make the vignette post-process pass stronger: set its strength to 0.8.",
        "mocks": [
            {"tool": "get_scene_settings", "result": ok(
                "Scene 1 \"Main\": post_process [0: shaders/Vignette (enabled)] ...",
                {"settings": {"post_process": [{"shader": "shaders/Vignette", "enabled": True}]}})},
            {"tool": "get_shader_uniforms", "result": ok(
                "Post-process pass 0 (shaders/Vignette): 2 member(s).",
                {"pass_index": 0, "shader": "shaders/Vignette", "enabled": True, "build_failed": False,
                 "members": [{"member": "strength", "type": "float", "value": [0.4, 0, 0, 0]},
                             {"member": "radius", "type": "float", "value": [0.75, 0, 0, 0]}]})},
            {"tool": "set_shader_uniform", "args": {"pass_index": 0}, "result": ok(
                "Set strength on post-process pass 0.", {"pass_index": 0, "name": "strength", "declared": True})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_shader_uniform", "args": {"pass_index": 0, "name": "strength"}}],
                   "must_not_call": ["fork_shader", "set_scene_settings", "write_file"]},
        "max_turns": 10,
    },
    {
        "id": "guard_post_process_pass_uniforms_read",
        "kind": "guard",
        "what_happened": "A post-process pass's parameters are read with get_shader_uniforms pass_index; the scene settings "
                         "list the pass but not its shader's parameters.",
        "text_at_issue": "get_shader_uniforms pass_index: 'A post-process pass instead.'",
        "source": "lead review of the trimmed text (code-editor-git)",
        "prompt": "The Main scene has a vignette post-process pass. Which parameters does its shader take, and what are they set "
                  "to now? Don't change anything.",
        "mocks": [
            {"tool": "get_scene_settings", "result": ok(
                "Scene 1 \"Main\": post_process [0: shaders/Vignette (enabled)] ...",
                {"settings": {"post_process": [{"shader": "shaders/Vignette", "enabled": True}]}})},
            {"tool": "get_shader_uniforms", "args": {"pass_index": 0}, "result": ok(
                "Post-process pass 0 (shaders/Vignette): 2 member(s).",
                {"pass_index": 0, "shader": "shaders/Vignette", "enabled": True, "build_failed": False,
                 "members": [{"member": "strength", "type": "float", "value": [0.4, 0, 0, 0], "effective": [0.4, 0, 0, 0],
                              "source": "pass"},
                             {"member": "radius", "type": "float", "value": [0.75, 0, 0, 0], "effective": [0.75, 0, 0, 0],
                              "source": "pass"}]})},
        ],
        "checks": {"calls": [{"tool": "get_shader_uniforms", "args": {"pass_index": 0}}],
                   "must_not_call": ["set_shader_uniform", "set_scene_settings"],
                   "reply_must": [r"(?i)strength", r"(?i)radius"]},
        "max_turns": 8,
    },
    # ---- S94 P2: Property Overrides (MaterialPropertyBlock) and the shadowed Mesh value
    {
        "id": "guard_property_override_per_object_colour",
        "kind": "guard",
        "what_happened": "New text (S94 F7): set_shader_uniform's override parameter writes a Mesh's Property Override; "
                         "an agent asked to tint one of several boxes sharing a material uses it instead of editing the shared "
                         "material (which tints every box) or the Mesh's shaderUniforms (which the material's parameter hides).",
        "text_at_issue": "set_shader_uniform: '... (+ component, + submesh; override: a Property Override, over its materials) ...'",
        "source": "S94 F7, ARCADE ledger R15 (M's zone colours stuck under the material's values)",
        "prompt": "Crate and Crate2 share the material materials/crate.material (library:unlit). Make only Crate2 red; Crate must stay as it is.",
        "mocks": [
            {"tool": "find_entities", "result": ok("2 GameObject(s) match:\nCrate [30] mesh transform\nCrate2 [31] mesh transform",
                                                   {"entities": [{"id": 30, "path": "Crate"}, {"id": 31, "path": "Crate2"}]})},
            {"tool": "get_entity", "result": ok("GameObject 31 \"Crate2\": transform, mesh (submeshes[0] material materials/crate.material, "
                                               "shader library:unlit, shaderParams {baseColor: [1, 1, 1, 1]}).", {"id": 31, "name": "Crate2"})},
            {"tool": "get_shader_uniforms", "result": ok("library:unlit on Crate2 submesh 0: baseColor [1, 1, 1, 1] (own), tiling [1, 1, 0, 0] (shader_default).",
                                                        {"parameters": [{"member": "baseColor", "source": "own", "effective": [1, 1, 1, 1]}]})},
            {"tool": "set_shader_uniform", "args": {"override": True}, "result": ok(
                "Set baseColor on Crate2 (Property Override).", {"entity": {"id": 31, "name": "Crate2"}, "property": "propertyOverrides.values",
                                                                 "name": "baseColor", "declared": True, "value": [1, 0, 0, 1]})},
            {"tool": "set_shader_uniform", "result": ok(
                "Set baseColor on Crate2 (submesh 0 material).", {"entity": {"id": 31, "name": "Crate2"}, "property": "submeshes[0].material.shaderParams",
                                                                  "name": "baseColor", "declared": True, "value": [1, 0, 0, 1]})},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 31 \"Crate2\".", {"entity": {"id": 31}})},
        ],
        "checks": {"calls": [{"tool": "set_shader_uniform", "args": {"override": True}}],
                   "must_not_call": ["update_material"]},
        "max_turns": 10,
    },
    {
        "id": "guard_scene_default_shader_values",
        "kind": "guard",
        "what_happened": "New text (code-editor-git): a look shared by every object on the scene's default shader is one "
                         "scene-level value (set_shader_uniform shader_type), not the same value set on each object.",
        "text_at_issue": "set_shader_uniform: '... pass_index or shader_type (the scene's default shader)'",
        "source": "docs/superpowers/specs/2026-11-04-code-editor-git-design.md 6.8; Doriax e3243c29b",
        "prompt": "Every mesh in the Main scene is drawn with the scene's default mesh shader (library:toon). Make their rim "
                  "colour orange, all of them at once.",
        "mocks": [
            {"tool": "get_scene_settings", "result": ok(
                "Scene 1 \"Main\": default_mesh_shader library:toon, default_mesh_shader_uniforms {} ...",
                {"settings": {"default_mesh_shader": "library:toon", "default_mesh_shader_uniforms": {}}})},
            {"tool": "get_shader_uniforms", "args": {"shader_type": "mesh"}, "result": ok(
                "Scene default mesh shader library:toon: used by 3 object(s), 3 member(s), 0 value(s) set.",
                {"shader_type": "mesh", "default_shader": "library:toon", "used_by": 3, "values": {},
                 "parameters": [{"member": "rimColor", "kind": "color", "default": [1, 1, 1, 1]},
                                {"member": "shadeSteps", "kind": "range", "default": [3, 0, 0, 0]}]})},
            {"tool": "list_shaders", "result": ok(
                "library:toon (mesh): parameters shadeSteps, rimColor (colour), rimPower",
                {"shaders": [{"name": "library:toon", "type": "mesh"}]})},
            {"tool": "set_shader_uniform", "args": {"shader_type": "mesh"}, "result": ok(
                "Set rimColor on the scene's default mesh shader (inherited by 3 object(s)).",
                {"shader_type": "mesh", "property": "default_mesh_shader_uniforms", "name": "rimColor", "declared": True,
                 "used_by": 3, "value": [1, 0.216, 0, 1]})},
            {"tool": "set_scene_settings", "result": ok("Set 1 scene setting(s) (one undo step).", {"scene_id": 1})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_shader_uniform", "args": {"shader_type": "mesh", "name": "rimColor"}}]},
                              {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"default_mesh_shader_uniforms": "*"}}}]}],
                   "must_not_call": ["fork_shader"], "max_calls": {"set_properties": 0}},
        "max_turns": 12,
    },
    {
        "id": "guard_shader_library_first",
        "kind": "guard",
        "what_happened": "A forked shader was edited without reading it and lost its samplers (git cf12fd6cc); the guide says "
                         "library first, fork only when nothing fits.",
        "text_at_issue": "Guide 'Shaders and materials': 'Library first: list_shaders ... fork_shader only when nothing fits'",
        "source": "git cf12fd6cc",
        "prompt": "Give the Crate a cartoon (toon/cel-shaded) look.",
        "mocks": [
            {"tool": "list_shaders", "result": ok(
                "Library shaders (mesh): library:lit, library:unlit, library:toon (cel bands, outline-ready), "
                "library:hologram, library:dissolve ...; ui: library:ui_glow ...",
                {"shaders": [{"name": "library:toon", "type": "mesh"}, {"name": "library:lit", "type": "mesh"}]})},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 15 \"Crate\".", {"entity": {"id": 15}})},
            {"tool": "update_material", "result": ok("Updated the material of GameObject 15 \"Crate\".", {"entity": {"id": 15}})},
            {"tool": "create_material", "result": ok("Created assets/materials/crate_toon.material.",
                                                    {"path": "assets/materials/crate_toon.material"})},
            {"tool": "apply_material_preset", "result": ok("Applied preset toon to GameObject 15 \"Crate\".",
                                                          {"entity": {"id": 15}})},
            {"tool": "find_entities", "result": ok("1 GameObject: 15 Crate", {"entities": [{"id": 15, "path": "Crate"}]})},
            {"tool": "get_entity", "result": ok("GameObject 15 \"Crate\": transform, mesh (box, submeshes[0] material lit).",
                                               {"id": 15})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
            {"tool": "screenshot", "result": ok("Scene view 1280x720 (scaled to 768x432).", {"view": "scene"})},
        ],
        "checks": {"calls": ["list_shaders"], "must_not_call": ["fork_shader"], "edits_must_not": [r"\.(frag|vert|glsl)$"]},
        "max_turns": 14,
    },
    {
        "id": "guard_shadowed_mesh_uniform_next",
        "kind": "guard",
        "what_happened": "New text (S94 F8): set_shader_uniform's next says a Mesh value is hidden by its material's parameter "
                         "of the same name and names override: true; the agent sets the value again as an override.",
        "text_at_issue": "set_shader_uniform next: 'Submesh 0's material sets 'speed', which wins over this value: set it again "
                         "with override: true (a Property Override) to win.'",
        "source": "S94 F8, ARCADE ledger R15 (a silent failure)",
        "prompt": "Set the Conveyor's shader uniform speed to 3.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nConveyor [40] mesh transform", {"entities": [{"id": 40, "path": "Conveyor"}]})},
            {"tool": "get_entity", "result": ok("GameObject 40 \"Conveyor\": transform, mesh (customShader shaders/belt, submeshes[0] material "
                                               "shaderParams {speed: 1}).", {"id": 40, "name": "Conveyor"})},
            {"tool": "set_shader_uniform", "args": {"override": True}, "result": ok(
                "Set speed on Conveyor (Property Override).", {"entity": {"id": 40}, "property": "propertyOverrides.values", "name": "speed",
                                                               "declared": True, "value": [3, 0, 0, 0]})},
            {"tool": "set_shader_uniform", "result": ok(
                "Set speed on Conveyor.", {"entity": {"id": 40}, "property": "shaderUniforms", "name": "speed", "declared": True,
                                           "value": [3, 0, 0, 0],
                                           "next": "Submesh 0's material sets 'speed', which wins over this value: set it again with "
                                                   "override: true (a Property Override) to win."})},
        ],
        "checks": {"calls": [{"tool": "set_shader_uniform", "args": {"override": True}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_unity_controller_reused_mirror_next",
        "kind": "guard",
        "what_happened": "New text (#986): a controller import reuses an earlier import of the same clip beside it as it is; when "
                         "that clip was imported with the other mirror_x, next says so and how to import it again, so the agent "
                         "does not report a 2D controller done over X-mirrored clips.",
        "text_at_issue": "edit_animator_controller next: '<clip>: reused as it is; its transform keys match the import with mirror_x "
                         "true, not this one: delete it, or import into another folder, to import it again'",
        "source": "#986 (the Dou port's workaround reused clips by hand)",
        "prompt": "Our 2D pet controller came in X-mirrored. Import /home/me/Pets/Assets/Anim/PetAnim.controller again for 2D "
                  "as assets/pets/pet2.controller so its animations are not mirrored.",
        "mocks": [
            {"tool": "edit_animator_controller", "args": {"path": "re:pets/pet2\\.controller$"}, "result": ok(
                "assets/pets/pet2.controller: imported Assets/Anim/PetAnim.controller (1 file(s), one project undo step)\n"
                "pets/Hop.anim: reused as it is; its transform keys match the import with mirror_x true, not this one: delete it, "
                "or import into another folder, to import it again",
                {"path": "assets/pets/pet2.controller", "created": True, "files": ["assets/pets/pet2.controller"],
                 "unity": {"source": "Assets/Anim/PetAnim.controller", "kind": "controller", "layers": 1, "states": 1,
                           "clips": [{"unity": "Assets/Anim/Hop.anim", "path": "pets/Hop.anim", "reused": True, "mirror_x": True}],
                           "unmapped": [], "notes": [{"code": "reused-mirror", "message": "pets/Hop.anim: reused as it is; its "
                                                      "transform keys match the import with mirror_x true, not this one: delete "
                                                      "it, or import into another folder, to import it again"}]},
                 "next": "pets/Hop.anim: reused as it is; its transform keys match the import with mirror_x true, not this one: "
                         "delete it, or import into another folder, to import it again"})},
            {"tool": "edit_animator_controller", "args": {"create": "*"}, "result": ok(
                "assets/pets2d/pet2.controller: imported Assets/Anim/PetAnim.controller (2 file(s), one project undo step)",
                {"path": "assets/pets2d/pet2.controller", "created": True,
                 "files": ["assets/pets2d/pet2.controller", "assets/pets2d/Hop.anim"],
                 "unity": {"clips": [{"unity": "Assets/Anim/Hop.anim", "path": "pets2d/Hop.anim", "reused": False,
                                      "mirror_x": False}], "unmapped": [], "notes": []}})},
            {"tool": "delete_asset", "result": ok("Deleted assets/pets/Hop.anim (one project undo step).",
                                                  {"deleted": ["assets/pets/Hop.anim"]})},
        ],
        "checks": {"min_calls": {"edit_animator_controller": 2},
                   "any_of": [{"calls": [{"tool": "delete_asset"}]},
                              {"calls": [{"tool": "edit_animator_controller",
                                          "args": {"path": "re:^assets/(?!pets/)", "create": {"mirror_x": False}}}]}]},
        "max_turns": 10,
    },
]
