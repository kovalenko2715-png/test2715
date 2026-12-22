// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The project lock, .jasperengine/user/editor.lock (docs/data-safety.md, #594): the flock says who
// has the project, the pid in the file only names it. A clean end removes the file; a file a dead
// editor left is taken over silently; a lock still held after its pid ended keeps the project
// locked and says why.

#include "Project.h"
#include "io/AtomicFile.h"
#include "io/ScopedFileLock.h"
#include "support/EditorTestSupport.h"

#include "TempDir.h"
#include "json.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#if !defined(_WIN32)
    #include <sys/wait.h>
    #include <unistd.h>
#endif

namespace ProjectLockTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // A pid no process has
    int64_t deadPid() {
#if defined(_WIN32)
        return 2147483644;  // pids are multiples of 4, far below this
#else
        const pid_t child = ::fork();
        if (child == 0) ::_exit(0);
        int status = 0;
        ::waitpid(child, &status, 0);
        return child;
#endif
    }

    struct LockedProject {
        jasperengine::test::TempDir dir;

        LockedProject() {
            fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        }
        fs::path lockFile() const { return dir.path() / ".jasperengine/user/editor.lock"; }
        nlohmann::json owner() const { return nlohmann::json::parse(io::ScopedFileLock::readOwnerInfo(lockFile())); }
        void writeOwner(const nlohmann::json& owner) const {
            std::ofstream out(lockFile(), std::ios::binary | std::ios::trunc);
            out << owner.dump(2) << "\n";
        }
    };

}

TEST(ProjectLock, ACleanEndRemovesTheLockFile) {
    LockedProject setup;
    {
        Project project;
        ASSERT_TRUE(project.loadProject(setup.dir.path(), false));
        ASSERT_TRUE(project.holdsProjectLock());
        ASSERT_TRUE(fs::exists(setup.lockFile()));
        EXPECT_EQ(setup.owner().value("pid", (int64_t)0), io::currentProcessId());
        // a quit or a project switch
        project.endProjectSession();
        EXPECT_FALSE(project.holdsProjectLock());
        EXPECT_FALSE(fs::exists(setup.lockFile())) << "a clean end leaves no editor.lock";
        jasperengine::editor::test::closeProject(project);
    }
    {
        // a command-line tool's project: its end is the Project's
        Project project;
        ASSERT_TRUE(project.loadProject(setup.dir.path(), false));
        ASSERT_TRUE(fs::exists(setup.lockFile()));
        jasperengine::editor::test::closeProject(project);
    }
    EXPECT_FALSE(fs::exists(setup.lockFile())) << "a destroyed Project leaves no editor.lock";
}

TEST(ProjectLock, ALockFileOfADeadEditorIsTakenOverSilently) {
    LockedProject setup;
    fs::create_directories(setup.lockFile().parent_path());
    const int64_t gone = deadPid();
    // what a killed editor leaves: the file, no lock
    setup.writeOwner({{"pid", gone}, {"host", "elsewhere"}, {"started", "2026-12-08T09:12:00"}});
    Project project;
    ASSERT_TRUE(project.loadProject(setup.dir.path(), false)) << project.getProjectLockMessage();
    EXPECT_FALSE(project.wasProjectLocked());
    EXPECT_TRUE(project.getProjectLockMessage().empty());
    EXPECT_EQ(setup.owner().value("pid", (int64_t)0), io::currentProcessId()) << "the file names its new owner";
    jasperengine::editor::test::closeProject(project);
}

TEST(ProjectLock, ALockHeldPastItsPidStaysLockedAndSaysWhy) {
    LockedProject setup;
    Project holder;
    ASSERT_TRUE(holder.loadProject(setup.dir.path(), false));
    ASSERT_TRUE(holder.holdsProjectLock());
    // the editor that wrote the file is gone, but a process it started still holds the lock
    nlohmann::json owner = setup.owner();
    const int64_t gone = deadPid();
    owner["pid"] = gone;
    setup.writeOwner(owner);

    Project second;
    EXPECT_FALSE(second.loadProject(setup.dir.path(), false));
    EXPECT_TRUE(second.wasProjectLocked());
    const std::string message = second.getProjectLockMessage();
    EXPECT_NE(message.find("PID " + std::to_string(gone)), std::string::npos) << message;
    EXPECT_NE(message.find("is no longer running, but the lock is still held"), std::string::npos) << message;
    EXPECT_TRUE(fs::exists(setup.lockFile())) << "a held lock's file is never removed";
    jasperengine::editor::test::closeProject(second);
    jasperengine::editor::test::closeProject(holder);
}

}  // namespace ProjectLockTest_cpp
