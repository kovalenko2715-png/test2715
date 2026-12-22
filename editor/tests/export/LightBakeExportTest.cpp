// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// docs/specs/S105-baked-dynamic-lighting.md R86 (AC24): what a build ships of a scene's .lightbake:
// only a referenced one, in the player form, without the lights that are not BAKED, which the
// build report lists

#include "Scene.h"
#include "component/LightComponent.h"
#include "cook/BuildReport.h"
#include "cook/LightBakeCook.h"
#include "support/TestTempDir.h"

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

namespace LightBakeExportTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;

namespace light_bake_export_test {

    Entity addLight(Scene& scene, const char* name, LightType type, LightBakeMode mode) {
        const Entity entity = scene.createEntity();
        scene.setEntityName(entity, name);
        LightComponent light;
        light.type = type;
        light.bakeMode = mode;
        scene.addComponent<LightComponent>(entity, light);
        return entity;
    }

    BakedLight bakedLight(Entity entity, int channel) {
        BakedLight light;
        light.entity = entity;
        light.range = 10.0f;
        light.maskChannel = channel;
        light.texels = 64;
        return light;
    }

    // a bake of four lights; both receivers are reached by every one
    BakedLightingData bakeOf(const std::vector<Entity>& lights) {
        BakedLightingData data;
        data.pageSize = 16;
        data.pageCount = 1;
        data.maskLayersPerPage = 1;
        for (size_t i = 0; i < lights.size(); i++) data.lights.push_back(bakedLight(lights[i], static_cast<int>(i)));
        for (Entity receiver : {Entity(900), Entity(901)}) {
            BakedReceiver r;
            r.entity = receiver;
            r.x = receiver == 900 ? 0 : 8;
            r.size = 4;
            for (uint32_t i = 0; i < lights.size(); i++) r.lights.push_back({i, static_cast<uint8_t>(200 + i)});
            data.receivers.push_back(r);
        }
        data.layers.assign(static_cast<size_t>(data.layerCount()) * 16 * 16 * 4, 0x80);
        data.contributors = {{900, 1}, {901, 2}};
        data.settingsHash = 77;
        return data;
    }

    // the provider is process-wide: a test that sets one clears it
    struct UnbakedLights {
        explicit UnbakedLights(std::set<Entity> lights) {
            editor::cook::setUnbakedLightsProvider([lights](const Scene&) { return lights; });
        }
        ~UnbakedLights() { editor::cook::setUnbakedLightsProvider(nullptr); }
    };

}
using namespace light_bake_export_test;

// A .lightbake ships only while a scene the build ships references it; a build of scenes without
// baked lighting has no S105 file to ship
TEST(ExportTest, UnreferencedLightBakeNotShipped) {
    Scene lit;
    addLight(lit, "Lamp", LightType::POINT, LightBakeMode::MIXED);
    Scene plain;
    const std::map<std::string, editor::cook::LightBakeShipment> plan = editor::cook::planLightBakes({
        {"Lit", &lit, "Lit/LightBake-Lit.lightbake"},
        {"Plain", &plain, ""},
    });
    ASSERT_EQ(plan.size(), 1u);
    EXPECT_EQ(plan.begin()->first, "Lit/LightBake-Lit.lightbake");
    EXPECT_EQ(plan.begin()->second.scenes, (std::vector<std::string>{"Lit"}));
    EXPECT_EQ(plan.count("Old/LightBake-Old.lightbake"), 0u) << "a bake no shipped scene references is left out";

    EXPECT_TRUE(editor::cook::planLightBakes({{"Plain", &plain, ""}}).empty()) << "no bake: nothing to ship";
    EXPECT_TRUE(editor::cook::planLightBakes({}).empty());

    EXPECT_TRUE(editor::cook::isLightBakeFile("Lit/LightBake-Lit.LightBake"));
    EXPECT_FALSE(editor::cook::isLightBakeFile("Lit/NavMesh-1.navmesh"));
    EXPECT_EQ(BuildReport::leftOutReasonText("light_bake_unreferenced"), "no shipped scene's Baked Lighting references it");
}

// A light that is not BAKED as the game is built (the editor's staleness names it, or it is no
// longer a Mixed point or spot light) ships without its baked data, so the game draws it as the
// editor does; the cooked file is the player form, and the build report lists the light
TEST(ExportTest, StaleLightShipsWithoutBakedData) {
    Scene scene;
    const Entity baked = addLight(scene, "Torch", LightType::POINT, LightBakeMode::MIXED);
    const Entity stale = addLight(scene, "Moved Lamp", LightType::SPOT, LightBakeMode::MIXED);
    const Entity realtime = addLight(scene, "Now Realtime", LightType::POINT, LightBakeMode::REALTIME);
    const Entity sun = addLight(scene, "Sun", LightType::DIRECTIONAL, LightBakeMode::MIXED);

    std::map<std::string, editor::cook::LightBakeShipment> plan;
    {
        UnbakedLights unbaked({stale});
        plan = editor::cook::planLightBakes({{"Main", &scene, "Main/LightBake-Main.lightbake"}});
    }
    ASSERT_EQ(plan.size(), 1u);
    const editor::cook::LightBakeShipment& shipment = plan.begin()->second;
    EXPECT_EQ(shipment.baked, (std::set<Entity>{baked}));
    EXPECT_EQ(shipment.names.at(stale), "Moved Lamp");

    jasperengine::test::TestTempDir dir("light-bake-export");
    const fs::path source = dir.path() / "Main" / "LightBake-Main.lightbake";
    const fs::path shipped = dir.path() / "export" / "Main" / "LightBake-Main.lightbake";
    std::string error;
    ASSERT_TRUE(editor::cook::writeLightBake(source, bakeOf({realtime, stale, baked, sun}), error)) << error;
    std::vector<Entity> withoutData;
    ASSERT_TRUE(editor::cook::cookLightBakeFile(source, shipped, shipment, withoutData, error)) << error;
    EXPECT_EQ(withoutData, (std::vector<Entity>{realtime, stale, sun})) << "in the file's order";

    std::ifstream in(shipped, std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    BakedLightingData read;
    ASSERT_TRUE(bakedlighting::decode(bytes, read, error)) << error;
    ASSERT_EQ(read.lights.size(), 1u);
    EXPECT_EQ(read.lights[0].entity, baked);
    EXPECT_EQ(read.lights[0].maskChannel, 2) << "its data is the bake's";
    for (const BakedReceiver& receiver : read.receivers) {
        ASSERT_EQ(receiver.lights.size(), 1u);
        EXPECT_EQ(receiver.lights[0].light, 0u);
        EXPECT_EQ(receiver.lights[0].meanCoverage, 202);
    }
    EXPECT_TRUE(read.contributors.empty()) << "the player form";
    EXPECT_EQ(read.settingsHash, 0u);
    EXPECT_EQ(read.lights[0].texels, 0u);

    // the build report keeps the list
    BuildReport report;
    report.platform = "linux";
    report.method = "prebuilt";
    report.lightsWithoutBakedData.push_back({"Main/LightBake-Main.lightbake", "Main", stale, "Moved Lamp"});
    BuildReport parsed;
    ASSERT_TRUE(BuildReport::parse(report.toText(), parsed));
    ASSERT_EQ(parsed.lightsWithoutBakedData.size(), 1u);
    EXPECT_EQ(parsed.lightsWithoutBakedData[0].bake, "Main/LightBake-Main.lightbake");
    EXPECT_EQ(parsed.lightsWithoutBakedData[0].scene, "Main");
    EXPECT_EQ(parsed.lightsWithoutBakedData[0].entity, stale);
    EXPECT_EQ(parsed.lightsWithoutBakedData[0].name, "Moved Lamp");
    EXPECT_EQ(BuildReport().toText().find("lights_without_baked_data"), std::string::npos) << "absent when empty";
}

}  // namespace LightBakeExportTest_cpp
