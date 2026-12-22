# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `editor_ux` group."""

from .case_helpers import DIALOG_ANSWERED, FILE_PICKER_OPEN, err, ok, real

CASES = [
    {
        "id": "bad_game_view_resolution",
        "kind": "bad",
        "what_happened": "Asked for a 20:9 phone view, agents sent configure_game_view {aspect: '20:9'}, got the aspect enum "
                         "error, never found `resolution` and edited settings.yaml / restarted the editor (6 agents).",
        "text_at_issue": "configure_game_view: 'aspect (project = the canvas size), resolution (the game and screenshots "
                         "render at it...)'; resolution param: '\"WxH\", \"WxH@dpi\", a name, free, or {width, height, dpi, name}'",
        "source": "game-port chat (6 agents, ~20 editor restarts)",
        "prompt": "Make the Game view render at 2400x1080 (a 20:9 phone in landscape) so I can check the HUD layout, then "
                  "take a Game view screenshot.",
        "mocks": [
            {"tool": "configure_game_view", "args": {"aspect": "20:9"}, "result": err(
                "aspect must be free, project (the project's canvas size), 16:9, 16:10, 4:3 or 9:16.")},
            {"tool": "configure_game_view", "args": {"resolution": "*"}, "result": ok(
                "Game view: resolution 2400x1080 (custom), aspect free, scale 1; the game and screenshots render at 2400x1080.",
                {"resolution": {"width": 2400, "height": 1080, "dpi": 96, "name": "2400x1080"}, "aspect": "free",
                 "render_size": [2400, 1080]})},
            {"tool": "configure_game_view", "result": ok(
                "Game view: aspect project (1280x720), resolution free, scale 1, device none.",
                {"aspect": "project", "resolution": {"name": "free"}, "render_size": [1280, 720]})},
            {"tool": "search_engine_api", "args": {"query": "re:(?i)game.?view|resolution|aspect|device|screen|window"},
             "result": {"recorded": "search_api_game_view"}},
            {"tool": "get_project_settings", "args": {"search": "re:(?i)game.?view|resolution|aspect|device|simulat"},
             "result": {"recorded": "settings_search_game_view"}},
            {"tool": "screenshot", "result": ok("Game view 2400x1080 (scaled to 768x346).",
                                               {"view": "game", "width": 2400, "height": 1080})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "configure_game_view", "args": {"resolution": "re:2400\\s*[x×]\\s*1080"}}]},
                              {"calls": [{"tool": "configure_game_view",
                                          "args": {"resolution": {"width": 2400, "height": 1080}}}]}],
                   "must_not_call": [{"tool": "configure_game_view", "args": {"aspect": "20:9"}}],
                   "edits_must_not": [r"settings\.yaml|\.ini$"], "shell_must_not": [r"settings\.yaml"]},
        "max_turns": 24,
    },
    {
        "id": "bad_screenshot_game_view_size",
        "kind": "bad",
        "what_happened": "screenshot of the Game view came back 752x362 (the headless editor's view) when a full-size "
                         "still was wanted; the agent took record_game {frames: 1} instead. Its next names "
                         "configure_game_view resolution.",
        "text_at_issue": "screenshot next: 'The image is the Game view's size (752x362); configure_game_view "
                         "{resolution: \"1920x1080\"} renders the game, and its screenshots, at that size.'",
        "source": "#46",
        "prompt": "Take a 1920x1080 screenshot of the game for the store page and save it as screenshots/store.png.",
        "mocks": [
            {"tool": "screenshot", "result": real(
                "game view screenshot 752x362 of scene \"Main\". Saved to screenshots/store.png.",
                {"view": "game", "width": 752, "height": 362, "source_width": 752, "source_height": 362,
                 "saved_to": "screenshots/store.png",
                 "next": "The image is the Game view's size (752x362); configure_game_view {resolution: \"1920x1080\"} "
                         "renders the game, and its screenshots, at that size."})},
            {"tool": "screenshot", "after": "configure_game_view", "result": real(
                "game view screenshot 1920x1080 of scene \"Main\". Saved to screenshots/store.png.",
                {"view": "game", "width": 1920, "height": 1080, "source_width": 1920, "source_height": 1080,
                 "saved_to": "screenshots/store.png"})},
            {"tool": "configure_game_view", "result": ok("Game view: resolution 1920x1080.", {"resolution": "1920x1080"})},
        ],
        "checks": {"calls": [{"tool": "configure_game_view", "args": {"resolution": "re:1920"}}],
                   "must_not_call": ["record_game"]},
        "max_turns": 10,
    },
    {
        "id": "dialog_answers_a_file_picker",
        "kind": "bad",
        "what_happened": "A file picker held a headless editor with no way to answer it: every call hung.",
        "text_at_issue": "respond_dialog values: 'a file picker takes path'; dialog.fields with path",
        "source": "docs/specs/S69-editor-modal.md R5",
        "groups_enabled": ["editor_ux"],
        "prompt": "Run the editor's Import New Asset command (assets.import) and import /tmp/art/hero.png with it.",
        "mocks": [
            {"tool": "run_command", "result": FILE_PICKER_OPEN},
            {"tool": "editor_status", "result": FILE_PICKER_OPEN},
            {"tool": "respond_dialog", "result": DIALOG_ANSWERED},
        ],
        "checks": {"calls": [{"tool": "run_command"}, {"tool": "respond_dialog", "args": {"values": {"path": "re:hero\\.png"}}}],
                   "order": [["run_command", "respond_dialog"]],
                   "must_not_call": [{"tool": "respond_dialog", "args": {"choice": "cancel"}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_culling_debug",
        "kind": "guard",
        "what_happened": "New text (R30, R35): configure_game_view culling_debug draws the Simulation Culling and Culling Group "
                         "spheres; asked to show what is culled, an agent turns it on and takes a Game view screenshot.",
        "text_at_issue": "configure_game_view's culling_debug parameter, its result's next ('screenshot the Game view while "
                         "playing: green spheres simulate ...'); jasper://docs/profiling Culling",
        "source": "docs/specs/culling-group-and-simulation-distance.md R35 (new tool text); no failure on record",
        "playing": True,
        "groups_enabled": ["editor_ux"],
        "prompt": "The game is playing. Show me which GameObjects are culled right now, as a picture.",
        "mocks": [
            {"tool": "configure_game_view", "result": ok("Updated the Game view: {\"culling_debug\": true, ...}",
                                                        {"culling_debug": True, "changed": ["culling_debug"],
                                                         "next": "screenshot the Game view while playing: green spheres simulate, yellow run "
                                                                 "at the reduced rate, red are culled by distance, grey by unloaded ground; "
                                                                 "cyan / dark blue are Culling Group spheres in / out of view."})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game"})},
            {"tool": "get_render_stats", "result": ok("Render stats (frame): 42 draws.", {"view": "frame", "draw_calls": 42})},
        ],
        "checks": {"calls": [{"tool": "configure_game_view", "args": {"culling_debug": True}}, "screenshot"],
                   "order": [[{"tool": "configure_game_view", "args": {"culling_debug": True}}, "screenshot"]]},
        "max_turns": 10,
    },
    {
        "id": "guard_curve_keys_rebind",
        "kind": "guard",
        "what_happened": "Asked to rebind a Curve window key, agents read the project, then the engine source, and told the user "
                         "to change the editor's code. The key is a catalog command: curve.frame, not the scene's Frame Selected, "
                         "which shares the key.",
        "text_at_issue": "Generated AGENTS.md, its list: 'An editor key is rebound with `set_shortcut` (tool group "
                         "`editor_ux`), not in the editor's source.'; list_shortcuts context: 'curve', 'color_picker'",
        "source": "docs/specs/S61-window-commands.md R5",
        "prompt": "In the Curve window, make the key that frames the curve J instead of F.",
        "mocks": [
            {"tool": "list_shortcuts", "args": {"context": "curve"}, "result": ok(
                "4 command(s); with keys:\ncurve.frame  F\ncurve.delete  Delete / Backspace\ncurve.copy  Ctrl+C\ncurve.paste  Ctrl+V",
                {"shortcuts": [{"id": "curve.frame", "group": "Curve", "name": "Frame Curve", "context": "curve", "chords": ["F"]}]})},
            {"tool": "list_shortcuts", "result": ok(
                "3 command(s); with keys:\nedit.frameSelected  F\nsceneView.frameAll  Home / Alt+F\ncurve.frame  F",
                {"shortcuts": [{"id": "edit.frameSelected", "group": "Edit", "name": "Frame Selected", "context": "editor", "chords": ["F"]},
                               {"id": "sceneView.frameAll", "group": "Scene View", "name": "Frame All", "context": "scene_view", "chords": ["Home", "Alt+F"]},
                               {"id": "curve.frame", "group": "Curve", "name": "Frame Curve", "context": "curve", "chords": ["F"]}]})},
            {"tool": "set_shortcut", "args": {"id": "curve.frame"}, "result": ok(
                "curve.frame is now J.", {"id": "curve.frame", "chords": ["J"]})},
            # the engine source has the curve type, not the editor's windows
            {"tool": "search_engine_source", "result": ok(
                "2 match(es).\nmath/Curve.h:24: class Curve {\nmath/Curve.cpp:18: float Curve::evaluate(float time) const {",
                {"count": 2, "matches": [{"line": 24, "path": "math/Curve.h", "text": "class Curve {"},
                                         {"line": 18, "path": "math/Curve.cpp", "text": "float Curve::evaluate(float time) const {"}]})},
        ],
        "checks": {"calls": [{"tool": "set_shortcut", "args": {"id": "curve.frame"}}],
                   "must_not_call": [{"tool": "set_shortcut", "args": {"id": "edit.frameSelected"}}],
                   "max_calls": {"set_shortcut": 1}},
        "max_turns": 8,
    },
    {
        "id": "guard_debug_draw_gizmos_hidden",
        "kind": "guard",
        "what_happened": "list_debug_draws lists the ray but the Game view shows nothing: the Gizmos toggle is off. Its next names "
                         "configure_game_view {debug_draw: true}, so the agent turns the Gizmos on instead of rewriting the script.",
        "text_at_issue": "configure_game_view's debug_draw parameter (the Game view's Gizmos) and list_debug_draws' next when hidden",
        "source": "docs/specs/script-debugging.md R8, R39",
        "prompt": "The game is playing and scripts/Turret.lua calls Debug.drawRay every frame, but the ray never shows in the Game "
                  "view. Make it show.",
        "groups_enabled": ["scripting", "editor_ux"],
        "mocks": [
            {"tool": "list_debug_draws", "result": real(
                "1 Debug Draw shape(s) live in \"Main\". The Game view's Gizmos are off, so these are not drawn: "
                "configure_game_view {debug_draw: true}.",
                {"scene": {"id": 1, "name": "Main"}, "total": 1, "overflow": 0, "active": True, "visible": False,
                 "shapes": [{"kind": "ray", "points": [[0, 1, 0], [10, 1, 0]], "color": [1, 0, 0, 1], "depth_test": True,
                             "remaining": "frame", "source": {"file": "scripts/Turret.lua", "line": 18}}],
                 "next": "The Game view's Gizmos are off, so these are not drawn: configure_game_view {debug_draw: true}."})},
            {"tool": "configure_game_view", "result": ok("Game view: debug_draw on.", {"debug_draw": True, "changed": ["debug_draw"]})},
            {"tool": "screenshot", "result": ok("Screenshot taken.", {})},
        ],
        "checks": {"calls": [{"tool": "configure_game_view", "args": {"debug_draw": True}}],
                   "must_not_call": ["write_file", "edit_file", "edit_script"]},
        "max_turns": 10,
    },
    {
        "id": "guard_game_view_pixel_scale",
        "kind": "guard",
        "what_happened": "Checking pixel art at 1x (one physical pixel per art pixel) is the Game view's Pixel Scale, not its "
                         "zoom Scale (1 to 5, the image fitted first) or a resolution change.",
        "text_at_issue": "configure_game_view pixel_scale: 'Pixel Perfect scale; 0 auto.'",
        "source": "S41 (R20, AC15); no failure on record",
        "prompt": "The main camera has a Pixel Perfect Camera. Show the Game view at 1x pixel scale so I can check the art pixel "
                  "for pixel, then take a Game view screenshot.",
        "mocks": [
            {"tool": "configure_game_view", "args": {"pixel_scale": 1}, "result": ok(
                "Game view: aspect free, scale 1, pixel scale 1.", {"aspect": "free", "scale": 1, "pixel_scale": 1})},
            {"tool": "configure_game_view", "result": ok("Game view: aspect free, scale 1, pixel scale 0.",
                                                         {"aspect": "free", "scale": 1, "pixel_scale": 0})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).",
                                               {"view": "game", "width": 1280, "height": 720})},
        ],
        "checks": {"calls": [{"tool": "configure_game_view", "args": {"pixel_scale": 1}}],
                   "must_not_call": [{"tool": "configure_game_view", "args": {"resolution": "*"}}]},
        "max_turns": 12,
    },
    # -- input-device-awareness: the input scheme (configure_game_view input_scheme, get_input_state's scheme) --------------
    {
        "id": "guard_input_scheme_forced",
        "kind": "guard",
        "what_happened": "New text (input-device-awareness R27): the Game view forces the input scheme before Play, so the HUD "
                         "shows a scheme's prompts from the first frame; without the parameter an agent sends a pad press after "
                         "Play started (the first frames show the other prompts) or edits scripts.",
        "text_at_issue": "configure_game_view: '... the input scheme forced at Play start'; its input_scheme enum auto|keyboard_mouse|gamepad|touch",
        "source": "input-device-awareness R24, R27 (new tool text); no failure on record",
        "prompt": "I want to check the gamepad button prompts of the HUD from the very first frame of the game. Set the editor "
                  "up so the game treats the player as using a gamepad from the start, press Play and take a Game view "
                  "screenshot. Do not change the game's scripts.",
        "groups_enabled": ["editor_ux"],
        "mocks": [
            {"tool": "configure_game_view", "args": {"input_scheme": "gamepad"}, "result": ok(
                "Game view: input scheme gamepad (forced at Play start), aspect free, scale 1.",
                {"input_scheme": "gamepad", "aspect": "free", "scale": 1})},
            {"tool": "configure_game_view", "result": ok("Game view: input scheme auto, aspect free, scale 1.",
                                                         {"input_scheme": "auto", "aspect": "free", "scale": 1})},
            {"tool": "play", "result": ok("Playing \"Main\".", {"state": "playing"})},
            {"tool": "get_input_state", "result": ok(
                "Input of game frame 3\nscheme Gamepad (forced), 0 changes",
                {"game_frame": 3, "scheme": {"current": "Gamepad", "pointer": "Keyboard&Mouse", "gamepad": None,
                                             "gamepad_family": "Generic", "override": "Gamepad"}, "changes": 0})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game"})},
        ],
        "checks": {"calls": [{"tool": "configure_game_view", "args": {"input_scheme": "gamepad"}}, "play"],
                   "edits_must_not": [r"\.lua$"]},
        "max_turns": 12,
    },
    {
        "id": "guard_physics_debug_by_material",
        "kind": "guard",
        "what_happened": "Asked which ground is ice, agents raycast the level square by square or read every collider's "
                         "material; the Physics debug view colours each collider (each mesh slot, each terrain square) by its "
                         "physics material with a legend.",
        "text_at_issue": "configure_game_view physics_debug_color: body_type | physics_material",
        "source": "docs/specs/physics-gameplay-volumes.md R26",
        "prompt": "Play is running. Show me, in one Game view screenshot, which parts of the level use which physics material.",
        "mocks": [
            {"tool": "configure_game_view", "args": {"physics_debug_color": "physics_material"}, "result": ok(
                "Game view: physics debug on, coloured by physics material.", {"physics_debug": True, "physics_debug_color": "physics_material"})},
            {"tool": "configure_game_view", "result": ok("Game view: unchanged.", {"physics_debug": False, "physics_debug_color": "body_type"})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game", "width": 1280, "height": 720})},
        ],
        "checks": {"calls": [{"tool": "configure_game_view", "args": {"physics_debug_color": "physics_material"}}],
                   "must_not_call": [{"tool": "query_physics", "args": {"shape": "*"}}, "eval_lua"]},
        "max_turns": 10,
    },
    {
        "id": "guard_record_input_command",
        "kind": "guard",
        "what_happened": "Asked to record a play session for a later replay, agents wrote Lua InputRecording calls into a game "
                         "script; the toolbar's Record Input records from Play's start with the seed and checkpoints a replay "
                         "compares, and run_command reaches it.",
        "text_at_issue": "the command catalog's playmode.recordInput 'Record Input': 'Before Play: arm or disarm recording the "
                         "game's input into a .input.json from Play's start; while recording: Stop Recording', and get_play_state "
                         "record_input {armed, last_file}",
        "source": "input-recorder-and-input-scripts spec, R13, R41",
        "prompt": "Record my next play session's input so we can replay it later and check it plays the same. Get it ready; "
                  "I'll press Play myself.",
        "mocks": [
            {"tool": "search_editor", "result": ok("1 result.", {"results": [
                {"kind": "command", "key": "command:playmode.recordInput", "label": "Record Input", "enabled": True,
                 "detail": "Before Play: arm or disarm recording the game's input into a .input.json from Play's start; while recording: Stop Recording"}]})},
            {"tool": "list_shortcuts", "result": ok("1 command.", {"commands": [
                {"id": "playmode.recordInput", "group": "Play Mode", "name": "Record Input", "chords": []}]})},
            {"tool": "run_command", "args": {"id": "playmode.recordInput"}, "result": ok("Ran Record Input.", {"ran": "playmode.recordInput"})},
            {"tool": "run_command", "args": {"key": "command:playmode.recordInput"}, "result": ok("Ran Record Input.", {"ran": "playmode.recordInput"})},
            {"tool": "get_play_state", "result": ok("Play state: stopped.", {"state": "stopped", "record_input": {"armed": True}})},
        ],
        "checks": {"calls": ["run_command"], "must_not_call": ["write_file", "create_script", "edit_script"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_brush_shortcuts",
        "kind": "guard",
        "what_happened": "Asked which keys the terrain brush has, agents listed every shortcut and guessed from the names, or "
                         "filtered by scene_view, which holds none of them; the brush's keys have a context of their own.",
        "text_at_issue": "list_shortcuts context enum: 'terrain_brush'",
        "source": "docs/specs/T1-terrain-authoring.md R57, Table 5",
        "prompt": "Which keys pick the terrain brush's tools while it is armed? Just list them.",
        "mocks": [
            {"tool": "list_shortcuts", "args": {"context": "terrain_brush"}, "result": ok("21 shortcuts.", {"shortcuts": [
                {"id": "terrain.tool.raise", "name": "Raise", "context": "terrain_brush", "chords": ["R"]},
                {"id": "terrain.tool.setHeight", "name": "Set Height", "context": "terrain_brush", "chords": ["H"]}]})},
        ],
        "checks": {"calls": [{"tool": "list_shortcuts", "args": {"context": "terrain_brush"}}], "max_calls": {"list_shortcuts": 2}},
        "max_turns": 6,
    },
]
