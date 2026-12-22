// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A scene's String Tables (docs/specs/content-bundles.md R48): an optional list in the scene file
// (none in a scene saved before it, no version bump), edited through one undoable command, seen by
// the dependency index in a saved file and in an open scene, and kept when a table is renamed.

#include <gtest/gtest.h>

#include "Project.h"
#include "Scene.h"
#include "Stream.h"
#include "asset/AssetIndex.h"
#include "asset/AssetRefSchema.h"
#include "command/CommandHistory.h"
#include "command/type/RenameFileCmd.h"
#include "command/type/SceneStringTablesCmd.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"
#include "util/AssetDatabase.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace SceneStringTablesTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    const Guid kUiGuid = Guid::parse("5c1a0000000000000000000000000001");
    const Guid kArcadeGuid = Guid::parse("5c1a0000000000000000000000000002");

    void writeTable(const fs::path& file, const Guid& guid, const std::string& ns) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << "{\n  \"format\": \"jasperengine.stringtable\",\n  \"version\": 1,\n  \"guid\": \"" << guid.str()
                                              << "\",\n  \"namespace\": \"" << ns
                                              << "\",\n  \"source_language\": \"en\",\n  \"entries\": [{\"key\": \"a\", \"text\": \"A\"}]\n}\n";
    }

    // a project with two String Tables and a saved scene, Arcade
    struct TablesProject {
        jasperengine::test::TestTempDir dir{"scene-string-tables"};
        Project project;
        uint32_t arcade = 0;

        void open() {
            editor::test::ensureEngine();
            std::ofstream(dir.path() / "project.yaml") << "name: Box\n";
            writeTable(dir.path() / "assets" / "l10n" / "ui.stringtable", kUiGuid, "ui");
            writeTable(dir.path() / "assets" / "l10n" / "arcade.stringtable", kArcadeGuid, "arcade");
            project.setSkipProjectLock(true);
            ASSERT_TRUE(project.loadProject(dir.path(), false));
            project.refreshAssetDatabase(true);
            std::string error;
            arcade = project.createSceneNow("Arcade", SceneType::SCENE_2D, "scenes/Arcade.scene", false, UnsavedChoice::Discard, &error);
            ASSERT_NE(arcade, NULL_PROJECT_SCENE) << error;
        }

        SceneProject& scene() { return *project.getScene(arcade); }
        Guid sceneGuid() const { return project.getAssetDatabase().getAssetGuid(project.getScene(arcade)->filepath); }

        ~TablesProject() { editor::test::closeProject(project); }
    };

    bool hasTableEdge(const std::vector<DepEdge>& edges, const Guid& table, const std::string& field) {
        return std::any_of(edges.begin(), edges.end(), [&](const DepEdge& edge) {
            return edge.target == table && edge.field == field && edge.kind == DepEdgeKind::SceneSettings && edge.expected == AssetType::StringTable;
        });
    }

}

TEST(SceneStringTables, RoundTripInTheSceneFile) {
    editor::test::ensureEngine();
    Scene scene;
    SceneProject written;
    written.id = 7101;
    written.name = "Arcade";
    written.sceneType = SceneType::SCENE_2D;
    written.scene = &scene;
    const YAML::Node plain = Stream::encodeSceneProject(nullptr, &written);
    EXPECT_FALSE(plain["stringTables"]) << "a scene without String Tables saves as one from before them";
    EXPECT_FALSE(plain["stringTablesGuid"]);

    written.stringTables = {AssetRef("assets/l10n/arcade.stringtable", kArcadeGuid), AssetRef("assets/l10n/ui.stringtable", kUiGuid)};
    const YAML::Node node = Stream::encodeSceneProject(nullptr, &written);
    ASSERT_TRUE(node["stringTables"].IsSequence());
    EXPECT_EQ(node["stringTables"][0].as<std::string>(), "assets/l10n/arcade.stringtable");
    EXPECT_EQ(node["stringTablesGuid"][1].as<std::string>(), kUiGuid.str());

    SceneProject read;
    read.stringTables = {AssetRef("left/over.stringtable")};
    Stream::decodeSceneProject(&read, YAML::Load(YAML::Dump(node)), false);
    EXPECT_EQ(read.stringTables, written.stringTables);
    // a file without the keys reads as none, even into a scene that held some
    Stream::decodeSceneProject(&read, YAML::Load(YAML::Dump(plain)), false);
    EXPECT_TRUE(read.stringTables.empty());
}

// The closed-file extractor (the dependency index of saved scenes) and the open scene's edges
TEST(SceneStringTables, TheDependencyIndexSeesThem) {
    TablesProject p;
    p.open();
    p.scene().stringTables = {AssetRef("assets/l10n/arcade.stringtable", kArcadeGuid)};

    std::vector<AssetRefFound> found;
    AssetRefSchema::extractDocumentRefs(Stream::encodeSceneProject(&p.project, &p.scene()), false,
                                        [&found](const AssetRefFound& ref) { found.push_back(ref); });
    const auto table = std::find_if(found.begin(), found.end(), [](const AssetRefFound& ref) { return ref.ref.guid == kArcadeGuid; });
    ASSERT_NE(table, found.end());
    EXPECT_EQ(table->site.locator(table->scope), "scene/stringTables[0]");
    EXPECT_EQ(table->site.expected, AssetType::StringTable);
    EXPECT_EQ(table->site.kind, DepEdgeKind::SceneSettings);
    EXPECT_EQ(table->ref.path, "assets/l10n/arcade.stringtable");

    std::unordered_map<Guid, std::vector<DepEdge>> memory;
    p.project.collectMemoryEdges(memory);
    EXPECT_TRUE(hasTableEdge(memory[p.sceneGuid()], kArcadeGuid, "scene/stringTables[0]")) << "the open scene's unsaved list";

    ASSERT_TRUE(p.project.saveSceneNow(p.arcade));
    AssetIndex& index = p.project.getAssetIndex();
    index.waitUntilReady();
    index.updateReferrer("scenes/Arcade.scene");
    EXPECT_TRUE(hasTableEdge(index.fileEdgesOf(p.sceneGuid()), kArcadeGuid, "scene/stringTables[0]")) << "the saved file's";
}

TEST(SceneStringTables, EditsAreUndoable) {
    TablesProject p;
    p.open();
    AssetRef ui;
    AssetRef arcadeTable;
    std::string error;
    ASSERT_TRUE(SceneStringTablesCmd::tableRef(p.project, "assets/l10n/ui.stringtable", ui, error)) << error;
    ASSERT_TRUE(SceneStringTablesCmd::tableRef(p.project, kArcadeGuid.str(), arcadeTable, error)) << error;
    EXPECT_EQ(ui.guid, kUiGuid);
    EXPECT_EQ(arcadeTable.path, "assets/l10n/arcade.stringtable");
    EXPECT_FALSE(SceneStringTablesCmd::tableRef(p.project, "scenes/Arcade.scene", ui, error));
    EXPECT_NE(error.find("is not a String Table"), std::string::npos) << error;

    p.scene().isModified = false;
    SceneStringTablesCmd set(&p.project, p.arcade, {arcadeTable, ui});
    ASSERT_TRUE(set.execute());
    EXPECT_EQ(p.scene().stringTables, (std::vector<AssetRef>{arcadeTable, ui}));
    EXPECT_TRUE(p.scene().isModified);
    EXPECT_FALSE(set.isNoOp());
    set.undo();
    EXPECT_TRUE(p.scene().stringTables.empty());
    EXPECT_FALSE(p.scene().isModified);
    ASSERT_TRUE(set.execute());
    EXPECT_EQ(p.scene().stringTables.size(), 2u);

    SceneStringTablesCmd same(&p.project, p.arcade, p.scene().stringTables);
    ASSERT_TRUE(same.execute());
    EXPECT_TRUE(same.isNoOp()) << "setting the list it has records no step";
}

// The GUID is the identity: a renamed table stays listed, under its new path
TEST(SceneStringTables, ARenamedTableStaysListed) {
    TablesProject p;
    p.open();
    p.scene().stringTables = {AssetRef("assets/l10n/arcade.stringtable", kArcadeGuid)};
    ASSERT_TRUE(p.project.getProjectCommandHistory()->addCommand(
        new RenameFileCmd(&p.project, "arcade.stringtable", "minigame.stringtable", (p.dir.path() / "assets" / "l10n").string())));
    ASSERT_EQ(p.scene().stringTables.size(), 1u);
    EXPECT_EQ(p.scene().stringTables.front().guid, kArcadeGuid);
    EXPECT_EQ(p.scene().stringTables.front().path, "assets/l10n/minigame.stringtable");
}

}  // namespace SceneStringTablesTest_cpp
