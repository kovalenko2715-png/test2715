// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Which bundle serves what (docs/specs/content-bundles.md R15 to R26, R48, R54): from the
// candidate bundles of a device and what the player can run, the status of each candidate, the
// active build of each name, the copy of every pack key that serves reads, the scenes, prefabs,
// String Tables and settings to use, and each bundle's view of the Lua it runs. Pure data: the
// caller reads manifests, verifies signatures and keeps the startup protection state.
//
// Order. Candidates are taken in one order, the priority: the higher build stamp first, then the
// name that sorts first, then an embedded bundle before a file, then the path. Every rule below
// is "the first in that order wins", so the result never depends on the order the candidates are
// given in.
//
// Lua (R21, R22). What a bundle B uses from a module M is the union, over every Lua file of B,
// of the names that file reads from M; the modules B checks are every module one of its Lua files
// requires and every script its scenes set properties on. N, the newest copy of M, is the copy
// of the first bundle before B in the priority order that holds M (B's own when none does). B is
// broken against N when N's exports are a list that lacks a name B uses, when B's copy and N
// differ in compat, or, for an attached script, when N does not declare a property B's scenes
// set with the same kind. Copies with the same SHA-256 are the same file and never break. A
// broken B gets its own copy of M: resolveLua(B, M) is B's file; any other require resolves to
// the newest copy. A chunk requires in the view of the bundle that supplied it, so the requires
// of B's own copy resolve in B's view, and the requires of a newest copy N in the view of N's
// bundle. Since N always comes before B in the order, deciding each candidate in that order
// settles every break at once: when M is single-copy in either copy and B is broken, B is not
// active (needs_update) and the next build of B's name in the order gets its turn; a bundle left
// out that way no longer counts as the newest of anything for the ones after it.
//
// The base rule (a refinement of R22, the spec's Deviations): the active base is never refused
// because of a copy another bundle supplies. When base would be refused against the newest copy
// of a single-copy module and that copy comes from a bundle not named base, that bundle is
// refused instead (needs_update), and the pass starts again without it, so the next newest copy
// is tried. Older bundles broken against a newer build of base itself are refused as R22 says.
// At Next Start refuses the incoming bundle the same way when the running base could not use
// its newer copy.

#include "Export.h"
#include "BundleManifest.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace jasperengine::bundle {

    // R42's vocabulary for what the table decides
    enum class BundleStatus : uint8_t {
        Active,
        Superseded,          // another build of its name is active
        PendingRestart,      // mounted At Next Start: it takes part from the next start (R19)
        Disabled,            // startup protection disabled it (the caller says so, R30)
        Locked,              // its own key has not been given (the caller says so, R54)
        NeedsUpdate,         // a single-copy break (R22), or content of an older format major
        NeedsAppUpdate,      // a newer content format major, a player module or C++ class missing (R25)
        WrongPlatform,       // another platform, shader language or texture families (R25)
    };
    // "active", "superseded", "pending_restart", ...
    JASPERENGINE_API const char* statusName(BundleStatus status);

    enum class BundleSource : uint8_t { Embedded, File };

    struct BundleCandidate {
        std::shared_ptr<const BundleManifest> manifest;
        BundleSource source = BundleSource::File;
        std::string path;                  // the file ("" for an embedded bundle)
        uint64_t handle = 0;               // the caller's, never read here
        bool locked = false;               // it needs its own key, not given yet (R54)
        bool disabled = false;             // startup protection disabled it (R30)
    };

    // what the running player can use (R25)
    struct PlayerCapabilities {
        uint16_t contentMajor = 0;         // a bundle of this major mounts, whatever its minor
        std::string platform;              // "" checks no platform
        std::string shaderLanguage;        // "" checks no shader language
        std::vector<std::string> textureFamilies;   // the families the device loads
        std::vector<std::string> modules;           // the player's modules
        // whether a C++ script class is registered (null: none is)
        std::function<bool(const std::string&)> hasScriptClass;
    };

    struct PrivateModule {
        std::string key;                   // the module's or the script's pack key
        std::string reason;                // names the bundle, the newest copy and what differs
    };

    struct CandidateStatus {
        BundleStatus status = BundleStatus::Superseded;
        // why, naming the bundle and the fix (empty for an active bundle that keeps no
        // refused module)
        std::string reason;
        // needs_update by R22: the module, and the names the newest copy lacks (properties as
        // "name (kind)")
        std::string module;
        std::vector<std::string> missing;
        // its own copies (R21), sorted by key: what Bundles.list() shows
        std::vector<PrivateModule> privateModules;
    };

    // a served copy: the candidate (-1 none) and its entry in that candidate's manifest
    struct ServedFile {
        int bundle = -1;
        const BundleFile* file = nullptr;
        explicit operator bool() const { return bundle >= 0; }
    };

    struct ServedScene {
        int bundle = -1;
        const BundleScene* scene = nullptr;
    };

    struct ServedPrefab {
        int bundle = -1;
        const BundlePrefab* prefab = nullptr;
    };

    struct ServedStringTable {
        std::string_view name;
        int bundle = -1;
        const std::vector<std::string>* files = nullptr;
    };

    // R19 At Next Start: what one mount added to the running table
    struct NextStartMount {
        int candidate = -1;
        BundleStatus status = BundleStatus::Superseded;
        bool restartRequired = false;      // a single-copy break against the running table
        std::string reason;
        std::vector<std::string> addedPaths;            // sorted
        std::vector<uint32_t> addedScenes;              // sorted
        std::vector<std::string> addedPrefabs;          // GUIDs, sorted
        std::vector<std::string> addedStringTables;     // sorted
        // R42's code: "restart_required", else the status's name
        const char* code() const { return restartRequired ? "restart_required" : statusName(status); }
    };

    // R19 When Mounted: what changed between two tables of the same device. Changed means served
    // by a copy with another SHA-256; a copy of the same bytes from another bundle is no change.
    struct TableDiff {
        std::vector<std::string> changedLua;            // *.lua: hot reload these
        std::vector<std::string> changedFiles;          // the rest: read from the new copy next time
        std::vector<std::string> addedPaths;
        std::vector<std::string> removedPaths;
        // a bundle active in both tables whose view of a module now gives another copy: its
        // scripts reload that module in their view
        struct ViewChange {
            int bundle = -1;
            std::string key;
        };
        std::vector<ViewChange> changedViews;
        std::vector<uint32_t> addedScenes, replacedScenes;
        std::vector<std::string> addedPrefabs, replacedPrefabs;      // GUIDs
        std::vector<std::string> changedStringTables;                // namespaces now served by another copy
        bool settingsChanged = false;
        std::vector<int> becameActive, stoppedBeingActive;           // candidates, sorted
        // active bundles R22 would now refuse: they stay as they were for this session (their
        // reason says why), the new copies wait for the next start
        std::vector<int> keptRefused;
    };

    class JASPERENGINE_API BundleTable {
    public:
        // the table of a start (R15 to R18, R21, R22, R48, R54); nothing is allocated without
        // candidates (R34)
        static BundleTable build(std::vector<BundleCandidate> candidates, const PlayerCapabilities& capabilities);

        struct Rebuild;
        // R19 When Mounted: the table a start with these candidates would build, and what changed.
        // `candidates` begins with `current`'s, in their order (their flags may have changed: an
        // unlock), then the new ones. An active bundle that R22 would now refuse keeps its view
        // of the modules it would be refused on, for this session.
        static Rebuild rebuild(const BundleTable& current, std::vector<BundleCandidate> candidates,
                               const PlayerCapabilities& capabilities);
        // rebuild() with one more candidate (or with the same build of a candidate already
        // known, replacing it: an unlock)
        static Rebuild mountWhenMounted(const BundleTable& current, BundleCandidate candidate,
                                        const PlayerCapabilities& capabilities);
        // what changed from `before` to `after`, whose candidates begin with `before`'s
        static TableDiff diff(const BundleTable& before, const BundleTable& after);

        // R19 At Next Start: adds one bundle without changing anything the table serves; only its
        // new paths, scenes, prefabs and String Tables are added, and its Lua is checked against
        // the table as it stands. The same build of a candidate already known replaces it.
        NextStartMount mountAtNextStart(BundleCandidate candidate, const PlayerCapabilities& capabilities);

        bool empty() const { return candidateList.empty(); }
        const std::vector<BundleCandidate>& candidates() const { return candidateList; }
        const std::vector<CandidateStatus>& statuses() const { return statusList; }
        const BundleManifest& manifest(int bundle) const { return *candidateList[size_t(bundle)].manifest; }
        // the active candidate of a name, -1 none
        int activeOf(std::string_view name) const;

        // the copy every read of a pack key gets (R16)
        ServedFile find(std::string_view key) const;
        // the copy a script supplied by `bundle` gets when it requires `key`, or the copy its scene
        // instantiates as an attached script (R21)
        ServedFile resolveLua(int bundle, std::string_view key) const;
        // A Lua copy is identified by its source (R21), or by its stored bytes on old exports.
        std::string_view luaHash(std::string_view key, ServedFile copy) const;
        size_t servedCount() const { return served.size(); }
        // every served pack key, sorted
        std::vector<std::string_view> servedKeys() const;

        const std::vector<ServedScene>& scenes() const { return sceneList; }          // by id
        const std::vector<ServedPrefab>& prefabs() const { return prefabList; }       // by GUID
        const std::vector<ServedStringTable>& stringTables() const { return tableList; }   // by name
        const ServedScene* findScene(uint32_t id) const;
        const ServedPrefab* findPrefab(std::string_view guid) const;
        // the bundle whose settings apply (R18), -1 none, and the active base's start scene
        int settingsBundle() const { return settingsOwner; }
        int baseBundle() const { return baseOwner; }
        uint32_t startScene() const;

    private:
        struct Served {
            int bundle;
            const BundleFile* file;
        };
        struct ViewEntry {
            std::string_view key;
            int bundle;
        };

        std::vector<BundleCandidate> candidateList;
        std::vector<CandidateStatus> statusList;
        std::unordered_map<std::string_view, Served> served;
        // per candidate, the modules it does not take from `served`, sorted by key
        std::vector<std::vector<ViewEntry>> views;
        std::vector<ServedScene> sceneList;
        std::vector<ServedPrefab> prefabList;
        std::vector<ServedStringTable> tableList;
        int settingsOwner = -1;
        int baseOwner = -1;

        bool usable(int bundle, const PlayerCapabilities& capabilities);
        bool checkLua(int bundle, const std::vector<char>* keep, const BundleTable* previous,
                      std::vector<ViewEntry>& view, std::vector<int>* kept, int* supplier, CandidateStatus* supplierStatus);
        void accept(int bundle);
        void compute(const PlayerCapabilities& capabilities, const std::vector<char>* keep, const BundleTable* previous,
                     std::vector<int>* kept);
        void sortServed();
        ServedFile servedCopy(int bundle, std::string_view key) const;
    };

    struct BundleTable::Rebuild {
        BundleTable table;
        TableDiff diff;
        int candidate = -1;                // mountWhenMounted's candidate in table
    };

}
