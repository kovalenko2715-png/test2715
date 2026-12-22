// SPDX-License-Identifier: MIT

#pragma once

#include "jobs/Primitives.h"
#include "physics/ConvexDecomposition.h"

namespace jasperengine {

    // One permit per job. A rejected mesh still produces a terminal receipt. The cache joins
    // its worker before any of the semaphores are destroyed.
    struct DecompositionReceipts {
        enum Hold { Progress, Publish, Unblocked };
        const Hold hold;
        jobs::Semaphore entered, permit, finished;
        bool paused = false;  // worker only
        ConvexDecompositionCache cache;

        explicit DecompositionReceipts(Hold point = Progress, std::string directory = ""):
            hold(point), cache(directory) { attach(); }

        void pause() {
            paused = true;
            entered.release();
            permit.acquire();
        }

        void complete() {
            if (!paused) entered.release();  // failed before V-HACD or the disk write
            paused = false;
            finished.release();
        }

        // The worker has no receipt if a regression loses a request.
        bool started() { return entered.tryAcquireFor(5000); }
        bool completed() { return finished.tryAcquireFor(5000); }

        void finishOne() {
            permit.release();
            finished.acquire();
        }

    private:
        JASPERENGINE_API void attach();
    };

}
