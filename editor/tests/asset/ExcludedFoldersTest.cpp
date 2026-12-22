// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Excluded Folders (docs/specs/excluded-folders.md, issue #515): the predicate, and every shared
// walker of a project honouring it on a project whose excluded folder holds images, a scene and a
// script: no asset identity (no .meta written), not listed, not found, not searched. The setting
// applies at once and undoes as one step.

#include "asset/AssetTypes.h"
#include "asset/ExcludedFolders.h"

#include "Project.h"
#include "Stream.h"
#include "command/type/ProjectSettingsValuesCmd.h"
#include "io/watch/FileWatcher.h"
#include "jobs/Primitives.h"
#include "mcp/McpAutoSync.h"
#include "procmat/ProceduralBake.h"
#include "spritenormals/SpriteNormalsCheck.h"
#include "spritenormals/SpriteNormalsRecipe.h"
#include "texsynth/SynthesisRecipe.h"
#include "../command/UndoFakeCommand.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"
#include "util/AssetDatabase.h"
#include "util/ProjectChecks.h"

#include "yaml-cpp/yaml.h"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace jasperengine::editor {

    struct AssetSearchIndexTestAccess {
        static void finishFolderWalk(AssetSearchIndex& index) {
            if (index.walking) index.folderWalk.wait();
            index.refresh();
        }
    };

}

namespace ExcludedFoldersTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace {

    // the predicate is process-wide: every test leaves it empty
    struct ExcludedFoldersReset {
        ExcludedFoldersReset() { ExcludedFolders::clear(); }
        ~ExcludedFoldersReset() { ExcludedFolders::clear(); }
    };

    // a 1x1 PNG
    const unsigned char kPng[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01,
        0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44, 0x41,
        0x54, 0x78, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0, 0x1F, 0x00, 0x05, 0x00, 0x01, 0xFF, 0xA6, 0x05, 0x6B, 0x53, 0x00, 0x00,
        0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};

    void writeBytes(const fs::path& path, const void* data, size_t size) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    }

    void writeText(const fs::path& path, const std::string& text) {
        writeBytes(path, text.data(), text.size());
    }

    size_t countMetas(const fs::path& folder) {
        size_t count = 0;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().extension() == ".meta") count++;
        }
        return count;
    }

    bool hasPath(const std::vector<fs::path>& paths, const std::string& relative) {
        for (const fs::path& path : paths) {
            if (path.generic_string().find(relative) != std::string::npos) return true;
        }
        return false;
    }

}

TEST(ExcludedFolders, FoldersFilesAndGlobs) {
    ExcludedFoldersReset reset;
    const fs::path root = fs::temp_directory_path() / "je-excluded-root";
    EXPECT_FALSE(ExcludedFolders::isExcluded(root / "docs")) << "none until a project sets some";
    ExcludedFolders::set(root, {"docs", "tools/**", "assets/raw/*.psd", "notes/"});

    // a plain folder names itself and everything below it
    EXPECT_TRUE(ExcludedFolders::isExcluded(root / "docs"));
    EXPECT_TRUE(ExcludedFolders::isExcluded(root / "docs" / "shots" / "a.png"));
    EXPECT_TRUE(ExcludedFolders::isExcludedRelative("docs/shots"));
    EXPECT_FALSE(ExcludedFolders::isExcludedRelative("docsx/a.png"));
    EXPECT_FALSE(ExcludedFolders::isExcludedRelative("assets/docs/a.png")) << "project-relative: docs at the root only";
    // ** covers the folder itself, a trailing '/' is the same folder
    EXPECT_TRUE(ExcludedFolders::isExcluded(root / "tools"));
    EXPECT_TRUE(ExcludedFolders::isExcludedRelative("tools/android/ic_launcher.png"));
    EXPECT_TRUE(ExcludedFolders::isExcludedRelative("notes/today.md"));
    // a file glob
    EXPECT_TRUE(ExcludedFolders::isExcludedRelative("assets/raw/hero.psd"));
    EXPECT_FALSE(ExcludedFolders::isExcludedRelative("assets/raw/hero.png"));
    // the root and a relative "." are never excluded
    EXPECT_FALSE(ExcludedFolders::isExcluded(root));
    EXPECT_FALSE(ExcludedFolders::isExcludedRelative("."));
    EXPECT_FALSE(ExcludedFolders::isExcludedRelative(""));
    // what covers a path, for the messages
    EXPECT_EQ(ExcludedFolders::coveringGlob(root / "docs" / "a.png"), "docs");
    EXPECT_EQ(ExcludedFolders::coveringGlob(root / "assets" / "a.png"), "");
    EXPECT_EQ(ExcludedFolders::globs(), (std::vector<std::string>{"docs", "tools/**", "assets/raw/*.psd", "notes"}));
}

TEST(ExcludedFolders, NothingOutsideTheProject) {
    ExcludedFoldersReset reset;
    const fs::path root = fs::temp_directory_path() / "je-excluded-root";
    ExcludedFolders::set(root, {"docs"});
    // another tree (an export's staging, an SDK) holding a folder of the same name
    EXPECT_FALSE(ExcludedFolders::isExcluded(fs::temp_directory_path() / "je-excluded-other" / "docs"));
    EXPECT_FALSE(ExcludedFolders::isExcluded(fs::temp_directory_path() / "je-excluded-root-2" / "docs"));
    EXPECT_FALSE(ExcludedFolders::isExcludedRelative("../docs"));
    const uint64_t before = ExcludedFolders::version();
    ExcludedFolders::clear();
    EXPECT_GT(ExcludedFolders::version(), before) << "a listing knows it must list again";
    EXPECT_FALSE(ExcludedFolders::isExcluded(root / "docs"));
}

// walkers read it on worker threads while the main thread replaces it: the replacing starts once
// every reader has read, and goes on until each has read READS_DURING more times (a fixed count of
// replacements could end before a reader was ever scheduled, #821's run). Every answer is one of
// the two states, never a torn one
TEST(ExcludedFolders, ReplacedWhileWalkersRead) {
    ExcludedFoldersReset reset;
    const fs::path root = fs::temp_directory_path() / "je-excluded-root";
    constexpr int READERS = 4;
    constexpr int READS_DURING = 200;
    std::atomic<size_t> torn{0};
    jobs::Semaphore ready;
    std::array<jobs::Semaphore, READERS> start;
    std::vector<std::thread> readers;
    for (int r = 0; r < READERS; r++) {
        readers.emplace_back([&, r]() {
            for (int round = 0; round <= READS_DURING; ++round) {
                if (round > 0) start[r].acquire();
                (void)ExcludedFolders::isExcluded(root / "docs" / "a.png");
                const std::string glob = ExcludedFolders::coveringGlob(root / "tools");
                if (!glob.empty() && glob != "tools") torn++;
                ready.release();
            }
        });
    }
    for (int round = 0; round < READS_DURING; ++round) {
        // Release all four readers to race this replacement before starting the next round.
        for (int r = 0; r < READERS; ++r) ready.acquire();
        for (auto& reader : start) reader.release();
        if (round % 2) ExcludedFolders::set(root, {"docs", "tools"});
        else ExcludedFolders::clear();
    }
    for (auto& thread : readers) thread.join();
    EXPECT_EQ(torn.load(), 0u) << "an answer neither state gives";
}

TEST(ExcludedFolders, ProjectYamlEntries) {
    // an old project has none
    EXPECT_TRUE(Stream::decodeExcludedFolders(YAML::Load("name: Old\nassetsDir: assets\n")).empty());
    // invalid entries are left out (and said), duplicates once
    const std::vector<std::string> read = Stream::decodeExcludedFolders(YAML::Load(
        "excludedFolders:\n  - docs\n  - /abs\n  - ../up\n  - tools/**\n  - docs\n  - a\\\\b\n"));
    EXPECT_EQ(read, (std::vector<std::string>{"docs", "tools/**"}));
    EXPECT_TRUE(Stream::decodeExcludedFolders(YAML::Load("excludedFolders: docs\n")).empty()) << "not a list: ignored";
}

namespace {

    // tools/fixtures/prefab-runtime with docs/ (images, a scene, a script) and tools/x.png beside
    // its assets, loaded as the editor loads a project
    class ExcludedFoldersProject : public ::testing::Test {
    protected:
        UndoStatics statics;
        ExcludedFoldersReset reset;
        jasperengine::test::TestTempDir dir{"excluded-folders"};
        std::unique_ptr<Project> project;

        void SetUp() override {
            fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing);
            writeBytes(dir.path() / "docs" / "shot.png", kPng, sizeof(kPng));
            writeBytes(dir.path() / "docs" / "deep" / "inner.png", kPng, sizeof(kPng));
            writeText(dir.path() / "docs" / "Notes.scene", "id: 9099\nname: Notes\nsceneType: scene_3d\nentities: []\n");
            writeText(dir.path() / "docs" / "helper.lua", "return {}\n");
            writeBytes(dir.path() / "tools" / "kept.png", kPng, sizeof(kPng));
            // Only the folder walk discovers this directory. The asset records imply all non-empty parents.
            fs::create_directories(dir.path() / "tools" / "empty");
            writeBytes(dir.path() / "assets" / "excludedtest" / "kept.png", kPng, sizeof(kPng));
            std::ofstream yaml(dir.path() / "project.yaml", std::ios::app);
            yaml << "excludedFolders:\n  - docs\n";
        }
        void load() {
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
        }
        void TearDown() override {
            if (project) closeProject(*project);
            project.reset();
        }
        std::string guidOf(const std::string& relative) {
            return project->getAssetDatabase().getGuid(relative);
        }
    };

}

TEST_F(ExcludedFoldersProject, NoWalkerEntersIt) {
    load();
    ASSERT_EQ(project->getExcludedFolders(), std::vector<std::string>{"docs"});
    EXPECT_TRUE(ExcludedFolders::isExcluded(dir.path() / "docs"));

    // the asset database: no identity there, none written; the folders beside it as before
    EXPECT_TRUE(guidOf("docs/shot.png").empty());
    EXPECT_TRUE(guidOf("docs/deep/inner.png").empty());
    EXPECT_EQ(countMetas(dir.path() / "docs"), 0u) << "no .meta written into an excluded folder";
    EXPECT_FALSE(guidOf("tools/kept.png").empty()) << "only what the setting names is left out";
    EXPECT_FALSE(guidOf("assets/excludedtest/kept.png").empty());
    bool listed = false;
    project->getAssetDatabase().forEachAsset([&](const AssetDatabase::AssetInfo& info) {
        if (info.path.rfind("docs/", 0) == 0) listed = true;
    });
    EXPECT_FALSE(listed);

    // the shared walkers: the scene, the script and the images are not found
    const std::vector<fs::path> scenes = project->findSceneFiles();
    EXPECT_FALSE(hasPath(scenes, "docs/Notes.scene"));
    const std::vector<fs::path> luas = ProjectChecks::findProjectFiles(dir.path(), {".lua"});
    EXPECT_FALSE(hasPath(luas, "docs/helper.lua"));
    const std::vector<fs::path> images = ProjectChecks::findProjectFiles(dir.path(), {".png"});
    EXPECT_FALSE(hasPath(images, "docs/"));
    EXPECT_TRUE(hasPath(images, "tools/kept.png"));
    EXPECT_TRUE(project->isNonAssetDir(dir.path() / "docs"));
    EXPECT_TRUE(Project::isNonAssetTopLevelDir("docs"));
    EXPECT_TRUE(ProjectChecks::isInSkippedDir("docs/deep/inner.png"));
    EXPECT_FALSE(ProjectChecks::isInSkippedDir("tools/kept.png"));

    // the search index: the folders it walks and the records it builds
    AssetSearchIndex& search = project->getAssetSearchIndex();
    AssetSearchIndexTestAccess::finishFolderWalk(search);
    ASSERT_NE(search.findByPath("tools/empty"), nullptr);
    EXPECT_EQ(search.findByPath("docs"), nullptr);
    EXPECT_EQ(search.findByPath("docs/shot.png"), nullptr);
}

// One rule for the folders no walk enters (owner decision 2026-12-06, found by #790): build and
// node_modules as written, at any depth, and hidden names. The asset database, the shared walkers,
// the file watcher and the MCP auto-sync agree on each folder; Build/ and BUILD/ are asset folders
TEST_F(ExcludedFoldersProject, EveryWalkerLeavesOutTheSameFolders) {
    struct Case {
        const char* folder;   // the folder that decides, project-relative
        bool left;
    };
    // (each spelling in its own parent: macOS and Windows folder names ignore case)
    const std::vector<Case> cases = {{"node_modules", true}, {"assets/node_modules", true}, {"build", true},
                                     {"assets/level/build", true}, {"art/Build", false}, {"assets/BUILD", false},
                                     {"tools/Node_Modules", false}, {"assets/builder", false}};
    for (const Case& c : cases) writeBytes(dir.path() / c.folder / "deep" / "pad.png", kPng, sizeof(kPng));
    load();
    const std::vector<fs::path> images = ProjectChecks::findProjectFiles(dir.path(), {".png"});
    for (const Case& c : cases) {
        const fs::path folder = dir.path() / c.folder;
        const std::string file = std::string(c.folder) + "/deep/pad.png";
        EXPECT_EQ(guidOf(file).empty(), c.left) << file << ": the asset database";
        EXPECT_EQ(!hasPath(images, file), c.left) << file << ": ProjectChecks' walk";
        EXPECT_EQ(ProjectChecks::isInSkippedDir(file), c.left) << file;
        EXPECT_EQ(AssetTypes::isSkippedDirectoryAt(folder), c.left) << c.folder;
        EXPECT_EQ(project->isNonAssetDir(folder), c.left) << c.folder;
        EXPECT_EQ(watch::isExcludedPath(dir.path(), folder / "deep" / "pad.png"), c.left) << file << ": the file watcher";
        EXPECT_EQ(mcp::McpAutoSync::isSkippedDirName(folder.filename().string()), c.left) << c.folder << ": the MCP auto-sync";
    }
}

// The recorder's Recordings at the project's top holds no assets (S27 R31, owner decision
// 2026-12-08): a take's sidecar and an image sequence's frames get no identity and no .meta, and are
// not listed or searched; a .meta an older editor wrote there stays as it is, unread. A Recordings
// folder deeper down is the user's asset folder
TEST_F(ExcludedFoldersProject, RecordingsHoldNoAssets) {
    writeText(dir.path() / "Recordings" / "Main_001.mp4.recording.json", "{\"frames\": 30}\n");
    writeBytes(dir.path() / "Recordings" / "Main_002" / "frame_0000.png", kPng, sizeof(kPng));
    writeBytes(dir.path() / "Recordings" / "Input" / "run" / "frame_0001.png", kPng, sizeof(kPng));
    writeBytes(dir.path() / "Recordings" / "old.png", kPng, sizeof(kPng));
    const std::string oldMeta = "metaVersion: 1\nguid: 0123456789abcdef0123456789abcdef\n";
    writeText(dir.path() / "Recordings" / "old.png.meta", oldMeta);
    writeBytes(dir.path() / "assets" / "Recordings" / "clip.png", kPng, sizeof(kPng));
    load();

    for (const char* file : {"Recordings/Main_001.mp4.recording.json", "Recordings/Main_002/frame_0000.png",
                             "Recordings/Input/run/frame_0001.png", "Recordings/old.png"}) {
        EXPECT_TRUE(guidOf(file).empty()) << file;
        EXPECT_EQ(AssetTypes::find(file, "assets"), nullptr) << file;
    }
    EXPECT_FALSE(guidOf("assets/Recordings/clip.png").empty()) << "a Recordings folder below the top is an asset folder";
    project->refreshAssetDatabase(true);
    EXPECT_EQ(countMetas(dir.path() / "Recordings"), 1u) << "no .meta written there; the old one stays";
    {
        std::ifstream in(dir.path() / "Recordings" / "old.png.meta");
        EXPECT_EQ(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), oldMeta);
    }
    EXPECT_FALSE(project->getAssetDatabase().contains("0123456789abcdef0123456789abcdef")) << "the old .meta is not read";
    bool listed = false;
    project->getAssetDatabase().forEachAsset([&](const AssetDatabase::AssetInfo& info) {
        if (info.path.rfind("Recordings/", 0) == 0) listed = true;
    });
    EXPECT_FALSE(listed);

    // every walker gives the same answer, at the top only
    EXPECT_TRUE(AssetTypes::isSkippedDirectoryAt(dir.path() / "Recordings"));
    EXPECT_FALSE(AssetTypes::isSkippedDirectoryAt(dir.path() / "assets" / "Recordings"));
    EXPECT_TRUE(project->isNonAssetDir(dir.path() / "Recordings"));
    EXPECT_TRUE(ProjectChecks::isInSkippedDir("Recordings/Main_002/frame_0000.png"));
    EXPECT_FALSE(ProjectChecks::isInSkippedDir("assets/Recordings/clip.png"));
    // (ProjectChecks::findProjectFiles enters the top's Recordings and EditorSettings on purpose: its
    // rule leaves out only the hidden, build and Excluded folders, so the checks see the libraries)
    EXPECT_TRUE(hasPath(ProjectChecks::findProjectFiles(dir.path(), {".png"}), "assets/Recordings/clip.png"));
    AssetSearchIndex& search = project->getAssetSearchIndex();
    AssetSearchIndexTestAccess::finishFolderWalk(search);
    ASSERT_NE(search.findByPath("tools/empty"), nullptr);
    ASSERT_NE(search.findByPath("assets/Recordings"), nullptr);
    EXPECT_EQ(search.findByPath("Recordings"), nullptr);
    EXPECT_EQ(search.findByPath("Recordings/Main_002"), nullptr);
}

// The per-file checks of assets (a PNG's embedded recipe: Texture Synthesis, Sprite Normals,
// procedural bakes) open none of a recording's frames (owner decision 2026-12-08): findProjectFiles
// lists them, and a take can hold thousands. Each frame carries a garbled recipe of every generator,
// so a frame looked at is counted or reported; the same PNG among the assets is (the control)
TEST(ExcludedFolders, RecordedFramesAreNotChecked) {
    ExcludedFoldersReset reset;
    jasperengine::test::TestTempDir dir{"recorded-frames-checks"};
    std::vector<uint8_t> png(kPng, kPng + sizeof(kPng));
    for (const char* keyword : {texsynth::kRecipeKeyword, spritenormals::kRecipeKeyword, procmat::BAKE_RECIPE_KEYWORD}) {
        std::vector<uint8_t> out;
        std::string error;
        ASSERT_TRUE(texsynth::insertRecipeChunk(png, "not json", out, error, keyword)) << error;
        png = std::move(out);
    }
    writeBytes(dir.path() / "assets" / "garbled.png", png.data(), png.size());
    writeBytes(dir.path() / "assets" / "Recordings" / "clip.png", png.data(), png.size());
    const auto underRecordings = [](const std::vector<ProjectChecks::Finding>& findings) {
        size_t count = 0;
        for (const ProjectChecks::Finding& finding : findings) count += finding.path.rfind("Recordings/", 0) == 0 ? 1 : 0;
        return count;
    };
    const ProjectChecks::SynthesisCheck synthesisBefore = ProjectChecks::checkSynthesisRecipes(dir.path(), {});
    const spritenormals::NormalsCheck normalsBefore = spritenormals::checkSpriteNormals(dir.path(), {});
    const procmat::MaterialsCheck bakesBefore = procmat::checkMaterials(dir.path(), {});
    ASSERT_EQ(synthesisBefore.pngs, 2u) << "the control: both asset PNGs are looked at";
    ASSERT_FALSE(bakesBefore.findings.empty()) << "the control: a garbled bake recipe is reported";

    constexpr int FRAMES = 40;
    for (int i = 0; i < FRAMES; i++) {
        writeBytes(dir.path() / "Recordings" / "Main_001" / ("frame_" + std::to_string(i) + ".png"), png.data(), png.size());
    }
    ASSERT_EQ(ProjectChecks::findProjectFiles(dir.path(), {".png"}).size(), 2u + FRAMES) << "the walk itself lists them";
    const ProjectChecks::SynthesisCheck synthesis = ProjectChecks::checkSynthesisRecipes(dir.path(), {});
    EXPECT_EQ(synthesis.pngs, synthesisBefore.pngs) << "Texture Synthesis looked at a recorded frame";
    EXPECT_EQ(synthesis.findings.size(), synthesisBefore.findings.size());
    EXPECT_EQ(underRecordings(synthesis.findings), 0u);
    const spritenormals::NormalsCheck normals = spritenormals::checkSpriteNormals(dir.path(), {});
    EXPECT_EQ(normals.recipes, normalsBefore.recipes) << "Sprite Normals looked at a recorded frame";
    EXPECT_EQ(normals.findings.size(), normalsBefore.findings.size());
    EXPECT_EQ(underRecordings(normals.findings), 0u);
    const procmat::MaterialsCheck bakes = procmat::checkMaterials(dir.path(), {});
    EXPECT_EQ(bakes.findings.size(), bakesBefore.findings.size()) << "the bake check looked at a recorded frame";
    EXPECT_EQ(underRecordings(bakes.findings), 0u);
}

// The setting through its row (the Project Settings window and set_project_settings): applied at
// once, one undo step, project.yaml written; its .meta files never deleted
TEST_F(ExcludedFoldersProject, ChangedAtOnceAndUndone) {
    load();
    ProjectSettingsValuesCmd include(project.get(), {{"editor.excluded_folders", mcp::Json::array()}}, "Change Excluded Folders");
    ASSERT_TRUE(include.execute()) << include.failure();
    EXPECT_TRUE(project->getExcludedFolders().empty());
    EXPECT_FALSE(ExcludedFolders::isExcluded(dir.path() / "docs"));
    project->refreshAssetDatabase(true);
    EXPECT_FALSE(guidOf("docs/shot.png").empty()) << "a folder no longer excluded gets identity";
    EXPECT_GT(countMetas(dir.path() / "docs"), 0u);
    {
        std::ifstream yaml(dir.path() / "project.yaml");
        const std::string text((std::istreambuf_iterator<char>(yaml)), std::istreambuf_iterator<char>());
        EXPECT_EQ(text.find("excludedFolders"), std::string::npos) << "none written when empty";
    }

    include.undo();
    EXPECT_EQ(project->getExcludedFolders(), std::vector<std::string>{"docs"});
    EXPECT_TRUE(ExcludedFolders::isExcluded(dir.path() / "docs"));
    const size_t metasLeft = countMetas(dir.path() / "docs");
    project->refreshAssetDatabase(true);
    EXPECT_TRUE(guidOf("docs/shot.png").empty()) << "excluded again: out of the database";
    EXPECT_EQ(countMetas(dir.path() / "docs"), metasLeft) << "the .meta files written meanwhile stay (never deleted)";
    YAML::Node written = YAML::LoadFile((dir.path() / "project.yaml").string());
    ASSERT_TRUE(written["excludedFolders"].IsSequence());
    EXPECT_EQ(written["excludedFolders"][0].as<std::string>(), "docs");

    // a refused entry changes nothing
    ProjectSettingsValuesCmd bad(project.get(), {{"editor.excluded_folders", mcp::Json::array({"../outside"})}}, "Change Excluded Folders");
    EXPECT_FALSE(bad.execute());
    EXPECT_NE(bad.failure().find("leaves the project folder"), std::string::npos) << bad.failure();
    EXPECT_EQ(project->getExcludedFolders(), std::vector<std::string>{"docs"});
}

// the editor's poll walks on a worker: a walk from before the setting changed still lists the
// folder's files, which are no assets any more when it is applied
TEST_F(ExcludedFoldersProject, AWalkFromBeforeTheChange) {
    load();
    project->setExcludedFolders({});
    project->refreshAssetDatabase(true);
    ASSERT_FALSE(guidOf("docs/shot.png").empty());
    const size_t metas = countMetas(dir.path() / "docs");
    AssetDatabase& database = project->getAssetDatabase();
    const AssetDatabase::DiskScan scan = database.scanDisk();
    ASSERT_TRUE(scan.valid);

    project->setExcludedFolders({"docs"});
    database.refresh(scan);
    EXPECT_TRUE(guidOf("docs/shot.png").empty()) << "left the database like a deleted file";
    EXPECT_TRUE(guidOf("docs/deep/inner.png").empty());
    EXPECT_FALSE(guidOf("tools/kept.png").empty());
    EXPECT_EQ(countMetas(dir.path() / "docs"), metas) << "its .meta files stay";
}

// a project without the key loads as before: nothing excluded, nothing written
TEST(ExcludedFoldersOldProject, LoadsUnchanged) {
    UndoStatics statics;
    ExcludedFoldersReset reset;
    jasperengine::test::TestTempDir dir{"excluded-folders-old"};
    fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
             fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    writeBytes(dir.path() / "docs" / "shot.png", kPng, sizeof(kPng));
    auto project = std::make_unique<Project>();
    project->setSkipProjectLock(true);
    ASSERT_TRUE(project->loadProject(dir.path(), false));
    EXPECT_TRUE(project->getExcludedFolders().empty());
    EXPECT_FALSE(ExcludedFolders::isExcluded(dir.path() / "docs"));
    EXPECT_FALSE(project->getAssetDatabase().getGuid("docs/shot.png").empty()) << "as before the setting existed";
    EXPECT_FALSE(Stream::encodeProject(project.get())["excludedFolders"]) << "no key written for an old project";
    closeProject(*project);
}

}  // namespace ExcludedFoldersTest_cpp
