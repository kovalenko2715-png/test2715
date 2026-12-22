// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "TempDir.h"
#include "support/EditorTestSupport.h"
#include "vcs/ProcessExec.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#if !defined(NOMINMAX)
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace jasperengine::editor::test {

    inline std::filesystem::path processExecHelper() {
        return JASPER_TEST_VCS_PROCESS_HELPER;
    }

    inline vcs::ProcessSpec helperSpec(std::vector<std::string> args) {
        vcs::ProcessSpec spec;
        spec.exe = processExecHelper();
        spec.args = std::move(args);
        spec.timeoutMs = 20000;
        return spec;
    }

    using ProcessClock = std::chrono::steady_clock;
    inline constexpr int kStopBudgetMs = 3000;

    inline int remainingMs(ProcessClock::time_point deadline) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - ProcessClock::now()).count();
        return left > 0 ? static_cast<int>(left) : 0;
    }

    inline void reportProcessTime(const char* operation, ProcessClock::time_point start, int budgetMs = kStopBudgetMs) {
        const double ms = std::chrono::duration<double, std::milli>(ProcessClock::now() - start).count();
        std::printf("[bench] ProcessExec %s %.1f ms (budget %d)\n", operation, ms, budgetMs);
        if (const double slack = perfSlack(); slack > 0.0) {
            EXPECT_LT(ms, budgetMs * slack);
        }
    }

#ifndef _WIN32
    inline bool waitForPipe(int fd, short expected, ProcessClock::time_point deadline) {
        pollfd event{fd, POLLIN, 0};
        int status;
        do {
            status = ::poll(&event, 1, remainingMs(deadline));
        } while (status < 0 && errno == EINTR && remainingMs(deadline) > 0);
        return status > 0 && (event.revents & expected) != 0;
    }
#endif

    // The helper signals readiness and stays alive even if stdin closes.
    // Destroy this before the stream so a failed kill can still release the child.
    struct ProcessHold {
        ProcessHold() = default;
        ProcessHold(const ProcessHold&) = delete;
        ProcessHold& operator=(const ProcessHold&) = delete;

#ifdef _WIN32
        const std::string name = "je-vcs-" + std::to_string(GetCurrentProcessId());
        HANDLE ready = CreateEventA(nullptr, TRUE, FALSE, name.c_str());
        HANDLE release = CreateEventA(nullptr, TRUE, FALSE, (name + "-release").c_str());

        bool prepare(vcs::ProcessSpec& spec) {
            spec = helperSpec({"hold", name, std::to_string(GetCurrentProcessId())});
            return ready && release;
        }
        void finished() { SetEvent(ready); }
        bool waitForReady(ProcessClock::time_point deadline) {
            return WaitForSingleObject(ready, static_cast<DWORD>(remainingMs(deadline))) == WAIT_OBJECT_0;
        }
        ~ProcessHold() {
            if (ready) CloseHandle(ready);
            if (release) {
                SetEvent(release);
                CloseHandle(release);
            }
        }
#else
        jasperengine::test::TempDir dir;
        int ready = -1;
        int writer = -1;

        bool prepare(vcs::ProcessSpec& spec) {
            const auto name = (dir.path() / "ready").string();
            spec = helperSpec({"hold", name});
            if (::mkfifo(name.c_str(), 0600) != 0) return false;
            ready = ::open(name.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (ready < 0) return false;
            writer = ::open(name.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
            return writer >= 0;
        }
        void finished() {
            ::close(writer);   // a failed spawn wakes poll with a hangup
            writer = -1;
        }
        bool waitForReady(ProcessClock::time_point deadline) {
            return waitForPipe(ready, POLLIN, deadline);
        }
        ~ProcessHold() {
            if (writer >= 0) ::close(writer);
            if (ready >= 0) ::close(ready);
        }
#endif
    };

}
