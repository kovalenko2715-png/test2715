// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The files a Lua source names (docs/specs/content-bundles.md R4, R5, D7): its string literals,
// and the paths it builds in code as globs with `*` for each part known only at run time:
//
//   "Models/Hats/" .. name .. ".glb"            Models/Hats/*.glb
//   string.format("Audio/Music/%s.ogg", id)      Audio/Music/*.ogg   (also fmt:format, ("..."):format)
//   SFX .. "Coin.mp3", local SFX = "Audio/Sfx/"  Audio/Sfx/Coin.mp3  (fixed: SFX is a constant)
//   P.hats .. n, local P = { hats = "Hats/" }    Hats/*
//   DIR .. (big and "A.png" or "B.png")          DIR/A.png and DIR/B.png
//   require("games." .. id)                      games/*.lua         (module: from the Lua root)
//   'url("/ui/" .. n .. '.png")'                /ui/*.png           (a style's url(), unwrapped)
//
// A constant is a local never assigned after its declaration, a global assigned once in the
// file, or a field of such a local's table constructor that the file never assigns. Which built
// strings are paths: every literal character is one a path holds (no control character, none of
// `"<>|?*\:`, a scheme only as the `asset://` or `lua://` prefix), and either it starts with
// `asset://` or `lua://`, or it ends with a known asset or script extension after its last
// run-time part, or it has a literal folder name without spaces followed by `/` and more. So
// `"Score: " .. n`, `"%d / %d"` and `n .. "px"` are not paths. Not followed: values from function
// calls (other than string.format), parameters, loop variables, locals assigned after their
// declaration, tables passed around, and where a value flows into (a loading call names nothing).
//
// A built path with no literal folder and no literal file name besides its extension would match
// everything: it is `unresolved`, for W-BUNDLE-PATH-UNRESOLVED (R5), once per line and glob.
// Prefixes are kept as written ("/", "asset://", "lua://"): the caller resolves them as it
// resolves a literal (AssetStripping's addLiteral, TextReferences::assetRootTarget).

#include "bundle/LuaAst.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {

    struct LuaPathLiteral {
        std::string text;       // escapes decoded
        uint32_t line = 1;
    };

    struct LuaPathPattern {
        std::string glob;       // a fixed module path has no '*'
        uint32_t line = 1;      // of the expression's first token
        bool module = false;    // a require: a file from the Lua root, tried as luaModuleCandidates does
    };

    struct LuaPathScan {
        bool parsed = false;
        // every string literal, and every path built from constants only: the caller keeps the
        // ones that name an existing file (S98 REQ-9)
        std::vector<LuaPathLiteral> fixed;
        std::vector<LuaPathPattern> patterns;
        std::vector<LuaPathPattern> unresolved;
        std::vector<LuaDiagnostic> diagnostics;
    };

    // A source that does not parse names nothing, with a diagnostic
    LuaPathScan scanLuaPaths(const std::string& source);
    LuaPathScan scanLuaPaths(const LuaAstTree& tree);

}
