// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef PLAYBREAK_H
#define PLAYBREAK_H

// A pause of the editor's Play at the end of the frame (Unity's Debug.Break;
// docs/specs/script-debugging.md R21, R25, D12): Lua's Debug.breakPlay() and a breakpoint hit ask
// for it, the editor takes the request after the engine's frame and pauses the playing scenes.
// Not enabled (exported games, the editor outside Play), a request does nothing.

#include "Export.h"

#include <cstdint>
#include <string>

namespace jasperengine::PlayBreak {

    // the editor while its Play runs
    JASPERENGINE_API void setEnabled(bool enabled);
    JASPERENGINE_API bool isEnabled();

    // false (nothing asked) when not enabled; the first reason of a frame is kept, with the
    // breakpoint hit that asked (LuaBreakpointHit::id; 0 none)
    JASPERENGINE_API bool request(const std::string& reason, uint64_t hit = 0);
    // the request since the last take, once; it becomes what the pause was for (pausedBy)
    JASPERENGINE_API bool take(std::string* reason = nullptr);
    // what the current pause was asked for by (the editor clears it once Play runs on): false when
    // the pause was not a PlayBreak's (the user's Pause, an error pause)
    JASPERENGINE_API bool pausedBy(std::string* reason = nullptr, uint64_t* hit = nullptr);
    JASPERENGINE_API void clearPausedBy();

}

#endif // PLAYBREAK_H
