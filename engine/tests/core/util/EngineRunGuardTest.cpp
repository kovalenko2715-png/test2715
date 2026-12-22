// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// At most one engine run in a process (EngineRunGuard): a second start is refused while one is
// live, also when several threads start together, and a run may start again once it ended.

#include <gtest/gtest.h>

#include "jobs/Primitives.h"
#include "util/EngineRunGuard.h"

#include <atomic>
#include <thread>
#include <vector>

namespace EngineRunGuardTest_cpp {

using namespace jasperengine;

TEST(EngineRunGuard, ASecondRunIsRefusedWhileOneIsLive) {
    ASSERT_EQ(EngineRunGuard::liveRuns(), 0);
    ASSERT_TRUE(EngineRunGuard::tryEnter());
    EXPECT_FALSE(EngineRunGuard::tryEnter());
    EXPECT_EQ(EngineRunGuard::liveRuns(), 1);
    EngineRunGuard::leave();
    EXPECT_EQ(EngineRunGuard::liveRuns(), 0);
    // the next activity's run, once the first has ended
    EXPECT_TRUE(EngineRunGuard::tryEnter());
    EngineRunGuard::leave();
}

TEST(EngineRunGuard, ThreadsStartingTogetherGetOneRun) {
    ASSERT_EQ(EngineRunGuard::liveRuns(), 0);
    jobs::Semaphore ready;
    jobs::Event go;
    std::atomic<int> started{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; i++) {
        threads.emplace_back([&]() {
            ready.release();
            go.wait();
            if (EngineRunGuard::tryEnter()) started++;
        });
    }
    for (size_t i = 0; i < threads.size(); i++) ready.acquire();
    go.set();
    for (std::thread& thread : threads) thread.join();
    EXPECT_EQ(started.load(), 1);
    EXPECT_EQ(EngineRunGuard::liveRuns(), 1);
    EngineRunGuard::leave();
}

}  // namespace EngineRunGuardTest_cpp
