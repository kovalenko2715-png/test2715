// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LUAHOOKS_H
#define LUAHOOKS_H

// The game Lua state's one debug hook (docs/specs/script-debugging.md R19, R20, D8). Lua keeps a
// single hook per thread, so every user registers a client here instead of calling lua_sethook:
// the hang watchdog, eval_lua's timeout, render_ui_frames' timeout, the project test runner and
// breakpoints. With one client armed its callback is the hook itself (a line client pays nothing
// per line but its own test); with more, the hook is a dispatcher with the union of their masks and
// the smallest count, calling each count client at its own rate (in instructions) and each line,
// call or return client at every such event. Arming or disarming one client never touches another.
// No client armed: no hook. A coroutine runs under the main thread's hook from its next resume when
// the hooks involved are the engine's (engine/libs/lua/PATCHES.md 2): a hook a script set itself
// with debug.sethook is left alone.
//
// Main thread only, but for armAsync (the watchdog thread). A callback runs inside the hook (other
// hooks are off there); it may disarm clients and may raise a Lua error (luaL_error) to interrupt
// the code: the dispatcher keeps no state that an error would leave half done.

#include "Export.h"

#include <cstdint>

typedef struct lua_State lua_State;
struct lua_Debug;

namespace jasperengine::LuaHooks {

    enum class Client : uint8_t {
        Watchdog,         // LuaWatchdog: names the running function, interrupts a runaway call
        EvalTimeout,      // MCP eval_lua
        UiFrameTimeout,   // MCP render_ui_frames
        TestRunner,       // the project test runner's interrupt
        Breakpoints,      // LuaBreakpoints (line events)
        Count
    };

    using Callback = void (*)(lua_State* L, lua_Debug* ar);

    // mask: LUA_MASKCOUNT, LUA_MASKLINE, LUA_MASKCALL, LUA_MASKRET (any of them); count: the
    // instructions between two count calls (LUA_MASKCOUNT only, at least 1). Arming an armed client
    // replaces its mask, count and callback.
    JASPERENGINE_API void arm(Client client, int mask, int count, Callback callback);
    JASPERENGINE_API void disarm(Client client);
    JASPERENGINE_API bool armed(Client client);

    // A client installed alone (its callback is the hook) may give one thread a mask of its own:
    // breakpoints turn line events on only inside functions of files that have one. False (and
    // nothing changed) when the hook is the dispatcher or another client's.
    JASPERENGINE_API bool setThreadMask(lua_State* thread, Client client, int mask);

    // From any thread: the callback runs once, at the next instruction the main thread runs (a
    // count hook of 1 until then). The watchdog's way in while the main thread is stuck in Lua.
    JASPERENGINE_API void armAsync(Client client, Callback callback);

    // The main thread's hook into `thread` now (a thread that is called with lua_pcall rather than
    // resumed, which PATCHES.md 2 does not reach)
    JASPERENGINE_API void sync(lua_State* thread);

    // The game state was made (LuaBinding::createLuaState): the armed clients' hook goes on it
    JASPERENGINE_API void stateCreated();
    // The game state is about to close: nothing is installed any more (the arms are kept)
    JASPERENGINE_API void stateClosing();

    // the dispatcher (tests: lua_gethook(L) == LuaHooks::dispatcher() while a client is armed)
    JASPERENGINE_API void* dispatcher();

}

#endif // LUAHOOKS_H
