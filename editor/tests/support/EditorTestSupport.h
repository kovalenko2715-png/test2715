// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Shared by the editor unit tests: the engine initialised once without a GPU, fixture paths,
// and scene documents decoded and encoded without a Project (no scene render)

#include "Project.h"
#include "LoadReport.h"

#include "yaml-cpp/yaml.h"

#include <filesystem>
#include <memory>
#include <string>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::test {

    // the engine is running (TestMain started it with the support library's TestSystem)
    void ensureEngine();

    // The engine's asset, Lua and user data paths are this headless Project's folders (what the
    // editor's Platform gives), read live, until the test ends: a test on a project of its own
    // calls it (the engine keeps TestMain's TestSystem; a second Engine::systemInit would leave
    // its log capture reading another object). Before the project loads, so the load sees them.
    // It calls finishAssetWorkAtTestEnd too.
    void useProjectPaths(Project* project);

    // The end of the running test waits for the background work of the project's asset database
    // (a cache save, content hashes), so the next test does not find it writing the project's
    // files. For a project that lives as long as the binary.
    void finishAssetWorkAtTestEnd(Project* project);

    // Whether what was handed to BackgroundRelease so far has been freed within `timeoutSeconds`. The
    // end of every editor test waits for it (10 s, else the test fails).
    bool waitForBackgroundReleases(double timeoutSeconds);

    // A headless Project that lives as long as the test binary (a file's static): its scenes and
    // their renders are released when the tests end (its ~Project runs after the engine's shutdown and
    // leaves them: LeakSanitizer). useProjectPaths registers its project too.
    void releaseAtExit(Project* project);

    // editor/tests/fixtures/<relative>
    std::filesystem::path fixture(const std::string& relative);

    std::string readText(const std::filesystem::path& path);

    // The factor wall-clock budgets are enforced with: JASPER_TEST_PERF_SLACK, set by the
    // benchmark run on the benchmark server (docs/testing.md). 0 when it is not set, and under a
    // sanitizer: the budgets are only printed, since a shared builder's load alone can miss them.
    double perfSlack();

    // Closes a test's loaded Project as a project switch does: its scenes' undo histories go,
    // then the scenes and their renders (Project::releaseScenes). ~Project frees the scenes too,
    // not their histories, which outlive it (CommandHandle). Call it before the Project is destroyed.
    void closeProject(Project& project);

    // A scene file decoded the way Project::loadScene decodes it (report installed), into a
    // SceneProject of its own
    struct DecodedScene {
        std::unique_ptr<SceneProject> scene;
        LoadReport report;
        std::string sha1;

        DecodedScene() = default;
        DecodedScene(DecodedScene&&) = default;
        DecodedScene& operator=(DecodedScene&&) = default;
        ~DecodedScene();
    };
    DecodedScene decodeSceneFile(const std::filesystem::path& path);
    DecodedScene decodeSceneText(const std::string& text, const std::string& name = "test.scene");
    // What saving it would write
    YAML::Node encodeScene(const DecodedScene& decoded);
    std::string encodeSceneText(const DecodedScene& decoded);

    // Maps by keys (any order), sequences in order, scalars by text; why the first difference
    // when not equal
    bool structurallyEqual(const YAML::Node& a, const YAML::Node& b, std::string* why = nullptr);
    // A copy of a map without one key
    YAML::Node withoutKey(const YAML::Node& map, const std::string& key);

    // `compiler` checks `source`'s syntax against the include directories and definitions listed in
    // `flagsFile` (EditorTests.cmake writes it: a game's generated code sees the engine so), with its
    // arguments in a response file beside `source` (cmd.exe takes 8191 characters at most). The
    // compiler's exit status; `output` what it printed.
    int compileSyntaxAgainstEngine(const std::filesystem::path& compiler, const std::filesystem::path& flagsFile,
                                   const std::filesystem::path& source, std::string& output);

}
