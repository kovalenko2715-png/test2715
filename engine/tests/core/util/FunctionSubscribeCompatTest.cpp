// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "Engine.h"
#include "util/FunctionSubscribe.h"
#include "util/CrashGuard.h"
#include "util/CrashHook.h"
#include "script/LuaBinding.h"
#include "lua.hpp"
#include "support/AllocationCounter.h"
#include "Log.h"
#include "log/Logger.h"

#include <gtest/gtest.h>

#include <csignal>

#include <stdexcept>
#include <string>
#include <vector>

namespace FunctionSubscribeCompatTest_cpp {

using namespace jasperengine;

namespace {

    struct FunctionSubscribeCompatListener {
        int calls = 0;
        void onEvent(int value) { calls += value; }
        bool filter(int value) { return value > 0; }
    };

    int freeCalls = 0;
    void freeFunction() { freeCalls++; }

    // A C++ script written when Engine::onCharInput took wchar_t, and one written now
    struct WideCharScript {
        std::vector<uint32_t> got;
        void onCharInput(wchar_t c) { got.push_back(static_cast<uint32_t>(c)); }
        void subscribe() { REGISTER_ENGINE_EVENT(onCharInput); }
        void unsubscribe() { UNREGISTER_ENGINE_EVENT(onCharInput); }
    };

    struct CharScript {
        std::vector<char32_t> got;
        void onCharInput(char32_t c) { got.push_back(c); }
        void subscribe() { REGISTER_ENGINE_EVENT(onCharInput); }
        void unsubscribe() { UNREGISTER_ENGINE_EVENT(onCharInput); }
    };

}

TEST(FunctionSubscribeCompatTest, AddSameTagReplaces) {
    FunctionSubscribe<void(int)> event;
    int a = 0;
    int b = 0;
    event.add("tag", [&a](int v) { a += v; });
    event.add("tag", [&b](int v) { b += v; });
    event.call(1);
    EXPECT_EQ(a, 0);
    EXPECT_EQ(b, 1);
    EXPECT_EQ(event.size(), 1u);
}

TEST(FunctionSubscribeCompatTest, RemoveAndSubstring) {
    FunctionSubscribe<void()> event;
    int calls = 0;
    event.add("Script_123_onUpdate", [&]() { calls++; });
    event.add("Script_123_onDraw", [&]() { calls++; });
    event.add("Other_456_onUpdate", [&]() { calls += 10; });
    EXPECT_TRUE(event.remove("Script_123_onDraw"));
    EXPECT_FALSE(event.remove("missing"));
    EXPECT_EQ(event.removeByTagSubstring("_123_"), 1u);
    event();
    EXPECT_EQ(calls, 10);
    event.clear();
    EXPECT_FALSE(event.hasSubscribers());
}

TEST(FunctionSubscribeCompatTest, MemberAndFreeFunctions) {
    FunctionSubscribe<void(int)> event;
    FunctionSubscribeCompatListener listener;
    event.add<FunctionSubscribeCompatListener, &FunctionSubscribeCompatListener::onEvent>("member", &listener);
    event.call(3);
    EXPECT_EQ(listener.calls, 3);
    FunctionSubscribe<void()> plain;
    freeCalls = 0;
    plain.add<&freeFunction>("free");
    plain();
    EXPECT_EQ(freeCalls, 1);
}

TEST(FunctionSubscribeCompatTest, CallRetFirstResultOrDefault) {
    FunctionSubscribe<bool(int)> event;
    EXPECT_TRUE(event.callRet(1, true)) << "no subscribers: the default";
    FunctionSubscribeCompatListener listener;
    event.add<FunctionSubscribeCompatListener, &FunctionSubscribeCompatListener::filter>("first", &listener);
    event.add("second", [](int) { return true; });
    EXPECT_FALSE(event.callRet(-1, true)) << "the first subscriber answers";
    EXPECT_TRUE(event.callRet(5, false));
    event.setEnabled(false);
    EXPECT_TRUE(event.callRet(-1, true)) << "disabled: the default";
}

TEST(FunctionSubscribeCompatTest, SetEnabled) {
    FunctionSubscribe<void()> event;
    int calls = 0;
    event.add("t", [&]() { calls++; });
    event.setEnabled(false);
    EXPECT_FALSE(event.isEnabled());
    event.call();
    event.setEnabled(true);
    event.call();
    EXPECT_EQ(calls, 1);
}

TEST(FunctionSubscribeCompatTest, CopyCopiesSubscribers) {
    FunctionSubscribe<void()> event;
    int calls = 0;
    event.add("t", [&]() { calls++; });
    FunctionSubscribe<void()> copy = event;
    copy.call();
    event.remove("t");
    copy.call();
    event.call();
    EXPECT_EQ(calls, 2);
    FunctionSubscribe<void()> moved = std::move(copy);
    moved.call();
    EXPECT_EQ(calls, 3);
}

TEST(FunctionSubscribeCompatTest, RemoveSelfDuringCall) {
    FunctionSubscribe<void()> event;
    std::vector<int> order;
    event.add("first", [&]() { order.push_back(1); event.remove("first"); });
    event.add("second", [&]() { order.push_back(2); });
    event.call();
    event.call();
    EXPECT_EQ(order, (std::vector<int>{1, 2, 2})) << "removing itself no longer skips the next subscriber";
}

TEST(FunctionSubscribeCompatTest, ClearDuringCall) {
    FunctionSubscribe<void()> event;
    int calls = 0;
    event.add("a", [&]() { calls++; event.clear(); });
    event.add("b", [&]() { calls++; });
    event.call();
    EXPECT_EQ(calls, 1);
    EXPECT_FALSE(event.hasSubscribers());
}

TEST(FunctionSubscribeCompatTest, SubscribeAndOwners) {
    FunctionSubscribe<void()> event;
    int calls = 0;
    int owner = 0;
    {
        Subscription subscription = event.subscribe([&]() { calls++; });
        event.call();
    }
    event.call();
    event.add("owned", [&]() { calls += 10; }, ownerKeyOf(&owner));
    EXPECT_EQ(event.removeOwner(ownerKeyOf(&owner)), 1u);
    event.call();
    EXPECT_EQ(calls, 1);
}

TEST(FunctionSubscribeCompatTest, ZeroAllocCall) {
    FunctionSubscribe<void(int)> event;
    int sum = 0;
    event.add("a", [&sum](int v) { sum += v; });
    event.add("b", [&sum](int v) { sum += v; });
    event.call(1);
    testsupport::ThreadAllocationCount count;
    for (int i = 0; i < 1000; i++) event.call(1);
    EXPECT_EQ(count.count(), 0u);
    EXPECT_EQ(sum, 2002);
}

// ---- C++ exceptions (runtime-core spec 6.1): a failure like a crash or a Lua error ----

namespace {
    std::vector<std::string> errorsSince(uint64_t lastId) {
        Logger::flush();
        std::vector<std::string> lines;
        for (const LogEntry& entry : Log::getEntries(0, logLevelBit(LogLevel::Error), lastId)) lines.push_back(entry.message);
        return lines;
    }
}

TEST(FunctionSubscribeCompatTest, ThrowingSubscriberIsRemovedAndReported) {
    std::vector<std::string> reported;
    CrashHook::set([&reported](const std::string& tag, const std::string& error) { reported.push_back(tag + ": " + error); });
    FunctionSubscribe<void()> event;
    int before = 0;
    int after = 0;
    event.add("before", [&]() { before++; });
    event.add("thrower", []() { throw std::runtime_error("boom"); });
    event.add("after", [&]() { after++; });
    event.call();
    event.call();
    CrashHook::set(nullptr);
    EXPECT_EQ(before, 2);
    EXPECT_EQ(after, 2) << "later subscribers still run";
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported[0], "thrower: C++ exception std::runtime_error: boom");
    EXPECT_EQ(event.size(), 2u) << "the throwing subscriber is removed";
}

TEST(FunctionSubscribeCompatTest, ThrowingSubscriberIsLoggedWithoutAHook) {
    CrashHook::set(nullptr);
    // the log is limited to once a second per tag for the whole process: tags of this run's own, so
    // a rerun within the second (--gtest_repeat) is logged as the first run was
    static int runs = 0;
    const std::string run = std::to_string(++runs);
    const std::string thrower = "logged-thrower-" + run;
    const std::string intThrower = "int-thrower-" + run;
    const uint64_t lastId = Log::getLastId();
    FunctionSubscribe<void(int)> event;
    int after = 0;
    event.add(thrower, [](int) { throw std::out_of_range("index 3"); });
    event.add("after", [&](int value) { after += value; });
    event.call(1);
    event.call(1);
    EXPECT_EQ(after, 2) << "later subscribers still run";
    EXPECT_EQ(event.size(), 2u) << "without a hook the subscriber stays (Unity: Update runs again)";
    const std::vector<std::string> errors = errorsSince(lastId);
    ASSERT_EQ(errors.size(), 1u) << "once a second per tag";
    EXPECT_EQ(errors[0], thrower + " failed: C++ exception std::out_of_range: index 3");

    // a thrown value that is no std::exception
    FunctionSubscribe<void()> other;
    other.add(intThrower, []() { throw 7; });
    other.call();
    const std::vector<std::string> more = errorsSince(lastId);
    ASSERT_EQ(more.size(), 2u);
    EXPECT_EQ(more[1], intThrower + " failed: C++ exception of unknown type");
}

TEST(FunctionSubscribeCompatTest, CallRetAsksTheNextAfterAThrow) {
    FunctionSubscribe<int()> ret;
    ret.add("thrower", []() -> int { throw std::runtime_error("no answer"); });
    ret.add("answer", []() { return 42; });
    EXPECT_EQ(ret.callRet(7), 42) << "without a hook";
    EXPECT_EQ(ret.size(), 2u);

    CrashHook::set([](const std::string&, const std::string&) {});
    EXPECT_EQ(ret.callRet(7), 42) << "with a hook";
    CrashHook::set(nullptr);
    EXPECT_EQ(ret.size(), 1u) << "with a hook the thrower is removed";
}

TEST(FunctionSubscribeCompatTest, RunGuardedReportsAnException) {
    std::string errorInfo;
    const bool ok = CrashHook::runGuarded([](void*) { throw std::logic_error("guarded"); }, nullptr, errorInfo);
    EXPECT_FALSE(ok);
    EXPECT_EQ(errorInfo, "C++ exception std::logic_error: guarded");
}

#if !defined(__EMSCRIPTEN__) && !defined(JASPERENGINE_SANITIZE_THREAD)
namespace {
    // The subscribers' deliberate crash: a null store, which the crash guard's SIGSEGV handler
    // catches. Under ASan and UBSan the same signal is raised instead: UBSan halts on the null
    // store as undefined behaviour before any handler runs (-fno-sanitize-recover), and a raised
    // SIGSEGV goes through the guard's handler as the fault does.
    void crashHere() {
#if defined(JASPERENGINE_SANITIZE_UNDEFINED) || defined(JASPERENGINE_SANITIZE_ADDRESS)
        std::raise(SIGSEGV);
#else
        volatile int* nothing = nullptr;
        *nothing = 1;
#endif
    }
}

TEST(FunctionSubscribeCompatTest, CrashingSubscriberIsRemovedAndReported) {
    std::vector<std::string> reported;
    CrashHook::set([&reported](const std::string& tag, const std::string& error) { reported.push_back(tag + ": " + error); });
    FunctionSubscribe<void()> event;
    int before = 0;
    int after = 0;
    event.add("before", [&]() { before++; });
    event.add("crasher", []() { crashHere(); });
    event.add("after", [&]() { after++; });
    event.call();
    event.call();
    CrashHook::set(nullptr);
    EXPECT_EQ(before, 2);
    EXPECT_EQ(after, 2) << "later subscribers still run";
    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported[0].rfind("crasher: ", 0), 0u) << reported[0];
    EXPECT_EQ(event.size(), 2u) << "the crashing subscriber is removed";

    // callRet: the next subscriber answers
    CrashHook::set([](const std::string&, const std::string&) {});
    FunctionSubscribe<int()> ret;
    ret.add("crasher", []() {
        crashHere();
        return 0;
    });
    ret.add("answer", []() { return 42; });
    EXPECT_EQ(ret.callRet(7), 42);
    CrashHook::set(nullptr);
}

#if !defined(_WIN32)
// a throw out of a guard (a direct caller's fn) leaves the thread's guard state as it was
TEST(CrashGuardTest, ThrowThroughTheGuardRestoresItsState) {
    struct sigaction before{};
    sigaction(SIGSEGV, nullptr, &before);
    CrashInfo info{};
    bool caught = false;
    try {
        callWithCrashGuard([]() { throw std::runtime_error("through"); }, &info);
    } catch (const std::runtime_error&) {
        caught = true;
    }
    EXPECT_TRUE(caught);
    EXPECT_FALSE(detail::g_tls.active) << "the guard is no longer armed";
    struct sigaction after{};
    sigaction(SIGSEGV, nullptr, &after);
    EXPECT_EQ(after.sa_sigaction, before.sa_sigaction) << "the SIGSEGV handler is the one before the guard";
}

// a guard inside a guard (a guarded callback starting an Action, whose onStart is guarded too):
// when the inner one returns, the outer one still catches a fault
TEST(CrashGuardTest, NestedGuardsKeepTheOuterOne) {
    CrashInfo outer{};
    bool innerOk = false;
    const bool ok = callWithCrashGuard([&innerOk]() {
        CrashInfo inner{};
        innerOk = callWithCrashGuard([]() {}, &inner);
        crashHere();
    }, &outer);
    EXPECT_TRUE(innerOk);
    EXPECT_FALSE(ok) << "the outer guard caught the fault after the inner one returned";
    EXPECT_EQ(outer.code, SIGSEGV);
    EXPECT_FALSE(detail::g_tls.active);
}
#endif

// A fault in a C function a Lua function called jumps over every pcall between the guard and
// it. The guard rolls the Lua state back to where the guarded call began; else each such crash
// leaks a C call of depth and its frames, and after LUAI_MAXCCALLS (200) of them every call,
// `return 1 + 1` too, fails with "C stack overflow" until the editor restarts (#562).
TEST(FunctionSubscribeCompatTest, CrashInsideALuaCallLeavesTheLuaStateUsable) {
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    lua_pushcfunction(L, [](lua_State*) -> int {
        crashHere();
        return 0;
    });
    lua_setglobal(L, "crashGuardTestCrash");
    ASSERT_EQ(luaL_dostring(L, "function crashGuardTestCall(n) local t = {n} crashGuardTestCrash() return t end"), LUA_OK);
    const int top = lua_gettop(L);
    int faults = 0;
    for (int i = 0; i < 250; i++) {
        std::string errorInfo;
        const bool ok = CrashHook::runGuarded([](void* data) {
            lua_State* state = static_cast<lua_State*>(data);
            lua_getglobal(state, "crashGuardTestCall");
            lua_pushinteger(state, 7);
            lua_pcall(state, 1, 1, 0);
        }, L, errorInfo);
        if (!ok) faults++;
    }
    EXPECT_EQ(faults, 250);
    EXPECT_EQ(lua_gettop(L), top) << "the stack is the one before the guarded calls";
    ASSERT_EQ(luaL_dostring(L, "return 1 + 1"), LUA_OK) << lua_tostring(L, -1);
    EXPECT_EQ(lua_tointeger(L, -1), 2);
    lua_pop(L, 1);
    // errors are caught by the pcall that is running, and deep calls still work
    ASSERT_EQ(luaL_dostring(L, "local ok, e = pcall(error, 'inner') "
                               "local function depth(n) if n == 0 then return 0 end return 1 + depth(n - 1) end "
                               "return tostring(ok) .. ' ' .. e .. ' ' .. depth(150)"), LUA_OK) << lua_tostring(L, -1);
    EXPECT_STREQ(lua_tostring(L, -1), "false inner 150");
    lua_pop(L, 1);
    lua_pushnil(L);
    lua_setglobal(L, "crashGuardTestCrash");
    lua_pushnil(L);
    lua_setglobal(L, "crashGuardTestCall");
}
#endif

// Engine::onCharInput passes one whole character (char32_t); a handler declared with wchar_t
// still compiles and subscribes
TEST(FunctionSubscribeCompatTest, CharInputHandlersOfEitherTypeRegister) {
    WideCharScript wide;
    CharScript current;
    wide.subscribe();
    current.subscribe();
    Engine::onCharInput.call(U'a');
    Engine::onCharInput.call(U'\U0001F600');
    wide.unsubscribe();
    current.unsubscribe();
    EXPECT_EQ(current.got, (std::vector<char32_t>{U'a', U'\U0001F600'}));
    ASSERT_EQ(wide.got.size(), 2u);
    EXPECT_EQ(wide.got[0], static_cast<uint32_t>('a'));
    // the deprecated wchar_t form gets the character converted to wchar_t: whole where wchar_t is
    // 32 bits, its low 16 bits on Windows (docs/mcp/guide/cpp-scripting.md)
    EXPECT_EQ(wide.got[1], static_cast<uint32_t>(static_cast<wchar_t>(U'\U0001F600')));
    if constexpr (sizeof(wchar_t) == 4) {
        EXPECT_EQ(wide.got[1], 0x1F600u);
    } else {
        EXPECT_EQ(wide.got[1], 0xF600u);
    }
    Engine::onCharInput.call(U'b');
    EXPECT_EQ(current.got.size(), 2u) << "unsubscribed";
}

}  // namespace FunctionSubscribeCompatTest_cpp
