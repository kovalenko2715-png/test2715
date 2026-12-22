// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The logic behind the human UI of baked lighting (docs/specs/S105-baked-dynamic-lighting.md AC26, R65-R67),
// run without a window on a copy of a fixture project: the Lighting window's Fix and Settings are one
// undo step each, the Mesh Inspector's Fix turns on Generate Lightmap UVs of the model as one step of
// the project's history, and the Light Inspector's status line says each state in words.

#include "Project.h"
#include "Scene.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/SetAssetMetaCmd.h"
#include "component/LightComponent.h"
#include "component/LightProbeGroupComponent.h"
#include "component/MeshComponent.h"
#include "component/PositionTweenComponent.h"
#include "component/Transform.h"
#include "lighting/LightBakeEditor.h"
#include "lighting/LightBakeFindings.h"
#include "lighting/LightingActions.h"
#include "model/ModelImportSettings.h"
#include "support/TestTempDir.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace LightingWindowTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // a 2 x 2 m quad facing up with a lightmap UV set, contributing
    Entity addQuad(Scene& scene, const char* name){
        const Entity entity = scene.createEntity();
        scene.setEntityName(entity, name);
        scene.addComponent<Transform>(entity, Transform());
        scene.addComponent<MeshComponent>(entity, MeshComponent());
        MeshComponent& mesh = scene.getComponent<MeshComponent>(entity);
        mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
        mesh.numSubmeshes = 1;
        mesh.buffer.clear();
        mesh.buffer.addAttribute(AttributeType::POSITION, 3);
        mesh.buffer.addAttribute(AttributeType::TEXCOORD1, 2);
        mesh.buffer.addAttribute(AttributeType::NORMAL, 3);
        mesh.buffer.addAttribute(AttributeType::TEXCOORD2, 2);
        const Vector3 corners[4] = {Vector3(-1, 0, 1), Vector3(-1, 0, -1), Vector3(1, 0, -1), Vector3(1, 0, 1)};
        const Vector2 uvs[4] = {Vector2(0, 0), Vector2(0, 1), Vector2(1, 1), Vector2(1, 0)};
        AABB box;
        for (int i = 0; i < 4; i++){
            mesh.buffer.addVector3(mesh.buffer.getAttribute(AttributeType::POSITION), corners[i]);
            mesh.buffer.addVector2(mesh.buffer.getAttribute(AttributeType::TEXCOORD1), uvs[i]);
            mesh.buffer.addVector3(mesh.buffer.getAttribute(AttributeType::NORMAL), Vector3(0, 1, 0));
            mesh.buffer.addVector2(mesh.buffer.getAttribute(AttributeType::TEXCOORD2), uvs[i]);
            box.merge(corners[i]);
        }
        static const uint16_t indices[] = {0, 2, 1, 0, 3, 2};
        mesh.indices.clear();
        mesh.indices.setValues(0, mesh.indices.getAttribute(AttributeType::INDEX), 6, (char*)&indices[0], sizeof(uint16_t));
        mesh.aabb = box;
        mesh.contributeBakedLighting = true;
        mesh.castShadows = true;
        mesh.receiveShadows = true;
        return entity;
    }

    const LightBakeFinding* findingOf(const std::vector<LightBakeFinding>& findings, const std::string& code){
        const auto it = std::find_if(findings.begin(), findings.end(), [&](const LightBakeFinding& f){ return f.code == code; });
        return it == findings.end() ? nullptr : &*it;
    }

    class LightingWindowTest : public ::testing::Test {
    protected:
        jasperengine::test::TestTempDir dir{"lighting-window"};
        std::unique_ptr<Project> project;
        SceneProject* sceneProject = nullptr;
        Scene* scene = nullptr;
        uint32_t sceneId = 0;

        void SetUp() override {
            fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing);
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
            for (SceneProject& candidate : project->getScenes()){
                if (!candidate.filepath.empty() && !candidate.scene) project->loadScene(candidate.filepath, false, false, true);
            }
            for (SceneProject& candidate : project->getScenes()){
                if (candidate.scene && candidate.name == "Main Scene") sceneProject = &candidate;
            }
            ASSERT_NE(sceneProject, nullptr);
            scene = sceneProject->scene;
            sceneId = sceneProject->id;
        }

        void TearDown() override {
            if (project){
                for (SceneProject& candidate : project->getScenes()) CommandHandle::remove(candidate.id);
                project->releaseScenes();
                LightBakeEditor::get().update(project.get());
            }
            project.reset();
        }
    };

}

// AC26, R66: a finding's Fix is one undo step of the scene's history; a bake is not a fix
TEST_F(LightingWindowTest, FixRunsOneUndoableEdit){
    // a contributor that can move (its fix turns Contribute Baked Lighting off) and a Strobe that
    // flashes too often (its fix lowers the Rate)
    const Entity crate = addQuad(*scene, "Crate");
    sceneProject->entities.push_back(crate);
    scene->addComponent<PositionTweenComponent>(crate, PositionTweenComponent());
    const Entity lamp = scene->createEntity();
    scene->setEntityName(lamp, "Lamp");
    scene->addComponent<Transform>(lamp, Transform());
    LightComponent light;
    light.type = LightType::POINT;
    light.bakeMode = LightBakeMode::MIXED;
    light.range = 4.0f;
    light.effect = LightEffect::STROBE;
    light.effectRate = 30.0f;
    light.effectMinimum = 0.0f;
    scene->addComponent<LightComponent>(lamp, light);
    sceneProject->entities.push_back(lamp);

    LightBakeFindingsInput input;
    input.scene = scene;
    input.project = project.get();
    const std::vector<LightBakeFinding> findings = LightBakeFindings::compute(input);
    const LightBakeFinding* moving = findingOf(findings, "contributor_can_move");
    const LightBakeFinding* flashing = findingOf(findings, "effect_flash_rate");
    const LightBakeFinding* notBaked = findingOf(findings, "not_baked");
    ASSERT_NE(moving, nullptr);
    ASSERT_NE(flashing, nullptr);
    ASSERT_NE(notBaked, nullptr);
    EXPECT_EQ(lightingui::fixLabel(project.get(), sceneId, *moving), "Turn off Contribute Baked Lighting");
    EXPECT_EQ(lightingui::fixLabel(project.get(), sceneId, *flashing), "Set Rate to 6");
    EXPECT_EQ(lightingui::fixLabel(project.get(), sceneId, *notBaked), "") << "a bake is Generate Lighting, not a Fix button";

    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t before = history->position();
    std::string error;
    EXPECT_FALSE(lightingui::applyFix(project.get(), sceneId, *notBaked, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(history->position(), before) << "no step for a finding without a one-step fix";

    ASSERT_TRUE(lightingui::applyFix(project.get(), sceneId, *moving, &error)) << error;
    EXPECT_FALSE(scene->getComponent<MeshComponent>(crate).contributeBakedLighting);
    EXPECT_EQ(history->position(), before + 1);
    ASSERT_TRUE(lightingui::applyFix(project.get(), sceneId, *flashing, &error)) << error;
    EXPECT_EQ(scene->getComponent<LightComponent>(lamp).effectRate, 6.0f);
    EXPECT_EQ(history->position(), before + 2) << "each fix is its own step";

    ASSERT_TRUE(history->undo());
    EXPECT_EQ(scene->getComponent<LightComponent>(lamp).effectRate, 30.0f);
    EXPECT_FALSE(scene->getComponent<MeshComponent>(crate).contributeBakedLighting) << "one undo reverts one fix";
    ASSERT_TRUE(history->undo());
    EXPECT_TRUE(scene->getComponent<MeshComponent>(crate).contributeBakedLighting);
    EXPECT_EQ(history->position(), before);
}

// AC26, R66, R83 (and the probes spec's R47): the settings take only what settingProblem allows, each edit is one undo step
TEST_F(LightingWindowTest, SettingsEditsAreUndoable){
    std::vector<std::string> properties;
    for (const lightingui::BakeSettingRow& row : lightingui::bakeSettingRows()) properties.push_back(row.property);
    EXPECT_EQ(properties, (std::vector<std::string>{"bake_texels_per_meter", "bake_max_atlas_size", "bake_mask_channels", "bake_bounce_channels",
                                                    "bake_bounce_samples", "bake_depth_tile_size", "bake_indirect", "bake_indirect_bounces",
                                                    "bake_sky_samples", "bake_indirect_resolution", "bake_light_probes", "bake_probe_spacing",
                                                    "bake_max_probes", "bake_reflection_bounces"}));
    EXPECT_EQ(lightingui::allowedSettingValues("bake_max_atlas_size"), (std::vector<int>{512, 1024, 2048, 4096}));
    EXPECT_EQ(lightingui::allowedSettingValues("bake_mask_channels"), (std::vector<int>{4, 8, 12, 16}));
    EXPECT_EQ(lightingui::allowedSettingValues("bake_bounce_channels"), (std::vector<int>{0, 4, 8}));
    EXPECT_EQ(lightingui::allowedSettingValues("bake_depth_tile_size"), (std::vector<int>{32, 64, 128}));
    EXPECT_TRUE(lightingui::allowedSettingValues("bake_texels_per_meter").empty());
    EXPECT_TRUE(lightingui::allowedSettingValues("bake_bounce_samples").empty());
    // docs/specs/baked-probes-and-indirect.md R47: ranges, a checkbox and a named setting take no list
    EXPECT_TRUE(lightingui::allowedSettingValues("bake_indirect").empty());
    EXPECT_TRUE(lightingui::allowedSettingValues("bake_light_probes").empty());
    EXPECT_TRUE(lightingui::allowedSettingValues("bake_probe_spacing").empty());

    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t before = history->position();
    const std::vector<std::pair<std::string, double>> edits = {
        {"bake_texels_per_meter", 8.5}, {"bake_max_atlas_size", 1024}, {"bake_mask_channels", 12},
        {"bake_bounce_channels", 0}, {"bake_bounce_samples", 64}, {"bake_depth_tile_size", 128},
        {"bake_indirect", 1}, {"bake_indirect_bounces", 3}, {"bake_sky_samples", 256}, {"bake_indirect_resolution", 2.5},
        {"bake_light_probes", 2}, {"bake_probe_spacing", 1.5}, {"bake_max_probes", 4096}, {"bake_reflection_bounces", 2}};
    std::string error;
    for (const auto& [property, value] : edits){
        ASSERT_TRUE(lightingui::setBakeSetting(project.get(), sceneId, property, value, &error)) << property << ": " << error;
        EXPECT_EQ(lightingui::bakeSetting(project.get(), sceneId, property), value) << property;
    }
    EXPECT_EQ(history->position(), before + edits.size()) << "one step each";
    EXPECT_EQ(scene->getBakeTexelsPerMeter(), 8.5f);
    EXPECT_EQ(scene->getBakeMaxAtlasSize(), 1024);
    EXPECT_EQ(scene->getBakeDepthTileSize(), 128);
    EXPECT_TRUE(scene->getBakeIndirect());
    EXPECT_EQ(scene->getBakeLightProbes(), 2);
    EXPECT_EQ(scene->getBakeProbeSpacing(), 1.5f);
    EXPECT_EQ(scene->getBakeReflectionBounces(), 2);
    EXPECT_TRUE(sceneProject->isModified);

    EXPECT_FALSE(lightingui::setBakeSetting(project.get(), sceneId, "bake_max_atlas_size", 1000, &error));
    EXPECT_NE(error.find("512, 1024, 2048 or 4096"), std::string::npos) << error;
    EXPECT_FALSE(lightingui::setBakeSetting(project.get(), sceneId, "bake_reflection_bounces", 4, &error));
    EXPECT_NE(error.find("1 to 3"), std::string::npos) << error;
    EXPECT_TRUE(lightingui::setBakeSetting(project.get(), sceneId, "bake_mask_channels", 12, &error)) << "the value it has";
    EXPECT_EQ(history->position(), before + edits.size()) << "a refused or unchanged value is no step";
    EXPECT_EQ(scene->getBakeMaxAtlasSize(), 1024);

    for (size_t i = 0; i < edits.size(); i++) ASSERT_TRUE(history->undo());
    EXPECT_EQ(scene->getBakeTexelsPerMeter(), 32.0f);
    EXPECT_EQ(scene->getBakeMaxAtlasSize(), 2048);
    EXPECT_EQ(scene->getBakeMaskChannels(), 8);
    EXPECT_EQ(scene->getBakeBounceChannels(), 4);
    EXPECT_EQ(scene->getBakeBounceSamples(), 32);
    EXPECT_EQ(scene->getBakeDepthTileSize(), 64);
    EXPECT_FALSE(scene->getBakeIndirect());
    EXPECT_EQ(scene->getBakeIndirectBounces(), 2);
    EXPECT_EQ(scene->getBakeSkySamples(), 128);
    EXPECT_EQ(scene->getBakeIndirectResolution(), 4.0f);
    EXPECT_EQ(scene->getBakeLightProbes(), 0);
    EXPECT_EQ(scene->getBakeProbeSpacing(), 2.0f);
    EXPECT_EQ(scene->getBakeMaxProbes(), 2048);
    EXPECT_EQ(scene->getBakeReflectionBounces(), 1);
}

// docs/specs/baked-probes-and-indirect.md R11: GameObject > Light > Light Probe Group is one undo step
TEST_F(LightingWindowTest, LightProbeGroupCreatesInOneStep){
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t before = history->position();
    auto* command = new CreateEntityCmd(project.get(), sceneId, "Light Probe Group", EntityCreationType::LIGHT_PROBE_GROUP);
    ASSERT_TRUE(history->addCommandNoMerge(command));
    const Entity group = command->getEntity();
    EXPECT_EQ(history->position(), before + 1);
    ASSERT_TRUE(scene->isEntityCreated(group));
    const LightProbeGroupComponent* box = scene->findComponent<LightProbeGroupComponent>(group);
    ASSERT_NE(box, nullptr);
    EXPECT_EQ(box->size, Vector3(10.0f, 4.0f, 10.0f));
    EXPECT_EQ(box->spacing, 1.0f);
    EXPECT_NE(scene->findComponent<Transform>(group), nullptr);
    ASSERT_TRUE(history->undo());
    EXPECT_FALSE(scene->isEntityCreated(group));
}

// R67: the Mesh Inspector's Fix turns on the model's Generate Lightmap UVs, one step of the project's history
TEST_F(LightingWindowTest, ModelFixTurnsOnGenerateLightmapUvs){
    const std::string model = "lighting-ui/crate.glb";
    const fs::path file = project->getAssetsPath() / model;
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << "glTF";
    CommandHistory* history = project->getProjectCommandHistory();
    const size_t before = history->position();
    std::string error;
    ASSERT_TRUE(lightingui::generateLightmapUvs(project.get(), model, &error)) << error;
    EXPECT_EQ(history->position(), before + 1);
    YAML::Node section = SetAssetMetaCmd::read(file, ModelImportSettings::metaKey);
    ASSERT_TRUE(section && section["generateLightmapUvs"]) << "the model's import settings";
    EXPECT_TRUE(section["generateLightmapUvs"].as<bool>());
    EXPECT_FALSE(lightingui::generateLightmapUvs(project.get(), model, &error)) << "already on";
    EXPECT_EQ(history->position(), before + 1) << "no second step";
    ASSERT_TRUE(history->undo());
    section = SetAssetMetaCmd::read(file, ModelImportSettings::metaKey);
    EXPECT_FALSE(section && section.IsMap() && section["generateLightmapUvs"]) << "undone";
}

// R65: the status line says each state, and why a light needs a bake
TEST_F(LightingWindowTest, StatusLineSaysTheLightsState){
    LightBakeLightStatus status;
    EXPECT_EQ(lightingui::lightStatusText(nullptr), "Not baked") << "a light the check has not seen";
    status.state = LightBakeState::NOT_BAKED;
    EXPECT_EQ(lightingui::lightStatusText(&status), "Not baked");
    status.state = LightBakeState::BAKED;
    EXPECT_EQ(lightingui::lightStatusText(&status), "Baked");
    status.state = LightBakeState::OVERFLOWED;
    EXPECT_EQ(lightingui::lightStatusText(&status), "No free shadow mask channel");
    status.state = LightBakeState::STALE;
    status.reasons = LIGHT_STALE_LIGHT_MOVED;
    status.movedBy = 0.43f;
    EXPECT_EQ(lightingui::lightStatusText(&status), "Needs a bake: moved 0.4 m since the bake");
    status.movedBy = 0.05f;
    EXPECT_EQ(lightingui::lightStatusText(&status), "Needs a bake: moved 0.05 m since the bake");
    status.reasons = LIGHT_STALE_LIGHT_RANGE | LIGHT_STALE_MESH_ADDED;
    EXPECT_EQ(lightingui::lightStatusText(&status), "Needs a bake: its Range grew, a mesh was added in its range");
    status.reasons = LIGHT_STALE_SETTINGS_CHANGED;
    EXPECT_EQ(lightingui::lightStatusText(&status), "Needs a bake: the bake settings changed");
    // every reason has its words
    for (int bit = 0; bit < LIGHT_STALE_REASON_COUNT; bit++)
        EXPECT_FALSE(lightingui::staleReasonText(1u << bit, 1.0f).empty()) << lightStaleReasonName(1u << bit);
}

}  // namespace LightingWindowTest_cpp
