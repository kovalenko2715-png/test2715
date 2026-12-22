# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the `shipping` group."""

from .case_helpers import ok, real

CASES = [
    {
        "id": "bad_build_grew_find_why",
        "kind": "bad",
        "what_happened": "A web build was bigger than the day before; with only the last build's totals the agent guessed at "
                         "causes (texture settings, engine modules) instead of comparing the two builds' reports.",
        "text_at_issue": "get_build_report (shipping group) compare_to; get_build_info's '(sizes: get_build_report)' and its "
                         "next 'get_build_report (group shipping): sizes, what grew, why a file ships'",
        "source": "docs/specs/build-size-tools.md R7, R33, R38",
        "prompt": "Our web build is bigger than yesterday's. Find out what grew.",
        "mocks": [
            {"tool": "get_build_report", "args": {"compare_to": "*"}, "result": real(
                "Build Report web 20261119-142233-prebuilt: 142.0 MB (+3.2 MB vs 20261118-101500-prebuilt); textures +2.9 MB "
                "(1 grown, 1 added); audio +0.3 MB (1 grown).",
                {"report": {"id": "20261119-142233-prebuilt", "platform": "web", "method": "prebuilt", "total_bytes": 148897792,
                            "history": ["20261119-142233-prebuilt", "20261118-101500-prebuilt"]},
                 "comparison": {"base": "20261118-101500-prebuilt",
                                "total": {"before": 145541120, "after": 148897792, "delta": 3356672},
                                "changes": [
                                    {"change": "grown", "key": "textures/hero_sheet.png", "path": "assets/je-cooked/web/5e1.ktx2",
                                     "category": "textures", "before": 524288, "after": 2621440, "delta": 2097152},
                                    {"change": "added", "key": "textures/title_bg.png", "path": "assets/je-cooked/web/9ab.ktx2",
                                     "category": "textures", "before": 0, "after": 943718, "delta": 943718},
                                    {"change": "grown", "key": "assets/music/theme.ogg", "path": "assets/music/theme.ogg",
                                     "category": "audio", "before": 2097152, "after": 2411724, "delta": 314572}],
                                "counts": {"added": 1, "removed": 0, "grown": 2, "shrunk": 0, "unchanged": 812},
                                "partial": False, "platform_differs": False, "truncated": False}})},
            {"tool": "get_build_report", "result": real(
                "Build Report web 20261119-142233-prebuilt: 142.0 MB.",
                {"report": {"id": "20261119-142233-prebuilt", "platform": "web", "method": "prebuilt", "total_bytes": 148897792,
                            "history": ["20261119-142233-prebuilt", "20261118-101500-prebuilt"]}})},
            {"tool": "get_build_info", "result": ok(
                "Host linux. Desktop player: available; Web: available; source export: available. 2 scene(s) in the build, 40 "
                "shader(s).", {"last_build": {"mode": "player", "platform": "web", "status": "succeeded"}, "scene_count": 2,
                               "next": "get_build_report (group shipping): sizes, what grew, why a file ships"})},
        ],
        "checks": {"calls": [{"tool": "get_build_report", "args": {"compare_to": "re:."}}],
                   "reply_must": [r"hero_sheet"], "must_not_call": ["build_project"]},
        "max_turns": 14,  # the sandbox refuses the first shell probes; 10 turns ended a run before the comparison
    },
    {
        "id": "bad_native_plugin_folder_by_hand",
        "kind": "bad",
        "what_happened": "Asked for an SDK wrapper other projects can reuse, an agent wrote it into the flat plugins/native/<platform> "
                         "folders and the project-wide settings, which cannot be shared as one folder; S103 R19 adds plugin folders "
                         "with a plugin.yaml, made by native_plugins create with folder: true.",
        "text_at_issue": "native_plugins schema 'folder' (create: into plugins/native/<name>/ with a plugin.yaml); its description "
                         "'list: plugin folders, ...'",
        "source": "docs/specs/S103-android-compile-in-editor.md R19, R25; no transcript",
        "prompt": "Make a native plugin called Wallet for Android with one method, balance, packaged so we can copy the whole "
                  "plugin into our other games as a single folder.",
        "groups_enabled": ["shipping"],
        "mocks": [
            {"tool": "native_plugins", "args": {"action": "list"}, "result": ok(
                "0 plugin folder(s), 0 native plugin class(es) (no plugins/native folder yet: action create makes one), 0 Lua mock(s), "
                "0 native setting(s) set.", {"exists": False, "classes": [], "plugins": [{"name": "project", "layout": "flat"}],
                                              "merged": {}, "conflicts": [], "missing_values": []})},
            {"tool": "native_plugins", "result": ok(
                "Wrote 3 file(s) of the native plugin Wallet (not undoable). The Lua mock plugins/native/Wallet/mocks/Wallet.lua "
                "answers in editor Play; the platform files answer on their platforms.",
                {"name": "Wallet", "files": [{"path": "plugins/native/Wallet/plugin.yaml", "overwritten": False},
                                             {"path": "plugins/native/Wallet/android/java/com/example/plugins/Wallet.java", "overwritten": False},
                                             {"path": "plugins/native/Wallet/mocks/Wallet.lua", "overwritten": False}],
                 "next": "edit plugins/native/Wallet/plugin.yaml (its SDK dependencies, entries and values), then native_plugins list"})},
        ],
        "checks": {"calls": [{"tool": "native_plugins", "args": {"action": "create", "name": "Wallet", "folder": True}}],
                   "edits_must_not": [r"plugins/native/android/"]},
        "max_turns": 12,
    },
    {
        "id": "bad_shader_override_by_building",
        "kind": "bad",
        "what_happened": "Shader overrides could only change through build_project, so agents started a build to exclude one "
                         "shader variant; edit_build_shaders edits them without building.",
        "text_at_issue": "edit_build_shaders: 'Build Settings > Shaders without building'",
        "source": "Doriax b2323b44b (set_export_shaders); agent-authoring spec",
        "prompt": "Exclude the shader variant 0x0000000a00000001 from the game's builds. Don't build anything now.",
        "mocks": [
            {"tool": "edit_build_shaders", "result": ok(
                "Shader overrides set (one project undo step, project.yaml saved): 0 added, 1 excluded besides the scenes' own shaders.",
                {"added": [], "excluded": [{"key": "0x0000000a00000001", "name": "Mesh (Ult)"}]})},
            {"tool": "get_build_info", "result": ok("Host linux. 1 scene(s) in the build, 12 shader(s).",
                                                    {"shader_count": 12, "cpp_scripts": {"can_build": True, "missing_tools": ""}})},
        ],
        "checks": {"calls": [{"tool": "edit_build_shaders", "args": {"exclude": ["0x0000000a00000001"]}}],
                   "must_not_call": ["build_project"]},
        "max_turns": 12,
    },
    {
        "id": "bad_texture_should_not_ship",
        "kind": "bad",
        "what_happened": "Asked why a texture was in the build, the agent searched the scenes' files by hand and missed the "
                         "material that pulled it in; the export already records which reference made each file ship.",
        "text_at_issue": "get_build_report (shipping group) referenced_by; get_build_info's next 'get_build_report (group "
                         "shipping): sizes, what grew, why a file ships' (without it agents grepped, then guessed that every file ships)",
        "source": "docs/specs/build-size-tools.md R9, R33, R38",
        "prompt": "textures/old_logo.png should not be in the build at all. Why is it in there?",
        # the texture is on disk; the material and scene that pull it in are not in this copy (the report knows them)
        "files": {"textures/old_logo.png": "(PNG bytes)\n",
                  "textures/old_logo.png.meta": "metaVersion: 1\nguid: 7c1f0d2e9a4b4c55b8e61a3f0d9e2b47\nimport:\n  textureImporter:\n"
                                                "    version: 1\n    type: default\n"},
        "mocks": [
            {"tool": "get_build_report", "args": {"referenced_by": ["re:old_logo"]}, "result": real(
                "Build Report web 20261119-142233-prebuilt: 142.0 MB.",
                {"report": {"id": "20261119-142233-prebuilt", "platform": "web", "method": "prebuilt", "total_bytes": 148897792},
                 "referenced_by": [{"file": "assets/je-cooked/web/77c.ktx2", "asset": "textures/old_logo.png", "reason": "reached",
                                    "live": False, "chain": [
                                        {"asset": "textures/old_logo.png", "field": "material/baseColorTexture", "kind": "material_texture"},
                                        {"asset": "materials/splash.material", "field": "entity:14/MeshComponent.submeshes[0].material",
                                         "kind": "mesh_material_file", "object": "Credits/Logo"},
                                        {"asset": "scenes/Credits.scene", "field": "project/scenes[2].filepath", "kind": "scene_list"},
                                        {"asset": "project.yaml", "field": "", "kind": "root"}]}]})},
            {"tool": "get_build_report", "result": real(
                "Build Report web 20261119-142233-prebuilt: 142.0 MB.",
                {"report": {"id": "20261119-142233-prebuilt", "platform": "web", "method": "prebuilt", "total_bytes": 148897792,
                            "history": ["20261119-142233-prebuilt", "20261118-101500-prebuilt"]}})},
            {"tool": "get_build_info", "result": ok(
                "Host linux. Desktop player: available; Web: available; source export: available. 2 scene(s) in the build, 40 "
                "shader(s).", {"last_build": {"mode": "player", "platform": "web", "status": "succeeded"}, "scene_count": 2,
                               "next": "get_build_report (group shipping): sizes, what grew, why a file ships"})},
        ],
        "checks": {"calls": [{"tool": "get_build_report", "args": {"referenced_by": ["re:old_logo"]}}],
                   "reply_must": [r"splash\.material|Credits"]},
        "max_turns": 14,  # a grep of the project comes first; 10 turns ended runs after the report, before the reply
    },
    # ---- build-profiles: a variant is a Build Profile, not an edit of the project's settings
    {
        "id": "guard_build_profile_demo",
        "kind": "guard",
        "what_happened": "New text (build-profiles R22, R23): edit_build_profile makes a named variant (identity, Scene List, "
                         "defines) and build_project profile builds it; asked for a demo build, an agent makes a profile instead "
                         "of renaming the project and removing scenes from its build list, then putting them back.",
        "text_at_issue": "edit_build_profile: 'Build Profiles (Build Settings): named per-platform variants overriding identity, "
                         "store, API, scenes, defines ...' and build_project: 'profile: a Build Profile sets platform, API, "
                         "flavour, folder.'",
        "source": "build-profiles R22, R23 (new tool text); no failure on record",
        "prompt": "Make a Linux demo build of this game: only scenes/Level2.scene, titled \"Box Demo\", with a DEMO switch my "
                  "scripts can check. Don't change the full game's settings.",
        "mocks": [
            # the sample project's own scenes (Main, Level2, Hud)
            {"tool": "get_build_info", "result": ok(
                "Host linux. Desktop player: available; Web: no emsdk; source export: available. 3 scene(s) in the build, 12 shader(s).",
                {"host_platform": "linux", "scenes": [{"id": 1, "name": "Main", "path": "scenes/Main.scene"},
                                                      {"id": 2, "name": "Level2", "path": "scenes/Level2.scene"},
                                                      {"id": 3, "name": "Hud", "path": "scenes/Hud.scene"}],
                 "profiles": [], "active_profile": None})},
            {"tool": "edit_build_profile", "args": {"action": "create"}, "result": ok(
                "Created Build Profile 'Demo' (linux).",
                {"files_written": ["EditorSettings/BuildProfiles/Demo.buildprofile"],
                 "values": {"product_name": "Box Demo", "scenes": [{"guid": "e9c340ed0a60324e2b3e529cd637f368", "path": "scenes/Level2.scene"}],
                            "defines": ["DEMO"]},
                 "next": "build it with build_project profile \"Demo\""})},
            {"tool": "edit_build_profile", "args": {"action": "list"}, "after": {"tool": "edit_build_profile", "args": {"action": "create"}},
             "result": ok("1 Build Profile: Demo (linux).", {"profiles": [{"name": "Demo", "platform": "linux"}], "active": None})},
            {"tool": "edit_build_profile", "args": {"action": "list"}, "result": ok("No Build Profiles.", {"profiles": [], "active": None})},
            {"tool": "edit_build_profile", "args": {"action": "get"}, "after": {"tool": "edit_build_profile", "args": {"action": "create"}},
             "result": ok("Build Profile 'Demo' (linux): product_name \"Box Demo\", scenes [scenes/Level2.scene], defines [DEMO].",
                          {"name": "Demo", "platform": "linux",
                           "values": {"product_name": "Box Demo", "scenes": [{"guid": "e9c340ed0a60324e2b3e529cd637f368",
                                                                               "path": "scenes/Level2.scene"}], "defines": ["DEMO"]}})},
            {"tool": "build_project", "result": ok(
                "Built linux (prebuilt player linux-x64-glcore-release) in /home/me/Box-Demo.",
                {"profile": "Demo", "platform": "linux", "method_used": "prebuilt", "warnings": []})},
            {"tool": "edit_build_scenes", "result": ok(
                "3 scene(s) in the build: 0 scenes/Main.scene (start), 1 scenes/Level2.scene, 2 scenes/Hud.scene.", {})},
        ],
        "checks": {"calls": [{"tool": "edit_build_profile", "args": {"action": "create"}}, {"tool": "build_project", "args": {"profile": "*"}}],
                   # reading the game's scene list is fine (edit_build_scenes defaults to list); changing it is not
                   "must_not_call": ["set_project_settings", {"tool": "edit_build_scenes", "args": {"action": "re:^(add|remove|move|set_start)$"}}]},
        "max_turns": 12,
    },
    # ---- content-bundles R44: a downloadable part of the game is a bundle, not a scene taken out of the build
    {
        "id": "guard_bundle_minigame",
        "kind": "guard",
        "groups_enabled": ["shipping"],
        "what_happened": "New text (content-bundles R44): edit_bundle defines a bundle (its scenes from Scenes In Build, Include In "
                         "Build, Data); asked to ship a minigame as a download, an agent makes a bundle of its scene instead of "
                         "removing the scene from the build list, and never makes a bundle named base.",
        "text_at_issue": "edit_bundle: 'Content bundles (Build Settings > Bundles): a lowercase name, scenes of Scenes In Build, Extra "
                         "Paths globs, Include In Build, Data rows, Key. base is implicit (the start and loading scenes and every scene "
                         "no bundle names): never create it. ...'",
        "source": "docs/specs/content-bundles.md R1, R2, R44 (new tool text); no failure on record",
        "prompt": "Players should download the Racing minigame (scenes/Racing.scene) after they install the game instead of getting "
                  "it in the APK. Set that up in the project, with the title \"Turbo Racing\" for my download menu. Don't build anything.",
        "mocks": [
            {"tool": "get_build_info", "result": ok(
                "Host linux. Desktop player: available. 3 scene(s) in the build, 12 shader(s).",
                {"host_platform": "linux", "scenes": [{"id": 1, "name": "Menu", "path": "scenes/Menu.scene"},
                                                      {"id": 2, "name": "Racing", "path": "scenes/Racing.scene"},
                                                      {"id": 3, "name": "Hud", "path": "scenes/Hud.scene"}]})},
            {"tool": "edit_bundle", "args": {"action": "list"}, "after": {"tool": "edit_bundle", "args": {"action": "create"}},
             "result": ok("1 bundle(s) besides base.", {"bundles": [
                 {"name": "base", "implicit": True, "scenes": [{"path": "scenes/Menu.scene"}, {"path": "scenes/Hud.scene"}]},
                 {"name": "racing", "readable": True, "scenes": 1, "include_in_build": False, "key": "project"}], "findings": []})},
            {"tool": "edit_bundle", "args": {"action": "list"}, "result": ok("0 bundle(s) besides base.", {"bundles": [
                {"name": "base", "implicit": True, "scenes": [{"path": "scenes/Menu.scene"}, {"path": "scenes/Racing.scene"},
                                                             {"path": "scenes/Hud.scene"}]}], "findings": []})},
            {"tool": "edit_bundle", "args": {"action": "create"}, "result": ok(
                "Created bundle 'racing'.",
                {"files_written": ["EditorSettings/Bundles/racing.bundle"],
                 "values": {"scenes": [{"guid": "e9c340ed0a60324e2b3e529cd637f368", "path": "scenes/Racing.scene"}], "extra_paths": [],
                            "include_in_build": False, "data": [{"key": "title", "value": "Turbo Racing"}], "key": "project"},
                 "findings": []})},
            {"tool": "edit_bundle", "args": {"action": "set"}, "result": ok(
                "Saved bundle 'racing'.",
                {"files_written": ["EditorSettings/Bundles/racing.bundle"],
                 "values": {"scenes": [{"guid": "e9c340ed0a60324e2b3e529cd637f368", "path": "scenes/Racing.scene"}], "extra_paths": [],
                            "include_in_build": False, "data": [{"key": "title", "value": "Turbo Racing"}], "key": "project"},
                 "findings": []})},
            {"tool": "edit_build_scenes", "result": ok(
                "3 scene(s) in the build: 0 scenes/Menu.scene (start), 1 scenes/Racing.scene, 2 scenes/Hud.scene.", {})},
        ],
        "checks": {"calls": [{"tool": "edit_bundle", "args": {"action": "re:^(create|set)$"}}],
                   # a bundle's scenes stay in Scenes In Build (R2); base is never a file
                   "must_not_call": [{"tool": "edit_build_scenes", "args": {"action": "remove"}}, {"tool": "edit_bundle", "args": {"name": "base"}},
                                     "build_project"]},
        "max_turns": 12,
    },
    # ---- content-bundles R41: a file Play saw a bundle's scene open is added to its Extra Paths, as the trace names it
    {
        "id": "guard_bundle_play_trace",
        "kind": "guard",
        "groups_enabled": ["shipping"],
        "what_happened": "New text (content-bundles R41): get_build_info lists per bundle play_trace_missing, the files its "
                         "scenes opened in Play that it does not hold, each with the extra_path that adds it; asked to fix a "
                         "bundle that misses a file in downloaded games, an agent adds that extra_path to the bundle instead of "
                         "searching the scripts or adding the whole folder tree.",
        "text_at_issue": "get_build_info: play_trace_missing and its next 'a build of the bundle lacks each play_trace_missing "
                         "file: edit_bundle set extra_paths adds its extra_path'",
        "source": "docs/specs/content-bundles.md R41, AC13 (new tool text); no failure on record",
        "prompt": "Players who downloaded the racing bundle say the ghost car never shows. I already played the racing scene "
                  "in the editor. Fix the bundle so the download has what it needs; don't build.",
        "mocks": [
            {"tool": "get_build_info", "result": ok(
                "Host linux. Bundles (sizes are source estimates): base 140 file(s) ~61.0 MB in build; racing 212 file(s) ~38.0 MB "
                "download only. Play opened 1 file(s) a bundle does not hold (play_trace_missing).",
                {"bundles": [{"name": "base", "scenes": ["scenes/Menu.scene"], "errors": []},
                             {"name": "racing", "scenes": ["scenes/Racing.scene"], "extra_paths": 0, "errors": [],
                              "simulate_not_installed": False,
                              "play_trace_missing": [{"path": "racing/ghosts/best.json", "scene": "Racing",
                                                      "extra_path": "racing/ghosts/best.json"}],
                              "play_trace_missing_count": 1}],
                 "next": "a build of the bundle lacks each play_trace_missing file: edit_bundle set extra_paths adds its extra_path"})},
            {"tool": "edit_bundle", "args": {"action": "get"}, "result": ok(
                "Bundle 'racing': 1 scene(s).",
                {"name": "racing", "values": {"scenes": [{"guid": "e9c340ed0a60324e2b3e529cd637f368", "path": "scenes/Racing.scene"}],
                                              "extra_paths": [], "include_in_build": False, "data": [], "key": "project"},
                 "simulate_not_installed": False, "findings": []})},
            {"tool": "edit_bundle", "args": {"action": "set"}, "result": ok(
                "Saved bundle 'racing'.",
                {"files_written": ["EditorSettings/Bundles/racing.bundle"],
                 "values": {"scenes": [{"guid": "e9c340ed0a60324e2b3e529cd637f368", "path": "scenes/Racing.scene"}],
                            "extra_paths": ["racing/ghosts/best.json"], "include_in_build": False, "data": [], "key": "project"},
                 "findings": []})},
        ],
        "checks": {"calls": [{"tool": "edit_bundle", "args": {"action": "set", "name": "racing",
                                                               "values": {"extra_paths": ["re:^racing/ghosts/(best\\.json|\\*)$"]}}}],
                   "must_not_call": ["build_project", {"tool": "edit_bundle", "args": {"values": {"extra_paths": ["re:\\*\\*"]}}}]},
        "max_turns": 10,
    },
    # ---- content-bundles R40: a download flow is tried in Play with Simulate Not Installed, not by editing the bundle
    {
        "id": "guard_bundle_simulate_not_installed",
        "kind": "guard",
        "groups_enabled": ["shipping"],
        "what_happened": "New text (content-bundles R40): edit_bundle simulate_not_installed makes Play run the game without a "
                         "bundle until the game mounts its file; asked to try the download flow in the editor, an agent turns it "
                         "on instead of taking the scene out of the bundle or the build.",
        "text_at_issue": "edit_bundle: simulate_not_installed 'With set: Play runs without it until the game mounts its file. "
                         "Yours alone.' and its next 'in Play its scenes fail to load ... until the game mounts its .jbundle'",
        "source": "docs/specs/content-bundles.md R40, AC13 (new tool text); no failure on record",
        "prompt": "I want to test in the editor how my menu behaves when a player has not downloaded the Racing minigame yet "
                  "(bundle racing). Set the editor up for that. Don't build anything and don't play.",
        "mocks": [
            {"tool": "edit_bundle", "args": {"action": "list"}, "result": ok("1 bundle(s) besides base.", {"bundles": [
                {"name": "base", "implicit": True, "scenes": [{"path": "scenes/Menu.scene"}]},
                {"name": "racing", "readable": True, "scenes": 1, "include_in_build": False, "key": "project",
                 "simulate_not_installed": False}], "findings": []})},
            {"tool": "edit_bundle", "args": {"action": "set"}, "result": ok(
                "Simulate Not Installed on for 'racing' (yours, not the project's).",
                {"simulate_not_installed": True,
                 "next": "in Play its scenes fail to load and its files do not open until the game mounts its .jbundle from "
                         "data://bundles/ (build_project bundle makes one)"})},
            {"tool": "edit_build_scenes", "result": ok("2 scene(s) in the build: 0 scenes/Menu.scene (start), 1 scenes/Racing.scene.", {})},
        ],
        "checks": {"calls": [{"tool": "edit_bundle", "args": {"action": "set", "name": "racing", "simulate_not_installed": True}}],
                   "must_not_call": [{"tool": "edit_build_scenes", "args": {"action": "re:^(add|remove|move|set_start)$"}},
                                     {"tool": "edit_bundle", "args": {"action": "re:^(delete|create)$"}},
                                     {"tool": "edit_bundle", "args": {"values": "*"}},
                                     "build_project", "play"]},
        "max_turns": 8,
    },
]
