// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// lua_dumpkeeplines (engine/libs/lua/PATCHES.md 4, docs/specs/content-bundles.md R55): a chunk
// dumped without the names of its locals and upvalues keeps its chunk name and line numbers, and
// the stock loader runs it as it runs the other two modes of lua_dump.

#include "lua.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace LuaDumpKeepLinesTest_cpp {

namespace {

    enum class DumpMode { Full, KeepLines, Strip };

    // the marker names appear in the source only as a local, an upvalue and a parameter
    const char* const SOURCE =
        "local markerUpvalueName = 40\n"
        "local function markerFunction(markerParameterName)\n"
        "    local markerLocalName = markerParameterName + markerUpvalueName\n"
        "    if markerLocalName > 100 then error('too big') end\n"
        "    return markerLocalName, debug.getlocal(1, 1), debug.getlocal(1, 2), debug.getupvalue(markerFunction, 1)\n"
        "end\n"
        "return markerFunction\n";

    struct DumpLuaState {
        lua_State* L = luaL_newstate();
        DumpLuaState() { luaL_openlibs(L); }
        ~DumpLuaState() { lua_close(L); }
    };

    int appendDumped(lua_State*, const void* bytes, size_t size, void* data) {
        auto* out = static_cast<std::string*>(data);
        out->append(static_cast<const char*>(bytes), size);
        return 0;
    }

    std::string dumpSource(DumpMode mode) {
        DumpLuaState state;
        EXPECT_EQ(luaL_loadbufferx(state.L, SOURCE, std::char_traits<char>::length(SOURCE), "@scripts/marker.lua", "t"), LUA_OK);
        std::string out;
        const int status = mode == DumpMode::KeepLines ? lua_dumpkeeplines(state.L, appendDumped, &out)
                                                       : lua_dump(state.L, appendDumped, &out, mode == DumpMode::Strip ? 1 : 0);
        EXPECT_EQ(status, 0);
        return out;
    }

    // runs the dumped chunk's function with `argument`: "ok|<results>" or "error|<message>"
    std::string runDumped(const std::string& chunk, int argument) {
        DumpLuaState state;
        lua_State* L = state.L;
        if (luaL_loadbufferx(L, chunk.data(), chunk.size(), "=ignored for a binary chunk", "b") != LUA_OK)
            return std::string("load|") + lua_tostring(L, -1);
        if (lua_pcall(L, 0, 1, 0) != LUA_OK) return std::string("main|") + lua_tostring(L, -1);
        lua_pushinteger(L, argument);
        if (lua_pcall(L, 1, LUA_MULTRET, 0) != LUA_OK) return std::string("error|") + lua_tostring(L, -1);
        std::string out = "ok";
        for (int i = 1; i <= lua_gettop(L); i++) {
            out += "|";
            out += luaL_tolstring(L, i, nullptr);
            lua_pop(L, 1);
        }
        return out;
    }

}

TEST(LuaDumpKeepLines, DropsTheNamesOfLocalsAndUpvalues) {
    const std::string keepLines = dumpSource(DumpMode::KeepLines);
    for (const char* name : {"markerLocalName", "markerUpvalueName", "markerParameterName", "markerFunction"})
        EXPECT_EQ(keepLines.find(name), std::string::npos) << name << " is in the bytes";
    EXPECT_NE(keepLines.find("scripts/marker.lua"), std::string::npos) << "the chunk name stays";
    // (inside a return list only the last call keeps its second result: the upvalue's value)
    EXPECT_EQ(runDumped(keepLines, 2), "ok|42|(temporary)|(temporary)|(no name)|40");

    const std::string full = dumpSource(DumpMode::Full);
    EXPECT_NE(full.find("markerLocalName"), std::string::npos) << "lua_dump(strip = 0) keeps the names";
    EXPECT_EQ(runDumped(full, 2), "ok|42|markerParameterName|markerLocalName|markerUpvalueName|40");
}

TEST(LuaDumpKeepLines, KeepsThePathAndLineOfAnError) {
    EXPECT_EQ(runDumped(dumpSource(DumpMode::KeepLines), 90), "error|scripts/marker.lua:4: too big");
    EXPECT_EQ(runDumped(dumpSource(DumpMode::Full), 90), "error|scripts/marker.lua:4: too big");
    // lua_dump(strip = 1) still drops the chunk name and the lines with the names
    const std::string stripped = dumpSource(DumpMode::Strip);
    EXPECT_EQ(stripped.find("scripts/marker.lua"), std::string::npos);
    EXPECT_EQ(runDumped(stripped, 90), "error|too big");
}

TEST(LuaDumpKeepLines, ThreeModesRunAlike) {
    const std::string full = dumpSource(DumpMode::Full);
    const std::string keepLines = dumpSource(DumpMode::KeepLines);
    const std::string stripped = dumpSource(DumpMode::Strip);
    EXPECT_LT(stripped.size(), keepLines.size());
    EXPECT_LT(keepLines.size(), full.size());
    // the same results; only the debug names differ
    EXPECT_EQ(runDumped(stripped, 5), "ok|45|(temporary)|(temporary)|(no name)|40");
    EXPECT_EQ(runDumped(keepLines, 5), runDumped(stripped, 5));
    EXPECT_EQ(dumpSource(DumpMode::KeepLines), keepLines) << "the same source dumps to the same bytes";
}

}  // namespace LuaDumpKeepLinesTest_cpp
