// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Content bundles (docs/specs/content-bundles.md R1, R2, R45, R54): a bundle is a name, scenes and
// everything they use, one committed file each in EditorSettings/Bundles/<name>.bundle. The
// `base` bundle is implicit (never a file): the start scene, the loading scene and every scene of
// Scenes In Build no bundle names. BundleRegistry answers which bundle a scene is in and what
// stops a bundle from exporting; every surface (Build Settings, edit_bundle, the export) asks it.

#include "io/AtomicFile.h"
#include "util/YamlValue.h"

#include "yaml-cpp/yaml.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor {

    class Project;

    struct BundleScene {
        std::string guid;
        std::string path;   // project-relative, a hint rewritten on save

        bool operator==(const BundleScene& other) const { return guid == other.guid && path == other.path; }
    };

    // Build Settings > Bundles > Key (R54): Project opens with the project's content key; Own
    // gets a key of its own at export, which the game's server gives the player
    enum class BundleKey { Project, Own };

    struct BundleDefinition {
        static constexpr int FORMAT_VERSION = 1;
        static constexpr const char* BASE = "base";

        std::string name;                                        // the file stem
        std::vector<BundleScene> scenes;
        std::vector<std::string> extraPaths;                     // project-relative globs (util/BuildGlob.h)
        bool includeInBuild = false;
        std::vector<std::pair<std::string, std::string>> data;   // key -> value, in order
        BundleKey key = BundleKey::Project;
        YamlValue unknown;                                       // the keys this version does not know, kept verbatim on save
    };

    struct BundleFile {
        static constexpr const char* EXTENSION = ".bundle";

        // <project>/EditorSettings/Bundles
        static std::filesystem::path directory(const std::filesystem::path& projectPath);
        static std::filesystem::path pathOf(const std::filesystem::path& projectPath, const std::string& name);

        // false with `error` for a file this editor cannot use; `newer` (when given) is set for a
        // file of a newer formatVersion, which is refused with "made by a newer editor"
        static bool read(const std::filesystem::path& file, BundleDefinition& out, std::string& error, bool* newer = nullptr);
        static bool parse(const std::string& text, BundleDefinition& out, std::string& error, bool* newer = nullptr);
        static std::string encode(const BundleDefinition& bundle);
        static io::WriteResult write(const std::filesystem::path& file, const BundleDefinition& bundle);

        // 1-64 lowercase letters, digits, '-' and '_' (the bundle's identity on the device), not "base"
        static bool isValidName(const std::string& name, std::string* why = nullptr);
    };

    // A bundle as the project lists it: readable, read-only (a newer editor's), or unreadable
    struct BundleEntry {
        std::string name;
        std::filesystem::path file;
        bool readable = false;
        bool newer = false;
        std::string error;
        BundleDefinition definition;
    };

    namespace bundles {
        const char* keyName(BundleKey key);                         // "project", "own"
        bool parseKey(const std::string& name, BundleKey& out);

        // Every *.bundle of the project, sorted by name (one directory listing)
        std::vector<BundleEntry> list(const std::filesystem::path& projectPath);
        // By name, compared without case (a case-insensitive disk holds one file for both); null when none
        const BundleEntry* find(const std::vector<BundleEntry>& entries, const std::string& name);
        // One bundle an edit or an export can use: false with the reason (unknown, unreadable, newer)
        bool load(const std::filesystem::path& projectPath, const std::string& name, BundleDefinition& out, std::string& error);

        // Bumped by every change the editor makes to a bundle file, and by an external change
        // view() sees
        uint64_t revision();
        void touch();
        // The editor's list (main thread): read again when revision() moves, and the folder's file
        // stamps looked at once a second at most, so a checkout's change shows
        const std::vector<BundleEntry>& view(const std::filesystem::path& projectPath);
    }

    // One reason a bundle cannot export, naming its fix
    struct BundleFinding {
        enum class Kind {
            Unreadable,        // the file cannot be read
            Name,              // not a valid bundle name
            Reserved,          // named base
            Duplicate,         // two bundles of one name
            NoScenes,          // a bundle is one or more scenes
            SceneMissing,      // a scene no longer in the project
            SceneNotInBuild,   // a scene not in Scenes In Build
            SceneTwice,        // a scene in two bundles (or twice in one)
            StartScene,        // the start scene outside base
            LoadingScene,      // the loading scene outside base
            ExtraPath,         // an invalid Extra Paths glob
            Data,              // an empty or repeated Data key
            KeyBase            // Key Own on base
        };
        std::string bundle;
        Kind kind = Kind::Name;
        std::string message;
    };

    // What the project's bundles answer (R1, R2), from the project's Scenes In Build, start and
    // loading scenes and the bundle definitions. Scenes are named by GUID; a path is a hint.
    class BundleRegistry {
    public:
        // The project's bundles as the editor sees them now (bundles::view)
        explicit BundleRegistry(const Project& project);
        // A set of definitions: what an edit would leave (a check before it is written)
        BundleRegistry(const Project& project, std::vector<BundleEntry> entries);

        const std::vector<BundleEntry>& entries() const { return list; }
        // "base" first, then each bundle file's name in order
        std::vector<std::string> names() const;
        // The bundle a scene (GUID) belongs to: the first bundle naming it, else "base"
        std::string bundleOfScene(const std::string& sceneGuid) const;
        // base's scenes (GUIDs): the start scene, the loading scene, then every Scenes In Build scene
        // no bundle names, in Scenes In Build order
        std::vector<std::string> baseScenes() const;
        // A bundle's scenes (GUIDs) as its file lists them; base's for "base"; empty for an unknown name
        std::vector<std::string> scenesOf(const std::string& bundle) const;
        // The scene's project-relative path now (its GUID resolved; the hint when it is gone)
        std::string scenePath(const BundleScene& scene) const;

        // Every finding, base's and each bundle's; empty when every bundle can export
        std::vector<BundleFinding> validate() const;
        // Those of one bundle
        std::vector<BundleFinding> validate(const std::string& bundle) const;

    private:
        const Project& project;
        std::vector<BundleEntry> list;
        std::string startGuid;
        std::string loadingGuid;
        std::vector<std::string> inBuild;   // Scenes In Build GUIDs, in order

        void readProject();
    };

}
