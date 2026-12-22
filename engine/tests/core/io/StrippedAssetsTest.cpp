// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A Development Build's left-out assets (docs/specs/S98-editor-tooling-gaps.md REQ-10): a file on
// the manifest's list that does not open logs which setting left it out, once, instead of only a
// plain "not found"; one not on the list logs nothing more. The editor's Check Build Content in Play
// (docs/specs/scene-check-presets-build-content.md R12-R14, AC12): a checker hears the first load of
// each left-out path made inside a GameScope, and nothing without a checker or outside the scope.

#include <gtest/gtest.h>

#include "LogCapture.h"
#include "TestSystem.h"

#include "io/File.h"
#include "io/FileData.h"
#include "io/StrippedAssets.h"
#include "player/ContentManifest.h"
#include "player/GameRunner.h"
#include "player/PlayerConfig.h"
#include "serialization/CookedScene.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace StrippedAssetsTest_cpp {

using namespace jasperengine;

namespace {

    struct StrippedListScope {
        explicit StrippedListScope(std::map<std::string, std::string> paths) { StrippedAssets::set(std::move(paths)); }
        ~StrippedListScope() { StrippedAssets::set({}); }
    };

}

TEST(StrippedAssets, AMissingStrippedFileNamesTheSettingOnce) {
    StrippedListScope list({{"stripping-test/b.png", "unreferenced"}, {"stripping-test/dev.png", "excluded: assets/dev/**"}});
    test::LogCapture log;
    File file;
    EXPECT_EQ(file.open("stripping-test/b.png"), (unsigned int)FileErrors::FILE_NOT_FOUND);
    EXPECT_EQ(file.open("asset://stripping-test/b.png"), (unsigned int)FileErrors::FILE_NOT_FOUND);
    EXPECT_EQ(log.count(D_LOG_WARN, "stripping-test/b.png was stripped from the build (Asset Stripping: Referenced Only): add it to Always Include"), 1u);
    EXPECT_EQ(file.open("stripping-test/dev.png"), (unsigned int)FileErrors::FILE_NOT_FOUND);
    EXPECT_EQ(log.count(D_LOG_WARN, "stripping-test/dev.png was left out of the build (Exclude From Build: assets/dev/**)"), 1u);
    EXPECT_EQ(file.open("stripping-test/other.png"), (unsigned int)FileErrors::FILE_NOT_FOUND);
    EXPECT_EQ(log.count(D_LOG_WARN, "other.png"), 0u);
}

TEST(StrippedAssets, WithoutAListNothingIsExplained) {
    StrippedAssets::set({});
    EXPECT_TRUE(StrippedAssets::empty());
    EXPECT_FALSE(StrippedAssets::explainMissing("stripping-test/b.png"));
}

// A Compile build reads game.json through player::readGameConfig (its generated main.cpp): the
// content-manifest.json beside it gives the list, as the prebuilt player's own check does
TEST(StrippedAssets, ACompileBuildReadsTheListBesideItsGameJson) {
    StrippedAssets::set({});
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "jasper-stripped-compile-test";
    std::filesystem::create_directories(dir);
    {
        std::ofstream(dir / "game.json") << player::PlayerConfig().toJson().dump(2);
        player::ContentManifest manifest;
        manifest.engineVersion = "v1.0.0";
        manifest.contentFormatVersion = cook::contentFormatVersion();
        manifest.method = "compile";
        manifest.stripped["stripping-test/b.png"] = "unreferenced";
        std::ofstream(dir / "content-manifest.json") << manifest.toJson().dump(2);
    }
    player::PlayerConfig game;
    std::string error;
    EXPECT_TRUE(player::readGameConfig(dir.generic_string() + "/", game, error)) << error;
    EXPECT_FALSE(StrippedAssets::empty());
    EXPECT_TRUE(StrippedAssets::explainMissing("stripping-test/b.png"));
    StrippedAssets::set({});
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

namespace {

    // left out: everything under "left/", with the reason "unreferenced"
    struct RecordingChecker : StrippedAssets::Checker {
        std::vector<std::pair<std::string, std::string>> heard;
        std::string reason(const std::string& assetPath) const override {
            return assetPath.rfind("left/", 0) == 0 ? "unreferenced" : "";
        }
        void leftOut(const std::string& assetPath, const std::string& why) override { heard.emplace_back(assetPath, why); }
    };

    struct CheckScope {
        std::shared_ptr<RecordingChecker> checker = std::make_shared<RecordingChecker>();
        CheckScope() { StrippedAssets::setCheck(checker); }
        ~CheckScope() { StrippedAssets::setCheck(nullptr); }
    };

    // an asset root of its own with left/a.png and kept/b.png
    struct AssetRootScope {
        std::filesystem::path root = std::filesystem::temp_directory_path() / "jasper-play-content-check";
        AssetRootScope() {
            std::filesystem::create_directories(root / "left");
            std::filesystem::create_directories(root / "kept");
            std::ofstream(root / "left" / "a.png") << "a";
            std::ofstream(root / "kept" / "b.png") << "b";
            test::TestSystem::get().setAssetPath(root.generic_string());
        }
        ~AssetRootScope() {
            test::TestSystem::get().setAssetPath("");
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
    };

}

TEST(StrippedAssets, PlayCheckReportsOncePerPathInScope) {
    AssetRootScope assets;
    CheckScope check;
    StrippedAssets::GameScope game;
    EXPECT_TRUE(StrippedAssets::inGameScope());
    File file;
    ASSERT_EQ(file.open((assets.root / "left" / "a.png").generic_string().c_str()), (unsigned int)FileErrors::FILEDATA_OK);
    file.close();
    ASSERT_EQ(file.open((assets.root / "kept" / "b.png").generic_string().c_str()), (unsigned int)FileErrors::FILEDATA_OK);
    file.close();
    // the same file by its other names, and an async request: heard once
    StrippedAssets::noteLoad("asset://left/a.png");
    StrippedAssets::noteLoad("./left/a.png");
    StrippedAssets::noteLoad("left/c.png");
    StrippedAssets::noteLoad("lua://left/script.lua");
    ASSERT_EQ(check.checker->heard.size(), 2u);
    EXPECT_EQ(check.checker->heard[0], (std::pair<std::string, std::string>{"left/a.png", "unreferenced"}));
    EXPECT_EQ(check.checker->heard[1].first, "left/c.png");
    // a new check hears it again
    auto again = std::make_shared<RecordingChecker>();
    StrippedAssets::setCheck(again);
    StrippedAssets::noteLoad("left/a.png");
    EXPECT_EQ(again->heard.size(), 1u);
}

TEST(StrippedAssets, PlayCheckIgnoresReadsOutsideTheScope) {
    AssetRootScope assets;
    CheckScope check;
    EXPECT_FALSE(StrippedAssets::inGameScope());
    File file;
    ASSERT_EQ(file.open((assets.root / "left" / "a.png").generic_string().c_str()), (unsigned int)FileErrors::FILEDATA_OK);
    file.close();
    StrippedAssets::noteLoad("left/b.png");
    EXPECT_TRUE(check.checker->heard.empty()) << "the editor's own reads are not the game's";
    {
        StrippedAssets::GameScope outer;
        {
            StrippedAssets::GameScope inner;
        }
        EXPECT_TRUE(StrippedAssets::inGameScope()) << "nested scopes count";
        StrippedAssets::noteLoad("left/b.png");
    }
    EXPECT_EQ(check.checker->heard.size(), 1u);
}

TEST(StrippedAssets, NoCheckNoReport) {
    auto checker = std::make_shared<RecordingChecker>();
    StrippedAssets::setCheck(checker);
    StrippedAssets::setCheck(nullptr);
    EXPECT_FALSE(StrippedAssets::checking());
    StrippedAssets::GameScope game;
    StrippedAssets::noteLoad("left/a.png");
    EXPECT_TRUE(checker->heard.empty()) << "a check turned off hears nothing";
}

}  // namespace StrippedAssetsTest_cpp
