// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What a Lua file uses from the modules it requires and what it defines for the files that
// require it (docs/specs/content-bundles.md R20, D4, D9): read at export from the source and
// written into the bundle manifest, where a device compares the lists without parsing anything.
//
// The analyser never guesses (R20): a module value it cannot follow adds no use (it is listed in
// `unfollowed`), and a returned table it cannot follow makes the exports open, which can never
// cause a break. Not detected (R23): methods called on objects, names built in code, a renamed
// callback of an attached script, a function that kept its name and changed its behaviour.

#include "bundle/LuaAst.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine {
    struct ScriptProperty;
}

namespace jasperengine::editor {

    // the names a file reads from one module it requires with a literal name
    struct LuaModuleUse {
        std::string module;                 // as written: "shared.Economy"
        std::string path;                   // where the loader looks first, from the Lua root: "shared/Economy.lua"
        uint32_t line = 1;                  // of its first require
        std::vector<std::string> names;     // sorted, unique; empty when the file only requires it
    };

    // a place the analyser does not follow: names read through it are not in the uses
    struct LuaUnfollowed {
        uint32_t line = 1;
        std::string what;
    };

    struct LuaApiScan {
        bool parsed = false;
        std::vector<LuaModuleUse> uses;             // sorted by module
        std::vector<uint32_t> dynamicRequires;      // lines of a require of a computed name (scanLuaPaths gives their patterns)
        std::vector<LuaUnfollowed> unfollowed;
        bool exportsOpen = true;
        std::string openReason;                     // why, when open
        std::vector<std::string> exports;           // sorted, unique; empty when open
        int compat = 0;                             // `---@compat <n>`, 0 without one
        bool singleCopy = false;                    // `---@single_copy`
        std::vector<LuaDiagnostic> diagnostics;     // a source that does not parse, a malformed annotation
    };

    // A file that does not parse uses nothing and has open exports; its annotations are read
    // all the same, up to where the source stops lexing.
    LuaApiScan scanLuaApi(const std::string& source);
    LuaApiScan scanLuaApi(const LuaAstTree& tree);

    // "a.b" -> {"a/b.lua", "lua/a/b.lua"}: the files LuaBinding::moduleLoader tries, in order, from
    // the Lua root
    std::vector<std::string> luaModuleCandidates(const std::string& module);

    // What an attached script declares, for R21's check of the properties a scene sets on it
    struct DeclaredScriptProperty {
        std::string name;
        std::string kind;
    };

    // A property's kind as a stable string: its stored type name ("Float", "Vector3"), a list's
    // with its element type ("List:Float"), an asset's with its asset type ("Asset:texture",
    // "List:Asset:texture"). The same function gives the kind of a property a cooked scene sets.
    std::string scriptPropertyKind(const ScriptProperty& property);
    // From the properties the editor's parsers read (ProjectUtils::readLuaScriptProperties for a
    // Lua script, ScriptParser::parseScriptProperties for a C++ one), in their order
    std::vector<DeclaredScriptProperty> declaredScriptProperties(const std::vector<ScriptProperty>& properties);

}
