// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Check Build Content in Play (docs/specs/scene-check-presets-build-content.md R12-R17, R29, AC13,
// AC14): on only when the project strips anything; the exporter's plan cached while its key holds
// (index, settings, sources, profile); a left-out load heard once with its reason and a Console
// warning; the active Build Profile's exclusions; Add to Always Include as one undo step; the list's
// cap; a cached start's cost.

#include "asset/FileOpsTestProject.h"
#include "Out.h"
#include "buildprofile/BuildProfile.h"
#include "bundle/BundleDefinition.h"
#include "export/PlayContentCheck.h"
#include "io/StrippedAssets.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>

namespace PlayContentCheckTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // the prefab-runtime fixture (assets dir "assets", Lua dir "scripts") with a texture only a
    // computed path names, one a literal names, and one excluded
    class PlayContentCheckTest : public editor::test::FileOpsProjectTest {
    protected:
        void prepare() override {
            dir.write("assets/textures/used_by_lua.png", "png");
            dir.write("assets/textures/computed_1.png", "png");
            dir.write("assets/dev/debug.png", "png");
            dir.write("assets/Audio/Music/Menu/Main3.ogg", "music");
            dir.write("assets/Audio/Music/Extra.ogg", "extra");
            dir.write("scripts/Audio.lua", "local MUSIC = 'Audio/Music/'\nreturn { MUSIC .. 'Menu/Main3.ogg' }\n");
            dir.write("scripts/Loader.lua", "local t = Texture('textures/used_by_lua.png')\nlocal n = 'textures/computed_' .. 1\n");
        }

        void TearDown() override {
            PlayContentCheck::get().end();
            FileOpsProjectTest::TearDown();
        }

        void stripping(AssetStrippingMode mode, std::vector<std::string> exclude = {}) {
            AssetStrippingSettings settings;
            settings.mode = mode;
            settings.exclude = std::move(exclude);
            project->setAssetStripping(settings);
        }

        // a Play start with its preparation run to the end, as the editor's frames do
        bool start(PlayContentCheck& check) {
            if (!check.begin(*project, "Main")) return false;
            check.step(std::numeric_limits<double>::infinity());
            return check.ready();
        }

        // a load the game makes during its frame
        static void gameLoads(const std::string& assetPath) {
            const StrippedAssets::GameScope scope;
            StrippedAssets::noteLoad(assetPath);
        }
    };

}

TEST_F(PlayContentCheckTest, OffWhenNothingIsStripped) {
    project->getAssetIndex().waitUntilReady();
    EXPECT_FALSE(PlayContentCheck::strips(*project));
    EXPECT_FALSE(PlayContentCheck::get().begin(*project, "Main"));
    EXPECT_FALSE(StrippedAssets::checking()) << "Ship All without exclusions sets nothing up";
    EXPECT_FALSE(PlayContentCheck::get().ran());
}

TEST_F(PlayContentCheckTest, PlanIsReusedWhileTheKeyHolds) {
    project->getAssetIndex().waitUntilReady();
    stripping(AssetStrippingMode::ReferencedOnly);
    PlayContentCheck& check = PlayContentCheck::get();
    const uint64_t before = check.plansMade();
    ASSERT_TRUE(start(check));
    EXPECT_TRUE(StrippedAssets::checking());
    check.end();
    EXPECT_FALSE(StrippedAssets::checking());
    ASSERT_TRUE(start(check));
    EXPECT_EQ(check.plansMade(), before + 1) << "the second start reuses the plan";
}

TEST_F(PlayContentCheckTest, KeyChangesWithSettingsAndIndex) {
    project->getAssetIndex().waitUntilReady();
    stripping(AssetStrippingMode::ReferencedOnly);
    PlayContentCheck& check = PlayContentCheck::get();
    ASSERT_TRUE(start(check));
    const uint64_t first = check.plansMade();
    // a setting
    AssetStrippingSettings settings = project->getAssetStripping();
    settings.alwaysInclude = {"assets/textures/computed_1.png"};
    project->setAssetStripping(settings);
    ASSERT_TRUE(start(check));
    EXPECT_EQ(check.plansMade(), first + 1);
    gameLoads("textures/computed_1.png");
    EXPECT_EQ(check.count(), 0u) << "the new plan ships it";
    // a source whose literals count: its stamp is in the key
    dir.write("scripts/Loader.lua", "local n = 'textures/computed_' .. 1\n-- edited, a longer file now\n");
    ASSERT_TRUE(start(check));
    EXPECT_EQ(check.plansMade(), first + 2);
}

TEST_F(PlayContentCheckTest, ABundleKeepsFixedLuaPathsAndExtraPathsInPlay) {
    project->getAssetIndex().waitUntilReady();
    stripping(AssetStrippingMode::ReferencedOnly);
    PlayContentCheck& check = PlayContentCheck::get();
    const char* file = "EditorSettings/Bundles/Bonus.bundle";
    dir.write(file, "formatVersion: 1\nextraPaths: [assets/Audio/Music/Extra.ogg]\n");
    bundles::touch();
    ASSERT_TRUE(start(check));
    gameLoads("Audio/Music/Menu/Main3.ogg");
    gameLoads("Audio/Music/Extra.ogg");
    EXPECT_TRUE(check.loads().empty());
    check.end();

    dir.write(file, "formatVersion: 1\n");
    bundles::touch();
    ASSERT_TRUE(start(check));
    gameLoads("Audio/Music/Menu/Main3.ogg");
    gameLoads("Audio/Music/Extra.ogg");
    const auto loads = check.loads();
    ASSERT_EQ(loads.size(), 1u);
    EXPECT_EQ(loads.front().path, "assets/Audio/Music/Extra.ogg");
    EXPECT_EQ(loads.front().reason, "unreferenced");
}

TEST_F(PlayContentCheckTest, WarningNamesReasonAndTraceback) {
    project->getAssetIndex().waitUntilReady();
    stripping(AssetStrippingMode::ReferencedOnly, {"assets/dev/**"});
    if (!Out::memorySinkId()) Out::startLogging();
    PlayContentCheck& check = PlayContentCheck::get();
    ASSERT_TRUE(start(check));
    const uint64_t cursor = Out::lastLogId();
    gameLoads("textures/computed_1.png");
    gameLoads("textures/computed_1.png");
    gameLoads("dev/debug.png");
    gameLoads("textures/used_by_lua.png");
    StrippedAssets::noteLoad("textures/computed_1.png");   // the editor's own read: not checked
    const std::vector<PlayContentLoad> loads = check.loads();
    ASSERT_EQ(loads.size(), 2u);
    EXPECT_EQ(loads[0].path, "assets/textures/computed_1.png");
    EXPECT_EQ(loads[0].reason, "unreferenced");
    EXPECT_EQ(loads[0].scene, "Main");
    EXPECT_TRUE(loads[0].traceback.empty()) << "no Lua ran the load";
    EXPECT_EQ(loads[1].reason, "excluded: assets/dev/**");
    size_t warnings = 0;
    for (const jasperengine::editor::LogEntry& entry : Out::getLogsSince(cursor)) {
        if (entry.message.rfind(PlayContentCheck::PREFIX, 0) != 0) continue;
        warnings++;
        EXPECT_EQ(entry.type, LogType::Warning);
        if (entry.message.find("computed_1") != std::string::npos) {
            EXPECT_NE(entry.message.find("(unreferenced)"), std::string::npos) << entry.message;
            EXPECT_NE(entry.message.find("Always Include"), std::string::npos) << entry.message;
            EXPECT_NE(entry.message.find("loaded by the engine"), std::string::npos) << entry.message;
            EXPECT_EQ(PlayContentCheck::pathOfMessage(entry.message), "assets/textures/computed_1.png");
        }
    }
    EXPECT_EQ(warnings, 2u) << "one warning per path";
    EXPECT_NE(check.next(*project).find("player.always_include"), std::string::npos) << check.next(*project);
    // the list stays after Stop, until the next Play
    check.end();
    EXPECT_EQ(check.loads().size(), 2u);
    EXPECT_TRUE(check.ran());
}

TEST_F(PlayContentCheckTest, ProfileExclusionsAreChecked) {
    project->getAssetIndex().waitUntilReady();
    BuildProfile profile;
    profile.name = "Lite";
    profile.excludePaths = {"assets/textures/"};
    ASSERT_TRUE(BuildProfileFile::write(BuildProfileFile::pathOf(project->getProjectPath(), "Lite"), profile).ok());
    std::string error;
    ASSERT_TRUE(buildprofiles::setActiveName(project->getProjectPath(), "Lite", error)) << error;
    buildprofiles::touch();
    EXPECT_TRUE(PlayContentCheck::strips(*project)) << "Ship All, but the active profile excludes";
    PlayContentCheck& check = PlayContentCheck::get();
    ASSERT_TRUE(start(check));
    gameLoads("textures/used_by_lua.png");
    gameLoads("dev/debug.png");
    const std::vector<PlayContentLoad> loads = check.loads();
    ASSERT_EQ(loads.size(), 1u);
    EXPECT_EQ(loads[0].path, "assets/textures/used_by_lua.png");
    EXPECT_EQ(loads[0].reason.rfind("profile: Lite (", 0), 0u) << loads[0].reason;
    ASSERT_TRUE(buildprofiles::setActiveName(project->getProjectPath(), "", error)) << error;
    buildprofiles::touch();
}

TEST_F(PlayContentCheckTest, AddToAlwaysIncludeIsOneUndoStep) {
    stripping(AssetStrippingMode::ReferencedOnly);
    const size_t position = history().position();
    ASSERT_TRUE(PlayContentCheck::addToAlwaysInclude(*project, "assets/textures/computed_1.png"));
    EXPECT_EQ(history().position(), position + 1);
    EXPECT_EQ(project->getAssetStripping().alwaysInclude, std::vector<std::string>{"assets/textures/computed_1.png"});
    EXPECT_NE(text("project.yaml").find("assets/textures/computed_1.png"), std::string::npos);
    EXPECT_FALSE(PlayContentCheck::addToAlwaysInclude(*project, "assets/textures/computed_1.png")) << "in already: no step";
    ASSERT_TRUE(history().undo());
    EXPECT_TRUE(project->getAssetStripping().alwaysInclude.empty());
}

TEST_F(PlayContentCheckTest, ListCapsAt500) {
    for (int i = 0; i < 520; i++) dir.write("assets/many/file_" + std::to_string(i) + ".png", "png");
    project->getAssetIndex().waitUntilReady();
    stripping(AssetStrippingMode::ShipAll, {"assets/many/**"});
    PlayContentCheck& check = PlayContentCheck::get();
    ASSERT_TRUE(start(check));
    for (int i = 0; i < 520; i++) gameLoads("many/file_" + std::to_string(i) + ".png");
    EXPECT_EQ(check.count(), 520u);
    EXPECT_EQ(check.loads().size(), PlayContentCheck::kMaxLoads);
    EXPECT_EQ(check.rowsJson(50).size(), 50u);
}

// R29: a start whose key holds spends at most 2 ms on the check's setup
TEST_F(PlayContentCheckTest, CachedStartIsCheap) {
    project->getAssetIndex().waitUntilReady();
    stripping(AssetStrippingMode::ReferencedOnly);
    PlayContentCheck& check = PlayContentCheck::get();
    ASSERT_TRUE(start(check));
    const uint64_t plans = check.plansMade();
    const auto begun = std::chrono::steady_clock::now();
    ASSERT_TRUE(check.begin(*project, "Main"));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
    check.step(std::numeric_limits<double>::infinity());
    EXPECT_EQ(check.plansMade(), plans);
    std::printf("[ PERF ] cached Play start check setup: %.2f ms (budget 2 ms)\n", ms);
    if (editor::test::perfSlack() > 0.0) {
        EXPECT_LT(ms, 2.0 * editor::test::perfSlack());
    }
}

// Review fix (R29): a load made while the plan is still being prepared is checked once it is ready
TEST_F(PlayContentCheckTest, LoadsWhilePreparingAreCheckedWhenReady) {
    project->getAssetIndex().waitUntilReady();
    stripping(AssetStrippingMode::ReferencedOnly);
    PlayContentCheck& check = PlayContentCheck::get();
    ASSERT_TRUE(check.begin(*project, "Main"));
    ASSERT_FALSE(check.ready()) << "the start leaves the key and the plan to the frames";
    EXPECT_TRUE(StrippedAssets::checking());
    gameLoads("textures/computed_1.png");
    gameLoads("textures/used_by_lua.png");
    EXPECT_EQ(check.count(), 0u) << "nothing is judged before the plan";
    while (!check.step(PlayContentCheck::kSliceMs)) {}
    ASSERT_EQ(check.count(), 1u);
    EXPECT_EQ(check.loads()[0].path, "assets/textures/computed_1.png");
    EXPECT_EQ(check.loads()[0].reason, "unreferenced");
    gameLoads("textures/computed_1.png");
    EXPECT_EQ(check.count(), 1u) << "heard once";
}

// Review fix (R17, R29): Stop during the preparation finishes it, so the session's list is whole
TEST_F(PlayContentCheckTest, StopFinishesThePreparation) {
    project->getAssetIndex().waitUntilReady();
    stripping(AssetStrippingMode::ReferencedOnly);
    PlayContentCheck& check = PlayContentCheck::get();
    ASSERT_TRUE(check.begin(*project, "Main"));
    ASSERT_FALSE(check.ready());
    gameLoads("textures/computed_1.png");
    check.end();
    EXPECT_TRUE(check.ready());
    EXPECT_FALSE(StrippedAssets::checking());
    EXPECT_EQ(check.count(), 1u);
}

// R29 on a large project: 20,000 textures, 2,000 Lua scripts naming 10 of them each, 200 JSON files.
// Play's start stays within 2 ms; the first start then makes the plan in slices, every frame under
// 16 ms; a start whose key holds only recomputes the key, every frame within a slice. Opt-in (about 15 s, mostly writing and loading the project):
// --gtest_also_run_disabled_tests --gtest_filter=PlayContentCheckBench.* with JASPER_TEST_PERF_SLACK=1
class PlayContentCheckBench : public editor::test::FileOpsProjectTest {
protected:
    static constexpr int kTextures = 20000;
    static constexpr int kScripts = 2000;
    static constexpr int kJson = 200;

    void prepare() override {
        for (int i = 0; i < kTextures; i++) dir.write("assets/textures/t" + std::to_string(i) + ".png", "png");
        for (int i = 0; i < kScripts; i++) {
            std::string text;
            for (int k = 0; k < 10; k++) text += "local t" + std::to_string(k) + " = Texture('textures/t" + std::to_string((i * 10 + k) % kTextures) + ".png')\n";
            dir.write("scripts/s" + std::to_string(i) + ".lua", text);
        }
        for (int i = 0; i < kJson; i++) dir.write("assets/data/d" + std::to_string(i) + ".json", "{\"icon\": \"textures/t" + std::to_string(i) + ".png\"}");
    }

    void TearDown() override {
        PlayContentCheck::get().end();
        FileOpsProjectTest::TearDown();
    }
};

TEST_F(PlayContentCheckBench, DISABLED_LargeProjectStarts) {
    project->getAssetIndex().waitUntilReady();
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    project->setAssetStripping(settings);
    PlayContentCheck& check = PlayContentCheck::get();
    const uint64_t plans = check.plansMade();
    struct Start {
        double begin = 0.0;
        double slowestFrame = 0.0;
        double total = 0.0;
        int frames = 0;
    };
    // a start, then one step per editor frame until the plan is ready
    auto play = [&]() {
        Start out;
        const auto start = std::chrono::steady_clock::now();
        EXPECT_TRUE(check.begin(*project, "Main"));
        out.begin = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        double spent = out.begin;
        while (!check.ready()) {
            const auto frame = std::chrono::steady_clock::now();
            check.step(PlayContentCheck::kSliceMs);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frame).count();
            out.slowestFrame = std::max(out.slowestFrame, ms);
            spent += ms;
            out.frames++;
        }
        out.total = spent;
        check.end();
        return out;
    };
    const Start first = play();
    EXPECT_EQ(check.plansMade(), plans + 1);
    const Start cached = play();
    EXPECT_EQ(check.plansMade(), plans + 1) << "the second start reuses the plan";
    const int assets = kTextures + kScripts + kJson;
    std::printf("[bench] Play start check, %d assets, first: start %.2f ms, then %d frames of at most %.2f ms (%.0f ms in all)\n", assets,
                first.begin, first.frames, first.slowestFrame, first.total);
    std::printf("[bench] Play start check, %d assets, cached: start %.2f ms, then %d frames of at most %.2f ms (%.1f ms in all)\n", assets,
                cached.begin, cached.frames, cached.slowestFrame, cached.total);
    if (editor::test::perfSlack() > 0.0) {
        // a slice ends after the unit of work that crossed it: a cached start's units are a few
        // file stamps; a first start's include the asset list and a source read and scanned, kept
        // within one 60 Hz frame
        EXPECT_LT(first.begin, 2.0 * editor::test::perfSlack());
        EXPECT_LT(cached.begin, 2.0 * editor::test::perfSlack());
        EXPECT_LT(first.slowestFrame, 16.0 * editor::test::perfSlack());
        EXPECT_LT(cached.slowestFrame, (PlayContentCheck::kSliceMs + 2.0) * editor::test::perfSlack());
    }
}
}  // namespace PlayContentCheckTest_cpp
