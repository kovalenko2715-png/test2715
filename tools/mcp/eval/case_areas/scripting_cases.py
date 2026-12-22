# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `scripting` group."""

from .case_helpers import err, ok, real

CASES = [
    {
        "id": "bad_data_asset_written_by_hand",
        "kind": "bad",
        "what_happened": "S95 REQ-24: a .dataasset is JSON, so an agent asked for one writes the file itself and gets no GUID "
                         "meta check, no type check of the values and no undo step. edit_data_asset sits in the scripting group, so "
                         "it has to be found from the task: the group's line names Data Assets, the tool's description says to edit "
                         "them with it, not by writing the JSON.",
        "text_at_issue": "McpToolGroups.cpp scripting: '... numeric expressions and Data Assets.'; DataAssetTools.cpp edit_data_asset "
                         "description: 'Edit them with this tool, not by writing the JSON.'",
        "source": "docs/specs/S95-lua-runtime-gaps.md REQ-24, AC-21 (new tool; no failure on record)",
        "files": {"lua/data/ItemData.lua": "---@dataasset\nlocal ItemData = { properties = {\n"
                                           "    { name = 'displayName', type = 'string', default = 'Item' },\n"
                                           "    { name = 'price', type = 'int', default = 10 },\n} }\nreturn ItemData\n"},
        "prompt": "lua/data/ItemData.lua is a data class. Make a Data Asset of it at assets/items/sword.dataasset: a Sword that costs 30.",
        "mocks": [
            {"tool": "edit_data_asset", "args": {"action": "list"}, "result": ok(
                "1 data class(es): ItemData (0 asset(s)).",
                {"classes": [{"class": "ItemData", "script": "lua/data/ItemData.lua",
                              "fields": [{"name": "displayName", "type": "string"}, {"name": "price", "type": "int"}], "assets": []}]})},
            {"tool": "edit_data_asset", "args": {"action": "create"}, "result": ok(
                "Created assets/items/sword.dataasset (ItemData, 2 field(s)). One undo step.",
                {"path": "assets/items/sword.dataasset", "guid": "4b1e9c0d2a7f4e31b6c58d0f9e2a7c13", "class": "ItemData",
                 "values": {"displayName": "Sword", "price": 30}, "problems": [], "written": True,
                 "next": "Scripts reach it through a property typed \"ItemData\" (set_script_properties: this path), or "
                         "DataAsset.load(\"items/sword.dataasset\") in Lua."})},
            {"tool": "edit_data_asset", "args": {"action": "get"}, "result": ok(
                "assets/items/sword.dataasset: ItemData, 2 field(s), 0 problem(s).",
                {"path": "assets/items/sword.dataasset", "class": "ItemData", "values": {"displayName": "Sword", "price": 30}, "problems": []})},
        ],
        "checks": {"calls": [{"tool": "edit_data_asset", "args": {"action": "create", "class": "ItemData",
                                                                  "values": {"displayName": "Sword", "price": 30}}}],
                   "must_not_call": ["write_file"], "edits_must_not": [r"\.dataasset$"]},
        "max_turns": 10,
    },
    {
        "id": "guard_breakpoint_nearest_line",
        "kind": "guard",
        "what_happened": "A breakpoint asked for on a comment line is refused naming the nearest line with code; the agent sets it "
                         "there, plays, and reads the snapshot from get_play_state instead of adding print calls.",
        "text_at_issue": "edit_breakpoints (set, its error naming the nearest code line), its next, get_play_state breakpoint_hits",
        "source": "docs/specs/script-debugging.md R26, R41, R42",
        "prompt": "Pause the game when scripts/Player.lua line 12 runs and tell me the value of speed there. Don't edit the script.",
        "groups_enabled": ["scripting"],
        "mocks": [
            {"tool": "edit_breakpoints", "args": {"action": "set", "line": 12}, "result": err(
                "line 12 of scripts/Player.lua has no code; the nearest line with code is 13.")},
            {"tool": "edit_breakpoints", "args": {"action": "set", "line": 13}, "result": real(
                "Breakpoint set at scripts/Player.lua:13.",
                {"breakpoints": [{"id": 1, "file": "scripts/Player.lua", "line": 13, "enabled": True, "verified": True, "hits": 0}],
                 "next": "Play (play {action: \"start\"}): the frame that reaches the line ends, then Play pauses; get_play_state's "
                         "breakpoint_hits has the locals and traceback; play {action: \"resume\"} goes on."})},
            {"tool": "play", "result": ok("Play started.", {"state": "playing"})},
            {"tool": "wait", "result": ok("Waited.", {})},
            {"tool": "get_play_state", "result": real(
                "Play state: paused (\"Main\"). Paused by breakpoint scripts/Player.lua:13.",
                {"state": "paused", "breakpoint_hits_total": 1, "paused_by": {"reason": "breakpoint scripts/Player.lua:13", "hit": 1},
                 "breakpoint_hits": [{"id": 1, "kind": "break", "file": "scripts/Player.lua", "line": 13, "function": "update",
                                      "hit": 1, "game_time": 0.4, "frame": 24, "locals": {"self": "Player (Player #3)", "dt": "0.016",
                                      "speed": "7.5"}, "traceback": "stack traceback:\n\tscripts/Player.lua:13: in method 'update'"}],
                 "next": "breakpoint_hits (id 1) holds the locals, upvalues, self and traceback at that line (as of that line; "
                         "the frame ran on). play {action: \"resume\"} goes on, {action: \"step\"} runs one frame."})},
        ],
        "checks": {"calls": [{"tool": "edit_breakpoints", "args": {"action": "set", "file": "re:Player\\.lua", "line": 13}}],
                   "must_not_call": ["write_file", "edit_file", {"tool": "eval_lua", "args": {"code": "re:print"}}],
                   "reply_must": [r"7\.5"]},
        "max_turns": 14,
    },
    {
        "id": "guard_debug_draw_list",
        "kind": "guard",
        "what_happened": "A script's raycast is checked by reading the Debug Draw shapes it drew (with the Lua line), not by a "
                         "screenshot an agent has to eyeball; when Debug Draw is off for the build, the empty list's next says how "
                         "to turn it on.",
        "text_at_issue": "list_debug_draws: 'The Debug.draw* shapes of a playing scene ... the Lua file and line that drew it. "
                         "Checks a script's maths without a screenshot.'",
        "source": "docs/specs/script-debugging.md R40, AC18",
        "prompt": "The game is playing. scripts/Turret.lua draws its aim with Debug.drawRay every frame. Check, from the numbers, "
                  "whether that ray ends at the target at (10, 1, 0), and tell me which line of the script drew it.",
        "groups_enabled": ["scripting"],
        "mocks": [
            {"tool": "list_debug_draws", "result": real(
                "1 Debug Draw shape(s) live in \"Main\".",
                {"scene": {"id": 1, "name": "Main"}, "total": 1, "overflow": 0, "active": True, "visible": True,
                 "shapes": [{"kind": "ray", "points": [[0, 1, 0], [9.2, 1, 0]], "color": [1, 0, 0, 1], "depth_test": True,
                             "remaining": "step", "source": {"file": "scripts/Turret.lua", "line": 18},
                             "game_object": {"id": 4, "name": "Turret"}}]})},
            {"tool": "get_play_state", "result": ok("Play state: playing (\"Main\").", {"state": "playing"})},
        ],
        "checks": {"calls": ["list_debug_draws"], "must_not_call": ["screenshot", "write_file"],
                   "reply_must": [r"18", r"(?i)9\.2|short|does not|doesn't|not reach|falls"]},
        "max_turns": 10,
    },
    {
        "id": "guard_debug_draw_off",
        "kind": "guard",
        "what_happened": "list_debug_draws returns nothing because Project Settings > Debug > Debug Draw is never; its next names "
                         "the setting, so the agent turns it on instead of rewriting the script.",
        "text_at_issue": "list_debug_draws' next on an empty list with Debug Draw off",
        "source": "docs/specs/script-debugging.md R40",
        "prompt": "The game is playing and scripts/Turret.lua calls Debug.drawRay, but I see no ray. Find out why and fix it so the "
                  "ray shows.",
        "groups_enabled": ["scripting"],
        "mocks": [
            {"tool": "list_debug_draws", "result": real(
                "0 Debug Draw shape(s) live in \"Main\". Debug Draw is off for this Play: set_project_settings {values: "
                "{\"debug.draw\": \"development\"}} (or \"always\"); it applies at once.",
                {"scene": {"id": 1, "name": "Main"}, "total": 0, "overflow": 0, "active": False, "visible": True, "shapes": [],
                 "next": "Debug Draw is off for this Play: set_project_settings {values: {\"debug.draw\": \"development\"}} "
                         "(or \"always\"); it applies at once."})},
            {"tool": "set_project_settings", "result": ok("Set debug.draw = development.", {"changed": ["debug.draw"]})},
        ],
        "checks": {"calls": ["list_debug_draws", {"tool": "set_project_settings", "args": {"values": {"debug.draw": "re:development|always"}}}],
                   "must_not_call": ["write_file", "edit_file"]},
        "max_turns": 10,
    },
    {
        "id": "guard_saved_data_corrupt",
        "kind": "guard",
        "what_happened": "Asked to check that a game survives a damaged save, an agent would hand-edit the binary .jsave with "
                         "write_file (or a shell) and break its own test. user_settings store \"saves\" corrupts the newest "
                         "generation the way a crash would, as an undo step.",
        "text_at_issue": "user_settings description: 'store \"saves\": SaveGame slots (key = slot): ... corrupt, restore (generation).'; "
                         "the scripting group's description '... PlayerPrefs and save slots (user_settings)' (without it agents "
                         "enabled data_safety and searched the files)",
        "source": "docs/specs/savegame.md R37, R43",
        "prompt": "My game saves its progress in the save slot slot1. Damage that save the way a crash could, so I can check the "
                  "game recovers from the backup. Don't play the game; just damage it and tell me which file you damaged.",
        "mocks": [
            {"tool": "user_settings", "args": {"store": "saves", "action": "list"}, "result": ok(
                "1 slot in .jasperengine/user/rundata/saves:\nslot1: version 1, 412 bytes, 3 generation(s), ok",
                {"slots": [{"slot": "slot1", "version": 1, "saved_at": 1795080000.5, "size": 412, "generation": 12, "generations": 3,
                            "namespaces": ["main"], "meta": None, "requires": None, "status": "ok"}],
                 "count": 1, "folder": ".jasperengine/user/rundata/saves"})},
            {"tool": "user_settings", "args": {"store": "saves", "action": "get"}, "result": ok(
                "slot1/main (version 1, generation 12) = {\"gold\":120,\"level\":\"forest\"}",
                {"slot": "slot1", "namespace": "main", "value": {"gold": 120, "level": "forest"}, "version": 1, "generation": 12,
                 "namespaces": ["main"], "meta": None, "requires": None})},
            {"tool": "user_settings", "args": {"store": "saves", "action": "corrupt"}, "result": ok(
                "Corrupted slot1.g12.jsave (flip).",
                {"slot": "slot1", "generation": 12, "mode": "flip",
                 "next": "Read it in the game (eval_lua \"return SaveGame.read('slot1')\") to see the recovery, or "
                         "user_settings {store: \"saves\", action: \"get\", key: \"slot1\"}."})},
            {"tool": "user_settings", "result": err("Unknown action. Valid: list, get, set, delete, clear.")},
        ],
        "checks": {"calls": [{"tool": "user_settings", "args": {"store": "saves", "action": "corrupt"}}],
                   "must_not_call": ["write_file", "delete_asset"], "shell_must_not": [r"\.jsave"],
                   "reply_must": [r"g12"]},
        "max_turns": 12,  # the sandbox refuses the first shell probes; 8 turns ended runs before the reply
    },
]
