// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// A game's content bundles from start to end (docs/specs/content-bundles.md R15 to R19, R25, R26,
// R28 to R31, R34, R48, R54). GameRunner::runGame calls start() before anything of the game reads
// its content, and endGame calls end(). start():
//
//  1. R34: a build without content://bundles/index.json has no bundles: nothing else runs, no
//     folder is looked at, nothing is allocated, no read pays anything (no layer is installed).
//  2. The embedded bundles (bundles/<name>.json) and the public keys of the index.
//  3. The files of data://bundles/*.jbundle, each verified (BundleSources: signature, key,
//     manifest), then startup protection (BundleState: load, checkStart, then beginStart with the
//     files the table makes active).
//  4. The BundleTable of the candidates and this player's capabilities (R25).
//  5. When a bundle file serves anything: the content layer (BundleContentLayer) in ResourcePack;
//     and always the Lua views (LuaContentViews.h), so every module has its bundle's identity
//     before a later mount needs a second copy of it.
//  6. What runGame applies: the settings that win (R18), the scenes and prefabs bundle files add or
//     replace (R17), the active base's start scene.
//
// The engine hooks it adds while a game has bundle files: the first Engine::onSceneLoaded (the
// start scene loaded: BundleState::onStartSceneLoaded), Engine::onPostUpdate (tick), a Lua error
// (LuaBinding::setScriptErrorObserver: onScriptError), Engine::onPause / onResume (onSuspend,
// onResume) and Engine::onShutdown (onCleanExit). Their clock is Engine::getUnscaledTime, which
// does not run while the app is paused.
//
// Apply Updates: When Mounted (R19, D10; sessionMountWhenMounted, BundleSession.h). The table a
// start would build with the mounted file (BundleTable::mountWhenMounted) becomes the session's at
// a safe point: between frames (the start of a frame, where jobs::postToMain runs), with no scene
// being built, loaded or preloaded and no asset load in flight (loadInFlight()); a mount waits for
// one up to BundleStartOptions::applyWaitSeconds, then falls back to At Next Start with
// restart_required naming what was in flight. Then, from the TableDiff:
//  - the new snapshot is published (the content generation changes: the merged indexes, the
//    prefab bytes and the shader sets follow it), the String Tables are merged again;
//  - added and replaced scenes and prefabs are registered (registerContent); a loaded scene is not
//    rebuilt, its next load reads the new copy; a scene no active bundle serves any more is no
//    longer registered (unregisterScenes), and one that is running keeps running from what it
//    loaded;
//  - the Lua files whose copy changed (changedLua, and changedViews' keys) are hot reloaded
//    (LuaBinding::reloadForContentChange); a reload that fails keeps the old code. A copy that a
//    bundle that stopped being active still runs is not reloaded: its scene keeps running on it
//    and the new copy waits for the next start (reported as kept);
//  - the pool entries nothing uses are dropped when a file other than Lua changed or went
//    (Engine::clearUnusedPools: the pools cannot tell a path's entry from another's), so its next
//    load reads the new copy; an asset in use keeps its old copy until nothing uses it;
//  - the settings that now apply (R18) go to the running game where they can change
//    (applySettings: GameRunner says which and why); the rest wait for the next start.
// A bundle the new table refuses while it runs (a newer base whose single-copy module it breaks)
// stops being active at once: its paths are no longer served, its scenes no longer load, a scene
// of it running now keeps running. One the table keeps for this session (keptRefused) runs as it
// was. A bundle mounted this way is not on probation in this session (BundleState only counts the
// files beginStart named): its probation is the next start, as for any new file (R30).
//
// The seam a later stage fills: the project content key (setContentKeyProvider: until one is
// installed, an encrypted bundle is one with a key of its own, and a remembered key cannot be
// sealed).

#include "Export.h"
#include "BundlePack.h"
#include "BundleTable.h"
#include "player/PlayerConfig.h"

#include "json.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::bundle {

    // The project content key (R53, R59): the next stage installs the one the build hides
    class JASPERENGINE_API ContentKeyProvider {
    public:
        virtual ~ContentKeyProvider() = default;
        // the cipher of the project key a pack's envelope names; null when this game has none of that id
        virtual std::shared_ptr<const PackCipher> projectCipher(const PackKeyId& id) const = 0;
        // the cipher of the newest project key (an encrypted catalog, R65); null when none
        virtual std::shared_ptr<const PackCipher> catalogCipher() const = 0;
        // R54 remember: a key sealed for the bundle state file; false with `error` naming why
        virtual bool seal(std::string_view plain, std::string& sealed, std::string& error) const = 0;
        virtual bool unseal(std::string_view sealed, std::string& plain) const = 0;
    };
    // null: the default, a game with no project content key
    JASPERENGINE_API void setContentKeyProvider(const ContentKeyProvider* provider);

    // R19 When Mounted: what bringing the settings that apply now to the running game did
    struct LiveSettings {
        std::vector<std::string> applied;           // the settings that changed and were applied now
        std::vector<std::string> waitsForRestart;   // the ones fixed at start that changed: from the next start
        std::string localization;                   // the String Tables' manifest the settings name now ("" none)
    };

    struct BundleStartOptions {
        // a Development Build started with --allow-unsigned-bundles
        bool allowUnsigned = false;
        // R25: a C++ script class this game has (a Compile build's; null: none)
        std::function<bool(const std::string&)> hasScriptClass;
        // registers the scenes and prefabs of a bundle mounted while the game runs, as runGame did
        // the game's own (GameRunner)
        std::function<void(const std::vector<player::GameScene>&, const std::vector<player::GamePrefab>&)> registerContent;
        // R19 When Mounted: scenes no active bundle serves any more stop loading (GameRunner)
        std::function<void(const std::vector<uint32_t>& scenes)> unregisterScenes;
        // R19 When Mounted: the settings of the bundle whose settings apply now (null: the build's
        // game.json) brought to the running game; `changedFiles` are the pack keys now served by
        // another copy (the input actions or the mixer a setting names). Null: they all wait
        std::function<LiveSettings(const nlohmann::json& settings, const std::vector<std::string>& changedFiles)> applySettings;
        // the project's Apply Updates (R19)
        player::PlayerConfig::ApplyUpdates applyUpdates = player::PlayerConfig::ApplyUpdates::NextStart;
        // how long a When Mounted mount waits for a safe point before it falls back to At Next Start
        double applyWaitSeconds = 20.0;
        // the String Tables' manifest the settings name ("l10n/manifest.json", "" none)
        std::string localization;
        // tests: the bundles folder in place of data://bundles/, the capabilities in place of this
        // player's, and no engine hooks
        std::filesystem::path folder;
        std::optional<PlayerCapabilities> capabilities;
        bool engineHooks = true;
    };

    struct BundleStart {
        bool active = false;                    // the game has bundles
        // R18: the settings of the bundle whose settings apply when it is a file (an embedded
        // bundle's are game.json's own); null otherwise
        nlohmann::json settings;
        // R17: the scenes and prefabs bundle files serve, each in place of game.json's of that id
        // or GUID, or added
        std::vector<player::GameScene> scenes;
        std::vector<player::GamePrefab> prefabs;
        uint32_t startScene = 0;                // the active base's (0: game.json's)
    };

    class JASPERENGINE_API BundleRuntime {
    public:
        static BundleStart start(const BundleStartOptions& options);
        // the session ends: the layer and the Lua views go, files removed meanwhile are deleted
        static void end();
        static bool active();

        // R48: the String Tables of the active bundles, each namespace whole from the newest
        // bundle that holds it, the languages and the rest from the bundle whose settings apply.
        // Nothing to do while no bundle file is active (the build's manifest is the union)
        static void applyLocalization(const std::string& manifestPath);

        // R19 When Mounted: what keeps the running game from taking a new table now ("" nothing):
        // a frame running, a scene being built, loaded or preloaded, an asset load in flight
        static std::string loadInFlight();

        // the startup protection hooks (the engine's events call them; tests too)
        static void startSceneLoaded(double now);
        static void tick(double now);
        static void scriptError(double now);
        static void cleanExit();
        static void suspend();
        static void resume();
    };

}
