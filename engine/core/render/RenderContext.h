// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef RenderContext_h
#define RenderContext_h

#include "render/SystemRender.h"

#include <atomic>
#include <cstdint>

namespace jasperengine {

    // Whether a GPU handle stamped with `context` (SystemRender::getContextId when it was made)
    // belongs to the current render context. Inline: the backends' wrappers ask it on every handle
    // fetch and draw, so it is one load of the counter, not a call
    inline bool isCurrentRenderContext(uint64_t context){
        static const std::atomic<uint64_t>& counter = SystemRender::getContextCounter();
        return context == counter.load(std::memory_order_relaxed);
    }

}

#endif /* RenderContext_h */
