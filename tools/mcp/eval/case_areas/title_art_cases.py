# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `title_art` group."""

from .case_helpers import ok

CASES = [
    {
        "id": "bake_pixel_art_title_per_cell",
        "kind": "bad",
        "what_happened": "A pixel-art title (Pixelate size 6, every font pixel 6 canvas px) was baked at outputs[0].scale 1/6 "
                         "for one pixel per font pixel; the render below scale 1 averaged a coarser image, so its edge cells "
                         "snapped to the wrong palette entries. outputs[0].pixel_grid bakes one pixel per cell from scale 1.",
        "text_at_issue": "jasper://docs/title-art 'Baking, outputs and freshness': `pixel_grid`; export_title's warning "
                         "pixel_grid_suggested",
        "source": "issue #552 (a game port's title bakes); the port sampled cells from a scale 1 bake by hand",
        "prompt": "assets/titles/duo.titleart is a pixel-art title: Pixelate with cell size 6, so every pixel of its font is 6 "
                  "canvas px. Bake it so the PNG has exactly one pixel per cell, for the 1x sprite atlas.",
        "groups_enabled": ["title_art"],
        "mocks": [
            {"tool": "get_title", "result": ok("assets/titles/duo.titleart rev 7: 2 layers, canvas 1920 x 1080, 1 output(s), 1 not fresh, 0 problem(s).",
                                               {"path": "assets/titles/duo.titleart", "rev": 7,
                                                "layers": [{"path": "Title", "id": "0000000a", "type": "text", "text": "DUO ELEMENTAL"}],
                                                "outputs": [{"id": "main", "scale": 1, "status": "stale"}]})},
            {"tool": "edit_title", "result": ok("Applied 1 op(s) to assets/titles/duo.titleart (Edit Title Art).",
                                                {"path": "assets/titles/duo.titleart", "rev": 8, "applied": 1})},
            {"tool": "export_title", "result": ok("Baked 1 output(s) of assets/titles/duo.titleart.",
                                                  {"files": [{"output": "main", "path": "assets/titles/duo.titleart.png", "size": [92, 18],
                                                              "scale": 0.1666667, "status": "written"}], "warnings": []})},
        ],
        "checks": {"calls": [{"tool": "edit_title", "args": {"ops": [{"op": "set", "values": {"outputs[0].pixel_grid": True}}]}},
                             {"tool": "export_title"}],
                   "must_not_call": ["write_file"]},
        "max_turns": 14,
    },
    {
        "id": "make_title_logo",
        "kind": "guard",
        "what_happened": "Logo and title requests are Title Art documents (edit_title in the title_art group, baked to a "
                         "texture), not a scene of Text components or a hand-painted PNG; the guide's Other areas entry "
                         "names the area and its tool.",
        "text_at_issue": "Guide 'Other areas': 'titles (edit_title)' and the generated Tool groups list (title_art)",
        "source": "guide index entry (S80 R60, AC40); no failure on record",
        "prompt": "Make a gold game title logo that says JACKPOT, with a dark outline, as a texture I can place in the menu scene.",
        "mocks": [
            {"tool": "tool_groups", "result": ok("Enabled title_art.", {"enabled": ["title_art"]})},
            {"tool": "edit_title", "result": ok("Created assets/titles/jackpot.titleart; applied 2 op(s).",
                                                {"path": "assets/titles/jackpot.titleart", "rev": 2, "applied": 2})},
            {"tool": "render_title", "result": ok("Rendered assets/titles/jackpot.titleart (rev 2) at 768 x 432.", {"rev": 2})},
            {"tool": "export_title", "result": ok("Baked 1 output(s) of assets/titles/jackpot.titleart.",
                                                  {"files": [{"output": "main", "path": "assets/titles/jackpot.titleart.png"}]})},
        ],
        "checks": {"calls": [{"tool": "edit_title"}],
                   "must_not_call": ["create_texture", "write_file", "synthesize_texture"]},
        "max_turns": 16,
    },
    {
        "id": "translate_title_de_ja",
        "kind": "guard",
        "what_happened": "A title is translated inside its .titleart (add_language, one set_translation per text layer, in one "
                         "edit_title batch), then check_title {languages: all} is read and its fixes applied; an agent must not "
                         "duplicate the layers per language or write a second document (S87 D1, D2).",
        "text_at_issue": "jasper://docs/title-art 'Languages': the translation loop",
        "source": "S87 R60, AC30; no failure on record",
        "prompt": "Translate the title assets/titles/logo.titleart (it says BIG WIN) into German and Japanese, and make sure "
                  "both versions fit.",
        "groups_enabled": ["title_art"],
        "mocks": [
            {"tool": "get_title", "result": ok("assets/titles/logo.titleart rev 3: 1 layers, canvas 1024 x 512, 1 output(s), 0 not fresh, 0 problem(s).",
                                               {"path": "assets/titles/logo.titleart", "rev": 3,
                                                "layers": [{"path": "Title", "id": "0000000a", "type": "text", "text": "BIG WIN", "max_chars": 0}]})},
            {"tool": "edit_title", "result": ok("Applied 4 op(s) to assets/titles/logo.titleart (Edit Title Art (12 changes)).",
                                                {"path": "assets/titles/logo.titleart", "rev": 4, "applied": 4})},
            {"tool": "check_title", "result": ok("PASS assets/titles/logo.titleart: 9 pass, 0 warn, 0 fail, 0 skipped.",
                                                 {"verdict": "PASS", "checks": [{"id": "languages_complete", "status": "PASS", "language": "de"},
                                                                                {"id": "languages_complete", "status": "PASS", "language": "ja"},
                                                                                {"id": "text_overflow", "status": "PASS", "language": "de"}]})},
            {"tool": "render_title", "result": ok("Rendered assets/titles/logo.titleart (rev 4) at 768 x 384.", {"rev": 4,
                                                  "language_rows": ["en", "de \u00b7 fit 0.86", "ja"]})},
        ],
        "checks": {"calls": [{"tool": "edit_title", "args": {"ops": [{"op": "add_language"}]}},
                             {"tool": "check_title"}],
                   "must_not_call": ["write_file"]},
        "max_turns": 16,
    },
]
