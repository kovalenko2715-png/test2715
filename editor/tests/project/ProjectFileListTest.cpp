// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Issue #515: the project's file list follows the file watcher's journal instead of walking the
// project on every call, and what reads it (the shader keys' scripts and prefabs, the model usage
// index) reads a file again only when the journal says it changed. Whatever happened on disk (files
// added, written, deleted, renamed, folders renamed and added, an Excluded Folder, a folder the
// watcher leaves out by name), the answers equal those of a cold walk that reads everything.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"
#include "support/JobsTestUtil.h"
#include "support/TestTempDir.h"

#include "Project.h"
#include "command/type/ProjectSettingsValuesCmd.h"
#include "io/watch/FileWatchService.h"
#include "model/ModelUsage.h"
#include "project/ProjectFileList.h"
#include "reload/HotReloadService.h"
#include "shader/ShaderListCache.h"
#include "util/ProjectChecks.h"

#include "yaml-cpp/yaml.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace ProjectFileListTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace {

    void projectFileListWrite(const fs::path& file, const std::string& text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    }

    std::string projectFileListRead(const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    // a scene using the panel model: submesh 1 blended, a mesh collider from it
    const char* const kModelScene =
        "id: 70\nname: Models\nsceneType: scene_3d\nentities:\n"
        "  - type: Entity\n    entity: 1001\n    name: Panel\n    components:\n"
        "      model:\n        filename: models/panel.gltf\n"
        "      mesh:\n        submeshes:\n          - material: {alphaMode: ALPHA_OPAQUE}\n            overrideFields: 0\n"
        "          - material: {alphaMode: BLEND}\n            overrideFields: 32\n"
        "      rigidbody:\n        colliders:\n          - {type: mesh, source: entity_mesh}\n";

    // tools/fixtures/prefab-runtime (Enemy nests Wheel) with two closed copies of its scene, the
    // panel model's scenes, docs/ excluded, a node_modules folder (no walk enters it) and a Build
    // folder (only build as written is left out: an asset folder like any other)
    void projectFileListFixture(const fs::path& root) {
        fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", root, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        const std::string main = projectFileListRead(root / "Main Scene.scene");
        for (int level : {2, 3}) {
            std::string copy = main;
            const std::string head = "id: 1\nname: Main Scene\n";
            ASSERT_EQ(copy.rfind(head, 0), 0u);
            copy.replace(0, head.size(), "id: " + std::to_string(level) + "\nname: Level" + std::to_string(level) + "\n");
            projectFileListWrite(root / ("Level" + std::to_string(level) + ".scene"), copy);
        }
        projectFileListWrite(root / "levels" / "Models.scene", kModelScene);
        projectFileListWrite(root / "docs" / "notes.lua", "-- Transition createMeshCollider\n");
        projectFileListWrite(root / "node_modules" / "lib" / "util.lua", "return {}\n");
        projectFileListWrite(root / "Build" / "scripts" / "Tool.lua", "-- Transition createMeshCollider\n");
        // what only ProjectChecks' walk enters: a nested project, Recordings
        projectFileListWrite(root / "sample" / "project.yaml", "name: Sample\n");
        projectFileListWrite(root / "sample" / "effects.lua", "-- effect(glow)\n");
        projectFileListWrite(root / "Recordings" / "take.lua", "-- effect(blur)\n");
        YAML::Node yaml = YAML::LoadFile((root / "project.yaml").string());
        yaml["scenes"].push_back(YAML::Load("{filepath: Level2.scene}"));
        yaml["scenes"].push_back(YAML::Load("{filepath: Level3.scene}"));
        yaml["excludedFolders"].push_back("docs");
        std::ofstream(root / "project.yaml", std::ios::binary | std::ios::trunc) << YAML::Dump(yaml) << "\n";
    }

    std::set<ShaderKey> projectFileListBuildKeys(Project& project) {
        std::set<ShaderKey> keys;
        project.collectBuildShaderKeys(keys);
        return keys;
    }

    // what the answers are, for one state of the disk
    struct Answers {
        std::vector<std::string> files;
        std::vector<fs::path> checksFiles;
        std::set<ShaderKey> mainKeys;
        std::set<ShaderKey> buildKeys;
        std::vector<std::string> scriptReaders;
        int panelObjects = 0;
        std::set<std::pair<int, int>> panelBlended;
        std::vector<std::string> panelReaders;
        size_t panelDocuments = 0;

        bool operator==(const Answers&) const = default;
    };

    class ProjectFileListTest : public ::testing::Test {
    protected:
        jasperengine::test::TestTempDir dir{"project-file-list"};
        std::unique_ptr<Project> project;
        HotReloadService& service = HotReloadService::get();
        ModelUsageIndex usage;

        static void SetUpTestSuite() { ensureEngine(); }

        void SetUp() override {
            projectFileListFixture(dir.path());
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
            ASSERT_NE(project->getProjectFileList(), nullptr);
            watch();
        }
        void TearDown() override {
            service.stopWatching();
            ModelUsageIndex::get().clear();
            if (project) closeProject(*project);
            project.reset();
        }
        void watch() {
            service.startWatching(*project);
            ASSERT_TRUE(FileWatchService::get().isAttached());
            ASSERT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(5000)));
        }
        SceneProject* mainScene() {
            for (SceneProject& scene : project->getScenes()) {
                if (scene.name == "Main Scene") return &scene;
            }
            return nullptr;
        }
        Answers answers(ModelUsageIndex& index) {
            Answers out;
            out.files = project->getProjectFileList()->files();
            out.checksFiles = ProjectChecks::findProjectFiles(dir.path(), {".lua", ".prefab", ".scene"});
            project->collectRequiredShaderKeys(mainScene(), out.mainKeys);
            out.buildKeys = projectFileListBuildKeys(*project);
            index.refresh(*project);
            out.scriptReaders = index.scriptReaders();
            const ModelUsage panel = index.usageOf("models/panel.gltf");
            out.panelObjects = panel.objects();
            out.panelBlended = panel.blended();
            out.panelReaders = panel.readers;
            out.panelDocuments = panel.documents.size();
            return out;
        }
        // the journal's answers, then a cold walk's (the watcher stopped: every file listed and read
        // again, an index that has read nothing)
        // `fromTheJournal` false: a link is in the project, the list walks (what a link leads to is
        // listed once, by its real path, which the journal's names cannot tell)
        void expectTheSame(const std::string& after, bool fromTheJournal = true) {
            ProjectFileList& list = *project->getProjectFileList();
            // a frame of the editor (FSEvents' barrier is taken once per frame)
            FileWatchService::get().pump(0.0);
            const size_t walksBefore = list.stats().walks;
            const Answers journal = answers(ModelUsageIndex::get());
            if (fromTheJournal) {
                EXPECT_EQ(list.stats().walks, walksBefore) << after << ": the journal answered without a walk";
                EXPECT_TRUE(list.vouched()) << after;
            }

            service.stopWatching();
            ModelUsageIndex cold;
            const Answers walked = answers(cold);
            EXPECT_FALSE(list.vouched()) << after;
            watch();
            (void)list.files();

            EXPECT_EQ(journal.files, walked.files) << after;
            EXPECT_EQ(journal.checksFiles, walked.checksFiles) << after;
            EXPECT_EQ(journal.mainKeys, walked.mainKeys) << after;
            EXPECT_EQ(journal.buildKeys, walked.buildKeys) << after;
            EXPECT_EQ(journal.scriptReaders, walked.scriptReaders) << after;
            EXPECT_EQ(journal.panelObjects, walked.panelObjects) << after;
            EXPECT_EQ(journal.panelBlended, walked.panelBlended) << after;
            EXPECT_EQ(journal.panelReaders, walked.panelReaders) << after;
            EXPECT_EQ(journal.panelDocuments, walked.panelDocuments) << after;
        }
        bool listed(const std::string& relative) {
            FileWatchService::get().pump(0.0);
            const std::vector<std::string>& files = project->getProjectFileList()->files();
            return std::find(files.begin(), files.end(), relative) != files.end();
        }
    };

}

TEST_F(ProjectFileListTest, TheJournalAnswersAsAColdWalkDoes) {
    ASSERT_NE(mainScene(), nullptr);
    ASSERT_NE(mainScene()->scene, nullptr);
    (void)project->getProjectFileList()->files();
    expectTheSame("the project as it opened");
    EXPECT_TRUE(listed("prefabs/Wheel.prefab"));
    EXPECT_FALSE(listed("docs/notes.lua")) << "an Excluded Folder";
    EXPECT_FALSE(listed("node_modules/lib/util.lua")) << "no walk enters it (owner decision 2026-12-06)";
    EXPECT_TRUE(listed("Build/scripts/Tool.lua")) << "only build as written is left out";
    EXPECT_FALSE(listed("sample/effects.lua")) << "a nested project";
    const std::vector<fs::path> checks = ProjectChecks::findProjectFiles(dir.path(), {".lua"});
    EXPECT_NE(std::find(checks.begin(), checks.end(), dir.path() / "sample" / "effects.lua"), checks.end()) << "ProjectChecks' walk enters it";
    EXPECT_NE(std::find(checks.begin(), checks.end(), dir.path() / "Recordings" / "take.lua"), checks.end());
    EXPECT_EQ(std::find(checks.begin(), checks.end(), dir.path() / "node_modules" / "lib" / "util.lua"), checks.end());
    EXPECT_NE(std::find(checks.begin(), checks.end(), dir.path() / "Build" / "scripts" / "Tool.lua"), checks.end());

    // added and written: a script the keys and the index read, a prefab, a scene, a nested prefab edited
    projectFileListWrite(dir.path() / "scripts" / "Fade.lua", "-- Transition.play()\nself.body:createMeshCollider()\n");
    fs::copy_file(dir.path() / "prefabs" / "Bullet.prefab", dir.path() / "prefabs" / "Bullet2.prefab");
    projectFileListWrite(dir.path() / "levels" / "More.scene", std::string(kModelScene).replace(4, 2, "71"));
    projectFileListWrite(dir.path() / "prefabs" / "Wheel.prefab", projectFileListRead(dir.path() / "prefabs" / "Wheel.prefab") + "\n# edited\n");
    expectTheSame("files added and written");
    EXPECT_TRUE(listed("scripts/Fade.lua"));

    // deleted and renamed: a script, a prefab, a folder of scenes
    fs::remove(dir.path() / "scripts" / "Fade.lua");
    fs::rename(dir.path() / "prefabs" / "Bullet2.prefab", dir.path() / "prefabs" / "Shot.prefab");
    fs::rename(dir.path() / "levels", dir.path() / "stages");
    expectTheSame("a file deleted, a file and a folder renamed");
    EXPECT_FALSE(listed("scripts/Fade.lua"));
    EXPECT_TRUE(listed("prefabs/Shot.prefab"));
    EXPECT_TRUE(listed("stages/Models.scene"));
    EXPECT_FALSE(listed("levels/Models.scene"));

    // a folder arriving whole, one holding a Build folder, the Excluded Folder and node_modules written to
    fs::copy(dir.path() / "stages", dir.path() / "copied", fs::copy_options::recursive);
    projectFileListWrite(dir.path() / "kit" / "Build" / "Kit.lua", "-- Transition createMeshCollider\n");
    projectFileListWrite(dir.path() / "docs" / "more.lua", "-- Outline\n");
    projectFileListWrite(dir.path() / "node_modules" / "lib" / "fade.lua", "-- Transition createMeshCollider\n");
    projectFileListWrite(dir.path() / "Recordings" / "second.lua", "-- effect(glow)\n");
    expectTheSame("a folder copied in, one holding Build, an excluded one and node_modules written");
    EXPECT_TRUE(listed("copied/More.scene"));
    EXPECT_TRUE(listed("kit/Build/Kit.lua")) << "the journal follows a Build folder";
    EXPECT_FALSE(listed("node_modules/lib/fade.lua"));
    EXPECT_FALSE(listed("docs/more.lua"));
    EXPECT_GT(project->getProjectFileList()->stats().changesApplied, 0u);
}

// A folder named Trash is an asset folder like any other (owner decision 2026-12-05): the journal
// follows it (no walk) and answers as a cold walk does; listed in Excluded Folders it is left out
TEST_F(ProjectFileListTest, FoldersNamedTrashAnswerAsAColdWalkDoes) {
    ProjectFileList& list = *project->getProjectFileList();
    (void)list.files();
    projectFileListWrite(dir.path() / "props" / "Trash" / "Bottle" / "Bottle.prefab", projectFileListRead(dir.path() / "prefabs" / "Bullet.prefab"));
    projectFileListWrite(dir.path() / "trash" / "Can.lua", "-- Transition createMeshCollider\n");
    expectTheSame("folders named Trash and trash added");
    EXPECT_TRUE(listed("props/Trash/Bottle/Bottle.prefab"));
    EXPECT_TRUE(listed("trash/Can.lua"));

    projectFileListWrite(dir.path() / "trash" / "Can.lua", "-- Outline\n");
    fs::remove(dir.path() / "props" / "Trash" / "Bottle" / "Bottle.prefab");
    expectTheSame("written and deleted inside them");
    EXPECT_FALSE(listed("props/Trash/Bottle/Bottle.prefab"));

    // the old behaviour, for whoever wants it: the folder in Excluded Folders
    // (the watcher registers again without them; the list takes the new rules through findProjectFiles)
    project->setExcludedFolders({"docs", "**/Trash", "trash"});
    ASSERT_TRUE(FileWatchService::get().isAttached());
    ASSERT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(5000)));
    FileWatchService::get().pump(0.0);
    (void)project->findSceneFiles();
    projectFileListWrite(dir.path() / "props" / "Trash" / "Bin.prefab", projectFileListRead(dir.path() / "prefabs" / "Bullet.prefab"));
    expectTheSame("the Trash folders excluded");
    EXPECT_FALSE(listed("trash/Can.lua"));
    EXPECT_FALSE(listed("props/Trash/Bin.prefab"));
}

// An Excluded Folders change reaches every reader of the list from its next call, with no listing in
// between (owner decision 2026-12-06, found by #790): the model usage's background refresh and
// ProjectChecks' file lookup honour the new setting, and its undo
TEST_F(ProjectFileListTest, AnExcludedFoldersChangeReachesEveryReaderAtOnce) {
    ProjectFileList& list = *project->getProjectFileList();
    FileWatchService::get().pump(0.0);
    (void)list.files();
    ASSERT_TRUE(list.vouched());
    const auto readers = [&]() {
        ModelUsageIndex& index = ModelUsageIndex::get();
        testsupport::SingleBackgroundSlot background;
        if (!index.refreshInBackground(*project)) {
            background.drain();
            EXPECT_TRUE(index.refreshInBackground(*project));
        }
        return index.scriptReaders();
    };
    const auto checked = [&]() {
        const std::vector<fs::path> lua = ProjectChecks::findProjectFiles(dir.path(), {".lua"});
        return std::find(lua.begin(), lua.end(), dir.path() / "docs" / "notes.lua") != lua.end();
    };
    const auto reads = [](const std::vector<std::string>& scripts) {
        return std::any_of(scripts.begin(), scripts.end(), [](const std::string& s) { return s.rfind("docs/notes.lua", 0) == 0; });
    };
    EXPECT_FALSE(reads(readers()));
    EXPECT_FALSE(checked());

    // docs/ no longer excluded: the watcher registers again, then nothing lists before the readers
    ProjectSettingsValuesCmd include(project.get(), {{"editor.excluded_folders", mcp::Json::array()}}, "Change Excluded Folders");
    ASSERT_TRUE(include.execute()) << include.failure();
    ASSERT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(5000)));
    FileWatchService::get().pump(0.0);
    EXPECT_TRUE(reads(readers())) << "the background refresh reads the new setting";
    EXPECT_TRUE(checked()) << "ProjectChecks' lookup reads the new setting";

    include.undo();
    ASSERT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(5000)));
    FileWatchService::get().pump(0.0);
    EXPECT_FALSE(reads(readers())) << "undone: excluded again";
    EXPECT_FALSE(checked());
}

// Links (the nightly of 12-03:a folder moved and a link put in its place was listed under both
// names): the walk lists what a link leads to once, by its real path; a link arriving makes the list
// walk, a hard link is a file of its own, and once the links are gone the journal answers again
TEST_F(ProjectFileListTest, LinksAnswerAsAColdWalkDoes) {
    (void)project->getProjectFileList()->files();
    // a hard link: a second name of a file, listed as a file of its own by both
    std::error_code ec;
    fs::create_hard_link(dir.path() / "prefabs" / "Wheel.prefab", dir.path() / "prefabs" / "WheelHard.prefab", ec);
    ASSERT_FALSE(ec) << ec.message();
    expectTheSame("a hard link");
    EXPECT_TRUE(listed("prefabs/WheelHard.prefab"));

    // links: where this process may make them (Windows without the privilege may not)
    fs::create_symlink("Bullet.prefab", dir.path() / "prefabs" / "BulletLink.prefab", ec);
    if (ec) {
        std::fprintf(stderr, "no symbolic links here (%s): the hard link case only\n", ec.message().c_str());
        return;
    }
    expectTheSame("a file link", false);
    EXPECT_FALSE(listed("prefabs/BulletLink.prefab")) << "a file link is the file it leads to";

    // a folder moved and a link to it put in its place
    fs::rename(dir.path() / "levels", dir.path() / "levels_real");
    fs::create_directory_symlink("levels_real", dir.path() / "levels", ec);
    ASSERT_FALSE(ec) << ec.message();
    expectTheSame("a folder moved behind a link", false);
    EXPECT_NE(listed("levels/Models.scene"), listed("levels_real/Models.scene")) << "what a link leads to is listed once";

    // the link retargeted to another folder
    fs::create_directories(dir.path() / "levels_other");
    fs::copy_file(dir.path() / "levels_real" / "Models.scene", dir.path() / "levels_other" / "Other.scene");
    fs::remove(dir.path() / "levels");
    fs::create_directory_symlink("levels_other", dir.path() / "levels", ec);
    ASSERT_FALSE(ec) << ec.message();
    expectTheSame("the link retargeted", false);

    // the links removed: the journal answers again
    fs::remove(dir.path() / "levels");
    fs::remove(dir.path() / "prefabs" / "BulletLink.prefab");
    // (the first call walks, meets no link, and the journal follows on from that walk)
    FileWatchService::get().pump(0.0);
    (void)project->getProjectFileList()->files();
    expectTheSame("the links removed");
    EXPECT_TRUE(listed("levels_real/Models.scene"));
}

// A watcher overflow (inotify's queue, ReadDirectoryChangesW's buffer, FSEvents' MustScanSubDirs,
// UserDropped and KernelDropped) loses events: the service rescans against its index on its own
// thread and journals what it found; the list follows that, without a walk, and vouches again
TEST_F(ProjectFileListTest, DroppedEventsCostNoWalk) {
    ProjectFileList& list = *project->getProjectFileList();
    FileWatchService::get().pump(0.0);
    (void)list.files();
    ASSERT_TRUE(list.vouched());
    const size_t walks = list.stats().walks;

    FileWatchService& watcher = FileWatchService::get();
    watcher.setSuppressDeliveryForTesting(true);
    projectFileListWrite(dir.path() / "scripts" / "Lost.lua", "-- its event is dropped\n");
    fs::remove(dir.path() / "prefabs" / "Bullet.prefab");
    (void)watcher.flush(std::chrono::milliseconds(500));
    watcher.injectOverflowForTesting();
    watcher.setSuppressDeliveryForTesting(false);

    FileWatchService::get().pump(0.0);
    EXPECT_TRUE(listed("scripts/Lost.lua"));
    EXPECT_FALSE(listed("prefabs/Bullet.prefab"));
    EXPECT_TRUE(list.vouched());
    EXPECT_EQ(list.stats().walks, walks) << "the service's rescan, not a walk of the list";
    EXPECT_GE(watcher.stats().overflows, 1u);
}

// Every closed scene read in one pass reads the same prefabs: gathered once, the keys are those
// each scene's own gathering gives (a pass of one scene per call)
TEST(ProjectFileListShaderKeys, ClosedScenesReadTogetherAsOneByOne) {
    ensureEngine();
    std::map<std::string, std::set<ShaderKey>> together, oneByOne;
    for (bool batched : {true, false}) {
        jasperengine::test::TestTempDir dir{batched ? "closed-keys-together" : "closed-keys-one-by-one"};
        projectFileListFixture(dir.path());
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        ASSERT_TRUE(project->loadProject(dir.path(), false));
        if (batched) {
            ASSERT_TRUE(project->refreshClosedSceneShaderKeys().complete());
        } else {
            ShaderListLimit one;
            one.maxScenes = 1;
            for (int i = 0; i < 10 && !project->refreshClosedSceneShaderKeys(one).complete(); i++) {}
        }
        std::map<std::string, std::set<ShaderKey>>& keys = batched ? together : oneByOne;
        for (const SceneProject& scene : project->getScenes()) {
            if (!scene.scene) keys[scene.name] = scene.shaderKeys;
        }
        closeProject(*project);
    }
    ASSERT_EQ(together.size(), 2u);
    EXPECT_FALSE(together.begin()->second.empty());
    EXPECT_EQ(together, oneByOne);
}

// Opt-in (`--gtest_also_run_disabled_tests`): a project of the Arcade port's size (17,831 entries:
// 945 folders, 1,189 scripts, 80 prefabs, 41 scenes, images) and a session of 60 editor frames,
// each asking what the shader keys, the UI effects' Lua scan and the model usage index ask, a
// file written every tenth frame. Prints the list's whole-project walks and the slowest frame,
// with the watcher (the journal) and without it (a walk per call, as before #515)
TEST(ProjectFileListBench, DISABLED_APortSizedSession) {
    ensureEngine();
    for (bool watched : {false, true}) {
        jasperengine::test::TestTempDir dir{watched ? "port-sized-watched" : "port-sized-walked"};
        projectFileListFixture(dir.path());
        size_t entries = 0;
        for (int folder = 0; folder < 940; folder++) {
            const fs::path base = dir.path() / "assets" / ("pack" + std::to_string(folder / 40)) / ("set" + std::to_string(folder));
            for (int file = 0; file < 17; file++) {
                const int n = folder * 17 + file;
                const std::string name = n < 1189 ? "s" + std::to_string(n) + ".lua" : "i" + std::to_string(n) + ".png";
                projectFileListWrite(base / name, n < 1189 ? "return {}\n" : "png");
                entries++;
            }
            entries++;
        }
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        ASSERT_TRUE(project->loadProject(dir.path(), false));
        HotReloadService& service = HotReloadService::get();
        if (watched) {
            service.startWatching(*project);
            ASSERT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(10000)));
        }
        ProjectFileList& list = *project->getProjectFileList();
        SceneProject* main = nullptr;
        for (SceneProject& scene : project->getScenes()) {
            if (scene.scene) main = &scene;
        }
        ASSERT_NE(main, nullptr);
        ModelUsageIndex usage;
        (void)list.files();
        const size_t walksBefore = list.stats().walks;
        double slowest = 0.0;
        for (int frame = 0; frame < 60; frame++) {
            if (frame % 10 == 0) projectFileListWrite(dir.path() / "scripts" / ("w" + std::to_string(frame) + ".lua"), "return {}\n");
            const auto start = std::chrono::steady_clock::now();
            FileWatchService::get().pump(0.0);
            std::set<ShaderKey> keys;
            project->collectRequiredShaderKeys(main, keys);
            (void)ProjectChecks::findProjectFiles(dir.path(), {".lua"});
            usage.refresh(*project);
            slowest = std::max(slowest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        std::printf("[port-sized] %s: %zu entries, 60 frames: %zu whole-project walks of the list, slowest frame %.1f ms, vouched %d\n",
                    watched ? "watched" : "walked", entries, list.stats().walks - walksBefore, slowest, list.vouched() ? 1 : 0);
        if (watched) service.stopWatching();
        closeProject(*project);
    }
}

}  // namespace ProjectFileListTest_cpp
