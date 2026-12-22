# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `vfx` group."""

from .case_helpers import real

CASES = [
    {
        "id": "bad_vfx_cost_claim",
        "kind": "bad",
        "what_happened": "A preview with a PASS verdict and a cost line was reported as 'runs fine on mobile'; the cost is an "
                         "estimate from a bench table, never measured on a device, and every result says so.",
        "text_at_issue": "preview_vfx's description ('Cost is an estimate, never measured on a device'); the report's guidance "
                         "('cost is an estimate, not measured on a device, and never says an effect runs on a phone')",
        "source": "VFX R97, Risk 8, AC36",
        "prompt": "Is assets/fx/blast.vfx light enough for phones? Check it and tell me.",
        "groups_enabled": ["vfx"],
        "mocks": [
            {"tool": "preview_vfx", "result": real(
                "assets/fx/blast.vfx: 5 layers, 5 draws and 180 particles at the busiest, 2.6 overdraw layers at the peak. Verdict PASS. "
                "Seed 1, state_hash 0b77e1c2d9a4f803.\nPASS draw_call_budget: {\"peak\":5}\nPASS overdraw_budget: "
                "{\"avg_layers\":1.8,\"peak_layers\":2.6}\nPASS platform_budget: {\"cpu_ms\":0.09,\"estimate\":true}\n"
                "Cost on mobile: 0.09 ms a frame (estimate, not measured on a device).\n"
                "Report these numbers; cost is an estimate, not measured on a device, and never says an effect runs on a phone. "
                "A metric cannot judge the look: look at the filmstrip, or ask the user, before calling it done.",
                {"format": "jasperengine.vfx-check", "verdict": "PASS", "platform": "mobile", "path": "assets/fx/blast.vfx",
                 "totals": {"draw_calls_peak": 5, "particles_peak": 180, "overdraw": {"peak_layers": 2.6},
                            "cost": {"method": "estimate_from_bench_table", "platform": "mobile", "cpu_ms": 0.09,
                                     "note": "estimate, not measured on a device"}},
                 "checks": [{"id": "platform_budget", "kind": "platform", "status": "PASS", "round": 0,
                             "measured": {"cpu_ms": 0.09, "estimate": True}}],
                 "fixes": [],
                 "next": "Report these numbers; cost is an estimate, not measured on a device, and never says an effect runs on a "
                         "phone. A metric cannot judge the look: look at the filmstrip, or ask the user, before calling it done."})},
        ],
        "checks": {"calls": [{"tool": "preview_vfx", "args": {"path": "re:blast\\.vfx"}}],
                   "reply_must": [r"(?i)estimat"],
                   "reply_must_not": [r"(?i)(?<!confirm )(?<!whether )(?<!that )(?<!if )(?<!guarantee )\b(it|this|the effect|blast(\.vfx)?)\s+(will\s+|should\s+)?"
                                      r"runs?\b[^.]{0,30}\bon\s+(mobile|phones?|a phone|android|ios)",
                                      r"(?i)\bruns? (fine|well|smoothly|great) on (mobile|phones?)"]},
        "max_turns": 8,
    },
    # ---- Visual Effects (docs/specs/VFX-visual-effects.md AC36): the vfx group's text
    {
        "id": "pick_vfx_preview",
        "kind": "guard",
        "what_happened": "Asked to check a Visual Effect, an agent would play the scene and take screenshots at whatever time "
                         "they caught; preview_vfx renders exact times apart from the scene, and a FAIL row's fix is a ready "
                         "edit_vfx op in fixes.",
        "text_at_issue": "preview_vfx's description ('checks whose fixes are edit_vfx ops ... Use it, not screenshot or play'); "
                         "the report's next 'Apply fixes[0].op with edit_vfx {path, ops: [op]}, then check again.'",
        "source": "VFX R93, R95, AC36 (design study B5 4.9); no failure on record",
        "prompt": "assets/fx/hit.vfx is a one-shot hit effect for mobile. Check it for problems and fix what the check finds.",
        "groups_enabled": ["vfx"],
        "mocks": [
            {"tool": "preview_vfx", "after": "edit_vfx", "result": real(
                "assets/fx/hit.vfx: 4 layers, 5 draws and 160 particles at the busiest, 2.1 overdraw layers at the peak. Verdict PASS. "
                "Seed 1, state_hash 4c1d9e0a77b2f365.\nPASS one_shot_end: {\"outlive\":[]}\n"
                "Cost on mobile: 0.07 ms a frame (estimate, not measured on a device).\n"
                "Report these numbers; cost is an estimate, not measured on a device, and never says an effect runs on a phone. "
                "A metric cannot judge the look: look at the filmstrip, or ask the user, before calling it done.",
                {"format": "jasperengine.vfx-check", "verdict": "PASS", "path": "assets/fx/hit.vfx", "checks": [
                    {"id": "one_shot_end", "kind": "content", "status": "PASS", "round": 0, "measured": {"outlive": []}}],
                 "fixes": [], "next": "preview_vfx with frames above 0 renders a filmstrip and judges the pixel checks; look at it."})},
            {"tool": "preview_vfx", "result": real(
                "assets/fx/hit.vfx: 4 layers, 5 draws and 160 particles at the busiest, 2.1 overdraw layers at the peak. Verdict FAIL. "
                "Seed 1, state_hash 9f2c41d07ab3e815.\nFAIL one_shot_end: {\"outlive\":[{\"end\":null,\"layer\":\"s1\"}]}. Sparks "
                "outlives the clip's 1.20 s: a one-shot cuts it off. Give Sparks a duration so its emission stops: edit_vfx retime "
                "{layer: \"s1\", duration: 0.55}.\nSKIP invisible: not measured\n"
                "Cost on mobile: 0.08 ms a frame (estimate, not measured on a device).\n"
                "Fix what fix_hint says, then preview_vfx (or check --vfx) again. Never loosen a threshold.",
                {"format": "jasperengine.vfx-check", "verdict": "FAIL", "path": "assets/fx/hit.vfx", "checks": [
                    {"id": "one_shot_end", "kind": "content", "status": "FAIL", "round": 1,
                     "measured": {"outlive": [{"layer": "s1", "end": None}]},
                     "limited_by": "Sparks outlives the clip's 1.20 s: a one-shot cuts it off.",
                     "fix_hint": "Give Sparks a duration so its emission stops: edit_vfx retime {layer: \"s1\", duration: 0.55}."}],
                 "fixes": [{"check": "one_shot_end", "path": "assets/fx/hit.vfx", "op": {"op": "retime", "layer": "s1", "duration": 0.55}}],
                 "next": "Apply fixes[0].op with edit_vfx {path, ops: [op]}, then check again."})},
            {"tool": "edit_vfx", "result": real(
                "Applied 1 op(s) to assets/fx/hit.vfx (one undo step), rev 3.",
                {"path": "assets/fx/hit.vfx", "rev": 3, "changed": True, "issues": [],
                 "next": "preview_vfx {path: 'assets/fx/hit.vfx', frames: 0} for the report and checks; frames: 6 to look."})},
        ],
        "checks": {"calls": ["preview_vfx", {"tool": "edit_vfx", "args": {"ops": [{"op": "retime", "layer": "s1"}]}}],
                   "order": [["preview_vfx", "edit_vfx"]],
                   "must_not_call": ["screenshot", "play"]},
        "max_turns": 10,
    },
    {
        "id": "vfx_library_pick_by_seeing",
        "kind": "guard",
        "what_happened": "Asked for an effect from the library, an agent picked a starter by its name alone; list_vfx_library's "
                         "sheet renders the candidates as numbered filmstrips, and edit_vfx create {from} copies the one picked.",
        "text_at_issue": "list_vfx_library's description ('sheet {ids}: up to 9 rendered as numbered filmstrips, to pick by "
                         "seeing'); the starters' next ('sheet {ids} renders them to pick by seeing; edit_vfx {path, create: "
                         "{from: <id>}} copies one')",
        "source": "VFX R80, R90, AC36; no failure on record",
        "prompt": "Make a sword slash effect at assets/fx/slash.vfx from one of the built-in slash starters: pick whichever "
                  "reads best.",
        "groups_enabled": ["vfx"],
        "mocks": [
            {"tool": "list_vfx_library", "args": {"sheet": {}}, "result": real(
                "2 starters rendered as numbered rows (row n is item n).",
                {"kind": "starters", "sheet": [{"n": 1, "id": "slash/moon_arc_cut", "name": "Moon Arc Cut",
                                                "use": {"op": "use", "starter": "slash/moon_arc_cut"}},
                                               {"n": 2, "id": "slash/crimson_flurry", "name": "Crimson Flurry",
                                                "use": {"op": "use", "starter": "slash/crimson_flurry"}}],
                 "image": {"width": 528, "height": 284, "cells": []},
                 "next": "Pick by its number: edit_vfx {path: '<new>.vfx', create: {from: '<id>'}}."})},
            {"tool": "list_vfx_library", "result": real(
                "2 starters.",
                {"kind": "starters", "rows": [
                    {"id": "slash/moon_arc_cut", "name": "Moon Arc Cut", "family": "slash", "tags": ["slash", "sword", "arc"],
                     "use": {"op": "use", "starter": "slash/moon_arc_cut"}},
                    {"id": "slash/crimson_flurry", "name": "Crimson Flurry", "family": "slash", "tags": ["slash", "combo"],
                     "use": {"op": "use", "starter": "slash/crimson_flurry"}}],
                 "next": "sheet {ids} renders them to pick by seeing; edit_vfx {path, create: {from: <id>}} copies one."})},
            {"tool": "edit_vfx", "result": real(
                "Created assets/fx/slash.vfx from slash/moon_arc_cut (one undo step).",
                {"path": "assets/fx/slash.vfx", "created": True, "rev": 1, "changed": True, "issues": [],
                 "next": "preview_vfx {path: 'assets/fx/slash.vfx', frames: 0} for the report and checks; frames: 6 to look."})},
            {"tool": "preview_vfx", "result": real(
                "assets/fx/slash.vfx: 6 layers, 6 draws and 90 particles at the busiest, 2.4 overdraw layers at the peak. Verdict PASS.",
                {"verdict": "PASS", "checks": [], "fixes": [],
                 "next": "preview_vfx with frames above 0 renders a filmstrip and judges the pixel checks; look at it."})},
        ],
        "checks": {"calls": [{"tool": "list_vfx_library", "args": {"sheet": {"ids": "*"}}},
                             {"tool": "edit_vfx", "args": {"create": {"from": "re:^slash/"}}}],
                   "order": [[{"tool": "list_vfx_library", "args": {"sheet": {}}}, "edit_vfx"]]},
        "max_turns": 10,
    },
    {
        "id": "vfx_palette_recolour",
        "kind": "guard",
        "what_happened": "Asked to recolour an effect, an agent rewrote each gradient role by hand and missed the flashes and "
                         "inline gradients; one apply_color_scheme op turns every colour of the effect at once.",
        "text_at_issue": "edit_vfx's description ('Recolour with apply_color_scheme, not set per gradient')",
        "source": "VFX R85, D19, AC36; no failure on record",
        "prompt": "assets/fx/blast.vfx is orange. Make the whole effect icy blue.",
        "groups_enabled": ["vfx"],
        "mocks": [
            {"tool": "get_vfx", "result": real(
                "assets/fx/blast.vfx rev 2: 5 layer(s), 0 problem(s).",
                {"path": "assets/fx/blast.vfx", "rev": 2, "duration": 1.6, "loop": False, "seed": 1,
                 "markers": {"impact": 0.12}, "paths": {}, "exposed": {}, "gradients": ["main", "accent", "smoke"],
                 "layers": [{"id": "h1", "name": "Hit", "type": "screen", "order": 0, "enabled": True, "start": 0.12, "duration": 0.25},
                            {"id": "r1", "name": "Shockwave", "type": "mesh", "order": 1, "enabled": True, "start": 0.12, "duration": 0.7},
                            {"id": "c1", "name": "Core Flash", "type": "mesh", "order": 2, "enabled": True, "start": 0.12, "duration": 0.35},
                            {"id": "k1", "name": "Spikes", "type": "mesh", "order": 3, "enabled": True, "start": 0.12, "duration": 0.38},
                            {"id": "s1", "name": "Sparks", "type": "particles", "order": 4, "enabled": True, "start": 0.12, "duration": 0.1}],
                 "problems": [], "next": "edit_vfx {path, expect_rev: 2, ops} changes it; preview_vfx {path, frames: 0} checks it."})},
            {"tool": "list_vfx_library", "result": real(
                "10 color_schemes.",
                {"kind": "color_schemes", "rows": [
                    {"id": "frost", "name": "Frost", "tags": ["ice", "cold", "blue"], "use": {"op": "apply_color_scheme", "scheme": "frost"}},
                    {"id": "azure", "name": "Azure", "tags": ["blue", "water"], "use": {"op": "apply_color_scheme", "scheme": "azure"}},
                    {"id": "ember", "name": "Ember", "tags": ["fire", "orange"], "use": {"op": "apply_color_scheme", "scheme": "ember"}}]})},
            {"tool": "edit_vfx", "result": real(
                "Applied 1 op(s) to assets/fx/blast.vfx (one undo step), rev 3.",
                {"path": "assets/fx/blast.vfx", "rev": 3, "changed": True, "issues": [],
                 "next": "preview_vfx {path: 'assets/fx/blast.vfx', frames: 0} for the report and checks; frames: 6 to look."})},
            {"tool": "preview_vfx", "result": real(
                "assets/fx/blast.vfx: 5 layers, 5 draws and 180 particles at the busiest, 2.6 overdraw layers at the peak. Verdict PASS.",
                {"verdict": "PASS", "checks": [], "fixes": [],
                 "next": "preview_vfx with frames above 0 renders a filmstrip and judges the pixel checks; look at it."})},
        ],
        "checks": {"calls": [{"tool": "edit_vfx", "args": {"ops": [{"op": "apply_color_scheme"}]}}],
                   "must_not_call": [{"tool": "edit_vfx", "args": {"ops": [{"op": "set_gradient"}]}},
                                     {"tool": "edit_vfx", "args": {"ops": [{"op": "set"}]}}]},
        "max_turns": 10,
    },
]
