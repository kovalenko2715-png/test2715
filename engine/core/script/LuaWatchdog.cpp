// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LuaWatchdog.h"

#include "LuaBinding.h"
#include "LuaHooks.h"
#include "diag/HangWatchdog.h"
#include "lua.hpp"

#include <atomic>
#include <cstdio>

using namespace jasperengine;

namespace {

    std::atomic<uint64_t> interruptStalledMs{0};
    std::atomic<uint64_t> interruptCall{0};
    std::atomic<bool> interruptRaised{false};

    // "player.lua:12 update"
    void describe(lua_State* L, char* out, size_t capacity) {
        out[0] = '\0';
        lua_Debug info{};
        if (!lua_getstack(L, 0, &info) || !lua_getinfo(L, "Sln", &info)) return;
        std::snprintf(out, capacity, "%s:%d %s", info.short_src, info.currentline, info.name ? info.name : "?");
    }

    void locateHook(lua_State* L, lua_Debug*) {
        char where[128];
        describe(L, where, sizeof(where));
        diag::watchdog::setContext(diag::ContextSlot::Lua, where[0] ? where : "unknown function");
    }

    void interruptHook(lua_State* L, lua_Debug*) {
        // armed for a Lua call that returned before its next instruction (it was in C): the
        // call running now is another script's, which did not run past the limit
        if (diag::watchdog::luaCallNumber() != interruptCall.load(std::memory_order_acquire)) return;
        char where[128];
        describe(L, where, sizeof(where));
        interruptRaised.store(true, std::memory_order_release);
        // lua_pushfstring knows no precision: the text is made here
        char message[256];
        std::snprintf(message, sizeof(message), "script interrupted: %s ran for %.1f s without returning (hang watchdog)",
                      where[0] ? where : "a function", static_cast<double>(interruptStalledMs.load()) / 1000.0);
        luaL_error(L, "%s", message);
    }

}

void LuaWatchdog::attach() {
    diag::watchdog::LuaHooks hooks;
    // from the watchdog thread: once, at the main thread's next Lua instruction, beside any other
    // client of the hook (an eval timeout, breakpoints)
    hooks.locate = []() {
        if (LuaBinding::getLuaState()) LuaHooks::armAsync(LuaHooks::Client::Watchdog, locateHook);
    };
    hooks.interrupt = [](uint64_t ranMs, uint64_t call) {
        if (!LuaBinding::getLuaState()) return;
        interruptStalledMs.store(ranMs);
        interruptCall.store(call, std::memory_order_release);
        LuaHooks::armAsync(LuaHooks::Client::Watchdog, interruptHook);
    };
    diag::watchdog::setLuaHooks(std::move(hooks));
}

bool LuaWatchdog::takeInterrupt() {
    return interruptRaised.exchange(false, std::memory_order_acq_rel);
}
