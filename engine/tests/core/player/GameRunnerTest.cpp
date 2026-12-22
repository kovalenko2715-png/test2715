// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A running game and the settings of a bundle mounted When Mounted (docs/specs/content-bundles.md
// R18, R19): the settings the engine reads at each use apply now, the ones fixed at start wait for
// the next one and are named.

#include <gtest/gtest.h>

#include "bundle/BundleRuntime.h"
#include "input/InputActions.h"
#include "player/GameRunner.h"
#include "player/PlayerConfig.h"
#include "registry/TagManager.h"

#include <algorithm>
#include <string>
#include <vector>

namespace GameRunnerTest_cpp {

using namespace jasperengine;

namespace {

    std::vector<std::string> sorted(std::vector<std::string> names) {
        std::sort(names.begin(), names.end());
        return names;
    }

}

TEST(GameRunner, ARunningGameTakesTheSettingsItCanAndTheRestWaitForTheNextStart) {
    TagManager::reset();
    const float deadzone = InputActions::getDefaultDeadzone();
    nlohmann::json settings = player::PlayerConfig().toJson();
    settings["tags"] = {"Bonus"};
    std::vector<std::string> layers(MAX_LAYERS);
    layers[8] = "Enemies";
    settings["layers"] = layers;
    settings["input"]["deadzone"] = 0.3;
    settings["window"]["width"] = 1234;
    settings["physics3D"] = {{"maxBodies", 4096}, {"maxBodyPairs", 4096}, {"maxContactConstraints", 2048}};
    settings["audio"]["maxVoices"] = 64;

    bundle::LiveSettings live = player::applyBundleSettings(settings, {});
    EXPECT_EQ(sorted(live.applied), (std::vector<std::string>{"input.deadzone", "layers", "tags"}));
    EXPECT_EQ(sorted(live.waitsForRestart), (std::vector<std::string>{"audio.maxVoices", "physics3D", "window"}));
    EXPECT_TRUE(TagManager::isTagDefined("Bonus"));
    EXPECT_EQ(TagManager::layerToName(8), "Enemies");
    EXPECT_FLOAT_EQ(InputActions::getDefaultDeadzone(), 0.3f);

    // the same settings again: nothing left to apply, and the same still wait for the next start
    live = player::applyBundleSettings(settings, {});
    EXPECT_TRUE(live.applied.empty());
    EXPECT_EQ(sorted(live.waitsForRestart), (std::vector<std::string>{"audio.maxVoices", "physics3D", "window"}));

    // game.json's own again (the bundle whose settings apply is an embedded one)
    live = player::applyBundleSettings(nullptr, {});
    EXPECT_EQ(sorted(live.applied), (std::vector<std::string>{"input.deadzone", "layers", "tags"}));
    EXPECT_FALSE(TagManager::isTagDefined("Bonus"));
    EXPECT_EQ(TagManager::layerToName(8), "");
    EXPECT_FLOAT_EQ(InputActions::getDefaultDeadzone(), player::PlayerConfig().inputDeadzone);

    TagManager::reset();
    InputActions::setDefaultDeadzone(deadzone);
}

}  // namespace GameRunnerTest_cpp
