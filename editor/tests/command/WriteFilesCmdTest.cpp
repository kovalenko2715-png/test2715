// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The editor's project-history file write (editor/command/type/WriteFilesCmd), which the pose
// animation document commits through: undo/redo, merge keys (drags) and all-or-nothing writes.
// Compiled into this executable with CommandHistory (the editor has no googletest target).

#include "command/CommandHistory.h"
#include "command/type/WriteFilesCmd.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace WriteFilesCmdTest_cpp {

using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    struct TempDir {
        fs::path path;
        TempDir(){
            static std::atomic<int> counter{0};
            path = fs::temp_directory_path() / ("jasper-writefiles-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(counter++));
            fs::create_directories(path);
        }
        ~TempDir(){
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    std::string writeFilesCmdRead(const fs::path& path){
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    void writeFilesCmdWrite(const fs::path& path, const std::string& text){
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }

    WriteFilesCmd* command(std::vector<WriteFilesCmd::Item> items, const std::string& key, int* notified = nullptr){
        auto* cmd = new WriteFilesCmd(std::move(items), [notified](const std::vector<fs::path>&){
            if (notified) (*notified)++;
        });
        if (key.empty()) cmd->setNoMerge();
        else cmd->setMergeKey(key);
        return cmd;
    }

}

TEST(WriteFilesCmd, UndoRedoCreatesAndRemovesFilesAndDirectories){
    TempDir dir;
    CommandHistory history;
    const fs::path a = dir.path / "anim" / "deep" / "walk.poseanim";
    const fs::path b = dir.path / "existing.humanoid";
    writeFilesCmdWrite(b, "old");
    int notified = 0;
    ASSERT_TRUE(history.addCommand(command({{a, "A"}, {b, "B"}}, "", &notified)));
    EXPECT_EQ(writeFilesCmdRead(a), "A");
    EXPECT_EQ(writeFilesCmdRead(b), "B");
    EXPECT_EQ(notified, 1);
    history.undo();
    EXPECT_FALSE(fs::exists(a));
    EXPECT_FALSE(fs::exists(dir.path / "anim"));   // the directories it created go too
    EXPECT_EQ(writeFilesCmdRead(b), "old");
    EXPECT_EQ(notified, 2);
    history.redo();
    EXPECT_EQ(writeFilesCmdRead(a), "A");
    EXPECT_EQ(writeFilesCmdRead(b), "B");
    EXPECT_EQ(notified, 3);
}

TEST(WriteFilesCmd, ABlockedMetaOnRedoLeavesTheOtherFilesAlone){
    TempDir dir;
    CommandHistory history;
    const fs::path file = dir.path / "walk.poseanim";
    const fs::path meta = dir.path / "walk.poseanim.meta";
    const fs::path first = dir.path / "run.poseanim";
    const fs::path firstMeta = dir.path / "run.poseanim.meta";
    const fs::path other = dir.path / "existing.humanoid";
    writeFilesCmdWrite(other, "old");
    auto* write = command({{other, "new"}, {first, "run"}, {file, "walk"}}, "");
    ASSERT_TRUE(history.addCommand(write));
    writeFilesCmdWrite(firstMeta, "run identity");
    writeFilesCmdWrite(meta, "original identity");
    ASSERT_TRUE(history.undo());
    ASSERT_FALSE(fs::exists(meta));
    writeFilesCmdWrite(other, "external edit");
    writeFilesCmdWrite(meta, "someone else's file");
    EXPECT_FALSE(history.redo());
    EXPECT_FALSE(fs::exists(file));
    EXPECT_FALSE(fs::exists(first));
    EXPECT_FALSE(fs::exists(firstMeta));
    EXPECT_EQ(writeFilesCmdRead(other), "external edit");
    EXPECT_EQ(writeFilesCmdRead(meta), "someone else's file");

    writeFilesCmdWrite(file, "replacement");
    EXPECT_FALSE(history.redo());
    EXPECT_EQ(writeFilesCmdRead(file), "replacement");
    EXPECT_EQ(writeFilesCmdRead(meta), "someone else's file");
    EXPECT_EQ(writeFilesCmdRead(other), "external edit");

    // A replacement may not have its own meta yet. Direct execution must refuse it too.
    ASSERT_TRUE(fs::remove(meta));
    writeFilesCmdWrite(file, "replacement without a meta");
    EXPECT_FALSE(write->execute());
    EXPECT_EQ(writeFilesCmdRead(file), "replacement without a meta");
    EXPECT_FALSE(fs::exists(meta));
    EXPECT_EQ(writeFilesCmdRead(other), "external edit");
    EXPECT_FALSE(fs::exists(first));
    EXPECT_FALSE(fs::exists(firstMeta));

    ASSERT_TRUE(fs::remove(file));
    ASSERT_TRUE(history.redo());
    EXPECT_EQ(writeFilesCmdRead(firstMeta), "run identity");
    EXPECT_EQ(writeFilesCmdRead(meta), "original identity");
}

TEST(WriteFilesCmd, SameMergeKeyIsOneUndoStep){
    TempDir dir;
    CommandHistory history;
    const fs::path file = dir.path / "drag.poseanim";
    writeFilesCmdWrite(file, "start");
    ASSERT_TRUE(history.addCommand(command({{file, "1"}}, "drag pose 0")));
    ASSERT_TRUE(history.addCommand(command({{file, "2"}}, "drag pose 0")));
    ASSERT_TRUE(history.addCommand(command({{file, "3"}}, "drag pose 0")));
    EXPECT_EQ(writeFilesCmdRead(file), "3");
    EXPECT_EQ(history.position(), 1u);
    history.undo();
    EXPECT_EQ(writeFilesCmdRead(file), "start");     // back to before the first edit of the run
    EXPECT_FALSE(history.canUndo());
    history.redo();
    EXPECT_EQ(writeFilesCmdRead(file), "3");
}

TEST(WriteFilesCmd, OtherKeysOrNoKeyAreSeparateSteps){
    TempDir dir;
    CommandHistory history;
    const fs::path file = dir.path / "a.poseanim";
    writeFilesCmdWrite(file, "0");
    ASSERT_TRUE(history.addCommand(command({{file, "1"}}, "drag pose 0")));
    ASSERT_TRUE(history.addCommand(command({{file, "2"}}, "drag pose 1")));
    ASSERT_TRUE(history.addCommand(command({{file, "3"}}, "")));
    ASSERT_TRUE(history.addCommand(command({{file, "4"}}, "")));
    EXPECT_EQ(history.position(), 4u);
    history.undo();
    EXPECT_EQ(writeFilesCmdRead(file), "3");
    history.undo();
    EXPECT_EQ(writeFilesCmdRead(file), "2");
    history.undo();
    EXPECT_EQ(writeFilesCmdRead(file), "1");
    history.undo();
    EXPECT_EQ(writeFilesCmdRead(file), "0");
    // a key does not merge across other files
    const fs::path other = dir.path / "b.poseanim";
    CommandHistory second;
    ASSERT_TRUE(second.addCommand(command({{file, "x"}}, "k")));
    ASSERT_TRUE(second.addCommand(command({{other, "y"}}, "k")));
    EXPECT_EQ(second.position(), 2u);
}

TEST(WriteFilesCmd, AFailedWriteRestoresWhatTheCommandWrote){
    TempDir dir;
    CommandHistory history;
    const fs::path first = dir.path / "walk.poseanim";
    const fs::path created = dir.path / "new.poseanim";
    writeFilesCmdWrite(first, "before");
    const fs::path blocker = dir.path / "blocker";
    writeFilesCmdWrite(blocker, "a file, not a directory");
    int notified = 0;
    // the third file's parent is a regular file: the write fails
    EXPECT_FALSE(history.addCommand(command({{first, "after"}, {created, "new"}, {blocker / "x.humanoid", "z"}}, "", &notified)));
    EXPECT_EQ(writeFilesCmdRead(first), "before");
    EXPECT_FALSE(fs::exists(created));
    EXPECT_EQ(notified, 0);
    EXPECT_FALSE(history.canUndo());
}

}  // namespace WriteFilesCmdTest_cpp
