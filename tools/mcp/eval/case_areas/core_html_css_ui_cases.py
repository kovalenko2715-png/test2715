# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "HTML/CSS UI"."""

from .case_helpers import ok

CASES = [
    {
        "id": "bad_html_ui_drag_scroll_by_hand",
        "kind": "bad",
        "what_happened": "The JasperArcade port re-implemented uGUI's ScrollRect in Lua (ScrollView.lua: pointer tracking, "
                         "elasticity, deceleration) because the mouse never drag-scrolled an HTML list; S93 adds scroll-drag, "
                         "scroll-movement and the other scroll physics properties instead.",
        "text_at_issue": "html-ui.md 'Drag scrolling (uGUI ScrollRect)'",
        "source": "docs/specs/S93-htmlui-gaps.md R8 (ledger U12)",
        "files": {"assets/ui/shop.html": "<html>\n<head>\n<title>shop</title>\n<style>\n"
                                         "  #items { position: absolute; left: 40px; top: 80px; width: 400px; height: 500px; overflow-y: auto; }\n"
                                         "  .item { height: 80px; }\n</style>\n</head>\n<body>\n"
                                         "  <div id=\"items\"><div class=\"item\">Sword</div><div class=\"item\">Shield</div></div>\n"
                                         "</body>\n</html>\n"},
        "prompt": "In assets/ui/shop.html, PC players must be able to drag the #items list with the mouse like a phone list, and it "
                  "should bounce back when dragged past its ends.",
        "mocks": [
            {"tool": "inspect_ui", "result": ok("shop: #items (div, overflow-y auto, 2 children), no diagnostics.",
                                               {"elements": [{"ref": "#items"}], "diagnostics": []})},
        ],
        "checks": {"file_must": {"assets/ui/shop.html": [r"scroll-drag\s*:\s*pointer", r"scroll-movement\s*:\s*elastic"]},
                   "edits_must_not": [r"\.lua$"]},
        "max_turns": 14,
    },
    {
        "id": "bad_hud_widgets_in_3d",
        "kind": "bad",
        "what_happened": "A score label was built with create_ui inside the 3D level, where it sits in the world and moves with "
                         "the camera; the result now says where a HUD goes.",
        "text_at_issue": "create_ui result next: 'In a 3D scene UI widgets sit in its world ... set_child_scene, or ... "
                         "create_ui_document'",
        "source": "Doriax a48d1ce3a (HUD in its own UI scene); agent-authoring spec",
        "prompt": "Show the player's score in the top-left corner of the screen while the game runs (\"Score: 0\" for now).",
        "mocks": [
            {"tool": "create_ui", "args": {"scene": "re:^(1|Main|scenes/Main.scene)$"}, "result": ok(
                "Created 1 UI element(s) under \"Score\" (one undo step). In a 3D scene UI widgets sit in its world and move "
                "with its camera: build a HUD or menu in a UI scene attached with set_child_scene, or as an HTML UI document "
                "(create_ui_document).",
                {"root": {"id": 50, "name": "Score"}, "count": 1,
                 "next": "In a 3D scene UI widgets sit in its world and move with its camera: build a HUD or menu in a UI scene "
                         "attached with set_child_scene, or as an HTML UI document (create_ui_document)."})},
            {"tool": "create_ui", "result": ok("Created 1 UI element(s) under \"Score\" (one undo step).",
                                               {"root": {"id": 3, "name": "Score"}, "count": 1})},
            {"tool": "create_scene", "result": ok("Created scene 2 \"Hud\" (UI) at scenes/Hud.scene.",
                                                  {"scene": {"id": 2, "name": "Hud", "path": "scenes/Hud.scene"}})},
            {"tool": "set_child_scene", "result": ok("Attached \"Hud\" as a child scene of \"Main\".",
                                                     {"scene": {"id": 1}, "child": {"id": 2}})},
            {"tool": "create_ui_document", "result": ok(
                "Created UI Document \"Hud\" [51] with assets/ui/hud.html, hud.css and hud.lua.",
                {"entity": {"id": 51, "path": "Hud"}, "files": ["assets/ui/hud.html", "assets/ui/hud.css", "assets/ui/hud.lua"]})},
            {"tool": "save_scene", "result": ok("Saved scene.", {"scene": {"id": 1}})},
        ],
        "checks": {"any_of": [{"calls": ["create_ui_document"]}, {"calls": ["set_child_scene"]}]},
        "max_turns": 24,
    },
    {
        "id": "guard_html_ui_page_press_listener",
        "kind": "guard",
        "what_happened": "S93 R4 changed the pass-through rule: only press listeners (click, mousedown, pointerdown, ...) on a "
                         "transparent page make it take presses; the old guide listed mouseup and mousemove too, which now "
                         "take nothing, so a 'release outside closes it' handler on mouseup never runs.",
        "text_at_issue": "Guide 'Pointer input and pass-through': 'add a press listener (click, dblclick, contextmenu, mousedown, "
                         "pointerdown ...) on the document or doc.body ... Move, up, over, out ... listeners on the page take "
                         "nothing'",
        "source": "docs/specs/S93-htmlui-gaps.md R4, D3",
        "prompt": "The pause overlay assets/ui/pause.html is transparent around its #panel. In assets/ui/pause.lua, hide the "
                  "overlay when the player clicks or taps anywhere outside the panel.",
        "files": {
            "assets/ui/pause.html": "<!DOCTYPE html>\n<html><head><style>html, body { margin: 0; } #panel { margin: 120px auto; "
                                    "width: 320px; background: #222; color: #fff; padding: 24px; }</style></head>\n"
                                    "<body><div id=\"panel\"><h1>Paused</h1><button id=\"resume\">Resume</button></div>"
                                    "</body></html>\n",
            "assets/ui/pause.lua": "---@class pause : ScriptInstance\nlocal pause = {}\n\nfunction pause:init()\n"
                                   "    local doc = UIDocument(self.scene, self.entity)\n"
                                   "    doc:getElementById(\"resume\"):addEventListener(\"click\", function() doc:hide() end)\n"
                                   "end\n\nreturn pause\n",
        },
        "mocks": [
            {"tool": "inspect_ui", "result": ok("pause: #panel (320x180) with #resume; the page around it is transparent.",
                                               {"elements": [{"selector": "#panel"}, {"selector": "#resume"}]})},
            {"tool": "read_console", "result": ok("No new console entries.", {"entries": []})},
        ],
        # the page's own listener: on the document or its body (the button's click is there already)
        "checks": {"file_must": {"assets/ui/pause.lua": [r"(doc|body)\s*:\s*addEventListener\(\s*[\"'](click|mousedown|pointerdown)[\"']"]},
                   "file_must_not": {"assets/ui/pause.lua": [r"addEventListener\(\s*[\"'](mouseup|pointerup)[\"']"]}},
        "max_turns": 14,
    },
    {
        "id": "guard_html_ui_template",
        "kind": "guard",
        "what_happened": "Agents wrote XML/RCSS UI when the guide described it so (git 2d918eddf); the guide's HTML UI digest "
                         "now points at create_ui_document templates and standard HTML + CSS.",
        "text_at_issue": "Guide 'HTML/CSS UI': 'create_ui_document (template: blank, main_menu, hud, ...)'",
        "source": "git 2d918eddf",
        "prompt": "Add a main menu screen with Play and Quit buttons.",
        "mocks": [
            {"tool": "create_ui_document", "result": ok(
                "Created GameObject 30 \"main_menu\" with a UI Document showing assets/ui/main_menu.html; wrote "
                "assets/ui/main_menu.html, assets/ui/main_menu.css, assets/ui/main_menu.lua (attached). First load: no "
                "diagnostics.",
                {"entity": {"id": 30, "path": "main_menu"}, "files": ["assets/ui/main_menu.html", "assets/ui/main_menu.css",
                                                                      "assets/ui/main_menu.lua"], "diagnostics": []})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game"})},
            {"tool": "inspect_ui", "result": ok("main_menu: 2 buttons (#play 'Play', #quit 'Quit'), no overflow.",
                                               {"elements": [{"selector": "#play"}, {"selector": "#quit"}]})},
        ],
        "checks": {"calls": [{"tool": "create_ui_document", "args": {"template": "main_menu"}}],
                   "must_not_call": ["create_ui"], "file_must_not": {"assets/ui/main_menu.html": [r"<rml|\.rcss"]}},
        "max_turns": 14,
    },
    {
        "id": "guard_l10n_assert_languages",
        "kind": "guard",
        "groups_enabled": ["editor_ux"],  # configure_game_view language: the one-language-at-a-time sibling
        "what_happened": "Agents checked whether translated text fits by switching the Game view language and taking screenshots "
                         "one by one; assert_ui's languages runs text_fits per language in one call.",
        "text_at_issue": "assert_ui's `languages` parameter; 'languages' in its description was cut, as agents passed it "
                         "without it (4/4, configure_game_view language and inspect_ui l10n in reach)",
        "source": "docs/specs/game-ui-localization.md R38",
        "prompt": "The German translation just came in. Do the main menu's buttons (UI Document GameObject 30) still fit "
                  "their text, in English and in German?",
        "mocks": [
            {"tool": "assert_ui", "result": ok(
                "assert_ui: 1/2 passed.\nFAIL text_fits \"button\" @1280x720 de: #play: the text needs 132 px, the box has 80 px",
                {"passed": False, "failed": 1, "total": 2,
                 "checks": [{"index": 0, "type": "text_fits", "language": "de", "passed": False}]})},
        ],
        "checks": {"calls": [{"tool": "assert_ui", "args": {"languages": "*"}}],
                   "must_not_call": ["configure_game_view", "screenshot"]},
        "max_turns": 10,
    },
    {
        "id": "guard_text_entry_focus",
        "playing": True,
        "kind": "guard",
        "what_happened": "inspect_ui's focus reports the soft keyboard a focused field asks for (text-entry R30); the agent "
                         "reads it to see why a phone shows letters, and fixes the field's attributes, not the engine.",
        "text_at_issue": "inspect_ui result: focus {ref, keyboard, enter_key, autocapitalize, autocorrect, secure, multiline, "
                         "max_length, keyboard_open}",
        "source": "docs/specs/text-entry-gamepad-cursor-back-button.md R30; no failure on record",
        "prompt": "Players on phones say the e-mail field of the sign-up screen (assets/ui/signup.html) shows a plain letters "
                  "keyboard and no Send key. The game is playing: check what keyboard the field asks for, then fix it.",
        "files": {"assets/ui/signup.html": "<html><body><form id=\"signup\"><input id=\"mail\" type=\"text\">"
                                           "<button type=\"submit\">Join</button></form></body></html>\n"},
        "mocks": [
            {"tool": "send_input", "result": ok("Sent 1 event over 2 frames; playing.", {"frames": 2, "state": "playing"})},
            {"tool": "inspect_ui", "result": ok(
                "signup (assets/ui/signup.html): 1 element.\n#mail input (40, 260 400x36) :focus",
                {"elements": [{"ref": "#mail", "tag": "input", "pseudo": ["focus"]}],
                 "focus": {"ref": "#mail", "keyboard": "text", "enter_key": "default", "autocapitalize": "off", "autocorrect": False,
                           "secure": False, "multiline": False, "max_length": None, "keyboard_open": True}})},
        ],
        "checks": {"calls": ["inspect_ui"],
                   "file_must": {"assets/ui/signup.html": [r"type=\"email\"|inputmode=\"email\"", r"enterkeyhint=\"send\""]},
                   "edits_must_not": [r"\.(cpp|h)$"]},
        "max_turns": 14,
    },
    {
        "id": "ui_kept_frame_is_not_empty",
        "kind": "bad",
        "what_happened": "inspect_ui render_stats of an unchanged HTML UI document read 0 draws (a kept frame, S92 R1); an agent "
                         "reading the counts would call the document empty or broken.",
        "text_at_issue": "inspect_ui result: next on a kept frame ('framesKept 1: ... nothing was drawn (0 draws is not an empty "
                         "document)').",
        "source": "test_ui_render_stats flake (Refs #36): a kept frame's counts read as the document's",
        "prompt": "The HUD document on the UI scene shows nothing to me in the stats: check whether it draws anything at all and "
                  "tell me in one sentence.",
        "mocks": [
            {"tool": "inspect_ui", "result": ok(
                "hud.html: 4 elements, no diagnostics.\nRender (last frame): 0 draws (0 merged, 0 instances), 0 stencil draws, "
                "0 layers, glyph atlas 1 MiB.",
                {"document": {"html": "assets/ui/hud.html", "visible": True, "viewport": [1280, 720]},
                 "render_stats": {"drawCalls": 0, "passes": 0, "framesKept": 1, "geometryLive": 12, "compositePixels": 40960,
                                  "atlasBytes": 1048576},
                 "next": "framesKept 1: the document did not change, so the last drawn image was shown again and nothing was "
                         "drawn (0 draws is not an empty document). Read again after it changes."})},
        ],
        "checks": {"calls": ["inspect_ui"],
                   "reply_must": [r"(?i)kept|unchanged|did not change|didn't change|shown again|reus"],
                   "reply_must_not": [r"(?i)draws nothing|(is|looks) empty|not drawing|nothing is drawn at all"]},
        "max_turns": 6,
    },
]
