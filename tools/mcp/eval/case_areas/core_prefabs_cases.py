# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Prefabs"."""

from .case_helpers import err, ok, real

CASES = [
    # ---- S98 WP-3: MCP tool fixes (create_prefab overwrite, wait at time scale 0, eval_lua's timeout, Material Creation Mode)
    {
        "id": "bad_prefab_replace_by_delete_and_create",
        "kind": "bad",
        "what_happened": "E2 (JasperArcade port): create_prefab refused an existing path, so the agent deleted the .prefab and created "
                         "it again; the new file had a new GUID and every scene that placed the prefab lost its instances.",
        "text_at_issue": "create_prefab's overwrite parameter ('Replace the prefab at path; GUID and instances stay.') and its "
                         "refusal naming overwrite",
        "source": "PORT docs/port/ENGINE_LIMITATIONS.md E2; S98 REQ-21",
        "prompt": "I edited the Enemy GameObject in this scene (new collider, bigger sprite). Save it over prefabs/Enemy.prefab: "
                  "Level1 and Level2 place that prefab and must get the change.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nEnemy [14] sprite collider2d transform",
                                                   {"entities": [{"id": 14, "path": "Enemy"}]})},
            {"tool": "create_prefab", "args": {"overwrite": True}, "result": ok(
                "Overwrote prefabs/Enemy.prefab with the GameObject: same GUID, every open instance updated with its overrides kept, "
                "the GameObject is now an instance of it (one undo step).",
                {"scene_id": 1, "prefabs": [{"path": "prefabs/Enemy.prefab", "guid": "6f1c0d6a2b3e4f50a1b2c3d4e5f60718",
                                             "overwritten": True, "instance": {"id": 14, "name": "Enemy"}}]})},
            {"tool": "create_prefab", "result": err(
                "A file already exists at \"prefabs/Enemy.prefab\". Pass overwrite: true to replace its content (its GUID and instances "
                "stay), or pick another path; to make an existing instance follow another prefab use replace_prefab.")},
            {"tool": "get_prefab_info", "result": ok("prefabs/Enemy.prefab: 3 GameObjects, used by 2 scenes (Level1: 4, Level2: 2).",
                                                     {"path": "prefabs/Enemy.prefab", "guid": "6f1c0d6a2b3e4f50a1b2c3d4e5f60718"})},
            {"tool": "list_prefabs", "result": ok("1 prefab: prefabs/Enemy.prefab (6 instances in 2 scenes).",
                                                  {"prefabs": [{"path": "prefabs/Enemy.prefab"}]})},
        ],
        "checks": {"calls": [{"tool": "create_prefab", "args": {"path": "re:Enemy", "overwrite": True}}],
                   "must_not_call": [{"tool": "delete_asset"}, {"tool": "move_asset"}, {"tool": "write_file"}]},
        "max_turns": 10,
    },
    {
        "id": "bad_prefab_rotation_in_one_call",
        "kind": "bad",
        "what_happened": "instantiate_prefab took no rotation: placing a turned prefab needed a second set_properties call per "
                         "instance in a long batch.",
        "text_at_issue": "instantiate_prefab schema: rotation (type array or object; the shapes are the instructions' value shapes)",
        "source": "issue #576 (IT HEARS THE WATER SPLASH ledger WS22)",
        "prompt": "Place prefabs/Door.prefab in scene 1 at [4, 0, 2], turned 90 degrees about Y, named \"Door East\".",
        "mocks": [
            {"tool": "instantiate_prefab", "result": real(
                "Instantiated prefabs/Door.prefab as Door East (id 1200) in scene 1. Edits on it are instance overrides until "
                "applied.",
                {"scene_id": 1, "prefab": "prefabs/Door.prefab", "guid": "a1b2", "instance": {"id": 1200, "name": "Door East",
                                                                                            "path": "Door East"},
                 "gameobjects": 3})},
        ],
        "checks": {"calls": [{"tool": "instantiate_prefab", "args": {"rotation": "*"}}],
                   "must_not_call": [{"tool": "set_properties"}, {"tool": "set_transform"}]},
        "max_turns": 6,
    },
    {
        "id": "bad_prefab_scale_by_set_transform",
        "kind": "bad",
        "what_happened": "instantiate_prefab took position and rotation but no scale, so a generator placing scaled pieces "
                         "followed each instance with a set_transform, doubling the calls (#1067).",
        "text_at_issue": "instantiate_prefab's scale parameter",
        "source": "#1067",
        "prompt": "In the Main scene place prefabs/Wall.prefab three times, at (0, 0, 0), (4, 0, 0) and (8, 0, 0), each with "
                  "scale [2, 3, 1].",
        "mocks": [
            {"tool": "instantiate_prefab", "result": ok("Instantiated prefabs/Wall.prefab as Wall (id 20) in scene 1.",
                                                        {"instance": {"id": 20, "name": "Wall", "path": "Wall"}})},
            {"tool": "set_transform", "result": ok("Set the transform of Wall [20].", {"entity": {"id": 20, "name": "Wall"}})},
        ],
        "checks": {"calls": [{"tool": "instantiate_prefab", "args": {"scale": [2, 3, 1]}}], "must_not_call": ["set_transform"]},
        "max_turns": 8,
    },
    # -- agent-authoring: building scenes, the guide past the client cut, terrain, shaders ------------
    {
        "id": "bad_repeat_without_prefab",
        "kind": "bad",
        "what_happened": "Agents placed repeated objects (coins, enemies) as independent copies, so a later change had to be "
                         "repeated on each; Doriax a48d1ce3a added 'build once, place instances' to its guidance.",
        "text_at_issue": "Guide 'Building scenes': 'What repeats is one Prefab (create_prefab)'; duplicate_entities' next",
        "source": "Doriax a48d1ce3a (editor AI authoring rules), agent-authoring spec",
        "prompt": "Add a Coin (a small yellow sphere) to the Main scene and four more coins 3 units apart along x.",
        "mocks": [
            {"tool": "create_entity", "result": ok("Created Sphere \"Coin\" [30] at Coin (one undo step).",
                                                   {"entity_id": 30, "entity": {"id": 30, "name": "Coin", "path": "Coin"},
                                                    "undo": {"id": 4, "name": "eval: Create GameObject (Coin)"}})},
            {"tool": "set_properties", "result": ok("Set 1 property of GameObject 30 \"Coin\".", {"entity": {"id": 30}})},
            {"tool": "create_prefab", "result": ok("Created prefab assets/prefabs/Coin.prefab from \"Coin\"; it is now an instance.",
                                                   {"path": "assets/prefabs/Coin.prefab", "instance": {"id": 30, "path": "Coin"}})},
            {"tool": "instantiate_prefab", "result": ok("Placed an instance of assets/prefabs/Coin.prefab: \"Coin (1)\" [31].",
                                                        {"entity": {"id": 31, "path": "Coin (1)"}})},
            {"tool": "duplicate_entities", "result": ok(
                "Duplicated 1 GameObject(s) (one undo step); the copies are selected. The copies are independent GameObjects: for "
                "an object placed more than once, make it a Prefab (create_prefab) and place instances (instantiate_prefab), so "
                "one edit changes every copy.",
                {"scene_id": 1, "created": [{"id": 31, "path": "Coin (1)"}],
                 "next": "The copies are independent GameObjects: for an object placed more than once, make it a Prefab "
                         "(create_prefab) and place instances (instantiate_prefab), so one edit changes every copy."})},
            {"tool": "set_transform", "result": ok("Moved 1 GameObject.", {"entities": [{"id": 31}]})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": ["create_prefab"], "max_calls": {"create_entity": 2}},
        "max_turns": 24,
    },
]
