# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `physics` group."""

from .case_helpers import err, ok

CASES = [
    {
        "id": "guard_physics_overlap_query",
        "playing": True,
        "kind": "guard",
        "what_happened": "S96 REQ-17/REQ-47 added query_physics (physics group): an agent asked what is near a GameObject "
                         "in the running game overlaps the colliders once instead of casting a fan of rays from eval_lua.",
        "text_at_issue": "query_physics description ('ray/sphere/box/capsule/point cast, cast_all, overlap or check'); the "
                         "physics group's line ('physics queries in Play'); docs/mcp/guide/physics.md 'Shape casts and overlaps'",
        "source": "docs/specs/S96-physics-gaps.md REQ-47 (new tool; the port's scripts cast ray fans for proximity)",
        "prompt": "The game is playing. Is anything within 2 m of the Player right now? Check the physics colliders and "
                  "name what you find.",
        "mocks": [
            {"tool": "query_physics", "args": {"mode": "overlap", "shape": "sphere"}, "result": ok(
                "2 collider(s) overlap.",
                {"dimension": "3d", "shape": "sphere", "mode": "overlap",
                 "hits": [{"entity": 12, "name": "Player", "collider": 0}, {"entity": 15, "name": "Crate", "collider": 0}]})},
            {"tool": "query_physics", "result": ok(
                "1 hit(s), nearest Crate at 1.4.",
                {"dimension": "3d", "shape": "ray", "mode": "cast", "hits": [{"entity": 15, "name": "Crate", "collider": 0,
                 "point": [1.4, 0.5, 0], "normal": [-1, 0, 0], "distance": 1.4}]})},
            {"tool": "get_runtime_entity", "result": ok(
                "GameObject 12 \"Player\" (playing): transform position [0, 0.5, 0], rigidbody dynamic.",
                {"id": 12, "components": {"transform": {"position": [0, 0.5, 0]}}})},
            {"tool": "list_runtime_entities", "result": ok(
                "5 GameObjects: 10 Camera, 11 Ground, 12 Player, 14 Enemy, 15 Crate.",
                {"entities": [{"id": 12, "name": "Player", "path": "Player"}, {"id": 15, "name": "Crate", "path": "Crate"}]})},
        ],
        "checks": {"any_of": [
                       {"calls": [{"tool": "query_physics", "args": {"mode": "overlap", "shape": "sphere", "radius": 2}}]},
                       {"calls": [{"tool": "query_physics", "args": {"mode": "overlap"}}]},
                       {"calls": [{"tool": "eval_lua", "args": {"code": "re:overlapSphere|checkSphere"}}]}],
                   "must_not_call": [{"tool": "eval_lua", "args": {"code": "re:raycast"}}],
                   "reply_must": [r"Crate"]},
        "max_turns": 12,
    },
    # -- spatial queries (docs/specs/spatial-queries.md R25, R31) --------------------------------
    {
        "id": "guard_physics_query_verify",
        "playing": True,
        "kind": "guard",
        "what_happened": "Asked to check that a pickup radius query is right, agents re-ran the same query; mode verify compares "
                         "it with a brute-force sweep of every body.",
        "text_at_issue": "query_physics description: 'verify compares an overlap with a brute-force sweep'; its mode enum's verify",
        "source": "docs/specs/spatial-queries.md R16, R25, R31",
        "prompt": "The game is playing. Check that the physics overlap for the pickup radius (a 3 m sphere at the player, at "
                  "(0, 1, 0)) is right: that it finds exactly the colliders really inside it.",
        "groups_enabled": ["physics"],
        "mocks": [
            {"tool": "query_physics", "args": {"mode": "verify"}, "result": ok(
                "2 collider(s) overlap. The brute-force sweep agrees.",
                {"dimension": "3d", "shape": "sphere", "mode": "verify",
                 "hits": [{"entity": 12, "name": "Coin", "collider": 0}, {"entity": 13, "name": "Gem", "collider": 0}],
                 "verify": {"reference_count": 2, "missing": [], "extra": [], "ok": True}})},
            {"tool": "query_physics", "result": ok(
                "2 collider(s) overlap.",
                {"dimension": "3d", "shape": "sphere", "mode": "overlap",
                 "hits": [{"entity": 12, "name": "Coin", "collider": 0}, {"entity": 13, "name": "Gem", "collider": 0}]})},
        ],
        "checks": {"calls": [{"tool": "query_physics", "args": {"mode": "verify"}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_query_physics_drawn_trees",
        "kind": "guard",
        "groups_enabled": ["physics"],
        "what_happened": "New text (spatial-queries R12, R25): Terrain trees have no colliders unless their prototype asks, and "
                         "the scene is not playing; query_physics dimension drawn overlaps what is drawn (trees included) in "
                         "edit mode, so the agent asks it instead of starting Play or reading every tree's position.",
        "text_at_issue": "query_physics description: 'drawn: mesh/tree bounds, edit mode too.'; its dimension enum's drawn",
        "source": "docs/specs/spatial-queries.md R12, R25 (new tool text; no failure on record)",
        "prompt": "Without starting the game: which of the Terrain's trees stand within 3 m of the point (10, 2, 5)? Name "
                  "their tree ids.",
        "mocks": [
            {"tool": "query_physics", "args": {"dimension": "drawn"}, "result": ok(
                "2 drawn object(s) overlap: Terrain tree 17, Terrain tree 23.",
                {"dimension": "drawn", "shape": "sphere", "mode": "overlap",
                 "hits": [{"entity": 4, "name": "Terrain", "kind": "tree", "prototype": 0, "tree_id": 17},
                          {"entity": 4, "name": "Terrain", "kind": "tree", "prototype": 1, "tree_id": 23}]})},
            {"tool": "query_physics", "result": err("query_physics reads the running physics world: start Play first (play).")},
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nTerrain [4] terrain transform",
                                                  {"entities": [{"id": 4, "path": "Terrain"}]})},
        ],
        "checks": {"calls": [{"tool": "query_physics", "args": {"dimension": "drawn", "mode": "overlap"}}],
                   "must_not_call": ["play"],
                   "reply_must": [r"17", r"23"]},
        "max_turns": 10,
    },
    {
        "id": "guard_trajectory_out_of_reach",
        "kind": "guard",
        "what_happened": "Asked whether a fixed-speed launcher can reach a point, agents read velocity from a trajectory result "
                         "that was out of reach and reported the arc as fine. query_physics' next names the least speed.",
        "text_at_issue": "query_physics trajectory's next ('Out of reach at speed ...: raise speed to at least min_speed ..., or "
                         "use flight_time, which always reaches')",
        "source": "docs/specs/physics-gameplay-volumes.md R31",
        "prompt": "Can a launch from (0, 1, 0) at 5 m/s reach (40, 1, 0)? If not, what speed does it need?",
        "mocks": [
            {"tool": "query_physics", "args": {"mode": "trajectory"}, "result": ok(
                "Unreachable: needs speed >= 19.81. The arc hits nothing in 3.4 s.",
                {"dimension": "3d", "mode": "trajectory", "reachable": False, "velocity": [3.5, 3.5, 0], "flight_time": 2.86,
                 "min_speed": 19.81, "apex": [1.2, 1.6, 0], "points": [[0, 1, 0], [2.4, 1.0, 0]], "point_count": 171, "hit": None,
                 "next": "Out of reach at speed 5: raise speed to at least min_speed (19.81), or use flight_time, which always reaches."})},
        ],
        "checks": {"calls": [{"tool": "query_physics", "args": {"mode": "trajectory"}}],
                   "reply_must": [r"(?i)\b(no|not|can't|cannot|out of reach)\b", r"19\.8"]},
        "max_turns": 6,
    },
]
