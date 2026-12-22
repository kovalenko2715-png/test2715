// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What every game does at start (docs/specs/S98-editor-tooling-gaps.md D1): apply game.json's
// settings, register its scene stacks and prefabs, built from their cooked files
// (CookedSceneLoader), and load the start scene. The prebuilt player calls it with no hooks; a
// Compile build's generated main.cpp hands over its C++ scripts (scene_scripts.cpp), the only
// code the editor generates for a game.

#include "Export.h"
#include "manager/ObjectManager.h"
#include "player/PlayerConfig.h"

#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::bundle {
    struct LiveSettings;
}

namespace jasperengine::player {

    struct ProjectHooks {
        // a scene's scripts once it is built (instances, then init and onEnable) and before it
        // goes; null: its Lua scripts only (LuaBinding::initializeLuaScripts / cleanupLuaScripts)
        void (*initScripts)(Scene* scene) = nullptr;
        void (*cleanupScripts)(Scene* scene) = nullptr;
        // the C++ scripts of GameObjects instantiated, destroyed and moved while the game runs
        ObjectManager::ScriptHook initEntityScripts = nullptr;
        ObjectManager::ScriptHook cleanupEntityScripts = nullptr;
        ObjectManager::ScriptMoveHook moveEntityScripts = nullptr;
        // whether the game has a C++ script class (content bundles R25: a bundle whose scenes use
        // one this game lacks is not mounted); null: none
        bool (*hasScriptClass)(const char* className) = nullptr;
    };

    // game.json under `contentUrl` ("content://", or a folder path ending in '/'); false with a
    // message saying what is wrong. A content-manifest.json beside it gives StrippedAssets its list.
    JASPERENGINE_API bool readGameConfig(const std::string& contentUrl, PlayerConfig& out, std::string& error);

    // The settings, before any scene: what game.json holds besides its scenes and prefabs
    JASPERENGINE_API void applySettings(const PlayerConfig& game);

    // applySettings, then the scene stacks and prefabs from the cooked files game.json names
    // (relative to `contentUrl`), then the start scene (--scene, else game.json's). With content
    // bundles (content://bundles/index.json, docs/specs/content-bundles.md) the bundles are
    // mounted first: the settings of the newest active bundle apply, and the scenes and prefabs
    // of bundle files are registered beside (or in place of) game.json's
    JASPERENGINE_API void runGame(const PlayerConfig& game, const ProjectHooks& hooks = {}, const std::string& contentUrl = "content://");

    // The end of what runGame started (Engine::systemShutdown, while the Lua state still exists):
    // the scenes it made go with their scripts, and what it registered is forgotten. An Android
    // activity relaunched in the same process (a configuration change) runs the game again from
    // nothing, not on the last run's scenes, whose scripts held the closed Lua state's references
    JASPERENGINE_API void endGame();

    // Scene stacks and prefabs that come after runGame (a bundle mounted while the game runs, R19),
    // registered as game.json's are: loading, stacks and cleanup behave the same
    JASPERENGINE_API void registerContent(const std::vector<GameScene>& scenes, const std::vector<GamePrefab>& prefabs);

    // Scene stacks no active bundle serves any more (a bundle a newer base refuses, R19 When
    // Mounted): loadScene no longer finds them; a scene of them running now keeps running until a
    // load replaces it
    JASPERENGINE_API void unregisterScenes(const std::vector<uint32_t>& scenes);

    // R19 When Mounted: the settings of the bundle whose settings apply now (null: game.json's
    // own) brought to the running game where they can change. Applied now, because the engine
    // reads them at each use: tags, layers, sortingLayers and the transparency sort (registries
    // looked up by name), collision3D, collision2D and queries_hit_triggers_* (the masks the
    // physics worlds read at every step), shaderGlobals (declare() keeps the value of a global
    // whose declaration did not change), input.actions and input.deadzone (the actions asset loads
    // again, as the editor's live edits during Play do), localization and player.defaultLanguage
    // (the String Tables are merged again), audio.mixer (a live edit: no voice stops). The rest is
    // fixed at start and waits for the next one, named by its game.json key: each is read once,
    // when what it sizes or opens is made (window, canvas, threading, physics3D capacities, the
    // audio device and voices, htmlUi, textures, device, shaderCreation, logging, crash, debug,
    // navigation...). `changedFiles`: pack keys now served by another copy (the actions asset or
    // the mixer changed without their setting)
    JASPERENGINE_API bundle::LiveSettings applyBundleSettings(const nlohmann::json& settings, const std::vector<std::string>& changedFiles);

}
