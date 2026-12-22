// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The state of one game's bundles between BundleRuntime::start and end, shared by BundleRuntime.cpp
// (start, the hooks, the Lua views) and Bundles.cpp (the API). Main thread, but for the content
// layer, which reads from any thread through its own immutable snapshot.

#include "BundleContentLayer.h"
#include "BundleRuntime.h"
#include "BundleSources.h"
#include "BundleState.h"
#include "Bundles.h"
#include "script/LuaContentViews.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::bundle {

    struct SessionFile {
        BundleFileCheck check;
        int candidate = -1;                     // in the table, -1 none (not verified, locked)
        bool replacedByApp = false;             // superseded by an embedded bundle at this start
        bool removed = false;                   // Bundles.remove deleted it (or will, at the end)
    };

    // A file Bundles.remove could not delete yet (open, on Windows): deleted later only while the
    // file at its path is still that build, never one downloaded to the same path since (R31)
    struct PendingRemoval {
        std::filesystem::path path;
        BundleFileId id;
    };

    struct BundleSession {
        uint64_t id = 0;
        BundleStartOptions options;
        std::filesystem::path folder;           // data://bundles/ on the file system
        EmbeddedBundles embedded;
        PlayerCapabilities capabilities;
        std::string backend;                    // glcore, gles3, vulkan, d3d11, metal (a catalog's)
        std::vector<SessionFile> files;
        std::shared_ptr<const BundleTable> table;
        std::vector<std::shared_ptr<BundlePack>> packs;          // by candidate: an active file's
        std::shared_ptr<BundleCorruption> corruption = std::make_shared<BundleCorruption>();
        // every snapshot published this session (a reader on a worker may still use an older one)
        std::vector<std::unique_ptr<BundleContentLayer>> layers;
        bool layerInstalled = false;
        BundleState state;
        bool stateInUse = false;                // there are files: the state was loaded
        bool startSceneLoaded = false;
        std::unique_ptr<LuaContentViews> luaViews;
        uint64_t luaGeneration = 1;
        std::vector<PendingRemoval> removeAtEnd;
        std::vector<uint64_t> hookIds;
    };

    // null: the game has no bundles (R34)
    BundleSession* bundleSession();

    const PlayerCapabilities& sessionCapabilities(BundleSession& session);
    BundleVerifyOptions sessionVerifyOptions(const BundleSession& session);
    // the data:// path of a file of the folder
    std::string sessionDataPath(const std::string& fileName);
    // what a path of data://bundles/ is on the file system; false when it is not one
    bool sessionBundlePath(const BundleSession& session, const std::string& path, std::filesystem::path& out);
    // a data:// path on the file system (the folder above the bundles'); false for any other path
    bool sessionDataFile(const BundleSession& session, const std::string& path, std::filesystem::path& out);
    // after a write to data://: the web's IndexedDB sync
    void sessionSyncData();
    // the table `next` becomes the session's: a new layer (installed once a file serves anything),
    // the Lua views' generation
    void sessionPublish(BundleSession& session, BundleTable next);
    // R19 At Next Start, on the main thread: a verified (or refused) file joins the session
    BundleMountResult sessionMount(BundleSession& session, BundleFileCheck check);
    // R19 When Mounted, on the main thread at a safe point (BundleRuntime::loadInFlight() empty): a
    // verified (or refused) file joins the session and the running game is brought to the table a
    // start would build (BundleRuntime.h)
    BundleMountResult sessionMountWhenMounted(BundleSession& session, BundleFileCheck check);
    // Bundles.remove of one file: deleted now where the platform deletes an open file (a mounted
    // one stays readable until the game ends), else when nothing holds it (PendingRemoval)
    void sessionRemoveFile(BundleSession& session, SessionFile& file, bool mounted);
    // a start became healthy: what it says, and the older files it lets go (R31)
    void sessionHealthy(BundleSession& session, const HealthReport& report);
    // the project content key seam (a provider without one by default)
    const ContentKeyProvider& sessionContentKeys();
    bool sessionHasProjectKey();

}
