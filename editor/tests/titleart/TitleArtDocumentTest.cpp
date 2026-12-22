// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "AppSettings.h"
#include "JasperEngine.h"
#include "Project.h"
#include "asset/AssetTypes.h"
#include "command/CommandHistory.h"
#include "mcp/tools/TitleArtToolsShared.h"
#include "titleart/TitleArtDocument.h"
#include "titleart/TitleArtIO.h"
#include "util/AssetDatabase.h"
#include "util/Util.h"

#include "support/PosixCompat.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace TitleArtDocumentTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;
using TitleArtDocumentJson = titleart::Json;   // its own name: editor::Json (McpJson.h) may be in sight in a unity unit

namespace {

    struct TitleArtDocumentHeadless {
        bool ready = false;
        fs::path dir;
        std::unique_ptr<Project> project;
    };

    TitleArtDocumentHeadless& titleArtDocumentHeadless() {
        static TitleArtDocumentHeadless h = []() {
            TitleArtDocumentHeadless out;
            const fs::path titleArtDocumentRoot = fs::temp_directory_path() / ("jasper-titleart-document-test-" + std::to_string(::getpid()));
            fs::remove_all(titleArtDocumentRoot);
            fs::create_directories(titleArtDocumentRoot / "config");
            setenv("XDG_CONFIG_HOME", (titleArtDocumentRoot / "config").c_str(), 1);
            out.dir = titleArtDocumentRoot / "project";
            fs::create_directories(out.dir / ".jasperengine");
            fs::create_directories(out.dir / "assets");
            std::ofstream(out.dir / "project.yaml") << "name: titleartdocument\nassetsDir: assets\n";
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

    Project* titleArtDocumentProject() { return titleArtDocumentHeadless().project.get(); }
    const fs::path& titleArtDocumentRoot() { return titleArtDocumentHeadless().dir; }
    CommandHistory* titleArtDocumentHistory() { return titleArtDocumentProject()->getProjectCommandHistory(); }

    std::string titleArtDocumentReadAll(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    void titleArtDocumentWriteAll(const fs::path& path, const std::string& content) {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << content;
    }

    std::string titleArtDocumentTopName() {
        const UndoEntry* top = titleArtDocumentHistory()->top();
        return top ? top->name() : std::string();
    }

    std::string titleArtDocumentFolder(const std::string& name) {
        fs::remove_all(titleArtDocumentRoot() / "assets" / name);
        fs::create_directories(titleArtDocumentRoot() / "assets" / name);
        return "assets/" + name;
    }

    std::shared_ptr<TitleArtDocument> titleArtDocumentCreate(const std::string& relative) {
        std::string error;
        std::shared_ptr<TitleArtDocument> document = TitleArtDocument::create(titleArtDocumentProject(), relative, nullptr, "Create Title Art", &error);
        EXPECT_TRUE(document) << error;
        return document;
    }

    class TitleArtDocumentTest : public ::testing::Test {
    protected:
        void SetUp() override { ASSERT_TRUE(titleArtDocumentHeadless().ready) << "the headless project did not open"; }
        void TearDown() override { TitleArtDocument::closeAll(); }
    };

}

TEST_F(TitleArtDocumentTest, CreateWritesTheCanonicalDocumentAsOneStep) {
    const std::string dir = titleArtDocumentFolder("create");
    const size_t position = titleArtDocumentHistory()->position();
    std::shared_ptr<TitleArtDocument> document = titleArtDocumentCreate(dir + "/New Title Art.titleart");
    ASSERT_TRUE(document);
    EXPECT_EQ(titleArtDocumentHistory()->position(), position + 1);
    EXPECT_EQ(titleArtDocumentTopName(), "Create Title Art");
    const fs::path file = titleArtDocumentRoot() / dir / "New Title Art.titleart";
    const std::string text = titleArtDocumentReadAll(file);
    const titleart::TitleArtParseResult parsed = titleart::parseTitleArt(text);
    ASSERT_TRUE(parsed.ok);
    EXPECT_EQ(titleart::writeTitleArt(parsed.doc), text) << "canonical";
    EXPECT_TRUE(titleart::isTitleArtGuid(document->guid()));
    EXPECT_EQ(document->doc().layers()[0]["text"], "Title");
    EXPECT_EQ(document->assetPath(), "create/New Title Art.titleart");
    std::string error;
    EXPECT_FALSE(TitleArtDocument::create(titleArtDocumentProject(), dir + "/New Title Art.titleart", nullptr, "", &error)) << "refused when it exists";
    EXPECT_FALSE(TitleArtDocument::create(titleArtDocumentProject(), dir + "/x.png", nullptr, "", &error));
    EXPECT_FALSE(TitleArtDocument::create(titleArtDocumentProject(), "/tmp/outside.titleart", nullptr, "", &error));
    ASSERT_TRUE(titleArtDocumentHistory()->undo());
    EXPECT_FALSE(fs::exists(file)) << "undo deletes the document";
}

TEST_F(TitleArtDocumentTest, EditIsOneNamedStepAndUndoRestoresTheFile) {
    const std::string dir = titleArtDocumentFolder("edit");
    std::shared_ptr<TitleArtDocument> document = titleArtDocumentCreate(dir + "/logo.titleart");
    ASSERT_TRUE(document);
    const fs::path file = document->absolutePath();
    const std::string before = titleArtDocumentReadAll(file);
    const uint64_t rev = document->revision();
    int notified = 0;
    TitleArtChangeOrigin last = TitleArtChangeOrigin::Disk;
    const int listener = document->addListener([&](TitleArtChangeOrigin origin) {
        notified++;
        last = origin;
    });
    TitleArtEditOptions options;
    options.origin = TitleArtChangeOrigin::Agent;
    const TitleOpsResult result = document->edit(TitleArtDocumentJson{{"op", "set"}, {"layer", "Title"}, {"values", {{"opacity", 0.5}}}}, options);
    ASSERT_TRUE(result.ok) << result.error();
    EXPECT_EQ(titleArtDocumentTopName(), "Set Opacity");
    EXPECT_GT(document->revision(), rev);
    EXPECT_EQ(document->doc().layers()[0]["opacity"], 0.5);
    EXPECT_EQ(notified, 1);
    EXPECT_EQ(last, TitleArtChangeOrigin::Agent) << "a commit's listeners hear who made it";
    ASSERT_TRUE(titleArtDocumentHistory()->undo());
    EXPECT_EQ(titleArtDocumentReadAll(file), before) << "undo gives the exact file back";
    EXPECT_EQ(document->doc().layers()[0]["opacity"], 1);
    EXPECT_EQ(last, TitleArtChangeOrigin::History);
    ASSERT_TRUE(titleArtDocumentHistory()->redo());
    EXPECT_EQ(document->doc().layers()[0]["opacity"], 0.5);
    document->removeListener(listener);
}

TEST_F(TitleArtDocumentTest, ExpectRevAndDryRun) {
    const std::string dir = titleArtDocumentFolder("rev");
    std::shared_ptr<TitleArtDocument> document = titleArtDocumentCreate(dir + "/logo.titleart");
    ASSERT_TRUE(document);
    const std::string before = titleArtDocumentReadAll(document->absolutePath());
    TitleArtEditOptions stale;
    stale.expectRev = (int64_t)document->revision() + 5;
    const TitleOpsResult refused = document->edit(TitleArtDocumentJson{{"op", "set"}, {"layer", "Title"}, {"values", {{"opacity", 0.5}}}}, stale);
    EXPECT_FALSE(refused.ok);
    ASSERT_FALSE(refused.problems.empty());
    EXPECT_EQ(refused.problems[0].code, "rev_mismatch");
    EXPECT_NE(refused.error().find("Nothing was applied."), std::string::npos);
    TitleArtEditOptions dry;
    dry.dryRun = true;
    dry.expectRev = (int64_t)document->revision();
    const TitleOpsResult preview = document->edit(TitleArtDocumentJson{{"op", "set"}, {"layer", "Title"}, {"values", {{"opacity", 0.5}}}}, dry);
    EXPECT_TRUE(preview.ok);
    EXPECT_EQ(preview.doc.layers()[0]["opacity"], 0.5);
    EXPECT_EQ(titleArtDocumentReadAll(document->absolutePath()), before) << "a dry run writes nothing";
}

TEST_F(TitleArtDocumentTest, CommitTextRestoresAVersionAsOneStep) {
    const std::string dir = titleArtDocumentFolder("restore");
    std::shared_ptr<TitleArtDocument> document = titleArtDocumentCreate(dir + "/logo.titleart");
    ASSERT_TRUE(document);
    const std::string original = document->text();
    ASSERT_TRUE(document->edit(TitleArtDocumentJson{{"op", "set"}, {"layer", "Title"}, {"values", {{"text", "Jackpot"}}}}).ok);
    const size_t position = titleArtDocumentHistory()->position();
    std::string error;
    ASSERT_TRUE(document->commitText(original, "Restore This Version", &error)) << error;
    EXPECT_EQ(titleArtDocumentHistory()->position(), position + 1);
    EXPECT_EQ(titleArtDocumentTopName(), "Restore This Version");
    EXPECT_EQ(document->doc().layers()[0]["text"], "Title");
    EXPECT_EQ(document->text(), original);
    EXPECT_FALSE(document->commitText("{ not json", "", &error));
}

TEST_F(TitleArtDocumentTest, OutsideChangesReloadAndNewerVersionsAreReadOnly) {
    const std::string dir = titleArtDocumentFolder("outside");
    std::shared_ptr<TitleArtDocument> document = titleArtDocumentCreate(dir + "/logo.titleart");
    ASSERT_TRUE(document);
    const fs::path file = document->absolutePath();
    TitleArtChangeOrigin last = TitleArtChangeOrigin::Person;
    document->addListener([&](TitleArtChangeOrigin origin) { last = origin; });
    titleart::TitleArtDoc changed = document->doc();
    changed.layers()[0]["text"] = "Edited outside";
    titleArtDocumentWriteAll(file, titleart::writeTitleArt(changed));
    TitleArtDocument::checkDiskChanges();
    EXPECT_EQ(document->doc().layers()[0]["text"], "Edited outside");
    EXPECT_EQ(last, TitleArtChangeOrigin::Disk);
    // a newer build's file: read-only, nothing edits it
    titleArtDocumentWriteAll(file, R"({"format": "jasperengine.titleart", "version": 99, "guid": ")" + document->guid() + "\"}\n");
    TitleArtDocument::checkDiskChanges();
    EXPECT_FALSE(document->editable());
    EXPECT_EQ(document->versionRead(), 99);
    EXPECT_NE(document->versionError().find("version 99"), std::string::npos);
    const TitleOpsResult refused = document->edit(TitleArtDocumentJson{{"op", "set"}, {"layer", "Title"}, {"values", {{"opacity", 0.5}}}});
    ASSERT_FALSE(refused.ok);
    EXPECT_EQ(refused.problems[0].code, "read_only");
    std::string error;
    EXPECT_FALSE(document->commit(changed, "", "", &error));
    // a file that stops parsing keeps the last good value
    titleArtDocumentWriteAll(file, "{ broken");
    TitleArtDocument::checkDiskChanges();
    EXPECT_FALSE(document->loadError().empty());
}

TEST_F(TitleArtDocumentTest, OpenFindsTheSharedDocument) {
    const std::string dir = titleArtDocumentFolder("open");
    std::shared_ptr<TitleArtDocument> created = titleArtDocumentCreate(dir + "/logo.titleart");
    ASSERT_TRUE(created);
    std::string error;
    EXPECT_EQ(TitleArtDocument::open(titleArtDocumentProject(), dir + "/logo.titleart", &error), created);
    EXPECT_EQ(TitleArtDocument::open(titleArtDocumentProject(), "open/logo.titleart", &error), created) << "an asset-relative path";
    EXPECT_EQ(TitleArtDocument::find(created->absolutePath()), created);
    EXPECT_FALSE(TitleArtDocument::open(titleArtDocumentProject(), dir + "/missing.titleart", &error));
    EXPECT_FALSE(TitleArtDocument::open(titleArtDocumentProject(), dir + "/logo.controller", &error));
}

TEST_F(TitleArtDocumentTest, RevisionOutlivesTheDocumentObject) {
    // `rev` is what expect_rev and compare "rev:<n>" name: a document nobody holds is closed, and
    // opened again it must not start again at 1 (a stale read would then pass expect_rev)
    const std::string dir = titleArtDocumentFolder("revmark");
    std::shared_ptr<TitleArtDocument> document = titleArtDocumentCreate(dir + "/logo.titleart");
    ASSERT_TRUE(document);
    const fs::path file = document->absolutePath();
    ASSERT_TRUE(document->edit(TitleArtDocumentJson{{"op", "set"}, {"layer", "Title"}, {"values", {{"opacity", 0.5}}}}).ok);
    ASSERT_TRUE(document->edit(TitleArtDocumentJson{{"op", "set"}, {"layer", "Title"}, {"values", {{"text", "Jackpot"}}}}).ok);
    const uint64_t rev = document->revision();
    ASSERT_GE(rev, 3u);
    document.reset();
    EXPECT_FALSE(TitleArtDocument::find(file)) << "nobody holds it: closed";
    std::string error;
    document = TitleArtDocument::open(titleArtDocumentProject(), dir + "/logo.titleart", &error);
    ASSERT_TRUE(document) << error;
    EXPECT_EQ(document->revision(), rev) << "reopened on the text it last held, it keeps its rev";
    TitleArtEditOptions current;
    current.expectRev = (int64_t)rev;
    const TitleOpsResult edited = document->edit(TitleArtDocumentJson{{"op", "set"}, {"layer", "Title"}, {"values", {{"opacity", 0.25}}}}, current);
    EXPECT_TRUE(edited.ok) << edited.error();
    EXPECT_EQ(document->revision(), rev + 1);
    // changed while closed (here an undo; another editor alike): a new rev, and the read before it is stale
    document.reset();
    ASSERT_TRUE(titleArtDocumentHistory()->undo());
    document = TitleArtDocument::open(titleArtDocumentProject(), dir + "/logo.titleart", &error);
    ASSERT_TRUE(document) << error;
    EXPECT_EQ(document->revision(), rev + 2) << "a text it did not last hold takes the next rev, even one it held before";
    TitleArtEditOptions stale;
    stale.expectRev = (int64_t)(rev + 1);
    const TitleOpsResult refused = document->edit(TitleArtDocumentJson{{"op", "set"}, {"layer", "Title"}, {"values", {{"opacity", 0.75}}}}, stale);
    EXPECT_FALSE(refused.ok);
    ASSERT_FALSE(refused.problems.empty());
    EXPECT_EQ(refused.problems[0].code, "rev_mismatch");
    // a closed document's rev follows its file when the file moves
    const uint64_t before = document->revision();
    document.reset();
    const fs::path movedDir = titleArtDocumentRoot() / "assets" / "revmark-moved";
    fs::remove_all(movedDir);
    fs::rename(titleArtDocumentRoot() / dir, movedDir);
    TitleArtDocument::filesMoved(titleArtDocumentProject(), titleArtDocumentRoot() / dir, movedDir);
    document = TitleArtDocument::open(titleArtDocumentProject(), "assets/revmark-moved/logo.titleart", &error);
    ASSERT_TRUE(document) << error;
    EXPECT_EQ(document->revision(), before) << "moved, not changed";
}

TEST_F(TitleArtDocumentTest, TitleToolsKeepNoDocumentOpen) {
    // the MCP tools hold a document for their call only: a session that opens hundreds of titles
    // (the library gate: about 842) must not keep them all (the editor was OOM-killed at 4.2 GB)
    const std::string dir = titleArtDocumentFolder("tools");
    std::vector<fs::path> files;
    for (int i = 0; i < 64; i++) {
        std::shared_ptr<TitleArtDocument> created = titleArtDocumentCreate(dir + "/t" + std::to_string(i) + ".titleart");
        ASSERT_TRUE(created);
        files.push_back(created->absolutePath());
    }
    std::vector<uint64_t> revs;
    for (const fs::path& file : files) {
        std::string error;
        std::shared_ptr<TitleArtDocument> document = jasperengine::editor::mcp::titletools::openTitle(titleArtDocumentProject(), file, error);
        ASSERT_TRUE(document) << error;
        revs.push_back(document->revision());
    }
    size_t stillOpen = 0;
    for (const fs::path& file : files) {
        if (TitleArtDocument::find(file)) stillOpen++;
    }
    EXPECT_EQ(stillOpen, 0u) << "documents the tools opened and no one holds stay open";
    std::string error;
    std::shared_ptr<TitleArtDocument> again = jasperengine::editor::mcp::titletools::openTitle(titleArtDocumentProject(), files[0], error);
    ASSERT_TRUE(again) << error;
    EXPECT_EQ(again->revision(), revs[0]) << "and opened again it has the rev the tools reported";
}

// ---- the asset type (S80 R3) ----

TEST(AssetTypesTest, TitleArt) {
    const AssetTypeInfo* info = AssetTypes::find("assets/logos/logo.titleart", "assets");
    ASSERT_TRUE(info);
    EXPECT_EQ(info->type, AssetType::TitleArt);
    EXPECT_EQ(info->identity, AssetIdentity::InFile);
    EXPECT_EQ(info->base, AssetPathBase::Assets);
    const AssetTypeInfo* ttc = AssetTypes::find("assets/fonts/noto.ttc", "assets");
    ASSERT_TRUE(ttc);
    EXPECT_EQ(ttc->type, AssetType::Font);
    EXPECT_TRUE(Util::isTitleArtFile("a/LOGO.TitleArt"));
    EXPECT_TRUE(Util::isFontFile("noto.ttc"));
    EXPECT_TRUE(Util::isAssetFile("logo.titleart"));
    // the baked PNG beside it is an ordinary texture
    EXPECT_EQ(AssetTypes::find("assets/logo.titleart.png", "assets")->type, AssetType::Texture);
}

TEST_F(TitleArtDocumentTest, TheAssetDatabaseGivesADocumentItsGuidInTheFile) {
    const std::string dir = titleArtDocumentFolder("identity");
    // a hand-written document without a GUID
    const fs::path file = titleArtDocumentRoot() / dir / "hand.titleart";
    titleArtDocumentWriteAll(file, "{\"format\": \"jasperengine.titleart\", \"version\": 1, \"layers\": [{\"type\": \"text\", \"text\": \"Hi\"}]}\n");
    AssetDatabase database;
    database.open(titleArtDocumentRoot(), "assets");
    const Guid guid = database.getAssetGuid(fs::path(dir) / "hand.titleart");
    ASSERT_FALSE(guid.isNull());
    const titleart::TitleArtParseResult parsed = titleart::parseTitleArt(titleArtDocumentReadAll(file));
    ASSERT_TRUE(parsed.ok) << "still a valid document: " << parsed.error.toString();
    EXPECT_EQ(parsed.doc.guid(), guid.str()) << "the identity lives in the file";
    EXPECT_EQ(titleart::readTitleArtGuid(titleArtDocumentReadAll(file)), guid.str());
    EXPECT_EQ(database.typeOf(fs::path(dir) / "hand.titleart"), AssetType::TitleArt);
    EXPECT_FALSE(fs::exists(titleArtDocumentRoot() / dir / "hand.titleart.meta")) << "no sidecar";
}

TEST_F(TitleArtDocumentTest, FilesAStepImportsAreInTheAssetDatabaseWhenItReturns) {
    // a library apply writes its fonts beside the document in the same step; the next render or
    // check resolves them through the asset database, with no frame between: they must be there
    // already, not after the file watcher's walk (a full gate run missed a font under load)
    const std::string dir = titleArtDocumentFolder("imports");
    const fs::path font = titleArtDocumentRoot() / dir / "Fonts" / "Imported-Regular.ttf";
    const std::string rel = dir + "/Fonts/Imported-Regular.ttf";
    ASSERT_FALSE(titleArtDocumentProject()->getAssetDatabase().lookupPath(rel).found());
    std::vector<TitleOpFile> files = {{font, std::string("font bytes"), true, false}};
    std::string error;
    std::shared_ptr<TitleArtDocument> document = TitleArtDocument::create(titleArtDocumentProject(), dir + "/logo.titleart", nullptr, "Create Title Art", &error, files);
    ASSERT_TRUE(document) << error;
    ASSERT_TRUE(fs::exists(font));
    EXPECT_TRUE(titleArtDocumentProject()->getAssetDatabase().lookupPath(rel).found()) << "the imported font resolves as soon as the step returns";
    ASSERT_TRUE(titleArtDocumentHistory()->undo());
    EXPECT_FALSE(fs::exists(font));
    EXPECT_FALSE(titleArtDocumentProject()->getAssetDatabase().lookupPath(rel).found()) << "and its undo takes it out again";
}

}  // namespace TitleArtDocumentTest_cpp
