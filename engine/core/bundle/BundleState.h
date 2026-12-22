// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef BUNDLE_BUNDLESTATE_H
#define BUNDLE_BUNDLESTATE_H

// What a device remembers about its bundle files between runs (docs/specs/content-bundles.md
// R30, R31, R54): startup protection (probation, failed starts, disabled files) and the keys a
// game asked to remember. One versioned JSON file in data://bundles/, written through AtomicFile.
//
// A crash or a kill runs no code, so a start with bundles on probation is written down before
// they mount (beginStart) and resolved by the next start (checkStart): a start still written
// down there ended uncleanly. Nothing here reads or writes unless the caller asks: a game
// without bundle files never constructs one.

#include "Export.h"
#include "io/AtomicFile.h"

#include "json.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace jasperengine::bundle {

    // The state file's name in data://bundles/: not *.jbundle, so the bundle scan never takes it
    constexpr const char* kStateFileName = "bundle-state.json";
    // R30: after the start scene loaded, this long without a script error makes a start healthy
    constexpr double kHealthyWindowSeconds = 10.0;
    // R30, D15: failed starts that disable a bundle file
    constexpr int kFailedStartsToDisable = 2;

    // A bundle file's identity: a download of the same build again is the same record
    struct BundleFileId {
        std::string name;
        int64_t stamp = 0;
        uint64_t size = 0;

        bool operator==(const BundleFileId&) const = default;
    };

    // A file of data://bundles/ whose envelope was read
    struct BundleStateFile {
        BundleFileId id;
        std::string file;   // its file name in the bundles folder
    };

    enum class Probation : uint8_t {
        Unseen,      // no record: never started with
        OnProbation,
        Healthy,
        Disabled,
    };
    JASPERENGINE_API const char* probationName(Probation probation);

    struct BundleRecord {
        BundleFileId id;
        std::string file;
        Probation status = Probation::OnProbation;
        int failedStarts = 0;
        nlohmann::json extra = nlohmann::json::object();   // keys of a newer player, kept
    };

    struct StateLoad {
        enum class Kind : uint8_t {
            Missing,   // no file: an empty state
            Loaded,
            Corrupt,   // unreadable, not JSON, or a newer schema: an empty state, `message` says why
        };
        Kind kind = Kind::Missing;
        std::string message;
    };

    struct StartCheck {
        std::vector<BundleStateFile> usable;
        std::vector<BundleStateFile> disabled;
        // the previous start ended uncleanly with these on probation: each counted a failed start
        std::vector<BundleFileId> failedInPreviousStart;
        // of those, the ones that reached kFailedStartsToDisable now
        std::vector<BundleFileId> disabledNow;
    };

    struct StartBegin {
        std::vector<BundleFileId> onProbation;
        io::WriteResult write;
    };

    struct HealthReport {
        bool completed = false;                    // also true when only an app update needed the window
        std::vector<BundleFileId> healthy;           // downloaded builds that left probation now
        std::vector<BundleStateFile> deletableFiles; // R31: the older builds present at startup
        io::WriteResult write;
    };

    struct FailureReport {
        std::vector<BundleFileId> counted;           // a failed start counted against each (empty: nothing happened)
        std::vector<BundleFileId> disabled;          // of those, the ones it disabled
        io::WriteResult write;
    };

    struct StateChange {
        bool changed = false;
        io::WriteResult write;
    };

    // The project's content-key cipher (R53, R54), owned by the caller: a remembered key is only
    // ever stored sealed
    using SealBytes = std::function<bool(std::string_view plain, std::string& sealed)>;
    using UnsealBytes = std::function<bool(std::string_view sealed, std::string& plain)>;

    struct RememberedKey {
        int64_t stamp = 0;   // the build it opened when remembered
        std::string key;
    };

    // The clock of every `now` is the caller's, in seconds, and does not run while the game is
    // suspended. Every call that changes the state writes it at once (with `write` saying how it
    // went), but checkStart, whose result beginStart writes.
    class JASPERENGINE_API BundleState {
    public:
        static constexpr int SCHEMA_VERSION = 1;

        // Reads the state file. Missing or corrupt: an empty state, never an error to stop on
        StateLoad load(const std::filesystem::path& stateFile);
        // The state as the file holds it
        std::string toJson() const;

        // At start, before choosing the active bundles. `present`: every bundle file of the folder
        // whose envelope was read. Resolves the previous start (it counts as failed when it is
        // still written down), forgets records of files that are gone, and splits `present`
        // into the usable files and the disabled ones.
        StartCheck checkStart(const std::vector<BundleStateFile>& present);
        // Before mounting: `active` are the usable files the player mounts now. Those not seen
        // healthy are on probation for this start, which is written down before it returns.
        // An app update can also replace downloads. Wait for a good start before removing them
        // without putting the embedded bundles on probation.
        StartBegin beginStart(const std::vector<BundleStateFile>& active, bool waitForCleanup = false);

        // The start scene finished loading: the healthy window starts
        void onStartSceneLoaded(double now);
        // A Lua error: inside the window it fails the start (and the window closes)
        FailureReport onScriptError(double now);
        // Once a frame: the window elapsing makes the start healthy
        HealthReport tick(double now);
        // Bundles.markHealthy(): the start is healthy now
        HealthReport markHealthy();
        // A quit or a suspend the platform reports ends the start without counting it; a resume
        // writes it down again while it is still in its window
        StateChange onCleanExit();
        StateChange onSuspend();
        StateChange onResume();

        // Bundles.enable(name): its disabled files go back on probation with no failed start
        StateChange enable(const std::string& name);

        Probation status(const BundleFileId& id) const;
        const BundleRecord* find(const BundleFileId& id) const;
        const std::vector<BundleRecord>& records() const { return bundles; }
        // Waiting for a good start to clear probation or release superseded downloads
        bool inWindow() const { return phase == Phase::Window; }

        // R54. The key is sealed with `seal` before it is kept; false when sealing fails
        StateChange rememberKey(const std::string& name, int64_t stamp, std::string_view key, const SealBytes& seal);
        StateChange forgetKey(const std::string& name);
        // nullopt: none, or `unseal` refused it. A key of another build than the file now is the
        // caller's to drop (forgetKey)
        std::optional<RememberedKey> rememberedKey(const std::string& name, const UnsealBytes& unseal) const;
        std::optional<int64_t> rememberedKeyStamp(const std::string& name) const;

    private:
        enum class Phase : uint8_t {
            Idle,       // no start begun, or nothing depends on its outcome
            Window,
            Suspended,
            Healthy,
            Failed,
            Ended,
        };
        struct SealedKey {
            int64_t stamp = 0;
            std::string sealed;   // base64 of the sealed bytes
        };

        BundleRecord* findRecord(const BundleFileId& id);
        io::WriteResult persist();
        HealthReport becomeHealthy();

        std::filesystem::path path;
        nlohmann::json extra = nlohmann::json::object();
        std::vector<BundleRecord> bundles;
        std::vector<BundleFileId> pendingStart;   // written down: a start with these on probation runs
        std::vector<std::pair<std::string, SealedKey>> keys;
        bool dirty = false;

        // this session
        std::vector<BundleStateFile> present;
        std::vector<BundleFileId> probation;
        Phase phase = Phase::Idle;
        std::optional<double> sceneLoadedAt;
    };

}

#endif // BUNDLE_BUNDLESTATE_H
