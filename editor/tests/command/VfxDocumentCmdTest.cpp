// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The undo steps of the .vfx editor document (docs/specs/VFX-visual-effects.md R77, R107, AC28's
// C++ half) on a headless project: a commit is one named step that undo puts back byte for byte
// and redo writes again, with the document and its listeners following; the files a commit writes
// beside the document (a .titleart a Lettering layer makes) land and leave with the same step; a
// merge key folds a drag's commits into one step; a commit that changes nothing makes none.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "AppSettings.h"
#include "JasperEngine.h"
#include "Project.h"
#include "command/CommandHistory.h"
#include "titleart/TitleArtIO.h"
#include "vfx/VisualEffectDocument.h"

#include "support/PosixCompat.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

namespace VfxDocumentCmdTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    struct VfxCmdHeadless {
        bool ready = false;
        fs::path dir;
        std::unique_ptr<Project> project;
    };

    VfxCmdHeadless& vfxCmdHeadless() {
        static VfxCmdHeadless h = []() {
            VfxCmdHeadless out;
            const fs::path root = fs::temp_directory_path() / ("jasper-vfx-document-cmd-test-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            out.dir = root / "project";
            fs::create_directories(out.dir / ".jasperengine");
            fs::create_directories(out.dir / "assets");
            std::ofstream(out.dir / "project.yaml") << "name: vfxdocumentcmd\nassetsDir: assets\n";
            AppSettings::initialize();
            out.project.reset(new Project());
            editor::test::useProjectPaths(out.project.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            out.ready = out.project->loadProject(out.dir, false);
            return out;
        }();
        if (h.project) editor::test::useProjectPaths(h.project.get());
        return h;
    }

    Project* vfxCmdProject() { return vfxCmdHeadless().project.get(); }
    CommandHistory* vfxCmdHistory() { return vfxCmdProject()->getProjectCommandHistory(); }

    std::string vfxCmdReadAll(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    std::string vfxCmdTopName() {
        const UndoEntry* top = vfxCmdHistory()->top();
        return top ? top->name() : std::string();
    }

    // a new document in a fresh folder under assets/
    std::shared_ptr<vfxedit::VisualEffectDocument> vfxCmdCreate(const std::string& folder) {
        fs::remove_all(vfxCmdHeadless().dir / "assets" / folder);
        fs::create_directories(vfxCmdHeadless().dir / "assets" / folder);
        std::string error;
        std::shared_ptr<vfxedit::VisualEffectDocument> document =
            vfxedit::VisualEffectDocuments::create(vfxCmdProject(), "assets/" + folder + "/effect.vfx", nullptr, "Create Visual Effect", &error);
        EXPECT_TRUE(document) << error;
        return document;
    }

    class VfxDocumentCmdTest : public ::testing::Test {
    protected:
        void SetUp() override { ASSERT_TRUE(vfxCmdHeadless().ready) << "the headless project did not open"; }
        void TearDown() override { vfxedit::VisualEffectDocuments::closeAll(); }
    };

}

TEST_F(VfxDocumentCmdTest, CommitIsOneStepAndUndoRedoRestoreTheBytes) {
    std::shared_ptr<vfxedit::VisualEffectDocument> document = vfxCmdCreate("commit");
    ASSERT_TRUE(document);
    const fs::path file = document->absolutePath();
    const std::string before = vfxCmdReadAll(file);
    const std::string guid = document->guid();
    const uint64_t rev = document->rev();
    int heard = 0;
    vfxedit::VfxChangeOrigin last = vfxedit::VfxChangeOrigin::Disk;
    const int listener = document->addListener([&](vfxedit::VfxChangeOrigin origin) {
        heard++;
        last = origin;
    });

    const size_t position = vfxCmdHistory()->position();
    vfx::VfxDocument next = document->doc();
    next.duration = 1.25f;
    next.loop = true;
    next.guid = "00000000000000000000000000000000";
    const vfxedit::VfxCommitResult result = document->commit(next, "Set Visual Effect Duration", std::string(), vfxedit::VfxChangeOrigin::Agent);
    ASSERT_TRUE(result.ok) << result.message;
    EXPECT_TRUE(result.changed);
    EXPECT_EQ(vfxCmdHistory()->position(), position + 1);
    EXPECT_EQ(vfxCmdTopName(), "Set Visual Effect Duration");
    const std::string after = vfxCmdReadAll(file);
    EXPECT_EQ(after, result.text);
    EXPECT_EQ(document->text(), after) << "the document holds what the file holds";
    EXPECT_EQ(document->doc().duration, 1.25f);
    EXPECT_EQ(document->guid(), guid) << "the GUID of an existing file never changes";
    EXPECT_GT(document->rev(), rev);
    EXPECT_EQ(result.rev, document->rev());
    EXPECT_EQ(heard, 1);
    EXPECT_EQ(last, vfxedit::VfxChangeOrigin::Agent) << "a commit's listeners hear who made it";

    ASSERT_TRUE(vfxCmdHistory()->undo());
    EXPECT_EQ(vfxCmdReadAll(file), before) << "undo gives the exact file back";
    EXPECT_EQ(document->doc().duration, 2.0f);
    EXPECT_FALSE(document->doc().loop);
    EXPECT_EQ(last, vfxedit::VfxChangeOrigin::History);
    const uint64_t undone = document->rev();
    EXPECT_GT(undone, result.rev) << "rev only rises";

    ASSERT_TRUE(vfxCmdHistory()->redo());
    EXPECT_EQ(vfxCmdReadAll(file), after) << "redo writes the same bytes again";
    EXPECT_EQ(document->doc().duration, 1.25f);
    EXPECT_GT(document->rev(), undone);
    document->removeListener(listener);
}

TEST_F(VfxDocumentCmdTest, ExtraFilesLandAndLeaveWithTheStep) {
    std::shared_ptr<vfxedit::VisualEffectDocument> document = vfxCmdCreate("extra");
    ASSERT_TRUE(document);
    const fs::path file = document->absolutePath();
    const fs::path title = file.parent_path() / "zan.titleart";
    const fs::path existing = file.parent_path() / "notes.txt";
    {
        std::ofstream out(existing, std::ios::binary);
        out << "before\n";
    }
    const std::string before = vfxCmdReadAll(file);
    const size_t position = vfxCmdHistory()->position();

    titleart::TitleArtDoc lettering = titleart::makeNewTitleArt();
    lettering.root["guid"] = titleart::generateTitleArtGuid();
    const std::string titleText = titleart::writeTitleArt(lettering);
    vfx::VfxDocument next = document->doc();
    next.seed = 9;
    vfxedit::VfxCommitOptions options;
    options.stepName = "Add Lettering Layer";
    options.files.push_back({title, titleText});
    options.files.push_back({fs::path("assets/extra/notes.txt"), "after\n"});
    const vfxedit::VfxCommitResult result = document->commit(next, options);
    ASSERT_TRUE(result.ok) << result.message;
    EXPECT_EQ(vfxCmdHistory()->position(), position + 1) << "the document and its files are one step";
    EXPECT_EQ(vfxCmdReadAll(title), titleText);
    EXPECT_EQ(vfxCmdReadAll(existing), "after\n") << "a project-relative path lands in the project";
    EXPECT_EQ(document->doc().seed, 9u);

    ASSERT_TRUE(vfxCmdHistory()->undo());
    EXPECT_FALSE(fs::exists(title)) << "a file the step made goes with its undo";
    EXPECT_EQ(vfxCmdReadAll(existing), "before\n") << "one it changed is put back byte for byte";
    EXPECT_EQ(vfxCmdReadAll(file), before);
    EXPECT_EQ(document->doc().seed, 1u);

    ASSERT_TRUE(vfxCmdHistory()->redo());
    EXPECT_TRUE(fs::exists(title));
    EXPECT_EQ(document->doc().seed, 9u);

    const fs::path elsewhere = fs::temp_directory_path() / ("jasper-vfx-outside-" + std::to_string(::getpid()) + ".titleart");
    vfxedit::VfxCommitOptions outside;
    outside.files.push_back({elsewhere, "x"});
    vfx::VfxDocument reseeded = document->doc();
    reseeded.seed = 10;
    const vfxedit::VfxCommitResult refused = document->commit(reseeded, outside);
    EXPECT_FALSE(refused.ok);
    EXPECT_EQ(refused.code, "bad_path");
    EXPECT_FALSE(fs::exists(elsewhere)) << "a file outside the project is refused";
    EXPECT_EQ(document->doc().seed, 9u) << "and the document with it";
}

TEST_F(VfxDocumentCmdTest, MergeKeyFoldsADragIntoOneStep) {
    std::shared_ptr<vfxedit::VisualEffectDocument> document = vfxCmdCreate("merge");
    ASSERT_TRUE(document);
    const fs::path file = document->absolutePath();
    const std::string before = vfxCmdReadAll(file);
    const size_t position = vfxCmdHistory()->position();
    for (float duration : {2.1f, 2.2f, 2.3f}) {
        vfx::VfxDocument next = document->doc();
        next.duration = duration;
        ASSERT_TRUE(document->commit(next, "Set Visual Effect Duration", "drag.duration").ok);
    }
    EXPECT_EQ(vfxCmdHistory()->position(), position + 1) << "one step for the whole drag";
    EXPECT_EQ(document->doc().duration, 2.3f);

    // another key is another step
    vfx::VfxDocument seeded = document->doc();
    seeded.seed = 4;
    ASSERT_TRUE(document->commit(seeded, "Set Visual Effect Seed", "drag.seed").ok);
    EXPECT_EQ(vfxCmdHistory()->position(), position + 2);

    ASSERT_TRUE(vfxCmdHistory()->undo());
    ASSERT_TRUE(vfxCmdHistory()->undo());
    EXPECT_EQ(vfxCmdReadAll(file), before) << "the merged step undoes to before the drag";
    EXPECT_EQ(document->doc().duration, 2.0f);
}

TEST_F(VfxDocumentCmdTest, NoOpMakesNoStep) {
    std::shared_ptr<vfxedit::VisualEffectDocument> document = vfxCmdCreate("noop");
    ASSERT_TRUE(document);
    const size_t position = vfxCmdHistory()->position();
    const uint64_t rev = document->rev();
    const vfxedit::VfxCommitResult same = document->commit(document->doc(), "Set Visual Effect Duration");
    EXPECT_TRUE(same.ok) << same.message;
    EXPECT_FALSE(same.changed);
    EXPECT_EQ(vfxCmdHistory()->position(), position) << "nothing changed: no step";
    EXPECT_EQ(document->rev(), rev);

    // a drag that comes back to where it started leaves no step either
    vfx::VfxDocument away = document->doc();
    away.duration = 3.0f;
    ASSERT_TRUE(document->commit(away, "Set Visual Effect Duration", "drag.back").ok);
    vfx::VfxDocument back = document->doc();
    back.duration = 2.0f;
    ASSERT_TRUE(document->commit(back, "Set Visual Effect Duration", "drag.back").ok);
    EXPECT_EQ(vfxCmdHistory()->position(), position);
    EXPECT_EQ(document->doc().duration, 2.0f);
}

}  // namespace VfxDocumentCmdTest_cpp
