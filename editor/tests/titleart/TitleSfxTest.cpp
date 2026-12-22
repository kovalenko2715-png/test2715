// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// docs/specs/VFX-visual-effects.md R17 (and AC33's sfx clause, the part a unit test can see): the
// six comic sound-effect templates of family `sfx` are their recipes' builds, pass the library's
// structural checks (canonical, names, tags, family, provenance, denied terms), scatter their
// letters, cover their samples with their fonts and carry one punch-in animation; planSfxTitle /
// createSfxTitle make a title from a text that loads, holds the text and the animation, reports a
// fallback face, and writes as one undo step, alone or folded into a caller's step.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "AppSettings.h"
#include "JasperEngine.h"
#include "Project.h"
#include "command/CommandHistory.h"
#include "command/type/WriteFilesCmd.h"
#include "titleart/TitleArtDocument.h"
#include "titleart/TitleArtIO.h"
#include "titleart/anim/TitleAnimIO.h"
#include "titleart/fonts/FontTables.h"
#include "titleart/library/DeniedTerms.h"
#include "titleart/library/TitleLibrary.h"
#include "titleart/library/TitleLibraryApply.h"
#include "titleart/library/TitleLibraryCliTools.h"
#include "titleart/library/TitleLibraryImports.h"
#include "titleart/library/TitleLibraryVerify.h"
#include "titleart/library/TitleSfx.h"

#include "support/PosixCompat.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace TitleSfxTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::titlelibrary;
namespace fs = std::filesystem;
using TitleSfxJson = titleart::Json;   // its own name: editor::Json (McpJson.h) may be in sight in a unity unit

namespace {

    const char* const SFX_IDS[] = {"sfx/impact", "sfx/rumble", "sfx/bang", "sfx/slash", "sfx/pop", "sfx/emote"};
    const char* const SFX_ANIMATION = "SFX";

    std::string titleSfxRead(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    TitleSfxJson titleSfxRecipes() {
        const fs::path file = fs::path(JASPER_TEST_REPO_DIR) / "tools" / "titleart" / "templates" / "sfx.json";
        const TitleSfxJson parsed = TitleSfxJson::parse(titleSfxRead(file), nullptr, false);
        EXPECT_TRUE(parsed.is_object() && parsed.contains("templates")) << file.string();
        return parsed.is_object() && parsed.contains("templates") ? parsed["templates"] : TitleSfxJson::array();
    }

    // the embedded manifest and the six templates built from their recipes: what the library
    // holds once `title-library build-templates` has run, whether or not it has
    std::map<std::string, std::string> titleSfxBuiltins() {
        TitleLibrary::get().setBuiltinsForTesting({});
        std::map<std::string, std::string> files;
        files["manifest.json"] = TitleLibrary::get().builtinFiles().at("manifest.json");
        for (const TitleSfxJson& recipe : titleSfxRecipes()) {
            TitleTemplate built;
            std::string error;
            EXPECT_TRUE(buildTemplateFromRecipe(recipe, built, error)) << recipe.value("id", std::string()) << ": " << error;
            files["templates/" + recipe.value("id", std::string()) + ".titletemplate"] = writeTemplate(built);
        }
        return files;
    }

    // the code points of `text` no face of the chain (pack faces) renders
    std::string titleSfxUncovered(const std::vector<std::string>& fontPaths, const std::string& text) {
        std::vector<titlefonts::CharMap> maps;
        const std::string prefix = std::string(TITLE_FONTS_ASSET_DIR) + "/";
        for (const std::string& path : fontPaths) {
            if (path.rfind(prefix, 0) != 0) continue;
            const std::string bytes = titleSfxRead(TitleLibrary::packDir() / "fonts" / path.substr(prefix.size()));
            titlefonts::CharMap map;
            if (map.load(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), 0)) maps.push_back(map);
        }
        std::string out;
        for (uint32_t c : titlefonts::utf8CodePoints(text)) {
            if (titlefonts::isIgnorableForCoverage(c)) continue;
            bool covered = false;
            for (const titlefonts::CharMap& m : maps) covered = covered || m.covers(c);
            if (!covered) titlefonts::appendUtf8(out, c);
        }
        return maps.empty() ? text : out;
    }

    std::vector<std::string> titleSfxFontChain(const TitleSfxJson& layer) {
        std::vector<std::string> out = {layer["font"].value("path", std::string())};
        for (const TitleSfxJson& f : layer["fallback_fonts"]) out.push_back(f.value("path", std::string()));
        return out;
    }

    class TitleSfx : public ::testing::Test {
    protected:
        void SetUp() override {
            registerTitleLibraryOps();
            TitleLibrary::get().setProject({});
        }
        void TearDown() override {
            TitleLibrary::get().setBuiltinsForTesting({});
            TitleLibrary::get().setProject({});
        }
    };

    // ---- a project of its own (the undo steps) ----

    struct TitleSfxHeadless {
        bool ready = false;
        fs::path dir;
        std::unique_ptr<Project> project;
    };

    TitleSfxHeadless& titleSfxHeadless() {
        static TitleSfxHeadless h = []() {
            TitleSfxHeadless out;
            const fs::path root = fs::temp_directory_path() / ("jasper-title-sfx-test-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            out.dir = root / "project";
            fs::create_directories(out.dir / ".jasperengine");
            fs::create_directories(out.dir / "assets");
            std::ofstream(out.dir / "project.yaml") << "name: titlesfx\nassetsDir: assets\n";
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

    Project* titleSfxProject() { return titleSfxHeadless().project.get(); }
    CommandHistory* titleSfxHistory() { return titleSfxProject()->getProjectCommandHistory(); }

    class TitleSfxProject : public TitleSfx {
    protected:
        void SetUp() override {
            ASSERT_TRUE(titleSfxHeadless().ready) << "the headless project did not open";
            TitleSfx::SetUp();
            TitleLibrary::get().setBuiltinsForTesting(titleSfxBuiltins());
            ASSERT_TRUE(fs::is_directory(TitleLibrary::packDir() / "fonts")) << "the staged pack: " << TitleLibrary::packDir().string();
            folder = std::string("assets/sfx-") + ::testing::UnitTest::GetInstance()->current_test_info()->name();
            fs::remove_all(titleSfxHeadless().dir / folder);
        }
        void TearDown() override {
            TitleArtDocument::closeAll();
            TitleSfx::TearDown();
        }
        std::string folder;
    };

}

// ---- the templates ----

TEST_F(TitleSfx, CommittedTemplatesAreTheirRecipesBuilds) {
    TitleLibrary::get().setBuiltinsForTesting({});
    const std::map<std::string, std::string> committed = TitleLibrary::get().builtinFiles();
    int compared = 0;
    for (const TitleSfxJson& recipe : titleSfxRecipes()) {
        const std::string path = "templates/" + recipe.value("id", std::string()) + ".titletemplate";
        TitleTemplate built;
        std::string error;
        ASSERT_TRUE(buildTemplateFromRecipe(recipe, built, error)) << path << ": " << error;
        auto it = committed.find(path);
        ASSERT_NE(it, committed.end()) << path << " is not committed: run jasperengine-editor title-library build-templates --recipes tools/titleart/templates/sfx.json";
        EXPECT_EQ(it->second, writeTemplate(built)) << path << " is stale: run jasperengine-editor title-library build-templates --recipes tools/titleart/templates/sfx.json";
        compared++;
    }
    EXPECT_EQ(compared, 6);
}

TEST_F(TitleSfx, EveryTemplatePassesTheLibraryChecks) {
    TitleLibrary::get().setBuiltinsForTesting(titleSfxBuiltins());
    ASSERT_NE(TitleLibrary::get().family(SFX_FAMILY), nullptr) << "manifest.json lists the family";
    // the checks `title-library verify` makes (thumbnails aside: they are baked from these files)
    VerifyOptions options;
    options.thumbnails = false;
    int findings = 0;
    for (const VerifyFinding& f : verifyLibrary(options)) {
        if (f.warning) continue;
        ADD_FAILURE() << f.item << ": " << f.code << ": " << f.message;
        findings++;
    }
    EXPECT_EQ(findings, 0);
    std::set<std::string> listed;
    for (const LibraryItemInfo& item : TitleLibrary::get().items(LibraryKind::Template)) {
        if (item.family == SFX_FAMILY) listed.insert(item.ref);
    }
    EXPECT_EQ(listed, std::set<std::string>(std::begin(SFX_IDS), std::end(SFX_IDS)));
    for (const char* id : SFX_IDS) {
        SCOPED_TRACE(id);
        const LibraryItemInfo* info = TitleLibrary::get().info(LibraryKind::Template, id, nullptr);
        ASSERT_NE(info, nullptr);
        const TitleSfxJson raw = TitleSfxJson::parse(TitleLibrary::get().itemText(*info));
        EXPECT_TRUE(findDeniedTerms(raw).empty());
        const TitleSfxJson& provenance = raw["template"]["provenance"];
        EXPECT_EQ(provenance.value("source", std::string()), "jasperengine");
        EXPECT_NE(provenance.value("license_note", std::string()).find("no upstream file is copied"), std::string::npos);
        EXPECT_FALSE(raw["template"]["name"].value("en", std::string()).empty());
        EXPECT_FALSE(raw["template"]["name"].value("ja", std::string()).empty());
    }
}

TEST_F(TitleSfx, EveryTemplateScattersOutlinesCoversAndPunchesIn) {
    TitleLibrary::get().setBuiltinsForTesting(titleSfxBuiltins());
    const bool pack = fs::is_directory(TitleLibrary::packDir() / "fonts");
    ASSERT_TRUE(pack) << "the staged pack: " << TitleLibrary::packDir().string();
    static const std::set<std::string> punches = {"stamp_in", "zoom_punch", "slide_in", "pop_in"};
    for (const char* id : SFX_IDS) {
        SCOPED_TRACE(id);
        std::shared_ptr<const TitleTemplate> tmpl = TitleLibrary::get().templateDoc(id, nullptr);
        ASSERT_TRUE(tmpl);
        SfxStyle style;
        ASSERT_TRUE(sfxStyleOf(*tmpl, style));
        EXPECT_GT(style.chaos, 0.0);
        EXPECT_NE(findPackFont(style.fallbackFont), nullptr) << style.fallbackFont;
        titleart::TitleArtDoc doc = tmpl->doc;
        TitleSfxJson* layer = sfxTextLayer(doc);
        ASSERT_NE(layer, nullptr);
        // per-letter chaos: every letter of the stored text, not the identity
        const std::string stored = (*layer)["text"].get<std::string>();
        const TitleSfxJson chaos = sfxChaosChars(style, titlefonts::utf8CodePoints(stored).size());
        EXPECT_EQ((*layer)["chars"].size(), chaos.size());
        bool scattered = false;
        for (auto it = chaos.begin(); it != chaos.end(); ++it) {
            ASSERT_TRUE((*layer)["chars"].contains(it.key())) << it.key();
            const TitleSfxJson& got = (*layer)["chars"][it.key()];
            EXPECT_NEAR(got["rotation"].get<double>(), it.value()["rotation"].get<double>(), 1e-6) << it.key();
            EXPECT_NEAR(got["scale"].get<double>(), it.value()["scale"].get<double>(), 1e-6) << it.key();
            scattered = scattered || it.value()["rotation"].get<double>() != 0.0;
        }
        EXPECT_TRUE(scattered);
        // an outline: a dark rim, a light one around it, 5 to 16 % of the size in all
        const TitleSfxJson& rims = (*layer)["style"]["rims"];
        ASSERT_GE(rims.size(), 2u);
        double total = 0.0;
        for (const TitleSfxJson& rim : rims) total += rim.value("width", 0.0);
        EXPECT_GE(total, 5.0);
        EXPECT_LE(total, 16.0);
        EXPECT_EQ(rims[1]["material"]["fill"].value("color", std::string()), "#ffffff");
        // the fonts render both samples
        ASSERT_FALSE(tmpl->placeholders().empty());
        const TitleSfxJson& placeholder = tmpl->placeholders()[0];
        for (const char* language : {"en", "ja"}) {
            const std::string sample = placeholder["sample"].value(language, std::string());
            EXPECT_EQ(titleSfxUncovered(titleSfxFontChain(*layer), sample), "") << language << " sample " << sample;
        }
        // one animation: a punch-in done by 0.2 s, held, faded out by about 1.2 s
        const titleanim::TitleAnimationSet set = titleart::readAnimationSet(doc);
        ASSERT_EQ(set.animations.size(), 1u);
        const titleanim::TitleAnimation& a = set.animations[0];
        EXPECT_EQ(a.name, SFX_ANIMATION);
        EXPECT_EQ(set.defaultName, SFX_ANIMATION);
        EXPECT_NEAR(a.duration, 1.2, 1e-4);
        EXPECT_EQ(a.wrap, titleanim::AnimWrap::Once);
        bool punch = false, fade = false;
        for (const titleanim::TitleTrack& t : a.tracks) {
            EXPECT_FALSE(t.orphan) << t.field;
            if (punches.count(t.fromPreset) && !t.keys.empty() && t.field != "opacity") {
                punch = true;
                // Stamp In's landing shake (transform.position) starts at the landing and runs
                // its own 0.25 s past it (editor/resources/titleart/animation-presets/stamp_in.json)
                const bool landingShake = t.fromPreset == "stamp_in" && t.field == "transform.position";
                const float doneBy = landingShake ? t.keys.front().key.time : t.keys.back().key.time;
                EXPECT_LE(doneBy, 0.2f + 1e-4f) << t.fromPreset << " " << t.field;
            }
            if (t.layer.empty() && t.field == "opacity" && !t.keys.empty()) {
                fade = true;
                EXPECT_NEAR(t.keys.back().key.time, 1.2f, 1e-4f);
                EXPECT_FLOAT_EQ(t.keys.back().key.value[0], 0.0f);
            }
        }
        EXPECT_TRUE(punch) << "a punch-in track";
        EXPECT_TRUE(fade) << "a fade-out";
    }
}

TEST_F(TitleSfx, ScatterIsSeededPerLetter) {
    SfxStyle style;
    style.chaos = 0.4;
    style.seed = 9;
    const TitleSfxJson three = sfxChaosChars(style, 3), five = sfxChaosChars(style, 5);
    ASSERT_EQ(three.size(), 3u);
    ASSERT_EQ(five.size(), 5u);
    // a longer text keeps the letters it shares with a shorter one
    for (const char* key : {"0", "1", "2"}) EXPECT_EQ(three[key], five[key]) << key;
    EXPECT_NE(five["0"], five["1"]);
    for (auto it = five.begin(); it != five.end(); ++it) {
        EXPECT_LE(std::fabs(it.value()["rotation"].get<double>()), 0.4 * 0.35 * 180.0 / 3.14159265358979323846 + 0.01);
        EXPECT_LE(std::fabs(it.value()["scale"].get<double>() - 1.0), 0.4 * 0.25 + 0.01);
        EXPECT_LE(std::fabs(it.value()["offset"][1].get<double>()), 0.4 * 17.5 + 0.01);
    }
    SfxStyle other = style;
    other.seed = 10;
    EXPECT_NE(sfxChaosChars(other, 3), three);
    SfxStyle still = style;
    still.chaos = 0.0;
    EXPECT_TRUE(sfxChaosChars(still, 3).empty());
}

TEST_F(TitleSfx, ApplyTemplateScattersTheTextItIsGiven) {
    TitleLibrary::get().setBuiltinsForTesting(titleSfxBuiltins());
    titleart::NewTitleArtOptions o;
    o.text = "WHAM!!";
    o.idSeed = 0x17;
    TitleOpsOptions options;
    options.idSeed = 0x1717;
    // the template holds BAM!'s four letters; the carried text has six
    const TitleOpsResult r = TitleArtOps::apply(titleart::makeNewTitleArt(o), TitleSfxJson{{"op", "apply_template"}, {"template", "sfx/bang"}, {"keep_text", true}}, options);
    ASSERT_TRUE(r.ok) << r.error();
    titleart::TitleArtDoc doc = r.doc;
    const TitleSfxJson* layer = sfxTextLayer(doc);
    ASSERT_NE(layer, nullptr);
    EXPECT_EQ((*layer)["text"], "WHAM!!");
    std::shared_ptr<const TitleTemplate> tmpl = TitleLibrary::get().templateDoc("sfx/bang", nullptr);
    ASSERT_TRUE(tmpl);
    SfxStyle style;
    ASSERT_TRUE(sfxStyleOf(*tmpl, style));
    const TitleSfxJson chaos = sfxChaosChars(style, 6);
    ASSERT_EQ((*layer)["chars"].size(), 6u);
    EXPECT_NEAR((*layer)["chars"]["5"]["rotation"].get<double>(), chaos["5"]["rotation"].get<double>(), 1e-6);
}

// ---- making a title from text ----

TEST_F(TitleSfxProject, LatinKanaAndKanjiMakeLoadableTitles) {
    const struct {
        const char* ref;
        const char* text;
    } cases[] = {{"sfx/bang", "BAM!"}, {"sfx/impact", "ドカーン"}, {"sfx/slash", "斬撃"}, {"sfx/rumble", ""}};
    int n = 0;
    for (const auto& c : cases) {
        SCOPED_TRACE(std::string(c.ref) + " " + c.text);
        const std::string path = folder + "/title" + std::to_string(n++) + ".titleart";
        const SfxTitleResult r = planSfxTitle(titleSfxProject(), c.ref, c.text, path);
        ASSERT_TRUE(r.ok) << r.code << ": " << r.error;
        EXPECT_FALSE(fs::exists(r.path)) << "a plan writes nothing";
        const titleart::TitleArtParseResult parsed = titleart::parseTitleArt(r.documentText);
        ASSERT_TRUE(parsed.ok) << parsed.error.toString();
        EXPECT_EQ(titleart::writeTitleArt(parsed.doc), r.documentText) << "canonical";
        titleart::TitleArtDoc doc = parsed.doc;
        const TitleSfxJson* layer = sfxTextLayer(doc);
        ASSERT_NE(layer, nullptr);
        std::shared_ptr<const TitleTemplate> tmpl = TitleLibrary::get().templateDoc(c.ref, nullptr);
        ASSERT_TRUE(tmpl);
        titleart::TitleArtDoc templateDoc = tmpl->doc;
        const std::string expected = std::string(c.text).empty() ? (*sfxTextLayer(templateDoc))["text"].get<std::string>() : std::string(c.text);
        EXPECT_EQ((*layer)["text"], expected);
        EXPECT_EQ((*layer)["chars"].size(), titlefonts::utf8CodePoints(expected).size());
        // the template's style and animation
        EXPECT_EQ((*layer)["font"], (*sfxTextLayer(templateDoc))["font"]);
        EXPECT_EQ((*layer)["style"]["rims"].size(), (*sfxTextLayer(templateDoc))["style"]["rims"].size());
        EXPECT_EQ(r.animation, SFX_ANIMATION);
        const titleanim::TitleAnimationSet made = titleart::readAnimationSet(doc), source = titleart::readAnimationSet(templateDoc);
        ASSERT_NE(made.find(SFX_ANIMATION), nullptr);
        ASSERT_NE(source.find(SFX_ANIMATION), nullptr);
        EXPECT_EQ(made.find(SFX_ANIMATION)->tracks.size(), source.find(SFX_ANIMATION)->tracks.size());
        for (const titleanim::TitleTrack& t : made.find(SFX_ANIMATION)->tracks) {
            EXPECT_TRUE(t.layer.empty() || titleart::findLayer(doc.root, t.layer)) << t.field << " follows its layer's new id";
        }
        EXPECT_TRUE(r.fallback.is_null()) << r.fallback.dump();
        EXPECT_TRUE(r.writeItems().back().path == r.path) << "the document is written last";
    }
}

TEST_F(TitleSfxProject, AFaceForCharactersTheTemplateLacksIsReported) {
    // U+4E2B: in the family's fallback face, in none of Impact's
    const SfxTitleResult r = planSfxTitle(titleSfxProject(), "sfx/impact", "\xE4\xB8\xAB!", folder + "/fallback.titleart");
    ASSERT_TRUE(r.ok) << r.code << ": " << r.error;
    ASSERT_TRUE(r.fallback.is_object());
    EXPECT_EQ(r.fallback.value("font", std::string()), "mochiy-pop-one");
    EXPECT_EQ(r.fallback.value("chars", std::string()), "\xE4\xB8\xAB");
    EXPECT_EQ(r.fallback.value("missing", std::string()), "");
    titleart::TitleArtDoc doc = r.doc;
    const TitleSfxJson* layer = sfxTextLayer(doc);
    ASSERT_NE(layer, nullptr);
    ASSERT_FALSE((*layer)["fallback_fonts"].empty());
    EXPECT_EQ((*layer)["fallback_fonts"][0].value("path", std::string()), "TitleArt/Fonts/mochiy-pop-one/MochiyPopOne-Regular.ttf");
    bool imported = false;
    for (const TitleOpFile& f : r.files) imported = imported || f.path.filename() == "MochiyPopOne-Regular.ttf";
    EXPECT_TRUE(imported) << "the fallback face is copied into the project with the title";
    // red control: a text the template's face renders needs no fallback
    const SfxTitleResult covered = planSfxTitle(titleSfxProject(), "sfx/impact", "\xE3\x83\x89\xE3\x83\xB3!", folder + "/covered.titleart");
    ASSERT_TRUE(covered.ok) << covered.error;
    EXPECT_TRUE(covered.fallback.is_null());
}

TEST_F(TitleSfxProject, RefusesWhatItCannotMake) {
    EXPECT_EQ(planSfxTitle(nullptr, "sfx/impact", "A", folder + "/a.titleart").code, "no_project");
    EXPECT_EQ(planSfxTitle(titleSfxProject(), "sfx/impact", "A", folder + "/a.png").code, "bad_path");
    EXPECT_EQ(planSfxTitle(titleSfxProject(), "sfx/nothing", "A", folder + "/a.titleart").code, "library_item_not_found");
    EXPECT_EQ(planSfxTitle(titleSfxProject(), "sfx/impact", "A", "/tmp/outside.titleart").code, "bad_path");
}

TEST_F(TitleSfxProject, CreateIsOneUndoStep) {
    const size_t position = titleSfxHistory()->position();
    const SfxTitleResult r = createSfxTitle(titleSfxProject(), "sfx/pop", "POW!", folder + "/pop.titleart");
    ASSERT_TRUE(r.ok) << r.code << ": " << r.error;
    EXPECT_EQ(titleSfxHistory()->position(), position + 1);
    ASSERT_TRUE(fs::exists(r.path));
    for (const TitleOpFile& f : r.files) EXPECT_TRUE(fs::exists(f.path)) << f.path.string();
    std::string error;
    std::shared_ptr<TitleArtDocument> document = TitleArtDocument::open(titleSfxProject(), r.path.string(), &error);
    ASSERT_TRUE(document) << error;
    EXPECT_NE(titleart::readAnimationSet(document->doc()).find(SFX_ANIMATION), nullptr);
    document.reset();
    TitleArtDocument::closeAll();
    ASSERT_TRUE(titleSfxHistory()->undo());
    EXPECT_FALSE(fs::exists(r.path)) << "undo removes the title";
    for (const TitleOpFile& f : r.files) EXPECT_FALSE(fs::exists(f.path)) << f.path.string() << ": and what it imported, in the same step";
}

TEST_F(TitleSfxProject, ACallerFoldsTheWritesIntoItsOwnStep) {
    const SfxTitleResult r = planSfxTitle(titleSfxProject(), "sfx/emote", "!?", folder + "/emote.titleart");
    ASSERT_TRUE(r.ok) << r.code << ": " << r.error;
    // the caller's own file (an effect naming the title) and the title's, in one step
    std::vector<WriteFilesCmd::Item> items = r.writeItems();
    const fs::path own = titleSfxHeadless().dir / folder / "effect.json";
    items.push_back({own, "{\"lettering\": \"emote.titleart\"}\n"});
    Project* project = titleSfxProject();
    auto* command = new WriteFilesCmd(std::move(items), [project](const std::vector<fs::path>& paths) { sfxTitleFilesWritten(project, paths); });
    command->setName("Add Lettering");
    const size_t position = titleSfxHistory()->position();
    ASSERT_TRUE(titleSfxHistory()->addCommand(command));
    EXPECT_EQ(titleSfxHistory()->position(), position + 1);
    EXPECT_EQ(titleSfxRead(r.path), r.documentText);
    EXPECT_TRUE(fs::exists(own));
    ASSERT_TRUE(titleSfxHistory()->undo());
    EXPECT_FALSE(fs::exists(r.path));
    EXPECT_FALSE(fs::exists(own));
    for (const TitleOpFile& f : r.files) EXPECT_FALSE(fs::exists(f.path)) << f.path.string();
}

}  // namespace TitleSfxTest_cpp
