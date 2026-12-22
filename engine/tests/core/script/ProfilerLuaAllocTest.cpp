// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// GC Alloc of Lua callbacks (docs/specs/profiler-attribution.md AC4): while the profiler records,
// the Lua allocator's new blocks go to the Deep Profile Lua scope of the callback that made them,
// and Profiler.frameStats() reports the frame's bytes; while it is off, nothing is counted.

#include "profiler/FrameTimes.h"
#include "profiler/Profile.h"
#include "script/LuaBinding.h"

#include "lua.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <string>

namespace ProfilerLuaAllocTest_cpp {

using namespace jasperengine;

namespace {

    void nextFrame(){
        FrameTimes::beginFrame();
        profiler::frameMark();
    }

    // the value of a Lua expression as a string ("nil" for nil)
    std::string evaluate(lua_State* L, const std::string& expression){
        const std::string chunk = "return tostring(" + expression + ")";
        if (luaL_dostring(L, chunk.c_str()) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return "error: " + error;
        }
        std::string value = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return value;
    }

}

TEST(ProfilerLuaAlloc, DeepLuaScopeGetsItsTables){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_TRUE(L);
    // a function defined on line 1 of the chunk "alloctest": 100 tables a call
    const char* source = "return function() local t = {} for i = 1, 100 do t[i] = {} end return #t end";
    ASSERT_EQ(luaL_loadbuffer(L, source, std::strlen(source), "=alloctest"), LUA_OK);
    ASSERT_EQ(lua_pcall(L, 0, 1, 0), LUA_OK);
    const int function = luaL_ref(L, LUA_REGISTRYINDEX);

    profiler::setEnabled(false);
    nextFrame();
    profiler::clearHistory();
    const bool previousDeep = profiler::isDeepLua();
    profiler::setDeepLua(true);
    profiler::setEnabled(true);
    nextFrame();   // the partial frame

    lua_rawgeti(L, LUA_REGISTRYINDEX, function);
    ASSERT_EQ(LuaBinding::pcallWithTraceback(L, 0, 1), LUA_OK);
    lua_pop(L, 1);
    nextFrame();

    ASSERT_GT(profiler::frameCount(), 0u);
    const profiler::Frame& frame = *profiler::frameAt(profiler::frameCount() - 1);
    bool found = false;
    for (const profiler::FlatRow& row : profiler::buildFlat(frame)){
        if (row.name.rfind("Lua alloctest:1", 0) == 0){
            found = true;
            EXPECT_GE(row.allocCount, 101u);    // its 100 tables and the array
            EXPECT_GT(row.allocBytes, 100u * 32u);
        }
    }
    EXPECT_TRUE(found) << "no Deep Profile Lua row for the callback";
    EXPECT_GE(frame.gcAllocCount, 101u);

    // frameStats has the recorded frame's bytes while recording, none once it stops
    const std::string bytes = evaluate(L, "Profiler.frameStats().gcAllocBytes");
    EXPECT_GT(std::atof(bytes.c_str()), 0.0) << bytes;
    EXPECT_NE(evaluate(L, "Profiler.frameStats().gcAllocCalls"), "nil");

    profiler::setEnabled(false);
    lua_rawgeti(L, LUA_REGISTRYINDEX, function);
    ASSERT_EQ(LuaBinding::pcallWithTraceback(L, 0, 1), LUA_OK);
    lua_pop(L, 1);
    nextFrame();
    EXPECT_EQ(evaluate(L, "Profiler.frameStats().gcAllocBytes"), "nil");

    profiler::setDeepLua(previousDeep);
    profiler::clearHistory();
    luaL_unref(L, LUA_REGISTRYINDEX, function);
}

}
