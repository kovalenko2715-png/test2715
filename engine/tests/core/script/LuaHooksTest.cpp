// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The shared Lua hook (engine/core/script/LuaHooks.h, docs/specs/script-debugging.md R19, R20,
// AC13): clients at their own rates, arming one keeps the others, the watchdog's asynchronous arm,
// coroutines under the hook armed after they were made, a scoped client that does not outlive its
// scope in a coroutine.

#include "script/LuaBinding.h"
#include "script/LuaHooks.h"

#include "lua.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <thread>

namespace LuaHooksTest_cpp {

using namespace jasperengine;

namespace {

    int slowCalls = 0;
    int fastCalls = 0;
    int lineCalls = 0;
    std::atomic<int> asyncCalls{0};

    void slowHook(lua_State*, lua_Debug*) { slowCalls++; }
    void fastHook(lua_State*, lua_Debug*) { fastCalls++; }
    void lineHook(lua_State*, lua_Debug*) { lineCalls++; }
    void asyncHook(lua_State*, lua_Debug*) { asyncCalls++; }
    void raisingHook(lua_State* L, lua_Debug*) {
        LuaHooks::disarm(LuaHooks::Client::EvalTimeout);
        luaL_error(L, "stopped by the hook");
    }

    class LuaHooksTest : public ::testing::Test {
    protected:
        lua_State* L = nullptr;

        void SetUp() override {
            L = LuaBinding::getLuaState();
            ASSERT_NE(L, nullptr);
            slowCalls = fastCalls = lineCalls = 0;
            asyncCalls = 0;
        }

        void TearDown() override {
            for (int i = 0; i < static_cast<int>(LuaHooks::Client::Count); i++) LuaHooks::disarm(static_cast<LuaHooks::Client>(i));
            run("hooksCo = nil; collectgarbage()");
        }

        // "" or the error
        std::string run(const std::string& code) {
            if (luaL_loadbuffer(L, code.data(), code.size(), "=LuaHooksTest") != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK) {
                std::string message = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
                lua_pop(L, 1);
                return message;
            }
            return "";
        }
    };

}

TEST_F(LuaHooksTest, NoClientNoHook) {
    EXPECT_EQ(lua_gethook(L), nullptr);
    // one client: its callback is the hook; two: the dispatcher
    LuaHooks::arm(LuaHooks::Client::EvalTimeout, LUA_MASKCOUNT, 100, slowHook);
    EXPECT_EQ(lua_gethook(L), &slowHook);
    LuaHooks::arm(LuaHooks::Client::Breakpoints, LUA_MASKLINE, 0, lineHook);
    EXPECT_EQ(reinterpret_cast<void*>(lua_gethook(L)), LuaHooks::dispatcher());
    LuaHooks::disarm(LuaHooks::Client::Breakpoints);
    EXPECT_EQ(lua_gethook(L), &slowHook);
    LuaHooks::disarm(LuaHooks::Client::EvalTimeout);
    EXPECT_EQ(lua_gethook(L), nullptr);
    EXPECT_EQ(lua_gethookmask(L), 0);
}

TEST_F(LuaHooksTest, CountClientsFireAtTheirOwnRates) {
    LuaHooks::arm(LuaHooks::Client::EvalTimeout, LUA_MASKCOUNT, 10000, slowHook);
    LuaHooks::arm(LuaHooks::Client::TestRunner, LUA_MASKCOUNT, 1, fastHook);
    EXPECT_EQ(lua_gethookcount(L), 1);
    ASSERT_EQ(run("local x = 0 for i = 1, 50000 do x = x + i end"), "");
    EXPECT_GT(fastCalls, 50000);
    // one slow call per 10,000 instructions the fast rate counted
    EXPECT_GE(slowCalls, fastCalls / 10000 - 1);
    EXPECT_LE(slowCalls, fastCalls / 10000 + 1);
}

TEST_F(LuaHooksTest, DisarmingOneKeepsTheOthers) {
    LuaHooks::arm(LuaHooks::Client::EvalTimeout, LUA_MASKCOUNT, 1000, slowHook);
    LuaHooks::arm(LuaHooks::Client::Breakpoints, LUA_MASKLINE, 0, lineHook);
    EXPECT_EQ(lua_gethookmask(L), LUA_MASKCOUNT | LUA_MASKLINE);
    LuaHooks::disarm(LuaHooks::Client::EvalTimeout);
    EXPECT_EQ(lua_gethookmask(L), LUA_MASKLINE);
    ASSERT_EQ(run("local a = 1\nlocal b = 2\nlocal c = a + b"), "");
    EXPECT_GE(lineCalls, 3);
    EXPECT_EQ(slowCalls, 0);
    EXPECT_TRUE(LuaHooks::armed(LuaHooks::Client::Breakpoints));
    EXPECT_FALSE(LuaHooks::armed(LuaHooks::Client::EvalTimeout));
}

TEST_F(LuaHooksTest, AnAsyncArmRunsOnceAtTheNextInstruction) {
    LuaHooks::arm(LuaHooks::Client::Breakpoints, LUA_MASKLINE, 0, lineHook);
    std::thread other([]() { LuaHooks::armAsync(LuaHooks::Client::Watchdog, asyncHook); });
    other.join();
    EXPECT_EQ(lua_gethookcount(L), 1);
    ASSERT_EQ(run("local x = 0 for i = 1, 1000 do x = x + i end"), "");
    EXPECT_EQ(asyncCalls.load(), 1);
    // back to the steady hook: lines only, no count
    EXPECT_EQ(lua_gethookmask(L), LUA_MASKLINE);
    EXPECT_GT(lineCalls, 0);
}

TEST_F(LuaHooksTest, AnAsyncArmDuringReArmsIsNeverLost) {
    // the main thread re-arms while another thread arms asynchronously, many times
    for (int round = 0; round < 200; round++) {
        asyncCalls = 0;
        std::atomic<bool> go{false};
        std::thread other([&go]() {
            while (!go.load()) {}
            LuaHooks::armAsync(LuaHooks::Client::Watchdog, asyncHook);
        });
        go = true;
        for (int i = 0; i < 20; i++) {
            LuaHooks::arm(LuaHooks::Client::EvalTimeout, LUA_MASKCOUNT, 10000, slowHook);
            LuaHooks::disarm(LuaHooks::Client::EvalTimeout);
        }
        other.join();
        ASSERT_EQ(run("local x = 0 for i = 1, 10 do x = x + i end"), "");
        ASSERT_EQ(asyncCalls.load(), 1) << "round " << round;
    }
}

TEST_F(LuaHooksTest, ACoroutineMadeEarlierRunsUnderAHookArmedLater) {
    ASSERT_EQ(run("hooksCo = coroutine.create(function()\n"
                  "  while true do\n"
                  "    local a = 1\n"
                  "    local b = a + 1\n"
                  "    coroutine.yield(b)\n"
                  "  end\n"
                  "end)\n"
                  "coroutine.resume(hooksCo)"), "");
    LuaHooks::arm(LuaHooks::Client::Breakpoints, LUA_MASKLINE, 0, lineHook);
    lineCalls = 0;
    // only the coroutine's lines: the resume call itself is one line of the main chunk
    ASSERT_EQ(run("coroutine.resume(hooksCo)"), "");
    EXPECT_GE(lineCalls, 3);
    LuaHooks::disarm(LuaHooks::Client::Breakpoints);
    lineCalls = 0;
    ASSERT_EQ(run("coroutine.resume(hooksCo)"), "");
    EXPECT_EQ(lineCalls, 0);
}

TEST_F(LuaHooksTest, AScopedClientDoesNotOutliveItsScopeInACoroutine) {
    // #513: a coroutine made while a scoped client (eval_lua's timeout) was armed runs on after
    LuaHooks::arm(LuaHooks::Client::EvalTimeout, LUA_MASKCOUNT, 1, fastHook);
    ASSERT_EQ(run("hooksCo = coroutine.wrap(function() while true do local x = 0 for i = 1, 100 do x = x + i end coroutine.yield() end end)\n"
                  "hooksCo()"), "");
    EXPECT_GT(fastCalls, 100);
    LuaHooks::disarm(LuaHooks::Client::EvalTimeout);
    fastCalls = 0;
    ASSERT_EQ(run("hooksCo()"), "");
    EXPECT_EQ(fastCalls, 0);
}

TEST_F(LuaHooksTest, ACallbackMayRaiseAndDisarmItself) {
    LuaHooks::arm(LuaHooks::Client::EvalTimeout, LUA_MASKCOUNT, 100, raisingHook);
    LuaHooks::arm(LuaHooks::Client::Breakpoints, LUA_MASKLINE, 0, lineHook);
    const std::string error = run("while true do end");
    EXPECT_NE(error.find("stopped by the hook"), std::string::npos) << error;
    EXPECT_FALSE(LuaHooks::armed(LuaHooks::Client::EvalTimeout));
    EXPECT_TRUE(LuaHooks::armed(LuaHooks::Client::Breakpoints));
    EXPECT_EQ(lua_gethookmask(L), LUA_MASKLINE);
    // the state is usable
    EXPECT_EQ(run("local ok = 1"), "");
}

// review finding 5: a hook a script set on its own coroutine (debug.sethook) survives a resume,
// with an engine client armed or not
TEST_F(LuaHooksTest, AScriptsOwnCoroutineHookSurvivesAResume) {
    ASSERT_EQ(run("hookTicks = 0\n"
                  "hooksCo = coroutine.create(function()\n"
                  "  while true do\n"
                  "    local x = 0\n"
                  "    for i = 1, 200 do x = x + i end\n"
                  "    coroutine.yield()\n"
                  "  end\n"
                  "end)\n"
                  "debug.sethook(hooksCo, function() hookTicks = hookTicks + 1 end, '', 10)\n"
                  "coroutine.resume(hooksCo)"), "");
    LuaHooks::arm(LuaHooks::Client::EvalTimeout, LUA_MASKCOUNT, 1000, slowHook);
    ASSERT_EQ(run("local before = hookTicks\ncoroutine.resume(hooksCo)\nassert(hookTicks > before, 'the script hook ran')"), "");
    LuaHooks::disarm(LuaHooks::Client::EvalTimeout);
    ASSERT_EQ(run("local before = hookTicks\ncoroutine.resume(hooksCo)\nassert(hookTicks > before, 'the script hook ran')"), "");
    run("hookTicks = nil");
}

}  // namespace LuaHooksTest_cpp
