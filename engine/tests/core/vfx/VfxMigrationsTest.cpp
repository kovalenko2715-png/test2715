// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "vfx/VfxCodec.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxMigrations.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace VfxMigrationsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;
namespace fs = std::filesystem;

namespace {

    std::string describe(const std::vector<Issue>& issues){
        std::string text;
        for (const Issue& i : issues)
            text += std::string(i.error ? "error " : "warning ") + i.code + " at " + i.path + ": " + i.message + "\n";
        return text;
    }

    // test-only steps (never in the product): v1 -> v2 renames a ribbon's `oldWidth` to `width`,
    // v2 -> v3 fills `loop` with the old behaviour (on)
    void renameOldWidth(Json& root, VfxMigrationLog& log){
        if (!root.contains("layers") || !root["layers"].is_object()) return;
        for (auto it = root["layers"].begin(); it != root["layers"].end(); ++it){
            Json& layer = *it;
            if (layer.is_object() && layer.contains("oldWidth")){
                layer["width"] = layer["oldWidth"];
                layer.erase("oldWidth");
                log.note("layers." + it.key() + ".oldWidth moved to width");
            }
        }
    }

    void fillLoop(Json& root, VfxMigrationLog&){
        if (!root.contains("loop")) root["loop"] = true;
    }

    Json sample(){
        return Json::parse(R"({"format": "jasperengine.vfx", "version": 1, "duration": 1,
            "layers": {"r1": {"name": "R", "type": "ribbon", "order": 0, "start": 0, "oldWidth": 0.7}}})");
    }

    // a step added to the product's table for one test, removed whatever the test does
    class ScopedStep {
    public:
        explicit ScopedStep(VfxMigrationStep step): added(vfxMigrations().add(step)) {}
        ~ScopedStep(){ if (added) vfxMigrations().removeLast(); }
        bool ok() const { return added; }

    private:
        bool added;
    };

}

TEST(VfxMigrations, ChainRunsInOrder){
    VfxMigrations table;
    EXPECT_EQ(table.latestVersion(), 1);
    ASSERT_TRUE(table.add({1, 2, "rename_old_width", &renameOldWidth}));
    ASSERT_TRUE(table.add({2, 3, "fill_loop", &fillLoop}));
    EXPECT_EQ(table.latestVersion(), 3);

    Json root = sample();
    VfxMigrationLog log;
    std::string error;
    ASSERT_TRUE(table.run(root, 1, 3, log, &error)) << error;
    EXPECT_EQ(root["version"], 3);
    EXPECT_EQ(root["layers"]["r1"]["width"], 0.7);
    EXPECT_FALSE(root["layers"]["r1"].contains("oldWidth"));
    EXPECT_EQ(root["loop"], true);
    EXPECT_EQ(log.applied, (std::vector<std::string>{"v1->v2 rename_old_width", "v2->v3 fill_loop"}));
    ASSERT_EQ(log.notes.size(), 1u);

    // twice is once
    Json twice = root;
    VfxMigrationLog again;
    ASSERT_TRUE(table.run(twice, 1, 3, again, &error)) << error;
    EXPECT_EQ(twice, root);
}

TEST(VfxMigrations, BrokenChainsAreRefused){
    VfxMigrations table;
    EXPECT_FALSE(table.add({2, 3, "skips_v1", &fillLoop}));
    EXPECT_FALSE(table.add({1, 3, "jumps", &fillLoop}));
    EXPECT_FALSE(table.add({1, 2, "no_apply", nullptr}));
    EXPECT_TRUE(table.steps().empty());

    Json root = sample();
    VfxMigrationLog log;
    std::string error;
    EXPECT_FALSE(table.run(root, 1, 2, log, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(table.run(root, 0, 1, log, &error));
}

// v1 is the first version: the product's table is empty and the codec writes version 1
TEST(VfxMigrations, TheTableIsTheCurrentVersion){
    EXPECT_EQ(vfxMigrations().latestVersion(), kVfxVersion);
    EXPECT_TRUE(vfxMigrations().steps().empty());
    EXPECT_EQ(VfxCodec::currentVersion(), kVfxVersion);
}

// R102: a file of an older version is migrated on read, before decode, and saved in the new one
TEST(VfxMigrations, ReadMigratesOlderFiles){
    ScopedStep step({1, 2, "rename_old_width", &renameOldWidth});
    ASSERT_TRUE(step.ok());
    ASSERT_EQ(VfxCodec::currentVersion(), 2);

    VfxDocument doc;
    std::vector<Issue> issues;
    ASSERT_TRUE(VfxCodec::read(sample().dump(), doc, issues)) << describe(issues);
    EXPECT_EQ(doc.fileVersion, 1);
    EXPECT_FALSE(doc.newerVersion);
    EXPECT_EQ(doc.migrationsApplied, (std::vector<std::string>{"v1->v2 rename_old_width"}));
    // the step's note is reported; the renamed member is a field again, not an unknown one
    ASSERT_EQ(issues.size(), 1u) << describe(issues);
    EXPECT_EQ(issues[0].code, "migrated");
    ASSERT_NE(doc.layers.find("r1"), nullptr);
    EXPECT_FLOAT_EQ(numberOf(*doc.layers.find("r1"), "width"), 0.7f);
    EXPECT_TRUE(VfxCodec::canSave(doc));
    EXPECT_EQ(Json::parse(VfxCodec::write(doc))["version"], 2);
}

// R102: every fixture in engine/tests/core/fixtures/vfx/ (one per format version and migration
// step) loads without an issue
TEST(VfxMigrations, EveryFixtureLoads){
    const fs::path dir = fs::path(JASPER_TEST_REPO_DIR) / "engine/tests/core/fixtures/vfx";
    size_t loaded = 0;
    for (const auto& entry : fs::directory_iterator(dir)){
        if (entry.path().extension() != ".vfx")
            continue;
        SCOPED_TRACE(entry.path().filename().string());
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        VfxDocument doc;
        std::vector<Issue> issues;
        EXPECT_TRUE(VfxCodec::read(text, doc, issues)) << describe(issues);
        EXPECT_TRUE(issues.empty()) << describe(issues);
        EXPECT_FALSE(doc.newerVersion);
        loaded++;
    }
    EXPECT_GE(loaded, 1u);
}

}
