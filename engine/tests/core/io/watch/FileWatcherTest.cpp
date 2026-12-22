// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The watcher end to end on a real temp folder, for the native backend and the polling one
// (S05 AC1, AC2, AC4, AC5): what comes out of FileWatchService for each kind of edit.

#include "FileWatchService.h"
#include "ProjectFileIndex.h"
#include "WatchTestSupport.h"
#include "backends/Backends.h"
#include "jobs/detail/TimedWait.h"
#include "support/AsyncReceipts.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#if defined(JASPERENGINE_WATCH_FSEVENTS)
#include <sys/qos.h>
#endif

namespace FileWatcherTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace fs = std::filesystem;

namespace {

    using fileWatcherMs = std::chrono::milliseconds;

    // The polling backend runs at 250 ms in these tests (the shortest interval allowed)
    constexpr fileWatcherMs POLL_INTERVAL{250};

    class FileWatcherTests : public ::testing::TestWithParam<WatchBackendKind> {
    protected:
        WatchTempDir dir;
        std::mutex mutex;
        std::condition_variable changesReady;
        std::vector<FileChange> changes;
        FileWatchService service;
        FileWatchSubscription subscription;
        std::shared_ptr<WatchReceipt> receipt;

        void SetUp() override {
            // no System in this binary: the warnings are the test's
            service.setWarningHandler([](const std::string&) {});
            if (GetParam() == WatchBackendKind::Native && !FileWatcher::hasNative()) GTEST_SKIP() << "no native backend here";
        }

        void startWatching(bool directories = false, const fs::path& lateRemoval = {}) {
            receipt = watchHooks().next = std::make_shared<WatchReceipt>();
            receipt->lateRemoval = lateRemoval;
            ASSERT_TRUE(service.start(dir.path, GetParam(), POLL_INTERVAL));
            WatchFilter filter;
            filter.directories = directories;
            subscription = service.subscribe(filter, [this](std::span<const FileChange> batch) {
                std::lock_guard<std::mutex> lock(mutex);
                changes.insert(changes.end(), batch.begin(), batch.end());
                changesReady.notify_all();
            }, DeliverOn::Worker);
            // the index is built and every backend armed (a polling one has its baseline) before the first edit
            ASSERT_TRUE(receipt->indexed.waitFor(timeLimit(5000.0)));
            ASSERT_TRUE(service.stats().indexReady);
        }

        // within 1 s (native) or interval + 1 s (polling) (AC1)
        fileWatcherMs limit() const { return timeLimit(GetParam() == WatchBackendKind::Native ? fileWatcherMs(1000) : POLL_INTERVAL + fileWatcherMs(1000)); }

        std::vector<FileChange> take() {
            std::lock_guard<std::mutex> lock(mutex);
            std::vector<FileChange> out;
            out.swap(changes);
            return out;
        }
        // Wait for the backend's own notification, then drain its receipt to include duplicates.
        std::vector<FileChange> collect(size_t expected) {
            std::unique_lock<std::mutex> lock(mutex);
            EXPECT_TRUE(jobs::detail::timedWait(changesReady, lock, limit(), [&]() { return changes.size() >= expected; }));
            lock.unlock();
            EXPECT_TRUE(service.flush(limit()));
            return take();
        }
        static size_t countKind(const std::vector<FileChange>& list, FileChangeKind kind, bool directory) {
            return static_cast<size_t>(std::count_if(list.begin(), list.end(), [&](const FileChange& c) {
                return c.kind == kind && c.directory == directory;
            }));
        }
        // The file names only: the temp folder's name is "je-watch-" and a random 64-bit number,
        // which holds "4913" (vim's probe file) about one time in 600
        static bool names(const std::vector<FileChange>& list, const std::string& text) {
            return std::any_of(list.begin(), list.end(), [&](const FileChange& c) {
                return c.path.filename().generic_string().find(text) != std::string::npos ||
                       c.oldPath.filename().generic_string().find(text) != std::string::npos;
            });
        }
    };

    std::string fileWatcherDescribe(const std::vector<FileChange>& list) {
        std::string out;
        for (const FileChange& c : list) {
            out += std::string(fileChangeKindName(c.kind)) + " " + c.path.generic_string();
            if (c.kind == FileChangeKind::Moved) out += " < " + c.oldPath.generic_string();
            out += "\n";
        }
        return out;
    }

}

TEST_P(FileWatcherTests, CreateModifyDeleteRename) {
    startWatching();
    const fs::path file = dir.path / "assets" / "a.png";
    fs::create_directories(file.parent_path());
    ASSERT_TRUE(service.flush(timeLimit(fileWatcherMs(5000))));
    take();

    writeText(file, "one");
    std::vector<FileChange> got = collect(1);
    ASSERT_EQ(got.size(), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(got[0].kind, FileChangeKind::Added);
    EXPECT_EQ(got[0].path, file);

    // (another size, so the stamp differs even on a coarse clock)
    writeText(file, "two, longer");
    got = collect(1);
    ASSERT_EQ(got.size(), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(got[0].kind, FileChangeKind::Modified);
    EXPECT_EQ(got[0].path, file);
    EXPECT_EQ(got[0].size, 11u);

    const fs::path renamed = dir.path / "assets" / "b.png";
    fs::rename(file, renamed);
    got = collect(1);
    ASSERT_EQ(got.size(), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(got[0].kind, FileChangeKind::Moved);
    EXPECT_EQ(got[0].path, renamed);
    EXPECT_EQ(got[0].oldPath, file);

    fs::remove(renamed);
    got = collect(1);
    ASSERT_EQ(got.size(), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(got[0].kind, FileChangeKind::Removed);
    EXPECT_EQ(got[0].path, renamed);
}

TEST_P(FileWatcherTests, SafeSaveTempRename) {
    const fs::path target = dir.path / "tex.png";
    writeText(target, "original");
    startWatching();

    const fs::path temp = dir.path / "tex.png.tmp";
    writeText(temp, "replacement bytes");
    fs::rename(temp, target);
    const std::vector<FileChange> got = collect(1);
    ASSERT_EQ(got.size(), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(got[0].kind, FileChangeKind::Modified);
    EXPECT_EQ(got[0].path, target);
    EXPECT_FALSE(names(got, ".tmp"));
}

TEST_P(FileWatcherTests, SafeSaveVimBackup) {
    const fs::path target = dir.path / "player.lua";
    writeText(target, "return {}");
    startWatching();

    const fs::path backup = dir.path / "player.lua~";
    fs::rename(target, backup);
    writeText(dir.path / "4913", "");
    fs::remove(dir.path / "4913");
    writeText(target, "return { speed = 2 }");
    fs::remove(backup);
    const std::vector<FileChange> got = collect(1);
    ASSERT_EQ(got.size(), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(got[0].kind, FileChangeKind::Modified);
    EXPECT_EQ(got[0].path, target);
    EXPECT_FALSE(names(got, "~"));
    EXPECT_FALSE(names(got, "4913"));
}

TEST_P(FileWatcherTests, TruncateWrite) {
    const fs::path target = dir.path / "ui.css";
    writeText(target, "body {}");
    startWatching();

    {
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out.flush();
        out << "body { color: red; }";
    }
    const std::vector<FileChange> got = collect(1);
    ASSERT_EQ(got.size(), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(got[0].kind, FileChangeKind::Modified);
    EXPECT_EQ(got[0].size, 20u);
}

TEST_P(FileWatcherTests, DeleteRecreate) {
    const fs::path target = dir.path / "hero.png";
    writeText(target, "v1");
    startWatching();

    fs::remove(target);
    writeText(target, "v2 bytes");
    const std::vector<FileChange> got = collect(1);
    ASSERT_EQ(got.size(), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(got[0].kind, FileChangeKind::Modified);
    EXPECT_EQ(got[0].path, target);
}

TEST_P(FileWatcherTests, DirectoryMoveExpands) {
    const fs::path folder = dir.path / "textures";
    for (int i = 0; i < 50; i++) writeText(folder / ("t" + std::to_string(i) + ".png"), "x" + std::to_string(i));
    startWatching(true);

    const fs::path moved = dir.path / "art" ;
    fs::create_directories(moved);
    // the new folder is known before the move (a loaded host's poll may take longer than 400 ms)
    const std::vector<FileChange> made = collect(1);
    ASSERT_TRUE(names(made, "art")) << fileWatcherDescribe(made);
    fs::rename(folder, moved / "textures");
    const std::vector<FileChange> got = collect(51);
    EXPECT_EQ(countKind(got, FileChangeKind::Moved, true), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(countKind(got, FileChangeKind::Moved, false), 50u) << fileWatcherDescribe(got);
    EXPECT_EQ(got.size(), 51u) << fileWatcherDescribe(got);
}

TEST_P(FileWatcherTests, NewDirPopulatedBeforeWatch) {
    startWatching();
    // the files land before a watch on the new folder can exist
    const fs::path folder = dir.path / "fresh";
    fs::create_directories(folder);
    for (int i = 0; i < 20; i++) writeText(folder / ("f" + std::to_string(i) + ".lua"), "return " + std::to_string(i));
    const std::vector<FileChange> got = collect(20);
    EXPECT_EQ(countKind(got, FileChangeKind::Added, false), 20u) << fileWatcherDescribe(got);
    EXPECT_EQ(got.size(), 20u) << fileWatcherDescribe(got);
}

TEST_P(FileWatcherTests, OverflowEmitsRescan) {
    startWatching(true);
    // 5,000 writes whose events are lost (the backend drops them, as an overflow would)
    service.setSuppressDeliveryForTesting(true);
    for (int i = 0; i < 5000; i++) writeText(dir.path / ("bulk" + std::to_string(i / 500)) / ("f" + std::to_string(i) + ".txt"), std::to_string(i));
    service.flush(fileWatcherMs(2000));
    service.injectOverflowForTesting();
    service.setSuppressDeliveryForTesting(false);
    {
        std::unique_lock<std::mutex> lock(mutex);
        ASSERT_TRUE(jobs::detail::timedWait(changesReady, lock, fileWatcherMs(5000), [&]() {
            return std::any_of(changes.begin(), changes.end(), [](const FileChange& c) { return c.kind == FileChangeKind::Rescan; });
        }));
    }
    EXPECT_GE(service.stats().overflows, 1u);
    // the rescan turned the lost writes into ordinary changes, and the index is the disk
    EXPECT_TRUE(service.indexMatchesDiskForTesting());
    ASSERT_TRUE(service.flush(timeLimit(fileWatcherMs(5000))));
    const std::vector<FileChange> got = take();
    EXPECT_EQ(countKind(got, FileChangeKind::Added, false), 5000u);
}

TEST_P(FileWatcherTests, ExcludedFoldersCostNothing) {
    // (the folder holding a deeper build/ is there before: its own arrival is no exclusion's)
    fs::create_directories(dir.path / "assets" / "level");
    startWatching(true);
    const size_t watchesBefore = service.stats().watches;
    for (const char* name : {".git", "build", "node_modules", ".jasperengine", ".trash", ".Trash-1000", ".Trashes"}) {
        writeText(dir.path / name / "deep" / "x.png", "ignored");
    }
    writeText(dir.path / "assets" / "level" / "build" / "x.png", "ignored at any depth");
    ASSERT_TRUE(service.flush(timeLimit(fileWatcherMs(5000))));
    const std::vector<FileChange> got = take();
    EXPECT_TRUE(got.empty()) << fileWatcherDescribe(got);
    // no watch was added under them (inotify: one per folder)
    EXPECT_EQ(service.stats().watches, watchesBefore);
}

// A folder a user names Trash is an asset folder like any other (owner decision 2026-12-05): the
// desktop's and the editor's trash are hidden names, left out above. So are Build and Node_Modules
// (owner decision 2026-12-06: build and node_modules only as written, the rule every editor walk
// uses). One there before the watch starts (its watch added with the tree's) and ones made after
// are both seen, at any depth and case (each in its own parent: macOS and Windows folder names
// ignore case)
TEST_P(FileWatcherTests, FoldersNamedTrashAreWatched) {
    const fs::path before = dir.path / "assets" / "Props" / "Trash" / "Bottle.png";
    writeText(before, "old");
    startWatching();

    const std::vector<fs::path> added = {dir.path / "Trash" / "a.png", dir.path / "assets" / "trash" / "deep" / "b.png",
                                         dir.path / "levels" / "TRASH" / "c.png", dir.path / "Build" / "d.png",
                                         dir.path / "assets" / "BUILD" / "e.png", dir.path / "tools" / "Node_Modules" / "f.png"};
    for (const fs::path& file : added) writeText(file, "new");
    writeText(before, "written, longer");
    ASSERT_TRUE(service.flush(timeLimit(fileWatcherMs(5000))));
    const std::vector<FileChange> got = take();
    for (const fs::path& file : added) {
        EXPECT_TRUE(std::any_of(got.begin(), got.end(), [&](const FileChange& c) { return c.kind == FileChangeKind::Added && c.path == file; }))
            << file.generic_string() << "\n" << fileWatcherDescribe(got);
    }
    EXPECT_TRUE(std::any_of(got.begin(), got.end(), [&](const FileChange& c) { return c.kind == FileChangeKind::Modified && c.path == before; }))
        << fileWatcherDescribe(got);
}

// The application's own exclusions (the editor's Excluded Folders, docs/specs/excluded-folders.md):
// a folder there before the watch starts gets no watch, and what changes in it is never reported
TEST_P(FileWatcherTests, AnApplicationsExcludedFoldersCostNothing) {
    struct PredicateReset {
        ~PredicateReset() { watch::setExcludedPredicate({}); }
    } predicateReset;
    writeText(dir.path / "docs" / "deep" / "deeper" / "old.png", "old");
    writeText(dir.path / "kept" / "old.png", "old");
    // the same tree watched without it, for the count
    size_t watchesWithout = 0;
    {
        FileWatchService plain;
        plain.setWarningHandler([](const std::string&) {});
        const auto startup = watchHooks().next = std::make_shared<WatchReceipt>();
        ASSERT_TRUE(plain.start(dir.path, GetParam(), POLL_INTERVAL));
        ASSERT_TRUE(startup->indexed.waitFor(timeLimit(5000.0)));
        ASSERT_TRUE(plain.stats().indexReady);
        watchesWithout = plain.stats().watches;
        plain.stop();
    }
    watch::setExcludedPredicate([](const std::string& relative) { return relative == "docs" || relative.rfind("docs/", 0) == 0; });
    EXPECT_TRUE(watch::isExcludedRelative("docs/deep"));
    EXPECT_FALSE(watch::isExcludedRelative("kept"));
    EXPECT_TRUE(watch::isExcludedPath(dir.path, dir.path / "docs" / "a.png"));
    startWatching(true);
    const size_t watches = service.stats().watches;
    EXPECT_LE(watches, watchesWithout);
#if defined(__linux__)
    // inotify: one per folder; docs/, docs/deep/ and docs/deep/deeper/ get none (ReadDirectoryChangesW
    // and FSEvents watch the root alone)
    if (GetParam() == WatchBackendKind::Native) {
        EXPECT_EQ(watches + 3, watchesWithout);
    }
#endif
    writeText(dir.path / "docs" / "deep" / "new.png", "ignored");
    writeText(dir.path / "docs" / "more" / "new.png", "ignored");
    ASSERT_TRUE(service.flush(timeLimit(fileWatcherMs(5000))));
    std::vector<FileChange> got = take();
    EXPECT_TRUE(got.empty()) << fileWatcherDescribe(got);
    EXPECT_EQ(service.stats().watches, watches);
    // the folders beside it are watched as before
    writeText(dir.path / "kept" / "new.png", "seen");
    got = collect(1);
    EXPECT_TRUE(names(got, "new.png")) << fileWatcherDescribe(got);
}

INSTANTIATE_TEST_SUITE_P(Backends, FileWatcherTests, ::testing::Values(WatchBackendKind::Native, WatchBackendKind::Polling),
                         [](const ::testing::TestParamInfo<WatchBackendKind>& info) {
                             return std::string(info.param == WatchBackendKind::Native ? "Native" : "Polling");
                         });

namespace {

    // The polling backend only
    class FileWatcherPolling : public FileWatcherTests {};

    // Parks the polling thread before each pass until let through (watch::setPollingScanHookForTesting)
    struct ScanGate {
        std::mutex mutex;
        std::condition_variable changed;
        int arrived = 0;   // passes that reached the gate
        int allowed = 0;   // passes let through, in arrival order
        bool open = false, expired = false;

        void pass() {
            std::unique_lock<std::mutex> lock(mutex);
            const int ticket = arrived++;
            changed.notify_all();
            if (!jobs::detail::timedWait(changed, lock, timeLimit(fileWatcherMs(5000)), [&]() { return open || ticket < allowed; })) {
                expired = true;
                open = true;
                changed.notify_all();
            }
        }
        bool waitArrived(int count) {
            std::unique_lock<std::mutex> lock(mutex);
            return jobs::detail::timedWait(changed, lock, timeLimit(fileWatcherMs(5000)), [&]() { return expired || arrived >= count; }) && !expired;
        }
        void allow(int count) {
            std::lock_guard<std::mutex> lock(mutex);
            allowed = count;
            changed.notify_all();
        }
        bool release() {
            std::lock_guard<std::mutex> lock(mutex);
            open = true;
            changed.notify_all();
            return !expired;
        }
    };

    // Once the service reports its index ready, an edit (new.lua) is reported by
    // the backend itself. A flush here would force a scan and hide a broken timer.
    void expectChangesReported(const WatchTempDir& dir, FileWatchService& service, WatchBackendKind backend, FileWatchService::State state) {
        const auto startup = watchHooks().next = std::make_shared<WatchReceipt>();
        ASSERT_TRUE(service.start(dir.path, backend, POLL_INTERVAL));
        const fs::path file = dir.path / "new.lua";
        jobs::Event changed;
        FileWatchSubscription subscription = service.subscribe({}, [&](std::span<const FileChange> batch) {
            for (const auto& change : batch) {
                if (change.path == file && change.kind == FileChangeKind::Added) changed.set();
            }
        }, DeliverOn::Worker);
        ASSERT_TRUE(startup->indexed.waitFor(timeLimit(10000.0)));
        ASSERT_TRUE(service.stats().indexReady);
        EXPECT_EQ(service.stats().state, state);
        writeText(file, "return 1");
        EXPECT_TRUE(changed.waitFor(timeLimit(3000.0)));
    }

}

// A save's delete and rewrite straddling a scan that comes late (a slow scan of a big project, a
// preempted poll thread) is still one Modified: the removal waits for the next completed scan,
// not for a time (#37)
TEST_P(FileWatcherPolling, DeleteRecreateAcrossALateScan) {
    const fs::path target = dir.path / "hero.png";
    writeText(target, "v1");
    ASSERT_NO_FATAL_FAILURE(startWatching(false, target));

    auto gate = std::make_shared<ScanGate>();
    struct Unhook {
        std::shared_ptr<ScanGate> gate;
        ~Unhook() {
            gate->release();
            watch::setPollingScanHookForTesting(nullptr);
        }
    } unhook{gate};
    watch::setPollingScanHookForTesting([gate](const fs::path* baseline) {
        if (!baseline) gate->pass();
    });
    ASSERT_TRUE(gate->waitArrived(1));

    // one pass sees the file gone; the next one is parked before it looks
    ASSERT_TRUE(fs::remove(target));
    gate->allow(1);
    ASSERT_TRUE(gate->waitArrived(2));
    // The dispatcher processed the real removal, then crossed the old timer's
    // two intervals plus 100 ms with the next scan still behind the gate.
    ASSERT_TRUE(receipt->aged.waitFor(static_cast<double>(limit().count())));
    EXPECT_TRUE(receipt->heldForScan) << "a timer could release this removal without the next scan";
    EXPECT_TRUE(take().empty()) << "the next scan has not run";
    writeText(target, "v2 bytes");
    ASSERT_TRUE(gate->release()) << "the second scan escaped its gate";

    const std::vector<FileChange> got = collect(1);
    ASSERT_EQ(got.size(), 1u) << fileWatcherDescribe(got);
    EXPECT_EQ(got[0].kind, FileChangeKind::Modified);
    EXPECT_EQ(got[0].path, target);
}

// A baseline taken after indexReady used to swallow the first edit on a slow poll
// thread. Observe readiness at the actual baseline, then make exactly one edit.
TEST_P(FileWatcherPolling, AnEditAfterTheIndexIsReadyIsReported) {
    struct Unhook {
        ~Unhook() { watch::setPollingScanHookForTesting(nullptr); }
    } unhook;
    auto armed = std::make_shared<jobs::Event>();
    watch::setPollingScanHookForTesting([armed, root = dir.path, owner = &service](const fs::path* baseline) {
        if (baseline && *baseline == root && !owner->stats().indexReady) armed->set();
    });
    expectChangesReported(dir, service, GetParam(), FileWatchService::State::Polling);
    EXPECT_TRUE(armed->isSet()) << "the root baseline must finish before indexReady";
}

// The same in a folder linked in from out of the root, which a polling backend of its own watches:
// started once the service reported its index ready, that backend's baseline could come after an edit
// (SeesChangesThroughLinkedFolders/Polling, 1 in 900 under load).
TEST_P(FileWatcherPolling, AnEditInALinkedFolderAfterTheIndexIsReadyIsReported) {
    WatchTempDir elsewhere;
    const fs::path edit = elsewhere.path / "lib" / "a.lua";
    writeText(edit, "return 1");
    std::error_code ec;
    fs::create_directory_symlink(elsewhere.path / "lib", dir.path / "shared", ec);
    if (ec) GTEST_SKIP() << "no symbolic links here";
    struct Unhook {
        ~Unhook() { watch::setPollingScanHookForTesting(nullptr); }
    } unhook;
    auto rootArmed = std::make_shared<jobs::Event>();
    auto linkArmed = std::make_shared<jobs::Event>();
    watch::setPollingScanHookForTesting([rootArmed, linkArmed, root = dir.path, link = edit.parent_path(), owner = &service](const fs::path* baseline) {
        if (!baseline || owner->stats().indexReady) return;
        if (*baseline == root) rootArmed->set();
        if (*baseline == link) linkArmed->set();
    });
    ASSERT_NO_FATAL_FAILURE(startWatching());
    EXPECT_TRUE(rootArmed->isSet()) << "the root baseline must finish before indexReady";
    EXPECT_TRUE(linkArmed->isSet()) << "the linked baseline must finish before indexReady";
    writeText(edit, "return 2, edited");
    ASSERT_TRUE(service.flush(timeLimit(fileWatcherMs(1000))));
    const fs::path seen = dir.path / "shared" / "a.lua";
    const auto got = take();
    EXPECT_TRUE(std::any_of(got.begin(), got.end(), [&](const FileChange& c) {
        return c.path == seen && c.kind == FileChangeKind::Modified;
    })) << fileWatcherDescribe(got);
}

INSTANTIATE_TEST_SUITE_P(Polling, FileWatcherPolling, ::testing::Values(WatchBackendKind::Polling),
                         [](const ::testing::TestParamInfo<WatchBackendKind>&) { return std::string("Polling"); });

TEST(FileWatcherRules, Exclusions) {
    const fs::path root = "/project";
    EXPECT_TRUE(watch::isExcludedPath(root, "/project/.git/HEAD"));
    EXPECT_FALSE(watch::isExcludedPath(root, "/project/assets/Build/x.png"));
    EXPECT_FALSE(watch::isExcludedPath(root, "/project/BUILD/x.png"));
    EXPECT_FALSE(watch::isExcludedPath(root, "/project/Node_Modules/a.js"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/project/build/x.png"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/project/assets/level/build/x.png"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/project/node_modules/a.js"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/project/tools/node_modules/lib/a.js"));
    EXPECT_FALSE(watch::isExcludedPath(root, "/project/TRASH/a.png"));
    EXPECT_FALSE(watch::isExcludedPath(root, "/project/assets/Props/Trash/a.png"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/project/.trash/a.png"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/project/.Trash-1000/files/a.png"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/project/.Trashes/501/a.png"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/project/assets/.a.png.12-1.je-tmp"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/elsewhere/a.png"));
    EXPECT_TRUE(watch::isExcludedPath(root, "/projectile/a.png"));
    EXPECT_FALSE(watch::isExcludedPath(root, "/project/assets/builder/a.png"));
    EXPECT_FALSE(watch::isExcludedPath(root, "/project/assets/a.png"));
    EXPECT_FALSE(watch::isExcludedPath(root, "/project"));
}

TEST(FileWatcherRules, TemporaryNames) {
    for (const char* name : {"a.tmp", "a.TMP", "a~", "a.kra~", ".#a.lua", "a.swp", "a.swx", "4913", "a.crdownload", "a.png___jb_tmp___",
                             "a.png___jb_old___", ".a.png.123-4.je-tmp"}) {
        EXPECT_TRUE(watch::isTemporaryName(name)) << name;
    }
    for (const char* name : {"a.png", "tmp", "a.tmpl", "49130", "swap.lua"}) {
        EXPECT_FALSE(watch::isTemporaryName(name)) << name;
    }
}

TEST(FileWatcherRules, Globs) {
    EXPECT_TRUE(watch::globMatch("*.png", "a.png"));
    EXPECT_FALSE(watch::globMatch("*.png", "dir/a.png"));
    EXPECT_TRUE(watch::globMatch("**/*.png", "dir/sub/a.PNG"));
    EXPECT_TRUE(watch::globMatch("**/*.png", "a.png"));
    EXPECT_TRUE(watch::globMatch("assets/?.lua", "assets/a.lua"));
    EXPECT_FALSE(watch::globMatch("assets/?.lua", "assets/ab.lua"));
    EXPECT_TRUE(watch::globMatch("ui/**", "ui/menu/main.html"));
}

TEST(FileWatcherRules, BackendNames) {
    WatchBackendKind kind = WatchBackendKind::Auto;
    EXPECT_TRUE(parseWatchBackendKind("Polling", kind));
    EXPECT_EQ(kind, WatchBackendKind::Polling);
    EXPECT_TRUE(parseWatchBackendKind("off", kind));
    EXPECT_EQ(kind, WatchBackendKind::Off);
    EXPECT_FALSE(parseWatchBackendKind("inotify", kind));
    EXPECT_STREQ(watchBackendKindName(WatchBackendKind::Native), "native");
}

// The service stops a linked folder's backend on its dispatcher while a flush on another thread
// may be using it (FileWatchServiceTests.SeesChangesThroughLinkedFolders): the stop waits for that
// flush or ends it, and no sink call follows it
TEST(FileWatcherBackends, StopEndsAFlushOnAnotherThread) {
    struct CountingSink : watch::WatchSink {
        std::atomic<bool> stopped{false};
        std::atomic<int> beforeStop{0}, afterStop{0};
        void onRawEvents(std::vector<watch::RawEvent>&&) override {
            if (stopped) afterStop++;
            else beforeStop++;
        }
        void onBackendFailed(const std::string&) override {}
    };
    WatchTempDir dir;
    for (const bool native : {true, false}) {
        if (native && !FileWatcher::hasNative()) continue;
        for (int round = 0; round < 3; round++) {
            std::unique_ptr<FileWatcher> watcher = native ? FileWatcher::createNative() : FileWatcher::createPolling(POLL_INTERVAL);
            CountingSink sink;
            std::string error;
            ASSERT_TRUE(watcher->start(dir.path, sink, error)) << error;
            std::atomic<bool> flushing{true};
            WatchFlush overlap(timeLimit(3000.0));
            const std::string prefix = std::to_string(native) + "-" + std::to_string(round) + "-";
            std::thread flusher([&]() {
                for (int i = 0; flushing; i++) {
                    writeText(dir.path / (prefix + std::to_string(i % 4) + ".txt"), std::to_string(i));
                    if (i == 2) watchHooks().flush = &overlap;
                    watcher->flush(timeLimit(fileWatcherMs(500)));
                    if (watchHooks().flush) {
                        watchHooks().flush = nullptr;
                        overlap.ready.set();   // the flush could have failed before taking its lock
                    }
                }
            });
            const bool ready = overlap.ready.waitFor(overlap.limitMs);
            if (!ready) {
                flushing = false;
                overlap.stopping.set();
            }
            watchHooks().flush = &overlap;
            watcher->stop();
            watchHooks().flush = nullptr;
            sink.stopped = true;
            flushing = false;
            // Each backend must let the held flush proceed before stop returns.
            // A cleanup wake after that point cannot serve as its acknowledgement.
            const bool released = ready && overlap.stopping.isSet() && overlap.resumed.isSet();
            if (!released) overlap.stopping.set();
            flusher.join();
            EXPECT_TRUE(overlap.held && released) << watcher->name();
            EXPECT_FALSE(watcher->flush(fileWatcherMs(50))) << watcher->name() << ": a stopped backend has nothing to flush";
            EXPECT_GT(sink.beforeStop.load(), 0) << watcher->name();
            EXPECT_EQ(sink.afterStop.load(), 0) << watcher->name();
        }
    }
}

// The service starts a polling backend on its own index walk, so the tree is walked once: that walk is
// the backend's first look, and what changed after it is reported, a new entry of the root included
TEST(FileWatcherBackends, APollingBaselineGivenIsItsFirstLook) {
    struct EventSink : watch::WatchSink {
        std::mutex mutex;
        std::vector<watch::RawEvent> events;
        void onRawEvents(std::vector<watch::RawEvent>&& batch) override {
            std::lock_guard<std::mutex> lock(mutex);
            events.insert(events.end(), batch.begin(), batch.end());
        }
        void onBackendFailed(const std::string&) override {}
    };
    WatchTempDir dir;
    writeText(dir.path / "kept.txt", "kept");
    writeText(dir.path / "sub" / "old.txt", "old");
    ProjectFileIndex baseline;
    baseline.reset(dir.path);
    baseline.build();
    // after that walk, before the backend starts
    writeText(dir.path / "new.txt", "new");
    writeText(dir.path / "sub" / "old.txt", "old, changed");
    EventSink sink;
    std::unique_ptr<FileWatcher> watcher = FileWatcher::createPolling(POLL_INTERVAL, std::move(baseline));
    std::string error;
    ASSERT_TRUE(watcher->start(dir.path, sink, error)) << error;
    ASSERT_TRUE(watcher->flush(timeLimit(fileWatcherMs(2000))));
    watcher->stop();
    auto saw = [&](watch::RawEvent::Type type, const fs::path& path) {
        return std::any_of(sink.events.begin(), sink.events.end(), [&](const watch::RawEvent& e) { return e.type == type && e.path == path; });
    };
    EXPECT_TRUE(saw(watch::RawEvent::Type::Created, dir.path / "new.txt"));
    EXPECT_TRUE(saw(watch::RawEvent::Type::Modified, dir.path / "sub" / "old.txt"));
    EXPECT_FALSE(std::any_of(sink.events.begin(), sink.events.end(), [&](const watch::RawEvent& e) { return e.path == dir.path / "kept.txt"; }));
}

#if defined(JASPERENGINE_WATCH_FSEVENTS)
// On macOS 26 some new streams are never served: start() replaces them (S05, macOS native run)
namespace {

    // restores the seam when a test ends early
    struct DeadStreams {
        explicit DeadStreams(int count) { watch::setFsEventsDeadStreamsForTesting(count); }
        ~DeadStreams() { watch::setFsEventsDeadStreamsForTesting(0); }
    };

}

TEST(FsEventsStart, AStreamThatIsNotServedIsReplaced) {
    WatchTempDir dir;
    FileWatchService service;
    service.setWarningHandler([](const std::string&) {});
    DeadStreams dead(1);
    expectChangesReported(dir, service, WatchBackendKind::Native, FileWatchService::State::Watching);
}

TEST(FsEventsStart, WithNoStreamServedTheServicePolls) {
    WatchTempDir dir;
    FileWatchService service;
    service.setWarningHandler([](const std::string&) {});
    DeadStreams dead(3);
    expectChangesReported(dir, service, WatchBackendKind::Native, FileWatchService::State::Degraded);
}

// A flush waits on a condition variable for the marker's callback, which lends that callback no
// QoS: at fseventsd's own (utility) it waited behind busy threads and the flush missed its deadline
TEST(FsEventsCallbacks, RunAtUserInitiatedQoS) {
    struct QosSink : watch::WatchSink {
        std::atomic<int> lowest{QOS_CLASS_USER_INTERACTIVE + 1};
        void onRawEvents(std::vector<watch::RawEvent>&&) override {
            const int qos = static_cast<int>(qos_class_self());
            for (int seen = lowest; qos < seen && !lowest.compare_exchange_weak(seen, qos);) {
            }
        }
        void onBackendFailed(const std::string&) override {}
    };
    WatchTempDir dir;
    QosSink sink;
    std::unique_ptr<FileWatcher> watcher = FileWatcher::createNative();
    std::string error;
    ASSERT_TRUE(watcher->start(dir.path, sink, error)) << error;
    writeText(dir.path / "a.txt", "a");
    ASSERT_TRUE(watcher->flush(timeLimit(fileWatcherMs(2000))));
    watcher->stop();
    ASSERT_LE(sink.lowest.load(), QOS_CLASS_USER_INTERACTIVE) << "no callback";
    EXPECT_GE(sink.lowest.load(), static_cast<int>(QOS_CLASS_USER_INITIATED)) << "lowest callback QoS 0x" << std::hex << sink.lowest.load();
}
#endif

// A native backend started from a thread that has ended still watches. ReadDirectoryChangesW cancels a
// read when the thread that issued it exits and completes it in that thread's context: the first read,
// issued by start()'s caller (the service's dispatcher), was then not seen by a flush on the backend's
// thread (JournalCursorsAndPause/Native on Windows, the first change after start)
TEST(FileWatcherBackends, AStartOnAThreadThatEndsStillWatches) {
    if (!FileWatcher::hasNative()) GTEST_SKIP() << "no native backend here";
    struct PathSink : watch::WatchSink {
        std::mutex mutex;
        std::vector<fs::path> paths;
        void onRawEvents(std::vector<watch::RawEvent>&& batch) override {
            std::lock_guard<std::mutex> lock(mutex);
            for (const watch::RawEvent& e : batch) paths.push_back(e.path);
        }
        void onBackendFailed(const std::string&) override {}
    };
    WatchTempDir dir;
    PathSink sink;
    std::unique_ptr<FileWatcher> watcher = FileWatcher::createNative();
    std::string error;
    bool started = false;
    std::thread([&]() { started = watcher->start(dir.path, sink, error); }).join();
    ASSERT_TRUE(started) << error;
    const fs::path file = dir.path / "after.txt";
    writeText(file, "x");
    EXPECT_TRUE(watcher->flush(timeLimit(fileWatcherMs(1000)))) << watcher->name();
    {
        std::lock_guard<std::mutex> lock(sink.mutex);
        EXPECT_NE(std::find(sink.paths.begin(), sink.paths.end(), file), sink.paths.end()) << watcher->name();
    }
    watcher->stop();
}

}  // namespace FileWatcherTest_cpp
