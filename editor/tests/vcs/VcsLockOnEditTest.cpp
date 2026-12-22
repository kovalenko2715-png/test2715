// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Lock-on-edit's prompts (docs/specs/S29-version-control.md R12, #990) on a real ImGui context
// without a display: tools/fixtures/prefab-runtime committed to a temp repository whose PNGs are
// lockable (Git LFS, no lock server), import-settings edits made in the project history, and the
// prompts answered as MCP answers them. The MCP side (other edits go on, the call that made the
// edit says it asks) is tools/mcp/tests/test_vcs.py.

#include "VcsTestSupport.h"

#include "AppSettings.h"
#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/SetAssetMetaCmd.h"
#include "window/EditorModal.h"
#include "window/vcs/VcsUi.h"

#include "imgui.h"

#include <algorithm>

namespace VcsLockOnEditTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace {

    class VcsLockOnEditTest : public ::testing::Test {
    protected:
        VcsSandbox box;
        fs::path dir;
        std::unique_ptr<Project> project;
        std::unique_ptr<vcs::VcsUi> ui;
        ImGuiContext* previous = nullptr;
        ImGuiContext* context = nullptr;
        VersionControlSettings savedSettings;
        int edits = 0;

        void SetUp() override {
            savedSettings = AppSettings::getVersionControlSettings();
            setMode(LockOnEdit::Ask);
            previous = ImGui::GetCurrentContext();
            context = ImGui::CreateContext();
            ImGui::SetCurrentContext(context);
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(1280, 720);
            unsigned char* pixels;
            int width, height;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            EditorModal::reset();

            dir = box.path("game");
            fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir, fs::copy_options::recursive);
            writeFile(dir / "assets/hero.png", "png");
            writeFile(dir / "assets/villain.png", "png");
            writeFile(dir / "assets/notes.txt", "not lockable");
            writeFile(dir / ".gitattributes", "*.png lockable\n");
            writeFile(dir / ".gitignore", ".jasperengine/\n");
            box.gitOk(dir, {"init", "-q"});
            // no lock server: a lock fails at once
            box.gitOk(dir, {"config", "lfs.url", "http://127.0.0.1:9/repo.git/info/lfs"});
            box.gitOk(dir, {"add", "-A"});
            box.gitOk(dir, {"commit", "-q", "-m", "initial"});
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir, false));
            VcsService& service = project->getVcs();
            service.open(dir, project->getProjectInternalPath() / "vcs", box.settings(), false);
            ASSERT_TRUE(pumpUntil(service, [&]() { return service.snapshot() != nullptr; }));
            ASSERT_TRUE(service.caps().locking) << service.stateMessage() << " (git-lfs 3.0+ is in the build image)";
            if (!service.isLockable(dir / "assets/hero.png")) refreshed(service, true);
            ASSERT_TRUE(service.isLockable(dir / "assets/hero.png"));
            ASSERT_FALSE(service.isLockable(dir / "assets/notes.txt"));
            ui = std::make_unique<vcs::VcsUi>(project.get());
            frames(2);
        }

        void TearDown() override {
            ui.reset();
            if (project) {
                for (SceneProject& scene : project->getScenes()) CommandHandle::remove(scene.id);
                project->releaseScenes();
            }
            project.reset();
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
            EditorModal::reset();
            AppSettings::setVersionControlSettings(savedSettings);
        }

        void setMode(LockOnEdit mode) {
            VersionControlSettings settings = AppSettings::getVersionControlSettings();
            settings.lockOnEdit = mode;
            AppSettings::setVersionControlSettings(settings);
        }

        // frames as EditorFrame runs them: the VCS UI's update, its windows, the modal snapshot
        void frames(int count = 3) {
            for (int i = 0; i < count; i++) {
                ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
                ImGui::NewFrame();
                ui->update();
                ui->show();
                EditorModal::endFrame();
                ImGui::EndFrame();
            }
        }

        CommandHistory* history() { return project->getProjectCommandHistory(); }

        // an import-settings edit of an asset as one step of the project history
        uint64_t editMeta(const std::string& asset) {
            edits++;
            EXPECT_TRUE(history()->addCommand(new SetAssetMetaCmd(project.get(), asset, "import.lockTest", YAML::Node(edits))));
            return history()->top() ? history()->top()->info.id : 0;
        }

        std::vector<std::string> openPrompts() {
            std::vector<std::string> titles;
            EditorDialogInfo info;
            if (EditorModal::topModal(info)) titles.push_back(info.title);
            return titles;
        }

        // answers the open prompt and lets its frames run; false when it does not take the choice
        bool answer(const std::string& choice) {
            std::string error;
            const bool taken = EditorModal::answer(choice, {}, error);
            frames();
            return taken;
        }

        static bool has(const std::vector<std::string>& list, const std::string& word) {
            return std::find(list.begin(), list.end(), word) != list.end();
        }
    };

}

// The reporter's first point: Edit Without Lock holds for the file; an edit of it again asks nothing.
// The prompt is advisory: an agent's other edits go on while it is open.
TEST_F(VcsLockOnEditTest, AnswerHoldsForTheFileAndThePromptRefusesNoEdit) {
    editMeta("assets/hero.png");
    frames();
    EditorDialogInfo info;
    ASSERT_TRUE(EditorModal::topModal(info));
    EXPECT_EQ(info.title, "Lock hero.png?");
    EXPECT_TRUE(has(info.choices, "edit_without_lock")) << "the answer the reporter's scripts send";
    EXPECT_FALSE(info.blocksEdits) << "a question about an edit already made refuses no other edit";
    ASSERT_TRUE(answer("edit_without_lock"));
    EXPECT_TRUE(openPrompts().empty());

    editMeta("assets/hero.png");
    frames();
    EXPECT_TRUE(openPrompts().empty()) << "Edit Without Lock holds for hero.png until the project closes";
}

// Another edit of the file before the answer joins the prompt: one answer, no second prompt.
TEST_F(VcsLockOnEditTest, AnEditBeforeTheAnswerAsksNoSecondTime) {
    editMeta("assets/hero.png");
    frames();
    ASSERT_EQ(openPrompts(), std::vector<std::string>{"Lock hero.png?"});
    editMeta("assets/hero.png");
    frames();
    ASSERT_TRUE(answer("edit_without_lock"));
    EXPECT_TRUE(openPrompts().empty()) << "the second edit of hero.png queued a second prompt";
}

// The reporter's third point: one step over several lockable files asks once, naming them all.
TEST_F(VcsLockOnEditTest, OneStepOverSeveralFilesAsksOnce) {
    {
        InteractiveEdit edit = history()->beginInteractive("Set Import Settings");
        ASSERT_TRUE(history()->addCommand(new SetAssetMetaCmd(project.get(), "assets/hero.png", "import.lockTest", YAML::Node(1))));
        ASSERT_TRUE(history()->addCommand(new SetAssetMetaCmd(project.get(), "assets/villain.png", "import.lockTest", YAML::Node(1))));
        edit.commit();
    }
    frames();
    EditorDialogInfo info;
    ASSERT_TRUE(EditorModal::topModal(info)) << "a step of two lockable files asked nothing";
    EXPECT_NE(info.message.find("hero.png"), std::string::npos) << info.message;
    EXPECT_NE(info.message.find("villain.png"), std::string::npos) << info.message;
    ASSERT_TRUE(answer("edit_without_lock"));
    EXPECT_TRUE(openPrompts().empty()) << "one answer for both files";
}

// Undo and redo bring back older steps, which are no new edit: they ask nothing.
TEST_F(VcsLockOnEditTest, UndoAndRedoAskNothing) {
    // edited while Lock on Edit was off: nothing answered for it
    setMode(LockOnEdit::Off);
    editMeta("assets/hero.png");
    frames();
    ASSERT_TRUE(openPrompts().empty());
    setMode(LockOnEdit::Ask);
    editMeta("assets/notes.txt");
    frames();
    ASSERT_TRUE(openPrompts().empty()) << "notes.txt is not lockable";
    ASSERT_TRUE(history()->undo());
    frames();
    EXPECT_TRUE(openPrompts().empty()) << "the undo made hero.png's old step the newest: no new edit";
    ASSERT_TRUE(history()->redo());
    frames();
    EXPECT_TRUE(openPrompts().empty());
}

// Cancel (Undo the Edit) undoes the edit that asked, never a later edit made while the prompt was open.
TEST_F(VcsLockOnEditTest, UndoTheEditUndoesOnlyItsOwnEdit) {
    const uint64_t hero = editMeta("assets/hero.png");
    frames();
    EditorDialogInfo info;
    ASSERT_TRUE(EditorModal::topModal(info));
    // an edit of another file on top, while the prompt is open
    const uint64_t notes = editMeta("assets/notes.txt");
    frames();
    ASSERT_TRUE(EditorModal::topModal(info));
    std::vector<std::string> all = info.choices;
    all.insert(all.end(), info.disabledChoices.begin(), info.disabledChoices.end());
    const std::string undoChoice = has(all, "cancel") ? "cancel" : "undo_the_edit";
    ASSERT_TRUE(has(all, undoChoice)) << "the prompt offers no way to undo the edit";
    answer(undoChoice);
    ASSERT_NE(history()->top(), nullptr);
    EXPECT_EQ(history()->top()->info.id, notes) << "the answer undid notes.txt's later edit, not hero.png's";
    EXPECT_TRUE(history()->isApplied(hero));

    // with nothing on top of it, Undo the Edit takes exactly the edit that asked
    if (!openPrompts().empty()) {
        ASSERT_TRUE(answer("edit_without_lock"));
    }
    const uint64_t villain = editMeta("assets/villain.png");
    frames();
    ASSERT_TRUE(EditorModal::topModal(info));
    all = info.choices;
    ASSERT_TRUE(answer(has(all, "cancel") ? "cancel" : "undo_the_edit"));
    EXPECT_FALSE(history()->isApplied(villain));
    ASSERT_NE(history()->top(), nullptr);
    EXPECT_EQ(history()->top()->info.id, notes);
}

}
