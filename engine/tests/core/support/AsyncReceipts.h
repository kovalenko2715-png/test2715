// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "jobs/Primitives.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace jasperengine {

    class NativePlatform;

    namespace diag::userreport {
        // Test seam: what says whether shaders, pipelines or textures are still being made
        JASPERENGINE_API void setCreationIdleProbeForTesting(bool (*probe)());
    }

    namespace NativeBridgeInternal {
        // Pass the clock through the DLL boundary so it reads the test thread's own ManualClock.
        using DeadlineClock = std::chrono::steady_clock::time_point (*)();
        // A held background call can resume once clearCppPlugins is waiting for it.
        JASPERENGINE_API void setPlatformForTests(NativePlatform* platform, jobs::Event* pluginWait = nullptr,
                                                  DeadlineClock deadlineClock = nullptr);
    }

    // Test seams (editor unit tests): the client keeps its backend for the process
    struct JASPERENGINE_API HttpTesting {
        // Linux: the libraries the curl backend tries ({} = the default list); recreates the
        // backend (joining its worker). Not while requests run.
        static void setCurlLibraryNames(const std::vector<std::string>& names);
        // A main-thread wait can stop at the next delivery or after all started transfers end.
        enum class Wait { NoWait, Delivery, Idle };
        static int runningTransfers(Wait wait = Wait::NoWait);
    };

    namespace diag::watchdog::detail {
        // Windows deadline regression: delay the helper beyond the capture budget.
        JASPERENGINE_API bool forceWalkerStallForTest(bool enabled);
        // Windows: the symbols the capture names frames with load beside the watchdog after its
        // first start (a report before that names modules and offsets); true once they have.
        JASPERENGINE_API bool waitForSymbolsForTest(std::chrono::milliseconds timeout);
    }

    namespace memory {
        JASPERENGINE_API bool heapTrimPending();
        // Tests: while held, the trim job waits before each run, so requests made meanwhile merge
        // however the caller is scheduled
        JASPERENGINE_API void setHeapTrimHeldForTesting(bool held);
    }

    namespace savegame {
        // Test seam: called before the store reads ("read") or deletes ("remove") a file of the saves
        // folder; a non-empty error code makes that step fail with it. Empty function: no-op
        using FileFaultInjector = std::function<std::error_code(std::string_view step, const std::filesystem::path& path)>;
        JASPERENGINE_API void setFileFaultInjector(FileFaultInjector injector);
        // Test seam: called on the worker that ran a queued write, once its file is written and before
        // the write's landing is queued for the main thread (both before a flush waiting for it returns).
        // Empty function: no-op
        JASPERENGINE_API void setAfterWorkerWriteForTesting(std::function<void()> hook);
    }

    namespace watch {
#if defined(__APPLE__)
        // Tests: the next `count` streams report nothing, as one fseventsd does not serve
        JASPERENGINE_API void setFsEventsDeadStreamsForTesting(int count);
#endif
        // The root whose baseline just completed, or null before a timed pass.
        using PollingScanHook = std::function<void(const std::filesystem::path*)>;
        JASPERENGINE_API void setPollingScanHookForTesting(PollingScanHook hook);
    }

}

namespace jasperengine::test {

    // Hold GL warm draws without a worker context, even on software GL, until the test releases them.
    JASPERENGINE_API void setWarmDrawsHeld(bool held);
    JASPERENGINE_API void releaseWarmDraws();
    // First draws after a variant switch that could not wait for their warm draw (S32 deviation 9).
    JASPERENGINE_API uint32_t getWarmBackstopDrawCount();

    // The render thread's GL creation steps since the process started (GL parallel and deferred
    // modes): compiles and links issued, completion polls; each held `ms` (a slow driver's round
    // trips) while set
    struct GlCreationSteps {
        uint64_t issues = 0;
        uint64_t polls = 0;
    };
    JASPERENGINE_API void setGlCreationStepDelayMs(int ms);
    JASPERENGINE_API GlCreationSteps getGlCreationSteps();

    // Called at the start of each async file decode, before the worker makes the pixels.
    JASPERENGINE_API void setTextureDecodeHook(std::function<void(const std::string& path)> hook);

    // The encoder posts its result to main. Main can draw the next frame once it has posted.
    struct ReportEncode {
        static inline thread_local ReportEncode* current = nullptr;
        std::future<void> posted;

        ReportEncode() { current = this; }
        ~ReportEncode() { current = nullptr; }
        static std::promise<void> submitted() {
            std::promise<void> ready;
            if (current) current->posted = ready.get_future();
            return ready;
        }
        // A dropped job also makes the future ready. The missing report fails the callback check.
        bool queued() const { return posted.valid(); }
        bool wait() const {
            return !queued() || posted.wait_for(std::chrono::seconds(4)) == std::future_status::ready;
        }
    };

    // Signalled under the file's mutex just before this reader thread waits for bytes.
    JASPERENGINE_API jobs::Event*& growingFileWait();

    struct WatchReceipt {
        jobs::Event indexed;
        std::filesystem::path lateRemoval;
        jobs::Event aged;
        bool heldForScan = false;
    };

    struct WatchFlush;
    struct WatchHooks {
        std::shared_ptr<WatchReceipt> next;
        WatchFlush* flush = nullptr;
        jobs::Event* unsubscribeWaiting = nullptr;
    };
    // One instance per calling thread in the engine, including across a Windows DLL boundary.
    JASPERENGINE_API WatchHooks& watchHooks();

    struct WatchFlush {
        explicit WatchFlush(double limit) : limitMs(limit) {}
        const double limitMs;
        jobs::Event ready, stopping, resumed;
        bool held = false;

        static void inFlight() {
            if (auto* current = watchHooks().flush) {
                current->held = true;
                current->ready.set();
                if (current->stopping.waitFor(current->limitMs)) current->resumed.set();
            }
        }
        static void onStop() {
            if (auto* current = watchHooks().flush) current->stopping.set();
        }
    };

}

#if JASPERENGINE_REMOTE_CONSOLE
namespace jasperengine::console::remote {

    // start() takes the clock on its caller's thread for the first token only.
    inline thread_local std::shared_ptr<std::atomic<int>> nextStalledHandshakeMs;

    // One notification per request enqueued for the main thread. Zero restores the player deadline.
    using RequestQueued = std::function<void(uintptr_t client)>;
    JASPERENGINE_API void setQueueWaitForTests(int ms, const RequestQueued* queued = nullptr);
    JASPERENGINE_API int goneClientLinesForTests();

}
#endif
