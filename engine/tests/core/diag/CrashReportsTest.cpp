// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Report folders (CrashHandler.h): retention and classification in this process, and what
// needs an installed handler (sessions, the hook, the ring) in jasperengine-crash-test
// (engine/tests/crash/CrashTestMain.cpp), started per test.

#include "diag/CrashHandler.h"
#include "diag/HangWatchdog.h"
#include "diag/detail/CrashState.h"
#include "diag/UserReport.h"
#include "support/AsyncReceipts.h"
#include "jobs/JobSystem.h"
#include "AllocationCounter.h"
#include "TempDir.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
    #ifndef NOMINMAX
    #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <cerrno>
    #include <csignal>
    #include <future>
    #include <spawn.h>
    #include <sys/wait.h>
    #include <unistd.h>
    extern char** environ;
#endif

namespace CrashReportsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;
namespace fs = std::filesystem;
namespace crash = jasperengine::diag::crash;

namespace {

    // Runs jasperengine-crash-test; its exit code, or -1 when it did not end within 10 s
    int runCrashTest(const std::vector<std::string>& args) {
        const std::string binary = JASPER_TEST_CRASH_TEST_BINARY;
#if defined(_WIN32)
        std::string command = "\"" + binary + "\"";
        for (const std::string& arg : args) command += " \"" + arg + "\"";
        STARTUPINFOA startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return -1;
        const DWORD waited = WaitForSingleObject(process.hProcess, 10000);
        DWORD code = 0;
        if (waited != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 1);
        else GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return waited == WAIT_OBJECT_0 ? static_cast<int>(code) : -1;
#else
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(binary.c_str()));
        for (const std::string& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
        argv.push_back(nullptr);
        pid_t pid = 0;
        if (posix_spawn(&pid, binary.c_str(), nullptr, nullptr, argv.data(), environ) != 0) return -1;
        // Keep the child waitable until the watchdog no longer needs its PID.
        std::promise<bool> exited;
        auto event = exited.get_future();
        std::thread waiter([pid, &exited]() {
            siginfo_t info{};
            int result;
            do {
                result = ::waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOWAIT);
            } while (result < 0 && errno == EINTR);
            exited.set_value(result == 0);
        });
        const bool ended = event.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
        if (!ended) ::kill(pid, SIGKILL);
        waiter.join();
        if (!event.get()) return -1;
        int status = 0;
        pid_t reaped;
        do {
            reaped = ::waitpid(pid, &status, 0);
        } while (reaped < 0 && errno == EINTR);
        if (!ended || reaped != pid) return -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
#endif
    }

    // A report folder as a crashed session leaves it
    fs::path fakeReport(const TempDir& dir, const std::string& id, const std::string& file = "crash.txt") {
        const std::string text = "JasperEngine crash report v1\nproduct: Test Game\nversion: 1.0\nreason: SIGSEGV (invalid memory access)\n";
        dir.write("reports/" + id + "/" + file, text);
        return dir.path() / "reports" / id;
    }

    std::vector<std::string> lines(const std::string& text) {
        std::vector<std::string> out;
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);) {
            if (!line.empty()) out.push_back(line);
        }
        return out;
    }

    std::string sessionId(int day) {
        char id[48];
        std::snprintf(id, sizeof(id), "202601%02dT120000Z-%d", day, 1000 + day);
        return id;
    }

}

TEST(CrashRetention, PrunesOldest) {
    TempDir dir;
    for (int day = 1; day <= 25; day++) fakeReport(dir, sessionId(day));
    crash::pruneReports(dir.path() / "reports", 20, 1ull << 40, 0);
    for (int day = 1; day <= 5; day++) EXPECT_FALSE(dir.exists("reports/" + sessionId(day))) << day;
    for (int day = 6; day <= 25; day++) EXPECT_TRUE(dir.exists("reports/" + sessionId(day))) << day;
}

TEST(CrashRetention, SizeCapSparesRecentUnhandledFolders) {
    TempDir dir;
    const std::string big(4096, 'x');
    for (int day = 1; day <= 4; day++) {
        fakeReport(dir, sessionId(day));
        dir.write("reports/" + sessionId(day) + "/crash.dmp", big);
    }
    dir.write("reports/" + sessionId(1) + "/handled", "");
    // the folders are from 2026-01: "recent" means within a very long window for this test
    crash::pruneReports(dir.path() / "reports", 20, 6000, 100000);
    EXPECT_TRUE(dir.exists("reports/" + sessionId(4)));
    EXPECT_TRUE(dir.exists("reports/" + sessionId(3))) << "unhandled and recent: kept over the size cap";
    EXPECT_TRUE(dir.exists("reports/" + sessionId(2)));
    EXPECT_FALSE(dir.exists("reports/" + sessionId(1))) << "handled: the size cap removes it";

    crash::pruneReports(dir.path() / "reports", 20, 6000, 0);
    EXPECT_TRUE(dir.exists("reports/" + sessionId(4)));
    EXPECT_FALSE(dir.exists("reports/" + sessionId(3))) << "a game has no recent-unhandled rule";
}

TEST(CrashReports, ClassifiesFolders) {
    TempDir dir;
    const fs::path crashed = fakeReport(dir, sessionId(1));
    const fs::path hung = fakeReport(dir, sessionId(2), "hang-001.txt");
    dir.write("reports/" + sessionId(2) + "/hang-001.txt",
              "JasperEngine hang report v1\nproduct: Test Game\nphase: loading\nbusy_scopes: Importing model.glb\n");
    dir.write("reports/" + sessionId(3) + "/session.json", "{\"product\": \"Test Game\", \"version\": \"2.0\"}\n");

    const auto crashReport = crash::readReport(crashed);
    ASSERT_TRUE(crashReport);
    EXPECT_EQ(crashReport->kind, "crash");
    EXPECT_EQ(crashReport->reason, "SIGSEGV (invalid memory access)");
    EXPECT_EQ(crashReport->product, "Test Game");
    EXPECT_FALSE(crashReport->handled);

    const auto hang = crash::readReport(hung);
    ASSERT_TRUE(hang);
    EXPECT_EQ(hang->kind, "hang");
    EXPECT_EQ(hang->reason, "not responding (Importing model.glb)");

    const auto gone = crash::readReport(dir.path() / "reports" / sessionId(3));
    ASSERT_TRUE(gone);
    EXPECT_EQ(gone->kind, "abnormal_exit");
    EXPECT_EQ(gone->version, "2.0");
    EXPECT_EQ(gone->time, "2026-01-03T12:00:00Z");
}

TEST(CrashHook, DeliversPendingOnce) {
    TempDir dir;
    fakeReport(dir, sessionId(1));
    ASSERT_EQ(runCrashTest({"--mode", "hook", "--out", dir.str()}), 0);
    std::vector<std::string> calls = lines(dir.read("hook-calls.txt"));
    ASSERT_EQ(calls.size(), 1u);
    EXPECT_EQ(calls[0], sessionId(1) + " crash");
    EXPECT_TRUE(dir.exists("reports/" + sessionId(1) + "/handled")) << "the hook took it";

    ASSERT_EQ(runCrashTest({"--mode", "hook", "--out", dir.str()}), 0);
    EXPECT_EQ(lines(dir.read("hook-calls.txt")).size(), 1u) << "a handled report is not offered again";
}

TEST(CrashHook, DeclinedReportStaysPending) {
    TempDir dir;
    fakeReport(dir, sessionId(1));
    ASSERT_EQ(runCrashTest({"--mode", "hook", "--decline", "--out", dir.str()}), 0);
    ASSERT_EQ(runCrashTest({"--mode", "hook", "--decline", "--out", dir.str()}), 0);
    EXPECT_EQ(lines(dir.read("hook-calls.txt")).size(), 2u) << "offered again at the next start";
    EXPECT_FALSE(dir.exists("reports/" + sessionId(1) + "/handled"));
}

TEST(CrashSession, CleanExitLeavesNothing) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "session", "--out", dir.str()}), 0);
    ASSERT_EQ(runCrashTest({"--mode", "list", "--out", dir.str()}), 0);
    const std::vector<std::string> report = lines(dir.read("reports.txt"));
    ASSERT_GE(report.size(), 2u);
    EXPECT_EQ(report[0], "abnormal 0");
    EXPECT_EQ(report[1], "last -");
    EXPECT_EQ(report.size(), 2u) << "no report folder for a clean session";
}

TEST(CrashSession, AbandonedSessionIsAbnormalExit) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "session", "--abandon", "--out", dir.str()}), 3);
    ASSERT_EQ(runCrashTest({"--mode", "list", "--out", dir.str()}), 0);
    const std::vector<std::string> report = lines(dir.read("reports.txt"));
    ASSERT_EQ(report.size(), 3u) << dir.read("reports.txt");
    EXPECT_EQ(report[0], "abnormal 1");
    ASSERT_EQ(report[1].rfind("last ", 0), 0u);
    const std::string id = report[1].substr(5);
    EXPECT_EQ(report[2], id + " abnormal_exit 0");
    EXPECT_TRUE(dir.exists("reports/" + id + "/session.json"));
    EXPECT_FALSE(dir.exists("sessions/" + id.substr(id.find('-') + 1) + ".json")) << "the stale marker is consumed";
}

TEST(CrashSession, RelativeRootBecomesAbsolute) {
    TempDir dir;
    // the child runs in this process's working directory: name the root relative to it
    const fs::path relative = fs::relative(dir.path(), fs::current_path());
    ASSERT_TRUE(relative.is_relative());
    ASSERT_EQ(runCrashTest({"--mode", "where", "--out", relative.string()}), 0);
    std::string where = dir.read("where.txt");
    while (!where.empty() && (where.back() == '\n' || where.back() == '\r')) where.pop_back();
    const fs::path reports(where);
    EXPECT_TRUE(reports.is_absolute()) << where << ": crash.txt and the stderr line name the folder absolutely";
    EXPECT_TRUE(fs::equivalent(reports, dir.path() / "reports")) << where;
}

TEST(CrashRing, LogTailKeepsTheLastLines) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "ring", "--out", dir.str()}), 0);
    const std::string ring = dir.read("ring.txt");
    EXPECT_NE(ring.find("ring line 300\n"), std::string::npos);
    EXPECT_NE(ring.find("crash test mode ring"), std::string::npos);
    EXPECT_NE(ring.find("INFO "), std::string::npos) << "each line carries its level";
}

TEST(CrashHang, WatchdogWritesAHangReportIntoTheSession) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "hang", "--out", dir.str()}), 0);
    std::string text;
    for (const auto& entry : fs::recursive_directory_iterator(dir.path() / "reports")) {
        if (entry.path().filename() == "hang-001.txt") text = dir.read(fs::relative(entry.path(), dir.path()).string());
    }
    ASSERT_FALSE(text.empty()) << "no hang-001.txt";
    EXPECT_EQ(text.rfind("JasperEngine hang report v1\n", 0), 0u);
    EXPECT_NE(text.find("phase: crash-test:stall"), std::string::npos);
    EXPECT_NE(text.find("product: jasperengine-crash-test"), std::string::npos);
    EXPECT_NE(text.find("crashTestStall"), std::string::npos) << text;
}

// The worker never ran a guard, so the handler reads the guard's per-thread state there for the
// first time, inside the signal: it must not run thread-local initialization (#1327)
TEST(CrashGuard, WorkerCrashReachesHandler) {
    TempDir dir;
#if (defined(JASPERENGINE_SANITIZE_THREAD) || defined(__SANITIZE_THREAD__)) && !defined(_WIN32)
    // ThreadSanitizer in the child writes its reports into the test's directory
    const char* inherited = std::getenv("TSAN_OPTIONS");
    const std::string previous = inherited ? inherited : "";
    const std::string options = (previous.empty() ? "" : previous + ":") + "log_path=" + dir.str() + "/tsan";
    setenv("TSAN_OPTIONS", options.c_str(), 1);
#endif
    const int result = runCrashTest({"--mode", "guard_worker", "--out", dir.str()});
#if (defined(JASPERENGINE_SANITIZE_THREAD) || defined(__SANITIZE_THREAD__)) && !defined(_WIN32)
    if (inherited) setenv("TSAN_OPTIONS", previous.c_str(), 1);
    else unsetenv("TSAN_OPTIONS");
    for (const auto& entry : fs::directory_iterator(dir.path())) {
        if (entry.path().filename().string().rfind("tsan", 0) != 0) continue;
        const std::string tsan = dir.read(entry.path().filename().string());
        EXPECT_EQ(tsan.find("signal-unsafe call inside of a signal"), std::string::npos) << tsan;
    }
#endif
    EXPECT_NE(result, -1) << "crashing worker hung";
    EXPECT_NE(result, 0);
    bool reported = false;
    for (const auto& entry : fs::recursive_directory_iterator(dir.path())) {
        if (entry.path().filename() == "crash.txt") reported = true;
    }
    EXPECT_TRUE(reported) << "a worker crash during a Lua guard must reach the engine handler";
}

#if !defined(_WIN32)
TEST(CrashChain, PreviousHandlerMayReturn) {
    TempDir dir;
    EXPECT_EQ(runCrashTest({"--mode", "chain_return", "--out", dir.str()}), 0);
    EXPECT_TRUE(dir.exists("sentinel"));
}
TEST(CrashChain, PreviousHandlerRuns) {
    TempDir dir;
    EXPECT_NE(runCrashTest({"--mode", "chain", "--out", dir.str()}), -1);
    EXPECT_TRUE(dir.exists("sentinel"));
}
TEST(CrashGuard, RecoveredCrashOnlyAddsBreadcrumb) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "guard_recover", "--out", dir.str()}), 0);
    EXPECT_NE(dir.read("ring.txt").find("recovered a guarded callback crash"), std::string::npos);
    EXPECT_TRUE(fs::is_empty(dir.path() / "reports"));
}
#endif

// ---- the Gameplay Journal beside a hang report, user reports (docs/specs/shipped-game-diagnostics.md)

namespace {

    // the file named `name` in the one report folder under the root that has it ("" when none)
    std::string findReportFile(const TempDir& dir, const std::string& name, fs::path* folder = nullptr) {
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(dir.path() / "reports", ec)) {
            if (entry.path().filename() == name) {
                if (folder) *folder = entry.path().parent_path();
                return dir.read(fs::relative(entry.path(), dir.path()).string());
            }
        }
        return {};
    }

    // a 1920x1080 frame of noise (the worst case for JPEG)
    std::vector<uint8_t> noiseFrame(int width, int height) {
        std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4);
        uint32_t state = 12345u;
        for (size_t i = 0; i < rgba.size(); i++) {
            state = state * 1664525u + 1013904223u;
            rgba[i] = static_cast<uint8_t>(state >> 24);
        }
        return rgba;
    }

    std::vector<uint8_t> captured;
    int capturedWidth = 0, capturedHeight = 0;
    // the stand-in readback's own time: R31 budgets the capture beyond it
    double readbackMs = 0.0;

    bool readCaptured(std::vector<uint8_t>& rgba, int& width, int& height, std::string&) {
        const auto start = std::chrono::steady_clock::now();
        rgba = captured;
        width = capturedWidth;
        height = capturedHeight;
        readbackMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return true;
    }

    // A capture waits for no shader, pipeline or texture being made (spec S32), which is the whole
    // process's state: an earlier test's pending GPU creation, which only a drawn frame finishes, held
    // the one frame these tests draw. They read a stand-in frame, so the wait is not theirs to test
    // (CrashUserGpuTest holds it on purpose)
    bool creationIdleForTheStandIn() { return true; }

    struct StandInFrameIsIdle {
        StandInFrameIsIdle() { diag::userreport::setCreationIdleProbeForTesting(&creationIdleForTheStandIn); }
        ~StandInFrameIsIdle() { diag::userreport::setCreationIdleProbeForTesting(nullptr); }
    };

    // A worker posts the result before the next update. Without a worker the first
    // update encodes the frame and the second delivers the callback.
    void finishCapture(ReportEncode& encode) {
        ASSERT_TRUE(encode.wait());
        jobs::drainMainQueue();
        diag::userreport::update();
        if (!encode.queued()) diag::userreport::update();
    }

}

TEST(CrashHang, WatchdogWritesTheJournalBesideTheHangReport) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "hang", "--journal", "--out", dir.str()}), 0);
    fs::path hangFolder, journalFolder;
    ASSERT_FALSE(findReportFile(dir, "hang-001.txt", &hangFolder).empty()) << "no hang-001.txt";
    const std::string journal = findReportFile(dir, "journal.txt", &journalFolder);
    ASSERT_FALSE(journal.empty()) << "no journal.txt";
    EXPECT_EQ(hangFolder, journalFolder) << "beside the hang report";
    EXPECT_EQ(journal.rfind("JasperEngine journal v1\n", 0), 0u) << journal;
    EXPECT_NE(journal.find(" test.two name=forest-2 seed=42\n"), std::string::npos) << journal;
}

TEST(CrashUser, EncodeLadderFitsTheCap) {
    const std::vector<uint8_t> noise = noiseFrame(1920, 1080);
    const diag::userreport::Encoded fitted = diag::userreport::encode(noise, 1920, 1080, 1280, 100u << 10);
    ASSERT_FALSE(fitted.jpeg.empty()) << fitted.error;
    EXPECT_LE(fitted.jpeg.size(), 100u << 10);
    EXPECT_EQ(static_cast<uint8_t>(fitted.jpeg[0]), 0xFF);
    EXPECT_EQ(static_cast<uint8_t>(fitted.jpeg[1]), 0xD8);
    const bool ladder = fitted.width == 1280 && fitted.height == 720 &&
        (fitted.quality == 80 || fitted.quality == 70 || fitted.quality == 60 || fitted.quality == 50 || fitted.quality == 40);
    const bool half = fitted.width == 640 && fitted.height == 360 && fitted.quality == 40;
    EXPECT_TRUE(ladder || half) << fitted.width << "x" << fitted.height << " q" << fitted.quality;

    // through the draft: nothing fits 1 KiB, so no screenshot and the reason
    const StandInFrameIsIdle idle;
    captured = noise;
    capturedWidth = 1920;
    capturedHeight = 1080;
    bool called = false, ok = true;
    std::string error;
    diag::userreport::begin([&](bool shot, const std::string& why) {
        called = true;
        ok = shot;
        error = why;
    }, 1280, 1024);
    ASSERT_TRUE(diag::userreport::wantsCapture());
    ReportEncode encode;
    diag::userreport::beforeCaptureFrame();
    diag::userreport::frameDrawn(&readCaptured);
    finishCapture(encode);
    ASSERT_TRUE(called) << "the callback never ran";
    EXPECT_FALSE(ok);
    EXPECT_EQ(error, "screenshot_too_large");
    EXPECT_TRUE(diag::userreport::hasDraft());
    EXPECT_FALSE(diag::userreport::draftHasScreenshot());
    diag::userreport::reset();
}

TEST(CrashUser, CreateWritesAUserFolder) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "user", "--journal", "--out", dir.str()}), 0);
    const std::vector<std::string> results = lines(dir.read("user-results.txt"));
    ASSERT_EQ(results.size(), 3u) << dir.read("user-results.txt");
    ASSERT_EQ(results[0].rfind("ok ", 0), 0u) << results[0];
    const std::string id = results[0].substr(3, results[0].find(' ', 3) - 3);
    EXPECT_EQ(id.substr(id.size() - 6), "-user1");
    EXPECT_EQ(results[0].substr(results[0].size() - 5), " user");
    EXPECT_EQ(results[1], "reason user report (gameplay): the door does not open");

    const fs::path folder = dir.path() / "reports" / id;
    const std::string user = dir.read("reports/" + id + "/user.txt");
    EXPECT_EQ(user.rfind("JasperEngine user report v1\n", 0), 0u) << user;
    for (const char* key : {"product: jasperengine-crash-test\n", "version: test\n", "build_id: ", "platform: ", "backend: none\n",
                            "session: ", "time: ", "category: gameplay\n", "build: nightly\n", "field.level: forest-2\n",
                            "field.try: 1\n", "note:\nthe door does not open\nsecond line\n"}) {
        EXPECT_NE(user.find(key), std::string::npos) << key << " in\n" << user;
    }
    const std::string device = dir.read("reports/" + id + "/device.json");
    for (const char* key : {"product", "version", "build_id", "platform", "backend", "os_version", "gpu", "gpu_driver", "device_tier",
                            "tier_reason", "gpu_quirks", "memory_mb", "cores", "screen", "width", "height", "dpi_scale",
                            "thermal_state", "low_memory_warnings", "uptime_s", "session"}) {
        EXPECT_NE(device.find("\"" + std::string(key) + "\""), std::string::npos) << key << " in\n" << device;
    }
    const std::string journal = dir.read("reports/" + id + "/journal.txt");
    EXPECT_NE(journal.find(" test.three hard=true\n"), std::string::npos) << journal;
    EXPECT_NE(dir.read("reports/" + id + "/log-tail.txt").find("crash test mode user"), std::string::npos);

    const auto report = crash::readReport(folder);
    ASSERT_TRUE(report);
    EXPECT_EQ(report->kind, "user");
    EXPECT_EQ(report->reason, "user report (gameplay): the door does not open");
    EXPECT_EQ(report->category, "gameplay");
    EXPECT_EQ(report->product, "jasperengine-crash-test");
}

TEST(CrashUser, FourthPendingReportIsRefused) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "user", "--count", "4", "--out", dir.str()}), 0);
    const std::vector<std::string> results = lines(dir.read("user-results.txt"));
    ASSERT_EQ(results.size(), 6u) << dir.read("user-results.txt");
    for (int i = 0; i < 3; i++) { EXPECT_EQ(results[i].rfind("ok ", 0), 0u) << results[i]; }
    EXPECT_EQ(results[3], "error too_many_pending: upload a report or Crash.markHandled(id) first");
    size_t folders = 0;
    for (const auto& entry : fs::directory_iterator(dir.path() / "reports")) folders += entry.is_directory() ? 1 : 0;
    EXPECT_EQ(folders, 3u) << "the refused one writes nothing";
}

TEST(CrashUser, UnsentReportIsOfferedNextStart) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "user", "--out", dir.str()}), 0);
    const std::vector<std::string> results = lines(dir.read("user-results.txt"));
    ASSERT_EQ(results.size(), 3u);
    const std::string id = results[0].substr(3, results[0].find(' ', 3) - 3);
    EXPECT_EQ(results[2], "pending") << "this session's own user report waits for the next start";

    ASSERT_EQ(runCrashTest({"--mode", "hook", "--decline", "--out", dir.str()}), 0);
    const std::vector<std::string> calls = lines(dir.read("hook-calls.txt"));
    ASSERT_EQ(calls.size(), 1u) << dir.read("hook-calls.txt");
    EXPECT_EQ(calls[0], id + " user");
}

TEST(CrashUserBench, CreateReportWrites) {
    TempDir dir;
    ASSERT_EQ(runCrashTest({"--mode", "user_bench", "--journal", "--out", dir.str()}), 0);
    const double createMs = std::stod(dir.read("user-bench.txt"));

    // the capture's main-thread share beyond the readback, and the encode, at 1920x1080
    captured = noiseFrame(1920, 1080);
    for (size_t i = 0; i < captured.size(); i++) captured[i] = static_cast<uint8_t>((i / 4 % 1920) * 255 / 1919);
    capturedWidth = 1920;
    capturedHeight = 1080;
    const StandInFrameIsIdle idle;
    bool called = false;
    diag::userreport::begin([&](bool, const std::string&) { called = true; });
    ReportEncode encode;
    diag::userreport::beforeCaptureFrame();
    const auto captureStart = std::chrono::steady_clock::now();
    diag::userreport::frameDrawn(&readCaptured);
    // R31: the main thread's share beyond the readback's wait (here a copy of the frame), which
    // the capture's log line reports on its own
    const double captureMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - captureStart).count() - readbackMs;
    finishCapture(encode);
    ASSERT_TRUE(called);
    diag::userreport::reset();
    const auto encodeStart = std::chrono::steady_clock::now();
    const diag::userreport::Encoded encoded = diag::userreport::encode(captured, 1920, 1080, 1280, 600u << 10);
    const double encodeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - encodeStart).count();
    EXPECT_EQ(encoded.width, 1280);

    std::printf("[bench] User report: createReport %.2f ms, capture main thread %.2f ms (+ the readback, %.2f ms), encode 1920x1080 -> 1280x720 %.1f ms\n",
                createMs, captureMs, readbackMs, encodeMs);
    const double slack = testsupport::perfSlack();
    if (slack > 0.0) {
        EXPECT_LE(createMs, 10.0 * slack) << "R14";
        EXPECT_LE(captureMs, 2.0 * slack) << "R31";
        EXPECT_LE(encodeMs, 60.0 * slack) << "R31";
    }
}

// A report's place on a run's timeline (crash.txt's and the hang reports' time_utc, frame): the
// fatal path formats the UTC time by hand, with no gmtime or strftime
TEST(CrashReportTime, UtcIsFormattedByHand) {
    const std::pair<int64_t, const char*> cases[] = {
        {0, "1970-01-01T00:00:00.000Z"}, {951782400123, "2000-02-29T00:00:00.123Z"},
        {1709164800000, "2024-02-29T00:00:00.000Z"}, {1765099265123, "2025-12-07T09:21:05.123Z"},
        {4102444799999, "2099-12-31T23:59:59.999Z"}};
    for (const auto& [ms, expected] : cases) {
        char text[64];
        const size_t n = crash::detail::appendUtcMillis(text, sizeof(text), 0, ms);
        EXPECT_EQ(std::string(text, n), expected) << ms;
    }
}

TEST(CrashReportTime, TheNormalContextLinesCarryTheFrame) {
    diag::watchdog::setFrameInfo(4321, 16.0f);
    const std::string lines = crash::reportTimeLines(true);
    EXPECT_NE(lines.find("time_utc: 20"), std::string::npos) << lines;
    EXPECT_NE(lines.find("\ntime_since_start_ms: "), std::string::npos) << lines;
    EXPECT_NE(lines.find("\nframe: 4321\n"), std::string::npos) << lines;
    EXPECT_EQ(crash::reportTimeLines(false).find("frame:"), std::string::npos);
}

// A crash's report says when it was written (within the run) and at which drawn frame
// (jasperengine-crash-test sets frame 1234 as Engine::systemDraw would), and so does a hang's
TEST(CrashReportTime, ACrashAndAHangSayWhenAndAtWhichFrame) {
    for (const char* mode : {"segv", "hang"}) {
        TempDir dir;
        const auto before = std::chrono::system_clock::now();
        const int result = runCrashTest({"--mode", mode, "--out", dir.str()});
        const auto after = std::chrono::system_clock::now();
        ASSERT_NE(result, -1) << mode;
        const std::string name = std::string(mode) == "hang" ? "hang-001.txt" : "crash.txt";
        std::string text;
        for (const auto& entry : fs::recursive_directory_iterator(dir.path() / "reports")) {
            if (entry.path().filename() == name) text = dir.read(fs::relative(entry.path(), dir.path()).string());
        }
        ASSERT_FALSE(text.empty()) << mode << ": no " << name;
        EXPECT_NE(text.find("\nframe: 1234\n"), std::string::npos) << text;
        EXPECT_NE(text.find("\ntime_since_start_ms: "), std::string::npos) << text;
        const size_t at = text.find("\ntime_utc: ");
        ASSERT_NE(at, std::string::npos) << text;
        // the same text for the window's ends: the report's time sorts between them
        auto utc = [](std::chrono::system_clock::time_point t, int64_t slackMs) {
            const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(t.time_since_epoch()).count() + slackMs;
            char out[64];
            return std::string(out, crash::detail::appendUtcMillis(out, sizeof(out), 0, ms));
        };
        const std::string written = text.substr(at + 11, 24);
        EXPECT_EQ(written.size(), 24u) << text;
        EXPECT_LE(utc(before, -2000), written) << mode;
        EXPECT_GE(utc(after, 2000), written) << mode;
    }
}

}  // namespace CrashReportsTest_cpp
