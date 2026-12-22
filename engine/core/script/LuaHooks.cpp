// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LuaHooks.h"

#include "LuaBinding.h"
#include "lua.hpp"

#include <algorithm>
#include <atomic>
#include <climits>
#include <mutex>

using namespace jasperengine;

namespace {

    constexpr size_t kHookClients = static_cast<size_t>(LuaHooks::Client::Count);

    struct HookClientState {
        LuaHooks::Callback callback = nullptr;
        int mask = 0;
        int count = 0;
        // instructions counted toward this client's next count call
        int credit = 0;
    };

    // main thread
    HookClientState hookClients[kHookClients];
    // the one client installed as the hook itself (no dispatcher between Lua and it), or null
    LuaHooks::Callback hookDirect = nullptr;
    // every callback ever armed: the hooks the engine owns (engine/libs/lua/PATCHES.md 2), so a
    // thread still holding one of a client since disarmed is brought up to date at its resume
    constexpr size_t kOwnedHooks = 32;
    std::atomic<lua_Hook> hookOwned[kOwnedHooks];
    // any thread (armAsync)
    std::atomic<LuaHooks::Callback> hookAsyncCallbacks[kHookClients];
    std::atomic<bool> hookAsyncPending{false};
    // what installHooks() put on the main thread last (armAsync adds the count to it)
    std::atomic<int> hookInstalledMask{0};
    std::atomic<int> hookInstalledCount{0};
    // Lua's lua_sethook may be called from another thread while the VM runs, but two calls on one
    // lua_State at once write its hook fields together: every lua_sethook (and every read of the
    // hook settings) of the main thread's lua_State, here or in armAsync, holds this. Never held
    // while Lua runs, so the watchdog's armAsync waits at most for one lua_sethook.
    std::mutex hookMainMutex;

    void hookDispatch(lua_State* L, lua_Debug* ar);

    void rememberOwned(lua_Hook hook) {
        for (auto& slot : hookOwned) {
            lua_Hook seen = slot.load();
            if (seen == hook) return;
            if (!seen && slot.compare_exchange_strong(seen, hook)) return;
        }
    }

    int isOwnedHook(lua_Hook hook) {
        if (hook == hookDispatch) return 1;
        for (const auto& slot : hookOwned) {
            if (slot.load() == hook) return 1;
        }
        return 0;
    }

    // the steady hook (no pending async call) on one thread: none, the one client itself, or the
    // dispatcher. The main thread's lua_State only with hookMainMutex held.
    void putSteady(lua_State* target) {
        const int mask = hookInstalledMask.load();
        if (mask == 0) {
            lua_sethook(target, nullptr, 0, 0);
        } else if (hookDirect) {
            lua_sethook(target, hookDirect, mask, hookInstalledCount.load());
        } else {
            lua_sethook(target, hookDispatch, mask, hookInstalledCount.load());
        }
    }

    void installHooks() {
        int mask = 0;
        int count = INT_MAX;
        size_t armed = 0;
        LuaHooks::Callback only = nullptr;
        for (const HookClientState& client : hookClients) {
            if (!client.callback) continue;
            armed++;
            only = client.callback;
            mask |= client.mask;
            if (client.mask & LUA_MASKCOUNT) count = std::min(count, std::max(1, client.count));
        }
        if (!(mask & LUA_MASKCOUNT)) count = 0;
        // one client: it is the hook (a line client pays no dispatch per line)
        hookDirect = armed == 1 ? only : nullptr;
        hookInstalledMask.store(mask);
        hookInstalledCount.store(count);
        lua_State* L = LuaBinding::getLuaState();
        if (!L) return;
        std::lock_guard<std::mutex> lock(hookMainMutex);
        // an armAsync pending (it sets its flag and its hook under the lock) keeps its count of 1
        if (hookAsyncPending.load()) {
            lua_sethook(L, hookDispatch, mask | LUA_MASKCOUNT, 1);
        } else {
            putSteady(L);
        }
    }

    void callHookClient(LuaHooks::Callback callback, lua_State* L, lua_Debug* ar) {
        // the callback may raise (luaL_error): nothing of this frame needs unwinding
        callback(L, ar);
    }

    void hookDispatch(lua_State* L, lua_Debug* ar) {
        lua_State* main = LuaBinding::getLuaState();
        // a coroutine keeps the hook it was resumed with: it takes the steady settings at its next
        // event (a client disarmed meanwhile stops costing it anything). Compared with what
        // installHooks recorded, never with the main thread's fields (the watchdog thread may be
        // writing them)
        if (main && L != main && !hookAsyncPending.load() &&
            (hookDirect || lua_gethookmask(L) != hookInstalledMask.load() || lua_gethookcount(L) != hookInstalledCount.load())) {
            putSteady(L);
        }
        const int event = ar->event;
        if (event == LUA_HOOKCOUNT) {
            int ran = 1;
            bool pending = false;
            {
                // the main thread's count is the watchdog's to write too
                std::unique_lock<std::mutex> lock(hookMainMutex, std::defer_lock);
                if (L == main || hookAsyncPending.load()) lock.lock();
                ran = std::max(1, lua_gethookcount(L));
                // taken only under the lock, with the steady hook put back in the same hold
                pending = lock.owns_lock() && hookAsyncPending.exchange(false);
                // back to the steady hook first: a callback below may raise
                if (pending && main) putSteady(main);
            }
            if (pending) {
                if (L != main) putSteady(L);
                for (size_t i = 0; i < kHookClients; i++) {
                    if (LuaHooks::Callback callback = hookAsyncCallbacks[i].exchange(nullptr)) callHookClient(callback, L, ar);
                }
            }
            for (size_t i = 0; i < kHookClients; i++) {
                HookClientState& client = hookClients[i];
                if (!client.callback || !(client.mask & LUA_MASKCOUNT)) continue;
                client.credit += ran;
                if (client.credit < client.count) continue;
                client.credit = 0;
                callHookClient(client.callback, L, ar);
            }
            return;
        }
        int bit = 0;
        switch (event) {
            case LUA_HOOKLINE: bit = LUA_MASKLINE; break;
            case LUA_HOOKCALL:
            case LUA_HOOKTAILCALL: bit = LUA_MASKCALL; break;
            case LUA_HOOKRET: bit = LUA_MASKRET; break;
            default: return;
        }
        for (size_t i = 0; i < kHookClients; i++) {
            HookClientState& client = hookClients[i];
            if (client.callback && (client.mask & bit)) callHookClient(client.callback, L, ar);
        }
    }

}

void LuaHooks::arm(Client client, int mask, int count, Callback callback) {
    const size_t index = static_cast<size_t>(client);
    if (index >= kHookClients) return;
    HookClientState& state = hookClients[index];
    state.callback = mask ? callback : nullptr;
    state.mask = callback ? mask : 0;
    state.count = std::max(1, count);
    state.credit = 0;
    if (state.callback) rememberOwned(state.callback);
    installHooks();
}

void LuaHooks::disarm(Client client) {
    const size_t index = static_cast<size_t>(client);
    if (index >= kHookClients || !hookClients[index].callback) return;
    hookClients[index] = HookClientState();
    installHooks();
}

bool LuaHooks::armed(Client client) {
    const size_t index = static_cast<size_t>(client);
    return index < kHookClients && hookClients[index].callback != nullptr;
}

bool LuaHooks::setThreadMask(lua_State* thread, Client client, int mask) {
    const size_t index = static_cast<size_t>(client);
    if (index >= kHookClients || !thread || !hookDirect || hookClients[index].callback != hookDirect) return false;
    std::unique_lock<std::mutex> lock(hookMainMutex, std::defer_lock);
    if (thread == LuaBinding::getLuaState()) lock.lock();
    if (hookAsyncPending.load() || lua_gethook(thread) != hookDirect) return false;
    if (lua_gethookmask(thread) != mask) lua_sethook(thread, hookDirect, mask, hookInstalledCount.load());
    return true;
}

void LuaHooks::armAsync(Client client, Callback callback) {
    const size_t index = static_cast<size_t>(client);
    if (index >= kHookClients || !callback) return;
    // the one lua_sethook made from another thread, as Lua allows (engine/libs/lua/ldebug.c), with
    // the main thread's own lua_sethook calls kept out while it writes
    std::lock_guard<std::mutex> lock(hookMainMutex);
    hookAsyncCallbacks[index].store(callback);
    hookAsyncPending.store(true);
    if (lua_State* L = LuaBinding::getLuaState()) lua_sethook(L, hookDispatch, hookInstalledMask.load() | LUA_MASKCOUNT, 1);
}

void LuaHooks::sync(lua_State* thread) {
    lua_State* main = LuaBinding::getLuaState();
    if (!thread || !main || thread == main) return;
    std::lock_guard<std::mutex> lock(hookMainMutex);
    lua_sethook(thread, lua_gethook(main), lua_gethookmask(main), lua_gethookcount(main));
}

void LuaHooks::stateCreated() {
    if (lua_State* L = LuaBinding::getLuaState()) lua_setownedhook(L, isOwnedHook);
    installHooks();
}

void LuaHooks::stateClosing() {
    std::lock_guard<std::mutex> lock(hookMainMutex);
    if (lua_State* L = LuaBinding::getLuaState()) lua_sethook(L, nullptr, 0, 0);
    hookAsyncPending.store(false);
    for (auto& callback : hookAsyncCallbacks) callback.store(nullptr);
}

void* LuaHooks::dispatcher() {
    return reinterpret_cast<void*>(&hookDispatch);
}
