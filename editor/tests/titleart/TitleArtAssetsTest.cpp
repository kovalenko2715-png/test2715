// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// S80 R4, R5, AC5, AC6 on a headless project: a .titleart's dependency edges (fonts and images
// as title_art_asset with their JSON path, the baked PNGs as title_art_output), the relink of a
// moved font's path hint, and a moved document carrying its derived PNG, meta and sidecar with
// the recipe naming the new path; plus the document checks of the registry, and a project close
// dropping the preview jobs that read its asset resolver, and a resolver outliving its project.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "AppSettings.h"
#include "JasperEngine.h"
#include "Project.h"
#include "asset/AssetIndex.h"
#include "asset/AssetOps.h"
#include "texsynth/SynthImage.h"
#include "titleart/TitleArtBake.h"
#include "titleart/TitleArtBuiltinChecks.h"
#include "titleart/TitleArtChecks.h"
#include "titleart/TitleArtDocument.h"
#include "titleart/TitleArtIO.h"
#include "titleart/TitleArtRenderHost.h"
#include "titleart/TitlePreviewQueue.h"
#include "render/preview/TitleArtPreviewRender.h"
#include "util/AssetDatabase.h"

#include "support/PosixCompat.h"

#include <filesystem>
#include <fstream>
#include <iterator>

namespace TitleArtAssetsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;
using TJson = titleart::Json;

namespace {

    struct TitleArtAssetsHeadless {
        bool ready = false;
        fs::path dir;
        std::unique_ptr<Project> project;
    };

    TitleArtAssetsHeadless& titleArtAssetsHeadless() {
        static TitleArtAssetsHeadless h = []() {
            TitleArtAssetsHeadless out;
            const fs::path titleArtAssetsRoot = fs::temp_directory_path() / ("jasper-titleart-assets-test-" + std::to_string(::getpid()));
            fs::remove_all(titleArtAssetsRoot);
            fs::create_directories(titleArtAssetsRoot / "config");
            setenv("XDG_CONFIG_HOME", (titleArtAssetsRoot / "config").c_str(), 1);
            out.dir = titleArtAssetsRoot / "project";
            fs::create_directories(out.dir / ".jasperengine");
            fs::create_directories(out.dir / "assets");
            std::ofstream(out.dir / "project.yaml") << "name: titleartassets\nassetsDir: assets\n";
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

    Project* titleArtAssetsProject() { return titleArtAssetsHeadless().project.get(); }
    const fs::path& titleArtAssetsRoot() { return titleArtAssetsHeadless().dir; }

    std::string titleArtAssetsReadAll(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    void titleArtAssetsWriteAll(const fs::path& path, const std::string& content) {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << content;
    }

    void refresh() {
        titleArtAssetsProject()->refreshAssetDatabase(true);
        titleArtAssetsProject()->getAssetIndex().waitUntilReady();
    }

    // a document at assets/<dir>/<name> naming the font at assets/<font>
    titleart::TitleArtDoc documentWithFont(const std::string& fontPath, const std::string& fontGuid) {
        titleart::TitleArtDoc doc = titleart::makeNewTitleArt();
        doc.root["layers"][0]["font"] = TJson{{"path", fontPath}, {"guid", fontGuid}};
        doc.root["layers"][0]["fallback_fonts"] = TJson::array({TJson{{"path", "fonts/missing.otf"}, {"guid", ""}}});
        titleart::normalizeTitleArt(doc, nullptr);
        return doc;
    }

    class TitleArtAssetsTest : public ::testing::Test {
    protected:
        void SetUp() override { ASSERT_TRUE(titleArtAssetsHeadless().ready) << "the headless project did not open"; }
        void TearDown() override { TitleArtDocument::closeAll(); }
    };

}

TEST_F(TitleArtAssetsTest, TitleArtEdges) {
    titleArtAssetsWriteAll(titleArtAssetsRoot() / "assets/edges/fonts/face.ttf", "not really a font");
    refresh();
    const std::string fontGuid = titleArtAssetsProject()->getAssetDatabase().getGuid(fs::path("assets/edges/fonts/face.ttf"));
    ASSERT_FALSE(fontGuid.empty());
    const titleart::TitleArtDoc doc = documentWithFont("edges/fonts/face.ttf", fontGuid);
    titleArtAssetsWriteAll(titleArtAssetsRoot() / "assets/edges/logo.titleart", titleart::writeTitleArt(doc));
    refresh();
    const Guid referrer = titleArtAssetsProject()->getAssetDatabase().getAssetGuid(fs::path("assets/edges/logo.titleart"));
    ASSERT_FALSE(referrer.isNull());
    const std::vector<DepEdge> edges = AssetIndex::extractFile(titleArtAssetsProject()->getAssetDatabase(), titleArtAssetsRoot(), {"assets", ""},
                                                              "assets/edges/logo.titleart", AssetType::TitleArt, referrer);
    bool font = false, fallback = false, output = false;
    for (const DepEdge& edge : edges) {
        if (edge.kind == DepEdgeKind::TitleArtAsset && edge.field == "layers[0].font") {
            font = true;
            EXPECT_EQ(edge.target.str(), fontGuid);
            EXPECT_EQ(edge.expected, AssetType::Font);
        }
        if (edge.kind == DepEdgeKind::TitleArtAsset && edge.field == "layers[0].fallback_fonts[0]") {
            fallback = true;
            EXPECT_EQ(edge.targetPath, "assets/fonts/missing.otf");
        }
        if (edge.kind == DepEdgeKind::TitleArtOutput) {
            output = true;
            EXPECT_EQ(edge.field, "outputs[0]");
            EXPECT_EQ(edge.targetPath, "assets/edges/logo.titleart.png");
        }
    }
    EXPECT_TRUE(font && fallback && output);
    EXPECT_STREQ(depEdgeKindName(DepEdgeKind::TitleArtOutput), "title_art_output");
    EXPECT_EQ(depEdgeKindFromName("title_art_asset"), DepEdgeKind::TitleArtAsset);
}

TEST_F(TitleArtAssetsTest, RelinkAndMove) {
    titleArtAssetsWriteAll(titleArtAssetsRoot() / "assets/move/fonts/face.ttf", "font bytes");
    refresh();
    const std::string fontGuid = titleArtAssetsProject()->getAssetDatabase().getGuid(fs::path("assets/move/fonts/face.ttf"));
    const titleart::TitleArtDoc doc = documentWithFont("move/fonts/face.ttf", fontGuid);
    const fs::path document = titleArtAssetsRoot() / "assets/move/logo.titleart";
    titleArtAssetsWriteAll(document, titleart::writeTitleArt(doc));
    // a bake's PNG, its meta and the sidecar
    texsynth::Image image = texsynth::Image::make(4, 4, 4, 8);
    std::vector<uint8_t> png, withRecipe;
    ASSERT_TRUE(texsynth::encodePng(image, png));
    TitleBakeRecipe recipe;
    recipe.sourceGuid = doc.guid();
    recipe.sourcePath = "move/logo.titleart";
    recipe.sourceHash = "h";
    recipe.output = "main";
    std::string error;
    ASSERT_TRUE(insertTitleBakeRecipe(png, recipe, withRecipe, error)) << error;
    titleArtAssetsWriteAll(titleArtAssetsRoot() / "assets/move/logo.titleart.png", std::string(withRecipe.begin(), withRecipe.end()));
    titleArtAssetsWriteAll(titleArtSidecarPath(document), TitleBakeInfo().toText());
    refresh();
    const std::string pngGuid = titleArtAssetsProject()->getAssetDatabase().getGuid(fs::path("assets/move/logo.titleart.png"));
    ASSERT_FALSE(pngGuid.empty());

    // the font moves: the document's hint follows, its GUID unchanged
    ASSERT_TRUE(AssetOps::move(*titleArtAssetsProject(), titleArtAssetsRoot() / "assets/move/fonts/face.ttf", titleArtAssetsRoot() / "assets/move/fonts/renamed.ttf").ok);
    titleart::TitleArtParseResult parsed = titleart::parseTitleArt(titleArtAssetsReadAll(document));
    ASSERT_TRUE(parsed.ok);
    EXPECT_EQ(parsed.doc.root["layers"][0]["font"]["path"], "move/fonts/renamed.ttf");
    EXPECT_EQ(parsed.doc.root["layers"][0]["font"]["guid"], fontGuid);

    // the document moves with its PNG, meta and sidecar; the recipe names the new path
    const fs::path moved = titleArtAssetsRoot() / "assets/moved/title.titleart";
    fs::create_directories(moved.parent_path());
    ASSERT_TRUE(AssetOps::move(*titleArtAssetsProject(), document, moved).ok);
    EXPECT_TRUE(fs::exists(titleArtAssetsRoot() / "assets/moved/title.titleart.png"));
    EXPECT_TRUE(fs::exists(titleArtAssetsRoot() / "assets/moved/title.titleart.png.meta"));
    EXPECT_TRUE(fs::exists(titleArtAssetsRoot() / "assets/moved/title.titleart.bake.json"));
    EXPECT_FALSE(fs::exists(titleArtAssetsRoot() / "assets/move/logo.titleart.png"));
    const std::optional<TitleBakeRecipe> after = readTitleBakeRecipe(titleArtAssetsRoot() / "assets/moved/title.titleart.png", &error);
    ASSERT_TRUE(after) << error;
    EXPECT_EQ(after->sourcePath, "moved/title.titleart");
    EXPECT_EQ(titleArtAssetsProject()->getAssetDatabase().getGuid(fs::path("assets/moved/title.titleart.png")), pngGuid) << "references by GUID keep working";
}

TEST_F(TitleArtAssetsTest, DocumentChecks) {
    registerBuiltinTitleChecks();
    titleart::TitleArtDoc doc = titleart::makeNewTitleArt();
    doc.root["layers"][0]["text"] = "A\xe3\x81\x82";     // "A" and a kana the built-in face lacks
    doc.root["exposed"][0]["targets"][0]["layer"] = "deadbeef";
    titleart::normalizeTitleArt(doc, nullptr);
    TitleCheckContext context(doc, "assets/checks.titleart");
    const EditorTitleAssetResolver* assets = TitleArtRenderHost::editor().resolver(titleArtAssetsProject());
    context.assets = assets;
    std::vector<const CheckDef*> checks;
    std::vector<std::string> valid;
    std::string error;
    ASSERT_TRUE(TitleArtChecks::select({"exposed_targets", "glyphs_present", "not_clipped"}, checks, error, valid)) << error;
    const TitleCheckReport report = TitleArtChecks::run(checks, context);
    ASSERT_EQ(report.checks.size(), 3u);
    EXPECT_EQ(report.checks[0].status, TitleCheckStatus::Fail);
    ASSERT_TRUE(report.checks[0].fix.contains("ops"));
    EXPECT_EQ(report.checks[0].fix["ops"][0]["op"], "unexpose");
    EXPECT_EQ(report.checks[1].status, TitleCheckStatus::Fail) << report.checks[1].message;
    EXPECT_EQ(report.checks[1].measured["missing"], 1);
    EXPECT_EQ(report.checks[2].status, TitleCheckStatus::Skip) << "a pixel check without a renderer is not measured";
    EXPECT_EQ(report.verdict, TitleCheckStatus::Fail);
    // the ids S80 registers are all there, once
    for (const std::string& id : builtinTitleCheckIds()) EXPECT_TRUE(TitleArtChecks::find(id)) << id;
}

TEST_F(TitleArtAssetsTest, AProjectCloseDropsThePreviewJobsOfItsResolver) {
    // a preview job begun in a project holds that project's asset resolver (RenderRequest::assets)
    // and reads it on its later steps; a project close frees the resolver (TitleArtRenderHost::reset),
    // so its jobs go first and their owners read Unknown and ask again (red control: the job
    // outlived the close, still queued against the freed resolver)
    TitlePreviewQueue& queue = TitlePreviewQueue::editor();
    titleart::TitleArtDoc doc = titleart::makeNewTitleArt();
    auto snapshot = std::make_shared<const titleart::TitleArtDoc>(doc);
    const uint64_t id = requestTitleArtPreview(titleArtAssetsProject(), snapshot, "projectclose:" + doc.guid(), 128,
                                               TitlePreviewPriority::Thumbnails, 0x434c4f53, true);
    ASSERT_NE(id, 0u);
    // one tiny frame: the job begins with the project's resolver
    queue.runFrame(0.001);
    ASSERT_NE(queue.state(id), TitlePreviewState::Unknown);
    TitleArtRenderHost::editor().reset();
    EXPECT_EQ(queue.state(id), TitlePreviewState::Unknown) << "the job of the freed resolver outlived the project close";
    EXPECT_EQ(queue.stats().queued, 0u);
    // the frames after the close step nothing of it (under ASan: no read of the freed resolver)
    for (int i = 0; i < 5; i++) queue.runFrame();
    queue.cancel(id);
}

TEST_F(TitleArtAssetsTest, AResolverOutlivesItsProject) {
    // what began with a project's resolver keeps the raw pointer across frames (MCP render_title
    // and check_title jobs, the Title Designer's canvas, the runtime titles' job factory): a project
    // close, or a resolver made for another project, must not free it under them (red control,
    // under ASan: a heap-use-after-free read of the freed resolver)
    // and, retired, it finds nothing: a job that spans the switch ends through the missing-asset
    // path, never with the next project's files (the asset database is the same object)
    titleArtAssetsWriteAll(titleArtAssetsRoot() / "assets" / "retired" / "Kept-Regular.ttf", "font bytes");
    refresh();
    TitleArtRenderHost& host = TitleArtRenderHost::editor();
    const EditorTitleAssetResolver* before = host.resolver(titleArtAssetsProject());
    ASSERT_TRUE(before);
    titleart::TitleAssetRef kept;
    kept.path = "retired/Kept-Regular.ttf";
    ASSERT_TRUE(before->resolve(kept, titleart::TitleAssetKind::Font).found) << "the project's font resolves while its project is open";
    const fs::path path = before->projectPath();
    host.reset();
    EXPECT_EQ(before->projectPath(), path) << "the closed project's resolver still reads";
    EXPECT_FALSE(before->resolve(kept, titleart::TitleAssetKind::Font).found) << "a retired resolver finds nothing";
    EXPECT_TRUE(before->projectFonts().empty());
    const EditorTitleAssetResolver* again = host.resolver(titleArtAssetsProject());
    ASSERT_TRUE(again);
    EXPECT_EQ(again->projectPath(), path);
}

}  // namespace TitleArtAssetsTest_cpp
