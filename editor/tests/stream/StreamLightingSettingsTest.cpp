// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// docs/specs/S105-baked-dynamic-lighting.md R82, R83 (AC24): the scene's baked lighting reference
// and bake settings in a scene file, written only away from their defaults, with no version bump,
// and edited through the scene property command (undoable)

#include "Catalog.h"
#include "Project.h"
#include "Scene.h"
#include "Stream.h"
#include "command/type/ScenePropertyCmd.h"
#include "component/LightProbeGroupComponent.h"
#include "component/MeshComponent.h"
#include "component/ReflectionProbeComponent.h"
#include "component/Transform.h"

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <limits>
#include <string>

namespace StreamLightingSettingsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace stream_lighting_settings_test {

    std::string dumpScene(Scene* scene) {
        return YAML::Dump(Stream::encodeScene(scene));
    }

    const Guid kBakeGuid = Guid::parse("0123456789abcdef0123456789abcdef");

    void setEverySetting(Scene& scene) {
        scene.setBakedLighting(AssetRef("Levels/Main/LightBake-Main.lightbake", kBakeGuid));
        scene.setBakeTexelsPerMeter(12.5f);
        scene.setBakeMaxAtlasSize(4096);
        scene.setBakeMaskChannels(16);
        scene.setBakeBounceChannels(0);
        scene.setBakeBounceSamples(128);
        scene.setBakeDepthTileSize(32);
    }

    void expectDefaults(const Scene& scene) {
        const SceneSettings defaults;
        EXPECT_FALSE(scene.getBakedLighting().isSet());
        EXPECT_EQ(scene.getBakeTexelsPerMeter(), defaults.bakeTexelsPerMeter);
        EXPECT_EQ(scene.getBakeMaxAtlasSize(), defaults.bakeMaxAtlasSize);
        EXPECT_EQ(scene.getBakeMaskChannels(), defaults.bakeMaskChannels);
        EXPECT_EQ(scene.getBakeBounceChannels(), defaults.bakeBounceChannels);
        EXPECT_EQ(scene.getBakeBounceSamples(), defaults.bakeBounceSamples);
        EXPECT_EQ(scene.getBakeDepthTileSize(), defaults.bakeDepthTileSize);
    }

}
using namespace stream_lighting_settings_test;

// docs/specs/cortao.md R9, R15. Old scenes and Play snapshots have just the original
// four fields, including finite values outside today's sliders.
TEST(StreamLightingTest, SSAORestoresClassicFromPlaySnapshot) {
    Project project;
    Scene scene;
    SceneProject owner;
    owner.id = 9105;
    owner.sceneType = SceneType::SCENE_3D;
    owner.scene = &scene;
    Stream::decodeScene(&scene, YAML::Load("{ssaoEnabled: true, ssaoRadius: 123, ssaoIntensity: 7, ssaoBias: -0.5}"));
    scene.setSSAODebug(true);
    owner.playStateSnapshot = Stream::encodePlaySnapshot(nullptr, &owner);
    const YAML::Node before = owner.playStateSnapshot["scene"];
    for (const char* key : {"ssaoMethod", "ssaoQuality", "ssaoCombine", "ssaoBentNormals", "ssaoTemporal",
                            "ssaoHalfResolution", "ssaoDepthPyramid", "ssaoDebug"}) {
        EXPECT_FALSE(before[key]) << key;
    }
    EXPECT_TRUE(before["ssaoEnabled"].as<bool>());
    EXPECT_FLOAT_EQ(before["ssaoRadius"].as<float>(), 123.0f);
    EXPECT_FLOAT_EQ(before["ssaoIntensity"].as<float>(), 7.0f);
    EXPECT_FLOAT_EQ(before["ssaoBias"].as<float>(), -0.5f);

    scene.setSSAOMethod(SSAOMethod::CORTAO);
    scene.setSSAOQuality(SSAOQuality::HIGH);
    scene.setSSAOCombine(SSAOCombine::MINIMUM);
    scene.setSSAOBentNormals(true);
    scene.setSSAOTemporal(true);
    scene.setSSAOHalfResolution(true);
    scene.setSSAODepthPyramid(true);
    const YAML::Node saved = YAML::Load(dumpScene(&scene));
    EXPECT_EQ(saved["ssaoMethod"].as<std::string>(), "cortao");
    EXPECT_EQ(saved["ssaoQuality"].as<std::string>(), "high");
    EXPECT_EQ(saved["ssaoCombine"].as<std::string>(), "minimum");
    for (const char* key : {"ssaoBentNormals", "ssaoTemporal", "ssaoHalfResolution", "ssaoDepthPyramid"})
        EXPECT_TRUE(saved[key].as<bool>()) << key;
    EXPECT_FALSE(saved["ssaoDebug"]);
    Scene read;
    Stream::decodeScene(&read, saved);
    EXPECT_EQ(read.getSSAOMethod(), SSAOMethod::CORTAO);
    EXPECT_EQ(read.getSSAOQuality(), SSAOQuality::HIGH);
    EXPECT_EQ(read.getSSAOCombine(), SSAOCombine::MINIMUM);
    EXPECT_TRUE(read.isSSAOBentNormals());
    EXPECT_TRUE(read.isSSAOTemporal());
    EXPECT_TRUE(read.isSSAOHalfResolution());
    EXPECT_TRUE(read.isSSAODepthPyramid());
    EXPECT_FALSE(read.isSSAODebug());
    EXPECT_FLOAT_EQ(read.getSSAOBias(), -0.5f);

    // Inactive options remain authored, including when a scene starts disabled.
    read.setSSAOMethod(SSAOMethod::CLASSIC);
    read.setSSAOEnabled(false);
    const YAML::Node hidden = Stream::encodeScene(&read);
    EXPECT_FALSE(hidden["ssaoMethod"]);
    EXPECT_EQ(hidden["ssaoQuality"].as<std::string>(), "high");
    EXPECT_TRUE(hidden["ssaoTemporal"].as<bool>());

    scene.setSSAOEnabled(false);
    scene.setSSAORadius(0.25f);
    scene.setSSAOIntensity(1.0f);
    scene.setSSAOBias(0.0f);
    scene.setSSAODebug(false);
    ASSERT_TRUE(project.restorePlaySnapshot(&owner));
    EXPECT_TRUE(scene.isSSAODebug());
    EXPECT_EQ(scene.getSSAOMethod(), SSAOMethod::CLASSIC);
    EXPECT_EQ(scene.getSSAOQuality(), SSAOQuality::MEDIUM);
    EXPECT_EQ(scene.getSSAOCombine(), SSAOCombine::MULTIPLY);
    EXPECT_FALSE(scene.isSSAOBentNormals());
    EXPECT_FALSE(scene.isSSAOTemporal());
    EXPECT_FALSE(scene.isSSAOHalfResolution());
    EXPECT_FALSE(scene.isSSAODepthPyramid());
    EXPECT_EQ(dumpScene(&scene), YAML::Dump(before));
}

TEST(StreamLightingTest, SSAOEditsAreUndoable) {
    Project project;
    Scene scene;
    constexpr uint32_t sceneId = 9106;
    SceneProject& owner = project.getScenes().emplace_back();
    owner.id = sceneId;
    owner.name = "Lighting";
    owner.sceneType = SceneType::SCENE_3D;
    owner.scene = &scene;
    auto check = [&](const char* key, auto initial, auto value, auto read) {
        SCOPED_TRACE(key);
        using T = decltype(initial);
        EXPECT_EQ(Catalog::getScenePropertyDefault<T>(key), initial);
        ScenePropertyCmd<T> edit(&project, sceneId, key, value);
        EXPECT_EQ(edit.describe().find("Set SSAO "), 0u);
        ASSERT_TRUE(edit.execute());
        EXPECT_TRUE(owner.isModified);
        EXPECT_EQ((scene.*read)(), value);
        EXPECT_EQ(Catalog::getSceneProperty<T>(&scene, key), value);
        edit.undo();
        EXPECT_FALSE(owner.isModified);
        EXPECT_EQ((scene.*read)(), initial);
    };
    check("ssao_method", SSAOMethod::CLASSIC, SSAOMethod::CORTAO, &Scene::getSSAOMethod);
    check("ssao_quality", SSAOQuality::MEDIUM, SSAOQuality::LOW, &Scene::getSSAOQuality);
    check("ssao_combine", SSAOCombine::MULTIPLY, SSAOCombine::MINIMUM, &Scene::getSSAOCombine);
    check("ssao_bent_normals", false, true, &Scene::isSSAOBentNormals);
    check("ssao_temporal", false, true, &Scene::isSSAOTemporal);
    check("ssao_half_resolution", false, true, &Scene::isSSAOHalfResolution);
    check("ssao_depth_pyramid", false, true, &Scene::isSSAODepthPyramid);
    owner.scene = nullptr;
}

TEST(StreamLightingTest, SSAOIgnoresInvalidValuesFromScripts) {
    Scene scene;
    scene.setSSAOMethod(SSAOMethod::CORTAO);
    scene.setSSAOQuality(SSAOQuality::LOW);
    scene.setSSAOCombine(SSAOCombine::MINIMUM);
    scene.setSSAOMethod(static_cast<SSAOMethod>(2));
    scene.setSSAOQuality(static_cast<SSAOQuality>(-1));
    scene.setSSAOCombine(static_cast<SSAOCombine>(99));
    scene.setSSAORadius(std::numeric_limits<float>::infinity());
    scene.setSSAOIntensity(std::numeric_limits<float>::quiet_NaN());
    scene.setSSAOBias(-std::numeric_limits<float>::infinity());
    EXPECT_EQ(scene.getSSAOMethod(), SSAOMethod::CORTAO);
    EXPECT_EQ(scene.getSSAOQuality(), SSAOQuality::LOW);
    EXPECT_EQ(scene.getSSAOCombine(), SSAOCombine::MINIMUM);
    const SceneSettings defaults;
    EXPECT_FLOAT_EQ(scene.getSSAORadius(), defaults.ssaoRadius);
    EXPECT_FLOAT_EQ(scene.getSSAOIntensity(), defaults.ssaoIntensity);
    EXPECT_FLOAT_EQ(scene.getSSAOBias(), defaults.ssaoBias);
}

TEST(StreamLightingTest, SceneSettingsOmitIfDefault) {
    Scene scene;
    const YAML::Node node = Stream::encodeScene(&scene);
    for (const char* key : {"bakedLighting", "bakedLightingGuid", "bakeTexelsPerMeter", "bakeMaxAtlasSize", "bakeMaskChannels",
                            "bakeBounceChannels", "bakeBounceSamples", "bakeDepthTileSize"}) {
        EXPECT_FALSE(node[key]) << key << " is written at its default";
    }
}

TEST(StreamLightingTest, SceneSettingsRoundTrip) {
    Scene scene;
    setEverySetting(scene);
    const YAML::Node node = Stream::encodeScene(&scene);
    EXPECT_EQ(node["bakedLighting"].as<std::string>(), "Levels/Main/LightBake-Main.lightbake");
    EXPECT_EQ(node["bakedLightingGuid"].as<std::string>(), kBakeGuid.str());

    Scene read;
    Stream::decodeScene(&read, YAML::Load(dumpScene(&scene)));
    EXPECT_EQ(read.getBakedLighting(), scene.getBakedLighting());
    EXPECT_FLOAT_EQ(read.getBakeTexelsPerMeter(), 12.5f);
    EXPECT_EQ(read.getBakeMaxAtlasSize(), 4096);
    EXPECT_EQ(read.getBakeMaskChannels(), 16);
    EXPECT_EQ(read.getBakeBounceChannels(), 0);
    EXPECT_EQ(read.getBakeBounceSamples(), 128);
    EXPECT_EQ(read.getBakeDepthTileSize(), 32);
    EXPECT_EQ(dumpScene(&read), dumpScene(&scene));

    // a value no editor writes reads as the nearest allowed one
    YAML::Node edited = YAML::Load(dumpScene(&scene));
    edited["bakeMaxAtlasSize"] = 3000;
    edited["bakeTexelsPerMeter"] = 900;
    Stream::decodeScene(&read, edited);
    EXPECT_EQ(read.getBakeMaxAtlasSize(), 2048);
    EXPECT_FLOAT_EQ(read.getBakeTexelsPerMeter(), 256.0f);
}

// R82: a scene saved before S105 has none of the keys: it loads at the defaults, even into a scene
// that held other values (Play's restore reuses one), and saves back as it was
TEST(StreamLightingTest, OldSceneLoadsUnchanged) {
    Scene plain;
    const std::string before = dumpScene(&plain);
    EXPECT_EQ(before.find("bake"), std::string::npos) << "the settings of a scene from before S105";

    Scene reused;
    setEverySetting(reused);
    Stream::decodeScene(&reused, YAML::Load(before));
    expectDefaults(reused);
    EXPECT_EQ(dumpScene(&reused), before);
}

// R66: the settings are scene properties (snake case), edited through the one undoable command
TEST(StreamLightingTest, SceneSettingsEditsAreUndoable) {
    Project project;
    Scene scene;
    SceneProject sceneProject;
    sceneProject.id = 9104;
    sceneProject.name = "Lighting";
    sceneProject.scene = &scene;
    project.getScenes().push_back(std::move(sceneProject));
    const uint32_t sceneId = 9104;

    ScenePropertyCmd<int> atlas(&project, sceneId, "bake_max_atlas_size", 1024);
    ASSERT_TRUE(atlas.execute());
    EXPECT_EQ(scene.getBakeMaxAtlasSize(), 1024);
    ScenePropertyCmd<float> density(&project, sceneId, "bake_texels_per_meter", 8.0f);
    ASSERT_TRUE(density.execute());
    EXPECT_EQ(scene.getBakeTexelsPerMeter(), 8.0f);
    ScenePropertyCmd<AssetRef> bake(&project, sceneId, "baked_lighting", AssetRef("Lighting/LightBake-Lighting.lightbake", kBakeGuid));
    ASSERT_TRUE(bake.execute());
    EXPECT_EQ(scene.getBakedLighting().guid, kBakeGuid);
    EXPECT_EQ(Catalog::getSceneProperty<int>(&scene, "bake_mask_channels"), 8);
    EXPECT_TRUE(project.getScene(sceneId)->isModified);

    bake.undo();
    density.undo();
    atlas.undo();
    expectDefaults(scene);
    EXPECT_FALSE(project.getScene(sceneId)->isModified);

    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_max_atlas_size"), 2048);
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_mask_channels"), 8);
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_bounce_channels"), 4);
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_bounce_samples"), 32);
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_depth_tile_size"), 64);
    EXPECT_EQ(Catalog::getScenePropertyDefault<float>("bake_texels_per_meter"), 32.0f);
    EXPECT_FALSE(Catalog::getScenePropertyDefault<AssetRef>("baked_lighting").isSet());
    project.getScene(sceneId)->scene = nullptr;
}

// docs/specs/baked-probes-and-indirect.md R1, R10, R23, R59 (AC1): the Baked Indirect, Light Probes and
// Reflection Bounces settings are optional keys, omitted at their defaults, snapped when out of range
TEST(StreamLightingTest, IndirectAndProbeSettingsRoundTrip) {
    Scene plain;
    const YAML::Node defaults = Stream::encodeScene(&plain);
    for (const char* key : {"bakeIndirect", "bakeIndirectBounces", "bakeSkySamples", "bakeIndirectResolution", "bakeLightProbes",
                            "bakeProbeSpacing", "bakeMaxProbes", "bakeReflectionBounces"}) {
        EXPECT_FALSE(defaults[key]) << key << " is written at its default";
    }
    Scene scene;
    scene.setBakeIndirect(true);
    scene.setBakeIndirectBounces(3);
    scene.setBakeSkySamples(512);
    scene.setBakeIndirectResolution(2.5f);
    scene.setBakeLightProbes((int)LightProbeBakeMode::AUTO);
    scene.setBakeProbeSpacing(3.0f);
    scene.setBakeMaxProbes(1000);
    scene.setBakeReflectionBounces(2);
    const YAML::Node node = Stream::encodeScene(&scene);
    EXPECT_EQ(node["bakeLightProbes"].as<std::string>(), "auto");
    Scene read;
    Stream::decodeScene(&read, YAML::Load(dumpScene(&scene)));
    EXPECT_TRUE(read.getBakeIndirect());
    EXPECT_EQ(read.getBakeIndirectBounces(), 3);
    EXPECT_EQ(read.getBakeSkySamples(), 512);
    EXPECT_FLOAT_EQ(read.getBakeIndirectResolution(), 2.5f);
    EXPECT_EQ(read.getBakeLightProbes(), (int)LightProbeBakeMode::AUTO);
    EXPECT_FLOAT_EQ(read.getBakeProbeSpacing(), 3.0f);
    EXPECT_EQ(read.getBakeMaxProbes(), 1000);
    EXPECT_EQ(read.getBakeReflectionBounces(), 2);
    EXPECT_EQ(dumpScene(&read), dumpScene(&scene));

    YAML::Node edited = YAML::Load(dumpScene(&scene));
    edited["bakeIndirectBounces"] = 9;
    edited["bakeSkySamples"] = 2;
    edited["bakeLightProbes"] = "sometimes";
    Stream::decodeScene(&read, edited);
    EXPECT_EQ(read.getBakeIndirectBounces(), 4);
    EXPECT_EQ(read.getBakeSkySamples(), 16);
    EXPECT_EQ(read.getBakeLightProbes(), (int)LightProbeBakeMode::OFF) << "an unknown name reads as off";

    EXPECT_FALSE(Catalog::getScenePropertyDefault<bool>("bake_indirect"));
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_indirect_bounces"), 2);
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_sky_samples"), 128);
    EXPECT_EQ(Catalog::getScenePropertyDefault<float>("bake_indirect_resolution"), 4.0f);
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_light_probes"), 0);
    EXPECT_EQ(Catalog::getScenePropertyDefault<float>("bake_probe_spacing"), 2.0f);
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_max_probes"), 2048);
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("bake_reflection_bounces"), 1);
}

// R16, R2, R22, R11 (AC1): a mesh's Light Probes, a material's Emission Global Illumination, a Baked
// Reflection Probe and a Light Probe Group are written away from their defaults and read back
TEST(StreamLightingTest, ProbeAndEmissionFieldsRoundTrip) {
    Scene scene;
    const Entity mesh = scene.createEntity();
    scene.addComponent<Transform>(mesh, Transform());
    scene.addComponent<MeshComponent>(mesh, MeshComponent());
    const Entity plain = scene.createEntity();
    scene.addComponent<Transform>(plain, Transform());
    scene.addComponent<MeshComponent>(plain, MeshComponent());
    const Entity probe = scene.createEntity();
    scene.addComponent<Transform>(probe, Transform());
    ReflectionProbeComponent baked;
    baked.mode = ReflectionProbeMode::BAKED;
    scene.addComponent<ReflectionProbeComponent>(probe, baked);
    const Entity group = scene.createEntity();
    scene.addComponent<Transform>(group, Transform());
    LightProbeGroupComponent box;
    box.size = Vector3(6, 3, 8);
    box.spacing = 0.75f;
    scene.addComponent<LightProbeGroupComponent>(group, box);
    MeshComponent& m = scene.getComponent<MeshComponent>(mesh);
    m.numSubmeshes = 1;
    scene.getComponent<MeshComponent>(plain).numSubmeshes = 1;
    m.lightProbeUsage = LightProbeUsage::OFF;
    m.submeshes[0].material.emissionGI = MaterialEmissionGI::NONE;

    std::string text;
    YAML::Node entities(YAML::NodeType::Sequence);
    for (Entity entity : {mesh, plain, probe, group}){
        const YAML::Node node = Stream::encodeEntity(entity, &scene);
        text += YAML::Dump(node) + "\n";
        entities.push_back(node);
    }
    EXPECT_NE(text.find("lightProbeUsage: off"), std::string::npos) << text;
    EXPECT_NE(text.find("emissionGI: none"), std::string::npos);
    EXPECT_NE(text.find("mode: baked"), std::string::npos);
    EXPECT_NE(text.find("lightprobegroup"), std::string::npos);
    // the defaults leave no key: one mesh wrote each once
    EXPECT_EQ(text.find("lightProbeUsage"), text.rfind("lightProbeUsage"));
    EXPECT_EQ(text.find("emissionGI"), text.rfind("emissionGI"));

    Scene read;
    for (const YAML::Node& node : entities) Stream::decodeEntity(YAML::Load(YAML::Dump(node)), &read);
    auto meshes = read.getComponentArray<MeshComponent>();
    int off = 0, none = 0;
    for (size_t i = 0; i < meshes->size(); i++) {
        off += meshes->getComponentFromIndex(i).lightProbeUsage == LightProbeUsage::OFF ? 1 : 0;
        none += meshes->getComponentFromIndex(i).submeshes[0].material.emissionGI == MaterialEmissionGI::NONE ? 1 : 0;
    }
    EXPECT_EQ(off, 1);
    EXPECT_EQ(none, 1);
    auto probes = read.getComponentArray<ReflectionProbeComponent>();
    ASSERT_EQ(probes->size(), 1u);
    EXPECT_EQ(probes->getComponentFromIndex(0).mode, ReflectionProbeMode::BAKED);
    auto groups = read.getComponentArray<LightProbeGroupComponent>();
    ASSERT_EQ(groups->size(), 1u);
    EXPECT_EQ(groups->getComponentFromIndex(0).size, Vector3(6, 3, 8));
    EXPECT_FLOAT_EQ(groups->getComponentFromIndex(0).spacing, 0.75f);
}

}  // namespace StreamLightingSettingsTest_cpp
