// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BackgroundRelease.h"

#include "jobs/JobSystem.h"

#include <mutex>
#include <vector>

using namespace jasperengine;

namespace {

    // A strand on the Background lane: the frees happen one batch at a time on a worker,
    // never on a thread of their own. One per job system: a new engine run in the same process
    // (a recreated Android activity, a test that restarts the job system) gets a strand of its
    // own, where one made on the shut-down system would free everything on the caller from then
    // on. Never destroyed (nor their mutex): commands (and what they hold) may be freed during
    // static destruction; once the job system is shut down a release frees on the caller.
    jobs::SerialQueue& releaser() {
        static std::mutex* mutex = new std::mutex();
        static jobs::SerialQueue* queue = nullptr;
        static jobs::JobSystem* queueSystem = nullptr;
        jobs::JobSystem* current = &jobs::system();
        std::lock_guard<std::mutex> lock(*mutex);
        if (!queue || queueSystem != current) {
            // the replaced one is kept where LeakSanitizer sees it, like the shut-down system it is on:
            // a thread may still push to it through the reference it was handed
            static std::vector<jobs::SerialQueue*>* retired = new std::vector<jobs::SerialQueue*>();
            if (queue)
                retired->push_back(queue);
            queue = new jobs::SerialQueue("background-release", jobs::Lane::Background, jobs::GateClass::Default, current);
            queueSystem = current;
        }
        return *queue;
    }

}

#ifdef JASPERENGINE_TEST_RECEIPTS
size_t editor::BackgroundRelease::pendingForTesting() {
    return releaser().pendingCount();
}
#endif

void editor::BackgroundRelease::push(std::shared_ptr<void> holder) {
    // the job owns the last reference; it is dropped when the job ends
    releaser().push([holder = std::move(holder)]() mutable { holder.reset(); });
}
