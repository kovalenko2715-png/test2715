// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The test binaries' crash report (engine/tests/support/CrashStack.h): this binary started again on
// a test that segfaults prints which test it was and the stack, named, and keeps it beside its XML.
// Under a sanitizer, the sanitizer's own report stays.

#include "TempDir.h"

#include <gtest/gtest.h>

#if defined(__linux__)
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

extern char** environ;
#endif

namespace CrashStackTest_cpp {

#if defined(__linux__)

    // (noinline, and an address the compiler cannot see: the fault is in this frame. Not null:
    // UBSan would stop at a null store before the fault)
    __attribute__((noinline)) void segfaultForTheCrashStackTest(){
        volatile int* volatile pointer = reinterpret_cast<int*>(uintptr_t{0x10});
        *pointer = 1;
    }

    // The child of the test below: opt-in, as it crashes
    TEST(CrashStack, DISABLED_Segfaults){
        segfaultForTheCrashStackTest();
    }

    TEST(CrashStack, NamesTheTestAndTheStackOfASegfault){
        jasperengine::test::TempDir dir;
        const std::string self = std::filesystem::read_symlink("/proc/self/exe").string();
        const std::string output = "--gtest_output=xml:" + dir.file("child.xml").string();
        const std::string log = dir.file("child.log").string();
        std::vector<const char*> argv = {self.c_str(), "--gtest_also_run_disabled_tests", "--gtest_filter=CrashStack.DISABLED_Segfaults",
                                         output.c_str(), nullptr};
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
        pid_t pid = 0;
        const int spawned = posix_spawn(&pid, self.c_str(), &actions, nullptr, const_cast<char* const*>(argv.data()), environ);
        posix_spawn_file_actions_destroy(&actions);
        ASSERT_EQ(spawned, 0);
        int status = 0;
        ASSERT_EQ(waitpid(pid, &status, 0), pid);
        const std::string out = dir.read("child.log");

#if defined(JASPERENGINE_SANITIZE_ADDRESS) || defined(JASPERENGINE_SANITIZE_THREAD) || defined(JASPERENGINE_SANITIZE_UNDEFINED)
        // the sanitizer reports the fault (and ends the process its way): no second report
        EXPECT_NE(out.find("Sanitizer: SEGV"), std::string::npos) << out;
        EXPECT_EQ(out.find("[ CRASH    ]"), std::string::npos) << out;
        EXPECT_FALSE(dir.exists("child.crash.txt"));
#else
        // it still dies of the signal, as without the report
        ASSERT_TRUE(WIFSIGNALED(status)) << out;
        EXPECT_EQ(WTERMSIG(status), SIGSEGV) << out;
        EXPECT_NE(out.find("[ CRASH    ] SIGSEGV (invalid memory access), si_code 1, address 0x10, in CrashStack.DISABLED_Segfaults"),
                  std::string::npos) << out;
        // the faulting frame first, named by addr2line
        EXPECT_NE(out.find("#0 jasperengine-core-tests+0x"), std::string::npos) << out;
        EXPECT_NE(out.find("segfaultForTheCrashStackTest()"), std::string::npos) << out;
        const std::string report = dir.read("child.crash.txt");
        EXPECT_NE(report.find("in CrashStack.DISABLED_Segfaults"), std::string::npos) << report;
        EXPECT_NE(report.find("segfaultForTheCrashStackTest()"), std::string::npos) << report;
        EXPECT_NE(out.find("[ CRASH    ] report: " + dir.file("child.crash.txt").string()), std::string::npos) << out;
#endif
    }

#endif

}
