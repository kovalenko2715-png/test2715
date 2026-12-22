// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VcsStatusPoller (docs/specs/S29-version-control.md R5, AC4), the cases of OpenEngine's
// VCSStatusPollerTests (Tests/Editor/VCSStatusPollerTests.cpp, MIT, Copyright (c) 2026 Gamecrafters
// Guild Limited and contributors; NOTICE.md) ported. The interval is an hour, so every poll after
// the first one comes from a wake.

#include "vcs/VcsStatusPoller.h"

#include "LogCapture.h"
#include "Out.h"
#include "jobs/Primitives.h"
#include "support/ManualClock.h"
#include "VcsActivity.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace jasperengine::editor::vcs {

    struct VcsStatusPollerTestAccess {
        static bool wakePending(VcsStatusPoller& poller) {
            std::lock_guard<std::mutex> lock(poller.mutex);
            return poller.wakeRequested;
        }

        static bool waitForStop(VcsStatusPoller& poller, double guardMs) {
            std::unique_lock<std::mutex> lock(poller.mutex);
            const auto guard = std::chrono::duration<double, std::milli>(guardMs);
            return poller.wakeCondition.wait_for(lock, guard, [&] { return poller.isStopping(); });
        }
    };

}

namespace VcsStatusPollerTest_cpp {

using namespace jasperengine::editor;
using namespace jasperengine::editor::vcs;
using jasperengine::jobs::Semaphore;

namespace {

    constexpr int kNeverSeconds = 3600;
    constexpr double kPollTimeoutMs = 5000.0;

}

TEST(VcsStatusPoller, WakePollsBeforeTheInterval) {
    std::atomic<int> polls{0};
    Semaphore polled;
    VcsStatusPoller poller;
    poller.setIntervalSeconds(kNeverSeconds);
    poller.start("je-vcs-test", [&] { ++polls; polled.release(); });
    ASSERT_TRUE(polled.tryAcquireFor(kPollTimeoutMs));
    poller.wake();
    ASSERT_TRUE(polled.tryAcquireFor(kPollTimeoutMs));
    poller.stop();
    EXPECT_EQ(polls.load(), 2);
}

TEST(VcsStatusPoller, BurstOfWakesCollapsesIntoAtMostTwoPolls) {
    using Ms = std::chrono::milliseconds;
    std::vector<Ms> polls;
    int wakes = 0;
    Semaphore drained;
    VcsStatusPoller poller;
    poller.setIntervalSeconds(kNeverSeconds);
    poller.start("je-vcs-test", [&] {
        thread_local jasperengine::test::ManualClock clock;
        polls.push_back(clock.elapsed);
        if (polls.size() != 1) return;
        // AC4: run the same 20 wakes at 5..100 ms even if the cooldown is missing.
        jasperengine::editor::test::vcsTick = [&] {
            clock.elapsed += Ms(5);
            if (clock.elapsed <= Ms(100)) {
                ++wakes;
                poller.wake();
            }
            if (clock.elapsed <= Ms(1100)) return true;  // past both R5 cooldowns
            drained.release();
            return false;
        };
    });
    ASSERT_TRUE(drained.tryAcquireFor(kPollTimeoutMs));
    EXPECT_FALSE(VcsStatusPollerTestAccess::wakePending(poller));
    poller.stop();
    EXPECT_EQ(wakes, 20);
    EXPECT_EQ(polls, (std::vector<Ms>{Ms(0), Ms(5), Ms(505)})) << "startup, immediate wake and one follow-up";
}

TEST(VcsStatusPoller, StopJoinsAndIgnoresLaterWakes) {
    std::atomic<int> polls{0};
    Semaphore polled;
    VcsStatusPoller poller;
    poller.setIntervalSeconds(kNeverSeconds);
    poller.start("je-vcs-test", [&] { ++polls; polled.release(); });
    ASSERT_TRUE(polled.tryAcquireFor(kPollTimeoutMs));
    EXPECT_FALSE(poller.isStopping());
    poller.stop();
    EXPECT_TRUE(poller.isStopping());
    EXPECT_FALSE(poller.isRunning());
    const int pollsAtStop = polls.load();
    poller.wake();
    EXPECT_FALSE(poller.isRunning());
    poller.stop();   // join any work a wake wrongly started
    EXPECT_EQ(polls.load(), pollsAtStop);
}

TEST(VcsStatusPoller, StopDuringAPollJoins) {
    std::atomic<int> started{0};
    std::atomic<int> finished{0};
    Semaphore polled;
    VcsStatusPoller poller;
    poller.setIntervalSeconds(kNeverSeconds);
    poller.start("je-vcs-test", [&] {
        ++started;
        polled.release();
        // The callback stays in flight until stop() asks it to finish.
        if (VcsStatusPollerTestAccess::waitForStop(poller, kPollTimeoutMs)) ++finished;
    });
    ASSERT_TRUE(polled.tryAcquireFor(kPollTimeoutMs));
    // the poll in progress finishes before stop() returns, and none starts after it
    poller.stop();
    EXPECT_EQ(finished.load(), started.load());
    EXPECT_EQ(started.load(), 1);
    EXPECT_FALSE(poller.isRunning());
}

TEST(VcsStatusPoller, ThrowingPollIsLoggedAndPollingContinues) {
    jasperengine::test::LogCapture log;
    std::atomic<int> polls{0};
    Semaphore polled;
    VcsStatusPoller poller;
    poller.setIntervalSeconds(kNeverSeconds);
    poller.start("je-vcs-test", [&] {
        ++polls;
        polled.release();
        if (polls == 1) throw std::runtime_error("status command failed");
    });
    ASSERT_TRUE(polled.tryAcquireFor(kPollTimeoutMs));
    poller.wake();
    ASSERT_TRUE(polled.tryAcquireFor(kPollTimeoutMs));
    poller.stop();
    EXPECT_EQ(log.count(D_LOG_WARN, "je-vcs-test: status poll failed: status command failed"), 1u);
}

TEST(VcsStatusPoller, NonPositiveIntervalRestoresTheDefault) {
    VcsStatusPoller poller;
    poller.setIntervalSeconds(30);
    EXPECT_EQ(poller.getIntervalSeconds(), 30);
    poller.setIntervalSeconds(0);
    EXPECT_EQ(poller.getIntervalSeconds(), VcsStatusPoller::kDefaultIntervalSeconds);
}

}  // namespace VcsStatusPollerTest_cpp
