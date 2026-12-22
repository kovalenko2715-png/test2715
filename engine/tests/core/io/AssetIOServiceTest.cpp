// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// AssetIOService (S06 AC8). The cases are ported from OpenEngine's
// Tests/Assets/AssetIOServiceTests.cpp, Copyright (c) 2026 Gamecrafters Guild Limited and
// contributors, MIT License. See NOTICE.md.

#include "io/AssetIOService.h"
#include "jobs/JobSystem.h"
#include "jobs/Primitives.h"
#include "profiler/LoadTiming.h"
#include "support/ManualClock.h"

#include "AllocationCounter.h"
#include "AssetIORetryClock.h"
#include "JobsTestUtil.h"
#include "TestPack.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace AssetIOServiceTest_cpp {

using namespace jasperengine;
using namespace jasperengine::jobs;
namespace fs = std::filesystem;

namespace{

    // ResourcePack opens resources.pak (working directory first) once, at the first packed
    // lookup, which may come from the engine's start in main(): write it before main runs
    [[maybe_unused]] const bool testPackWritten = [](){
        testsupport::writeTestPack("resources.pak");
        return true;
    }();

    class TempDir {
    public:
        TempDir(){
            static std::atomic<int> counter{0};
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / ("je-asset-io-" + std::to_string(stamp) + "-" + std::to_string(counter++));
            fs::create_directories(path);
        }
        ~TempDir(){
            std::error_code ec;
            fs::remove_all(path, ec);
        }
        std::string write(const std::string& name, const std::string& content) const{
            const fs::path file = path / name;
            std::ofstream out(file, std::ios::binary);
            out << content;
            return file.string();
        }
        std::string file(const std::string& name) const{ return (path / name).string(); }

    private:
        fs::path path;
    };

    std::string assetIOServiceAsString(const std::vector<uint8_t>& bytes){
        return std::string(bytes.begin(), bytes.end());
    }

    // callbacks: exactly one fires per request
    struct Outcome {
        std::atomic<int> submitted{0};
        std::atomic<int> failed{0};
        std::mutex mutex;
        std::string error;

        void attach(AssetIOService::ReadRequest& request){
            request.onSubmitted = [this](const TaskRef&){ submitted++; };
            request.onFailure = [this](const std::string& message){
                std::lock_guard<std::mutex> lock(mutex);
                error = message;
                failed++;
            };
        }
        int total() const{ return submitted.load() + failed.load(); }
    };

    class AssetIO : public ::testing::TestWithParam<int> {
    protected:
        // GetParam(): reader threads (0 = inline mode, on a single-thread system)
        void SetUp() override{
            system = std::make_unique<JobSystem>(testsupport::configFor(GetParam() == 0 ? 0 : 4));
            service = std::make_unique<AssetIOService>(system.get());
            service->start(GetParam());
        }
        void TearDown() override{
            service->stop();
            service.reset();
            system.reset();
        }

        template<class T>
        void finish(Task<T>& task){
            if (system->isSingleThreaded()){
                for (int i = 0; i < 1000 && !task.isReady(); i++)
                    system->pump(4.0);
            }
            task.wait();
        }

        std::unique_ptr<JobSystem> system;
        std::unique_ptr<AssetIOService> service;
        TempDir dir;
    };
    INSTANTIATE_TEST_SUITE_P(Readers, AssetIO, ::testing::Values(0, 1, 2),
        [](const ::testing::TestParamInfo<int>& info){ return "readers" + std::to_string(info.param); });
}

// docs/specs/profiler-attribution.md AC11: while load timing records, a queued read is one asset
// read (on a reader, a waiter or inline), not a second one for the Data::open inside it
TEST_P(AssetIO, ReadIsRecordedOnceForLoadTiming){
    loadtiming::resetForTest();
    loadtiming::leaseRecording(30.0);
    AssetIOService::ReadRequest request;
    request.path = dir.write("timed.txt", "twelve bytes");
    Task<std::string> task = service->submitRead(request, [](std::vector<uint8_t>&& bytes){ return assetIOServiceAsString(bytes); });
    finish(task);
    EXPECT_EQ(task.get(), "twelve bytes");
    const std::vector<loadtiming::AssetRead> reads = loadtiming::reads();
    size_t matching = 0;
    for (const loadtiming::AssetRead& read : reads){
        if (read.path != request.path)
            continue;
        matching++;
        EXPECT_TRUE(read.async);
        EXPECT_EQ(read.bytes, 12u);
        EXPECT_GE(read.ms, 0.0);
        EXPECT_EQ(read.repeat, 1u);
    }
    EXPECT_EQ(matching, 1u);
    loadtiming::resetForTest();
}

TEST_P(AssetIO, ReadsFileBytesIntoDecodeJob){
    AssetIOService::ReadRequest request;
    request.path = dir.write("a.txt", "texture bytes");
    Outcome outcome;
    outcome.attach(request);
    Task<std::string> task = service->submitRead(request, [](std::vector<uint8_t>&& bytes){ return assetIOServiceAsString(bytes); });
    finish(task);
    EXPECT_EQ(task.get(), "texture bytes");
    EXPECT_EQ(outcome.submitted.load(), 1);
    EXPECT_EQ(outcome.failed.load(), 0);
}

TEST_P(AssetIO, ReadsOnlyTheRequestedByteRange){
    AssetIOService::ReadRequest request;
    request.path = dir.write("range.bin", "0123456789abcdef");
    request.offset = 4;
    request.size = 6;
    Task<std::string> task = service->submitRead(request, [](std::vector<uint8_t>&& bytes){ return assetIOServiceAsString(bytes); });
    finish(task);
    EXPECT_EQ(task.get(), "456789");
}

TEST_P(AssetIO, RangePastTheEndOfTheFileFails){
    AssetIOService::ReadRequest request;
    request.path = dir.write("short.bin", "0123");
    request.offset = 2;
    request.size = 10;
    Outcome outcome;
    outcome.attach(request);
    std::atomic<bool> decoded{false};
    Task<int> task = service->submitRead(request, [&](std::vector<uint8_t>&&){ decoded = true; return 1; });
    finish(task);
    EXPECT_EQ(task.status(), TaskStatus::Failed);
    EXPECT_THROW(task.get(), AssetIOError);
    EXPECT_FALSE(decoded.load());
    EXPECT_EQ(outcome.total(), 1);
    if (GetParam() > 0){
        EXPECT_EQ(outcome.failed.load(), 1);
        EXPECT_NE(outcome.error.find("Short read"), std::string::npos);
    }
}

TEST_P(AssetIO, ReadFailureResolvesOnFailure){
    AssetIOService::ReadRequest request;
    request.path = dir.file("missing.png");
    Outcome outcome;
    outcome.attach(request);
    Task<int> task = service->submitRead(request, [](std::vector<uint8_t>&&){ return 1; });
    finish(task);
    EXPECT_EQ(task.status(), TaskStatus::Failed);
    EXPECT_EQ(outcome.total(), 1) << "exactly one of onSubmitted/onFailure";
}

TEST_P(AssetIO, RetryHalfWrittenFile){
    // The writer renames the file into place between the failed attempt and the retry.
    const std::string path = dir.file("late.txt");
    jobs::Event missing, published;
    AssetIORetryClock clock([&](const std::string& attempted){
        if (attempted == path){
            missing.set();
            published.wait();
        }
    });
    std::thread writer([&]{
        missing.wait();
        dir.write("late.tmp", "arrived");
        fs::rename(dir.file("late.tmp"), path);
        published.set();
    });
    AssetIOService::ReadRequest request;
    request.path = path;
    Task<std::string> task = service->submitRead(request, [](std::vector<uint8_t>&& bytes){ return assetIOServiceAsString(bytes); });
    finish(task);
    missing.set(); // let the writer exit even if a failed read never retried
    writer.join();
    ASSERT_EQ(task.status(), TaskStatus::Completed);
    EXPECT_EQ(task.get(), "arrived");
}

TEST_P(AssetIO, CancelledReadOfMissingFileStopsRetrying){
    // the load is cancelled at the first failed attempt: the retry window (wide here, so a read
    // that ignores the cancel retries for its whole length) ends at once
    const std::string path = dir.file("gone.png");
    AssetIOService::ReadRequest request;
    request.path = path;
    Outcome outcome;
    outcome.attach(request);
    CancelToken token = request.cancel;
    std::atomic<int> retries{0};
    AssetIORetryClock clock([&](const std::string& attempted){
        if (attempted != path)
            return;
        retries++;
        token.cancel();
    });
    const auto start = std::chrono::steady_clock::now();
    Task<int> task = service->submitRead(request, [](std::vector<uint8_t>&&){ return 1; });
    finish(task);
    const double ms = testsupport::elapsedMs(start);
    std::printf("[ budget   ] cancelled read of a missing file: %.1f ms\n", ms);
    EXPECT_EQ(retries.load(), 1) << "a cancelled read retried";
    EXPECT_NE(task.status(), TaskStatus::Completed);
    EXPECT_EQ(outcome.total(), 1);
    if (GetParam() > 0){
        std::lock_guard<std::mutex> lock(outcome.mutex);
        EXPECT_TRUE(AssetIOService::isCancellation(outcome.error)) << outcome.error;
    }
    if (const double slack = testsupport::perfSlack(); slack > 0.0){
        EXPECT_LE(ms, 50.0 * slack);
    }
}

TEST_P(AssetIO, ReadFileInACancelledJobStopsRetrying){
    // the synchronous read of a job whose CancelToken is cancelled while the file is missing
    // (the shape of a terrain world's overview job when its world goes)
    const std::string path = dir.file("tile.jtile");
    CancelToken token;
    std::atomic<int> retries{0};
    AssetIORetryClock clock([&](const std::string& attempted){
        if (attempted != path)
            return;
        retries++;
        token.cancel();
    });
    SubmitOptions options{Lane::Background, GateClass::Default, "read-in-job"};
    options.cancel = &token;
    const auto start = std::chrono::steady_clock::now();
    Task<std::string> task = system->submit([path]{
        std::vector<uint8_t> bytes;
        std::string error;
        AssetIOService::readFile(path, 0, 0, bytes, error);
        return error;
    }, options);
    finish(task);
    const double ms = testsupport::elapsedMs(start);
    std::printf("[ budget   ] cancelled job reading a missing file: %.1f ms\n", ms);
    EXPECT_EQ(retries.load(), 1) << "a cancelled job's read retried";
    ASSERT_EQ(task.status(), TaskStatus::Completed);
    EXPECT_TRUE(AssetIOService::isCancellation(task.get())) << task.get();
    if (const double slack = testsupport::perfSlack(); slack > 0.0){
        EXPECT_LE(ms, 50.0 * slack);
    }
}

TEST_P(AssetIO, ReadFileInAnUncancelledJobKeepsTheWindow){
    const std::string path = dir.file("absent.jtile");
    CancelToken token;
    std::atomic<int> retries{0};
    AssetIORetryClock clock([&](const std::string& attempted){
        if (attempted == path)
            retries++;
    });
    SubmitOptions options{Lane::Background, GateClass::Default, "read-in-job"};
    options.cancel = &token;
    Task<void> task = system->submit([path]{
        std::vector<uint8_t> bytes;
        std::string error;
        EXPECT_FALSE(AssetIOService::readFile(path, 0, 0, bytes, error));
        EXPECT_FALSE(AssetIOService::isCancellation(error)) << error;
    }, options);
    finish(task);
    ASSERT_EQ(task.status(), TaskStatus::Completed);
    EXPECT_EQ(clock.elapsed.load(), 200) << "an uncancelled read gets the whole window";
    EXPECT_GE(retries.load(), 2);
}

TEST_P(AssetIO, EmptyFileIsRetriedThenFails){
    AssetIOService::ReadRequest request;
    request.path = dir.write("empty.txt", "");
    AssetIORetryClock clock;
    Task<int> task = service->submitRead(request, [](std::vector<uint8_t>&&){ return 1; });
    finish(task);
    EXPECT_EQ(task.status(), TaskStatus::Failed);
    EXPECT_EQ(clock.elapsed.load(), 200) << "an empty file gets the retry window first";
}

TEST_P(AssetIO, ReadsResourcePack){
    AssetIOService::ReadRequest request;
    request.path = testsupport::testPackPath();   // packed only: no such file on disk
    ASSERT_FALSE(fs::exists(fs::current_path() / testsupport::testPackPath()));
    Task<std::string> task = service->submitRead(request, [](std::vector<uint8_t>&& bytes){ return assetIOServiceAsString(bytes); });
    finish(task);
    EXPECT_EQ(task.get(), testsupport::testPackContent());
}

TEST_P(AssetIO, SubmitAfterStopFailsInline){
    service->stop();
    AssetIOService::ReadRequest request;
    request.path = dir.write("after.txt", "x");
    Outcome outcome;
    outcome.attach(request);
    Task<int> task = service->submitRead(request, [](std::vector<uint8_t>&&){ return 1; });
    EXPECT_EQ(outcome.failed.load(), 1) << "fails on the calling thread";
    finish(task);
    EXPECT_NE(task.status(), TaskStatus::Completed);
}

// ---- with reader threads only

class AssetIOReaders : public ::testing::Test {
protected:
    void SetUp() override{
        Config config = testsupport::configFor(4);
        config.reserveForFrame = 2;
        system = std::make_unique<JobSystem>(config);
        service = std::make_unique<AssetIOService>(system.get());
    }
    void TearDown() override{
        service->stop();
        service.reset();
        system.reset();
    }
    std::unique_ptr<JobSystem> system;
    std::unique_ptr<AssetIOService> service;
    TempDir dir;

    // Waiting on a read directly can claim it on this thread, bypassing priority and the gate.
    bool readersDone(DepList reads, double timeoutMs){
        jobs::Event finished;
        SubmitOptions options;
        options.deps = DepPolicy::Always;
        system->submit([&]{ finished.set(); }, options, reads);
        if (finished.waitFor(timeoutMs)) return true;
        // Don't leave a callback holding a reference to a failed test's locals.
        service->stop();
        system->shutdown();
        return false;
    }
};

TEST_F(AssetIOReaders, HigherPriorityReadsClaimedFirstUnderSaturatedQueue){
    // queue everything before a reader exists, then start one reader on a 1-slot gate
    system->getGate().setMaxOverride(1);
    std::mutex mutex;
    std::vector<int> order;
    std::vector<TaskRef> tasks;
    service->start(1);
    // the reader claims while the gate admits: hold the slot so the queue fills first
    ASSERT_TRUE(system->getGate().tryAcquire(GateClass::Default));
    const IOPriority priorities[] = {IOPriority::Low, IOPriority::Normal, IOPriority::Critical, IOPriority::High};
    for (int i = 0; i < 8; i++){
        AssetIOService::ReadRequest request;
        request.path = dir.write("p" + std::to_string(i) + ".txt", "x");
        request.priority = priorities[i % 4];
        const int level = (int)request.priority;
        tasks.push_back(service->submitRead(request, [&, level](std::vector<uint8_t>&&){
            std::lock_guard<std::mutex> lock(mutex);
            order.push_back(level);
        }));
    }
    EXPECT_EQ(service->stats().queuedByPriority[(size_t)IOPriority::Critical], 2u);
    system->getGate().release(GateClass::Default);
    ASSERT_TRUE(readersDone(tasks, 10000.0));
    ASSERT_EQ(order.size(), 8u);
    EXPECT_TRUE(std::is_sorted(order.begin(), order.end(), std::greater<int>())) << "highest priority first";
}

TEST_F(AssetIOReaders, StopFailsQueuedReadsAndJoinsThreads){
    service->start(1);
    system->getGate().setMaxOverride(1);
    ASSERT_TRUE(system->getGate().tryAcquire(GateClass::Default));
    Outcome outcomes[5];
    std::vector<Task<int>> tasks;
    for (int i = 0; i < 5; i++){
        AssetIOService::ReadRequest request;
        request.path = dir.write("s" + std::to_string(i), "x");
        outcomes[i].attach(request);
        tasks.push_back(service->submitRead(request, [](std::vector<uint8_t>&&){ return 1; }));
    }
    service->stop();
    system->getGate().release(GateClass::Default);
    for (int i = 0; i < 5; i++){
        EXPECT_EQ(outcomes[i].failed.load(), 1);
        EXPECT_EQ(outcomes[i].submitted.load(), 0);
        EXPECT_EQ(tasks[(size_t)i].status(), TaskStatus::Cancelled);
    }
    EXPECT_EQ(service->stats().readers, 0);
}

TEST_F(AssetIOReaders, CancelRemovesQueuedReadByFlagIdentity){
    service->start(1);
    system->getGate().setMaxOverride(1);
    ASSERT_TRUE(system->getGate().tryAcquire(GateClass::Default));
    const std::string path = dir.write("shared.txt", "x");
    AssetIOService::ReadRequest older;
    older.path = path;
    Outcome olderOutcome;
    olderOutcome.attach(older);
    AssetIOService::ReadRequest newer;
    newer.path = path;   // a fresh token: another load generation
    Outcome newerOutcome;
    newerOutcome.attach(newer);
    const CancelToken olderFlag = older.cancel;
    Task<int> olderTask = service->submitRead(older, [](std::vector<uint8_t>&&){ return 1; });
    Task<int> newerTask = service->submitRead(newer, [](std::vector<uint8_t>&&){ return 2; });
    EXPECT_EQ(service->cancel(path, olderFlag), 1u);
    EXPECT_EQ(olderTask.status(), TaskStatus::Cancelled);
    EXPECT_EQ(olderOutcome.failed.load(), 1);
    system->getGate().release(GateClass::Default);
    ASSERT_TRUE(readersDone({newerTask}, 10000.0));
    EXPECT_EQ(newerTask.get(), 2) << "the newer generation was not withdrawn";
    EXPECT_EQ(newerOutcome.submitted.load(), 1);
}

TEST_F(AssetIOReaders, CancelledClaimedReadIsDiscardedBeforeDecode){
    service->start(1);
    AssetIOService::ReadRequest request;
    request.path = dir.file("claimed.bin");
    Outcome outcome;
    outcome.attach(request);
    CancelToken token = request.cancel;
    std::atomic<bool> decoded{false};
    // Cancel a claimed read after the retry's cancellation check. The next open
    // succeeds, so only the check between successful read and decode can discard it.
    AssetIORetryClock clock({}, [&]{
        dir.write("claimed.bin", "data");
        token.cancel();
    });
    Task<int> task = service->submitRead(request, [&](std::vector<uint8_t>&&){ decoded = true; return 1; });
    task.wait();
    EXPECT_GT(clock.elapsed.load(), 0);
    EXPECT_EQ(task.status(), TaskStatus::Cancelled);
    EXPECT_FALSE(decoded.load());
    EXPECT_EQ(outcome.failed.load(), 1);
    EXPECT_EQ(outcome.total(), 1);
}

TEST_F(AssetIOReaders, CancelRacingAReaderClaimStillFinishes){
    // A cancel that lands between the reader's liveness check and its claim of the slot leaves
    // the reader a slot to give back; the wait for the cancel sweeps across the reader's wake-up
    // so that some rounds land there. A hang here is the reader stuck on its own mutex.
    service->start(2);
    const std::string path = dir.write("race.txt", "x");
    testsupport::runWithWatchdog(30.0, "CancelRacingAReaderClaimStillFinishes", [&]{
        for (int round = 0; round < 400; round++){
            AssetIOService::ReadRequest request;
            request.path = path;
            Task<int> task = service->submitRead(request, [](std::vector<uint8_t>&&){ return 1; });
            testsupport::spinFor((double)(round % 64) * 5.0);
            task.cancel();
            task.wait(); // cancellation has claimed it, or it was already running
            ASSERT_TRUE(task.isReady());
        }
        service->stop();
    });
    EXPECT_EQ(system->getGate().taken(), 0) << "every slot came back";
}

TEST_F(AssetIOReaders, AWaitRunsAQueuedReadItself){
    // the gate is full (the waiter may hold the slot itself): the wait reads and decodes inline
    service->start(1);
    system->getGate().setMaxOverride(1);
    ASSERT_TRUE(system->getGate().tryAcquire(GateClass::Default));
    AssetIOService::ReadRequest request;
    request.path = dir.write("wait.txt", "waited");
    Task<std::string> task = service->submitRead(request, [](std::vector<uint8_t>&& bytes){ return assetIOServiceAsString(bytes); });
    // no reader can claim it (no free slot): only the waiter's own read completes it
    testsupport::runWithWatchdog(10.0, "AWaitRunsAQueuedReadItself", [&]{
        EXPECT_EQ(task.get(), "waited");
    });
    system->getGate().release(GateClass::Default);
}

TEST_F(AssetIOReaders, ACancelledWaiterRunningAnotherLoadsReadLetsItFinish){
    // a job of another load waits on this read and runs it inline (no slot: no reader claims
    // it), then its own load is cancelled while this file is still missing: the read is this
    // load's, which nobody cancelled, so it keeps its window and finishes with the file
    service->start(1);
    system->getGate().setMaxOverride(1);
    ASSERT_TRUE(system->getGate().tryAcquire(GateClass::Default));
    const std::string path = dir.file("late.txt");
    CancelToken waiterLoad;
    std::atomic<int> retries{0};
    AssetIORetryClock clock([&](const std::string& attempted){
        if (attempted != path || retries++ > 0)
            return;
        waiterLoad.cancel();
        dir.write("late.tmp", "arrived");
        fs::rename(dir.file("late.tmp"), path);
    });
    AssetIOService::ReadRequest request;
    request.path = path;
    Outcome outcome;
    outcome.attach(request);
    Task<std::string> read = service->submitRead(request, [](std::vector<uint8_t>&& bytes){ return assetIOServiceAsString(bytes); });
    SubmitOptions options{Lane::Normal, GateClass::Default, "cancelled-waiter"};
    options.cancel = &waiterLoad;
    Task<std::string> waiter = system->submit([read]{ return read.get(); }, options);
    testsupport::runWithWatchdog(10.0, "ACancelledWaiterRunningAnotherLoadsReadLetsItFinish", [&]{ waiter.wait(); });
    system->getGate().release(GateClass::Default);
    EXPECT_GE(retries.load(), 1) << "the read never met the missing file";
    ASSERT_EQ(read.status(), TaskStatus::Completed) << outcome.error;
    EXPECT_EQ(read.get(), "arrived");
    ASSERT_EQ(waiter.status(), TaskStatus::Completed);
    EXPECT_EQ(waiter.get(), "arrived");
}

TEST_F(AssetIOReaders, DecodeHoldsAGateSlot){
    service->start(2);
    system->getGate().setMaxOverride(2);
    std::atomic<int> running{0};
    std::atomic<int> maximum{0};
    jobs::Event occupied, release;
    std::vector<TaskRef> tasks;
    for (int i = 0; i < 20; i++){
        AssetIOService::ReadRequest request;
        request.path = dir.write("g" + std::to_string(i), "x");
        tasks.push_back(service->submitRead(request, [&](std::vector<uint8_t>&&){
            const int now = ++running;
            int seen = maximum.load();
            while (now > seen && !maximum.compare_exchange_weak(seen, now)){
            }
            if (now == 2) occupied.set();
            release.wait();
            running--;
        }));
        if (i == 1){
            EXPECT_TRUE(occupied.waitFor(20000.0));
            // No other reads exist yet. Both slots must belong to these decodes.
            EXPECT_EQ(system->getGate().taken(), 2);
        }
    }
    release.set();
    ASSERT_TRUE(readersDone(tasks, 20000.0));
    for (const auto& task : tasks) EXPECT_EQ(task.status(), TaskStatus::Completed);
    EXPECT_LE(maximum.load(), 2);
    EXPECT_EQ(system->getGate().taken(), 0) << "every slot came back";
}

}  // namespace AssetIOServiceTest_cpp
