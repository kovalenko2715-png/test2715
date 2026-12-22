// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// project.yaml keeps the 3D physics switch (`physics3D`, a bool) and the 3D world capacity
// (`physics3DWorld`, a map) under different keys: a project that turns 3D physics off and changes
// the capacity reads both back (they once shared `physics3D`, one overwriting the other).

#include <gtest/gtest.h>

#include "Project.h"
#include "Scene.h"
#include "Stream.h"
#include "Workspace.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/ProjectSettingsValuesCmd.h"
#include "player/PlayerConfig.h"
#include "registry/PhysicsLayers.h"
#include "settings/SettingsRegistry.h"
#include "support/TestTempDir.h"

#include "yaml-cpp/yaml.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace ProjectPhysicsSettingsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(ProjectPhysicsSettings, SwitchAndWorldCapacityRoundTripTogether) {
    Project project;
    project.setPhysics3DEnabled(!Project::defaultPhysics3DEnabled);
    Physics3DWorldSettings world;
    world.maxBodies = 1234;
    world.maxBodyPairs = 2345;
    world.maxContactConstraints = 3456;
    project.setPhysics3DWorldSettings(world);

    const YAML::Node node = Stream::encodeProject(&project);
    ASSERT_TRUE(node["physics3D"]);
    EXPECT_TRUE(node["physics3D"].IsScalar());
    ASSERT_TRUE(node["physics3DWorld"]);
    EXPECT_TRUE(node["physics3DWorld"].IsMap());
    const std::string yaml = YAML::Dump(node);

    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(yaml), Workspace());
    EXPECT_EQ(loaded.isPhysics3DEnabled(), !Project::defaultPhysics3DEnabled) << yaml;
    EXPECT_EQ(loaded.getPhysics3DWorldSettings().maxBodies, 1234u) << yaml;
    EXPECT_EQ(loaded.getPhysics3DWorldSettings().maxBodyPairs, 2345u);
    EXPECT_EQ(loaded.getPhysics3DWorldSettings().maxContactConstraints, 3456u);
}

TEST(ProjectPhysicsSettings, DefaultsWriteNeitherKey) {
    Project project;
    const YAML::Node node = Stream::encodeProject(&project);
    EXPECT_FALSE(node["physics3D"]);
    EXPECT_FALSE(node["physics3DWorld"]);
}

// spatial-queries AC16: Queries Hit Triggers, 3D and 2D: one undo step per toggle, project.yaml's
// physicsQueries only when one is off, an older project.yaml reads true, the engine follows (Play
// starts from the project's values: applyPhysicsQuerySettings, which Play start and Stop call)
TEST(ProjectPhysicsSettings, QueriesHitTriggersRoundTrip) {
    Project project;
    EXPECT_FALSE(Stream::encodeProject(&project)["physicsQueries"]) << "on (the default) writes nothing";
    SettingsContext ctx;
    ctx.projectPtr = &project;
    std::string error;
    const SettingRow* row3D = SettingsRegistry::get().find("physics.queries_hit_triggers");
    const SettingRow* row2D = SettingsRegistry::get().find("physics2d.queries_hit_triggers");
    ASSERT_NE(row3D, nullptr);
    ASSERT_NE(row2D, nullptr);
    CommandHistory* history = project.getProjectCommandHistory();
    ASSERT_FALSE(history->canUndo());

    ASSERT_TRUE(row3D->set(ctx, mcp::Json(false), true, error)) << error;
    EXPECT_FALSE(project.getPhysicsQuerySettings().hitTriggers3D);
    EXPECT_FALSE(Physics::getQueriesHitTriggers()) << "the engine follows the project";
    EXPECT_TRUE(Physics2D::getQueriesHitTriggers());
    ASSERT_TRUE(row2D->set(ctx, mcp::Json(false), true, error)) << error;
    EXPECT_FALSE(Physics2D::getQueriesHitTriggers());
    EXPECT_EQ(row3D->get(ctx), mcp::Json(false));

    const YAML::Node node = Stream::encodeProject(&project);
    ASSERT_TRUE(node["physicsQueries"]);
    EXPECT_FALSE(node["physicsQueries"]["hitTriggers3D"].as<bool>());
    EXPECT_FALSE(node["physicsQueries"]["hitTriggers2D"].as<bool>());
    const std::string yaml = YAML::Dump(node);

    // one undo step each
    ASSERT_TRUE(history->undo());
    EXPECT_TRUE(project.getPhysicsQuerySettings().hitTriggers2D);
    EXPECT_FALSE(project.getPhysicsQuerySettings().hitTriggers3D);
    EXPECT_TRUE(Physics2D::getQueriesHitTriggers());
    ASSERT_TRUE(history->undo());
    EXPECT_TRUE(project.getPhysicsQuerySettings().hitTriggers3D);
    EXPECT_TRUE(Physics::getQueriesHitTriggers());
    EXPECT_FALSE(history->canUndo());

    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(yaml), Workspace());
    EXPECT_FALSE(loaded.getPhysicsQuerySettings().hitTriggers3D) << yaml;
    EXPECT_FALSE(loaded.getPhysicsQuerySettings().hitTriggers2D);

    // a script turned it on in Play: Stop (and the next Play start) puts the project's back
    Physics::setQueriesHitTriggers(true);
    loaded.applyPhysicsQuerySettings();
    EXPECT_FALSE(Physics::getQueriesHitTriggers());

    // an older project.yaml without the key: on
    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\n"), Workspace());
    EXPECT_EQ(old.getPhysicsQuerySettings(), PhysicsQuerySettings());
    EXPECT_TRUE(Physics::getQueriesHitTriggers());
    EXPECT_TRUE(Physics2D::getQueriesHitTriggers());
}

// AC17 (R33): game.json carries them only when off (every build reads it, player::applySettings);
// a game.json without them reads true
TEST(ProjectPhysicsSettings, GameJsonCarriesQueriesHitTriggers) {
    player::PlayerConfig game;
    std::string error;
    const auto defaults = game.toJson();
    EXPECT_FALSE(defaults.contains("queries_hit_triggers_3d"));
    EXPECT_FALSE(defaults.contains("queries_hit_triggers_2d"));
    player::PlayerConfig read;
    read.queriesHitTriggers3D = false;
    ASSERT_TRUE(player::PlayerConfig::fromJson(defaults, read, error)) << error;
    EXPECT_TRUE(read.queriesHitTriggers3D);
    EXPECT_TRUE(read.queriesHitTriggers2D);

    game.queriesHitTriggers3D = false;
    const auto off = game.toJson();
    EXPECT_EQ(off.value("queries_hit_triggers_3d", true), false);
    EXPECT_FALSE(off.contains("queries_hit_triggers_2d"));
    ASSERT_TRUE(player::PlayerConfig::fromJson(off, read, error)) << error;
    EXPECT_FALSE(read.queriesHitTriggers3D);
    EXPECT_TRUE(read.queriesHitTriggers2D);
}

namespace {

    bool sweepsOn(const SceneProject* scene, bool& chains, bool& pairs) {
        if (!scene || !scene->scene) return false;
        chains = scene->scene->getPhysics2DWorldSettings().continuousChains;
        pairs = scene->scene->getPhysics2DWorldSettings().continuousPairs;
        return true;
    }

}

// Owner decision 2026-12-05 (docs/specs/physics2d-new-scene-defaults.md): a new project writes
// physics2DNewScenes with both sweeps on, and its first scene and every scene made in it start with
// Continuous Chains and Continuous Pairs on; the scene file carries them. Red: main before it (the
// project has no such setting, its scenes start off)
TEST(ProjectPhysicsSettings, NewProjectScenesStartWithBothSweeps) {
    // a scene file from before (no keys), written with no project open
    std::string oldSceneYaml;
    {
        Scene old;
        oldSceneYaml = YAML::Dump(Stream::encodeScene(&old));
    }
    jasperengine::test::TestTempDir dir("physics2d-new-project");
    const std::filesystem::path root = dir.path() / "Game";
    Project project;
    project.setSkipProjectLock(true);
    std::string error;
    ASSERT_TRUE(project.createProjectAt(root, "Game", &error)) << error;
    EXPECT_TRUE(project.getPhysics2DNewSceneSettings().continuousChains);
    EXPECT_TRUE(project.getPhysics2DNewSceneSettings().continuousPairs);
    const YAML::Node file = YAML::LoadFile((project.getProjectPath() / "project.yaml").string());
    ASSERT_TRUE(file["physics2DNewScenes"]) << "project.yaml";
    EXPECT_TRUE(file["physics2DNewScenes"]["continuousChains"].as<bool>());
    EXPECT_TRUE(file["physics2DNewScenes"]["continuousPairs"].as<bool>());

    ASSERT_FALSE(project.getScenes().empty()) << "a new project starts with a scene";
    bool chains = false, pairs = false;
    ASSERT_TRUE(sweepsOn(&project.getScenes().front(), chains, pairs));
    EXPECT_TRUE(chains) << "the project's first scene";
    EXPECT_TRUE(pairs);

    // a scene made at runtime in Play (Lua Scene()) starts with them too; a scene file read in this
    // project keeps what it says (an old level stays off)
    {
        Scene runtime;
        EXPECT_TRUE(runtime.isPhysics2DContinuousChains()) << "a scene a script makes in Play";
        EXPECT_TRUE(runtime.isPhysics2DContinuousPairs());
        Scene read;
        Stream::decodeScene(&read, YAML::Load(oldSceneYaml));
        EXPECT_FALSE(read.isPhysics2DContinuousChains()) << "a scene file without the keys";
        EXPECT_FALSE(read.isPhysics2DContinuousPairs());
    }

    for (SceneType type : {SceneType::SCENE_2D, SceneType::SCENE_3D}) {
        const uint32_t made = project.createSceneNow(type == SceneType::SCENE_2D ? "Level 2D" : "Level 3D", type);
        ASSERT_TRUE(sweepsOn(project.getScene(made), chains, pairs));
        EXPECT_TRUE(chains) << "a scene made later";
        EXPECT_TRUE(pairs);
        const std::string yaml = YAML::Dump(Stream::encodeScene(project.getScene(made)->scene));
        EXPECT_NE(yaml.find("physics2DContinuousChains: true"), std::string::npos) << "the scene file carries it";
        EXPECT_NE(yaml.find("physics2DContinuousPairs: true"), std::string::npos);
    }
    for (SceneProject& scene : project.getScenes()) CommandHandle::remove(scene.id);
    project.releaseScenes();
}

// An old project (no physics2DNewScenes) reads both off, writes nothing, and the scenes it makes now
// start off like its existing ones; the setting rows (Project Settings, set_project_settings) turn
// one on, undoably, and the next scene follows
TEST(ProjectPhysicsSettings, OldProjectScenesStayOff) {
    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\n"), Workspace());
    EXPECT_EQ(old.getPhysics2DNewSceneSettings(), Physics2DNewSceneSettings());
    EXPECT_FALSE(Stream::encodeProject(&old)["physics2DNewScenes"]) << "off writes nothing";

    jasperengine::test::TestTempDir dir("physics2d-old-project");
    Project project;
    project.setSkipProjectLock(true);
    std::string error;
    std::ofstream(dir.path() / "project.yaml") << "name: Old\n";
    ASSERT_TRUE(project.loadProject(dir.path(), false));
    bool chains = true, pairs = true;
    const uint32_t made = project.createSceneNow("New Level", SceneType::SCENE_2D);
    ASSERT_TRUE(sweepsOn(project.getScene(made), chains, pairs));
    EXPECT_FALSE(chains) << "a new scene in an old project plays as its old scenes";
    EXPECT_FALSE(pairs);
    {
        Scene runtime;
        EXPECT_FALSE(runtime.isPhysics2DContinuousChains()) << "a scene a script makes in Play, in an old project";
    }
    EXPECT_EQ(YAML::Dump(Stream::encodeScene(project.getScene(made)->scene)).find("physics2DContinuous"), std::string::npos);

    SettingsContext ctx;
    ctx.projectPtr = &project;
    const SettingRow* row = SettingsRegistry::get().find("physics2d.new_scene_continuous_chains");
    ASSERT_NE(row, nullptr);
    ASSERT_NE(SettingsRegistry::get().find("physics2d.new_scene_continuous_pairs"), nullptr);
    ASSERT_TRUE(row->set(ctx, mcp::Json(true), true, error)) << error;
    EXPECT_TRUE(project.getPhysics2DNewSceneSettings().continuousChains);
    EXPECT_FALSE(project.getPhysics2DNewSceneSettings().continuousPairs);
    EXPECT_EQ(row->get(ctx), mcp::Json(true));
    const uint32_t next = project.createSceneNow("Next Level", SceneType::SCENE_2D);
    ASSERT_TRUE(sweepsOn(project.getScene(next), chains, pairs));
    EXPECT_TRUE(chains);
    EXPECT_FALSE(pairs);
    ASSERT_TRUE(sweepsOn(project.getScene(made), chains, pairs));
    EXPECT_FALSE(chains) << "an existing scene keeps its own";

    // the Project Settings rows: one undo step
    auto* command = new ProjectSettingsValuesCmd(&project, {{"physics2d.new_scene_continuous_pairs", mcp::Json(true)}},
                                                 "Change New Scene Continuous Pairs");
    command->setNoMerge();
    ASSERT_TRUE(project.getProjectCommandHistory()->addCommand(command));
    EXPECT_TRUE(project.getPhysics2DNewSceneSettings().continuousPairs);
    ASSERT_TRUE(project.getProjectCommandHistory()->undo());
    EXPECT_FALSE(project.getPhysics2DNewSceneSettings().continuousPairs);

    const std::string yaml = YAML::Dump(Stream::encodeProject(&project));
    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(yaml), Workspace());
    EXPECT_TRUE(loaded.getPhysics2DNewSceneSettings().continuousChains) << yaml;
    EXPECT_FALSE(loaded.getPhysics2DNewSceneSettings().continuousPairs);
    for (SceneProject& scene : project.getScenes()) CommandHandle::remove(scene.id);
    project.releaseScenes();
}

}  // namespace ProjectPhysicsSettingsTest_cpp
