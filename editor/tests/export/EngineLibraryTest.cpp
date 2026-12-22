// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The prebuilt engine library (docs/specs/S102-prebuilt-engine-library.md AC1, AC10, AC11's editor flow): each R5
// condition alone gives its own reason; a broken toolchain rule blocks the build with its fix and the
// Compile Locally opt-in; a good archive selects the smallest covering variant; --engine-library
// prebuilt lists every reason; an archive that is not the release's, or escapes its folder, is
// refused and leaves nothing behind. On synthetic archives and fake toolchain probes.

#include "support/TestTempDir.h"
#include "support/ExporterTestAccess.h"

#include "Exporter.h"
#include "Project.h"
#include "command/type/ProjectSettingsValuesCmd.h"
#include "export/EngineLibrary.h"
#include "toolchains/Toolchains.h"
#include "util/Sha256.h"
#include "util/ZipArchive.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace engine_library_test {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;

namespace {

    const char* const VERSION = "v1.2.3";
    const std::vector<std::string> ALL = {"htmlui", "video", "runtimeshaders", "physics3d", "physics2d", "navigation", "soundlayer",
                                          "noise", "voxel", "terrainworld", "terrainedit", "titleart", "dialogue", "inputscripts", "vfx", "bundles"};

    toolchains::Probe readyProbe(const std::string& tool) {
        toolchains::Probe probe;
        probe.tool = tool;
        probe.displayName = tool;
        probe.status = toolchains::Status::Ready;
        return probe;
    }

    toolchains::Probe brokenProbe(const std::string& tool, toolchains::Status status, const std::string& found, const std::string& message,
                                  toolchains::Action action, const std::string& next) {
        toolchains::Probe probe;
        probe.tool = tool;
        probe.displayName = tool;
        probe.status = status;
        probe.foundVersion = found;
        probe.message = message;
        probe.action = action;
        probe.next = next;
        return probe;
    }

    // a release editor of three variants on Linux, every archive in its table, the pinned toolchain ready
    EngineLibraryEnvironment releaseEnvironment(const fs::path& root) {
        EngineLibraryEnvironment environment;
        environment.editorVersion = VERSION;
        environment.releaseEditor = true;
        environment.variants = {{"full", "", ALL},
                                {"ui", "ui", {"htmlui", "video", "physics3d", "physics2d", "noise"}},
                                {"core", "core", {"physics3d", "physics2d"}}};
        static const char* const sha = "0000000000000000000000000000000000000000000000000000000000000000";
        environment.hashes = {{"enginelib-linux-x64-glcore-release", sha, 90ull << 20},
                              {"enginelib-linux-x64-glcore-release-ui", sha, 60ull << 20},
                              {"enginelib-linux-x64-glcore-release-core", sha, 45ull << 20},
                              {"enginelib-linux-x64-glcore-development", sha, 95ull << 20}};
        environment.installRoot = root / "enginelibs";
        environment.probe = [](BuildPlatform platform, const toolchains::ProbeContext&) {
            std::vector<toolchains::Probe> probes;
            for (const std::string& tool : EngineLibrary::toolsFor(platform)) probes.push_back(readyProbe(tool));
            return probes;
        };
        return environment;
    }

    EngineLibraryRequest linuxRequest(std::vector<std::string> modules = {"physics3d"}) {
        EngineLibraryRequest request;
        request.platform = BuildPlatform::Linux;
        request.arch = "x64";
        request.backend = "glcore";
        request.modules = std::move(modules);
        return request;
    }

    void expectOneReason(const EngineLibrarySelection& selection, const std::string& part) {
        EXPECT_EQ(selection.use, EngineLibraryUse::Local);
        ASSERT_EQ(selection.reasons.size(), 1u) << selection.summary();
        EXPECT_NE(selection.reasons.front().find(part), std::string::npos) << selection.reasons.front();
        EXPECT_NE(selection.summary().find("local ("), std::string::npos) << selection.summary();
        EXPECT_NE(selection.rowText().find("Compiled locally: "), std::string::npos) << selection.rowText();
    }

    std::function<std::vector<toolchains::Probe>(BuildPlatform, const toolchains::ProbeContext&)> probesOf(std::vector<toolchains::Probe> probes) {
        return [probes](BuildPlatform, const toolchains::ProbeContext&) { return probes; };
    }

    EngineLibraryInfo libraryInfo(const std::string& id, const std::string& version, const std::string& library) {
        EngineLibraryInfo info;
        info.id = id;
        info.engineVersion = version;
        info.flavour = "release";
        info.variant = "full";
        info.modules = ALL;
        info.backend = "glcore";
        info.buildType = "Release";
        info.cxxStandard = 20;
        info.toolchain.kind = "linux-clang";
        info.files["lib/libjasperengine.a"] = {sha256Hex(library), library.size()};
        return info;
    }

    // an archive as tools/players/package_enginelib.py writes it
    fs::path writeLibraryArchive(const fs::path& path, const EngineLibraryInfo& info, const std::string& library,
                                 const std::string& extraName = "", const std::string& extra = "") {
        ZipWriter zip;
        std::string error;
        EXPECT_TRUE(zip.open(path, error)) << error;
        const std::string json = info.toJson();
        EXPECT_TRUE(zip.add("enginelib-info.json", json.data(), json.size(), false, error)) << error;
        EXPECT_TRUE(zip.add("lib/libjasperengine.a", library.data(), library.size(), false, error)) << error;
        if (!extraName.empty()) {
            EXPECT_TRUE(zip.add(extraName, extra.data(), extra.size(), false, error)) << error;
        }
        EXPECT_TRUE(zip.finish(error)) << error;
        return path;
    }

    void writeInstalled(const fs::path& dir, const EngineLibraryInfo& info) {
        TestTempDir::write(dir / "enginelib-info.json", info.toJson());
        TestTempDir::write(dir / "lib" / "libjasperengine.a", "objects");
    }

    void setEngineLibraryVariable(const char* name, const char* value) {
#if defined(_WIN32)
        _putenv_s(name, value ? value : "");
#else
        if (value) ::setenv(name, value, 1);
        else ::unsetenv(name);
#endif
    }

    std::string engineLibraryReadText(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

}

// ---------------------------------------------------------------- selection

TEST(EngineLibrary, AGoodArchiveSelectsTheSmallestCoveringVariant) {
    TestTempDir dir("enginelib");
    const EngineLibraryEnvironment environment = releaseEnvironment(dir.path());
    EngineLibrarySelection selection = EngineLibrary::select(linuxRequest({"physics3d"}), environment);
    ASSERT_EQ(selection.use, EngineLibraryUse::Prebuilt) << selection.summary();
    EXPECT_EQ(selection.id, "linux-x64-glcore-release-core");
    EXPECT_EQ(selection.downloadBytes, 45ull << 20);
    EXPECT_EQ(selection.summary(), "prebuilt linux-x64-glcore-release-core");
    EXPECT_EQ(selection.rowText(), "Prebuilt (download 45 MB)");
    EXPECT_NE(selection.next().find("players download enginelib-linux-x64-glcore-release-core"), std::string::npos) << selection.next();
    EXPECT_TRUE(selection.reasons.empty());

    // a module only a larger variant holds takes that one; every module takes the full one
    selection = EngineLibrary::select(linuxRequest({"physics3d", "htmlui"}), environment);
    EXPECT_EQ(selection.id, "linux-x64-glcore-release-ui");
    selection = EngineLibrary::select(linuxRequest(ALL), environment);
    EXPECT_EQ(selection.id, "linux-x64-glcore-release");
    EXPECT_EQ(selection.modules, ALL);

    // a development build has the full Development flavour only (R2)
    EngineLibraryRequest development = linuxRequest({"physics3d"});
    development.development = true;
    selection = EngineLibrary::select(development, environment);
    EXPECT_EQ(selection.id, "linux-x64-glcore-development");
}

// A release build that linked a prebuilt engine library says what that costs: the archive's modules the game does not
// use, by name, the missing optimisation across the engine, and Compile Locally with its cost. A game of all the
// variant's modules gets no list; a Development build and a locally compiled engine get no note (red before: no note,
// though a game port's APK carried 9.25 MB more per ABI than its Compile Locally build)
TEST(EngineLibrary, AReleaseBuildSaysWhatThePrebuiltLibraryCosts) {
    TestTempDir dir("engine-library-cost-note");
    fs::create_directories(dir / "game" / "assets");
    std::ofstream(dir / "game" / "project.yaml") << "name: CostNote\nassetsDir: assets\n";
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir / "game", false));
    // the archive holds every module this project's settings allow, so a game of all of them uses all of the variant
    const std::vector<std::string> full = ExporterTestAccess::settingsModules(project);
    ASSERT_NE(std::find(full.begin(), full.end(), "titleart"), full.end());
    ASSERT_NE(std::find(full.begin(), full.end(), "bundles"), full.end());
    std::vector<std::string> fewer = full;
    fewer.erase(std::remove(fewer.begin(), fewer.end(), "titleart"), fewer.end());
    fewer.erase(std::remove(fewer.begin(), fewer.end(), "bundles"), fewer.end());
    const std::string id = "android-arm64-gles3-release";
    auto notes = [&](const std::string& library, const std::vector<std::string>& game, bool development, const char* name) {
        Exporter exporter;
        return ExporterTestAccess::buildReportNotes(exporter, &project, dir / name, library, id, full, game, development);
    };
    const std::vector<std::string> all = notes("prebuilt", full, false, "all");
    ASSERT_EQ(all.size(), 1u);
    EXPECT_NE(all[0].find("The prebuilt engine library android-arm64-gles3-release is linked without optimisation across the engine"),
              std::string::npos) << all[0];
    EXPECT_NE(all[0].find("Build Settings > Engine Library: Compile Locally (build.engineLibrary: local"), std::string::npos) << all[0];
    EXPECT_NE(all[0].find("--engine-library local"), std::string::npos) << all[0];
    EXPECT_NE(all[0].find("compiles the whole engine"), std::string::npos) << all[0];
    EXPECT_EQ(all[0].find("does not use"), std::string::npos) << "every module of the variant is the game's: " << all[0];

    const std::vector<std::string> some = notes("prebuilt", fewer, false, "fewer");
    ASSERT_EQ(some.size(), 1u);
    EXPECT_NE(some[0].find("holds modules this game does not use: Title Art (Realtime and Glyph Atlas), content bundles"), std::string::npos)
        << some[0];

    EXPECT_TRUE(notes("prebuilt", fewer, true, "development").empty()) << "a Development build is the fast path's own";
    EXPECT_TRUE(notes("local", fewer, false, "local").empty()) << "a locally compiled engine is the small build";
}

TEST(EngineLibrary, AnInstalledArchiveIsUsedWithoutDownload) {
    TestTempDir dir("enginelib");
    const EngineLibraryEnvironment environment = releaseEnvironment(dir.path());
    writeInstalled(environment.installRoot / "linux-x64-glcore-release-core", libraryInfo("linux-x64-glcore-release-core", VERSION, "objects"));
    const EngineLibrarySelection selection = EngineLibrary::select(linuxRequest(), environment);
    ASSERT_EQ(selection.use, EngineLibraryUse::Prebuilt);
    EXPECT_TRUE(selection.installed());
    EXPECT_EQ(selection.rowText(), "Prebuilt (downloaded)");
    EXPECT_EQ(selection.next(), "");
}

TEST(EngineLibrary, EachConditionAloneGivesItsOwnReason) {
    TestTempDir dir("enginelib");
    const EngineLibraryEnvironment good = releaseEnvironment(dir.path());

    // (a) no tag: a development editor without a libs dir
    EngineLibraryEnvironment untagged = good;
    untagged.releaseEditor = false;
    untagged.hashes.clear();
    untagged.editorVersion = "v1.2.3-4-gabcdef0";
    expectOneReason(EngineLibrary::select(linuxRequest(), untagged), "development editor");

    // (b)
    EngineLibraryRequest request = linuxRequest();
    request.projectBuildCmake = true;
    expectOneReason(EngineLibrary::select(request, good), "ProjectBuild.cmake");

    // (c) Debug, C++23, extra CMake arguments
    request = linuxRequest();
    request.buildType = "Debug";
    expectOneReason(EngineLibrary::select(request, good), "build type Debug");
    request = linuxRequest();
    request.cxxStandard = 23;
    expectOneReason(EngineLibrary::select(request, good), "C++23");
    request = linuxRequest();
    request.extraCMakeArgs = "-DMY_OPTION=ON";
    expectOneReason(EngineLibrary::select(request, good), "-DMY_OPTION=ON");
    // the threaded web build's own argument is the variant's, not an extra one
    request = linuxRequest();
    request.platform = BuildPlatform::Web;
    request.arch = "wasm32";
    request.backend = "gles3";
    request.extraCMakeArgs = "-DEMSCRIPTEN_THREAD_SUPPORT=ON ";
    for (const std::string& reason : EngineLibrary::select(request, good).reasons) EXPECT_EQ(reason.find("extra CMake"), std::string::npos) << reason;

    // (d) a module outside every variant
    EngineLibraryEnvironment narrow = good;
    for (PlayerVariant& variant : narrow.variants)
        variant.modules.erase(std::remove(variant.modules.begin(), variant.modules.end(), "voxel"), variant.modules.end());
    expectOneReason(EngineLibrary::select(linuxRequest({"physics3d", "voxel"}), narrow), "module voxel: no prebuilt engine library variant");

    // (d) covered, but this release has no such archive
    EngineLibraryEnvironment missing = good;
    missing.hashes = {{"enginelib-linux-x64-vulkan-release", "00", 1}};
    expectOneReason(EngineLibrary::select(linuxRequest(), missing), "no prebuilt engine library linux-x64-glcore-release-core");

    // (e) a pinned platform's own tool chosen in Preferences: the shared tree, never a block (R20)
    EngineLibraryEnvironment systemGcc = good;
    toolchains::Probe own = readyProbe(toolchains::LINUX_CLANG);
    own.pinned = false;
    own.displayName = "Linux compiler";
    own.foundVersion = "gcc 13.2.0";
    systemGcc.probe = probesOf({own});
    expectOneReason(EngineLibrary::select(linuxRequest(), systemGcc), "is your own (Preferences > External Tools)");

    // (f) the fingerprint, from configure's output
    // (as CMake prints a FATAL_ERROR of engine/cmake/JasperEngineLibrary.cmake: wrapped, indented)
    EXPECT_EQ(EngineLibrary::fingerprintMismatch({"-- Configuring", "CMake Error at engine/cmake/JasperEngineLibrary.cmake:737 (message):",
                                                  "  Engine library fingerprint (R7) mismatch: compile definitions of jasperengine",
                                                  "  (JASPERENGINE_VOXEL).  This configure's inputs are in",
                                                  "  /tmp/build/enginelib/fingerprint.txt, the archive's in /x/lib/fingerprint.txt.", "",
                                                  "-- Configuring incomplete, errors occurred!"}),
              "fingerprint mismatch: compile definitions of jasperengine (JASPERENGINE_VOXEL)");
    EXPECT_EQ(EngineLibrary::fingerprintMismatch({"CMake Error at x.cmake:1 (message):",
                                                  "  JASPERENGINE_PREBUILT_ENGINE=/libs/a: no /libs/a/lib/fingerprint.txt (not an engine",
                                                  "  library archive of this configuration)"}),
              "the engine library does not fit this build: JASPERENGINE_PREBUILT_ENGINE=/libs/a: no /libs/a/lib/fingerprint.txt "
              "(not an engine library archive of this configuration)");
    EXPECT_EQ(EngineLibrary::fingerprintMismatch({"-- Configuring done", "CMake Error: other"}), "");

    // Compile Locally: chosen, so the one reason
    request = linuxRequest();
    request.mode = EngineLibraryMode::Local;
    expectOneReason(EngineLibrary::select(request, good), "Compile Locally chosen");
}

TEST(EngineLibrary, ABrokenToolchainRuleBlocksWithItsFix) {
    TestTempDir dir("enginelib");
    struct Case {
        const char* name;
        BuildPlatform platform;
        const char* arch;
        const char* backend;
        std::vector<toolchains::Probe> probes;
    };
    const std::vector<Case> cases = {
        {"NDK r28b", BuildPlatform::Android, "arm64-v8a", "gles3",
         {brokenProbe(toolchains::ANDROID_NDK, toolchains::Status::WrongVersion, "28.1.13356709", "Android NDK r28b found, r28c needed",
                      toolchains::Action::Install, "jasperengine-editor toolchains install android")}},
        {"emsdk 6.0.9", BuildPlatform::Web, "wasm32", "gles3",
         {brokenProbe(toolchains::EMSDK, toolchains::Status::WrongVersion, "6.0.9", "emsdk 6.0.9 found, 6.0.10 needed", toolchains::Action::Install,
                      "jasperengine-editor toolchains install emsdk")}},
        {"link.exe 14.43", BuildPlatform::Windows, "x64", "d3d11",
         {brokenProbe(toolchains::VISUAL_STUDIO, toolchains::Status::TooOld, "14.43.34808", "toolset 14.43 is older than 14.44",
                      toolchains::Action::UpdateVisualStudio, "jasperengine-editor toolchains install visual-studio")}},
        {"Xcode 26.0", BuildPlatform::IOS, "arm64", "metal",
         {brokenProbe(toolchains::XCODE, toolchains::Status::TooOld, "26.0", "Xcode 26.0 is older than 26.1.1", toolchains::Action::InstallXcode, "")}},
        {"Xcode 26.0 for macOS", BuildPlatform::MacOS, "universal", "metal",
         {brokenProbe(toolchains::XCODE, toolchains::Status::TooOld, "26.0", "Xcode 26.0 is older than 26.1.1", toolchains::Action::InstallXcode, ""),
          brokenProbe(toolchains::XCODE_CLT, toolchains::Status::Missing, "", "no Command Line Tools", toolchains::Action::InstallCommandLineTools,
                      "jasperengine-editor toolchains install xcode-clt")}},
        {"another Linux toolchain revision", BuildPlatform::Linux, "x64", "glcore",
         {brokenProbe(toolchains::LINUX_CLANG, toolchains::Status::WrongVersion, "r1", "Linux toolchain r1 found, r2 needed", toolchains::Action::Install,
                      "jasperengine-editor toolchains install linux-clang")}},
        {"the system GCC with the toolchain absent", BuildPlatform::Linux, "x64", "glcore",
         {brokenProbe(toolchains::LINUX_CLANG, toolchains::Status::Missing, "", "the Linux toolchain is not installed", toolchains::Action::Install,
                      "jasperengine-editor toolchains install linux-clang")}},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        EngineLibraryEnvironment environment = releaseEnvironment(dir.path());
        const std::string id = PlayerRuntimes::runtimeId(buildPlatformName(c.platform), c.arch, c.backend, false, "core");
        const std::string key = EngineLibrary::qualifiedId(id);
        environment.hashes.push_back({key.c_str(), "00", 1});
        environment.probe = probesOf(c.probes);
        EngineLibraryRequest request = linuxRequest();
        request.platform = c.platform;
        request.arch = c.arch;
        request.backend = c.backend;

        EngineLibrarySelection selection = EngineLibrary::select(request, environment);
        ASSERT_EQ(selection.use, EngineLibraryUse::Blocked) << selection.summary();
        EXPECT_TRUE(selection.reasons.empty());
        const toolchains::Probe& fixed = c.platform == BuildPlatform::MacOS ? c.probes.back() : c.probes.front();
        EXPECT_NE(selection.block.message.find(fixed.message), std::string::npos) << selection.block.message;
        EXPECT_EQ(selection.block.fixCommand, fixed.next);
        EXPECT_EQ(selection.block.fix, fixed.action);
        // the opt-in beside the fix (R5, D9)
        EXPECT_NE(selection.next().find("--engine-library local"), std::string::npos) << selection.next();
        EXPECT_NE(selection.summary().find("blocked ("), std::string::npos);

        // Compile Locally builds in each case
        request.mode = EngineLibraryMode::Local;
        EXPECT_EQ(EngineLibrary::select(request, environment).use, EngineLibraryUse::Local);
        // another reason in Auto: the shared tree builds anyway, nothing to install first
        request.mode = EngineLibraryMode::Auto;
        request.buildType = "Debug";
        selection = EngineLibrary::select(request, environment);
        EXPECT_EQ(selection.use, EngineLibraryUse::Local);
        EXPECT_EQ(selection.reasons.size(), 1u);
    }
}

TEST(EngineLibrary, MacOsLinksWithTheCommandLineToolsAlone) {
    TestTempDir dir("enginelib");
    EngineLibraryEnvironment environment = releaseEnvironment(dir.path());
    static const std::string key = EngineLibrary::qualifiedId("macos-universal-metal-release-core");
    environment.hashes.push_back({key.c_str(), "00", 1});
    environment.probe = probesOf({brokenProbe(toolchains::XCODE, toolchains::Status::Missing, "", "no Xcode", toolchains::Action::InstallXcode, ""),
                                  readyProbe(toolchains::XCODE_CLT)});
    EngineLibraryRequest request = linuxRequest();
    request.platform = BuildPlatform::MacOS;
    request.arch = "universal";
    request.backend = "metal";
    EXPECT_EQ(EngineLibrary::select(request, environment).use, EngineLibraryUse::Prebuilt);
}

TEST(EngineLibrary, VisualStudioBelowTheFloorOffersUpdateAndNoneOffersInstall) {
    // R21's message and buttons, from the toolchain probe of vswhere's instances
    TestTempDir dir("enginelib");
    EngineLibraryEnvironment environment = releaseEnvironment(dir.path());
    static const std::string key = EngineLibrary::qualifiedId("windows-x64-d3d11-release-core");
    environment.hashes.push_back({key.c_str(), "00", 1});
    EngineLibraryRequest request = linuxRequest();
    request.platform = BuildPlatform::Windows;
    request.backend = "d3d11";

    toolchains::vs::Instance old;
    old.installationPath = "C:/Program Files/Microsoft Visual Studio/2022/Community";
    old.installationVersion = "17.13.35931.197";
    old.displayName = "Visual Studio Community 2022";
    old.toolset = "14.43.34808";
    environment.probe = probesOf({toolchains::vs::check({old}, "14.44")});
    EngineLibrarySelection selection = EngineLibrary::select(request, environment);
    ASSERT_EQ(selection.use, EngineLibraryUse::Blocked) << selection.summary();
    EXPECT_EQ(selection.block.message.rfind("This C++ build needs Visual Studio 2022 17.14 or newer (found ", 0), 0u) << selection.block.message;
    EXPECT_NE(selection.block.message.find("17.13"), std::string::npos) << selection.block.message;
    EXPECT_EQ(selection.block.fix, toolchains::Action::UpdateVisualStudio);
    EXPECT_NE(selection.block.fixLabel.find("Update Visual Studio"), std::string::npos) << selection.block.fixLabel;

    environment.probe = probesOf({toolchains::vs::check({}, "14.44")});
    selection = EngineLibrary::select(request, environment);
    ASSERT_EQ(selection.use, EngineLibraryUse::Blocked);
    EXPECT_EQ(selection.block.fix, toolchains::Action::InstallVisualStudio);
    EXPECT_NE(selection.block.fixLabel.find("Install Visual Studio"), std::string::npos) << selection.block.fixLabel;

    // 14.44 itself links
    old.toolset = "14.44.35207";
    environment.probe = probesOf({toolchains::vs::check({old}, "14.44")});
    EXPECT_EQ(EngineLibrary::select(request, environment).use, EngineLibraryUse::Prebuilt);
}

TEST(EngineLibrary, PrebuiltListsEveryReason) {
    TestTempDir dir("enginelib");
    EngineLibraryEnvironment environment = releaseEnvironment(dir.path());
    environment.probe = probesOf({brokenProbe(toolchains::LINUX_CLANG, toolchains::Status::Missing, "", "the Linux toolchain is not installed",
                                              toolchains::Action::Install, "jasperengine-editor toolchains install linux-clang")});
    EngineLibraryRequest request = linuxRequest();
    request.mode = EngineLibraryMode::Prebuilt;
    request.buildType = "Debug";
    request.cxxStandard = 23;
    request.projectBuildCmake = true;
    const EngineLibrarySelection selection = EngineLibrary::select(request, environment);
    EXPECT_EQ(selection.use, EngineLibraryUse::Local);
    ASSERT_EQ(selection.reasons.size(), 4u) << selection.summary();
    EXPECT_NE(selection.reasons[0].find("ProjectBuild.cmake"), std::string::npos);
    EXPECT_NE(selection.reasons[1].find("Debug"), std::string::npos);
    EXPECT_NE(selection.reasons[2].find("C++23"), std::string::npos);
    EXPECT_NE(selection.reasons[3].find("the Linux toolchain is not installed"), std::string::npos) << selection.reasons[3];
}

// R12: a build that must link the archive (prebuilt) fails when configure refuses its fingerprint (R7), naming
// the reason, instead of compiling the engine; Auto falls back to the shared tree and says why (red before: the
// Desktop build fell back under prebuilt too, so the nightly's AC8 compile tests could pass by compiling)
TEST(EngineLibrary, AFingerprintRefusalFailsAForcedPrebuiltBuildAndFallsBackInAuto) {
    const std::string id = "linux-x64-glcore-release", reason = "fingerprint mismatch: this build has 'a' where the archive has 'b'";
    Exporter forced;
    ExporterTestAccess::refusePrebuiltEngine(forced, EngineLibraryMode::Prebuilt, id, reason);
    EXPECT_TRUE(forced.getProgress().failed);
    EXPECT_EQ(forced.getProgress().errorMessage, "the prebuilt engine library " + id + " was refused: " + reason);
    EXPECT_EQ(forced.getResult().engineLibrary, "prebuilt");
    EXPECT_EQ(forced.getResult().engineLibraryReasons, std::vector<std::string>{reason});
    EXPECT_TRUE(forced.getResult().fallbacks.empty());

    Exporter automatic;
    ExporterTestAccess::refusePrebuiltEngine(automatic, EngineLibraryMode::Auto, id, reason);
    EXPECT_FALSE(automatic.getProgress().failed) << automatic.getProgress().errorMessage;
    EXPECT_EQ(automatic.getResult().engineLibrary, "local");
    EXPECT_EQ(automatic.getResult().engineLibraryReasons, std::vector<std::string>{reason});
    ASSERT_EQ(automatic.getResult().fallbacks.size(), 1u);
    EXPECT_EQ(automatic.getResult().fallbacks[0].reason, reason);
}

TEST(EngineLibrary, AForcedPrebuiltBindsTheIosAppOnlyInAnExportForIos) {
    TestTempDir dir("enginelib");
    fs::create_directories(dir / "assets");
    fs::create_directories(dir / "libs");
    TestTempDir::write(dir / "project.yaml", "name: enginelib\nassetsDir: assets\n");
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir.path(), false));

    // a Linux source export (the nightly's MCP shards force prebuilt and bring no iOS archive): its iOS app compiles
    Exporter forLinux;
    EXPECT_TRUE(ExporterTestAccess::applyIosEngineLibrary(forLinux, &project, EngineLibraryMode::Prebuilt, {ShaderBackend::GLCore},
                                                          dir / "libs", dir / "xcode"))
        << forLinux.getProgress().errorMessage;
    EXPECT_FALSE(forLinux.getProgress().failed);
    EXPECT_EQ(forLinux.getResult().engineLibrary, "local");
    ASSERT_FALSE(forLinux.getResult().engineLibraryReasons.empty());
    EXPECT_NE(forLinux.getResult().engineLibraryReasons.front().find("no prebuilt engine library ios-arm64-metal-release"), std::string::npos)
        << forLinux.getResult().engineLibraryReasons.front();

    // an export for iOS still fails with the reasons (R12)
    Exporter forIos;
    EXPECT_FALSE(ExporterTestAccess::applyIosEngineLibrary(forIos, &project, EngineLibraryMode::Prebuilt, {ShaderBackend::MetalIOS},
                                                           dir / "libs", dir / "xcode"));
    EXPECT_TRUE(forIos.getProgress().failed);
    EXPECT_NE(forIos.getProgress().errorMessage.find("the iOS Xcode project cannot link a prebuilt engine library:\n  - no prebuilt engine "
                                                     "library ios-arm64-metal-release"),
              std::string::npos)
        << forIos.getProgress().errorMessage;
}

// ---------------------------------------------------------------- libs dir and the R17 flag

TEST(EngineLibrary, ALibsDirServesADevelopmentEditorOfItsVersion) {
    TestTempDir dir("enginelib");
    EngineLibraryEnvironment environment = releaseEnvironment(dir.path());
    environment.releaseEditor = false;
    environment.hashes.clear();
    environment.editorVersion = "v1.2.3-4-gabcdef0";
    environment.libsDir = dir / "libs";
    writeInstalled(environment.libsDir / "linux-x64-glcore-release", libraryInfo("linux-x64-glcore-release", "nightly-20261128", "x"));

    // another version is not taken...
    EngineLibrarySelection selection = EngineLibrary::select(linuxRequest(), environment);
    expectOneReason(selection, "no prebuilt engine library linux-x64-glcore-release-core in ");
    // ...unless CI's flag lifts the lock (R17)
    environment.anyVersion = true;
    selection = EngineLibrary::select(linuxRequest(), environment);
    ASSERT_EQ(selection.use, EngineLibraryUse::Prebuilt) << selection.summary();
    EXPECT_EQ(selection.id, "linux-x64-glcore-release");
    EXPECT_EQ(selection.dir, environment.libsDir / "linux-x64-glcore-release");

    // an archive of its own version in the libs dir is installed before the build
    environment.anyVersion = false;
    const std::string bytes = "objects";
    writeLibraryArchive(environment.libsDir / EngineLibrary::archiveName("linux-x64-glcore-release-ui", environment.editorVersion),
                        libraryInfo("linux-x64-glcore-release-ui", environment.editorVersion, bytes), bytes);
    selection = EngineLibrary::select(linuxRequest({"htmlui"}), environment);
    ASSERT_EQ(selection.use, EngineLibraryUse::Prebuilt) << selection.summary();
    EXPECT_EQ(selection.id, "linux-x64-glcore-release-ui");
    EXPECT_FALSE(selection.archive.empty());
    EXPECT_FALSE(selection.installed());
}

TEST(EngineLibrary, AReleaseEditorIgnoresTheAnyVersionFlag) {
    const char* previous = std::getenv(EngineLibrary::ANY_VERSION_VARIABLE);
    const std::string kept = previous ? previous : "";
    setEngineLibraryVariable(EngineLibrary::ANY_VERSION_VARIABLE, "1");
    EXPECT_FALSE(EngineLibrary::anyVersionAllowed(true));
    EXPECT_TRUE(EngineLibrary::anyVersionAllowed(false));
    setEngineLibraryVariable(EngineLibrary::ANY_VERSION_VARIABLE, nullptr);
    EXPECT_FALSE(EngineLibrary::anyVersionAllowed(false));
    setEngineLibraryVariable(EngineLibrary::ANY_VERSION_VARIABLE, previous ? kept.c_str() : nullptr);
}

// ---------------------------------------------------------------- install (R3)

TEST(EngineLibrary, TheReleasesArchiveInstallsAtomicallyAndIsFound) {
    TestTempDir dir("enginelib");
    const std::string bytes = "ThinLTO objects";
    const EngineLibraryInfo info = libraryInfo("linux-x64-glcore-release", PlayerRuntimes::editorVersion(), bytes);
    const fs::path archive = writeLibraryArchive(dir / "good.zip", info, bytes);
    std::string sha;
    ASSERT_TRUE(sha256File(archive, sha));
    const std::string key = EngineLibrary::qualifiedId(info.id);
    const std::vector<PlayerArchiveHash> table = {{key.c_str(), sha.c_str(), fs::file_size(archive)}};
    std::string installed, error;
    std::vector<std::string> warnings;
    ASSERT_TRUE(EngineLibrary::install(archive, dir / "root", installed, warnings, error, &table)) << error;
    EXPECT_EQ(installed, info.id);
    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(TestTempDir::read(dir / "root" / info.id / "lib" / "libjasperengine.a"), bytes);

    EngineLibraryEnvironment environment;
    environment.editorVersion = PlayerRuntimes::editorVersion();
    environment.installRoot = dir / "root";
    ASSERT_TRUE(EngineLibrary::find(info.id, environment).has_value());
    EXPECT_TRUE(EngineLibrary::remove(info.id, dir / "root", error)) << error;
    EXPECT_FALSE(EngineLibrary::find(info.id, environment).has_value());
}

TEST(EngineLibrary, RefusesAnotherArchiveADamagedOneAndEscapingEntries) {
    TestTempDir dir("enginelib");
    const std::string bytes = "objects";
    const EngineLibraryInfo info = libraryInfo("linux-x64-glcore-release", PlayerRuntimes::editorVersion(), bytes);
    const fs::path good = writeLibraryArchive(dir / "good.zip", info, bytes);
    std::string sha;
    ASSERT_TRUE(sha256File(good, sha));
    const std::string key = EngineLibrary::qualifiedId(info.id);
    const std::vector<PlayerArchiveHash> table = {{key.c_str(), sha.c_str(), fs::file_size(good)}};
    std::string installed, error;
    std::vector<std::string> warnings;

    // a sha256 that is not the release's
    const fs::path other = writeLibraryArchive(dir / "other.zip", info, bytes, "extra.txt", "x");
    EXPECT_FALSE(EngineLibrary::install(other, dir / "root", installed, warnings, error, &table));
    EXPECT_NE(error.find("not the release's archive"), std::string::npos) << error;

    // a development editor (no table) checks every file against the archive's own record
    const std::vector<PlayerArchiveHash> none;
    const fs::path damaged = writeLibraryArchive(dir / "damaged.zip", info, "other bytes");
    EXPECT_FALSE(EngineLibrary::install(damaged, dir / "root", installed, warnings, error, &none));
    EXPECT_NE(error.find("does not match"), std::string::npos) << error;
    EXPECT_FALSE(warnings.empty());

    // an entry outside the archive's folder
    const fs::path escaping = writeLibraryArchive(dir / "escape.zip", info, bytes, "../outside.txt", "x");
    EXPECT_FALSE(EngineLibrary::install(escaping, dir / "root", installed, warnings, error, &none));
    EXPECT_FALSE(fs::exists(dir / "outside.txt"));

    // a newer schema names the editor that reads it
    EngineLibraryInfo newer = info;
    const fs::path future = dir / "future.zip";
    {
        ZipWriter zip;
        std::string json = newer.toJson();
        json.replace(json.find("\"schemaVersion\": 1"), 18, "\"schemaVersion\": 2");
        ASSERT_TRUE(zip.open(future, error)) << error;
        ASSERT_TRUE(zip.add("enginelib-info.json", json.data(), json.size(), false, error)) << error;
        ASSERT_TRUE(zip.finish(error)) << error;
    }
    EXPECT_FALSE(EngineLibrary::install(future, dir / "root", installed, warnings, error, &none));
    EXPECT_NE(error.find("schema 2"), std::string::npos) << error;
    EXPECT_NE(error.find(PlayerRuntimes::editorVersion()), std::string::npos) << error;

    // nothing half-installed
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir / "root", ec)) ADD_FAILURE() << "left behind: " << entry.path();
}

// ---------------------------------------------------------------- the project's setting (R11, R15) and the key (D7)

TEST(EngineLibrary, TheProjectSettingIsOptionalAndUndoable) {
    TestTempDir dir("enginelib");
    const fs::path root = dir.path();
    fs::create_directories(root / "assets");
    TestTempDir::write(root / "project.yaml", "name: enginelib\nassetsDir: assets\n");
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(root, false));
    EXPECT_EQ(project.getEngineLibrary(), "auto");

    auto* command = new ProjectSettingsValuesCmd(&project, {{"player.engine_library", "local"}}, "Set Engine Library");
    command->setNoMerge();
    ASSERT_TRUE(project.getProjectCommandHistory()->addCommand(command));
    EXPECT_EQ(project.getEngineLibrary(), "local");
    EXPECT_NE(engineLibraryReadText(root / "project.yaml").find("engineLibrary: local"), std::string::npos);
    ASSERT_TRUE(project.getProjectCommandHistory()->undo());
    EXPECT_EQ(project.getEngineLibrary(), "auto");
    // auto, the default, is not written: an old project.yaml stays as it was
    EXPECT_EQ(engineLibraryReadText(root / "project.yaml").find("engineLibrary"), std::string::npos);
    ProjectSettingsValuesCmd wrong(&project, {{"player.engine_library", "fast"}}, "Set Engine Library");
    EXPECT_FALSE(wrong.execute());

    // what is saved loads back
    TestTempDir::write(root / "project.yaml", "name: enginelib\nassetsDir: assets\nbuild:\n  engineLibrary: prebuilt\n");
    Project reloaded;
    reloaded.setSkipProjectLock(true);
    ASSERT_TRUE(reloaded.loadProject(root, false));
    EXPECT_EQ(reloaded.getEngineLibrary(), "prebuilt");
}

TEST(EngineLibrary, TheSharedTreeKeyHoldsTheModules) {
    TestTempDir dir("enginelib");
    fs::create_directories(dir / "assets");
    TestTempDir::write(dir / "project.yaml", "name: enginelib\nassetsDir: assets\n");
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir.path(), false));
    Exporter a, b, c;
    const fs::path withVoxel = ExporterTestAccess::sharedBuildCacheDir(a, &project, {"physics3d", "voxel"});
    const fs::path without = ExporterTestAccess::sharedBuildCacheDir(b, &project, {"physics3d"});
    EXPECT_NE(withVoxel, without);
    EXPECT_EQ(ExporterTestAccess::sharedBuildCacheDir(c, &project, {"physics3d"}), without);
}

// ---------------------------------------------------------------- R9: the iOS Xcode project on the archive

namespace {

    std::string xcodeTemplate() {
        std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "engine/workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj", std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    // the object of a native target, by name
    std::string xcodeTargetText(const std::string& pbx, const std::string& name) {
        const size_t at = pbx.find("\t\t\tname = " + name + ";\n", pbx.find("/* Begin PBXNativeTarget section */"));
        if (at == std::string::npos) return "";
        // the object's first line: indented by two tabs, its fields by three
        size_t objectStart = pbx.rfind("\n\t\t", at);
        while (objectStart != std::string::npos && pbx[objectStart + 3] == '\t') objectStart = pbx.rfind("\n\t\t", objectStart - 1);
        return pbx.substr(objectStart, pbx.find("\n\t\t};\n", at) - objectStart);
    }

    // a phase's object, by the id the target lists first of that kind
    std::string xcodePhaseText(const std::string& pbx, const std::string& target, const std::string& isa) {
        size_t line = target.find("buildPhases = (");
        const size_t listEnd = target.find(");", line);
        for (line = target.find('\n', line) + 1; line < listEnd; line = target.find('\n', line) + 1) {
            const size_t idStart = target.find_first_not_of(" \t", line);
            const std::string id = target.substr(idStart, 24);
            const size_t object = pbx.find("\n\t\t" + id + " ");
            if (object == std::string::npos) continue;
            const std::string text = pbx.substr(object, pbx.find("\n\t\t};\n", object) - object);
            if (text.find("isa = " + isa + ";") != std::string::npos) return text;
        }
        return "";
    }

    size_t xcodeCount(const std::string& text, const std::string& needle) {
        size_t count = 0;
        for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) count++;
        return count;
    }

}

TEST(EngineLibrary, TheIosXcodeProjectLinksTheXcframeworkInItsPrebuiltMode) {
    std::string pbx = xcodeTemplate();
    ASSERT_FALSE(pbx.empty());
    const std::string macBefore = xcodeTargetText(pbx, "\"JasperEngine macOS\"");
    const std::string appBefore = xcodeTargetText(pbx, "\"JasperEngine iOS\"");
    ASSERT_FALSE(appBefore.empty());
    // today's mode: the app builds jasperengine-ios and links it
    EXPECT_NE(xcodePhaseText(pbx, appBefore, "PBXFrameworksBuildPhase").find("libjasperengine-ios.a in Frameworks"), std::string::npos);

    Exporter::XcodeEngineLibrary library;
    library.framework = "ios/JasperEngine.xcframework";
    library.perGameUnits = {"core/pool/ShaderPool.cpp", "core/shader/ShaderVariantCompiler.cpp", "platform/apple/ios/main.m"};
    library.definitions = {"JASPERENGINE_APPLE", "JASPERENGINE_PHYSICS_3D", "JASPERENGINE_TITLE_ART=1", "SOKOL_METAL"};
    library.includes = {"core", "libs/rmlui/Include", ""};
    library.xcodeFloor = "26.1.1";
    std::string error;
    ASSERT_TRUE(Exporter::applyXcodeEngineLibrary(pbx, library, error)) << error;

    const std::string app = xcodeTargetText(pbx, "\"JasperEngine iOS\"");
    // no jasperengine-ios to build: the archive is it
    EXPECT_EQ(app.find("PBXTargetDependency"), std::string::npos) << app;
    const std::string frameworks = xcodePhaseText(pbx, app, "PBXFrameworksBuildPhase");
    EXPECT_EQ(frameworks.find("libjasperengine-ios.a"), std::string::npos) << frameworks;
    EXPECT_NE(frameworks.find("JasperEngine.xcframework in Frameworks"), std::string::npos) << frameworks;
    EXPECT_NE(pbx.find("lastKnownFileType = wrapper.xcframework; name = JasperEngine.xcframework; path = ios/JasperEngine.xcframework; "
                       "sourceTree = SOURCE_ROOT;"), std::string::npos);
    // the per-game units compile in the app, each once (main.m is the app's already)
    const std::string sources = xcodePhaseText(pbx, app, "PBXSourcesBuildPhase");
    EXPECT_EQ(xcodeCount(sources, "/* ShaderPool.cpp in Sources */"), 1u) << sources;
    EXPECT_EQ(xcodeCount(sources, "/* ShaderVariantCompiler.cpp in Sources */"), 1u) << sources;
    EXPECT_EQ(xcodeCount(sources, "/* main.m in Sources */"), 1u) << sources;
    EXPECT_NE(pbx.find("path = ../../core/pool/ShaderPool.cpp; sourceTree = SOURCE_ROOT;"), std::string::npos);
    // the archive's definitions are the app's (the template's module switches are not), its include directories join
    const size_t settings = pbx.find("INFOPLIST_FILE = ios/Info.plist;");
    const size_t configurationStart = pbx.rfind("buildSettings = {", settings);
    const std::string configuration = pbx.substr(configurationStart, pbx.find("\t\t\t};", settings) - configurationStart);
    EXPECT_NE(configuration.find("\"JASPERENGINE_TITLE_ART=1\","), std::string::npos) << configuration;
    EXPECT_NE(configuration.find("SOKOL_METAL,"), std::string::npos) << configuration;
    EXPECT_EQ(configuration.find("JASPERENGINE_RUNTIME_SHADERS"), std::string::npos) << configuration;
    EXPECT_NE(configuration.find("\"$(SRCROOT)/../../libs/rmlui/Include\","), std::string::npos) << configuration;
    EXPECT_NE(configuration.find("\"$(SRCROOT)/../..\","), std::string::npos) << configuration;
    // an Xcode below the archive's floor stops the build first
    EXPECT_NE(app.find("Check the Xcode of the prebuilt engine library */,\n\t\t\t\t"), std::string::npos) << app;
    EXPECT_LT(app.find("Check the Xcode of the prebuilt engine library"), app.find("/* Sources */"));
    EXPECT_NE(pbx.find("XCODE_VERSION_ACTUAL:-0}\\\" -lt 2611 ]"), std::string::npos);
    // the macOS app is as it was
    EXPECT_EQ(xcodeTargetText(pbx, "\"JasperEngine macOS\""), macBefore);
    // every object the edit names exists once
    // (the template's own reference to ShaderPool.cpp stays: jasperengine-ios compiles it)
    for (const char* name : {"/* JasperEngine.xcframework */ = {", "name = ShaderPool.cpp; path = ../../core/pool/ShaderPool.cpp;",
                             "/* Check the Xcode of the prebuilt engine library */ = {"})
        EXPECT_EQ(xcodeCount(pbx, name), 1u) << name;

    // a template without what it edits is refused, naming it
    std::string broken = xcodeTemplate();
    const size_t link = broken.find("libjasperengine-ios.a in Frameworks */,");
    broken.erase(broken.rfind('\n', link) + 1, broken.find('\n', link) - broken.rfind('\n', link));
    EXPECT_FALSE(Exporter::applyXcodeEngineLibrary(broken, library, error));
    EXPECT_NE(error.find("libjasperengine-ios.a"), std::string::npos) << error;
}

TEST(EngineLibrary, TheArchivesCompileInputsComeFromItsFingerprint) {
    std::vector<std::string> definitions, includes;
    Exporter::readEngineLibraryCompileInputs("toolchain AppleClang 17.0.0\nformat 1\ncxx-define JASPERENGINE_APPLE\n"
                                             "cxx-define JASPERENGINE_VOXEL=1\r\ncxx-include engine:core\ncxx-include build:generated\n"
                                             "cxx-include engine:\ncxx-include external:/usr/include\nc-define LUA_COMPAT\n"
                                             "file core/Engine.h 00ff\n", definitions, includes);
    EXPECT_EQ(definitions, (std::vector<std::string>{"JASPERENGINE_APPLE", "JASPERENGINE_VOXEL=1"}));
    EXPECT_EQ(includes, (std::vector<std::string>{"core", ""}));
}

}

