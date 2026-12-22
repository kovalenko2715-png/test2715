// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "debug/PlayBreak.h"

#include <atomic>

using namespace jasperengine;

namespace {
    std::atomic<bool> playBreakEnabled{false};
    // main thread
    bool playBreakPending = false;
    std::string playBreakReason;
    uint64_t playBreakHit = 0;
    // the pause the last take caused
    bool playBreakPaused = false;
    std::string playBreakPausedReason;
    uint64_t playBreakPausedHit = 0;
}

void PlayBreak::setEnabled(bool enabled) {
    playBreakEnabled.store(enabled, std::memory_order_relaxed);
    if (!enabled) {
        playBreakPending = false;
        playBreakReason.clear();
        clearPausedBy();
    }
}

bool PlayBreak::isEnabled() {
    return playBreakEnabled.load(std::memory_order_relaxed);
}

bool PlayBreak::request(const std::string& reason, uint64_t hit) {
    if (!isEnabled()) return false;
    if (!playBreakPending) {
        playBreakPending = true;
        playBreakReason = reason;
        playBreakHit = hit;
    }
    return true;
}

bool PlayBreak::take(std::string* reason) {
    if (!playBreakPending) return false;
    playBreakPending = false;
    if (reason) *reason = playBreakReason;
    playBreakPaused = true;
    playBreakPausedReason = playBreakReason;
    playBreakPausedHit = playBreakHit;
    playBreakReason.clear();
    playBreakHit = 0;
    return true;
}

bool PlayBreak::pausedBy(std::string* reason, uint64_t* hit) {
    if (!playBreakPaused) return false;
    if (reason) *reason = playBreakPausedReason;
    if (hit) *hit = playBreakPausedHit;
    return true;
}

void PlayBreak::clearPausedBy() {
    playBreakPaused = false;
    playBreakPausedReason.clear();
    playBreakPausedHit = 0;
}
