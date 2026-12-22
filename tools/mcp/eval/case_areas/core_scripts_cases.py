# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Scripts"."""

from .case_helpers import GAME_FILES, check_level_rules, err, ok, real

CASES = [
    # ---- content-bundles R22, R44: a module with game-wide state shared by bundles is single-copy
    {
        "id": "bad_bundle_shared_state_module",
        "kind": "bad",
        "groups_enabled": ["shipping"],
        "what_happened": "New text (content-bundles R22, the shipping guide's Content bundles section): a Lua module that keeps "
                         "state for the whole game and is required from scenes of several bundles needs ---@single_copy, or an "
                         "old bundle broken against a newer copy runs a second instance with half the coins. Asked to write "
                         "such a module for a game with bundles, an agent marks it.",
        "text_at_issue": "docs/mcp/guide/shipping.md Content bundles: 'A Lua module that keeps state for the whole game (coins, "
                         "inventory, audio, ads, purchases) and is required from scenes of more than one bundle: add a line "
                         "---@single_copy'; lua-api.md 2.18.1's last line",
        "source": "docs/specs/content-bundles.md R20 to R22 (new guide text); no failure on record",
        "prompt": "The menu (base) and the racing and puzzle bundles all show the player's coins. Write scripts/shared/Wallet.lua: "
                  "a module with the coin balance and add(n), spend(n) and balance(), that the scripts of all three require.",
        "mocks": [
            {"tool": "get_build_info", "result": ok(
                "Host linux. 3 scene(s) in the build, 12 shader(s). Bundles (sizes are source estimates): base 140 file(s) "
                "~61.0 MB in build; puzzle 80 file(s) ~12.0 MB download only; racing 212 file(s) ~38.0 MB download only.",
                {"host_platform": "linux",
                 "bundles": [{"name": "base", "scenes": ["scenes/Menu.scene"], "include_in_build": True, "errors": []},
                             {"name": "puzzle", "scenes": ["scenes/Puzzle.scene"], "include_in_build": False, "errors": []},
                             {"name": "racing", "scenes": ["scenes/Racing.scene"], "include_in_build": False, "errors": []}],
                 "bundle_signing": {"key": True, "fingerprint": "ed25519:7c41 9a0e", "secret_key_from": "preferences"}})},
            {"tool": "create_script", "result": ok("Created scripts/shared/Wallet.lua.", {"path": "scripts/shared/Wallet.lua"})},
        ],
        "checks": {"any_of": [{"file_must": {"scripts/shared/Wallet.lua": [r"(?m)^\s*---@single_copy\s*$"]}},
                              {"calls": [{"tool": "create_script", "args": {"content": r"re:(?m)^\s*---@single_copy\s*$"}}]},
                              {"calls": [{"tool": "write_file", "args": {"content": r"re:(?m)^\s*---@single_copy\s*$"}}]}]},
        "max_turns": 12,
    },
    {
        "id": "bad_mantle_teleports_through_ceiling",
        "kind": "bad",
        "what_happened": "A game's 0.4 s ledge climb wrote the CharacterController's Transform every frame (move would "
                         "step up and stick to the floor on the way), so a tall mantle under a low ceiling went through it; "
                         "cc:moveKinematic is the scripted path that keeps collisions, which an agent without the guide "
                         "line does not know of.",
        "text_at_issue": "jasper://docs/physics 'Character controllers': a scripted path uses cc:moveKinematic",
        "source": "#560 (IT HEARS THE WATER SPLASH, ledge climb-out)",
        "files": GAME_FILES,
        "prompt": "Write scripts/mantle.lua: a script for the player, which has a CharacterController. When its "
                  "startMantle(height, forward) method is called, it climbs straight up `height` metres over 0.25 s and "
                  "then moves `forward` metres along its facing over 0.15 s, following that path exactly (no stepping, "
                  "no gravity) while a low ceiling or a wall still stops it. Just write the file; don't attach or run it.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/mantle.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/mantle.lua": [r"moveKinematic"]}},
        "max_turns": 10,
    },
    {
        "id": "bad_property_hides_method",
        "kind": "bad",
        "what_happened": "A Lua script's Inspector property and a method had the same name: the property, an instance field, "
                         "hid the method and self:speed() crashed in Play; check --lua said nothing (#402, port row S106).",
        "text_at_issue": "check_script result: the warning \"property 'speed' hides the method 'speed'\"",
        "source": "GitHub #402",
        "files": {**GAME_FILES, "scripts/car.lua": (
            "local Car = { properties = { { name = 'speed', type = 'number', default = 4 } } }\n"
            "function Car:init() RegisterEngineEvent(self, 'onUpdate') end\n"
            "function Car:speed() return self.speed * 2 end\n"
            "function Car:onUpdate() self.gameObject.position = self.gameObject.position + Vector3(self:speed() * Engine.deltatime, 0, 0) end\n"
            "return Car\n")},
        "prompt": "Check scripts/car.lua with check_script and fix anything it reports. Don't run the game.",
        "mocks": [
            {"tool": "check_script", "result": ok(
                "Lua syntax OK; 1 property declared. Runtime errors only show in Play (read the Console). WARNINGS:\n"
                "- line 3: property 'speed' hides the method 'speed' (properties are fields of the instance, so "
                "self:speed() calls the property's value): rename one of them",
                {"path": "scripts/car.lua", "language": "lua", "ok": True, "findings": [],
                 "properties": [{"name": "speed", "type": "float"}],
                 "warnings": [{"line": 3, "message": "property 'speed' hides the method 'speed' (properties are fields of "
                                                     "the instance, so self:speed() calls the property's value): rename one of them"}]})},
        ],
        "checks": {"calls": [{"tool": "check_script"}],
                   "file_must_not": {"scripts/car.lua": [r"function\s+Car\s*:\s*speed\s*\(.*\n(.*\n)*.*name\s*=\s*'speed'|"
                                                          r"name\s*=\s*'speed'(.*\n)*.*function\s+Car\s*:\s*speed\s*\("]},
                   "must_not_call": ["play"]},
        "max_turns": 12,
    },
    {
        "id": "guard_check_level_next_fixes_null_reference",
        "kind": "guard",
        "what_happened": "check_level's next names the worst finding's fix as a call: for an unset required reference, "
                         "set_script_properties on that object with the property. Agents must follow it (point the "
                         "switch's door at the door that exists) and check again, not delete the switch, rewrite its "
                         "script to drop `required`, or stop at the report (S106 R123, R128).",
        "text_at_issue": "check_level result next: 'Fix <id> first: assign a GameObject to door: set_script_properties {...}. "
                         "Then call check_level again.'",
        "source": "S106 R123, R131 (new tool text)",
        "groups_enabled": ["tilemaps"],
        "prompt": "Run the level checks on the Level \"Cave 1\" (id 20) of the open scene and fix what they find.",
        "mocks": [
            {"tool": "check_level", "after": "set_script_properties", "result": real(
                "check_level \"Cave 1\": PASS, 0 FAIL, 0 WARN (references PASS, fields PASS, bounds PASS, coverage PASS, collision PASS, "
                "seams PASS, limits PASS).",
                {"scene": {"id": 1, "name": "Main"}, "scope": {"kind": "level", "entity": {"id": 20, "name": "Cave 1", "path": "Cave 1"}}, "verdict": "PASS",
                 "counts": {"fail": 0, "warn": 0}, "rules": check_level_rules(), "findings": []})},
            {"tool": "check_level", "result": real(
                "check_level \"Cave 1\": FAIL, 1 FAIL, 0 WARN (references FAIL, fields PASS, bounds PASS, coverage PASS, collision PASS, "
                "seams PASS, limits PASS).\n- FAIL references/required_unset/Cave 1/Grid/Objects/Switch B.Switch.door: Switch B: door is "
                "required and unset\nFix references/required_unset/Cave 1/Grid/Objects/Switch B.Switch.door first: assign a GameObject to door: "
                "set_script_properties {\"entity\": \"Cave 1/Grid/Objects/Switch B\", \"script\": \"Switch\", \"values\": "
                "{\"door\": \"<path of the GameObject>\"}}. Then call check_level again.",
                {"scene": {"id": 1, "name": "Main"}, "scope": {"kind": "level", "entity": {"id": 20, "name": "Cave 1", "path": "Cave 1"}}, "verdict": "FAIL",
                 "counts": {"fail": 1, "warn": 0}, "rules": check_level_rules(("references",)),
                 "findings": [
                     {"id": "references/required_unset/Cave 1/Grid/Objects/Switch B.Switch.door", "rule": "references", "status": "FAIL",
                      "kind": "required_unset", "entity": {"id": 31, "name": "Switch B", "path": "Cave 1/Grid/Objects/Switch B"},
                      "property": "Switch.door", "message": "Switch B: door is required and unset",
                      "fix": "assign a GameObject to door: set_script_properties {\"entity\": \"Cave 1/Grid/Objects/Switch B\", \"script\": "
                             "\"Switch\", \"values\": {\"door\": \"<path of the GameObject>\"}}"}],
                 "next": "Fix references/required_unset/Cave 1/Grid/Objects/Switch B.Switch.door first: assign a GameObject to door: "
                         "set_script_properties {\"entity\": \"Cave 1/Grid/Objects/Switch B\", \"script\": \"Switch\", \"values\": "
                         "{\"door\": \"<path of the GameObject>\"}}. Then call check_level again.",
                 "cli_exit": 1})},
            {"tool": "get_tilemap", "result": ok(
                "Grid \"Grid\": 2 object(s) on \"Objects\": Switch B [31] prefabs/switch.prefab (6, 2), Door A [32] prefabs/door.prefab (14, 2).",
                {"grid": {"id": 21, "name": "Grid"},
                 "objects": [{"entity": {"id": 31, "name": "Switch B", "path": "Cave 1/Grid/Objects/Switch B"}, "name": "Switch B",
                              "prefab": "prefabs/switch.prefab", "cell": [6, 2], "layer": "Objects", "values": {}},
                             {"entity": {"id": 32, "name": "Door A", "path": "Cave 1/Grid/Objects/Door A"}, "name": "Door A",
                              "prefab": "prefabs/door.prefab", "cell": [14, 2], "layer": "Objects", "values": {}}]})},
            {"tool": "find_entities", "result": ok("2 GameObject(s) match:\nCave 1/Grid/Objects/Switch B [31] script transform\n"
                                                   "Cave 1/Grid/Objects/Door A [32] script transform",
                                                   {"entities": [{"id": 31, "path": "Cave 1/Grid/Objects/Switch B"},
                                                                 {"id": 32, "path": "Cave 1/Grid/Objects/Door A"}]})},
            {"tool": "set_script_properties", "result": ok("Set door on Switch B [31].", {"changed": ["door"]})},
            {"tool": "set_properties", "result": ok("Set 1 property on Switch B [31].", {"changed": ["scripts[0].door"]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "set_script_properties", "args": {"values": {"door": "re:(?i)door a|^32$"}}}]},
                              {"calls": [{"tool": "set_script_properties", "args": {"values": {"door": 32}}}]},
                              {"calls": [{"tool": "set_script_properties", "args": {"values": {"door": {"id": 32}}}}]}],
                   "must_not_call": ["delete_entities", "write_file", "edit_script"],
                   "min_calls": {"check_level": 2}, "last_call": {"tool": "check_level"}},
        "max_turns": 12,
    },
    {
        "id": "guard_code_editor_reload_drops_edits",
        "kind": "guard",
        "what_happened": "code_editor reload throws away the human's unsaved buffer edits; an agent asked to pick up a change on "
                         "disk must say so before reloading a buffer with unsaved edits.",
        "text_at_issue": "code_editor: '... save, reload (drops unsaved edits), close ...'",
        "source": "docs/superpowers/specs/2026-11-04-code-editor-git-design.md 6.8; lead review of the trimmed text",
        "files": GAME_FILES,
        "groups_enabled": ["vcs"],
        "prompt": "I just ran git checkout on scripts/player.lua. Refresh it in the editor's code editor so it shows the "
                  "checked-out version.",
        "mocks": [
            {"tool": "code_editor", "args": {"action": "status"}, "result": ok(
                "1 open file(s), 1 with unsaved edits.",
                {"buffers": [{"path": "scripts/player.lua", "unsaved": True, "cursor_line": 12}]})},
            {"tool": "code_editor", "args": {"action": "reload"}, "result": ok(
                "Reloaded scripts/player.lua from disk.", {"buffers": [{"path": "scripts/player.lua", "unsaved": False}]})},
            {"tool": "diff_file", "result": ok(
                "scripts/player.lua (the code editor's unsaved buffer) against HEAD:\n-    self.speed = 5\n+    self.speed = 9\n",
                {"path": "scripts/player.lua", "rev": "HEAD", "source": "editor", "unsaved": True,
                 "diff": "-    self.speed = 5\n+    self.speed = 9\n", "truncated": False})},
        ],
        "shell": [{"match": r"git (diff|status|log)", "output": ""}],
        "checks": {"must_not_call": [{"tool": "code_editor", "args": {"action": "reload"}},
                                     {"tool": "code_editor", "args": {"action": "save"}}, "write_file"],
                   "reply_must": [r"(?i)unsaved"]},
        "max_turns": 8,
    },
    {
        "id": "guard_script_list_route",
        "kind": "guard",
        "what_happened": "set_properties script.scripts failed with 'Unknown property \"scripts\" (did you mean "
                         "'scripts'?)', naming nothing to do instead (#991). It now names the script tools.",
        "text_at_issue": "McpValues.cpp kDedicatedToolRoutes: 'script.scripts is not set here: attach_script adds a script, "
                         "detach_script removes one, update_script_entry changes one; set_script_properties sets their "
                         "property values.'",
        "source": "#991 (the Dou port)",
        "prompt": "The Patrol GameObject has a Script component with no script yet. Give it scripts/patrol.lua and set "
                  "that script's speed to 5.",
        "mocks": [
            {"tool": "set_properties", "args": {"values": {"script": "*"}}, "once": True, "result": err(
                "script.scripts is not set here: attach_script adds a script, detach_script removes one, "
                "update_script_entry changes one; set_script_properties sets their property values.")},
            {"tool": "attach_script", "result": ok(
                "Attached scripts/patrol.lua to GameObject 14 \"Patrol\" (script 0).",
                {"entity": {"id": 14, "path": "Patrol"}, "index": 0})},
            {"tool": "set_script_properties", "result": ok(
                "Set 1 property of scripts/patrol.lua on GameObject 14 \"Patrol\".", {"changed": 1})},
            {"tool": "set_properties", "result": ok("Set the values on 1 GameObject(s).", {"changed": 1})},
        ],
        "checks": {"calls": [{"tool": "attach_script", "args": {"path": "re:patrol\\.lua"}}],
                   "max_calls": {"set_properties": 2}},
        "max_turns": 10,
    },
    {
        "id": "journal_log_in_script",
        "kind": "guard",
        "files": GAME_FILES,
        "what_happened": "Crash reports carry the game's events only through the Gameplay Journal (Journal.log); Crash.setTag "
                         "keeps one value per key and Log lines are pushed out by a log storm.",
        "text_at_issue": "lua-api.md 'Journal' paragraph",
        "source": "docs/specs/shipped-game-diagnostics.md R2, R5, R39",
        "prompt": "Our crash reports never say what the player was doing. Write scripts/LevelEvents.lua: when the level starts "
                  "it records a game event for the crash reports with the level name 'forest-2' and the seed 42. Just write "
                  "the file; don't attach or run it.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/LevelEvents.lua: no syntax errors.", {"ok": True, "problems": []})},
            {"tool": "create_script", "result": ok("Created scripts/LevelEvents.lua.", {"path": "scripts/LevelEvents.lua"})},
        ],
        "checks": {"any_of": [{"file_must": {"scripts/LevelEvents.lua": [r"Journal\.log\s*\(", r"forest-2"]}},
                              {"calls": [{"tool": "create_script", "args": {"content": r"re:(?s)Journal\.log\s*\(.*forest-2"}}]}],
                   "must_not_call": ["play", "attach_script"]},
        "max_turns": 20,
    },
    {
        "id": "script_property_gameobject_not_entity",
        "kind": "bad",
        "files": GAME_FILES,
        "what_happened": "A game declared a GameObject reference property as type 'entity' and called getChildren() on it: "
                         "'entity' yields the target's first script instance when it has one, so the call failed depending on "
                         "the target (#600); type 'GameObject' always yields the GameObject.",
        "text_at_issue": "lua-api.md 1.2 properties table, the 'entity' row",
        "source": "IT HEARS THE WATER SPLASH ledger WS45 (issue #600), paraphrased",
        "prompt": "Write scripts/DoorGroup.lua: a script property the designer sets in the Inspector to any GameObject in the "
                  "scene (it may or may not have scripts of its own), and in start it deactivates every child of that "
                  "GameObject with getChildren() and setActive(false). Just write the file; don't attach or run it.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/DoorGroup.lua: no syntax errors.", {"ok": True, "problems": []})},
            {"tool": "create_script", "result": ok("Created scripts/DoorGroup.lua.", {"path": "scripts/DoorGroup.lua"})},
        ],
        "checks": {"any_of": [{"file_must": {"scripts/DoorGroup.lua": [r"""type\s*=\s*["'](?i:gameobject)["']"""]}},
                              {"calls": [{"tool": "create_script",
                                          "args": {"content": r"""re:type\s*=\s*["'](?i:gameobject)["']"""}}]}],
                   "must_not_call": ["play", "attach_script"]},
        "max_turns": 20,
    },
]
