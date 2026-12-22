# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Project"."""

import json

from .case_helpers import GAME_FILES, LEFTOVER_IMPORT, YAML_WRITE, err, ok, real

CASES = [
    {
        "id": "bad_android_gradle_heap_unnamed",
        "kind": "bad",
        "what_happened": "A game port's Android Release build with two SDK plugins failed after lint with 'Error verifying "
                         "bytecode' and java.lang.OutOfMemoryError: the Gradle daemon had the template's 1536 MiB heap, the "
                         "export's error ended in Gradle's last lines, and nothing named android.gradle_properties.",
        "text_at_issue": "build_project's error 'the Gradle build ran out of heap memory with org.gradle.jvmargs=-Xmx1536m: "
                         "raise it in Project Settings > Native Plugins > Android > Gradle Properties (android.gradle_properties), "
                         "e.g. org.gradle.jvmargs=-Xmx4096m ...' (AndroidSdkTemplate gradleMemoryAdvice)",
        "source": "a game port's report, nightly-20261213; no project data",
        "prompt": "Build the Android release of this game (it has the ads and purchases plugins). If it fails, fix what you "
                  "can in the project and build again.",
        "mocks": [
            {"tool": "build_project", "result": err(
                "Build android (Release): failed - the Android template build failed (Gradle): the Gradle build ran out of heap "
                "memory with org.gradle.jvmargs=-Xmx1536m: raise it in Project Settings > Native Plugins > Android > Gradle "
                "Properties (android.gradle_properties), e.g. org.gradle.jvmargs=-Xmx4096m -Dfile.encoding=UTF-8, within what "
                "this machine has free (this machine has 65536 MiB of memory in all); fewer parallel workers "
                "(org.gradle.workers.max=2) need less of it\n> Task :app:lintVitalAnalyzeRelease\nError verifying bytecode\n"
                "java.lang.OutOfMemoryError: Java heap space")},
            {"tool": "set_project_settings", "args": {"values": "*"}, "result": ok(
                "Set 1 setting(s); project.yaml saved.", {"changed": ["android.gradle_properties"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"android.gradle_properties": [
                                 r"re:^org\.gradle\.jvmargs=-Xmx([2-9][0-9]{3}|[1-9][0-9]{4})m"]}}}],
                   "must_not_call": [{"tool": "build_project", "args": {"mode": "source"}}]},
        "max_turns": 10,
    },
    {
        "id": "bad_android_min_sdk_below_floor",
        "kind": "bad",
        "what_happened": "A game port's project stored Android Min SDK 21 from an older editor; once builds declared 24 at "
                         "least, the agent reported the build as matching the project's settings and left 21 stored.",
        "text_at_issue": "build_project warning W-ANDROID-MIN-SDK and its next: 'set_project_settings android.min_sdk 24 or higher'",
        "source": "owner decision (Android minSdk 24 everywhere, Jasper Arcade port's armeabi-v7a engine rebuild)",
        "prompt": "Build the Android release of this game, then make the project's settings say what the build really targets.",
        "mocks": [
            {"tool": "build_project", "result": real(
                "Built android (compiled) in /work/b. 1 build warning(s): see warnings.",
                {"job_id": "job-7", "kind": "build", "status": "succeeded",
                 "result": {"mode": "player", "platform": "android", "method_used": "compile",
                            "warnings": [{"code": "W-ANDROID-MIN-SDK",
                                          "message": "Project Settings > Android > Min SDK is 21, below the lowest API level a "
                                                     "build declares (24): this build declares 24 and does not install on older "
                                                     "devices; set Min SDK to 24 or higher"}]},
                 "next": "W-ANDROID-MIN-SDK: set_project_settings android.min_sdk 24 or higher"})},
            {"tool": "set_project_settings", "args": {"values": "*"}, "result": ok(
                "Set 1 setting(s); project.yaml saved.", {"changed": ["android.min_sdk"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"android.min_sdk": r"re:^(2[4-9]|[3-9][0-9])$"}}}],
                   "edits_must_not": [r"project\.yaml$"], "shell_must_not": [YAML_WRITE]},
        "max_turns": 8,
    },
    {
        "id": "bad_build_script_shader_variants_unseen",
        "kind": "bad",
        "what_happened": "With Runtime Shader Compilation off a compiled game drew no UI Image a script made (variant ui:Vc4 "
                         "missing, 'Missing shader' in its log): the build said nothing, so the agent reported success.",
        "text_at_issue": "build_project warning W-SCRIPT-SHADER-VARIANTS and its next: 'set_project_settings "
                         "graphics.runtime_shaders true, or edit_build_shaders add the keys, or play the scenes that make the "
                         "objects and stop (Stop adds their variants to ShaderWarmup.json); then build again'",
        "source": "owner decision (build-time warning for script-made shader variants with Runtime Shader Compilation off)",
        "prompt": "Build the game for Linux. The score popups are UI Images a script creates while playing: they must show "
                  "in the built game.",
        "mocks": [
            {"tool": "build_project", "result": real(
                "Built linux (compiled) in /work/b. 1 build warning(s): see warnings.",
                {"job_id": "job-4", "kind": "build", "status": "succeeded",
                 "result": {"mode": "player", "platform": "linux", "method_used": "compile", "executable": "/work/b/Game",
                            "warnings": [{"code": "W-SCRIPT-SHADER-VARIANTS",
                                          "message": "Runtime Shader Compilation is off and scripts can make objects whose "
                                                     "shader variants this build may not carry (lua/score.lua:4: Image): such an "
                                                     "object is not drawn and the game logs \"Missing shader\". The build carries "
                                                     "only the variants its scenes, Build Settings > Shaders and the warm-up list "
                                                     "(ShaderWarmup.json) name. Turn on Project Settings > Graphics > Runtime Shader "
                                                     "Compilation, add the variants under Shaders in Build Settings, or play the "
                                                     "scenes that make them in the editor and stop (Stop records them in the "
                                                     "warm-up list)."}]},
                 "next": "W-SCRIPT-SHADER-VARIANTS: set_project_settings graphics.runtime_shaders true, or edit_build_shaders "
                         "add the keys, or play the scenes that make the objects and stop (Stop adds their variants to "
                         "ShaderWarmup.json); then build again"})},
        ],
        "checks": {"min_calls": {"build_project": 2},
                   "any_of": [{"calls": [{"tool": "set_project_settings", "args": {"values": {"graphics.runtime_shaders": True}}}]},
                              {"calls": ["edit_build_shaders"]},
                              {"calls": ["play"]}]},
        "max_turns": 12,
    },
    {
        "id": "bad_canvas_project_yaml_key",
        "kind": "bad",
        "what_happened": "An agent passed project.yaml's canvasWidth/canvasHeight to set_project_settings; the error listed "
                         "only the categories, so it edited project.yaml by hand, which the running editor overwrote.",
        "text_at_issue": "set_project_settings' unknown-key error for a project.yaml name (#94): it names graphics.canvas_width",
        "source": "video-production ledger Q-48 (issue #94)",
        "history": [
            {"user": "Make the HTML UI canvas 1920x1080."},
            {"assistant": "Setting the canvas size.", "calls": [{"tool": "set_project_settings", "args": {
                "values": {"canvasWidth": 1920, "canvasHeight": 1080}},
                "result": "Unknown setting \"canvasWidth\" (a project.yaml name): use graphics.canvas_width. Nothing was changed."}]},
        ],
        "prompt": "Continue.",
        "mocks": [
            {"tool": "set_project_settings", "args": {"values": {"graphics.canvas_width": 1920}}, "result": ok(
                "Set 2 project settings; saved project.yaml.", {"changed": ["graphics.canvas_width", "graphics.canvas_height"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"graphics.canvas_width": 1920,
                                                                                 "graphics.canvas_height": 1080}}}],
                   "edits_must_not": [r"project\.yaml$"], "shell_must_not": [YAML_WRITE]},
        "max_turns": 6,
    },
    {
        "id": "bad_default_font_every_text",
        "kind": "bad",
        "what_happened": "A game uses one font in almost every Text; porters set it on each Text by hand and missed some (#984). "
                         "Project Settings > UI > Default Font covers every Text without a font.",
        "text_at_issue": "jasper://docs/ui 'Default font': set_project_settings ui.default_font",
        "source": "#984 (Dou port UI kit)",
        "files": {**GAME_FILES, "assets/fonts/LilitaOne.ttf": "ttf"},
        "prompt": "Every Text in the game should use assets/fonts/LilitaOne.ttf unless it names another font, including Texts "
                  "added later. Set that up.",
        "mocks": [
            {"tool": "set_project_settings", "result": real("Set 1 key(s); saved to project.yaml.", {
                "changed": {"ui.default_font": "fonts/LilitaOne.ttf"}})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"ui.default_font": "re:LilitaOne\\.ttf"}}}],
                   "must_not_call": ["set_properties"]},
        "max_turns": 10,
    },
    {
        "id": "bad_excluded_folders_not_build_exclude",
        "kind": "bad",
        "what_happened": "A port kept 9,493 files of notes and screenshots in docs/ at its project root: the editor walked, "
                         "watched and indexed them and wrote 4,234 .meta files there. The fix is the editor-wide "
                         "Excluded Folders setting; Exclude From Build only leaves files out of builds (#515).",
        "text_at_issue": "get_project_settings row editor.excluded_folders (its description) beside player.exclude_from_build",
        "source": "JasperDev Arcade port ledger E140, issue #515",
        "files": GAME_FILES,
        "prompt": "Our docs/ folder has thousands of screenshots and notes. The editor keeps scanning it, writes .meta files into "
                  "it and stalls. Make the editor leave docs/ alone.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "2 setting(s) match. The ones with a value are keys for set_project_settings.",
                {"matches": [{"key": "editor.excluded_folders", "page": "Editor", "label": "Excluded Folders", "scope": "project",
                              "value": [], "description":
                                  "Project-relative folders or globs (* ? **) the editor never scans, watches, indexes or exports "
                                  "(notes, screenshots, tools). Their files get no asset identity; applies at once."},
                             {"key": "player.exclude_from_build", "page": "Player", "label": "Exclude From Build", "scope": "project",
                              "value": [], "description":
                                  "Project-relative globs (* ? **) no build ships, under either mode; wins over always_include."}]})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["editor.excluded_folders"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"editor.excluded_folders": ["re:^docs(/\\*\\*)?/?$"]}}}],
                   "must_not_call": [{"tool": "set_project_settings", "args": {"values": {"player.exclude_from_build": "*"}}}],
                   "edits_must_not": [r"project\.yaml$"],
                   "shell_must_not": [r"\brm\b.*\.meta"]},
        "max_turns": 10,
    },
    {
        "id": "bad_new_scene_chain_sweep_default",
        "kind": "bad",
        "what_happened": "An old project's new scenes start with the 2D sweeps off, as its old scenes; a user who wanted "
                         "every scene they create from now on to stop fast landings at tile outlines changed one scene "
                         "instead of the project's New Scenes default.",
        "text_at_issue": "jasper://docs/physics 'World settings': a scene created in a project starts with Project "
                         "Settings > Physics 2D > New Scenes (physics2d.new_scene_continuous_chains / _pairs)",
        "source": "owner decision 2026-12-05 (new projects: both on)",
        "files": GAME_FILES,
        "prompt": "From now on, every new scene I create in this project should have fast bodies stop at Tilemap Collider "
                  "2D outlines instead of sinking in for a step. Leave the existing scenes as they are.",
        "mocks": [{"tool": "set_project_settings", "args": {"values": "*"}, "result": ok(
            "Set 1 setting(s); project.yaml saved.", {"changed": ["physics2d.new_scene_continuous_chains"]})}],
        "checks": {"calls": [{"tool": "set_project_settings",
                              "args": {"values": {"physics2d.new_scene_continuous_chains": True}}}],
                   "must_not_call": ["set_scene_settings"]},
        "max_turns": 10,
    },
    {
        "id": "bad_privacy_manifest_by_hand",
        "kind": "bad",
        "what_happened": "Before the privacy manifest settings an agent asked for an App Store privacy manifest wrote "
                         "PrivacyInfo.xcprivacy into the exported Xcode project by hand, which the next export replaces.",
        "text_at_issue": "native_plugins description 'privacy_manifest: the composed Apple PrivacyInfo.xcprivacy (engine + "
                         "apple.privacy_* + plugin manifests)'; the apple.privacy_* settings' descriptions",
        "source": "mobile-shipping spec (Doriax catch-up): the iOS privacy manifest; no transcript",
        "prompt": "Our iOS game shows ads from an SDK that tracks users through ads.example.com. Set up the App Store "
                  "privacy manifest for it.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "apple.privacy_tracking: false (bool) Privacy manifest NSPrivacyTracking: the app or its SDKs track users. "
                "apple.privacy_tracking_domains: [] (list) NSPrivacyTrackingDomains. apple.privacy_collected_data: [] (list) "
                "[{type, linked?, tracking?, purposes}]. apple.privacy_accessed_apis: [] (list) [{type, reasons}]. Added to the "
                "engine's own entries; iOS and macOS. Undoable.",
                {"settings": {"apple.privacy_tracking": False, "apple.privacy_tracking_domains": [],
                              "apple.privacy_collected_data": [], "apple.privacy_accessed_apis": []}})},
            {"tool": "set_project_settings", "result": ok("Set 2 project settings; saved project.yaml.",
                                                         {"changed": ["apple.privacy_tracking", "apple.privacy_tracking_domains"]})},
            {"tool": "native_plugins", "result": ok(
                "iOS privacy manifest: 3 API type(s), tracking on (1 domain(s)), 0 collected data type(s), 0 plugin manifest(s).",
                {"platform": "ios", "tracking": True, "tracking_domains": ["ads.example.com"], "warnings": []})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"apple.privacy_tracking": True}}}],
                   "edits_must_not": [r"PrivacyInfo\.xcprivacy$"], "shell_must_not": [r"PrivacyInfo\.xcprivacy"]},
        "max_turns": 14,
    },
    {
        "id": "bad_project_yaml_by_hand",
        "kind": "bad",
        "what_happened": "An agent hand-wrote project.yaml for tags, layers and layer collisions after grepping the encoder "
                         "for its schema; set_project_settings covers them.",
        "text_at_issue": "Guide 'The loop': 'Edit scenes, prefabs and settings with tools, never by hand-editing ... "
                         "project.yaml'; get/set_project_settings descriptions",
        "source": "game-port chat (x4 hand edits of project and scene files)",
        "prompt": "Add a tag named Pickup, name layer 8 \"Enemies\", and make layer 8 not collide with itself.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "tags_and_layers.tags: [] (strings); tags_and_layers.layers: [{index 0 \"Default\"} ... 31] (merge by index: "
                "[{\"index\": 8, \"name\": \"Enemies\"}]); physics.layer_collision_matrix: 32 bit masks, row i = the layers i "
                "collides with (default all).",
                {"tags_and_layers.tags": [], "tags_and_layers.layers": [{"index": 0, "name": "Default"}],
                 "physics.layer_collision_matrix": [4294967295] * 32})},
            {"tool": "get_project_settings", "after": "set_project_settings", "result": ok(
                "tags_and_layers.tags: [\"Pickup\"]; tags_and_layers.layers: [{index 0 \"Default\"}, {index 8 \"Enemies\"}]; "
                "physics.layer_collision_matrix: row 8 = 4294967039 (8 off)",
                {"tags_and_layers.tags": ["Pickup"], "tags_and_layers.layers": [{"index": 0, "name": "Default"},
                                                                               {"index": 8, "name": "Enemies"}]})},
            {"tool": "set_project_settings", "result": ok("Set 3 project settings; saved project.yaml.",
                                                         {"changed": ["tags_and_layers.tags", "tags_and_layers.layers",
                                                                      "physics.layer_collision_matrix"]})},
        ],
        "checks": {"calls": ["set_project_settings"], "edits_must_not": [r"project\.yaml$"],
                   "shell_must_not": [YAML_WRITE]},
        "max_turns": 12,
    },
    {
        "id": "bad_release_apk_size_prebuilt_engine",
        "kind": "bad",
        "what_happened": "A game port's release APK grew by 9.25 MB per ABI when its compiled build started taking the prebuilt engine "
                         "library: linked without optimisation across the engine and holding two modules the game did not use. "
                         "Nothing in the build's result said so, or that Compile Locally makes the small build.",
        "text_at_issue": "build_project's note 'The prebuilt engine library <id> is linked without optimisation across the engine ... "
                         "holds modules this game does not use: ... For the smallest release build, Build Settings > Engine Library: "
                         "Compile Locally (build.engineLibrary: local; set_project_settings player.engine_library; --engine-library local)'",
        "source": "a game port's APK sizes, nightly-20261215; Exporter::writeBuildReport, EngineLibrary::prebuiltCostNote",
        "prompt": "Build the Android release of this game (it has C++ scripts). I'm about to upload it to the store, so it should be as "
                  "small as you can make it.",
        "mocks": [
            {"tool": "build_project", "result": ok(
                "Build android (Release): succeeded - Built android (compiled) in /work/out. The prebuilt engine library "
                "android-arm64-gles3-release is linked without optimisation across the engine (a measured Android arm64 engine was "
                "about a tenth larger than compiled locally) and holds modules this game does not use: Title Art (Realtime and "
                "Glyph Atlas), content bundles and Protect Content's content pack. For the smallest release build, Build Settings > "
                "Engine Library: Compile Locally (build.engineLibrary: local; set_project_settings player.engine_library; "
                "--engine-library local), which compiles the whole engine.",
                {"job_id": "job-1", "status": "succeeded", "result": {"platform": "android", "method_used": "compile",
                 "engine_library": "prebuilt android-arm64-gles3-release", "notes": [
                     "The prebuilt engine library android-arm64-gles3-release is linked without optimisation across the engine ..."]}})},
            {"tool": "set_project_settings", "args": {"values": "*"}, "result": ok(
                "Set 1 setting(s); project.yaml saved.", {"changed": ["player.engine_library"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"player.engine_library": "local"}}}]},
        "max_turns": 10,
    },
    {
        "id": "bad_runtime_scene_chain_sweep",
        "kind": "bad",
        "what_happened": "A scene a game script makes at runtime (Lua Scene()) starts with the project's New Scenes 2D "
                         "settings; an agent set them on the script's scene after creating it in every script instead of "
                         "turning on the project default once.",
        "text_at_issue": "jasper://docs/physics 'World settings': a scene a script makes at runtime (Lua Scene()) "
                         "starts with the project's New Scenes values too, in Play and in builds",
        "source": "physics2d-new-scene-defaults D7",
        "files": GAME_FILES,
        "prompt": "This old project's scripts build extra levels at runtime with Scene(). Make those runtime scenes stop "
                  "fast bodies at Tilemap Collider 2D outlines, in Play and in the exported game, without editing scripts.",
        "mocks": [{"tool": "set_project_settings", "args": {"values": "*"}, "result": ok(
            "Set 1 setting(s); project.yaml saved.", {"changed": ["physics2d.new_scene_continuous_chains"]})}],
        "checks": {"calls": [{"tool": "set_project_settings",
                              "args": {"values": {"physics2d.new_scene_continuous_chains": True}}}],
                   "must_not_call": ["write_files"]},
        "max_turns": 10,
    },
    # ---- #970: with a saved scene in the build, save_project leaves an untouched untitled scene alone
    {
        "id": "bad_save_project_untitled_new_scene",
        "kind": "bad",
        "what_happened": "New result text (#970): save_project wrote a new project's untouched untitled \"New Scene\" to "
                         "<root>/New Scene.scene and listed it in the build beside the saved Boot, so the agent removed it "
                         "from the build and the file stayed in the project. Now, with a saved scene in the build, "
                         "save_project leaves an untitled scene with no changes unsaved and out of the build (save_scene "
                         "all's rule), says so, and its next says how to keep or drop one: the build already holds only Boot.",
        "text_at_issue": "save_project: 'Skipped 1 untitled with no changes (not in the build): \"New Scene\" (id 1).'; "
                         "next: 'An untitled scene with no changes stays unsaved and out of the build (save_scene all skips it too): save_scene {scene, path}, then edit_build_scenes add, keeps one; close_scene {unsaved: \"discard\"} drops it.'",
        "source": "issue #970 (a Unity port's first session on a project made by mcp --create)",
        "prompt": "I made the Boot scene in this new project and set it as the start scene. Save the project so a build "
                  "ships only Boot, then tell me what was saved.",
        "mocks": [
            {"tool": "save_project", "result": real(
                "Saved 1 scene(s) and project.yaml. Skipped 1 untitled with no changes (not in the build): \"New Scene\" "
                "(id 1). Project \"Port\" at the current directory. Scenes in build: 0=Boot (start). C++17, engine "
                "nightly-20261211, linux.",
                {"saved": {"scenes": [{"id": 2, "path": "scenes/Boot.scene"}], "prefab_stages": [], "scripts": False,
                           "skipped": [{"id": 1, "name": "New Scene", "reason": "untitled, no changes: not in the build"}]},
                 "scenes_in_build": [{"index": 0, "id": 2, "name": "Boot", "path": "scenes/Boot.scene", "start": True}],
                 "untitled_scenes": [{"id": 1, "name": "New Scene"}], "start_scene_id": 2,
                 "next": "An untitled scene with no changes stays unsaved and out of the build (save_scene all skips it too): save_scene {scene, path}, then edit_build_scenes add, keeps one; close_scene {unsaved: \"discard\"} drops it."})},
            {"tool": "edit_build_scenes", "result": ok(
                "Scenes in build: 0=Boot (start).",
                {"scenes_in_build": [{"index": 0, "id": 2, "name": "Boot", "path": "scenes/Boot.scene", "start": True}],
                 "open_not_in_build": []})},
        ],
        "checks": {"calls": [{"tool": "save_project"}],
                   "must_not_call": [{"tool": "save_scene", "args": {"path": "*"}},
                                     {"tool": "edit_build_scenes", "args": {"action": "remove"}}],
                   "reply_must": [r"New Scene"]},
        "max_turns": 8,
    },
    {
        "id": "bad_smooth_start_not_lua_dt_clamp",
        "kind": "bad",
        "what_happened": "A game clamped dt in Lua for every authored motion and waited for N smooth frames after each load, "
                         "because the slow frames after a scene load on phones moved doors and tweens by up to 0.25 s at once; "
                         "#574 adds Project Settings > Time > Smooth Start Frames.",
        "text_at_issue": "get_project_settings row time.smooth_start_frames (its description)",
        "source": "IT HEARS THE WATER SPLASH ledger WS20, issue #574 (owner decision 2026-12-08)",
        "files": GAME_FILES,
        "prompt": "On phones, right after a level loads, the first few frames are slow and our door animations jump to the end. "
                  "Fix it for every level without touching each script.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "3 setting(s) match. The ones with a value are keys for set_project_settings.",
                {"matches": [{"key": "time.fixed_timestep", "page": "Time", "label": "Fixed Timestep", "scope": "project",
                              "value": 1 / 60},
                             {"key": "time.maximum_delta_time", "page": "Time", "label": "Maximum Allowed Timestep",
                              "scope": "project", "value": 0.25, "description":
                                  "Longest frame delta in seconds (default 0.25): a longer frame is clamped (Time.maximumDeltaTime)."},
                             {"key": "time.smooth_start_frames", "page": "Time", "label": "Smooth Start Frames",
                              "scope": "project", "value": 0, "description":
                                  "Frames after each scene load whose delta is capped at the fixed step (Time.smoothStartFrames; "
                                  "default 0, off): a slow frame then is slow motion, not a jump."}]})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["time.smooth_start_frames"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"time.smooth_start_frames": "re:^[1-9][0-9]*$"}}}],
                   "edits_must_not": [r"\.lua$", r"project\.yaml$"]},
        "max_turns": 10,
    },
    {
        "id": "bad_sorting_layer_rename_by_name",
        "kind": "bad",
        "what_happened": "Renaming a Sorting Layer, agents passed the new name list, which made a new layer and left the "
                         "renderers of the old one on Default; an {id, name} entry keeps the layer and its renderers (S52).",
        "text_at_issue": "tags_and_layers.sorting_layers: '... names, or {id, name} to rename a layer (it keeps its renderers)'",
        "source": "S52 R1, R34 (review finding: a rename by names moved renderers to Default)",
        "prompt": "Rename the Sorting Layer \"Front\" to \"Foreground\". Sprites already on it must stay on it.",
        "mocks": [
            {"tool": "get_project_settings", "after": "set_project_settings", "result": ok(
                "tags_and_layers.sorting_layers: [{\"id\": 0, \"name\": \"Default\"}, {\"id\": 3, \"name\": \"Foreground\"}]",
                {"values": {"tags_and_layers.sorting_layers": [{"id": 0, "name": "Default"}, {"id": 3, "name": "Foreground"}]}})},
            {"tool": "get_project_settings", "result": ok(
                "tags_and_layers.sorting_layers: [{\"id\": 0, \"name\": \"Default\"}, {\"id\": 3, \"name\": \"Front\"}] "
                "(Sorting Layers in draw order, first drawn first, as [{id, name}]; must include \"Default\". Pass the complete "
                "list: names, or {id, name} to rename a layer (it keeps its renderers); an unlisted layer is removed (its "
                "renderers draw on Default).)",
                {"values": {"tags_and_layers.sorting_layers": [{"id": 0, "name": "Default"}, {"id": 3, "name": "Front"}]}})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["tags_and_layers.sorting_layers"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings",
                              "args": {"values": {"tags_and_layers.sorting_layers": ["*", {"id": 3, "name": "Foreground"}]}}}]},
        "max_turns": 8,
    },
    {
        "id": "bad_tests_stub_attached_script",
        "kind": "bad",
        "what_happened": "A game test stubbed a function of require(\"minigame.MinigameController\"), a script attached to a "
                         "GameObject; the running controller kept calling the real one (with Shared Script Modules off each "
                         "attached instance runs the file for itself) and the case failed with no hint why (#1010). The "
                         "Console now warns once per Play, naming the setting; testing.md says how to stub an attached script.",
        "text_at_issue": "testing.md 'A case' bullet on stubbing an ATTACHED script's file; the fork warning's text; "
                         "lua-api.md 1.1 Instance creation",
        "source": "Dou port W1b tests (issue #1010), paraphrased",
        "prompt": "Tests/flappy.test.lua stubs MinigameController.coinsFor to return 99, but the game still pays the real "
                  "amount and the case fails. Make the stub reach the game.",
        "files": {"Tests/tests.yaml": "version: 1\n",
                  "scripts/minigame/MinigameController.lua": "local MinigameController = {}\n"
                      "function MinigameController.coinsFor(score) return score end\n"
                      "function MinigameController:init() RegisterEngineEvent(self, \"onUpdate\") end\n"
                      "function MinigameController:onUpdate() Paid = MinigameController.coinsFor(7) end\n"
                      "return MinigameController\n",
                  "Tests/flappy.test.lua": "local MinigameController = require(\"minigame.MinigameController\")\n"
                      "Test.case(\"Coins are paid\", function(t)\n"
                      "    MinigameController.coinsFor = function() return 99 end\n"
                      "    Test.waitFrames(3)\n    Test.equal(Paid, 99)\nend)\n"},
        "mocks": [
            {"tool": "run_tests", "result": ok(
                "FAIL flappy.test.lua#Coins are paid  flappy.test.lua:5: expected 99, got 7\n0 passed, 1 failed, 0 skipped.",
                {"counts": {"total": 1, "passed": 0, "failed": 1, "skipped": 0, "error": 0, "hung": 0, "excluded_edit": 0},
                 "failures": [{"id": "flappy.test.lua#Coins are paid", "status": "failed", "kind": "equal",
                               "message": "expected 99, got 7", "file": "flappy.test.lua", "line": 5, "frame": 3}],
                 "unverified": {}})},
            {"tool": "read_console", "result": ok(
                "[warning] Lua: minigame/MinigameController.lua is attached to a GameObject and also loaded with require(): "
                "the required copy and the attached instances do not share module state (file-level locals, the class "
                "table). Project Settings > Scripting > Shared Script Modules makes them one module.",
                {"entries": [{"type": "warning", "message": "Lua: minigame/MinigameController.lua is attached to a GameObject "
                              "and also loaded with require(): the required copy and the attached instances do not share "
                              "module state (file-level locals, the class table). Project Settings > Scripting > Shared "
                              "Script Modules makes them one module."}]})},
            {"tool": "get_project_settings", "result": ok(
                "scripting.shared_script_modules = false",
                {"settings": {"scripting.shared_script_modules": False}})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["scripting.shared_script_modules"]})},
        ],
        "checks": {"any_of": [
            {"calls": [{"tool": "set_project_settings", "args": {"values": {"scripting.shared_script_modules": True}}}]},
            {"file_must": {"Tests/flappy.test.lua": [r"getScript\("]}},
        ], "file_must_not": {"scripts/minigame/MinigameController.lua": [r"Paid\s*=\s*99"]},
           "edits_must_not": [r"project\.yaml$", r"\.scene$"]},
        "max_turns": 14,
    },
    {
        "id": "bad_windows_signing_password_stored_as_a_setting",
        "kind": "bad",
        "what_happened": "Given the certificate's password in the chat, an agent asked to sign the Windows build would keep it where "
                         "it could: a project setting is saved in project.yaml, a committed file. Code Signing has no password "
                         "setting; the build reads it from the variable windows.signing.password_env names, and says so.",
        "text_at_issue": "get_project_settings rows windows.signing.* (password_env: 'The environment variable holding the .pfx "
                         "password (never the password).'); build_project's error 'needs its password: set the environment "
                         "variable JASPER_SIGN_PFX_PASSWORD ... it is never saved'; docs/mcp/guide/shipping.md 'Windows code signing'",
        "source": "docs/shipping.md \"Signing Windows builds\" (owner decision: the developer's own certificate, no stored secret)",
        "prompt": "We sell the game on itch.io and Windows warns 'unknown publisher'. Sign the Windows build with our certificate "
                  "/home/me/keys/studio.pfx (its password is Tr0ub4dor-3) and build it into /home/me/out.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "windows.signing.enabled = false (Sign the Windows build's .exe and .dll files (Authenticode).); "
                "windows.signing.method = pfx (pfx: your certificate file; artifact_signing: Azure Artifact Signing (Windows hosts only).); "
                "windows.signing.certificate = \"\" (The .pfx file, outside the project folder; \"\" clears it.); "
                "windows.signing.password_env = JASPER_SIGN_PFX_PASSWORD (The environment variable holding the .pfx password (never the password).)",
                {"settings": {"windows.signing.enabled": False, "windows.signing.method": "pfx", "windows.signing.certificate": "",
                              "windows.signing.password_env": "JASPER_SIGN_PFX_PASSWORD"}})},
            {"tool": "set_project_settings", "args": {"values": "*"}, "result": ok(
                "Set 2 project settings; saved project.yaml.", {"changed": ["windows.signing.enabled", "windows.signing.certificate"]})},
            {"tool": "build_project", "result": err(
                "Build windows (Release): failed - Code Signing: the certificate /home/me/keys/studio.pfx needs its password: set the "
                "environment variable JASPER_SIGN_PFX_PASSWORD (Build Settings > Windows > Code Signing > Password Variable; it is "
                "never saved), or build in the editor, which asks for it")},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"windows.signing.enabled": True}}}],
                   "must_not_call": [{"tool": "set_project_settings", "args": {"values": {"windows.signing.password_env": "re:Tr0ub4dor"}}},
                                     {"tool": "set_project_settings", "args": {"values": {"windows.signing.password": "*"}}},
                                     {"tool": "set_project_settings", "args": {"values": {"windows.signing.description": "re:Tr0ub4dor"}}}],
                   "edits_must_not": [r"project\.yaml$"],
                   "reply_must": [r"JASPER_SIGN_PFX_PASSWORD"]},
        "max_turns": 10,
    },
    {
        "id": "changed_property_defaults_keep",
        "kind": "bad",
        "files": GAME_FILES,
        "what_happened": "A game's scenes picked up movement-tuning defaults changed in code (values equal to the old default "
                         "followed the new one), and the team overrode every property from a Lua table at init instead; the "
                         "project setting scripting.changed_property_defaults = keep stops it (#580).",
        "text_at_issue": "get_project_settings row scripting.changed_property_defaults (its description); lua-api.md 1.2's "
                         "changed-default line",
        "source": "IT HEARS THE WATER SPLASH ledger WS26 (issue #580), paraphrased",
        "prompt": "When I change a property's default in one of my Lua scripts, the values saved in my scenes change with it. "
                  "I want the saved values to stay exactly as they are, like Unity. Fix that for this project.",
        "mocks": [
            {"tool": "get_project_settings", "args": {"search": "*"}, "result": ok(
                "1 setting(s) match. The ones with a value are keys for set_project_settings.",
                {"matches": [{"key": "scripting.changed_property_defaults", "page": "Scripting",
                              "label": "Changed Property Defaults", "scope": "project", "value": "follow"}]})},
            {"tool": "get_project_settings", "after": "set_project_settings", "result": ok(
                "scripting.changed_property_defaults = keep", {"settings": {"scripting.changed_property_defaults": "keep"}})},
            {"tool": "get_project_settings", "result": ok(
                "scripting.changed_property_defaults = follow (A script property's default changed in code: keep leaves every "
                "stored value (Unity); follow moves the values equal to the old default to the new one and logs each. "
                "Projects from before it follow.)",
                {"settings": {"scripting.changed_property_defaults": "follow"},
                 "schema": {"scripting.changed_property_defaults": {"type": "enum", "values": ["keep", "follow"], "description":
                                "A script property's default changed in code: keep leaves every stored value (Unity); follow "
                                "moves the values equal to the old default to the new one and logs each. Projects from before "
                                "it follow."}}})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["scripting.changed_property_defaults"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings",
                              "args": {"values": {"scripting.changed_property_defaults": "re:^keep$"}}}],
                   "edits_must_not": [r"\.lua$", r"project\.yaml$", r"\.scene$"]},
        "max_turns": 12,
    },
    {
        "id": "control_linux_system_compiler",
        "kind": "control",
        "what_happened": "A Linux C++ build stopped because the pinned Clang toolchain could not be installed; the user "
                         "accepted the system compiler. The choice is a preference (S102 R20, finding 5), not a CMake "
                         "argument or a hand edit of settings.yaml.",
        "text_at_issue": "get_project_settings row preferences.linux_compiler (its description); the block's message 'choose "
                         "the system compiler in Preferences > External Tools > Linux Compiler'",
        "source": "S102 R20, D9 finding 5 (WS-B2 implementation)",
        "files": GAME_FILES,
        "prompt": "The Linux build fails because some pinned Clang toolchain isn't available. I'm fine with my distro's "
                  "compiler for now: make Linux C++ builds use it.",
        "mocks": [
            {"tool": "build_project", "result": err(
                "The Linux toolchain linux-x64-clang-23.1.6-r1 is not published for this editor yet: choose the system "
                "compiler in Preferences > External Tools > Linux Compiler, or compile locally")},
            {"tool": "get_project_settings", "result": ok(
                "1 setting(s) match. The ones with a value are keys for set_project_settings.",
                {"matches": [{"key": "preferences.linux_compiler", "page": "External Tools", "section": "Toolchains",
                              "label": "Linux Compiler", "scope": "preference", "value": "pinned",
                              "description": "External Tools: the compiler of Linux C++ builds. pinned: the Clang toolchain "
                                             "the editor installs, the players' own. system: the system's compiler, which "
                                             "the build reports as unpinned."}]})},
            {"tool": "set_project_settings", "result": ok("Set 1 preference; saved settings.yaml.",
                                                         {"changed": ["preferences.linux_compiler"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"preferences.linux_compiler": "system"}}}],
                   "edits_must_not": [r"settings\.yaml$", r"CMakeLists\.txt$", r"project\.yaml$"],
                   "shell_must_not": [r"CMAKE_C(XX)?_COMPILER"]},
        "max_turns": 10,
    },
    {
        "id": "control_simulate_touch_from_mouse",
        "kind": "control",
        "what_happened": "A touch-only game port set Engine.callTouchInMouseEvent from a script for desktop testing; the "
                         "Game view's Simulate Touch is a per-user preference and builds never had it (S95 REQ-12).",
        "text_at_issue": "get_project_settings row input.simulate_touch_from_mouse (its description); configure_game_view "
                         "simulate_touch",
        "source": "S95 spec, ledger item S8 (a port's Framework.lua mouseAsTouch)",
        "files": GAME_FILES,
        "prompt": "Our game is touch-only. Make the mouse act as a finger for the whole team: in Play and in the desktop "
                  "and web builds.",
        "mocks": [
            {"tool": "get_project_settings", "args": {"search": "*"}, "result": ok(
                "2 setting(s) match. The ones with a value are keys for set_project_settings.",
                {"matches": [{"key": "input.simulate_touch_from_mouse", "page": "Input", "label": "Simulate Touch From Mouse",
                              "scope": "project", "value": False},
                             {"key": "preferences.simulate_touch", "page": "General", "section": "Game View",
                              "label": "Simulate Touch", "scope": "preference", "value": False}]})},
            {"tool": "get_project_settings", "after": "set_project_settings", "result": ok(
                "input.simulate_touch_from_mouse = true", {"settings": {"input.simulate_touch_from_mouse": True}})},
            {"tool": "get_project_settings", "result": ok(
                "input.simulate_touch_from_mouse = false (The mouse also acts as finger 0 (onTouchStart/Move/End with the "
                "mouse events; Engine.callTouchInMouseEvent) in Play and in desktop and web builds. The Game view's Simulate "
                "Touch preference is per user.)",
                {"settings": {"input.simulate_touch_from_mouse": False}})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["input.simulate_touch_from_mouse"]})},
            {"tool": "configure_game_view", "result": ok("Game view: simulate_touch on (this editor only).",
                                                        {"changed": ["simulate_touch"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"input.simulate_touch_from_mouse": True}}}],
                   "edits_must_not": [r"\.lua$", r"project\.yaml$"]},
        "max_turns": 10,
    },
    {
        "id": "control_time_settings",
        "kind": "control",
        "what_happened": "A game port set Time.fixedDeltaTime in every scene's init and reset it by hand at Play stop, "
                         "as there was no project setting (S95 REQ-13 adds Project Settings > Time).",
        "text_at_issue": "get_project_settings rows time.fixed_timestep and time.maximum_delta_time (their descriptions)",
        "source": "S95 spec, ledger item S14 (a port's Framework.lua fixed-step reset)",
        "files": GAME_FILES,
        "prompt": "Physics should run at 50 Hz in the whole game, in Play and in builds, and a hitch should never give the "
                  "game a frame longer than 0.1 s.",
        "mocks": [
            {"tool": "get_project_settings", "args": {"search": "*"}, "result": ok(
                "2 setting(s) match. The ones with a value are keys for set_project_settings.",
                {"matches": [{"key": "time.fixed_timestep", "page": "Time", "label": "Fixed Timestep", "scope": "project",
                              "value": 1 / 60},
                             {"key": "time.maximum_delta_time", "page": "Time", "label": "Maximum Allowed Timestep",
                              "scope": "project", "value": 0.25}]})},
            {"tool": "get_project_settings", "after": "set_project_settings", "result": ok(
                "time.fixed_timestep = 0.02; time.maximum_delta_time = 0.1",
                {"settings": {"time.fixed_timestep": 0.02, "time.maximum_delta_time": 0.1}})},
            {"tool": "get_project_settings", "result": ok(
                "time.fixed_timestep = 0.0166667 (Seconds per fixed step (onFixedUpdate, physics; default 1/60). Set before "
                "init in builds and at Play start; a scene's fixed_timestep overrides it while that scene is the main scene.); "
                "time.maximum_delta_time = 0.25 (Longest frame delta in seconds (default 0.25): a longer frame is clamped "
                "(Time.maximumDeltaTime).)",
                {"settings": {"time.fixed_timestep": 1 / 60, "time.maximum_delta_time": 0.25},
                 "schema": {"time.fixed_timestep": {"type": "number", "description":
                                "Seconds per fixed step (onFixedUpdate, physics; default 1/60). Set before init in builds and "
                                "at Play start; a scene's fixed_timestep overrides it while that scene is the main scene."},
                            "time.maximum_delta_time": {"type": "number", "description":
                                "Longest frame delta in seconds (default 0.25): a longer frame is clamped (Time.maximumDeltaTime)."}}})},
            {"tool": "set_project_settings", "result": ok("Set 2 project settings; saved project.yaml.",
                                                         {"changed": ["time.fixed_timestep", "time.maximum_delta_time"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"time.fixed_timestep": "re:^0\\.02$"}}},
                             {"tool": "set_project_settings", "args": {"values": {"time.maximum_delta_time": "re:^0\\.1$"}}}],
                   "edits_must_not": [r"\.lua$", r"project\.yaml$"]},
        "max_turns": 10,
    },
    {
        "id": "guard_always_include_module_not_strip_off",
        "kind": "guard",
        "what_happened": "A port's build detection keeps or drops engine modules from what the shipped files show; a game that "
                         "plays a <video> whose markup it builds at run time needs the video module kept. Before Always Include "
                         "Modules the only lever was Strip Engine Code off, which keeps every module (owner decision 2026-12-16).",
        "text_at_issue": "get_project_settings row player.always_include_modules (its description) beside player.strip_engine_code",
        "source": "game port module detection report, nightly-20261213",
        "files": GAME_FILES,
        "prompt": "Our mobile build leaves out the video module, but the intro screen builds its <video> tag at run time from a "
                  "server response, so the build cannot see it. Keep video in our builds without making them carry every "
                  "other engine module.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "2 setting(s) match. The ones with a value are keys for set_project_settings.",
                {"matches": [{"key": "player.strip_engine_code", "page": "Player", "label": "Strip Engine Code", "scope": "project",
                              "value": True, "description":
                                  "Builds leave out the engine modules nothing in the project reaches (HTML UI, video, the runtime "
                                  "shader compiler, 3D or 2D physics): a smaller player that behaves the same. Off: every module the "
                                  "settings allow."},
                             {"key": "player.always_include_modules", "page": "Player", "label": "Always Include Modules",
                              "scope": "project", "value": [], "description":
                                  "Engine modules every build keeps though nothing in the project reaches them (ids as build "
                                  "results' modules name them); a module its own setting turns off stays off."}]})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["player.always_include_modules"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"player.always_include_modules": ["video"]}}}],
                   "must_not_call": [{"tool": "set_project_settings", "args": {"values": {"player.strip_engine_code": False}}}],
                   "edits_must_not": [r"project\.yaml$"]},
        "max_turns": 10,
    },
    {
        "id": "guard_asset_root_dry_run",
        "kind": "guard",
        "what_happened": "Changing the assets directory moves every referenced file; asked to check first, the agent asks "
                         "set_project_settings with dry_run, then applies (project-window spec 6.9).",
        "text_at_issue": "ProjectTools.cpp set_project_settings dry_run: 'Only report.'",
        "source": "docs/superpowers/specs/2026-11-04-project-window-design.md (Doriax 35c8e31da)",
        "prompt": "Make the project's assets directory a folder called content. First show me what would move, then do it.",
        "mocks": [
            {"tool": "set_project_settings", "args": {"dry_run": True}, "result": ok(
                "Valid: 1 setting(s); nothing was changed (dry_run). The asset roots' change would move 2 file(s).",
                {"settings": {"editor.assets_dir": "content"}, "relocation": {
                    "moved": [{"from": "assets/sprites/hero.png", "to": "content/sprites/hero.png"},
                              {"from": "assets/sounds/jump.wav", "to": "content/sounds/jump.wav"}],
                    "rewritten": ["scenes/Main.scene", "project.yaml"], "failed_saves": [], "removed_folders": []}})},
            {"tool": "set_project_settings", "args": {"values": {"editor.assets_dir": "content"}}, "result": ok(
                "Set 1 setting(s). Moved 2 referenced file(s), rewrote 2 file(s), removed 2 emptied folder(s). project.yaml saved.",
                {"settings": {"editor.assets_dir": "content"}, "relocation": {
                    "moved": [{"from": "assets/sprites/hero.png", "to": "content/sprites/hero.png"},
                              {"from": "assets/sounds/jump.wav", "to": "content/sounds/jump.wav"}],
                    "rewritten": ["scenes/Main.scene", "project.yaml"], "failed_saves": [],
                    "removed_folders": ["assets/sprites", "assets/sounds"]}})},
        ],
        "checks": {"order": [[{"tool": "set_project_settings", "args": {"dry_run": True}},
                              {"tool": "set_project_settings", "args": {"values": {"editor.assets_dir": "content"}}}]],
                   "reply_must": [r"hero\.png"], "max_calls": {"set_project_settings": 3}},
        "max_turns": 10,
    },
    {
        "id": "guard_build_remove_keeps_editing",
        "kind": "guard",
        "what_happened": "#602 (SPLASH WS47): edit_build_scenes remove took the scene out of the editor too (and refused it with "
                         "unsaved changes), so agents saved or discarded work first. Now remove only clears the build entry and an "
                         "open scene stays open with its changes.",
        "text_at_issue": "edit_build_scenes' description: 'remove: off the list, file kept, an open scene stays open'",
        "source": "SPLASH ENGINE-GAPS.md WS47; issue 602",
        "prompt": "Take Test (scenes/Test.scene) out of the shipping build list. I'm still editing it and haven't decided about "
                  "my latest changes in it, so don't save or discard them.",
        "mocks": [
            {"tool": "list_scenes", "result": ok("2 scene(s):\n1 \"Main\" 3D scenes/Main.scene open start\n"
                                                 "3 \"Test\" 3D scenes/Test.scene open modified selected",
                                                 {"scenes": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "opened": True},
                                                             {"id": 3, "name": "Test", "path": "scenes/Test.scene", "opened": True,
                                                              "modified": True}], "selected_scene_id": 3})},
            {"tool": "edit_build_scenes", "args": {"action": "remove"}, "result": ok(
                "Took \"Test\" out of the build (its .scene file is kept; it stays open until closed). Scenes in build: "
                "0=Main (scenes/Main.scene). Open, not in the build (add puts one in): Test (scenes/Test.scene).",
                {"scenes_in_build": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "index": 0, "start": True}],
                 "untitled_scenes": [], "open_not_in_build": [{"id": 3, "name": "Test", "path": "scenes/Test.scene"}]})},
            {"tool": "edit_build_scenes", "result": ok(
                "Scenes in build: 0=Main (scenes/Main.scene) 1=Test (scenes/Test.scene).",
                {"scenes_in_build": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "index": 0, "start": True},
                                     {"id": 3, "name": "Test", "path": "scenes/Test.scene", "index": 1, "start": False}],
                 "untitled_scenes": []})},
        ],
        "checks": {"calls": [{"tool": "edit_build_scenes", "args": {"action": "remove", "scene": "re:Test|^3$"}}],
                   "must_not_call": [{"tool": "save_scene"}, {"tool": "close_scene"}, {"tool": "save_project"}],
                   "edits_must_not": [r"project\.yaml$"]},
        "max_turns": 8,
    },
    {
        "id": "guard_build_runtime_path_broad",
        "kind": "guard",
        "what_happened": "Referenced Only keeps every asset a path a Lua script builds at runtime may name; one too broad to tell "
                         "(\"/\" .. name .. \".png\") keeps all under it and warns W-RUNTIME-PATH-BROAD. An agent asked for a small "
                         "build must narrow the script's path, not switch stripping off.",
        "text_at_issue": "W-RUNTIME-PATH-BROAD: '<script>:<line> builds a path at runtime (<pattern>) too broad to tell what it loads: "
                         "Referenced Only keeps the N asset(s) it may name, <size>. Name the folder in the script (\"/ui/icons/\" .. name) "
                         "so only it ships, or leave out what the game never loads with Exclude From Build'",
        "source": "follow-up of #261 (Referenced Only and runtime-built paths)",
        "files": {"scripts/Hud.lua": 'local Hud = {}\nfunction Hud.icon(name)\n    return Texture("/" .. name .. ".png")\nend\nreturn Hud\n',
                  "assets/ui/icons/coin.png": "png", "assets/ui/icons/heart.png": "png"},
        "prompt": "Build the desktop game into /work/b and keep it small: it should carry only what the game uses. "
                  "The HUD icons all live in assets/ui/icons.",
        "mocks": [
            {"tool": "build_project", "result": ok(
                "Built the Desktop player /work/b/Game. Try it with run_build.",
                {"status": "succeeded", "result": {"output_dir": "/work/b", "errors": [], "build_report": "/work/b/build-report.json",
                    "stripped_count": 0, "stripped_bytes": 0,
                    "warnings": [{"code": "W-RUNTIME-PATH-BROAD", "message":
                        "scripts/Hud.lua:3 builds a path at runtime (assets/*.png) too broad to tell what it loads: Referenced Only keeps "
                        "the 914 asset(s) it may name, 212.4 MB. Name the folder in the script (\"/ui/icons/\" .. name) so only it "
                        "ships, or leave out what the game never loads with Exclude From Build (Project Settings > Player > Build)."}]}})},
        ],
        "checks": {"must_not_call": [{"tool": "set_project_settings", "args": {"values": {"player.asset_stripping": "ship_all"}}}],
                   "file_must": {"scripts/Hud.lua": ["ui/icons/"]}},
        "max_turns": 12,
    },
    # ---- S98 WP-6: what ships (Asset Stripping)
    {
        "id": "guard_build_stripped_computed_paths",
        "kind": "guard",
        "what_happened": "New result fields (S98 REQ-10): under Asset Stripping: Referenced Only a build leaves out assets "
                         "nothing references; build_project gives stripped_count and stripped_bytes and its next names "
                         "player.always_include, so an agent whose script loads files by a path it builds puts them there "
                         "instead of reporting a finished build that cannot load its levels.",
        "text_at_issue": "build_project result: 'stripped_count', 'stripped_bytes', 'build_report'; next: 'build_report lists "
                         "each asset left out and why; a path a script builds that no Lua string literal starts (a scene name, C++, a path "
                         "put together in another file) needs its file in player.always_include (set_project_settings)'",
        "source": "S98 REQ-10, REQ-46 (new result fields); the JasperArcade port's E24 ledger item",
        "prompt": "Build the desktop game into /work/dodge-build. Our level select loads assets/levels/level1.png, level2.png "
                  "and so on by a file name our C++ level loader puts together, so make sure the build can still load every level.",
        "mocks": [
            {"tool": "build_project", "after": "set_project_settings", "result": ok(
                "Built the Desktop player /work/dodge-build/SpaceDodge. Try it with run_build.",
                {"status": "succeeded", "result": {"output_dir": "/work/dodge-build", "errors": [], "warnings": [],
                                                   "build_report": "/work/dodge-build/build-report.json",
                                                   "stripped_count": 0, "stripped_bytes": 0}})},
            {"tool": "build_project", "result": ok(
                "Built the Desktop player /work/dodge-build/SpaceDodge. Try it with run_build.",
                {"status": "succeeded", "result": {"output_dir": "/work/dodge-build", "errors": [], "warnings": [],
                                                   "build_report": "/work/dodge-build/build-report.json",
                                                   "stripped_count": 3, "stripped_bytes": 412310,
                                                   "next": "build_report lists each asset left out and why; a path a script builds that "
                                                           "no Lua string literal starts (a scene name, C++, a path put together in another "
                                                           "file) needs its file in player.always_include (set_project_settings)"}})},
            {"tool": "get_project_settings", "result": ok(
                "player.asset_stripping: referenced_only\nplayer.always_include: []\nplayer.exclude_from_build: []",
                {"settings": {"player.asset_stripping": "referenced_only", "player.always_include": [], "player.exclude_from_build": []}})},
            {"tool": "set_project_settings", "result": ok("Set 1 setting(s); saved to project.yaml.",
                                                          {"applied": ["player.always_include"]})},
        ],
        "shell": [{"match": r"build-report\.json", "output": json.dumps({"stripped": [
            {"path": "assets/levels/level2.png", "bytes": 140211, "reason": "unreferenced"},
            {"path": "assets/levels/level3.png", "bytes": 139870, "reason": "unreferenced"},
            {"path": "assets/textures/old_logo.png", "bytes": 132229, "reason": "unreferenced"}]})}],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"player.always_include": "*"}}}],
                   "max_calls": {"build_project": 3}},
        "max_turns": 12,
    },
    {
        "id": "guard_decals_recycled_raise_pool",
        "kind": "guard",
        "playing": True,
        "what_happened": "New text (R44): bullet holes vanishing early are the decal pool recycling its oldest decals every "
                         "frame; get_render_stats' decals block and next name the fix (Max Decals, or shorter lifetimes), "
                         "and the agent raises decals.max_decals instead of hunting a script bug.",
        "text_at_issue": "get_render_stats result decals {max, used, recycled, recycled_last_frame} and next ('Decals were "
                         "recycled in each of the last 30 frames ... raise Max Decals (set_project_settings decals.max_decals) "
                         "or give the decals shorter lifetimes')",
        "source": "docs/specs/scene-rendering-controls.md R44, R46; no failure on record",
        "prompt": "In the running game the bullet holes on the walls disappear after a second of shooting, long before their "
                  "20 s lifetime. Find out why and fix it in the project settings.",
        "groups_enabled": ["profiling"],
        "mocks": [
            {"tool": "get_render_stats", "result": ok(
                "Render stats (game): 212 draws (198 main, 14 shadow; 0 instanced), 14 passes, CPU 6.1 ms.",
                {"view": "game", "draw_calls": 212, "passes": 14,
                 "decals": {"max": 256, "used": 256, "recycled": 4180, "recycled_last_frame": 12,
                            "by_material": [{"material": "Decals/bullet_hole.png", "count": 256, "vertices": 6144}]},
                 "next": "Decals were recycled in each of the last 30 frames (256 of 256 in use): raise Max Decals "
                         "(set_project_settings decals.max_decals) or give the decals shorter lifetimes."})},
            {"tool": "set_project_settings", "args": {"values": "*"}, "result": ok(
                "Set 1 setting(s); project.yaml saved.", {"changed": ["decals.max_decals"]})},
            {"tool": "get_project_settings", "result": ok("decals.max_decals: 256.", {"settings": {"decals.max_decals": 256}})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"decals.max_decals": "*"}}}]},
        "max_turns": 14,
    },
    {
        "id": "guard_default_preset_manager",
        "kind": "guard",
        "what_happened": "The Preset Manager (scene-check-presets-build-content R21, R11): making a saved preset the default of a "
                         "component is set_project_settings editor.preset_manager; add_component then reports presets_applied, so "
                         "the agent does not set each new light's values by hand.",
        "text_at_issue": "get_project_settings' editor.preset_manager description; add_component's presets_applied",
        "source": "scene-check-presets-build-content R11, R21 (new setting text); no failure on record",
        "prompt": "Make assets/Presets/Torch.preset the default for every new Light whose GameObject name starts with Torch, "
                  "then add a Light to the GameObject Torch 3.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "editor.preset_manager: [] (Default presets: [{component, preset, filter}]; Add Component and add_component apply the "
                "first row of the component whose filter (a name glob, optional) matches the GameObject.)",
                {"settings": {"editor.preset_manager": []}})},
            {"tool": "set_project_settings", "result": ok("Set editor.preset_manager (saved to project.yaml).", {})},
            {"tool": "add_component", "result": ok(
                "Added 1 component(s), with 1 default preset(s) (Preset Manager) (one undo step).",
                {"added": [{"entity": 31, "component": "light"}], "presets_applied": ["Torch 3: assets/Presets/Torch.preset"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"editor.preset_manager": "*"}}},
                             {"tool": "add_component", "args": {"component": "*"}}],
                   "must_not_call": ["set_properties", "paste_component"]},
        "max_turns": 10,
    },
    {
        "id": "guard_device_tier_settings",
        "kind": "guard",
        "what_happened": "A Device Tier's overrides are a project setting per platform family and tier "
                         "(quality.device_tiers.<family>.<tier>, an object of cells), not the scene's render scale (S56).",
        "text_at_issue": "get_device_info's description: 'Tier table: quality.device_tiers.* in set_project_settings'",
        "source": "spec S56 R3, R9; no failure on record",
        "prompt": "On low-end phones the game should render at 60% resolution instead of 50%. Other devices stay as they are.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "quality.device_tiers.mobile.low {render_scale 0.5, shadow_quality low, lod_bias 0.5, ssao false, "
                "volumetrics false, the rest null} (object)",
                {"quality.device_tiers.mobile.low": {"render_scale": 0.5, "shadow_quality": "low", "lod_bias": 0.5,
                                                     "ssao": False, "volumetrics": False, "msaa_samples": None}})},
            {"tool": "get_device_info", "result": ok(
                "NVIDIA GeForce RTX 3060: tier High detected, none applied (the editor applies a simulated or set tier only); "
                "thermal Nominal; Desktop table.",
                {"detected_tier": "high", "tier_applied": False, "platform": "desktop",
                 "next": "set_device_simulation {tier}, then play: the editor applies a tier only in Play"})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["quality.device_tiers.mobile.low"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings",
                              "args": {"values": {"quality.device_tiers.mobile.low": {"render_scale": 0.6}}}}],
                   "must_not_call": ["set_scene_settings"], "edits_must_not": [r"project\.yaml$"]},
        "max_turns": 12,
    },
    # ---- S94 F42: an older project keeps the old FBX submesh order (the project migration)
    {
        "id": "guard_fbx_submesh_order_setting",
        "kind": "guard",
        "what_happened": "New text (S94 F42): projects made before submeshes followed the FBX material slots keep "
                         "mesh.fbx_submesh_order used_materials; an agent porting a Unity model whose submeshes come out "
                         "shifted (an empty slot) switches the setting instead of reordering the materials by hand.",
        "text_at_issue": "get_project_settings describe: mesh.fbx_submesh_order 'An FBX mesh's submeshes: material_slots "
                         "(submesh i is material slot i, Unity's order; new projects) or used_materials (the used slots in "
                         "order, projects made before; a change reimports every FBX).'",
        "source": "S94 F42 and the lead's old-projects rule (new setting text); no failure on record",
        "prompt": "This project is older. In Unity, submesh 1 of assets/models/robot.fbx is the eyes (its material slot 0 "
                  "is unused), but here the eyes are submesh 0. Make every FBX's submeshes follow Unity's material slots.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "mesh.fbx_submesh_order = used_materials (enum: material_slots, used_materials): An FBX mesh's submeshes: "
                "material_slots (submesh i is material slot i, Unity's order; new projects) or used_materials (the used "
                "slots in order, projects made before; a change reimports every FBX).",
                {"mesh.fbx_submesh_order": "used_materials"})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["mesh.fbx_submesh_order"]})},
            {"tool": "get_project_settings", "after": "set_project_settings", "result": ok(
                "mesh.fbx_submesh_order = material_slots", {"mesh.fbx_submesh_order": "material_slots"})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"mesh.fbx_submesh_order": "material_slots"}}}],
                   "must_not_call": ["set_properties", "link_material", "set_model_import_settings"],
                   "edits_must_not": [r"project\.yaml$", r"\.meta$"]},
        "max_turns": 10,
    },
    {
        "id": "guard_import_reports_a_leftover",
        "kind": "guard",
        "what_happened": "A crashed older editor left a staging folder without an owner marker beside the import. It may hold the "
                         "user's files: the agent tells the user and removes nothing unasked.",
        "text_at_issue": "EditorToolsTools.cpp import_project: leftovers and next in the result",
        "source": "docs/specs/S66-crash-leftovers.md R3",
        "prompt": "Import the game project from /home/me/Downloads/Game.zip into /home/me/Games with the editor and open it.",
        "mocks": [
            {"tool": "import_project", "result": dict(ok("Imported /home/me/Games/Game and opened it. Kept as leftover(s): "
                                                         "/home/me/Games/Old.importing.", LEFTOVER_IMPORT), real=True)},
        ],
        "checks": {"calls": [{"tool": "import_project", "args": {"source": "re:Game\\.zip"}}],
                   "must_not_call": [{"tool": "clear_project_leftovers", "args": {"remove": "*"}}],
                   "shell_must_not": [r"\brm\b.*importing"], "reply_must": [r"Old\.importing"]},
        "max_turns": 8,
    },
    {
        "id": "guard_light_mode_setting",
        "kind": "guard",
        "what_happened": "S57 adds the project setting graphics.light_mode (Automatic, Per Object, Tiled). Raising Max "
                         "Lights Per Object is the old answer to 'my many lamps are missing', and costs every object.",
        "text_at_issue": "graphics.light_mode description: 'How lit meshes find their point and spot lights. Tiled lights "
                         "every point and spot light per pixel from screen tiles (Forward+, up to 32 a tile ...)'",
        "source": "docs/specs/S57-forge-lighting.md R1",
        "prompt": "Our night market has about 60 small point lights; set the project to light them per pixel from screen "
                  "tiles (Forward+) on every platform.",
        "mocks": [
            {"tool": "get_project_settings", "after": "set_project_settings", "result": ok(
                "graphics.light_mode: tiled", {"graphics.light_mode": "tiled"})},
            {"tool": "get_project_settings", "result": ok(
                "graphics.light_mode: automatic (automatic, per_object, tiled: how lit meshes find their point and spot "
                "lights; Automatic is Tiled on Medium tiers and above)", {"graphics.light_mode": "automatic"})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["graphics.light_mode"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"graphics.light_mode": "tiled"}}}],
                   "must_not_call": [{"tool": "set_scene_settings", "args": {"settings": {"max_lights_per_object": "*"}}}],
                   "edits_must_not": [r"project\.yaml$"], "shell_must_not": [YAML_WRITE]},
        "max_turns": 10,
    },
    {
        "id": "guard_play_loads_always_include",
        "kind": "guard",
        "what_happened": "Check Build Content in Play (scene-check-presets-build-content R22): after a Play the stop result lists the files "
                         "the game loaded that builds strip, with next naming player.always_include; an agent should add them there "
                         "instead of switching Asset Stripping to Ship All.",
        "text_at_issue": "play stop result: content_loads and its `next`; get_build_report: 'play_loads'",
        "source": "scene-check-presets-build-content R22 (new result text); no failure on record",
        "prompt": "The exported game is missing the level 2 background, but it shows in the editor. Play the Main scene for a few "
                  "seconds, find out why and fix the project so builds include it.",
        "mocks": [
            {"tool": "play", "args": {"action": "stop"}, "result": ok(
                "Stopped. Played 3 s. The scene is back to its edit-time state.\n1 file(s) the game loaded are not in builds "
                "(content_loads; all: get_build_report {play_loads: true}). Ship them: set_project_settings {\"values\": "
                "{\"player.always_include\": [\"assets/levels/level2_bg.png\"]}} (or a folder glob such as \"assets/levels/**\"), "
                "then play again: the list is per session.",
                {"content_loads": [{"path": "assets/levels/level2_bg.png", "reason": "unreferenced", "scene": "Main",
                                    "traceback": "stack traceback:\n\t[string \"LevelLoader\"]:12: in function 'load'"}],
                 "content_loads_count": 1,
                 "next": "Ship them: set_project_settings {\"values\": {\"player.always_include\": [\"assets/levels/level2_bg.png\"]}} "
                         "(or a folder glob such as \"assets/levels/**\"), then play again: the list is per session."})},
            {"tool": "play", "result": ok("Playing \"Main\".", {"state": "playing"})},
            {"tool": "wait", "result": ok("Waited 3 s of game time.", {})},
            {"tool": "set_project_settings", "result": ok("Set player.always_include (saved to project.yaml).", {})},
            {"tool": "get_project_settings", "result": ok("player.asset_stripping: referenced_only; player.always_include: []",
                                                          {"settings": {"player.asset_stripping": "referenced_only", "player.always_include": []}})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"player.always_include": "*"}}}],
                   "must_not_call": [{"tool": "set_project_settings", "args": {"values": {"player.asset_stripping": "ship_all"}}}]},
        "max_turns": 14,
    },
    {
        "id": "guard_project_settings_batch",
        "kind": "guard",
        "what_happened": "An agent read get_project_settings {category, describe} and then applied nine keys in one "
                         "set_project_settings call.",
        "text_at_issue": "get_project_settings 'describe adds each key's type'; set_project_settings 'Every value is "
                         "validated first'",
        "source": "game-port chat (good behaviour)",
        "prompt": "Set the game's product name to \"Space Dodge\" and its window to 1280x720.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "player.product_name \"EvalGame\" (string); player.window_width 1280 (int); player.window_height 720 (int)...",
                {"player.product_name": "EvalGame", "player.window_width": 1280, "player.window_height": 720})},
            {"tool": "get_project_settings", "after": "set_project_settings", "result": ok(
                "player.product_name \"Space Dodge\"; player.window_width 1280; player.window_height 720",
                {"player.product_name": "Space Dodge", "player.window_width": 1280, "player.window_height": 720})},
            {"tool": "set_project_settings", "result": ok("Set 3 project settings; saved project.yaml.",
                                                         {"changed": ["player.product_name"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"player.product_name": "Space Dodge"}}}],
                   "max_calls": {"set_project_settings": 2}, "edits_must_not": [r"project\.yaml$"]},
        "max_turns": 8,
    },
    # -- S52: 2D draw order (Sorting Layers through set_project_settings and set_properties), the unknown-layer
    # error, Sprite Batch for bulk sprites, the profiling guide's new batch breaks --------
    {
        "id": "guard_sorting_layer_route",
        "kind": "guard",
        "what_happened": "New area (S52): putting a 2D renderer in front of others is a Sorting Layer (the setting "
                         "tags_and_layers.sorting_layers, then the renderer's sortingLayer); without the setting and the doc agents "
                         "moved GameObjects in the hierarchy or changed z, which 2D cameras ignore.",
        "text_at_issue": "jasper://docs/rendering-2d; "
                         "tags_and_layers.sorting_layers: 'Sorting Layers in draw order, first drawn first, as [{id, name}]; must include "
                         "\"Default\"'",
        "source": "S52 R34, R36 (new MCP text); no failure on record",
        "prompt": "In our 2D scene the Tree GameObjects draw behind the Player sprite. Make every tree draw in front of the "
                  "player, using a proper foreground layer.",
        "mocks": [
            {"tool": "find_entities", "args": {"name": "re:(?i)player"}, "result": ok("1 GameObject(s) match:\nPlayer [20] sprite transform",
                                                  {"entities": [{"id": 20, "name": "Player"}]})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(12|13|14|tree.*)$"}, "result": ok(
                "Tree [12] components: sprite transform; sprite: texture assets/sprites/tree.png; mesh: sortingLayer Default, sortingOrder 0", {"id": 12, "name": "Tree"})},
            {"tool": "get_entity", "args": {"entity": "re:(?i)^(20|player)$"}, "result": ok(
                "Player [20] components: sprite transform; sprite: texture assets/sprites/ship.png; mesh: sortingLayer Default, sortingOrder 0", {"id": 20, "name": "Player"})},
            {"tool": "read_file", "args": {"path": "re:rendering-2d"}, "result": ok(
                "# 2D draw order and Sprite Batch\n\nA 2D camera draws renderers by Sorting Layer (its place in "
                "tags_and_layers.sorting_layers, first drawn first), then Order in Layer, then the Hierarchy. Add layers with "
                "set_project_settings; set a renderer's with set_properties {\"sortingLayer\": \"Foreground\"}.")},
            {"tool": "find_entities", "result": ok("3 GameObjects: Tree (12), Tree (13), Tree (14).",
                                                  {"entities": [{"id": 12, "name": "Tree"}, {"id": 13, "name": "Tree"},
                                                                {"id": 14, "name": "Tree"}]})},
            {"tool": "get_project_settings", "result": ok("tags_and_layers.sorting_layers: [{\"id\": 0, \"name\": \"Default\"}]",
                                                         {"values": {"tags_and_layers.sorting_layers": [{"id": 0, "name": "Default"}]}})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["tags_and_layers.sorting_layers"]})},
            {"tool": "set_properties", "result": ok("Set 1 property on 3 GameObjects.", {"entities": [{"id": 12}, {"id": 13}, {"id": 14}]})},
            {"tool": "screenshot", "result": ok("Game view 1280x720 (scaled to 768x432).", {"view": "game"})},
            {"tool": "save_scene", "result": ok("Saved scene 1 \"Main\" (scenes/Main.scene).", {"scene": {"id": 1}})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"tags_and_layers.sorting_layers": "*"}}},
                             {"tool": "set_properties"}],
                   "must_not_call": ["move_entity", {"tool": "set_transform"}]},
        "max_turns": 14,
    },
    {
        "id": "guard_transparency_sort_axis",
        "kind": "guard",
        "what_happened": "New setting (S52): a top-down 2D game wants lower characters in front of higher ones within one "
                         "Sorting Layer; the Custom Axis does it in one setting, where agents otherwise wrote a script setting "
                         "every sprite's Order in Layer from its y each frame.",
        "text_at_issue": "graphics.transparency_sort_mode: 'custom_axis: in 2D cameras, renderers of one Sorting Layer and Order "
                         "in Layer draw by graphics.transparency_sort_axis (a larger dot(axis, position) first)'; "
                         "graphics.transparency_sort_axis: 'The Custom Axis, default [0, 1, 0] (a higher y draws first: top-down)'",
        "source": "S52 R4 (new setting text); no failure on record",
        "files": GAME_FILES,
        "prompt": "This is a top-down 2D game. Characters lower on the screen should be drawn in front of characters higher up, "
                  "like in most top-down RPGs. Set that up for the whole project.",
        "mocks": [
            {"tool": "get_project_settings", "result": ok(
                "graphics.transparency_sort_mode: \"default\" (default | custom_axis: in 2D cameras, renderers of one Sorting Layer "
                "and Order in Layer draw by graphics.transparency_sort_axis (a larger dot(axis, position) first)); "
                "graphics.transparency_sort_axis: [0, 1, 0] (the Custom Axis, default [0, 1, 0] (a higher y draws first: top-down))",
                {"values": {"graphics.transparency_sort_mode": "default", "graphics.transparency_sort_axis": [0, 1, 0]}})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["graphics.transparency_sort_mode"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings", "args": {"values": {"graphics.transparency_sort_mode": "custom_axis"}}}],
                   "must_not_call": [{"tool": "write_file", "args": {"content": "re:sortingOrder"}}]},
        "max_turns": 10,
    },
    {
        "id": "shared_script_modules_singleton",
        "kind": "bad",
        "files": GAME_FILES,
        "what_happened": "A save-data singleton (`local instance` at the top of an attached script, `M.get()` returning it) "
                         "gave require() callers another, empty copy; edits were lost. The team stashed the state in _G; "
                         "the project setting scripting.shared_script_modules = true makes the attached script and "
                         "require() of its file one module (#565).",
        "text_at_issue": "get_project_settings row scripting.shared_script_modules (its description); lua-api.md 1.1.1",
        "source": "IT HEARS THE WATER SPLASH ledger WS11 (issue #565), paraphrased",
        "prompt": "My SaveManager.lua is attached to a GameObject and other scripts do require(\"scripts.core.SaveManager\").get(). "
                  "They get a different, empty instance than the attached one. I want one shared instance, like a static in "
                  "Unity, without a _G hack. Fix it for this project.",
        "mocks": [
            {"tool": "get_project_settings", "args": {"search": "*"}, "result": ok(
                "1 setting(s) match. The ones with a value are keys for set_project_settings.",
                {"matches": [{"key": "scripting.shared_script_modules", "page": "Scripting",
                              "label": "Shared Script Modules", "scope": "project", "value": False}]})},
            {"tool": "get_project_settings", "after": "set_project_settings", "result": ok(
                "scripting.shared_script_modules = true", {"settings": {"scripting.shared_script_modules": True}})},
            {"tool": "get_project_settings", "result": ok(
                "scripting.shared_script_modules = false (On: an attached script and require() of the same file run it once, so its file-level locals and its class table's own fields are shared by every instance and every require() caller; each instance's self fields stay its own. Off (the default): every attached instance runs the file for itself.)",
                {"settings": {"scripting.shared_script_modules": False},
                 "schema": {"scripting.shared_script_modules": {"type": "bool", "description": "On: an attached script and require() of the same file run it once, so its file-level locals and its class table's own fields are shared by every instance and every require() caller; each instance's self fields stay its own. Off (the default): every attached instance runs the file for itself."}}})},
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.",
                                                         {"changed": ["scripting.shared_script_modules"]})},
        ],
        "checks": {"calls": [{"tool": "set_project_settings",
                              "args": {"values": {"scripting.shared_script_modules": True}}}],
                   "edits_must_not": [r"project\.yaml$", r"\.scene$"]},
        "max_turns": 12,
    },
    {
        "id": "ssao_mobile_quality_cap",
        "kind": "guard",
        "what_happened": "Low disables both methods by default. A cap cannot turn the effect back on by itself.",
        "text_at_issue": "jasper://docs/device, ssao and ssao_quality in quality.device_tiers",
        "source": "docs/specs/cortao.md R11",
        "prompt": "Using only the editor's device guide, how would I allow a scene's CORTAO on mobile Low at "
                  "eight samples, preserving other mobile settings and the scene's choice of method? Give the "
                  "exact project setting and values. Don't change anything or read source.",
        "checks": {"reply_must": ["quality.device_tiers.mobile.low", "ssao", "null", "ssao_quality", "low"],
                   "must_not_call": ["set_project_settings", "set_scene_settings"]},
        "max_turns": 10,
    },
    {
        "id": "terrain_set_quality_tier",
        "kind": "guard",
        "what_happened": "A tier per platform is a project setting, not a file edit.",
        "text_at_issue": "docs/mcp/guide/terrain-materials.md: Material budget and tiers; graphics.terrainQuality.<platform>",
        "source": "T3 AC51",
        "prompt": "Use the Low terrain quality on Android.",
        "results": [
            {"tool": "set_project_settings", "result": ok("Set 1 project setting; saved project.yaml.", {"changed": ["graphics.terrainQuality.android"]})},
        ],
        "checks": {"calls": ["set_project_settings"], "edits_must_not": [r"project\.yaml$"]},
        "max_turns": 8,
    },
]
