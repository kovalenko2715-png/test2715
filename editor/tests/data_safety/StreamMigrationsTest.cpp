// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The migration framework itself (docs/specs/S03-data-safety.md R20-R23); the loaders' use of
// it is MigrationsTest.cpp

#include "StreamMigrations.h"
#include "Stream.h"
#include "component/AnimationPlayerComponent.h"
#include "component/AnimatorComponent.h"
#include "component/ParticleSystemComponent.h"
#include "pool/ShaderPool.h"
#include "support/EditorTestSupport.h"
#include "component/TextComponent.h"
#include "model/ModelImportSettings.h"
#include "reflect/Reflect.h"
#include "registry/SortingLayers.h"
#include "ecs/EntityManager.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace StreamMigrationsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {
    const DocumentKind kStreamMigrationsKinds[] = {DocumentKind::Scene, DocumentKind::Project, DocumentKind::Material, DocumentKind::Prefab};
}

TEST(StreamMigrations, TablesAreOrderedAndReachCurrent){
    for (DocumentKind kind : kStreamMigrationsKinds){
        SCOPED_TRACE(StreamMigrations::kindName(kind));
        const auto& table = StreamMigrations::table(kind);
        int previous = -1;
        for (const Migration& migration : table){
            EXPECT_EQ(migration.to, migration.from + 1) << migration.name;
            if (previous >= 0){
                EXPECT_EQ(migration.from, previous) << migration.name;
            }
            EXPECT_NE(migration.apply, nullptr);
            EXPECT_NE(std::string(migration.name), "");
            previous = migration.to;
        }
        if (!table.empty()){
            EXPECT_EQ(table.back().to, StreamMigrations::currentVersion(kind));
        }
    }
}

TEST(StreamMigrations, ReadVersion){
    EXPECT_EQ(StreamMigrations::readVersion(DocumentKind::Scene, YAML::Load("{name: A}")), 0);
    EXPECT_EQ(StreamMigrations::readVersion(DocumentKind::Scene, YAML::Load("{formatVersion: 7}")), 7);
    EXPECT_EQ(StreamMigrations::readVersion(DocumentKind::Scene, YAML::Load("{formatVersion: abc}")), 0);
    EXPECT_EQ(StreamMigrations::readVersion(DocumentKind::Prefab, YAML::Load("{type: Prefab}")), 1);
    EXPECT_EQ(StreamMigrations::readVersion(DocumentKind::Prefab, YAML::Load("{version: 3}")), 3);
    EXPECT_EQ(StreamMigrations::readVersion(DocumentKind::Material, YAML::Load("[1, 2]")), 0);
}

TEST(StreamMigrations, MigrateStampsVersionFirst){
    YAML::Node root = YAML::Load("{name: Level1, entities: [{name: A}]}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    EXPECT_EQ(result.versionRead, 0);
    EXPECT_EQ(result.versionCurrent, StreamMigrations::currentVersion(DocumentKind::Scene));
    EXPECT_TRUE(result.migrated());
    EXPECT_FALSE(result.newer());
    ASSERT_TRUE(root.IsMap());
    EXPECT_EQ(root.begin()->first.Scalar(), "formatVersion");
    EXPECT_EQ(root["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));
    EXPECT_EQ(root["name"].as<std::string>(), "Level1");
    EXPECT_EQ(root["entities"][0]["name"].as<std::string>(), "A");
    EXPECT_EQ(root.size(), 3u);

    // current: nothing to do
    const MigrationResult again = StreamMigrations::migrate(DocumentKind::Scene, root);
    EXPECT_FALSE(again.migrated());
    EXPECT_EQ(again.versionRead, StreamMigrations::currentVersion(DocumentKind::Scene));
}

TEST(StreamMigrations, NewerIsLeftUntouched){
    YAML::Node root = YAML::Load("{formatVersion: 99, name: Future}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    EXPECT_TRUE(result.newer());
    EXPECT_FALSE(result.migrated());
    EXPECT_EQ(root["formatVersion"].as<int>(), 99);
    const int scene = StreamMigrations::currentVersion(DocumentKind::Scene);
    EXPECT_EQ(StreamMigrations::newerFormatMessage(DocumentKind::Scene, scene + 1),
            "Written by a newer JasperEngine (scene format " + std::to_string(scene + 1) + "; this editor writes " +
            std::to_string(scene) + ").");
}

TEST(StreamMigrations, OldPrefabsAreLeftToThePrefabLoader){
    YAML::Node root = YAML::Load("{type: Prefab, version: 2}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Prefab, root);
    EXPECT_FALSE(result.migrated());
    EXPECT_EQ(result.versionRead, 2);
    EXPECT_EQ(root["version"].as<int>(), 2);
}

TEST(StreamMigrations, StampReplacesAnExistingKey){
    YAML::Node root = YAML::Load("{a: 1, formatVersion: 0, b: 2}");
    StreamMigrations::stampCurrentVersion(DocumentKind::Material, root);
    auto it = root.begin();
    EXPECT_EQ(it->first.Scalar(), "formatVersion");
    EXPECT_EQ(it->second.as<int>(), 1);   // material: still format 1
    ++it;
    EXPECT_EQ(it->first.Scalar(), "a");
    ++it;
    EXPECT_EQ(it->first.Scalar(), "b");
    EXPECT_EQ(root.size(), 3u);
}

TEST(StreamMigrations, SceneV1ToV2ShadowBiasInTexels){
    // S10: a light's shadowBias was in depth units (default 0.002), it is in shadow texels now;
    // the old default quality Low becomes Auto. Nested children and every light are reached.
    YAML::Node root = YAML::Load(
        "{formatVersion: 1, scene: {shadowQuality: low}, entities: ["
        "{name: Sun, components: {light: {type: directional, shadowBias: 0.002}}},"
        "{name: Group, children: [{name: Lamp, components: {light: {type: spot, shadowBias: 0.01}}}]},"
        "{name: Tuned, components: {light: {type: point, shadowBias: 1}}}]}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    EXPECT_EQ(result.versionRead, 1);
    // 1 -> 2, then 2 -> 3 (S20's particle systems: none here), 3 -> 4 (S29's derived transform
    // values: none here), 4 -> 5 (S18's splines: identity), 5 -> 6 (S21's Animation Player
    // controllers: none here), 6 -> 7 (S27's curve form: no lines), 7 -> 8 (S44's sheet sprites:
    // identity), 8 -> 9 (S98's mesh assets: identity), 9 -> 10 (S92's) and 10 -> 11 (S94's Text
    // alignment: no texts) and 11 -> 12 (the no-camera spec's 2D Main Camera: not a 2D scene)
    ASSERT_EQ(result.applied.size(), 12u);
    EXPECT_EQ(root["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));
    EXPECT_EQ(root["scene"]["shadowQuality"].as<std::string>(), "auto");
    EXPECT_FLOAT_EQ(root["entities"][0]["components"]["light"]["shadowBias"].as<float>(), 1.0f);
    EXPECT_FLOAT_EQ(root["entities"][1]["children"][0]["components"]["light"]["shadowBias"].as<float>(), 1.0f);
    EXPECT_FLOAT_EQ(root["entities"][2]["components"]["light"]["shadowBias"].as<float>(), 1.0f);
    // one line for the quality, one for the biases (two lights reset), one for the HTML UI render mode
    ASSERT_EQ(result.log.lines.size(), 3u);
    EXPECT_NE(result.log.lines[1].find("2 lights' Bias reset to 1"), std::string::npos) << result.log.lines[1];

    // an explicit quality other than Low stays
    YAML::Node medium = YAML::Load("{formatVersion: 1, scene: {shadowQuality: medium}, entities: []}");
    StreamMigrations::migrate(DocumentKind::Scene, medium);
    EXPECT_EQ(medium["scene"]["shadowQuality"].as<std::string>(), "medium");
    EXPECT_TRUE(StreamMigrations::migrate(DocumentKind::Scene, medium).applied.empty());
}

TEST(StreamMigrations, PrefabV3ToV4ShadowBiasInTexels){
    YAML::Node root = YAML::Load(
        "{type: Prefab, version: 3, members: [{type: Entity, entity: 1001, components: {light: {type: spot, shadowBias: 0.002}}}]}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Prefab, root);
    EXPECT_TRUE(result.migrated());
    EXPECT_EQ(root["version"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Prefab));
    EXPECT_FLOAT_EQ(root["members"][0]["components"]["light"]["shadowBias"].as<float>(), 1.0f);
}

TEST(StreamMigrations, SceneV1ToV2ClearsTheRetiredMeshBit){
    // mesh bit 5 was the PCF filter ('Pcf') before it was retired, upstream's Stochastic Tiling
    // ('Sto') in a keyVersion 2 key: an old key loses it, a version 2 key and other types' bit 5
    // keep theirs (S10's 'Shq' is bit 33)
    const uint64_t old = (1u << 3) | (1u << 4) | (1u << 5);
    YAML::Node root = YAML::Load(
        "{formatVersion: 1, scene: {shadowQuality: high}, entities: [], shaderKeys: ["
        "{type: mesh, properties: " + std::to_string(old) + "}, {type: blit, properties: 32}, "
        "{type: mesh, properties: " + std::to_string(old) + ", keyVersion: 2}]}");
    StreamMigrations::migrate(DocumentKind::Scene, root);
    EXPECT_EQ(root["shaderKeys"][0]["properties"].as<uint64_t>(), uint64_t((1u << 3) | (1u << 4)));
    EXPECT_EQ(root["shaderKeys"][1]["properties"].as<uint32_t>(), 32u);
    EXPECT_EQ(root["shaderKeys"][2]["properties"].as<uint64_t>(), old);
}

TEST(StreamMigrations, SceneV2ToV3ParticleSystemsMoveToTheirTargets){
    // S20: an old Particle System action drawing into a Points GameObject becomes an inline
    // effect on that GameObject; the action stays its controller (Play On Awake off), the empty
    // Points go, the log says what happened
    YAML::Node root = YAML::Load(
        "{formatVersion: 2, entities: ["
        "{type: Entity, entity: 1001, name: Fire, components: {transform: {position: [0, 0, 0]}, points: {maxPoints: 50, points: []}}},"
        "{type: Entity, entity: 1002, name: Fire Particles, components: {action: {state: Running, speed: 2, target: 1001},"
        " particlesystem: {maxParticles: 50, rate: 25, loop: true, lifeInitializer: {minLife: 1, maxLife: 2},"
        " bursts: [{time: 0, minCount: 5, maxCount: 7}]}}},"
        "{type: Entity, entity: 1003, name: Lonely, components: {particlesystem: {rate: 3}}}]}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    EXPECT_EQ(result.versionRead, 2);
    // 2 -> 3, then S29's 3 -> 4, S18's identity 4 -> 5, S21's 5 -> 6, S27's curve form 6 -> 7, the
    // identities 7 -> 8 (S44) and 8 -> 9 (S98), S92's 9 -> 10, S94's 10 -> 11 and the 2D Main Camera's 11 -> 12
    ASSERT_EQ(result.applied.size(), 11u);
    EXPECT_EQ(root["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));

    const YAML::Node fire = root["entities"][0]["components"];
    ASSERT_TRUE(fire["particlesystem"]);
    EXPECT_FALSE(fire["points"]) << "the empty Points of its only system go";
    EXPECT_FALSE(fire["particlesystem"]["playOnAwake"].as<bool>()) << "the action plays it";
    EXPECT_FLOAT_EQ(fire["particlesystem"]["playbackSpeed"].as<float>(), 2.0f);
    const std::string effect = fire["particlesystem"]["inlineEffect"].as<std::string>();
    EXPECT_NE(effect.find("\"rateOverTime\": 25"), std::string::npos) << effect;
    EXPECT_NE(effect.find("\"bursts\""), std::string::npos) << effect;

    const YAML::Node controller = root["entities"][1]["components"];
    EXPECT_TRUE(controller["action"]);
    EXPECT_FALSE(controller["particlesystem"]);

    // without a target the system stays where it was, and gets a Transform to emit from
    const YAML::Node lonely = root["entities"][2]["components"];
    EXPECT_TRUE(lonely["particlesystem"]);
    EXPECT_TRUE(lonely["transform"]);
    EXPECT_TRUE(lonely["particlesystem"]["playOnAwake"].as<bool>());

    ASSERT_EQ(result.log.lines.size(), 2u);
    EXPECT_NE(result.log.lines[0].find("Particle System of Fire Particles: converted to an inline effect on its target Fire"), std::string::npos)
        << result.log.lines[0];
    EXPECT_NE(result.log.lines[1].find("no Transform"), std::string::npos) << result.log.lines[1];

    // a format 3 scene is not touched again
    EXPECT_TRUE(StreamMigrations::migrate(DocumentKind::Scene, root).applied.empty());
}

TEST(StreamMigrations, OldUIParticleSystemKeepsItsUnscaledTime){
    // origin/main's (ui-scaling-text) UI particles: a Points emitter under a UI element and its old
    // Particle System child with useUnscaledTime; the converted system on the emitter keeps it
    YAML::Node root = YAML::Load(
        "{formatVersion: 2, entities: ["
        "{type: Entity, entity: 1001, name: Sparkle, components: {transform: {position: [0, 0, 0]}, points: {points: []}}},"
        "{type: Entity, entity: 1002, name: Particle System, components: {action: {state: Running, target: 1001},"
        " particlesystem: {maxParticles: 100, rate: 25, localSpace: true, useUnscaledTime: true}}},"
        "{type: Entity, entity: 1003, name: Scaled, components: {particlesystem: {rate: 3}}}]}");
    StreamMigrations::migrate(DocumentKind::Scene, root);
    const YAML::Node sparkle = root["entities"][0]["components"]["particlesystem"];
    ASSERT_TRUE(sparkle);
    ASSERT_TRUE(sparkle["useUnscaledTime"]);
    EXPECT_TRUE(sparkle["useUnscaledTime"].as<bool>());
    const ParticleSystemComponent decoded = Stream::decodeParticleSystemComponent(sparkle);
    EXPECT_TRUE(decoded.useUnscaledTime);
    EXPECT_EQ(decoded.inlineEffect.simulationSpace, particles::SimulationSpace::Local);
    // one without it is written as before (no key)
    EXPECT_FALSE(root["entities"][2]["components"]["particlesystem"]["useUnscaledTime"]);
}

TEST(StreamMigrations, SceneV2ToV3MovedSystemNamesItsOldGameObject){
    // S94 F2: an old script wraps the old system's GameObject (ParticleSystem(scene, e)); the
    // system moved to its target records it as legacyFrom, which reads back on the component.
    // One that stays where it was records nothing
    YAML::Node root = YAML::Load(
        "{formatVersion: 2, entities: ["
        "{type: Entity, entity: 1575, name: FxConfetti, components: {transform: {position: [0, 0, 0]}, points: {points: ~}}},"
        "{type: Entity, entity: 1576, name: FxConfettiSystem, components: {action: {state: Stopped, target: 1575},"
        " particlesystem: {maxParticles: 45, rate: 0, bursts: [{time: 0.001, minCount: 40, maxCount: 40}]}}},"
        "{type: Entity, entity: 1577, name: Lonely, components: {particlesystem: {rate: 3}}}]}");
    StreamMigrations::migrate(DocumentKind::Scene, root);
    const YAML::Node moved = root["entities"][0]["components"]["particlesystem"];
    ASSERT_TRUE(moved);
    ASSERT_TRUE(moved["legacyFrom"]);
    EXPECT_EQ(moved["legacyFrom"].as<uint64_t>(), 1576u);
    EXPECT_EQ(Stream::decodeParticleSystemComponent(moved).legacyFrom, (Entity)1576);
    EXPECT_FALSE(root["entities"][2]["components"]["particlesystem"]["legacyFrom"]) << "a system that did not move";
    EXPECT_EQ(Stream::decodeParticleSystemComponent(root["entities"][2]["components"]["particlesystem"]).legacyFrom, NULL_ENTITY);
    // written back only when set
    EXPECT_FALSE(Stream::encodeParticleSystemComponent(ParticleSystemComponent())["legacyFrom"]);
    EXPECT_EQ(Stream::encodeParticleSystemComponent(Stream::decodeParticleSystemComponent(moved))["legacyFrom"].as<uint64_t>(), 1576u);
}

TEST(StreamMigrations, PrefabV4ToV5ParticleSystems){
    YAML::Node root = YAML::Load(
        "{type: Prefab, version: 4, members: ["
        "{type: Entity, entity: 1001, name: Dust, components: {transform: {position: [0, 0, 0]}, points: {points: []}}},"
        "{type: Entity, entity: 1002, name: Dust FX, components: {action: {target: 1001}, particlesystem: {rate: 9}}}]}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Prefab, root);
    EXPECT_TRUE(result.migrated());
    EXPECT_EQ(root["version"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Prefab)) << "migrated to the current version";
    EXPECT_TRUE(root["members"][0]["components"]["particlesystem"]);
    EXPECT_FALSE(root["members"][1]["components"]["particlesystem"]);
}

TEST(StreamMigrations, SceneV5ToV6AnimationPlayerControllersMoveToAnimators){
    // upstream's (anim-layers) controller on the Animation Player: an Animator on the same
    // GameObject plays it (the player's checkbox, no retargeting: upstream had none) and the
    // player hands over to it, disabled with its clips and layers kept; a prefab instance's
    // override of the controller becomes an added Animator; layers are read as they are
    YAML::Node root = YAML::Load(
        "{formatVersion: 5, entities: ["
        "{type: Entity, entity: 1001, name: Granjero, components: {animationplayer: {enabled: true, clips: [{clip: anim/idle.anim, name: Idle}],"
        " layers: [{name: Base Layer}, {name: Holding, weight: 0.5, mask: anim/arm.mask}],"
        " controller: anim/granjero.controller, controllerGuid: aaaabbbbccccddddeeeeffff00001111}}},"
        "{type: Entity, entity: 1002, name: Plain, components: {animationplayer: {clips: [{clip: anim/walk.anim}], controller: ''}}},"
        "{type: Entity, entity: 1003, name: Instance, prefabInstance: {overrides: [{registryEntity: 1001,"
        " properties: {animationplayer: [controller, controllerGuid]},"
        " components: {animationplayer: {controller: anim/other.controller, controllerGuid: 0000111122223333444455556666aaaa}}}]}}]}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    EXPECT_EQ(result.versionRead, 5);
    ASSERT_EQ(result.applied.size(), 8u) << "5 -> 6, S27's curve form 6 -> 7 (no lines), S44's sheet sprites 7 -> 8, S98's mesh assets 8 -> 9, S92's 9 -> 10, S94's 10 -> 11, the 2D Main Camera's 11 -> 12, then the rotations by name 12 -> 13";
    EXPECT_EQ(root["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));

    const YAML::Node granjero = root["entities"][0]["components"];
    ASSERT_TRUE(granjero["animator"]);
    EXPECT_EQ(granjero["animator"]["controller"].as<std::string>(), "anim/granjero.controller");
    EXPECT_EQ(granjero["animator"]["controllerGuid"].as<std::string>(), "aaaabbbbccccddddeeeeffff00001111");
    EXPECT_TRUE(granjero["animator"]["enabled"].as<bool>());
    EXPECT_EQ(granjero["animator"]["retarget"].as<std::string>(), "off");
    EXPECT_FALSE(granjero["animationplayer"]["controller"]);
    EXPECT_FALSE(granjero["animationplayer"]["controllerGuid"]);
    EXPECT_FALSE(granjero["animationplayer"]["enabled"].as<bool>()) << "the player hands over";
    EXPECT_EQ(granjero["animationplayer"]["layers"].size(), 2u) << "its layers kept";
    EXPECT_EQ(granjero["animationplayer"]["clips"].size(), 1u) << "its clips kept";

    const YAML::Node plain = root["entities"][1]["components"];
    EXPECT_FALSE(plain["animator"]) << "an empty controller is no Animator";
    EXPECT_FALSE(plain["animationplayer"]["controller"]);

    const YAML::Node entry = root["entities"][2]["prefabInstance"]["overrides"][0];
    bool added = false;
    for (const YAML::Node& name : entry["addedComponents"]) added = added || name.as<std::string>() == "animator";
    EXPECT_TRUE(added);
    EXPECT_EQ(entry["components"]["animator"]["controller"].as<std::string>(), "anim/other.controller");
    bool enabledOverride = false, controllerOverride = false;
    for (const YAML::Node& name : entry["properties"]["animationplayer"]){
        enabledOverride = enabledOverride || name.as<std::string>() == "enabled";
        controllerOverride = controllerOverride || name.as<std::string>() == "controller";
    }
    EXPECT_TRUE(enabledOverride);
    EXPECT_FALSE(controllerOverride);
    EXPECT_FALSE(entry["components"]["animationplayer"]["enabled"].as<bool>());
    // then S94's 10 -> 11: the two Animators keep their root drift (a deliberate addition, S94 F33)
    ASSERT_EQ(result.log.lines.size(), 2u);
    EXPECT_NE(result.log.lines[0].find("2 players got an Animator"), std::string::npos) << result.log.lines[0];
    EXPECT_NE(result.log.lines[1].find("keep"), std::string::npos) << result.log.lines[1];

    // a prefab's members the same way (6 -> 7, then the curve form 7 -> 8)
    YAML::Node prefab = YAML::Load(
        "{type: Prefab, version: 6, members: [{type: Entity, entity: 1001, components: {animationplayer: {enabled: false, controller: anim/c.controller}}}]}");
    const MigrationResult prefabResult = StreamMigrations::migrate(DocumentKind::Prefab, prefab);
    EXPECT_TRUE(prefabResult.migrated());
    EXPECT_EQ(prefab["version"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Prefab));
    EXPECT_EQ(prefab["members"][0]["components"]["animator"]["controller"].as<std::string>(), "anim/c.controller");
    EXPECT_FALSE(prefab["members"][0]["components"]["animator"]["enabled"].as<bool>()) << "a disabled player: a disabled Animator";
}

// S94 F24 (AC24): scene 8 -> 9 and prefab 9 -> 10 turn a Text's pivotBaseline / pivotCentered into
// its alignment (false: the old defaults, Bottom and Left, so an instance's override keeps its
// value), children and prefab instance overrides included, the overridden names renamed
TEST(StreamMigrations, SceneV8TextPivotsBecomeAnchor){
    YAML::Node root = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/scene-v8-text.scene")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(root["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));
    // S92's 9 -> 10 logs the scene's HTML UI render mode first
    ASSERT_EQ(result.log.lines.size(), 2u);
    EXPECT_NE(result.log.lines[0].find("Screen Space - Camera"), std::string::npos) << result.log.lines[0];
    EXPECT_NE(result.log.lines[1].find("3 Texts'"), std::string::npos) << result.log.lines[1];

    const YAML::Node plaque = root["entities"][0]["components"]["text"];
    EXPECT_EQ(plaque["anchorVertical"].as<std::string>(), "baseline");
    EXPECT_EQ(plaque["anchorHorizontal"].as<std::string>(), "center");
    EXPECT_FALSE(plaque["pivotBaseline"]);
    EXPECT_FALSE(plaque["pivotCentered"]);
    EXPECT_EQ(plaque["text"].as<std::string>(), "12");

    const YAML::Node caption = root["entities"][0]["children"][0]["components"]["text"];
    EXPECT_EQ(caption["anchorVertical"].as<std::string>(), "bottom");
    EXPECT_EQ(caption["anchorHorizontal"].as<std::string>(), "left");

    const YAML::Node instance = root["entities"][1]["prefabInstance"]["overrides"][0];
    EXPECT_EQ(instance["components"]["text"]["anchorHorizontal"].as<std::string>(), "left");
    EXPECT_FALSE(instance["components"]["text"]["anchorVertical"]);
    EXPECT_EQ(instance["properties"]["text"][0].as<std::string>(), "anchorHorizontal");
    EXPECT_EQ(instance["properties"]["text"][1].as<std::string>(), "text");

    // what the Text decodes to
    TextComponent text;
    const YAML::Node component = root["entities"][0]["components"]["text"];
    reflect::decodeInto(ComponentType::TextComponent, component, &text, nullptr);
    EXPECT_EQ(text.anchorVertical, TextAnchorVertical::BASELINE);
    EXPECT_EQ(text.anchorHorizontal, TextAnchorHorizontal::CENTER);
}

TEST(StreamMigrations, PrefabV9TextPivotsBecomeAnchor){
    YAML::Node root = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/prefab-v9-text.prefab")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Prefab, root);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(root["version"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Prefab));
    const YAML::Node sign = root["members"][0]["components"]["text"];
    EXPECT_EQ(sign["anchorVertical"].as<std::string>(), "baseline");
    EXPECT_EQ(sign["anchorHorizontal"].as<std::string>(), "center");
    EXPECT_FALSE(sign["pivotBaseline"]);
}

// S94 F33, F34: with Apply Root Motion off a clip with a root_motion block plays in place now. An
// Animator or Animation Player of scene 8 or prefab 9 (children included) keeps the drift it played
// with (legacyRootDrift); one with Apply Root Motion on and an instance's overrides are left as they
// are; a component written now has none
TEST(StreamMigrations, SceneV8AnimatorsKeepTheirRootDrift){
    YAML::Node root = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/scene-v8-root-motion.scene")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(root["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));
    // S92's 9 -> 10 logs the scene's HTML UI render mode first
    ASSERT_EQ(result.log.lines.size(), 2u);
    EXPECT_NE(result.log.lines[0].find("Screen Space - Camera"), std::string::npos) << result.log.lines[0];
    EXPECT_NE(result.log.lines[1].find("2 Animators and Animation Players keep"), std::string::npos) << result.log.lines[1];

    const YAML::Node hero = root["entities"][0]["components"]["animator"];
    ASSERT_TRUE(hero["legacyRootDrift"]);
    EXPECT_TRUE(hero["legacyRootDrift"].as<bool>());
    AnimatorComponent animator;
    reflect::decodeInto(ComponentType::AnimatorComponent, hero, &animator, nullptr);
    EXPECT_TRUE(animator.legacyRootDrift);
    EXPECT_FALSE(animator.applyRootMotion);

    const YAML::Node dancer = root["entities"][0]["children"][0]["components"]["animationplayer"];
    ASSERT_TRUE(dancer["legacyRootDrift"]);
    EXPECT_TRUE(Stream::decodeAnimationPlayerComponent(dancer).legacyRootDrift);

    EXPECT_FALSE(root["entities"][1]["components"]["animator"]["legacyRootDrift"]) << "Apply Root Motion on: nothing changed";
    const YAML::Node overrides = root["entities"][2]["prefabInstance"]["overrides"][0];
    EXPECT_FALSE(overrides["components"]["animator"]["legacyRootDrift"]) << "an override follows its prefab";
    EXPECT_EQ(overrides["properties"]["animator"].size(), 1u);

    // written back only when set
    EXPECT_FALSE(Stream::encodeAnimationPlayerComponent(AnimationPlayerComponent())["legacyRootDrift"]);
    EXPECT_TRUE(Stream::encodeAnimationPlayerComponent(Stream::decodeAnimationPlayerComponent(dancer))["legacyRootDrift"].as<bool>());
}

TEST(StreamMigrations, SceneV8FbxImportIdsNameUsedMaterials){
    // A scene saved before the FBX Submesh Order (S94 F42) stored "1-<hash>" for parts the importer
    // made in the Used Materials order, the only one then; that id reads as Material Slots now, so a
    // project the migration keeps on Used Materials refused to export every such scene (exportfix A).
    YAML::Node root = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/scene-v8-fbx-imports.scene")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(root["imports"]["assets/models/npc/shopkeeper@run.fbx"].as<std::string>(), "1-588905834d5f4e7d-aa19623c")
        << "FbxImport.AnImportFromBeforeSlotOrderHasTheUsedMaterialsId pins the suffix";
    EXPECT_EQ(root["imports"]["assets/models/props/crate.fbx"].as<std::string>(), "1-0123456789abcdef-5f0e1d2c")
        << "an id with options names its order already";
    const bool logged = std::any_of(result.log.lines.begin(), result.log.lines.end(), [](const std::string& line) {
        return line.find("1 FBX model keeps the Used Materials submesh order") != std::string::npos;
    });
    EXPECT_TRUE(logged);

    // a scene saved since keeps its ids as they are
    YAML::Node newer = YAML::Load("{formatVersion: 9, imports: {a.fbx: 1-588905834d5f4e7d}, entities: []}");
    StreamMigrations::migrate(DocumentKind::Scene, newer);
    EXPECT_EQ(newer["imports"]["a.fbx"].as<std::string>(), "1-588905834d5f4e7d");
}

TEST(StreamMigrations, PrefabV9AnimationPlayersKeepTheirRootDrift){
    YAML::Node root = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/prefab-v9-root-motion.prefab")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Prefab, root);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(root["version"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Prefab));
    const YAML::Node walker = root["members"][0]["components"]["animationplayer"];
    ASSERT_TRUE(walker["legacyRootDrift"]);
    EXPECT_TRUE(Stream::decodeAnimationPlayerComponent(walker).legacyRootDrift);

    YAML::Node current = YAML::Load("{type: Prefab, version: " + std::to_string(StreamMigrations::currentVersion(DocumentKind::Prefab)) +
                                    ", members: [{type: Entity, entity: 1001, components: {animator: {enabled: true}}}]}");
    EXPECT_FALSE(StreamMigrations::migrate(DocumentKind::Prefab, current).migrated());
    EXPECT_FALSE(current["members"][0]["components"]["animator"]["legacyRootDrift"]);
}

// S94 F5 (AC5), F42: a project written before Transparency Sort Mode Default followed the projection
// sorted every camera by the distance: it loads as Perspective; one that named a mode keeps it,
// and a project of format 2 without the key is Default. Its FBX submeshes were the used material
// slots in order: it keeps FBX Submesh Order Used Materials beside its other Mesh settings, and a
// project of format 2 without the key follows the material slots
TEST(StreamMigrations, ProjectV1KeepsPerspectiveSort){
    YAML::Node root = YAML::LoadFile(jasperengine::editor::test::fixture("migrations/project-v1-sort.yaml").string());
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Project, root);
    EXPECT_EQ(result.versionRead, 1);
    EXPECT_EQ(result.versionCurrent, 2);
    EXPECT_TRUE(result.migrated());
    EXPECT_EQ(root["formatVersion"].as<int>(), 2);
    ASSERT_TRUE(root["transparencySortMode"]);
    TransparencySortMode mode = TransparencySortMode::DEFAULT;
    EXPECT_TRUE(SortingLayers::transparencySortModeFromToken(root["transparencySortMode"].as<std::string>(), mode));
    EXPECT_EQ(mode, TransparencySortMode::PERSPECTIVE);
    EXPECT_EQ(root["sortingLayers"].size(), 2u);
    EXPECT_EQ(result.log.lines.size(), 2u);
    ASSERT_TRUE(root["mesh"]["fbxSubmeshOrder"]);
    ModelProjectSettings meshSettings;
    decodeModelProjectSettings(root["mesh"], meshSettings);
    EXPECT_EQ(meshSettings.fbxSubmeshOrder, FbxSubmeshOrder::UsedMaterials);
    EXPECT_EQ(meshSettings.cacheSizeMB, 4096) << "the other Mesh settings stay";
    EXPECT_EQ(encodeModelProjectSettings(meshSettings)["fbxSubmeshOrder"].as<std::string>(), "used_materials");

    YAML::Node axis = YAML::Load("{formatVersion: 1, name: A, transparencySortMode: custom_axis}");
    StreamMigrations::migrate(DocumentKind::Project, axis);
    EXPECT_EQ(axis["transparencySortMode"].as<std::string>(), "custom_axis");

    EXPECT_EQ(axis["mesh"]["fbxSubmeshOrder"].as<std::string>(), "used_materials");

    YAML::Node current = YAML::Load("{formatVersion: 2, name: B}");
    EXPECT_FALSE(StreamMigrations::migrate(DocumentKind::Project, current).migrated());
    EXPECT_FALSE(current["transparencySortMode"]);
    EXPECT_FALSE(current["mesh"]);
    decodeModelProjectSettings(current["mesh"], meshSettings);
    EXPECT_EQ(meshSettings.fbxSubmeshOrder, FbxSubmeshOrder::MaterialSlots);
    EXPECT_FALSE(encodeModelProjectSettings(meshSettings)["fbxSubmeshOrder"]) << "the default is not written";
}

TEST(StreamMigrations, SceneV9ToV10KeepsTheCameraRenderMode){
    // S92: an absent htmlUiRenderMode is Screen Space - Overlay now; a scene saved before it drew
    // its screen documents in the camera pass, so it keeps Screen Space - Camera
    YAML::Node root = YAML::Load("{formatVersion: 9, scene: {backgroundColor: [0, 0, 0, 1]}, entities: []}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    ASSERT_EQ(result.applied.size(), 4u) << "S92's 9 -> 10, S94's 10 -> 11 (no texts or animators), 11 -> 12 (no 2D scene), then 12 -> 13";
    EXPECT_EQ(root["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));
    EXPECT_EQ(root["scene"]["htmlUiRenderMode"].as<std::string>(), "camera");
    ASSERT_EQ(result.log.lines.size(), 1u);
    EXPECT_NE(result.log.lines[0].find("Screen Space - Camera"), std::string::npos) << result.log.lines[0];

    // a mode already written stays (a hand edit, or a key copied from a newer scene)
    YAML::Node overlay = YAML::Load("{formatVersion: 9, scene: {htmlUiRenderMode: overlay}, entities: []}");
    StreamMigrations::migrate(DocumentKind::Scene, overlay);
    EXPECT_EQ(overlay["scene"]["htmlUiRenderMode"].as<std::string>(), "overlay");

    // without a settings map nothing is added: the map would change how its other absent keys decode
    YAML::Node bare = YAML::Load("{formatVersion: 9, entities: []}");
    StreamMigrations::migrate(DocumentKind::Scene, bare);
    EXPECT_FALSE(bare["scene"]);

    // a current scene is not touched: absent is Overlay
    YAML::Node current = YAML::Load("{formatVersion: " + std::to_string(StreamMigrations::currentVersion(DocumentKind::Scene)) +
                                    ", scene: {backgroundColor: [0, 0, 0, 1]}, entities: []}");
    EXPECT_FALSE(StreamMigrations::migrate(DocumentKind::Scene, current).migrated());
    EXPECT_FALSE(current["scene"]["htmlUiRenderMode"]);
}

// no-camera spec: a 2D scene without a camera of its own drew through a default orthographic camera,
// which is gone; it gets that camera as a "Main Camera" GameObject, and only where the old rule drew
// through the default one (no main camera, or one gone or without its Camera component)
TEST(StreamMigrations, SceneV11To12Gives2DScenesTheirMainCamera){
    auto migrated = [](const std::string& text, MigrationResult* out = nullptr){
        YAML::Node root = YAML::Load(text);
        const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
        if (out) *out = result;
        return root;
    };
    MigrationResult result;
    YAML::Node none = migrated("{formatVersion: 11, sceneType: scene_2d, mainCamera: 0, entities: ["
                               "{type: Entity, entity: 1001, name: Hero, children: [{type: Entity, entity: 1007, name: Hat}]},"
                               "{type: Entity, entity: 1003, name: Ship}]}", &result);
    EXPECT_EQ(none["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));
    ASSERT_EQ(none["entities"].size(), 3u);
    const YAML::Node camera = none["entities"][2];
    EXPECT_EQ(camera["entity"].as<uint64_t>(), 1008u) << "above every id the scene holds, nested ones too";
    EXPECT_EQ(none["mainCamera"].as<uint64_t>(), 1008u);
    EXPECT_EQ(camera["name"].as<std::string>(), "Main Camera");
    EXPECT_EQ(camera["components"]["camera"]["type"].as<std::string>(), "camera_ortho");
    EXPECT_FALSE(camera["components"]["camera"]["transparentSort"].as<bool>());
    EXPECT_FALSE(camera["components"]["camera"]["depthTest"].as<bool>());
    ASSERT_EQ(result.log.lines.size(), 1u);
    EXPECT_NE(result.log.lines[0].find("Main Camera"), std::string::npos) << result.log.lines[0];

    // an empty 2D scene: the first user id
    YAML::Node empty = migrated("{formatVersion: 11, sceneType: scene_2d, entities: []}");
    EXPECT_EQ(empty["mainCamera"].as<uint64_t>(), (uint64_t)EntityManager::firstUserEntity());

    // a main camera gone, or without its Camera component: the old rule drew through the default one
    YAML::Node gone = migrated("{formatVersion: 11, sceneType: scene_2d, mainCamera: 1005, entities: [{type: Entity, entity: 1001}]}");
    EXPECT_EQ(gone["mainCamera"].as<uint64_t>(), 1006u);
    YAML::Node bare = migrated("{formatVersion: 11, sceneType: scene_2d, mainCamera: 1001, entities: "
                               "[{type: Entity, entity: 1001, components: {transform: {position: [0, 0, 0]}}}]}");
    EXPECT_EQ(bare["mainCamera"].as<uint64_t>(), 1002u);

    // a main camera of its own, a 3D or a UI scene: left as they are
    const std::string own = "{formatVersion: 11, sceneType: scene_2d, mainCamera: 1001, entities: "
                            "[{type: Entity, entity: 1001, components: {camera: {type: camera_ortho}}}]}";
    EXPECT_EQ(migrated(own)["entities"].size(), 1u);
    EXPECT_EQ(migrated(own)["mainCamera"].as<uint64_t>(), 1001u);
    EXPECT_EQ(migrated("{formatVersion: 11, sceneType: scene_3d, mainCamera: 0, entities: []}")["entities"].size(), 0u);
    EXPECT_EQ(migrated("{formatVersion: 11, sceneType: scene_ui, mainCamera: 0, entities: []}")["entities"].size(), 0u);

    // a main camera in a prefab instance: its components are the prefab's, not the file's
    YAML::Node member = migrated("{formatVersion: 11, sceneType: scene_2d, mainCamera: 1004, entities: [{type: Entity, entity: 1002, "
                                 "prefabInstance: {version: 3, memberIds: [[1002, 1004]]}}]}", &result);
    EXPECT_EQ(member["entities"].size(), 1u);
    EXPECT_EQ(member["mainCamera"].as<uint64_t>(), 1004u);
    ASSERT_EQ(result.log.lines.size(), 1u);
    EXPECT_NE(result.log.lines[0].find("prefab instance"), std::string::npos) << result.log.lines[0];

    // a current 2D scene without a camera is not touched: it draws no world now
    YAML::Node current = migrated("{formatVersion: " + std::to_string(StreamMigrations::currentVersion(DocumentKind::Scene)) +
                                  ", sceneType: scene_2d, mainCamera: 0, entities: []}");
    EXPECT_EQ(current["entities"].size(), 0u);
}

namespace {
    // (w, x, y, z) of the rotations the fixtures hold as [w, x, y, z]
    const Quaternion kStreamMigrationsTurn(0.4823573f, 0.1215465f, -0.8648481f, -0.0677909f);
    const Quaternion kStreamMigrationsYaw(0.9238795f, 0.0f, 0.3826834f, 0.0f);
    // the Rotate Tracks fixtures' other keys: a non-unit value, tangents zero and non-unit
    const Quaternion kStreamMigrationsDoubleYaw(1.847759f, 0.0f, 0.7653668f, 0.0f);
    const Quaternion kStreamMigrationsZero(0.0f, 0.0f, 0.0f, 0.0f);
    const Quaternion kStreamMigrationsTangent(2.5f, -1.25f, 0.5f, 3.0f);
    const Quaternion kStreamMigrationsOtherTangent(-0.75f, 0.125f, 4.0f, -2.0f);

    // a rotation the migration wrote: a map of exactly x, y, z and w
    Quaternion streamMigrationsNamed(const YAML::Node& node){
        EXPECT_TRUE(node.IsMap() && node.size() == 4) << YAML::Dump(node);
        if (!node.IsMap()) return Quaternion(0.0f, 0.0f, 0.0f, 0.0f);
        return Quaternion(node["w"].as<float>(), node["x"].as<float>(), node["y"].as<float>(), node["z"].as<float>());
    }
}

// #579 (owner decision 2026-12-08): scene 12 -> 13 writes every rotation a scene of format 12 holds
// as [w, x, y, z] by name, {x, y, z, w}, in its GameObjects, their children and prefab instance
// overrides; four numbers under another key (a shader uniform named rotation) and a rotation already
// named (a hand edit) stay as they are
TEST(StreamMigrations, SceneV12To13NamesRotations){
    YAML::Node root = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/scene-v12-rotations.scene")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(result.versionRead, 12);
    EXPECT_EQ(root["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));

    const YAML::Node turned = root["entities"][0]["components"];
    EXPECT_EQ(streamMigrationsNamed(turned["transform"]["rotation"]), kStreamMigrationsTurn);
    EXPECT_EQ(streamMigrationsNamed(turned["transform"]["billboardRotation"]), kStreamMigrationsYaw);
    EXPECT_EQ(streamMigrationsNamed(turned["rigidbody"]["inertiaTensorRotation"]), kStreamMigrationsYaw);
    EXPECT_EQ(streamMigrationsNamed(turned["rigidbody"]["colliders"][0]["rotation"]), kStreamMigrationsTurn);
    EXPECT_EQ(streamMigrationsNamed(turned["joint3d"]["targetRotation"]), kStreamMigrationsTurn);
    EXPECT_EQ(streamMigrationsNamed(turned["joint3d"]["motorTargetRotation"]), kStreamMigrationsYaw);
    EXPECT_EQ(streamMigrationsNamed(turned["rotationtween"]["startRotation"]), kStreamMigrationsTurn);
    EXPECT_EQ(streamMigrationsNamed(turned["rotationtween"]["endRotation"]), kStreamMigrationsYaw);
    EXPECT_EQ(streamMigrationsNamed(turned["bone"]["bindRotation"]), kStreamMigrationsTurn);
    const YAML::Node rows = root["entities"][0]["children"][0]["components"];
    EXPECT_EQ(streamMigrationsNamed(rows["transform"]["rotation"]), kStreamMigrationsYaw);
    EXPECT_EQ(streamMigrationsNamed(rows["instancedmesh"]["instances"][0]["rotation"]), kStreamMigrationsTurn);
    const YAML::Node uniform = root["entities"][1]["components"]["skybox"]["shaderUniforms"]["rotation"];
    ASSERT_TRUE(uniform.IsSequence());
    EXPECT_EQ(uniform.size(), 4u);

    // a prefab instance's override, a rotation already named, one that is no rotation at all
    YAML::Node instance = YAML::Load("{formatVersion: 12, entities: [{type: Entity, entity: 20, components: {transform: "
                                     "{rotation: {x: 0, y: 1, z: 0, w: 0}, scale: [1, 1, 1]}}, prefabInstance: {version: 3, overrides: "
                                     "[{registryEntity: 1002, properties: {transform: [rotation]}, components: {transform: "
                                     "{rotation: [0.9238795, 0, 0.3826834, 0]}}}]}}, {type: Entity, entity: 21, components: "
                                     "{transform: {rotation: [1, 2, 3]}}}]}");
    StreamMigrations::migrate(DocumentKind::Scene, instance);
    const YAML::Node entity = instance["entities"][0];
    EXPECT_EQ(streamMigrationsNamed(entity["prefabInstance"]["overrides"][0]["components"]["transform"]["rotation"]), kStreamMigrationsYaw);
    EXPECT_EQ(streamMigrationsNamed(entity["components"]["transform"]["rotation"]), Quaternion(0.0f, 0.0f, 1.0f, 0.0f));
    EXPECT_EQ(instance["entities"][1]["components"]["transform"]["rotation"].size(), 3u) << "left for the decoder to report";

    // a file of the current format is not touched: four numbers there are refused when read
    YAML::Node current = YAML::Load("{formatVersion: " + std::to_string(StreamMigrations::currentVersion(DocumentKind::Scene)) +
                                    ", entities: [{type: Entity, entity: 1, components: {transform: {rotation: [1, 0, 0, 0]}}}]}");
    StreamMigrations::migrate(DocumentKind::Scene, current);
    EXPECT_TRUE(current["entities"][0]["components"]["transform"]["rotation"].IsSequence());
}

TEST(StreamMigrations, PrefabV11To12NamesRotations){
    YAML::Node prefab = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/prefab-v11-rotations.prefab")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Prefab, prefab);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(prefab["version"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Prefab));
    const YAML::Node root = prefab["members"][0];
    EXPECT_EQ(streamMigrationsNamed(root["components"]["transform"]["rotation"]), kStreamMigrationsTurn);
    EXPECT_EQ(streamMigrationsNamed(root["components"]["rigidbody"]["colliders"][0]["rotation"]), kStreamMigrationsYaw);
    EXPECT_EQ(streamMigrationsNamed(root["children"][0]["components"]["transform"]["rotation"]), kStreamMigrationsYaw);
}

namespace {
    // Every rotation a component's file text can hold (its reflected Quaternion fields that a file is
    // read for, at its top level, in a struct of it, in each element of a list of structs, or each
    // element of a list of rotations: key "[]" last), by its keys below the component's value
    struct StreamMigrationsStoredQuat {
        std::string path;
        std::string component;
        std::vector<std::string> keys;
    };

    void streamMigrationsStoredQuats(const reflect::StructDesc& desc, const std::string& component, const std::string& prefix,
                                     std::vector<std::string> keys, std::vector<StreamMigrationsStoredQuat>& out){
        for (const reflect::FieldDesc& field : desc.fields){
            if (!reflect::isSaved(field)) continue;
            const std::string key = field.yamlKey ? field.yamlKey : field.name;
            std::vector<std::string> below = keys;
            below.push_back(key);
            if (field.kind == reflect::Kind::Quat){
                out.push_back({prefix + key, component, below});
            }else if (field.kind == reflect::Kind::Array && !field.structDesc && field.elementOps && field.elementOps->kind == reflect::Kind::Quat){
                below.push_back("[]");
                out.push_back({prefix + key + "[]", component, below});
            }else if ((field.kind == reflect::Kind::Struct || field.kind == reflect::Kind::Array) && field.structDesc){
                if (field.kind == reflect::Kind::Array) below.push_back("[]");
                streamMigrationsStoredQuats(*field.structDesc, component, prefix + key + (field.kind == reflect::Kind::Array ? "[]." : "."), below, out);
            }
        }
    }

    // the node at keys below value ("[]": the first element of a list), made on the way (reset, not
    // =, moves the handle: = would write into the node it holds)
    YAML::Node streamMigrationsAt(YAML::Node value, const std::vector<std::string>& keys, size_t count){
        for (size_t i = 0; i < count; i++){
            if (keys[i] == "[]"){
                if (value.size() == 0) value.push_back(YAML::Node(YAML::NodeType::Map));
                value.reset(value[0]);
            }else{
                if (!value[keys[i]]) value[keys[i]] = (i + 1 < keys.size() && keys[i + 1] == "[]") ? YAML::Node(YAML::NodeType::Sequence)
                                                                                                  : YAML::Node(YAML::NodeType::Map);
                value.reset(value[keys[i]]);
            }
        }
        return value;
    }

    // a component value holding [w, x, y, z] of kStreamMigrationsYaw where quat names a rotation
    YAML::Node streamMigrationsValueAt(const StreamMigrationsStoredQuat& quat){
        YAML::Node value(YAML::NodeType::Map);
        YAML::Node owner = streamMigrationsAt(value, quat.keys, quat.keys.size() - 1);
        const YAML::Node wxyz = YAML::Load("[0.9238795, 0, 0.3826834, 0]");
        if (quat.keys.back() == "[]") owner.push_back(wxyz);
        else owner[quat.keys.back()] = wxyz;
        return value;
    }

    bool streamMigrationsNamedAt(YAML::Node value, const StreamMigrationsStoredQuat& quat){
        const YAML::Node named = streamMigrationsAt(value, quat.keys, quat.keys.size());
        return named.IsMap() && named.size() == 4 && streamMigrationsNamed(named) == kStreamMigrationsYaw;
    }
}

// #579: the migration names every rotation a file can hold, not a list that a new Quaternion field
// leaves behind (the decoder refuses four numbers in a file of the current format). The walk is the
// reflection's own: a field the encoder writes as a rotation, or as a list of them, is found here
// (Rotate Tracks' values and tangents were missed by a walk of structs only, E1211)
TEST(StreamMigrations, EveryStoredRotationIsNamed){
    std::vector<StreamMigrationsStoredQuat> quats;
    for (const reflect::ComponentDesc* desc : reflect::all()){
        streamMigrationsStoredQuats(desc->body, desc->key, std::string(desc->key) + ".", {}, quats);
    }
    ASSERT_GE(quats.size(), 14u) << "the walk found the rotations of Transform, Rigidbody, Joint 3D, Bone, Rotation Tween, Mesh Instancing and Rotate Tracks";
    std::vector<std::string> unnamed;
    std::vector<std::string> unrepaired;
    for (const StreamMigrationsStoredQuat& quat : quats){
        YAML::Node value = streamMigrationsValueAt(quat);
        StreamMigrations::nameRotations(quat.component, value);
        if (!streamMigrationsNamedAt(value, quat)){
            unnamed.push_back(quat.path);
        }
        // a list of rotations: the ones a shipped step stamped scene 13 / prefab 12 as four numbers
        // are named when a file of that version is read
        if (quat.keys.back() == "[]"){
            const std::pair<DocumentKind, const char*> documents[] = {
                {DocumentKind::Scene, "{formatVersion: 13, entities: [{type: Entity, entity: 1, components: {}}]}"},
                {DocumentKind::Prefab, "{type: Prefab, version: 12, root: 1, members: [{type: Entity, entity: 1, components: {}}]}"}};
            for (const auto& [kind, text] : documents){
                YAML::Node root = YAML::Load(text);
                YAML::Node components = root[kind == DocumentKind::Prefab ? "members" : "entities"][0]["components"];
                components[quat.component] = streamMigrationsValueAt(quat);
                StreamMigrations::migrate(kind, root);
                if (!streamMigrationsNamedAt(components[quat.component], quat)){
                    unrepaired.push_back(std::string(StreamMigrations::kindName(kind)) + " " + quat.path);
                }
            }
        }
    }
    EXPECT_TRUE(unnamed.empty()) << "left as four numbers: " << ::testing::PrintToString(unnamed);
    EXPECT_TRUE(unrepaired.empty()) << "left as four numbers at scene 13 / prefab 12: " << ::testing::PrintToString(unrepaired);
}

// E1211: scene 12 -> 13 / prefab 11 -> 12 name the [w, x, y, z] of a Rotate Tracks' values and
// tangents (lists of rotations, which the first table had no entry for), in GameObjects, prefab
// instance overrides and an older editor's clipboard text
TEST(StreamMigrations, SceneV12To13NamesRotationTracks){
    YAML::Node root = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/scene-v12-rotation-tracks.scene")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(result.versionRead, 12);
    const YAML::Node tracks = root["entities"][0]["components"]["rotatetracks"];
    for (const char* list : {"values", "inTangents", "outTangents"}){
        SCOPED_TRACE(list);
        ASSERT_EQ(tracks[list].size(), 2u);
    }
    // each component carried over as written: no normalising of a non-unit value, nor of a zero or
    // non-unit tangent (a derivative, not a rotation)
    EXPECT_EQ(streamMigrationsNamed(tracks["values"][0]), kStreamMigrationsTurn);
    EXPECT_EQ(streamMigrationsNamed(tracks["values"][1]), kStreamMigrationsDoubleYaw);
    EXPECT_EQ(streamMigrationsNamed(tracks["inTangents"][0]), kStreamMigrationsZero);
    EXPECT_EQ(streamMigrationsNamed(tracks["inTangents"][1]), kStreamMigrationsTangent);
    EXPECT_EQ(streamMigrationsNamed(tracks["outTangents"][0]), kStreamMigrationsOtherTangent);
    EXPECT_EQ(streamMigrationsNamed(tracks["outTangents"][1]), kStreamMigrationsZero);
    EXPECT_EQ(YAML::Dump(tracks["inTangents"][1]), "{x: -1.25, y: 0.5, z: 3, w: 2.5}");
    EXPECT_EQ(result.applied.size(), 1u) << "the 12 -> 13 step only: the repair of 13 runs for a file read at 13";

    YAML::Node instance = YAML::Load("{formatVersion: 12, entities: [{type: Entity, entity: 20, components: {transform: "
                                     "{rotation: [1, 0, 0, 0]}}, prefabInstance: {version: 3, overrides: [{registryEntity: 1002, "
                                     "properties: {rotatetracks: [values]}, components: {rotatetracks: {values: [[0.9238795, 0, 0.3826834, 0], "
                                     "[1, 2, 3]]}}}]}}]}");
    StreamMigrations::migrate(DocumentKind::Scene, instance);
    const YAML::Node overridden = instance["entities"][0]["prefabInstance"]["overrides"][0]["components"]["rotatetracks"]["values"];
    EXPECT_EQ(streamMigrationsNamed(overridden[0]), kStreamMigrationsYaw);
    EXPECT_EQ(overridden[1].size(), 3u) << "left for the decoder to report";

    YAML::Node clipboard = YAML::Load("{values: [[0.4823573, 0.1215465, -0.8648481, -0.0677909]], outTangents: [[0.9238795, 0, 0.3826834, 0]]}");
    StreamMigrations::nameRotations("rotatetracks", clipboard);
    EXPECT_EQ(streamMigrationsNamed(clipboard["values"][0]), kStreamMigrationsTurn);
    EXPECT_EQ(streamMigrationsNamed(clipboard["outTangents"][0]), kStreamMigrationsYaw);
}

TEST(StreamMigrations, PrefabV11To12NamesRotationTracks){
    YAML::Node prefab = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/prefab-v11-rotation-tracks.prefab")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Prefab, prefab);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(prefab["version"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Prefab));
    const YAML::Node tracks = prefab["members"][0]["components"]["rotatetracks"];
    EXPECT_EQ(streamMigrationsNamed(tracks["values"][0]), kStreamMigrationsTurn);
    EXPECT_EQ(streamMigrationsNamed(tracks["values"][1]), kStreamMigrationsDoubleYaw);
    EXPECT_EQ(streamMigrationsNamed(tracks["inTangents"][0]), kStreamMigrationsZero);
    EXPECT_EQ(streamMigrationsNamed(tracks["inTangents"][1]), kStreamMigrationsTangent);
    EXPECT_EQ(streamMigrationsNamed(tracks["outTangents"][0]), kStreamMigrationsOtherTangent);
}

// E1211: the shipped 12 -> 13 step left those lists [w, x, y, z] and stamped 13; merge-scene and
// Convert to Sprite Sheet wrote such files. A file read at scene 13 / prefab 12 has them named (one
// log line with the count), and only them: any other four-number rotation there stays refused. Named
// once, the file reads with nothing left to repair
TEST(StreamMigrations, SceneV13RepairsRotationTracks){
    YAML::Node root = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/scene-v13-rotation-tracks.scene")));
    root["entities"][0]["components"]["bone"] = YAML::Load("{bindRotation: [0.9238795, 0, 0.3826834, 0]}");
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    ASSERT_TRUE(result.migrated());
    EXPECT_EQ(result.versionRead, 13);
    ASSERT_EQ(result.applied.size(), 1u);
    ASSERT_EQ(result.log.lines.size(), 1u);
    EXPECT_NE(result.log.lines[0].find("Rotate Tracks: 6 key values"), std::string::npos) << result.log.lines[0];
    EXPECT_EQ(root["formatVersion"].as<int>(), 13);
    const YAML::Node components = root["entities"][0]["components"];
    EXPECT_EQ(streamMigrationsNamed(components["rotatetracks"]["values"][1]), kStreamMigrationsDoubleYaw);
    EXPECT_EQ(streamMigrationsNamed(components["rotatetracks"]["inTangents"][0]), kStreamMigrationsZero);
    EXPECT_EQ(streamMigrationsNamed(components["rotatetracks"]["outTangents"][0]), kStreamMigrationsOtherTangent);
    EXPECT_TRUE(components["bone"]["bindRotation"].IsSequence()) << "only the lists the shipped step missed";
    EXPECT_EQ(streamMigrationsNamed(components["transform"]["rotation"]), kStreamMigrationsYaw);

    YAML::Node again = YAML::Load(YAML::Dump(root));
    EXPECT_FALSE(StreamMigrations::migrate(DocumentKind::Scene, again).migrated()) << "nothing left to repair";

    YAML::Node prefab = YAML::Load("{type: Prefab, version: 12, root: 1, members: [{type: Entity, entity: 1, components: "
                                   "{rotatetracks: {values: [[0.4823573, 0.1215465, -0.8648481, -0.0677909]]}}}]}");
    const MigrationResult repaired = StreamMigrations::migrate(DocumentKind::Prefab, prefab);
    EXPECT_TRUE(repaired.migrated());
    EXPECT_EQ(prefab["version"].as<int>(), 12);
    EXPECT_EQ(streamMigrationsNamed(prefab["members"][0]["components"]["rotatetracks"]["values"][0]), kStreamMigrationsTurn);
}

// A prefab of version 1 or 2 runs no step of the table (Prefab::loadRegistry converts its layout and
// tells it by its version), but its rotations are named all the same: in the block style older tools
// wrote too, the world rotation these files still hold, and in a version 1 file that is one GameObject
TEST(StreamMigrations, LegacyPrefabNamesRotations){
    YAML::Node prefab = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/prefab-v2-rotations.prefab")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Prefab, prefab);
    EXPECT_FALSE(result.migrated());
    EXPECT_EQ(prefab["version"].as<int>(), 2) << "the legacy layout is told by its version";
    const YAML::Node keep = prefab["members"][0];
    EXPECT_EQ(streamMigrationsNamed(keep["components"]["transform"]["rotation"]), kStreamMigrationsTurn);
    EXPECT_EQ(streamMigrationsNamed(keep["components"]["transform"]["billboardRotation"]), kStreamMigrationsYaw);
    EXPECT_EQ(streamMigrationsNamed(keep["components"]["transform"]["worldRotation"]), kStreamMigrationsTurn) << "an older editor wrote it";
    EXPECT_EQ(streamMigrationsNamed(keep["children"][0]["components"]["transform"]["rotation"]), kStreamMigrationsYaw);

    YAML::Node single = YAML::Load("{type: Entity, entity: 1050, name: Gem, components: {transform: {rotation: [0.9238795, 0, 0.3826834, 0]}}}");
    StreamMigrations::migrate(DocumentKind::Prefab, single);
    EXPECT_FALSE(single["version"]);
    EXPECT_EQ(streamMigrationsNamed(single["components"]["transform"]["rotation"]), kStreamMigrationsYaw);
}

// the clipboard text of an older editor (version 1) holds a component's rotations as [w, x, y, z]
TEST(StreamMigrations, ComponentValueRotationsByName){
    YAML::Node value = YAML::Load("{type: static, colliders: [{type: box, rotation: [0.4823573, 0.1215465, -0.8648481, -0.0677909]}]}");
    StreamMigrations::nameRotations("rigidbody", value);
    EXPECT_EQ(streamMigrationsNamed(value["colliders"][0]["rotation"]), kStreamMigrationsTurn);
    YAML::Node light = YAML::Load("{rotation: [1, 0, 0, 0]}");
    StreamMigrations::nameRotations("light", light);
    EXPECT_TRUE(light["rotation"].IsSequence()) << "no rotation of a Light";
}

// #570 (owner decision 2026-12-08): an On-Screen Stick saved before its Background and Handle
// ignored the scissor clipped its knob at full tilt; scene 12 -> 13 / prefab 11 -> 12 set the flag
// on those two GameObjects only. A false the file names (as this one's Background) cannot be told
// from one a user set after the first fix (#630) at the same format: it is set too
TEST(StreamMigrations, SceneV12To13UnclipsStickKnobs){
    YAML::Node root = YAML::Load(jasperengine::editor::test::readText(jasperengine::editor::test::fixture("migrations/scene-v12-sticks.scene")));
    const MigrationResult result = StreamMigrations::migrate(DocumentKind::Scene, root);
    ASSERT_TRUE(result.migrated());
    ASSERT_EQ(result.log.lines.size(), 1u);
    EXPECT_NE(result.log.lines[0].find("2 Backgrounds and Handles"), std::string::npos) << result.log.lines[0];

    const YAML::Node stick = root["entities"][0];
    const YAML::Node background = stick["children"][0];
    const YAML::Node handle = background["children"][0];
    ASSERT_EQ(background["name"].as<std::string>(), "Background");
    ASSERT_EQ(handle["name"].as<std::string>(), "Handle");
    EXPECT_TRUE(background["components"]["recttransform"]["ignoreScissor"].as<bool>());
    EXPECT_TRUE(handle["components"]["recttransform"]["ignoreScissor"].as<bool>());
    // the stick's own area, another child of it and other UI keep theirs
    EXPECT_FALSE(stick["components"]["recttransform"]["ignoreScissor"].as<bool>());
    EXPECT_FALSE(stick["children"][1]["components"]["recttransform"]["ignoreScissor"].as<bool>());
    EXPECT_FALSE(root["entities"][1]["components"]["recttransform"]["ignoreScissor"].as<bool>());

    // a prefab's stick (its members and their children), and one whose parts are already set
    YAML::Node prefab = YAML::Load("{type: Prefab, version: 11, members: [{type: Entity, entity: 1001, components: {recttransform: {width: 3}, "
                                   "onscreenstick: {background: 1002, handle: 1003}}, children: [{type: Entity, entity: 1002, components: "
                                   "{recttransform: {width: 2}}, children: [{type: Entity, entity: 1003, components: {recttransform: "
                                   "{width: 1, ignoreScissor: true}}}]}]}]}");
    const MigrationResult prefabResult = StreamMigrations::migrate(DocumentKind::Prefab, prefab);
    ASSERT_EQ(prefabResult.log.lines.size(), 1u);
    EXPECT_NE(prefabResult.log.lines[0].find("1 Background or Handle"), std::string::npos) << prefabResult.log.lines[0];
    EXPECT_TRUE(prefab["members"][0]["children"][0]["components"]["recttransform"]["ignoreScissor"].as<bool>());
    EXPECT_FALSE(prefab["members"][0]["components"]["recttransform"]["ignoreScissor"]);

    // a current file is not touched: a false there is the user's
    YAML::Node current = YAML::Load("{formatVersion: " + std::to_string(StreamMigrations::currentVersion(DocumentKind::Scene)) +
                                    ", entities: [{type: Entity, entity: 1, components: {onscreenstick: {background: 2, handle: 0}}, "
                                    "children: [{type: Entity, entity: 2, components: {recttransform: {ignoreScissor: false}}}]}]}");
    StreamMigrations::migrate(DocumentKind::Scene, current);
    EXPECT_FALSE(current["entities"][0]["children"][0]["components"]["recttransform"]["ignoreScissor"].as<bool>());
}

}  // namespace StreamMigrationsTest_cpp
