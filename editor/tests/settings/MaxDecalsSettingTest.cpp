// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Project Settings > Graphics > Decals > Max Decals (docs/specs/scene-rendering-controls.md R36,
// R46): the setting row (decals.max_decals) reaches the runtime decals' pool, project.yaml keeps it
// only when changed (an old project loads the default), and a game reads it from its game.json.

#include "Project.h"
#include "Stream.h"
#include "Workspace.h"
#include "player/PlayerConfig.h"
#include "render/RuntimeDecals.h"
#include "settings/SettingsRegistry.h"

#include <gtest/gtest.h>

#include <string>

namespace MaxDecalsSettingTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(MaxDecalsSetting, TheRowReachesThePool){
    const SettingRow* row = SettingsRegistry::get().find("decals.max_decals");
    ASSERT_NE(row, nullptr);
    Project project;
    SettingsContext ctx;
    ctx.projectPtr = &project;
    EXPECT_EQ(row->get(ctx), mcp::Json(256));
    std::string error;
    ASSERT_TRUE(row->set(ctx, mcp::Json(32), true, error)) << error;
    EXPECT_EQ(RuntimeDecals::getProjectMaxDecals(), 32u);
    EXPECT_EQ(RuntimeDecals::maxDecals(), 32u);
    EXPECT_EQ(row->get(ctx), mcp::Json(32));
    EXPECT_FALSE(row->set(ctx, mcp::Json(0), true, error));
    EXPECT_FALSE(row->set(ctx, mcp::Json(4097), true, error));
    EXPECT_EQ(RuntimeDecals::getProjectMaxDecals(), 32u) << "a refused value changes nothing";
    ASSERT_TRUE(row->set(ctx, mcp::Json(256), true, error)) << error;
    EXPECT_EQ(RuntimeDecals::getProjectMaxDecals(), 256u);
}

TEST(MaxDecalsSetting, RoundTripsAndAnOldProjectKeepsItsDefault){
    Project project;
    EXPECT_FALSE(Stream::encodeProject(&project)["maxDecals"]) << "a default writes nothing: old files stay as they were";
    project.setMaxDecals(1000);
    const std::string yaml = YAML::Dump(Stream::encodeProject(&project));
    project.setMaxDecals(Project::defaultMaxDecals);

    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(yaml), Workspace());
    EXPECT_EQ(loaded.getMaxDecals(), 1000u) << yaml;
    EXPECT_EQ(RuntimeDecals::getProjectMaxDecals(), 1000u) << "read at load, by the editor's scenes";

    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\n"), Workspace());
    EXPECT_EQ(old.getMaxDecals(), 256u);
    EXPECT_EQ(RuntimeDecals::getProjectMaxDecals(), 256u);
}

TEST(MaxDecalsSetting, ReachesTheGames){
    player::PlayerConfig game;
    EXPECT_FALSE(game.toJson().contains("maxDecals")) << "the default writes nothing";
    game.maxDecals = 64;
    player::PlayerConfig read;
    std::string error;
    ASSERT_TRUE(player::PlayerConfig::fromJson(game.toJson(), read, error)) << error;
    EXPECT_EQ(read.maxDecals, 64u);
    ASSERT_TRUE(player::PlayerConfig::fromJson(player::PlayerConfig().toJson(), read, error)) << error;
    EXPECT_EQ(read.maxDecals, 256u);
}

}  // namespace MaxDecalsSettingTest_cpp
