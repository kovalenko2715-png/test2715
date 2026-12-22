// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The known-key and enum tables stay honest (docs/specs/S03-data-safety.md R24, AC12): every
// key an encoder writes is listed, every enum name reads back as itself. Every key a decoder
// reads: tools/check_stream_keys.py.

#include "support/EditorTestSupport.h"
#include "component/ActionComponent.h"
#include "component/AudioSourceComponent.h"
#include "component/FogComponent.h"
#include "component/LayoutGroupComponent.h"
#include "component/LightComponent.h"
#include "component/ProgressbarComponent.h"
#include "component/RectTransformComponent.h"
#include "component/ScriptComponent.h"
#include "component/ScrollbarComponent.h"
#include "component/SkyboxComponent.h"
#include "component/UIDocumentComponent.h"
#include "particles/LegacyParticleSystem.h"

#include "Stream.h"
#include "StreamPreserved.h"
#include "StreamSchema.h"
#include "util/ProjectUtils.h"

#include <gtest/gtest.h>

#include <array>
#include <initializer_list>
#include <set>
#include <string>

namespace StreamSchemaTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace {

    void expectKnownComponentKeys(const YAML::Node& components, const std::string& where) {
        for (auto it = components.begin(); it != components.end(); ++it) {
            const std::string name = it->first.Scalar();
            ComponentType type;
            ASSERT_TRUE(StreamSchema::findComponentType(name, type)) << where << ": " << name;
            if (!it->second.IsMap()) continue;
            for (auto field = it->second.begin(); field != it->second.end(); ++field) {
                EXPECT_TRUE(StreamSchema::isKnownFieldKey(type, field->first.Scalar()))
                    << where << ": " << name << "." << field->first.Scalar() << " is written but not in knownFieldKeys";
            }
        }
    }

}

TEST(StreamSchema, EncoderKeysAreKnown) {
    ensureEngine();
    // every component the editor can add, as it is added (the encoders write their full set)
    Scene scene;
    std::vector<Entity> entities;
    for (int typeIndex = (int)ComponentType::Transform; typeIndex <= (int)LAST_COMPONENT_TYPE; typeIndex++) {
        const ComponentType type = (ComponentType)typeIndex;
        const Entity entity = scene.createUserEntity();
        entities.push_back(entity);
        ProjectUtils::addEntityComponent(&scene, entity, type, entities);
        const YAML::Node components = Stream::encodeComponentsLive(entity, &scene, scene.getSignature(entity));
        expectKnownComponentKeys(components, Catalog::getComponentName(type, true));
    }

    // and with the values of real scenes (live values only: their unknown data is not the encoders')
    for (const char* file : {"data-safety/future.scene", "migrations/scene-v0.scene"}) {
        DecodedScene decoded = decodeSceneFile(fixture(file));
        Scene* decodedScene = decoded.scene->scene;
        for (Entity entity : decoded.scene->entities) {
            expectKnownComponentKeys(Stream::encodeComponentsLive(entity, decodedScene, decodedScene->getSignature(entity)), file);
        }
    }
}

namespace {

    std::string reportedIssues(const LoadReport& report) {
        std::string issues;
        for (const LoadIssue& issue : report.issues) {
            if (issue.fate != LoadIssueFate::Info) issues += "\n  " + issue.consoleLine();
        }
        return issues;
    }

}

// #1018: a Skybox's cube of six faces, saved with the hasEmptyFaces the editor wrote beside them
// (derived from the faces: one of paths[1..5] empty), loads whole, so saving it needs no
// allow_data_loss; the re-save keeps every face, an empty one included, and no longer writes it
TEST(StreamSchema, CubeTextureFacesResaveWithoutLoss) {
    ensureEngine();
    struct Case {
        std::array<std::string, 6> paths;
        const char* hasEmptyFaces;
    };
    const Case cases[] = {
        {{"sky/px.png", "sky/nx.png", "", "sky/py.png", "sky/pz.png", "sky/nz.png"}, "true"},
        {{"sky/px.png", "sky/nx.png", "sky/ny.png", "sky/py.png", "sky/pz.png", "sky/nz.png"}, "false"},
        // faces 0, 2 and 5: the empty ones stay where they are (a cube with an empty face is no cube
        // map yet, Texture::setCubePath; it saved as a 2D texture of face 0, the other faces lost)
        {{"sky/px.png", "", "sky/py.png", "", "", "sky/nz.png"}, "true"},
    };
    for (const Case& sky : cases) {
        std::string paths;
        for (const std::string& path : sky.paths) paths += (paths.empty() ? "" : ", ") + std::string("\"") + path + "\"";
        const std::string text =
            "formatVersion: 1\nid: 2026121200\nname: Sky\nscene:\n  backgroundColor: [0, 0, 0, 1]\nsceneType: scene_3d\nmainCamera: 0\n"
            "entities:\n  - type: Entity\n    entity: 1001\n    name: Sky\n    components:\n      transform:\n        position: [0, 0, 0]\n"
            "      skybox:\n        useDefaultTexture: false\n        texture:\n          textureType: CUBE\n          cubeMode: faces\n"
            "          source: paths\n          paths: [" + paths + "]\n          hasEmptyFaces: " + sky.hasEmptyFaces + "\n";
        DecodedScene decoded = decodeSceneText(text, "Sky.scene");
        EXPECT_EQ(decoded.report.dropped(), 0u) << sky.hasEmptyFaces << reportedIssues(decoded.report);
        EXPECT_EQ(reportedIssues(decoded.report), "") << sky.hasEmptyFaces;

        const std::string saved = encodeSceneText(decoded);
        EXPECT_EQ(saved.find("hasEmptyFaces"), std::string::npos) << saved;
        DecodedScene again = decodeSceneText(saved, "Sky.scene");
        EXPECT_EQ(again.report.dropped(), 0u) << reportedIssues(again.report);
        auto skies = again.scene->scene->getComponentArray<SkyboxComponent>();
        ASSERT_EQ(skies->size(), 1u);
        for (size_t face = 0; face < 6; face++) {
            EXPECT_EQ(skies->getComponentFromIndex(0).texture.getPath(face), sky.paths[face]) << "face " << face;
        }
        EXPECT_EQ(encodeSceneText(again), saved);
    }

    // and a 2D texture stays one
    const std::string flat =
        "formatVersion: 1\nid: 2026121201\nname: Flat\nscene:\n  backgroundColor: [0, 0, 0, 1]\nsceneType: scene_3d\nmainCamera: 0\n"
        "entities:\n  - type: Entity\n    entity: 1001\n    name: Sky\n    components:\n      transform:\n        position: [0, 0, 0]\n"
        "      skybox:\n        useDefaultTexture: false\n        texture:\n          textureType: 2D\n          source: path\n"
        "          path: sky/flat.png\n";
    DecodedScene decoded = decodeSceneText(flat, "Flat.scene");
    const std::string saved = encodeSceneText(decoded);
    EXPECT_NE(saved.find("textureType: 2D"), std::string::npos) << saved;
    EXPECT_EQ(saved.find("CUBE"), std::string::npos) << saved;
    EXPECT_EQ(encodeSceneText(decodeSceneText(saved, "Flat.scene")), saved);
}

TEST(StreamSchema, EveryComponentHasATable) {
    for (int typeIndex = (int)ComponentType::Transform; typeIndex <= (int)LAST_COMPONENT_TYPE; typeIndex++) {
        EXPECT_FALSE(StreamSchema::knownFieldKeys((ComponentType)typeIndex).empty()) << Catalog::getComponentName((ComponentType)typeIndex, true);
    }
    for (NestedKind kind : {NestedKind::Submesh, NestedKind::Material, NestedKind::MaterialPass, NestedKind::Stencil, NestedKind::Texture}) {
        EXPECT_FALSE(StreamSchema::knownNestedKeys(kind).empty()) << StreamSchema::nestedKindName(kind);
    }
    EXPECT_TRUE(StreamSchema::isKnownRootKey(RootKind::Scene, "formatVersion"));
    EXPECT_TRUE(StreamSchema::isKnownRootKey(RootKind::Material, "baseColorFactor"));
    EXPECT_FALSE(StreamSchema::isKnownRootKey(RootKind::Entity, "stance"));
}

TEST(StreamSchema, EnumNamesReadBack) {
    auto check = [](const auto& table) {
        for (const std::string& name : table.names()) {
            EXPECT_EQ(table.toString(table.fromString(name)), name) << table.typeName();
        }
        EXPECT_EQ(table.fromString("certainly-not-a-name"), table.fallback()) << table.typeName();
    };
    check(StreamSchema::lightType());
    check(StreamSchema::ssaoMethod());
    check(StreamSchema::ssaoQuality());
    check(StreamSchema::ssaoCombine());
    check(StreamSchema::easeType());
    check(StreamSchema::materialBlendMode());
    check(StreamSchema::textureFilter());
    check(StreamSchema::collider3DType());
    check(StreamSchema::pivotPreset());
    check(StreamSchema::uiEventState());
    check(StreamSchema::scalingMode());
    check(StreamSchema::terrainBrushMode());
    check(StreamSchema::materialPassOrder());
    // A name can still round-trip after an enumerator disappears from its table.
    auto checkValues = []<typename E>(const EnumTable<E>& table, std::initializer_list<E> values, E fallback) {
        for (E value : values) {
            const std::string name = table.toString(value);
            EXPECT_FALSE(name.empty()) << table.typeName();
            EXPECT_EQ(table.fromString(name), value) << table.typeName() << " " << name;
        }
        EXPECT_EQ(table.fromString("no such value"), fallback) << table.typeName();
    };
    checkValues(StreamSchema::actionState(), {
        ActionState::Running, ActionState::Paused, ActionState::Stopped
    }, ActionState::Stopped);
    checkValues(StreamSchema::anchorPreset(), {
        AnchorPreset::NONE, AnchorPreset::TOP_LEFT, AnchorPreset::TOP_RIGHT, AnchorPreset::BOTTOM_LEFT,
        AnchorPreset::BOTTOM_RIGHT, AnchorPreset::CENTER_LEFT, AnchorPreset::CENTER_TOP,
        AnchorPreset::CENTER_RIGHT, AnchorPreset::CENTER_BOTTOM, AnchorPreset::CENTER,
        AnchorPreset::LEFT_WIDE, AnchorPreset::TOP_WIDE, AnchorPreset::RIGHT_WIDE,
        AnchorPreset::BOTTOM_WIDE, AnchorPreset::VERTICAL_CENTER_WIDE, AnchorPreset::HORIZONTAL_CENTER_WIDE,
        AnchorPreset::FULL_LAYOUT
    }, AnchorPreset::NONE);
    checkValues(StreamSchema::audioSourceAttenuation(), {
        AudioSourceAttenuation::NO_ATTENUATION, AudioSourceAttenuation::INVERSE_DISTANCE,
        AudioSourceAttenuation::LINEAR_DISTANCE, AudioSourceAttenuation::EXPONENTIAL_DISTANCE
    }, AudioSourceAttenuation::NO_ATTENUATION);
    checkValues(StreamSchema::audioSourceState(), {
        AudioSourceState::Playing, AudioSourceState::Paused, AudioSourceState::Stopped
    }, AudioSourceState::Stopped);
    checkValues(StreamSchema::fogType(), {
        FogType::LINEAR, FogType::EXPONENTIAL, FogType::EXPONENTIALSQUARED
    }, FogType::LINEAR);
    checkValues(StreamSchema::layoutGroupType(), {
        LayoutGroupType::VERTICAL, LayoutGroupType::HORIZONTAL, LayoutGroupType::VERTICAL_WRAP,
        LayoutGroupType::HORIZONTAL_WRAP
    }, LayoutGroupType::VERTICAL);
    checkValues(StreamSchema::lightShading(), {
        LightShading::BOTH, LightShading::PIXEL, LightShading::VERTEX
    }, LightShading::BOTH);
    checkValues(StreamSchema::lightType(), {
        LightType::DIRECTIONAL, LightType::POINT, LightType::SPOT
    }, LightType::DIRECTIONAL);
    checkValues(StreamSchema::particleEmitterShape(), {
        ParticleEmitterShape::Box, ParticleEmitterShape::Sphere, ParticleEmitterShape::Hemisphere,
        ParticleEmitterShape::Circle, ParticleEmitterShape::Cone
    }, ParticleEmitterShape::Box);
    checkValues(StreamSchema::progressbarType(), {
        ProgressbarType::VERTICAL, ProgressbarType::HORIZONTAL
    }, ProgressbarType::HORIZONTAL);
    checkValues(StreamSchema::scrollbarType(), {
        ScrollbarType::VERTICAL, ScrollbarType::HORIZONTAL
    }, ScrollbarType::VERTICAL);
    checkValues(StreamSchema::uiDocumentRenderMode(), {
        UIDocumentRenderMode::TEXTURE, UIDocumentRenderMode::SCREEN, UIDocumentRenderMode::WORLD
    }, UIDocumentRenderMode::SCREEN);
    // aliases read, and write as the current name
    EXPECT_EQ(StreamSchema::materialBlendMode().fromString("OPAQUE"), MaterialBlendMode::NONE);
    EXPECT_EQ(StreamSchema::fogType().fromString("exponentialSquared"), FogType::EXPONENTIALSQUARED);
    EXPECT_EQ(StreamSchema::scriptType().fromString("script_lua"), ScriptType::LUA);
    EXPECT_EQ(StreamSchema::easeType().fromString("quad-in"), EaseType::QUAD_IN);
    EXPECT_EQ(Stream::stringToEaseType("quad-in"), EaseType::QUAD_IN);
}

TEST(StreamSchema, PreservesFutureSSAONamesUntilEachSettingIsEdited) {
    DecodedScene decoded = decodeSceneText(
        "formatVersion: 1\nid: 9107\nname: Lighting\nscene:\n  ssaoMethod: future\n  ssaoQuality: cinematic\n"
        "  ssaoCombine: weighted\n  ssaoTemporal: true\n  ssaoDepthPyramid: auto\nsceneType: scene_3d\nmainCamera: 0\nentities: []\n");
    EXPECT_EQ(decoded.report.dropped(), 0u) << reportedIssues(decoded.report);
    EXPECT_EQ(decoded.report.preserved(), 4u) << reportedIssues(decoded.report);
    for (const LoadIssue& issue : decoded.report.issues) {
        if (issue.fate != LoadIssueFate::Preserved) continue;
        EXPECT_EQ(issue.kind, issue.field == "ssaoDepthPyramid" ? LoadIssueKind::InvalidValue : LoadIssueKind::UnknownEnumValue)
            << issue.consoleLine();
    }
    Scene& scene = *decoded.scene->scene;
    EXPECT_EQ(scene.getSSAOMethod(), SSAOMethod::CLASSIC);
    EXPECT_EQ(scene.getSSAOQuality(), SSAOQuality::MEDIUM);
    EXPECT_EQ(scene.getSSAOCombine(), SSAOCombine::MULTIPLY);
    EXPECT_TRUE(scene.isSSAOTemporal());
    EXPECT_FALSE(scene.isSSAODepthPyramid());
    const YAML::Node saved = encodeScene(decoded)["scene"];
    EXPECT_EQ(saved["ssaoMethod"].as<std::string>(), "future");
    EXPECT_EQ(saved["ssaoQuality"].as<std::string>(), "cinematic");
    EXPECT_EQ(saved["ssaoCombine"].as<std::string>(), "weighted");
    EXPECT_EQ(saved["ssaoDepthPyramid"].as<std::string>(), "auto");

    scene.setSSAOQuality(SSAOQuality::LOW);
    const YAML::Node edited = encodeScene(decoded)["scene"];
    EXPECT_EQ(edited["ssaoMethod"].as<std::string>(), "future");
    EXPECT_EQ(edited["ssaoQuality"].as<std::string>(), "low");
    EXPECT_EQ(edited["ssaoCombine"].as<std::string>(), "weighted");
    EXPECT_EQ(edited["ssaoDepthPyramid"].as<std::string>(), "auto");
}

TEST(StreamSchema, UnknownEnumOutsideAComponentIsDropped) {
    // a nested value (a submesh's material) cannot be kept in v1: reported as dropped
    LoadReport report;
    {
        ScopedLoadReport scope(report);
        const YAML::Node node = YAML::Load("{blendMode: SUPER}");
        StreamLoad::BlockScope block(nullptr, "", node, RootKind::Material);
        EXPECT_EQ(decodeEnum(node, "blendMode", StreamSchema::materialBlendMode()), MaterialBlendMode::AUTO);
    }
    ASSERT_EQ(report.issues.size(), 1u);
    EXPECT_EQ(report.issues[0].kind, LoadIssueKind::UnknownEnumValue);
    EXPECT_EQ(report.issues[0].fate, LoadIssueFate::Dropped);
    EXPECT_EQ(report.issues[0].value, "SUPER");
}

}  // namespace StreamSchemaTest_cpp
