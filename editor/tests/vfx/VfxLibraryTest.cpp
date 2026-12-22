// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R21, R22, R55, R80-R86, AC33, AC34, AC40: the library reads each kind's file format from
// the three scopes (Starters in family folders too), lists and searches them, names the nearest id
// on a miss, saves a Starter, Kit or Layer Preset that reads back, moves deleted items to the
// trash, holds built-ins (not project or user items) to the denied terms and to a clean read, and
// its entries drive edit_vfx's use, add_layer, apply_style and apply_color_scheme. Kits merge with
// fresh ids and leave the effect's layers as they were; every built-in Kit merges. The built-in
// images are embedded with it. Every built-in entry passes `vfx-library verify`'s CPU half (AC33),
// whose findings name what is wrong, and a pre-rendered thumbnail carries its recipe (R79).

#include "vfx/VfxLibrary.h"
#include "vfx/VfxLibraryVerify.h"
#include "vfx/VfxOps.h"

#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include "TempDir.h"
#include "pose/PoseImage.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace VfxLibraryTest_cpp {

using namespace jasperengine;
namespace ev = jasperengine::editor::vfxedit;
using jasperengine::editor::PoseColor;
using jasperengine::editor::PoseImage;
namespace fs = std::filesystem;

namespace {

    const char* const kVfxLibShockwave = R"({"format": "jasperengine.vfx.layerPreset", "version": 1,
        "library": {"id": "shockwave", "name": {"en": "Shockwave"}, "tags": ["impact", "ring"], "synonyms": ["blast ring"],
                    "provenance": {"source": "test"}},
        "layer": {"type": "mesh", "duration": 0.6, "shape": "ring", "innerRadius": 0.9, "gradient": "fire"},
        "gradients": {"fire": {"colorKeys": [[0, 0.5, 0.05, 0.02], [1, 1, 0.9, 0.5]], "alphaKeys": []}}})";

    const char* const kVfxLibGlints = R"({"format": "jasperengine.vfx.layerPreset", "version": 1,
        "library": {"id": "glints", "name": {"en": "Glints"}, "tags": ["sparkle"], "provenance": {"source": "test"}},
        "layer": {"type": "mesh", "shape": "spikes"}})";

    const char* const kVfxLibToonFire = R"({"format": "jasperengine.vfx.surfaceStyle", "version": 1,
        "library": {"id": "toon_fire", "name": {"en": "Toon Fire"}, "tags": ["fire"], "provenance": {"source": "test"}},
        "values": {"pattern": "clouds", "contrast": 1.15, "distortion": 0.7, "cutoff": 0.3, "fill": 0, "bands": 5,
                   "additive": 0.35, "intensity": 1.35,
                   "gradient": {"colorKeys": [[0, 0.478, 0.047, 0.02], [1, 1, 0.984, 0.878]], "alphaKeys": []}}})";

    const char* const kVfxLibFire = R"({"format": "jasperengine.vfx.gradient", "version": 1,
        "library": {"id": "fire", "name": {"en": "Fire"}, "provenance": {"source": "test"}},
        "gradient": {"colorKeys": [[0, 0.5, 0.05, 0.02], [0.5, 1, 0.5, 0.1], [1, 1, 1, 0.8]], "alphaKeys": []}})";

    const char* const kVfxLibBlood = R"({"format": "jasperengine.vfx.colorScheme", "version": 1,
        "library": {"id": "blood", "name": {"en": "Blood"}, "provenance": {"source": "test"}}, "hue": 355, "saturation": 0.85})";

    const char* const kVfxLibKit = R"({"format": "jasperengine.vfx", "version": 1, "duration": 1, "seed": 3,
        "markers": {"hit": 0.2},
        "paths": {"swing": {"template": "line"}},
        "gradients": {"main": {"colorKeys": [[0, 1, 0.5, 0], [1, 1, 1, 1]], "alphaKeys": []}},
        "layers": {
            "blade": {"name": "Blade", "type": "ribbon", "order": 0, "start": {"at": "hit", "offset": 0.05}, "duration": 0.5,
                      "placement": {"path": "swing"}, "gradient": "main"},
            "flash": {"name": "Flash", "type": "screen", "order": 1, "start": {"at": "hit"}, "duration": 0.2}
        },
        "library": {"id": "kit/impact", "name": {"en": "Impact Kit"}, "tags": ["impact"], "provenance": {"source": "test"}}})";

    const char* const kVfxLibStarter = R"({"format": "jasperengine.vfx", "version": 1, "duration": 1.2,
        "layers": {"core": {"name": "Core", "type": "mesh", "order": 0, "duration": 0.7, "shape": "sphere"}},
        "library": {"id": "blast/test_burst", "name": {"en": "Test Burst"}, "tags": ["blast"], "provenance": {"source": "test"}}})";

    const char* const kVfxLibEffect = R"({"format": "jasperengine.vfx", "version": 1, "duration": 1.5, "seed": 1,
        "markers": {"impact": 0.12},
        "paths": {"swing": {"template": "arc", "radius": 2}},
        "gradients": {"main": {"colorKeys": [[0, 0.1, 0.1, 0.5], [1, 1, 1, 1]], "alphaKeys": []}},
        "layers": {
            "blade": {"name": "Blade", "type": "ribbon", "order": 0, "start": {"at": "impact"}, "duration": 0.8,
                      "placement": {"path": "swing"}, "width": 1.1, "gradient": "main"},
            "ring": {"name": "Ring", "type": "mesh", "order": 1, "start": 0.1, "duration": 0.7, "spin": 90}
        }})";

    std::map<std::string, std::string> vfxLibBuiltins(){
        return {
            {"layer-presets/shockwave.json", kVfxLibShockwave},
            {"layer-presets/glints.json", kVfxLibGlints},
            {"surface-styles/toon_fire.json", kVfxLibToonFire},
            {"gradients/fire.json", kVfxLibFire},
            {"color-schemes/blood.json", kVfxLibBlood},
            {"kits/impact.vfx", kVfxLibKit},
            {"starters/blast/test_burst.vfx", kVfxLibStarter},
        };
    }

    vfx::VfxDocument vfxLibDoc(const char* text = kVfxLibEffect){
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        EXPECT_TRUE(vfx::VfxCodec::read(text, doc, issues));
        return doc;
    }

    // what the caller's command does with a save's writes
    void vfxLibCommit(const test::TempDir& tmp, const std::vector<ev::VfxLibraryWrite>& writes){
        for (const ev::VfxLibraryWrite& w : writes){
            const std::string relative = w.path.lexically_relative(tmp.path()).generic_string();
            if (w.remove) fs::remove(w.path);
            else tmp.write(relative, w.content);
        }
    }

}

TEST(VfxLibrary, ListsSearchesAndNamesTheNearest){
    ev::VfxLibrary lib;
    lib.setBuiltinFiles(vfxLibBuiltins());
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::LayerPreset).size(), 2u);
    EXPECT_TRUE(lib.problems().empty()) << lib.problems().front();

    ev::VfxLibraryQuery query;
    query.text = "blast";
    std::vector<const ev::VfxLibraryEntry*> hits = lib.list(ev::VfxLibraryKind::LayerPreset, query);
    ASSERT_EQ(hits.size(), 1u);
    EXPECT_EQ(hits[0]->id, "shockwave");
    query.text = "";
    query.tags = {"sparkle"};
    hits = lib.list(ev::VfxLibraryKind::LayerPreset, query);
    ASSERT_EQ(hits.size(), 1u);
    EXPECT_EQ(hits[0]->id, "glints");
    query.tags.clear();
    query.text = "zzz";
    EXPECT_TRUE(lib.list(ev::VfxLibraryKind::LayerPreset, query).empty());

    const ev::VfxLibraryEntry* kit = lib.find(ev::VfxLibraryKind::Kit, "kit/impact");
    ASSERT_NE(kit, nullptr);
    EXPECT_EQ(kit->family, "kit");
    EXPECT_EQ(kit->name(), "Impact Kit");
    ev::VfxLookupError error;
    EXPECT_EQ(lib.find(ev::VfxLibraryKind::LayerPreset, "shockwav", &error), nullptr);
    EXPECT_EQ(error.nearest, "shockwave");
    EXPECT_EQ(error.valid.size(), 2u);

    EXPECT_EQ(ev::VfxLibrary::useOp(*kit)["op"].get<std::string>(), "use");
    EXPECT_EQ(ev::VfxLibrary::useOp(*kit)["kit"].get<std::string>(), "kit/impact");
    EXPECT_EQ(ev::VfxLibrary::useOp(*lib.find(ev::VfxLibraryKind::LayerPreset, "glints"))["preset"].get<std::string>(), "glints");

    // a file that does not read is left out and named
    std::map<std::string, std::string> broken = vfxLibBuiltins();
    broken["layer-presets/bad.json"] = R"({"format": "jasperengine.vfx.layerPreset", "version": 1, "library": {"id": "bad"},
                                          "layer": {"type": "mesh", "shpae": "ring"}})";
    lib.setBuiltinFiles(broken);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::LayerPreset).size(), 2u);
    ASSERT_EQ(lib.problems().size(), 1u);
    EXPECT_NE(lib.problems()[0].find("bad.json"), std::string::npos);
}

TEST(VfxLibrary, ScopesSaveReadBackAndDeleteToTrash){
    test::TempDir tmp;
    ev::VfxLibrary lib;
    lib.setBuiltinFiles(vfxLibBuiltins());
    lib.setProject(tmp.path() / "project");
    lib.setUserDir(tmp.path() / "user");
    const vfx::VfxDocument doc = vfxLibDoc();

    ev::VfxLibrarySaveRequest starter;
    starter.kind = ev::VfxLibraryKind::Starter;
    starter.scope = ev::VfxLibraryScope::Project;
    starter.slug = "my_slash";
    starter.nameEn = "My Slash";
    starter.tags = {"slash"};
    const ev::VfxLibraryWriteResult saved = lib.save(doc, starter);
    ASSERT_TRUE(saved.ok) << saved.error;
    ASSERT_EQ(saved.writes.size(), 1u);
    EXPECT_EQ(saved.writes[0].path.generic_string(),
              (tmp.path() / "project" / "EditorSettings" / "VfxLibrary" / "starters" / "my_slash.vfx").generic_string());
    vfxLibCommit(tmp, saved.writes);

    const ev::VfxLibraryEntry* entry = lib.find(ev::VfxLibraryKind::Starter, "project/my_slash");
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->scope, ev::VfxLibraryScope::Project);
    EXPECT_EQ(entry->nameEn, "My Slash");
    EXPECT_FALSE(entry->provenance.is_null());
    vfx::VfxDocument back;
    ASSERT_TRUE(ev::VfxLibrary::document(*entry, back));
    EXPECT_EQ(back.library.id, "project/my_slash");
    EXPECT_EQ(vfx::VfxCodec::layerToJson(*back.layers.find("blade")).dump(), vfx::VfxCodec::layerToJson(*doc.layers.find("blade")).dump());
    const vfx::VfxDocument fresh = ev::documentFromStarter(back);
    EXPECT_EQ(fresh.fromStarter, "project/my_slash");
    EXPECT_FALSE(fresh.hasLibrary);
    EXPECT_FALSE(lib.save(doc, starter).ok);

    // a Kit of one layer keeps what it refers to and names its slots
    ev::VfxLibrarySaveRequest kit = starter;
    kit.kind = ev::VfxLibraryKind::Kit;
    kit.scope = ev::VfxLibraryScope::User;
    kit.slug = "edge";
    kit.nameEn = "Edge Kit";
    kit.layers = {"blade"};
    const ev::VfxLibraryWriteResult kitSaved = lib.save(doc, kit);
    ASSERT_TRUE(kitSaved.ok) << kitSaved.error;
    // a User-scope item lives outside every project: written now, atomically, with no undo step
    std::string written;
    ASSERT_TRUE(ev::writeVfxLibraryFiles(nullptr, kit.scope, kitSaved.writes, "Save To Library " + kitSaved.id, written)) << written;
    EXPECT_TRUE(tmp.exists("user/kits/edge.vfx"));
    const ev::VfxLibraryEntry* kitEntry = lib.find(ev::VfxLibraryKind::Kit, "user/edge");
    ASSERT_NE(kitEntry, nullptr);
    vfx::VfxDocument kitDoc;
    ASSERT_TRUE(ev::VfxLibrary::document(*kitEntry, kitDoc));
    EXPECT_EQ(kitDoc.layers.size(), 1u);
    EXPECT_TRUE(kitDoc.paths.contains("swing"));
    EXPECT_TRUE(kitDoc.gradients.contains("main"));
    EXPECT_TRUE(kitDoc.markers.contains("impact"));
    EXPECT_EQ(kitDoc.library.unknown["slots"]["marker"].get<std::string>(), "impact");

    // a Layer Preset of one layer reads back with its values and its role
    ev::VfxLibrarySaveRequest preset = starter;
    preset.kind = ev::VfxLibraryKind::LayerPreset;
    preset.slug = "blade";
    preset.nameEn = "Blade";
    preset.layers = {"blade"};
    const ev::VfxLibraryWriteResult presetSaved = lib.save(doc, preset);
    ASSERT_TRUE(presetSaved.ok) << presetSaved.error;
    vfxLibCommit(tmp, presetSaved.writes);
    const ev::VfxLibraryEntry* presetEntry = lib.find(ev::VfxLibraryKind::LayerPreset, "project/blade");
    ASSERT_NE(presetEntry, nullptr);
    ev::VfxLayerPreset layer;
    ASSERT_TRUE(ev::VfxLibrary::layerPreset(*presetEntry, layer));
    EXPECT_FLOAT_EQ(vfx::numberOf(layer.layer, "width"), 1.1f);
    EXPECT_TRUE(layer.gradients.contains("main"));
    EXPECT_TRUE(layer.layer.placement.path.empty());
    preset.layers = {"blade", "ring"};
    EXPECT_FALSE(lib.save(doc, preset).ok);

    // delete: built-ins refuse; a project item moves to the trash
    EXPECT_FALSE(lib.deleteToTrash(ev::VfxLibraryKind::LayerPreset, "shockwave", 1000).ok);
    const ev::VfxLibraryWriteResult removed = lib.deleteToTrash(ev::VfxLibraryKind::LayerPreset, "project/blade", 1000);
    ASSERT_TRUE(removed.ok) << removed.error;
    ASSERT_EQ(removed.writes.size(), 2u);
    EXPECT_EQ(removed.writes[0].path.generic_string(),
              (tmp.path() / "project" / "EditorSettings" / "VfxLibrary" / ".trash" / "1000" / "layer-presets" / "blade.json").generic_string());
    EXPECT_EQ(removed.writes[0].content, presetEntry->text);
    EXPECT_TRUE(removed.writes[1].remove);
    vfxLibCommit(tmp, removed.writes);
    EXPECT_EQ(lib.find(ev::VfxLibraryKind::LayerPreset, "project/blade"), nullptr);
    EXPECT_TRUE(tmp.exists("project/EditorSettings/VfxLibrary/.trash/1000/layer-presets/blade.json"));
}

TEST(VfxLibrary, DeniedTermsBindBuiltinsOnly){
    EXPECT_EQ(ev::vfxDeniedTerm("Crescent Slash Remix"), "crescent slash");
    EXPECT_EQ(ev::vfxDeniedTerm("made with VFX.LAB"), "vfx lab");
    EXPECT_EQ(ev::vfxDeniedTerm("Moon Arc"), "");
    // whole words only
    EXPECT_EQ(ev::vfxDeniedTerm("Toon Blaster"), "");

    // AC34 is about what the editor ships: a project or user item may take any name
    test::TempDir tmp;
    ev::VfxLibrary lib;
    lib.setBuiltinFiles(vfxLibBuiltins());
    lib.setProject(tmp.path());
    lib.setUserDir(tmp.path() / "user");
    ev::VfxLibrarySaveRequest request;
    request.kind = ev::VfxLibraryKind::Starter;
    request.scope = ev::VfxLibraryScope::Project;
    request.slug = "boom";
    request.nameEn = "Toon Blast";
    request.tags = {"level up"};
    const ev::VfxLibraryWriteResult r = lib.save(vfxLibDoc(), request);
    EXPECT_TRUE(r.ok) << r.error;
    request.scope = ev::VfxLibraryScope::User;
    EXPECT_TRUE(lib.save(vfxLibDoc(), request).ok);
    request.slug = "Boom!";
    EXPECT_FALSE(lib.save(vfxLibDoc(), request).ok);

    ev::VfxLibraryEntry entry;
    entry.id = "manga/ink_slash";
    entry.nameEn = "Brush Cut";
    ASSERT_EQ(ev::vfxEntryDeniedTerms(entry).size(), 1u);
    EXPECT_EQ(ev::vfxEntryDeniedTerms(entry)[0], "id: ink slash");
}

TEST(VfxLibrary, StartersInFamilyFoldersInEveryScope){
    test::TempDir tmp;
    ev::VfxLibrary lib;
    lib.setBuiltinFiles(vfxLibBuiltins());
    lib.setProject(tmp.path() / "project");
    const ev::VfxLibraryEntry* builtin = lib.find(ev::VfxLibraryKind::Starter, "blast/test_burst");
    ASSERT_NE(builtin, nullptr);
    EXPECT_EQ(builtin->family, "blast");
    EXPECT_EQ(builtin->builtinPath, "starters/blast/test_burst.vfx");

    // a project Starter in a family folder, beside one directly in starters/
    tmp.write("project/EditorSettings/VfxLibrary/starters/blast/my_burst.vfx", kVfxLibStarter);
    tmp.write("project/EditorSettings/VfxLibrary/starters/flat.vfx", kVfxLibStarter);
    const ev::VfxLibraryEntry* nested = lib.find(ev::VfxLibraryKind::Starter, "project/blast/my_burst");
    ASSERT_NE(nested, nullptr) << (lib.problems().empty() ? std::string() : lib.problems().front());
    EXPECT_EQ(nested->family, "blast");
    EXPECT_EQ(nested->scope, ev::VfxLibraryScope::Project);
    const ev::VfxLibraryEntry* flat = lib.find(ev::VfxLibraryKind::Starter, "project/flat");
    ASSERT_NE(flat, nullptr);
    EXPECT_EQ(flat->family, "project");

    // the trash keeps the family folder
    const ev::VfxLibraryWriteResult removed = lib.deleteToTrash(ev::VfxLibraryKind::Starter, "project/blast/my_burst", 7);
    ASSERT_TRUE(removed.ok) << removed.error;
    ASSERT_EQ(removed.writes.size(), 2u);
    EXPECT_EQ(removed.writes[0].path.generic_string(),
              (tmp.path() / "project" / "EditorSettings" / "VfxLibrary" / ".trash" / "7" / "starters" / "blast" / "my_burst.vfx").generic_string());
    vfxLibCommit(tmp, removed.writes);
    EXPECT_EQ(lib.find(ev::VfxLibraryKind::Starter, "project/blast/my_burst"), nullptr);
    EXPECT_NE(lib.find(ev::VfxLibraryKind::Starter, "project/flat"), nullptr);
}

TEST(VfxLibrary, BuiltinDocumentsMustReadClean){
    // a member the codec does not know is kept in a project file, but a built-in is a load problem
    std::string kit = kVfxLibKit;
    const std::string marker = "\"provenance\": {\"source\": \"test\"}}}";
    ASSERT_NE(kit.find(marker), std::string::npos);
    kit.replace(kit.find(marker), marker.size(), "\"provenance\": {\"source\": \"test\"}, \"slots\": {\"marker\": \"hit\"}}}");
    std::map<std::string, std::string> files = vfxLibBuiltins();
    files["kits/impact.vfx"] = kit;
    ev::VfxLibrary lib;
    lib.setBuiltinFiles(files);
    EXPECT_TRUE(lib.entries(ev::VfxLibraryKind::Kit).empty());
    ASSERT_EQ(lib.problems().size(), 1u);
    EXPECT_NE(lib.problems()[0].find("kits/impact.vfx"), std::string::npos) << lib.problems()[0];

    test::TempDir tmp;
    tmp.write("user/kits/impact.vfx", kit);
    lib.setUserDir(tmp.path() / "user");
    EXPECT_NE(lib.find(ev::VfxLibraryKind::Kit, "user/impact"), nullptr);
}

TEST(VfxLibrary, BuiltinsReadClean){
    ev::VfxLibrary lib;
    for (const ev::VfxLibraryKind kind : ev::VFX_LIBRARY_KINDS) lib.entries(kind);
    for (const std::string& problem : lib.problems()) ADD_FAILURE() << problem;
    // R21, R22, R86, R85, R82, R80: every file the editor embeds is an entry
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::LayerPreset).size(), 25u);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::SurfaceStyle).size(), 10u);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::Gradient).size(), 12u);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::ColorScheme).size(), 10u);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::Kit).size(), 5u);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::Starter).size(), 26u);

    // each reads as its kind
    for (const ev::VfxLibraryEntry& e : lib.entries(ev::VfxLibraryKind::LayerPreset)){
        ev::VfxLayerPreset preset;
        std::string error;
        EXPECT_TRUE(ev::VfxLibrary::layerPreset(e, preset, &error)) << e.builtinPath << ": " << error;
        EXPECT_EQ(e.id.find('/'), std::string::npos) << e.id;
    }
    for (const ev::VfxLibraryEntry& e : lib.entries(ev::VfxLibraryKind::SurfaceStyle)){
        ev::VfxSurfaceStyle style;
        std::string error;
        EXPECT_TRUE(ev::VfxLibrary::surfaceStyle(e, style, &error)) << e.builtinPath << ": " << error;
        // R22: Halftone, Solid Paint and Hot Glow keep the layer's gradient
        EXPECT_EQ(style.keepsGradient, e.id == "halftone" || e.id == "solid_paint" || e.id == "hot_glow") << e.id;
    }
    const ev::VfxLibraryEntry* shockwave = lib.find(ev::VfxLibraryKind::LayerPreset, "shockwave");
    ASSERT_NE(shockwave, nullptr);
    ev::VfxLayerPreset preset;
    ASSERT_TRUE(ev::VfxLibrary::layerPreset(*shockwave, preset));
    EXPECT_EQ(preset.layer.name, "Shockwave");
    EXPECT_TRUE(preset.gradients.contains("main"));
    const ev::VfxLibraryEntry* starter = lib.find(ev::VfxLibraryKind::Starter, "blast/cartoon_fireball");
    ASSERT_NE(starter, nullptr);
    EXPECT_EQ(starter->family, "blast");
    EXPECT_NE(lib.find(ev::VfxLibraryKind::Kit, "kit/manga_punch"), nullptr);
}

TEST(VfxLibrary, BuiltinKitsMergeIntoAnEffect){
    ev::VfxLibrary lib;
    ev::VfxOpContext ctx;
    ctx.library = &lib;
    ASSERT_EQ(lib.entries(ev::VfxLibraryKind::Kit).size(), 5u);
    for (const ev::VfxLibraryEntry& e : lib.entries(ev::VfxLibraryKind::Kit)){
        SCOPED_TRACE(e.id);
        vfx::VfxDocument kit;
        ASSERT_TRUE(ev::VfxLibrary::document(e, kit));
        vfx::VfxDocument doc = vfxLibDoc();
        const size_t before = doc.layers.size();
        ev::VfxOpResult r;
        vfx::Json op = ev::VfxLibrary::useOp(e);
        // onto the effect's impact when the kit has one (its first marker is its anchor)
        if (!kit.markers.empty()) op["at"] = "impact";
        ASSERT_TRUE(ev::applyOps(doc, vfx::Json::array({op}), ctx, r)) << ev::vfxOpErrorText(r.error);
        EXPECT_EQ(doc.layers.size(), before + kit.layers.size());
        EXPECT_EQ(r.addedLayers.size(), kit.layers.size());
    }
}

TEST(VfxLibrary, BuiltinImagesAreEmbedded){
    std::string bytes;
    ASSERT_TRUE(ev::vfxBuiltinResource("vfx/patterns/clouds.png", bytes));
    ASSERT_GT(bytes.size(), 8u);
    EXPECT_EQ(bytes.substr(1, 3), "PNG");
    ASSERT_TRUE(ev::vfxBuiltinResource("vfx/sprites/star.png", bytes));
    EXPECT_EQ(bytes.substr(1, 3), "PNG");
    EXPECT_FALSE(ev::vfxBuiltinResource("vfx/patterns/none.png", bytes));
    EXPECT_FALSE(ev::vfxBuiltinResource("patterns/clouds.png", bytes));
    EXPECT_FALSE(ev::vfxBuiltinResource("vfx/layer-presets/shockwave.json", bytes));
}

TEST(VfxLibrary, MergeKeepsExistingLayers){
    ev::VfxLibrary lib;
    lib.setBuiltinFiles(vfxLibBuiltins());
    vfx::VfxDocument doc = vfxLibDoc();
    const vfx::VfxDocument before = doc;
    ev::VfxOpContext ctx;
    ctx.library = &lib;
    ev::VfxOpResult r;
    ASSERT_TRUE(ev::applyOps(doc, vfx::Json::parse(R"([{"op": "use", "kit": "kit/impact", "at": "impact", "path": "swing", "role": "main"}])"),
                             ctx, r))
        << ev::vfxOpErrorText(r.error);

    // the effect's layers are as they were
    for (const auto& e : before.layers)
        EXPECT_EQ(vfx::VfxCodec::layerToJson(*doc.layers.find(e.id)).dump(), vfx::VfxCodec::layerToJson(e.value).dump()) << e.id;
    // the kit's, with fresh ids, on top, on the effect's marker, path and role
    ASSERT_EQ(r.addedLayers, (std::vector<std::string>{"blade2", "flash"}));
    const vfx::Layer& blade = *doc.layers.find("blade2");
    EXPECT_EQ(blade.name, "Blade 2");
    EXPECT_EQ(blade.order, 2);
    EXPECT_EQ(blade.start.marker, "impact");
    EXPECT_FLOAT_EQ(blade.start.offset, 0.05f);
    EXPECT_EQ(blade.placement.path, "swing");
    EXPECT_EQ(vfx::tokenOf(blade, "gradient"), "main");
    EXPECT_EQ(doc.layers.find("flash")->order, 3);
    EXPECT_TRUE(r.addedPaths.empty());
    EXPECT_TRUE(r.addedGradients.empty());
    EXPECT_EQ(doc.paths.size(), 1u);

    // without slots mapped, its own path, role and marker come along under fresh ids
    vfx::VfxDocument second = vfxLibDoc();
    ASSERT_TRUE(ev::applyOps(second, vfx::Json::parse(R"([{"op": "use", "kit": "kit/impact", "at": 0.5, "scale": 2}])"), ctx, r))
        << ev::vfxOpErrorText(r.error);
    EXPECT_EQ(r.addedPaths, std::vector<std::string>{"swing2"});
    EXPECT_EQ(r.addedGradients, std::vector<std::string>{"main2"});
    EXPECT_EQ(r.addedMarkers, std::vector<std::string>{"hit"});
    EXPECT_FLOAT_EQ(second.markers.find("hit")->time, 0.5f);
    EXPECT_FLOAT_EQ(vfx::pathParam(*second.paths.find("swing2"), "length"), 10.0f);
    EXPECT_EQ(second.layers.find("blade2")->placement.path, "swing2");

    EXPECT_FALSE(ev::applyOps(second, vfx::Json::parse(R"([{"op": "use", "kit": "kit/impakt"}])"), ctx, r));
    EXPECT_EQ(r.error.nearest, "kit/impact");
}

TEST(VfxLibrary, PresetsStylesAndSchemesThroughOps){
    ev::VfxLibrary lib;
    lib.setBuiltinFiles(vfxLibBuiltins());
    vfx::VfxDocument doc = vfxLibDoc();
    ev::VfxOpContext ctx;
    ctx.library = &lib;
    ev::VfxOpResult r;
    ASSERT_TRUE(ev::applyOps(doc, vfx::Json::parse(R"([
        {"op": "add_layer", "preset": "shockwave"},
        {"op": "apply_style", "layer": "Ring", "style": "toon_fire"},
        {"op": "set_gradient", "id": "accent", "preset": "fire"},
        {"op": "apply_color_scheme", "scheme": "blood"}])"), ctx, r))
        << ev::vfxOpErrorText(r.error);
    ASSERT_EQ(r.addedLayers.size(), 1u);
    const vfx::Layer& wave = *doc.layers.find(r.addedLayers[0]);
    EXPECT_EQ(wave.name, "Shockwave");
    EXPECT_FLOAT_EQ(vfx::numberOf(wave, "innerRadius"), 0.9f);
    EXPECT_FLOAT_EQ(wave.duration, 0.6f);
    EXPECT_TRUE(doc.gradients.contains("fire"));
    EXPECT_TRUE(doc.gradients.contains("accent"));
    const vfx::Layer& ring = *doc.layers.find("ring");
    EXPECT_EQ(vfx::tokenOf(ring, "pattern"), "clouds");
    EXPECT_FLOAT_EQ(vfx::numberOf(ring, "bands"), 5.0f);
    EXPECT_FLOAT_EQ(vfx::numberOf(ring, "spin"), 90.0f);

    EXPECT_FALSE(ev::applyOps(doc, vfx::Json::parse(R"([{"op": "add_layer", "preset": "shockwav"}])"), ctx, r));
    EXPECT_EQ(r.error.code, "unknown_preset");
    EXPECT_EQ(r.error.nearest, "shockwave");
    EXPECT_FALSE(ev::applyOps(doc, vfx::Json::parse(R"([{"op": "apply_style", "layer": "Blade", "style": "ton_fire"}])"), ctx, r));
    EXPECT_EQ(r.error.nearest, "toon_fire");
    EXPECT_FALSE(ev::applyOps(doc, vfx::Json::parse(R"([{"op": "apply_color_scheme", "scheme": "bloood"}])"), ctx, r));
    EXPECT_EQ(r.error.code, "unknown_scheme");
    EXPECT_EQ(r.error.nearest, "blood");
    EXPECT_FALSE(ev::applyOps(doc, vfx::Json::parse(R"([{"op": "add_layer", "type": "screen", "name": "Hit"},
                                                         {"op": "apply_style", "layer": "Hit", "style": "toon_fire"}])"), ctx, r));
    EXPECT_EQ(r.error.code, "not_applicable");
    EXPECT_EQ(r.error.opIndex, 1);
}

TEST(VfxLibrary, FavoritesAndRecentsRoundTrip){
    ev::VfxLibraryPrefs prefs;
    prefs.setFavorite(ev::VfxLibraryKind::Kit, "kit/impact", true);
    prefs.setFavorite(ev::VfxLibraryKind::LayerPreset, "glints", true);
    for (int i = 0; i < 10; i++) prefs.recordUse(ev::VfxLibraryKind::Starter, "s" + std::to_string(i));
    prefs.recordUse(ev::VfxLibraryKind::Starter, "s5");
    const ev::VfxLibraryPrefs back = ev::VfxLibraryPrefs::fromJson(prefs.toJson());
    EXPECT_TRUE(back.isFavorite(ev::VfxLibraryKind::Kit, "kit/impact"));
    EXPECT_FALSE(back.isFavorite(ev::VfxLibraryKind::Kit, "glints"));
    EXPECT_EQ(back.favoritesOf(ev::VfxLibraryKind::LayerPreset), std::vector<std::string>{"glints"});
    const std::vector<std::string>& recents = back.recentsOf(ev::VfxLibraryKind::Starter);
    ASSERT_EQ(recents.size(), ev::VFX_LIBRARY_RECENTS);
    EXPECT_EQ(recents.front(), "s5");
    EXPECT_EQ(recents[1], "s9");

    ev::VfxLibrary lib;
    lib.setBuiltinFiles(vfxLibBuiltins());
    ev::VfxLibraryQuery query;
    query.favoritesOnly = true;
    query.favorites = back.favoritesOf(ev::VfxLibraryKind::LayerPreset);
    const std::vector<const ev::VfxLibraryEntry*> hits = lib.list(ev::VfxLibraryKind::LayerPreset, query);
    ASSERT_EQ(hits.size(), 1u);
    EXPECT_EQ(hits[0]->id, "glints");
}

TEST(VfxLibrary, EveryEntryIsClean){
    // AC33's CPU half: every built-in entry reads clean, validates and passes the analytic checks
    // at default thresholds on desktop (the pixel half is `vfx-library verify --pixels`)
    ev::VfxLibrary lib;
    ev::VfxLibraryVerifyOptions options;
    options.platform = "desktop";
    for (const ev::VfxLibraryFinding& f : ev::verifyVfxLibrary(lib, options)) ADD_FAILURE() << f.item << " " << f.code << ": " << f.message;
    // the walk covered every kind AC33 names (a library that read nothing is no pass)
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::Starter).size(), 26u);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::Kit).size(), 5u);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::LayerPreset).size(), 25u);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::SurfaceStyle).size(), 10u);
    EXPECT_EQ(lib.entries(ev::VfxLibraryKind::Gradient).size(), 12u);
    // a Layer Preset, a Surface Style and a gradient are checked inside the host effect
    for (const ev::VfxLibraryKind kind : {ev::VfxLibraryKind::LayerPreset, ev::VfxLibraryKind::SurfaceStyle, ev::VfxLibraryKind::Gradient}){
        const ev::VfxLibraryEntry& e = lib.entries(kind).front();
        vfx::VfxDocument doc;
        std::string error;
        ASSERT_TRUE(ev::vfxLibraryEntryDocument(e, lib, doc, error)) << e.id << ": " << error;
        EXPECT_FALSE(doc.layers.empty()) << e.id;
        EXPECT_TRUE(doc.paths.contains("arc")) << e.id;
    }
}

TEST(VfxLibrary, VerifyNamesWhatIsWrong){
    std::map<std::string, std::string> files = vfxLibBuiltins();
    // no provenance, a denied term in a tag, a scheme without a document of its own (no finding)
    std::string glints = kVfxLibGlints;
    const std::string provenance = ", \"provenance\": {\"source\": \"test\"}";
    ASSERT_NE(glints.find(provenance), std::string::npos);
    glints.replace(glints.find(provenance), provenance.size(), "");
    files["layer-presets/glints.json"] = glints;
    std::string fire = kVfxLibFire;
    fire.replace(fire.find("\"name\""), 0, "\"tags\": [\"VFX.LAB\"], ");
    files["gradients/fire.json"] = fire;
    ev::VfxLibrary lib;
    lib.setBuiltinFiles(files);
    std::map<std::string, std::string> codes;
    for (const ev::VfxLibraryFinding& f : ev::verifyVfxLibrary(lib, ev::VfxLibraryVerifyOptions())) codes[f.item + " " + f.code] = f.message;
    EXPECT_TRUE(codes.count("layer_presets:glints no_provenance"));
    ASSERT_TRUE(codes.count("gradients:fire denied_term"));
    EXPECT_NE(codes["gradients:fire denied_term"].find("vfx lab"), std::string::npos);
    // the other entries keep their provenance and names
    for (const auto& [key, message] : codes) {
        if (key.find(" no_provenance") == std::string::npos && key.find(" denied_term") == std::string::npos) continue;
        EXPECT_TRUE(key == "layer_presets:glints no_provenance" || key == "gradients:fire denied_term") << key << ": " << message;
    }
}

TEST(VfxLibrary, ThumbnailsCarryTheirRecipe){
    ev::VfxLibrary lib;
    lib.setBuiltinFiles(vfxLibBuiltins());
    const ev::VfxLibraryEntry* shockwave = lib.find(ev::VfxLibraryKind::LayerPreset, "shockwave");
    const ev::VfxLibraryEntry* burst = lib.find(ev::VfxLibraryKind::Starter, "blast/test_burst");
    ASSERT_NE(shockwave, nullptr);
    ASSERT_NE(burst, nullptr);
    EXPECT_EQ(ev::vfxThumbnailFileName(*burst), "starters.blast.test_burst.png");
    EXPECT_EQ(ev::vfxThumbnailHoverFileName(*shockwave), "layer_presets.shockwave.hover.png");
    EXPECT_TRUE(ev::vfxHasPrerenderedThumbnail(ev::VfxLibraryKind::Kit));
    EXPECT_FALSE(ev::vfxHasPrerenderedThumbnail(ev::VfxLibraryKind::ColorScheme));

    // the recipe follows the entry's content, not its file's bytes
    const std::string recipe = ev::vfxThumbnailRecipe(*shockwave, lib);
    EXPECT_EQ(recipe.size(), 16u);
    EXPECT_EQ(ev::vfxThumbnailRecipe(*shockwave, lib), recipe);
    std::map<std::string, std::string> files = vfxLibBuiltins();
    std::string wider = kVfxLibShockwave;
    wider.replace(wider.find("\"innerRadius\": 0.9"), 18, "\"innerRadius\": 0.7");
    files["layer-presets/shockwave.json"] = wider;
    ev::VfxLibrary changed;
    changed.setBuiltinFiles(files);
    EXPECT_NE(ev::vfxThumbnailRecipe(*changed.find(ev::VfxLibraryKind::LayerPreset, "shockwave"), changed), recipe);

    // opaque preview frames on a grey background: a small square that grows to frame 10 of 16 and
    // shrinks, off centre; the still is the busiest frame, framed on what the frames show
    const PoseColor grey(40, 40, 44, 255);
    std::vector<PoseImage> frames;
    for (int f = 0; f < 16; f++){
        PoseImage frame(192, 192, grey);
        const int half = 2 + (f <= 10 ? f : 20 - f) / 2;
        frame.fillRect(140 - half, 50 - half, half * 2, half * 2, PoseColor(255, 200, 80, 255));
        frames.push_back(frame);
    }
    std::vector<PoseImage> hover;
    for (int f = 1; f < 16; f += 2) hover.push_back(frames[(size_t)f]);
    PoseImage still, strip;
    std::string error;
    ASSERT_TRUE(ev::vfxThumbnailImages(frames[10], hover, false, still, strip, error)) << error;
    EXPECT_EQ(still.getWidth(), ev::VFX_THUMBNAIL_WIDTH);
    EXPECT_EQ(still.getHeight(), ev::VFX_THUMBNAIL_HEIGHT);
    EXPECT_EQ(strip.getWidth(), ev::VFX_THUMBNAIL_WIDTH * ev::VFX_THUMBNAIL_HOVER_FRAMES);
    EXPECT_EQ(strip.getHeight(), ev::VFX_THUMBNAIL_HEIGHT);
    // what is not background, and its box
    const auto shown = [&grey](const PoseImage& image, int x0, int x1, int& minX, int& maxX){
        int n = 0;
        minX = x1;
        maxX = x0 - 1;
        for (int y = 0; y < image.getHeight(); y++){
            for (int x = x0; x < x1; x++){
                const PoseColor c = image.getPixel(x, y);
                EXPECT_EQ(c.a, 255) << "a thumbnail is opaque";
                if (std::abs((int)c.r - (int)grey.r) <= 8 && std::abs((int)c.b - (int)grey.b) <= 8) continue;
                n++;
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
            }
        }
        return n;
    };
    int minX = 0, maxX = 0;
    const int stillShown = shown(still, 0, ev::VFX_THUMBNAIL_WIDTH, minX, maxX);
    EXPECT_GT(stillShown, 0);
    // centred, and enlarged: the 14 px square of the busiest frame is wider here
    EXPECT_GT(maxX - minX + 1, 14);
    EXPECT_NEAR((minX + maxX) * 0.5, ev::VFX_THUMBNAIL_WIDTH * 0.5, 12.0);
    for (int cell = 0; cell < ev::VFX_THUMBNAIL_HOVER_FRAMES; cell++){
        int a = 0, b = 0;
        EXPECT_LE(shown(strip, cell * ev::VFX_THUMBNAIL_WIDTH, (cell + 1) * ev::VFX_THUMBNAIL_WIDTH, a, b), stillShown) << cell;
    }
    // a whole view (screen layers): the square stays where the frame has it, right of centre
    ASSERT_TRUE(ev::vfxThumbnailImages(frames[10], hover, true, still, strip, error)) << error;
    EXPECT_GT(shown(still, 0, ev::VFX_THUMBNAIL_WIDTH, minX, maxX), 0);
    EXPECT_GT(minX, ev::VFX_THUMBNAIL_WIDTH / 2);
    // nothing but the background: no thumbnail
    std::vector<PoseImage> bare(8, PoseImage(32, 32, grey));
    EXPECT_FALSE(ev::vfxThumbnailImages(bare.front(), bare, false, still, strip, error));

    // the PNG keeps its pixels and carries the recipe; verify reads it back
    std::string png;
    ASSERT_TRUE(ev::vfxEncodePngWithText(frames[3], ev::VFX_THUMBNAIL_TEXT_KEY, recipe, png));
    EXPECT_EQ(ev::vfxPngText(png, ev::VFX_THUMBNAIL_TEXT_KEY), recipe);
    EXPECT_EQ(ev::vfxPngText(png, "other.key"), "");
    PoseImage decoded;
    ASSERT_TRUE(PoseImage::decodePng(reinterpret_cast<const uint8_t*>(png.data()), png.size(), decoded));
    EXPECT_EQ(decoded.getPixels(), frames[3].getPixels());

    test::TempDir tmp;
    ev::VfxLibraryVerifyOptions options;
    options.thumbnails = true;
    options.thumbnailsDir = tmp.path();
    for (const ev::VfxLibraryKind kind : {ev::VfxLibraryKind::LayerPreset, ev::VfxLibraryKind::Kit, ev::VfxLibraryKind::Starter}){
        for (const ev::VfxLibraryEntry& e : lib.entries(kind)){
            std::string bytes;
            ASSERT_TRUE(ev::vfxEncodePngWithText(still, ev::VFX_THUMBNAIL_TEXT_KEY, ev::vfxThumbnailRecipe(e, lib), bytes));
            tmp.write(ev::vfxThumbnailFileName(e), bytes);
            tmp.write(ev::vfxThumbnailHoverFileName(e), e.id == "glints" ? std::string() : bytes);
        }
    }
    std::string stale;
    ASSERT_TRUE(ev::vfxEncodePngWithText(still, ev::VFX_THUMBNAIL_TEXT_KEY, "0000000000000000", stale));
    tmp.write(ev::vfxThumbnailFileName(*burst), stale);
    std::vector<std::string> thumbnailFindings;
    for (const ev::VfxLibraryFinding& f : ev::verifyVfxLibrary(lib, options)){
        if (f.code.rfind("thumbnail_", 0) == 0) thumbnailFindings.push_back(f.item + " " + f.code);
    }
    EXPECT_EQ(thumbnailFindings, (std::vector<std::string>{"layer_presets:glints thumbnail_missing", "starters:blast/test_burst thumbnail_stale"}));
}

}  // namespace VfxLibraryTest_cpp
