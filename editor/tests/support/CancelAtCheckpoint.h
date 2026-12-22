// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <atomic>
#include <thread>

namespace jasperengine::editor::test {

    // Send a real cross-thread cancellation after work has started. Only this call's flag
    // can trigger it, and the sender finishes before the next cancellation check.
    struct CancelAtCheckpoint {
        std::atomic<bool> flag{false};

        CancelAtCheckpoint() { active = this; }
        ~CancelAtCheckpoint() { active = previous; }

        static void reach(const std::atomic<bool>* current) {
            if (active && current == &active->flag) {
                std::thread([target = active] { target->flag = true; }).join();
            }
        }

    private:
        static inline thread_local CancelAtCheckpoint* active = nullptr;
        CancelAtCheckpoint* previous = active;
    };

}
