// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S95 REQ-12, REQ-13: Project Settings > Time (time.fixed_timestep, time.maximum_delta_time, and
// #574's time.smooth_start_frames) and
// Input > Simulate Touch From Mouse (input.simulate_touch_from_mouse) as rows, in project.yaml
// (omitted at their defaults, so old projects load as before) and in every build's game.json, which
// player::runGame applies before the first scene. Scripting > Shared Script Modules (#565) goes the
// same way.

#include "cook/GameConfig.h"
#include "Project.h"
#include "Stream.h"
#include "Workspace.h"
#include "player/PlayerConfig.h"
#include "settings/SettingsRegistry.h"

#include <gtest/gtest.h>

#include <string>

namespace TimeAndTouchSettingsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(TimeAndTouchSettings, RowsValidateAndSet){
    Project project;
    SettingsContext ctx;
    ctx.projectPtr = &project;
    std::string error;

    const SettingRow* fixed = SettingsRegistry::get().find("time.fixed_timestep");
    const SettingRow* maximum = SettingsRegistry::get().find("time.maximum_delta_time");
    const SettingRow* touch = SettingsRegistry::get().find("input.simulate_touch_from_mouse");
    ASSERT_NE(fixed, nullptr);
    ASSERT_NE(maximum, nullptr);
    ASSERT_NE(touch, nullptr);

    EXPECT_EQ(fixed->get(ctx), mcp::Json(1.0 / 60.0));
    EXPECT_EQ(maximum->get(ctx), mcp::Json(0.25));
    EXPECT_EQ(touch->get(ctx), mcp::Json(false));

    ASSERT_TRUE(fixed->set(ctx, mcp::Json(0.02), true, error)) << error;
    ASSERT_TRUE(maximum->set(ctx, mcp::Json(0.1), true, error)) << error;
    ASSERT_TRUE(touch->set(ctx, mcp::Json(true), true, error)) << error;
    EXPECT_EQ(project.getFixedTimestep(), 0.02);
    EXPECT_EQ(project.getMaximumDeltaTime(), 0.1);
    EXPECT_TRUE(project.isSimulateTouchFromMouse());

    EXPECT_FALSE(fixed->set(ctx, mcp::Json(0), true, error)) << "a zero step";
    EXPECT_FALSE(fixed->set(ctx, mcp::Json("fast"), true, error));
    EXPECT_FALSE(maximum->set(ctx, mcp::Json(-1), true, error));
    EXPECT_EQ(project.getFixedTimestep(), 0.02) << "a refused value changes nothing";

    const SettingRow* smooth = SettingsRegistry::get().find("time.smooth_start_frames");
    ASSERT_NE(smooth, nullptr);
    EXPECT_EQ(smooth->get(ctx), mcp::Json(0)) << "off by default";
    ASSERT_TRUE(smooth->set(ctx, mcp::Json(5), true, error)) << error;
    EXPECT_EQ(project.getSmoothStartFrames(), 5);
    EXPECT_FALSE(smooth->set(ctx, mcp::Json(-1), true, error));
    EXPECT_FALSE(smooth->set(ctx, mcp::Json(2.5), true, error)) << "whole frames";
    EXPECT_FALSE(smooth->set(ctx, mcp::Json(Project::maxSmoothStartFrames + 1), true, error));
    EXPECT_EQ(project.getSmoothStartFrames(), 5);
}

TEST(TimeAndTouchSettings, RoundTripAndOldProjectsKeepTheDefaults){
    Project project;
    const YAML::Node defaults = Stream::encodeProject(&project);
    EXPECT_FALSE(defaults["time"]) << "a default writes nothing: old files stay as they were";
    EXPECT_FALSE(defaults["simulateTouchFromMouse"]);

    project.setFixedTimestep(1.0 / 120.0);
    project.setMaximumDeltaTime(0.1);
    project.setSimulateTouchFromMouse(true);
    project.setSmoothStartFrames(4);
    const std::string yaml = YAML::Dump(Stream::encodeProject(&project));

    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(yaml), Workspace());
    EXPECT_EQ(loaded.getFixedTimestep(), 1.0 / 120.0) << yaml;
    EXPECT_EQ(loaded.getMaximumDeltaTime(), 0.1);
    EXPECT_TRUE(loaded.isSimulateTouchFromMouse());
    EXPECT_EQ(loaded.getSmoothStartFrames(), 4);

    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\n"), Workspace());
    EXPECT_EQ(old.getFixedTimestep(), Project::defaultFixedTimestep);
    EXPECT_EQ(old.getMaximumDeltaTime(), Project::defaultMaximumDeltaTime);
    EXPECT_FALSE(old.isSimulateTouchFromMouse());
    EXPECT_EQ(old.getSmoothStartFrames(), 0) << "an old project has no smooth start";

    // a hand-edited step the engine refuses: the default
    Project bad;
    Stream::decodeProject(&bad, YAML::Load("name: Bad\ntime:\n  fixedTimestep: 0\n"), Workspace());
    EXPECT_EQ(bad.getFixedTimestep(), Project::defaultFixedTimestep);
    Project badFrames;
    Stream::decodeProject(&badFrames, YAML::Load("name: Bad\ntime:\n  smoothStartFrames: -3\n"), Workspace());
    EXPECT_EQ(badFrames.getSmoothStartFrames(), 0);
}

TEST(TimeAndTouchSettings, ReachTheGames){
    // a prebuilt player reads them from game.json
    player::PlayerConfig game;
    EXPECT_FALSE(game.toJson().contains("time")) << "a game at the defaults keeps its file";
    game.fixedTimestep = 1.0 / 50.0;
    game.maximumDeltaTime = 0.1;
    game.simulateTouchFromMouse = true;
    game.smoothStartFrames = 6;
    player::PlayerConfig read;
    std::string error;
    ASSERT_TRUE(player::PlayerConfig::fromJson(game.toJson(), read, error)) << error;
    EXPECT_EQ(read.fixedTimestep, 1.0 / 50.0);
    EXPECT_EQ(read.maximumDeltaTime, 0.1);
    EXPECT_TRUE(read.simulateTouchFromMouse);
    EXPECT_EQ(read.smoothStartFrames, 6);
    player::PlayerConfig onlySmooth;
    onlySmooth.smoothStartFrames = 2;
    EXPECT_TRUE(onlySmooth.toJson().contains("time")) << "the smooth start alone is written";
    ASSERT_TRUE(player::PlayerConfig::fromJson(player::PlayerConfig().toJson(), read, error)) << error;
    EXPECT_EQ(read.smoothStartFrames, 0);
    EXPECT_EQ(read.fixedTimestep, 1.0 / 60.0);
    EXPECT_FALSE(read.simulateTouchFromMouse);

    // every build's game.json carries them (S98: a Compile build's runGame reads it too and
    // applies them before the first scene); at the defaults it writes nothing
    Project project;
    editor::cook::GameConfigTarget target;
    target.fallbackName = "game";
    EXPECT_FALSE(editor::cook::makeGameConfig(project, target).toJson().contains("time"));
    project.setFixedTimestep(1.0 / 120.0);
    project.setMaximumDeltaTime(0.1);
    project.setSimulateTouchFromMouse(true);
    project.setSmoothStartFrames(3);
    const player::PlayerConfig built = editor::cook::makeGameConfig(project, target);
    ASSERT_TRUE(player::PlayerConfig::fromJson(built.toJson(), read, error)) << error;
    EXPECT_EQ(read.fixedTimestep, 1.0 / 120.0) << "every digit of the double";
    EXPECT_EQ(read.maximumDeltaTime, 0.1);
    EXPECT_TRUE(read.simulateTouchFromMouse);
    EXPECT_EQ(read.smoothStartFrames, 3);
}

TEST(TimeAndTouchSettings, SharedScriptModulesRowFileAndGames){
    Project project;
    SettingsContext ctx;
    ctx.projectPtr = &project;
    std::string error;
    const SettingRow* row = SettingsRegistry::get().find("scripting.shared_script_modules");
    ASSERT_NE(row, nullptr);
    EXPECT_EQ(row->get(ctx), mcp::Json(false)) << "off unless a project turns it on";
    EXPECT_FALSE(row->set(ctx, mcp::Json("yes"), true, error));
    EXPECT_FALSE(Stream::encodeProject(&project)["sharedScriptModules"]) << "off writes nothing";
    ASSERT_TRUE(row->set(ctx, mcp::Json(true), true, error)) << error;
    EXPECT_TRUE(project.isSharedScriptModules());

    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(YAML::Dump(Stream::encodeProject(&project))), Workspace());
    EXPECT_TRUE(loaded.isSharedScriptModules());
    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\n"), Workspace());
    EXPECT_FALSE(old.isSharedScriptModules());

    editor::cook::GameConfigTarget target;
    target.fallbackName = "game";
    EXPECT_FALSE(editor::cook::makeGameConfig(old, target).toJson().contains("scripting")) << "a game with it off keeps its file";
    player::PlayerConfig read;
    ASSERT_TRUE(player::PlayerConfig::fromJson(editor::cook::makeGameConfig(project, target).toJson(), read, error)) << error;
    EXPECT_TRUE(read.sharedScriptModules) << "every build's game.json carries it to runGame";
    ASSERT_TRUE(player::PlayerConfig::fromJson(player::PlayerConfig().toJson(), read, error)) << error;
    EXPECT_FALSE(read.sharedScriptModules);
}

}  // namespace TimeAndTouchSettingsTest_cpp
