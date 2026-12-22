// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "Export.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <thread>

namespace jasperengine::loadtiming {

    // tests: a clock in ns (null: the steady clock) and a clean state
    JASPERENGINE_API void setClockForTest(std::function<uint64_t()> clock);
    JASPERENGINE_API void resetForTest();
    // the editor's rule (only GameFrameScope frames count) in a test
    JASPERENGINE_API void setGameFrameScopedForTest(bool scoped);

}

namespace jasperengine::test {

    // Loading Timeout is a float in seconds. Keep the exact deadline between millisecond ticks.
    inline thread_local const double* sceneLoadSeconds = nullptr;

    // One caller only. The logger's drain and crash paths keep their real clocks.
    struct ManualClock {
        using Clock = std::chrono::steady_clock;
        static inline thread_local ManualClock* active = nullptr;
        ManualClock* previous = active;
        Clock::time_point start = Clock::now();
        std::chrono::milliseconds elapsed{};
        int64_t originMs = -1;
        bool firstBacktrace = true;

        ManualClock() { active = this; }
        ~ManualClock() { active = previous; }
        ManualClock(const ManualClock&) = delete;
        ManualClock& operator=(const ManualClock&) = delete;

        static Clock::time_point now() {
            return active ? active->start + active->elapsed : Clock::now();
        }

        static void sleep_for(std::chrono::milliseconds delay) {
            if (active) active->elapsed += delay;
            else std::this_thread::sleep_for(delay);
        }

        // GetTickCount64 need not share the steady clock's epoch.
        int64_t windowMs(int64_t realMs) {
            if (originMs < 0) originMs = realMs;
            return originMs + elapsed.count();
        }
    };

}
