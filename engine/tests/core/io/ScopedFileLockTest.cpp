// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// io::ScopedFileLock (docs/specs/S03-data-safety.md R10, R11, AC5)

#include "io/ScopedFileLock.h"
#include "jobs/Primitives.h"
#include "support/TestTempDir.h"

#include <gtest/gtest.h>

#include <fstream>
#include <memory>
#include <string>
#include <thread>

#if !defined(_WIN32)
    #include <csignal>
    #include <sys/stat.h>
    #include <sys/wait.h>
    #include <unistd.h>
#endif

namespace ScopedFileLockTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using jasperengine::test::TestTempDir;

TEST(ScopedFileLock, ExclusiveExcludesUntilReleased){
    TestTempDir dir("lock");
    const fs::path lockFile = dir / "user/editor.lock";
    {
        io::ScopedFileLock first(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
        ASSERT_TRUE(first.isLocked()) << first.failureReason();
        EXPECT_TRUE(first.failureReason().empty());

        io::ScopedFileLock second(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
        EXPECT_FALSE(second.isLocked());
        EXPECT_EQ(second.getStatus(), io::ScopedFileLock::Status::Busy);
        EXPECT_NE(second.failureReason().find("could not lock"), std::string::npos);
    }
    io::ScopedFileLock again(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    EXPECT_TRUE(again.isLocked()) << again.failureReason();
    again.release();
    EXPECT_FALSE(again.isLocked());
    io::ScopedFileLock afterRelease(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    EXPECT_TRUE(afterRelease.isLocked());
}

TEST(ScopedFileLock, SharedLocksCoexist){
    TestTempDir dir("lock");
    const fs::path lockFile = dir / "pin.lock";
    io::ScopedFileLock a(lockFile, io::ScopedFileLock::Mode::Shared, false);
    io::ScopedFileLock b(lockFile, io::ScopedFileLock::Mode::Shared, false);
    EXPECT_TRUE(a.isLocked());
    EXPECT_TRUE(b.isLocked());
    io::ScopedFileLock exclusive(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    EXPECT_EQ(exclusive.getStatus(), io::ScopedFileLock::Status::Busy);
}

TEST(ScopedFileLock, OwnerInfoReadableWhileLocked){
    TestTempDir dir("lock");
    const fs::path lockFile = dir / "editor.lock";
    io::ScopedFileLock lock(lockFile);
    ASSERT_TRUE(lock.isLocked());
    ASSERT_TRUE(lock.writeOwnerInfo("{\"pid\": 1, \"host\": \"a long host name\"}"));
    ASSERT_TRUE(lock.writeOwnerInfo("{\"pid\": 2}"));
    EXPECT_EQ(io::ScopedFileLock::readOwnerInfo(lockFile), "{\"pid\": 2}");
}

// #594: an owner that ends cleanly leaves no lock file; the next owner makes a new one
TEST(ScopedFileLock, ReleaseAndRemoveDeletesItsFile){
    TestTempDir dir("lock");
    const fs::path lockFile = dir / "user/editor.lock";
    io::ScopedFileLock lock(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    ASSERT_TRUE(lock.isLocked()) << lock.failureReason();
    ASSERT_TRUE(lock.writeOwnerInfo("{\"pid\": 1}"));
    lock.releaseAndRemove();
    EXPECT_FALSE(lock.isLocked());
    EXPECT_FALSE(fs::exists(lockFile));
    io::ScopedFileLock next(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    EXPECT_TRUE(next.isLocked()) << next.failureReason();
    EXPECT_TRUE(fs::exists(lockFile));
}

#if !defined(_WIN32)
// A file the path no longer names is not this lock's to delete: the new owner's file stays
TEST(ScopedFileLock, ReleaseAndRemoveLeavesAnotherOwnersFile){
    TestTempDir dir("lock");
    const fs::path lockFile = dir / "editor.lock";
    io::ScopedFileLock first(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    ASSERT_TRUE(first.isLocked());
    fs::remove(lockFile);
    io::ScopedFileLock second(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    ASSERT_TRUE(second.isLocked()) << second.failureReason();
    first.releaseAndRemove();
    EXPECT_TRUE(fs::exists(lockFile)) << "the other owner's lock file was deleted";
    io::ScopedFileLock third(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    EXPECT_EQ(third.getStatus(), io::ScopedFileLock::Status::Busy);
}
#endif

#if defined(__linux__)
// A waiter that opened the file before its owner deleted it (releaseAndRemove) must not end up
// holding a lock on a file no path names while a third process locks the new one: it takes the
// lock again on the file the path names. Linux: /proc/locks shows when the waiter is blocked.
TEST(ScopedFileLock, AWaiterOnADeletedFileLocksTheNewOne){
    TestTempDir dir("lock");
    const fs::path lockFile = dir / "editor.lock";
    auto owner = std::make_unique<io::ScopedFileLock>(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    ASSERT_TRUE(owner->isLocked());
    struct stat info{};
    ASSERT_EQ(::stat(lockFile.c_str(), &info), 0);
    const std::string inode = ":" + std::to_string((unsigned long long)info.st_ino) + " ";

    std::unique_ptr<io::ScopedFileLock> waiter;
    jobs::Event starting, finished;
    std::thread waiting([&]() {
        starting.set();
        waiter = std::make_unique<io::ScopedFileLock>(lockFile, io::ScopedFileLock::Mode::Exclusive, true);
        finished.set();
    });
    starting.wait();
    // A file-open notification alone can miss LOCK_NB. Check the contended
    // syscall on the old inode. A waiter that returns early wakes us directly.
    bool blocked = false;
    for (int i = 0; i < 2000 && !blocked; i++){
        std::ifstream locks("/proc/locks");
        for (std::string line; std::getline(locks, line);){
            if (line.find("-> FLOCK") != std::string::npos && line.find(inode) != std::string::npos) blocked = true;
        }
        if (!blocked && finished.waitFor(5.0)) break;
    }
    if (!blocked){
        owner.reset();
        waiting.join();
        FAIL() << "the waiter never blocked on the lock";
    }
    owner->releaseAndRemove();
    waiting.join();
    ASSERT_TRUE(waiter && waiter->isLocked()) << (waiter ? waiter->failureReason() : std::string());
    EXPECT_TRUE(fs::exists(lockFile)) << "the waiter holds a lock on a deleted file";
    io::ScopedFileLock third(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    EXPECT_EQ(third.getStatus(), io::ScopedFileLock::Status::Busy) << "two owners of one lock";
}
#endif

#if !defined(_WIN32)
// AC5: a child process holds the lock; the parent sees it busy with the owner's text, then
// takes it once the child is killed (the system releases a dead owner's lock)
TEST(ScopedFileLock, CrossProcess){
    TestTempDir dir("lock");
    const fs::path lockFile = dir / ".jasperengine/user/editor.lock";
    int ready[2];
    ASSERT_EQ(::pipe(ready), 0);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0){
        ::close(ready[0]);
        io::ScopedFileLock lock(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
        const bool ok = lock.isLocked() && lock.writeOwnerInfo("{\"pid\": " + std::to_string(::getpid()) + "}");
        const char status = ok ? '1' : '0';
        if (::write(ready[1], &status, 1) != 1)
            ::_exit(2);
        for (;;)
            ::pause();
    }
    ::close(ready[1]);
    char status = 0;
    ASSERT_EQ(::read(ready[0], &status, 1), 1);
    ::close(ready[0]);
    ASSERT_EQ(status, '1');

    {
        io::ScopedFileLock attempt(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
        EXPECT_FALSE(attempt.isLocked());
        EXPECT_EQ(attempt.getStatus(), io::ScopedFileLock::Status::Busy);
        EXPECT_EQ(io::ScopedFileLock::readOwnerInfo(lockFile), "{\"pid\": " + std::to_string(child) + "}");
    }

    ::kill(child, SIGKILL);
    int childStatus = 0;
    ::waitpid(child, &childStatus, 0);

    io::ScopedFileLock after(lockFile, io::ScopedFileLock::Mode::Exclusive, false);
    EXPECT_TRUE(after.isLocked()) << after.failureReason();
}
#endif

}  // namespace ScopedFileLockTest_cpp
