// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Fatal path: open/write/close/mkdir, clock_gettime/nanosleep, sigaction/sigprocmask/raise,
// syscall(gettid, getdents64, tgkill), read, prctl, prewarmed backtrace/backtrace_symbols_fd
// (_Unwind_Backtrace on Android), __android_log_write, and Logger::flushForCrash (only atomics +
// clock/sleep). No stdio, heap allocation, symbol-loader calls or locks are permitted in that path.
#include "detail/CrashState.h"
#include "detail/CrashFrames.h"
#include "log/Logger.h"

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <csignal>
#include <exception>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#if defined(__APPLE__)
// Only the signal context types are needed; Darwin's ucontext.h exposes
// unsupported context-switch routines and refuses builds without _XOPEN_SOURCE.
#include <sys/ucontext.h>
#else
#include <ucontext.h>
#endif
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#if defined(__ANDROID__)
#include <android/log.h>
#include <unwind.h>
#elif defined(__GLIBC__) || defined(__APPLE__)
#include <execinfo.h>
#endif
#if defined(__APPLE__)
#include <mach/vm_prot.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#if defined(__aarch64__) || defined(__arm64__)
#include <mach/arm/thread_status.h>
#endif
#else
#include <link.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

namespace je_crash_posix {
constexpr int signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
struct sigaction previous[sizeof(signals) / sizeof(signals[0])]{};
struct Module { uintptr_t begin, end, base; char name[256]; };
Module modules[128]{};
size_t moduleCount = 0;
char moduleList[16384]{};
size_t moduleListBytes = 0;
// Native pthread identities are pointer/integer tokens on our POSIX platforms. Using a
// lock-free owner avoids initializing emulated C++ TLS from an Android signal handler.
static_assert(std::atomic<pthread_t>::is_always_lock_free);
std::atomic<pthread_t> reportOwner{};

struct AlternateStack {
    void* memory = MAP_FAILED;
    stack_t saved{};
    ~AlternateStack() {
        if (memory == MAP_FAILED) return;
        sigaltstack(&saved, nullptr);
        munmap(memory, 64 * 1024);
    }
};
thread_local AlternateStack alternate;
#if defined(__APPLE__)
thread_local char preparedThreadName[64]{};
thread_local int64_t preparedThreadId = 0;
#endif

void raw(int fd, const char* text, size_t size) {
    if (fd < 0) return;
    while (size) {
        const ssize_t n = write(fd, text, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        text += n;
        size -= static_cast<size_t>(n);
    }
}
void line(int fd, const char* text) {
    raw(fd, text, jasperengine::diag::crash::detail::textLength(text));
    raw(fd, "\n", 1);
#if defined(__ANDROID__)
    __android_log_write(ANDROID_LOG_FATAL, "JasperEngine", text);
#endif
}
uint64_t monotonicNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<uint64_t>(t.tv_sec) * 1000000000 + static_cast<uint64_t>(t.tv_nsec);
}
int64_t threadId() {
#if defined(__APPLE__)
    return preparedThreadId;
#else
    return static_cast<int64_t>(syscall(SYS_gettid));
#endif
}
const char* reason(int sig) {
    switch (sig) {
        case SIGSEGV: return "SIGSEGV (invalid memory access)";
        case SIGBUS: return "SIGBUS (bus error)";
        case SIGILL: return "SIGILL (illegal instruction)";
        case SIGFPE: return "SIGFPE (arithmetic error)";
        case SIGABRT: return "SIGABRT (abort)";
        case SIGTRAP: return "SIGTRAP (trap)";
        default: return "fatal signal";
    }
}
void registers(void* context, uintptr_t& pc, uintptr_t& sp) {
    if (!context) return;
    const auto* uc = static_cast<ucontext_t*>(context);
#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
    pc = arm_thread_state64_get_pc(uc->uc_mcontext->__ss);
    sp = arm_thread_state64_get_sp(uc->uc_mcontext->__ss);
#elif defined(__APPLE__) && defined(__x86_64__)
    pc = uc->uc_mcontext->__ss.__rip;
    sp = uc->uc_mcontext->__ss.__rsp;
#elif defined(__aarch64__)
    pc = uc->uc_mcontext.pc;
    sp = uc->uc_mcontext.sp;
#elif defined(__x86_64__)
    pc = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
    sp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RSP]);
#elif defined(__arm__)
    pc = uc->uc_mcontext.arm_pc;
    sp = uc->uc_mcontext.arm_sp;
#elif defined(__i386__)
    pc = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_EIP]);
    sp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_ESP]);
#else
    (void)uc;
#endif
}
#if defined(__ANDROID__)
struct UnwindFrames { void** frames; size_t count, capacity; };
_Unwind_Reason_Code unwindFrame(_Unwind_Context* context, void* data) {
    auto& frames = *static_cast<UnwindFrames*>(data);
    if (frames.count == frames.capacity) return _URC_END_OF_STACK;
    const uintptr_t pc = _Unwind_GetIP(context);
    if (pc) frames.frames[frames.count++] = reinterpret_cast<void*>(pc);
    return _URC_NO_REASON;
}
#endif
__attribute__((noinline)) size_t capture(void** frames, size_t capacity) {
#if defined(__ANDROID__)
    UnwindFrames out{frames, 0, capacity};
    _Unwind_Backtrace(unwindFrame, &out);
    return out.count;
#elif defined(__GLIBC__) || defined(__APPLE__)
    return static_cast<size_t>(backtrace(frames, static_cast<int>(capacity)));
#else
    (void)frames; (void)capacity;
    return 0;
#endif
}
void frame(int fd, size_t index, uintptr_t pc) {
    char text[768];
    size_t n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), 0, "#");
    n = jasperengine::diag::crash::detail::appendDecimal(text, sizeof(text), n, index);
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, " ");
    uintptr_t base = 0;
    const char* name = "module?";
    for (size_t i = 0; i < moduleCount; i++) {
        if (pc >= modules[i].begin && pc < modules[i].end) {
            base = modules[i].base;
            name = modules[i].name;
            break;
        }
    }
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, name);
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, "+");
    jasperengine::diag::crash::detail::appendHex(text, sizeof(text), n, pc - base);
    line(fd, text);
}
void number(int fd, const char* key, uint64_t value, bool hex = false) {
    char text[160];
    const size_t n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), 0, key);
    if (hex) jasperengine::diag::crash::detail::appendHex(text, sizeof(text), n, value);
    else jasperengine::diag::crash::detail::appendDecimal(text, sizeof(text), n, value);
    line(fd, text);
}
void ring(int fd) {
    const auto& s = jasperengine::diag::crash::detail::state();
    if (!s.includeLogTail || !s.ring || !s.ringCapacity) return;
    const uint64_t cursor = s.ringCursor.load(std::memory_order_acquire);
    const size_t count = cursor < s.ringCapacity ? static_cast<size_t>(cursor) : s.ringCapacity;
    const size_t first = cursor <= s.ringCapacity ? 0 : static_cast<size_t>(cursor % s.ringCapacity);
    const size_t n = count < s.ringCapacity - first ? count : s.ringCapacity - first;
    raw(fd, s.ring + first, n);
    raw(fd, s.ring, count - n);
}
// journal.txt (diag/Journal.h): the header prepared at install, "dropped: N", "---", then the
// ring's whole entries as raw bytes. Nothing when the journal holds no entry.
void journal() {
    const auto& s = jasperengine::diag::crash::detail::state();
    if (!s.journal || !s.journalCapacity || !s.journalCursor || !s.journalFile[0]) return;
    const jasperengine::diag::crash::detail::JournalSpan span = jasperengine::diag::crash::detail::journalSpan(s.journal, s.journalCapacity, s.journalCursor->load(std::memory_order_acquire));
    if (span.entries == 0) return;
    const int fd = open(s.journalFile, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd < 0) return;
    char head[sizeof(s.journalHeader) + 64];
    size_t n = jasperengine::diag::crash::detail::appendText(head, sizeof(head), 0, s.journalHeader, s.journalHeaderLength);
    const uint64_t written = s.journalWritten ? s.journalWritten->load(std::memory_order_acquire) : span.entries;
    n = jasperengine::diag::crash::detail::appendText(head, sizeof(head), n, "dropped: ");
    n = jasperengine::diag::crash::detail::appendDecimal(head, sizeof(head), n, written > span.entries ? written - span.entries : 0);
    n = jasperengine::diag::crash::detail::appendText(head, sizeof(head), n, "\n---\n");
    raw(fd, head, n);
    const size_t first = static_cast<size_t>(span.begin % s.journalCapacity);
    const size_t count = static_cast<size_t>(span.end - span.begin);
    const size_t part = count < s.journalCapacity - first ? count : s.journalCapacity - first;
    raw(fd, s.journal + first, part);
    raw(fd, s.journal, count - part);
    close(fd);
}
#if defined(__linux__) && !defined(__ANDROID__)
// ---- every other thread's stack ("threads:", docs/crash-diagnostics.md). Asked for only once the
// crashing thread's report is closed on disk, so nothing here can lose it. The heap may be corrupt
// (the case this exists for): the threads come from /proc/self/task through raw syscalls, each one
// asked by a signal writes its frames into a slot of its own (never reused: a late handler cannot
// overwrite another thread's frames), and every wait is bounded.
constexpr size_t threadStackSlots = 64;
constexpr size_t threadStackFrames = 48;
constexpr uint64_t threadStackWaitNs = 100000000;       // a thread that does not answer in 100 ms is skipped
constexpr uint64_t allThreadStacksWaitNs = 1500000000;  // and all of them together take at most 1.5 s
struct ThreadStack {
    std::atomic<int> tid{0};
    std::atomic<int> state{0};   // 0 free, 1 asked, 2 capturing, 3 captured, 4 abandoned
    size_t count = 0;
    void* frames[threadStackFrames]{};
};
ThreadStack threadStacks[threadStackSlots]{};
// the capture signal (0: none, another library owns it); the threads that faulted after the
// first one and wait in fatal() for its report (their stacks are that wait, not their fault)
int threadSignal = 0;
std::atomic<int> faultWaiters[8]{};

// Runs on the asked thread, on its alternate stack when it has one (threads made through
// thread::spawnNamed; a foreign one, Mesa's, runs it on its own stack: it only unwinds)
__attribute__((noinline)) void onThreadCapture(int, siginfo_t*, void* context) {
    const int self = static_cast<int>(syscall(SYS_gettid));
    for (ThreadStack& slot : threadStacks) {
        if (slot.tid.load(std::memory_order_acquire) != self) continue;
        int asked = 1;
        if (!slot.state.compare_exchange_strong(asked, 2, std::memory_order_acq_rel)) return;
        uintptr_t pc = 0, sp = 0;
        registers(context, pc, sp);
        void* frames[threadStackFrames + 8];
        const size_t count = capture(frames, threadStackFrames + 8);
        const uintptr_t handlerReturnPc = reinterpret_cast<uintptr_t>(
            __builtin_extract_return_addr(__builtin_return_address(0)));
        const size_t callers = jasperengine::diag::crash::detail::crashCallerStart(frames, count, pc, 2, ~uintptr_t{0}, handlerReturnPc);
        size_t n = 0;
        if (pc) slot.frames[n++] = reinterpret_cast<void*>(pc);
        for (size_t i = callers; i < count && n < threadStackFrames; i++) slot.frames[n++] = frames[i];
        slot.count = n;
        slot.state.store(3, std::memory_order_release);
        return;
    }
}

// /proc/self/task/<tid>/<file> into `out` (zero-terminated), the bytes read
size_t readTaskFile(int tid, const char* file, char* out, size_t capacity) {
    using namespace jasperengine::diag::crash::detail;
    char path[96];
    size_t n = appendText(path, sizeof(path), 0, "/proc/self/task/");
    n = appendDecimal(path, sizeof(path), n, static_cast<uint64_t>(tid));
    n = appendText(path, sizeof(path), n, "/");
    appendText(path, sizeof(path), n, file);
    out[0] = 0;
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    size_t total = 0;
    while (total + 1 < capacity) {
        const ssize_t got = read(fd, out + total, capacity - 1 - total);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        total += static_cast<size_t>(got);
    }
    close(fd);
    out[total] = 0;
    return total;
}
// the value after "<key>:" in a status file, up to the line's end
const char* statusValue(const char* status, const char* key) {
    const size_t keyLength = jasperengine::diag::crash::detail::textLength(key);
    for (const char* line = status; *line;) {
        size_t i = 0;
        while (i < keyLength && line[i] == key[i]) i++;
        if (i == keyLength && line[i] == ':') {
            const char* value = line + i + 1;
            while (*value == ' ' || *value == '\t') value++;
            return value;
        }
        while (*line && *line != '\n') line++;
        if (*line) line++;
    }
    return nullptr;
}
uint64_t parseHex(const char* text, const char** end = nullptr) {
    uint64_t value = 0;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text += 2;
    for (;; text++) {
        const char c = *text;
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0) break;
        value = value * 16 + static_cast<uint64_t>(digit);
    }
    if (end) *end = text;
    return value;
}
// SigBlk is the mask as one hex number, the bit of signal N at N - 1 (of the low 64 signals)
bool blocksSignal(const char* status, int sig) {
    const char* mask = statusValue(status, "SigBlk");
    return mask && sig > 0 && sig <= 64 && ((parseHex(mask) >> (sig - 1)) & 1);
}
bool isFaultWaiter(int tid) {
    for (const std::atomic<int>& waiter : faultWaiters) {
        if (waiter.load(std::memory_order_acquire) == tid) return true;
    }
    return false;
}

void threadStacksSection(int report, int self, uint64_t deadline) {
    using namespace jasperengine::diag::crash::detail;
    const int task = open("/proc/self/task", O_RDONLY | O_DIRECTORY);
    if (task < 0) return;
    int tids[256];
    size_t tidCount = 0;
    alignas(8) char entries[4096];
    for (;;) {
        const long got = syscall(SYS_getdents64, task, entries, sizeof(entries));
        if (got <= 0) break;
        for (long at = 0; at < got;) {
            // linux_dirent64: d_ino (8), d_off (8), d_reclen (2), d_type (1), d_name
            unsigned short length = 0;
            std::memcpy(&length, entries + at + 16, sizeof(length));
            const char* name = entries + at + 19;
            if (name[0] >= '0' && name[0] <= '9' && tidCount < sizeof(tids) / sizeof(tids[0])) {
                uint64_t tid = 0;
                for (const char* c = name; *c >= '0' && *c <= '9'; c++) tid = tid * 10 + static_cast<uint64_t>(*c - '0');
                if (static_cast<int>(tid) != self) tids[tidCount++] = static_cast<int>(tid);
            }
            if (length == 0) break;
            at += length;
        }
    }
    close(task);
    char text[768];
    size_t n = appendText(text, sizeof(text), 0, "threads: ");
    appendDecimal(text, sizeof(text), n, tidCount);
    line(report, text);
    const pid_t pid = getpid();
    size_t used = 0;
    for (size_t t = 0; t < tidCount; t++) {
        const int tid = tids[t];
        char comm[32];
        const size_t commBytes = readTaskFile(tid, "comm", comm, sizeof(comm));
        if (commBytes && comm[commBytes - 1] == '\n') comm[commBytes - 1] = 0;
        char status[2048];
        readTaskFile(tid, "status", status, sizeof(status));
        const char* state = statusValue(status, "State");
        n = appendText(text, sizeof(text), 0, "--- thread ");
        n = appendDecimal(text, sizeof(text), n, static_cast<uint64_t>(tid));
        n = appendText(text, sizeof(text), n, " ");
        n = appendText(text, sizeof(text), n, comm[0] ? comm : "?");
        n = appendText(text, sizeof(text), n, " (state ");
        n = appendText(text, sizeof(text), n, state ? state : "?", 1);
        n = appendText(text, sizeof(text), n, ")");
        const char* why = nullptr;
        ThreadStack* slot = nullptr;
        if (isFaultWaiter(tid)) why = "faulted too: it waits for this report";
        else if (!threadSignal) why = "not asked: the capture signal belongs to another library";
        else if (blocksSignal(status, threadSignal)) why = "not asked: it blocks signals";
        else if (used == threadStackSlots) why = "not asked: no slot left";
        else if (monotonicNs() >= deadline) why = "not asked: the time for all threads is up";
        else {
            slot = &threadStacks[used++];
            slot->tid.store(tid, std::memory_order_release);
            slot->state.store(1, std::memory_order_release);
            if (syscall(SYS_tgkill, pid, tid, threadSignal) != 0) {
                slot->state.store(4, std::memory_order_release);
                slot = nullptr;
                why = "gone";
            } else {
                const uint64_t own = monotonicNs() + threadStackWaitNs;
                const uint64_t until = own < deadline ? own : deadline;
                while (slot->state.load(std::memory_order_acquire) != 3 && monotonicNs() < until) {
                    const timespec pause{0, 1000000};
                    nanosleep(&pause, nullptr);
                }
                int asked = 1;
                if (slot->state.load(std::memory_order_acquire) != 3) {
                    // 2: still unwinding; it keeps its slot, which nothing reads again
                    slot->state.compare_exchange_strong(asked, 4, std::memory_order_acq_rel);
                    slot = nullptr;
                    why = "no answer in time";
                }
            }
        }
        if (why) {
            n = appendText(text, sizeof(text), n, ": ");
            appendText(text, sizeof(text), n, why);
        }
        line(report, text);
        if (slot) {
            for (size_t i = 0; i < slot->count; i++) frame(report, i, reinterpret_cast<uintptr_t>(slot->frames[i]));
            continue;
        }
        // where an unasked thread waits: "<nr> <args...> <sp> <pc>", "-1 <sp> <pc>" or "running"
        char call[256];
        const size_t callBytes = readTaskFile(tid, "syscall", call, sizeof(call));
        if (!callBytes) continue;
        if (call[callBytes - 1] == '\n') call[callBytes - 1] = 0;
        n = appendText(text, sizeof(text), 0, "syscall: ");
        appendText(text, sizeof(text), n, call);
        line(report, text);
        const char* last = nullptr;
        for (const char* c = call; *c; c++) if (*c == ' ') last = c + 1;
        if (last && last[0] == '0' && last[1] == 'x') {
            const uint64_t pc = parseHex(last);
            if (pc) frame(report, 0, static_cast<uintptr_t>(pc));
        }
    }
}
#endif
[[noreturn]] void defaultAction(int sig) {
    struct sigaction def{};
    def.sa_handler = SIG_DFL;
    sigemptyset(&def.sa_mask);
    sigaction(sig, &def, nullptr);
    sigset_t unblock;
    sigemptyset(&unblock);
    sigaddset(&unblock, sig);
    sigprocmask(SIG_UNBLOCK, &unblock, nullptr);
    raise(sig);
    _exit(128 + sig);
}
void chain(int sig, siginfo_t* info, void* context) {
    struct sigaction old{};
    old.sa_handler = SIG_DFL;
    sigemptyset(&old.sa_mask);
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) {
        if (signals[i] == sig) { old = previous[i]; break; }
    }
    // Restore first: sanitizers/debuggerd may re-raise and expect their own disposition.
    sigaction(sig, &old, nullptr);
    if (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN) {
        if (old.sa_flags & SA_SIGINFO) old.sa_sigaction(sig, info, context);
        else old.sa_handler(sig);
        // A previous handler owns what happens next (it may fix the context, or debuggerd
        // may already have queued its own re-delivery). Do not replace that decision.
        return;
    }
    defaultAction(sig);
}
__attribute__((noinline)) void fatal(int sig, siginfo_t* info, void* context) {
    auto& s = jasperengine::diag::crash::detail::state();
    // Test the calling thread before touching shared state: a fault in the handler itself
    // cannot wait for its own report. Restore the saved handler before calling it so
    // OS/sanitizer crash collection survives even a fault inside this reporter.
    const pthread_t current = pthread_self();
    pthread_t expected{};
    if (!reportOwner.compare_exchange_strong(expected, current, std::memory_order_acq_rel)) {
        if (expected == current && !s.reportDone.load(std::memory_order_acquire)) {
            chain(sig, info, context);
            // A returning saved handler must not resume our damaged reporter.
            defaultAction(sig);
        }
#if defined(__linux__) && !defined(__ANDROID__)
        // listed as such in the first report's "threads:" (its stack would be this wait)
        const int self = static_cast<int>(threadId());
        for (std::atomic<int>& waiter : faultWaiters) {
            int none = 0;
            if (waiter.compare_exchange_strong(none, self, std::memory_order_acq_rel)) break;
        }
#endif
        const uint64_t deadline = monotonicNs() + 8000000000ULL;
        for (unsigned attempts = 0; attempts < 8000 && !s.reportDone.load(std::memory_order_acquire)
                && monotonicNs() < deadline; ++attempts) {
            const timespec pause{0, 1000000};
            nanosleep(&pause, nullptr);
        }
        // Do not add diagnostic I/O here: a full stderr pipe must not extend the wait.
        chain(sig, info, context);
        return;
    }
    s.reportingThread.store(threadId(), std::memory_order_relaxed);
    if (s.beforeReportForTesting) s.beforeReportForTesting();
    if (s.sessionDir[0]) mkdir(s.sessionDir, 0700);
    const int report = s.crashFile[0] ? open(s.crashFile, O_CREAT | O_WRONLY | O_TRUNC, 0600) : -1;
    raw(report, s.header, s.headerLength);
#if defined(__ANDROID__)
    char headerLine[1024];
    size_t used = 0;
    for (size_t i = 0; i < s.headerLength; i++) {
        if (s.header[i] == '\n') {
            headerLine[used] = 0;
            __android_log_write(ANDROID_LOG_FATAL, "JasperEngine", headerLine);
            used = 0;
        } else if (used + 1 < sizeof(headerLine)) headerLine[used++] = s.header[i];
    }
#endif
    const char* why = s.pendingReasonSet.load(std::memory_order_acquire) ? s.pendingReason : reason(sig);
    char text[1536];
    size_t n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), 0, "reason: ");
    jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, why);
    line(report, text);
    number(report, "signal: ", static_cast<uint64_t>(sig));
    char code[64];
    n = jasperengine::diag::crash::detail::appendText(code, sizeof(code), 0, "si_code: ");
    jasperengine::diag::crash::detail::appendSigned(code, sizeof(code), n, info ? info->si_code : 0);
    line(report, code);
    number(report, "fault_address: ", info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0, true);
    uintptr_t pc = 0, sp = 0;
    registers(context, pc, sp);
    number(report, "pc: ", pc, true);
    number(report, "sp: ", sp, true);
    number(report, "thread: ", static_cast<uint64_t>(threadId()));
#if defined(__APPLE__)
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), 0, "thread_name: ");
    jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, preparedThreadName);
    line(report, text);
#else
    char threadName[16]{};
    prctl(PR_GET_NAME, threadName, 0, 0, 0);
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), 0, "thread_name: ");
    jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, threadName);
    line(report, text);
#endif
    number(report, "time_since_start_ms: ", (monotonicNs() - s.startMonotonicNs) / 1000000);
    // when and at which frame, to place the report on a run's timeline (clock_gettime is
    // async-signal-safe; the date is formatted by hand)
    timespec wall{};
    clock_gettime(CLOCK_REALTIME, &wall);
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), 0, "time_utc: ");
    jasperengine::diag::crash::detail::appendUtcMillis(text, sizeof(text), n,
        static_cast<int64_t>(wall.tv_sec) * 1000 + static_cast<int64_t>(wall.tv_nsec / 1000000));
    line(report, text);
    number(report, "frame: ", s.frame.load(std::memory_order_relaxed));
    if (s.deliberate.load(std::memory_order_relaxed)) line(report, "deliberate: true");
    for (const auto& tag : s.tags) {
        const uint32_t seq = tag.seq.load(std::memory_order_acquire);
        if (seq & 1) continue;
        n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), 0, tag.key);
        n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, ": ");
        jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, tag.value);
        if (tag.seq.load(std::memory_order_acquire) == seq && tag.key[0]) line(report, text);
    }
    void* frames[64];
    const size_t count = capture(frames, 64);
    // The unwinder starts inside this handler. Locate the saved interrupted PC, discard
    // everything through it (handler, libc trampoline and duplicate PC), then emit callers.
    // If no PC matches, retain the unwind after capture/fatal (both noinline). The
    // return PC also identifies our dispatch wrapper or a tail-called signal trampoline.
    // No symbol lookup is performed here; symbolicate.py resolves addresses afterward.
#if defined(__arm__)
    constexpr uintptr_t addressMask = ~uintptr_t{1};
#else
    constexpr uintptr_t addressMask = ~uintptr_t{0};
#endif
    const uintptr_t handlerReturnPc = reinterpret_cast<uintptr_t>(
        __builtin_extract_return_addr(__builtin_return_address(0)));
    const size_t callers = jasperengine::diag::crash::detail::crashCallerStart(frames, count, pc, 2, addressMask, handlerReturnPc);
    line(report, "backtrace:");
    if (pc) frame(report, 0, pc);
    for (size_t i = callers; i < count; i++) frame(report, i - callers + (pc ? 1 : 0), reinterpret_cast<uintptr_t>(frames[i]));
    line(report, "modules:");
#if defined(__APPLE__)
    raw(report, moduleList, moduleListBytes);
    line(report, "os_report: authoritative .ips in DiagnosticReports / Xcode Organizer / TestFlight");
#else
    const int maps = open("/proc/self/maps", O_RDONLY);
    if (maps >= 0) {
        char buffer[2048];
        ssize_t readBytes;
        while ((readBytes = read(maps, buffer, sizeof(buffer))) > 0) raw(report, buffer, static_cast<size_t>(readBytes));
        close(maps);
    }
#endif
    line(report, s.coreHint);
    if (report >= 0) close(report);
    const int tail = s.tailFile[0] ? open(s.tailFile, O_CREAT | O_WRONLY | O_TRUNC, 0600) : -1;
    ring(tail);
    if (tail >= 0) close(tail);
    journal();

    // Preserve the editor.log contract: drain already queued records before its FATAL block.
    // This routine has no locks or allocation and detects the logger's own drain thread.
    uint64_t unwritten = 0;
    const bool flushed = jasperengine::Logger::flushForCrash(std::chrono::milliseconds(300), &unwritten);
    const int log = s.logFile[0] ? open(s.logFile, O_CREAT | O_WRONLY | O_APPEND, 0600) : -1;
    if (!flushed && unwritten) number(log, "log tail incomplete: ", unwritten);
    line(log, "\n========================================================");
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), 0, "FATAL: ");
    jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, why);
    line(log, text);
    line(log, s.banner);
    line(log, "backtrace:");
    if (pc) frame(log, 0, pc);
    for (size_t i = callers; i < count; i++) frame(log, i - callers + (pc ? 1 : 0), reinterpret_cast<uintptr_t>(frames[i]));
    if (log >= 0) close(log);
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), 0, "JASPERENGINE CRASH: ");
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, why);
    n = jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, " report=");
    jasperengine::diag::crash::detail::appendText(text, sizeof(text), n, s.sessionDir);
    line(STDERR_FILENO, text);
#if defined(__linux__) && !defined(__ANDROID__)
    // The report above is complete on disk; the other threads' stacks go after it, so a failure
    // here (a thread that never answers, a fault in an unwind) loses none of it. At most
    // allThreadStacksWaitNs, well inside the 8 s another faulting thread waits for reportDone
    if (s.crashFile[0]) {
        const int threads = open(s.crashFile, O_WRONLY | O_APPEND);
        if (threads >= 0) {
            threadStacksSection(threads, static_cast<int>(threadId()), monotonicNs() + allThreadStacksWaitNs);
            close(threads);
        }
    }
#endif
    s.reportDone.store(true, std::memory_order_release);
    chain(sig, info, context);
}
void addModule(uintptr_t begin, uintptr_t end, uintptr_t base, const char* name) {
    // One entry per image, rather than copying its path for every load segment. Keep
    // basenames in frames: symbolication can use the build's symbols on another machine.
    for (size_t i = 0; i < moduleCount; i++) {
        if (modules[i].base != base) continue;
        if (begin < modules[i].begin) modules[i].begin = begin;
        if (end > modules[i].end) modules[i].end = end;
        return;
    }
    if (moduleCount == sizeof(modules) / sizeof(modules[0])) {
        // Android's app_process can load hundreds of system images before the game. Keep
        // our image even when the bounded cache is full; raw maps retain the evicted one.
        const uintptr_t owner = reinterpret_cast<uintptr_t>(&capture);
        if (owner < begin || owner >= end) return;
        --moduleCount;
    }
    auto& module = modules[moduleCount++];
    module.begin = begin; module.end = end; module.base = base;
    const char* basename = name;
    for (const char* c = name; *c; c++) if (*c == '/') basename = c + 1;
    jasperengine::diag::crash::detail::appendText(module.name, sizeof(module.name), 0, basename);
#if defined(__APPLE__)
    moduleListBytes = jasperengine::diag::crash::detail::appendHex(moduleList, sizeof(moduleList), moduleListBytes, base);
    moduleListBytes = jasperengine::diag::crash::detail::appendText(moduleList, sizeof(moduleList), moduleListBytes, " ");
    moduleListBytes = jasperengine::diag::crash::detail::appendText(moduleList, sizeof(moduleList), moduleListBytes, name);
    moduleListBytes = jasperengine::diag::crash::detail::appendText(moduleList, sizeof(moduleList), moduleListBytes, "\n");
#endif
}
} // namespace je_crash_posix

namespace jasperengine::diag::crash {
void handleFatalSignal(int sig, siginfo_t* info, void* context) {
    if (!detail::state().installed.load(std::memory_order_acquire)) {
        je_crash_posix::chain(sig, info, context);
        return;
    }
    je_crash_posix::fatal(sig, info, context);
}
}
namespace jasperengine::diag::crash::detail {
void prepareThreadPlatform() {
    using namespace je_crash_posix;
#if defined(__APPLE__)
    // A fatal handler must not query pthread's name or take its internal locks.
    pthread_getname_np(pthread_self(), preparedThreadName, sizeof(preparedThreadName));
    uint64_t id = 0;
    pthread_threadid_np(nullptr, &id);
    preparedThreadId = static_cast<int64_t>(id);
#endif
    if (alternate.memory != MAP_FAILED) return;
    stack_t current{};
    if (sigaltstack(nullptr, &current) != 0) return;
    // ASan may already provide a sufficiently large alternate stack; keep it.
    if (!(current.ss_flags & SS_DISABLE) && current.ss_size >= 64 * 1024) return;
    void* memory = mmap(nullptr, 64 * 1024, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (memory == MAP_FAILED) return;
    stack_t next{};
    next.ss_sp = memory; next.ss_size = 64 * 1024;
    if (sigaltstack(&next, nullptr) != 0) { munmap(memory, 64 * 1024); return; }
    alternate.saved = current;
    alternate.memory = memory;
}
bool installPlatform(const Config&) {
    using namespace je_crash_posix;
    jasperengine::diag::crash::detail::state().startMonotonicNs = monotonicNs();
    prepareThreadPlatform();
    void* warm[16];
    capture(warm, 16);
    // Initialize the crash-flush globals and TLS before entering any signal context.
    jasperengine::Logger::flushForCrash(std::chrono::milliseconds(0));
#if defined(__APPLE__)
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const mach_header* image = _dyld_get_image_header(i);
        const intptr_t slide = _dyld_get_image_vmaddr_slide(i);
        const uint8_t* command = reinterpret_cast<const uint8_t*>(image) +
            (image->magic == MH_MAGIC_64 ? sizeof(mach_header_64) : sizeof(mach_header));
        for (uint32_t j = 0; j < image->ncmds; j++) {
            const auto* load = reinterpret_cast<const load_command*>(command);
            if (load->cmd == LC_SEGMENT_64) {
                const auto* segment = reinterpret_cast<const segment_command_64*>(load);
                // Shared-cache images have interleaved text/data regions. Merging
                // their full spans lets one image claim another image's code PC.
                if (segment->initprot & VM_PROT_EXECUTE) addModule(segment->vmaddr + slide, segment->vmaddr + slide + segment->vmsize,
                                               reinterpret_cast<uintptr_t>(image), _dyld_get_image_name(i));
            }
            command += load->cmdsize;
        }
    }
    jasperengine::diag::crash::detail::appendText(jasperengine::diag::crash::detail::state().coreHint, sizeof(jasperengine::diag::crash::detail::state().coreHint), 0, "core: see the OS .ips report");
#else
    char executable[512]{};
    const ssize_t bytes = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (bytes > 0) executable[bytes] = 0;
    dl_iterate_phdr([](dl_phdr_info* info, size_t, void* data) -> int {
        const char* name = info->dlpi_name && *info->dlpi_name ? info->dlpi_name : static_cast<const char*>(data);
        for (size_t i = 0; i < info->dlpi_phnum; i++) {
            const auto& p = info->dlpi_phdr[i];
            if (p.p_type == PT_LOAD) addModule(info->dlpi_addr + p.p_vaddr, info->dlpi_addr + p.p_vaddr + p.p_memsz,
                                              info->dlpi_addr, name);
        }
        return 0;
    }, executable);
    char pattern[256]{};
    const int file = open("/proc/sys/kernel/core_pattern", O_RDONLY);
    if (file >= 0) { const ssize_t n = read(file, pattern, sizeof(pattern) - 1); if (n > 0) pattern[n] = 0; close(file); }
    size_t n = jasperengine::diag::crash::detail::appendText(jasperengine::diag::crash::detail::state().coreHint, sizeof(jasperengine::diag::crash::detail::state().coreHint), 0, "core: ");
    jasperengine::diag::crash::detail::appendText(jasperengine::diag::crash::detail::state().coreHint, sizeof(jasperengine::diag::crash::detail::state().coreHint), n, pattern[0] == '|' ? "use coredumpctl info / coredumpctl debug" : pattern);
#endif
    if (const char* enabled = std::getenv("JASPERENGINE_CRASH_CORE"); enabled && enabled[0] == '1') {
        rlimit limit{};
        if (getrlimit(RLIMIT_CORE, &limit) == 0) { limit.rlim_cur = limit.rlim_max; setrlimit(RLIMIT_CORE, &limit); }
    }
#if defined(__linux__) && !defined(__ANDROID__)
    // the other threads' capture signal: SIGRTMIN + 6 (the hang watchdog has SIGRTMIN + 5), unless a
    // library has a handler on it: then the report lists the threads without their stacks
    if (!threadSignal) {
        const int candidate = SIGRTMIN + 6;
        struct sigaction existing{};
        if (sigaction(candidate, nullptr, &existing) == 0 && existing.sa_handler == SIG_DFL) {
            struct sigaction capture{};
            sigemptyset(&capture.sa_mask);
            capture.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
            capture.sa_sigaction = onThreadCapture;
            if (sigaction(candidate, &capture, nullptr) == 0) threadSignal = candidate;
        }
    }
#endif
    struct sigaction action{};
    action.sa_sigaction = handleFatalSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    size_t installed = 0;
    for (int sig : signals) {
        if (sigaction(sig, &action, &previous[installed]) != 0) {
            for (size_t j = 0; j < installed; j++) sigaction(signals[j], &previous[j], nullptr);
            return false;
        }
        installed++;
    }
    return true;
}
bool platformDebugCrash(std::string_view) { return false; }
}
#endif
