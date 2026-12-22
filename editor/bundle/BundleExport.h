// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Exporting content bundles (docs/specs/content-bundles.md R8 to R14, R27, R48, R49, R65) and the
// bundles a player build ships (R11). The cook itself is the prebuilt build's, restricted
// (Exporter::cookContent with a BundleCook: AssetStrippingPlan::restrictTo, the shipped scenes,
// the cooked prefabs, the String Tables, the shader keys); this header holds what is not a stage
// of it: what each cook is restricted to, the manifest (R9) built from a cooked folder, what is read
// in ranges (R49), the catalog file (R65), the file names, the stamp (R10), the export report
// (R13) and what the Bundles panel and get_build_info show (describeBundles).

#include "ShippingTypes.h"
#include "bundle/BundleCatalog.h"
#include "bundle/BundleClosure.h"
#include "bundle/BundleDefinition.h"
#include "bundle/BundleKeys.h"
#include "bundle/BundleManifest.h"
#include "bundle/BundlePackWriter.h"
#include "player/PlayerConfig.h"

#include "json.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor {

    class BuildContentFilter;

    // What one cook ships: one bundle (an export, or the file list of a bundle a player build
    // embeds), or the union of the bundles a player build ships
    struct BundleCook {
        std::vector<std::string> names;         // base first, then by name
        bool base = false;                      // base is among them: the warm-up list and the project's shader additions
        bool bundleOnly = true;                 // the bundle's content alone: no licences, no tests, no game.json
        std::set<uint32_t> scenes;              // the scenes and the child scenes they involve
        std::set<std::string> files;            // project-relative
        std::set<std::string> prefabGuids;
        std::set<std::string> prefabFiles;      // their files, project-relative
        std::set<std::string> stringTables;     // namespaces (R48)

        // "bundle 'base'", "bundles 'base', 'bonus'"
        std::string label() const;
    };

    // The bundle definitions, the closure and the registry an export or a build works from (made
    // on the main thread: the closure reads the dependency index and the project's scenes)
    struct BundlePlan {
        std::vector<BundleEntry> entries;
        BundleClosure closure;
        // the findings of each bundle's definition that stop it exporting (BundleRegistry::validate)
        std::map<std::string, std::vector<std::string>> findings;

        const BundleEntry* entry(const std::string& name) const;
        // every error that stops `name` exporting, each naming its fix (the registry's, then the closure's)
        std::vector<std::string> errorsOf(const std::string& name) const;
        bool includeInBuild(const std::string& name) const;
    };

    // The parts of a bundle manifest a cook gives (R9, R20, R21, R48); the files come from the pack
    // writer (an export) or from the shipped files (a player build)
    struct BundleManifestSource {
        std::string name;
        uint64_t stamp = 0;
        std::string platform;
        std::string shaderLanguage;
        std::vector<std::string> textureFamilies;
        std::string contentFormat;              // "1.15"
        std::vector<std::string> modules;
        std::vector<std::string> scriptClasses;
        // the game.json a build of the bundle's scenes writes: its scenes, prefabs and settings
        player::PlayerConfig game;
        bool base = false;
        std::vector<std::pair<std::string, std::string>> data;
        bool ownKey = false;
        std::map<std::string, std::vector<std::string>> stringTables;                     // namespace -> pack keys
        std::map<std::string, std::string> luaSources;                                    // pack key -> source
        std::map<std::string, std::vector<jasperengine::bundle::ScriptProperty>> declared;        // attached script -> what it declares
        std::map<std::string, std::vector<jasperengine::bundle::ScriptProperty>> sceneProperties; // attached script -> what the scenes set
        std::map<std::string, jasperengine::bundle::BundleFile> files;                    // by pack key, bundle.json not among them
    };

    // One bundle cooked alone (Exporter::cookBundle): its folder, by pack key, and its manifest's
    // parts but the files
    struct CookedBundle {
        BundleManifestSource manifest;
        std::filesystem::path contentDir;
        // the assets-relative clips held in memory (not read in ranges, R49)
        std::set<std::string> heldInMemory;
        // why each source file is in it, and which other bundles hold it (the export report, R13)
        std::vector<BundleContentFile> sources;
        std::vector<BundleDiagnostic> warnings;
    };

    // One bundle of the Bundles panel and get_build_info (sizes are the source files': estimates
    // of what the export cooks)
    struct BundleDescriptionFile {
        std::string path;                       // project-relative
        std::string reason;                     // the kind, then where from ("literal in shared/Cosmetics.lua:120")
        std::vector<std::string> alsoIn;
        uint64_t bytes = 0;
    };
    struct BundleDescription {
        std::string name;
        std::string file;                       // the export's file name for the platform
        std::vector<std::string> scenes;        // project-relative scene files
        bool includeInBuild = false;            // base: always
        std::string key;                        // "project", "own"
        size_t fileCount = 0;
        uint64_t bytes = 0;
        uint64_t alsoInBytes = 0;
        std::vector<BundleDescriptionFile> files;
        std::vector<BundleDiagnostic> warnings;
        std::vector<std::string> errors;
    };

    namespace bundles {

        // "<name>-<platform>[-<backend>].jbundle" (R8): the backend only where the platform has several
        std::string bundleFileName(const std::string& name, BuildPlatform platform, const std::string& backend);
        // the backend part of a bundle's or a catalog's name ("" where the platform has one backend)
        std::string backendSuffix(BuildPlatform platform, const std::string& backend);
        // R10: `requested`, else SOURCE_DATE_EPOCH, else the UTC seconds now
        uint64_t exportStamp(uint64_t requested);

        // What a Lua source names as paths, for the closure: the Lua analyser's literals, patterns
        // (a require's from the Lua root, as the loader tries them) and unresolved places
        LuaPaths luaPathsOf(const std::string& luaSource);
        // The closure's input for the project's bundles (main thread). `profileScenes`: a Build
        // Profile's Scene List as scene ids (absent: Scenes In Build)
        BundleClosureInput closureInput(Project& project, const std::vector<BundleEntry>& entries, const BuildContentFilter* filter,
                                        const std::optional<std::vector<uint32_t>>& profileScenes);
        // definitions, closure and findings (main thread)
        BundlePlan plan(Project& project, const BuildContentFilter* filter, const std::optional<std::vector<uint32_t>>& profileScenes);
        // what a cook of `names` ships
        BundleCook cookOf(const BundlePlan& plan, const std::vector<std::string>& names, bool bundleOnly);

        // R49: a video, or a sound a player may stream (any load type but Decompress On Load and
        // Compressed In Memory), is stored as it is so it can be read from any position.
        // `heldInMemory`: the assets-relative clips whose import settings hold them in memory
        bool readInRanges(const std::string& packKey, const std::set<std::string>& heldInMemory);
        // every regular file below a cooked content folder, by pack key, in path order
        std::vector<BundlePackInput> packInputs(const std::filesystem::path& contentDir, const std::set<std::string>& heldInMemory);

        // R9: game.json's fields but the scene and prefab lists and the start scene
        nlohmann::json settingsCopy(const player::PlayerConfig& game);
        // the manifest, with the Lua analyser's lists of every Lua file (R20, R21)
        jasperengine::bundle::BundleManifest buildManifest(const BundleManifestSource& source);
        // the pack key a module's require loads in a bundle holding `luaKeys` (R9's naming)
        std::string modulePackKey(const std::string& module, const std::map<std::string, std::string>& luaKeys);

        // R65: the catalog file at `file` with `entry` merged in, signed with `key` and, with
        // `contentKey` (Protect Content), encrypted with it (a file that is not a catalog the
        // project's keys verify and the key opens is replaced, and `warning` says so)
        bool updateCatalog(const std::filesystem::path& file, const jasperengine::bundle::BundleCatalog& target,
                           const jasperengine::bundle::CatalogEntry& entry, const BundleSigningKey& key,
                           const std::vector<jasperengine::bundle::Ed25519PublicKey>& publicKeys, const jasperengine::bundle::CipherKey* contentKey,
                           std::string& warning, std::string& error);
        // a catalog's file bytes, signed, and encrypted with `contentKey` when given (its nonce derived
        // from the key and the catalog, so the same catalog gives the same bytes)
        std::vector<uint8_t> encodeSignedCatalog(const jasperengine::bundle::BundleCatalog& catalog, const BundleSigningKey& key,
                                                 const jasperengine::bundle::CipherKey* contentKey = nullptr);

        // bundles/index.json of a player build (R11, R27)
        nlohmann::json embeddedIndex(uint64_t stamp, const std::vector<std::string>& names,
                                     const std::vector<jasperengine::bundle::Ed25519PublicKey>& publicKeys);

        // R9, R25: the C++ script classes the GameObjects of a prefab (or scene) file carry, added to
        // `out`; an unreadable file adds none
        void cppScriptClassesOf(const std::filesystem::path& file, std::set<std::string>& out);

        // The Bundles panel's and get_build_info's view of every bundle, base first (main thread:
        // runs the closure)
        std::vector<BundleDescription> describeBundles(Project& project, BuildPlatform platform);

    }

}
