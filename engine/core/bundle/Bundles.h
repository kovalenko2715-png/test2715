// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Content bundles in a running game (docs/specs/content-bundles.md R42): what Lua's Bundles table
// calls, for C++ games too. Without bundles (no bundles/index.json in the build) every call says
// so and nothing else runs (R34). Main thread.
//
// Status values: active, superseded, pending_restart, disabled, locked, needs_update,
// needs_app_update, wrong_platform, bad_signature, bad_key, corrupt. Error codes: those, plus
// restart_required and not_in_bundle_directory, and not_available for what this player cannot do
// (a game without bundles, a remembered key without the project content key). Every error
// message names the fix.
//
// Apply Updates (R19): At Next Start adds what no active bundle has and leaves the rest for the
// next start; When Mounted brings the running game to the table a start would build
// (BundleRuntime.h says how and when). A When Mounted mount that finds no safe point in time
// mounts At Next Start and answers restart_required, naming what was in flight.

#include "Export.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine {

    struct BundleError {
        std::string code;                      // "" when nothing went wrong
        std::string message;
        explicit operator bool() const { return !code.empty(); }
    };

    // One bundle the game knows: built in, or a file of data://bundles/
    struct BundleInfo {
        std::string name;
        int64_t stamp = 0;
        std::string version;
        std::string source;                    // "embedded" | "file"
        std::string path;                      // "data://bundles/<file>", "" when embedded
        std::string status;
        std::map<std::string, std::string> data;
        std::vector<std::string> scenes;       // names
        std::vector<std::string> privateModules;   // the modules it runs its own copy of (R21)
        std::string reason;
    };

    // Bundles.info: a file read without mounting it
    struct BundleFileInfo {
        std::string name;
        int64_t stamp = 0;
        std::string version;
        std::string platform;
        std::string shaderLanguage;
        std::map<std::string, std::string> data;
        std::vector<std::string> scenes;
        uint64_t downloadSize = 0;             // the file
        uint64_t unpackedSize = 0;             // what the game reads of it
        bool locked = false;                   // a key of its own not given: only the envelope is known (R52)
        bool compatible = false;               // this player can mount it (R25)
        std::string reason;                    // why not
    };

    struct BundleMountOptions {
        std::string apply;                     // "next_start" | "when_mounted"; "" the project's Apply Updates
        std::string key;                       // a key of its own (R54), 64 hex digits; "" none
        bool remember = false;                 // keep that key for later starts
    };

    struct BundleUnlockOptions {
        bool remember = false;                 // keep the key for later starts
        std::string apply;                     // "next_start" | "when_mounted"; "" the project's Apply Updates
    };

    // One Lua file a When Mounted mount hot reloaded, or tried to
    struct BundleReload {
        std::string path;                      // as require reads it: "shared/Economy.lua"
        int instances = 0;                     // live script instances (a module: 1 when it was loaded)
        std::vector<std::string> warnings;
        std::string error;                     // failed: why the old code was kept, "path:line: message"
    };

    // A running bundle a When Mounted mount's new table refuses
    struct BundleStopped {
        std::string name;
        int64_t stamp = 0;
        std::string reason;                    // why it is refused, and the fix
        std::vector<std::string> runningScenes;    // its scenes still running on what they loaded
    };

    struct BundleMountResult {
        BundleError error;
        std::string name;
        int64_t stamp = 0;
        std::string status;                    // the bundle's, after the mount
        std::vector<std::string> activated;    // bundles that became active
        std::vector<BundleReload> reloaded;    // hot reloaded (When Mounted)
        std::vector<BundleReload> failedToReload;   // kept their old code (When Mounted)
        std::vector<std::string> waitingForRestart;  // bundles used from the next start
        // When Mounted: the settings fixed at start that changed ("physics3D", "window", ...)
        std::vector<std::string> settingsWaitingForRestart;
        // When Mounted: active bundles the new table refuses: they stopped being active (a newer
        // base breaks them), or they run as they were until the next start (kept)
        std::vector<BundleStopped> stopped;
        std::vector<BundleStopped> kept;
        std::vector<std::string> scenes;       // scene names it made loadable
        // When Mounted: the pack keys now served by another copy (the newer one)
        std::vector<std::string> replaced;
        // "next_frame": what a When Mounted unlock brings besides its own new paths (the copies it
        // replaces, Lua reloads, settings) is applied at the next safe point; its callback gets that
        // result. "" when nothing is scheduled
        std::string applies;
    };

    // One row of Bundles.compare (R66)
    struct BundleCompareRow {
        std::string name;
        std::string file;
        std::string version;
        uint64_t downloadSize = 0;
        uint64_t unpackedSize = 0;
        std::string sha256;
        std::map<std::string, std::string> data;
        int64_t installedStamp = 0;
        int64_t catalogStamp = 0;
        bool ownKey = false;
        // not_installed, update_available, up_to_date, installed_newer, disabled, incompatible,
        // installed_unusable (this build is on the device and refused there: do not download it again)
        std::string status;
        // with incompatible: needs_app_update | wrong_platform; with installed_unusable: the device
        // file's status (needs_update, corrupt, bad_signature ...)
        std::string code;
        std::string reason;
        std::string installedStatus;           // the status of the device's build of that name ("" none)
        // where to download it: "data://bundles/<name>-<stamp>.jbundle", one file per build (R31)
        std::string path;
    };

    class JASPERENGINE_API Bundles {
    public:
        static constexpr const char* DIRECTORY = "data://bundles/";

        // whether the game has bundles at all (its build embeds a bundle index)
        static bool enabled();
        // not_available, naming the fix, when this player was built without the bundles module (S34
        // module "bundles": a lite variant, a Compile build whose project has no signing key); no
        // error otherwise. Every other call of a player without it answers that error too
        static BundleError availability();

        // every bundle the game knows, by name, the newest build of a name first
        static std::vector<BundleInfo> list();
        // the one of that name in use, else the newest the game knows
        static std::optional<BundleInfo> get(const std::string& name);
        // a file of data:// read without mounting it
        static BundleError info(const std::string& path, BundleFileInfo& out);
        // R66: a catalog file's bytes, or a data:// path to one
        static BundleError compare(const std::vector<uint8_t>& catalog, std::vector<BundleCompareRow>& rows);
        static BundleError compareFile(const std::string& path, std::vector<BundleCompareRow>& rows);

        // R19: verifies a file of data://bundles/ on a job, then mounts it on the main thread (When
        // Mounted: at the next safe point) and calls back there, where MainThreadQueue runs (also
        // for an error)
        using MountCallback = std::function<void(const BundleMountResult& result)>;
        static void mount(const std::string& path, const BundleMountOptions& options, MountCallback callback);
        // the same, all of it now on the calling (main) thread; When Mounted applies only when
        // this is a safe point, else it mounts At Next Start with restart_required
        static BundleMountResult mountNow(const std::string& path, const BundleMountOptions& options);

        // R54: a locked bundle's key, from the game's server. Its own new paths are readable when
        // it returns; under When Mounted (options.apply, else the project's Apply Updates) the rest
        // is applied at the next safe point as a mount's is (result.applies = "next_frame"), and
        // `callback` gets that result; otherwise `callback` (when given) gets this one. A wrong key
        // answers bad_key at once
        static BundleMountResult unlock(const std::string& name, const std::string& key, bool remember);
        static BundleMountResult unlock(const std::string& name, const std::string& key, const BundleUnlockOptions& options,
                                        MountCallback callback);
        static BundleError forget(const std::string& name);
        // deletes that name's files (one mounted now stays until the game ends)
        static BundleError remove(const std::string& name);
        // R30: a disabled bundle goes back on probation
        static BundleError enable(const std::string& name);
        // R30: the start is healthy now; false when nothing was on probation
        static bool markHealthy();
    };

}
