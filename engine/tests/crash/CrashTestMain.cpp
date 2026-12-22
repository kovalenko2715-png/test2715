// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// jasperengine-crash-test --mode <mode> --out DIR [--decline] [--abandon]: the process the
// crash-diagnostics tests start (engine/tests/core/diag, engine/tests/crash/test_crash.py). It
// installs the crash handler with DIR as its report root, logs a line, then:
//
//   segv, abort, terminate, stack_overflow, worker_segv, fpe, pure_call
//            crashes that way (debugCrash), after logging "last line before the crash"
//   hook     sets a report hook that appends each report's id to DIR/hook-calls.txt and takes
//            it (--decline: leaves it pending)
//   session  exits cleanly (--abandon: exits without the clean shutdown, as a killed process)
//   list     writes DIR/reports.txt: "abnormal <0|1>", "last <id|->", then "<id> <kind> <handled>"
//   where    writes the reports directory install resolved to DIR/where.txt (DIR may be relative)
//   ring     logs 300 lines, writes the crash ring to DIR/ring.txt
//   hang     stalls the main thread under a watchdog with a controlled clock
//   savegame_loop  writes a 4 MiB SaveGame slot (DIR/saves/slot1) again and again until killed
//            (SaveGameKillSlow); JASPER_SAVEGAME_INPLACE=1 rewrites one file in place instead,
//            the red control of that test
//   user     creates --count N user reports (Crash.createReport's C++ side) with a tag and a
//            field; writes DIR/user-results.txt: "ok <id> <kind>" or "error <reason>" per report,
//            "reason <reason>" of the first, then "pending <id>..." (this session's pendingReports)
//   user_bench  creates one user report and writes its time to DIR/user-bench.txt (ms)
//   threads  (Linux) parks five threads: "Park A", "Park B" and "Park C" (thread::spawnNamed) in
//            crashTestParkedA/B/C, "Foreign park" (a raw pthread: no alternate stack, as Mesa's) in
//            crashTestParkedForeign, "Blocked park" with every signal blocked; then segfaults
//   heap_smash  (Linux, glibc's allocator) parks "Park A", overwrites a freed chunk's free-list links
//            and allocates: glibc aborts inside malloc ("corrupted ... list") or faults following
//            the smashed link, with its arena locked either way
//
// --journal configures a 16 KiB Gameplay Journal before the install and logs three entries
// (test.one, test.two, test.three) before the mode runs.

#include "diag/CrashHandler.h"
#include "diag/detail/CrashState.h"
#include "diag/HangWatchdog.h"
#include "../core/support/AsyncReceipts.h"
#include "io/AtomicFile.h"
#include "jobs/JobSystem.h"
#include "save/SaveFormat.h"
#include "save/SaveGameStore.h"
#include "diag/Journal.h"
#include "diag/UserReport.h"
#include "log/Logger.h"
#include "util/CrashGuard.h"
#include "thread/ThreadUtil.h"

#include <chrono>
#include <csignal>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#endif

using namespace jasperengine;

namespace je_crash_test {
    std::atomic<bool> reportEntered{false};
    bool recursiveFault = false;
#if defined(_WIN32)
    bool recursiveAbort = false;
#endif
    void pauseReport() {
        reportEntered.store(true, std::memory_order_release);
        if (recursiveFault) {
#if defined(_WIN32)
            if (recursiveAbort) std::abort();
            RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
#else
            raise(SIGSEGV);
#endif
        }
        // Deterministically leave time for a different thread to fault inside this report.
        // The POSIX hook itself only uses lock-free atomics and async-signal-safe calls.
#if defined(_WIN32)
        Sleep(250);
#else
        timespec pause{0, 250000000};
        while (nanosleep(&pause, &pause) != 0) {}
#endif
    }

#if !defined(_WIN32)
    char sentinelPath[1024]{};
    bool previousReturns = false;
    void previousHandler(int sig, siginfo_t*, void*) {
        int fd = open(sentinelPath, O_CREAT | O_WRONLY, 0600);
        if (fd >= 0) {
            const ssize_t ignored = write(fd, sig == SIGTRAP ? "trap\n" : "chained\n", sig == SIGTRAP ? 5 : 8);
            (void)ignored; close(fd);
        }
        if (sig != SIGTRAP && !previousReturns) {
            struct sigaction action{};
            sigemptyset(&action.sa_mask);
            action.sa_handler = SIG_DFL;
            sigaction(sig, &action, nullptr);
            raise(sig);
        }
    }
#endif
#if defined(_MSC_VER)
    __declspec(noinline)
#else
    __attribute__((noinline))
#endif
    void crashTestStall() {
        // A different thread must capture this frame while the main thread is in it.
        std::thread(diag::watchdog::poll).join();
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }

#if defined(__linux__) && !defined(__ANDROID__)
    // the parked threads of the threads / heap_smash modes: each waits in a function of its own,
    // which the report's "threads:" section must show under the thread's name
    std::atomic<int> parked{0};
    std::atomic<bool> unpark{false};
    // (not inlined: a symbolizer names an inlined call's frame after it, not after the parked function)
    __attribute__((noinline)) void parkStep(long nanoseconds) {
        const timespec pause{0, nanoseconds};
        nanosleep(&pause, nullptr);
    }
    __attribute__((noinline)) void crashTestParkedA() {
        parked.fetch_add(1);
        while (!unpark.load()) parkStep(5000000);
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }
    __attribute__((noinline)) void crashTestParkedB() {
        parked.fetch_add(1);
        while (!unpark.load()) parkStep(6000000);
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }
    __attribute__((noinline)) void crashTestParkedC() {
        parked.fetch_add(1);
        while (!unpark.load()) parkStep(7000000);
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }
    __attribute__((noinline)) void crashTestParkedForeign() {
        parked.fetch_add(1);
        while (!unpark.load()) parkStep(8000000);
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }
    void* foreignPark(void*) {
        pthread_setname_np(pthread_self(), "Foreign park");
        crashTestParkedForeign();
        return nullptr;
    }
    void waitParked(int count) {
        while (parked.load() < count) std::this_thread::yield();
    }
#endif

    const char* argument(int argc, char** argv, const char* name) {
        for (int i = 1; i + 1 < argc; i++) {
            if (std::strcmp(argv[i], name) == 0) return argv[i + 1];
        }
        return nullptr;
    }

    bool flag(int argc, char** argv, const char* name) {
        for (int i = 1; i < argc; i++) {
            if (std::strcmp(argv[i], name) == 0) return true;
        }
        return false;
    }

    void log(const std::string& text) {
        Logger::write(LogLevel::Info, logCategoryEngine(), text, nullptr, LogFlagNoRateLimit);
    }

    void appendLine(const std::filesystem::path& file, const std::string& line) {
        std::ofstream out(file, std::ios::app | std::ios::binary);
        out << line << "\n";
    }

}

using namespace je_crash_test;

int main(int argc, char** argv) {
    const char* mode = argument(argc, argv, "--mode");
    const char* out = argument(argc, argv, "--out");
    if (!mode || !out) {
        std::fprintf(stderr, "jasperengine-crash-test --mode <mode> --out DIR [--decline] [--abandon]\n");
        return 2;
    }
    const std::filesystem::path root(out);
    std::filesystem::create_directories(root);

    Logger::Config logging;
    logging.asyncDrain = false;
    Logger::init(logging);

    if (std::strcmp(mode, "savegame_loop") == 0) {
        // each snapshot is whole and tells which one it is: {"i": n, "blob": 4 MiB of 'a' + n % 26}
        savegame::SaveGameStore& store = savegame::SaveGameStore::instance();
        store.setFolder(root / "saves");
        const bool inPlace = std::getenv("JASPER_SAVEGAME_INPLACE") != nullptr;
#if !defined(_WIN32)
        // The parent chooses a cut point on the second generation, after one good snapshot.
        const char* stopAt = argument(argc, argv, "--stop-at");
#endif
        for (int64_t i = 1;; i++) {
            std::string payload;
            savegame::SaveError error;
            nlohmann::json value = {{"i", i}, {"blob", std::string(4 * 1024 * 1024, static_cast<char>('a' + i % 26))}};
            if (!savegame::fromJson(value, payload, error)) return 3;
            if (inPlace) {
                savegame::SaveFile file;
                file.generation = 1;
                file.sections.push_back({"main", std::make_shared<const std::string>(std::move(payload))});
                const std::string bytes = savegame::buildSaveFile(file);
                std::filesystem::create_directories(root / "saves");
                std::ofstream stream(root / "saves" / "slot1.g1.jsave", std::ios::binary | std::ios::trunc);
#if !defined(_WIN32)
                if (stopAt && i == 2){
                    const int chunk = std::atoi(stopAt);
                    const size_t count = chunk > 0 ? (static_cast<size_t>(chunk) - 1) * io::kWriteChunkSize :
                                         (std::strcmp(stopAt, "open") == 0 ? 0 : bytes.size());
                    if (count > bytes.size()) return 3;
                    stream.write(bytes.data(), static_cast<std::streamsize>(count)).flush();
                    std::raise(SIGSTOP);
                    return 3;
                }
#endif
                stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                continue;
            }
#if !defined(_WIN32)
            if (stopAt && i == 2){
                io::setAtomicFileFaultInjector([stopAt, chunk = std::atoi(stopAt)]
                    (std::string_view step, const std::filesystem::path&) mutable {
                    if (step == stopAt || (step == "write" && --chunk == 0)) std::raise(SIGSTOP);
                    return std::error_code();
                });
            }
#endif
            if (!store.write("slot1", "main", std::move(payload), savegame::WriteOptions(), nullptr).ok()) return 3;
            if (!store.flush("slot1").ok()) return 3;
            jobs::drainMainQueue();
#if !defined(_WIN32)
            if (stopAt && i == 2){
                if (std::strcmp(stopAt, "published") == 0) std::raise(SIGSTOP);
                return 3; // missing cut point: let the waiting parent fail
            }
#endif
        }
    }

    diag::crash::Config config;
    config.product = "jasperengine-crash-test";
    config.root = root;
    config.version = "test";
    config.backend = "none";
#if !defined(_WIN32)
    if (std::strcmp(mode, "chain") == 0 || std::strcmp(mode, "chain_return") == 0 ||
            std::strcmp(mode, "chain_after_return") == 0 || std::strncmp(mode, "recursive_chain", 15) == 0) {
        previousReturns = std::strcmp(mode, "recursive_chain_return") == 0;
        const std::string file = (root / "sentinel").string();
        std::memcpy(sentinelPath, file.c_str(), file.size() + 1);
        struct sigaction sentinel{};
        sigemptyset(&sentinel.sa_mask);
        sentinel.sa_sigaction = previousHandler;
        sentinel.sa_flags = SA_SIGINFO;
        sigaction((std::strcmp(mode, "chain") == 0 || std::strncmp(mode, "recursive_chain", 15) == 0) ? SIGSEGV : SIGTRAP, &sentinel, nullptr);
        if (std::strcmp(mode, "chain_after_return") == 0) sigaction(SIGSEGV, &sentinel, nullptr);
    }
#endif
#if defined(_WIN32)
    if (std::strcmp(mode, "recursive_abort") == 0) {
        // Recursive faults must bypass a previous abort callback that cannot make progress.
        std::signal(SIGABRT, [](int) { Sleep(10000); });
    }
#endif
    const bool withJournal = flag(argc, argv, "--journal");
    if (withJournal) diag::journal::configure(16 << 10);
    diag::crash::install(config);
    // as Engine::systemDraw reports each drawn frame: crash.txt's "frame:" says this one
    diag::watchdog::setFrameInfo(1234, 16.0f);
    log(std::string("crash test mode ") + mode);
    if (withJournal) {
        const diag::journal::Field one[] = {{"n", int64_t(1)}};
        const diag::journal::Field two[] = {{"name", std::string_view("forest-2")}, {"seed", int64_t(42)}};
        const diag::journal::Field three[] = {{"hard", true}};
        diag::journal::log("test.one", one);
        diag::journal::log("test.two", two);
        diag::journal::log("test.three", three);
    }

    const std::string name = mode;
#if !defined(_WIN32)
    if (name == "bus") {
        log("last line before the crash");
        raise(SIGBUS);
        return 1;
    }
    if (name == "chain_after_return") {
        log("last line before the crash");
        raise(SIGTRAP); // The saved handler returns after a complete engine report.
        raise(SIGSEGV); // A later fault must still reach its own saved handler.
        return 1;
    }
    if (name == "chain_return") {
        raise(SIGTRAP);
        diag::crash::shutdown();
        Logger::shutdown();
        return 0;
    }
#endif
    if (name == "concurrent" || name == "recursive" || name == "recursive_chain" || name == "recursive_chain_return" || name == "recursive_abort") {
        log("last line before the crash");
        recursiveFault = name != "concurrent";
#if defined(_WIN32)
        recursiveAbort = name == "recursive_abort";
#endif
        diag::crash::detail::state().beforeReportForTesting = pauseReport;
        auto first = thread::spawnNamed("First fault", [] { diag::crash::debugCrash("segv"); });
        if (!recursiveFault) {
            while (!reportEntered.load(std::memory_order_acquire)) std::this_thread::yield();
            auto second = thread::spawnNamed("Second fault", [] { diag::crash::debugCrash("segv"); });
            second.join();
        }
        first.join();
        return 1;
    }
#if defined(_WIN32)
    if (name == "cached_thread_name") {
        log("last line before the crash");
        auto worker = thread::spawnNamed("Cached fault", [] {
            // prepareThread already captured the name. A live lookup from the writer
            // would see this newer name (and could allocate behind a held heap lock).
            using SetDescription = HRESULT (WINAPI*)(HANDLE, PCWSTR);
            auto setDescription = reinterpret_cast<SetDescription>(
                GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"));
            if (setDescription) setDescription(GetCurrentThread(), L"Changed after preparation");
            diag::crash::debugCrash("segv");
        });
        worker.join();
        return 1;
    }
#endif
    if (name == "chain") { log("last line before the crash"); diag::crash::debugCrash("segv"); }
#if defined(__linux__) && !defined(__ANDROID__)
    if (name == "threads") {
        auto a = thread::spawnNamed("Park A", [] { crashTestParkedA(); });
        auto b = thread::spawnNamed("Park B", [] { crashTestParkedB(); });
        auto c = thread::spawnNamed("Park C", [] { crashTestParkedC(); });
        auto blocked = thread::spawnNamed("Blocked park", [] {
            sigset_t all;
            sigfillset(&all);
            pthread_sigmask(SIG_BLOCK, &all, nullptr);
            parked.fetch_add(1);
            while (!unpark.load()) parkStep(9000000);
        });
        pthread_t foreign{};
        pthread_create(&foreign, nullptr, foreignPark, nullptr);
        waitParked(5);
        log("last line before the crash");
        diag::crash::debugCrash("segv");
        return 1;
    }
    if (name == "heap_smash") {
        auto a = thread::spawnNamed("Park A", [] { crashTestParkedA(); });
        waitParked(1);
        log("last line before the crash");
        // past tcache's sizes: a freed chunk goes to the unsorted bin, its links in its first 16 bytes
        void* (*volatile allocate)(size_t) = std::malloc;
        void (*volatile release)(void*) = std::free;
        char* chunk = static_cast<char*>(allocate(0x500));
        char* guard = static_cast<char*>(allocate(0x500));
        volatile uintptr_t freed = reinterpret_cast<uintptr_t>(chunk);
        release(chunk);
        volatile uint64_t* links = reinterpret_cast<volatile uint64_t*>(freed);
        links[0] = 0x4141414141414141ull;
        links[1] = 0x4242424242424242ull;
        // the next allocation walks the unsorted bin: glibc aborts or faults, its arena lock held
        char* again = static_cast<char*>(allocate(0x600));
        std::fprintf(stderr, "heap_smash: glibc did not abort (%p %p)\n", static_cast<void*>(guard), static_cast<void*>(again));
        return 1;
    }
#endif
    if (name == "worker_stack_overflow") {
        log("last line before the crash");
        auto worker = thread::spawnNamed("Overflow worker", [] { diag::crash::debugCrash("stack_overflow"); });
        worker.join();
        return 1;
    }
    if (name == "guard_recover") {
#if !defined(_WIN32)
        CrashInfo info{};
        if (callWithCrashGuard([] { raise(SIGSEGV); }, &info)) return 1;
        std::ofstream(root / "ring.txt", std::ios::binary) << diag::crash::ringContents();
        diag::crash::shutdown();
        Logger::shutdown();
        return 0;
#endif
    }
    if (name == "guard_worker") {
        CrashInfo info{};
        callWithCrashGuard([] {
            auto worker = thread::spawnNamed("Guard worker", [] { diag::crash::debugCrash("segv"); });
            worker.join();
        }, &info);
        return 1;
    }
    if (diag::crash::isDebugCrashMode(name) && name != "hang") {
        log("last line before the crash");
        diag::crash::debugCrash(name);
        return 1;
    }
    if (name == "hook") {
        const bool decline = flag(argc, argv, "--decline");
        diag::crash::setReportHook([root, decline](const diag::crash::ReportInfo& report) {
            appendLine(root / "hook-calls.txt", report.id + " " + report.kind);
            return !decline;
        });
    } else if (name == "session") {
        if (flag(argc, argv, "--abandon")) {
            Logger::shutdown();
            std::_Exit(3);
        }
    } else if (name == "list") {
        std::ofstream file(root / "reports.txt", std::ios::binary);
        file << "abnormal " << (diag::crash::lastSessionEndedAbnormally() ? 1 : 0) << "\n";
        const auto last = diag::crash::lastSessionReport();
        file << "last " << (last ? last->id : std::string("-")) << "\n";
        for (const diag::crash::ReportInfo& report : diag::crash::listReports()) {
            file << report.id << " " << report.kind << " " << (report.handled ? 1 : 0) << "\n";
        }
    } else if (name == "user" || name == "user_bench") {
        const char* countText = argument(argc, argv, "--count");
        const int count = name == "user_bench" ? 1 : (countText ? std::atoi(countText) : 1);
        diag::crash::setTag("build", "nightly");
        std::ofstream results(root / (name == "user" ? "user-results.txt" : "user-bench.txt"), std::ios::binary);
        std::string firstReason;
        for (int i = 0; i < count; i++) {
            diag::userreport::Options options;
            options.note = "the door does not open\nsecond line";
            options.category = "gameplay";
            options.fields = {{"level", "forest-2"}, {"try", std::to_string(i + 1)}};
            std::string error;
            const auto start = std::chrono::steady_clock::now();
            const std::optional<diag::crash::ReportInfo> report = diag::userreport::create(options, error);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (name == "user_bench") {
                results << ms << "\n";
                break;
            }
            if (report) {
                results << "ok " << report->id << " " << report->kind << "\n";
                if (firstReason.empty()) firstReason = report->reason;
            } else {
                results << "error " << error << "\n";
            }
        }
        if (name == "user") {
            results << "reason " << firstReason << "\n";
            results << "pending";
            for (const diag::crash::ReportInfo& report : diag::crash::pendingReports()) results << " " << report.id;
            results << "\n";
        }
    } else if (name == "where") {
        std::ofstream(root / "where.txt", std::ios::binary) << diag::crash::reportsDirectory().string() << "\n";
    } else if (name == "ring") {
        for (int i = 1; i <= 300; i++) log("ring line " + std::to_string(i));
        std::ofstream(root / "ring.txt", std::ios::binary) << diag::crash::ringContents();
    } else if (name == "hang") {
        diag::WatchdogConfig watch;
        watch.thresholdMs = 200;
        uint64_t now = 0;
        watch.pollMs = 0;
        watch.clock = [&now]() { return now; };
        watch.product = "jasperengine-crash-test";
        diag::watchdog::start(watch);
        // On Windows a stack can name this frame only after the symbols have loaded.
        diag::watchdog::detail::waitForSymbolsForTest(std::chrono::seconds(10));
        diag::heartbeat();
        diag::watchdog::poll();
        now += 700'000'000;
        {
            diag::PhaseScope phase("crash-test:stall");
            crashTestStall();
        }
        diag::heartbeat();
        diag::watchdog::poll();
        diag::watchdog::stop();
    } else {
        std::fprintf(stderr, "jasperengine-crash-test: unknown mode '%s'\n", mode);
        return 2;
    }
    diag::crash::shutdown();
    Logger::shutdown();
    return 0;
}
