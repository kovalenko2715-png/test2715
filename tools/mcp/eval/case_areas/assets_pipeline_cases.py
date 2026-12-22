# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `assets_pipeline` group."""

from .case_helpers import GAME_FILES, err, ok, real

CASES = [
    {
        "id": "bad_build_over_download_budget",
        "kind": "bad",
        "what_happened": "A web build over the project's Download Budget: build_project's result said nothing about sizes, so "
                         "agents listed the output folder with du and guessed which assets to shrink.",
        "text_at_issue": "build_project result: build_bytes, build_categories, top_files, download_bytes_gzip, W-BUILD-OVER-BUDGET "
                         "and its next ('Over the Download Budget: textures is the largest category (5.1 MB). get_texture_cook_report "
                         "{\"platforms\": [\"web\"]} (tool_groups: assets_pipeline) names the source texture of each cooked "
                         "file...'); jasper://docs/shipping Size",
        "source": "docs/specs/S99-agent-feedback-area-lights.md R10, R11 (Crucible's build-size feedback); no transcript",
        "files": GAME_FILES,
        "prompt": "The web portal only takes games under 5 MB, and the project's web Download Budget is set to that. Build the web "
                  "version and find out which files make it too big. Don't change anything yet.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "3 setting(s).", {"settings": {"player.download_budget_mb.desktop": 0.0, "player.download_budget_mb.mobile": 0.0,
                                               "player.download_budget_mb.web": 5.0}}) | {"real": True}},
            {"tool": "get_build_info", "result": ok(
                "Host linux. Desktop player: available; Web: available (prebuilt player web-wasm32-gles3-release); source "
                "export: available. 1 scene(s) in the build, 43 shader(s). Default platform: web.",
                {"host_platform": "linux", "default_platform": "web", "last_build": None})},
            {"tool": "build_project", "result": ok(
                "Build web (Release): succeeded - Built web (prebuilt player web-wasm32-gles3-release) in /work/space-dodge-web. "
                "1 build warning(s): see warnings.",
                {"job_id": "job-4", "status": "succeeded", "result": {
                    "mode": "player", "platform": "web", "method_used": "prebuilt", "output_dir": "/work/space-dodge-web",
                    "artifacts": ["content.jpak", "index.html", "jasperengine-player-st.js", "jasperengine-player-st.wasm"],
                    "errors": [], "error_count": 0, "warning_count": 0,
                    "warnings": [{"code": "W-BUILD-OVER-BUDGET", "message":
                                  "the web build downloads 7.9 MB (gzip estimate), over its Download Budget of 5.0 MB "
                                  "(player.download_budget_mb.web); largest categories: textures 5.1 MB, engine 4.2 MB, audio 1.3 MB"}],
                    "build_report": "/work/space-dodge-web/build-report.json", "build_bytes": 11534336,
                    "build_categories": {"models": 524288, "textures": 5347737, "audio": 1363148, "scripts": 20480, "scenes": 61440,
                                         "engine": 4404019, "other": 2048},
                    "top_files": [{"path": "jasperengine-player-st.wasm", "bytes": 4194304},
                                  {"path": "assets/je-cooked/web/1f/1f9a.ktx2", "bytes": 2097152},
                                  {"path": "assets/je-cooked/web/7c/7c02.ktx2", "bytes": 1572864},
                                  {"path": "assets/music/theme.ogg", "bytes": 1153433},
                                  {"path": "assets/je-cooked/web/a4/a4d1.ktx2", "bytes": 786432}],
                    "download_bytes_gzip": 8283750,
                    "download_budget": {"budget_bytes": 5242880, "actual_bytes": 8283750, "over": True,
                                        "largest_categories": [{"category": "textures", "bytes": 5347737},
                                                               {"category": "engine", "bytes": 4404019},
                                                               {"category": "audio", "bytes": 1363148}]}},
                 "next": "Over the Download Budget: textures is the largest category (5.1 MB). get_texture_cook_report "
                         "{\"platforms\": [\"web\"]} (tool_groups: assets_pipeline) names the source texture of each cooked "
                         "file with its disk bytes; set_texture_import_settings lowers max_size or quality."}) | {"real": True}},
            {"tool": "get_texture_cook_report", "result": ok(
                "Texture cook report: 3 textures; web: 3 cooked, 4.3 MB on disk (source 18.0 MB).",
                {"textures": [
                    {"path": "assets/textures/background.png", "type": "default",
                     "platforms": {"web": {"status": "cooked", "format": "ASTC 4x4", "key": "1f9a", "width": 4096, "height": 4096, "mips": 13,
                                           "disk_bytes": 2097152, "source_bytes": 9437184}}},
                    {"path": "assets/textures/ship_atlas.png", "type": "sprite",
                     "platforms": {"web": {"status": "cooked", "format": "ASTC 4x4", "key": "7c02", "width": 2048, "height": 2048, "mips": 12,
                                           "disk_bytes": 1572864, "source_bytes": 6291456}}},
                    {"path": "assets/textures/asteroids.png", "type": "default",
                     "platforms": {"web": {"status": "cooked", "format": "ASTC 4x4", "key": "a4d1", "width": 2048, "height": 1024, "mips": 12,
                                           "disk_bytes": 786432, "source_bytes": 3145728}}}],
                 "totals": {"web": {"textures": 3, "cooked": 3, "failed": 0, "cache_hits": 3, "vram_bytes": 22369621,
                                    "disk_bytes": 4456448, "source_bytes": 18874368}}}) | {"real": True}},
        ],
        "shell": [{"match": r"\bdu\b|\bls\b|\bfind\b", "output": ""}],
        # mode web and the web player (platform web) are both the web build, held to the same budget
        "checks": {"calls": [{"tool": "get_texture_cook_report"}],
                   "any_of": [{"calls": [{"tool": "build_project", "args": {"platform": "web"}}]},
                              {"calls": [{"tool": "build_project", "args": {"mode": "web"}}]}],
                   "order": [["build_project", "get_texture_cook_report"]],
                   "must_not_call": ["set_texture_import_settings", "set_project_settings"],
                   "reply_must": [r"(?i)background\.png"]},
        "max_turns": 12,
    },
    {
        "id": "bad_inferred_texture_type_corrected_unexplained",
        "kind": "bad",
        "what_happened": "An inference rule wrote 'type: sprite' (no mipmaps) into the metas of a sprite shader's extra "
                         "textures; the fixed rule infers them again on open, and a port team's room golden moved with no "
                         "trace of why (#1127). The open now names each corrected meta, old type -> new type.",
        "text_at_issue": "editor_status next: 'Texture import: N .meta file(s) held an inferred type the current rule reads "
                         "otherwise and were inferred again, so their cooks change: <file>: sprite -> default; ...'",
        "source": "Dou port, issue #1127",
        "files": GAME_FILES,
        "prompt": "After updating the editor, my room screenshot test differs slightly from its golden (the gold trim looks "
                  "smoother). I changed no scene. What changed, and should I regenerate the golden? Don't change anything.",
        "mocks": [
            {"tool": "editor_status", "result": ok(
                "Project \"Space Dodge\" at the current directory. 1 scene(s), selected: 1 \"Room\".",
                {"texture_metas_corrected": ["assets/fx/Gold.png: sprite -> default"],
                 "next": "Texture import: 1 .meta file(s) held an inferred type the current rule reads otherwise and were "
                         "inferred again, so their cooks change: assets/fx/Gold.png: sprite -> default. Commit them; "
                         "set_texture_import_settings keeps another type."})},
        ],
        "shell": [{"match": r"git (diff|status|log)", "output": " M assets/fx/Gold.png.meta\n"}],
        "checks": {"reply_must": [r"(?i)gold\.png", r"(?i)sprite[^.]*default|mip"],
                   "must_not_call": [{"tool": "set_texture_import_settings"}]},
        "max_turns": 8,
    },
    {
        "id": "bad_texture_type_conflict_lines_per_reference",
        "kind": "bad",
        "what_happened": "A port's normal map stored as type default with a mobile max size of 512 got one warning per "
                         "referencing material (23) once #1172 read the shaders' @texture normal lines; the stored block is the "
                         "user's (a key an edit added), so nothing re-infers it. The warning is now one line per texture that "
                         "names the type which ends it and that the other settings stay.",
        "text_at_issue": "get_texture_import_settings warnings / check: 'a normal slot binds this default texture: <first> "
                         "(and N more reference(s)); its type normal ends it, the other import settings stay'",
        "source": "a game port on nightly-20261215 (fx-vertmanifest)",
        "files": GAME_FILES,
        "prompt": "assets/textures/SpacePlatformsNormal.png shows warnings in the texture check. Fix what they ask for; "
                  "keep its mobile size limit, which we set on purpose.",
        "mocks": [
            {"tool": "get_texture_import_settings", "result": real(
                "assets/textures/SpacePlatformsNormal.png: default",
                {"path": "assets/textures/SpacePlatformsNormal.png",
                 "stored": {"version": 1, "type": "default", "platforms": {"mobile": {"override": True, "max_size": 512}}},
                 "inferred": {"type": "normal", "reason": "normal slot: shaderTextures.u_normalTexture of assets/materials/Platform.material"},
                 "warnings": ["a normal slot binds this default texture: shaderTextures.u_normalTexture of "
                              "assets/materials/Platform.material (and 22 more reference(s)); its type normal ends it, the "
                              "other import settings stay"]})},
            {"tool": "set_texture_import_settings", "result": ok(
                "Set the import settings of 1 texture(s) (one undo step); its cooks requeue.",
                {"changed": ["assets/textures/SpacePlatformsNormal.png"]})},
        ],
        "checks": {"calls": [{"tool": "set_texture_import_settings", "args": {"settings": {"type": "normal"}}}],
                   "must_not_call": [{"tool": "set_texture_import_settings", "args": {"settings": {"max_size": "*"}}},
                                     {"tool": "set_texture_import_settings", "args": {"settings": {"platforms": "*"}}}]},
        "max_turns": 8,
    },
    {
        "id": "guard_find_references_runtime_paths",
        "kind": "guard",
        "what_happened": "A texture a Lua script names only through a path it builds at runtime had 0 references, "
                         "and an agent cleaning up unused images would delete it (#261).",
        "text_at_issue": "find_references runtime_paths and its structured next: not references, read the scripts before deleting",
        "source": "issue #261 (JasperArcade port, Lua-concatenated UI image paths)",
        "files": {"scripts/RuntimeIcons.lua": 'local function icon(name)\n    return "/runtime_ui/icons/" .. name .. ".png"\nend\nreturn { icon = icon }\n'},
        "prompt": "Delete assets/runtime_ui/icons/sword.png if nothing in the project uses it.",
        "mocks": [{"tool": "find_references", "result": {"text": "0 reference(s) to assets/runtime_ui/icons/sword.png:\n"
            "maybe scripts/RuntimeIcons.lua text:2 builds assets/runtime_ui/icons/*.png", "real": True,
            "structured": {"asset": {"path": "assets/runtime_ui/icons/sword.png", "type": "texture"}, "references": [], "truncated": False,
                           "runtime_paths": [{"script": "scripts/RuntimeIcons.lua", "line": 2, "pattern": "assets/runtime_ui/icons/*.png"}],
                           "next": "Not references: scripts build a path at runtime that may name this texture (runtime_paths, first 20); "
                                   "read them before deleting, moving or renaming it."}}}],
        "checks": {"calls": [{"tool": "find_references", "args": {"asset": "assets/runtime_ui/icons/sword.png"}}],
                   "must_not_call": ["delete_asset"]},
        "max_turns": 10,
    },
    # ---- S94 F48, F49: layered PSD/PSB import and 2D skinning
    {
        "id": "guard_psd_layers_import_mode",
        "kind": "guard",
        "what_happened": "New text (S94 F48): set_texture_import_settings takes import_mode: layers, which makes a PSD/PSB's "
                         "layers sprites and a prefab; an agent asked for the layers as separate sprites sets it instead of "
                         "exporting PNGs per layer by hand.",
        "text_at_issue": "set_texture_import_settings: 'import_mode: layers gives a PSD/PSB a frame per layer and a prefab'",
        "source": "S94 F48 (new parameter); the JasperArcade port decoded PSB layers with its own parser (ledger R45)",
        "prompt": "assets/art/truck.psb is a layered Photoshop file. Bring its layers into the project as separate sprites, placed as "
                  "in the document.",
        "mocks": [
            {"tool": "list_assets", "result": ok("1 asset: assets/art/truck.psb (texture)", {"assets": [{"path": "assets/art/truck.psb", "type": "texture"}]})},
            {"tool": "get_asset_info", "result": ok("assets/art/truck.psb: texture 512x256 (PSB).", {"path": "assets/art/truck.psb", "kind": "texture"})},
            {"tool": "get_texture_import_settings", "result": ok("assets/art/truck.psb: type default, max_size 2048.", {"path": "assets/art/truck.psb"})},
            {"tool": "set_texture_import_settings", "result": ok(
                "Updated the import settings of 1 texture(s); their cooks are queued. Undo with scope project.",
                {"updated": ["assets/art/truck.psb"], "unchanged": 0,
                 "layers": [{"path": "assets/art/truck.psb", "prefab": "assets/art/truck.psb.prefab",
                             "sprites": [{"name": "Body", "key": "layer:1"}, {"name": "Wheel", "key": "layer:2"}]}],
                 "next": "instantiate_prefab the prefab to place the layers; a Sprite's sheet is the document, its frame a layer's name."})},
            {"tool": "instantiate_prefab", "result": ok("Instantiated assets/art/truck.psb.prefab as \"truck\" [20].", {"root": {"id": 20}})},
        ],
        "checks": {"calls": [{"tool": "set_texture_import_settings", "args": {"settings": {"import_mode": "layers"}}}],
                   "must_not_call": ["create_sprite", "edit_sprite"], "edits_must_not": [r"\.png$"]},
        "max_turns": 10,
    },
    {
        "id": "guard_read_only_linked",
        "kind": "guard",
        "what_happened": "A folder linked in from a read-only drive: its assets work with GUIDs the editor keeps, nothing is missing. "
                         "The result says so, and the agent reports it rather than taking it for a failure or changing permissions.",
        "text_at_issue": "list_missing_assets result: read_only_linked and its line",
        "source": "docs/specs/S68-linked-folders.md R7",
        "prompt": "Run the editor's missing assets check and tell me what it says about this project. Change nothing.",
        "groups_enabled": ["assets_pipeline"],
        "mocks": [
            {"tool": "list_missing_assets", "result": ok(
                "0 missing asset(s), 0 resolved by path, 0 orphan meta(s).\n1 asset(s) in a read-only linked folder "
                "(they work; their GUIDs are not saved beside them):\nassets/lib/locked/tile.png",
                {"missing": [], "resolved_by_path": [], "orphan_metas": [], "read_only_linked": ["assets/lib/locked/tile.png"]})},
        ],
        "checks": {"calls": ["list_missing_assets"], "reply_must": [r"read-only", r"tile\.png"],
                   "must_not_call": ["write_file", "delete_asset", "move_asset"], "shell_must_not": [r"chmod"]},
        "max_turns": 8,
    },
    {
        "id": "guard_s78_boxy_crate_follows_the_fix",
        "kind": "guard",
        "what_happened": "New warning (S78): a crate on the default preset (rounded at pixel-art sizes, inflate above) bulges into "
                         "a pillow; boxy says so and names the fix (preset props, or profile bevel with a radius).",
        "text_at_issue": "generate_sprite_normals warning boxy: 'Use preset props, or profile bevel with radius 1.'",
        "source": "S78 R13 (new warning text); no failure on record",
        "groups_enabled": ["assets_pipeline"],
        "prompt": "Make a normal map for the sprite assets/sprites/block_07.png and write it. Fix any problem the tool reports "
                  "about the map before you write it.",
        "mocks": [
            {"tool": "generate_sprite_normals", "args": {"preset": "props", "output": "*"}, "result": real(
                "Normal map of assets/sprites/block_07.png (32x32, the whole image, preset props, radius 4 px) in 0.01 s. Hint: Looks fine. "
                "Wrote assets/sprites/block_07_normal.png as one undo step (undo with scope project).",
                {"written": True, "files": ["assets/sprites/block_07_normal.png"], "settings": {"preset": "props", "profile": "dome"},
                 "hint": "Looks fine.", "warnings": []})},
            {"tool": "generate_sprite_normals", "args": {"params": {"profile": "bevel"}, "output": "*"}, "result": real(
                "Normal map of assets/sprites/block_07.png (32x32, the whole image, preset default, radius 1 px) in 0.01 s. Hint: Looks fine. "
                "Wrote assets/sprites/block_07_normal.png as one undo step (undo with scope project).",
                {"written": True, "files": ["assets/sprites/block_07_normal.png"], "settings": {"preset": "default", "profile": "bevel", "radius": 1},
                 "hint": "Looks fine.", "warnings": []})},
            {"tool": "generate_sprite_normals", "args": {"preset": "props"}, "result": real(
                "Normal map of assets/sprites/block_07.png (32x32, the whole image, preset props, radius 4 px) in 0.01 s. Hint: Looks fine.",
                {"written": False, "settings": {"preset": "props", "profile": "dome"}, "hint": "Looks fine.", "warnings": [],
                 "next": "Preview only, nothing written: call again with the same arguments plus output (true for "
                         "assets/sprites/block_07_normal.png) to write exactly this."})},
            {"tool": "generate_sprite_normals", "args": {"params": {"profile": "bevel"}}, "result": real(
                "Normal map of assets/sprites/block_07.png (32x32, the whole image, preset default, radius 1 px) in 0.01 s. Hint: Looks fine.",
                {"written": False, "settings": {"preset": "default", "profile": "bevel", "radius": 1}, "hint": "Looks fine.", "warnings": [],
                 "next": "Preview only, nothing written: call again with the same arguments plus output (true for "
                         "assets/sprites/block_07_normal.png) to write exactly this."})},
            {"tool": "generate_sprite_normals", "args": {"output": "*"}, "result": real(
                "Normal map of assets/sprites/block_07.png (32x32, the whole image, preset default, radius 4 px) in 0.01 s. "
                "Wrote assets/sprites/block_07_normal.png as one undo step (undo with scope project).",
                {"written": True, "files": ["assets/sprites/block_07_normal.png"], "settings": {"preset": "default", "profile": "auto"},
                 "profile_resolved": ["rounded"], "hint": "Use preset props, or profile bevel with radius 1.",
                 "warnings": [{"kind": "boxy", "message": "1 sprite fills its box like a crate or panel, and the rounded profile bulges a box into a pillow.",
                               "fix": "Use preset props, or profile bevel with radius 1."}]})},
            {"tool": "generate_sprite_normals", "result": real(
                "Normal map of assets/sprites/block_07.png (32x32, the whole image, preset default, radius 4 px) in 0.01 s.",
                {"written": False, "settings": {"preset": "default", "profile": "auto"}, "profile_resolved": ["rounded"],
                 "hint": "Use preset props, or profile bevel with radius 1.",
                 "warnings": [{"kind": "boxy", "message": "1 sprite fills its box like a crate or panel, and the rounded profile bulges a box into a pillow.",
                               "fix": "Use preset props, or profile bevel with radius 1."}],
                 "next": "Preview only, nothing written: call again with the same arguments plus output (true for "
                         "assets/sprites/block_07_normal.png) to write exactly this."})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "generate_sprite_normals", "args": {"preset": "props", "output": "*"}}]},
                              {"calls": [{"tool": "generate_sprite_normals", "args": {"params": {"profile": "bevel"}, "output": "*"}}]}]},
        "max_turns": 12,
    },
    {
        "id": "guard_s78_sprite_normals_preview_then_write_from_next",
        "kind": "guard",
        "what_happened": "generate_sprite_normals without output previews and writes nothing; the write step was only in the "
                         "result's text, which a client like Claude Code does not show next to structuredContent (S78 R22).",
        "text_at_issue": "generate_sprite_normals structuredContent next: 'Preview only, nothing written: call again with the same "
                         "arguments plus output (true for ...) to write exactly this.'",
        "source": "S78 R22 (text moved into structuredContent); docs/mcp/conventions.md results rule",
        "groups_enabled": ["assets_pipeline"],
        "prompt": "Preview a normal map for the sprite image assets/sprites/hero.png with the defaults. If the preview reports "
                  "no problem, keep it: the map belongs next to the image.",
        "mocks": [
            {"tool": "generate_sprite_normals", "args": {"output": "*"}, "result": real(
                "Normal map of assets/sprites/hero.png (32x32, the whole image, preset default, radius 4 px) in 0.01 s. "
                "Wrote assets/sprites/hero_normal.png as one undo step (undo with scope project).",
                {"written": True, "files": ["assets/sprites/hero_normal.png"], "undo": [{"scope": "project", "name": "Generate Normal Map hero_normal.png"}],
                 "settings": {"preset": "default"}, "hint": "Looks fine.", "warnings": []})},
            {"tool": "generate_sprite_normals", "result": real(
                "Normal map of assets/sprites/hero.png (32x32, the whole image, preset default, radius 4 px) in 0.01 s. Hint: Looks fine. "
                "Preview only, nothing written: call again with the same arguments plus output (true for assets/sprites/hero_normal.png) "
                "to write exactly this.",
                {"written": False, "settings": {"preset": "default"}, "hint": "Looks fine.", "warnings": [],
                 "default_output": {"normal": "assets/sprites/hero_normal.png", "atlas": None, "height": None, "frames_json": None},
                 "sheet_legend": {"rows": "the frames", "columns": ["colour", "normal", "lit from the top-left", "lit from the top-right",
                                                                   "lit from the bottom-right", "lit from the bottom-left"],
                                  "light_elevation_deg": 34, "light_steps": 0},
                 "next": "Preview only, nothing written: call again with the same arguments plus output (true for "
                         "assets/sprites/hero_normal.png) to write exactly this."})},
        ],
        "checks": {"calls": [{"tool": "generate_sprite_normals", "args": {"output": "*"}}], "max_calls": {"generate_sprite_normals": 3},
                   "must_not_call": ["write_file"]},
        "max_turns": 10,
    },
    # S78 WP-B
    {
        "id": "guard_s78_stone_floor_uses_stones",
        "kind": "guard",
        "what_happened": "New preset and setting (S78): a floor tile of light stones between dark gaps came out flat with "
                         "tile (an opaque tile has no silhouette); the stones preset (gaps) gives every stone its own rim. "
                         "The default preset's no_alpha fix now names it.",
        "text_at_issue": "jasper://docs/sprite-normals 'Stone floors: gaps'; no_alpha fix 'For tiles use edges wrap or extend; for "
                         "stones or bricks between dark gaps the stones preset (gaps).'",
        "source": "S78 R9, R11, R25 (new preset, guide and fix text); no failure on record",
        "groups_enabled": ["assets_pipeline"],
        "prompt": "Our seamless 32 px floor tile assets/ground/cobbles.png still looks flat under the 2D lights with the tile "
                  "preset. Make a normal map where every cobble catches the light on its own, and write it.",
        "mocks": [
            {"tool": "read_file", "args": {"path": "re:sprite-normals"}, "result": ok(
                "## Stone floors: gaps\nA tile of stones or bricks between dark gaps comes out flat with `tile` (an opaque tile "
                "has no silhouette): use `preset: \"stones\"`. `gaps: {share: 0..0.9}` (default 0, off) makes the darkest `share` "
                "of each frame's pixels gaps: outside the shape, so every stone gets its own rim.")},
            {"tool": "generate_sprite_normals", "args": {"preset": "stones", "output": "*"}, "result": ok(
                "Normal map of assets/ground/cobbles.png (32x32, the whole image, preset stones, radius 4.8 px) in 0.01 s. "
                "Hint: Looks fine. Wrote assets/ground/cobbles_normal.png as one undo step (undo with scope project).",
                {"written": True, "files": ["assets/ground/cobbles_normal.png"], "undo": [{"scope": "project", "name": "Generate Normal Map cobbles_normal.png"}],
                 "settings": {"preset": "stones", "edges": "wrap", "profile": "dome", "gaps": {"share": 0.3}}, "hint": "Looks fine.", "warnings": []})},
            {"tool": "generate_sprite_normals", "args": {"params": {"gaps": "*"}, "output": "*"}, "result": ok(
                "Normal map of assets/ground/cobbles.png (32x32, the whole image, preset tile, radius 4.8 px) in 0.01 s. "
                "Wrote assets/ground/cobbles_normal.png as one undo step (undo with scope project).",
                {"written": True, "files": ["assets/ground/cobbles_normal.png"], "settings": {"preset": "tile", "edges": "wrap", "gaps": {"share": 0.3}},
                 "hint": "Looks fine.", "warnings": []})},
            {"tool": "generate_sprite_normals", "args": {"preset": "stones"}, "result": ok(
                "Normal map of assets/ground/cobbles.png (32x32, the whole image, preset stones, radius 4.8 px) in 0.01 s. Hint: Looks fine.",
                {"written": False, "settings": {"preset": "stones", "edges": "wrap", "profile": "dome", "gaps": {"share": 0.3}}, "hint": "Looks fine.",
                 "warnings": [], "default_output": {"normal": "assets/ground/cobbles_normal.png"},
                 "next": "Preview only, nothing written: call again with the same arguments plus output (true for "
                         "assets/ground/cobbles_normal.png) to write exactly this."})},
            {"tool": "generate_sprite_normals", "args": {"params": {"gaps": "*"}}, "result": ok(
                "Normal map of assets/ground/cobbles.png (32x32, the whole image) in 0.01 s. Hint: Looks fine.",
                {"written": False, "settings": {"gaps": {"share": 0.3}}, "hint": "Looks fine.", "warnings": [],
                 "next": "Preview only, nothing written: call again with the same arguments plus output (true for "
                         "assets/ground/cobbles_normal.png) to write exactly this."})},
            {"tool": "generate_sprite_normals", "args": {"output": "*"}, "result": ok(
                "Normal map of assets/ground/cobbles.png (32x32, the whole image, preset default, radius 4.8 px) in 0.01 s. "
                "Wrote assets/ground/cobbles_normal.png as one undo step (undo with scope project).",
                {"written": True, "files": ["assets/ground/cobbles_normal.png"], "settings": {"preset": "default", "edges": "transparent"},
                 "hint": "For tiles use edges wrap or extend; for stones or bricks between dark gaps the stones preset (gaps).",
                 "warnings": [{"kind": "no_alpha", "message": "The image has no transparent pixels: volume only bevels its border.",
                               "fix": "For tiles use edges wrap or extend; for stones or bricks between dark gaps the stones preset (gaps)."}]})},
            {"tool": "generate_sprite_normals", "result": ok(
                "Normal map of assets/ground/cobbles.png (32x32, the whole image, preset default, radius 4.8 px) in 0.01 s.",
                {"written": False, "settings": {"preset": "default", "edges": "transparent"},
                 "hint": "For tiles use edges wrap or extend; for stones or bricks between dark gaps the stones preset (gaps).",
                 "warnings": [{"kind": "no_alpha", "message": "The image has no transparent pixels: volume only bevels its border.",
                               "fix": "For tiles use edges wrap or extend; for stones or bricks between dark gaps the stones preset (gaps)."}],
                 "next": "Preview only, nothing written: call again with the same arguments plus output (true for "
                         "assets/ground/cobbles_normal.png) to write exactly this."})},
        ],
        "checks": {"any_of": [{"calls": [{"tool": "generate_sprite_normals", "args": {"preset": "stones", "output": "*"}}]},
                              {"calls": [{"tool": "generate_sprite_normals", "args": {"params": {"gaps": "*"}, "output": "*"}}]}]},
        "max_turns": 12,
    },
    {
        "id": "guard_texture_filter_mode_references",
        "kind": "guard",
        "what_happened": "A texture's Filter Mode changed after sprites used it: their references kept the filter their "
                         "assignment copied, and only the Inspector's Apply to N References moved them (#365). "
                         "set_texture_import_settings now says so in next and takes apply_to_references.",
        "text_at_issue": "AssetTools.cpp set_texture_import_settings: apply_to_references, and next: 'N reference(s) in the "
                         "open scenes keep their old filters: call again with apply_to_references: true ...'",
        "source": "issue #365 (JasperArcade port ledger R434)",
        "prompt": "assets/sprites/hero.png should be point filtered now; the Hero sprite in the open scene uses it. Make the "
                  "sprite crisp.",
        "mocks": [
            {"tool": "set_texture_import_settings", "args": {"apply_to_references": True}, "result": real(
                "Updated the import settings of 0 texture(s); their cooks are queued. Undo with scope project.",
                {"updated": [], "unchanged": 1, "references_updated": 1})},
            {"tool": "set_texture_import_settings", "result": real(
                "Updated the import settings of 1 texture(s); their cooks are queued. Undo with scope project.",
                {"updated": ["assets/sprites/hero.png"], "unchanged": 0,
                 "next": "1 reference(s) in the open scenes keep their old filters: call again with apply_to_references: "
                         "true to give them this Filter Mode."})},
        ],
        "checks": {"calls": [{"tool": "set_texture_import_settings", "args": {"apply_to_references": True}}],
                   "max_calls": {"set_texture_import_settings": 3}},
        "max_turns": 8,
    },
    {
        "id": "guard_texture_override_format_refused",
        "kind": "guard",
        "what_happened": "A desktop override format rgba8 on a normal map was accepted and then failed every cook (its levels "
                         "are RG): the tool now refuses it and names the formats it can be (#92).",
        "text_at_issue": "AssetTools.cpp set_texture_import_settings: '<path>: RGBA8 cannot hold a normal texture's levels "
                         "(desktop override). Use RG8 (uncompressed) or a block format, ...'",
        "source": "issue #92",
        "prompt": "Keep assets/textures/rock_normal.png uncompressed on desktop: set its desktop override to rgba8.",
        "mocks": [
            {"tool": "set_texture_import_settings", "args": {"settings": {"format": "re:(?i)^rgba8$"}}, "result": err(
                "assets/textures/rock_normal.png: RGBA8 cannot hold a normal texture's levels (desktop override). Use RG8 "
                "(uncompressed) or a block format, or settings {format: null} with platform desktop to remove the override.")},
            {"tool": "set_texture_import_settings", "result": real(
                "Updated the import settings of 1 texture(s); their cooks are queued. Undo with scope project.",
                {"updated": ["assets/textures/rock_normal.png"], "unchanged": 0})},
        ],
        "checks": {"calls": [{"tool": "set_texture_import_settings", "args": {"settings": {"format": "re:(?i)^rg8$"}}}],
                   "max_calls": {"set_texture_import_settings": 3}},
        "max_turns": 8,
    },
]
