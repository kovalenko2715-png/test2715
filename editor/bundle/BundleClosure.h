// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What each content bundle holds (docs/specs/content-bundles.md R2 to R6, R13, R14, R48): the
// closure of its scenes and Extra Paths over the S04 dependency index, the Lua `require` chains,
// the string literals that name files (S98's rule) and the path patterns of the Lua analyser, to a
// fixed point; with the prefabs, String Tables, shader variants and script properties that follow.
//
// - Every bundle is self-contained (R3): a file it reaches is in it whatever other bundle holds it
//   too, and each file says which others do ("also in").
// - `base` is implicit: the start and loading scenes, every scene of the build no bundle names (a
//   child scene of a bundle's scene comes with that bundle), main.lua, the standalone prefabs, Always Include and what project.yaml names. The files the
//   project settings name by path (the input actions, the audio mixer) are in every bundle (R9).
// - Files no bundle reaches go to `base` under Ship All; under Referenced Only they ship nowhere,
//   except the types Referenced Only never strips (Lua, data, shaders...), which stay in `base` as
//   they ship today. Exclude From Build and a Build Profile's exclusions win everywhere.
// - A build with no bundle defined does not call this (R7): nothing here changes what such a build
//   writes.
// - The result is sorted and does not depend on the order of the inputs or of the file system.
// - Main thread (the dependency index's overlay of unsaved documents, the project's scenes). The
//   shader keys are the scenes' as collectBuildShaderKeys knows them: refresh the closed scenes'
//   keys first (refreshClosedSceneShaderKeys) when they must be current.
// - Cost: one read of each text file reached, shared by every bundle, and hash lookups; no file
//   system walk (files are the asset database's). Without the shader keys it is fast enough to
//   run whenever the Bundles panel shows, without a cache (BundleClosureSyntheticTest).

#include "Project.h"
#include "asset/AssetRef.h"
#include "shader/ShaderBuildTypes.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class BuildContentFilter;

    // What a Lua file names as paths (R5), as the Lua analyser reads it
    struct LuaNamedPattern {
        std::string pattern;    // '*' for each part known only at run time: "Models/Hats/*.glb"
        uint32_t line = 1;      // 1-based

        bool operator==(const LuaNamedPattern&) const = default;
    };
    struct LuaPaths {
        std::vector<std::string> literals;          // fixed strings: a file is held when one names it
        std::vector<LuaNamedPattern> patterns;       // every existing file a pattern matches is held
        std::vector<LuaNamedPattern> unresolved;     // a path built in code no pattern bounds (W-BUNDLE-PATH-UNRESOLVED)
    };
    using LuaPathProvider = std::function<LuaPaths(const std::string& luaSource)>;
    // Built on TextReferences: every string literal, every `..` chain with its fixed parts joined
    // (a chain with a part known only at run time is a pattern when it reads as a path: it has a
    // '/' or ends with an extension). The Lua analyser replaces it.
    LuaPaths defaultLuaPaths(const std::string& luaSource);

    struct BundleSpec {
        std::string name;
        std::vector<uint32_t> scenes;           // project scene ids (SceneProject::id)
        std::vector<std::string> extraPaths;    // globs relative to the project (buildglob)
    };

    struct BundleClosureInput {
        std::vector<BundleSpec> bundles;        // the project's bundles, `base` not among them
        // the scenes the build ships: absent, Scenes In Build; a Build Profile's Scene List with the
        // scenes those involve. A bundle scene outside it is left out of the bundle (leftOutScenes).
        std::optional<std::vector<uint32_t>> buildScenes;
        std::optional<uint32_t> startScene;     // absent: the project's
        std::optional<uint32_t> loadingScene;   // absent: the project's (0: none)
        std::optional<AssetStrippingSettings> stripping;   // absent: the project's
        const BuildContentFilter* contentFilter = nullptr; // a Build Profile's exclusions
        // a scene's String Tables (Scene Settings, R48); empty: no scene lists any
        std::function<std::vector<AssetRef>(uint32_t sceneId)> sceneStringTables;
        LuaPathProvider luaPaths;               // empty: defaultLuaPaths
        // false: shaderKeys stay empty. The scenes' keys (collectBuildShaderKeys) cost about a second
        // with a scene open, more than the rest of the closure; the Bundles panel shows none, an
        // export needs them
        bool shaderKeys = true;
    };

    // Why a file is in a bundle: Reachability's vocabulary (a DepEdgeKind name, "root") and the
    // BundleReasonKind names below
    struct BundleReason {
        std::string via;        // the project-relative file that names it; "" for a root
        std::string field;      // the field locator, the literal, the glob or the pattern
        std::string kind;
        std::string object;     // the GameObject holding the field ("Root/Lamp")
        uint32_t line = 0;      // in `via`, for text references

        bool operator==(const BundleReason&) const = default;
    };
    namespace BundleReasonKind {
        inline constexpr const char* Root = "root";                     // field: "scene", "main.lua"
        inline constexpr const char* ExtraPath = "extra_path";          // field: the glob
        inline constexpr const char* AlwaysInclude = "always_include";  // field: the glob
        inline constexpr const char* ProjectSetting = "project_setting";// field: "input_actions", "audio_mixer"
        inline constexpr const char* Literal = "literal";               // field: the literal
        inline constexpr const char* Pattern = "pattern";               // field: the pattern
        inline constexpr const char* BitmapFont = "bitmap_font";
        inline constexpr const char* StringTable = "string_table";      // field: the key, or "stringTables"
        inline constexpr const char* ShipAll = "ship_all";              // no bundle reaches it, Ship All
        inline constexpr const char* NotStrippable = "not_strippable";  // no bundle reaches it, never stripped
    }

    struct BundleContentFile {
        std::string path;                       // project-relative
        BundleReason reason;                    // the first that reached it
        std::vector<std::string> alsoIn;        // the other bundles that hold it, `base` first

        bool operator==(const BundleContentFile&) const = default;
    };

    struct BundlePrefab {
        std::string guid;
        std::string path;                       // project-relative

        bool operator==(const BundlePrefab&) const = default;
    };

    // An attached Lua script and the properties the bundle's scenes and prefabs set on it (R21)
    struct BundleScriptProperty {
        std::string name;
        std::string kind;                       // the scene file's type name ("Float", "Prefab")

        bool operator==(const BundleScriptProperty&) const = default;
    };
    struct BundleScript {
        std::string path;                       // project-relative
        std::vector<BundleScriptProperty> properties;   // by name

        bool operator==(const BundleScript&) const = default;
    };

    struct BundleStringTable {
        std::string ns;
        std::string path;                       // the owner (.stringtable or .dialogue), project-relative
        std::vector<std::string> translations;  // project-relative
        BundleReason reason;

        bool operator==(const BundleStringTable&) const = default;
    };

    struct BundleDiagnostic {
        std::string code;                       // W-BUNDLE-PATH-UNRESOLVED, E-BUNDLE-...
        std::string message;                    // names the cause and the fix
        std::string file;                       // project-relative, when one is at fault
        uint32_t line = 0;

        bool operator==(const BundleDiagnostic&) const = default;
    };

    struct BundleContents {
        std::string name;
        std::vector<uint32_t> scenes;           // the scenes it names (base: its own), by id
        std::vector<uint32_t> involvedScenes;   // those and their child scenes, each stack in order
        std::vector<uint32_t> leftOutScenes;    // named, but not in the build's scenes (a profile's list)
        std::vector<BundlePrefab> prefabs;      // by path
        std::vector<BundleContentFile> files;   // by path
        std::vector<std::string> luaFiles;      // by path
        std::vector<BundleScript> scripts;      // by path
        std::vector<BundleStringTable> stringTables;    // by namespace
        std::set<ShaderKey> shaderKeys;
        std::vector<BundleDiagnostic> warnings;
        std::vector<BundleDiagnostic> errors;

        const BundleContentFile* findFile(const std::string& path) const;
        bool operator==(const BundleContents&) const = default;
    };

    struct BundleClosure {
        static constexpr const char* BASE = "base";

        std::vector<BundleContents> bundles;    // `base` first, then by name
        // the inputs' own faults (a reserved or repeated name): no bundle can carry them
        std::vector<BundleDiagnostic> errors;

        const BundleContents* find(const std::string& name) const;
        bool hasErrors() const;
        bool operator==(const BundleClosure&) const = default;
    };

    BundleClosure computeBundleClosure(Project& project, const BundleClosureInput& input);

}
