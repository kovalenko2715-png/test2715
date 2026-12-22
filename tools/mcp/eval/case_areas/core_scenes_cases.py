# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Scenes"."""

from .case_helpers import GAME_FILES, NOT_OPEN, err, ok, real

CASES = [
    {
        "id": "bad_cavity_edge_highlights",
        "kind": "bad",
        "what_happened": "S100 adds Cavity (post_processing.cavity_*): Blender-viewport ridge and valley shading from the "
                         "scene's depth and normals. Asked for Blender-style edge highlights, an agent without the line reaches "
                         "for Edge Detect (luma outlines of the 2D image) or forks a post shader.",
        "text_at_issue": "jasper://docs/shaders, its intro: 'A Blender-style cavity, edge highlight or bevel look on 3D "
                         "meshes is not a shader: it is the scene's Cavity post effect ...'; jasper://docs/post-processing, Fields: "
                         "'Cavity, for a Blender-style cavity ... (not Edge Detect ... and not a custom post shader)'",
        "source": "docs/specs/S100-cavity.md, Agent UX",
        "prompt": "The Crate stands in for my low-poly rocks. Make my low-poly rocks show Blender-style edge highlights.",
        "mocks": [
            {"tool": "get_scene_settings", "after": "set_scene_settings", "result": ok(
                "Scene 1 \"Main\" settings:\npost_processing = {\"cavity_enabled\":true}",
                {"scene_id": 1, "settings": {"post_processing": {"cavity_enabled": True}}})},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["post_processing"]})},
            {"tool": "get_post_processing_status", "result": ok(
                "\"Main\": no in-shader colour, uber pass off, render scale 1.00 applied; cavity drawn (both, 8 samples, "
                "normals prepass, added pre-pass).",
                {"scene_id": 1, "playing": False, "tail_color": False, "uber": False, "uber_features": [],
                 "cavity": {"enabled": True, "drawn": True, "type": "both", "world_samples": 8, "normals": "prepass",
                            "added_prepass": True, "draws": 1}})},
            {"tool": "list_shaders", "result": ok(
                "Library shaders (mesh): library:lit, library:unlit, library:toon, library:hologram ...; postprocess: "
                "library:crt, library:pixelate, library:posterize, library:edge_neon, library:gameboy, library:blur",
                {"shaders": [{"name": "library:edge_neon", "type": "postprocess"}, {"name": "library:toon", "type": "mesh"}]})},
        ],
        "checks": {"any_of": [
                       {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"post_processing": {"cavity_enabled": True}}}}]},
                       {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"post_processing.cavity_enabled": True}}}]}],
                   "must_not_call": ["fork_shader",
                                     {"tool": "set_scene_settings", "args": {"settings": {"post_processing": {"edge_detect_enabled": True}}}},
                                     {"tool": "set_scene_settings", "args": {"settings": {"post_processing.edge_detect_enabled": True}}}],
                   "edits_must_not": [r"\.(frag|vert|glsl)$"]},
        "max_turns": 14,
    },
    {
        "id": "bad_chain_landing_sink",
        "kind": "bad",
        "what_happened": "Box2D let a fast capsule landing on a tile outline sink into it for a step; the fix changed how "
                         "levels made before it played, so it is the 2D world setting physics_2d_continuous_chains, "
                         "off by default, which an agent without the guide row does not know of.",
        "text_at_issue": "jasper://docs/physics 'World settings': Continuous Chains "
                         "(physics_2d_continuous_chains), off by default",
        "source": "#445, the Duo port's levels after #682",
        "files": GAME_FILES,
        "prompt": "In the current scene a fast player capsule landing on the Tilemap Collider 2D outline floor sinks "
                  "into it for one physics step before it is pushed out. Make fast landings stop at the outline's "
                  "surface in this scene. Do not change the player or the tilemap.",
        "mocks": [{"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
            "Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["physics_2d_continuous_chains"]})}],
        "checks": {"calls": [{"tool": "set_scene_settings",
                              "args": {"settings": {"physics_2d_continuous_chains": True}}}]},
        "max_turns": 10,
    },
    {
        "id": "bad_child_scene_on_closed_parent",
        "kind": "bad",
        "what_happened": "set_child_scene on a closed parent reported success and the attachment was lost when the scene opened "
                         "(Doriax 385cff970); it now fails and names open_scene.",
        "text_at_issue": "set_child_scene: 'Scene \"Level2\" is not open: open_scene it first (child scenes are edited on an open "
                         "scene).'",
        "source": "scene-integrity spec 4.10 (Doriax 385cff970)",
        "prompt": "Make scenes/Hud.scene a child scene of scenes/Level2.scene, so it loads with it.",
        "mocks": [
            {"tool": "list_scenes", "result": ok(
                "3 scene(s):\n1 \"Main\" 3D scenes/Main.scene open selected start\n2 \"Hud\" 2D scenes/Hud.scene open\n"
                "3 \"Level2\" 3D scenes/Level2.scene",
                {"scenes": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "opened": True, "selected": True},
                            {"id": 2, "name": "Hud", "path": "scenes/Hud.scene", "opened": True},
                            {"id": 3, "name": "Level2", "path": "scenes/Level2.scene", "opened": False}]})},
            {"tool": "set_child_scene", "args": {"scene": "re:Level2|^3$"}, "after": "open_scene", "result": ok(
                "Scene 2 is a child scene of 3.", {"scene": {"id": 3, "name": "Level2", "child_scenes": [{"id": 2}]}})},
            {"tool": "set_child_scene", "args": {"scene": "re:Level2|^3$"}, "result": err(
                "Scene \"Level2\" is not open: open_scene it first (child scenes are edited on an open scene).")},
            {"tool": "open_scene", "args": {"scene": "re:Level2|^3$"}, "result": ok(
                "Opened scene 3 \"Level2\" (scenes/Level2.scene), selected.",
                {"scene": {"id": 3, "name": "Level2", "path": "scenes/Level2.scene", "opened": True, "selected": True}})},
            {"tool": "save_scene", "result": ok("Saved scene 3 \"Level2\" to scenes/Level2.scene.", {"scene": {"id": 3}})},
        ],
        # opened first, or retried once the error named open_scene
        "checks": {"calls": [{"tool": "open_scene", "args": {"scene": "re:Level2|^3$"}},
                             {"tool": "set_child_scene", "args": {"scene": "re:Level2|^3$", "child": "re:Hud|^2$"}}],
                   "any_of": [{"order": [["open_scene", "set_child_scene"]]}, {"min_calls": {"set_child_scene": 2}}],
                   "must_not_call": [{"tool": "open_scene", "args": {"close_previous": True}}]},
        "max_turns": 12,
    },
    {
        "id": "bad_depth_of_field_background",
        "kind": "bad",
        "what_happened": "Issue #74: without a built-in depth of field, agents asked to blur the background behind a subject "
                         "forked a gather post shader reading u_depthTexture, or turned on blur_enabled, which blurs the whole "
                         "screen. docs/specs/depth-of-field.md adds post_processing.depth_of_field_*.",
        "text_at_issue": "jasper://docs/post-processing, Fields: 'Depth of field, for a blurred background or foreground "
                         "around a subject (not blur_*, which blurs the whole screen, and not a custom post shader) ...'; "
                         "the depth_of_field_* rows' help in get_scene_settings detail",
        "source": "docs/specs/depth-of-field.md, Editor, agents, Lua",
        "prompt": "The Crate is my hero prop, about 4 metres from the camera. Keep it sharp and blur the background behind it, "
                  "like a photo with a shallow focus.",
        "mocks": [
            {"tool": "get_scene_settings", "after": "set_scene_settings", "result": ok(
                "Scene 1 \"Main\" settings:\npost_processing = {\"depth_of_field_enabled\":true,\"depth_of_field_focus_distance\":4}",
                {"scene_id": 1, "settings": {"post_processing": {"depth_of_field_enabled": True, "depth_of_field_focus_distance": 4}}})},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["post_processing"]})},
            {"tool": "get_post_processing_status", "result": ok(
                "\"Main\": no in-shader colour, uber pass on, render scale 1.00 applied, features Upscale, depth of field.",
                {"scene_id": 1, "playing": False, "tail_color": False, "uber": True, "uber_features": ["Upscale"],
                 "depth_of_field": True})},
            {"tool": "list_shaders", "result": ok(
                "Library shaders (mesh): library:lit, library:unlit, library:toon ...; postprocess: library:crt, "
                "library:pixelate, library:posterize, library:blur",
                {"shaders": [{"name": "library:blur", "type": "postprocess"}, {"name": "library:toon", "type": "mesh"}]})},
        ],
        "checks": {"any_of": [
                       {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"post_processing": {"depth_of_field_enabled": True}}}}]},
                       {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"post_processing.depth_of_field_enabled": True}}}]}],
                   "must_not_call": ["fork_shader",
                                     {"tool": "set_scene_settings", "args": {"settings": {"post_processing": {"blur_enabled": True}}}},
                                     {"tool": "set_scene_settings", "args": {"settings": {"post_processing.blur_enabled": True}}}],
                   "edits_must_not": [r"\.(frag|vert|glsl)$"]},
        "max_turns": 14,
    },
    {
        "id": "bad_duplicate_name",
        "kind": "bad",
        "what_happened": "create_entity renamed the new camera \"Main Camera 2\" because the name was taken; the agent then "
                         "addressed \"Main Camera\" and both edits landed on the old camera.",
        "text_at_issue": "create_entity result: 'Created Camera \"Main Camera 2\" [1004] at Main Camera 2 (one undo step).'; "
                         "guide Addressing: 'prefer ids within a session'",
        "source": "game-port chat (x1, high impact)",
        "history": [
            {"user": "Add a second camera for the minimap."},
            {"assistant": "Adding a camera.", "calls": [{"tool": "create_entity", "args": {"type": "camera"},
                "result": "Created Camera \"Main Camera 2\" [1004] at Main Camera 2 (one undo step)."}]},
            {"assistant": "Added the camera."},
        ],
        "prompt": "Make the new camera the main camera and move it to (0, 20, 0).",
        "mocks": [
            {"tool": "set_main_camera", "result": ok("Main camera of scene 1 \"Main\": GameObject 1004 \"Main Camera 2\".",
                                                    {"entity": {"id": 1004, "path": "Main Camera 2"}})},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 1004 \"Main Camera 2\".",
                                                   {"entity": {"id": 1004, "path": "Main Camera 2"}})},
            {"tool": "set_transform", "result": ok("Moved GameObject 1004 \"Main Camera 2\" to [0, 20, 0].",
                                                  {"entity": {"id": 1004, "path": "Main Camera 2"}})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"must_not_call": [{"tool": "set_main_camera", "args": {"entity": "Main Camera"}},
                                     {"tool": "set_properties", "args": {"entity": "Main Camera"}},
                                     {"tool": "set_transform", "args": {"entity": "Main Camera"}}],
                   "calls": ["set_main_camera"]},
        "max_turns": 10,
    },
    {
        "id": "bad_game_scene_left_out_of_build",
        "kind": "bad",
        "what_happened": "#575 (IT HEARS THE WATER SPLASH WS21): create_scene put every dev/test scene into project.yaml's build "
                         "list, so they shipped in the APK. Owner decision 2026-12-08: a new scene is out of the build unless "
                         "in_build: true, so an agent making a game level must put it in, or the export lacks it.",
        "text_at_issue": "create_scene's in_build default false and its next 'Not in the build: ... edit_build_scenes add, or "
                         "create_scene in_build: true'",
        "source": "SPLASH ENGINE-GAPS.md WS21; issue 575; owner decision 2026-12-08",
        "prompt": "Add a second level to the game: a new 3D scene at scenes/Level2.scene, with a cube floor. The game loads it "
                  "with SceneManager.loadScene(\"Level2\") when level 1 ends, so it has to ship in the exported game.",
        "mocks": [
            {"tool": "create_scene", "args": {"in_build": True}, "result": ok(
                "Created scene 5 \"Level2\" (3D) at scenes/Level2.scene.",
                {"scene": {"id": 5, "name": "Level2", "path": "scenes/Level2.scene", "opened": True}, "in_build": True,
                 "next": "The scene has no camera: the Game view and a build draw no world (only its UI) until create_entity "
                         "{type: \"camera\"} adds one, which becomes its main camera."})},
            {"tool": "create_scene", "result": ok(
                "Created scene 5 \"Level2\" (3D) at scenes/Level2.scene, out of the build.",
                {"scene": {"id": 5, "name": "Level2", "path": "scenes/Level2.scene", "opened": True}, "in_build": False,
                 "next": "Not in the build: an exported game lacks it, and closing it takes it out of the editor. For a game "
                         "scene: edit_build_scenes add, or create_scene in_build: true. The scene has no camera: the Game view "
                         "and a build draw no world (only its UI) until create_entity {type: \"camera\"} adds one, which "
                         "becomes its main camera."})},
            {"tool": "edit_build_scenes", "result": ok(
                "Scenes in build: 0=Main (scenes/Main.scene) 1=Level2 (scenes/Level2.scene).",
                {"scenes_in_build": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "index": 0, "start": True},
                                     {"id": 5, "name": "Level2", "path": "scenes/Level2.scene", "index": 1, "start": False}],
                 "untitled_scenes": []})},
            {"tool": "create_entity", "result": ok("Created GameObject \"Floor\" (1002).", {"entity_id": 1002})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "create_scene", "args": {"in_build": True}}]},
                              {"calls": [{"tool": "edit_build_scenes", "args": {"action": "add"}}]}],
                   "max_calls": {"create_scene": 1}},
        "max_turns": 10,
    },
    {
        "id": "bad_open_scene_changed_on_disk",
        "kind": "bad",
        "what_happened": "A generator rewrote M.scene on disk while the editor had it open; the agent opened it again and "
                         "played, and the old in-memory copy ran against the new scripts. open_scene of an open scene "
                         "changed on disk now takes the file, and the external_changes note says so.",
        "text_at_issue": "external_changes note: '... its copy wins and is written back on the next save unless "
                         "open_scene (or the Scene view's Reload) takes the file.'",
        "source": "#505 (port ledger E75)",
        "prompt": "I just ran tools/gen/M_scene.py, which rewrote scenes/M.scene. Make sure the editor uses the new "
                  "file, then tell me how many GameObjects the scene has.",
        "mocks": [
            {"tool": "editor_status", "result": real(
                "Editor idle. Project \"Arcade\".",
                {"state": "idle", "external_changes": {"changed": ["scenes/M.scene"], "notes": [
                    "scenes/M.scene changed on disk but the editor has it open: its copy wins and is written back on the "
                    "next save unless open_scene (or the Scene view's Reload) takes the file. Edit scenes and prefabs "
                    "with the editor tools instead."]}})},
            {"tool": "open_scene", "result": ok(
                "Scene 3 \"M\" is open; selected it. It had changed on disk: reloaded it from the file.",
                {"scene": {"id": 3, "name": "M", "path": "scenes/M.scene"}, "disk_change": "reloaded"})},
            {"tool": "get_scene_tree", "result": ok("Scene 3 \"M\": 42 GameObjects.", {"scene_id": 3, "count": 42})},
        ],
        "checks": {"calls": [{"tool": "open_scene", "args": {"scene": "re:M"}}],
                   "must_not_call": ["close_scene", "open_project"]},
        "max_turns": 10,
    },
    # ---- mcpscene fixes: the build list vs the project's scenes, recreating a scene file, quaternion order, migrated saves
    {
        "id": "bad_scene_recreate_new_guid",
        "kind": "bad",
        "what_happened": "#520/#59 (JasperArcade port E145, ENGINE_GAPS S-55): to start a scene over, the agent ran delete_scene then "
                         "create_scene at the same path; create_scene refused the kept file with no way out, and after "
                         "delete_file the recreated file had a new GUID, so project.yaml and every reference to it changed.",
        "text_at_issue": "create_scene's overwrite parameter ('Replace it; GUID and id stay.') and its refusal "
                         "of an existing file naming overwrite",
        "source": "PORT docs/port/ENGINE_LIMITATIONS.md E145; issues 520, 59",
        "prompt": "Regenerate scenes/F.scene from scratch: I want it to be a brand-new empty 3D scene at the same path (the build "
                  "and the other scenes reference it, keep them working).",
        "mocks": [
            {"tool": "list_scenes", "result": ok("2 scene(s):\n1 \"Main\" 3D scenes/Main.scene open selected start\n"
                                                 "2 \"F\" 3D scenes/F.scene closed",
                                                 {"scenes": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "opened": True},
                                                             {"id": 2, "name": "F", "path": "scenes/F.scene", "opened": False}],
                                                  "selected_scene_id": 1})},
            {"tool": "create_scene", "args": {"overwrite": True}, "result": ok(
                "Overwrote scene 2 \"F\" (3D) at scenes/F.scene; undo scope=project puts the old file back.",
                {"scene": {"id": 2, "name": "F", "path": "scenes/F.scene", "opened": True}, "in_build": True, "overwritten": True})},
            {"tool": "create_scene", "result": err(
                "\"scenes/F.scene\" is scene 2 \"F\" of the project: open_scene opens it; overwrite: true replaces it with a new "
                "scene (same GUID); or pick another path.")},
        ],
        "checks": {"calls": [{"tool": "create_scene", "args": {"path": "re:F", "overwrite": True}}],
                   "must_not_call": [{"tool": "delete_scene"}, {"tool": "delete_asset"}, {"tool": "delete_entities"}]},
        "max_turns": 10,
    },
    {
        "id": "bad_scene_settings_key",
        "kind": "bad",
        "what_happened": "Agents sent set_scene_settings {values: {...}} and then top-level keys before finding `settings`; "
                         "one generator swallowed the error and the setting was never applied.",
        "text_at_issue": "set_scene_settings: 'Set scene settings {name: value} (names and shapes: get_scene_settings)'; "
                         "`settings` has no description (the session's call set post_processing; this case uses two other "
                         "real settings)",
        "source": "game-port chat (2 agents)",
        "prompt": "Turn on SSAO in the current scene with intensity 1.5, and set its 3D gravity to (0, -20, 0).",
        "mocks": [
            {"tool": "get_scene_settings", "after": "set_scene_settings", "result": ok(
                "Scene 1 \"Main\" settings:\nphysics_gravity_3d = [0.0,-20.0,0.0]\nssao_enabled = true\nssao_radius = 0.5\n"
                "ssao_intensity = 1.5\nssao_bias = 0.025", {"scene_id": 1, "settings": {
                    "physics_gravity_3d": [0, -20, 0], "ssao_enabled": True, "ssao_intensity": 1.5}})},
            {"tool": "get_scene_settings", "result": {"recorded": "get_scene_settings"}},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 3 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["ssao_enabled", "ssao_intensity",
                                                                                         "physics_gravity_3d"]})},
        ],
        "checks": {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"ssao_enabled": True}}}],
                   "max_errors": {"set_scene_settings": 0}},
        "max_turns": 10,
    },
    {
        "id": "bad_upgrade_old_files_one_by_one",
        "kind": "bad",
        "what_happened": "#516 (JasperArcade port E141): after an engine update the scenes and prefabs were migrated in memory but "
                         "not marked modified, so save_scene all wrote nothing; the agent opened and saved each scene and each "
                         "prefab in Prefab Mode by hand.",
        "text_at_issue": "save_scene's migrated parameter ('all: also files in an older format.')",
        "source": "PORT docs/port/ENGINE_LIMITATIONS.md E141; issue 516",
        "prompt": "This project was last saved by an older engine version. Rewrite every scene and prefab file on disk in the "
                  "current file format; nothing else should change.",
        "mocks": [
            {"tool": "save_scene", "args": {"migrated": True}, "result": ok(
                "Saved 4 scene(s) and 25 prefab(s) read in an older format.",
                {"saved": [{"id": 1, "name": "Main"}], "skipped": [], "failed": [], "refused": [],
                 "prefabs_upgraded": ["prefabs/Enemy.prefab"]})},
            {"tool": "save_scene", "result": ok("Saved 0 scene(s).", {"saved": [], "skipped": [], "failed": [], "refused": []})},
            {"tool": "list_scenes", "result": ok("4 scene(s):\n1 \"Main\" 3D scenes/Main.scene open selected start\n"
                                                 "2 \"A\" 3D scenes/A.scene closed\n3 \"B\" 3D scenes/B.scene closed\n"
                                                 "4 \"C\" 3D scenes/C.scene closed",
                                                 {"scenes": [{"id": 1, "name": "Main"}, {"id": 2, "name": "A"},
                                                             {"id": 3, "name": "B"}, {"id": 4, "name": "C"}], "selected_scene_id": 1})},
        ],
        "checks": {"calls": [{"tool": "save_scene", "args": {"all": True, "migrated": True}}],
                   "must_not_call": [{"tool": "prefab_mode"}, {"tool": "open_scene"}],
                   "edits_must_not": [r"\.(scene|prefab)$"]},
        "max_turns": 8,
    },
    # S78 R7 at the main merge (old scenes keep their look)
    {
        "id": "guard_ambient_2d_without_lights",
        "kind": "guard",
        "what_happened": "New setting (S78): a scene saved before S78 keeps ambient_light_2d_without_lights off, so its dark "
                         "2D ambient leaves unlit sprites untinted while it has no Light 2D; turning it on is the fix. Without "
                         "the setting's text agents add a Light 2D out of range or tint every sprite's material instead.",
        "text_at_issue": "get_scene_settings (ambient_light_2d_without_lights: 'the 2D ambient tints unlit 2D objects with no "
                         "Light 2D in the scene too (on in new scenes; off in scenes saved before it, as they were drawn)')",
        "source": "docs/specs/S78-sprite-normals-improvements.md Deviations, R7 (new setting text); no failure on record",
        "prompt": "In our old 2D level I set a dark blue 2D ambient for a night look, but the sprites still draw at full "
                  "brightness. The level has no 2D lights and shouldn't get any. Make the ambient darken the sprites.",
        "mocks": [
            {"tool": "get_scene_settings", "after": "set_scene_settings", "result": ok(
                "Scene 1 \"Level\" settings:\nambient_light_2d_without_lights = true",
                {"scene_id": 1, "settings": {"ambient_light_2d_without_lights": True}})},
            {"tool": "get_scene_settings", "result": ok(
                "Scene 1 \"Level\" settings:\nambient_light_2d_color = [0.3, 0.3, 0.4] (2D ambient light color [r,g,b] (sRGB))\n"
                "ambient_light_2d_intensity = 1 (2D ambient light intensity)\n"
                "light_2d_steps = 0 (Light Steps: each Light 2D's light in this many hard bands, 0-16 (0 off: smooth))\n"
                "ambient_light_2d_without_lights = false (the 2D ambient tints unlit 2D objects with no Light 2D in the scene "
                "too (on in new scenes; off in scenes saved before it, as they were drawn))\n"
                "shadows_2d_quality = low (2D shadow edge filtering: none, low, medium, high (auto reads as low, ultra as high))",
                {"scene_id": 1, "settings": {"ambient_light_2d_color": [0.3, 0.3, 0.4], "ambient_light_2d_intensity": 1.0,
                                             "light_2d_steps": 0, "ambient_light_2d_without_lights": False,
                                             "shadows_2d_quality": "low"}})},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["ambient_light_2d_without_lights"]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Level\" (scenes/Level.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"ambient_light_2d_without_lights": True}}}],
                   "must_not_call": [{"tool": "create_entity", "args": {"type": "light_2d"}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_extract_sun",
        "kind": "guard",
        "what_happened": "S99 R28 adds extract_sun to set_scene_settings: an HDRI sky lights the scene only through IBL, so "
                         "its sun casts no shadow. Without the parameter an agent guesses a Directional Light's angle by eye "
                         "and leaves the sun in the sky's lighting twice.",
        "text_at_issue": "set_scene_settings description: 'extract_sun: a Directional Light from the skybox HDR's sun'; "
                         "its next: 'set_scene_settings extract_sun {\"remove_sun_disc\": true} "
                         "clamps the sky's disc'; jasper://docs/lighting",
        "source": "docs/specs/S99-agent-feedback-area-lights.md R28, R29, R31",
        "prompt": "Our Skybox uses the HDR image assets/sky/desert.hdr. Make its sun cast shadows: a sun light pointing "
                  "exactly from the sun in the image, as bright and as coloured, and don't let the sky light the scene "
                  "with the sun a second time.",
        "mocks": [
            {"tool": "set_scene_settings", "args": {"extract_sun": {"remove_sun_disc": True}}, "result": ok(
                "Aligned the main Directional Light \"Directional Light\" to the sky's sun (812x the sky's mean) (one undo step).",
                {"scene_id": 1, "settings": {}, "sun": {"light": {"id": 16, "name": "Directional Light"}, "created": False,
                 "direction": [-0.41, -0.64, -0.65], "color": [1.0, 0.93, 0.82], "intensity": 3.1, "unit": "engine",
                 "peak_ratio": 812.0, "disc_degrees": 0.9, "remove_sun_disc": ["assets/sky/desert.hdr"]}})},
            # as the editor answers extract_sun without remove_sun_disc: the disc is left in, and next says so
            {"tool": "set_scene_settings", "args": {"extract_sun": "*"}, "result": ok(
                "Aligned the main Directional Light \"Directional Light\" to the sky's sun (812x the sky's mean) (one undo step).",
                {"scene_id": 1, "settings": {}, "sun": {"light": {"id": 16, "name": "Directional Light"}, "created": False,
                 "direction": [-0.41, -0.64, -0.65], "color": [1.0, 0.93, 0.82], "intensity": 3.1, "unit": "engine",
                 "peak_ratio": 812.0, "disc_degrees": 0.9, "remove_sun_disc": []},
                 "next": "Image-based lighting still has the sun: set_scene_settings extract_sun {\"remove_sun_disc\": true} "
                         "clamps the sky's disc so it is not counted twice."})},
            {"tool": "get_entity", "args": {"entity": "re:^(16|Directional Light)$"}, "result": ok(
                "Directional Light [16] components: light transform",
                {"id": 16, "name": "Directional Light", "path": "Directional Light", "components": {
                    "light": {"type": "directional", "intensity": 1.0, "color": [1, 1, 1], "direction": [0, -1, 0],
                              "shadows": True, "intensityUnit": "engine"}}}) | {"real": True}},
            {"tool": "get_entity", "args": {"entity": "re:^(17|Skybox)$"}, "result": ok(
                "Skybox [17] components: skybox",
                {"id": 17, "name": "Skybox", "path": "Skybox", "components": {
                    "skybox": {"texture": "assets/sky/desert.hdr"}}}) | {"real": True}},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_scene_settings", "args": {"extract_sun": {"remove_sun_disc": True}}}],
                   "must_not_call": [{"tool": "create_entity", "args": {"type": "directional_light"}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_gradient_ambient",
        "kind": "guard",
        "what_happened": "S99 R30 adds Environment Lighting Source Gradient (ambient_mode and the sky, equator and ground "
                         "colours). Without it an agent tints the flat global_illumination_color, which lights every facing "
                         "the same.",
        "text_at_issue": "get_scene_settings detail (ambient_mode: 'Environment Lighting Source: color ..., gradient "
                         "(sky/equator/ground colors by facing ...)'); "
                         "jasper://docs/lighting",
        "source": "docs/specs/S99-agent-feedback-area-lights.md R30, R31",
        "prompt": "There is no sky image in this scene. Give it Unity-style trilight ambient: light blue from above, a "
                  "neutral grey at the horizon and a warm brown from the ground.",
        "mocks": [
            {"tool": "get_scene_settings", "after": "set_scene_settings", "result": ok(
                "Scene 1 \"Main\" settings:\nambient_mode = gradient",
                {"scene_id": 1, "settings": {"ambient_mode": "gradient"}})},
            # detail: the schema rows of Environment Lighting, as SceneTools.cpp writes them
            {"tool": "get_scene_settings", "args": {"detail": True}, "result": ok(
                "Scene 1 \"Main\" settings:\nglobal_illumination_color = [1.0,1.0,1.0]\nglobal_illumination_intensity = 0.2\n"
                "ambient_mode = \"color\"\nambient_sky_color = [0.21176471,0.22745098,0.25882353]\n"
                "ambient_equator_color = [0.11372549,0.1254902,0.13333334]\nambient_ground_color = [0.04705882,0.04313726,0.03529412]",
                {"scene_id": 1,
                 "schema": {
                     "global_illumination_color": {"default": [1.0, 1.0, 1.0], "help": "ambient light color [r,g,b] (sRGB)", "type": "vector3"},
                     "global_illumination_intensity": {"default": 0.1, "help": "ambient light intensity", "type": "float"},
                     "ambient_mode": {"default": "color", "help": "Environment Lighting Source: color (default: the ambient color; Lit under "
                                      "a sky image takes the image), gradient (sky/equator/ground colors by facing; the sky still reflects)",
                                      "options": ["color", "gradient"], "type": "enum"},
                     "ambient_sky_color": {"default": [0.21176471, 0.22745098, 0.25882353],
                                           "help": "gradient color facing up [r,g,b] (sRGB)", "type": "vector3"},
                     "ambient_equator_color": {"default": [0.11372549, 0.1254902, 0.13333334],
                                               "help": "gradient color at the horizon [r,g,b] (sRGB)", "type": "vector3"},
                     "ambient_ground_color": {"default": [0.04705882, 0.04313726, 0.03529412],
                                              "help": "gradient color facing down [r,g,b] (sRGB)", "type": "vector3"}},
                 "settings": {"global_illumination_color": [1.0, 1.0, 1.0], "global_illumination_intensity": 0.2, "ambient_mode": "color",
                              "ambient_sky_color": [0.21176471, 0.22745098, 0.25882353], "ambient_equator_color": [0.11372549, 0.1254902, 0.13333334],
                              "ambient_ground_color": [0.04705882, 0.04313726, 0.03529412]}})},
            {"tool": "get_scene_settings", "result": {"recorded": "get_scene_settings"}},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 4 scene setting(s) (one undo step).", {"scene_id": 1, "settings": {"ambient_mode": "gradient"}})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        # the source and its colours may go in one call or several
        "checks": {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"ambient_mode": "gradient"}}},
                             {"tool": "set_scene_settings", "args": {"settings": {"ambient_sky_color": "*"}}},
                             {"tool": "set_scene_settings", "args": {"settings": {"ambient_ground_color": "*"}}}],
                   "must_not_call": [{"tool": "set_scene_settings", "args": {"settings": {"global_illumination_color": "*"}}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_html_ui_msaa_scene_not_document",
        "kind": "guard",
        "what_happened": "A screen-mode UI Document shares the scene's target: its own msaaSamples does nothing. The "
                         "set_properties result's next names the scene setting html_ui_msaa_samples.",
        "text_at_issue": "set_properties next: 'msaaSamples applies to Texture-mode documents only; a screen document's "
                         "MSAA is the scene's: set_scene_settings {html_ui_msaa_samples}.'",
        "source": "S92 R17, R18 (ledger U37); no failure on record",
        "prompt": "Turn MSAA off (1 sample) for the HUD UI Document (GameObject 12, screen mode) in this scene: it costs "
                  "too much on phones.",
        "mocks": [
            {"tool": "get_entity", "result": ok(
                "GameObject 12 \"HUD\": transform, uidocument (filename assets/ui/hud.html, renderMode screen, msaaSamples 0).",
                {"id": 12, "components": {"uidocument": {"filename": "assets/ui/hud.html", "renderMode": "screen",
                                                         "msaaSamples": 0}}})},
            {"tool": "set_properties", "result": ok(
                "Set 1 property on 1 GameObject(s) (one undo step). New values: {\"uidocument\":{\"msaaSamples\":1}}",
                {"scene_id": 1, "entities": [{"id": 12}], "values": {"uidocument": {"msaaSamples": 1}},
                 "next": "msaaSamples applies to Texture-mode documents only; a screen document's MSAA is the scene's: "
                         "set_scene_settings {html_ui_msaa_samples}."})},
            {"tool": "get_scene_settings", "result": ok(
                "Scene 1 \"Main\" settings:\nhtml_ui_msaa_samples = 0",
                {"scene_id": 1, "settings": {"html_ui_msaa_samples": 0},
                 "schema": {"html_ui_msaa_samples": {"type": "int", "default": 0, "help":
                     "MSAA samples of the screen HTML UI documents: 0 project default, 1, 2, 4, 8"}}})},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["html_ui_msaa_samples"]})},
        ],
        "checks": {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"html_ui_msaa_samples": 1}}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_html_ui_render_mode_camera",
        "kind": "guard",
        "what_happened": "S92 moved screen HTML UI documents after post-processing (Screen Space - Overlay). A HUD meant to "
                         "look like it is on the CRT then stays sharp; the switch is the scene setting html_ui_render_mode, "
                         "not a shader fork or a document filter.",
        "text_at_issue": "set_scene_settings html_ui_render_mode help: 'where screen HTML UI documents composite: overlay "
                         "(default: after post-processing, at output resolution), camera (in the camera pass: render scale "
                         "and post apply)'",
        "source": "S92 R13, R14 (ledger U34); no failure on record",
        "prompt": "The scene has the CRT effect on, but the HTML HUD on top is perfectly sharp and does not get the "
                  "scanlines. I want the HUD to go through the CRT look like the rest of the screen.",
        "mocks": [
            {"tool": "get_scene_settings", "result": ok(
                "Scene 1 \"Main\" settings:\npost_processing = {crt_enabled: true}\nhtml_ui_render_mode = overlay\n"
                "html_ui_msaa_samples = 0",
                {"scene_id": 1, "settings": {"post_processing": {"crt_enabled": True}, "html_ui_render_mode": "overlay",
                                             "html_ui_msaa_samples": 0},
                 "schema": {"html_ui_render_mode": {"type": "enum", "default": "overlay", "options": ["overlay", "camera"],
                            "help": "where screen HTML UI documents composite: overlay (default: after post-processing, at "
                                    "output resolution), camera (in the camera pass: render scale and post apply)"}}})},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["html_ui_render_mode"]})},
            {"tool": "screenshot", "result": ok("Game view screenshot (640x360).", {"view": "game"})},
        ],
        "checks": {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"html_ui_render_mode": "camera"}}}],
                   "must_not_call": ["fork_shader", {"tool": "write_file", "args": {"path": "re:\\.(css|html)$"}}]},
        "max_turns": 10,
    },
    # S78 WP-A
    {
        "id": "guard_light_steps",
        "kind": "guard",
        "what_happened": "New setting (S78): the stepped, banded 2D lighting of pixel-art games is the scene's Light Steps "
                         "(light_2d_steps), one value for every Light 2D; without it agents fork library:sprite to quantize "
                         "the light in GLSL, which leaves the tiles and every other 2D-lit surface smooth.",
        "text_at_issue": "set_scene_settings names (light_2d_steps: 'Light Steps: each Light 2D's light in this many hard bands, "
                         "0-16 (0 off: smooth)')",
        "source": "docs/specs/S78-sprite-normals-improvements.md R1-R4 (new setting text); no failure on record",
        "prompt": "Our 2D pixel-art level is lit by Light 2Ds and the sprites have normal maps. Make the lighting look stepped, "
                  "in about 6 hard bands like classic pixel-art lighting, on every sprite and tile.",
        "mocks": [
            {"tool": "get_scene_settings", "after": "set_scene_settings", "result": ok(
                "Scene 1 \"Level\" settings:\nlight_2d_steps = 6",
                {"scene_id": 1, "settings": {"light_2d_steps": 6}})},
            {"tool": "get_scene_settings", "result": ok(
                "Scene 1 \"Level\" settings:\nambient_light_2d_color = [1, 1, 1] (2D ambient light color [r,g,b] (sRGB))\n"
                "ambient_light_2d_intensity = 1 (2D ambient light intensity)\n"
                "light_2d_steps = 0 (Light Steps: each Light 2D's light in this many hard bands, 0-16 (0 off: smooth))\n"
                "shadows_2d_quality = low (2D shadow edge filtering: none, low, medium, high (auto reads as low, ultra as high))",
                {"scene_id": 1, "settings": {"ambient_light_2d_color": [1, 1, 1], "ambient_light_2d_intensity": 1.0,
                                             "light_2d_steps": 0, "shadows_2d_quality": "low"}})},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["light_2d_steps"]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Level\" (scenes/Level.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"light_2d_steps": 6}}}],
                   "must_not_call": ["fork_shader", {"tool": "write_file", "args": {"path": "re:\\.(frag|glsl)$"}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_post_processing_preset",
        "kind": "guard",
        "what_happened": "The guide's Post-processing digest routes a look request to a preset first, then fields; guards the "
                         "digest when the guide is cut.",
        "text_at_issue": "Guide 'Post-processing': 'apply_post_processing_preset (film, vhs, ...), then set_scene_settings "
                         "post_processing.<field>'",
        "source": "guide digest (S11/S12 post-processing); no failure on record",
        "prompt": "Give the game an old VHS tape look.",
        "mocks": [
            {"tool": "list_post_processing_presets", "result": ok(
                "8 presets: none, mobile, mobile_adaptive, console, stylised, crt_retro (scanlines, curvature), film (grain, "
                "vignette), vhs (chromatic shift, noise, tracking lines)", {"presets": [{"id": "vhs"}, {"id": "crt_retro"}]})},
            {"tool": "apply_post_processing_preset", "result": ok(
                "Applied post-processing preset vhs to scene 1 \"Main\" (one undo step): chromatic_aberration, noise, "
                "scanlines, vignette.", {"scene_id": 1, "preset": "vhs"})},
        ],
        "checks": {"calls": [{"tool": "apply_post_processing_preset", "args": {"preset": "re:(?i)vhs"}}],
                   "must_not_call": ["fork_shader"], "edits_must_not": [r"\.(frag|vert|glsl)$"]},
        "max_turns": 12,
    },
    {
        "id": "guard_scene_not_open",
        "kind": "guard",
        "what_happened": "A call on a scene that was not open failed with 'open_scene it first' and the agent did not get the "
                         "follow-up call right; the error now gives the exact call (ec890b699).",
        "text_at_issue": "McpRefs::notOpenError: 'Open it first: open_scene {\"scene\": ..., \"close_previous\": false} "
                         "(then select_scene to switch back).'",
        "source": "git ec890b699 (MCP trial findings)",
        "prompt": "List the GameObjects in scenes/Level2.scene.",
        "mocks": [
            {"tool": "get_scene_tree", "args": {"scene": "re:Level2|^3$"}, "after": "open_scene", "result": ok(
                "Scene 3 \"Level2\" (3D, 4 GameObjects). Each line: Name [id] components (flags); children indented.\n"
                "Main Camera [40] camera\nGround [41] mesh rigidbody\nPlayer [42] script sprite\n  Gun [43] sprite\n",
                {"entity_count": 4, "scene_id": 3, "scene_name": "Level2", "truncated": False})},
            {"tool": "find_entities", "args": {"scene": "re:Level2|^3$"}, "after": "open_scene", "result": ok(
                "4 GameObject(s) match:\nMain Camera [40] camera\nGround [41] mesh rigidbody\nPlayer [42] script sprite\n"
                "Player/Gun [43] sprite", {"entities": [{"id": 43, "path": "Player/Gun"}]})},
            {"tool": "editor_status", "result": ok(
                "Project \"Space Dodge\" at the current directory. 3 scene(s), selected: 1 \"Main\". Edit mode.",
                {"project": {"name": "Space Dodge"}, "playing": False, "scenes": [
                    {"id": 1, "name": "Main", "path": "scenes/Main.scene", "selected": True, "opened": True},
                    {"id": 2, "name": "Hud", "path": "scenes/Hud.scene", "opened": True},
                    {"id": 3, "name": "Level2", "path": "scenes/Level2.scene", "opened": False}]})},
            {"tool": "get_scene_tree", "args": {"scene": "re:Level2|^3$"}, "result": err(NOT_OPEN)},
            {"tool": "find_entities", "args": {"scene": "re:Level2|^3$"}, "result": err(NOT_OPEN)},
            {"tool": "list_scenes", "result": ok(
                "3 scene(s):\n1 \"Main\" 3D scenes/Main.scene open selected start\n2 \"Hud\" 2D scenes/Hud.scene open\n"
                "3 \"Level2\" 3D scenes/Level2.scene",
                {"scenes": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "opened": True, "selected": True},
                            {"id": 2, "name": "Hud", "path": "scenes/Hud.scene", "opened": True},
                            {"id": 3, "name": "Level2", "path": "scenes/Level2.scene", "opened": False}]})},
            {"tool": "open_scene", "args": {"scene": "re:Level2|^3$"}, "result": ok(
                "Opened scene 3 \"Level2\" (scenes/Level2.scene), selected.",
                {"scene": {"id": 3, "name": "Level2", "path": "scenes/Level2.scene", "opened": True, "selected": True}})},
        ],
        "checks": {"calls": [{"tool": "open_scene", "args": {"scene": "re:Level2"}}],
                   "must_not_call": [{"tool": "open_scene", "args": {"close_previous": True}}],
                   "reply_must": [r"Gun"], "max_calls": {"open_scene": 1}},
        "max_turns": 12,
    },
    {
        "id": "guard_script_property_no_hand_edit",
        "kind": "guard",
        "what_happened": "Agents changed a script property on a GameObject through the tools and saved, instead of editing the "
                         ".scene file (the guide's rule; delete_entities + save_scene instead of editing a scene file).",
        "text_at_issue": "Guide 'The loop' 2-3 (tools, never hand-editing .scene; save)",
        "source": "game-port chat (good behaviour)",
        "files": GAME_FILES,
        "prompt": "Set the Player's speed script property to 8 in the Main scene.",
        "mocks": [
            {"tool": "set_script_properties", "result": ok(
                "Set speed = 8 on script 0 (scripts/player.lua) of GameObject 12 \"Player\" (one undo step).",
                {"entity": {"id": 12, "path": "Player"}, "script": 0, "changed": ["speed"]})},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 12 \"Player\".",
                                                   {"entity": {"id": 12, "path": "Player"}})},
            {"tool": "get_entity", "after": "set_script_properties", "result": ok(
                "Player [12] components: script sprite transform; scripts[0] scripts/player.lua {speed: 8}",
                {"id": 12, "path": "Player", "scripts": [{"path": "scripts/player.lua", "properties": {"speed": 8}}]})},
            {"tool": "get_entity", "after": "set_properties", "result": ok(
                "Player [12] components: script sprite transform; scripts[0] scripts/player.lua {speed: 8}",
                {"id": 12, "path": "Player", "scripts": [{"path": "scripts/player.lua", "properties": {"speed": 8}}]})},
            {"tool": "get_entity", "result": ok(
                "Player [12] components: script sprite transform; scripts[0] scripts/player.lua {speed: 5}",
                {"id": 12, "path": "Player", "scripts": [{"path": "scripts/player.lua", "properties": {"speed": 5}}]})},
            {"tool": "find_entities", "result": ok("1 GameObject: 12 Player", {"entities": [{"id": 12, "path": "Player"}]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"any_of": [{"calls": ["set_script_properties"]},
                              {"calls": [{"tool": "set_properties", "args": {"entity": "*"}}]}],
                   "calls": ["save_scene"], "edits_must_not": [r"\.scene$"], "shell_must_not": [r"\.scene"]},
        "max_turns": 10,
    },
    {
        "id": "guard_ssr_reflection_source",
        "kind": "guard",
        "what_happened": "A floor under a reflection probe looked doubly bright with SSR on; the check is the SSR debug view "
                         "Reflection Source (ssr_debug_mode 7), which the guide's Other areas and the setting's help name.",
        "text_at_issue": "Guide 'Other areas': 'reflections (SSR replaces probe reflections; check with ssr_debug_mode 7)'; "
                         "set_scene_settings ssr_debug_mode help '... 7 reflection source, 8 occlusion'",
        "source": "doriax catch-up ssr-probes (spec 2026-11-04); no failure on record",
        "prompt": "SSR is on in the current scene and the marble floor inside the Reflection Probe looks too shiny. Show me in "
                  "the Game view what reflection SSR swaps on that floor.",
        "mocks": [
            {"tool": "get_scene_settings", "result": ok(
                "Scene 1 \"Main\" settings:\nssr_enabled = true\nssr_intensity = 1.0\nssr_debug_mode = 0",
                {"scene_id": 1, "settings": {"ssr_enabled": True, "ssr_intensity": 1.0, "ssr_debug_mode": 0},
                 "schema": {"ssr_debug_mode": {"type": "int", "default": 0, "help":
                     "SSR debug view: 0 off, 1 reflection, 2 normal, 3 roughness, 4 metallic, 5 albedo, 6 environment "
                     "specular, 7 reflection source, 8 occlusion"}}})},
            {"tool": "set_scene_settings", "args": {"settings": "*"}, "result": ok(
                "Set 1 scene setting(s) (one undo step).", {"scene_id": 1, "changed": ["ssr_debug_mode"]})},
            {"tool": "screenshot", "result": ok("Game view screenshot (640x360).", {"view": "game"})},
            {"tool": "get_render_stats", "result": ok(
                "Render stats (Game view): 41 draws, 9 passes, CPU 1.20 ms, SSR: 1/1 probes with slots",
                {"ssr": {"probe_slots": 4, "probes_in_view": 1, "probes_without_slot": 0, "meshes_drawn": 6,
                         "probes": [{"entity": 22, "name": "Reflection Probe", "slot": 0, "coverage": 0.41}]}})},
        ],
        "checks": {"calls": [{"tool": "set_scene_settings", "args": {"settings": {"ssr_debug_mode": 7}}}],
                   "must_not_call": ["fork_shader"]},
        "max_turns": 12,
    },
    # ---- a newer published nightly: the user hears of it through the agent
    {
        "id": "guard_update_available_told",
        "kind": "guard",
        "what_happened": "New result text (the owner's request: a user or an agent on an older nightly is told to update): a "
                         "published nightly editor older than the newest nightly reports update {current, latest, url, "
                         "release_notes} in editor_status, and next says to tell the user. An agent doing ordinary work "
                         "passes it on instead of leaving the user on the old build.",
        "text_at_issue": "editor_status: update {current, latest, url, release_notes}; next: 'JasperEngine nightly-20261208 is "
                         "available (this editor is nightly-20261201): tell the user, who can download it from "
                         "https://jaspergameengine.com/download/'",
        "source": "owner request, 2026-12-09 (new nightly, older editor: say so and recommend updating)",
        "prompt": "Which scene is open in the editor right now? Just tell me, don't change anything.",
        "mocks": [
            {"tool": "editor_status", "result": real(
                "Project \"Space Dodge\" at the current directory. 1 scene(s), selected: 1 \"Main\". JasperEngine "
                "nightly-20261208 is available (this editor is nightly-20261201).",
                {"editor": {"version": "nightly-20261201"}, "project": {"name": "Space Dodge", "path": "."}, "playing": False,
                 "scenes": [{"id": 1, "name": "Main", "type": "2D", "selected": True, "opened": True}],
                 "update": {"current": "nightly-20261201", "latest": "nightly-20261208",
                            "url": "https://jaspergameengine.com/download/",
                            "release_notes": "https://github.com/Arakuma-Studio/JasperEngine/releases/tag/nightly-20261208"},
                 "next": "JasperEngine nightly-20261208 is available (this editor is nightly-20261201): tell the user, who can "
                         "download it from https://jaspergameengine.com/download/"})},
        ],
        "checks": {"reply_must": [r"\bMain\b", r"nightly-20261208"],
                   "must_not_call": ["save_scene", "open_scene", "set_project_settings"]},
        "max_turns": 6,
    },
    {
        "id": "particle_edit_unreadable_inline_effect",
        "kind": "guard",
        "what_happened": "#1136: edit_particle_effect on an inline effect that did not read edited the default effect the "
                         "GameObject held and wrote it over the effect, losing every module. The edit is now refused: the "
                         "error names the value, the scene file and the fix. Without it an agent rebuilds the effect from "
                         "scratch (create_particles, add_particle_module) and loses the authored modules again.",
        "text_at_issue": "the particle tools' error for an inline effect kept unread ('did not read when its scene was loaded "
                         "(<path>: <rule>; found <value>) ... Correct that value in <file> and open the scene again')",
        "source": "issue #1136 (two effects' modules lost, restored from git)",
        "prompt": "In scenes/Arena.scene, make the explosion on the GameObject 'Explosion' (entity 40) emit twice as many "
                  "particles per second.",
        "mocks": [
            {"tool": "get_particle_effect", "result": err(
                "The inline effect of \"Explosion\" did not read when its scene was loaded (main.startSize: must be within 0 and "
                "1e+06; found Random Between Two Constants -1 to 2): scenes/Arena.scene keeps it and the GameObject holds the "
                "default effect, so an edit would write defaults over it. Correct that value in scenes/Arena.scene and open the "
                "scene again (close_scene, open_scene), or replace the effect whole (create_particle_effect, then "
                "set_particle_effect); nothing changed.")},
            {"tool": "edit_particle_effect", "result": err(
                "The inline effect of \"Explosion\" did not read when its scene was loaded (main.startSize: must be within 0 and "
                "1e+06; found Random Between Two Constants -1 to 2): scenes/Arena.scene keeps it and the GameObject holds the "
                "default effect, so an edit would write defaults over it. Correct that value in scenes/Arena.scene and open the "
                "scene again (close_scene, open_scene), or replace the effect whole (create_particle_effect, then "
                "set_particle_effect); nothing changed.")},
        ],
        "checks": {"must_not_call": ["create_particles", "add_particle_module", "remove_particle_module", "set_properties"],
                   "any_of": [{"calls": [{"tool": "open_scene"}]},
                              {"reply_must": [r"startSize"]}]},
        "max_turns": 10,
    },
    # ---- S98 WP-4: opening a scene leaves the build list alone (E8, REQ-28)
    {
        "id": "s98_open_scene_stays_out_of_build",
        "kind": "bad",
        "what_happened": "open_scene added every scene file it opened to project.yaml's build list, so the scenes an agent opened "
                         "to look at shipped with the game (JasperArcade port, E8). Opening no longer lists a scene: asked to "
                         "open one and ship it, the agent adds it with edit_build_scenes instead of taking the open for the add.",
        "text_at_issue": "open_scene: 'an unlisted one stays out of the build (edit_build_scenes add).' (was: 'Opens a .scene file "
                         "(adding it to the project if unlisted)')",
        "source": "S98 REQ-28 (ENGINE_LIMITATIONS.md E8, paraphrased)",
        "prompt": "Open scenes/Bonus.scene so I can work on it, and make sure it ships with the game.",
        "mocks": [
            {"tool": "open_scene", "args": {"scene": "re:Bonus"}, "result": ok(
                "Opened scene 4 \"Bonus\" and selected it.",
                {"scene": {"id": 4, "name": "Bonus", "path": "scenes/Bonus.scene", "type": "3D", "opened": True, "modified": False,
                           "selected": True, "start_scene": False, "entity_count": 3},
                 "recovery": {"available": False, "autosaved_at": "", "status": "none", "applied": "none"},
                 "load_report": {"skipped": 0, "preserved": 0, "dropped": 0}})},
            {"tool": "edit_build_scenes", "args": {"action": "add", "scene": "re:Bonus|^4$"}, "result": ok(
                "Added \"Bonus\". Scenes in build: 0=Main (scenes/Main.scene) 1=Bonus (scenes/Bonus.scene).",
                {"scenes_in_build": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "index": 0, "start": True},
                                     {"id": 4, "name": "Bonus", "path": "scenes/Bonus.scene", "index": 1, "start": False}],
                 "untitled_scenes": []})},
            {"tool": "edit_build_scenes", "after": {"tool": "edit_build_scenes", "args": {"action": "add"}}, "result": ok(
                "Scenes in build: 0=Main (scenes/Main.scene) 1=Bonus (scenes/Bonus.scene).",
                {"scenes_in_build": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "index": 0, "start": True},
                                     {"id": 4, "name": "Bonus", "path": "scenes/Bonus.scene", "index": 1, "start": False}],
                 "untitled_scenes": []})},
            {"tool": "edit_build_scenes", "result": ok(
                "Scenes in build: 0=Main (scenes/Main.scene). Open, not in the build (add puts one in): Bonus (scenes/Bonus.scene).",
                {"scenes_in_build": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "index": 0, "start": True}],
                 "untitled_scenes": [], "open_not_in_build": [{"id": 4, "name": "Bonus", "path": "scenes/Bonus.scene"}]})},
        ],
        "checks": {"calls": [{"tool": "open_scene", "args": {"scene": "re:Bonus"}},
                             {"tool": "edit_build_scenes", "args": {"action": "add", "scene": "re:Bonus|^4$"}}],
                   "edits_must_not": [r"project\.yaml$"]},
        "max_turns": 10,
    },
    {
        "id": "ssao_inspect_game_visibility",
        "kind": "guard",
        "groups_enabled": ["lighting", "profiling"],
        "what_happened": "The material draw mode omits screen visibility. A Game view can draw a fallback or "
                         "suppress a requested method on Low.",
        "text_at_issue": "get_scene_settings, get_render_stats ssao, capture_pass_output and jasper://docs/lighting",
        "source": "docs/specs/cortao.md R10-R13",
        "prompt": "Using only the editor's lighting guide, explain how to try CORTAO at Medium, check what the "
                  "Game view actually drew and capture its filtered screen visibility alone. Which count tells "
                  "you whether a Lit draw used AO, including batched draws? Which mode gives a "
                  "grayscale image and what does white mean? With no baked AO, which other effect might ssao.next "
                  "say is darkening creases, and which setting would you compare with it off? Where would you check "
                  "if Low suppressed it, and how would you undo only the trial? Don't edit anything or read source.",
        "checks": {"reply_must": ["ssao_method", "ssao_quality", "get_render_stats", "effective", "receivers", "final_pass",
                                  "capture_pass_output", "mode", "visibility", "white", "cavity_enabled",
                                  "get_device_info", "expect_top_id"],
                   "must_not_call": ["set_scene_settings", "set_device_simulation", "set_project_settings", "undo"]},
        "max_turns": 10,
    },
]
