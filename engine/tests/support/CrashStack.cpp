// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The signal path calls only async-signal-safe functions: write, open, close, read, poll, pipe2,
// vfork, execve, waitpid, kill, sigaction, sigprocmask, raise, prctl, nanosleep, clock_gettime,
// the prewarmed backtrace and backtrace_symbols_fd, and Logger::flushForCrash (atomics and sleeps).
// What it reads was prepared at install: the modules, addr2line's path, the report's path.

#include "CrashStack.h"

#if defined(__linux__) && defined(__GLIBC__) && !defined(JASPERENGINE_SANITIZE_ADDRESS) && \
    !defined(JASPERENGINE_SANITIZE_THREAD) && !defined(JASPERENGINE_SANITIZE_UNDEFINED) && \
    !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#define JASPER_TEST_CRASH_STACK 1
#endif

#if defined(JASPER_TEST_CRASH_STACK)
#include "diag/detail/CrashFrames.h"
#include "log/Logger.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <execinfo.h>
#include <fcntl.h>
#include <link.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

extern char** environ;

namespace jasperengine::test::crashstack {

    constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
    constexpr size_t kMaxFrames = 64;
    constexpr size_t kMaxModules = 128;
    // addr2line's runs together: a binary with line tables takes seconds; a hung one must not
    // keep the dying process from CI's own timeout
    constexpr uint64_t kSymbolizeMs = 30000;

    struct Module {
        uintptr_t begin = 0;
        uintptr_t end = 0;
        uintptr_t base = 0;
        char path[512]{};
        const char* name = path;
    };
    Module modules[kMaxModules];
    size_t moduleCount = 0;
    char symbolizer[512];     // addr2line's path; empty: module offsets only
    char reportFile[1024];    // <xml>.crash.txt; empty: stderr only
    char testName[512];
    bool testEnded = false;
    std::atomic<long> owner{0};
    char alternateStack[64 * 1024];

    // the crash PC first, then the callers' return addresses
    void* frames[kMaxFrames];
    uintptr_t addresses[kMaxFrames + 1];
    int frameModule[kMaxFrames + 1];
    const char* named[kMaxFrames + 1];        // addr2line's block of the frame, in symbolText
    size_t namedLength[kMaxFrames + 1];
    size_t addressCount = 0;
    char symbolText[128 * 1024];
    size_t symbolUsed = 0;
    char lookups[kMaxFrames + 1][20];
    const char* arguments[kMaxFrames + 12];
    int reportFd = -1;

    void put(const char* text, size_t size){
        for (const int fd : {STDERR_FILENO, reportFd}){
            const char* at = text;
            size_t left = size;
            while (fd >= 0 && left){
                const ssize_t n = write(fd, at, left);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    break;
                at += n;
                left -= static_cast<size_t>(n);
            }
        }
    }

    void put(const char* text){
        put(text, std::strlen(text));
    }

    size_t formatHex(char* out, uintptr_t value){
        char digits[16];
        size_t count = 0;
        do {
            digits[count++] = "0123456789abcdef"[value & 15];
            value >>= 4;
        } while (value);
        out[0] = '0';
        out[1] = 'x';
        for (size_t i = 0; i < count; i++)
            out[2 + i] = digits[count - 1 - i];
        out[2 + count] = 0;
        return 2 + count;
    }

    void putHex(uintptr_t value){
        char text[20];
        put(text, formatHex(text, value));
    }

    void putDecimal(long long value){
        char text[24];
        size_t at = sizeof(text);
        const bool negative = value < 0;
        unsigned long long magnitude = negative ? 0ull - static_cast<unsigned long long>(value) : static_cast<unsigned long long>(value);
        do {
            text[--at] = static_cast<char>('0' + magnitude % 10);
            magnitude /= 10;
        } while (magnitude);
        if (negative)
            text[--at] = '-';
        put(text + at, sizeof(text) - at);
    }

    const char* signalName(int sig){
        switch (sig){
            case SIGSEGV: return "SIGSEGV (invalid memory access)";
            case SIGBUS: return "SIGBUS (bus error)";
            case SIGILL: return "SIGILL (illegal instruction)";
            case SIGFPE: return "SIGFPE (arithmetic error)";
            case SIGABRT: return "SIGABRT (abort)";
            default: return "fatal signal";
        }
    }

    uint64_t nowMs(){
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
    }

    // vfork: no fork handlers and no copy of the heap's locks, which the crash may hold. The child
    // only redirects and execs.
    __attribute__((noinline)) pid_t spawnSymbolizer(int out, int null){
        const pid_t pid = vfork();
        if (pid == 0){
            dup2(out, STDOUT_FILENO);
            if (null >= 0)
                dup2(null, STDERR_FILENO);
            execve(symbolizer, const_cast<char* const*>(arguments), environ);
            _exit(127);
        }
        return pid;
    }

    // addr2line over `arguments`, its output appended to symbolText; false when it did not finish
    bool runSymbolizer(uint64_t deadline){
        int fds[2];
        if (pipe2(fds, O_CLOEXEC) != 0)
            return false;
        const int null = open("/dev/null", O_WRONLY | O_CLOEXEC);
        const pid_t pid = spawnSymbolizer(fds[1], null);
        close(fds[1]);
        if (null >= 0)
            close(null);
        if (pid < 0){
            close(fds[0]);
            return false;
        }
        bool finished = false;
        while (symbolUsed < sizeof(symbolText)){
            const uint64_t now = nowMs();
            if (now >= deadline)
                break;
            pollfd ready{fds[0], POLLIN, 0};
            const int polled = poll(&ready, 1, static_cast<int>(deadline - now));
            if (polled < 0 && errno == EINTR)
                continue;
            if (polled <= 0)
                break;
            const ssize_t n = read(fds[0], symbolText + symbolUsed, sizeof(symbolText) - symbolUsed);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0){
                finished = n == 0;
                break;
            }
            symbolUsed += static_cast<size_t>(n);
        }
        close(fds[0]);
        if (!finished)
            kill(pid, SIGKILL);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR){}
        return finished;
    }

    // One addr2line run per module, over its frames in order. With -a it prints each address's
    // block: "0x<address>: <function> at <file>:<line>", then a " (inlined by) ..." line for each
    // frame inlined there.
    void symbolize(){
        if (!symbolizer[0])
            return;
        const uint64_t deadline = nowMs() + kSymbolizeMs;
        bool done[kMaxModules]{};
        size_t mine[kMaxFrames + 1];
        for (size_t f = 0; f < addressCount && nowMs() < deadline; f++){
            const int module = frameModule[f];
            if (module < 0 || done[module])
                continue;
            done[module] = true;
            size_t argc = 0;
            for (const char* option : {"addr2line", "-C", "-f", "-i", "-p", "-a", "-e"})
                arguments[argc++] = option;
            arguments[argc++] = modules[module].path;
            size_t count = 0;
            for (size_t g = f; g < addressCount; g++){
                if (frameModule[g] != module)
                    continue;
                // a caller's return address is the instruction after its call: one byte back is the call
                const uintptr_t lookup = addresses[g] - modules[module].base - (g > 0 ? 1 : 0);
                formatHex(lookups[count], lookup);
                arguments[argc++] = lookups[count];
                mine[count++] = g;
            }
            arguments[argc] = nullptr;
            const size_t start = symbolUsed;
            runSymbolizer(deadline);
            const char* at = symbolText + start;
            const char* const end = symbolText + symbolUsed;
            size_t block = 0;
            while (at < end && block < count){
                const char* lineEnd = static_cast<const char*>(std::memchr(at, '\n', static_cast<size_t>(end - at)));
                if (!lineEnd)
                    break;
                const char* colon = static_cast<const char*>(std::memchr(at, ':', static_cast<size_t>(lineEnd - at)));
                if (end - at > 2 && at[0] == '0' && at[1] == 'x' && colon && colon + 1 < lineEnd){
                    // the block: this line after its address, and the inlined-by lines up to the next address
                    const char* blockEnd = lineEnd + 1;
                    while (blockEnd < end && !(end - blockEnd > 2 && blockEnd[0] == '0' && blockEnd[1] == 'x')){
                        const char* next = static_cast<const char*>(std::memchr(blockEnd, '\n', static_cast<size_t>(end - blockEnd)));
                        if (!next)
                            break;
                        blockEnd = next + 1;
                    }
                    named[mine[block]] = colon + 2;
                    namedLength[mine[block]] = static_cast<size_t>(blockEnd - (colon + 2)) - 1;
                    block++;
                    at = blockEnd;
                } else {
                    at = lineEnd + 1;
                }
            }
        }
    }

    __attribute__((noinline)) void report(int sig, siginfo_t* info, void* context){
        // the log lines queued before the crash first (the logger's drain thread prints them)
        jasperengine::Logger::flushForCrash(std::chrono::milliseconds(500));
        if (reportFile[0])
            reportFd = open(reportFile, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
        put("\n[ CRASH    ] ");
        put(signalName(sig));
        put(", si_code ");
        putDecimal(info ? info->si_code : 0);
        put(", address ");
        putHex(info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0);
        if (!testName[0])
            put(", before the first test");
        else
            put(testEnded ? ", after " : ", in ");
        put(testName);
        put(", thread ");
        putDecimal(static_cast<long long>(syscall(SYS_gettid)));
        char thread[17]{};
        prctl(PR_GET_NAME, thread, 0, 0, 0);
        put(" ");
        put(thread);
        put("\n");

        uintptr_t pc = 0;
        if (context){
            const auto* uc = static_cast<const ucontext_t*>(context);
#if defined(__x86_64__)
            pc = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
#elif defined(__aarch64__)
            pc = static_cast<uintptr_t>(uc->uc_mcontext.pc);
#endif
        }
        const size_t captured = static_cast<size_t>(backtrace(frames, static_cast<int>(kMaxFrames)));
        // past this handler: the frames up to the interrupted PC, else report, onFatal and the
        // signal trampoline
        const size_t callers = jasperengine::diag::crash::detail::crashCallerStart(frames, captured, pc, 3);
        addressCount = 0;
        if (pc)
            addresses[addressCount++] = pc;
        for (size_t i = callers; i < captured; i++)
            addresses[addressCount++] = reinterpret_cast<uintptr_t>(frames[i]);
        for (size_t f = 0; f < addressCount; f++){
            frameModule[f] = -1;
            named[f] = nullptr;
            for (size_t m = 0; m < moduleCount; m++){
                if (addresses[f] >= modules[m].begin && addresses[f] < modules[m].end){
                    frameModule[f] = static_cast<int>(m);
                    break;
                }
            }
        }
        symbolize();

        put("[ CRASH    ] the crashing thread's stack");
        if (!symbolizer[0])
            put(" (no addr2line on PATH: module offsets only)");
        put(":\n");
        for (size_t f = 0; f < addressCount; f++){
            put("#");
            putDecimal(static_cast<long long>(f));
            put(" ");
            const int module = frameModule[f];
            if (module < 0){
                // a module loaded after the install (a GPU driver): its nearest exported symbol
                void* address = reinterpret_cast<void*>(addresses[f]);
                for (const int fd : {STDERR_FILENO, reportFd}){
                    if (fd >= 0)
                        backtrace_symbols_fd(&address, 1, fd);
                }
                continue;
            }
            put(modules[module].name);
            put("+");
            putHex(addresses[f] - modules[module].base);
            if (named[f]){
                // (symbolicate.py's frame form, with the inlined frames on lines of their own)
                put(" [");
                const char* text = named[f];
                const char* const end = text + namedLength[f];
                const char* lineEnd = static_cast<const char*>(std::memchr(text, '\n', static_cast<size_t>(end - text)));
                put(text, static_cast<size_t>((lineEnd ? lineEnd : end) - text));
                put("]");
                while (lineEnd){
                    text = lineEnd + 1;
                    lineEnd = static_cast<const char*>(std::memchr(text, '\n', static_cast<size_t>(end - text)));
                    put("\n   ");
                    put(text, static_cast<size_t>((lineEnd ? lineEnd : end) - text));
                }
            }
            put("\n");
        }
        if (reportFd >= 0){
            close(reportFd);
            reportFd = -1;
            put("[ CRASH    ] report: ");
            put(reportFile);
            put("\n");
        }
    }

    void dieOf(int sig){
        struct sigaction fallback{};
        fallback.sa_handler = SIG_DFL;
        sigemptyset(&fallback.sa_mask);
        sigaction(sig, &fallback, nullptr);
        sigset_t unblock;
        sigemptyset(&unblock);
        sigaddset(&unblock, sig);
        sigprocmask(SIG_UNBLOCK, &unblock, nullptr);
        raise(sig);
        _exit(128 + sig);
    }

    __attribute__((noinline)) void onFatal(int sig, siginfo_t* info, void* context){
        // a death test's child is meant to die: as it would without this handler
        if (::testing::internal::InDeathTestChild())
            dieOf(sig);
        const long self = static_cast<long>(syscall(SYS_gettid));
        long none = 0;
        if (!owner.compare_exchange_strong(none, self)){
            // a fault inside the report ends it; another thread's waits for the report, which ends
            // the process
            if (none != self){
                const timespec pause{0, 10000000};
                for (int i = 0; i < 6000; i++)
                    nanosleep(&pause, nullptr);
            }
            dieOf(sig);
        }
        report(sig, info, context);
        dieOf(sig);
    }

}
#endif

void jasperengine::test::installCrashStack(){
#if defined(JASPER_TEST_CRASH_STACK)
    using namespace crashstack;
    // beside the XML, which CI keeps with build/test-results; one of an earlier run goes
    const std::string output = GTEST_FLAG_GET(output);
    if (output.size() > 8 && output.compare(0, 4, "xml:") == 0 && output.compare(output.size() - 4, 4, ".xml") == 0){
        const std::string file = output.substr(4, output.size() - 8) + ".crash.txt";
        if (file.size() < sizeof(reportFile)){
            std::memcpy(reportFile, file.c_str(), file.size() + 1);
            unlink(reportFile);
        }
    }
    if (const char* path = std::getenv("PATH")){
        for (const char* dir = path; *dir;){
            const char* stop = std::strchr(dir, ':');
            const size_t length = stop ? static_cast<size_t>(stop - dir) : std::strlen(dir);
            const std::string candidate = std::string(dir, length) + "/addr2line";
            if (length && candidate.size() < sizeof(symbolizer) && access(candidate.c_str(), X_OK) == 0){
                std::memcpy(symbolizer, candidate.c_str(), candidate.size() + 1);
                break;
            }
            dir += length + (stop ? 1 : 0);
        }
    }
    char executable[sizeof(Module::path)]{};
    const ssize_t bytes = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (bytes > 0)
        executable[bytes] = 0;
    dl_iterate_phdr([](dl_phdr_info* image, size_t, void* data) -> int {
        const char* path = image->dlpi_name && image->dlpi_name[0] ? image->dlpi_name : static_cast<const char*>(data);
        // (the vDSO has no file)
        if (path[0] != '/' || moduleCount == kMaxModules || std::strlen(path) >= sizeof(Module::path))
            return 0;
        Module& module = modules[moduleCount];
        module.begin = UINTPTR_MAX;
        module.end = 0;
        for (size_t i = 0; i < image->dlpi_phnum; i++){
            const ElfW(Phdr)& segment = image->dlpi_phdr[i];
            if (segment.p_type != PT_LOAD)
                continue;
            const uintptr_t begin = image->dlpi_addr + segment.p_vaddr;
            if (begin < module.begin)
                module.begin = begin;
            if (begin + segment.p_memsz > module.end)
                module.end = begin + segment.p_memsz;
        }
        if (module.begin >= module.end)
            return 0;
        module.base = image->dlpi_addr;
        std::memcpy(module.path, path, std::strlen(path) + 1);
        const char* slash = std::strrchr(module.path, '/');
        module.name = slash ? slash + 1 : module.path;
        moduleCount++;
        return 0;
    }, executable);
    // backtrace's first call loads libgcc_s, and the logger's crash flush sets up what it reads
    void* warm[4];
    backtrace(warm, 4);
    jasperengine::Logger::flushForCrash(std::chrono::milliseconds(0));
    // the main thread's stack overflow reports too
    stack_t current{};
    if (sigaltstack(nullptr, &current) == 0 && (current.ss_flags & SS_DISABLE)){
        stack_t alternate{};
        alternate.ss_sp = alternateStack;
        alternate.ss_size = sizeof(alternateStack);
        sigaltstack(&alternate, nullptr);
    }
    struct sigaction action{};
    action.sa_sigaction = onFatal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    for (const int sig : kSignals){
        // a handler already there (a debugger's, a preloaded tool's) keeps the signal
        struct sigaction previous{};
        if (sigaction(sig, nullptr, &previous) == 0 && !(previous.sa_flags & SA_SIGINFO) && previous.sa_handler == SIG_DFL)
            sigaction(sig, &action, nullptr);
    }
#endif
}

void jasperengine::test::CrashStackTestName::OnTestStart(const ::testing::TestInfo& info){
#if defined(JASPER_TEST_CRASH_STACK)
    // (the last byte stays 0: a crash on another thread mid-copy reads a whole string)
    char* name = crashstack::testName;
    size_t at = 0;
    for (const char* part : {info.test_suite_name(), ".", info.name()}){
        for (const char* c = part; *c && at + 1 < sizeof(crashstack::testName); c++)
            name[at++] = *c;
    }
    name[at] = 0;
    crashstack::testEnded = false;
#else
    (void)info;
#endif
}

void jasperengine::test::CrashStackTestName::OnTestEnd(const ::testing::TestInfo&){
#if defined(JASPER_TEST_CRASH_STACK)
    crashstack::testEnded = true;
#endif
}
