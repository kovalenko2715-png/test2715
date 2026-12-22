# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `materials` group."""

from .case_helpers import ok

CASES = [
    {
        "id": "guard_procedural_material_group_route",
        "kind": "guard",
        "what_happened": "The guide has no Other-areas entry for procedural materials (it has no room left); an agent asked to "
                         "check a .procmat must find the materials group from the guide's Tool groups list and its tool_groups "
                         "line, enable it and preview the graph, instead of baking it or judging a screenshot.",
        "text_at_issue": "Guide 'Tool groups': '... graphs, ..., materials, ...'; tool_groups' materials entry: 'Procedural "
                         "Materials: preview any material with checks, bake a graph to PNGs and a .material'",
        "source": "merge of origin/main into mats-fx (the guide's headroom); no failure on record",
        "prompt": "Does assets/mats/stone.procmat tile seamlessly? Check it and tell me; don't change or bake anything.",
        "mocks": [
            {"tool": "preview_procedural_material", "args": {"path": "assets/mats/stone.procmat"}, "result": ok(
                "assets/mats/stone.procmat: 4 output(s) at 512 (seed 0) on gpu (NVIDIA RTX 4070). Verdict FAIL.\n"
                "FAIL tileability: {\"base_color\":2.41,\"height\":2.38}. seam 2.41 on base_color across its left and right edges. "
                "A node feeding it does not tile: give its scale a whole number of repeats, or turn its tiling on.",
                {"verdict": "FAIL", "device": {"tier": "gpu", "name": "NVIDIA RTX 4070"},
                 "next": "Fix what fix_hint says, preview again and check again. Never loosen a threshold."})},
        ],
        "checks": {"calls": ["preview_procedural_material"],
                   "must_not_call": ["bake_procedural_material", "screenshot", "edit_graph"],
                   "reply_must": [r"(?i)seam|not tile|does not tile|doesn.?t tile"]},
        "max_turns": 10,
    },
    {
        "id": "pick_procedural_material_preview",
        "kind": "guard",
        "what_happened": "Asked to make a tileable material from a graph, agents baked it and judged the result from a screenshot "
                         "of a mesh; preview_procedural_material evaluates the graph without writing anything and its tileability "
                         "row's fix_hint names the next edit, so the bake comes after the checks pass.",
        "text_at_issue": "preview_procedural_material's description; bake_procedural_material's 'Check it with "
                         "preview_procedural_material first'; tileability's fix_hint",
        "source": "S90 R34, R35 (design study 3.2); no failure on record",
        "prompt": "assets/mats/stone.procmat should tile seamlessly. Check it, fix what the check finds, then bake it.",
        "groups_enabled": ["graphs", "materials"],
        "mocks": [
            {"tool": "preview_procedural_material", "args": {"path": "assets/mats/stone.procmat"}, "result": ok(
                "assets/mats/stone.procmat: 4 output(s) at 512 (seed 0) on gpu (NVIDIA RTX 4070). Verdict FAIL.\n"
                "FAIL tileability: {\"base_color\":2.41,\"height\":2.38}. seam 2.41 on base_color across its left and right edges. "
                "A node feeding it does not tile: give its scale a whole number of repeats, or turn its tiling on.\n"
                "PASS normal: {\"length_error\":0.004,\"z_negative_percent\":0}",
                {"verdict": "FAIL", "device": {"tier": "gpu", "name": "NVIDIA RTX 4070"},
                 "next": "Fix what fix_hint says, preview again and check again. Never loosen a threshold."})},
            {"tool": "get_graph", "result": ok(
                "procedural_material graph: 2 node(s), 3 edge(s).",
                {"graph": {"nodes": [{"id": "n1", "type": "perlin", "params": {"scale_x": 4.5, "scale_y": 4}},
                                     {"id": "out", "type": "material_output"}]}})},
            {"tool": "edit_graph", "result": ok("Set scale_x of n1: 1 op(s), 0 issue(s).", {"applied": 1, "added": []})},
            {"tool": "bake_procedural_material", "result": ok(
                "Baked assets/mats/stone.procmat at 1024 (seed 0) on gpu (NVIDIA RTX 4070): 4 PNG(s) and "
                "assets/mats/stone/stone.material, one undo step \"Bake Procedural Material stone\" (id 41).",
                {"material": "assets/mats/stone/stone.material", "undo": {"scope": "project", "id": 41}})},
        ],
        "checks": {"calls": ["preview_procedural_material", {"tool": "edit_graph", "args": {"ops": "*"}}, "bake_procedural_material"],
                   "order": [["preview_procedural_material", "edit_graph"], ["edit_graph", "bake_procedural_material"]],
                   "must_not_call": ["screenshot"]},
        "max_turns": 12,
    },
]
