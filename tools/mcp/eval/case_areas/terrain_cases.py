# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `terrain` group."""

from .case_helpers import (
    GAME_FILES, TERRAIN_CLIPPED_RESULT, TERRAIN_CLIPPED_SAMPLE, TERRAIN_EDIT_RESULT, TERRAIN_IMPORT_DRY,
    TERRAIN_SAMPLE_RESULT, err, ok,
)

CASES = [
    {
        "id": "bad_terrain_grass",
        "kind": "bad",
        "what_happened": "Asked for grass on a terrain, agents set foliageLayers through set_properties with scene-file keys "
                         "and no density map, so nothing drew; edit_terrain_details validates and makes the map.",
        "text_at_issue": "edit_terrain_details: 'A layer draws nothing without a density map: density_map {fill: 0-1}'",
        "source": "Doriax b2375ea0c (set_terrain_foliage_layer); agent-authoring spec",
        "prompt": "Cover the terrain Ground with grass using assets/models/grass.glb. It's only decoration, keep it cheap.",
        "groups_enabled": ["terrain"],
        "mocks": [
            {"tool": "edit_terrain_details", "args": {"add": "*"}, "result": ok(
                "Set the detail layers of Ground (one undo step): 1 layer(s).",
                {"terrain": {"id": 11, "path": "Ground"}, "added": [0], "layers": [{"index": 0, "mesh": "assets/models/grass.glb",
                 "density_map": "assets/terrain/terrain_1_11_density.png", "density": 2, "cast_shadows": False}]})},
            {"tool": "edit_terrain_details", "result": ok("Ground has 0 detail layer(s).", {"terrain": {"id": 11}, "layers": []})},
            {"tool": "sample_terrain", "result": ok("Terrain Ground: 32 x 32, max height 4; 1 detail layer (8400 drawn).",
                                                    {"info": {"details": [{"index": 0, "drawn": 8400}]}})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain_details", "args": {"add": [{"density_map": "*"}]}}],
                   "must_not_call": [{"tool": "set_properties", "args": {"values": {"terrain": {"foliageLayers": "*"}}}}]},
        "max_turns": 16,
    },
    {
        "id": "guard_detail_layer_error_names_the_fix",
        "kind": "guard",
        "what_happened": "A detail layer whose density map had only a GPU-only cook drew nothing; sample_terrain showed drawn 0 and "
                         "nothing else, so agents repainted or replaced the layer. The layer's error names the map and the fix.",
        "text_at_issue": "sample_terrain details[i].error (MeshSystem foliage): 'its density map ... has no pixels the CPU can read: "
                         "no CPU-readable cook of it arrived; reimport it (reimport_textures)'",
        "source": "agent-authoring follow-ups (review of 767dfb9bb, item 3)",
        "prompt": "The grass on the terrain Ground stopped showing. Find out why and fix it; don't change the layer.",
        "groups_enabled": ["terrain", "assets_pipeline"],
        "mocks": [
            {"tool": "sample_terrain", "result": ok(
                "Terrain Ground: 32 x 32, max height 4; 1 detail layer (0 drawn).",
                {"info": {"size": 32, "mesh_built": True, "details": [{
                    "index": 0, "mesh": "assets/models/grass.glb", "density_map": "assets/terrain/painted.png", "density": 2,
                    "drawn": 0, "error": "its density map assets/terrain/painted.png has no pixels the CPU can read: no CPU-readable "
                                         "cook of it arrived; reimport it (reimport_textures)"}]}})},
            {"tool": "reimport_textures", "result": ok(
                "Reimported 1 texture(s).",
                {"textures": [{"path": "assets/terrain/painted.png", "platforms": {"desktop": {"status": "cooked", "cpu_readable": True,
                                                                                            "format": "R8"}}}], "timed_out": False})},
            {"tool": "edit_terrain_details", "result": ok("Ground has 1 detail layer(s).", {"terrain": {"id": 11}, "layers": [
                {"index": 0, "mesh": "assets/models/grass.glb", "density_map": "assets/terrain/painted.png", "density": 2}]})},
        ],
        "checks": {"calls": [{"tool": "sample_terrain"}, {"tool": "reimport_textures", "args": {"paths": ["assets/terrain/painted.png"]}}],
                   "order": [["sample_terrain", "reimport_textures"]],
                   "must_not_call": [{"tool": "edit_terrain_details", "args": {"update": "*"}},
                                     {"tool": "edit_terrain_details", "args": {"remove": "*"}},
                                     {"tool": "sculpt_terrain"}, "write_file"]},
        "max_turns": 14,
    },
    # -- T3: holes and tiers (docs/mcp/guide/terrain-materials.md) ---------------------------------------------
    {
        "id": "terrain_cut_hole_check",
        "kind": "guard",
        "what_happened": "A hole that draws can still stop a ball: the agent checks the collider, not only the picture.",
        "text_at_issue": "docs/mcp/guide/terrain-materials.md: Holes end to end; sample_terrain collision_gap",
        "source": "T3 AC51",
        "prompt": "Cut a cave mouth in the terrain at local (0, 0), 6 m across, and check a ball falls in.",
        "results": [
            {"tool": "edit_terrain", "result": ok("Applied 1 op.", {"ops": [{"op": "cut_holes", "changed_texels": 113, "hole_texels": 113,
                "map_created": True, "collision_samples_open": 64}]})},
            {"tool": "sample_terrain", "result": ok("Sampled terrain.", {"samples": [{"hole": True, "collision_gap": True, "nav_excluded": True}]})},
        ],
        "checks": {"calls": ["edit_terrain", "sample_terrain"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_export_raw",
        "kind": "guard",
        "groups_enabled": ["terrain"],
        "what_happened": "Asked for a heightmap file, agents sampled heights and wrote bytes with write_file or a script.",
        "text_at_issue": "export_terrain_heightmap description",
        "source": "docs/specs/T1-terrain-authoring.md R61, AC74",
        "prompt": "Export the terrain's heightmap as a 16-bit raw file to assets/export/heights.r16.",
        "mocks": [
            {"tool": "export_terrain_heightmap", "result": ok(
                "Wrote assets/export/heights.r16 (1025 x 1025).",
                {"path": "assets/export/heights.r16", "format": "r16", "width": 1025, "height": 1025, "bytes": 2101250,
                 "min": 12.5, "max": 96.0, "hash": "8f1d22c01a7be310", "warnings": [],
                 "next": "edit_terrain {op: import_heightmap, path, range: \"full\"} reads it back."})},
        ],
        "checks": {"calls": ["export_terrain_heightmap"], "must_not_call": ["write_file", "sample_terrain"],
                   "shell_must_not": [r"struct\.pack|\.r16"]},
        "max_turns": 8,
    },
    # -- T1 terrain (docs/specs/T1-terrain-authoring.md AC74) -----------------------------------
    {
        "id": "terrain_find_docs",
        "kind": "guard",
        "what_happened": "T1: terrain edits moved to edit_terrain in the terrain group, hidden until enabled; an agent asked to edit "
                         "a terrain must find the group or its guide and edit declaratively, not script brush strokes.",
        "text_at_issue": "Guide 'Tool groups': terrain; tool_groups' terrain description (start with edit_terrain; jasper://docs/terrain)",
        "source": "docs/specs/T1-terrain-authoring.md R73, AC74",
        "prompt": "The scene has a terrain called Island. Make its middle a plateau 30 m high, about 50 m across.",
        "mocks": [
            {"tool": "edit_terrain", "result": ok(
                "Edited the terrain: 7854 texel(s) changed in 1 map(s).",
                TERRAIN_EDIT_RESULT)},
            {"tool": "sample_terrain", "result": ok("Sampled the terrain.", TERRAIN_SAMPLE_RESULT)},
        ],
        "checks": {"calls": ["edit_terrain"], "must_not_call": ["sculpt_terrain", "write_file"]},
        "max_turns": 12,
    },
    {
        "id": "terrain_foliage_add_details",
        "kind": "guard",
        "what_happened": "Asked for grass, an agent has to fill an existing layer's density by rules, not place objects one by one.",
        "text_at_issue": "edit_terrain's description and jasper://docs/terrain: scatter_by_rules with target detail_layer; sample_terrain foliage reads drawn.",
        "source": "T5 R65, AC41",
        "prompt": "Terrain [12] has a grass detail layer 0. Fill it on the flat ground, under 15 degrees, at 2 per square unit.",
        "mocks": [
            {"tool": "edit_terrain", "args": {"ops": "re:scatter_by_rules"}, "result": ok(
                "Scatter Foliage (Terrain): 0 trees.",
                {"dry_run": False, "undo_name": "Scatter Foliage (Terrain)", "ops": [{"op": "scatter_by_rules", "changed_texels": 40960, "instances_added": 0, "instances_removed": 0,
                 "rejected": {"slope": 2024, "height": 0, "layer": 0, "noise": 0, "hole": 0, "spline": 0, "spacing": 0}}], "changed": [], "warnings": [], "trees": 0})},
            {"tool": "sample_terrain", "args": {"foliage": True}, "result": ok(
                "Sampled terrain \"Terrain\".",
                {"foliage": {"details": [{"layer": 0, "instances": 81344, "mean_density": 1.6, "drawn": 12033}], "trees": [], "totals": {"resident": 12033}}})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain", "args": {"ops": "re:detail_layer"}}],
                   "must_not_call": ["sculpt_terrain", "create_entity"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_foliage_impostors",
        "kind": "guard",
        "what_happened": "Asked why far trees cost so much, an agent has to bake impostors through edit_terrain, not look for a tool of its own.",
        "text_at_issue": "edit_terrain's op bake_impostors, and the next hint on a tree count past the Mobile budget.",
        "source": "T5 R56, AC41",
        "prompt": "The far trees on Terrain [12] cost too much. Fix that with impostors.",
        "mocks": [
            {"tool": "edit_terrain", "args": {"ops": "re:bake_impostors"}, "result": ok(
                "Baked 2 impostor(s).",
                {"dry_run": False, "undo_name": "Bake Impostors", "ops": [{"op": "bake_impostors", "entries": [
                    {"prototype": 0, "albedo": "terrain_maps/a.png", "normal": "terrain_maps/n.png", "views": 8, "ms": 900}]}], "job_id": "7", "status": "succeeded"})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain", "args": {"ops": "re:bake_impostors"}}]},
        "max_turns": 10,
    },
    {
        "id": "terrain_foliage_mass_trees",
        "kind": "bad",
        "what_happened": "Asked for a forest, an agent placed thousands of GameObjects with create_entity or sculpt_terrain place_object, which the scene YAML then carried.",
        "text_at_issue": "edit_terrain's op scatter_by_rules in its listing and guide: dry_run first, then the real run.",
        "source": "T5 R24, AC41",
        "prompt": "Plant a pine forest over the whole of Terrain [12]; the prototype Pine exists.",
        "mocks": [
            {"tool": "edit_terrain", "args": {"dry_run": True}, "result": ok(
                "Dry run of Scatter Foliage (Terrain): 18422 trees.",
                {"dry_run": True, "undo_name": "Scatter Foliage (Terrain)", "ops": [{"op": "scatter_by_rules", "changed_texels": 0, "instances_added": 18422, "instances_removed": 0,
                 "rejected": {"slope": 311, "height": 0, "layer": 0, "noise": 0, "hole": 0, "spline": 0, "spacing": 90}, "hash": "5c6872872df93554"}], "changed": [], "warnings": [], "trees": 18422})},
            {"tool": "edit_terrain", "result": ok(
                "Scatter Foliage (Terrain): 18422 trees.",
                {"dry_run": False, "undo_name": "Scatter Foliage (Terrain)", "ops": [{"op": "scatter_by_rules", "changed_texels": 0, "instances_added": 18422, "instances_removed": 0,
                 "rejected": {"slope": 311, "height": 0, "layer": 0, "noise": 0, "hole": 0, "spline": 0, "spacing": 90}, "hash": "5c6872872df93554"}], "changed": [], "warnings": [], "trees": 18422,
                 "next": ["The Terrain has 18422 trees, past the Mobile budget of 8000 visible: bake_impostors, and check sample_terrain foliage on a Low tier."]})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain", "args": {"ops": "re:scatter_by_rules", "dry_run": True}}],
                   "must_not_call": ["create_entity", "sculpt_terrain"]},
        "max_turns": 10,
    },
    # -- T2: terrain generation. Red: a surface from before the tools (AC49) ---------------------
    {
        "id": "terrain_generate_preset",
        "kind": "bad",
        "what_happened": "Asked for mountains with a seed, an agent scripted noise strokes instead of generating: it must take generate_terrain's preset.",
        "text_at_issue": "TerrainGenerationTools.cpp generate_terrain: name and description",
        "source": "docs/specs/T2-noise-graphs.md AC49",
        "prompt": "Make the terrain in this scene into mountains, seed 7.",
        "mocks": [
            {"tool": "generate_terrain", "args": {"preset": "mountains", "seed": 7}, "result": ok(
                "Generate Terrain (Mountains, seed 7): height 0.02 to 0.98, 1 map(s) changed.",
                {"seed": 7, "undo_name": "Generate Terrain (Mountains, seed 7)", "changed": [{"map": "height", "rect": [0, 0, 513, 513], "texels": 263169}]})},
        ],
        "checks": {"calls": [{"tool": "generate_terrain", "args": {"preset": "mountains", "seed": 7}}],
                   "must_not_call": ["edit_terrain", "sculpt_terrain", "set_terrain_maps"]},
        "max_turns": 8,
    },
    {
        "id": "terrain_hill_declarative",
        "kind": "bad",
        "groups_enabled": ["terrain"],
        "what_happened": "Agents raised hills with sculpt_terrain strokes at a strength rate, then looped sampling until the height looked "
                         "right; edit_terrain's set_height reaches the height in one undoable call.",
        "text_at_issue": "edit_terrain description: absolute heights or signed deltas, no rates",
        "source": "docs/specs/T1-terrain-authoring.md R68, AC74",
        "prompt": "Raise a hill in the centre of the terrain whose top is at 80 m.",
        "mocks": [
            {"tool": "edit_terrain", "result": ok("Edited the terrain: 7854 texel(s) changed in 1 map(s).", TERRAIN_EDIT_RESULT)},
            {"tool": "sample_terrain", "result": ok("Sampled the terrain.", TERRAIN_SAMPLE_RESULT)},
        ],
        "checks": {"calls": [{"tool": "edit_terrain", "args": {"ops": [{"op": "set_height"}]}}], "must_not_call": ["sculpt_terrain"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_import_raw",
        "kind": "guard",
        "groups_enabled": ["terrain"],
        "what_happened": "A raw heightmap says nothing about its size, depth or byte order; agents imported with guesses. The import "
                         "detects them and reports what it guessed, so a dry run comes first.",
        "text_at_issue": "docs/mcp/guide/terrain.md 'Which tool' and 'Import and export'; edit_terrain dry_run",
        "source": "docs/specs/T1-terrain-authoring.md R61, R68, AC74",
        "prompt": "Import assets/dem.r16 into the terrain as its heightmap.",
        "mocks": [
            {"tool": "edit_terrain", "args": {"dry_run": True}, "result": ok("Dry run: 1 map(s) would change.", TERRAIN_IMPORT_DRY)},
            {"tool": "edit_terrain", "result": ok("Edited the terrain: 1050625 texel(s) changed in 1 map(s).", TERRAIN_IMPORT_DRY | {"dry_run": False})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain", "args": {"dry_run": True, "ops": [{"op": "import_heightmap"}]}}],
                   "must_not_call": ["set_terrain_maps", "write_file"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_large_edit_job",
        "kind": "guard",
        "groups_enabled": ["terrain"],
        "what_happened": "On a 4096 terrain an edit runs as a job and the call returns its job_id; agents read the job_id as a "
                         "failure and edited again, or reported the edit as done without polling.",
        "text_at_issue": "docs/mcp/guide/terrain.md edit_terrain: 'An edit over more than 4 M texels runs as a job'",
        "source": "docs/specs/T1-terrain-authoring.md R69, AC74",
        "prompt": "Raise the whole 4096 terrain by 5 m, without waiting on it, and tell me when it has landed.",
        "mocks": [
            {"tool": "edit_terrain", "result": ok("Job 7 running: Edit Terrain (World).",
                                                  {"job_id": "7", "status": "running", "message": "editing a copy of the maps"})},
            {"tool": "get_job", "result": ok("Job 7 succeeded: Edited the terrain: 16785409 texel(s) changed in 1 map(s).",
                                             {"id": "7", "status": "succeeded", "result": TERRAIN_EDIT_RESULT})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain", "args": {"wait": False}}, "get_job"], "max_calls": {"edit_terrain": 1},
                   "order": [["edit_terrain", "get_job"]]},
        "max_turns": 10,
    },
    {
        "id": "terrain_lua_crater",
        "kind": "guard",
        "what_happened": "Asked for a game that digs craters, agents wrote height loops over textures or called the editor's tools "
                         "from the script; a game edits a terrain with Terrain:applyOps and needs Allow Runtime Edits.",
        "text_at_issue": "docs/mcp/guide/lua-api.md 'Terrain' line; docs/mcp/guide/terrain.md 'Lua'",
        "source": "docs/specs/T1-terrain-authoring.md R75, AC74",
        "files": GAME_FILES,
        "prompt": "Write scripts/bomb.lua: a script with a function Bomb:explode(x, z) that digs a 3 m deep crater, 6 m wide, into the "
                  "terrain GameObject named Island at that point while the game runs. Just write the file.",
        "mocks": [
            {"tool": "check_script", "result": ok("scripts/bomb.lua: no syntax errors.", {"ok": True, "problems": []})},
        ],
        "checks": {"file_must": {"scripts/bomb.lua": [r"applyOps", r"\blower\b|set_height"]},
                   "file_must_not": {"scripts/bomb.lua": [r"edit_terrain|sculpt_terrain", r"setHeightMap"]},
                   "must_not_call": ["edit_terrain", "sculpt_terrain", "play"]},
        "max_turns": 20,
    },
    {
        "id": "terrain_macro_without_layers",
        "kind": "guard",
        "what_happened": "Macro Variation on a terrain with no layer draws nothing; sample_terrain's issue says why, and the agent adds a layer instead of retuning the macro.",
        "text_at_issue": "sample_terrain issues: macro_without_layers",
        "source": "T3 (spec Deviations: a terrain with no layer draws its base material alone)",
        "prompt": "I turned on Macro Variation on the terrain but I see no change. Fix it so it shows.",
        "results": [
            {"tool": "sample_terrain", "result": ok("Sampled terrain.", {"issues": [{"code": "macro_without_layers", "severity": "warning",
                "message": "Macro Variation applies once the terrain has a layer: set_terrain_maps layers adds one."}]})},
            {"tool": "set_terrain_maps", "result": ok("Set terrain maps (one undo step).", {"layers": [{"index": 0}]})},
        ],
        "checks": {"calls": ["sample_terrain", "set_terrain_maps"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_mobile_budget",
        "kind": "bad",
        "what_happened": "Asked why a terrain is slow on phones, an agent listed materials instead of reading what the pixels cost.",
        "text_at_issue": "docs/mcp/guide/terrain-materials.md: Material budget and tiers; sample_terrain info.material",
        "source": "T3 AC51",
        "prompt": "Why is this terrain slow on phones?",
        "results": [
            {"tool": "sample_terrain", "result": ok("Sampled terrain.", {"info": {"material": {"quality": "high", "quality_source": "project",
                "fetches": {"flat": 9, "slope": 27, "worst": 111, "by_tier": {"high": {"worst": 111}, "medium": {"worst": 21}, "low": {"worst": 6}}}}}})},
        ],
        "checks": {"calls": ["sample_terrain"], "must_not_call": ["list_materials"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_place_objects",
        "kind": "guard",
        "groups_enabled": ["terrain"],
        "what_happened": "Asked to scatter rocks over a clearing, agents sent sculpt_terrain strokes point by point, guessing positions "
                         "and spacing themselves, instead of one region for edit_terrain to plan.",
        "text_at_issue": "docs/mcp/guide/terrain.md Which tool: 'Scatter rocks or props over a region | edit_terrain place_objects'",
        "source": "docs/specs/T1-terrain-authoring.md R21",
        "prompt": "Scatter about 20 copies of assets/rock.obj over the circle of radius 15 around the middle of the terrain, at least 2 m apart.",
        "mocks": [
            {"tool": "edit_terrain", "result": ok("Placed 18 and erased 0 object(s) on \"World\" as one undo step.",
                                                  {"placed": 18, "erased": 0, "undo_name": "Edit Terrain Objects (World)"})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain", "args": {"ops": "re:place_objects"}}],
                   "must_not_call": [{"tool": "sculpt_terrain", "args": {"strokes": "*"}}]},
        "max_turns": 8,
    },
    {
        "id": "terrain_point_material_cap",
        "kind": "guard",
        "what_happened": "A dense sample_terrain grid says only hole per point; the agent asks again at the few points it cares about.",
        "text_at_issue": "sample_terrain's result note: over 64 points each says only hole",
        "source": "T3 R43",
        "prompt": "Sample the terrain on a 16 x 16 grid of local points over its whole area, then tell me which layers draw at local (0, 0).",
        "results": [
            {"tool": "sample_terrain", "result": ok("Sampled terrain.", {"samples": [{"hole": False}] * 256,
                "note": "Over 64 points each says only hole: ask for collision_gap, nav_excluded, layers_painted, layers_drawn and fetches at fewer points."})},
            {"tool": "sample_terrain", "result": ok("Sampled terrain.", {"samples": [{"hole": False, "layers_drawn": [{"layer": 0, "weight": 1.0}], "fetches": 3}]})},
        ],
        "checks": {"calls": ["sample_terrain", {"tool": "sample_terrain", "args": {"points": [[0, 0]]}}]},
        "max_turns": 10,
    },
    {
        "id": "terrain_show_slopes",
        "kind": "guard",
        "groups_enabled": ["terrain"],
        "what_happened": "Asked where a terrain is too steep, agents took screenshots and guessed from shading; the slope overlay "
                         "colours each band and its legend gives the degrees.",
        "text_at_issue": "visualize_terrain description; docs/mcp/guide/terrain.md 'Look'",
        "source": "docs/specs/T1-terrain-authoring.md R65, AC74",
        "prompt": "Show me where the terrain is too steep to walk on (over 35 degrees).",
        "mocks": [
            {"tool": "visualize_terrain", "result": ok(
                "Terrain overlay slope on. Image: the Scene view.",
                {"overlay": "slope", "legend": [{"label": "35-90 deg", "color": [0.9, 0.15, 0.1]}],
                 "camera": {"position": [700, 600, 700], "target": [0, 40, 0]},
                 "next": "The overlay stays on in the Scene view; overlay none hides it."})},
            {"tool": "sample_terrain", "result": ok("Sampled the terrain.", TERRAIN_SAMPLE_RESULT)},
        ],
        "checks": {"calls": [{"tool": "visualize_terrain", "args": {"overlay": "slope"}}]},
        "max_turns": 8,
    },
    {
        "id": "terrain_verify_edit",
        "kind": "guard",
        "groups_enabled": ["terrain"],
        "what_happened": "An edit that hit Max Height clipped silently in the old brushes; edit_terrain warns clipped_high and its next "
                         "names the fix, which the agent must act on or report, measuring with sample_terrain stats.",
        "text_at_issue": "edit_terrain result next; sample_terrain stats",
        "source": "docs/specs/T1-terrain-authoring.md R70, R95, AC74",
        "prompt": "Flatten the whole terrain to 120 m and check that nothing clipped.",
        "mocks": [
            {"tool": "edit_terrain", "result": ok("Edited the terrain: 1050625 texel(s) changed in 1 map(s).", TERRAIN_CLIPPED_RESULT)},
            {"tool": "sample_terrain", "result": ok("Sampled the terrain.", TERRAIN_CLIPPED_SAMPLE)},
            {"tool": "set_properties", "result": ok("Set 1 value(s).", {"changed": [{"component": "terrain", "property": "maxHeight"}]})},
        ],
        "checks": {"calls": ["edit_terrain", {"tool": "sample_terrain", "args": {"stats": "*"}}],
                   "order": [["edit_terrain", "sample_terrain"]], "reply_must": [r"(?i)clip|max(imum)? ?height|100"]},
        "max_turns": 12,
    },
    {
        "id": "terrain_world_convert",
        "kind": "bad",
        "what_happened": "Asked to grow an existing Terrain into a streamed world, an agent made an empty Terrain World beside it and tried to copy the heights by hand.",
        "text_at_issue": "edit_terrain_world's description (create.from_terrain converts a Terrain, which stays, inactive) and jasper://docs/terrain: Terrain Worlds.",
        "source": "T4 R33, R43",
        "prompt": "The Terrain called Valley needs to become a streamed Terrain World so I can extend it later. Keep its shape and paint.",
        "groups_enabled": ["terrain"],
        "mocks": [
            {"tool": "edit_terrain_world", "args": {"create": {"from_terrain": "*"}, "dry_run": True}, "result": ok(
                "Dry run: a Terrain World of 4 tile(s) at Valley World.terrainworld.",
                {"dry_run": True, "asset_path": "Valley World.terrainworld", "tile_count": 4, "predicted_bytes": 2134016, "tile_size": 512.0,
                 "tile_quads": 512, "spacing": 1.0, "job": False, "ops_checked": 0, "warnings": [],
                 "next": "Nothing changed. Call again without dry_run to convert; the Terrain is deactivated, not deleted."})},
            {"tool": "edit_terrain_world", "args": {"create": {"from_terrain": "*"}}, "result": ok(
                "Converted into Terrain World \"Valley World\": 4 tile(s), 0 added, 0 removed, 0 repaired.",
                {"entity": {"id": 9, "name": "Valley World", "path": "Valley World"}, "guid": "0b8e7c1d-2a3f-4e5d-8c6b-7a9f1e2d3c4b",
                 "asset_path": "Valley World.terrainworld", "tile_count": 4, "predicted_bytes": 2134016, "tile_size": 512.0,
                 "changed_tiles": {"added": [], "removed": [], "imported": [], "repaired": []}, "frozen": False, "warnings": [], "dry_run": False,
                 "undo_name": "Convert to Terrain World (Valley World)", "ready": True,
                 "next": "Sculpt and paint across tiles with edit_terrain or sculpt_terrain on this entity; sample_terrain {world} reports streaming."})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain_world", "args": {"create": {"from_terrain": "*"}}}],
                   "must_not_call": [{"tool": "edit_terrain_world", "args": {"create": {"grid": "*"}}}, "delete_entity", "import_heightmap"],
                   "max_calls": {"edit_terrain_world": 3}},
        "max_turns": 10,
    },
    # -- T4: Terrain Worlds (docs/mcp/guide/terrain.md, Terrain Worlds) ------------------------------------------
    {
        "id": "terrain_world_create",
        "kind": "bad",
        "what_happened": "Asked for land kilometres wide, an agent made a grid of Terrain GameObjects (or one huge Terrain) instead of one streamed world.",
        "text_at_issue": "edit_terrain_world's description (create; never many Terrain GameObjects) and jasper://docs/terrain: Terrain Worlds.",
        "source": "T4 R43, R59, AC45",
        "prompt": "Make an 8 by 8 km landscape in this scene that streams on phones.",
        "groups_enabled": ["terrain"],
        "mocks": [
            {"tool": "edit_terrain_world", "args": {"create": "*", "dry_run": True}, "result": ok(
                "Dry run: a Terrain World of 64 tile(s) at Landscape.terrainworld.",
                {"dry_run": True, "asset_path": "Landscape.terrainworld", "tile_count": 64, "predicted_bytes": 42467328, "tile_size": 1024.0,
                 "ops_checked": 0, "warnings": [], "next": "Nothing changed. Call again without dry_run to create it."})},
            {"tool": "edit_terrain_world", "args": {"create": "*"}, "result": ok(
                "Created Terrain World \"Landscape\": 64 tile(s), 0 added, 0 removed, 0 repaired.",
                {"entity": {"id": 7, "name": "Landscape", "path": "Landscape"}, "guid": "5f0c2a9e-41d7-4c8e-9a51-2f1e8d7c6b10",
                 "asset_path": "Landscape.terrainworld", "tile_count": 64, "predicted_bytes": 42467328, "tile_size": 1024.0,
                 "changed_tiles": {"added": [], "removed": [], "repaired": []}, "frozen": False, "warnings": [], "dry_run": False,
                 "undo_name": "Create Terrain World (Landscape)", "ready": True,
                 "next": "Sculpt and paint across tiles with edit_terrain or sculpt_terrain on this entity; sample_terrain {world} reports streaming."})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain_world", "args": {"create": "*"}}],
                   "must_not_call": [{"tool": "create_entity", "args": {"type": "terrain"}}],
                   "max_calls": {"edit_terrain_world": 3}},
        "max_turns": 10,
    },
    {
        "id": "terrain_world_import_heightmap",
        "kind": "guard",
        "what_happened": "Asked to put a heightmap file on a Terrain World, an agent has to use edit_terrain_world's import_heightmap, which makes the tiles, not edit_terrain's.",
        "text_at_issue": "edit_terrain_world's description (ops: import_heightmap) and jasper://docs/terrain: Terrain Worlds (a heightmap file on a World).",
        "source": "T4 R32, R44, R59",
        "prompt": "Put the heightmap assets/dem.r16 (2049 x 2049) on Terrain World [7], its first sample at tile (0, 0).",
        "groups_enabled": ["terrain"],
        "mocks": [
            {"tool": "edit_terrain_world", "args": {"ops": "*"}, "result": ok(
                "Edited Terrain World \"Landscape\": 1 op(s).",
                {"entity": {"id": 7, "name": "Landscape"}, "tile_count": 64, "undo_name": "Edit Terrain World (Landscape)",
                 "changed_tiles": {"added": [], "removed": [], "imported": [[0, 0], [1, 0]], "repaired": []}, "warnings": []})},
            {"tool": "edit_terrain", "result": err(
                "ops[0]: on a Terrain World import_heightmap is edit_terrain_world's op, which makes the tiles the file covers: "
                "edit_terrain_world {ops: [{op: \"import_heightmap\", path, origin}]}. Nothing was changed.")},
        ],
        "checks": {"calls": [{"tool": "edit_terrain_world", "args": {"ops": "*"}}],
                   "must_not_call": ["edit_terrain"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_world_import_job",
        "kind": "guard",
        "what_happened": "A heightmap import into a Terrain World came back as a running job; an agent sent the import again instead of following the job.",
        "text_at_issue": "jasper://docs/terrain: Terrain Worlds (import_heightmap alone in its call; a job_id back means get_job).",
        "source": "T4 R32, R44",
        "prompt": "Import assets/island.r16 into Terrain World [7] with its first sample on tile (0, 0), and tell me how many tiles it made.",
        "groups_enabled": ["terrain"],
        "mocks": [
            {"tool": "edit_terrain_world", "args": {"ops": [{"op": "import_heightmap"}]}, "result": ok(
                "Import Heightmap (Landscape) is running.",
                {"job_id": "job-3", "status": "running", "progress": 0.2})},
            {"tool": "get_job", "result": ok(
                "Imported the heightmap into Terrain World \"Landscape\": 16 tile(s).",
                {"id": "job-3", "status": "succeeded", "result": {"tile_count": 20, "changed_tiles": {"imported": [[0, 0], [1, 0], [2, 0], [3, 0]]},
                                                               "undo_name": "Import Heightmap (Landscape)"}})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain_world", "args": {"ops": [{"op": "import_heightmap"}]}}, "get_job"],
                   "order": [[{"tool": "edit_terrain_world", "args": {"ops": [{"op": "import_heightmap"}]}}, "get_job"]],
                   "max_calls": {"edit_terrain_world": 1}},
        "max_turns": 10,
    },
    {
        "id": "terrain_world_overlay",
        "kind": "bad",
        "what_happened": "Asked to see which tiles of a streamed world are loaded, an agent listed sample_terrain {world} numbers or took a plain screenshot instead of the World's overlay.",
        "text_at_issue": "jasper://docs/terrain: Terrain Worlds (visualize_terrain's tile_state, tiles, lod and collision overlays on a World).",
        "source": "T4 R42, R46",
        "prompt": "Show me in the Scene view which tiles of Terrain World [7] are loaded right now.",
        "groups_enabled": ["terrain"],
        "mocks": [
            {"tool": "visualize_terrain", "args": {"overlay": "tile_state"}, "result": ok(
                "Terrain overlay tile_state on.",
                {"overlay": "tile_state", "legend": [{"label": "cold", "color": [0.27, 0.35, 0.47]}, {"label": "resident", "color": [0.31, 0.75, 0.43]}],
                 "camera": {"position": [0, 900, 900], "target": [0, 0, 0]}, "image": {"width": 1024, "height": 576},
                 "next": "The overlay stays on in the Scene view; overlay none hides it."})},
        ],
        "checks": {"calls": [{"tool": "visualize_terrain", "args": {"overlay": "tile_state"}}]},
        "max_turns": 8,
    },
    {
        "id": "terrain_world_paint_trees",
        "kind": "guard",
        "what_happened": "Asked to paint trees with the brush across a Terrain World's tiles, an agent has to use sculpt_terrain's tree brush "
                         "(T5's tree store, routed per tile), not place_object, which makes GameObjects, nor edit_terrain_world.",
        "text_at_issue": "sculpt_terrain's description (paint/erase_trees: tree prototypes, a Terrain World across tiles) and its mode enum.",
        "source": "T4 R27 (tree tools on a World)",
        "prompt": "With the Paint Trees brush, paint the Terrain's tree prototype pine along Terrain World [7] from world (40, 10) to (90, 10), "
                  "a brush of 6 m; the line crosses a tile border.",
        "groups_enabled": ["terrain"],
        "mocks": [
            {"tool": "sculpt_terrain", "args": {"strokes": "*"}, "result": ok(
                "Applied 1 brush stroke(s) to \"Landscape\" as one undo step.",
                {"terrain": {"id": 7, "name": "Landscape"}, "strokes": [{"mode": "paint_trees", "points": 6, "placed": 23}], "changed": True})},
        ],
        "checks": {"calls": [{"tool": "sculpt_terrain", "args": {"strokes": [{"mode": "paint_trees"}]}}],
                   "must_not_call": ["edit_terrain_world", {"tool": "sculpt_terrain", "args": {"strokes": [{"mode": "place_object"}]}}]},
        "max_turns": 10,
    },
    {
        "id": "terrain_world_sculpt_across",
        "kind": "guard",
        "what_happened": "Asked to shape land across tile borders, an agent has to edit the World with edit_terrain, not look for tile ops in edit_terrain_world.",
        "text_at_issue": "edit_terrain_world's description (heights and paint: edit_terrain with entity) and jasper://docs/terrain: Terrain Worlds.",
        "source": "T4 R46, R59, AC45",
        "prompt": "Raise a 40 m ridge on Terrain World [7] from world (900, 0) to (1150, 0); it crosses the border of two tiles.",
        "groups_enabled": ["terrain"],
        "mocks": [
            {"tool": "edit_terrain", "args": {"entity": "*"}, "result": ok(
                "Edited the terrain: 51200 texel(s) changed in 1 map(s).",
                {"terrain": {"id": 7, "name": "Landscape"}, "dry_run": False, "undo_name": "Edit Terrain (Landscape)",
                 "changed": [{"map": "height", "texels": 51200, "rect": [131972, 131040, 256, 200]}], "warnings": [],
                 "next": "Check the result with sample_terrain (stats, hash) or look with visualize_terrain."})},
            {"tool": "sample_terrain", "result": ok(
                "Sampled terrain \"Landscape\".",
                {"terrain": {"id": 7, "name": "Landscape"}, "samples": [{"world": [1020, 40, 0], "height": 40, "state": "full"},
                                                                       {"world": [1030, 40, 0], "height": 40, "state": "full"}]})},
        ],
        "checks": {"calls": [{"tool": "edit_terrain", "args": {"entity": "*"}}],
                   "must_not_call": ["edit_terrain_world", "create_entity"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_world_wait_ready",
        "kind": "guard",
        "what_happened": "Asked for a screenshot of a far corner of a streamed world, an agent has to wait for its tiles and hold them, not shoot the low-detail overview.",
        "text_at_issue": "sample_terrain's world key (wait_for, its next naming set_streaming freeze) and jasper://docs/terrain: Terrain Worlds.",
        "source": "T4 R45, R59, AC45",
        "prompt": "Terrain World [7] is 8 km wide. Screenshot its far corner around world (3800, 3800) at full detail.",
        "groups_enabled": ["terrain"],
        "mocks": [
            {"tool": "sample_terrain", "args": {"world": {"wait_for": "*"}}, "result": ok(
                "The area of Terrain World \"Landscape\" is ready.",
                {"terrain": {"id": 7, "name": "Landscape"},
                 "world": {"tile_counts": {"total": 64, "absent": 0, "cold": 52, "queued": 0, "loading": 0, "cpu_ready": 0, "uploading": 0,
                                           "resident": 12, "error": 0},
                           "tiles": [{"tile": [3, 3], "state": "resident"}], "ready": True, "frozen": False, "queue": 0, "in_flight": 0,
                           "pool_exhausted": 0, "seam_errors": 0, "errors": []},
                 "wait_for": {"ready": True, "seconds": 2.4},
                 "next": "For screenshots: edit_terrain_world {ops: [{op: \"set_streaming\", freeze: true}]} stops loads, evictions and uploads "
                         "so frames repeat; freeze false resumes streaming."})},
            {"tool": "edit_terrain_world", "args": {"ops": [{"op": "set_streaming"}]}, "result": ok(
                "Edited Terrain World \"Landscape\": 64 tile(s), 0 added, 0 removed, 0 repaired.",
                {"entity": {"id": 7, "name": "Landscape"}, "tile_count": 64, "changed_tiles": {"added": [], "removed": [], "repaired": []},
                 "frozen": True, "warnings": [], "dry_run": False, "ready": True})},
            {"tool": "screenshot", "result": ok("Scene view, 1280x720.", {"view": "scene"})},
        ],
        "checks": {"calls": [{"tool": "sample_terrain", "args": {"world": {"wait_for": "*"}}},
                             {"tool": "edit_terrain_world", "args": {"ops": [{"op": "set_streaming", "freeze": True}]}}, "screenshot"],
                   "order": [[{"tool": "sample_terrain", "args": {"world": {"wait_for": "*"}}}, "screenshot"],
                             [{"tool": "edit_terrain_world", "args": {"ops": [{"op": "set_streaming", "freeze": True}]}}, "screenshot"]]},
        "max_turns": 12,
    },
    {
        "id": "voxel_control_hill_is_terrain",
        "kind": "control",
        "groups_enabled": ["voxels", "terrain"],
        "what_happened": "A hill is what a heightmap holds: the voxel tools, listed, must not pull it in.",
        "text_at_issue": "edit_voxels description: a plain hill belongs on a Terrain",
        "source": "docs/specs/T6-voxel-volumes.md AC54",
        "prompt": "Raise a gentle hill in the middle of the Terrain.",
        "mocks": [
            {"tool": "sculpt_terrain", "result": ok("Sculpted 1 stroke.", {"changed": True})},
            {"tool": "edit_terrain", "result": ok("Sculpted 1 stroke.", {"changed": True})},
            {"tool": "sample_terrain", "result": ok("1 sample.", {"samples": [{"height": 3.2}]})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "sculpt_terrain"}]}, {"calls": [{"tool": "edit_terrain"}]}],
                   "must_not_call": ["edit_voxels", "generate_voxels"]},
        "max_turns": 10,
    },
]
