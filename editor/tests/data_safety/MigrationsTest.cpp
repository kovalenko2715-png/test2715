// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The loaders' use of the migrations (docs/specs/S03-data-safety.md R20-R23, AC17)

#include "support/EditorTestSupport.h"

#include "DocumentFile.h"
#include "LoadReport.h"
#include "Out.h"
#include "Scene.h"
#include "component/BoneComponent.h"
#include "component/InstancedMeshComponent.h"
#include "component/Joint3DComponent.h"
#include "component/RectTransformComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/RotateTracksComponent.h"
#include "component/RotationTweenComponent.h"
#include "component/Transform.h"
#include "util/Prefab.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace MigrationsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

TEST(Migrations, SceneV0ToV1) {
    DecodedScene decoded = decodeSceneFile(fixture("migrations/scene-v0.scene"));
    EXPECT_TRUE(decoded.report.empty());
    EXPECT_EQ(decoded.report.dropped(), 0u);
    EXPECT_EQ(decoded.report.preserved(), 0u);
    EXPECT_EQ(decoded.report.versionRead, 0);
    ASSERT_EQ(decoded.report.infos(), 1u);
    EXPECT_EQ(decoded.report.issues[0].kind, LoadIssueKind::Migrated);
    // a migrated document is not modified
    EXPECT_FALSE(decoded.scene->isModified);

    // its next save writes the current format, the version first, and nothing else changes
    const YAML::Node saved = encodeScene(decoded);
    EXPECT_EQ(saved.begin()->first.Scalar(), "formatVersion");
    EXPECT_EQ(saved["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));
    // and nothing else changes but what the later migrations change (scene 1 -> 2: the old
    // default shadow quality Low is Auto, a light's shadow bias is in texels; 3 -> 4: the
    // transforms' derived values are not written; 5 -> 6: the Line and Trail Renderers' curves
    // in S27's form, none here; 8 -> 9: the screen documents keep Screen Space - Camera; 12 -> 13: the
    // rotations by name) and what a frame computes (a Light's world direction, S63)
    YAML::Node expected = YAML::Load(readText(fixture("migrations/scene-v0.scene")));
    expected["scene"]["shadowQuality"] = "auto";
    expected["scene"]["htmlUiRenderMode"] = "camera";
    for (YAML::Node entity : expected["entities"]) {
        if (entity["components"] && entity["components"]["light"] && entity["components"]["light"]["shadowBias"])
            entity["components"]["light"]["shadowBias"] = 1.0f;
        if (entity["components"] && entity["components"]["light"])
            entity["components"]["light"].remove("worldDirection");
        if (entity["components"] && entity["components"]["transform"]) {
            YAML::Node transform = entity["components"]["transform"];
            for (const char* key : {"worldPosition", "worldRotation", "worldScale", "localMatrix", "modelMatrix", "normalMatrix"}) transform.remove(key);
            for (const char* key : {"rotation", "billboardRotation"}) {
                if (transform[key]) transform[key] = YAML::Load("{x: 0, y: 0, z: 0, w: 1}");   // the fixture's are [1, 0, 0, 0]
            }
        }
    }
    std::string why;
    EXPECT_TRUE(structurallyEqual(withoutKey(saved, "formatVersion"), expected, &why)) << why;
}

// S92: a scene saved before the render mode existed (an editor-written 8, with a screen document)
// loads in Screen Space - Camera, the mode it drew in, and writes it on its next save; a new scene
// has the new default, Screen Space - Overlay, and writes nothing for it
TEST(Migrations, OlderScenesKeepTheCameraRenderMode) {
    DecodedScene decoded = decodeSceneFile(fixture("migrations/scene-v8-html-ui.scene"));
    EXPECT_EQ(decoded.report.dropped(), 0u);
    EXPECT_EQ(decoded.report.versionRead, 8);
    ASSERT_EQ(decoded.report.infos(), 1u);
    EXPECT_EQ(decoded.report.issues[0].kind, LoadIssueKind::Migrated);
    EXPECT_FALSE(decoded.scene->isModified);
    ASSERT_TRUE(decoded.scene && decoded.scene->scene);
    EXPECT_EQ(decoded.scene->scene->getHtmlUiRenderMode(), UIRenderMode::CAMERA);

    const YAML::Node saved = encodeScene(decoded);
    EXPECT_EQ(saved["formatVersion"].as<int>(), StreamMigrations::currentVersion(DocumentKind::Scene));
    EXPECT_EQ(saved["scene"]["htmlUiRenderMode"].as<std::string>(), "camera");
    DecodedScene again = decodeSceneText(DocumentFiles::text(saved), "scene-v8-html-ui.scene");
    EXPECT_EQ(again.report.versionRead, StreamMigrations::currentVersion(DocumentKind::Scene));
    EXPECT_EQ(again.scene->scene->getHtmlUiRenderMode(), UIRenderMode::CAMERA);

    DecodedScene fresh = decodeSceneText(DocumentFiles::text(encodeScene(decoded)), "fresh.scene");
    fresh.scene->scene->setHtmlUiRenderMode(SceneSettings().htmlUiRenderMode);
    const YAML::Node freshSaved = encodeScene(fresh);
    EXPECT_FALSE(freshSaved["scene"]["htmlUiRenderMode"]);
    DecodedScene reopened = decodeSceneText(DocumentFiles::text(freshSaved), "fresh.scene");
    EXPECT_EQ(reopened.scene->scene->getHtmlUiRenderMode(), UIRenderMode::OVERLAY);
}

namespace {
    const Quaternion kMigrationsTurn(0.4823573f, 0.1215465f, -0.8648481f, -0.0677909f);   // (w, x, y, z)
    const Quaternion kMigrationsYaw(0.9238795f, 0.0f, 0.3826834f, 0.0f);

    Entity migrationsEntityNamed(const SceneProject& scene, const std::string& name) {
        for (Entity entity : scene.entities) {
            if (scene.scene->getEntityName(entity) == name) return entity;
        }
        return NULL_ENTITY;
    }

    // every rotation of migrations/scene-v12-rotations.scene, as the GameObjects hold it
    void expectMigrationsRotations(const DecodedScene& decoded) {
        ASSERT_TRUE(decoded.scene && decoded.scene->scene);
        Scene* scene = decoded.scene->scene;
        const Entity turned = migrationsEntityNamed(*decoded.scene, "Turned");
        const Entity rows = migrationsEntityNamed(*decoded.scene, "Rows");
        ASSERT_NE(turned, NULL_ENTITY);
        ASSERT_NE(rows, NULL_ENTITY);
        EXPECT_EQ(scene->getComponent<Transform>(turned).rotation, kMigrationsTurn);
        EXPECT_EQ(scene->getComponent<Transform>(turned).billboardRotation, kMigrationsYaw);
        const RigidbodyComponent& body = scene->getComponent<RigidbodyComponent>(turned);
        EXPECT_EQ(body.inertiaTensorRotation, kMigrationsYaw);
        ASSERT_EQ(body.colliders.size(), 1u);
        EXPECT_EQ(body.colliders[0].rotation, kMigrationsTurn);
        EXPECT_EQ(scene->getComponent<Joint3DComponent>(turned).targetRotation, kMigrationsTurn);
        EXPECT_EQ(scene->getComponent<Joint3DComponent>(turned).motorTargetRotation, kMigrationsYaw);
        EXPECT_EQ(scene->getComponent<RotationTweenComponent>(turned).startRotation, kMigrationsTurn);
        EXPECT_EQ(scene->getComponent<RotationTweenComponent>(turned).endRotation, kMigrationsYaw);
        EXPECT_EQ(scene->getComponent<BoneComponent>(turned).bindRotation, kMigrationsTurn);
        EXPECT_EQ(scene->getComponent<Transform>(rows).rotation, kMigrationsYaw);
        const InstancedMeshComponent& rowsMesh = scene->getComponent<InstancedMeshComponent>(rows);
        ASSERT_EQ(rowsMesh.instances.size(), 1u);
        EXPECT_EQ(rowsMesh.instances[0].rotation, kMigrationsTurn);
    }
}

// #579 (owner decision 2026-12-08): a scene of format 12 reads its rotations as the [w, x, y, z] it
// was written in, and its next save names them, {x, y, z, w}, which read back to the same values
TEST(Migrations, RotationsReadInTheirOrderAndSavedByName) {
    DecodedScene decoded = decodeSceneFile(fixture("migrations/scene-v12-rotations.scene"));
    EXPECT_EQ(decoded.report.versionRead, 12);
    EXPECT_EQ(decoded.report.dropped(), 0u) << decoded.report.issues.size();
    EXPECT_EQ(decoded.report.preserved(), 0u);
    expectMigrationsRotations(decoded);

    const std::string saved = encodeSceneText(decoded);
    EXPECT_NE(saved.find("\n        rotation: {x: 0.1215465, y: -0.8648481, z: -0.0677909, w: 0.4823573}\n"), std::string::npos) << saved;
    EXPECT_NE(saved.find("bindRotation: {x: 0.1215465, y: -0.8648481, z: -0.0677909, w: 0.4823573}"), std::string::npos);
    EXPECT_EQ(saved.find("[0.4823573, 0.1215465"), std::string::npos) << "no rotation left as four numbers";
    EXPECT_NE(saved.find("rotation: [0.3, 0, 0, 0]"), std::string::npos) << "a shader uniform named rotation is no rotation";

    DecodedScene again = decodeSceneText(saved, "scene-v12-rotations.scene");
    EXPECT_EQ(again.report.versionRead, StreamMigrations::currentVersion(DocumentKind::Scene));
    EXPECT_TRUE(again.report.empty());
    expectMigrationsRotations(again);
    EXPECT_EQ(encodeSceneText(again), saved);
}

// Four numbers in a file of the current format (a hand edit, a tool that learnt the old order) are
// not guessed: the load report names the file, line and key with the named form, the value keeps
// its default, and the authored text stays (a stand-in at a component's top level, written back by a
// save) or, below it, is dropped (which refuses the save, as any dropped value does)
TEST(Migrations, FourNumbersInACurrentFileAreRefused) {
    DecodedScene named = decodeSceneFile(fixture("migrations/scene-v12-rotations.scene"));
    std::string text = encodeSceneText(named);
    const std::string turn = "{x: 0.1215465, y: -0.8648481, z: -0.0677909, w: 0.4823573}";
    const std::string positional = "[0.4823573, 0.1215465, -0.8648481, -0.0677909]";
    const std::string transformLine = "\n        rotation: " + turn + "\n";
    const size_t at = text.find(transformLine);
    ASSERT_NE(at, std::string::npos) << text;
    text.replace(at, transformLine.size(), "\n        rotation: " + positional + "\n");
    const std::string colliderLine = "\n            rotation: " + turn + "\n";
    const size_t collider = text.find(colliderLine);
    ASSERT_NE(collider, std::string::npos) << text;
    text.replace(collider, colliderLine.size(), "\n            rotation: " + positional + "\n");

    DecodedScene decoded = decodeSceneText(text, "hand.scene");
    const Entity turned = migrationsEntityNamed(*decoded.scene, "Turned");
    ASSERT_NE(turned, NULL_ENTITY);
    EXPECT_EQ(decoded.scene->scene->getComponent<Transform>(turned).rotation, Quaternion::IDENTITY) << "not read in either order";
    EXPECT_EQ(decoded.scene->scene->getComponent<RigidbodyComponent>(turned).colliders.at(0).rotation, Quaternion::IDENTITY);

    const LoadIssue* top = nullptr;
    const LoadIssue* nested = nullptr;
    for (const LoadIssue& issue : decoded.report.issues) {
        if (issue.component == "transform" && issue.field == "rotation") top = &issue;
        if (issue.component == "rigidbody" && issue.field == "colliders[0].rotation") nested = &issue;
    }
    ASSERT_NE(top, nullptr) << decoded.report.issues.size();
    EXPECT_EQ(top->kind, LoadIssueKind::InvalidValue);
    EXPECT_EQ(top->fate, LoadIssueFate::Preserved);
    EXPECT_EQ(top->line, static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at) + 1, '\n')) + 1);
    const std::string line = top->consoleLine();
    EXPECT_NE(line.find("hand.scene:" + std::to_string(top->line)), std::string::npos) << line;
    EXPECT_NE(line.find("transform.rotation"), std::string::npos) << line;
    EXPECT_NE(line.find("{x: , y: , z: , w: }"), std::string::npos) << line;
    ASSERT_NE(nested, nullptr);
    EXPECT_EQ(nested->fate, LoadIssueFate::Dropped);

    // the stand-in goes back as written; the dropped one gates the save (docs/data-safety.md)
    EXPECT_NE(encodeSceneText(decoded).find("\n        rotation: " + positional + "\n"), std::string::npos);
    EXPECT_EQ(decoded.report.dropped(), 1u);

    // the Console levels of every value that does not read: kept a warning, dropped an error
    if (!Out::memorySinkId()) Out::startLogging();
    const uint64_t cursor = Out::lastLogId();
    logLoadReport(decoded.report);
    LogLevel keptLevel = LogLevel::Off, droppedLevel = LogLevel::Off;
    for (const jasperengine::editor::LogEntry& entry : Out::getLogsSince(cursor)) {
        if (entry.message.find(top->consoleLine()) != std::string::npos) keptLevel = entry.level;
        if (entry.message.find(nested->consoleLine()) != std::string::npos) droppedLevel = entry.level;
    }
    EXPECT_EQ(keptLevel, LogLevel::Warn);
    EXPECT_EQ(droppedLevel, LogLevel::Error);
}

namespace {
    // the Rotate Tracks of migrations/scene-v12-rotation-tracks.scene (and its v13 and prefab twins)
    // component by component (Quaternion == is exact): a non-unit value and zero or non-unit tangents
    // (derivatives) come through as written, never normalised
    const Quaternion kMigrationsDoubleYaw(1.847759f, 0.0f, 0.7653668f, 0.0f);
    const Quaternion kMigrationsZero(0.0f, 0.0f, 0.0f, 0.0f);

    void expectMigrationsTracks(const RotateTracksComponent& tracks) {
        EXPECT_EQ(tracks.values, (std::vector<Quaternion>{kMigrationsTurn, kMigrationsDoubleYaw}));
        EXPECT_EQ(tracks.inTangents, (std::vector<Quaternion>{kMigrationsZero, Quaternion(2.5f, -1.25f, 0.5f, 3.0f)}));
        EXPECT_EQ(tracks.outTangents, (std::vector<Quaternion>{Quaternion(-0.75f, 0.125f, 4.0f, -2.0f), kMigrationsZero}));
    }

    void expectMigrationsTracks(const DecodedScene& decoded) {
        ASSERT_TRUE(decoded.scene && decoded.scene->scene);
        const Entity clip = migrationsEntityNamed(*decoded.scene, "Clip");
        ASSERT_NE(clip, NULL_ENTITY);
        ASSERT_TRUE(decoded.scene->scene->findComponent<RotateTracksComponent>(clip));
        expectMigrationsTracks(decoded.scene->scene->getComponent<RotateTracksComponent>(clip));
    }
}

// E1211: a scene of format 12 reads a Rotate Tracks' values and tangents as the [w, x, y, z] they
// were written in, with nothing dropped (so its save is not refused), and saves them by name. Red
// before: every key was dropped to an identity, one load issue each
TEST(Migrations, RotationTracksReadInTheirOrderAndSavedByName) {
    DecodedScene decoded = decodeSceneFile(fixture("migrations/scene-v12-rotation-tracks.scene"));
    EXPECT_EQ(decoded.report.versionRead, 12);
    EXPECT_EQ(decoded.report.dropped(), 0u) << decoded.report.issues.size();
    EXPECT_EQ(decoded.report.preserved(), 0u);
    EXPECT_FALSE(decoded.report.repaired);
    expectMigrationsTracks(decoded);

    const std::string saved = encodeSceneText(decoded);
    EXPECT_NE(saved.find("{x: 0.1215465, y: -0.8648481, z: -0.0677909, w: 0.4823573}"), std::string::npos) << saved;
    EXPECT_EQ(saved.find("[0.4823573, 0.1215465"), std::string::npos) << "no rotation left as four numbers";
    EXPECT_NE(saved.find("{x: 0, y: 0, z: 0, w: 0}"), std::string::npos) << "a zero tangent stays zero";
    EXPECT_NE(saved.find("{x: -1.25, y: 0.5, z: 3, w: 2.5}"), std::string::npos) << saved;

    DecodedScene again = decodeSceneText(saved, "scene-v12-rotation-tracks.scene");
    EXPECT_EQ(again.report.versionRead, StreamMigrations::currentVersion(DocumentKind::Scene));
    EXPECT_TRUE(again.report.empty());
    expectMigrationsTracks(again);
    EXPECT_EQ(encodeSceneText(again), saved);
}

// E1211: a scene the shipped 12 -> 13 step stamped 13 with its tracks as four numbers (merge-scene,
// Convert to Sprite Sheet) loads them in that order, reports it once as a migration (an info, which
// save_scene migrated writes again), and after one save reads with nothing to repair
TEST(Migrations, RotationTracksLeftByANightlyAreRepaired) {
    DecodedScene decoded = decodeSceneFile(fixture("migrations/scene-v13-rotation-tracks.scene"));
    EXPECT_EQ(decoded.report.versionRead, 13);
    EXPECT_EQ(decoded.report.dropped(), 0u) << decoded.report.issues.size();
    EXPECT_EQ(decoded.report.preserved(), 0u);
    ASSERT_EQ(decoded.report.infos(), 1u);
    EXPECT_EQ(decoded.report.issues[0].kind, LoadIssueKind::Migrated);
    EXPECT_NE(decoded.report.issues[0].message.find("Rotate Tracks: 6 key values"), std::string::npos) << decoded.report.issues[0].message;
    EXPECT_TRUE(decoded.report.repaired);
    EXPECT_FALSE(decoded.scene->isModified);
    expectMigrationsTracks(decoded);

    const std::string saved = encodeSceneText(decoded);
    EXPECT_EQ(saved.find("[0.4823573, 0.1215465"), std::string::npos) << saved;
    DecodedScene again = decodeSceneText(saved, "scene-v13-rotation-tracks.scene");
    EXPECT_TRUE(again.report.issues.empty()) << again.report.issues.size();
    EXPECT_FALSE(again.report.repaired);
    expectMigrationsTracks(again);
}

// What the decoder does with a track value it cannot read (here three numbers): that key alone is an
// identity, the track and its other keys stay, and the dropped issue names the file and line, the
// GameObject, the key and the form a rotation takes
TEST(Migrations, UnreadableTrackValueIsReported) {
    std::string text = readText(fixture("migrations/scene-v13-rotation-tracks.scene"));
    const std::string valuesLine = "\n        values: [[0.4823573, 0.1215465, -0.8648481, -0.0677909], [1.847759, 0, 0.7653668, 0]]\n";
    const size_t at = text.find(valuesLine);
    ASSERT_NE(at, std::string::npos) << text;
    text.replace(at, valuesLine.size(), "\n        values: [{x: 0.1215465, y: -0.8648481, z: -0.0677909, w: 0.4823573}, [1, 2, 3]]\n");

    DecodedScene decoded = decodeSceneText(text, "hand.scene");
    const Entity clip = migrationsEntityNamed(*decoded.scene, "Clip");
    ASSERT_NE(clip, NULL_ENTITY);
    const RotateTracksComponent& tracks = decoded.scene->scene->getComponent<RotateTracksComponent>(clip);
    EXPECT_EQ(tracks.values, (std::vector<Quaternion>{kMigrationsTurn, Quaternion::IDENTITY}));
    EXPECT_EQ(tracks.outTangents, (std::vector<Quaternion>{Quaternion(-0.75f, 0.125f, 4.0f, -2.0f), kMigrationsZero})) << "the other lists repaired";

    const LoadIssue* issue = nullptr;
    for (const LoadIssue& candidate : decoded.report.issues) {
        if (candidate.component == "rotatetracks" && candidate.field == "values[1]") issue = &candidate;
    }
    ASSERT_NE(issue, nullptr) << decoded.report.issues.size();
    EXPECT_EQ(decoded.report.dropped(), 1u);
    EXPECT_EQ(issue->fate, LoadIssueFate::Dropped);
    EXPECT_EQ(issue->line, static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at) + 1, '\n')) + 1);
    const std::string line = issue->consoleLine();
    for (const std::string& part : {std::string("hand.scene:") + std::to_string(issue->line), std::string("rotatetracks.values[1]"),
                                    std::string("{x: , y: , z: , w: }"), std::string("(in Clip)")}) {
        EXPECT_NE(line.find(part), std::string::npos) << part << " in " << line;
    }
}

// E1211: a prefab of version 11 reads its tracks in their order with nothing dropped
TEST(Migrations, PrefabRotationTracksRead) {
    LoadReport report;
    Prefab prefab;
    {
        ScopedLoadReport scope(report);
        prefab.loadRegistry(DocumentFiles::read(fixture("migrations/prefab-v11-rotation-tracks.prefab"), DocumentKind::Prefab).root, "Clip");
    }
    EXPECT_EQ(report.dropped(), 0u) << report.issues.size();
    ASSERT_TRUE(prefab.registry);
    ASSERT_TRUE(prefab.registry->findComponent<RotateTracksComponent>(1001));
    expectMigrationsTracks(prefab.registry->getComponent<RotateTracksComponent>(1001));
}

// E1211: a prefab the shipped 11 -> 12 step stamped 12 with its tracks as four numbers loads them in
// that order, reported once as a migration (which marks it for save_scene migrated), nothing dropped
TEST(Migrations, PrefabRotationTracksLeftByANightlyAreRepaired) {
    LoadReport report;
    Prefab prefab;
    {
        ScopedLoadReport scope(report);
        const DocumentFile document = DocumentFiles::read(fixture("migrations/prefab-v12-rotation-tracks.prefab"), DocumentKind::Prefab);
        EXPECT_TRUE(document.migration.migrated());
        EXPECT_EQ(document.root["version"].as<int>(), 12);
        prefab.loadRegistry(document.root, "Clip");
    }
    EXPECT_EQ(report.versionRead, 12);
    EXPECT_EQ(report.dropped(), 0u) << report.issues.size();
    EXPECT_EQ(report.preserved(), 0u);
    ASSERT_EQ(report.infos(), 1u);
    EXPECT_EQ(report.issues[0].kind, LoadIssueKind::Migrated);
    EXPECT_NE(report.issues[0].message.find("Rotate Tracks: 6 key values"), std::string::npos) << report.issues[0].message;
    EXPECT_TRUE(report.repaired);
    ASSERT_TRUE(prefab.registry);
    ASSERT_TRUE(prefab.registry->findComponent<RotateTracksComponent>(1001));
    expectMigrationsTracks(prefab.registry->getComponent<RotateTracksComponent>(1001));
    EXPECT_EQ(prefab.registry->getComponent<Transform>(1001).rotation, kMigrationsYaw);
}

// A prefab of version 2 (before the root-GameObject layout) loads its rotations as the [w, x, y, z]
// it was written in, with nothing to report: they were refused as four numbers and kept as authored
TEST(Migrations, LegacyPrefabRotationsRead) {
    LoadReport report;
    Prefab prefab;
    {
        ScopedLoadReport scope(report);
        prefab.loadRegistry(DocumentFiles::read(fixture("migrations/prefab-v2-rotations.prefab"), DocumentKind::Prefab).root, "Castle");
    }
    EXPECT_TRUE(report.empty()) << report.issues.size();
    ASSERT_TRUE(prefab.registry);
    ASSERT_TRUE(prefab.registry->findComponent<Transform>(1001));
    ASSERT_TRUE(prefab.registry->findComponent<Transform>(1002));
    EXPECT_EQ(prefab.registry->getComponent<Transform>(1001).rotation, kMigrationsTurn);
    EXPECT_EQ(prefab.registry->getComponent<Transform>(1001).billboardRotation, kMigrationsYaw);
    EXPECT_EQ(prefab.registry->getComponent<Transform>(1002).rotation, kMigrationsYaw);
    EXPECT_TRUE(prefab.needsUpgrade);
}

// #570: a scene of format 12 loads its On-Screen Stick's Background and Handle with Ignore Scissor,
// so the knob at full tilt is drawn whole, and only those two; the save keeps it
TEST(Migrations, OldStickKnobsAreNotClipped) {
    DecodedScene decoded = decodeSceneFile(fixture("migrations/scene-v12-sticks.scene"));
    EXPECT_EQ(decoded.report.dropped(), 0u);
    ASSERT_TRUE(decoded.scene && decoded.scene->scene);
    Scene* scene = decoded.scene->scene;
    for (const char* name : {"Background", "Handle"}) {
        const Entity part = migrationsEntityNamed(*decoded.scene, name);
        ASSERT_NE(part, NULL_ENTITY) << name;
        EXPECT_TRUE(scene->getComponent<RectTransformComponent>(part).ignoreScissor) << name;
    }
    for (const char* name : {"On-Screen Stick", "Label", "Panel"}) {
        const Entity other = migrationsEntityNamed(*decoded.scene, name);
        ASSERT_NE(other, NULL_ENTITY) << name;
        EXPECT_FALSE(scene->getComponent<RectTransformComponent>(other).ignoreScissor) << name;
    }
    DecodedScene again = decodeSceneText(encodeSceneText(decoded), "scene-v12-sticks.scene");
    EXPECT_TRUE(again.scene->scene->getComponent<RectTransformComponent>(migrationsEntityNamed(*again.scene, "Handle")).ignoreScissor);
}

TEST(Migrations, NewerFormatGated) {
    DecodedScene decoded = decodeSceneFile(fixture("migrations/scene-v99.scene"));
    ASSERT_EQ(decoded.report.dropped(), 1u);
    EXPECT_TRUE(decoded.report.newerFormat());
    EXPECT_EQ(decoded.report.issues[0].message, "Written by a newer JasperEngine (scene format 99; this editor writes " +
                                                    std::to_string(StreamMigrations::currentVersion(DocumentKind::Scene)) + ").");
    // loaded best-effort
    EXPECT_EQ(decoded.scene->name, "FromTheFuture");
    EXPECT_EQ(decoded.scene->entities.size(), 1u);

    // a prefab from a newer editor is gated the same way
    LoadReport prefabReport;
    {
        ScopedLoadReport scope(prefabReport);
        DocumentFile prefab = DocumentFiles::read(fixture("migrations/prefab-v99.prefab"), DocumentKind::Prefab);
        EXPECT_EQ(prefab.migration.versionRead, 99);
        EXPECT_EQ(prefab.root["version"].as<int>(), 99);
    }
    ASSERT_EQ(prefabReport.dropped(), 1u);
    EXPECT_EQ(prefabReport.issues[0].message, "Written by a newer JasperEngine (prefab format 99; this editor writes " +
                                                  std::to_string(Prefab::FILE_VERSION) + ").");
    EXPECT_EQ(StreamMigrations::currentVersion(DocumentKind::Prefab), Prefab::FILE_VERSION);
}

// #83: a file read in an older format is migrated on every read (each Play reads the prefabs again)
// and its report says so each time (get_load_report); the Console gets its line once per file
TEST(Migrations, MigrationLineLoggedOncePerFile) {
    if (!Out::memorySinkId()) Out::startLogging();
    auto readOld = [](const std::string& documentPath) {
        LoadReport report;
        report.documentPath = documentPath;
        {
            ScopedLoadReport scope(report);
            DocumentFiles::read(fixture("migrations/prefab-v8-sprites.prefab"), DocumentKind::Prefab);
        }
        return report;
    };
    auto migrationLines = [](uint64_t cursor) {
        size_t lines = 0;
        for (const jasperengine::editor::LogEntry& entry : Out::getLogsSince(cursor)) {
            if (entry.message.find("read as prefab format 8") != std::string::npos) lines++;
        }
        return lines;
    };
    const uint64_t cursor = Out::lastLogId();
    const LoadReport first = readOld("prefabs/MigratedOncePerFile.prefab");
    ASSERT_EQ(first.infos(), 1u);
    logLoadReport(first);
    EXPECT_EQ(migrationLines(cursor), 1u);
    const LoadReport second = readOld("prefabs/MigratedOncePerFile.prefab");
    EXPECT_EQ(second.infos(), 1u) << "the report of every read still has it";
    logLoadReport(second);
    EXPECT_EQ(migrationLines(cursor), 1u) << "the next read of the same file logs no second line";
    logLoadReport(readOld("prefabs/MigratedOncePerFileOther.prefab"));
    EXPECT_EQ(migrationLines(cursor), 2u) << "another file has its own line";
}

}  // namespace MigrationsTest_cpp
