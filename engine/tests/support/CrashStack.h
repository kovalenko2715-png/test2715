// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef JASPER_TEST_CRASH_STACK_H
#define JASPER_TEST_CRASH_STACK_H

#include <gtest/gtest.h>

namespace jasperengine::test {

    // A fatal signal in a test binary (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT) prints the test it
    // came in and the crashing thread's stack, named by addr2line, to stderr and to <xml>.crash.txt
    // beside --gtest_output's XML (CI keeps build/test-results), then the process dies of that
    // signal as before. The engine's own crash handler (diag/CrashHandler.h) is not installed in
    // tests: its report folders, session markers and log ring are what the Crash* tests check.
    // Linux (glibc) only, and not under a sanitizer, whose handlers report these signals; a death
    // test's child dies without it. TestMain installs it in every test binary, before the engine.
    void installCrashStack();

    // The running test's name, for the report (TestMain appends it)
    class CrashStackTestName : public ::testing::EmptyTestEventListener {
    public:
        void OnTestStart(const ::testing::TestInfo& info) override;
        void OnTestEnd(const ::testing::TestInfo& info) override;
    };

}

#endif
