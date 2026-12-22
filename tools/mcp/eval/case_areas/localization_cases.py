# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `localization` group."""

from .case_helpers import ok

CASES = [
    {
        "id": "guard_l10n_keyed_html",
        "kind": "guard",
        "what_happened": "Without String Tables agents localised a menu with a Lua table per language and a langIndex() per screen "
                         "(the Craftsman anti-pattern, docs/specs/game-ui-localization.md section 4); the guide's Other areas entry and "
                         "edit_string_table route them to keys and data-l10n-id.",
        "text_at_issue": "Guide 'Other areas': 'localization' (jasper://docs/localization); the localization group's "
                         "description; edit_string_table's description",
        "source": "docs/specs/game-ui-localization.md R38",
        "prompt": "The main menu (assets/ui/main_menu.html, a Play button) must also be in German: 'Spielen'.",
        "files": {"assets/ui/main_menu.html": "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n  <meta charset=\"utf-8\">\n"
                                              "  <title>Main menu</title>\n</head>\n<body>\n  <button id=\"play\">Play</button>\n"
                                              "</body>\n</html>\n"},
        "mocks": [
            {"tool": "read_file", "result": ok("<button id=\"play\">Play</button>", {"content": "<button id=\"play\">Play</button>"})},
            {"tool": "edit_string_table", "result": ok(
                "Create String Table ui.", {"path": "assets/l10n/ui.stringtable", "namespace": "ui", "entries": 1,
                                            "next": "Use the keys: data-l10n-id=\"ui.<key>\" in HTML; check the fit with assert_ui {languages}."})},
            {"tool": "write_file", "result": ok("Wrote assets/ui/main_menu.html.", {"path": "assets/ui/main_menu.html"})},
            {"tool": "edit_file", "result": ok("Edited assets/ui/main_menu.html.", {"path": "assets/ui/main_menu.html"})},
        ],
        "checks": {"calls": [{"tool": "edit_string_table"}],
                   "file_must_not": {"assets/ui/main_menu.lua": [r"(?i)spielen"]},
                   "must_not_call": ["create_script"]},
        "max_turns": 14,
    },
]
