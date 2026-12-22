// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// Ported from OpenEngine's VCSStatusPoller.cpp (MIT, Copyright (c) 2026 Gamecrafters Guild Limited
// and contributors; NOTICE.md).

#include "vcs/VcsStatusPoller.h"
#ifdef JASPERENGINE_TEST_RECEIPTS
    #include "../tests/vcs/VcsActivity.h"
    #include "../../engine/tests/core/support/ManualClock.h"
#endif

#include "Out.h"
#include "thread/ThreadUtil.h"

#include <exception>
#include <utility>

namespace jasperengine::editor::vcs {

VcsStatusPoller::~VcsStatusPoller() {
    stop();
}

void VcsStatusPoller::start(std::string name, PollFunction function) {
    stop();
    threadName = std::move(name);
    poll = std::move(function);
    {
        std::lock_guard<std::mutex> lock(mutex);
        stopping = false;
        wakeRequested = false;
    }
    thread = std::thread(&VcsStatusPoller::run, this);
}

void VcsStatusPoller::stop() {
    {
        // set under the lock so the poll thread cannot miss the notify between testing its
        // wait predicate and blocking
        std::lock_guard<std::mutex> lock(mutex);
        stopping = true;
    }
    wakeCondition.notify_all();
    if (thread.joinable()) thread.join();
}

void VcsStatusPoller::wake() {
    {
        // tested under the lock so a stop() racing this call cannot leave the request set for
        // the next start() to act on
        std::lock_guard<std::mutex> lock(mutex);
        if (stopping) return;
        wakeRequested = true;
    }
    wakeCondition.notify_one();
}

void VcsStatusPoller::setIntervalSeconds(int seconds) {
    intervalSeconds = seconds > 0 ? seconds : kDefaultIntervalSeconds;
}

void VcsStatusPoller::run() {
    ::jasperengine::thread::setCurrentName(threadName.c_str());
    if (!stopping) pollOnce();
    while (!stopping) {
        const bool woken = waitForNextPoll();
        if (stopping) break;
        pollOnce();
        if (woken) waitForCooldown();
    }
}

void VcsStatusPoller::pollOnce() {
    try {
        poll();
    } catch (const std::exception& e) {
        Out::warning("%s: status poll failed: %s", threadName.c_str(), e.what());
    } catch (...) {
        Out::warning("%s: status poll failed with an unknown error", threadName.c_str());
    }
}

template<class Duration, class Ready>
static void waitForVcsPoll(std::condition_variable& cv, std::unique_lock<std::mutex>& lock, Duration duration, Ready ready) {
#ifdef JASPERENGINE_TEST_RECEIPTS
    if (test::vcsTick) {
        const auto until = jasperengine::test::ManualClock::now() + duration;
        while (!ready() && jasperengine::test::ManualClock::now() < until) {
            lock.unlock();  // wake() takes this lock, just as when the condition variable waits
            const bool more = test::vcsTick();
            lock.lock();
            if (!more) return cv.wait(lock, ready);
        }
        return;
    }
#endif
    cv.wait_for(lock, duration, ready);
}

bool VcsStatusPoller::waitForNextPoll() {
    std::unique_lock<std::mutex> lock(mutex);
    const auto interval = std::chrono::seconds(intervalSeconds.load());
    waitForVcsPoll(wakeCondition, lock, interval, [this] { return stopping.load() || wakeRequested; });
    const bool woken = wakeRequested;
    wakeRequested = false;
    return woken;
}

void VcsStatusPoller::waitForCooldown() {
    // leaves wakeRequested alone: a wake during the cooldown makes the next waitForNextPoll
    // return at once
    std::unique_lock<std::mutex> lock(mutex);
    waitForVcsPoll(wakeCondition, lock, kWakeCooldown, [this] { return stopping.load(); });
}

}
