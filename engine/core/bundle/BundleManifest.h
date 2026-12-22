// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// bundle.json (docs/specs/content-bundles.md R9, R20, R21, R48, R54): what a bundle holds and what
// it needs, written by the export and read by the player before it mounts the bundle. The player
// compares these lists (BundleTable.h); it never parses Lua or scenes for them (D9).
//
// Pack keys are the keys of the bundle's pack, as a build uses them: "assets/Textures/x.png",
// "lua/shared/Economy.lua", "scenes/3.jscn", "prefabs/<guid>.jpfb", "assets/shaders/...".
//
// A Lua module is named everywhere in this file by the pack key of the file `require` loads for
// it in the bundle: `require("shared.Economy")` is "lua/shared/Economy.lua" (luaModulePackKey),
// or "lua/lua/shared/Economy.lua" when the bundle holds only that file (the loader's fallback,
// LuaBinding::moduleLoader). An attached script is named by its pack key too.

#include "Export.h"

#include "json.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::bundle {

    // the fields of player::GameScene
    struct BundleScene {
        uint32_t id = 0;
        std::string name;
        std::string file;                  // "scenes/<id>.jscn"
        std::vector<uint32_t> involved;
        std::vector<uint32_t> active;
        bool operator==(const BundleScene&) const = default;
    };

    struct BundlePrefab {
        std::string guid;                  // its identity (R12)
        std::string name;                  // its path without the extension
        std::string file;                  // its pack key
        bool operator==(const BundlePrefab&) const = default;
    };

    // one file of the pack (R9, R49)
    struct BundleFile {
        uint64_t storedSize = 0;           // bytes in the pack (the download)
        uint64_t size = 0;                 // bytes once unpacked (what the game reads)
        std::string method = "store";      // "store" or "zstd"
        std::string sha256;                // of the stored bytes, lowercase hex
        bool operator==(const BundleFile&) const = default;
    };

    // a property an attached script declares, or one a scene sets on it: its name and the kind
    // the editor's script property parser gives it ("number", "string", "entity", ...), compared
    // as text
    struct ScriptProperty {
        std::string name;
        std::string kind;
        bool operator==(const ScriptProperty&) const = default;
    };

    // what the export's analyser recorded of one Lua file (R20)
    struct LuaFile {
        // for each module the file requires (its pack key), the names it reads from it; a module
        // required with no name read is listed with none
        std::map<std::string, std::vector<std::string>> uses;
        // the names the returned table defines, or open when the analyser cannot follow it (open
        // never breaks anything)
        bool exportsOpen = true;
        std::vector<std::string> exports;
        int compat = 0;                    // ---@compat <n>
        bool singleCopy = false;           // ---@single_copy
        // SHA-256 of the source the export analysed ("" before it was recorded): copies of one
        // source are one module (R21), whatever each pack stores of it (raw in a build, compressed
        // or encrypted in a .jbundle)
        std::string sha256;
        // the properties the file declares as an attachable script (empty when it declares none)
        std::vector<ScriptProperty> properties;
        bool operator==(const LuaFile&) const = default;
    };

    // whose key encrypts the bundle (R54)
    enum class BundleKey : uint8_t { Project, Own };

    enum class ManifestRead : uint8_t {
        Ok,
        Malformed,                         // not a bundle manifest: the bundle is corrupt
        NewerSchema,                       // a newer schema major: needs_app_update (R46)
    };

    struct JASPERENGINE_API BundleManifest {
        // a reader refuses a newer major and reads a newer minor, ignoring the keys it does not know
        static constexpr int SCHEMA_MAJOR = 1;
        static constexpr int SCHEMA_MINOR = 0;

        std::string name;
        uint64_t buildStamp = 0;           // R10: the export's UTC seconds
        std::string version;               // the project's display version
        std::string platform;              // the export target ("linux", "android", "web", ...)
        std::string shaderLanguage;        // the shader language of its .sdat files ("" none)
        std::vector<std::string> textureFamilies;   // the cooked texture families it holds ("" none)
        uint16_t contentMajor = 0;         // the content format its files need
        uint16_t contentMinor = 0;
        std::vector<std::string> modules;          // the player modules its content needs
        std::vector<std::string> scriptClasses;    // the C++ script classes its scenes use
        std::vector<BundleScene> scenes;
        std::vector<BundlePrefab> prefabs;
        std::map<std::string, std::string> data;   // the bundle's Data rows (R1)
        // the project settings the build writes to game.json minus the scene and prefab lists and
        // the start scene; opaque here (null: none)
        nlohmann::json settings;
        uint32_t startScene = 0;           // base only (0: none)
        BundleKey key = BundleKey::Project;
        std::map<std::string, BundleFile> files;                       // by pack key
        // the String Table namespaces it holds, each with the pack keys of its files (R48)
        std::map<std::string, std::vector<std::string>> stringTables;
        std::map<std::string, LuaFile> lua;                            // by pack key, every Lua file
        // the properties its cooked scenes set on each attached script (script pack key -> what
        // any of its scenes sets, each name and kind once)
        std::map<std::string, std::vector<ScriptProperty>> scriptProperties;

        nlohmann::json toJson() const;
        static ManifestRead fromJson(const nlohmann::json& json, BundleManifest& out, std::string& error);
        static ManifestRead parse(std::string_view text, BundleManifest& out, std::string& error);
    };

    // R1: lowercase letters, digits, '-' and '_', not empty
    JASPERENGINE_API bool isValidBundleName(std::string_view name);

    // the pack key of a module as `require` names it: "shared.Economy" -> "lua/shared/Economy.lua"
    JASPERENGINE_API std::string luaModulePackKey(std::string_view requireName);

}
