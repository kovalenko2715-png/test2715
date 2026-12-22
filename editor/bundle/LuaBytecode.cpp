// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "LuaBytecode.h"

#include "lua.hpp"

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    int appendLuaBytecode(lua_State*, const void* bytes, size_t size, void* data) {
        auto* out = static_cast<std::vector<uint8_t>*>(data);
        const auto* begin = static_cast<const uint8_t*>(bytes);
        out->insert(out->end(), begin, begin + size);
        return 0;
    }

}

bool lua_bytecode::isBinaryChunk(std::string_view bytes) {
    return !bytes.empty() && bytes[0] == LUA_SIGNATURE[0];
}

bool lua_bytecode::compile(std::string_view source, const std::string& chunkName, DebugInfo mode, std::vector<uint8_t>& out,
                           std::string& error) {
    out.clear();
    error.clear();
    lua_State* L = luaL_newstate();
    if (!L) {
        error = chunkName + ": no memory for a Lua state";
        return false;
    }
    // "t": the input is source; a chunk compiled already would pass through with its own names
    if (luaL_loadbufferx(L, source.data(), source.size(), chunkName.c_str(), "t") != LUA_OK) {
        const char* message = lua_tostring(L, -1);
        error = message ? message : chunkName + ": does not compile";
        lua_close(L);
        return false;
    }
    const int status = mode == DebugInfo::StripAll ? lua_dump(L, appendLuaBytecode, &out, 1)
                                                   : lua_dumpkeeplines(L, appendLuaBytecode, &out);
    lua_close(L);
    if (status != 0) {
        out.clear();
        error = chunkName + ": the compiled chunk could not be written";
        return false;
    }
    return true;
}

lua_bytecode::NumberLayout lua_bytecode::hostNumberLayout() {
    // read from the header of a chunk this Lua writes (ldump.c's dumpHeader): the signature,
    // version, format and LUAC_DATA (12 bytes), the three sizes, then LUAC_INT (0x5678)
    static const NumberLayout host = [] {
        std::vector<uint8_t> chunk;
        std::string error;
        NumberLayout layout;
        if (!compile("", "=layout", DebugInfo::StripAll, chunk, error) || chunk.size() < 16) return layout;
        layout.instructionSize = chunk[12];
        layout.integerSize = chunk[13];
        layout.numberSize = chunk[14];
        layout.littleEndian = chunk[15] == 0x78;
        return layout;
    }();
    return host;
}

lua_bytecode::NumberLayout lua_bytecode::targetNumberLayout(BuildPlatform) {
    // the evidence is in LuaBytecode.h: every target and every Android ABI has this layout
    return NumberLayout{4, 8, 8, true};
}

bool lua_bytecode::compatibleWithTarget(const NumberLayout& target) {
    return target == hostNumberLayout();
}
