// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A Light's Mode and Pattern follow its type (docs/specs/S105-baked-dynamic-lighting.md R10, R44,
// AC4, AC15) where set_properties writes them (McpValues::appendChangeCommands, on a headless Project
// copied from tools/fixtures/prefab-runtime): Mixed is refused on Directional and Area lights with
// an error naming Point and Spot, Discoball is refused on a Spot light with an error naming a Point
// light, and a type change resets what the new type cannot keep in the same undo step.

#include "Project.h"
#include "command/type/MultiPropertyCmd.h"
#include "component/LightComponent.h"
#include "mcp/McpValues.h"
#include "command/UndoFakeCommand.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace LightBakeModeTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;
using jasperengine::editor::mcp::Json;
using jasperengine::editor::mcp::McpValues;
namespace fs = std::filesystem;

    constexpr Entity LAMP = 1001;   // a plain GameObject of the fixture, given a Light

    class LightBakeModeTest : public ::testing::Test {
    protected:
        UndoStatics statics;
        jasperengine::test::TestTempDir dir{"light_bake_mode"};
        std::unique_ptr<Project> project;
        SceneProject* scene = nullptr;
        uint32_t sceneId = 0;

        void SetUp() override {
            fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing);
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
            for (SceneProject& candidate : project->getScenes()) {
                if (!candidate.filepath.empty() && !candidate.scene) project->loadScene(candidate.filepath, false, false, true);
            }
            for (SceneProject& candidate : project->getScenes()) {
                if (candidate.scene && candidate.name == "Main Scene") scene = &candidate;
            }
            ASSERT_NE(scene, nullptr);
            sceneId = scene->id;
            project->setSelectedSceneId(sceneId);
            scene->scene->addComponent<LightComponent>(LAMP, LightComponent{});
        }

        void TearDown() override {
            if (project) closeProject(*project);
            project.reset();
        }

        CommandHistory* history() { return CommandHandle::get(sceneId); }
        LightComponent& lamp() { return scene->scene->getComponent<LightComponent>(LAMP); }

        // one set_properties call on the lamp: false with set_properties' error when refused
        bool setProperties(const Json& values, std::string& error) {
            std::vector<McpValues::Change> changes;
            if (!McpValues::parseChanges(Json{{"Light", values}}, changes, error)) return false;
            std::vector<std::string> warnings;
            if (!McpValues::checkReflectedChanges(changes, warnings, error)) return false;
            auto multi = std::make_unique<MultiPropertyCmd>();
            if (!McpValues::appendChangeCommands(project.get(), scene, {LAMP}, changes, *multi, error)) return false;
            return history()->addCommandNoMerge(multi.release());
        }
    };

TEST_F(LightBakeModeTest, MixedRefusedOnDirectionalAndArea) {
    for (const char* type : {"directional", "area"}) {
        SCOPED_TRACE(type);
        std::string error;
        ASSERT_TRUE(setProperties(Json{{"type", type}}, error)) << error;
        EXPECT_FALSE(setProperties(Json{{"bakeMode", "mixed"}}, error));
        EXPECT_NE(error.find("Point and Spot"), std::string::npos) << error;
        EXPECT_EQ(lamp().bakeMode, LightBakeMode::REALTIME);
        // in one call with the type too
        error.clear();
        EXPECT_FALSE(setProperties(Json{{"type", type}, {"bakeMode", "mixed"}}, error));
        EXPECT_NE(error.find("Point and Spot"), std::string::npos) << error;
        EXPECT_EQ(lamp().bakeMode, LightBakeMode::REALTIME);
    }
    // a Point or Spot light takes it, by name
    for (const char* type : {"point", "spot"}) {
        SCOPED_TRACE(type);
        std::string error;
        ASSERT_TRUE(setProperties(Json{{"type", type}, {"bakeMode", "mixed"}}, error)) << error;
        EXPECT_EQ(lamp().bakeMode, LightBakeMode::MIXED);
        ASSERT_TRUE(setProperties(Json{{"bakeMode", "realtime"}}, error)) << error;
    }
    // a call that leaves the mode alone leaves a file's odd value alone too
    std::string error;
    ASSERT_TRUE(setProperties(Json{{"type", "directional"}}, error)) << error;
    lamp().bakeMode = LightBakeMode::MIXED;
    EXPECT_TRUE(setProperties(Json{{"intensity", 2.0}}, error)) << error;
    EXPECT_EQ(lamp().bakeMode, LightBakeMode::MIXED);
}

TEST_F(LightBakeModeTest, TypeChangeResetsModeInOneUndoStep) {
    std::string error;
    ASSERT_TRUE(setProperties(Json{{"type", "point"}, {"bakeMode", "mixed"}}, error)) << error;
    ASSERT_EQ(lamp().bakeMode, LightBakeMode::MIXED);
    // Point to Spot keeps it
    ASSERT_TRUE(setProperties(Json{{"type", "spot"}}, error)) << error;
    EXPECT_EQ(lamp().bakeMode, LightBakeMode::MIXED);
    for (const char* type : {"directional", "area"}) {
        SCOPED_TRACE(type);
        ASSERT_TRUE(setProperties(Json{{"type", type}}, error)) << error;
        EXPECT_NE(lamp().type, LightType::SPOT);
        EXPECT_EQ(lamp().bakeMode, LightBakeMode::REALTIME);
        // one undo brings both back
        history()->undo();
        EXPECT_EQ(lamp().type, LightType::SPOT);
        EXPECT_EQ(lamp().bakeMode, LightBakeMode::MIXED);
        history()->redo();
        EXPECT_EQ(lamp().bakeMode, LightBakeMode::REALTIME);
        history()->undo();
    }
}

TEST_F(LightBakeModeTest, DiscoballRefusedOnSpot) {
    std::string error;
    ASSERT_TRUE(setProperties(Json{{"type", "spot"}}, error)) << error;
    EXPECT_FALSE(setProperties(Json{{"pattern", "discoball"}}, error));
    EXPECT_NE(error.find("Point light"), std::string::npos) << error;
    EXPECT_EQ(lamp().pattern, LightPattern::NONE);
    // a Spot light takes the other patterns
    ASSERT_TRUE(setProperties(Json{{"pattern", "rotor"}}, error)) << error;
    EXPECT_EQ(lamp().pattern, LightPattern::ROTOR);

    // a Point light takes it; becoming a Spot light resets it in the same undo step (Deviations)
    ASSERT_TRUE(setProperties(Json{{"type", "point"}, {"pattern", "discoball"}}, error)) << error;
    EXPECT_EQ(lamp().pattern, LightPattern::DISCOBALL);
    ASSERT_TRUE(setProperties(Json{{"type", "spot"}}, error)) << error;
    EXPECT_EQ(lamp().type, LightType::SPOT);
    EXPECT_EQ(lamp().pattern, LightPattern::NONE);
    history()->undo();
    EXPECT_EQ(lamp().type, LightType::POINT);
    EXPECT_EQ(lamp().pattern, LightPattern::DISCOBALL);
    // asked for together, the type and Discoball are refused
    EXPECT_FALSE(setProperties(Json{{"type", "spot"}, {"pattern", "discoball"}}, error));
    EXPECT_NE(error.find("Point light"), std::string::npos) << error;
    EXPECT_EQ(lamp().type, LightType::POINT);
}

TEST_F(LightBakeModeTest, NegativeEffectSpeedAndOtherRangesRefused) {
    std::string error;
    EXPECT_FALSE(setProperties(Json{{"effectSpeed", -1.0}}, error));
    EXPECT_NE(error.find("effectSpeed"), std::string::npos) << error;
    EXPECT_EQ(lamp().effectSpeed, 1.0f);
    for (const auto& [name, bad] : std::vector<std::pair<const char*, double>>{
             {"effectMinimum", 1.5}, {"effectPhase", -0.1}, {"effectRate", 0.5}, {"effectRate", 121.0}, {"patternFrequency", -1.0},
             {"patternPhase", 2.0}, {"rotorCenter", -1.5}, {"shimmerScale", 0.0}, {"shimmerMinimum", 1.2}, {"indirectMultiplier", -0.5}}) {
        SCOPED_TRACE(name);
        error.clear();
        EXPECT_FALSE(setProperties(Json{{name, bad}}, error));
        EXPECT_NE(error.find(name), std::string::npos) << error;
    }
    // a negative pattern speed reverses the pattern: taken
    ASSERT_TRUE(setProperties(Json{{"patternSpeed", -2.0}, {"effect", "candle"}, {"effectSpeed", 0.0}}, error)) << error;
    EXPECT_EQ(lamp().patternSpeed, -2.0f);
    EXPECT_EQ(lamp().effect, LightEffect::CANDLE);
    EXPECT_EQ(lamp().effectSpeed, 0.0f);
}

}
