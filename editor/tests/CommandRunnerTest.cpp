// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// CommandRunner::capture, the argv probe the kit detection uses: the program runs directly (no
// shell), so a tool path holding spaces and shell metacharacters is one literal argument and
// nothing in it is executed. The tests that run programs are POSIX (sh scripts, /usr/bin tools,
// descriptors); the environment parsing and the Windows program resolution run everywhere.

#include <gtest/gtest.h>

#include "Generator.h"
#include "Out.h"
#include "util/CommandRunner.h"
#ifndef _WIN32
#include "vcs/ProcessTestSupport.h"
#endif

#ifdef _WIN32
#include <process.h>    // getpid
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace CommandRunnerTest_cpp {

using namespace jasperengine::editor;
namespace fs = std::filesystem;

#ifndef _WIN32
TEST(CommandRunner, CaptureRunsAToolWhosePathHoldsSpacesAndMetacharacters) {
    const fs::path base = fs::temp_directory_path() / ("jasper-capture-" + std::to_string(::getpid()));
    fs::remove_all(base);
    const fs::path dir = base / "my tools $(touch pwned) ; `touch pwned2` & 'q'";
    fs::create_directories(dir);
    const fs::path tool = dir / "g++ (fake)";
    std::ofstream(tool, std::ios::binary) << "#!/bin/sh\nprintf 'arg:%s\\n' \"$1\"\nexit 0\n";
    fs::permissions(tool, fs::perms::owner_all, fs::perm_options::replace);

    EXPECT_EQ(CommandRunner::capture({tool.string(), "-dumpmachine; touch pwned3"}), "arg:-dumpmachine; touch pwned3");
    EXPECT_FALSE(fs::exists(base / "pwned"));
    EXPECT_FALSE(fs::exists("pwned"));
    EXPECT_FALSE(fs::exists("pwned2"));
    EXPECT_FALSE(fs::exists("pwned3"));

    // a failing tool yields "" (what the kit detection treats as "not usable"), so does a missing one
    std::ofstream(tool, std::ios::binary | std::ios::trunc) << "#!/bin/sh\necho broken\nexit 3\n";
    EXPECT_EQ(CommandRunner::capture({tool.string(), "--version"}), "");
    EXPECT_EQ(CommandRunner::capture({(dir / "missing").string()}), "");

    std::error_code ec;
    fs::remove_all(base, ec);
}

TEST(CommandRunner, KitDetectionFindsTheCompilersOnPath) {
    // this host builds the editor, so a C++ compiler is on PATH: the argv probes still find it
    const std::string gxx = CommandRunner::capture({"which", "g++"});
    const std::string clangxx = CommandRunner::capture({"which", "clang++"});
    if (gxx.empty() && clangxx.empty()) GTEST_SKIP() << "no g++ or clang++ on PATH";
    const auto kits = Generator::detectAvailableKits();
    ASSERT_FALSE(kits.empty());
    bool found = false;
    for (const auto& kit : kits) {
        if (kit.cxxCompiler == gxx || kit.cxxCompiler == clangxx) found = true;
        EXPECT_FALSE(kit.displayName.empty());
    }
    EXPECT_TRUE(found);
    EXPECT_EQ(Generator::checkBuildTools(false, nullptr).find("C++ compiler"), std::string::npos)
        << Generator::checkBuildTools(false, nullptr);
}

TEST(CommandRunner, CaptureTimesOutAndTheCMakeVersionProbeTakesAnArgv) {
    const fs::path base = fs::temp_directory_path() / ("jasper-capture-cmake-" + std::to_string(::getpid()));
    fs::remove_all(base);
    const fs::path dir = base / "CMake $(touch pwned) & co";
    fs::create_directories(dir);

    // a "cmake" that answers --version (only when it is the one literal argument)
    const fs::path cmake = dir / "cmake";
    std::ofstream(cmake, std::ios::binary) << "#!/bin/sh\n[ \"$#\" = 1 ] && [ \"$1\" = --version ] || exit 2\n"
                                              "echo 'cmake version 3.99.1'\necho\necho 'CMake suite maintained'\n";
    fs::permissions(cmake, fs::perms::owner_all, fs::perm_options::replace);
    EXPECT_EQ(Generator::probeCMakeVersion(cmake.string()), "3.99.1");
    EXPECT_FALSE(fs::exists(base / "pwned"));
    EXPECT_FALSE(fs::exists("pwned"));

    // A probe that prints a valid version and then hangs must be killed and its output discarded.
    test::ProcessHold hold;
    vcs::ProcessSpec helper;
    ASSERT_TRUE(hold.prepare(helper));
    const fs::path hang = dir / "hang";
    std::ofstream(hang, std::ios::binary) << "#!/bin/sh\necho 'cmake version 1.0'\necho $$ > \"$0.pid\"\n"
                                             "shift\n\"$@\" && : > \"$0.finished\"\nexit 0\n";
    fs::permissions(hang, fs::perms::owner_all, fs::perm_options::replace);
    std::vector<std::string> command{hang.string(), "--version", helper.exe.string()};
    command.insert(command.end(), helper.args.begin(), helper.args.end());
    const auto start = std::chrono::steady_clock::now();
    EXPECT_EQ(CommandRunner::capture(command, 300), "");
    test::reportProcessTime("CommandRunner::capture", start, 10000);
    EXPECT_FALSE(fs::exists(hang.string() + ".finished")) << "the held tool ran to completion";

    // The timeout can win before the shell starts. Check only a complete PID from our own child.
    std::ifstream started(hang.string() + ".pid");
    pid_t pid;
    if (started >> pid && pid > 0 && started.get() == '\n') {
        pid_t child;
        do {
            child = ::waitpid(pid, nullptr, WNOHANG);
        } while (child == -1 && errno == EINTR);
        const int waitError = errno;
        EXPECT_EQ(child, -1);
        EXPECT_EQ(waitError, ECHILD);
    }

    std::error_code ec;
    fs::remove_all(base, ec);
}
#endif

namespace {

    // `text` (ASCII / UTF-8 BMP + one astral char via \U) as UTF-16LE bytes, the way cmd.exe /u writes
    std::string utf16le(const std::u16string& text, bool bom) {
        std::string out;
        if (bom) out += "\xFF\xFE";
        for (char16_t c : text) {
            out.push_back(static_cast<char>(c & 0xFF));
            out.push_back(static_cast<char>((c >> 8) & 0xFF));
        }
        return out;
    }

    const std::string* lookup(const CommandRunner::Environment& env, const std::string& name) {
        for (const auto& entry : env) {
            if (entry.first == name) return &entry.second;
        }
        return nullptr;
    }

}

TEST(CommandRunner, ParsesTheEnvironmentSetPrintsInUtf16) {
    const std::u16string text =
        u"=C:=C:\\Users\\dev\r\n"                                  // drive entry: skipped
        u"=ExitCode=00000000\r\n"
        u"ALLUSERSPROFILE=C:\\ProgramData\r\n"
        u"Path=C:\\Program Files\\Microsoft Visual Studio\\VC\\bin;C:\\Windows\\system32;;\"C:\\quoted;dir\"\r\n"
        u"INCLUDE=C:\\SDK\\include;C:\\VC\\include\r\n"
        u"\r\n"
        u"**********************************************************************\r\n"   // banner: no '='
        u"  indented=not a variable\r\n"
        u"VSCMD_ARG_TGT_ARCH=x64\r\n"
        u"WEIRD=a=b=c\r\n"
        u"UNICODE_DIR=C:\\Users\\J\u00f6rg\\\u65e5\u672c \U0001F600\r\n"
        u"EMPTY=\r\n"
        u"PATH=C:\\later\\wins\n"                                  // LF only, same name in other case
        u"LAST=no newline at the end";
    for (bool bom : {true, false}) {
        const auto env = CommandRunner::parseEnvironmentOutput(utf16le(text, bom));
        for (const auto& entry : env) {
            EXPECT_FALSE(entry.first.empty());
            EXPECT_NE(entry.first[0], '=');
            EXPECT_NE(entry.first[0], ' ');
        }
        // one PATH, the last value, under the first spelling, with its semicolons kept
        ASSERT_NE(lookup(env, "Path"), nullptr);
        EXPECT_EQ(*lookup(env, "Path"), "C:\\later\\wins");
        EXPECT_EQ(lookup(env, "PATH"), nullptr);
        ASSERT_NE(lookup(env, "INCLUDE"), nullptr);
        EXPECT_EQ(*lookup(env, "INCLUDE"), "C:\\SDK\\include;C:\\VC\\include");
        ASSERT_NE(lookup(env, "WEIRD"), nullptr);
        EXPECT_EQ(*lookup(env, "WEIRD"), "a=b=c");
        ASSERT_NE(lookup(env, "UNICODE_DIR"), nullptr);
        EXPECT_EQ(*lookup(env, "UNICODE_DIR"), "C:\\Users\\J\xC3\xB6rg\\\xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x98\x80");
        ASSERT_NE(lookup(env, "EMPTY"), nullptr);
        EXPECT_EQ(*lookup(env, "EMPTY"), "");
        ASSERT_NE(lookup(env, "LAST"), nullptr);
        EXPECT_EQ(*lookup(env, "LAST"), "no newline at the end");
        EXPECT_EQ(lookup(env, "  indented"), nullptr);
        EXPECT_EQ(env.size(), 8u);   // ALLUSERSPROFILE EMPTY INCLUDE LAST Path UNICODE_DIR VSCMD_ARG_TGT_ARCH WEIRD
    }
}

TEST(CommandRunner, ParsesOddEnvironmentOutput) {
    // 8-bit text (no UTF-16), CRLF, sorted case-insensitively for the CreateProcess block
    const auto env = CommandRunner::parseEnvironmentOutput("zeta=1\r\nAlpha=2\r\n=D:=D:\\\r\nbeta=3\r\nnot a line\r\n");
    ASSERT_EQ(env.size(), 3u);
    EXPECT_EQ(env[0].first, "Alpha");
    EXPECT_EQ(env[1].first, "beta");
    EXPECT_EQ(env[2].first, "zeta");

    // an odd byte count (a truncated read) drops only the last half code unit; a lone surrogate is U+FFFD
    std::string bytes = utf16le(u"A=1\r\nB=x", false);
    bytes += "\x3D\xD8";            // high surrogate with nothing after it
    bytes += "\x41";                // and a stray last byte
    const auto odd = CommandRunner::parseEnvironmentOutput(bytes);
    ASSERT_EQ(odd.size(), 2u);
    EXPECT_EQ(odd[1].second, "x\xEF\xBF\xBD");

    // empty input, and a UTF-8 BOM
    EXPECT_TRUE(CommandRunner::parseEnvironmentOutput("").empty());
    const auto bom = CommandRunner::parseEnvironmentOutput("\xEF\xBB\xBFONE=1\n");
    ASSERT_EQ(bom.size(), 1u);
    EXPECT_EQ(bom[0].first, "ONE");

    // off Windows nothing is loaded: no environment, no error
    CommandRunner::Environment msvc;
    std::string error;
    EXPECT_TRUE(CommandRunner::msvcEnvironment("Ninja", msvc, error));
#ifndef _WIN32
    EXPECT_TRUE(msvc.empty());
#endif
    EXPECT_TRUE(error.empty());
}

#ifndef _WIN32
TEST(CommandRunner, RunPassesTheGivenEnvironmentOnly) {
    // the child sees exactly the given environment (what the MSVC one is on Windows)
    CommandRunner runner;
    const CommandRunner::Environment env = {{"JASPER_A", "one;two=three"}, {"PATH", "/nonexistent-dir"}};
    std::vector<std::string> lines;
    ASSERT_TRUE(runner.run({"/usr/bin/env"}, fs::path(), [&lines](const std::string& line) { lines.push_back(line); }, &env));
    std::sort(lines.begin(), lines.end());
    EXPECT_EQ(lines, (std::vector<std::string>{"JASPER_A=one;two=three", "PATH=/nonexistent-dir"}));
    // without one, the editor's environment
    lines.clear();
    ASSERT_TRUE(runner.run({"/usr/bin/env"}, fs::path(), [&lines](const std::string& line) { lines.push_back(line); }));
    EXPECT_GT(lines.size(), 2u);
}
#endif

#ifndef _WIN32
TEST(CommandRunner, CancelStopsTheProgramWithoutAWarning) {
    // cancel() signals the program's group and the run loop, seeing the cancel, signals it again:
    // the program has exited by then and waits to be reaped, and macOS refuses to signal such a
    // group (EPERM). Stopping a device's log stream said "Failed to send SIGTERM" each time
    if (!Out::memorySinkId()) Out::startLogging();
    const uint64_t before = Out::lastLogId();
    CommandRunner runner;
    bool started = false;
    const bool success = runner.run({"/bin/sh", "-c", "echo ready; exec /bin/sleep 30"}, {}, [&](const std::string& line) {
        if (line != "ready" || started) return;
        started = true;
        const long pid = runner.processId();
        std::thread([&runner] { runner.cancel(); }).join();
        ASSERT_GT(pid, 0);
        // Keep the child waitable for the run loop's second signal, even on a loaded host.
        siginfo_t info{};
        int status;
        do {
            status = ::waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOWAIT);
        } while (status < 0 && errno == EINTR);
        ASSERT_EQ(status, 0);
        EXPECT_NE(info.si_status, 0) << "the child ran to completion";
    });
    EXPECT_TRUE(started);
    EXPECT_FALSE(success);
    EXPECT_EQ(runner.processId(), 0);
    for (const auto& entry : Out::getLogsSince(before))
        EXPECT_EQ(entry.message.find("Failed to send SIGTERM"), std::string::npos) << entry.message;
}
#endif

TEST(CommandRunner, WindowsProgramResolutionNeverUsesTheCurrentFolderOrBatchFiles) {
    const fs::path base = fs::temp_directory_path() / ("jasper-resolve-" + std::to_string(::getpid()));
    fs::remove_all(base);
    const fs::path a = base / "a", b = base / "b", cwd = base / "cwd";
    for (const fs::path& dir : {a, b, cwd}) fs::create_directories(dir);
    auto touch = [](const fs::path& path) { std::ofstream(path, std::ios::binary) << "x"; };
    touch(b / "tool.exe");
    touch(a / "emcmake.bat");
    touch(a / "script.cmd");
    touch(b / "other.com");
    touch(cwd / "planted.exe");
    const fs::path previous = fs::current_path();
    fs::current_path(cwd);

    fs::path resolved;
    // a bare name: the search folders in order, .exe then .com added
    EXPECT_EQ(CommandRunner::resolveWindowsProgram("tool", {a, b}, resolved), "");
    EXPECT_EQ(resolved, b / "tool.exe");
    EXPECT_EQ(CommandRunner::resolveWindowsProgram("other", {a, b}, resolved), "");
    EXPECT_EQ(resolved, b / "other.com");
    // never the current folder
    EXPECT_NE(CommandRunner::resolveWindowsProgram("planted", {a, b}, resolved), "");
    EXPECT_NE(CommandRunner::resolveWindowsProgram("planted.exe", {a, b}, resolved), "");
    // a batch file is never picked by a bare name, and refused when named
    EXPECT_NE(CommandRunner::resolveWindowsProgram("emcmake", {a, b}, resolved).find("not found"), std::string::npos);
    EXPECT_NE(CommandRunner::resolveWindowsProgram("emcmake.bat", {a, b}, resolved).find("batch file"), std::string::npos);
    EXPECT_NE(CommandRunner::resolveWindowsProgram("SCRIPT.CMD", {a, b}, resolved).find("batch file"), std::string::npos);
    EXPECT_NE(CommandRunner::resolveWindowsProgram(a / "emcmake.bat", {}, resolved).find("batch file"), std::string::npos);
    // a dot in a bare name is no extension of a program: .exe / .com still added, never .bat / .cmd
    touch(b / "tool-1.2.exe");
    touch(a / "run-1.2.bat");
    EXPECT_EQ(CommandRunner::resolveWindowsProgram("tool-1.2", {a, b}, resolved), "");
    EXPECT_EQ(resolved, b / "tool-1.2.exe");
    EXPECT_NE(CommandRunner::resolveWindowsProgram("run-1.2", {a, b}, resolved), "");
    touch(b / "tool-1.2");
    EXPECT_EQ(CommandRunner::resolveWindowsProgram(b / "tool-1.2", {}, resolved), "");
    EXPECT_EQ(resolved, b / "tool-1.2.exe");   // the .exe first, even with a file spelled so beside it
    touch(b / "only-1.2");
    EXPECT_EQ(CommandRunner::resolveWindowsProgram(b / "only-1.2", {}, resolved), "");
    EXPECT_EQ(resolved, b / "only-1.2");       // then as spelled
    // a path is used as given (extension added when missing)
    EXPECT_EQ(CommandRunner::resolveWindowsProgram(b / "tool.exe", {}, resolved), "");
    EXPECT_EQ(resolved, b / "tool.exe");
    EXPECT_EQ(CommandRunner::resolveWindowsProgram(b / "tool", {}, resolved), "");
    EXPECT_EQ(resolved, b / "tool.exe");
    EXPECT_NE(CommandRunner::resolveWindowsProgram(b / "missing", {}, resolved), "");
    EXPECT_TRUE(resolved.empty());

    fs::current_path(previous);
    std::error_code ec;
    fs::remove_all(base, ec);
}

#ifndef _WIN32
static void checkDetachedLaunch() {
    const fs::path base = fs::temp_directory_path() / ("jasper-detached-" + std::to_string(::getpid()));
    fs::remove_all(base);
    const fs::path dir = base / "player dir $(x) & co";
    fs::create_directories(dir);
    const fs::path out = dir / "player.fifo";
    ASSERT_EQ(::mkfifo(out.c_str(), 0600), 0);
    // a descriptor the editor holds open WITHOUT close-on-exec
    const fs::path probe = base / "inherited-probe";
    const int held = ::open(probe.c_str(), O_CREAT | O_RDWR, 0600);
    ASSERT_GE(held, 0);

    // Report next to the executable so a wrong cwd still reaches the parent.
    // The final line distinguishes a complete list from an early EOF.
    const fs::path player = dir / "player";
    std::ofstream script(player, std::ios::binary);
    script << "#!/bin/sh\nexec > \"$0.report\"\npwd\n";
#if defined(__APPLE__)
    // no /proc, and /dev/fd's entries name no file: the descriptors looked for by their numbers
    script << "for n in 0 1 2 " << held << "; do [ -e /dev/fd/$n ] && echo \"fd $n\"; done\n";
#else
    script << "for f in /proc/$$/fd/*; do readlink \"$f\"; done\n";
#endif
    script << "echo done\nexec 1>&-\necho ready > \"$0.fifo\"\n";
    script.close();
    if (!script) ::close(held);
    ASSERT_TRUE(script);
    fs::permissions(player, fs::perms::owner_all, fs::perm_options::replace);

    std::string error;
    const bool launched = CommandRunner::launchDetached(player, dir, error);
    ::close(held);
    ASSERT_TRUE(launched) << error;
    // A live child (0) and a waitable zombie (positive pid) both indicate a leak.
    pid_t child;
    do {
        child = ::waitpid(-1, nullptr, WNOHANG);
    } while (child == -1 && errno == EINTR);
    const int waitError = errno;
    EXPECT_EQ(child, -1);
    EXPECT_EQ(waitError, ECHILD);
    // The script signals only after closing the whole report. Open both ends so an
    // exec that fails inside the script cannot leave the reader blocked in open().
    const int gate = ::open(out.c_str(), O_RDWR | O_NONBLOCK);
    ASSERT_GE(gate, 0);
    pollfd channel{gate, POLLIN, 0};
    int ready;
    do {
        ready = ::poll(&channel, 1, 30000);
    } while (ready < 0 && errno == EINTR);
    ::close(gate);
    ASSERT_EQ(ready, 1) << "the detached script did not report its descriptors";
    ASSERT_TRUE(channel.revents & POLLIN);
    std::ifstream fds(dir / "player.report");
    std::string where;
    ASSERT_TRUE(std::getline(fds, where));
    EXPECT_EQ(fs::path(where), fs::canonical(dir));
    std::string listed, line;
    while (std::getline(fds, line) && line != "done") listed += line + '\n';
    ASSERT_EQ(line, "done") << listed;
    EXPECT_FALSE(listed.empty());
#if defined(__APPLE__)
    EXPECT_EQ(listed.find("fd " + std::to_string(held) + "\n"), std::string::npos) << listed;
#else
    EXPECT_EQ(listed.find("inherited-probe"), std::string::npos) << listed;
#endif

    // exec failures are reported, not hidden behind "Running"
    EXPECT_FALSE(CommandRunner::launchDetached(dir / "missing", dir, error));
    EXPECT_FALSE(error.empty());
    const fs::path notExecutable = dir / "data";
    std::ofstream(notExecutable, std::ios::binary) << "data";
    fs::permissions(notExecutable, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    EXPECT_FALSE(CommandRunner::launchDetached(notExecutable, dir, error));
    EXPECT_NE(error.find("ermission"), std::string::npos) << error;

    std::error_code ec;
    fs::remove_all(base, ec);
}

TEST(CommandRunner, LaunchDetachedReportsExecFailureLeavesNoChildAndInheritsNoDescriptor) {
    // waitpid(-1) must only ever see our own launch. Re-exec just this test.
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        checkDetachedLaunch();
        std::fflush(nullptr);
        std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(CommandRunner, CloexecPipesAreNotInheritedBySpawnedPrograms) {
    int fds[2];
    ASSERT_TRUE(CommandRunner::makeCloexecPipe(fds));
    EXPECT_TRUE(::fcntl(fds[0], F_GETFD) & FD_CLOEXEC);
    EXPECT_TRUE(::fcntl(fds[1], F_GETFD) & FD_CLOEXEC);
    // a program run meanwhile doesn't hold the write end: closing ours gives end-of-file at once
    CommandRunner runner;
    std::vector<std::string> lines;
#if defined(__APPLE__)
    // no /proc: the pipe's two descriptors looked for by their numbers
    const std::string listing = "for n in " + std::to_string(fds[0]) + " " + std::to_string(fds[1]) + "; do [ -e /dev/fd/$n ] && echo $n; done; true";
#else
    const std::string listing = "ls /proc/$$/fd";
#endif
    ASSERT_TRUE(runner.run({"/bin/sh", "-c", listing}, fs::path(), [&lines](const std::string& line) { lines.push_back(line); }));
    for (const std::string& line : lines) {
        EXPECT_NE(line, std::to_string(fds[0]));
        EXPECT_NE(line, std::to_string(fds[1]));
    }
    ::close(fds[1]);
    char byte = 0;
    EXPECT_EQ(::read(fds[0], &byte, 1), 0);
    ::close(fds[0]);
}

// A tool's output reaches the Build window, the log and MCP as UTF-8: a line that is not (a
// tool writing another code page) is repaired, one U+FFFD per bad byte; UTF-8 passes untouched
TEST(CommandRunner, InvalidUtf8OutputIsRepaired) {
    EXPECT_EQ(CommandRunner::capture({"/usr/bin/printf", "a\\377b\\n"}), "a\xEF\xBF\xBD" "b");
    EXPECT_EQ(CommandRunner::capture({"/usr/bin/printf", "caf\xC3\xA9 \xF0\x9F\x98\x80\\n"}), "caf\xC3\xA9 \xF0\x9F\x98\x80");
    std::vector<std::string> lines;
    CommandRunner runner;
    ASSERT_TRUE(runner.run({"/usr/bin/printf", "ok\\n\\351t\\351\\n"}, fs::path(), [&lines](const std::string& line) {
        lines.push_back(line);
    }));
    EXPECT_EQ(lines, (std::vector<std::string>{"ok", "\xEF\xBF\xBDt\xEF\xBF\xBD"}));
}
#endif

}  // namespace CommandRunnerTest_cpp
