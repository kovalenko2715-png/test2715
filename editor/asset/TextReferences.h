// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// References inside source text: HTML `href`/`src`, CSS `@import` and `url()`, Lua
// `require`, shader `#include`. The dependency index keeps them as path edges; renaming
// their target does not rewrite them (S04 R14), the editor lists the ones that break.

#pragma once

#include "asset/DepEdge.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::editor {

    struct TextReference {
        std::string target;     // as written (without query or fragment)
        uint32_t line = 1;      // 1-based
        DepEdgeKind kind = DepEdgeKind::Other;
    };

    // A Lua string built with `..`: each operand's text when the file fixes it (a literal, or a
    // local assigned a literal once in the file), nullopt when it is known only at runtime
    struct LuaConcatenation {
        std::vector<std::optional<std::string>> parts;
        uint32_t line = 1;      // 1-based, of its first operand
        // the calls it is an argument of, by the name before "(" ("Texture", "loadSound",
        // "DataAsset.load"), directly or
        // through a local assigned it once
        std::vector<std::string> callees;
    };

    class TextReferences {
    public:
        static std::vector<TextReference> scanHtml(const std::string& text);
        static std::vector<TextReference> scanCss(const std::string& text);
        static std::vector<TextReference> scanLua(const std::string& text);
        static std::vector<TextReference> scanShader(const std::string& text);
        // Every string literal of a Lua source ("..", '..', [[..]], [=[..]=]) or a C++ / JSON one
        // ("..", '..'), comments skipped, escapes left as written: what Referenced Only keeps when a
        // literal names a file (S98 REQ-9)
        static std::vector<std::string> scanStringLiterals(const std::string& text, bool lua);
        // Every `a .. b ..` chain of a Lua source that has a string literal in it
        static std::vector<LuaConcatenation> scanLuaConcatenations(const std::string& text);

        // A target that names a file of the project: not a URL, data URI, anchor or absolute path
        static bool isLocalTarget(const std::string& target);
        // "/ui/a.png" or "asset://ui/a.png" -> "ui/a.png" (relative to the assets directory), else ""
        static std::string assetRootTarget(const std::string& target);
        // What the HTML UI reads from the project: a local target or one from the assets root
        static bool isUiTarget(const std::string& target);
        // "a.b.c" -> "a/b/c.lua"
        static std::string luaModulePath(const std::string& module);
    };

}
