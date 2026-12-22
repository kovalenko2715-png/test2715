// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A save between a step and its undo (CommandHistory::markSaved): the undo calls onUndoPastSave
// (the editor marks the scene modified, its file holds the step); an undo with no save since does
// not. A save also stops the step before it merging with the next. test_undo_save_state.py checks
// it in a running editor.

#include "UndoFakeCommand.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace CommandHistorySaveTest_cpp {

using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace {

    struct PastSave {
        std::vector<size_t> scenes;
        PastSave() {
            CommandHistory::onUndoPastSave = [this](size_t sceneId) { scenes.push_back(sceneId); };
        }
    };

}

TEST(CommandHistorySave, AnUndoPastASaveIsReported) {
    UndoStatics statics;
    PastSave past;
    FakeState state;
    CommandHistory history(7);
    history.addCommand(new UndoFake(state, "a", 1));
    history.addCommand(new UndoFake(state, "b", 2));
    history.markSaved();
    history.addCommand(new UndoFake(state, "c", 3));

    ASSERT_TRUE(history.undo());   // c: done after the save
    EXPECT_TRUE(past.scenes.empty());
    ASSERT_TRUE(history.undo());   // b: in the file
    EXPECT_EQ(past.scenes, (std::vector<size_t>{7}));
    ASSERT_TRUE(history.undo());   // a too
    EXPECT_EQ(past.scenes, (std::vector<size_t>{7, 7}));
    EXPECT_EQ(state.value, 0);
}

TEST(CommandHistorySave, TheLastSaveDecides) {
    UndoStatics statics;
    PastSave past;
    FakeState state;
    CommandHistory history(3);
    history.addCommand(new UndoFake(state, "a", 1));
    history.markSaved();
    ASSERT_TRUE(history.undo());
    EXPECT_EQ(past.scenes.size(), 1u);
    // saved without it, then redone and undone: the file holds the undone state
    history.markSaved();
    ASSERT_TRUE(history.redo());
    ASSERT_TRUE(history.undo());
    EXPECT_EQ(past.scenes.size(), 1u);
    // redone and saved: its undo is past the save again
    ASSERT_TRUE(history.redo());
    history.markSaved();
    ASSERT_TRUE(history.undo());
    EXPECT_EQ(past.scenes.size(), 2u);
}

TEST(CommandHistorySave, ASaveStopsAMerge) {
    UndoStatics statics;
    FakeState state;
    CommandHistory history(1);
    auto* first = new UndoFake(state, "first", 1);
    first->mergeKey = 9;
    history.addCommand(first);
    history.markSaved();
    auto* second = new UndoFake(state, "second", 2);
    second->mergeKey = 9;
    history.addCommand(second);
    EXPECT_EQ(history.appliedCount(), 2u);
    ASSERT_TRUE(history.undo());
    EXPECT_EQ(state.value, 1);
}

TEST(CommandHistorySave, AGroupHoldingASavedPartIsPastTheSave) {
    UndoStatics statics;
    PastSave past;
    FakeState state;
    CommandHistory history(5);
    const size_t mark = history.mark();
    history.addCommand(new UndoFake(state, "a", 1));
    history.markSaved();
    history.addCommand(new UndoFake(state, "b", 2));
    ASSERT_TRUE(history.groupSince(mark, "batch"));
    ASSERT_TRUE(history.undo());
    EXPECT_EQ(past.scenes, (std::vector<size_t>{5}));
    EXPECT_EQ(state.value, 0);
}

namespace {

    UndoOrigin agentOrigin(const std::string& who, const std::string& label) {
        UndoOrigin origin;
        origin.kind = UndoOriginKind::Agent;
        origin.client = "Claude Code";
        origin.who = who;
        origin.whoLabel = label;
        return origin;
    }

}

// #598: who changed the document since its save decides whether an MCP client's Play start saves
// it: only a document that client alone changed (steps, their undos and redos)
TEST(CommandHistorySave, WhoChangedItSinceTheSave) {
    UndoStatics statics;
    FakeState state;
    CommandHistory history(4);
    EXPECT_EQ(history.notChangedOnlyBy("session:a"), "untracked") << "nothing recorded: nobody's to save";
    {
        UndoOriginScope scope(agentOrigin("session:a", "Claude Code (session a)"));
        history.addCommand(new UndoFake(state, "a1", 1));
        history.addCommand(new UndoFake(state, "a2", 2));
        ASSERT_TRUE(history.undo());
    }
    EXPECT_EQ(history.notChangedOnlyBy("session:a"), "");
    EXPECT_EQ(history.notChangedOnlyBy("session:b"), "others_changes");
    EXPECT_EQ(history.notChangedOnlyBy("cli"), "others_changes");
    {
        // another client's redo is that client's change
        UndoOriginScope scope(agentOrigin("session:b", "Claude Code (session b)"));
        ASSERT_TRUE(history.redo());
    }
    std::vector<std::string> names;
    EXPECT_EQ(history.notChangedOnlyBy("session:a", &names), "others_changes");
    EXPECT_EQ(names, (std::vector<std::string>{"Claude Code (session a)", "Claude Code (session b)"}));

    // a save forgets who changed it
    history.markSaved();
    EXPECT_EQ(history.notChangedOnlyBy("session:a"), "untracked");
    {
        UndoOriginScope scope(agentOrigin("cli", "jasperengine-editor call"));
        history.addCommand(new UndoFake(state, "c1", 3));
    }
    EXPECT_EQ(history.notChangedOnlyBy("cli"), "");
    // the editor's user (no agent origin)
    history.addCommand(new UndoFake(state, "u1", 4));
    names.clear();
    EXPECT_EQ(history.notChangedOnlyBy("cli", &names), "others_changes");
    EXPECT_EQ(names, (std::vector<std::string>{"jasperengine-editor call", "the editor's user"}));
    EXPECT_EQ(history.notChangedOnlyBy(kUndoEditorUser), "others_changes");

    // Play's steps go at Stop: they change nothing to save
    history.markSaved();
    history.beginPlaySession();
    history.addCommand(new UndoFake(state, "p1", 5));
    history.endPlaySession(true);
    EXPECT_EQ(history.notChangedOnlyBy("cli"), "untracked");
}

}  // namespace CommandHistorySaveTest_cpp
