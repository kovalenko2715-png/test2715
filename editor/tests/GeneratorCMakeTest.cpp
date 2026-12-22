// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The project CMakeLists.txt the editor generates (Play's plugin build and a standalone build of
// the project against the editor's engine library; docs/superpowers/specs/
// 2026-11-04-build-toolchain-design.md 6.2, 6.5, 6.7): the window title reaches the compiler as
// escaped bytes, and the engine library's ABI macros hold whatever JASPERENGINE_LIB_DIR says.

#include <gtest/gtest.h>

#include "Generator.h"
#include "support/TestTempDir.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace GeneratorCMakeTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;
namespace fs = std::filesystem;

namespace {

    std::string generatorCMakeRead(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    // the CMakeLists.txt a configure writes for a project with this window title
    std::string generatedCMake(const std::string& name, const std::string& title) {
        TestTempDir dir("generator-cmake-" + name);
        const fs::path project = dir.path();
        fs::create_directories(project / ".jasperengine" / "generated");
        WindowSettings window;
        window.title = title;
        Generator generator;
        generator.configure("test", {}, project, project / ".jasperengine", project / "assets", project / "lua", {}, 20, true, window);
        return generatorCMakeRead(project / "CMakeLists.txt");
    }

    // the text of the CMake block that starts at `opening` (an if(...) line), to its endif()
    std::string generatorCMakeBlockAt(const std::string& text, size_t opening) {
        int depth = 0;
        size_t pos = opening;
        while (pos < text.size()) {
            const size_t end = text.find('\n', pos);
            const std::string line = text.substr(pos, end - pos);
            const size_t first = line.find_first_not_of(' ');
            if (first != std::string::npos && line.compare(first, 3, "if(") == 0) depth++;
            if (first != std::string::npos && line.compare(first, 6, "endif(") == 0 && --depth == 0) {
                return text.substr(opening, end - opening);
            }
            if (end == std::string::npos) break;
            pos = end + 1;
        }
        return text.substr(opening);
    }

}

TEST(GeneratorCMake, TitleIsCarriedAsEscapedBytes) {
    const std::string cmake = generatedCMake("title", "A; B #2");
    // ; and # never reach a command line: CMake splits a definition at ; and drops one holding #
    EXPECT_NE(cmake.find("-DJASPERENGINE_WINDOW_TITLE=\\\"A\\\\073 B \\\\0432\\\""), std::string::npos) << cmake;
    EXPECT_EQ(cmake.find("A; B"), std::string::npos) << cmake;
}

TEST(GeneratorCMake, AbiMacrosWhateverTheLibraryDirectory) {
    const std::string cmake = generatedCMake("abi", "Game");
    const size_t macros = cmake.find("add_compile_definitions(JASPERENGINE_SHARED JASPERENGINE_EDITOR)");
    ASSERT_NE(macros, std::string::npos) << cmake;
    // not inside the plugin-only block nor the default-library-directory block
    for (const char* opening : {"if(JASPERENGINE_EDITOR_PLUGIN)\n", "if(NOT DEFINED JASPERENGINE_LIB_DIR"}) {
        const size_t at = cmake.find(opening);
        ASSERT_NE(at, std::string::npos) << opening;
        EXPECT_EQ(generatorCMakeBlockAt(cmake, at).find("JASPERENGINE_SHARED"), std::string::npos) << generatorCMakeBlockAt(cmake, at);
    }
    // a static engine library (other layouts) is refused at configure; MinGW's import library is not static
    EXPECT_NE(cmake.find("is not an editor engine library"), std::string::npos) << cmake;
    EXPECT_NE(cmake.find("\\\\.dll\\\\.a$"), std::string::npos) << cmake;
}

// The C++ script entry points are exported from the Play library only (the editor finds them by
// name): a game's executable has no export its loader needs (engine/platform/release-exports.txt has
// no windows line), and a release build that exported them failed its symbol check (content bundles R60)
TEST(GeneratorCMake, ScriptEntryPointsAreExportedOnlyFromThePlayLibrary) {
    TestTempDir dir("generator-cmake-script-exports");
    const fs::path project = dir.path();
    fs::create_directories(project / ".jasperengine" / "generated");
    Generator generator;
    generator.configure("test", {}, project, project / ".jasperengine", project / "assets", project / "lua", {}, 20, true, WindowSettings());
    const std::string source = generatorCMakeRead(project / ".jasperengine" / "scene_scripts.cpp");
    ASSERT_NE(source.find("PROJECT_API initScripts("), std::string::npos) << source;

    const size_t exported = source.find("#define PROJECT_API __declspec(dllexport)");
    ASSERT_NE(exported, std::string::npos) << source;
    EXPECT_EQ(source.find("__declspec(dllexport)", exported + 1 + std::string("#define PROJECT_API ").size()), std::string::npos)
        << "one definition exports";
    const size_t condition = source.rfind("#if ", exported);
    ASSERT_NE(condition, std::string::npos);
    const std::string line = source.substr(condition, source.find('\n', condition) - condition);
    EXPECT_EQ(line, "#if defined(_MSC_VER) && defined(JASPERENGINE_EDITOR_PLUGIN)");
    // and the Play library's build is the one that defines it
    const std::string cmake = generatorCMakeRead(project / "CMakeLists.txt");
    EXPECT_NE(cmake.find("if(JASPERENGINE_EDITOR_PLUGIN)\n    add_compile_definitions(JASPERENGINE_EDITOR_PLUGIN)\nendif()"), std::string::npos);
}

TEST(GeneratorCMake, PhysicsLibrariesImportedFromTheEngineLibrary) {
    const std::string cmake = generatedCMake("physics", "Game");
    const size_t at = cmake.find("add_compile_definitions(JASPERENGINE_PHYSICS_2D JASPERENGINE_PHYSICS_3D");
    ASSERT_NE(at, std::string::npos) << cmake;
    const std::string line = cmake.substr(at, cmake.find('\n', at) - at);
    // the editor's engine library carries and exports Jolt (and Box2D: BOX2D_DLL on MSVC builds)
    EXPECT_NE(line.find("JPH_SHARED_LIBRARY"), std::string::npos) << line;
#if defined(_MSC_VER)
    EXPECT_NE(line.find("BOX2D_DLL"), std::string::npos) << line;
#endif
}

// clangd reads the scripts with the macros they build with: Jolt's layouts and linkage follow them
TEST(GeneratorCMake, ClangdFlagsCarryThePhysicsMacros) {
    TestTempDir dir("generator-clangd");
    const fs::path project = dir.path();
    TestTempDir::write(project / "scripts" / "Mover.cpp", "int mover() { return 0; }\n");
    Generator::writeEditorTooling(project, project / ".jasperengine", 20, {});
    const std::string database = generatorCMakeRead(project / ".jasperengine" / "clangd" / "compile_commands.json");
    ASSERT_NE(database.find("Mover.cpp"), std::string::npos) << database;
    EXPECT_NE(database.find("-DJPH_SHARED_LIBRARY"), std::string::npos) << database;
    EXPECT_NE(database.find("-DJPH_OBJECT_LAYER_BITS="), std::string::npos) << database;
}

// a .luarc.json the project already has gets the engine's Lua API merged in: on Windows the merge
// was never written while the file it had read stayed open
TEST(GeneratorCMake, ExistingLuaRcGetsTheEngineLuaApi) {
    TestTempDir dir("generator-luarc");
    const fs::path project = dir.path();
    TestTempDir::write(project / ".luarc.json", "{\"runtime.version\": \"Lua 5.4\"}\n");
    Generator::writeEditorTooling(project, project / ".jasperengine", 20, {});
    const std::string luarc = generatorCMakeRead(project / ".luarc.json");
    EXPECT_NE(luarc.find(".jasperengine/engine-api/lua\""), std::string::npos) << luarc;
}

// red before platform-build: Visual Studio builds ran MSBuild's /m:<jobs> over projects whose cl
// each took /MP<jobs>, up to jobs x jobs compilers (build-toolchain spec, deviation 9)
TEST(GeneratorCMake, VisualStudioBuildsOneProjectAtATime) {
    TestTempDir dir("generator-cmake-jobs");
    EXPECT_EQ(Generator::buildStepParallelJobs(dir.path(), 12), 12u) << "not configured yet: CMake's own choice";
    TestTempDir::write(dir / "CMakeCache.txt", "CMAKE_BUILD_TYPE:STRING=Release\nCMAKE_GENERATOR:INTERNAL=Visual Studio 17 2022\n");
    EXPECT_EQ(Generator::buildStepParallelJobs(dir.path(), 12), 1u);
    for (const char* generator : {"Ninja", "Ninja Multi-Config", "Unix Makefiles", "MinGW Makefiles", "Xcode"}) {
        TestTempDir::write(dir / "CMakeCache.txt", std::string("CMAKE_GENERATOR:INTERNAL=") + generator + "\n");
        EXPECT_EQ(Generator::buildStepParallelJobs(dir.path(), 12), 12u) << generator;
    }
}

// Parallel Jobs "automatic" is what the memory holds, as CI's tools/ci/build_jobs.py: all cores OOM-killed 8 compiles on
// a 16 GB machine. Memory as the kernel reports it (a 16 GB machine: 15.6 GiB)
TEST(GeneratorCMake, AutomaticJobsAreWhatTheMemoryHolds) {
    struct Row { unsigned cores; unsigned long long memoryMiB; bool unity; unsigned jobs; const char* machine; };
    const Row rows[] = {
        {24, 96256, false, 24, "the owner's PC, 24 threads / 94 GiB: the cores"},
        {8, 15974, false, 6, "a laptop or a CI runner, 8 threads / 16 GB: 16 / 2.5"},
        {4, 3891, false, 1, "4 threads / 4 GB: one compile"},
        {64, 32051, false, 12, "64 threads / 32 GB: 31 / 2.5"},
        {8, 15974, true, 4, "a unity build, 16 GB: 16 / 4"},
        // a half GiB goes to the even neighbour, as Python's round() in tools/ci/build_jobs.py
        {2, 4608, false, 1, "4.5 GiB rounds down to 4: 4 / 2.5"},
        {6, 14848, false, 5, "14.5 GiB rounds down to 14: 14 / 2.5"},
        {4, 5632, false, 2, "5.5 GiB rounds up to 6: 6 / 2.5"},
        {8, 0, false, 8, "memory unknown: the cores"},
        {0, 15974, false, 1, "cores unknown: one"},
    };
    for (const Row& row : rows) {
        EXPECT_EQ(Generator::automaticParallelBuildJobs(row.cores, row.memoryMiB, row.unity), row.jobs) << row.machine;
    }
    // a number the user chose is never lowered for memory: the cap stays 4 a logical CPU
    const unsigned long long cores = std::max(std::thread::hardware_concurrency(), 1u);
    EXPECT_EQ(Generator::getMaxParallelBuildJobs(), std::min(cores * 4, 65536ULL));
}

}  // namespace GeneratorCMakeTest_cpp
