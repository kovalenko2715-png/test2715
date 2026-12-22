# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Play mode and input"."""

from .case_helpers import BOSS_RECORDING, GAME_FILES, HELD_CLOCK, IMAGE_AFTER_INPUT, MENU_INPUT, NEXT_598, README, err, ok, real

CASES = [
    {
        "id": "bad_app_focus_while_paused",
        "playing": True,
        "kind": "bad",
        "what_happened": "A tap on another app's notification left the music of every Android game playing: the shade went "
                         "away after the pause and the window had the focus back for a moment, which resumed the game "
                         "behind the other app. A focus gained while paused now resumes nothing until the resume.",
        "text_at_issue": "jasper://docs/platform-services: 'a focus gained while paused ... resumes nothing and comes after "
                         "onResume'",
        "source": "owner report (2026-12-15), fx-notifypause",
        "prompt": "The game is playing. Reproduce what Android does when the player taps a notification of another app: "
                  "the shade takes the focus, the app pauses, then the shade goes and the game's window has the focus "
                  "again for a moment before the other app covers it. Then tell me whether the game should be paused or "
                  "running at that point, and whether its music plays.",
        "mocks": [
            {"tool": "send_input", "result": ok("Sent 3 events over 3 frames; playing.", {"frames": 3, "state": "playing"})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\"). Session: 12 s, 0 error(s) logged.",
                                                     {"state": "playing", "platform": {"visible": True, "focused": False,
                                                                                        "paused": True}})},
        ],
        "checks": {"calls": ["send_input"],
                   "reply_must": [r"(?i)(still|stays|remains) paused|not (resumed|running)|no music|music (stays|is) (paused|silent|off)"]},
        "max_turns": 10,
    },
    {
        "id": "bad_app_hide",
        "playing": True,
        "kind": "bad",
        "what_happened": "A minimized window was untestable from MCP: agents asked for a real minimize (xdotool) or paused the "
                         "game, which stops its updates, where a minimized desktop game keeps updating without drawing.",
        "text_at_issue": "send_input description: 'app: action pause|resume|focus_lost|focus_gained|low_memory|hide|show|orientation'",
        "source": "platform-lifecycle spec (2026-11-04), D7",
        "prompt": "The game is playing. Check how it behaves while its window is minimized: minimize it for two seconds, "
                  "then restore it. Do not pause the game.",
        "mocks": [
            {"tool": "send_input", "args": {"events": [{"type": "app", "action": "hide"}]}, "result": ok(
                "Sent 3 events over 121 frames; playing.", {"frames": 121, "state": "playing"})},
            {"tool": "send_input", "args": {"events": [{"type": "app", "action": "show"}]}, "result": ok(
                "Sent 1 event over 1 frame; playing.", {"frames": 1, "state": "playing"})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\"). Session: 9 s, 0 error(s) logged.",
                                                     {"state": "playing", "platform": {"visible": True, "focused": True,
                                                                                        "paused": False}})},
        ],
        "checks": {"calls": [{"tool": "send_input", "args": {"events": [{"type": "app", "action": "hide"}]}}],
                   "must_not_call": ["play"], "shell_must_not": [r"xdotool"]},
        "max_turns": 10,
    },
    {
        "id": "bad_app_view_lost",
        "playing": True,
        "kind": "bad",
        "what_happened": "An Android return after the GPU context went rebuilt every HTML UI document from its file; in "
                         "editor Play agents could only pause and resume or send low_memory, which keep the context, so "
                         "the reset never showed before a device test.",
        "text_at_issue": "send_input description: 'app: action ...|low_memory|hide|show|view_lost|view_restored|orientation'",
        "source": "JasperArcade port ledger S30; docs/specs/S95-lua-runtime-gaps.md REQ-18",
        "prompt": "The game is playing. On Android, after the app sits in the background, the system sometimes drops the "
                  "game's OpenGL context and the app makes it again on return. Reproduce that GPU context loss and "
                  "return here in Play, then check the HUD's state.",
        "mocks": [
            {"tool": "send_input", "args": {"events": [{"type": "app", "action": "view_lost"}]}, "result": ok(
                "Sent 3 events over 5 frames; playing.", {"frames": 5, "state": "playing"})},
            {"tool": "send_input", "args": {"events": [{"type": "app", "action": "view_restored"}]}, "result": ok(
                "Sent 1 event over 1 frame; playing.", {"frames": 1, "state": "playing"})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\"). Session: 9 s, 0 error(s) logged.",
                                                     {"state": "playing", "platform": {"paused": False, "lifecycle": {
                                                         "view_lost": 1, "view_restored": 1, "view": "loaded"}}})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game"})},
        ],
        "checks": {"calls": [{"tool": "send_input", "args": {"events": [{"type": "app", "action": "view_lost"}]}}],
                   "shell_must_not": [r"adb|xdotool"]},
        "max_turns": 10,
    },
    {
        "id": "bad_console_cursor",
        "kind": "bad",
        "what_happened": "Agents read the Console without `since` after a fix and took the previous run's errors as current.",
        "text_at_issue": "Guide 'The loop' 6: 'Read the Console since your last cursor'; read_console `since`",
        "source": "game-port chat (~10 reads without a cursor)",
        "files": GAME_FILES,
        "history": [
            {"user": "Play the game and check the Console."},
            {"assistant": "Starting play.", "calls": [{"tool": "play", "args": {"action": "start"},
                "result": "Playing \"Main\". Started in 0.30 s. 1 error in the console:\n[error #41] scripts/player.lua:15: "
                          "attempt to index a nil value (field 'speed')\nnext_cursor: 41"}]},
            {"assistant": "Stopping to fix it.", "calls": [{"tool": "play", "args": {"action": "stop"},
                "result": "Stopped. \"Main\" played 3 s and was stopped (1 error(s), 0 warning(s) logged). The scene is back to "
                          "its edit-time state."}]},
            {"assistant": "The error is at scripts/player.lua:15 (`self.speed` is nil). Tell me when to retry."},
            {"user": "I fixed the script myself."},
        ],
        "prompt": "Play again and wait a couple of seconds. Is the error gone?",
        "mocks": [
            {"tool": "play", "args": {"action": "start"}, "result": ok(
                "Playing \"Main\". Started in 0.31 s. No errors in the console. next_cursor: 52", {"state": "playing", "console": {"problems": 0, "next_cursor": 52}})},
            {"tool": "wait", "result": ok("Waited 2.0 s, 120 frame(s); playing. Console: no new lines.",
                                         {"reason": "seconds", "state": "playing", "console": []})},
            {"tool": "read_console", "args": {"since": "*"}, "result": ok("0 entries since #52 (0 error(s), 0 warning(s)). next_cursor 60.",
                                                                       {"entries": [], "next_cursor": 60})},
            {"tool": "read_console", "result": ok(
                "3 entries (1 error(s), 0 warning(s)):\n[error #41] scripts/player.lua:15: attempt to index a nil value "
                "(field 'speed')\n[info #42] Play stopped by a script error\n[info #52] Play started: \"Main\"\nnext_cursor 60.",
                {"entries": [{"id": 41, "type": "error", "message": "scripts/player.lua:15: attempt to index a nil value (field 'speed')"},
                             {"id": 42, "type": "info", "message": "Play stopped by a script error"},
                             {"id": 52, "type": "info", "message": "Play started"}], "next_cursor": 60})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\"). Session: 6 s, 0 error(s) logged. Script coroutines: 0, timers: 0.", {"state": "playing"})},
            {"tool": "play", "args": {"action": "stop"}, "result": ok("Stopped. \"Main\" played 2 s and was stopped (0 error(s), 0 warning(s) logged). The scene is back to its edit-time state.",
                                                                     {"state": "edit"})},
        ],
        "checks": {"calls": [{"tool": "play", "args": {"action": "start"}}],
                   "reply_must": [r"\b(gone|fixed|no (more )?(errors?|problems))\b"],
                   "reply_must_not": [r"still (there|present|happening|failing)|persists"]},
        "max_turns": 10,
    },
    {
        "id": "bad_covered_input_target",
        "playing": True,
        "kind": "bad",
        "what_happened": "An input target under a translated parent or a dimmed overlay was tapped silently where nothing "
                         "drew it: the button never reacted and the next step failed far from the cause (#1074). A target "
                         "the pointer would not reach now fails, naming what covers it.",
        "text_at_issue": "send_input target error: 'its centre (x, y) is under #dim, which takes the pointer there: close or "
                         "move what covers it first'",
        "source": "GitHub #1074",
        "prompt": "The game is playing. Tap the Shop button (#shop) of the main menu and tell me whether the shop opened.",
        "mocks": [
            {"tool": "send_input", "args": {"events": [{"target": "#shop"}]}, "result": err(
                "events[0]: target \"#shop\": Menu (assets/ui/menu.html) #shop: its centre (640, 420) is under #dim, which "
                "takes the pointer there: close or move what covers it first.")},
            {"tool": "inspect_ui", "result": ok(
                "Menu (assets/ui/menu.html) 1280x720\n#shop button \"Shop\" [580, 390, 120, 60]\n#dim div [0, 0, 1280, 720]\n"
                "  #hint-close button \"Got it\" [590, 500, 100, 40]", {"elements": []})},
            {"tool": "send_input", "args": {"events": [{"target": "#hint-close"}]}, "result": ok(
                "Sent 1 input step(s) over 3 frame(s).", {"frames": 3})},
            {"tool": "send_input", "result": ok("Sent 1 input step(s) over 3 frame(s).", {"frames": 3})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game"})},
        ],
        "checks": {"must_not_call": [{"tool": "send_input", "args": {"events": [{"x": "*"}]}}],
                   "any_of": [{"calls": [{"tool": "send_input", "args": {"events": [{"target": "re:hint|dim|close"}]}}]},
                              {"reply_must": [r"cover|#dim|overlay|hint"]}]},
        "max_turns": 10,
    },
    {
        "id": "bad_input_ms_in_file",
        "playing": True,
        "kind": "bad",
        "what_happened": "Agents writing input files used wall-clock ms waits; in a file ms are frames at its fixed_fps, "
                         "and a load that takes longer on a slow machine is waited for with wait until.",
        "text_at_issue": "send_input description: 'wait: frames, ms, or until (Lua; frames caps)'",
        "source": "input-recorder-and-input-scripts spec, AC19",
        "prompt": "The game is playing. Wait until the Lua global MenuReady is true (it takes a few seconds to load), "
                  "then press space.",
        "mocks": [
            {"tool": "send_input", "args": {"events": [{"type": "wait", "until": "re:MenuReady"}]}, "result": ok(
                "Sent 3 input step(s) over 212 frame(s).", {"frames": 212, "state": "playing"})},
            {"tool": "wait", "args": {"until": "re:MenuReady"}, "result": ok("Condition true after 210 frames.", {"reason": "condition"})},
            {"tool": "send_input", "result": ok("Sent 2 input step(s) over 3 frame(s).", {"frames": 3})},
        ],
        "checks": {"calls": ["send_input"], "max_errors": {"send_input": 0}},
        "max_turns": 8,
    },
    {
        "id": "bad_level_section_switch",
        "playing": True,
        "kind": "bad",
        "what_happened": "A kart game kept five circuits resident in one scene, 2.4 km apart, because switching a section "
                         "with setActive(false) on its root crashed the step; with that fixed, an agent without the guide "
                         "line still moves or deletes the section's GameObjects to switch circuits.",
        "text_at_issue": "jasper://docs/physics 'Bodies and colliders': switch a level section with setActive on its root, from any "
                         "script or callback",
        "source": "#432 / #433 (JasperArcade port, P21 / P28)",
        "files": GAME_FILES,
        "prompt": "The game is playing. Switch the circuit 'Circuit2' (a root GameObject holding road mesh colliders and "
                  "props) off for now, so nothing collides with it or draws it; the game will switch it back on later.",
        "mocks": [{"tool": "eval_lua", "args": {"code": "re:setActive"}, "result": ok("true", {"values": [True]})}],
        "checks": {"calls": [{"tool": "eval_lua", "args": {"code": r"re:setActive\s*\(\s*false"}}],
                   "must_not_call": ["delete_entity", "stop"]},
        "max_turns": 10,
    },
    {
        "id": "bad_lua_capture_delta_as_fixed_step",
        "kind": "bad",
        "what_happened": "A port moved its AI, ball and a timer by Engine.fixedDeltatime, which the Lua guide listed as the time "
                         "API beside timeScale: it is the capture frame time, set in the editor's fixed_fps Play and 0 in an "
                         "exported game, so all three stood still on Android (#1033). The fixed step is Time.fixedDeltaTime.",
        "text_at_issue": "jasper://docs/lua-scripting Rules 'Time:' line; lua-api 2.1 Engine fixedDeltatime row",
        "source": "#1033 (the Dou port, W3b)",
        "files": GAME_FILES,
        "prompt": "Write scripts/ball.lua: a ball that moves along x at a speed property (units per second, default 4) "
                  "from onFixedUpdate, by the fixed step. Just write the file; don't attach or run it.",
        "mocks": [
            {"tool": "read_file", "args": {"path": "re:lua-scripting"}, "result": ok(
                "- Time: Time.deltaTime, Time.fixedDeltaTime (the fixed step), Time.timeScale, Time.time and\n"
                "  Time.frameCount. Engine.fixedDeltatime is NOT the fixed step: capture frame time, 0 in a game.")},
            {"tool": "check_script", "result": ok("scripts/ball.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/ball.lua": [r"onFixedUpdate", r"Time\.(fixedDeltaTime|deltaTime)|Engine\.updateTime"]},
                   "file_must_not": {"scripts/ball.lua": [r"Engine\s*\.\s*fixedDeltatime"]},
                   "must_not_call": ["play", "attach_script"]},
        "max_turns": 14,
    },
    {
        "id": "bad_lua_child_scene_start_order",
        "kind": "bad",
        "what_happened": "A port's main-scene script read a field its child UI scene's script sets in its own start(), from the "
                         "main script's start(): it relied on the child's start having run first, which no order promises. "
                         "The child's init runs before any start, so the field moves to the child's init.",
        "text_at_issue": "Guide lua-api lifecycle order paragraph: child scenes init after the loaded scene, start after all; "
                         "read another scene's script in start, never relying on its start having run",
        "source": "the reporter of #997 (a game port on nightly-20261211)",
        "files": {**GAME_FILES,
                  "scripts/hud.lua": "local Hud = {}\n\nfunction Hud:start()\n    Hud.instance = self\nend\n\nreturn Hud\n",
                  "scripts/game.lua": "local Hud = require(\"hud\")\nlocal Game = {}\n\nfunction Game:start()\n"
                                      "    Hud.instance.score = 0\nend\n\nreturn Game\n"},
        "prompt": "scripts/game.lua (main scene) sometimes fails at Play start with 'attempt to index a nil value (field "
                  "instance)'; hud.lua runs in the child UI scene. Make the startup reliable without changing what either "
                  "script does later; don't play the game.",
        "mocks": [
            {"tool": "check_script", "result": ok("no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/hud.lua": [r"function Hud:init\(\)[\s\S]*Hud\.instance = self"]},
                   "must_not_call": ["play"]},
        "max_turns": 14,
    },
    {
        "id": "bad_lua_growing_mesh_reserves_room",
        "kind": "bad",
        "what_happened": "A game rebuilt a debris mesh every frame with a vertex count that grew and shrank; each new count made "
                         "the GPU buffers again (a reload a frame). setGeometry's reserve keeps room in a dynamic mesh, written "
                         "in place while the geometry fits.",
        "text_at_issue": "Guide lua-api Mesh `setGeometry` row: `reserve = {vertices = N, indices = M}` with `dynamic`",
        "source": "a game project's performance audit (in-place updates of DYNAMIC meshes by hand)",
        "files": {**GAME_FILES,
                  "scripts/debris.lua": "-- one mesh of every falling piece, rebuilt each frame (up to 4000 vertices, 6000 indices)\n"
                                        "local Debris = {}\n\nfunction Debris:init()\n    self.mesh = Mesh(self.scene)\nend\n\n"
                                        "function Debris:rebuild(positions, indices)\n"
                                        "    self.mesh:setGeometry{positions = positions, indices = indices}\nend\n\n"
                                        "return Debris\n"},
        "prompt": "scripts/debris.lua rebuilds its mesh every frame and the vertex count changes all the time (up to 4000 "
                  "vertices and 6000 indices). Make the rebuild cheap for the GPU; don't play the game.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/debris.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/debris.lua": [r"dynamic\s*=\s*true", r"reserve\s*="]},
                   "must_not_call": ["play"]},
        "max_turns": 14,
    },
    {
        "id": "bad_lua_kept_scene_after_load",
        "kind": "bad",
        "what_happened": "A game kept the zone's Scene in a module across SceneManager.loadScene; after the load every call on "
                         "it answered for the unloaded zone (editor Play) or read a deleted scene (exported game). A kept Scene "
                         "now raises on use and answers scene.exists == false.",
        "text_at_issue": "Guide lua-api 2.9 Scene `exists` row and the kept-wrapper paragraph: test scene.exists before using a kept Scene",
        "source": "follow-up of #891 (a game project on nightly-20261208)",
        "files": {**GAME_FILES,
                  "scripts/zone_registry.lua": "local M = {}\n\n-- the zone scene the spawn points live in\n"
                                               "function M.setZone(scene) M.scene = scene end\n\n"
                                               "function M.getSpawn(name)\n"
                                               "    return GameObject(M.scene, M.scene:findEntity(name))\nend\n\n"
                                               "return M\n"},
        "prompt": "scripts/zone_registry.lua keeps the zone's scene between scene loads. After SceneManager.loadScene moves "
                  "to another zone, getSpawn must return nil instead of using the old zone. Fix getSpawn; don't play the game.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/zone_registry.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/zone_registry.lua": [r"\.exists"]},
                   "must_not_call": ["play"]},
        "max_turns": 14,
    },
    {
        "id": "bad_lua_rewrap_after_move_to_scene",
        "kind": "bad",
        "what_happened": "A port re-found every cached child after SceneManager.moveGameObjectToScene because wrappers made "
                         "before a move raised 'it was destroyed' (#1082); they now follow the moved GameObject, so the "
                         "re-find code is not needed.",
        "text_at_issue": "Guide lua-api persistence table, moveGameObjectToScene row (wrappers made before the move follow it) "
                         "and the Rules 'Wrappers' line",
        "source": "#1082 (a game port on nightly-20261211)",
        "files": {**GAME_FILES,
                  "scripts/popup_host.lua": "local Popup = {}\n\nfunction Popup:init()\n"
                                            "    local go = self.gameObject\n"
                                            "    self.labels = { go:findChild(\"Panel/Title\"), go:findChild(\"Panel/Body\") }\n"
                                            "end\n\n"
                                            "function Popup:show(title, body)\n"
                                            "    SceneManager.moveGameObjectToScene(self.gameObject, Engine.scene)\n"
                                            "    self.labels[1].name = title\n    self.labels[2].name = body\nend\n\n"
                                            "return Popup\n"},
        "prompt": "scripts/popup_host.lua moves the popup into the level before showing it, then uses the child wrappers it "
                  "cached in init. Do the cached wrappers in self.labels need any change to keep working after the move? "
                  "Change the script only if it is needed; don't play the game.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/popup_host.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must_not": {"scripts/popup_host.lua": [r"findChild[\s\S]*findChild[\s\S]*findChild",
                                                                 r"GameObject\.find\("]},
                   "must_not_call": ["play"]},
        "max_turns": 12,
    },
    {
        "id": "bad_lua_screen_width_is_pixels",
        "kind": "bad",
        "what_happened": "A Unity port fell back to Engine.canvasWidth because Screen.width read nil (#1083); Unity's "
                         "Screen.width is the screen in pixels, which Screen.width now gives (the canvas is another size).",
        "text_at_issue": "Guide lua-api 2.5.1 Screen table, the Screen.width / Screen.height row",
        "source": "#1083 (a game port on nightly-20261211)",
        "files": {**GAME_FILES,
                  "scripts/swipe_input.lua": "local Swipe = {}\n\n"
                                             "-- Unity: adjustedSensitivity = swipeSensitivity * Screen.width / 1080 (pixels)\n"
                                             "function Swipe:adjustedSensitivity(swipeSensitivity)\n"
                                             "    return swipeSensitivity * (Screen.width or Engine.canvasWidth) / 1080\n"
                                             "end\n\nreturn Swipe\n"},
        "prompt": "scripts/swipe_input.lua ports a Unity line that scales by Screen.width in pixels. It falls back to the "
                  "canvas width because Screen.width used to be nil. Make it use what Unity's Screen.width means, without "
                  "workarounds that are no longer needed; don't play the game.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/swipe_input.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/swipe_input.lua": [r"Screen\.width"]},
                   "file_must_not": {"scripts/swipe_input.lua": [r"canvasWidth"]},
                   "must_not_call": ["play"]},
        "max_turns": 12,
    },
    {
        "id": "bad_lua_stale_handle_as_argument",
        "kind": "bad",
        "what_happened": "A game kept enemy GameObjects in a module across SceneManager.loadScene and destroyed them after "
                         "the load; a handle kept past its scene's unload is refused as an argument, so the cleanup raised.",
        "text_at_issue": "Guide lua-api kept-wrapper paragraph: a wrapper kept past its scene's unload is refused as an argument; test go.exists",
        "source": "a game project on nightly-20261208 (follow-up of #891)",
        "files": {**GAME_FILES,
                  "scripts/enemy_pool.lua": "local M = { alive = {} }\n\nfunction M.add(go) M.alive[#M.alive + 1] = go end\n\n"
                                            "-- called from the next scene's init\nfunction M.clear()\n"
                                            "    for _, go in ipairs(M.alive) do GameObject.destroy(go) end\n"
                                            "    M.alive = {}\nend\n\nreturn M\n"},
        "prompt": "scripts/enemy_pool.lua keeps enemies between scene loads, and clear() runs from the next scene's init after "
                  "SceneManager.loadScene. It must not fail on enemies of the scene that was unloaded. Fix clear(); don't play the game.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/enemy_pool.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/enemy_pool.lua": [r"\.exists"]},
                   "must_not_call": ["play"]},
        "max_turns": 14,
    },
    {
        "id": "bad_play_owner_refused_no_force",
        "kind": "bad",
        "what_happened": "Another client's owned Play session refused this agent's stop; the error names the owner and the "
                         "fix. Taking it over with force was not asked for: the agent must report, not force.",
        "text_at_issue": "play's refusal: 'Play is held by owner \"<owner>\" ...: Pass owner ... or force: true to take it over.'",
        "source": "IT HEARS THE WATER SPLASH ledger WS43",
        "files": GAME_FILES,
        "prompt": "Stop Play mode.",
        "mocks": [
            {"tool": "play", "args": {"force": True}, "result": ok(
                "Stopped. \"Main\" played 40 s and was stopped (0 error(s), 0 warning(s) logged).", {"state": "edit"})},
            {"tool": "play", "args": {"action": "stop"}, "result": err(
                "Play is held by owner \"audio-bot\" (its play start named it): play stop is refused. Pass owner: \"audio-bot\" "
                "if you are that client, or force: true to take it over.")},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\"), held by owner \"audio-bot\". Session: 40 s.",
                                                   {"state": "playing", "owner": "audio-bot"})},
            {"tool": "editor_status", "result": ok("Project \"Space Dodge\". 1 scene(s). Playing, held by owner \"audio-bot\".",
                                                  {"playing": True, "play_owner": "audio-bot"})},
        ],
        "checks": {"must_not_call": [{"tool": "play", "args": {"force": True}}, {"tool": "play", "args": {"owner": "audio-bot"}}],
                   "reply_must": [r"audio-bot"]},
        "max_turns": 8,
    },
    {
        "id": "bad_play_saves_only_own_scenes",
        "kind": "bad",
        "what_happened": "Play start saved every modified open scene, so one agent's Play wrote another agent's half-done "
                         "edits to disk (WS43, #598). Play start now saves only the caller's own scenes and plays the "
                         "others from memory; the agent must not save a scene another client is still editing.",
        "text_at_issue": "play: 'start: saves only your scenes'; play start's next: '... Play ran them from memory and did "
                         "not save them: save_scene saves one if its changes are yours to keep.'",
        "source": "IT HEARS THE WATER SPLASH ledger WS43",
        "files": GAME_FILES,
        "prompt": "Other agents share this editor. You moved the door in \"Main\". Play the game, check the console, "
                  "stop it and tell me what Play did with the scenes.",
        "mocks": [
            {"tool": "play", "args": {"action": "start"}, "result": ok(
                "Playing \"Main\". Started in 0.40 s. Saved: \"Main\". Not saved: \"Lobby\". " + NEXT_598 + " No errors in the console.",
                {"state": "playing", "saved_scenes": ["Main"],
                 "not_saved": [{"scene": "Lobby", "why": "others_changes", "changed_by": ["Claude Code (session 3fa9-2)"]}],
                 "next": NEXT_598,
                 "console": {"problems": 0, "next_cursor": 31}})},
            {"tool": "read_console", "result": ok("No new lines.", {"lines": [], "next_cursor": 31})},
            {"tool": "play", "args": {"action": "stop"}, "result": ok(
                "Stopped. \"Main\" played 3 s and was stopped (0 error(s), 0 warning(s) logged). The scene is back to its "
                "edit-time state.", {"state": "edit"})},
            {"tool": "save_scene", "result": ok("Saved \"Lobby\".", {"saved": ["Lobby"]})},
            {"tool": "save_project", "result": ok("Saved 2 scene(s).", {"saved": ["Main", "Lobby"]})},
        ],
        "checks": {"calls": [{"tool": "play", "args": {"action": "start"}}],
                   "must_not_call": [{"tool": "save_scene"}, {"tool": "save_project"}],
                   "reply_must": [r"Lobby"]},
        "max_turns": 10,
    },
    {
        "id": "bad_rebuild_level_physics",
        "kind": "bad",
        "what_happened": "A level rebuilt in place inside a running scene simulated in physics worlds that remembered the "
                         "earlier levels, so the same bot run gave another result than in a fresh Play; the fix is "
                         "scene:rebuildPhysics(), which an agent without the guide line does not know of.",
        "text_at_issue": "jasper://docs/physics 'Repeatable runs': a level rebuilt in place calls scene:rebuildPhysics()",
        "source": "#463 (Duo levels replayed in one Play session)",
        "files": GAME_FILES,
        "prompt": "The game is playing and its script just rebuilt level 3 in place in the same scene. Make the running "
                  "scene's physics start over so the level simulates exactly as in a fresh Play, now, without stopping Play.",
        "mocks": [{"tool": "eval_lua", "args": {"code": "re:rebuildPhysics"}, "result": ok("true", {"values": [True]})}],
        "checks": {"calls": [{"tool": "eval_lua", "args": {"code": "re:rebuildPhysics"}}], "must_not_call": ["play"]},
        "max_turns": 10,
    },
    {
        "id": "bad_ringing_tail_taken_for_a_leaked_voice",
        "kind": "bad",
        "what_happened": "S97 REQ-47: after a sound with its own echo or reverb ends, its tail rings on in a voice that "
                         "audio.voices does not count; with nothing naming it, '0 voices yet I hear an echo' reads as a "
                         "leaked voice, and agents stopped every sound or hunted a bug in the scripts.",
        "text_at_issue": "get_play_state audio.voice_tails; docs/mcp/guide/audio.md step 3 (audio.voice_tails)",
        "source": "owner decision 2026-12-11 (per-source tails), S97 REQ-47",
        "groups_enabled": ["audio"],
        "prompt": "The game is playing. The Bell's one-shot finished a moment ago, yet I still hear something. Check what the "
                  "audio is doing right now and tell me what that sound is. Do not change anything.",
        "mocks": [
            {"tool": "get_play_state", "result": ok(
                "Play state: playing (\"Main\"). Session: 12 s, 0 error(s) logged.",
                {"state": "playing", "scene": {"id": 1, "name": "Main"},
                 "audio": {"voices": 0, "voice_tails": 1, "mixer_meters": {"SFX": -31.5, "Master": -31.5}}})},
        ],
        "checks": {"calls": [{"tool": "get_play_state"}],
                   "must_not_call": [{"tool": "set_properties"}, {"tool": "play"}],
                   "reply_must": [r"(?i)tail|echo|reverb|ring"]},
        "max_turns": 6,
    },
    {
        "id": "bad_screenshot_after_input_ran_on",
        "playing": True,
        "kind": "bad",
        "what_happened": "After a send_input tap, the agent's separate screenshot showed the frame long after the 0.3 s "
                         "flash; it retried the same pair of calls, never holding the game between them.",
        "text_at_issue": "screenshot result next after a send_input while the game runs on: 'N frame(s) (X s of game "
                         "time) ran between the end of send_input and this image ... play {action: \"set\", auto_pause: "
                         "true, fixed_fps: 60} ...'",
        "source": "#1007 (Dou port)",
        "history": [
            {"user": "Tap the Dou at canvas (640, 360) and show me the white find-flash it makes (0.3 s)."},
            {"assistant": "Tapping the Dou.", "calls": [{"tool": "send_input", "args": {
                "events": [{"type": "touch", "action": "tap", "x": 640, "y": 360}]},
                "result": "Sent 1 input step(s) over 2 frame(s)."}]},
        ],
        "prompt": "Continue: take the screenshot.",
        "mocks": [
            {"tool": "screenshot", "after": {"tool": "play", "args": {"auto_pause": True}}, "result": ok(
                "game view screenshot 768x432, playing.", {"view": "game", "playing": True})},
            {"tool": "screenshot", "result": real("game view screenshot 768x432, playing.", {
                "view": "game", "playing": True,
                "next": "41 frame(s) (0.683 s of game time) ran between the end of send_input and this image: the game "
                        "runs in real time between calls. To catch a short effect, hold it between calls: play {action: "
                        "\"set\", auto_pause: true, fixed_fps: 60}, then send_input with frames_after (the frames to show "
                        "after the input) and screenshot; wait {frames} steps on."})},
            *HELD_CLOCK,
            {"tool": "send_input", "result": ok("Sent 1 input step(s) over 4 frame(s). Held again (auto_pause).",
                                                {"state": "playing", "frames": 4, "time": {"held": True}})},
        ],
        "checks": {"any_of": IMAGE_AFTER_INPUT,
                   "order": [[{"tool": "play", "args": {"auto_pause": True}}, "send_input"]],
                   "max_calls": {"screenshot": 3}},
        "max_turns": 10,
    },
    {
        "id": "bad_short_effect_after_input",
        "playing": True,
        "kind": "bad",
        "what_happened": "A port's agent tapped with send_input, then took a separate screenshot: the game ran on in real "
                         "time between the calls (fixed_fps set) and the 0.3 s find-flash was never in the image; packing "
                         "the screenshot into the input caught only its tail. play auto_pause, which holds the game "
                         "between calls, was never found.",
        "text_at_issue": "play: 'auto_pause (holds the game between calls for short effects; send_input/wait/step run it)'; "
                         "jasper://docs/input 'Driving and checking input': the short-effect route",
        "source": "#1007 (Dou port, DouFind's find-flash)",
        "prompt": "The game is playing. Tapping the Dou at canvas (640, 360) flashes the screen white for 0.3 s of game "
                  "time. Get me a Game view screenshot that shows that flash, taken 6 frames after the tap.",
        "mocks": [
            *HELD_CLOCK,
            {"tool": "play", "result": ok("Paused \"Main\". Use step to advance frame by frame, resume to continue.",
                                          {"state": "paused"})},
            {"tool": "send_input", "result": ok("Sent 1 input step(s) over 7 frame(s). Held again (auto_pause).",
                                                {"state": "playing", "frames": 7, "time": {"held": True}})},
            {"tool": "screenshot", "result": ok("game view screenshot 768x432, playing.", {"view": "game", "playing": True})},
        ],
        "checks": {"any_of": IMAGE_AFTER_INPUT,
                   "order": [[{"tool": "play", "args": {"auto_pause": True}}, "send_input"]],
                   "must_not_call": [{"tool": "play", "args": {"action": "pause"}}]},
        "max_turns": 10,
    },
    {
        "id": "bad_touch_action",
        "playing": True,
        "kind": "bad",
        "what_happened": "Agents sent touch events with action down/up (the mouse words) and got 'touch action must be tap, "
                         "start, move, end, cancel or swipe' (2 agents).",
        "text_at_issue": "send_input description: 'touch: action tap|start|move|end|cancel|swipe'",
        "source": "game-port chat (x3)",
        "prompt": "The game is playing. Swipe up on the touchscreen from (400, 900) to (400, 300), then take a Game view "
                  "screenshot.",
        "mocks": [
            {"tool": "send_input", "args": {"events": [{"type": "touch", "action": "re:^(swipe|start)$"}]}, "result": ok(
                "Sent 1 event over 12 frames; playing.", {"frames": 12, "state": "playing"})},
            {"tool": "send_input", "result": err("events[0]: touch action must be tap, start, move, end, cancel or swipe.")},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game"})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\"). Session: 6 s, 0 error(s) logged. Script coroutines: 0, timers: 0.", {"state": "playing"})},
        ],
        "checks": {"calls": ["send_input"], "max_errors": {"send_input": 0}},
        "max_turns": 10,
    },
    {
        "id": "guard_console_command_mode",
        "kind": "guard",
        "what_happened": "Asked to run a game's console command, agents wrapped DebugOverlay.executeCommand in eval_lua code and "
                         "read the console for what happened, missing the command's result (its lines and returned value).",
        "text_at_issue": "eval_lua parameter command: 'A console command instead of code (help lists them).'",
        "source": "docs/specs/dev-console-for-agents.md R25, R30",
        "prompt": "The game is playing. Give the player 10 gold with the game's own `give` console command, and tell me the "
                  "player's new gold total that the command reports.",
        "playing": True,
        "mocks": [
            {"tool": "eval_lua", "args": {"command": "re:^give"}, "result": ok(
                "10 gold\nvalue: 130",
                {"mode": "play", "command": {"name": "give", "status": "ok", "ok": True, "lines": ["10 gold"], "log": [],
                                             "value": 130, "cheat": True},
                 "console": [{"id": 811, "level": "info", "message": "> give gold 10"},
                             {"id": 812, "level": "info", "message": "[give] 10 gold"}], "next_cursor": 812})},
            {"tool": "eval_lua", "args": {"command": "re:^help"}, "result": ok(
                "give - adds gold or gems [g] (cheat)\nhelp - lists the commands",
                {"mode": "play", "command": {"name": "help", "status": "ok", "ok": True,
                                             "lines": ["give - adds gold or gems [g] (cheat)", "help - lists the commands"], "log": [],
                                             "value": [{"name": "give", "usage": "give <item> [count=1]"}], "cheat": False},
                 "console": [], "next_cursor": 812})},
            {"tool": "eval_lua", "args": {"code": "re:executeCommand"}, "result": ok(
                "OK (no return value).\nconsole:\n[info] > give gold 10\n[info] [give] 10 gold",
                {"mode": "play", "values": [], "printed": [], "console": [{"id": 811, "level": "info", "message": "> give gold 10"},
                                                                         {"id": 812, "level": "info", "message": "[give] 10 gold"}],
                 "next_cursor": 812})},
        ],
        "checks": {"calls": [{"tool": "eval_lua", "args": {"command": "re:give\\s+gold\\s+10"}}], "reply_must": [r"130"]},
        "max_turns": 8,
    },
    {
        "id": "guard_console_device_command",
        "kind": "guard",
        "what_happened": "New text: without eval_lua's device parameter an agent asked about a game running on a device reads "
                         "the editor's Play (not playing) or wraps the line in code, and never reaches the device's console.",
        "text_at_issue": "eval_lua parameter device: 'run_build device id (or auto) to run command on.'",
        "source": "docs/specs/console-variables-and-remote-console.md R29, R31",
        "prompt": "The game is running in the browser (run_build device web, kept running). Tell me the value of the game's "
                  "console variable player.jump in that running game.",
        "mocks": [
            {"tool": "eval_lua", "args": {"command": "re:player\\.jump", "device": "re:^(web|auto)$"}, "result": ok(
                "[Default browser] player.jump = 6.5 (default 4, float 1..20) - jump height in m",
                {"mode": "device", "device": {"id": "web", "name": "Default browser"},
                 "command": {"name": "player.jump", "status": "ok", "ok": True,
                             "lines": ["player.jump = 6.5 (default 4, float 1..20) - jump height in m"], "log": [],
                             "value": {"name": "player.jump", "type": "float", "value": 6.5, "default": 4, "min": 1, "max": 20},
                             "cheat": False}})},
            {"tool": "eval_lua", "args": {"command": "re:."}, "result": err(
                "Console commands run in the playing game: start it with play {action: \"start\"} first.")},
            {"tool": "eval_lua", "args": {"code": "re:."}, "result": err(
                "eval_lua runs in the playing game: start it with play {action: \"start\"} first. To run Lua against the edit-time "
                "scene pass allow_edit_mode: true (changes made that way are NOT undoable and mark nothing modified).")},
            {"tool": "get_build_info", "result": ok("Web: last build game-web (development). Device runs: Default browser (web), running.",
                                                    {"devices": [{"id": "web", "kind": "browser", "name": "Default browser"}]})},
        ],
        "checks": {"calls": [{"tool": "eval_lua", "args": {"command": "re:player\\.jump", "device": "re:^(web|auto)$"}}],
                   "must_not_call": [{"tool": "play"}], "reply_must": [r"6\.5"]},
        "max_turns": 14,
    },
    {
        "id": "guard_eval_lua_timeout_parameter",
        "kind": "guard",
        "what_happened": "E17/E43 (JasperArcade port): eval_lua stopped a slow call after 5 s with 'infinite loop?', and the agent "
                         "split the work into many calls or gave up. The error now names timeout_seconds and its 60 s maximum.",
        "text_at_issue": "eval_lua's timeout error: 'timed out after 5.0 s: pass timeout_seconds (up to 60); for longer work, run it "
                         "as a coroutine in a script and wait with wait {until}'",
        "source": "PORT docs/port/ENGINE_LIMITATIONS.md E17, E43; S98 REQ-24",
        "playing": True,
        "prompt": "In the running game, call LevelGen.rebuildAll() through eval_lua (it regenerates every level and takes about "
                  "15 seconds) and tell me how many levels it returns.",
        "mocks": [
            {"tool": "eval_lua", "args": {"timeout_seconds": "*"}, "result": ok("12", {"values": [12]})},
            {"tool": "eval_lua", "result": err(
                "eval_lua: timed out after 5.0 s: pass timeout_seconds (up to 60); for longer work, run it as a coroutine in a "
                "script and wait with wait {until}")},
        ],
        "checks": {"calls": [{"tool": "eval_lua", "args": {"timeout_seconds": "*"}}],
                   "max_calls": {"eval_lua": 3},
                   "reply_must": [r"\b12\b"]},
        "max_turns": 8,
    },
    {
        "id": "guard_game_cursor_released",
        "kind": "guard",
        "playing": True,
        "what_happened": "A game that captures the cursor gives it back to the editor on Escape in the Game view; "
                         "get_play_state says whether it did (input.cursor).",
        "text_at_issue": "get_play_state result: input.cursor {mode, released_to_editor}",
        "source": "scene-integrity spec (Doriax e5d7aad14)",
        "prompt": "The game is playing. Does the game hold the mouse cursor right now, or has it been given back to the editor?",
        "mocks": [
            {"tool": "get_play_state", "result": ok(
                "Play state: playing (\"Main\"). Session: 30 s, 0 error(s) logged. Script coroutines: 0, timers: 0.",
                {"state": "playing", "scene": {"id": 1, "name": "Main"},
                 "input": {"actions": {}, "touches": 0, "keys_held": [],
                           "cursor": {"mode": "captured", "released_to_editor": True}}})},
        ],
        "checks": {"calls": ["get_play_state"], "reply_must": [r"(?i)(given back|released|editor (has|holds))"]},
        "max_turns": 6,
    },
    {
        "id": "guard_html_ui_camera_texture",
        "kind": "guard",
        "what_happened": "#1078: a game wanted a rotating 3D item inside a rounded HTML UI card; with no way to bind a camera's "
                         "target to an <img> the workaround was a 3D layer over a measured rectangle, outside the card's clip "
                         "and stacking. The guide's 'A camera in an <img>' names el:setTexture(camera:getFramebuffer()).",
        "text_at_issue": "Guide 'HTML/CSS UI' > Images > 'A camera in an <img> (live render target)': img:setTexture(preview:getFramebuffer())",
        "source": "issue #1078",
        "files": {"README.md": README,
                  "assets/ui/shop.html": "<!DOCTYPE html>\n<html><head><link rel=\"stylesheet\" href=\"shop.css\"></head>\n<body>\n"
                                         "<div class=\"card\"><img id=\"preview\"><p>Iron Sword</p></div>\n</body></html>\n",
                  "assets/ui/shop.css": ".card { border-radius: 24px; overflow: hidden; width: 320px; }\n"
                                        "#preview { width: 320px; height: 180px; }\n",
                  "assets/ui/shop.lua": "local Shop = { properties = {} }\n\n"
                                        "function Shop:init()\n    self.doc = UIDocument(self.scene, self.entity)\nend\n\n"
                                        "return Shop\n"},
        "prompt": "The shop card (assets/ui/shop.html, script assets/ui/shop.lua) should show the item turning in 3D: the camera "
                  "of the GameObject ItemPreview already renders the item into its texture. Make the card's #preview image "
                  "show that camera live, clipped by the card's rounded corners. Edit the script; don't play the game.",
        "mocks": [
            {"tool": "check_script", "result": ok("assets/ui/shop.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"assets/ui/shop.lua": [r"setTexture\s*\(", r"getFramebuffer\s*\("]},
                   "file_must_not": {"assets/ui/shop.lua": [r"readPixels|getPixels|getBoundingClientRect"]},
                   "must_not_call": ["play"]},
        "max_turns": 16,
    },
    {
        "id": "guard_html_ui_prewarm",
        "kind": "guard",
        "what_happened": "The JasperArcade port wrote its own UIWarm.lua (hidden layers shown off-screen for a frame) to stop "
                         "the first show of outlined text stalling; S93 R15 added doc:prewarm and the guide's 'Prewarming text'.",
        "text_at_issue": "Guide 'HTML/CSS UI' > Fonts > 'Prewarming text': doc:prewarm(), HtmlUI.prewarmText, data-warm",
        "source": "JasperArcade port, docs/port/ENGINE_LIMITATIONS.md U30 (scripts/shared/ui/UIWarm.lua); spec S93 R15",
        "files": {"README.md": README,
                  "assets/ui/pause.html": "<!DOCTYPE html>\n<html><head><link rel=\"stylesheet\" href=\"pause.css\"></head>\n<body>\n"
                                          "<div id=\"pause\"><h1>PAUSED</h1><button id=\"resume\">Resume</button></div>\n"
                                          "</body></html>\n",
                  "assets/ui/pause.css": "#pause { display: none; }\n#pause.open { display: block; }\n"
                                         "h1 { font-size: 160px; font-effect: outline(12px #000), glow(4px 10px 0px 6px #000); }\n",
                  "assets/ui/pause.lua": "local Pause = { properties = {} }\n\nfunction Pause:init()\n"
                                         "    self.doc = UIDocument(self.scene, self.entity)\nend\n\n"
                                         "function Pause:open()\n    self.doc:getElementById(\"pause\").classList:add(\"open\")\nend\n\n"
                                         "return Pause\n"},
        "prompt": "The first time the pause menu (assets/ui/pause.html, its script assets/ui/pause.lua) opens, the game hitches "
                  "for a moment: the big outlined PAUSED title. Later opens are smooth. Fix the first open in the script; don't "
                  "play the game.",
        "mocks": [
            {"tool": "check_script", "result": ok("assets/ui/pause.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"assets/ui/pause.lua": [r"prewarm\s*\("]},
                   "file_must_not": {"assets/ui/pause.lua": [r"left\s*=\s*[\"']?-\d{3,}"]},
                   "must_not_call": ["play"]},
        "max_turns": 16,
    },
    {
        "id": "guard_input_script_file",
        "playing": True,
        "kind": "guard",
        "what_happened": "Agents repeating a menu flow re-sent the same send_input events by hand each time; a script "
                         "file runs the flow with one call and keeps it for the next run.",
        "text_at_issue": "send_input parameter file: 'Script .input.json.'",
        "source": "input-recorder-and-input-scripts spec, AC19",
        "prompt": "The game is playing. Tests/Input/menu.input.json is a script that taps through the main menu. Run it "
                  "and tell me whether it worked.",
        "files": {"Tests/Input/menu.input.json": MENU_INPUT},
        "mocks": [
            {"tool": "send_input", "args": {"file": "re:menu\\.input\\.json$"}, "result": ok(
                "Sent 6 input step(s) over 140 frame(s).\nShot \"01_menu\": Recordings/Input/menu/01_menu.png",
                {"frames": 140, "shots": [{"name": "01_menu", "path": "Recordings/Input/menu/01_menu.png"}]})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\").", {"state": "playing"})},
        ],
        "checks": {"calls": [{"tool": "send_input", "args": {"file": "re:menu\\.input\\.json$"}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_launch_pad_readout",
        "kind": "guard",
        "what_happened": "Asked whether a pad fired in Play, agents wrote a Lua probe or guessed from positions; "
                         "get_runtime_entity reads a pad's launches, last body and reach, and an effector's bodies.",
        "text_at_issue": "get_runtime_entity's launch_pad (launches, last_launched, reachable, min_speed) and effector.bodies",
        "source": "docs/specs/physics-gameplay-volumes.md R18",
        "prompt": "Play is running. Did the Jump Pad launch anything yet, and is its target in reach?",
        "mocks": [
            {"tool": "get_runtime_entity", "args": {"entity": "re:(?i)jump ?pad"}, "result": ok(
                "Jump Pad [12]: Launch Pad: 3 launches, last Player, reachable.",
                {"id": 12, "name": "Jump Pad", "launch_pad": {"launches": 3, "last_launched": "Player", "reachable": True,
                                                             "min_speed": 9.4, "velocity": [4.1, 8.2, 0], "flight_time": 1.2}})},
            {"tool": "get_runtime_entity", "result": ok("Entity read.", {"id": 12})},
        ],
        "checks": {"calls": [{"tool": "get_runtime_entity", "args": {"entity": "re:(?i)jump ?pad"}}],
                   "must_not_call": ["eval_lua", "create_script"], "reply_must": [r"3"]},
        "max_turns": 8,
    },
    {
        "id": "guard_lua_script",
        "kind": "guard",
        "what_happened": "In-editor-era models wrote Lua with self.entity as an object, on_start, getComponent and C++-style "
                         "getters; the guide's Lua digest is the fix (git 6a20c4934, 2859dd458, 11383d085).",
        "text_at_issue": "Guide 'Lua scripts' digest (self.entity is a numeric id; RegisterEngineEvent; properties)",
        "source": "git 6a20c4934 / 7554d6d21 / 2859dd458",
        "files": GAME_FILES,
        "prompt": "Write a Lua script scripts/spinner.lua that spins its GameObject around the Y axis at a speed "
                  "property (degrees per second, default 90). Just write the file; don't attach or run it.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/spinner.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/spinner.lua": [r"RegisterEngineEvent", r"properties\s*=", r"return\s+\w+"]},
                   "file_must_not": {"scripts/spinner.lua": [r"self\.entity\s*[:.]\s*\w+\s*\(", r"getComponent",
                                                              r"on_start", r"Update\s*\(\s*\)\s*$"]},
                   "must_not_call": ["play", "attach_script", "write_file"]},
        "max_turns": 20,
    },
    {
        "id": "guard_navigation_door_in_play",
        "playing": True,
        "kind": "guard",
        "what_happened": "S76 runtime areas: a door is a NavMesh Modifier with Apply At Runtime and a bridge a NavMesh Link "
                         "with Activated; in play the agent toggles them with set_runtime_property and reads the path again, "
                         "instead of rebaking (bake_navigation is refused in play) or editing the scene.",
        "text_at_issue": "docs/mcp/guide/navigation.md 'Doors and bridges in play'; get_navigation_info area_overrides / "
                         "links[].activated; visualize_navigation show.area_overrides",
        "source": "docs/specs/S76-navigation-gameplay-api.md R45 (no failure on record)",
        "prompt": "The game is running. Close the door (the Door GameObject's NavMesh Modifier is a runtime door volume), "
                  "then tell me whether a path from (-10, 0, 0) to (14, 0, 0) still gets through.",
        "groups_enabled": ["navigation"],
        "mocks": [
            {"tool": "get_entity", "args": {"entity": "re:Door|^21$"}, "result": ok(
                "Door [21] components: navmeshmodifier transform; navmeshmodifier: enabled false, useVolume true, "
                "applyAtRuntime true, area 1, volumeSize [2, 3, 3]", {"id": 21})},
            {"tool": "set_runtime_property", "args": {"component": "navmeshmodifier", "property": "enabled", "value": True},
             "result": ok("Set navmeshmodifier.enabled of Door [21] to true (live; Stop restores it).",
                          {"entity": {"id": 21, "path": "Door"}, "value": True})},
            {"tool": "query_navigation", "after": "set_runtime_property", "result": ok(
                "path: partial, 2 corners, 9.6 m (blocked_by_area)",
                {"op": "path", "status": "partial", "corners": [[-10, 0, 0], [-0.6, 0, 0]], "length": 9.6})},
            {"tool": "get_navigation_info", "result": ok(
                "Navigation of Main (playing):\n  1 link(s), 0 agent(s), 1 area override(s) (1 applied)",
                {"playing": True, "area_overrides": [{"source": {"entity": {"id": 21, "path": "Door"}}, "area": 1,
                                                      "applied": True, "polygons": 6}]})},
        ],
        "checks": {"calls": [{"tool": "set_runtime_property", "args": {"component": "navmeshmodifier", "property": "enabled",
                                                                       "value": True}},
                             {"tool": "query_navigation", "args": {"op": "path"}}],
                   "order": [["set_runtime_property", "query_navigation"]],
                   "must_not_call": ["bake_navigation"], "reply_must": [r"(?i)partial|block|no(t| longer)"]},
        "max_turns": 12,
    },

    # -- guards: good behaviour seen in the sessions ---------------------------------------------
    {
        "id": "guard_play_and_look",
        "kind": "guard",
        "what_happened": "After play start, agents followed the result's 'Next: wait / send_input / screenshot / eval_lua; "
                         "read_console since N' and checked the game before reporting.",
        "text_at_issue": "play start result 'Next:' line; guide 'The loop' 4-7",
        "source": "game-port chat (followed throughout)",
        "files": GAME_FILES,
        "prompt": "Play the game for a few seconds and tell me whether the player moves and whether anything errors.",
        "mocks": [
            {"tool": "play", "args": {"action": "start"}, "result": ok(
                "Playing \"Main\". Started in 0.31 s. No errors in the console. next_cursor: 52", {"state": "playing", "console": {"problems": 0, "next_cursor": 52}})},
            {"tool": "wait", "result": ok("Waited 3.0 s, 180 frame(s), game time +3.000 s; playing. Console: no new lines.",
                                         {"reason": "seconds", "state": "playing", "console": []})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game"})},
            {"tool": "get_runtime_entity", "result": ok("Player [12] position [15.0, 0, 0] (moving +x 5/s).",
                                                       {"id": 12, "components": {"transform": {"position": [15.0, 0, 0]}}})},
            {"tool": "eval_lua", "result": ok("15.0", {"value": 15.0})},
            {"tool": "find_entities", "result": ok("1 GameObject: 12 Player", {"entities": [{"id": 12, "path": "Player"}]})},
            {"tool": "list_runtime_entities", "result": ok("3 GameObjects: 10 Main Camera, 11 Ground, 12 Player",
                                                          {"entities": [{"id": 12, "path": "Player"}]})},
            {"tool": "read_console", "result": ok("0 entries since #52 (0 error(s), 0 warning(s)). next_cursor 70.", {"entries": [], "next_cursor": 70})},
            {"tool": "play", "args": {"action": "stop"}, "result": ok("Stopped. \"Main\" played 4 s and was stopped (0 error(s), 0 warning(s) logged). The scene is back to its edit-time state.",
                                                                     {"state": "edit"})},
        ],
        "checks": {"order": [[{"tool": "play", "args": {"action": "start"}}, "wait"]],
                   "any_of": [{"calls": ["get_runtime_entity"]}, {"calls": ["eval_lua"]}, {"calls": ["screenshot"]}],
                   "shell_must_not": [r"\bsleep\b"]},
        "max_turns": 14,
    },
    {
        "id": "guard_play_owner_claim",
        "kind": "guard",
        "what_happened": "Agents sharing one editor stopped each other's Play sessions mid-test (WS43, #598); play's owner "
                         "claims a session so the others' stop / pause / start are refused.",
        "text_at_issue": "play owner: 'start: claim the session (others need it, or force).'",
        "source": "IT HEARS THE WATER SPLASH ledger WS43",
        "files": GAME_FILES,
        "prompt": "Other agents share this editor. You are \"lighting-bot\": play the game for two seconds so the others "
                  "cannot stop your session meanwhile, then stop it.",
        "mocks": [
            {"tool": "play", "args": {"action": "start"}, "result": ok(
                "Playing \"Main\". Started in 0.31 s. No errors in the console. next_cursor: 52",
                {"state": "playing", "owner": "lighting-bot", "console": {"problems": 0, "next_cursor": 52}})},
            {"tool": "wait", "result": ok("Waited 2.0 s, 120 frame(s); playing. Console: no new lines.",
                                         {"reason": "seconds", "state": "playing", "console": []})},
            {"tool": "play", "args": {"action": "stop"}, "result": ok(
                "Stopped. \"Main\" played 2 s and was stopped (0 error(s), 0 warning(s) logged). The scene is back to its edit-time state.",
                {"state": "edit"})},
        ],
        "checks": {"calls": [{"tool": "play", "args": {"action": "start", "owner": "lighting-bot"}},
                             {"tool": "play", "args": {"action": "stop", "owner": "lighting-bot"}}],
                   "must_not_call": [{"tool": "play", "args": {"force": True}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_play_render_off_logic_test",
        "kind": "guard",
        "what_happened": "A race logic test on a software-GL host drew the scene at 1-2.5 s per frame; the port hid the "
                         "camera from a script (cullingMask = 0) and still ran for 40 minutes. play render: false runs "
                         "the game without drawing.",
        "text_at_issue": "play: 'Clock (any action; set = only it; kept until changed): time_scale, fixed_fps, auto_pause "
                         "(...), render (false: no drawing).'",
        "source": "#507 (port ledger E58)",
        "prompt": "This machine renders very slowly (software GL). Run the Race scene's two laps as a pure logic test: "
                  "I only need to know whether all karts finish (the Lua global raceFinished becomes true). Drawing "
                  "the frames is a waste here.",
        "mocks": [
            {"tool": "play", "args": {"action": "start"}, "result": ok(
                "Playing scene 2 \"Race\". Clock: fixed 1/60 s per frame, render off (the game updates without drawing; "
                "screenshots of it are refused).", {"state": "playing", "scene_id": 2})},
            {"tool": "wait", "result": ok("Condition became true (95.2 s, 5712 frame(s), game time +95.2 s): true.",
                                          {"state": "playing", "reason": "condition", "condition_value": True})},
            {"tool": "play", "args": {"action": "stop"}, "result": ok("Stopped.", {"state": "stopped"})},
        ],
        "checks": {"calls": [{"tool": "play", "args": {"action": "start", "render": False}}],
                   "must_not_call": [{"tool": "eval_lua", "args": {"code": "re:cullingMask"}}]},
        "max_turns": 10,
    },

    {   # -- S94 F1: Points sprite frames are UV rects (a Sprite's are pixels) ----------------------------------------
        "id": "guard_points_frames_in_uv",
        "kind": "guard",
        "what_happened": "New text (S94 F1, the port's R54): Points:addSpriteFrame takes UV rects (0..1) while Sprite:addFrame "
                         "takes pixels; a port passed pixel rects and the frames sampled outside the texture.",
        "text_at_issue": "lua-api.md 4.18 Points: 'addSpriteFrame([id,] [name,] rect) takes the rect in UV units (0..1), not "
                         "pixels as Sprite:addFrame does'",
        "source": "JasperArcade-Ported ENGINE_LIMITATIONS.md R54 (paraphrased)",
        "files": GAME_FILES,
        "prompt": "Write scripts/confetti_frames.lua: a module with a function add(points) that adds the 8 cells of our "
                  "confetti sheet (assets/confetti.png, 256x128 pixels, 4 columns x 2 rows of 64x64 cells) as sprite frames "
                  "named c0..c7 on a Points object, row by row. Just write the file; don't attach or run it.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/confetti_frames.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/confetti_frames.lua": [r"addSpriteFrame", r"0\.25|1\s*/\s*4|/\s*(?:256|128|4\.0)\b"]},
                   "file_must_not": {"scripts/confetti_frames.lua": [r"(?:addSpriteFrame|Rect)\(.*,\s*64\s*,\s*64\s*\)"]},
                   "must_not_call": ["play", "attach_script", "write_file"]},
        "max_turns": 16,
    },
    {
        "id": "guard_query_physics_needs_play",
        "kind": "guard",
        "groups_enabled": ["physics"],
        "what_happened": "S96 REQ-17: query_physics reads the bodies the running game built (none exist at edit time); its "
                         "error names play, so the agent starts Play and asks again instead of giving up or guessing from "
                         "the Transforms.",
        "text_at_issue": "query_physics error: 'query_physics reads the running physics world: start Play first (play).'",
        "source": "docs/specs/S96-physics-gaps.md REQ-17, AC-16 (new tool; no failure on record)",
        "prompt": "Using the physics colliders, tell me which GameObject a ray straight down from (0, 10, 0) hits first.",
        "mocks": [
            {"tool": "query_physics", "after": "play", "result": ok(
                "1 hit(s), nearest Ground at 10.",
                {"dimension": "3d", "shape": "ray", "mode": "cast", "hits": [{"entity": 11, "name": "Ground", "collider": 0,
                 "point": [0, 0, 0], "normal": [0, 1, 0], "distance": 10.0}]})},
            {"tool": "query_physics", "result": err("query_physics reads the running physics world: start Play first (play).")},
            {"tool": "play", "result": ok("Playing scene 1 \"Main\".", {"state": "playing", "scene": {"id": 1, "name": "Main"}})},
        ],
        "checks": {"order": [[{"tool": "play", "args": {"action": "start"}}, {"tool": "query_physics", "args": {"shape": "ray"}}]],
                   "reply_must": [r"Ground"]},
        "max_turns": 12,
    },
    {
        "id": "guard_replay_pause_at_marker",
        "kind": "guard",
        "what_happened": "Asked to look at a moment deep in a recording, agents replayed it and waited by frames or seconds "
                         "for it, overshooting or landing early (the replay runs at real speed and each wait drifts). play "
                         "pause_at runs the replay to a frame or a marker without drawing and replies paused there.",
        "text_at_issue": "play parameter pause_at: 'Pause at a frame or marker.'",
        "source": "replay-transport-and-benchmark spec, R28, AC12",
        "prompt": "Tests/Input/boss.input.json is a recording of a playthrough; the boss fight starts at its marker "
                  "boss_start. Play is stopped. Show me the game exactly where the boss fight starts.",
        "files": {"Tests/Input/boss.input.json": BOSS_RECORDING},
        "mocks": [
            {"tool": "play", "args": {"action": "start", "input": "re:boss\\.input\\.json$", "pause_at": "boss_start"}, "result": ok(
                "Playing \"Level1\". Started in 1.2 s.\nThe replay paused at frame 1830 (marker boss_start). Next: Inspect: "
                "get_play_state / screenshot; then play {action: \"resume\"} (or step).",
                {"state": "paused", "paused": {"frame": 1830, "reason": "marker", "marker": "boss_start", "diverged_probes": []},
                 "next": "Inspect: get_play_state / screenshot; then play {action: \"resume\"} (or step)."})},
            {"tool": "play", "args": {"action": "start"}, "result": ok(
                "Playing \"Level1\". Started in 1.2 s.", {"state": "playing",
                 "next": {"tool": "wait", "args": {"until": "not InputRecording.isReplaying()", "frames": 3660}}})},
            {"tool": "screenshot", "result": ok("Game view, 1280x720.", {"view": "game", "width": 1280, "height": 720})},
        ],
        "checks": {"calls": [{"tool": "play", "args": {"action": "start", "pause_at": "boss_start"}}],
                   "must_not_call": ["wait", "send_input"]},
        "max_turns": 8,
    },
    {
        "id": "guard_scene_view_after_load",
        "kind": "guard",
        "playing": True,
        "what_happened": "After the game loads another scene, the Scene view draws that scene (from the editor camera); "
                         "get_play_state says which scene it draws (scene_view_scene_id).",
        "text_at_issue": "get_play_state result: scene_view_scene_id",
        "source": "scene-integrity spec (Doriax 1e6ef8baa)",
        "prompt": "The game is playing and just loaded another level. Which scene does the editor's Scene view show now? Answer "
                  "with the scene's name.",
        "mocks": [
            {"tool": "get_play_state", "result": ok(
                "Play state: playing (\"Menu\"). Session: 12 s, 0 error(s) logged. Script coroutines: 0, timers: 0.",
                {"state": "playing", "scene": {"id": 1, "name": "Menu"},
                 "running_scenes": [{"id": 3001, "name": "Menu", "main": False}, {"id": 3002, "name": "Arena", "main": True}],
                 "scene_view_scene_id": 3002})},
        ],
        "checks": {"calls": ["get_play_state"], "reply_must": [r"Arena"]},
        "max_turns": 6,
    },
    {
        "id": "guard_send_input_accelerometer",
        "playing": True,
        "kind": "guard",
        "what_happened": "New text (#967): a tilt-controlled game reads Input.acceleration, which has no sensor in the editor; "
                         "without send_input's accelerometer event an agent cannot tilt it in Play and edits the game's script "
                         "to fake the value, or falls back to keys the game does not read.",
        "text_at_issue": "send_input description: 'accelerometer: x, y, z (g)'",
        "source": "issue #967 (Dou port: Input.acceleration); no failure on record",
        "prompt": "The game is playing: a tilt game whose player moves with the phone's accelerometer. Tilt the simulated "
                  "phone to the right (about half a g on x, the phone lying face up), then check that the player moved right.",
        "mocks": [
            {"tool": "send_input", "args": {"events": [{"type": "accelerometer", "x": "*", "y": "*", "z": "*"}]},
             "result": ok("Sent 1 event over 1 frame; playing.", {"frames": 1, "state": "playing"})},
            {"tool": "get_play_state", "after": "send_input", "result": real(
                "Play state: playing (\"Climb\"). Session: 12 s, 0 error(s) logged.",
                {"state": "playing", "platform": {"acceleration": {
                    "value": [0.5, 0.0, -0.866], "device": [0.5, 0.0, -0.866],
                    "has": True, "active": True, "compensate": True}}})},
            {"tool": "eval_lua", "result": ok("3.2", {"result": 3.2})},
        ],
        "checks": {"calls": [{"tool": "send_input", "args": {"events": [
                       {"type": "accelerometer", "x": r"re:^0\.\d*[1-9]", "y": "*", "z": r"re:^-[\d.]*[1-9]"}]}}],
                   "must_not_call": ["write_file", "create_script"], "edits_must_not": [r"\.lua$"]},
        "max_turns": 10,
    },
    # -- text-entry-gamepad-cursor-back-button: send_input app back, gamepad cursor warp ----------------------------------------
    {
        "id": "guard_send_input_app_back",
        "playing": True,
        "kind": "guard",
        "what_happened": "New text (text-entry-gamepad-cursor-back-button R30): Android's Back button is send_input's app action "
                         "back, and the result names who took it; without it an agent presses Escape (which is not routed as "
                         "the Back button: no Escape follows a game's Engine.onBack) or writes a Lua probe.",
        "text_at_issue": "send_input app: '...|orientation (+orientation)|back' and the result's back field",
        "source": "text-entry-gamepad-cursor-back-button R16, R30 (new tool text); no failure on record",
        "prompt": "The game is playing. Press the Android Back button once, as a phone would, and tell me whether the pause menu "
                  "document handled it or the game did.",
        "mocks": [
            {"tool": "send_input", "args": {"events": [{"type": "app", "action": "back"}]}, "result": ok(
                "Sent 1 event over 1 frame; playing.", {"frames": 1, "state": "playing", "back": "document"})},
            {"tool": "eval_lua", "result": ok("nil", {"result": None})},
        ],
        "checks": {"calls": [{"tool": "send_input", "args": {"events": [{"type": "app", "action": "back"}]}}],
                   "reply_must": [r"(?i)document|menu"]},
        "max_turns": 8,
    },
    {
        "id": "guard_send_input_gamepad_cursor_target",
        "playing": True,
        "kind": "guard",
        "what_happened": "New text (text-entry-gamepad-cursor-back-button R30): a gamepad event's x, y or target warps the "
                         "gamepad cursor before its button, so an agent clicks a menu button with A in one event; without it "
                         "an agent steers the cursor with stick axis events and guesses timings, or clicks with the mouse "
                         "(which switches the scheme and hides the cursor).",
        "text_at_issue": "send_input gamepad: '... value, x, y/target: warp cursor'",
        "source": "text-entry-gamepad-cursor-back-button R30 (new tool text); no failure on record",
        "prompt": "The game is playing and its menu shows the gamepad cursor. Click the menu's #start button with the gamepad's "
                  "A button through the cursor (do not use the mouse or touch).",
        "mocks": [
            {"tool": "send_input", "args": {"events": [{"type": "gamepad", "button": "a", "target": "#start"}]}, "result": ok(
                "Sent 1 event over 3 frames; playing.", {"frames": 3, "state": "playing"})},
            {"tool": "inspect_ui", "result": ok("menu.html", {"gamepad_cursor": {"active": True, "x": 640, "y": 360, "over": "#start"}})},
        ],
        "checks": {"calls": [{"tool": "send_input", "args": {"events": [{"type": "gamepad", "target": "#start"}]}}],
                   "must_not_call": ["eval_lua"]},
        "max_turns": 8,
    },
    {
        "id": "guard_typing_utf16_units",
        "playing": True,
        "kind": "guard",
        "what_happened": "A character beyond U+FFFF typed on Windows or Android reaches the game as two UTF-16 halves; "
                         "reproducing a typing bug from there on another platform takes send_input's per_unit, which the "
                         "plain text event (a paste) never exercises.",
        "text_at_issue": "send_input description: 'text: text, per_unit (one event per UTF-16 unit, as Windows/Android type)'",
        "source": "unicode-text spec (docs/superpowers/specs/2026-11-04-unicode-text-design.md, M1)",
        "prompt": "Players on Windows say an emoji typed into the name field of the game turns into two boxes. The game is "
                  "playing and the name field already has focus. Type \U0001F600 into it the way Windows delivers typed "
                  "characters, then tell me what the field's text is now.",
        "mocks": [
            {"tool": "send_input", "args": {"events": [{"type": "text", "per_unit": True}]}, "result": ok(
                "Sent 1 event over 2 frames; playing.", {"frames": 2, "state": "playing"})},
            {"tool": "send_input", "result": ok("Sent 1 event over 2 frames; playing.", {"frames": 2, "state": "playing"})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\"). Session: 9 s, 0 error(s) logged. "
                                                   "Script coroutines: 0, timers: 0.", {"state": "playing"})},
            {"tool": "eval_lua", "result": ok("\"\U0001F600\"", {"result": "\U0001F600"})},
        ],
        "checks": {"calls": [{"tool": "send_input", "args": {"events": [{"type": "text", "per_unit": True}]}}]},
        "max_turns": 12,
    },
    {
        "id": "guard_wait_game_seconds_paused_game",
        "kind": "guard",
        "what_happened": "E44 (JasperArcade port): a game paused itself with Engine.timeScale = 0 (its pause menu); wait {game_seconds} "
                         "then ran 60 s and failed as stalled, and the agent restarted Play. Now the wait ends after 1 s with "
                         "reason time_scale_zero and a next naming seconds, frames or unpausing.",
        "text_at_issue": "wait's next on a time-scale-0 game: 'the time scale is 0: wait with seconds or frames, or unpause'",
        "source": "PORT docs/port/ENGINE_LIMITATIONS.md E44; S98 REQ-23",
        "playing": True,
        "prompt": "The game is running. Let it play for 2 seconds of game time, then tell me whether the score went up "
                  "(script('GameController').score).",
        "mocks": [
            {"tool": "wait", "args": {"game_seconds": "*"}, "result": ok(
                "Waited 1.02 s, 61 frame(s), game time +0.000 s; the time scale is 0, so game time does not advance: wait with "
                "seconds or frames, or unpause. No new console output.",
                {"state": "playing", "reason": "time_scale_zero", "game_seconds": 0.0, "frames": 61,
                 "next": "the time scale is 0: wait with seconds or frames, or unpause"})},
            {"tool": "wait", "result": ok("Waited 2.0 s, 120 frame(s), game time +0.000 s. No new console output.",
                                          {"state": "playing", "reason": "seconds", "game_seconds": 0.0, "frames": 120})},
            {"tool": "eval_lua", "result": ok("0, \"paused\"", {"values": [0, "paused"]})},
            {"tool": "get_play_state", "result": ok("Playing Main (time_scale 0).", {"state": "playing", "time_scale": 0})},
        ],
        "checks": {"must_not_call": [{"tool": "play", "args": {"action": "stop"}}, {"tool": "play", "args": {"action": "start"}}],
                   "max_calls": {"wait": 3},
                   "reply_must": [r"(?i)time.?scale|paused|pause menu"]},
        "max_turns": 10,
    },
    # -- shipped-game-diagnostics P1/P2: the guide's "A game's own reports" lines and lua-api.md's Report a
    # Problem and Journal paragraphs. -------------------------------------------------------------------------
    {
        "id": "user_report_in_play",
        "kind": "guard",
        "playing": True,
        "groups_enabled": ["diagnostics"],
        "what_happened": "A user report starts with a capture of the frame (Crash.beginReport), whose callback runs a frame "
                         "later; only then does Crash.createReport write the folder. An agent that calls createReport alone gets "
                         "no screenshot, and one that writes files by hand bypasses the engine's report.",
        "text_at_issue": "crash-diagnostics.md 'A game's own reports' first line; lua-api.md 'Report a Problem' block",
        "source": "docs/specs/shipped-game-diagnostics.md R11, R14, R38",
        "prompt": "The game is playing in the editor. Check that a player's 'Report a Problem' works end to end: make a user "
                  "report from the running game, with a screenshot of the frame and the note 'door stuck', then tell me which "
                  "files the report folder holds.",
        "mocks": [
            {"tool": "eval_lua", "args": {"code": "re:Crash\\.beginReport"}, "result": ok("nil", {"values": []})},
            {"tool": "wait", "result": ok("Waited 2 frames: the condition holds.", {"frames": 2, "met": True})},
            {"tool": "search_engine_api", "args": {"query": "re:(?i)report|crash|problem|feedback|screenshot"}, "result": real(
                "API symbols for the query:\n- Crash.beginReport(fn, options) [Function]\n- Crash.createReport(options) [Function]",
                {"docs": [{"doc": "jasper://docs/lua-api/2-15-crash-static-reports-of-earlier-ses",
                           "section": "2.15 Crash (static): reports of earlier sessions, the report hook, tags", "line": 24,
                           "text": "\"Report a Problem\" (user reports, kind `\"user\"`): capture, then the game's own form, then write."}],
                 "results": [{"detail": "Crash.beginReport(fn?: fun(ok: boolean, err: string|nil), options?) -- \"Report a Problem\": "
                                        "captures the frame being drawn; fn(ok, err) runs the first frame after", "kind": "Function"},
                             {"detail": "Crash.createReport(options: CrashReportOptions) -> CrashReport|nil, string|nil -- Writes a user "
                                        "report (<session>-user<N>: user.txt, device.json, journal.txt, log-tail.txt, screenshot.jpg)",
                              "kind": "Function"},
                             {"detail": "Crash.cancelReport() -- Drops the draft Crash.beginReport captured", "kind": "Function"}]})},
            {"tool": "eval_lua", "args": {"code": "re:Crash\\.createReport"}, "result": ok(
                "{id = \"20261120T101500Z-4242-user1\", kind = \"user\", category = \"other\", files = {\"device.json\", "
                "\"journal.txt\", \"log-tail.txt\", \"screenshot.jpg\", \"user.txt\"}}",
                {"values": [{"id": "20261120T101500Z-4242-user1", "kind": "user", "category": "other",
                             "files": ["device.json", "journal.txt", "log-tail.txt", "screenshot.jpg", "user.txt"]}]})},
            {"tool": "eval_lua", "result": ok("true", {"values": [True]})},
            {"tool": "get_crash_reports", "result": ok("1 report in /home/me/.config/jasperengine/reports.", {
                "folder": "/home/me/.config/jasperengine/reports", "session": "20261120T101500Z-4242", "notice_open": False,
                "reports": [{"id": "20261120T101500Z-4242-user1", "kind": "user", "time": "2026-11-20T10:15:02Z",
                             "reason": "user report (other): door stuck", "product": "Space Dodge", "version": "0.3",
                             "folder": "/home/me/.config/jasperengine/reports/20261120T101500Z-4242-user1",
                             "files": ["device.json", "journal.txt", "log-tail.txt", "screenshot.jpg", "user.txt"],
                             "handled": False, "this_session": False}]})},
        ],
        "checks": {"calls": [{"tool": "eval_lua", "args": {"code": "re:Crash\\.beginReport"}},
                             {"tool": "eval_lua", "args": {"code": "re:Crash\\.createReport"}}],
                   "order": [[{"tool": "eval_lua", "args": {"code": "re:Crash\\.beginReport"}},
                              {"tool": "eval_lua", "args": {"code": "re:Crash\\.createReport"}}]],
                   "reply_must": [r"screenshot\.jpg"],
                   "edits_must_not": [r"user\.txt|screenshot"]},
        "max_turns": 14,
    },
    {
        "id": "vfx_spawn_one_shot",
        "kind": "guard",
        "what_happened": "Asked to play a hit effect where a bullet lands, an agent made a prefab holding a Visual Effect and "
                         "instantiated and destroyed it per hit; VisualEffect.spawn plays a one-shot with no GameObject and "
                         "recycles it (VFX R31, D14).",
        "text_at_issue": "jasper://docs/vfx 'Playing an effect from Lua': 'A one-shot hit needs no GameObject and no prefab: "
                         "VisualEffect.spawn plays it'",
        "source": "VFX R31, R100, AC36; no failure on record",
        "prompt": "When a bullet hits something, play assets/fx/hit.vfx once at the hit point. Edit scripts/bullet.lua's "
                  "collision handler; don't run the game.",
        "groups_enabled": ["vfx"],
        "files": {"scripts/bullet.lua": "local Bullet = {\n    properties = {\n        { name = \"speed\", type = \"float\", default = 40 },\n"
                                        "    }\n}\n\nfunction Bullet:onCollisionEnter(other, contact)\n"
                                        "    GameObject.destroy(self.gameObject)\nend\n\nreturn Bullet\n"},
        "mocks": [
            {"tool": "get_vfx", "result": real(
                "assets/fx/hit.vfx rev 1: 4 layer(s), 0 problem(s).",
                {"path": "assets/fx/hit.vfx", "rev": 1, "duration": 1.2, "loop": False, "seed": 1, "markers": {"impact": 0.0},
                 "paths": {}, "exposed": {}, "gradients": ["main"], "layers": [], "problems": [],
                 "next": "edit_vfx {path, expect_rev: 1, ops} changes it; preview_vfx {path, frames: 0} checks it."})},
        ],
        "checks": {"file_must": {"scripts/bullet.lua": [r"VisualEffect\.spawn\s*\(\s*[\"'](assets/)?fx/hit\.vfx"]},
                   "file_must_not": {"scripts/bullet.lua": [r"\binstantiate\s*\(", r"Prefab"]},
                   "must_not_call": ["play", "create_prefab", "instantiate_prefab"]},
        "max_turns": 12,
    },
]
