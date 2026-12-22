// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The engine API snapshot a project opens with (#503): the second sync of unchanged files reads
// none of them; a changed source, a copy edited by hand or a missing manifest is read again, and
// only changed contents are written.

#include "SymlinkSupport.h"
#include "util/EngineApiSync.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace EngineApiSyncTest_cpp {

namespace fs = std::filesystem;
namespace engineapi = jasperengine::editor::engineapi;

namespace {

    void writeText(const fs::path& path, const std::string& text) {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
    }

    std::string readText(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    class EngineApiSync : public ::testing::Test {
    protected:
        fs::path root;
        fs::path source;
        fs::path dest;
        fs::path manifest;

        void SetUp() override {
            root = fs::temp_directory_path() / ("jasper-engine-api-sync-" + std::to_string(JASPER_TEST_GETPID()));
            fs::remove_all(root);
            source = root / "engine";
            dest = root / "project" / "engine-api";
            manifest = root / "project" / "engine-api.sync";
            writeText(source / "core" / "Engine.h", "// engine\n");
            writeText(source / "core" / "Scene.h", "// scene\n");
            writeText(source / "shaders" / "mesh.glsl", "// glsl\n");
            writeText(source / "core" / "Engine.cpp", "// not API\n");
            writeText(source / "Apple.framework" / "Inner.h", "// skipped bundle\n");
        }
        void TearDown() override {
            std::error_code ec;
            fs::remove_all(root, ec);
        }

        engineapi::SyncStats run() {
            return engineapi::sync(source, dest, manifest,
                                   [](const fs::path& dir) { return dir.extension() == ".framework"; },
                                   [](const fs::path& relative) { return relative.extension() != ".cpp"; }, {});
        }
    };

}

TEST_F(EngineApiSync, CopiesTheWantedFilesOnce) {
    const engineapi::SyncStats first = run();
    EXPECT_EQ(first.read, 3);
    EXPECT_EQ(first.updated, 3);
    EXPECT_EQ(readText(dest / "core" / "Scene.h"), "// scene\n");
    EXPECT_FALSE(fs::exists(dest / "core" / "Engine.cpp"));
    EXPECT_FALSE(fs::exists(dest / "Apple.framework"));

    // reopened, nothing changed: no file is read
    const engineapi::SyncStats second = run();
    EXPECT_EQ(second.read, 0);
    EXPECT_EQ(second.skipped, 3);
    EXPECT_EQ(second.updated, 0);
}

TEST_F(EngineApiSync, ReadsWhatChangedOnEitherSide) {
    run();
    // a newer editor's header, and a copy someone edited
    writeText(source / "core" / "Engine.h", "// engine, newer and longer\n");
    const auto copy = dest / "core" / "Scene.h";
    const auto stamp = fs::last_write_time(copy);
    writeText(copy, "// Scene\n");
    fs::last_write_time(copy, stamp - std::chrono::seconds(2));
    const engineapi::SyncStats stats = run();
    EXPECT_EQ(stats.read, 2);
    EXPECT_EQ(stats.updated, 2);
    EXPECT_EQ(stats.skipped, 1);
    EXPECT_EQ(readText(dest / "core" / "Engine.h"), "// engine, newer and longer\n");
    EXPECT_EQ(readText(dest / "core" / "Scene.h"), "// scene\n");
}

TEST_F(EngineApiSync, WithoutTheManifestEveryFileIsReadAndNoneRewritten) {
    run();
    const auto stamp = fs::last_write_time(dest / "core" / "Engine.h");
    fs::remove(manifest);
    const engineapi::SyncStats stats = run();
    EXPECT_EQ(stats.read, 3);
    EXPECT_EQ(stats.updated, 0);
    // the same contents: the copy keeps its time, so a game's C++ does not rebuild
    // compared as counts: gtest printing a time_point needs std::format, missing at the macOS deployment target
    EXPECT_EQ(static_cast<long long>(fs::last_write_time(dest / "core" / "Engine.h").time_since_epoch().count()),
              static_cast<long long>(stamp.time_since_epoch().count()));
}

}  // namespace EngineApiSyncTest_cpp
