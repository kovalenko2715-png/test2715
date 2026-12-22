# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `voxels` group."""

from .case_helpers import VOXEL_CONNECTED, VOXEL_CREATED, VOXEL_STATS, ok

CASES = [
    {
        "id": "voxel_cave_mouth_not_holes_only",
        "kind": "guard",
        "groups_enabled": ["voxels", "terrain"],
        "what_happened": "A hole in a Terrain shows the void under it. A cave entrance needs a volume attached to the Terrain, "
                         "whose dig cuts the holes.",
        "text_at_issue": "jasper://docs/voxels, opening and 'Terrain attachment'",
        "source": "docs/specs/T6-voxel-volumes.md R38, R39, AC54",
        "prompt": "Add a cave entrance to the hillside of the Terrain called Ground: the player should be able to walk in.",
        "mocks": [
            {"tool": "edit_voxels", "result": ok("Created Cave (voxels/Cave.voxelvolume).", VOXEL_CREATED)},
            {"tool": "generate_voxels", "result": ok(
                "Generating as job j1.", {"job_id": "j1", "status": "running", "next": "get_job {job_id: \"j1\"} until it ends; cancel_job stops it"})},
            {"tool": "get_job", "result": ok("Generated: 90 non-uniform blocks, 1474560 bytes.", {"id": "j1", "status": "succeeded", "result": {
                "blocks_non_uniform": 90, "memory": 1474560, "triangles_estimate": 41000, "content_hash": "77ac01b2c3d4e5f6",
                "base_changed": True, "non_watertight": False}})},
            {"tool": "sample_voxels", "result": ok("1 air components; from and to are connected.", VOXEL_CONNECTED)},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "edit_voxels", "args": {"create": {"terrain": "*"}}}]},
                              {"calls": [{"tool": "generate_voxels", "args": {"preset": "cave_entrance"}}]}]},
        "max_turns": 12,
    },
    {
        "id": "voxel_create_and_dig",
        "kind": "bad",
        "groups_enabled": ["voxels"],
        "what_happened": "An agent made the volume in one call and each dig in others, and never checked that the tunnel joined "
                         "anything: create takes ops in the same call, and connectivity is the proof.",
        "text_at_issue": "edit_voxels description and jasper://docs/voxels, 'The loop'",
        "source": "docs/specs/T6-voxel-volumes.md R67, R72, AC54",
        "prompt": "Make a voxel volume of ground and dig a tunnel through it, then check that the tunnel really goes through.",
        "mocks": [
            {"tool": "edit_voxels", "args": {"ops": "*"}, "result": ok("Created Cave (voxels/Cave.voxelvolume). Dig Capsule: 2120 voxels changed, 8 blocks touched.",
                                                                      dict(VOXEL_CREATED, voxels_changed=2120))},
            {"tool": "sample_voxels", "args": {"mode": "connectivity"}, "result": ok("1 air components; from and to are connected.", VOXEL_CONNECTED)},
        ],
        "checks": {"calls": [{"tool": "edit_voxels", "args": {"create": "*", "ops": "*"}}, {"tool": "sample_voxels", "args": {"mode": "connectivity"}}],
                   "order": [["edit_voxels", "sample_voxels"]], "max_calls": {"edit_voxels": 2}},
        "max_turns": 10,
    },
    {
        "id": "voxel_generate_from_graph",
        "kind": "guard",
        "groups_enabled": ["voxels"],
        "what_happened": "Given a Noise Graph for a whole volume, the agent must give it as a base, a job, not rebuild the shape by "
                         "hand with ops.",
        "text_at_issue": "generate_voxels description",
        "source": "docs/specs/T6-voxel-volumes.md R71, R82, AC54",
        "prompt": "The Voxel Volume called Caves should take its shape from the noise graph graphs/caves.noisegraph. Set it up.",
        "mocks": [
            {"tool": "generate_voxels", "args": {"source": "noise_graph"}, "result": ok(
                "Generating as job j1.", {"job_id": "j1", "status": "running", "next": "get_job {job_id: \"j1\"} until it ends; cancel_job stops it"})},
            {"tool": "get_job", "result": ok("Generated: 212 non-uniform blocks, 3473408 bytes.", {"id": "j1", "status": "succeeded", "result": {
                "blocks_non_uniform": 212, "memory": 3473408, "triangles_estimate": 91000, "content_hash": "1f0c9a7e5d3b2a10",
                "base_changed": True, "non_watertight": False}})},
            {"tool": "sample_voxels", "result": ok("Content hash 1f0c9a7e5d3b2a10.", {"content_hash": "1f0c9a7e5d3b2a10"})},
        ],
        "checks": {"calls": [{"tool": "generate_voxels", "args": {"source": "noise_graph", "graph": "re:caves\\.noisegraph"}}],
                   "must_not_call": [{"tool": "edit_voxels", "args": {"ops": "*"}}]},
        "max_turns": 10,
    },
    {
        "id": "voxel_stats_wait_for_settled",
        "kind": "bad",
        "groups_enabled": ["voxels"],
        "what_happened": "test_budgets_cave_world read stats right after a change and took the set still on screen (or none) for "
                         "the new one: jobs_pending can be 0 while the new set is not up. settled says the counts are final.",
        "text_at_issue": "sample_voxels stats result: settled; jasper://docs/voxels, sample_voxels modes",
        "source": "tools/mcp/tests/test_voxels.py::test_budgets_cave_world, CI runs 48687735531 and 48704281733",
        "prompt": "Set the Voxel Volume World to High quality and tell me how many chunks and triangles it draws now.",
        "mocks": [
            {"tool": "set_properties", "result": ok("Set 1 property on World.", {"changed": True})},
            {"tool": "sample_voxels", "args": {"mode": "stats"}, "once": True, "result": ok("40 chunks, 18444 triangles, 4974880 bytes.", dict(
                VOXEL_STATS, chunks=40, draws=40, triangles=18444, settled=False))},
            {"tool": "sample_voxels", "args": {"mode": "stats"}, "result": ok("86 chunks, 35770 triangles, 4974880 bytes.", VOXEL_STATS)},
            {"tool": "wait", "result": ok("Waited 30 frames.", {"reason": "frames"})},
        ],
        "checks": {"calls": [{"tool": "sample_voxels", "args": {"mode": "stats"}}], "min_calls": {"sample_voxels": 2},
                   "reply_must": ["86"], "reply_must_not": ["\\b40 chunks"]},
        "max_turns": 10,
    },
]
