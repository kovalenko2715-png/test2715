// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The export's Lua compile (docs/specs/content-bundles.md R55, D29): deterministic bytes, the
// compile error with path:line, no comment and no local name in the output, and the bytecode
// header pinned with the targets whose players load it.

#include "bundle/LuaBytecode.h"

#include "lua.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace LuaBytecodeTest_cpp {

using namespace jasperengine::editor;

namespace {

    const char* const MARKED_SOURCE =
        "-- markerCommentText: a comment\n"
        "local markerLocalName = 'markerStringConstant'\n"
        "return function() return markerLocalName end\n";

    bool contains(const std::vector<uint8_t>& bytes, const std::string& text) {
        return std::string(bytes.begin(), bytes.end()).find(text) != std::string::npos;
    }

    // the chunk's result in a fresh state: its function's return value, or the error
    std::string runChunk(const std::vector<uint8_t>& chunk) {
        lua_State* L = luaL_newstate();
        luaL_openlibs(L);
        std::string out;
        if (luaL_loadbufferx(L, reinterpret_cast<const char*>(chunk.data()), chunk.size(), "=chunk", "b") != LUA_OK ||
            lua_pcall(L, 0, 1, 0) != LUA_OK || lua_pcall(L, 0, 1, 0) != LUA_OK) {
            out = std::string("error: ") + lua_tostring(L, -1);
        } else {
            out = lua_tostring(L, -1);
        }
        lua_close(L);
        return out;
    }

}

TEST(LuaBytecode, SameSourceGivesTheSameBytes) {
    for (const lua_bytecode::DebugInfo mode : {lua_bytecode::DebugInfo::KeepLineNumbers, lua_bytecode::DebugInfo::StripAll}) {
        std::vector<uint8_t> first;
        std::vector<uint8_t> second;
        std::string error;
        ASSERT_TRUE(lua_bytecode::compile(MARKED_SOURCE, "@scripts/marked.lua", mode, first, error)) << error;
        ASSERT_TRUE(lua_bytecode::compile(MARKED_SOURCE, "@scripts/marked.lua", mode, second, error)) << error;
        EXPECT_EQ(first, second);
        EXPECT_TRUE(lua_bytecode::isBinaryChunk(std::string_view(reinterpret_cast<const char*>(first.data()), first.size())));
        EXPECT_EQ(runChunk(first), "markerStringConstant");
    }
}

// Strings are data: they stay in the bytecode, and the bundle's encryption (R50) is what hides them
TEST(LuaBytecode, CommentsAndLocalNamesAreGone) {
    std::vector<uint8_t> chunk;
    std::string error;
    ASSERT_TRUE(lua_bytecode::compile(MARKED_SOURCE, "@scripts/marked.lua", lua_bytecode::DebugInfo::KeepLineNumbers, chunk, error)) << error;
    EXPECT_FALSE(contains(chunk, "markerCommentText"));
    EXPECT_FALSE(contains(chunk, "markerLocalName"));
    EXPECT_TRUE(contains(chunk, "markerStringConstant"));
    EXPECT_TRUE(contains(chunk, "scripts/marked.lua")) << "errors name the path (D29)";

    ASSERT_TRUE(lua_bytecode::compile(MARKED_SOURCE, "@scripts/marked.lua", lua_bytecode::DebugInfo::StripAll, chunk, error)) << error;
    EXPECT_FALSE(contains(chunk, "markerLocalName"));
    EXPECT_FALSE(contains(chunk, "scripts/marked.lua")) << "Strip Lua Line Numbers drops the path too";
}

TEST(LuaBytecode, CompileErrorNamesPathAndLine) {
    std::vector<uint8_t> chunk{1, 2, 3};
    std::string error;
    EXPECT_FALSE(lua_bytecode::compile("local a = 1\nlocal b = = 2\n", "@scripts/broken.lua", lua_bytecode::DebugInfo::StripAll, chunk, error));
    EXPECT_EQ(error.rfind("scripts/broken.lua:2:", 0), 0u) << error;
    EXPECT_TRUE(chunk.empty());

    std::vector<uint8_t> compiled;
    ASSERT_TRUE(lua_bytecode::compile("return 1", "@a.lua", lua_bytecode::DebugInfo::KeepLineNumbers, compiled, error)) << error;
    EXPECT_FALSE(lua_bytecode::compile(std::string_view(reinterpret_cast<const char*>(compiled.data()), compiled.size()), "@a.lua",
                                       lua_bytecode::DebugInfo::KeepLineNumbers, chunk, error))
        << "bytecode is not compiled again";
    EXPECT_NE(error.find("binary"), std::string::npos) << error;
}

// The header the players check (lundump.c checkHeader). A change to luaconf.h or to the build's
// Lua defines moves these bytes; the target table in LuaBytecode.h must then be checked again.
TEST(LuaBytecode, HeaderLayoutIsPinned) {
    std::vector<uint8_t> chunk;
    std::string error;
    ASSERT_TRUE(lua_bytecode::compile("", "@empty.lua", lua_bytecode::DebugInfo::StripAll, chunk, error)) << error;
    const std::vector<uint8_t> header = {
        0x1b, 'L', 'u', 'a', 0x54, 0x00,                           // signature, 5.4, official format
        0x19, 0x93, '\r', '\n', 0x1a, '\n',                        // LUAC_DATA
        4, 8, 8,                                                   // Instruction, lua_Integer, lua_Number
        0x78, 0x56, 0, 0, 0, 0, 0, 0,                              // LUAC_INT, little-endian
        0x00, 0x00, 0x00, 0x00, 0x00, 0x28, 0x77, 0x40,            // LUAC_NUM 370.5, IEEE 754 little-endian
    };
    ASSERT_GE(chunk.size(), header.size());
    EXPECT_EQ(std::vector<uint8_t>(chunk.begin(), chunk.begin() + (std::ptrdiff_t)header.size()), header);

    const lua_bytecode::NumberLayout host = lua_bytecode::hostNumberLayout();
    EXPECT_EQ(host, (lua_bytecode::NumberLayout{4, 8, 8, true}));
}

TEST(LuaBytecode, EveryTargetTakesTheHostsBytecode) {
    // the 32-bit Android ABIs too: their lua_Integer is 8 bytes (engine/libs/lua/PATCHES.md 5)
    for (const BuildPlatform platform : {BuildPlatform::Windows, BuildPlatform::Linux, BuildPlatform::MacOS, BuildPlatform::IOS,
                                         BuildPlatform::Web, BuildPlatform::Android}) {
        EXPECT_TRUE(lua_bytecode::compatibleWithTarget(lua_bytecode::targetNumberLayout(platform))) << buildPlatformName(platform);
    }
    EXPECT_EQ(lua_bytecode::targetNumberLayout(BuildPlatform::Android).integerSize, 8);
}

}  // namespace LuaBytecodeTest_cpp
