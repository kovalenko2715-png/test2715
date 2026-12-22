// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The arming, re-report, shutdown-window and job-system cases are ported from OpenEngine's
// Tests/Editor/MainThreadHangWatchdogTests.cpp, Copyright (c) 2026 Gamecrafters Guild Limited and
// contributors, MIT License. See NOTICE.md.

#include "diag/HangWatchdog.h"
#include "jobs/JobSystem.h"
#include "jobs/Primitives.h"
#include "support/AllocationCounter.h"
#include "support/AsyncReceipts.h"

#include <gtest/gtest.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <pthread.h>
#include <signal.h>
#endif

#include <cstddef>
#include <cstdio>
#include <cstdlib>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace HangWatchdogTest_cpp {

using namespace jasperengine;
using namespace jasperengine::diag;

// Exported by the test binary so dladdr can name the interrupted main-thread frame.
#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
void stallFunctionOfTheTest(jobs::Event& reported) {
    reported.waitFor(700.0);
    std::atomic_signal_fence(std::memory_order_seq_cst);
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
// Waits with every signal but the faults masked: the capture signal stays pending, as on a main
// thread the kernel holds where no handler runs
__attribute__((noinline)) void stallMaskedOfTheTest(jobs::Event& reported) {
    sigset_t all, previous;
    sigfillset(&all);
    for (int fault : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP}) sigdelset(&all, fault);
    pthread_sigmask(SIG_BLOCK, &all, &previous);
    reported.waitFor(10000.0);
    pthread_sigmask(SIG_SETMASK, &previous, nullptr);
}
#endif

namespace {

    constexpr uint64_t kMs = 1000000;

    // A watchdog without its thread (pollMs 0) on a clock the test moves
    class ManualWatchdog {
    public:
        explicit ManualWatchdog(uint32_t thresholdMs = 200, uint32_t shutdownMs = 1000) {
            WatchdogConfig config;
            config.thresholdMs = thresholdMs;
            config.shutdownMs = shutdownMs;
            config.pollMs = 0;
            config.product = "HangWatchdogTest";
            config.clock = [this]() { return now.load(); };
            config.cpuClock = [this]() { return cpu.load(); };
            config.onReport = [this](const HangReport& report) {
                std::lock_guard<std::mutex> lock(mutex);
                (report.recovered ? recoveries : reports).push_back(report);
            };
            watchdog::start(config);
        }
        ~ManualWatchdog() { watchdog::stop(); }

        // the main thread ran all the time since the last poll
        void at(uint64_t ms) {
            cpu.store(cpu.load() + (ms * kMs - now.load()));
            now.store(ms * kMs);
            watchdog::poll();
        }
        // the host did not run the process since the last poll
        void descheduledUntil(uint64_t ms) {
            now.store(ms * kMs);
            watchdog::poll();
        }

        std::vector<HangReport> reportsSoFar() {
            std::lock_guard<std::mutex> lock(mutex);
            return reports;
        }
        size_t recoveredCount() {
            std::lock_guard<std::mutex> lock(mutex);
            return recoveries.size();
        }

    private:
        std::atomic<uint64_t> now{0};
        std::atomic<uint64_t> cpu{0};
        std::mutex mutex;
        std::vector<HangReport> reports;
        std::vector<HangReport> recoveries;
    };

    void setEnvironment(const char* name, const char* value) {
#if defined(_WIN32)
        _putenv_s(name, value ? value : "");
#else
        if (value) ::setenv(name, value, 1);
        else ::unsetenv(name);
#endif
    }

}

TEST(HangWatchdog, InjectedStallReports) {
    jobs::Event reported, sampled, recovered;
    std::vector<HangReport> reports;
    size_t recoveries = 0;
    bool sawUnresponsive = false;
    WatchdogConfig config;
    config.thresholdMs = 200;
    config.pollMs = 20;
    config.onReport = [&](const HangReport& report) {
        if (report.recovered) {
            recoveries++;
            recovered.set();
        } else {
            reports.push_back(report);
            sawUnresponsive = !watchdog::health().responsive;
            reported.set();
            // The main thread must be able to report recovery before the next poll.
            sampled.wait();
        }
    };
    watchdog::start(config);
    // On Windows the stack names its frames once the symbols have loaded.
    const bool ready = watchdog::detail::waitForSymbolsForTest(std::chrono::seconds(120));
    if (!ready) {
        sampled.set();
        watchdog::stop();
    }
    ASSERT_TRUE(ready);
    {
        PhaseScope phase("test:stall");
        heartbeat();
        stallFunctionOfTheTest(reported);
    }
    const HealthSnapshot stalled = watchdog::health();
    heartbeat();
    const HealthSnapshot alive = watchdog::health();
    sampled.set();
    recovered.waitFor(1000.0);
    watchdog::stop();

    ASSERT_EQ(reports.size(), 1u);
    EXPECT_GE(reports[0].stalledMs, 200u);
    EXPECT_EQ(reports[0].phase, "test:stall");
    EXPECT_NE(reports[0].text.find("phase: test:stall"), std::string::npos);
    EXPECT_NE(reports[0].text.find("stack:\n"), std::string::npos);
    EXPECT_NE(reports[0].text.find("stallFunctionOfTheTest"), std::string::npos) << reports[0].text;
    EXPECT_EQ(recoveries, 1u);
    EXPECT_FALSE(stalled.responsive);
    EXPECT_GE(stalled.stalledMs, 200u);
    EXPECT_TRUE(alive.responsive) << "the main thread beat again: alive before the watchdog polls";
    EXPECT_EQ(alive.stalledMs, 0u);
    EXPECT_TRUE(sawUnresponsive) << "health() answers from another thread while the main thread stalls";
}

TEST(HangWatchdog, SteadyBeatsNeverReport) {
    ManualWatchdog dog;
    for (uint64_t ms = 0; ms < 900; ms += 50) {
        heartbeat();
        dog.at(ms);
        dog.at(ms + 20);
        dog.at(ms + 40);
    }
    EXPECT_TRUE(dog.reportsSoFar().empty());
    EXPECT_EQ(dog.recoveredCount(), 0u);
}

TEST(HangWatchdog, NotArmedBeforeFirstBeat) {
    ManualWatchdog dog;
    dog.at(0);
    dog.at(10000);
    EXPECT_TRUE(dog.reportsSoFar().empty()) << "startup without a heartbeat never reports";
    heartbeat();
    dog.at(10010);
    dog.at(10500);
    EXPECT_EQ(dog.reportsSoFar().size(), 1u);
}

TEST(HangWatchdog, ReReportsEvery5s) {
    ManualWatchdog dog;
    heartbeat();
    dog.at(1000);
    dog.at(1300);
    ASSERT_EQ(dog.reportsSoFar().size(), 1u);
    dog.at(2000);
    dog.at(6290);
    EXPECT_EQ(dog.reportsSoFar().size(), 1u) << "not again within 5 s";
    dog.at(6310);
    ASSERT_EQ(dog.reportsSoFar().size(), 2u);
    EXPECT_GE(dog.reportsSoFar()[1].stalledMs, 5300u);
    heartbeat();
    dog.at(7000);
    EXPECT_EQ(dog.recoveredCount(), 1u) << "one recovered line per stall";
    EXPECT_EQ(dog.reportsSoFar()[0].index, 1u);
    EXPECT_EQ(dog.reportsSoFar()[1].index, 2u);
}

TEST(HangWatchdog, BusyScopeRaisesBudget) {
    ManualWatchdog dog;
    heartbeat();
    dog.at(0);
    {
        BusyScope scope("Importing model.glb", 2000);
        dog.at(700);
        EXPECT_TRUE(dog.reportsSoFar().empty()) << "inside the scope's budget";
        dog.at(2500);
        ASSERT_EQ(dog.reportsSoFar().size(), 1u);
        const HangReport report = dog.reportsSoFar()[0];
        ASSERT_EQ(report.busyScopes.size(), 1u);
        EXPECT_EQ(report.busyScopes[0], "Importing model.glb");
        EXPECT_EQ(report.thresholdMs, 2000u);
        EXPECT_NE(report.text.find("busy_scopes: Importing model.glb"), std::string::npos);
    }
}

TEST(HangWatchdog, NestedScopesListedInnermostLast) {
    ManualWatchdog dog;
    heartbeat();
    dog.at(0);
    BusyScope outer("Loading project", 1000);
    BusyScope inner("Importing model.glb", 500);
    dog.at(1200);
    ASSERT_EQ(dog.reportsSoFar().size(), 1u);
    const std::vector<std::string> scopes = dog.reportsSoFar()[0].busyScopes;
    ASSERT_EQ(scopes.size(), 2u);
    EXPECT_EQ(scopes[0], "Loading project");
    EXPECT_EQ(scopes[1], "Importing model.glb");
    EXPECT_EQ(dog.reportsSoFar()[0].thresholdMs, 1000u) << "the largest budget of the stack";
}

TEST(HangWatchdog, BusyScopeNeverSilences) {
    ManualWatchdog dog;
    heartbeat();
    dog.at(0);
    BusyScope scope("Importing model.glb");
    dog.at(119000);
    EXPECT_TRUE(dog.reportsSoFar().empty());
    dog.at(121000);
    EXPECT_EQ(dog.reportsSoFar().size(), 1u) << "a wedged import still reports past its 120 s budget";
}

TEST(HangWatchdog, UnlimitedScopeDoesNotReport) {
    ManualWatchdog dog;
    heartbeat();
    dog.at(0);
    BusyScope dialog("Open File dialog", 0);
    dog.at(600000);
    EXPECT_TRUE(dog.reportsSoFar().empty());
}

TEST(HangWatchdog, ShutdownWindowReports) {
    ManualWatchdog dog(200, 1000);
    heartbeat();
    dog.at(0);
    watchdog::beginShutdownWatch();
    dog.at(10);
    dog.at(800);
    EXPECT_TRUE(dog.reportsSoFar().empty()) << "within the shutdown window";
    dog.at(1200);
    ASSERT_EQ(dog.reportsSoFar().size(), 1u);
    EXPECT_TRUE(dog.reportsSoFar()[0].shutdown);
    EXPECT_EQ(dog.reportsSoFar()[0].phase, "shutdown");
}

TEST(HangWatchdog, HealthyTeardownSilent) {
    {
        ManualWatchdog dog(200, 1000);
        heartbeat();
        dog.at(0);
        watchdog::beginShutdownWatch();
        dog.at(10);
        dog.at(400);
        EXPECT_TRUE(dog.reportsSoFar().empty());
    }
    EXPECT_FALSE(watchdog::isRunning());
}

TEST(HangWatchdog, JobSystemNotReadAfterBeginShutdownWatch) {
    ManualWatchdog dog(200, 1000);
    heartbeat();
    dog.at(0);
    watchdog::beginShutdownWatch();
    dog.at(10);
    dog.at(1500);
    ASSERT_EQ(dog.reportsSoFar().size(), 1u);
    EXPECT_NE(dog.reportsSoFar()[0].text.find("job system: not read"), std::string::npos);
}

TEST(HangWatchdog, ReportsJobOccupancy) {
    jobs::Config config;
    config.workers = 2;
    jobs::JobSystem system(config);
    jobs::Event occupied, release;
    std::atomic<int> started{0};
    auto block = [&]() {
        if (++started == 2) occupied.set();
        release.wait();
    };
    jobs::SubmitOptions a;
    a.name = "occupancy job A";
    jobs::SubmitOptions b;
    b.name = "occupancy job B";
    auto first = system.submit(block, a);
    auto second = system.submit(block, b);
    const bool bothRunning = occupied.waitFor(1000.0);
    std::vector<HangReport> reports;
    {
        ManualWatchdog dog;
        heartbeat();
        dog.at(0);
        dog.at(500);
        reports = dog.reportsSoFar();
    }
    release.set();
    first.wait();
    second.wait();
    ASSERT_TRUE(bothRunning);
    ASSERT_EQ(started.load(), 2);
    ASSERT_EQ(reports.size(), 1u);
    const std::string& text = reports[0].text;
    EXPECT_NE(text.find("occupancy job A for "), std::string::npos) << text;
    EXPECT_NE(text.find("occupancy job B for "), std::string::npos) << text;
}

// #1394: the main thread took its job slot on its first job, so a stall in the editor's first
// frames, after Engine::systemInit marked it but before any job, was reported without a main
// thread in the job list. A fresh thread is the main thread here: it touches the job system only
// through markMainThread, and the watchdog polls from another thread, as its own thread does. The
// binary's main() ran Engine::systemInit, so its thread is listed as a main thread too.
TEST(HangWatchdog, MainThreadIsListedBeforeItsFirstJob) {
    std::optional<ManualWatchdog> dog;
    std::mutex mutex;
    std::condition_variable changed;
    bool watched = false;
    bool done = false;
    std::thread mainThread([&]() {
        jobs::markMainThread();
        dog.emplace();
        std::unique_lock<std::mutex> lock(mutex);
        watched = true;
        changed.notify_all();
        changed.wait(lock, [&]() { return done; });
    });
    {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [&]() { return watched; });
    }
    heartbeat();
    dog->at(0);
    dog->at(500);
    const std::vector<HangReport> reports = dog->reportsSoFar();
    dog.reset();
    {
        std::lock_guard<std::mutex> lock(mutex);
        done = true;
    }
    changed.notify_all();
    mainThread.join();
    ASSERT_EQ(reports.size(), 1u);
    std::vector<jobs::ThreadOccupancy> threads(64);
    threads.resize(jobs::snapshotOccupancy(threads.data(), threads.size()));
    const auto others = std::count_if(threads.begin(), threads.end(),
        [](const jobs::ThreadOccupancy& thread) { return thread.kind == jobs::ThreadKind::Main; });
    const std::string& text = reports[0].text;
    const std::string line = "je-main (main): no job";
    std::ptrdiff_t listed = 0;
    for (size_t at = text.find(line); at != std::string::npos; at = text.find(line, at + 1)) listed++;
    EXPECT_EQ(listed, others + 1) << text;
}

TEST(HangWatchdog, LuaPhaseIsLocatedAndInterrupted) {
    ManualWatchdog dog;
    std::atomic<int> located{0};
    std::atomic<uint64_t> interruptedAfter{0};
    watchdog::LuaHooks hooks;
    hooks.locate = [&]() {
        located++;
        watchdog::setContext(ContextSlot::Lua, "player.lua:12 update");
    };
    std::atomic<uint64_t> interruptedCall{0};
    hooks.interrupt = [&](uint64_t ranMs, uint64_t call) {
        interruptedAfter = ranMs;
        interruptedCall = call;
    };
    watchdog::setLuaHooks(hooks);
    watchdog::setBreakLuaAfterMs(1000);
    heartbeat();
    dog.at(0);
    EXPECT_EQ(watchdog::luaCallNumber(), 0u) << "outside a Lua call";
    {
        PhaseScope phase("lua:update");
        const uint64_t call = watchdog::luaCallNumber();
        EXPECT_NE(call, 0u);
        dog.at(300);
        ASSERT_EQ(dog.reportsSoFar().size(), 1u);
        EXPECT_NE(dog.reportsSoFar()[0].text.find("lua: player.lua:12 update"), std::string::npos);
        EXPECT_EQ(interruptedAfter.load(), 0u);
        {
            PhaseScope inner("lua");
            EXPECT_EQ(watchdog::luaCallNumber(), call) << "a nested Lua phase is the same call";
            dog.at(1100);
        }
        // the call is timed from the first poll that saw it (300)
        EXPECT_EQ(interruptedAfter.load(), 0u);
        dog.at(1300);
        EXPECT_GE(interruptedAfter.load(), 1000u);
        EXPECT_EQ(interruptedCall.load(), call);
        dog.at(1500);
    }
    watchdog::setBreakLuaAfterMs(0);
    watchdog::setContext(ContextSlot::Lua, "");
    EXPECT_EQ(located.load(), 1) << "once per stall";
}

// The limit is the Lua call's time, not the stall's: the editor's own work earlier in the frame
// and a host that did not run the process are not the script's (#595, WS40)
TEST(HangWatchdog, LuaInterruptCountsOnlyTheCallsOwnTime) {
    ManualWatchdog dog;
    std::atomic<int> interrupts{0};
    watchdog::LuaHooks hooks;
    hooks.interrupt = [&](uint64_t, uint64_t) { interrupts++; };
    watchdog::setLuaHooks(hooks);
    watchdog::setBreakLuaAfterMs(1000);
    heartbeat();
    dog.at(0);
    // the editor stalls 5 s outside Lua, then a callback runs 800 ms of the same frame
    dog.at(5000);
    {
        PhaseScope phase("lua");
        dog.at(5100);
        dog.at(5900);
    }
    EXPECT_EQ(interrupts.load(), 0) << "the stall before the call is not the call's";
    // the next callback of the same frame starts its own budget
    {
        PhaseScope phase("lua");
        dog.at(6000);
        dog.at(6900);
        EXPECT_EQ(interrupts.load(), 0);
        // the host does not run the editor for 10 s: no CPU time for the script
        dog.descheduledUntil(16900);
        EXPECT_EQ(interrupts.load(), 0) << "a descheduled process ran no script";
        dog.at(17100);
        EXPECT_EQ(interrupts.load(), 1) << "past 1 s of the main thread's time in the call";
        dog.at(18000);
        EXPECT_EQ(interrupts.load(), 1) << "once per call";
    }
    watchdog::setBreakLuaAfterMs(0);
}

TEST(HangWatchdog, PausedWatchdogDoesNotReport) {
    ManualWatchdog dog;
    heartbeat();
    dog.at(0);
    watchdog::setPaused(true);
    dog.at(5000);
    EXPECT_TRUE(dog.reportsSoFar().empty()) << "a backgrounded game expects no heartbeat";
    watchdog::setPaused(false);
    dog.at(6000);
    EXPECT_TRUE(dog.reportsSoFar().empty()) << "re-armed only by the next beat";
    heartbeat();
    dog.at(6010);
    dog.at(6500);
    EXPECT_EQ(dog.reportsSoFar().size(), 1u);
}

TEST(HangWatchdog, RecoveryLeavesANotice) {
    ManualWatchdog dog;
    watchdog::takeNotices();
    heartbeat();
    dog.at(0);
    {
        BusyScope scope("Saving scene", 300);
        dog.at(400);
    }
    // the scope's end beats
    dog.at(450);
    const std::vector<HangNotice> notices = watchdog::takeNotices();
    ASSERT_EQ(notices.size(), 1u);
    EXPECT_EQ(notices[0].label, "Saving scene");
    EXPECT_GE(notices[0].stalledMs, 400u);
    EXPECT_TRUE(watchdog::takeNotices().empty());
}

TEST(HangWatchdog, DisabledByEnvironmentStartsNoThread) {
    setEnvironment("JASPERENGINE_HANG_WATCHDOG", "0");
    WatchdogConfig config;
    watchdog::start(config);
    const bool running = watchdog::isRunning();
    setEnvironment("JASPERENGINE_HANG_WATCHDOG", nullptr);
    watchdog::stop();
    EXPECT_FALSE(running);
    EXPECT_FALSE(watchdog::health().enabled);
}

// #1361: a stall outside every scope (phase unknown) still says whether the main thread computed
// or waited through it
TEST(HangWatchdog, UnscopedStallSaysWhetherTheMainThreadComputed) {
    ManualWatchdog dog;
    heartbeat();
    dog.at(0);
    dog.at(300);
    heartbeat();
    dog.at(400);
    dog.descheduledUntil(800);
    const std::vector<HangReport> reports = dog.reportsSoFar();
    ASSERT_EQ(reports.size(), 2u);
    EXPECT_EQ(reports[0].phase, "unknown");
    EXPECT_NE(reports[0].text.find("main_thread_cpu_ms: 300 (100% of the stall: computing)"), std::string::npos) << reports[0].text;
    EXPECT_NE(reports[1].text.find("main_thread_cpu_ms: 0 (0% of the stall: waiting)"), std::string::npos) << reports[1].text;
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
// #1361: one capture the main thread did not answer in time (its signal masked, as a thread held in
// the kernel) used to turn stack capture off for the session: every later report said "capture
// timed out (disabled for session)". The next stall's report has the stack.
TEST(HangWatchdog, CaptureTimeoutDoesNotDisableTheNextStack) {
    jobs::Event firstReported, secondReported;
    std::mutex mutex;
    std::vector<HangReport> reports;
    WatchdogConfig config;
    config.thresholdMs = 200;
    config.pollMs = 20;
    config.onReport = [&](const HangReport& report) {
        if (report.recovered) return;
        size_t count = 0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            reports.push_back(report);
            count = reports.size();
        }
        (count == 1 ? firstReported : secondReported).set();
    };
    watchdog::start(config);
    heartbeat();
    stallMaskedOfTheTest(firstReported);
    // the pending signal lands here, after its request was withdrawn
    heartbeat();
    stallFunctionOfTheTest(secondReported);
    heartbeat();
    watchdog::stop();

    std::lock_guard<std::mutex> lock(mutex);
    ASSERT_GE(reports.size(), 2u);
    EXPECT_NE(reports[0].text.find("stack: capture timed out"), std::string::npos) << reports[0].text;
#if defined(__linux__)
    EXPECT_NE(reports[0].text.find("blocks the capture signal"), std::string::npos) << reports[0].text;
    EXPECT_NE(reports[0].text.find("main_thread_syscall: "), std::string::npos) << "where it waits, read without it" << reports[0].text;
#endif
    EXPECT_NE(reports[1].text.find("stack:\n"), std::string::npos) << reports[1].text;
    EXPECT_NE(reports[1].text.find("stallFunctionOfTheTest"), std::string::npos) << reports[1].text;
}
#endif

#if defined(_WIN32)
TEST(HangWatchdog, WalkerDeadlineResumesMainThread) {
    WatchdogConfig config;
    config.pollMs = 0;
    watchdog::start(config);
    EXPECT_TRUE(watchdog::detail::forceWalkerStallForTest(true));
    jobs::Event done;
    std::string failure;
    std::chrono::steady_clock::duration took{};
    std::thread capture([&] {
        char stack[8192];
        const char* why = nullptr;
        // The deadline applies to the capture, independent of thread startup and assertion overhead.
        const auto entered = std::chrono::steady_clock::now();
        const size_t written = watchdog::detail::captureMainThreadStack(stack, sizeof(stack), &why);
        took = std::chrono::steady_clock::now() - entered;
        EXPECT_EQ(written, 0u);
        failure = why ? why : "";
        done.set();
    });
    // The main thread must resume while the walker is still held.
    const bool returned = done.waitFor(2000.0);
    capture.join();
    const bool idle = watchdog::detail::forceWalkerStallForTest(false);
    watchdog::stop();
    EXPECT_TRUE(returned);
    EXPECT_TRUE(idle) << "the helper must discard the abandoned walk before the next capture";
    // The walker's stall lasts up to one second. Budget only the 250 ms walk deadline plus return overhead.
    const auto deadline = std::chrono::milliseconds(250);
    const double tookMs = std::chrono::duration<double, std::milli>(took).count();
    const double budgetMs = static_cast<double>(deadline.count()) + 50.0 * testsupport::perfSlack();
    std::printf("[bench] HangWatchdog capture with a stalled walker: %.1f ms (its deadline %lld ms, budget %.1f ms)\n", tookMs,
                static_cast<long long>(deadline.count()), budgetMs);
    if (testsupport::perfSlack() > 0.0) {
        EXPECT_LT(tookMs, budgetMs);
    }
    EXPECT_NE(failure.find("timed out"), std::string::npos) << "returned on its own deadline, not the walker's: " << failure;
}

// What a hang report costs the game on a machine saturated by normal-priority threads (the
// moments the watchdog is for): the main thread stays suspended for the capture's deadline (the
// 250 ms of HangStackCapture.cpp's waitForWalk) plus a margin, not until the capture's thread
// gets the CPU again. The main thread spins at the highest priority and times the longest gap
// between two of its own clock reads: the suspended window
TEST(HangWatchdog, SuspendedMainThreadResumesOnTheDeadlineUnderLoad) {
    WatchdogConfig config;
    config.pollMs = 0;
    watchdog::start(config);
    EXPECT_TRUE(watchdog::detail::forceWalkerStallForTest(true));
    std::atomic<bool> stopLoad{false};
    std::vector<std::thread> load;
    for (unsigned i = 0; i < std::max(2u, std::thread::hardware_concurrency()); i++) {
        load.emplace_back([&] {
            while (!stopLoad.load(std::memory_order_relaxed)) {}
        });
    }
    const int mainPriority = GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    std::atomic<bool> done{false};
    std::string failure;
    // read before the capture thread exists: it can suspend this thread before the loop starts
    auto last = std::chrono::steady_clock::now();
    std::chrono::steady_clock::duration suspended{};
    std::thread capture([&] {
        char stack[8192];
        const char* why = nullptr;
        watchdog::detail::captureMainThreadStack(stack, sizeof(stack), &why);
        failure = why ? why : "";
        done.store(true);
    });
    while (!done.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();
        suspended = std::max(suspended, now - last);
        last = now;
    }
    // a window that ended just before `done` was seen is only counted here
    suspended = std::max(suspended, std::chrono::steady_clock::now() - last);
    SetThreadPriority(GetCurrentThread(), mainPriority);
    capture.join();
    stopLoad.store(true);
    for (std::thread& thread : load) thread.join();
    const bool idle = watchdog::detail::forceWalkerStallForTest(false);
    watchdog::stop();
    EXPECT_TRUE(idle) << "the helper must discard the abandoned walk before the next capture";
    // the capture's deadline (walkDeadlineMs, internal to HangStackCapture.cpp)
    const double deadlineMs = 250.0;
    const double suspendedMs = std::chrono::duration<double, std::milli>(suspended).count();
    const double budgetMs = deadlineMs + 20.0 * testsupport::perfSlack();
    std::printf("[bench] HangWatchdog main thread suspended under %zu busy threads: %.1f ms (the deadline %.0f ms, budget %.1f ms)\n",
                load.size(), suspendedMs, deadlineMs, budgetMs);
    EXPECT_NE(failure.find("timed out"), std::string::npos) << failure;
    // the stalled walker never answers, so the main thread stays suspended until the deadline ends
    // the wait (a timeout returns at most a tick early): a shorter gap is a window this loop missed
    EXPECT_GE(suspendedMs, deadlineMs / 2) << "the suspended window was not measured";
    if (testsupport::perfSlack() > 0.0) {
        EXPECT_LT(suspendedMs, budgetMs);
    }
}
#endif

}  // namespace HangWatchdogTest_cpp
