// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef TESTS_JOBSTESTUTIL_H
#define TESTS_JOBSTESTUTIL_H

#include "jobs/JobSystem.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>

// Sanitizers slow the scheduler 5-50x: tests scale their iteration counts and time budgets.
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
    #define JE_TEST_SANITIZED 1
#elif defined(__has_feature)
    #if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
        #define JE_TEST_SANITIZED 1
    #endif
#endif
#ifndef JE_TEST_SANITIZED
    #define JE_TEST_SANITIZED 0
#endif

namespace testsupport {

    // `normal` iterations, or `sanitized` under a sanitizer.
    inline int scaled(int normal, int sanitized){
        return JE_TEST_SANITIZED ? sanitized : normal;
    }

    inline double timeScale(){
        return JE_TEST_SANITIZED ? 10.0 : 1.0;
    }

    // How long a test's wait for engine work may go without progress before the test fails
    // naming what it waited on: far above any passing wait (a cold program on a software GPU),
    // so only a hang reaches it, and a hang fails in minutes instead of running into the CI
    // step's limit with no test named (issue #1316). A hang guard, not a budget: always on.
    inline double hangGuardSeconds(){
        return 120.0 * timeScale();
    }

    // "0.2 s", "120 s": a guard in a failure message (a stream prints 0.20000000000000001)
    inline std::string secondsText(double seconds){
        char text[32];
        std::snprintf(text, sizeof(text), "%g s", seconds);
        return text;
    }

    // Runs `body`; a deadlock (still running after `seconds`) ends the process with a report,
    // since a hung test cannot be recovered.
    inline void runWithWatchdog(double seconds, const char* what, const std::function<void()>& body){
        jasperengine::jobs::Event done;
        std::thread watchdog([&done, seconds, what](){
            if (!done.waitFor(seconds * 1000.0)){
                std::fprintf(stderr, "WATCHDOG: '%s' did not finish within %.1f s (deadlock)\n", what, seconds);
                std::fflush(stderr);
                std::_Exit(3);
            }
        });
        body();
        done.set();
        watchdog.join();
    }

    inline void spinFor(double microseconds){
        const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds((int64_t)(microseconds * 1000.0));
        while (std::chrono::steady_clock::now() < end){
        }
    }

    inline double elapsedMs(std::chrono::steady_clock::time_point since){
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
    }

    // The worker-count parameter of the scheduler suites.
    inline std::string workersName(const ::testing::TestParamInfo<int>& info){
        return "workers" + std::to_string(info.param);
    }

    inline jasperengine::jobs::Config configFor(int workers){
        jasperengine::jobs::Config config;
        config.workers = workers;
        config.reserveForFrame = 0;
        config.detectWaitCycles = true;
        return config;
    }

    // A receipt for jobs already in one Background FIFO. Admission happens before
    // dequeue, so with one slot a marker cannot run beside an earlier job. Other
    // lanes, other gate classes, pre-admitted reads and later work are independent.
    class SingleBackgroundSlot {
    public:
        SingleBackgroundSlot(){ gate.setMaxOverride(1); }
        ~SingleBackgroundSlot(){ gate.setMaxOverride(previous); }

        // Returns once the marker itself has ended, not only its receipt: a test whose last
        // step is a drain would otherwise end with the marker still on a worker (issue #1346).
        // False, with a test failure naming what held the slot, when no marker ran alone within
        // guardSeconds (a job that keeps the only Background slot leaves the marker queued)
        bool drain(jasperengine::jobs::GateClass kind = jasperengine::jobs::GateClass::Default,
                   double guardSeconds = hangGuardSeconds()){
            const auto start = std::chrono::steady_clock::now();
            const auto remainingMs = [&](){ return guardSeconds * 1000.0 - elapsedMs(start); };
            int rounds = 0;
            int takenBeside = 0;
            for (;;){
                rounds++;
                int taken = -1;
                jasperengine::jobs::Event receipt;
                auto marker = system.submit([&]{
                    // A worker admitted under the old cap may still hold its slot.
                    taken = gate.taken();
                    receipt.set();
                }, {jasperengine::jobs::Lane::Background, kind, "background-marker"});
                if (marker.status() == jasperengine::jobs::TaskStatus::Cancelled){
                    ADD_FAILURE() << "SingleBackgroundSlot::drain: the job system cancelled its marker (is it shut down?)";
                    return false;
                }
                // The receipt first: a wait on a marker still queued could run it inline,
                // outside the gate. Once it has run on a worker the wait only parks
                if (system.isSingleThreaded()){
                    while (!receipt.isSet() && remainingMs() > 0.0) system.pump(5.0);
                } else {
                    receipt.waitFor(std::max(0.0, remainingMs()));
                }
                bool admitted = receipt.isSet();
                // a marker still queued never runs (it writes this frame's locals); one already
                // started ends at once
                if (!admitted && !marker.cancel()){
                    marker.wait();
                    admitted = receipt.isSet();
                }
                if (admitted){
                    marker.wait();
                    if (taken <= 1)
                        return true;
                    takenBeside = taken - 1;
                }
                if (remainingMs() <= 0.0){
                    ADD_FAILURE() << "SingleBackgroundSlot::drain("
                                  << (kind == jasperengine::jobs::GateClass::Heavy ? "Heavy" : "Default") << ") found no marker alone in "
                                  << secondsText(guardSeconds) << " (" << rounds << " rounds): "
                                  << (admitted ? "its last marker ran beside " + std::to_string(takenBeside) + " other Background slots taken"
                                               : std::string("its last marker was never admitted"))
                                  << "; the gate has " << gate.taken() << " slots taken (" << gate.heavyTaken() << " Heavy) of "
                                  << gate.maxBackground() << " (Heavy " << gate.heavyMax() << "), " << system.getWorkerCount() << " workers";
                    return false;
                }
            }
        }

    private:
        jasperengine::jobs::JobSystem& system = jasperengine::jobs::system();
        jasperengine::jobs::BackgroundGate& gate = system.getGate();
        int previous = gate.getMaxOverride();
    };

    // Occupies a worker until unblock(). On the Background lane with a SingleBackgroundSlot
    // this keeps new reads and parses queued regardless of the worker count.
    class WorkerBlocker {
    public:
        explicit WorkerBlocker(jasperengine::jobs::JobSystem& system, jasperengine::jobs::Lane lane = jasperengine::jobs::Lane::High){
            task = system.submit([this](){
                started.set();
                release.wait();
            }, {lane, jasperengine::jobs::GateClass::Default, "blocker"});
            if (system.getWorkerCount() > 0)
                started.wait();
        }
        ~WorkerBlocker(){ unblock(); }
        void unblock(){
            release.set();
            task.wait();
        }

    private:
        jasperengine::jobs::Event started;
        jasperengine::jobs::Event release;
        jasperengine::jobs::Task<void> task;
    };

}

#endif // TESTS_JOBSTESTUTIL_H
