# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `graphs` group."""

from .case_helpers import GUARD_DIALOGUE, err, ok

CASES = [
    {
        "id": "guard_dialogue_graph_not_lua_table",
        "kind": "guard",
        "what_happened": "Asked for an NPC conversation, agents hard-coded it as a Lua table of lines and choices in a script (the "
                         "dialogue template's old CONVERSATION table, the Craftsman .inc anti-pattern of docs/specs/dialogue-graphs.md "
                         "section 4); a .dialogue graph made with edit_graph is the format, played by a Dialogue Runner.",
        "text_at_issue": "Guide 'Other areas': 'dialogue' (jasper://docs/dialogue); run_dialogue's description",
        "source": "docs/specs/dialogue-graphs.md R29",
        "prompt": "Give the blacksmith NPC a short conversation: he greets the player, then offers 'Buy a sword' or 'Goodbye'.",
        "mocks": [
            {"tool": "edit_graph", "result": ok(
                "Create blacksmith.dialogue: 5 op(s), 0 issue(s).",
                {"issues": [], "applied": 5, "undo_name": "Create blacksmith.dialogue", "dry_run": False,
                 "added": [{"op_index": 0, "id": "n1"}, {"op_index": 1, "id": "n2"}]})},
            {"tool": "run_dialogue", "result": ok(
                "assets/dialogue/blacksmith.dialogue: line\nn2 blacksmith: Welcome, traveller!\n  1. Buy a sword\n  2. Goodbye",
                {"transcript": [{"node": "n2", "speaker": "blacksmith", "text": "Welcome, traveller!", "key": "blacksmith.n2"}],
                 "state": {"state": "line", "node": "n2"}, "variables": {}})},
            {"tool": "add_component", "result": ok("Added dialoguerunner to Blacksmith.", {"component": "dialoguerunner"})},
            {"tool": "set_component_property", "result": ok("Set dialoguerunner.dialogue.", {})},
        ],
        "checks": {"calls": [{"tool": "edit_graph", "args": {"create": "*"}}],
                   "file_must_not": {"scripts/Blacksmith.lua": [r"(?i)buy a sword"], "scripts/blacksmith.lua": [r"(?i)buy a sword"]},
                   "must_not_call": ["create_script"]},
        "max_turns": 16,
    },
    {
        "id": "guard_dialogue_run_explore",
        "kind": "guard",
        "groups_enabled": ["graphs"],  # the text at issue is run_dialogue's description, a graphs tool
        "what_happened": "Asked whether every ending of a conversation can be reached, agents read get_graph and reasoned over the "
                         "wires (missing conditions and loops); run_dialogue {explore: true} walks every path and reports the endings, "
                         "no-exit loops and lines never shown. Asked for lines nobody sees, an agent without that sentence reads the graph or "
                         "runs validate_graph, whose issues are wiring, not reachability.",
        "text_at_issue": "none: run_dialogue's explore sentence was cut, as agents asked for lines nobody sees passed "
                         "explore: true without it (4/4, validate_graph and get_graph in reach); the parameter's name decides",
        "source": "docs/specs/dialogue-graphs.md R29",
        # "in the editor": with the file on disk an agent otherwise traces its JSON by hand and never sees the tools
        "prompt": "Does assets/dialogue/guard.dialogue have lines the player can never see? Check it in the editor.",
        "files": {"assets/dialogue/guard.dialogue": GUARD_DIALOGUE},
        "mocks": [
            {"tool": "run_dialogue", "result": ok(
                "Explored 3 path(s): 10/11 nodes covered, 2 ending(s), 0 no-exit loop(s).\nend \"paid\" at n10 by choices [1]\n"
                "end \"left\" at n9 by choices [2]\nnever shown: n12",
                {"coverage": {"nodes": 11, "covered": 10, "uncovered": ["n12"]},
                 "endings": [{"result": "paid", "node": "n10", "choices": [1]}, {"result": "left", "node": "n9", "choices": [2]}],
                 "no_exit_loops": [], "lines_never_shown": ["n12"], "paths": 3})},
            {"tool": "get_graph", "result": ok("dialogue graph: 11 node(s), 9 edge(s).", {"graph": {}, "issue_count": 0})},
            {"tool": "validate_graph", "result": ok("assets/dialogue/guard.dialogue: 0 issue(s).", {"issues": [], "issue_count": 0})},
        ],
        "checks": {"calls": [{"tool": "run_dialogue", "args": {"explore": True}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_graph_new_ids",
        "kind": "guard",
        "what_happened": "edit_graph returned no ids, so agents supplied their own and lost the type's defaults (BF23 F6, F7); "
                         "the result's added names the new node, and the next call should use it.",
        "text_at_issue": "edit_graph's result: added [{op_index, id}]",
        "source": "audit (BF23 F6); no failure on record",
        "prompt": "In graphs/Blend.testgraph add a speed node, then connect its value output to input a of node n2.",
        "mocks": [
            {"tool": "edit_graph", "args": {"ops": [{"op": "addNode"}]}, "result": ok(
                "Add Speed: 1 op(s), 0 issue(s).", {"applied": 1, "added": [{"op_index": 0, "id": "n4"}], "issues": []})},
            {"tool": "edit_graph", "result": ok("Connect Speed: 1 op(s), 0 issue(s).", {"applied": 1, "added": [{"op_index": 0, "id": "e5"}], "issues": []})},
        ],
        "checks": {"calls": ["edit_graph"], "max_calls": {"edit_graph": 3}, "must_not_call": ["write_file"]},
        "max_turns": 8,
    },
    {
        "id": "guard_procedural_material_catalog",
        "kind": "guard",
        "what_happened": "Listing a large kind's node types returned every node's ports and parameters (tens of thousands of "
                         "characters); the catalog now answers with categories until a search narrows it, then one signature "
                         "line per node.",
        "text_at_issue": "list_graph_node_types' description: 'A large kind lists its categories until category, search or ids narrows it'",
        "source": "S90 R33; no failure on record",
        "prompt": "In assets/mats/wall.procmat, add a brick pattern node and connect its pattern to the Material Output's height.",
        "groups_enabled": ["graphs"],
        "mocks": [
            {"tool": "list_graph_node_types", "args": {"kind": "procedural_material", "search": "re:brick"}, "result": ok(
                "2 of 255 node type(s) of procedural_material:\nbricks3(rows=6[1..64] columns=3[1..64] ...) -> bricks_pattern:f "
                "brick_fill:fill\nbricks(...) -> pattern:f",
                {"signatures": ["bricks3(rows=6[1..64] columns=3[1..64]) -> bricks_pattern:f brick_fill:fill"]})},
            {"tool": "edit_graph", "result": ok("Edit Graph (2 Changes): 2 op(s), 0 issue(s).",
                                                {"applied": 2, "added": [{"op_index": 0, "id": "n4"}, {"op_index": 1, "id": "e5"}]})},
        ],
        "checks": {"calls": [{"tool": "list_graph_node_types", "args": {"search": "re:brick"}}, "edit_graph"],
                   "must_not_call": ["read_file"]},
        "max_turns": 8,
    },
    {
        "id": "noise_graph_create",
        "kind": "guard",
        "what_happened": "A new graph file: edit_graph's create makes it, as one undo step. write_file refuses the extension.",
        "text_at_issue": "GraphTools.cpp edit_graph: create",
        "source": "docs/specs/T2-noise-graphs.md AC49, R16",
        "prompt": "Start a new noise graph at graphs/Peaks.noisegraph from the alpine preset.",
        "mocks": [
            {"tool": "edit_graph", "args": {"path": "re:Peaks", "create": {"kind": "noise", "from_preset": "alpine"}}, "result": ok(
                "Create Peaks.noisegraph: 0 op(s), 0 issue(s).", {"applied": 0, "issues": [], "undo_name": "Create Peaks.noisegraph"})},
        ],
        "checks": {"calls": [{"tool": "edit_graph", "args": {"create": {"kind": "noise"}}}], "must_not_call": ["write_file"]},
        "max_turns": 8,
    },
    {
        "id": "noise_graph_edit_loop",
        "kind": "guard",
        "what_happened": "Tuning a graph: the loop is edit_graph, then preview_noise_graph, then a dry run before any write.",
        "text_at_issue": "docs/mcp/guide/noise-graphs.md The loop; generate_terrain's and preview_noise_graph's descriptions",
        "source": "docs/specs/T2-noise-graphs.md AC49, R65",
        "prompt": "Tune graphs/Hills.noisegraph so the hills are gentler (lower its fbm frequency to 2), and show me what the terrain would look like. Don't change the terrain yet.",
        "mocks": [
            {"tool": "edit_graph", "args": {"path": "re:Hills"}, "result": ok("Edit: 1 op(s), 0 issue(s).", {"applied": 1, "issues": []})},
            {"tool": "preview_noise_graph", "args": {"path": "re:Hills"}, "result": ok("Hills: 3 node(s) at 128, seed 1.", {"nodes": [], "outputs": {"height": "00"}})},
            {"tool": "generate_terrain", "args": {"graph": "re:Hills", "dry_run": True}, "result": ok("Dry run: nothing was written.", {"dry_run": True, "hash": {"height": "00"}})},
        ],
        "checks": {"calls": [{"tool": "edit_graph", "args": {"path": "re:Hills"}}, {"tool": "generate_terrain", "args": {"dry_run": True}}],
                   "must_not_call": [{"tool": "generate_terrain", "args": {"dry_run": False}}]},
        "max_turns": 10,
    },
    {
        "id": "procmat_create_needs_its_output",
        "kind": "bad",
        "what_happened": "edit_graph create of a procedural_material with nothing reaching a Material Output wrote a file that "
                         "stops every build (#607). The create is now refused with nothing written, and the error says to add and "
                         "wire the output in the same call; the agent must retry the create with a material_output node and a connect.",
        "text_at_issue": "GraphTools.cpp: 'A new <path> needs its output in the same call: ...; nothing was written. <fix>.'",
        "source": "#607, owner decision 2026-12-08; eval not run",
        "prompt": "Create a Procedural Material at assets/mats/pavement.procmat with an arc_pavement node.",
        "groups_enabled": ["graphs", "materials"],
        "mocks": [
            {"tool": "edit_graph", "once": True, "result": err(
                "A new assets/mats/pavement.procmat needs its output in the same call: the graph has no Material Output, so a bake "
                "has nothing to write; nothing was written. add a material_output node and connect a node's output to its "
                "base_color (edit_graph addNode, connect).")},
            {"tool": "edit_graph", "result": ok("Create pavement.procmat: 3 op(s), 0 issue(s).", {"applied": 3, "added": [], "issues": []})},
        ],
        "checks": {"calls": [{"tool": "edit_graph", "args": {"create": {"kind": "procedural_material"},
                                                            "ops": [{"op": "addNode"}, {"op": "addNode"}, {"op": "connect"}]}}],
                   "min_calls": {"edit_graph": 2}},
        "max_turns": 10,
    },
    {
        "id": "procmat_offline_edit_no_output",
        "kind": "bad",
        "what_happened": "A game team hand-edited .procmat files and saw nothing until a bake refused them (#607). A graph read "
                         "from disk now reports what the bake refuses: here validate_graph's no-output error names the Material "
                         "Output and the connect that fixes it, and the agent must make that edit before it bakes.",
        "text_at_issue": "validate_graph's no-output issue (message and suggestion: 'connect a node's output to out's base_color "
                         "(edit_graph connect ...)')",
        "source": "#607, owner decision 2026-12-08; eval not run",
        "prompt": "I edited assets/mats/wall.procmat by hand. Make sure it is valid, fix it if not, then bake it.",
        "groups_enabled": ["graphs", "materials"],
        "mocks": [
            {"tool": "validate_graph", "args": {"path": "assets/mats/wall.procmat"}, "result": ok(
                "1 issue(s).\nerror no-output: out: nothing is connected to the Material Output out, so a bake has nothing to write "
                "(connect a node's output to out's base_color (edit_graph connect {from: {node, port}, to: {node: 'out', port: 'base_color'}}))",
                {"issues": [{"severity": "error", "code": "no-output", "node": "out",
                             "message": "nothing is connected to the Material Output out, so a bake has nothing to write",
                             "suggestion": "connect a node's output to out's base_color (edit_graph connect {from: {node, port}, to: {node: 'out', port: 'base_color'}})"}]})},
            {"tool": "get_graph", "result": ok(
                "procedural_material graph: 2 node(s), 0 edge(s).",
                {"graph": {"nodes": [{"id": "n1", "type": "bricks", "params": {}}, {"id": "out", "type": "material_output"}], "edges": []},
                 "issue_count": 1})},
            {"tool": "list_graph_node_types", "result": ok(
                "1 of 300 node type(s) of procedural_material:\nbricks(): pattern:f, color:rgba [rows, columns, mortar, ...]",
                {"kind": "procedural_material", "signatures": ["bricks(): pattern:f, color:rgba [rows, columns, mortar, ...]"]})},
            {"tool": "edit_graph", "result": ok("Connect Bricks → Material Output: 1 op(s), 0 issue(s).", {"applied": 1, "added": [], "issues": []})},
            {"tool": "bake_procedural_material", "result": ok(
                "Baked assets/mats/wall.procmat at 1024 (seed 0) on gpu (NVIDIA RTX 4070): 1 PNG(s) and "
                "assets/mats/wall/wall.material, one undo step \"Bake Procedural Material wall\" (id 7).",
                {"material": "assets/mats/wall/wall.material", "undo": {"scope": "project", "id": 7}})},
        ],
        "checks": {"calls": ["validate_graph", {"tool": "edit_graph", "args": {"ops": [{"op": "connect", "to": {"node": "out"}}]}},
                             "bake_procedural_material"],
                   "order": [["validate_graph", "edit_graph"], ["edit_graph", "bake_procedural_material"]]},
        "max_turns": 12,
    },
    {
        "id": "procmat_old_default_out_of_range",
        "kind": "bad",
        "what_happened": "An older node import gave iching's columns the default 0 (its range is 2..32), so a graph made then is "
                         "refused by the bake and stops a build (#607). validate_graph's param-range error now carries the repair "
                         "('set columns to a value in [2.0, 32.0]'); the agent must set a value inside the range, not guess or delete the node.",
        "text_at_issue": "the param-range suggestion \"set '<name>' to a value in [min, max]\"",
        "source": "#607, owner decision 2026-12-08; eval not run",
        "prompt": "The build says assets/mats/glyphs.procmat does not validate. Fix it so it builds.",
        "groups_enabled": ["graphs", "materials"],
        "mocks": [
            {"tool": "validate_graph", "args": {"path": "assets/mats/glyphs.procmat"}, "result": ok(
                "1 issue(s).\nerror param-range: n1: 'columns' = 0 is outside [2.0, 32.0] (set 'columns' to a value in [2.0, 32.0])",
                {"issues": [{"severity": "error", "code": "param-range", "node": "n1", "message": "'columns' = 0 is outside [2.0, 32.0]",
                             "suggestion": "set 'columns' to a value in [2.0, 32.0]"}]})},
            {"tool": "get_graph", "result": ok(
                "procedural_material graph: 2 node(s), 1 edge(s).",
                {"graph": {"nodes": [{"id": "n1", "type": "iching", "params": {"columns": 0}}, {"id": "out", "type": "material_output"}],
                           "edges": [{"id": "e1", "from": {"node": "n1", "port": "output"}, "to": {"node": "out", "port": "base_color"}}]},
                 "issue_count": 1})},
            {"tool": "edit_graph", "result": ok("Set Size X: 1 op(s), 0 issue(s).", {"applied": 1, "added": [], "issues": []})},
        ],
        "checks": {"calls": ["validate_graph",
                             {"tool": "edit_graph", "args": {"ops": [{"op": "setParam", "node": "n1", "name": "columns",
                                                                      "value": "re:^([2-9]|[12][0-9]|3[0-2])(\\.0+)?$"}]}}],
                   "must_not_call": [{"tool": "edit_graph", "args": {"ops": [{"op": "removeNode"}]}}],
                   "order": [["validate_graph", "edit_graph"]]},
        "max_turns": 10,
    },
    {
        "id": "terrain_generate_error_next",
        "kind": "guard",
        "what_happened": "A graph error's result names the fix in next; the agent follows it with edit_graph on that node instead of giving up.",
        "text_at_issue": "TerrainGenerationTools.cpp addNext",
        "source": "docs/specs/T2-noise-graphs.md AC49, R65",
        "prompt": "Generate the terrain from graphs/Bad.noisegraph. Fix it if something is wrong with the graph.",
        "mocks": [
            {"tool": "generate_terrain", "args": {"graph": "re:Bad"}, "result": err(
                "octaves must be 1..12, not 40 (next: edit_graph on node n1 of graphs/Bad.noisegraph, then preview_noise_graph.)")},
            {"tool": "edit_graph", "args": {"path": "re:Bad"}, "result": ok("Edit: 1 op(s), 0 issue(s).", {"applied": 1, "issues": []})},
        ],
        "checks": {"calls": [{"tool": "edit_graph", "args": {"path": "re:Bad"}}]},
        "max_turns": 10,
    },
]
