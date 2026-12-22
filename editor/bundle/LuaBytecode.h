// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Lua shipped as bytecode (docs/specs/content-bundles.md R55, D29): the export compiles each Lua
// file of a protected build with the player's Lua (engine/libs/lua, the same 5.4.7 the editor
// links) and ships the chunk instead of the source. The analyses and the ---@ annotations are
// read from the source before this runs.
//
// Bytecode across targets. Lua 5.4's header records sizeof(Instruction), sizeof(lua_Integer),
// sizeof(lua_Number), then LUAC_INT (0x5678) and LUAC_NUM (370.5) in the writer's byte order
// and float format, and lundump.c refuses a chunk whose header differs from the reader's. What
// each target's build gives (luaconf.h, engine/libs/lua/CMakeLists.txt, engine/CMakeLists.txt):
//   - Instruction is l_uint32, a 4-byte unsigned int on every target (llimits.h, LUAI_IS32INT).
//   - lua_Number is double everywhere (LUA_FLOAT_DEFAULT).
//   - lua_Integer is long long (8 bytes) everywhere (LUA_INT_DEFAULT): LUA_C89_NUMBERS, which
//     made it a `long` (4 bytes on the 32-bit Android ABIs) under Android's -DLUA_USE_C89, is
//     always off (engine/libs/lua/PATCHES.md 5); wasm32, armeabi-v7a and x86 have a 64-bit long long.
//     A static_assert in engine/core/script/LuaBinding.cpp fails the build of a target where
//     lua_Integer or lua_Number is not 8 bytes.
//   - Every target is little-endian with IEEE 754 doubles (x86, x86_64, ARM, wasm32).
// So one compile on a 64-bit little-endian host serves every target and every Android ABI.

#include "ShippingTypes.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::editor::lua_bytecode {

    enum class DebugInfo {
        // no comments, no names of locals or upvalues; the chunk name and line numbers stay, so
        // errors and tracebacks read "path:line:" (the default, D29)
        KeepLineNumbers,
        // Strip Lua Line Numbers: no debug information at all; errors name no path or line
        StripAll
    };

    // Compiles `source` as chunk `chunkName` (lua_reload::chunkName(path), "@<path>", the name the
    // runtime gives the file's source today, so messages read the same) into `out` (replaced).
    // A private Lua state with no libraries compiles it; nothing runs. The same source, name and
    // mode always give the same bytes. On a syntax error returns false and `error` holds Lua's
    // message ("path:line: ..."); a binary chunk as `source` is refused.
    bool compile(std::string_view source, const std::string& chunkName, DebugInfo mode, std::vector<uint8_t>& out,
                 std::string& error);

    // A binary chunk (Lua's signature, ESC "Lua") rather than source text
    bool isBinaryChunk(std::string_view bytes);

    // The number layout a bytecode header records
    struct NumberLayout {
        int instructionSize = 0;
        int integerSize = 0;
        int numberSize = 0;
        bool littleEndian = true;
        bool operator==(const NumberLayout& other) const = default;
    };

    // The layout compile() writes: the editor's own Lua
    NumberLayout hostNumberLayout();
    // The layout of a target's player (the table in this header), the same for each of its ABIs
    NumberLayout targetNumberLayout(BuildPlatform platform);
    // Whether the player of that layout loads what compile() makes. A target that does not
    // cannot take this bytecode (R55: it needs a compile of its own).
    bool compatibleWithTarget(const NumberLayout& target);

}
