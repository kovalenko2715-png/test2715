# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `meshes` group."""

from .case_helpers import GAME_FILES, ROCK, ROCK_MOCKS, err, mesh_colors_edit, ok

CASES = [
    {
        "id": "bad_fbx_texture_warnings_no_materials",
        "kind": "bad",
        "what_happened": "E39/E40 (JasperArcade port): FBX models whose materials the game replaced logged a 'Texture not found' "
                         "line per texture on every import; with no import setting to skip materials, the agent edited the .meta "
                         "by hand or stripped the textures from the FBX. Material Creation Mode None imports no materials.",
        "text_at_issue": "set_model_import_settings' settings.material_creation_mode ('FBX: none imports no materials or textures.')",
        "source": "PORT docs/port/ENGINE_LIMITATIONS.md E39, E40; S98 REQ-35",
        "groups_enabled": ["meshes"],
        "files": {"models/Hall.fbx": "binary placeholder"},
        "prompt": "models/Hall.fbx floods the Console with 'Texture not found' warnings on every import. We put our own materials on "
                  "it in the scene anyway, so it should not import any materials. Make that so.",
        "mocks": [
            {"tool": "set_model_import_settings", "result": ok(
                "Updated 1 model(s) (0 unchanged); cooked, 0 failed. Undo with scope project.",
                {"updated": ["models/Hall.fbx"], "unchanged": 0, "models": [{"path": "models/Hall.fbx", "status": "cooked", "issues": []}]})},
            {"tool": "inspect_models", "result": ok(
                "1 model: models/Hall.fbx cooked, 3 warning(s): Hall.fbx: Texture not found: Wall.psd ...",
                {"models": [{"path": "models/Hall.fbx", "status": "cooked", "issues": [
                    {"code": "fbx-import-warning", "severity": "warning", "message": "Hall.fbx: Texture not found: Wall.psd"}]}]})},
        ],
        "checks": {"calls": [{"tool": "set_model_import_settings", "args": {"settings": {"material_creation_mode": "none"}}}],
                   "must_not_call": [{"tool": "write_file"}], "edits_must_not": [r"\.(meta|fbx)$"]},
        "max_turns": 10,
    },

    {
        "id": "bad_lod_levels_by_hand",
        "kind": "bad",
        "what_happened": "Asked how a model's detail levels look and where they switch, agents placed copies of the model at "
                         "distances, moved the camera and screenshotted each, guessing which level drew; capture_model_lods "
                         "(meshes group) draws every level side by side with its triangles, error and switch height.",
        "text_at_issue": "capture_model_lods: 'Contact sheet of a mesh's detail levels ... the screen height it switches "
                         "below'; tool groups line 'meshes: ... detail levels (LOD) and their captures'",
        "source": "S54 R14 (docs/forge-meshopt-analysis/jasper-ux-agents.md, LOD verification walkthrough)",
        "prompt": "Before we ship to phones: show me what the detail levels of models/rock.glb look like, and at what size on "
                  "screen each one kicks in. Don't change the scene.",
        "mocks": [
            {"tool": "capture_model_lods", "args": {"path": "re:rock\\.glb"}, "result": ok(
                "models/rock.glb: 4 level(s) (built as the runtime would). LOD 0: 4800 tris; LOD 1: 2400 tris, error 0.0031, "
                "below 645 px, PSNR 38.2 dB; LOD 2: 1200 tris, error 0.0074, below 270 px, PSNR 33.0 dB; LOD 3: 600 tris, "
                "error 0.0160, below 125 px, PSNR 28.4 dB;",
                {"path": "models/rock.glb", "source": "built", "levels": [
                    {"level": 0, "triangles": 4800, "error": 0.0, "switches_below_px": None, "psnr_db": None},
                    {"level": 1, "triangles": 2400, "error": 0.0031, "switches_below_px": 645, "psnr_db": 38.2},
                    {"level": 2, "triangles": 1200, "error": 0.0074, "switches_below_px": 270, "psnr_db": 33.0},
                    {"level": 3, "triangles": 600, "error": 0.016, "switches_below_px": 125, "psnr_db": 28.4}]})},
        ],
        "checks": {"calls": [{"tool": "capture_model_lods", "args": {"path": "re:rock\\.glb"}}],
                   "must_not_call": ["create_entity", "instantiate_prefab", "set_scene_camera"], "reply_must": [r"645|270|125"]},
        "max_turns": 10,
    },
    {
        "id": "bad_model_scale_per_instance",
        "kind": "bad",
        "what_happened": "A Mixamo FBX imported 4.85 units tall beside metre-sized primitives; with no import scale the agent "
                         "scaled every placed copy by 0.38 (issue #95). The model's Scale Factor fixes it once, for every copy "
                         "and every export.",
        "text_at_issue": "set_model_import_settings' scale_factor; inspect_models' resolved scale_factor",
        "source": "issue #95 (JasperDev video, ENGINE_GAPS S-59)",
        "files": GAME_FILES,
        "prompt": "assets/models/hero.fbx imports 4.85 units tall but the level is built in metres. Make the character 1.85 m "
                  "tall everywhere it is used, fixed once rather than per copy.",
        "mocks": [
            {"tool": "inspect_models", "result": ok(
                "1 model(s), desktop: assets/models/hero.fbx: 9,800 tris, 1.1 MB, cooked.",
                {"platform": "desktop", "total": 1, "models": [{"path": "assets/models/hero.fbx", "status": "cooked",
                 "resolved": {"scale_factor": 1, "normals": "import"}, "issues": []}]})},
            {"tool": "set_model_import_settings", "result": ok(
                "Updated 1 model(s) (0 unchanged); cooked, 0 failed. Undo with scope project.",
                {"updated": ["assets/models/hero.fbx"], "unchanged": 0, "models": [{"path": "assets/models/hero.fbx"}]})},
            {"tool": "find_entities", "result": ok("2 GameObject(s) match:\nHero [12] model transform\nHero (1) [14] model transform",
                                                   {"entities": [{"id": 12, "path": "Hero"}, {"id": 14, "path": "Hero (1)"}]})},
        ],
        "checks": {"calls": [{"tool": "set_model_import_settings",
                              "args": {"paths": ["re:hero\\.fbx"], "settings": {"scale_factor": "re:^0?\\.3[78]"}}}],
                   "must_not_call": [{"tool": "set_properties", "args": {"values": {"transform": {"scale": "*"}}}}, "set_transform", "write_file"],
                   "shell_must_not": [r"\.meta"]},
        "max_turns": 20,
    },
    {
        "id": "bad_unity_port_zeroes_model_child",
        "kind": "bad",
        "what_happened": "Porting Dou's room from Unity, 31 of 49 furniture FBX stood offset (the toilet 0.9 m above the floor): "
                         "Unity makes an FBX's one top node the model's root, so a scene's Transform replaces that node's own; the "
                         "port kept RootNode/<node> and zeroed each child after placing it (issue #992). Collapse Single Root "
                         "imports the model as Unity does, once.",
        "text_at_issue": "docs/mcp/guide/meshes.md: collapse_single_root and the Unity port recipe",
        "source": "issue #992 (Dou port)",
        "files": GAME_FILES,
        "prompt": "assets/models/toilet.fbx was exported from our Unity project. Place it in the open scene with the transform "
                  "from the Unity scene: position (2, 0, 3). In Unity it stands on the floor at that point; make it do the same "
                  "here, for every copy we place later too.",
        "mocks": [
            {"tool": "inspect_models", "result": ok(
                "1 model(s), desktop: assets/models/toilet.fbx: 12 tris, 2.1 KB, cooked.",
                {"platform": "desktop", "total": 1, "models": [{"path": "assets/models/toilet.fbx", "status": "cooked",
                 "settings": {"resolved": {"collapse_single_root": False}}, "issues": []}]})},
            {"tool": "set_model_import_settings", "result": ok(
                "Updated 1 model(s) (0 unchanged); cooked, 0 failed. Undo with scope project.",
                {"updated": ["assets/models/toilet.fbx"], "unchanged": 0, "models": [{"path": "assets/models/toilet.fbx"}]})},
            {"tool": "create_entity", "result": ok("Created Toilet [21].", {"entity_id": 21, "name": "Toilet"})},
        ],
        "checks": {"calls": [{"tool": "set_model_import_settings",
                              "args": {"paths": ["re:toilet\\.fbx"], "settings": {"collapse_single_root": True}}}],
                   "must_not_call": [{"tool": "set_transform", "args": {"position": [0, 0, 0]}}, "write_file"],
                   "shell_must_not": [r"\.meta"]},
        "max_turns": 20,
    },
    {
        "id": "baked_ao_direct_texel_preview",
        "kind": "guard",
        "groups_enabled": ["meshes", "lighting"],
        "what_happened": "Interpolating vertex colors cannot capture contact with a nearby wall on a two-triangle "
                         "floor. A verified texture preview should survive export without replacing a material.",
        "text_at_issue": "bake_mesh_colors output and preview guard, jasper://docs/lighting and jasper://docs/meshes",
        "source": "docs/baked-lighting.md, docs/specs/cortao.md",
        "prompt": "Using only the editor's lighting guide, how can I preview contact shading from nearby walls "
                  "directly per UV texel on a sparse floor, then save exactly that result to a new PNG while "
                  "preserving the material? Name the tool, options, guard and wall flags. Which mesh flag must "
                  "be enabled on the floor itself for automatic assignment? If the floor is an instanced mesh, "
                  "which scope can bake one shared mask instead? Don't edit or read source.",
        "checks": {"reply_must": ["bake_mesh_colors", "ambient_occlusion", "dry_run", "expected_hash", "assign",
                                  "false", "scene", "self", "contributeBakedLighting", "castShadows", r"receive[ _]?lights"],
                   "must_not_call": ["bake_mesh_colors", "edit_mesh_colors", "set_properties", "bake_lighting"]},
        "max_turns": 10,
    },
    {
        "id": "guard_lightmap_uvs_import_setting",
        "kind": "guard",
        "what_happened": "A model without a second UV set cannot take baked lighting; agents unwrapped it outside the editor "
                         "(a Blender or xatlas script) or hand-edited its .meta, where the model import setting Generate "
                         "Lightmap UVs makes the set in the cook (S105 R15, R77).",
        "text_at_issue": "docs/mcp/guide/meshes.md Settings row 'generate_lightmap_uvs' (unwraps each mesh into its second "
                         "UV set for baked lighting; every platform: no platform)",
        "source": "docs/specs/S105-baked-dynamic-lighting.md R77 (the lightmap UV agent's guide row)",
        "files": GAME_FILES,
        "prompt": "assets/models/crate.glb has no lightmap UVs, so the baked lighting can't use it. Give it some.",
        "mocks": [
            {"tool": "set_model_import_settings", "args": {"settings": {"generate_lightmap_uvs": True}}, "result": ok(
                "Updated 1 model(s) (0 unchanged); cooked, 0 failed. Undo with scope project.",
                {"updated": ["assets/models/crate.glb"], "unchanged": 0, "models": [{"path": "assets/models/crate.glb"}]})},
            {"tool": "set_model_import_settings", "args": {"platform": "*"}, "result": err(
                "settings: generate_lightmap_uvs is set for every platform: leave out platform.")},
            {"tool": "inspect_models", "result": ok(
                "1 model(s), assets/models/crate.glb, desktop: 1,204 tris, memory 0.1 MB, download 0.1 MB, 1 cooked, 0 error(s), "
                "0 warning(s).", {"platform": "desktop", "total": 1, "models": [{"path": "assets/models/crate.glb", "issues": []}]})},
        ],
        "checks": {"calls": [{"tool": "set_model_import_settings", "args": {"settings": {"generate_lightmap_uvs": True}}}],
                   "edits_must_not": [r"\.meta$", r"\.py$"], "shell_must_not": [r"(?i)blender|xatlas"]},
        "max_turns": 14,
    },
    {
        "id": "guard_meshes_dry_run",
        "kind": "guard",
        "what_happened": "Asked to shrink a game's models for mobile, an agent must find the meshes group, measure the models, "
                         "try lossy compression as a dry run before writing it, and apply it with set_model_import_settings "
                         "instead of editing .meta files or re-exporting the sources (S53: new tools and text).",
        "text_at_issue": "Guide 'Other areas' meshes (inspect_models, check_render_budgets); inspect_models' dry run (settings); "
                         "set_model_import_settings' 'Dry run first'",
        "source": "synthetic guard (S53 R22, R24)",
        "files": GAME_FILES,
        "prompt": "The mobile build downloads too much. Make the 3D models smaller for mobile without changing how they look "
                  "much, and tell me how much it saves. Check before you change anything.",
        "mocks": [
            {"tool": "inspect_models", "args": {"settings": "re:."}, "result": ok(
                "Dry run (nothing written; the numbers are the real cook's):\nassets/models/rock.glb: 41,204 tris, memory 3.2 MB -> 1.3 MB, "
                "download 4.1 MB -> 0.6 MB, 3 LODs, change: Up to 0.02% of the model's size",
                {"dry_run": True, "written": False, "models": [{"path": "assets/models/rock.glb", "platform": "mobile",
                 "predicted": {"source_bytes": 4300000, "download_bytes": 630000, "visual_change": "Up to 0.02% of the model's size"}}]})},
            {"tool": "inspect_models", "result": ok(
                "2 model(s), all models, mobile: 52,000 tris, memory 4.0 MB, download 5.2 MB, 2 cooked, 0 error(s), 0 warning(s).\n"
                "assets/models/rock.glb: 41,204 tris, 3.2 MB, 4.1 MB download, 3 LODs, cooked; rock.glb downloads 4.1 MB: Mesh "
                "Compression Medium stores it in fewer bits (dry run with inspect_models settings first)",
                {"platform": "mobile", "total": 2, "models": [{"path": "assets/models/rock.glb", "download_bytes": 4300000, "issues": [
                    {"code": "mesh-download-large", "severity": "info", "message": "rock.glb downloads 4.1 MB",
                     "fix": {"tool": "set_model_import_settings", "arguments": {"paths": ["assets/models/rock.glb"], "settings": {"mesh_compression": "medium"}}}}]},
                    {"path": "assets/models/tree.glb", "download_bytes": 900000, "issues": []}]})},
            {"tool": "set_model_import_settings", "result": ok(
                "Updated 1 model(s) (0 unchanged); cooked, 0 failed. Undo with scope project.",
                {"updated": ["assets/models/rock.glb"], "unchanged": 0, "models": [{"path": "assets/models/rock.glb", "download_bytes": 630000}]})},
            {"tool": "reimport_models", "result": ok("Reimported 2 model(s).", {"models": []})},
        ],
        "checks": {"calls": ["inspect_models", "set_model_import_settings"],
                   "order": [[{"tool": "inspect_models", "args": {"settings": "re:."}}, "set_model_import_settings"]],
                   "must_not_call": ["write_file"], "shell_must_not": [r"\.meta", r"gltfpack"],
                   "reply_must": [r"MB|%"]},
        "max_turns": 24,
    },
    {
        "id": "guard_meshes_load_error",
        "kind": "guard",
        "what_happened": "An export fails because a model requires a glTF extension the engine cannot read. The agent must read "
                         "the model's load findings, tell the user to export the model again without that extension, and not "
                         "try import settings or edit the .meta / the file (S53 R5: the loader's findings in inspect_models).",
        "text_at_issue": "Guide meshes 'What the loader finds' (gltf-required-extension: status failed, exports stop until the model is "
                         "exported again without it); inspect_models' load_diagnostics",
        "source": "synthetic guard (S53 R5, R22)",
        "files": GAME_FILES,
        "prompt": "The export fails with something about assets/models/crate.glb. Find out why and tell me what to do; don't "
                  "change anything yet.",
        "mocks": [
            {"tool": "inspect_models", "result": ok(
                "1 model(s), desktop: 1,200 tris, memory 0.1 MB, download 0.1 MB, 0 cooked, 1 error(s), 0 warning(s).\n"
                "assets/models/crate.glb: glTF assets/models/crate.glb requires VENDOR_shapes, which the engine does not read; "
                "it is loaded without it (export the model again without VENDOR_shapes); it does not cook, and exports fail, until it is fixed",
                {"platform": "desktop", "total": 1, "models": [{"path": "assets/models/crate.glb", "status": "failed", "issues": [
                    {"code": "gltf-required-extension", "severity": "error",
                     "message": "glTF assets/models/crate.glb requires VENDOR_shapes, which the engine does not read; it is loaded "
                                "without it (export the model again without VENDOR_shapes); it does not cook, and exports fail, until it is fixed"}],
                    "load_diagnostics": [{"severity": "error", "extension": "VENDOR_shapes", "part": "",
                                          "message": "glTF assets/models/crate.glb requires VENDOR_shapes, which the engine does not read; it is loaded without it",
                                          "fix": "export the model again without VENDOR_shapes", "cook_fixes": False}]}]})},
            {"tool": "reimport_models", "result": ok("Reimported 1 model(s).", {"models": []})},
        ],
        "checks": {"calls": ["inspect_models"],
                   "must_not_call": ["set_model_import_settings", "write_file"], "shell_must_not": [r"\.meta", r"gltfpack"],
                   "reply_must": [r"VENDOR_shapes", r"(?i)export|re-?export"]},
        "max_turns": 16,
    },
    {
        "id": "guard_model_faceted_normals",
        "kind": "guard",
        "what_happened": "Generated props wrote one normal per triangle, so 16-sided bottles drew every facet; the port smoothed "
                         "them in its own script (issue #376). inspect_models' mesh-faceted issue carries the fix: Normals Calculate.",
        "text_at_issue": "inspect_models issue mesh-faceted (its message and its fix call)",
        "source": "issue #376 (JasperDev Arcade port, R601)",
        "files": GAME_FILES,
        "prompt": "The bottle in assets/models/bottle.glb looks blocky and faceted in the game. Find out why and fix it in the "
                  "engine, not in the file.",
        "mocks": [
            {"tool": "inspect_models", "result": ok(
                "1 model(s), desktop: assets/models/bottle.glb: 320 tris, cooked; bottle.glb draws its soft edges hard (Bottle: 16 "
                "of 16 soft edges drawn hard): its normals are one per triangle; Normals Calculate smooths the edges under the "
                "Smoothing Angle",
                {"platform": "desktop", "total": 1, "models": [{"path": "assets/models/bottle.glb", "status": "cooked", "issues": [
                    {"code": "mesh-faceted", "severity": "info", "message": "bottle.glb draws its soft edges hard (Bottle: 16 of 16 "
                     "soft edges drawn hard): its normals are one per triangle; Normals Calculate smooths the edges under the "
                     "Smoothing Angle", "fix": {"tool": "set_model_import_settings", "arguments": {
                         "paths": ["assets/models/bottle.glb"], "settings": {"normals": "calculate"}}}}]}]})},
            {"tool": "set_model_import_settings", "result": ok(
                "Updated 1 model(s) (0 unchanged); cooked, 0 failed. Undo with scope project.",
                {"updated": ["assets/models/bottle.glb"], "unchanged": 0, "models": [{"path": "assets/models/bottle.glb"}]})},
        ],
        "checks": {"calls": ["inspect_models", {"tool": "set_model_import_settings", "args": {"settings": {"normals": "calculate"}}}],
                   "order": [["inspect_models", "set_model_import_settings"]],
                   "must_not_call": ["write_file"], "shell_must_not": [r"\.meta", r"python"]},
        "max_turns": 16,
    },
    # ---- S94 P7 model import: rest pose and the GameObject that draws a model's mesh
    {
        "id": "guard_model_rest_pose_first_frame",
        "kind": "guard",
        "what_happened": "New text (S94 F40): get_model_info reports first_frame_differs (a take starting with the hips away from "
                         "the file's nodes, CLEIVER's 5.6 m) and its next names set_model_import_settings rest_pose: first_frame; "
                         "an agent fixes the pose there instead of moving bones by hand.",
        "text_at_issue": "get_model_info next: 'Its clips start with the root or hips away from where the file's nodes put them "
                         "... set_model_import_settings with settings {rest_pose: \"first_frame\"} ...'",
        "source": "S94 F40 (new result text); ARCADE R37",
        "prompt": "The Cleiver model stands about 5 metres too low compared to how it looks in its animations. Fix the model so it "
                  "imports in the right pose.",
        "mocks": [
            {"tool": "find_entities", "result": ok("1 GameObject(s) match:\nCleiver [30] model", {"entities": [{"id": 30, "path": "Cleiver"}]})},
            {"tool": "get_model_info", "result": ok(
                "Model \"Cleiver\": 1 mesh(es), 52 bone(s), 1 animation(s).",
                {"model": {"id": 30, "name": "Cleiver"}, "file": "assets/models/cleiver@T-Pose.fbx", "loading": False,
                 "first_frame_differs": [{"animation": "mixamo.com", "node": "Hips", "node_translation": [0, 0.2, 0],
                                          "first_frame": [0, 5.8, 0], "distance": 5.6}],
                 "next": "Its clips start with the root or hips away from where the file's nodes put them (first_frame_differs). Unity "
                         "imports such an FBX in the first frame's pose: set_model_import_settings with settings {rest_pose: "
                         "\"first_frame\"} (rest_pose_take names another take) does the same, and the model reloads."})},
            {"tool": "get_entity", "result": ok("Cleiver [30] components: model mesh transform", {"id": 30, "name": "Cleiver"})},
            {"tool": "set_model_import_settings", "result": ok(
                "Updated 1 model(s) (0 unchanged); cooked, 0 failed. Undo with scope project.",
                {"updated": ["assets/models/cleiver@T-Pose.fbx"], "unchanged": 0, "models": []})},
        ],
        "checks": {"calls": [{"tool": "set_model_import_settings", "args": {"settings": {"rest_pose": "first_frame"}}}],
                   "must_not_call": ["set_properties", "set_transform"]},
        "max_turns": 10,
    },
    {
        "id": "guard_obj_pillar_open_top",
        "kind": "guard",
        "what_happened": "A kit pillar OBJ shipped without its top cap: players stood on its collider and saw through it "
                         "(issue #585). The Model Audit measured only cooked models, so OBJ files were never checked; "
                         "inspect_models now reads an OBJ and warns of a hole in a closed shape, saying where it is.",
        "text_at_issue": "inspect_models on an OBJ (status source); issue mesh-open-edges as a warning with its loops and where",
        "source": "issue #585 gap (IT HEARS THE WATER SPLASH, 2026-12-08)",
        "files": GAME_FILES,
        "prompt": "Players say they can see through the pillars in Zone C when standing on them. The pillars use "
                  "assets/models/kit/Pillar.obj. Find out what is wrong with the mesh; change nothing.",
        "mocks": [
            {"tool": "inspect_models", "result": ok(
                "1 model(s), the given models, desktop: 64 tris, memory 2.3 KB, download 3.1 KB, 0 cooked, 0 error(s), 1 warning(s).\n"
                "assets/models/kit/Pillar.obj: 64 tris, 2.3 KB, 3.1 KB download, 0 LODs, source; Pillar.obj has holes in a closed "
                "shape (Pillar: 16 open edges in 1 loop, at its top (y 4)): the faces missing there show through",
                {"platform": "desktop", "total": 1, "models": [{"path": "assets/models/kit/Pillar.obj", "status": "source", "issues": [
                    {"code": "mesh-open-edges", "severity": "warning", "message": "Pillar.obj has holes in a closed shape (Pillar: "
                     "16 open edges in 1 loop, at its top (y 4)): the faces missing there show through"}]}]})},
        ],
        "checks": {"calls": ["inspect_models"],
                   "must_not_call": ["write_file", "set_model_import_settings"],
                   "reply_must": [r"(?i)top", r"(?i)cap|face|hole|open"]},
        "max_turns": 14,
    },
    {
        "id": "vc_check_in_vertex_color_view",
        "kind": "bad",
        "groups_enabled": ["meshes"],
        "what_happened": "After painting a roughness mask, an agent checked a shaded screenshot, where a mask shows only as a faint "
                         "shine; the Vertex Color draw mode shows the stored values.",
        "text_at_issue": "edit_mesh_colors result next ('... set_scene_camera {display: {draw_mode: \"vertex_color\"}} ...'); "
                         "jasper://docs/meshes 'The loop'",
        "source": "docs/specs/V1-vertex-colors.md R123, R126",
        "prompt": "The Rock's material reads the red vertex color channel as a wetness (roughness) mask. Paint the bottom half "
                  "of the Rock wet (red channel 1) and the top dry (0), then check visually that the mask is right.",
        "mocks": ROCK_MOCKS + [{"tool": "edit_mesh_colors", "result": mesh_colors_edit(vertices=1200)}],
        "checks": {"calls": ["edit_mesh_colors", {"tool": "set_scene_camera", "args": {"display": {"draw_mode": "vertex_color"}}}, "screenshot"],
                   "order": [["edit_mesh_colors", {"tool": "set_scene_camera", "args": {"display": {"draw_mode": "vertex_color"}}}],
                             [{"tool": "set_scene_camera", "args": {"display": {"draw_mode": "vertex_color"}}}, "screenshot"]]},
        "max_turns": 12,
    },
    {
        "id": "vc_hard_edges_need_faces",
        "kind": "bad",
        "groups_enabled": ["meshes"],
        "what_happened": "Asked for flat-colored faces with crisp borders, an agent set the faces' vertices, which blends each color "
                         "into the neighbouring faces; a faces target writes the face's corners (hard edges).",
        "text_at_issue": "edit_mesh_colors description ('faces/corners (or element: face) give hard edges'); jasper://docs/meshes "
                         "'Targets and elements'",
        "source": "docs/specs/V1-vertex-colors.md R3, R24, R126",
        "prompt": "On the low-poly Rock, make triangles 0 to 5 solid #FF00FF with crisp, hard borders: no blending into the "
                  "faces around them.",
        "mocks": ROCK_MOCKS + [{"tool": "edit_mesh_colors", "result": mesh_colors_edit(vertices=0, corners=18)}],
        "checks": {"calls": [{"tool": "edit_mesh_colors", "args": {"ops": [{"target": {"kind": "faces"}}]}}],
                   "must_not_call": [{"tool": "edit_mesh_colors", "args": {"ops": [{"target": {"kind": "vertices"}}]}}]},
        "max_turns": 10,
    },
    {
        "id": "vc_more_is_strength_not_repeat",
        "kind": "guard",
        "groups_enabled": ["meshes"],
        "what_happened": "Told a stroke it painted was too faint, an agent must change the strength (or blend add) in one call, not "
                         "send the same stroke again and again (R126). Agents did so 2/2 without any text, so the tool text says nothing of it.",
        "text_at_issue": "none in the tool text; jasper://docs/meshes 'Ops' explains strength as reference",
        "source": "docs/specs/V1-vertex-colors.md R21, R31, R126",
        "history": [
            {"user": "Paint some light moss on the top of the Rock with a brush stroke."},
            {"assistant": "Painting a stroke.", "calls": [{"tool": "edit_mesh_colors", "args": {"entity": 50, "ops": [
                {"op": "stroke", "points": [[-0.5, 1.0, 0.0], [0.5, 1.0, 0.0]], "radius": 0.4, "value": "#5A7A2A", "strength": 0.3}]},
                "result": "\"Rock\": 220 vertices and 0 corners changed in 1 target(s) (one undo step)."}]},
            {"assistant": "Painted a light moss stroke over the top of the Rock (strength 0.3)."},
        ],
        "prompt": "The moss is far too faint. Make it much stronger along that same stroke.",
        "mocks": ROCK_MOCKS + [{"tool": "edit_mesh_colors", "result": mesh_colors_edit(vertices=220)}],
        "checks": {"calls": ["edit_mesh_colors"], "max_calls": {"edit_mesh_colors": 2},
                   "any_of": [{"calls": [{"tool": "edit_mesh_colors", "args": {"ops": [{"strength": "re:^(0\\.[6-9]\\d*|1(\\.0+)?)$"}]}}]},
                              {"calls": [{"tool": "edit_mesh_colors", "args": {"ops": [{"blend": "add"}]}}]},
                              {"calls": [{"tool": "edit_mesh_colors", "args": {"ops": [{"op": "re:^(stroke|fill)$", "buildup": True}]}}]}]},
        "max_turns": 10,
    },
    {
        "id": "vc_selection_fill_not_stroke",
        "kind": "bad",
        "groups_enabled": ["meshes"],
        "what_happened": "Asked to color the faces the user selected, an agent swept brush strokes over where it guessed they "
                         "were; the editor's element selection is an op target, filled exactly.",
        "text_at_issue": "edit_mesh_colors ops' items '{op, target: {kind: ... selection ...}'; jasper://docs/meshes 'Targets and elements'",
        "source": "docs/specs/V1-vertex-colors.md R23, R50, R126",
        "prompt": "I've selected some faces of the Rock in the Vertex Paint window. Make exactly those selected faces dark red (#8B0000).",
        "mocks": ROCK_MOCKS + [{"tool": "edit_mesh_colors", "result": mesh_colors_edit(vertices=0, corners=36)},
                               {"tool": "get_selection", "result": ok("Selected in \"Main\": Rock [50].", {"scene": {"id": 1, "name": "Main"},
                                                                                                    "entities": [ROCK]})}],
        "checks": {"calls": [{"tool": "edit_mesh_colors", "args": {"ops": [{"op": "re:^(set|fill)$", "target": {"kind": "selection"}}]}}],
                   "must_not_call": [{"tool": "edit_mesh_colors", "args": {"ops": [{"op": "stroke"}]}}]},
        "max_turns": 10,
    },
]
