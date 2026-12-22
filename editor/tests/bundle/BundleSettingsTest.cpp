// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The project settings of content bundles (docs/specs/content-bundles.md R7, R19, R45, R50, R55,
// R61, R64): Player > Bundles > Apply Updates, Player > Build > Protect Content and Strip Lua Line
// Numbers, Android > Allowed Signing Certificates. Defaults that leave project.yaml as it was,
// settings keys that validate, undo through the settings command, a build's settings snapshot (a
// Build Profile may override Protect Content) and the game.json a build writes.

#include <gtest/gtest.h>

#include "Project.h"
#include "Stream.h"
#include "Workspace.h"
#include "buildprofile/BuildProfile.h"
#include "command/CommandHistory.h"
#include "command/type/ProjectSettingsValuesCmd.h"
#include "cook/GameConfig.h"
#include "player/PlayerConfig.h"
#include "settings/SettingsRegistry.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"

#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace BundleSettingsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    const char* const kDigest = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";

    void openProject(const jasperengine::test::TestTempDir& dir, Project& project) {
        editor::test::ensureEngine();
        std::ofstream(dir.path() / "project.yaml") << "name: Box\n";
        project.setSkipProjectLock(true);
        ASSERT_TRUE(project.loadProject(dir.path(), false));
    }

    std::string encoded(Project& project) {
        return YAML::Dump(Stream::encodeProject(&project));
    }

    void setEvery(Project& project) {
        project.setProtectContent(true);
        project.setStripLuaLineNumbers(true);
        project.setBundleApplyUpdates("when_mounted");
        project.getAndroidProjectSettings().allowedSigningCertificates = {kDigest};
    }

    mcp::Json settingValue(Project& project, const std::string& key) {
        const SettingRow* row = SettingsRegistry::get().find(key);
        EXPECT_NE(row, nullptr) << key;
        if (!row || !row->get) return mcp::Json();
        SettingsContext ctx;
        ctx.projectPtr = &project;
        return row->get(ctx);
    }

    bool setSetting(Project& project, const std::string& key, const mcp::Json& value, std::string& error) {
        const SettingRow* row = SettingsRegistry::get().find(key);
        EXPECT_NE(row, nullptr) << key;
        if (!row || !row->set) return false;
        SettingsContext ctx;
        ctx.projectPtr = &project;
        return row->set(ctx, value, true, error);
    }

}

// R7, R45: a project that never touched them saves as it did before them
TEST(BundleSettings, DefaultsLeaveTheProjectFileAsItWas) {
    jasperengine::test::TestTempDir dir("bundle-settings-defaults");
    Project project;
    openProject(dir, project);
    const std::string before = encoded(project);
    for (const char* key : {"protectContent", "stripLuaLineNumbers", "bundles", "applyUpdates", "allowedSigningCertificates"})
        EXPECT_EQ(before.find(key), std::string::npos) << key << " is written at its default:\n" << before;
    EXPECT_FALSE(project.isProtectContent());
    EXPECT_FALSE(project.isStripLuaLineNumbers());
    EXPECT_EQ(project.getBundleApplyUpdates(), "next_start");
    EXPECT_TRUE(project.getAndroidProjectSettings().allowedSigningCertificates.empty());

    // set and back to the defaults: the same bytes
    setEvery(project);
    EXPECT_NE(encoded(project), before);
    project.setProtectContent(false);
    project.setStripLuaLineNumbers(false);
    project.setBundleApplyUpdates("next_start");
    project.getAndroidProjectSettings().allowedSigningCertificates.clear();
    EXPECT_EQ(encoded(project), before);
    editor::test::closeProject(project);
}

TEST(BundleSettings, RoundTripThroughProjectYaml) {
    jasperengine::test::TestTempDir dir("bundle-settings-round-trip");
    Project project;
    openProject(dir, project);
    setEvery(project);
    const YAML::Node node = YAML::Load(encoded(project));
    EXPECT_TRUE(node["export"]["protectContent"].as<bool>());
    EXPECT_EQ(node["export"]["bundles"]["applyUpdates"].as<std::string>(), "when_mounted");
    EXPECT_EQ(node["android"]["allowedSigningCertificates"][0].as<std::string>(), kDigest);

    const std::shared_ptr<Project> read = Project::makeSettingsSnapshot(project);
    EXPECT_TRUE(read->isProtectContent());
    EXPECT_TRUE(read->isStripLuaLineNumbers());
    EXPECT_EQ(read->getBundleApplyUpdates(), "when_mounted");
    EXPECT_EQ(read->getAndroidProjectSettings().allowedSigningCertificates, std::vector<std::string>{kDigest});
    editor::test::closeProject(project);
}

// R44, R64: keys the settings tools read and write, validated; an edit is one undo step
TEST(BundleSettings, SettingsKeysValidateAndUndo) {
    jasperengine::test::TestTempDir dir("bundle-settings-keys");
    Project project;
    openProject(dir, project);
    EXPECT_EQ(settingValue(project, "player.protect_content"), mcp::Json(false));
    EXPECT_EQ(settingValue(project, "player.strip_lua_line_numbers"), mcp::Json(false));
    EXPECT_EQ(settingValue(project, "player.bundles.apply_updates"), mcp::Json("next_start"));
    EXPECT_EQ(settingValue(project, "android.allowed_signing_certificates"), mcp::Json::array());
    for (const char* key : {"player.protect_content", "player.strip_lua_line_numbers", "player.bundles.apply_updates",
                            "android.allowed_signing_certificates"}) {
        const SettingRow* row = SettingsRegistry::get().find(key);
        ASSERT_NE(row, nullptr) << key;
        EXPECT_TRUE(row->mcp) << key;
        EXPECT_FALSE(row->label.empty()) << key;
    }

    std::string error;
    EXPECT_FALSE(setSetting(project, "android.allowed_signing_certificates", mcp::Json::array({"AB:CD"}), error));
    EXPECT_NE(error.find("64 hex characters"), std::string::npos) << error;
    error.clear();
    EXPECT_FALSE(setSetting(project, "player.bundles.apply_updates", "sometimes", error));
    EXPECT_NE(error.find("when_mounted"), std::string::npos) << error;
    EXPECT_TRUE(setSetting(project, "android.allowed_signing_certificates", mcp::Json::array({kDigest}), error)) << error;
    EXPECT_EQ(project.getAndroidProjectSettings().allowedSigningCertificates, std::vector<std::string>{kDigest});

    CommandHistory* history = project.getProjectCommandHistory();
    ASSERT_TRUE(history->addCommand(new ProjectSettingsValuesCmd(&project, {{"player.protect_content", true}, {"player.bundles.apply_updates", "when_mounted"}},
                                                                 "Turn On Protect Content")));
    EXPECT_TRUE(project.isProtectContent());
    EXPECT_EQ(project.getBundleApplyUpdates(), "when_mounted");
    ASSERT_TRUE(history->undo());
    EXPECT_FALSE(project.isProtectContent());
    EXPECT_EQ(project.getBundleApplyUpdates(), "next_start");
    editor::test::closeProject(project);
}

// R50: a build reads them from its settings snapshot, where a Build Profile may override Protect Content
TEST(BundleSettings, ABuildReadsThemFromItsSnapshot) {
    jasperengine::test::TestTempDir dir("bundle-settings-snapshot");
    Project project;
    openProject(dir, project);
    project.setStripLuaLineNumbers(true);
    project.getAndroidProjectSettings().allowedSigningCertificates = {kDigest};

    BuildProfile profile;
    profile.name = "Release";
    profile.platform = BuildPlatform::Android;
    profile.overrides["player.protect_content"] = true;
    std::vector<BuildWarning> warnings;
    std::string error;
    const std::shared_ptr<Project> snapshot = resolveBuildSettings(project, &profile, warnings, error);
    ASSERT_TRUE(snapshot) << error;
    EXPECT_TRUE(snapshot->isProtectContent());
    EXPECT_FALSE(project.isProtectContent()) << "the open project never changes";
    EXPECT_TRUE(snapshot->isStripLuaLineNumbers());
    EXPECT_EQ(snapshot->getAndroidProjectSettings().allowedSigningCertificates, std::vector<std::string>{kDigest});
    editor::test::closeProject(project);
}

// R19: game.json carries Apply Updates; At Next Start writes nothing, so a build without it is as before
TEST(BundleSettings, GameConfigCarriesApplyUpdates) {
    jasperengine::test::TestTempDir dir("bundle-settings-game-config");
    Project project;
    openProject(dir, project);
    editor::cook::GameConfigTarget target;
    target.fallbackName = "Box";

    const player::PlayerConfig plain = editor::cook::makeGameConfig(project, target);
    EXPECT_EQ(plain.applyUpdates, player::PlayerConfig::ApplyUpdates::NextStart);
    const nlohmann::json plainJson = plain.toJson();
    EXPECT_FALSE(plainJson.contains("bundles")) << plainJson.dump();

    project.setBundleApplyUpdates("when_mounted");
    const nlohmann::json json = editor::cook::makeGameConfig(project, target).toJson();
    ASSERT_TRUE(json.contains("bundles")) << json.dump();
    EXPECT_EQ(json["bundles"]["applyUpdates"], "when_mounted");

    player::PlayerConfig read;
    std::string error;
    ASSERT_TRUE(player::PlayerConfig::fromJson(json, read, error)) << error;
    EXPECT_EQ(read.applyUpdates, player::PlayerConfig::ApplyUpdates::WhenMounted);
    ASSERT_TRUE(player::PlayerConfig::fromJson(plainJson, read, error)) << error;
    EXPECT_EQ(read.applyUpdates, player::PlayerConfig::ApplyUpdates::NextStart);
    nlohmann::json unknown = json;
    unknown["bundles"]["applyUpdates"] = "sometime";
    ASSERT_TRUE(player::PlayerConfig::fromJson(unknown, read, error)) << error;
    EXPECT_EQ(read.applyUpdates, player::PlayerConfig::ApplyUpdates::NextStart) << "a value this player does not know changes nothing";
    editor::test::closeProject(project);
}

}  // namespace BundleSettingsTest_cpp
