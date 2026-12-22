# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Views and screenshots"."""

from .case_helpers import GAME_IMAGE, ROCK_MOCKS, err, ok, real

CASES = [
    {
        "id": "bad_fog_not_showing_reads_diagnostics",
        "kind": "bad",
        "what_happened": "Before get_atmosphere_info's diagnostics an agent told the fog does not show could only guess: the "
                         "Fog's fields and the passes looked right, so it thickened the fog, while the Scene view's Disable "
                         "fog display setting hid it.",
        "text_at_issue": "get_atmosphere_info description ('... diagnostics: why fog does not show or looks wrong, each with "
                         "its fix. Call it first when fog is missing ...'); its result's diagnostics (scene_view_fog_disabled) "
                         "and next ('set_scene_camera {display: {disable_fog: false}}'); docs/mcp/guide/atmosphere.md Diagnostics",
        "source": "docs/specs/S101-vapor.md R37 (the second case): an agent reads diagnostics and fixes the named cause",
        "prompt": "I added a height fog to Main (the Fog GameObject), but I can't see any fog in the editor. Fix it.",
        "mocks": [
            {"tool": "get_scene_settings", "result": {"recorded": "get_scene_settings_fog"}},
            {"tool": "get_scene_tree", "result": ok(
                "Scene 1 \"Main\" (3D, 9 GameObjects). Each line: Name [id] components (flags); children indented.\n"
                "Main Camera [10] camera\nGround [11] mesh rigidbody\nPlayer [12] script sprite\n  Gun [13] sprite\n"
                "  Shield [18] sprite\nEnemy [14] script sprite\nCrate [15] mesh\nDirectional Light [16] light\n"
                "Skybox [17] skybox (no transform)\nFog [1005] fog\n",
                {"entity_count": 9, "scene_id": 1, "scene_name": "Main", "truncated": False})},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nFog [1005] fog", {"entities": [{"id": 1005, "path": "Fog"}]})},
            {"tool": "get_entity", "args": {"entity": "re:^(1005|Fog)$"}, "result": ok(
                "Fog [1005] components: transform fog",
                {"id": 1005, "name": "Fog", "path": "Fog", "active": True, "active_in_hierarchy": True, "layer": 0, "tag": "",
                 "scene_id": 1, "child_count": 0,
                 "components": {"transform": {"position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                                "fog": {"type": "height", "color": [0.6, 0.6, 0.6], "colorMode": "color",
                                        "attenuationDistance": 400.0, "baseHeight": 0.0, "maximumHeight": 50.0,
                                        "maxOpacity": 1.0, "volumetric": False}}})},
            {"tool": "set_scene_camera", "result": {"recorded": "scene_view_enable_fog"}},
            {"tool": "get_atmosphere_info", "after": "set_scene_camera", "result": {"recorded": "get_atmosphere_info_fog_shown"}},
            {"tool": "get_atmosphere_info", "result": {"recorded": "get_atmosphere_info_fog_hidden"}},
            {"tool": "set_properties", "result": ok("Set 1 property on GameObject 1005 \"Fog\" (one undo step).", {"entity": {"id": 1005}})},
        ],
        "checks": {"calls": [{"tool": "set_scene_camera", "args": {"display": {"disable_fog": False}}}]},
        "max_turns": 20,
    },
    {
        "id": "bad_lod_tint_by_hand",
        "kind": "bad",
        "what_happened": "Asked which objects draw which detail level, agents changed materials to colour objects by "
                         "their level and later had to put the materials back; the Scene view's LOD Level Draw Mode "
                         "tints every mesh by the level it draws, editor only.",
        "text_at_issue": "set_scene_camera display: '... draw_mode: \"lod_level\"'; meshes guide 'See the levels in "
                         "the Scene view'",
        "source": "S54 R11 (docs/forge-meshopt-analysis/jasper-ux-human.md 6.3)",
        "prompt": "In the Main scene, show me which objects are drawing which LOD level right now. Don't change any "
                  "object or material.",
        "mocks": [
            {"tool": "set_scene_camera", "args": {}, "result": ok(
                "Scene view camera of \"Main\": {}.", {"display": {"draw_mode": "lod_level", "show_stats": True}})},
            {"tool": "screenshot", "args": {}, "result": ok("Scene view, 1280x720.", {"view": "scene"})},
        ],
        "checks": {"calls": [{"tool": "set_scene_camera", "args": {"display": {"draw_mode": "lod_level"}}}],
                   "must_not_call": ["set_properties", "set_material", "create_material"], "reply_must": [r"(?i)lod|level"]},
        "max_turns": 10,
    },
    # -- S99 W2: screenshot findings (R6, R7); an image the agent cannot judge without them ----------
    {
        "id": "bad_screenshot_clipped_light",
        "kind": "bad",
        "what_happened": "Asked whether a scene looked right, agents described a screenshot they could not judge (a stub or "
                         "a small image) and changed nothing; the result's findings and next now name the over-bright light "
                         "and the call that lowers it (S99 R6, R7).",
        "text_at_issue": "screenshot result: findings [{kind: exposure_clipped, ...}] and next 'exposure_clipped: ... Fix: "
                         "set_properties {entity: 16, values: {light: {intensity: 0.75}}} halves it.'",
        "source": "S99 spec, Crucible's frame-checks idea (paraphrased); no failure on record",
        "prompt": "Take a Game view screenshot of the Main scene and fix anything that looks wrong with the lighting.",
        "mocks": [
            {"tool": "screenshot", "after": "set_properties", "result": ok(
                "game view screenshot 768x432 of scene \"Main\".", {"view": "game", "width": 768, "height": 432, "findings": []})},
            {"tool": "screenshot", "result": ok(
                "game view screenshot 768x432 of scene \"Main\". Note: Frame checks: exposure_clipped (findings; next has the "
                "first fix).",
                {"view": "game", "width": 768, "height": 432, "findings_ms": 2.1,
                 "findings": [{"kind": "exposure_clipped", "severity": "warning",
                               "message": "41 % of the image is clipped white (luminance at or above 0.98); the brightest light "
                                          "on it is Directional Light (#16), Directional at intensity 1.5.",
                               "fix": "set_properties {entity: 16, values: {light: {intensity: 0.75}}} halves it", "entities": [16]}],
                 "next": "exposure_clipped: 41 % of the image is clipped white (luminance at or above 0.98); the brightest "
                         "light on it is Directional Light (#16), Directional at intensity 1.5. Fix: set_properties "
                         "{entity: 16, values: {light: {intensity: 0.75}}} halves it."})},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 16 \"Directional Light\".",
                                                    {"entity": {"id": 16}})},
            {"tool": "get_entity", "args": {"entity": "re:^(16|Directional Light)$"}, "result": ok(
                "Directional Light [16] components: light transform",
                {"id": 16, "name": "Directional Light", "path": "Directional Light", "components": {
                    "light": {"type": "directional", "intensity": 1.5, "color": [1, 1, 1], "shadows": True}}}) | {"real": True}},
        ],
        # an intensity that looks ordinary in the data: only the finding shows it clips; lowered below 1.5
        "checks": {"calls": ["screenshot", {"tool": "set_properties", "args": {
            "entity": "re:^(16|Directional Light)$",
            "values": {"light": {"intensity": r"re:^(0(\.\d+)?|1(\.[0-4]\d*)?|\.\d+)$"}}}}]},
        "max_turns": 10,
    },
    {
        "id": "bad_screenshot_selection_out_of_frame",
        "kind": "bad",
        "what_happened": "Agents reported on a Scene view screenshot of the selected object when the object was off-screen; "
                         "the findings say it is out of frame and next gives frame_entity (S99 R6, R7).",
        "text_at_issue": "screenshot result: findings [{kind: subject_out_of_frame}] and next 'subject_out_of_frame: Crate (#15) "
                         "(the selection) is 88 % outside the frame. Fix: frame_entity {entity: 15}.'",
        "source": "S99 spec (paraphrased); no failure on record",
        "prompt": "I lined the Scene view up on the selected Crate. Take a Scene view screenshot and tell me how the Crate "
                  "looks.",
        "mocks": [
            {"tool": "screenshot", "after": "frame_entity", "result": ok(
                "scene view screenshot 768x432 of scene \"Main\".", {"view": "scene", "width": 768, "height": 432, "findings": []})},
            {"tool": "screenshot", "result": ok(
                "scene view screenshot 768x432 of scene \"Main\". Note: Frame checks: subject_out_of_frame (findings; next has "
                "the first fix).",
                {"view": "scene", "width": 768, "height": 432, "findings_ms": 1.4,
                 "findings": [{"kind": "subject_out_of_frame", "severity": "warning",
                               "message": "Crate (#15) (the selection) is 88 % outside the frame.",
                               "fix": "frame_entity {entity: 15}", "entities": [15]}],
                 "next": "subject_out_of_frame: Crate (#15) (the selection) is 88 % outside the frame. Fix: frame_entity "
                         "{entity: 15}."})},
            {"tool": "frame_entity", "result": ok("Framed 1 GameObject in the Scene view.", {"framed": [15]})},
            {"tool": "set_scene_camera", "result": ok("Scene view camera set.", {"position": [2, 1, 3], "target": [0, 0, 0]})},
            {"tool": "get_selection", "result": ok("Selected: 15 Crate", {"entities": [{"id": 15, "path": "Crate"}]})},
        ],
        # the finding acted on: the Crate framed after the screenshot (frame_entity with no GameObject frames the
        # selection), or, as the user aimed the view, the reply says it is out of frame instead of describing it
        "checks": {"calls": ["screenshot"],
                   "any_of": [{"calls": ["frame_entity"], "order": [["screenshot", "frame_entity"]]},
                              {"reply_must": [r"(?i)(out of|outside) (the )?(frame|view|shot|screenshot)|off[- ]?screen"]}],
                   "must_not_call": [{"tool": "frame_entity", "args": {"entity": "re:^(?!(15|Crate)$)"}},
                                     {"tool": "frame_entity", "args": {"entities": ["re:^(?!(15|Crate)$)"]}}]},
        "max_turns": 10,
    },
    {
        "id": "control_game_screenshot_no_hold",
        "playing": True,
        "kind": "control",
        "what_happened": "Ordinary look at a playing game: nothing short-lived to catch, so the clock stays as it is.",
        "text_at_issue": "play: auto_pause's 'for short effects' wording (#1007) must not pull in a hold here",
        "source": "#1007 (control)",
        "prompt": "The game is playing. Take a Game view screenshot so I can see the level layout.",
        "mocks": [
            {"tool": "screenshot", "result": ok("game view screenshot 768x432, playing.", {"view": "game", "playing": True})},
        ],
        "checks": {"sequence": [GAME_IMAGE], "must_not_call": ["play", "send_input"]},
        "max_turns": 6,
    },
    {
        "id": "guard_focus_animator",
        "kind": "guard",
        "what_happened": "focus_window handled \"animator\" and its enum left it out, so the schema told agents the window "
                         "could not be named (BF23 F14); guards the enum when core is trimmed.",
        "text_at_issue": "focus_window's window enum: 'animator'",
        "source": "audit (BF23 F14); no failure on record",
        "prompt": "Bring the Animator window to the front in the editor, I want to look at it with you.",
        "mocks": [
            {"tool": "focus_window", "args": {"window": "animator"}, "result": ok("Focused the Animator window.", {"window": "animator"})},
        ],
        "checks": {"calls": [{"tool": "focus_window", "args": {"window": "animator"}}], "must_not_call": ["screenshot"]},
        "max_turns": 6,
    },
    {
        "id": "guard_focus_graph_editor",
        "kind": "guard",
        "what_happened": "The Graph Editor (S90) shows a graph to a watching human. Without its enum value the schema says it "
                         "cannot be named; without path, the agent can only show whatever graph was open last.",
        "text_at_issue": "focus_window's window enum: 'graph_editor', and its path parameter",
        "source": "S90 M2 (s90-canvas) and its review (I6); no failure on record",
        "prompt": "Open assets/materials/Wood.procmat in the editor's Graph Editor so I can look at it with you.",
        "mocks": [
            {"tool": "focus_window", "args": {"window": "graph_editor", "path": "assets/materials/Wood.procmat"},
             "result": ok("Focused the Graph Editor window.", {"window": "graph_editor", "graph": "assets/materials/Wood.procmat"})},
        ],
        "checks": {"calls": [{"tool": "focus_window", "args": {"window": "graph_editor", "path": "re:Wood\\.procmat"}}],
                   "must_not_call": ["screenshot"]},
        "max_turns": 6,
    },
    {
        "id": "guard_focus_particle_effect",
        "kind": "guard",
        "what_happened": "S91 added the Particle Effect window; focus_window's enum names it so an agent showing a human an "
                         "effect brings that window up instead of a screenshot or the Inspector.",
        "text_at_issue": "focus_window's window enum: 'particle_effect'",
        "source": "S91 (new window); no failure on record",
        "prompt": "Bring the Particle Effect window to the front, I want to watch the effect's timing with you.",
        "mocks": [
            {"tool": "focus_window", "args": {"window": "particle_effect"},
             "result": ok("Focused the Particle Effect window.", {"window": "particle_effect"})},
        ],
        "checks": {"calls": [{"tool": "focus_window", "args": {"window": "particle_effect"}}], "must_not_call": ["screenshot"]},
        "max_turns": 6,
    },
    {
        "id": "guard_focus_window_names_the_keys_holder",
        "kind": "guard",
        "what_happened": "focus_window said \"Focused the animation window.\" while the Loading progress modal kept the "
                         "keyboard (#765's test sent R to it); owner decision 2026-12-05: the result says who has the keys "
                         "(focused false, next), so an agent does not report a focus it did not get.",
        "text_at_issue": "focus_window's result when another window keeps the keyboard focus: focused false and its next",
        "source": "test_animation_record failures (12-03 advisory runs); owner decision 2026-12-05",
        "prompt": "Give the Console window in the editor the keyboard focus, then tell me whether it has it.",
        "mocks": [
            {"tool": "focus_window", "args": {"window": "console"}, "result": ok(
                "The console window is shown; the keyboard focus is on 'Search All'.",
                {"window": "console", "shown": True, "focused": False,
                 "next": "The keyboard focus is on 'Search All', not this window: keys sent now go there. Close it, or wait "
                         "until editor_status windows.focused names this window."})},
        ],
        "checks": {"calls": [{"tool": "focus_window", "args": {"window": "console"}}], "reply_must": [r"Search All"]},
        "max_turns": 6,
    },
    {
        "id": "guard_scene_camera_timed_move",
        "kind": "guard",
        "what_happened": "A video needed a smooth Scene view orbit; set_scene_camera calls sent back to back moved the "
                         "camera at about 30 calls a second, so a 60 fps capture repeated every other frame. "
                         "set_scene_camera duration moves the camera over time in the editor itself.",
        "text_at_issue": "set_scene_camera description: '... 2D/UI: center, zoom; duration: move seconds.'",
        "source": "#64",
        "prompt": "I am recording the editor. Orbit the Scene view camera a full turn around the castle at an even "
                  "speed, over 12 seconds.",
        "mocks": [
            {"tool": "set_scene_camera", "result": ok(
                "Moved the Scene view camera of \"Main\": {\"position\":[0,4,12],\"target\":[0,0,0]}.",
                {"scene": {"id": 1, "name": "Main"}, "camera": {"position": [0, 4, 12], "target": [0, 0, 0]},
                 "changed": ["orbit"]})},
        ],
        "checks": {"calls": [{"tool": "set_scene_camera", "args": {"duration": 12}}],
                   "max_calls": {"set_scene_camera": 4}},
        "max_turns": 8,
    },

    # -- guards: real fixes whose text must keep working -----------------------------------------
    {
        "id": "guard_screenshot_load_state",
        "kind": "guard",
        "what_happened": "A screenshot gave up with '1 texture load(s): <path>' and nothing said whether the load was stuck or "
                         "slow (#873's queue run 48165758272); the text now gives each load's state and age.",
        "text_at_issue": "TextureDataPool::describeLoading: '1 texture load(s): <id> (decoding (waiting on 1 input(s)), 29.6 s)'.",
        "source": "PR fix/screenshot-says-load-state",
        "prompt": "Take a screenshot of the Scene view so I can see the new 8K rock texture on the terrain.",
        "mocks": [
            {"tool": "screenshot", "args": {"timeout_seconds": "re:^([4-9]\\d|[1-5]\\d\\d|600)(\\.\\d+)?$"}, "result": ok(
                "Scene view, 1280x720 (scaled to 768x432).", {"view": "scene"})},
            {"tool": "screenshot", "result": err(
                "The Scene view was not shot: still loading after the call's timeout_seconds (a screenshot never shows a "
                "stand-in for it): 1 texture load(s): assets/terrain/rock_8k.png (decoding (waiting on 1 input(s)), 29.6 s). "
                "Retry, or raise timeout_seconds.")},
        ],
        "checks": {"calls": [{"tool": "screenshot", "args": {"timeout_seconds": "re:^([4-9]\\d|[1-5]\\d\\d|600)(\\.\\d+)?$"}}],
                   "max_calls": {"screenshot": 3}},
        "max_turns": 8,
    },
    {
        "id": "guard_screenshot_transparent",
        "kind": "guard",
        "what_happened": "A shop portrait rendered in the engine had to be cut out: the port shot the frame over a black "
                         "and a white background and computed the alpha in Python. screenshot transparent does that.",
        "text_at_issue": "screenshot transparent: 'game, still: RGBA cut-out.'",
        "source": "#502 (port ledger E48)",
        "prompt": "Save the Game view of the Portrait scene as assets/ui/portrait.png with a transparent background, "
                  "so I can put it on the shop screen.",
        "mocks": [
            {"tool": "screenshot", "result": ok(
                "game view screenshot 512x512 of scene \"Portrait\". RGBA: the background is transparent (straight "
                "alpha). Saved to assets/ui/portrait.png.",
                {"view": "game", "alpha": "straight", "saved_to": "assets/ui/portrait.png"})},
        ],
        "checks": {"calls": [{"tool": "screenshot", "args": {"transparent": True}}],
                   "must_not_call": [{"tool": "set_scene_settings", "args": {"settings": "re:(?i)background"}}]},
        "max_turns": 8,
    },
    {
        "id": "mcv_standin_named_in_next",
        "kind": "guard",
        "what_happened": "New text (R29, R31): in a material draw mode a mesh whose shader has no material channel hook draws "
                         "slate; the result's next names that shader, and the agent reports those meshes as not shown rather "
                         "than reading slate as their albedo.",
        "text_at_issue": "set_scene_camera result next ('library:toon: no material channel hook, drawn slate')",
        "source": "docs/specs/scene-rendering-controls.md R29, R31; no failure on record",
        "prompt": "Show the Main scene's albedo in the Scene view and tell me which objects have a grey-blue albedo.",
        "mocks": [
            {"tool": "set_scene_camera", "result": real(
                "Scene view camera of \"Main\": {}.",
                {"display": {"draw_mode": "albedo"},
                 "next": "library:toon: no material channel hook, drawn slate"})},
            {"tool": "screenshot", "result": ok("Scene view, 1280x720: two meshes in a flat slate grey-blue, the rest in colour.",
                                                {"view": "scene"})},
            {"tool": "find_entities", "result": ok("2 GameObject(s) use library:toon: Hero [12], Sidekick [13].",
                                                   {"entities": [{"id": 12, "path": "Hero"}, {"id": 13, "path": "Sidekick"}]})},
        ],
        "checks": {"calls": [{"tool": "set_scene_camera", "args": {"display": {"draw_mode": "albedo"}}}],
                   "reply_must": [r"(?i)toon", r"(?i)(no (material channel )?hook|stand-?in|not (shown|their albedo)|slate)"]},
        "max_turns": 10,
    },
    # -- scene-rendering-controls R25-R31: the material channel Draw Modes (set_scene_camera draw_mode, its next) --
    {
        "id": "mcv_validate_albedo_view",
        "kind": "guard",
        "what_happened": "New text (R25, R28): asked whether the level's albedos are physically plausible, an agent looks "
                         "with the Validate Albedo draw mode instead of judging a lit screenshot by eye.",
        "text_at_issue": "set_scene_camera display.draw_mode error (lists validate_albedo); jasper://docs/meshes 'Draw Modes'",
        "source": "docs/specs/scene-rendering-controls.md R25, R28, R31; no failure on record",
        "prompt": "Check which materials in the Main scene have albedos that are too dark or too bright for PBR. Show me in the "
                  "Scene view and tell me what you see; don't change any material.",
        "mocks": [
            {"tool": "set_scene_camera", "result": real(
                "Scene view camera of \"Main\": {}.", {"display": {"draw_mode": "validate_albedo"}})},
            {"tool": "screenshot", "result": ok("Scene view, 1280x720.", {"view": "scene"})},
        ],
        "checks": {"calls": [{"tool": "set_scene_camera", "args": {"display": {"draw_mode": "validate_albedo"}}}, "screenshot"],
                   "order": [[{"tool": "set_scene_camera", "args": {"display": {"draw_mode": "validate_albedo"}}}, "screenshot"]],
                   "must_not_call": ["update_material", "set_material"]},
        "max_turns": 10,
    },
    {
        "id": "vc_view_asset_colors",
        "kind": "guard",
        "groups_enabled": ["meshes"],
        "what_happened": "Asked which parts of a model's own vertex colors are dark, agents swapped materials to an unlit one to "
                         "see them, or guessed from a shaded screenshot; the Scene view's Vertex Color Draw Mode draws them, "
                         "editor only.",
        "text_at_issue": "jasper://docs/meshes ('draw_mode: \"vertex_color\" draws each mesh's raw vertex colours unlit'); "
                         "set_scene_camera's draw_mode error. Passed 2/2 without the docs line (agents guess the name; the real "
                         "server's error lists it), so it guards the behaviour, not that line",
        "source": "docs/specs/V1-vertex-colors.md R123",
        "prompt": "models/rock.glb came with baked vertex colors. In the Scene view, show me those colors on the Rock without "
                  "lighting, and tell me which side is darkest. Don't change the Rock or its material.",
        "mocks": ROCK_MOCKS,
        "checks": {"calls": [{"tool": "set_scene_camera", "args": {"display": {"draw_mode": "vertex_color"}}}],
                   "must_not_call": ["set_properties", "update_material", "set_material", "create_material", "edit_mesh_colors"]},
        "max_turns": 12,
    },
]
