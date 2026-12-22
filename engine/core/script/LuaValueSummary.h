// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef LUAVALUESUMMARY_H
#define LUAVALUESUMMARY_H

// A Lua value as a short line of text for the events log and breakpoint snapshots
// (docs/specs/script-debugging.md R12, R25): numbers, booleans, nil, strings (quoted, cut), the
// engine's vectors with their components, a script instance as `Class (Name #id)`, a table as its
// entries (`depth` levels, at most `maxEntries` each, then `{n}`), other userdata by type, a function
// by where it was defined. It never calls a metamethod (Lua is built as C: an error raised there
// would jump over the caller's C++ frames), so it is safe inside a hook and around a dispatch.

#include "Export.h"

#include <cstddef>
#include <cstdint>
#include <string>

typedef struct lua_State lua_State;

namespace jasperengine::LuaValueSummary {

    struct Limits {
        size_t maxString = 24;     // bytes of a string shown
        int depth = 0;             // table levels expanded (0: a table is `{n}`)
        size_t maxEntries = 8;     // entries shown of an expanded table
    };

    JASPERENGINE_API std::string describe(lua_State* L, int index, const Limits& limits = Limits());

    // `Class (Name #id)` when the value at `index` is a script instance (a table with the engine's
    // scene and entity fields), else ""; scene and entity get its GameObject when not null. A
    // released instance is `Class (released #id)`: its scene is never read (it may be deleted)
    JASPERENGINE_API std::string instanceName(lua_State* L, int index, void** scene = nullptr, int64_t* entity = nullptr);

}

#endif // LUAVALUESUMMARY_H
