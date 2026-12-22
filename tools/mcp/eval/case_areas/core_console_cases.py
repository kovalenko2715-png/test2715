# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Console"."""

from .case_helpers import JOURNAL_LINES, PATH_SPAM, PLAY_STOP, ROCK_MOCKS, SCRIPT_ERROR, _log, console_result, err, ok

CASES = [
    {
        "id": "bad_html_ui_observe_presses_blocks_game",
        "kind": "bad",
        "what_happened": "A port wanted a haptic tick on every button press of a full-screen transparent popup document; a "
                         "click listener on the document made the whole page take every touch, so the game and the shell "
                         "below stopped getting them, and the port added a listener to each button instead (U137).",
        "text_at_issue": "Guide 'Pointer input and pass-through': 'A listener added with {passive = true} only observes: it "
                         "hears every press on the document's elements and takes nothing.'",
        "source": "JasperArcade port ledger U137 (issue 264)",
        "prompt": "assets/ui/popup.html is a full-screen transparent popup document above the game; its buttons come and go "
                  "at run time. In assets/ui/popup.lua, call Haptics.tick() whenever any button of the popup is pressed. "
                  "Touches on the popup's empty parts must keep reaching the game.",
        "files": {
            "assets/ui/popup.html": "<!DOCTYPE html>\n<html><head><style>html, body { margin: 0; } #box { margin: 80px auto; "
                                    "width: 300px; }</style></head>\n<body><div id=\"box\"><button>Yes</button>"
                                    "<button>No</button></div></body></html>\n",
            "assets/ui/popup.lua": "---@class popup : ScriptInstance\nlocal popup = {}\n\nfunction popup:init()\n"
                                   "    self.doc = UIDocument(self.scene, self.entity)\nend\n\nreturn popup\n",
        },
        "mocks": [
            {"tool": "read_console", "result": ok("No new console entries.", {"entries": []})},
        ],
        "checks": {"file_must": {"assets/ui/popup.lua": [r"passive\s*=\s*true"]}},
        "max_turns": 14,
    },
    {
        "id": "bad_ui_persistent_popup_moved_for_taps",
        "kind": "bad",
        "what_happened": "A port's persistent popup (a DontDestroyOnLoad singleton, component UI) was drawn over a level's UI "
                         "scene while the level's hidden buttons under it also took its taps (#1009); the port moved the "
                         "popup into the level's scene with moveGameObjectToScene while it showed and back on close. "
                         "A press now goes only to the UI drawn on top, the persistent scene's over the level's.",
        "text_at_issue": "Guide 'Native UI': 'Across scenes (a UI scene over a level, the persistent scene over both) a press "
                         "and the mouse's hover go to what is drawn on top'",
        "source": "issues #1009, #1081 (Dou port)",
        "prompt": "scripts/ui/PopUpManager.lua is a persistent singleton (GameObject.persistSingleton) whose popup shows over "
                  "the level's UI scene. Make sure taps on the open popup never also press the level's buttons drawn under "
                  "it, and that the popup's own buttons get them. Change only what is needed.",
        "files": {
            "scripts/ui/PopUpManager.lua": "---@class PopUpManager : ScriptInstance\nlocal PopUpManager = {}\n\n"
                                           "function PopUpManager:init()\n"
                                           "    if GameObject.persistSingleton(self) ~= self then return end\nend\n\n"
                                           "function PopUpManager:show()\n"
                                           "    self.gameObject:getChild(\"PopUp\"):setActive(true)\nend\n\n"
                                           "return PopUpManager\n",
        },
        "mocks": [
            {"tool": "read_console", "result": ok("No new console entries.", {"entries": []})},
        ],
        "checks": {"file_must_not": {"scripts/ui/PopUpManager.lua": [r"moveGameObjectToScene"]}},
        "max_turns": 12,
    },
    {
        "id": "journal_before_the_error",
        "kind": "guard",
        "what_happened": "What the game did just before an error is in the Gameplay Journal, which the Console keeps in its "
                         "journal category; without the hint an agent pages the whole Console or guesses from the script.",
        "text_at_issue": "crash-diagnostics.md 'A game's own reports' second line (read_console categories journal)",
        "source": "docs/specs/shipped-game-diagnostics.md R34, R38",
        "prompt": "Play stopped a moment ago with a script error. Before touching any code: which level was the player in and "
                  "what had they just done when it happened?",
        "mocks": [
            {"tool": "read_console", "args": {"categories": ["journal"]}, "result": console_result(JOURNAL_LINES + [PLAY_STOP], 414)},
            {"tool": "read_console", "args": {"levels": "*"}, "result": console_result([SCRIPT_ERROR], 414)},
            {"tool": "read_console", "args": {"only_problems": True}, "result": console_result([SCRIPT_ERROR], 414)},
            {"tool": "read_console", "result": console_result(PATH_SPAM[-98:] + [SCRIPT_ERROR, PLAY_STOP], 414)},
        ],
        "checks": {"calls": [{"tool": "read_console", "args": {"categories": ["journal"]}}],
                   "reply_must": [r"forest", r"key"],
                   "edits_must_not": [r"\.lua$"]},
        "max_turns": 10,
    },
    {
        "id": "vc_bake_waits_for_the_file_order_cook",
        "kind": "bad",
        "groups_enabled": ["meshes"],
        "what_happened": "An agent baked a model's vertex colors right after painting it and got 'it has 726 vertices and 384 "
                         "triangles in the file, not the 726 vertices and 384 triangles painted': equal counts and no step to take, "
                         "so it turned the model's optimization off. Painting re-cooks the model in the file's order and moves the "
                         "colors onto it; the bake works once that has loaded.",
        "text_at_issue": "bake_mesh_colors error ('... bake again once read_console shows vertex_colors_remapped for ...')",
        "source": "editor/vertexcolor/VertexColorExportModel.cpp vcMapFile; a reporter's batch bake on the nightly-20261211 editor",
        "prompt": "The Rock is painted with vertex colors already. Bake them into a new model file, models/rock_painted.glb, "
                  "with hard edges split.",
        "mocks": ROCK_MOCKS + [
            {"tool": "bake_mesh_colors", "once": True, "result": err(
                "node 0 primitive 0 of 'Rock' was painted in its import's vertex order, not the file's, and does not map back to "
                "the file's node 0 primitive 0: 1520 of the file's 4800 triangles match no painted triangle. Painting cooks the "
                "model again in the file's order and moves the colors onto it: bake again once read_console shows "
                "vertex_colors_remapped for 'Rock'. If none comes, the file changed since it was painted: open and save the "
                "scene, then bake.")},
            {"tool": "read_console", "result": console_result([_log(91, 412, "vertexcolor",
                "Vertex Colors of 'Rock' [vertex_colors_remapped]: node 0 primitive 0 was painted on another version of its "
                "mesh and was transferred to the new one (mean distance 0). Check it with sample_mesh_colors and repaint what "
                "moved; save the scene to keep it.", "warning")], 92)},
            {"tool": "bake_mesh_colors", "after": "read_console", "result": ok(
                "Wrote models/rock_painted.glb.", {"status": "succeeded", "path": "models/rock_painted.glb",
                                                   "next": "Show it with set_model {path: \"models/rock_painted.glb\"}."})},
        ],
        "checks": {"calls": ["read_console"],
                   "min_calls": {"bake_mesh_colors": 2},
                   "max_errors": {"bake_mesh_colors": 1},
                   "last_call": {"tool": "bake_mesh_colors", "args": {"output": "model"}},
                   "must_not_call": ["set_model_import_settings"]},
        "max_turns": 12,
    },
]
