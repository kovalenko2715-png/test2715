// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Light presets as editor edits (docs/specs/S105-baked-dynamic-lighting.md R9, R71, R75, AC3) on a
// headless Project copied from tools/fixtures/prefab-runtime: applied to a light or creating one,
// a preset is one undo step (LightPresetCmd, the command GameObject > Light > Presets and MCP
// apply_light_preset run); the presets whose milestone has landed are offered; and an
// effect sampled without Play, as get_lighting_info's sample_effect reports it.

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/UndoFakeCommand.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/LightPresetCmd.h"
#include "component/LightComponent.h"
#include "component/Transform.h"
#include "lighting/LightEffectChecks.h"
#include "lighting/LightPresets.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"
#include "util/Color.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace LightPresetCmdTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;
namespace fs = std::filesystem;

    constexpr Entity LAMP = 1001;   // a plain GameObject of the fixture, given a Light

    class LightPresetsTest : public ::testing::Test {
    protected:
        UndoStatics statics;
        jasperengine::test::TestTempDir dir{"light_preset_cmd"};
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
            LightComponent light;
            light.type = LightType::POINT;
            scene->scene->addComponent<LightComponent>(LAMP, light);
        }

        void TearDown() override {
            if (project) closeProject(*project);
            project.reset();
        }

        CommandHistory* history() { return CommandHandle::get(sceneId); }
        LightComponent& lamp() { return scene->scene->getComponent<LightComponent>(LAMP); }
    };

TEST_F(LightPresetsTest, OneUndoStep) {
    const LightPreset* candle = LightPresetCmd::findListed("candle");
    ASSERT_NE(candle, nullptr);
    const Vector3 candleColor = Color::sRGBToLinear(candle->color);

    // applied: the listed fields (effect, color) in one step, every other field kept
    lamp().intensity = 7.0f;
    std::string error;
    Command* apply = LightPresetCmd::apply(project.get(), sceneId, LAMP, *candle, error);
    ASSERT_NE(apply, nullptr) << error;
    const size_t before = history()->position();
    ASSERT_TRUE(history()->addCommandNoMerge(apply));
    EXPECT_EQ(history()->position(), before + 1);
    EXPECT_EQ(lamp().effect, LightEffect::CANDLE);
    EXPECT_EQ(lamp().color, candleColor);
    EXPECT_EQ(lamp().intensity, 7.0f);
    // applied again: nothing to change, no step
    EXPECT_EQ(LightPresetCmd::apply(project.get(), sceneId, LAMP, *candle, error), nullptr);
    EXPECT_TRUE(error.empty()) << error;
    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(history()->position(), before);
    EXPECT_EQ(lamp().effect, LightEffect::NONE);
    EXPECT_EQ(lamp().color, Vector3(1.0f, 1.0f, 1.0f));

    // created: one step, a Point light named after the preset with its range and intensity
    LightPresetPlacement placement;
    placement.position = Vector3(1.0f, 2.0f, 3.0f);
    CreateEntityCmd* create = LightPresetCmd::create(project.get(), sceneId, *candle, NULL_ENTITY, placement);
    ASSERT_TRUE(history()->addCommandNoMerge(create));
    EXPECT_EQ(history()->position(), before + 1);
    const Entity made = create->getEntity();
    ASSERT_TRUE(scene->scene->isEntityCreated(made));
    EXPECT_EQ(scene->scene->getEntityName(made), "Candle Light");
    auto checkMade = [&]() {
        const LightComponent& light = scene->scene->getComponent<LightComponent>(made);
        EXPECT_EQ(light.type, LightType::POINT);
        EXPECT_EQ(light.effect, LightEffect::CANDLE);
        EXPECT_EQ(light.color, candleColor);
        EXPECT_EQ(light.range, candle->range);
        EXPECT_EQ(light.intensity, candle->intensity);
        EXPECT_EQ(scene->scene->getComponent<Transform>(made).position, placement.position);
    };
    checkMade();
    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(history()->position(), before);
    EXPECT_FALSE(scene->scene->isEntityCreated(made));
    ASSERT_TRUE(history()->redo());
    ASSERT_TRUE(scene->scene->isEntityCreated(made));
    checkMade();
}

TEST_F(LightPresetsTest, LandedPresetsAreListed) {
    // the effects (M1) and the patterns (M3) have landed: every preset, in menu order
    std::vector<std::string> ids;
    for (const LightPreset* preset : LightPresetCmd::listed()) ids.push_back(preset->id);
    std::vector<std::string> every;
    for (const LightPreset& preset : LightPresets::list()) {
        if (preset.milestone <= LightPresetCmd::LANDED_MILESTONE) every.push_back(preset.id);
    }
    EXPECT_EQ(ids, every);
    EXPECT_EQ(ids.size(), 23u);
    EXPECT_NE(LightPresetCmd::findListed("wave"), nullptr);
    EXPECT_EQ(LightPresetCmd::findListed("torch"), nullptr);
    const std::string error = LightPresetCmd::unknownIdError("torch");
    EXPECT_NE(error.find("\"torch\""), std::string::npos) << error;
    EXPECT_NE(error.find("fire_shimmer"), std::string::npos) << error;
}

TEST_F(LightPresetsTest, SurfacePresetStandsOnItsSurface) {
    // the rotary warning light's up axis follows the normal of the surface it is placed on
    const LightPreset* rotary = LightPresets::find("rotary_warning_light");
    ASSERT_NE(rotary, nullptr);
    LightPresetPlacement placement;
    placement.position = Vector3(0.25f, 1.0f, 0.0f);
    placement.normal = Vector3(1.0f, 0.0f, 0.0f);
    placement.onSurface = true;
    CreateEntityCmd* create = LightPresetCmd::create(project.get(), sceneId, *rotary, NULL_ENTITY, placement);
    ASSERT_TRUE(history()->addCommandNoMerge(create));
    const Vector3 up = scene->scene->getComponent<Transform>(create->getEntity()).rotation * Vector3(0.0f, 1.0f, 0.0f);
    EXPECT_NEAR(up.x, 1.0f, 1e-4f);
    EXPECT_NEAR(up.y, 0.0f, 1e-4f);
    EXPECT_NEAR(up.z, 0.0f, 1e-4f);
}

TEST_F(LightPresetsTest, EffectSampledWithoutPlay) {
    LightComponent light;
    light.type = LightType::POINT;
    const LightEffectSample none = sampleLightEffect(light, LAMP, 5.0);
    EXPECT_EQ(none.min, 1.0f);
    EXPECT_EQ(none.max, 1.0f);
    EXPECT_EQ(none.changesPerSecond, 0.0f);

    light.effect = LightEffect::CANDLE;
    const LightEffectSample candle = sampleLightEffect(light, LAMP, 5.0);
    EXPECT_LT(candle.min, candle.max);
    EXPECT_GE(candle.min, light.effectMinimum - 1e-4f);
    EXPECT_LE(candle.max, 1.0f + 1e-4f);
    EXPECT_GT(candle.mean, candle.min);
    EXPECT_LT(candle.mean, candle.max);
    EXPECT_GT(candle.changesPerSecond, 0.0f);
}

}
