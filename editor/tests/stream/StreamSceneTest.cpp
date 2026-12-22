// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Scenes through Stream: the scene settings, entities with their components, and every
// .scene file of editor/tests/fixtures/scenes (copies of the tools/fixtures projects' scenes),
// which must load without an engine error and save back to the same YAML.

#include "component/MeshComponent.h"
#include "Project.h"
#include "component/LightComponent.h"
#include "component/Transform.h"
#include "Stream.h"
#include "support/EditorTestSupport.h"
#include "Catalog.h"
#include "StreamSchema.h"
#include "util/Angle.h"

#include "LogCapture.h"

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace stream_scene_snapshot_test {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::test;

namespace {

    std::string dumpScene(Scene* scene){
        return YAML::Dump(Stream::encodeScene(scene));
    }

    // a SceneProject (an editor scene) loaded from YAML, as Project::loadScene does it
    struct LoadedScene {
        std::unique_ptr<Scene> scene = std::make_unique<Scene>();
        SceneProject project;

        explicit LoadedScene(const YAML::Node& node){
            project.scene = scene.get();
            Stream::decodeSceneProject(&project, node, true);
            Stream::decodeSceneProjectEntities(nullptr, &project, node);
        }
        ~LoadedScene(){
            project.scene = nullptr;
        }

        std::string dump(){
            return YAML::Dump(Stream::encodeSceneProject(nullptr, &project));
        }
    };

    std::vector<std::string> fixtureScenes(){
        std::vector<std::string> names;
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(JASPER_TEST_SOURCE_DIR) / "fixtures" / "scenes", error)){
            if (entry.path().extension() == ".scene")
                names.push_back(entry.path().filename().string());
        }
        std::sort(names.begin(), names.end());
        return names;
    }

}

TEST(StreamScene, DefaultSceneSettingsRoundTrip){
    Scene scene;
    Scene read;
    Stream::decodeScene(&read, YAML::Load(dumpScene(&scene)));
    EXPECT_EQ(dumpScene(&read), dumpScene(&scene));
}

TEST(StreamScene, ChangedSceneSettingsRoundTrip){
    Scene scene;
    scene.setBackgroundColor(0.1f, 0.2f, 0.3f, 1.0f);
    scene.setLightState(LightState::ON);
    scene.setGravity3D(0.0f, -3.5f, 0.0f);
    Scene read;
    Stream::decodeScene(&read, YAML::Load(dumpScene(&scene)));
    EXPECT_EQ(read.getLightState(), LightState::ON);
    EXPECT_EQ(read.getGravity3D(), Vector3(0, -3.5f, 0));
    EXPECT_EQ(dumpScene(&read), dumpScene(&scene));
}

// the Ambient Color is kept linear for drawing: a load and save write back the digits that were
// read, not a linear-to-sRGB round trip of them (#504)
TEST(StreamScene, GlobalIlluminationColorKeepsItsDigits){
    int drifted = 0;
    for (int i = 1; i <= 1000; i++){
        const float value = (float)i / 1000.0f + 0.000310003f;
        Scene scene;
        scene.setGlobalIllumination(0.5f, Vector3(value, value * 0.5f, value * 0.25f));
        const std::string saved = dumpScene(&scene);
        Scene read;
        Stream::decodeScene(&read, YAML::Load(saved));
        if (dumpScene(&read) != saved || !(read.getGlobalIlluminationColor() == Vector3(value, value * 0.5f, value * 0.25f))) drifted++;
    }
    EXPECT_EQ(drifted, 0);
}

// water planar reflections (water-reflections spec 6.4): written only away from their defaults,
// read back; a scene without them takes the defaults
TEST(StreamScene, PlanarReflectionSettings){
    Scene plain;
    const std::string plainYaml = dumpScene(&plain);
    EXPECT_EQ(plainYaml.find("planarReflection"), std::string::npos) << "defaults are not written";
    EXPECT_EQ(plainYaml.find("maxPlanarReflections"), std::string::npos);

    Scene scene;
    scene.setPlanarReflectionResolution(PlanarReflectionResolution::QUARTER);
    scene.setPlanarReflectionLayers(0x5u);
    scene.setPlanarReflectionShadows(false);
    scene.setPlanarReflectionFarClip(120.0f);
    scene.setPlanarReflectionClipOffset(-0.02f);
    scene.setMaxPlanarReflections(3);
    Scene read;
    Stream::decodeScene(&read, YAML::Load(dumpScene(&scene)));
    EXPECT_EQ(read.getPlanarReflectionResolution(), PlanarReflectionResolution::QUARTER);
    EXPECT_EQ(read.getPlanarReflectionLayers(), 0x5u);
    EXPECT_FALSE(read.getPlanarReflectionShadows());
    EXPECT_FLOAT_EQ(read.getPlanarReflectionFarClip(), 120.0f);
    EXPECT_FLOAT_EQ(read.getPlanarReflectionClipOffset(), -0.02f);
    EXPECT_EQ(read.getMaxPlanarReflections(), 3);
    EXPECT_EQ(dumpScene(&read), dumpScene(&scene));

    // an old scene (none of the keys) over a changed one: the defaults
    Stream::decodeScene(&read, YAML::Load(plainYaml));
    const SceneSettings defaults;
    EXPECT_EQ(read.getPlanarReflectionResolution(), defaults.planarReflectionResolution);
    EXPECT_EQ(read.getPlanarReflectionLayers(), defaults.planarReflectionLayers);
    EXPECT_EQ(read.getPlanarReflectionShadows(), defaults.planarReflectionShadows);
    EXPECT_EQ(read.getMaxPlanarReflections(), defaults.maxPlanarReflections);

    // the setters keep values in range
    scene.setMaxPlanarReflections(9);
    EXPECT_EQ(scene.getMaxPlanarReflections(), 4);
    scene.setPlanarReflectionFarClip(-5.0f);
    EXPECT_FLOAT_EQ(scene.getPlanarReflectionFarClip(), 0.0f);
}

TEST(StreamScene, DecodeSceneWithoutASceneMakesOne){
    Scene source;
    std::unique_ptr<Scene> made(Stream::decodeScene(nullptr, Stream::encodeScene(&source)));
    ASSERT_NE(made, nullptr);
    EXPECT_EQ(dumpScene(made.get()), dumpScene(&source));
}

// A Play snapshot put back (Stream::decodeEntity's keepSameMeshes, docs/specs/S71-mesh-update-flags.md)

    struct Played {
        Scene scene;
        Entity entity = NULL_ENTITY;
        YAML::Node snapshot;

        Played() {
            entity = scene.createUserEntity();
            scene.setEntityName(entity, "Box");
            scene.addComponent<Transform>(entity, Transform{});
            MeshComponent mesh;
            mesh.worldAABB = AABB(Vector3(-1, -1, -1), Vector3(1, 1, 1));
            scene.addComponent<MeshComponent>(entity, mesh);
            snapshot = YAML::Load(YAML::Dump(Stream::encodeEntity(entity, &scene)));
            // what a Play leaves: moved, its bounds derived from that, and already loaded
            scene.getComponent<Transform>(entity).position = Vector3(5, 5, 5);
            scene.getComponent<MeshComponent>(entity).worldAABB = AABB(Vector3(4, 4, 4), Vector3(6, 6, 6));
            scene.getComponent<MeshComponent>(entity).needReload = false;
        }

        void restore(bool keepSameMeshes) {
            Stream::decodeEntity(snapshot, &scene, nullptr, nullptr, nullptr, NULL_ENTITY, false, true, nullptr, keepSameMeshes);
        }
    };

}

namespace stream_scene_snapshot_test {

TEST(StreamScene, SnapshotKeepsAMeshThatOnlyMoved){
    stream_scene_snapshot_test::Played played;
    played.restore(true);
    const MeshComponent& mesh = played.scene.getComponent<MeshComponent>(played.entity);
    EXPECT_EQ(played.scene.getComponent<Transform>(played.entity).position, Vector3(0, 0, 0));
    EXPECT_TRUE(played.scene.getComponent<Transform>(played.entity).needUpdate);
    EXPECT_FALSE(mesh.needReload);
    EXPECT_EQ(YAML::Dump(Stream::encodeAABB(mesh.worldAABB)), YAML::Dump(played.snapshot["components"]["mesh"]["worldAABB"]));
}

TEST(StreamScene, SnapshotDecodesAMeshAPlayChanged){
    stream_scene_snapshot_test::Played played;
    played.scene.getComponent<MeshComponent>(played.entity).castShadows = false;
    played.restore(true);
    const MeshComponent& mesh = played.scene.getComponent<MeshComponent>(played.entity);
    EXPECT_TRUE(mesh.castShadows);
    EXPECT_TRUE(mesh.needReload);
    EXPECT_EQ(YAML::Dump(Stream::encodeAABB(mesh.worldAABB)), YAML::Dump(played.snapshot["components"]["mesh"]["worldAABB"]));
}

// what the file held that this editor does not read stays, with the decode that keeps it
TEST(StreamScene, SnapshotDecodesAMeshWithKeysItDoesNotEncode){
    stream_scene_snapshot_test::Played played;
    played.snapshot["components"]["mesh"]["fromALaterEditor"] = 1;
    played.restore(true);
    EXPECT_TRUE(played.scene.getComponent<MeshComponent>(played.entity).needReload);
    EXPECT_TRUE(Stream::encodeEntity(played.entity, &played.scene)["components"]["mesh"]["fromALaterEditor"]);
    EXPECT_EQ(Stream::encodeEntity(played.entity, &played.scene)["components"]["mesh"]["fromALaterEditor"].as<int>(), 1);
}

// undo, prefab propagation and every other decode over a live Mesh: as ever
TEST(StreamScene, OtherDecodesReloadTheMeshTheyDecode){
    stream_scene_snapshot_test::Played played;
    played.restore(false);
    EXPECT_TRUE(played.scene.getComponent<MeshComponent>(played.entity).needReload);
}

TEST(StreamScene, EntityWithComponentsRoundTrips){
    Scene scene;
    const Entity entity = scene.createEntity();
    scene.setEntityName(entity, "Lamp");
    scene.addComponent<Transform>(entity, Transform{});
    LightComponent light;
    light.type = LightType::POINT;
    light.color = Vector3(1, 0.8f, 0.6f);
    scene.addComponent<LightComponent>(entity, light);
    const YAML::Node first = Stream::encodeEntity(entity, &scene);

    Scene other;
    const std::vector<Entity> read = Stream::decodeEntity(YAML::Load(YAML::Dump(first)), &other);
    ASSERT_EQ(read.size(), 1u);
    EXPECT_EQ(read[0], entity);
    EXPECT_EQ(other.getEntityName(entity), "Lamp");
    EXPECT_EQ(other.getComponent<LightComponent>(entity).type, LightType::POINT);
    EXPECT_EQ(YAML::Dump(Stream::encodeEntity(read[0], &other)), YAML::Dump(first));
}

TEST(StreamScene, ChildrenAreWrittenUnderTheirParent){
    Scene scene;
    const Entity parent = scene.createEntity();
    const Entity child = scene.createEntity();
    scene.addComponent<Transform>(parent, Transform{});
    scene.addComponent<Transform>(child, Transform{});
    scene.addEntityChild(parent, child, false);
    const YAML::Node node = Stream::encodeEntity(parent, &scene);
    ASSERT_TRUE(node["children"]);
    EXPECT_EQ(node["children"].size(), 1u);

    Scene other;
    const std::vector<Entity> read = Stream::decodeEntity(node, &other);
    EXPECT_EQ(read.size(), 2u);
    EXPECT_EQ(other.getComponent<Transform>(child).parent, parent);
}

TEST(StreamScene, DecodingATakenIdMakesANewEntity){
    Scene scene;
    const Entity entity = scene.createEntity();
    scene.addComponent<Transform>(entity, Transform{});
    const YAML::Node node = Stream::encodeEntity(entity, &scene);
    const std::vector<Entity> copy = Stream::decodeEntity(node, &scene);
    ASSERT_EQ(copy.size(), 1u);
    EXPECT_NE(copy[0], entity);
    EXPECT_TRUE(scene.isEntityCreated(copy[0]));
}

TEST(StreamScene, SceneProjectRoundTrips){
    Scene scene;
    SceneProject project;
    project.id = 7;
    project.name = "Level";
    project.scene = &scene;
    project.sceneType = SceneType::SCENE_2D;
    const Entity entity = scene.createEntity();
    scene.setEntityName(entity, "Player");
    scene.addComponent<Transform>(entity, Transform{});
    project.entities.push_back(entity);
    const std::string first = YAML::Dump(Stream::encodeSceneProject(nullptr, &project));
    project.scene = nullptr;

    LoadedScene loaded(YAML::Load(first));
    EXPECT_EQ(loaded.project.id, 7u);
    EXPECT_EQ(loaded.project.name, "Level");
    EXPECT_EQ(loaded.project.sceneType, SceneType::SCENE_2D);
    EXPECT_EQ(loaded.project.entities, std::vector<Entity>{entity});
    EXPECT_EQ(loaded.dump(), first);
}

class StreamFixtureScene : public ::testing::TestWithParam<std::string> {};

TEST_P(StreamFixtureScene, LoadsWithoutErrorsAndSavesTheSameYaml){
    const std::filesystem::path path = std::filesystem::path(JASPER_TEST_SOURCE_DIR) / "fixtures" / "scenes" / GetParam();
    const YAML::Node file = YAML::LoadFile(path.string());
    LoadedScene first(file);
    EXPECT_FALSE(first.project.entities.empty());
    EXPECT_NO_ENGINE_ERRORS();
    const std::string saved = first.dump();

    LoadedScene second(YAML::Load(saved));
    EXPECT_EQ(second.dump(), saved);
    EXPECT_EQ(second.project.entities, first.project.entities);
}

INSTANTIATE_TEST_SUITE_P(Fixtures, StreamFixtureScene, ::testing::ValuesIn(fixtureScenes()),
    [](const ::testing::TestParamInfo<std::string>& info){
        std::string name = info.param.substr(0, info.param.size() - 6);
        for (char& c : name){
            if (!std::isalnum(static_cast<unsigned char>(c)))
                c = '_';
        }
        return name;
    });

// the Water Wakes' map (water-boats spec 6.1): written only away from its defaults, read back; a
// scene without the keys takes the defaults
TEST(StreamScene, WaterWakeSettings){
    Scene plain;
    const std::string plainYaml = dumpScene(&plain);
    EXPECT_EQ(plainYaml.find("waterWake"), std::string::npos) << "defaults are not written";

    Scene scene;
    scene.setWaterWakeResolution(WaterWakeResolution::HIGH);
    scene.setWaterWakeArea(32.0f);
    scene.setWaterWakeFade(4.0f);
    Scene read;
    Stream::decodeScene(&read, YAML::Load(dumpScene(&scene)));
    EXPECT_EQ(read.getWaterWakeResolution(), WaterWakeResolution::HIGH);
    EXPECT_FLOAT_EQ(read.getWaterWakeArea(), 32.0f);
    EXPECT_FLOAT_EQ(read.getWaterWakeFade(), 4.0f);
    EXPECT_EQ(dumpScene(&read), dumpScene(&scene));

    Stream::decodeScene(&read, YAML::Load(plainYaml));
    const SceneSettings defaults;
    EXPECT_EQ(read.getWaterWakeResolution(), defaults.waterWakeResolution);
    EXPECT_FLOAT_EQ(read.getWaterWakeArea(), defaults.waterWakeArea);
    EXPECT_FLOAT_EQ(read.getWaterWakeFade(), defaults.waterWakeFade);

    // the setters keep values in range
    read.setWaterWakeArea(2.0f);
    EXPECT_FLOAT_EQ(read.getWaterWakeArea(), 8.0f);
    read.setWaterWakeFade(1000.0f);
    EXPECT_FLOAT_EQ(read.getWaterWakeFade(), 120.0f);
}

// S92 R37: the screen HTML UI documents' render mode and MSAA samples: written only away from
// their defaults (Screen Space - Overlay, 0 = the project's), read back; a scene without the keys
// takes the defaults; a sample count that is not 0, 1, 2, 4 or 8 goes to the one below it
TEST(StreamScene, HtmlUiSettings){
    Scene plain;
    const std::string plainYaml = dumpScene(&plain);
    EXPECT_EQ(plainYaml.find("htmlUi"), std::string::npos) << "defaults are not written";

    Scene scene;
    scene.setHtmlUiRenderMode(UIRenderMode::CAMERA);
    scene.setHtmlUiMsaaSamples(2);
    const YAML::Node encoded = YAML::Load(dumpScene(&scene));
    EXPECT_EQ(encoded["htmlUiRenderMode"].as<std::string>(), "camera");
    EXPECT_EQ(encoded["htmlUiMsaaSamples"].as<int>(), 2);
    Scene read;
    Stream::decodeScene(&read, encoded);
    EXPECT_EQ(read.getHtmlUiRenderMode(), UIRenderMode::CAMERA);
    EXPECT_EQ(read.getHtmlUiMsaaSamples(), 2);
    EXPECT_EQ(dumpScene(&read), dumpScene(&scene));

    Stream::decodeScene(&read, YAML::Load(plainYaml));
    const SceneSettings defaults;
    EXPECT_EQ(read.getHtmlUiRenderMode(), defaults.htmlUiRenderMode);
    EXPECT_EQ(read.getHtmlUiRenderMode(), UIRenderMode::OVERLAY);
    EXPECT_EQ(read.getHtmlUiMsaaSamples(), 0);

    Stream::decodeScene(&read, YAML::Load("htmlUiMsaaSamples: 6\n"));
    EXPECT_EQ(read.getHtmlUiMsaaSamples(), 4);
    read.setHtmlUiMsaaSamples(-1);
    EXPECT_EQ(read.getHtmlUiMsaaSamples(), 0);
}

// S78 R1, R26: Light Steps, written only away from 0 (scenes saved before re-save unchanged), read
// back; a scene without the key is off, a stored value out of range is clamped
TEST(StreamScene, LightStepsSetting){
    Scene plain;
    const std::string plainYaml = dumpScene(&plain);
    EXPECT_EQ(plainYaml.find("light2DSteps"), std::string::npos) << "off is not written";

    Scene scene;
    scene.setLight2DSteps(6);
    const std::string yaml = dumpScene(&scene);
    EXPECT_NE(yaml.find("light2DSteps: 6"), std::string::npos) << yaml;
    Scene read;
    Stream::decodeScene(&read, YAML::Load(yaml));
    EXPECT_EQ(read.getLight2DSteps(), 6);
    EXPECT_EQ(dumpScene(&read), yaml);

    // an old scene (no key) over a stepped one: off
    Stream::decodeScene(&read, YAML::Load(plainYaml));
    EXPECT_EQ(read.getLight2DSteps(), 0);

    YAML::Node edited = YAML::Load(yaml);
    edited["light2DSteps"] = 99;
    Stream::decodeScene(&read, edited);
    EXPECT_EQ(read.getLight2DSteps(), 16);
}

// S78 R6, R7 (the lead's decision at the main merge): a scene saved before S78 (no key) reads Ambient
// Without Lights off, so its 2D ambient still leaves it untinted without a Light 2D, and re-saves as it
// was; a new scene has it on and writes it, and each value reads back
TEST(StreamScene, AmbientWithoutLightsOffInScenesFromBefore){
    const std::filesystem::path path = editor::test::fixture("migrations/scene-v8-ambient2d.scene");
    const std::string original = editor::test::readText(path);
    ASSERT_FALSE(YAML::Load(original)["scene"]["ambientLight2DWithoutLights"]) << "a scene from before S78";
    editor::test::DecodedScene old = editor::test::decodeSceneFile(path);
    ASSERT_TRUE(old.scene);
    EXPECT_FALSE(old.scene->scene->isAmbientLight2DWithoutLights());
    EXPECT_EQ(editor::test::encodeSceneText(old).find("ambientLight2DWithoutLights"), std::string::npos) << "re-saved as it was";

    // a new scene: on, written; off is not
    Scene fresh;
    EXPECT_TRUE(fresh.isAmbientLight2DWithoutLights());
    const std::string freshYaml = dumpScene(&fresh);
    EXPECT_NE(freshYaml.find("ambientLight2DWithoutLights: true"), std::string::npos) << freshYaml;
    Scene read;
    Stream::decodeScene(&read, YAML::Load(freshYaml));
    EXPECT_TRUE(read.isAmbientLight2DWithoutLights());
    EXPECT_EQ(dumpScene(&read), freshYaml);
    Scene off;
    off.setAmbientLight2DWithoutLights(false);
    const std::string offYaml = dumpScene(&off);
    EXPECT_EQ(offYaml.find("ambientLight2DWithoutLights"), std::string::npos) << offYaml;
    Stream::decodeScene(&read, YAML::Load(offYaml));
    EXPECT_FALSE(read.isAmbientLight2DWithoutLights());
}

// S96 (REQ-30..REQ-35, AC-28): the physics world settings are written as flat keys only away from
// their defaults, read back, and a scene without them (every scene before them) takes the defaults;
// the generated scene code sets the changed ones; each is a scene setting of Catalog (MCP, Inspector)
TEST(StreamScene, PhysicsWorldSettingsRoundTrip){
    Scene plain;
    const std::string plainYaml = dumpScene(&plain);
    for (const PhysicsWorldSettingField& field : physicsWorldSettingFields())
        EXPECT_EQ(plainYaml.find(field.key), std::string::npos) << field.key << ": defaults are not written";

    Scene scene;
    scene.setPhysics2DPointsPerMeter(100.0f);
    scene.setPhysics2DMaxRotation(Angle::degToDefault(360.0f));
    scene.setPhysics2DContactHertz(20.0f);
    scene.setPhysics2DBounceThreshold(5.0f);
    scene.setPhysics2DWarmStarting(false);
    scene.setPhysics2DSleep(false);
    scene.setPhysics3DVelocityIterations(6);
    scene.setPhysics3DCollisionSteps(2);
    scene.setPhysics3DSleepThreshold(0.1f);
    const std::string yaml = dumpScene(&scene);
    EXPECT_NE(yaml.find("physics2DPointsPerMeter: 100"), std::string::npos) << yaml;
    EXPECT_NE(yaml.find("physics3DCollisionSteps: 2"), std::string::npos) << yaml;
    EXPECT_NE(yaml.find("physics2DWarmStarting: false"), std::string::npos) << yaml;
    EXPECT_EQ(yaml.find("physics2DContinuous"), std::string::npos) << "only the changed ones";

    Scene read;
    Stream::decodeScene(&read, YAML::Load(yaml));
    EXPECT_TRUE(read.getPhysics2DWorldSettings() == scene.getPhysics2DWorldSettings());
    EXPECT_TRUE(read.getPhysics3DWorldSettings() == scene.getPhysics3DWorldSettings());
    EXPECT_FLOAT_EQ(read.getPhysics2DPointsPerMeter(), 100.0f);
    EXPECT_EQ(dumpScene(&read), yaml);

    // an old scene (none of the keys) over a changed one: the defaults
    Stream::decodeScene(&read, YAML::Load(plainYaml));
    const SceneSettings defaults;
    EXPECT_TRUE(read.getPhysics2DWorldSettings() == defaults.physics2DWorld);
    EXPECT_TRUE(read.getPhysics3DWorldSettings() == defaults.physics3DWorld);
    EXPECT_FLOAT_EQ(read.getPhysics2DPointsPerMeter(), 64.0f);
    // the Box2D sweeps that change how a level plays stay off in a scene saved before them
    EXPECT_FALSE(read.isPhysics2DContinuousChains());
    EXPECT_FALSE(read.isPhysics2DContinuousPairs());

    // the keys are known: loading them reports no unknown data
    for (const PhysicsWorldSettingField& field : physicsWorldSettingFields())
        EXPECT_TRUE(StreamSchema::isKnownRootKey(RootKind::SceneSettings, field.key)) << field.key;

    // builds carry them in the cooked scene (CookedScene.SceneSettingsKeepPhysicsWorld): no scene code is generated (S98 D1)

    // Catalog (set_scene_settings, the Inspector rows, ScenePropertyCmd): by the MCP names
    Scene edited;
    Catalog::setSceneProperty<float>(&edited, "physics_2d_contact_push_speed", 1.5f);
    Catalog::setSceneProperty<int>(&edited, "physics_3d_position_iterations", 4);
    Catalog::setSceneProperty<bool>(&edited, "physics_2d_continuous", false);
    EXPECT_FLOAT_EQ(edited.getPhysics2DContactPushSpeed(), 1.5f);
    EXPECT_EQ(edited.getPhysics3DPositionIterations(), 4);
    EXPECT_FALSE(edited.isPhysics2DContinuous());
    EXPECT_FLOAT_EQ(Catalog::getSceneProperty<float>(&edited, "physics_2d_contact_push_speed"), 1.5f);
    EXPECT_FLOAT_EQ(Catalog::getScenePropertyDefault<float>("physics_2d_points_per_meter"), 64.0f);
    EXPECT_EQ(Catalog::getScenePropertyDefault<int>("physics_3d_velocity_iterations"), 10);
    EXPECT_TRUE(Catalog::getScenePropertyDefault<bool>("physics_2d_warm_starting"));
}

// Cavity's post-processing fields (S100): written only away from their defaults (older scenes
// re-save unchanged), read back, and a scene without them takes the defaults
TEST(StreamScene, CavitySettings){
    Scene plain;
    const std::string plainYaml = dumpScene(&plain);
    EXPECT_EQ(plainYaml.find("cavity"), std::string::npos) << "defaults are not written";

    PostProcessingSettings settings;
    settings.cavityEnabled = true;
    settings.cavityType = CavityType::WORLD;
    settings.cavityScreenRidge = 0.5f;
    settings.cavityScreenValley = 1.5f;
    settings.cavityScreenWidth = 2.0f;
    settings.cavityWorldRadius = 1.25f;
    settings.cavityWorldRidge = 2.0f;
    settings.cavityWorldValley = 0.25f;
    settings.cavityWorldSamples = 16;
    settings.cavityMaxPixelRadius = 0.0f;
    settings.cavityDebug = true;
    Scene scene;
    scene.setPostProcessing(settings);
    const std::string yaml = dumpScene(&scene);
    EXPECT_NE(yaml.find("cavityType: world"), std::string::npos) << yaml;
    EXPECT_NE(yaml.find("cavityWorldSamples: 16"), std::string::npos) << yaml;
    Scene read;
    Stream::decodeScene(&read, YAML::Load(yaml));
    EXPECT_TRUE(read.getPostProcessing() == settings);
    EXPECT_EQ(dumpScene(&read), yaml);

    // only the changed ones: a scene with Cavity on and the rest at the defaults writes one key
    PostProcessingSettings onlyOn;
    onlyOn.cavityEnabled = true;
    Scene on;
    on.setPostProcessing(onlyOn);
    const YAML::Node encoded = Stream::encodePostProcessing(on.getPostProcessing());
    ASSERT_TRUE(encoded.IsMap());
    EXPECT_EQ(encoded.size(), 1u) << YAML::Dump(encoded);
    EXPECT_TRUE(encoded["cavityEnabled"].as<bool>());

    // an old scene (none of the keys) over a changed one: the defaults
    Stream::decodeScene(&read, YAML::Load(plainYaml));
    EXPECT_TRUE(read.getPostProcessing() == PostProcessingSettings());

    // samples other than 4, 8 or 16 snap to one of them
    YAML::Node odd = YAML::Load("{cavityEnabled: true, cavityWorldSamples: 12}");
    EXPECT_EQ(Stream::decodePostProcessing(odd).cavityWorldSamples, 8);
}

}  // namespace stream_scene_snapshot_test
