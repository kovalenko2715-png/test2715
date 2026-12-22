// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The CLI's word on an attached editor whose connection closed (#706): a crashing editor's socket
// can close while its crash handler still writes the report, so the probe gives the process
// kLostEditorExitWait to exit before it says the editor still runs.

#include "mcp/LostEditorProbe.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace McpInstancesTest_cpp {

namespace mcp = jasperengine::editor::mcp;
using Milliseconds = std::chrono::milliseconds;

#ifndef _WIN32

// The child lives until its pipe closes. At the requested virtual time, let
// it exit and wait for the real zombie that the CLI has to recognize.
struct EditorProcess {
    pid_t pid = -1;
    int release = -1;
    Milliseconds elapsed{0};
    Milliseconds lifetime;

    explicit EditorProcess(Milliseconds delay = Milliseconds::max()) : lifetime(delay) {
        int fds[2];
        if (::pipe(fds) != 0) return;
        pid = ::fork();
        if (pid == 0) {
            ::close(fds[1]);
            char byte;
            while (::read(fds[0], &byte, 1) < 0 && errno == EINTR) {}
            ::_exit(0);
        }
        ::close(fds[0]);
        release = fds[1];
    }
    ~EditorProcess() {
        if (release >= 0) ::close(release);
        if (pid > 0) {
            while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
    }

    Milliseconds now() const { return elapsed; }
    void pause(Milliseconds delay) {
        if (delay.count() <= 0 || elapsed >= mcp::kLostEditorExitWait) throw std::runtime_error("lost editor probe did not finish");
        elapsed += delay;
        if (release < 0 || elapsed < lifetime) return;
        ::close(release);
        release = -1;
        siginfo_t info{};
        int status;
        do {
            status = ::waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOWAIT);
        } while (status < 0 && errno == EINTR);
        ASSERT_EQ(status, 0);
    }
};

TEST(McpInstances, ALostEditorThatExitsSoonIsNoLongerRunning) {
    const std::filesystem::path log = std::filesystem::temp_directory_path() / ("je-lost-editor-" + std::to_string(::getpid()) + ".log");
    std::ofstream(log) << "FATAL: SIGSEGV (invalid memory access)\nbacktrace:\n#0 libjasperengine.so+0x15145e4\n";
    EditorProcess editor(Milliseconds(400));
    ASSERT_GT(editor.pid, 0);
    const std::string text = mcp::detail::probeLostEditor(editor.pid, log, mcp::kLostEditorExitWait, editor);
    std::filesystem::remove(log);
    EXPECT_NE(text.find("is no longer running"), std::string::npos) << text;
    EXPECT_NE(text.find("FATAL: SIGSEGV"), std::string::npos) << "the log's end: " << text;
    EXPECT_GE(editor.elapsed, editor.lifetime);
    EXPECT_LT(editor.elapsed, mcp::kLostEditorExitWait) << "it returned as the process exited";
}

TEST(McpInstances, ALostEditorThatOutlivesTheWaitIsStillRunning) {
    EditorProcess editor;
    ASSERT_GT(editor.pid, 0);
    const std::string text = mcp::detail::probeLostEditor(editor.pid, {}, Milliseconds(500), editor);
    EXPECT_NE(text.find("is still running"), std::string::npos) << text;
    EXPECT_GE(editor.elapsed, Milliseconds(500));
    EXPECT_LT(editor.elapsed, Milliseconds(5000)) << "a live editor is reported within the wait";
}

TEST(McpInstances, ATimedOutCallIsNotWaitedFor) {
    EditorProcess editor;
    ASSERT_GT(editor.pid, 0);
    const std::string text = mcp::lostEditorState(editor.pid, {}, Milliseconds(0));
    EXPECT_EQ(text, "\nthe editor (pid " + std::to_string(editor.pid) + ") is still running");
    // A pause inside the probe could leave the public message unchanged.
    mcp::detail::probeLostEditor(editor.pid, {}, Milliseconds(0), editor);
    EXPECT_EQ(editor.elapsed, Milliseconds(0));
}

#endif

}  // namespace McpInstancesTest_cpp
