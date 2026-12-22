// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Presets (docs/specs/scene-check-presets-build-content.md R6-R11, R32-R34, AC6-AC8, AC11, AC17): the
// .preset format (unknown keys kept, a missing excluded list, an unknown component), saving from a
// component (GameObject references left out, asset references kept, one undo step), applying (the
// excluded properties and the target's own references kept, one undo step, the type named on a
// mismatch), the Preset Manager's defaults on Add Component (filter, first match, undo and redo, a
// missing preset warned and skipped), project.yaml without the key, presets never shipping and their
// references in the dependency index.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "Engine.h"
#include "Project.h"
#include "Stream.h"
#include "TempDir.h"
#include "asset/AssetIndex.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/AddComponentCmd.h"
#include "component/CameraFollowComponent.h"
#include "component/LightComponent.h"
#include "component/ModelComponent.h"
#include "component/ParticleSystemComponent.h"
#include "component/ScriptComponent.h"
#include "command/type/CreateEntityCmd.h"
#include "component/Transform.h"
#include "export/AssetStripping.h"
#include "preset/Preset.h"
#include "preset/PresetManagerCmd.h"
#include "util/EntityClipboard.h"
#include "util/Util.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace PresetTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    class PresetTest : public ::testing::Test {
    protected:
        jasperengine::test::TempDir dir;
        fs::path root;
        std::unique_ptr<Project> project;
        uint32_t sceneId = NULL_PROJECT_SCENE;

        void SetUp() override {
            jasperengine::editor::test::ensureEngine();
            Engine::pauseGameEvents(true);
            root = dir.path() / "project";
            fs::create_directories(root / ".jasperengine");
            fs::create_directories(root / "assets" / "textures");
            fs::create_directories(root / "lua");
            std::ofstream(root / "project.yaml") << "name: presets\nassetsDir: assets\nluaDir: lua\n";
            std::ofstream(root / "lua" / "patrol.lua", std::ios::binary)
                << "return { properties = {\n  { name = 'speed', type = 'float', default = 1 },\n"
                   "  { name = 'target', type = 'entity' },\n  { name = 'waypoints', type = 'list', of = 'entity' },\n} }\n";
            std::ofstream(root / "assets" / "textures" / "cookie.png", std::ios::binary) << "png";
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(root, false));
            std::string error;
            sceneId = project->createSceneNow("Main", SceneType::SCENE_3D, {}, false, UnsavedChoice::Discard, &error);
            ASSERT_NE(project->getScene(sceneId), nullptr) << error;
        }

        void TearDown() override {
            if (project) jasperengine::editor::test::closeProject(*project);
        }

        SceneProject* sceneProject() { return project->getScene(sceneId); }
        Scene* scene() { return sceneProject()->scene; }
        CommandHistory* history() { return CommandHandle::get(sceneId); }

        Entity make(const std::string& name) {
            const Entity entity = scene()->createEntity();
            scene()->setEntityName(entity, name);
            scene()->addComponent<Transform>(entity, Transform{});
            sceneProject()->entities.push_back(entity);
            return entity;
        }

        Entity light(const std::string& name, float intensity, Vector3 color) {
            const Entity entity = make(name);
            LightComponent component;
            component.intensity = intensity;
            component.color = color;
            scene()->addComponent<LightComponent>(entity, component);
            return entity;
        }

        LightComponent& lightOf(Entity entity) { return scene()->getComponent<LightComponent>(entity); }

        // a GameObject with patrol.lua (speed, target, waypoints)
        Entity patrol(const std::string& name) {
            const Entity entity = make(name);
            ScriptEntry entry;
            entry.type = ScriptType::LUA;
            entry.enabled = true;
            entry.path = "patrol.lua";
            entry.className = "patrol";
            std::vector<ScriptEntry> scripts = {entry};
            project->updateScriptProperties(sceneProject(), entity, scripts);
            ScriptComponent component;
            component.scripts = scripts;
            scene()->addComponent<ScriptComponent>(entity, component);
            return entity;
        }

        ScriptProperty& prop(Entity entity, const std::string& name) {
            for (ScriptEntry& entry : scene()->getComponent<ScriptComponent>(entity).scripts) {
                for (ScriptProperty& property : entry.properties) {
                    if (property.name == name) return property;
                }
            }
            ADD_FAILURE() << "no property " << name;
            static ScriptProperty none;
            return none;
        }

        Preset saved(const std::string& path, Entity source, ComponentType type, std::vector<std::string> excluded = {}) {
            Preset preset;
            std::string error;
            EXPECT_TRUE(presets::fromComponent(project.get(), sceneId, source, type, excluded, preset, error)) << error;
            EXPECT_TRUE(presets::save(project.get(), path, preset, error)) << error;
            Preset read;
            EXPECT_TRUE(presets::read(project.get(), path, read, error)) << error;
            return read;
        }
    };

}

// R6: the format round-trips, keeps what it does not know, and names an unknown component
TEST_F(PresetTest, RoundTripKeepsUnknownKeys) {
    const std::string text = "future: 1\npreset:\n  component: light\n  note: kept\n  values:\n    intensity: 3\n";
    Preset preset;
    std::string error;
    ASSERT_TRUE(presets::parse(text, preset, error)) << error;
    EXPECT_EQ(preset.type, ComponentType::LightComponent);
    EXPECT_TRUE(preset.excluded.empty()) << "a missing excluded list is empty";
    preset.excluded = {"color"};
    const std::string written = presets::encode(preset);
    Preset again;
    ASSERT_TRUE(presets::parse(written, again, error)) << error;
    EXPECT_EQ(again.excluded, std::vector<std::string>{"color"});
    EXPECT_EQ(again.values["intensity"].as<float>(), 3.0f);
    const YAML::Node node = YAML::Load(written);
    EXPECT_EQ(node["future"].as<int>(), 1);
    EXPECT_EQ(node["preset"]["note"].as<std::string>(), "kept");
}

TEST_F(PresetTest, UnknownComponentIsAnError) {
    Preset preset;
    std::string error;
    EXPECT_FALSE(presets::parse("preset:\n  component: nope\n  values: {}\n", preset, error));
    EXPECT_NE(error.find("nope"), std::string::npos) << error;
    EXPECT_FALSE(presets::parse("hello: 1\n", preset, error));
}

// R7, R8: a GameObject reference is left out, an asset reference kept; the save is one undo step
TEST_F(PresetTest, SaveDropsSceneReferencesKeepsAssetGuids) {
    const Entity target = make("Player");
    const Entity camera = make("Camera");
    CameraFollowComponent follow;
    follow.target = target;
    follow.offset = Vector3(1, 5, -9);
    scene()->addComponent<CameraFollowComponent>(camera, follow);
    const Preset preset = saved("Presets/Follow.preset", camera, ComponentType::CameraFollowComponent);
    EXPECT_FALSE(preset.values["target"] && preset.values["target"].as<uint64_t>(0) == target) << YAML::Dump(preset.values);
    EXPECT_EQ(scene()->getComponent<CameraFollowComponent>(camera).target, target) << "the source keeps its reference";
    EXPECT_TRUE(fs::exists(root / "assets" / "Presets" / "Follow.preset")) << "an assets-relative path lands in the assets folder";

    LightComponent cookie;
    cookie.intensity = 2.0f;
    const Entity lamp = make("Lamp");
    scene()->addComponent<LightComponent>(lamp, cookie);
    // an asset reference written with the file's GUID in the encode is kept as written
    Preset lit;
    std::string error;
    ASSERT_TRUE(presets::fromComponent(project.get(), sceneId, lamp, ComponentType::LightComponent, {}, lit, error)) << error;
    EXPECT_EQ(YAML::Dump(lit.values), YAML::Dump(EntityClipboard::encodeComponent(scene(), lamp, ComponentType::LightComponent)));
}

TEST_F(PresetTest, SaveIsOneUndoStep) {
    const Entity sun = light("Sun", 4.0f, Vector3(1, 0.9f, 0.8f));
    CommandHistory* projectHistory = project->getProjectCommandHistory();
    const size_t position = projectHistory->position();
    saved("Presets/Sun.preset", sun, ComponentType::LightComponent);
    EXPECT_EQ(projectHistory->position(), position + 1);
    ASSERT_TRUE(projectHistory->undo());
    EXPECT_FALSE(fs::exists(root / "assets" / "Presets" / "Sun.preset")) << "undo removes the file";
    // a component a preset cannot hold
    Preset preset;
    std::string error;
    EXPECT_FALSE(presets::fromComponent(project.get(), sceneId, sun, ComponentType::CameraFollowComponent, {}, preset, error));
    EXPECT_NE(error.find("has no"), std::string::npos) << error;
    EXPECT_FALSE(presets::fromComponent(project.get(), sceneId, sun, ComponentType::LightComponent, {"nope"}, preset, error));
    EXPECT_NE(error.find("intensity"), std::string::npos) << "the error lists the properties: " << error;
}

// R9: excluded properties keep each target's value; one undo step; references stay the target's own
TEST_F(PresetTest, ApplyKeepsExcludedProperties) {
    const Entity sun = light("Sun", 4.0f, Vector3(1, 0, 0));
    const Preset preset = saved("Presets/Sun.preset", sun, ComponentType::LightComponent, {"color"});
    const Entity a = light("A", 1.0f, Vector3(0, 1, 0));
    const Entity b = light("B", 2.0f, Vector3(0, 0, 1));
    std::string error;
    Command* command = presets::buildApply(project.get(), sceneId, {a, b}, preset, "Presets/Sun.preset", {}, error);
    ASSERT_NE(command, nullptr) << error;
    ASSERT_TRUE(history()->addCommandNoMerge(command));
    EXPECT_FLOAT_EQ(lightOf(a).intensity, 4.0f);
    EXPECT_FLOAT_EQ(lightOf(b).intensity, 4.0f);
    EXPECT_EQ(lightOf(a).color, Vector3(0, 1, 0)) << "an excluded property keeps the target's value";
    EXPECT_EQ(lightOf(b).color, Vector3(0, 0, 1));
    // an extra exclusion of the caller
    const Entity c = light("C", 9.0f, Vector3(1, 1, 1));
    command = presets::buildApply(project.get(), sceneId, {c}, preset, "Presets/Sun.preset", {"intensity"}, error);
    ASSERT_NE(command, nullptr) << error;
    ASSERT_TRUE(history()->addCommandNoMerge(command));
    EXPECT_FLOAT_EQ(lightOf(c).intensity, 9.0f);
}

TEST_F(PresetTest, ApplyIsOneUndoStep) {
    const Entity player = make("Player");
    const Entity source = make("Rig");
    CameraFollowComponent follow;
    follow.target = player;
    follow.offset = Vector3(0, 8, -2);
    scene()->addComponent<CameraFollowComponent>(source, follow);
    const Preset preset = saved("Presets/Follow.preset", source, ComponentType::CameraFollowComponent);
    const Entity own = make("Own Target");
    const Entity camera = make("Camera");
    CameraFollowComponent mine;
    mine.target = own;
    scene()->addComponent<CameraFollowComponent>(camera, mine);
    std::string error;
    Command* command = presets::buildApply(project.get(), sceneId, {camera}, preset, "Presets/Follow.preset", {}, error);
    ASSERT_NE(command, nullptr) << error;
    const size_t position = history()->position();
    ASSERT_TRUE(history()->addCommandNoMerge(command));
    EXPECT_EQ(history()->position(), position + 1);
    EXPECT_EQ(scene()->getComponent<CameraFollowComponent>(camera).offset, Vector3(0, 8, -2));
    EXPECT_EQ(scene()->getComponent<CameraFollowComponent>(camera).target, own) << "the target's own reference stays";
    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(scene()->getComponent<CameraFollowComponent>(camera).offset, CameraFollowComponent().offset);
}

TEST_F(PresetTest, ApplyToWrongTypeNamesThePresetType) {
    const Entity sun = light("Sun", 4.0f, Vector3(1, 0, 0));
    const Preset preset = saved("Presets/Sun.preset", sun, ComponentType::LightComponent);
    const Entity box = make("Box");
    std::string error;
    EXPECT_EQ(presets::buildApply(project.get(), sceneId, {box}, preset, "assets/Presets/Sun.preset", {}, error), nullptr);
    EXPECT_NE(error.find("is a Light preset"), std::string::npos) << error;
    EXPECT_NE(error.find("\"Box\" has no Light"), std::string::npos) << error;
}

// R10, R11: the first matching default applies in the add's own step; undo and redo
TEST_F(PresetTest, DefaultAppliesOnAddWithFilter) {
    const Entity source = light("Source", 7.0f, Vector3(1, 0.5f, 0));
    saved("Presets/Torch.preset", source, ComponentType::LightComponent);
    lightOf(source).intensity = 3.0f;
    saved("Presets/Lamp.preset", source, ComponentType::LightComponent);
    std::vector<DefaultPreset> rows;
    std::string error;
    ASSERT_TRUE(presets::managerFromJson(project.get(), mcp::Json::array({
        {{"component", "light"}, {"preset", "Presets/Torch.preset"}, {"filter", "torch*"}},
        {{"component", "Light"}, {"preset", "Presets/Lamp.preset"}}}), rows, error)) << error;
    project->setPresetManager(rows);

    const Entity torch = make("Torch 2");
    const Entity lamp = make("Desk");
    auto* addTorch = new AddComponentCmd(project.get(), sceneId, torch, ComponentType::LightComponent);
    addTorch->setApplyDefaultPresets(true);
    const size_t position = history()->position();
    ASSERT_TRUE(history()->addCommandNoMerge(addTorch));
    EXPECT_EQ(history()->position(), position + 1) << "the add and the preset are one step";
    EXPECT_FLOAT_EQ(lightOf(torch).intensity, 7.0f) << "the filter picks the Torch row";
    auto* addLamp = new AddComponentCmd(project.get(), sceneId, lamp, ComponentType::LightComponent);
    addLamp->setApplyDefaultPresets(true);
    ASSERT_TRUE(history()->addCommandNoMerge(addLamp));
    EXPECT_FLOAT_EQ(lightOf(lamp).intensity, 3.0f) << "no filter: every other GameObject";

    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(scene()->findComponent<LightComponent>(lamp), nullptr);
    ASSERT_TRUE(history()->redo());
    ASSERT_NE(scene()->findComponent<LightComponent>(lamp), nullptr);
    EXPECT_FLOAT_EQ(lightOf(lamp).intensity, 3.0f) << "redo adds it with the same values";

    // without the flag (an internal add) no preset applies
    const Entity plain = make("Torch Plain");
    ASSERT_TRUE(history()->addCommandNoMerge(new AddComponentCmd(project.get(), sceneId, plain, ComponentType::LightComponent)));
    EXPECT_FLOAT_EQ(lightOf(plain).intensity, LightComponent().intensity);

    // the manager's rows survive project.yaml
    ASSERT_TRUE(project->saveProjectFile());
    const YAML::Node written = YAML::LoadFile((root / "project.yaml").string());
    ASSERT_TRUE(written["presetManager"].IsSequence());
    EXPECT_EQ(presets::decodeManager(written["presetManager"]), project->getPresetManager());
}

TEST_F(PresetTest, MissingDefaultWarnsAndAddsPlain) {
    DefaultPreset row;
    row.component = "light";
    row.path = "assets/Presets/Gone.preset";
    project->setPresetManager({row});
    const Entity entity = make("Any");
    auto* add = new AddComponentCmd(project.get(), sceneId, entity, ComponentType::LightComponent);
    add->setApplyDefaultPresets(true);
    ASSERT_TRUE(history()->addCommandNoMerge(add));
    ASSERT_NE(scene()->findComponent<LightComponent>(entity), nullptr) << "the component is added all the same";
    EXPECT_FLOAT_EQ(lightOf(entity).intensity, LightComponent().intensity);
    std::vector<DefaultPreset> rows;
    std::string error;
    EXPECT_FALSE(presets::managerFromJson(project.get(), mcp::Json::array({{{"component", "light"}, {"preset", "Presets/Gone.preset"}}}), rows, error));
    EXPECT_NE(error.find("row 0"), std::string::npos) << error;
}

// R32: an old project.yaml has no presetManager and none is written
TEST_F(PresetTest, ProjectWithoutPresetManagerLoads) {
    EXPECT_TRUE(project->getPresetManager().empty());
    ASSERT_TRUE(project->saveProjectFile());
    std::ifstream in(root / "project.yaml");
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(text.find("presetManager"), std::string::npos) << text;
}

// R33, R34: a preset never ships, and its asset references are edges of the index
TEST_F(PresetTest, PresetsNeverShipAndTheirReferencesAreIndexed) {
    const std::string text = "preset:\n  component: mesh\n  values:\n    submeshes:\n      - material:\n          baseColorTexture:\n"
                             "            textureType: 2D\n            source: path\n            path: textures/cookie.png\n";
    std::ofstream(root / "assets" / "Cookie.preset", std::ios::binary) << text;
    const std::vector<DepEdge> edges = AssetIndex::extractFile(project->getAssetDatabase(), root, project->getAssetRoots(), "assets/Cookie.preset",
                                                               AssetType::Preset, Guid(1, 2));
    bool found = false;
    for (const DepEdge& edge : edges) found = found || edge.targetPath.find("textures/cookie.png") != std::string::npos;
    EXPECT_TRUE(found) << "the preset's texture is an edge of the index";
    EXPECT_TRUE(AssetIndex::isReferrerType(AssetType::Preset, "assets/Cookie.preset"));
    EXPECT_TRUE(Util::isPresetFile("assets/Cookie.preset"));
    EXPECT_FALSE(AssetStrippingPlan::isStrippable("assets/Cookie.preset", "assets")) << "never a stripped asset: never shipped at all";
}

// R24: the preset Inspector's Include box rewrites the file as one undo step
TEST_F(PresetTest, IncludeToggleRewritesFileWithUndo) {
    const Entity sun = light("Sun", 4.0f, Vector3(1, 0, 0));
    Preset preset = saved("Presets/Sun.preset", sun, ComponentType::LightComponent);
    CommandHistory* projectHistory = project->getProjectCommandHistory();
    const size_t position = projectHistory->position();
    preset.excluded.push_back("color");
    std::string error;
    ASSERT_TRUE(presets::save(project.get(), "assets/Presets/Sun.preset", preset, error, nullptr, "Exclude color in Preset")) << error;
    EXPECT_EQ(projectHistory->position(), position + 1);
    Preset read;
    ASSERT_TRUE(presets::read(project.get(), "Presets/Sun.preset", read, error)) << error;
    EXPECT_EQ(read.excluded, std::vector<std::string>{"color"});
    ASSERT_TRUE(projectHistory->undo());
    ASSERT_TRUE(presets::read(project.get(), "Presets/Sun.preset", read, error)) << error;
    EXPECT_TRUE(read.excluded.empty());
}

// R25: a Preset Manager edit is one undo step of the project history
TEST_F(PresetTest, PresetManagerRowEditIsUndoable) {
    const Entity sun = light("Sun", 4.0f, Vector3(1, 0, 0));
    saved("Presets/Sun.preset", sun, ComponentType::LightComponent);
    std::vector<DefaultPreset> rows;
    std::string error;
    ASSERT_TRUE(presets::managerFromJson(project.get(), mcp::Json::array({mcp::Json{{"component", "light"}, {"preset", "Presets/Sun.preset"}, {"filter", "Sun*"}}}), rows,
                                         error)) << error;
    CommandHistory* projectHistory = project->getProjectCommandHistory();
    ASSERT_TRUE(projectHistory->addCommand(new PresetManagerCmd(project.get(), rows, "Add Default Preset")));
    ASSERT_EQ(project->getPresetManager().size(), 1u);
    EXPECT_EQ(project->getPresetManager()[0].filter, "Sun*");
    EXPECT_FALSE(project->getPresetManager()[0].guid.empty()) << "the row keeps the preset's GUID";
    ASSERT_TRUE(projectHistory->undo());
    EXPECT_TRUE(project->getPresetManager().empty());
}

// Review fix (R25): undo and redo put the rows back after the preset file they name was deleted
TEST_F(PresetTest, PresetManagerUndoSurvivesADeletedPreset) {
    const Entity sun = light("Sun", 4.0f, Vector3(1, 0, 0));
    saved("Presets/Sun.preset", sun, ComponentType::LightComponent);
    std::vector<DefaultPreset> rows;
    std::string error;
    ASSERT_TRUE(presets::managerFromJson(project.get(), mcp::Json::array({mcp::Json{{"component", "light"}, {"preset", "Presets/Sun.preset"}}}), rows, error)) << error;
    CommandHistory* projectHistory = project->getProjectCommandHistory();
    ASSERT_TRUE(projectHistory->addCommand(new PresetManagerCmd(project.get(), rows, "Add Default Preset")));
    const std::vector<DefaultPreset> added = project->getPresetManager();
    ASSERT_TRUE(projectHistory->addCommand(new PresetManagerCmd(project.get(), {}, "Remove Default Preset")));
    std::filesystem::remove(root / "assets" / "Presets" / "Sun.preset");
    Preset gone;
    ASSERT_FALSE(presets::read(project.get(), "Presets/Sun.preset", gone, error)) << "the file is gone";

    ASSERT_TRUE(projectHistory->undo());
    EXPECT_EQ(project->getPresetManager(), added) << "the removed row is back, GUID included";
    ASSERT_TRUE(projectHistory->undo());
    EXPECT_TRUE(project->getPresetManager().empty());
    ASSERT_TRUE(projectHistory->redo());
    EXPECT_EQ(project->getPresetManager(), added) << "redo needs no file either";
    ASSERT_TRUE(projectHistory->redo());
    EXPECT_TRUE(project->getPresetManager().empty());
}

// Review fix (R7): GameObject references inside lists are dropped too: a particle system's collision
// planes and a script's list of targets; an apply keeps the target's own
TEST_F(PresetTest, SaveDropsReferenceListsApplyKeepsTheTargets) {
    const Entity floor = make("Floor");
    const Entity emitter = make("Emitter");
    ParticleSystemComponent particles;
    particles.collisionPlanes = {floor};
    scene()->addComponent<ParticleSystemComponent>(emitter, particles);
    const Preset sparks = saved("Presets/Sparks.preset", emitter, ComponentType::ParticleSystemComponent);
    EXPECT_FALSE(sparks.values["collisionPlanes"]) << YAML::Dump(sparks.values);
    const Entity wall = make("Wall");
    const Entity other = make("Other Emitter");
    ParticleSystemComponent mine;
    mine.collisionPlanes = {wall};
    scene()->addComponent<ParticleSystemComponent>(other, mine);
    std::string error;
    Command* command = presets::buildApply(project.get(), sceneId, {other}, sparks, "Presets/Sparks.preset", {}, error);
    ASSERT_NE(command, nullptr) << error;
    ASSERT_TRUE(history()->addCommandNoMerge(command));
    EXPECT_EQ(scene()->getComponent<ParticleSystemComponent>(other).collisionPlanes, std::vector<Entity>{wall});

    const Entity guard = patrol("Guard");
    prop(guard, "speed").value = 5.0f;
    prop(guard, "target").value = EntityReference{floor, 0};
    ScriptPropertyList points;
    points.items = {EntityReference{floor, 0}, EntityReference{wall, 0}};
    prop(guard, "waypoints").value = points;
    const Preset walker = saved("Presets/Walker.preset", guard, ComponentType::ScriptComponent);
    const std::string text = YAML::Dump(walker.values);
    for (const YAML::Node& property : walker.values["scripts"][0]["properties"]) {
        const std::string name = property["name"].as<std::string>();
        if (name == "target" || name == "waypoints") {
            EXPECT_FALSE(property["value"]) << name << ": " << text;
        }
    }
    const Entity sentry = patrol("Sentry");
    ScriptPropertyList own;
    own.items = {EntityReference{wall, 0}};
    prop(sentry, "waypoints").value = own;
    command = presets::buildApply(project.get(), sceneId, {sentry}, walker, "Presets/Walker.preset", {}, error);
    ASSERT_NE(command, nullptr) << error;
    ASSERT_TRUE(history()->addCommandNoMerge(command));
    EXPECT_FLOAT_EQ(std::get<float>(prop(sentry, "speed").value), 5.0f) << "the values apply";
    EXPECT_EQ(std::get<ScriptPropertyList>(prop(sentry, "waypoints").value), own) << "its own list stays";
}

// Review fix (R8): a Model is a preset too, applied through Paste Component Values' Model path
TEST_F(PresetTest, ModelPresetApplies) {
    const Entity ship = make("Ship");
    ModelComponent model;
    model.mergeStaticMeshes = true;
    model.preserveHierarchy = true;
    scene()->addComponent<ModelComponent>(ship, model);
    const Preset preset = saved("Presets/Ship.preset", ship, ComponentType::ModelComponent);
    const Entity boat = make("Boat");
    scene()->addComponent<ModelComponent>(boat, ModelComponent{});
    std::string error;
    Command* command = presets::buildApply(project.get(), sceneId, {boat}, preset, "Presets/Ship.preset", {"preserveHierarchy"}, error);
    ASSERT_NE(command, nullptr) << error;
    const size_t position = history()->position();
    ASSERT_TRUE(history()->addCommandNoMerge(command));
    EXPECT_EQ(history()->position(), position + 1);
    EXPECT_TRUE(scene()->getComponent<ModelComponent>(boat).mergeStaticMeshes);
    EXPECT_FALSE(scene()->getComponent<ModelComponent>(boat).preserveHierarchy) << "excluded";
    ASSERT_TRUE(history()->undo());
    EXPECT_FALSE(scene()->getComponent<ModelComponent>(boat).mergeStaticMeshes);
}

// Review fix (R11): GameObject > Create and create_entity apply the defaults of what they make,
// before the type's own settings, in the creation's undo step
TEST_F(PresetTest, DefaultAppliesOnCreate) {
    const Entity source = light("Source", 9.0f, Vector3(0.2f, 0.4f, 0.6f));
    saved("Presets/Bright.preset", source, ComponentType::LightComponent);
    std::vector<DefaultPreset> rows;
    std::string error;
    ASSERT_TRUE(presets::managerFromJson(project.get(), mcp::Json::array({{{"component", "light"}, {"preset", "Presets/Bright.preset"}}}), rows, error))
        << error;
    project->setPresetManager(rows);
    auto* create = new CreateEntityCmd(project.get(), sceneId, "Lamp", EntityCreationType::POINT_LIGHT);
    create->setApplyDefaultPresets(true);
    const size_t position = history()->position();
    ASSERT_TRUE(history()->addCommandNoMerge(create));
    EXPECT_EQ(history()->position(), position + 1);
    const Entity lamp = create->getEntity();
    EXPECT_EQ(lightOf(lamp).color, Vector3(0.2f, 0.4f, 0.6f)) << "the default preset applies";
    EXPECT_EQ(lightOf(lamp).type, LightType::POINT) << "what the Point Light sets itself wins";
    EXPECT_FLOAT_EQ(lightOf(lamp).intensity, 30.0f);
    ASSERT_TRUE(history()->undo());
    EXPECT_FALSE(scene()->isEntityCreated(lamp));
    ASSERT_TRUE(history()->redo());
    EXPECT_EQ(lightOf(lamp).color, Vector3(0.2f, 0.4f, 0.6f)) << "redo makes it with the same values";
}

}  // namespace PresetTest_cpp
