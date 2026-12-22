// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The baked dynamic lighting fields of the Light and the Mesh in scene files
// (docs/specs/S105-baked-dynamic-lighting.md R82, AC24): each is written only away from its default,
// so a scene without them writes the keys it always wrote, an older scene's Light and Mesh read the
// defaults and write back unchanged, and every field round-trips.

#include "Stream.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "reflect/Reflect.h"

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <set>
#include <string>

namespace StreamLightingTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    const std::set<std::string> lightKeys = {"bakeMode", "effect", "effectSpeed", "effectMinimum", "effectPhase", "effectRate", "effectSeed",
                                             "pattern", "patternSpeed", "patternFrequency", "patternPhase", "rotorCenter",
                                             "discoVerticalSpeed", "shimmerScale", "shimmerMinimum", "bakeBounce", "indirectMultiplier",
                                             "bounceTint"};
    const std::set<std::string> meshKeys = {"contributeBakedLighting", "lightmapScale"};

    std::set<std::string> streamLightingKeysOf(const YAML::Node& node, const std::set<std::string>& among) {
        std::set<std::string> out;
        for (auto it = node.begin(); it != node.end(); ++it) {
            const std::string key = it->first.as<std::string>();
            if (among.count(key)) out.insert(key);
        }
        return out;
    }

    YAML::Node encodeLight(const LightComponent& light) {
        return YAML::Load(YAML::Dump(reflect::encodeValue(ComponentType::LightComponent, &light)));
    }

}

TEST(StreamLightingTest, NewFieldsOmitIfDefault) {
    // a light and a mesh without the feature write none of its keys
    for (LightType type : {LightType::DIRECTIONAL, LightType::POINT, LightType::SPOT, LightType::AREA}) {
        LightComponent light;
        light.type = type;
        EXPECT_TRUE(streamLightingKeysOf(encodeLight(light), lightKeys).empty());
    }
    EXPECT_TRUE(streamLightingKeysOf(Stream::encodeMeshComponent(MeshComponent()), meshKeys).empty());

    // every field away from its default is written, by name for the enums, and reads back
    LightComponent light;
    light.type = LightType::POINT;
    light.bakeMode = LightBakeMode::MIXED;
    light.effect = LightEffect::FLUORESCENT_STARTER;
    light.effectSpeed = 2.5f;
    light.effectMinimum = 0.1f;
    light.effectPhase = 0.75f;
    light.effectRate = 12.0f;
    light.effectSeed = 4242u;
    light.pattern = LightPattern::DISCOBALL;
    light.patternSpeed = -2.0f;
    light.patternFrequency = 3.0f;
    light.patternPhase = 0.5f;
    light.rotorCenter = -0.02f;
    light.discoVerticalSpeed = 0.25f;
    light.shimmerScale = 6.0f;
    light.shimmerMinimum = 0.4f;
    light.bakeBounce = true;
    light.indirectMultiplier = 1.5f;
    light.bounceTint = Vector3(1.0f, 0.5f, 0.25f);
    const YAML::Node node = encodeLight(light);
    EXPECT_EQ(streamLightingKeysOf(node, lightKeys), lightKeys);
    EXPECT_EQ(node["bakeMode"].as<std::string>(), "mixed");
    EXPECT_EQ(node["effect"].as<std::string>(), "fluorescent_starter");
    EXPECT_EQ(node["pattern"].as<std::string>(), "discoball");
    const LightComponent back = reflect::decodeValue<LightComponent>(ComponentType::LightComponent, node);
    EXPECT_EQ(back.bakeMode, LightBakeMode::MIXED);
    EXPECT_EQ(back.effect, LightEffect::FLUORESCENT_STARTER);
    EXPECT_EQ(back.effectSpeed, 2.5f);
    EXPECT_EQ(back.effectMinimum, 0.1f);
    EXPECT_EQ(back.effectPhase, 0.75f);
    EXPECT_EQ(back.effectRate, 12.0f);
    EXPECT_EQ(back.effectSeed, 4242u);
    EXPECT_EQ(back.pattern, LightPattern::DISCOBALL);
    EXPECT_EQ(back.patternSpeed, -2.0f);
    EXPECT_EQ(back.patternFrequency, 3.0f);
    EXPECT_EQ(back.patternPhase, 0.5f);
    EXPECT_EQ(back.rotorCenter, -0.02f);
    EXPECT_EQ(back.discoVerticalSpeed, 0.25f);
    EXPECT_EQ(back.shimmerScale, 6.0f);
    EXPECT_EQ(back.shimmerMinimum, 0.4f);
    EXPECT_TRUE(back.bakeBounce);
    EXPECT_EQ(back.indirectMultiplier, 1.5f);
    EXPECT_EQ(back.bounceTint, Vector3(1.0f, 0.5f, 0.25f));
    EXPECT_EQ(YAML::Dump(encodeLight(back)), YAML::Dump(node));

    MeshComponent mesh;
    mesh.contributeBakedLighting = true;
    mesh.lightmapScale = 2.0f;
    const YAML::Node meshNode = YAML::Load(YAML::Dump(Stream::encodeMeshComponent(mesh)));
    EXPECT_EQ(streamLightingKeysOf(meshNode, meshKeys), meshKeys);
    const MeshComponent meshBack = Stream::decodeMeshComponent(meshNode);
    EXPECT_TRUE(meshBack.contributeBakedLighting);
    EXPECT_EQ(meshBack.lightmapScale, 2.0f);
}

TEST(StreamLightingTest, OldLightAndMeshReadTheDefaultsAndWriteBackUnchanged) {
    // a Light and a Mesh as an editor before S105 wrote them, decoded over a Mixed, patterned one: the
    // absent keys are the defaults, not the values decoded over
    LightComponent old;
    old.type = LightType::SPOT;
    old.range = 12.0f;
    const YAML::Node oldNode = encodeLight(old);
    LightComponent over;
    over.bakeMode = LightBakeMode::MIXED;
    over.effect = LightEffect::CANDLE;
    over.pattern = LightPattern::ROTOR;
    over.bakeBounce = true;
    const LightComponent light = reflect::decodeValue<LightComponent>(ComponentType::LightComponent, oldNode, &over);
    EXPECT_EQ(light.bakeMode, LightBakeMode::REALTIME);
    EXPECT_EQ(light.effect, LightEffect::NONE);
    EXPECT_EQ(light.pattern, LightPattern::NONE);
    EXPECT_FALSE(light.bakeBounce);
    EXPECT_EQ(YAML::Dump(encodeLight(light)), YAML::Dump(oldNode));

    const YAML::Node oldMesh = YAML::Load(YAML::Dump(Stream::encodeMeshComponent(MeshComponent())));
    MeshComponent overMesh;
    overMesh.contributeBakedLighting = true;
    overMesh.lightmapScale = 4.0f;
    const MeshComponent mesh = Stream::decodeMeshComponent(oldMesh, &overMesh);
    EXPECT_FALSE(mesh.contributeBakedLighting);
    EXPECT_EQ(mesh.lightmapScale, 1.0f);
    EXPECT_EQ(YAML::Dump(YAML::Load(YAML::Dump(Stream::encodeMeshComponent(mesh)))), YAML::Dump(oldMesh));

    // a scale out of 0.01..16 in a file is clamped into it, not refused
    YAML::Node odd = YAML::Clone(oldMesh);
    odd["lightmapScale"] = 100.0f;
    EXPECT_EQ(Stream::decodeMeshComponent(odd).lightmapScale, 16.0f);
}

}
