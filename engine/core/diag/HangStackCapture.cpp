// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "HangWatchdog.h"
#ifdef JASPERENGINE_TEST_RECEIPTS
    #include "../../tests/core/support/AsyncReceipts.h"
#endif
#include "detail/CrashState.h"
#include "log/Backtrace.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002 // (not in every SDK's headers)
#endif
#elif !defined(__EMSCRIPTEN__)
#include <csignal>
#include <cstdlib>
#include <pthread.h>
#include <time.h>
#if defined(__linux__)
#include <sys/syscall.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#endif
#endif

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
namespace je_crash_posix { size_t capture(void** frames, size_t capacity); }
#endif
namespace je_hang_capture {
using namespace jasperengine;
using namespace diag::crash::detail;
constexpr size_t maxFrames = 64;
void* frames[maxFrames]{};
size_t frameCount = 0;
bool available = false;
#if defined(_WIN32)
HANDLE mainThread = nullptr;
DWORD mainThreadId = 0;
HANDLE requestEvent = nullptr;
HANDLE walkedEvent = nullptr;
HANDLE readyEvent = nullptr;
CONTEXT capturedContext{};
ULONG_PTR stackLow = 0, stackHigh = 0;
#ifdef JASPERENGINE_TEST_RECEIPTS
HANDLE stallRelease = nullptr;
HANDLE stallAbandoned = nullptr;
#endif
// 0 idle, 1 requested, 2 walking, 3 walked (frames final), 4 abandoned: a walk the watchdog gave
// up on never starts, and one it gave up on midway is never formatted
std::atomic<int> walkState{0};
// the helper is still on the last request (its symbols loading): a new one is not sent
std::atomic<bool> helperBusy{false};
#ifdef JASPERENGINE_TEST_RECEIPTS
// warmSymbols has loaded what it loads (or found nothing to load)
HANDLE symbolsWarm = nullptr;
#endif
char capturedText[16384]{};
// How long a report waits for symbol names once the main thread runs again: the first lookup
// in a module loads its PDB (hundreds of MB in a debug build), which the warm-up started
// beside the watchdog usually has done already
constexpr DWORD symbolWaitMs = 5000;
// How long the main thread stays suspended for a walk: past it the capture gives up and resumes it
constexpr DWORD walkDeadlineMs = 250;
// The helper (kept for its priority during a walk; its lifetime is the process's) and the
// high-resolution timer that ends the wait on the deadline (Windows 10 1803+; nullptr: the plain
// timed wait, to the 15.6 ms system tick)
HANDLE helperThread = nullptr;
HANDLE deadlineTimer = nullptr;
std::atomic<bool> priorityFailureReported{false};

// While the main thread is suspended, the caller that resumes it and the helper that walks it run
// TIME_CRITICAL: on a machine saturated by normal-priority threads they would wait for the CPU
// in turn, the main thread suspended meanwhile (and the walk timing out). Back to the previous
// priority when it goes out of scope; left as it is when it cannot be raised.
struct SuspendedWindowPriority {
    HANDLE thread;
    int previous;
    bool raised = false;
    explicit SuspendedWindowPriority(HANDLE target) : thread(target), previous(target ? GetThreadPriority(target) : THREAD_PRIORITY_ERROR_RETURN) {
        if (previous == THREAD_PRIORITY_ERROR_RETURN) return;
        raised = SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL) != FALSE;
        if (!raised && !priorityFailureReported.exchange(true)) {
            std::fprintf(stderr, "JASPERENGINE HANG: the stack capture cannot raise a thread's priority (error %lu): it runs at the normal one\n",
                         static_cast<unsigned long>(GetLastError()));
        }
    }
    ~SuspendedWindowPriority() {
        if (raised) SetThreadPriority(thread, previous);
    }
    SuspendedWindowPriority(const SuspendedWindowPriority&) = delete;
    SuspendedWindowPriority& operator=(const SuspendedWindowPriority&) = delete;
};

// The walk, or the deadline: WAIT_OBJECT_0 when the helper walked in time
DWORD waitForWalk() {
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(walkDeadlineMs) * 10000; // relative, in 100 ns units
    if (deadlineTimer && SetWaitableTimer(deadlineTimer, &due, 0, nullptr, nullptr, FALSE)) {
        const HANDLE both[2] = {walkedEvent, deadlineTimer};
        // (the tick-bound timeout behind the timer, should it never fire)
        const DWORD waited = WaitForMultipleObjects(2, both, FALSE, walkDeadlineMs + 50);
        CancelWaitableTimer(deadlineTimer);
        return waited == WAIT_OBJECT_0 ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
    }
    return WaitForSingleObject(walkedEvent, walkDeadlineMs);
}

DWORD machineFrame(CONTEXT& context, STACKFRAME64& frame) {
    frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
#if defined(_M_X64) || defined(__x86_64__)
    frame.AddrPC.Offset = context.Rip;
    frame.AddrStack.Offset = context.Rsp;
    frame.AddrFrame.Offset = context.Rbp;
    return IMAGE_FILE_MACHINE_AMD64;
#elif defined(_M_ARM64) || defined(__aarch64__)
    frame.AddrPC.Offset = context.Pc;
    frame.AddrStack.Offset = context.Sp;
    frame.AddrFrame.Offset = context.Fp;
    return IMAGE_FILE_MACHINE_ARM64;
#else
    frame.AddrPC.Offset = context.Eip;
    frame.AddrStack.Offset = context.Esp;
    frame.AddrFrame.Offset = context.Ebp;
    return IMAGE_FILE_MACHINE_I386;
#endif
}

#if defined(_M_X64) || defined(__x86_64__) || defined(_M_ARM64) || defined(__aarch64__)
// The suspended thread's frames from the images' unwind tables (no DbgHelp, so no symbol file
// is read while it is suspended). An unwind only moves the stack pointer up: one that leaves
// [the captured one, the stack's top) ends the walk, so every read stays in stack memory that
// was committed when the thread was suspended
size_t walkFrames(const CONTEXT& captured) {
    CONTEXT context = captured;
#if defined(_M_X64) || defined(__x86_64__)
    DWORD64& pc = context.Rip;
    DWORD64& sp = context.Rsp;
#else
    DWORD64& pc = context.Pc;
    DWORD64& sp = context.Sp;
#endif
    size_t count = 0;
    DWORD64 lowest = sp;
    while (count < maxFrames && pc && sp >= lowest && sp < stackHigh) {
        frames[count++] = reinterpret_cast<void*>(pc);
        if (walkState.load(std::memory_order_acquire) != 2) break;
        lowest = sp;
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(pc, &imageBase, nullptr);
        if (!function) {
            // a leaf function: no frame of its own
#if defined(_M_X64) || defined(__x86_64__)
            if (sp + sizeof(DWORD64) > stackHigh) break;
            pc = *reinterpret_cast<const DWORD64*>(sp);
            sp += sizeof(DWORD64);
#else
            if (pc == context.Lr) break;
            pc = context.Lr;
#endif
            continue;
        }
        void* handlerData = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, pc, function, &context, &handlerData, &establisher, nullptr);
    }
    return count;
}
#else
// x86 has no unwind tables: StackWalk64, under DbgHelp's lock
size_t walkFrames(const CONTEXT& captured) {
    CONTEXT context = captured;
    std::unique_lock<std::timed_mutex> lock(Backtrace::dbgHelpMutex(), std::defer_lock);
    if (!lock.try_lock_for(std::chrono::milliseconds(200)) || !Backtrace::initializeSymbolsLocked()) return 0;
    size_t count = 0;
    STACKFRAME64 frame{};
    const DWORD machine = machineFrame(context, frame);
    if (frame.AddrPC.Offset) frames[count++] = reinterpret_cast<void*>(frame.AddrPC.Offset);
    while (count < maxFrames && StackWalk64(machine, static_cast<HANDLE>(Backtrace::dbgHelpProcess()), mainThread, &frame, &context,
            nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) && frame.AddrPC.Offset) {
        frames[count++] = reinterpret_cast<void*>(frame.AddrPC.Offset);
    }
    return count;
}
#endif

// `symbols` only in the helper, holding DbgHelp's lock: DbgHelp itself can block on a loader lock
size_t formatFrames(char* out, size_t capacity, bool symbols) {
    size_t n = 0;
    if (capacity) out[0] = '\0';
    for (size_t i = 0; i < frameCount; i++) {
        const DWORD64 pc = reinterpret_cast<uintptr_t>(frames[i]);
        MEMORY_BASIC_INFORMATION memory{};
        const uintptr_t base = VirtualQuery(frames[i], &memory, sizeof(memory))
            ? reinterpret_cast<uintptr_t>(memory.AllocationBase) : 0;
        IMAGEHLP_MODULE64 module{};
        module.SizeOfStruct = sizeof(module);
        const char* name = nullptr;
        if (symbols && SymGetModuleInfo64(static_cast<HANDLE>(Backtrace::dbgHelpProcess()), pc, &module)) {
            name = module.ImageName;
            for (const char* c = name; *c; c++) if (*c == '/' || *c == '\\') name = c + 1;
        }
        n = appendText(out, capacity, n, "#");
        n = appendDecimal(out, capacity, n, i);
        n = appendText(out, capacity, n, " ");
        if (name && *name) n = appendText(out, capacity, n, name);
        else {
            n = appendText(out, capacity, n, "module@");
            n = appendHex(out, capacity, n, base);
        }
        n = appendText(out, capacity, n, "+");
        n = appendHex(out, capacity, n, pc - base);
        if (symbols) {
            alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + 256]{};
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 255;
            DWORD64 displacement = 0;
            if (SymFromAddr(static_cast<HANDLE>(Backtrace::dbgHelpProcess()), pc, &displacement, symbol)) {
                n = appendText(out, capacity, n, " [");
                n = appendText(out, capacity, n, symbol->Name);
                n = appendText(out, capacity, n, "+");
                n = appendHex(out, capacity, n, displacement);
                n = appendText(out, capacity, n, "]");
            }
        }
        n = appendText(out, capacity, n, "\n");
    }
    return n;
}

// The walk while the main thread is suspended; the names after the watchdog resumed it
DWORD WINAPI walkMain(void*) {
    while (WaitForSingleObject(requestEvent, INFINITE) == WAIT_OBJECT_0) {
#ifdef JASPERENGINE_TEST_RECEIPTS
        // Normally open. A test can hold the walker until the main thread resumes.
        WaitForSingleObject(stallRelease, 1000);
#endif
        int expected = 1;
        if (!walkState.compare_exchange_strong(expected, 2, std::memory_order_acq_rel)) {
            helperBusy.store(false, std::memory_order_release);
#ifdef JASPERENGINE_TEST_RECEIPTS
            SetEvent(stallAbandoned);
#endif
            continue;
        }
        frameCount = walkFrames(capturedContext);
        expected = 2;
        const bool walked = walkState.compare_exchange_strong(expected, 3, std::memory_order_acq_rel);
        SetEvent(walkedEvent);
        if (walked) {
            std::unique_lock<std::timed_mutex> lock(Backtrace::dbgHelpMutex(), std::defer_lock);
            const bool symbols = lock.try_lock_for(std::chrono::milliseconds(symbolWaitMs)) && Backtrace::initializeSymbolsLocked();
            if (symbols) SymRefreshModuleList(static_cast<HANDLE>(Backtrace::dbgHelpProcess()));
            formatFrames(capturedText, sizeof(capturedText), symbols);
            SetEvent(readyEvent);
        }
        helperBusy.store(false, std::memory_order_release);
    }
    return 0;
}

// Loads the symbols of the engine's and the program's modules once, beside the watchdog: the first
// report then names its frames without waiting for a symbol file
DWORD WINAPI warmSymbols(void*) {
#ifdef JASPERENGINE_TEST_RECEIPTS
    struct Warm {
        ~Warm() { SetEvent(symbolsWarm); }
    } warm;
#endif
    std::lock_guard<std::timed_mutex> lock(Backtrace::dbgHelpMutex());
    if (!Backtrace::initializeSymbolsLocked()) return 0;
    HANDLE process = static_cast<HANDLE>(Backtrace::dbgHelpProcess());
    HMODULE engine = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&walkMain), &engine);
    for (HMODULE module : {engine, GetModuleHandleW(nullptr)}) {
        if (!module) continue;
        IMAGEHLP_MODULE64 info{};
        info.SizeOfStruct = sizeof(info);
        // a deferred module loads its symbols on the first lookup in it
        const DWORD64 base = reinterpret_cast<uintptr_t>(module);
        if (SymGetModuleInfo64(process, base, &info) && info.SymType == SymDeferred) {
            alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + 256]{};
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 255;
            DWORD64 displacement = 0;
            SymFromAddr(process, base + 0x1000, &displacement, symbol);
        }
    }
    return 0;
}
#elif !defined(__EMSCRIPTEN__)
pthread_t mainThread{};
#if defined(__linux__)
pid_t mainThreadTid = 0;
#endif
int captureSignal = 0;
// 0 idle, 1 requested, 2 handler writing, 3 ready. A request the handler has not taken by the
// deadline goes back to 0, so a late handler leaves the frames alone; one it took late (2) keeps
// them until it stores 3, and the next capture waits for that instead of giving up for the session.
std::atomic<int> requestState{0};
// The signals sent to the main thread and the ones its handler ran for: a signal still pending
// (masked, or the thread held in the kernel) answers the next request when it lands, so no second
// one is queued behind it
std::atomic<uint64_t> signalsSent{0};
std::atomic<uint64_t> signalsHandled{0};
struct sigaction oldAction{};
bool signalInstalled = false;
void onCapture(int, siginfo_t*, void*) {
    if (!pthread_equal(pthread_self(), mainThread)) return;
    signalsHandled.fetch_add(1, std::memory_order_acq_rel);
    int expected = 1;
    if (!requestState.compare_exchange_strong(expected, 2, std::memory_order_acq_rel)) return;
    frameCount = je_crash_posix::capture(frames, maxFrames);
    requestState.store(3, std::memory_order_release);
}
#endif
}

namespace je_hang_cpu_clock {
#if defined(_WIN32)
HANDLE cpuThread = nullptr;
#elif defined(__APPLE__)
mach_port_t cpuThread = MACH_PORT_NULL;
#elif !defined(__EMSCRIPTEN__)
clockid_t cpuClockId{};
bool cpuClockValid = false;
#endif
}

namespace jasperengine::diag::watchdog::detail {
void initializeMainThreadCpuClock() {
    using namespace je_hang_cpu_clock;
#if defined(_WIN32)
    if (cpuThread) CloseHandle(cpuThread);
    cpuThread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentThreadId());
#elif defined(__APPLE__)
    cpuThread = pthread_mach_thread_np(pthread_self());
#elif !defined(__EMSCRIPTEN__)
    cpuClockValid = pthread_getcpuclockid(pthread_self(), &cpuClockId) == 0;
#endif
}
uint64_t mainThreadCpuNs() {
    using namespace je_hang_cpu_clock;
    constexpr uint64_t unknown = ~0ull;
#if defined(_WIN32)
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!cpuThread || !GetThreadTimes(cpuThread, &created, &exited, &kernel, &user)) return unknown;
    const uint64_t kernel100ns = (static_cast<uint64_t>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime;
    const uint64_t user100ns = (static_cast<uint64_t>(user.dwHighDateTime) << 32) | user.dwLowDateTime;
    return (kernel100ns + user100ns) * 100;
#elif defined(__APPLE__)
    thread_basic_info_data_t info{};
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    if (cpuThread == MACH_PORT_NULL ||
        thread_info(cpuThread, THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count) != KERN_SUCCESS) return unknown;
    const uint64_t seconds = static_cast<uint64_t>(info.user_time.seconds) + static_cast<uint64_t>(info.system_time.seconds);
    const uint64_t micros = static_cast<uint64_t>(info.user_time.microseconds) + static_cast<uint64_t>(info.system_time.microseconds);
    return seconds * 1000000000ull + micros * 1000ull;
#elif !defined(__EMSCRIPTEN__)
    timespec now{};
    if (!cpuClockValid || clock_gettime(cpuClockId, &now) != 0) return unknown;
    return static_cast<uint64_t>(now.tv_sec) * 1000000000ull + static_cast<uint64_t>(now.tv_nsec);
#else
    return unknown;
#endif
}
void initializeMainThreadCapture() {
    using namespace je_hang_capture;
    available = false;
#if defined(_WIN32)
    if (mainThread) CloseHandle(mainThread);
    mainThread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, GetCurrentThreadId());
    mainThreadId = GetCurrentThreadId();
    if (!mainThread) return;
    GetCurrentThreadStackLimits(&stackLow, &stackHigh);
    if (!requestEvent) {
        requestEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        walkedEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!requestEvent || !walkedEvent || !readyEvent) return;
#ifdef JASPERENGINE_TEST_RECEIPTS
        stallRelease = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        stallAbandoned = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        symbolsWarm = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stallRelease || !stallAbandoned || !symbolsWarm) return;
#endif
        // Every Sym* call (including startup) shares the logger's process-wide lock.
        {
            std::lock_guard<std::timed_mutex> lock(Backtrace::dbgHelpMutex());
            Backtrace::initializeSymbolsLocked();
        }
        helperThread = CreateThread(nullptr, 0, walkMain, nullptr, 0, nullptr);
        if (!helperThread) return;
        // (never joined: no join can hold up shutdown)
        deadlineTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (HANDLE warm = CreateThread(nullptr, 0, warmSymbols, nullptr, 0, nullptr)) CloseHandle(warm);
    }
    available = true;
#elif !defined(__EMSCRIPTEN__)
    mainThread = pthread_self();
#if defined(__linux__)
    mainThreadTid = static_cast<pid_t>(syscall(SYS_gettid));
#endif
    // a signal still pending on another thread is not this one's to answer
    signalsSent.store(signalsHandled.load(std::memory_order_acquire), std::memory_order_release);
    void* warm[16];
    je_crash_posix::capture(warm, 16);
    if (!signalInstalled) {
#if defined(__APPLE__)
        captureSignal = SIGUSR2; // Darwin has no realtime signals
#else
        captureSignal = SIGRTMIN + 5;
#endif
        if (const char* value = std::getenv("JASPERENGINE_HANG_SIGNAL")) {
            char* end = nullptr;
            const long signal = std::strtol(value, &end, 10);
            if (end == value || *end || signal <= 0 || signal >= NSIG) return;
            captureSignal = static_cast<int>(signal);
        }
        if (captureSignal == SIGSEGV || captureSignal == SIGBUS || captureSignal == SIGABRT ||
            captureSignal == SIGFPE || captureSignal == SIGILL || captureSignal == SIGTRAP ||
            captureSignal == SIGKILL || captureSignal == SIGSTOP) return;
        if (sigaction(captureSignal, nullptr, &oldAction) != 0) return;
        // Do not steal a library's signal. The report will explain capture is unavailable.
        if (oldAction.sa_handler != SIG_DFL && oldAction.sa_handler != SIG_IGN) return;
        struct sigaction action{};
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
        action.sa_sigaction = onCapture;
        if (sigaction(captureSignal, &action, nullptr) != 0) return;
        signalInstalled = true;
    }
    available = true;
#endif
}
#ifdef JASPERENGINE_TEST_RECEIPTS
bool waitForSymbolsForTest(std::chrono::milliseconds timeout) {
#if defined(_WIN32)
    return WaitForSingleObject(je_hang_capture::symbolsWarm, static_cast<DWORD>(timeout.count())) == WAIT_OBJECT_0;
#else
    (void)timeout;
    return true;
#endif
}
bool forceWalkerStallForTest(bool enabled) {
#if defined(_WIN32)
    using namespace je_hang_capture;
    if (enabled) return ResetEvent(stallAbandoned) && ResetEvent(stallRelease);
    // Even a helper scheduled after the capture deadline must discard the request
    // and be idle before the next test can capture a stack.
    const bool abandoned = SetEvent(stallRelease) && WaitForSingleObject(stallAbandoned, 2000) == WAIT_OBJECT_0;
    return abandoned && !helperBusy.load(std::memory_order_acquire);
#else
    (void)enabled;
    return false;
#endif
}
#endif
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
// module+offset [symbol] (the logger writes module(+offset) symbol)
std::string hangFrameText(void* pc) {
    std::string description;
    Backtrace::describe(pc, description);
    const size_t offsetAt = description.find("(+0x");
    const size_t offsetEnd = offsetAt == std::string::npos ? std::string::npos : description.find(')', offsetAt);
    if (offsetEnd != std::string::npos) {
        std::string formatted = description.substr(0, offsetAt) + description.substr(offsetAt + 1, offsetEnd - offsetAt - 1);
        if (offsetEnd + 2 < description.size()) formatted += " [" + description.substr(offsetEnd + 2) + "]";
        description = std::move(formatted);
    }
    return description;
}
#endif
#if defined(__linux__)
// /proc/self/task/<tid>/<file>, its last newline cut ("" when it cannot be read)
std::string hangTaskFile(pid_t tid, const char* file) {
    char path[64];
    std::snprintf(path, sizeof(path), "/proc/self/task/%d/%s", static_cast<int>(tid), file);
    std::string text;
    if (FILE* in = std::fopen(path, "re")) {
        char buffer[4096];
        const size_t got = std::fread(buffer, 1, sizeof(buffer), in);
        std::fclose(in);
        text.assign(buffer, got);
    }
    while (!text.empty() && (text.back() == '\n' || text.back() == '\0')) text.pop_back();
    return text;
}
// the value after "<key>:" in a status file, up to the line's end
std::string hangStatusValue(const std::string& status, const char* key) {
    const std::string prefix = std::string(key) + ":";
    for (size_t at = 0; at < status.size();) {
        const size_t end = std::min(status.find('\n', at), status.size());
        if (status.compare(at, prefix.size(), prefix) == 0) {
            size_t value = at + prefix.size();
            while (value < end && (status[value] == ' ' || status[value] == '\t')) value++;
            return status.substr(value, end - value);
        }
        at = end + 1;
    }
    return {};
}
#endif
std::string describeMainThread() {
#if defined(__linux__)
    using namespace je_hang_capture;
    if (!mainThreadTid) return {};
    const std::string status = hangTaskFile(mainThreadTid, "status");
    if (status.empty()) return {};
    const std::string state = hangStatusValue(status, "State");
    std::string out = "main_thread: tid " + std::to_string(mainThreadTid) + ", state " + (state.empty() ? "?" : state);
    const std::string wchan = hangTaskFile(mainThreadTid, "wchan");
    if (!wchan.empty() && wchan != "0") out += ", waits in " + wchan;
    // why a signal-based capture gets no answer: the thread masks it
    const std::string blocked = hangStatusValue(status, "SigBlk");
    if (signalInstalled && !blocked.empty() && captureSignal > 0 && captureSignal <= 64 &&
        ((std::strtoull(blocked.c_str(), nullptr, 16) >> (captureSignal - 1)) & 1u)) {
        out += ", blocks the capture signal";
    }
    out += "\n";
    // where it waits in the kernel, read without its help: "<nr> <args> <sp> <pc>" ("running": on a CPU)
    const std::string call = hangTaskFile(mainThreadTid, "syscall");
    if (!call.empty() && call != "running") {
        out += "main_thread_syscall: " + call + "\n";
        const size_t last = call.rfind(' ');
        const uintptr_t pc = last == std::string::npos ? 0 : static_cast<uintptr_t>(std::strtoull(call.c_str() + last + 1, nullptr, 16));
        if (pc) out += "main_thread_pc: " + hangFrameText(reinterpret_cast<void*>(pc)) + "\n";
    }
    return out;
#else
    return {};
#endif
}
size_t captureMainThreadStack(char* out, size_t capacity, const char** why, bool* timedOut) {
    using namespace je_hang_capture;
    if (timedOut) *timedOut = false;
    if (why) *why = "unavailable (capture signal reserved or backend disabled)";
    if (!out || capacity == 0 || !available) return 0;
#if defined(_WIN32)
    if (GetCurrentThreadId() == mainThreadId) {
        frameCount = Backtrace::capture(frames, maxFrames);
        return formatFrames(out, capacity, false);
    }
    if (helperBusy.load(std::memory_order_acquire)) {
        if (why) *why = "capture busy (the last report's symbols are still loading)";
        return 0;
    }
    if (SuspendThread(mainThread) == static_cast<DWORD>(-1)) return 0;
    // From here the watchdog owns the resume, including every error and timeout path.
    bool captured = false;
    DWORD waited = WAIT_FAILED;
    {
        const SuspendedWindowPriority caller(GetCurrentThread());
        const SuspendedWindowPriority walker(helperThread);
        capturedContext = {};
        capturedContext.ContextFlags = CONTEXT_FULL;
        captured = GetThreadContext(mainThread, &capturedContext) != FALSE;
        if (captured) {
            ResetEvent(walkedEvent);
            ResetEvent(readyEvent);
            helperBusy.store(true, std::memory_order_release);
            walkState.store(1, std::memory_order_release);
            SetEvent(requestEvent);
            waited = waitForWalk();
        }
        ResumeThread(mainThread);
    }
    if (!captured) return 0;
    if (waited != WAIT_OBJECT_0 || walkState.load(std::memory_order_acquire) != 3) {
        // abandoned: the helper discards it and stays busy (no new request) until it has
        walkState.store(4, std::memory_order_release);
        if (timedOut) *timedOut = true;
        if (why) *why = "capture timed out (the walk missed its deadline)";
        return 0;
    }
    // the main thread runs again: the names may take their time
    if (WaitForSingleObject(readyEvent, symbolWaitMs) != WAIT_OBJECT_0) return formatFrames(out, capacity, false);
    return appendText(out, capacity, 0, capturedText);
#elif !defined(__EMSCRIPTEN__)
    if (pthread_equal(mainThread, pthread_self())) {
        frameCount = je_crash_posix::capture(frames, maxFrames);
    } else {
        // the handler of a request given up on is still writing the frames
        if (requestState.load(std::memory_order_acquire) == 2) {
            if (why) *why = "capture busy (the last capture's handler has not returned)";
            return 0;
        }
        requestState.store(1, std::memory_order_release);
        if (signalsHandled.load(std::memory_order_acquire) == signalsSent.load(std::memory_order_acquire)) {
            if (pthread_kill(mainThread, captureSignal) != 0) { requestState.store(0); return 0; }
            signalsSent.fetch_add(1, std::memory_order_acq_rel);
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        // Monotonic bounded polling works on Darwin too (unnamed semaphores do not). A
        // semaphore's realtime absolute timeout can overrun its budget after a clock step.
        while (requestState.load(std::memory_order_acquire) != 3 && std::chrono::steady_clock::now() < deadline) {
            const timespec delay{0, 1000000};
            nanosleep(&delay, nullptr);
        }
        int expected = 1;
        // not taken: withdrawn, so a late handler leaves the frames alone
        if (requestState.compare_exchange_strong(expected, 0, std::memory_order_acq_rel) || expected != 3) {
            if (timedOut) *timedOut = true;
            if (why) {
                *why = signalsHandled.load(std::memory_order_acquire) == signalsSent.load(std::memory_order_acquire)
                    ? "capture timed out (the handler is still unwinding)"
                    : "capture timed out (the main thread has not taken the capture signal: see main_thread)";
            }
            return 0;
        }
        requestState.store(0, std::memory_order_release);
    }
#else
    return 0;
#endif
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    size_t length = 0;
    for (size_t i = 0; i < frameCount; i++) {
        const std::string description = hangFrameText(frames[i]); // main thread has already resumed
        length = appendText(out, capacity, length, "#");
        length = appendDecimal(out, capacity, length, i);
        length = appendText(out, capacity, length, " ");
        length = appendText(out, capacity, length, description.c_str());
        length = appendText(out, capacity, length, "\n");
    }
    return length;
#endif
}
}
