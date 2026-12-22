// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <atomic>

namespace jasperengine {

    // At most one engine run in a process. Android starts a run per MainActivity instance (one
    // native thread each), and a relaunch with CLEAR_TASK creates the new instance before the old
    // one's run has ended: a second run on the same process-wide state (the ECS, the HTML UI, the
    // text input) crashed. A run starts only through tryEnter; one that is refused starts nothing.
    class EngineRunGuard {
    public:
        // true: this caller holds the run and must call leave() when it ends
        static bool tryEnter() {
            int expected = 0;
            return live().compare_exchange_strong(expected, 1);
        }

        static void leave() {
            live().store(0);
        }

        static int liveRuns() {
            return live().load();
        }

    private:
        static std::atomic<int>& live() {
            static std::atomic<int> runs{0};
            return runs;
        }
    };

}
