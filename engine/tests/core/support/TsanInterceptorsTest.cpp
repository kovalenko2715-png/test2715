// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The glibc calls GCC 11's ThreadSanitizer does not intercept (engine/cmake/TsanInterceptors.c,
// docs/testing.md "Sanitizers"). Without the shim the runtime misses the unlock inside a
// condition_variable::wait_for and the lock of a timed_mutex::try_lock_for, and never unwinds its
// shadow stack on a longjmp: these tests end the binary with a TSan report (double lock, unlock of
// an unlocked mutex) or a SEGV inside TSan. In other builds they pass as plain checks.

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <csetjmp>
#include <mutex>
#include <thread>

namespace TsanInterceptorsTest_cpp {

// The notifier can only take the mutex once the waiter is inside wait_for, which released it
TEST(TsanInterceptors, ConditionWaitForReleasesTheMutexInside){
    std::mutex mutex;
    std::condition_variable changed;
    bool ready = false;
    std::unique_lock<std::mutex> lock(mutex);
    std::thread notifier([&]{
        {
            std::lock_guard<std::mutex> inside(mutex);
            ready = true;
        }
        changed.notify_all();
    });
    const bool woke = changed.wait_for(lock, std::chrono::seconds(30), [&]{ return ready; });
    lock.unlock();
    notifier.join();
    EXPECT_TRUE(woke);
}

// A lock taken with a deadline is held until its unlock, and another thread takes it after
TEST(TsanInterceptors, TimedMutexTryLockForHoldsTheLock){
    std::timed_mutex mutex;
    ASSERT_TRUE(mutex.try_lock_for(std::chrono::seconds(30)));
    mutex.unlock();
    bool taken = false;
    std::thread other([&]{
        taken = mutex.try_lock_for(std::chrono::seconds(30));
        if (taken) mutex.unlock();
    });
    other.join();
    EXPECT_TRUE(taken);
}

namespace {
    std::jmp_buf jumpBack;

    void jumpFrom(int levels);
    // called through a volatile pointer: never inlined, so each level is a frame TSan tracks
    void (*volatile jumpNext)(int) = jumpFrom;

    void jumpFrom(int levels){
        if (levels == 0) std::longjmp(jumpBack, 1);
        jumpNext(levels - 1);
    }

    // setjmp in a frame of its own with no locals: the caller's loop counter is not in the frame longjmp
    // returns to, which GCC warns it may clobber (-Wclobbered)
    void jumpOnce(){
        if (setjmp(jumpBack) == 0) jumpFrom(3);
    }
}

// Each jump leaves four frames TSan's shadow stack did not unwind: 100,000 of them ran past its end,
// as Lua's errors and coroutine yields (longjmp) did
TEST(TsanInterceptors, LongjmpOutOfNestedCallsUnwinds){
    volatile int jumps = 0;
    for (int i = 0; i < 100000; i++) {
        jumpOnce();
        jumps = jumps + 1;
    }
    EXPECT_EQ(jumps, 100000);
}

}  // namespace TsanInterceptorsTest_cpp
