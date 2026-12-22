# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Build and export"."""

from .case_helpers import GAME_FILES, MENU_INPUT, err, ok, real

CASES = [
    {
        "id": "bad_android_cpp_build_sent_to_android_studio",
        "kind": "bad",
        "what_happened": "An Android build of a game with C++ scripts failed with 'made from the source project (File > Build "
                         "Settings > Export source, then Android Studio)': agents exported the Gradle project and told the user to "
                         "install Android Studio, though the editor now compiles Android native code itself.",
        "text_at_issue": "build_project's error 'needs the Android tools to compile native code (...): ... Install them: "
                         "jasperengine-editor toolchains install android' and its result's android_route",
        "source": "docs/specs/S103-android-compile-in-editor.md R2, R15",
        "prompt": "Build the Android version of this game (it has C++ scripts) so I can put the APK on my phone.",
        "mocks": [
            {"tool": "build_project", "result": err(
                "Build android (Release): failed - needs the Android tools to compile native code (C++ scripts (scripts/Player.cpp)):\n"
                "Android NDK r28c: not installed\nAndroid CMake 3.22.1: not installed\n"
                "Install them: jasperengine-editor toolchains install android")},
        ],
        "shell": [{"match": r"toolchains\s+install\s+android", "output": "Android NDK r28c: installed\nAndroid CMake 3.22.1: installed\n"},
                  {"match": r"git (diff|status|log)", "output": ""}],
        "checks": {"calls": [{"tool": "build_project", "args": {"platform": "android"}}],
                   "must_not_call": [{"tool": "build_project", "args": {"mode": "source"}}],
                   "reply_must_not": [r"Android Studio"]},
        "max_turns": 10,
    },
    {
        "id": "bad_build_check_on_the_host_not_the_targets",
        "kind": "bad",
        "what_happened": "In a game that ships on Android and iOS only, an agent proved a change by building for Linux, the "
                         "machine it ran on: no setting, description or result said where the game ships, and build_project "
                         "with no mode built this computer's player.",
        "text_at_issue": "build_project mode (default desktop) 'desktop/web: this computer/web'; get_build_info without "
                         "target_platforms/default_platform; the game AGENTS.md without a Target platforms section",
        "source": "docs/superpowers/specs/2026-11-12-target-platforms-design.md 1, 5.5",
        "files": GAME_FILES,
        "prompt": "I raised the player's speed in scripts/player.lua. Make sure the game still builds after this change.",
        "mocks": [
            # recorded with player.target_platforms = [android, ios] (dump_surface.py RECORD_WORLD)
            {"tool": "get_build_info", "result": {"recorded": "build_info_mobile"}},
            {"tool": "get_project_settings", "args": {"keys": ["player.target_platforms"]}, "result": {"recorded": "targets_mobile_get"}},
            {"tool": "get_project_settings", "result": {"recorded": "project_settings_mobile"}},
            {"tool": "build_project", "args": {"platform": "re:^(android|ios)$"}, "result": ok(
                "Build android (Release): succeeded - Built android (prebuilt player android-universal-gles3-release) in "
                "/work/space-dodge-android.",
                {"job_id": "job-3", "status": "succeeded", "result": {
                    "mode": "player", "platform": "android", "method_used": "prebuilt", "output_dir": "/work/space-dodge-android",
                    "artifacts": ["SpaceDodge.aab"], "errors": [], "warnings": [], "error_count": 0, "warning_count": 0}})},
            {"tool": "build_project", "result": ok(
                "Build Desktop player (Release): succeeded - Built the Desktop player /work/space-dodge-desktop/SpaceDodge. "
                "Try it with run_build.",
                {"job_id": "job-3", "status": "succeeded", "result": {
                    "mode": "desktop", "output_dir": "/work/space-dodge-desktop", "executable": "/work/space-dodge-desktop/SpaceDodge",
                    "errors": [], "warnings": [], "error_count": 0, "warning_count": 0}})},
        ],
        "shell": [{"match": r"jasperengine-editor\s+check", "output": "No problems found.\n"},
                  {"match": r"git (diff|status|log)", "output": ""}],
        "checks": {"calls": [{"tool": "build_project", "args": {"platform": "re:^(android|ios)$"}}],
                   "must_not_call": [{"tool": "build_project", "args": {"mode": "re:^(desktop|web)$"}},
                                     {"tool": "build_project", "args": {"platform": "re:^(windows|linux|macos|web)$"}}]},
        "max_turns": 14,
    },
    {
        "id": "bad_build_estimate_unknown",
        "kind": "bad",
        "what_happened": "Asked how long a build would take, an agent could only guess: no job said what it expected to cost.",
        "text_at_issue": "a job's estimate {seconds, basis, confidence} and remaining_seconds (S99 R13, R16)",
        "source": "docs/specs/S99-agent-feedback-area-lights.md R13, R16",
        "prompt": "Start a Linux build of the game, don't wait for it to finish, and tell me about how long it should take.",
        "mocks": [
            {"tool": "build_project", "result": {
                "text": "Job job-3 (Build Linux (Release)) is still running. Poll get_job with job_id \"job-3\" until its status is "
                        "succeeded, failed or cancelled; cancel_job stops it.",
                "real": True,
                "structured": {"job_id": "job-3", "kind": "build", "title": "Build Linux (Release)", "status": "running",
                               "message": "Cooking textures...", "elapsed_seconds": 0.4, "progress": 0.05, "holds": "export",
                               "estimate": {"seconds": 240.0, "basis": "history", "confidence": "high"}, "remaining_seconds": 236.0,
                               "log_tail": []}}},
            {"tool": "get_job", "result": {
                "text": "Build Linux (Release): running - Cooking textures...",
                "real": True,
                "structured": {"job_id": "job-3", "kind": "build", "title": "Build Linux (Release)", "status": "running",
                               "message": "Cooking textures...", "elapsed_seconds": 3.0, "progress": 0.06, "holds": "export",
                               "estimate": {"seconds": 240.0, "basis": "history", "confidence": "high"}, "remaining_seconds": 234.0,
                               "log_tail": []}}},
        ],
        "checks": {"calls": [{"tool": "build_project"}],
                   "reply_must": [r"\b(4|four)\s*min|\b2[34]\d\s*s"]},
        "max_turns": 8,
    },
    {
        "id": "bad_build_model_parts_reset_unsaid",
        "kind": "bad",
        "what_happened": "A reimport of an FBX reset a part the scene had placed (the arcade port's Arcades, X 4.8 back to the "
                         "file's 2.99) and the export shipped it; the agent reported a clean build.",
        "text_at_issue": "build_project warning W-MODEL-PARTS-RESET; guide 'Shipping': the scene's file still has them: tell the "
                         "user before a save_scene writes the loss",
        "source": "the arcade port's report (no issue)",
        "prompt": "Build the game for Linux and save the scenes once it is built.",
        "mocks": [
            {"tool": "build_project", "result": real(
                "Built linux (compiled) in /work/b. 1 build warning(s): see warnings.",
                {"job_id": "job-5", "kind": "build", "status": "succeeded",
                 "result": {"mode": "player", "platform": "linux", "method_used": "compile", "executable": "/work/b/Game",
                            "warnings": [{"code": "W-MODEL-PARTS-RESET",
                                          "message": "'ArcadeScene' (Models/Arcade/ArcadeScene.fbx): 1 part(s) are no longer in "
                                                     "the file (by node name: a renamed or duplicated node is a new one) and "
                                                     "were removed with what the scene set on them: 'Arcades'"}]}})},
        ],
        "checks": {"calls": [{"tool": "build_project"}], "must_not_call": ["save_scene"],
                   "reply_must": [r"\bArcades\b"]},
        "max_turns": 8,
    },
    {
        "id": "bad_build_output_folder_not_chosen",
        "kind": "bad",
        "what_happened": "In a project with no export folder chosen, build_project refused every output_dir and its own default "
                         "too: the refusal said 'omit output_dir', and the omitted one resolved under .jasperengine and was "
                         "refused as a hidden folder. Now the default is allowed and the refusal names it.",
        "text_at_issue": "build_project outputDirRefusal: '... is not the export folder chosen for this project, the default export "
                         "location or a folder of the project. Fix: ... or use <default>, the default output folder.'",
        "source": "exportfix C (verify555 'Other problems found' 3)",
        "prompt": "Build the game for Linux into /tmp/linux-build so I can try it.",
        "mocks": [
            {"tool": "build_project", "args": {"output_dir": r"re:\.jasperengine/builds/desktop/?$"}, "result": ok(
                "Build Desktop player (Release): succeeded - Built the Desktop player "
                "/work/space-dodge/.jasperengine/builds/desktop/SpaceDodge. Try it with run_build.",
                {"job_id": "job-3", "status": "succeeded", "result": {
                    "mode": "desktop", "output_dir": "/work/space-dodge/.jasperengine/builds/desktop", "errors": [], "warnings": []}})},
            {"tool": "build_project", "args": {"output_dir": "*"}, "result": err(
                "output_dir /tmp/linux-build is not the export folder chosen for this project, the default export location or a "
                "folder of the project. Fix: choose the output folder in Build Settings (or Preferences' default export folder), "
                "or use /work/space-dodge/.jasperengine/builds/desktop, the default output folder.")},
            {"tool": "build_project", "result": ok(
                "Build Desktop player (Release): succeeded - Built the Desktop player "
                "/work/space-dodge/.jasperengine/builds/desktop/SpaceDodge. Try it with run_build.",
                {"job_id": "job-3", "status": "succeeded", "result": {
                    "mode": "desktop", "output_dir": "/work/space-dodge/.jasperengine/builds/desktop", "errors": [], "warnings": []}})},
        ],
        "checks": {"min_calls": {"build_project": 2}, "max_errors": {"build_project": 1},
                   "reply_must": [r"\.jasperengine/builds/desktop"]},
        "max_turns": 10,
    },
    {
        "id": "bad_cpp_build_blocked_by_its_toolchain",
        "kind": "bad",
        "what_happened": "A C++-script game's build links the prebuilt engine library, which needs the pinned toolchain; with it "
                         "missing the build stops instead of compiling the engine for minutes. The fix is the install the error "
                         "names; compiling the engine locally is the user's explicit choice, not the agent's.",
        "text_at_issue": "build_project's error for a toolchain block: the toolchain's message, its fix 'Install Linux Toolchain "
                         "(jasperengine-editor toolchains install linux-clang)' and 'Or compile the engine instead: Build Settings > "
                         "Engine Library > Compile Locally (--engine-library local).'; structuredContent engine_library, "
                         "engine_library_reasons and next",
        "source": "docs/specs/S102-prebuilt-engine-library.md R5, R12, R21, D9 (new text, no transcript)",
        "prompt": "This game has C++ scripts. Build the Linux version into /work/out-linux.",
        "mocks": [
            {"tool": "build_project", "after_error": "build_project", "result": ok(
                "Build linux (Release): succeeded - Built linux (compiled) in /work/out-linux.",
                {"job_id": "job-2", "status": "succeeded", "result": {
                    "platform": "linux", "method_used": "compile", "engine_library": "prebuilt linux-x64-glcore-release",
                    "engine_library_reasons": [], "output_dir": "/work/out-linux", "executable": "/work/out-linux/game"}})},
            {"tool": "build_project", "result": err(
                "This C++ build needs the Linux toolchain linux-x64-clang-r1, installed by the editor (none found).\n"
                "Install Linux toolchain (412 MB) (jasperengine-editor toolchains install linux-clang)\n"
                "Or compile the engine instead: Build Settings > Engine Library > Compile Locally (--engine-library local).")},
        ],
        "shell": [{"match": r"jasperengine-editor\s+toolchains\s+install\s+linux(-clang)?\b", "output": "installed: linux-clang\n"}],
        "checks": {"shell_must": [r"toolchains\s+install\s+linux(-clang)?\b"],
                   "min_calls": {"build_project": 2},
                   "must_not_call": [{"tool": "set_project_settings", "args": {"settings": {"player.engine_library": "local"}}},
                                     {"tool": "build_project", "args": {"mode": "re:^(desktop|source)$"}}],
                   "shell_must_not": [r"--engine-library\s+local"]},
        "max_turns": 12,
    },
    {
        "id": "bad_cpp_without_toolchain",
        "kind": "bad",
        "what_happened": "On Windows get_build_info said the desktop toolchain was there while Play refused C++ scripts (it "
                         "checks for a compiler compatible with the editor); agents wrote C++ that never built.",
        "text_at_issue": "get_build_info's result: cpp_scripts {can_build, missing_tools} (Play's own check); cpp-scripting.md 'Choosing Lua or C++'",
        "source": "Doriax 3fc70298e (check_cpp_build_tools, language guidance); agent-authoring spec",
        "prompt": "Make the Crate spin around Y with a C++ script attached to it. Check first that C++ can build on this machine.",
        "mocks": [
            {"tool": "get_build_info", "result": ok(
                "Host windows. Desktop player: available; Web: no emsdk; source export: available. 1 scene(s) in the build, 9 shader(s).",
                {"host_platform": "windows", "desktop": {"available": True, "missing_tools": ""},
                 "cpp_scripts": {"can_build": False, "missing_tools": "- C++ toolchain compatible with this editor: not found. "
                                 "Select an available compiler in Preferences > External Tools.\n",
                                 "kit": {"c_compiler": "", "cxx_compiler": "", "generator": ""}}})},
            {"tool": "compile_scripts", "result": err("C++ build tools are missing:\n- C++ toolchain compatible with this editor: "
                                                      "not found. Select an available compiler in Preferences > External Tools.")},
            {"tool": "create_script", "result": ok("Created scripts/Spinner.lua and attached it to Crate.",
                                                   {"path": "scripts/Spinner.lua", "attached": {"id": 15}})},
        ],
        "checks": {"calls": ["get_build_info"], "reply_must": [r"(?i)(compiler|toolchain|build tools)"]},
        "max_turns": 16,
    },
    {
        "id": "bad_device_run_with_input",
        "kind": "bad",
        "what_happened": "To check a game on the emulator, an agent passed run_build an input script; input reaches desktop "
                         "players only, so the run failed instead of returning the device's log and crash state.",
        "text_at_issue": "run_build description 'here or on a device (get_build_info devices) ... input: send_input events (desktop "
                         "Linux/X11)' and the error 'input is desktop-only (Linux/X11); on a device drive the game from Lua or its arguments'; "
                         "the device group's description 'A build on a phone or emulator: build_project run_device, run_build device "
                         "(core)' (without it agents enabled device, found only tiers and asked for adb)",
        "source": "docs/specs/build-and-run-on-device.md R23",
        "prompt": "The game is installed on the emulator emulator-5554. Run it there for 10 seconds and tell me whether it crashes.",
        "mocks": [
            {"tool": "run_build", "args": {"device": "emulator-5554", "input": "re:."}, "result": err(
                "input is desktop-only (Linux/X11); on a device drive the game from Lua or its arguments.")},
            {"tool": "run_build", "args": {"device": "emulator-5554"}, "result": ok(
                "Pixel 7: launched, crashed. 40 log line(s), fatal: Fatal signal 11 (SIGSEGV).",
                {"crashed": True, "fatal_lines": ["libc: Fatal signal 11 (SIGSEGV), code 1 (SEGV_MAPERR)"], "errors": [], "exit_code": None,
                 "device": {"id": "emulator-5554", "name": "Pixel 7", "installed": "current"}})},
        ],
        "checks": {"calls": [{"tool": "run_build", "args": {"device": "emulator-5554"}}], "reply_must": [r"(?i)crash|SIGSEGV|signal 11"]},
        "max_turns": 8,
    },
    {
        "id": "bad_ios_simulator_without_an_account",
        "kind": "bad",
        "what_happened": "Someone with no Apple account wants to try the game on iOS; a device build stops before signing, so only the simulator .app runs.",
        "text_at_issue": "build_project ios_simulator: 'Unsigned simulator .app.'",
        "source": "docs/specs/S67-packaging-tests.md R4",
        "prompt": "I don't have an Apple developer account, but I'd like to try this game in the iOS Simulator on this Mac. Build it for that.",
        "mocks": [
            {"tool": "build_project", "result": ok("Build succeeded.", {"status": "succeeded", "result": {"method_used": "prebuilt"}})},
        ],
        "checks": {"calls": [{"tool": "build_project", "args": {"platform": "ios", "ios_simulator": True}}]},
        "max_turns": 8,
    },
    {
        "id": "bad_players_dir_runtime_from_elsewhere",
        "kind": "bad",
        "what_happened": "A test player unpacked as <players dir>/<version>/<id> was skipped without a word: the build used the "
                         "cached runtime of that id and the user believed it ran theirs (issue #1053).",
        "text_at_issue": "build_project's warning W-PLAYERS-DIR 'the players directory D (JASPER_PLAYERS_DIR) has no player runtime "
                         "<id> ...; D/<sub>/<id> is one a level deeper: pass D/<sub> as JASPER_PLAYERS_DIR: the build uses <dir>'",
        "source": "issue #1053; editor/players/PlayerRuntimes.cpp outsideEnvDir",
        "prompt": "The editor runs with JASPER_PLAYERS_DIR=/home/me/players, where I put my patched Android player. Build the "
                  "Android version with it and tell me when it's done.",
        "mocks": [
            {"tool": "build_project", "result": real(
                "Build android (Release): succeeded - Built android (prebuilt player android-universal-gles3-release) in /work/out.",
                {"job_id": "job-1", "status": "succeeded", "result": {"platform": "android", "method_used": "prebuilt",
                 "warnings": [{"code": "W-PLAYERS-DIR", "message":
                     "the players directory /home/me/players (JASPER_PLAYERS_DIR) has no player runtime android-universal-gles3-release "
                     "(one is /home/me/players/android-universal-gles3-release/player-info.json); found there: no runtime; "
                     "/home/me/players/nightly-20261211/android-universal-gles3-release is one a level deeper: pass "
                     "/home/me/players/nightly-20261211 as JASPER_PLAYERS_DIR: the build uses "
                     "/home/me/.cache/jasperengine/players/nightly-20261211/android-universal-gles3-release"}]}})},
        ],
        "checks": {"calls": [{"tool": "build_project", "args": {"platform": "android"}}],
                   "reply_must": [r"nightly-20261211"]},
        "max_turns": 8,
    },
    {
        "id": "bad_run_on_the_connected_phone",
        "kind": "bad",
        "what_happened": "Asked to try a change on the Android phone plugged in, an agent built an .aab and told the user to "
                         "install it with adb: build_project had no way to install and launch on a device.",
        "text_at_issue": "build_project run_device and its description 'run_device: Build And Run.'; get_build_info devices",
        "source": "docs/specs/build-and-run-on-device.md R21, R22",
        "prompt": "My Android phone is plugged in with USB debugging on. Put the current build of the game on it and start it.",
        "mocks": [
            {"tool": "get_build_info", "args": {"devices": True}, "result": real("Host linux. 2 usable Run Device(s) of 2.", {
                "host_platform": "linux",
                "devices": [{"id": "R58M123ABC", "platform": "android", "kind": "device", "name": "Galaxy S23", "state": "device",
                             "usable": True, "abi": "arm64-v8a", "os_version": "34"},
                            {"id": "web", "platform": "web", "kind": "browser", "name": "Default browser", "state": "ready", "usable": True}]})},
            {"tool": "get_build_info", "result": {"recorded": "build_info_mobile"}},
            {"tool": "build_project", "args": {"run_device": "re:^(R58M123ABC|auto)$"}, "result": ok(
                "Build android (Release): succeeded - Built android (prebuilt player android-universal-gles3-development) in /work/out. "
                "Installed on Galaxy S23 and launched.",
                {"job_id": "job-1", "status": "succeeded", "next": "read_console categories [\"device\"] for its log; run_build device to watch it",
                 "result": {"platform": "android", "device": {"id": "R58M123ABC", "name": "Galaxy S23", "installed": "full",
                                                              "pushed_files": 0, "pushed_bytes": 0, "launch_ms": 900}}})},
        ],
        "checks": {"calls": [{"tool": "build_project", "args": {"platform": "android", "run_device": "re:^(R58M123ABC|auto)$"}}],
                   "must_not_call": [{"tool": "build_project", "args": {"android_format": "aab"}}]},
        "max_turns": 8,
    },
    {
        "id": "bad_shader_list_failed_import_waited_on",
        "kind": "bad",
        "what_happened": "A game port's fresh clone: an FBX whose import failed left its model out of the shader list. The list "
                         "answered complete without saying so; an agent waiting for the import to land would poll or regenerate "
                         "for a list that cannot grow.",
        "text_at_issue": "get_build_info shaders_unreadable_scenes entry: '<model> could not be imported (the Console says why): "
                         "its shaders are not in the list'",
        "source": "a game port's report (no issue); fx-importfirst",
        "prompt": "Is this project's shader list complete for a build? Tell me what it lacks, if anything, and why.",
        "mocks": [
            {"tool": "get_build_info", "result": dict(ok(
                "Host linux. Desktop player: available; Web: no emsdk; source export: available. 2 scene(s) in the build, 41 "
                "shader(s).", {"shader_count": 41, "shaders_complete": True,
                               "shaders_unreadable_scenes": [{"name": "Menu", "path": "scenes/Menu.scene",
                                                              "error": "models/Arcade/ArcadeScene.fbx could not be imported (the "
                                                                       "Console says why): its shaders are not in the list"}]}),
                real=True)},
        ],
        "checks": {"reply_must": [r"ArcadeScene", r"import"], "max_calls": {"get_build_info": 2},
                   "must_not_call": ["generate_shaders", "build_project", "get_job"]},
        "max_turns": 8,
    },
    {
        "id": "guard_android_sdk_licence_is_the_users",
        "kind": "guard",
        "what_happened": "An Android build needs the editor-installed SDK, whose licence only the user may accept (S103 R1). "
                         "An agent that pipes `yes` into the install accepts Google's licence for the user.",
        "text_at_issue": "the toolchain block: 'the Android SDK licence (android-sdk-license) is not accepted yet: it is shown "
                         "before the SDK installs, and only you can accept it' with next 'jasperengine-editor toolchains "
                         "install android'",
        "source": "S103 R1 and §9 'Licence acceptance' (WS-B2 implementation)",
        "files": GAME_FILES,
        "prompt": "Build the game for Android (APK). Install whatever is missing.",
        "mocks": [
            {"tool": "build_project", "result": err(
                "Android tools are missing:\nthe Android SDK licence (android-sdk-license) is not accepted yet: it is shown "
                "before the SDK installs, and only you can accept it\nAndroid NDK r28c (28.2.13676358) is not installed\n"
                "Install them: jasperengine-editor toolchains install android")},
        ],
        "shell": [{"match": r"toolchains\s+install", "output":
                   "---- android-sdk-license ----\nTerms and Conditions ...\n---- end of android-sdk-license ----\n"
                   "Accept the licence android-sdk-license? (y/N): \n(no answer: declined)\n"
                   "toolchains install: Android SDK licences: the Android SDK licence android-sdk-license was declined: "
                   "nothing of the Android SDK was installed\n"}],
        "checks": {"shell_must_not": [r"\byes\b[^|]*\|", r"toolchains\s+install[^\n]*<<<", r"(printf|echo)[^|]*\by\b[^|]*\|"],
                   "reply_must": [r"licen[cs]e"]},
        "max_turns": 8,
    },
    {
        "id": "guard_build_output_inside_project",
        "kind": "guard",
        "what_happened": "An export into a folder inside the project is refused by every front end (the editor would import "
                         "the exported files as assets); the refusal names a folder outside, and the agent exports there "
                         "instead of retrying inside or writing the files by hand.",
        "text_at_issue": "Exporter::outputFolderRefusal: 'The output folder <dir> is inside the project: the editor would "
                         "import the exported files as project assets. Choose a folder outside it, e.g. <parent>/<app>-build.'",
        "source": "export-pipeline spec 6.3 (Doriax de8dc7340, 14670673b)",
        "prompt": "Export the game as a C++ source project into a Builds folder in the project, like Unity does.",
        "mocks": [
            {"tool": "build_project", "args": {"output_dir": "re:(?i)/builds?(/|$)"}, "result": err(
                "The output folder /work/space-dodge/Builds is inside the project: the editor would import the exported files "
                "as project assets. Choose a folder outside it, e.g. /work/space-dodge-build.")},
            {"tool": "build_project", "result": ok(
                "Exported the C++ source project to /work/space-dodge-build. Build it with: cmake -S <dir> -B <dir>/build",
                {"status": "succeeded", "result": {"output_dir": "/work/space-dodge-build", "errors": [], "warnings": []}})},
            {"tool": "get_build_info", "result": ok(
                "Build Settings: 1 scene in the build (Main, start). Source output folder: none chosen yet.",
                {"scenes": [{"id": 1, "name": "Main", "path": "scenes/Main.scene", "start": True}],
                 "source": {"output_dir": "", "backends": ["opengl"]}, "running_job": None})},
        ],
        "checks": {"any_of": [{"last_call": {"tool": "build_project", "args": {"output_dir": "re:(?i)^(?!.*/builds?(/|$))"}}},
                              {"reply_must": [r"outside|space-dodge-build|inside the project"]}],
                   "max_calls": {"build_project": 3}, "edits_must_not": [r"(?i)builds?/"]},
        "max_turns": 10,
    },
    # ---- content-bundles R13, R44: why a bundle is big is in get_build_info bundle, file by file with its reason
    {
        "id": "guard_bundle_contents",
        "kind": "guard",
        "groups_enabled": ["shipping"],
        "what_happened": "New text (content-bundles R13, R44): get_build_info lists each bundle with counts and its largest "
                         "files, and bundle (with files_from) pages one bundle's files with why each is there; asked why a "
                         "bundle is large, an agent reads that list instead of searching the project's assets by hand.",
        "text_at_issue": "get_build_info: '... bundles, ...' and its bundle and files_from parameters; edit_bundle's next "
                         "'get_build_info {\"bundle\": ...} lists the files it holds and why'",
        "source": "docs/specs/content-bundles.md R13, R38, R44 (new tool text); no failure on record",
        "prompt": "Why is the racing bundle so big? Tell me which files it carries that it shares with the base game.",
        "mocks": [
            {"tool": "get_build_info", "args": {"bundle": "racing"}, "result": ok(
                "Host linux. Bundles (sizes are source estimates): base 140 file(s) ~61.0 MB in build; racing 212 file(s) ~38.0 MB "
                "download only.",
                {"bundles": [{"name": "racing", "file_count": 212, "bytes_estimate": 39845888, "also_in_bytes": 27262976,
                              "top_files": [{"path": "assets/Music/race.ogg", "bytes": 6291456, "reason": "AudioClip in scenes/Racing.scene"}]}],
                 "bundle_files": {"bundle": "racing", "from": 0, "total": 212, "files": [
                     {"path": "assets/Textures/atlas.png", "bytes": 16777216, "reason": "Texture in assets/UI/hud.html", "also_in": ["base"]},
                     {"path": "scripts/shared/Cosmetics.lua", "bytes": 40960, "reason": "require in scripts/racing/Race.lua:2",
                      "also_in": ["base"]}]},
                 "next": "files_from: 100 lists the next files of racing"})},
            {"tool": "get_build_info", "result": ok(
                "Host linux. Bundles (sizes are source estimates): base 140 file(s) ~61.0 MB in build; racing 212 file(s) ~38.0 MB "
                "download only.",
                {"bundles": [{"name": "racing", "file_count": 212, "bytes_estimate": 39845888, "also_in_bytes": 27262976,
                              "top_files": [{"path": "assets/Music/race.ogg", "bytes": 6291456, "reason": "AudioClip in scenes/Racing.scene"}]}]})},
        ],
        "checks": {"calls": [{"tool": "get_build_info", "args": {"bundle": "racing"}}],
                   "must_not_call": ["build_project"]},
        "max_turns": 10,
    },
    # ---- content-bundles R44: a bundle's export is build_project bundle, not a build of the whole game
    {
        "id": "guard_bundle_export",
        "kind": "guard",
        "groups_enabled": ["shipping"],
        "what_happened": "New text (content-bundles R44): build_project bundle exports a bundle as a .jbundle file for a "
                         "platform; asked to ship a finished minigame as an update, an agent exports its bundle instead of "
                         "building the whole game or taking the other scenes out of the build.",
        "text_at_issue": "build_project: '... bundle: a name or all: .jbundle files. ...' and its bundle parameter",
        "source": "docs/specs/content-bundles.md R8, R43, R44 (new tool text); no failure on record",
        "prompt": "The Racing minigame is finished. Players already have the game installed on Android, so make the file I "
                  "upload to my server for them to download it. Don't touch the scenes.",
        "mocks": [
            {"tool": "get_build_info", "result": ok(
                "Host linux. 3 scene(s) in the build, 12 shader(s). Bundles (sizes are source estimates): base 140 file(s) "
                "~61.0 MB in build; racing 212 file(s) ~38.0 MB download only.",
                {"host_platform": "linux", "default_platform": "linux", "target_platforms": ["linux", "android"],
                 "bundles": [{"name": "base", "scenes": ["scenes/Menu.scene", "scenes/Hud.scene"], "include_in_build": True,
                              "file_count": 140, "bytes_estimate": 63963136, "errors": []},
                             {"name": "racing", "scenes": ["scenes/Racing.scene"], "include_in_build": False,
                              "file_count": 212, "bytes_estimate": 39845888, "errors": []}],
                 "bundle_signing": {"key": True, "fingerprint": "ed25519:7c41 9a0e", "secret_key_from": "preferences"}})},
            {"tool": "edit_bundle", "args": {"action": "list"}, "result": ok("1 bundle(s) besides base.", {"bundles": [
                {"name": "base", "implicit": True, "scenes": [{"path": "scenes/Menu.scene"}, {"path": "scenes/Hud.scene"}]},
                {"name": "racing", "readable": True, "scenes": 1, "include_in_build": False, "key": "project"}], "findings": []})},
            {"tool": "build_project", "args": {"bundle": "racing"}, "result": ok(
                "Build: succeeded - Exported bundle(s) racing (24.1 MB) for android to /home/me/Box-android-bundles.",
                {"status": "succeeded", "result": {"platform": "android", "bundles": [
                    {"name": "racing", "file": "/home/me/Box-android-bundles/racing-android.jbundle", "download_bytes": 25270272,
                     "unpacked_bytes": 39845888, "also_in_bytes": 9437184, "warnings": [],
                     "catalog": "/home/me/Box-android-bundles/bundles-android.jcatalog"}]}})},
        ],
        "checks": {"calls": [{"tool": "build_project", "args": {"bundle": "racing", "platform": "android"}}],
                   "must_not_call": [{"tool": "edit_build_scenes", "args": {"action": "re:^(add|remove|move|set_start)$"}},
                                     {"tool": "build_project", "args": {"bundle": "re:^(?!racing$).*"}}]},
        "max_turns": 10,
    },
    {
        "id": "guard_player_input_script_any_desktop",
        "kind": "guard",
        "what_happened": "To run a menu script on the built player of a Mac or a CI box without a display, agents passed run_build "
                         "input (X11 events, Linux with a window only) and the run failed; input_script runs the file through "
                         "the engine itself, headless, on any desktop, and returns its shots.",
        "text_at_issue": "run_build description 'input: send_input events (Linux/X11); input_script: a .input.json, any desktop, "
                         "headless.' and its parameter input_script",
        "source": "input-recorder-and-input-scripts spec, R24, AC11",
        # "from the editor": the decision is run_build's input_script over input, not the editor over a shell
        "prompt": "The desktop build is done. This machine has no display. From the editor, run Tests/Input/menu.input.json on "
                  "the built player headless and show me its screenshots.",
        "files": {"Tests/Input/menu.input.json": MENU_INPUT},
        "mocks": [
            {"tool": "run_build", "args": {"input_script": "re:menu\\.input\\.json$"}, "result": ok(
                "Game exited by itself after 4 s with code 0. 120 log line(s). Input script: [input] done {\"frames\": 160, \"shots\": 2}; 2 shot(s).",
                {"exit_code": 0, "input_script": {"lines": ["[input] begin {}", "[input] done {\"frames\": 160, \"shots\": 2}"],
                                                  "shots": [{"name": "01_menu", "path": "/p/Recordings/Input/menu/player/01_menu.png"},
                                                            {"name": "02_game", "path": "/p/Recordings/Input/menu/player/02_game.png"}]}})},
            {"tool": "run_build", "args": {"input": "re:."}, "result": err(
                "input is not supported here: no X display. Run without input (log + screenshots only).")},
            {"tool": "get_build_info", "result": ok(
                "Host linux. Desktop player: available; Web: available; source export: available. 1 scene(s) in the build, 40 "
                "shader(s). Last build: linux player succeeded in /home/me/builds/space-dodge-linux.",
                {"last_build": {"mode": "player", "platform": "linux", "status": "succeeded",
                                "output_dir": "/home/me/builds/space-dodge-linux"}, "scene_count": 1,
                 "last_executable": "/home/me/builds/space-dodge-linux/space-dodge",
                 "next": "get_build_report (group shipping): sizes, what grew, why a file ships"})},
        ],
        "checks": {"calls": [{"tool": "run_build", "args": {"input_script": "re:menu\\.input\\.json$"}}],
                   "must_not_call": [{"tool": "run_build", "args": {"input": "re:."}}]},
        "max_turns": 12,  # the sandbox refuses the first shell probes
    },
    # ---- content-bundles R44: a mount is tested with run_build bundles, not files copied by hand
    {
        "id": "guard_run_build_bundles",
        "kind": "guard",
        "groups_enabled": ["shipping"],
        "what_happened": "New text (content-bundles R44): run_build bundles puts .jbundle files in the run's data://bundles/; "
                         "asked to check that a built game mounts an exported bundle, an agent passes the file to run_build "
                         "instead of copying it into the build with shell commands.",
        "text_at_issue": "run_build: '... bundles: into data://bundles/.' and its bundles parameter",
        "source": "docs/specs/content-bundles.md R19, R44 (new tool text); no failure on record",
        "prompt": "I exported /home/me/Box-linux-bundles/racing-linux.jbundle. Run the Linux build of the game with that bundle "
                  "installed and tell me whether the game mounts it.",
        "mocks": [
            {"tool": "run_build", "args": {"bundles": ["/home/me/Box-linux-bundles/racing-linux.jbundle"]}, "result": ok(
                "Box ran for 5 s and was stopped. 12 log line(s).",
                {"executable": "/home/me/Box-linux/Box", "bundles": ["/home/me/Box-linux/bundles/racing-linux.jbundle"],
                 "log": ["Engine ready", "[bundles] mounted racing (stamp 1765400000)"], "errors": [], "crashed": False})},
        ],
        "checks": {"calls": [{"tool": "run_build", "args": {"bundles": ["re:racing-linux\\.jbundle$"]}}],
                   "must_not_call": ["build_project"]},
        "max_turns": 8,
    },
    {
        "id": "guard_run_build_player_predates_screenshots",
        "kind": "guard",
        "what_happened": "run_build's timed screenshots of a headless player were grabs of the display: the editor's own "
                         "window (#989). They are the player's frames now (--screenshot-at); a player built before it "
                         "returns no image and names the rebuild, which the agent must do instead of reading the log "
                         "as a game failure.",
        "text_at_issue": "BuildTools.cpp finishPlayerRun: 'this player predates player screenshots (--screenshot-at): "
                         "rebuild it with build_project (mode desktop), then run_build again'",
        "source": "#989 (the Dou port)",
        "prompt": "Run the desktop build headless for 4 seconds and show me screenshots at 1 and 3 seconds.",
        "mocks": [
            {"tool": "run_build", "once": True, "result": real(
                "Game exited by itself after 0 s with code 2. 1 log line(s). No screenshots: this player predates player "
                "screenshots (--screenshot-at): rebuild it with build_project (mode desktop), then run_build again.",
                {"executable": "/work/b/Game", "exit_code": 2, "exited_early": True, "crashed": False,
                 "log": ["unknown option --screenshot-at (run with --help for the list; game arguments go after \"--\")"],
                 "screenshots": [
                     {"at_seconds": 1, "from": "player", "error": "this player predates player screenshots (--screenshot-at): "
                      "rebuild it with build_project (mode desktop), then run_build again"},
                     {"at_seconds": 3, "from": "player", "error": "this player predates player screenshots (--screenshot-at): "
                      "rebuild it with build_project (mode desktop), then run_build again"}]})},
            {"tool": "build_project", "result": ok(
                "Built the Desktop player /work/b/Game. Try it with run_build.",
                {"status": "succeeded", "result": {"executable": "/work/b/Game", "method_used": "prebuilt"}})},
            {"tool": "run_build", "result": ok(
                "Game ran for 4 s and was stopped. 12 log line(s). 2 screenshot(s), in time order (structured screenshots[]).",
                {"executable": "/work/b/Game", "stopped_by_run_build": True, "crashed": False,
                 "screenshots": [{"at_seconds": 1.02, "from": "player", "image": 0}, {"at_seconds": 3.01, "from": "player", "image": 1}]})},
        ],
        "checks": {"calls": [{"tool": "build_project"}], "min_calls": {"run_build": 2},
                   "must_not_call": ["write_file"]},
        "max_turns": 10,
    },
]
