// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R81-R84, R87, AC39: the Library panel's decisions without ImGui or a stage. A hover shows the
// result of the ops a click commits, on a copy (the document's text never changes), and restores
// when it ends; a click is exactly one commit, none when nothing changes or the op is refused. A
// Kit's slots fill from the selection and make the `use` op; the Variations locks list the varied
// fields by layer and a locked field stays as it was; Save To Library writes where the form says.

#include "vfx/designer/VfxLibraryPanelLogic.h"

#include "vfx/VfxLibrary.h"
#include "vfx/VfxOps.h"
#include "vfx/VfxVariations.h"

#include "vfx/VfxCodec.h"
#include "vfx/VfxLayerFields.h"

#include "TempDir.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace VfxLibraryPanelTest_cpp {

using namespace jasperengine;
namespace ev = jasperengine::editor::vfxedit;

namespace {

    const char* const kVfxLibpEffect = R"({"format": "jasperengine.vfx", "version": 1, "duration": 1.5, "seed": 1,
        "markers": {"impact": 0.12},
        "paths": {"swing": {"template": "arc", "radius": 2}, "rise": {"template": "rise"}},
        "gradients": {"main": {"colorKeys": [[0, 0.1, 0.1, 0.5], [1, 0.4, 0.6, 1]], "alphaKeys": []}},
        "layers": {
            "blade": {"name": "Blade", "type": "ribbon", "order": 0, "start": {"at": "impact"}, "duration": 0.8,
                      "placement": {"path": "swing"}, "width": 1.1, "gradient": "main"},
            "ring": {"name": "Ring", "type": "mesh", "order": 1, "start": 0.1, "duration": 0.7, "spin": 90}
        }})";

    const char* const kVfxLibpBlood = R"({"format": "jasperengine.vfx.colorScheme", "version": 1,
        "library": {"id": "blood", "name": {"en": "Blood"}, "provenance": {"source": "test"}}, "hue": 355, "saturation": 0.85})";

    const char* const kVfxLibpToonFire = R"({"format": "jasperengine.vfx.surfaceStyle", "version": 1,
        "library": {"id": "toon_fire", "name": {"en": "Toon Fire"}, "provenance": {"source": "test"}},
        "values": {"pattern": "clouds", "bands": 5}})";

    const char* const kVfxLibpKit = R"({"format": "jasperengine.vfx", "version": 1, "duration": 1, "seed": 3,
        "markers": {"hit": 0.2},
        "paths": {"line": {"template": "line"}},
        "gradients": {"glow": {"colorKeys": [[0, 1, 0.5, 0], [1, 1, 1, 1]], "alphaKeys": []}},
        "layers": {"edge": {"name": "Edge", "type": "ribbon", "order": 0, "start": {"at": "hit"}, "duration": 0.5,
                            "placement": {"path": "line"}, "gradient": "glow"}},
        "library": {"id": "kit/edge", "name": {"en": "Edge Kit"}, "tags": ["slash"], "provenance": {"source": "test"}}})";

    vfx::VfxDocument vfxLibpDoc(){
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        EXPECT_TRUE(vfx::VfxCodec::read(kVfxLibpEffect, doc, issues));
        return doc;
    }

    void vfxLibpLibrary(ev::VfxLibrary& lib){
        lib.setBuiltinFiles({{"color-schemes/blood.json", kVfxLibpBlood},
                             {"surface-styles/toon_fire.json", kVfxLibpToonFire},
                             {"kits/edge.vfx", kVfxLibpKit}});
    }

    vfx::Json vfxLibpOps(const char* text){
        return vfx::Json::parse(text);
    }

}

TEST(VfxLibraryPanel, HoverShowsACopyAndRestores){
    ev::VfxLibrary lib;
    vfxLibpLibrary(lib);
    ev::VfxOpContext ctx;
    ctx.library = &lib;
    const vfx::VfxDocument doc = vfxLibpDoc();
    const std::string before = vfx::VfxCodec::write(doc);

    ev::VfxHoverPreview hover;
    int shows = 0, restores = 0;
    std::string shownText;
    const auto show = [&](const vfx::VfxDocument& copy){
        shows++;
        shownText = vfx::VfxCodec::write(copy);
    };
    const auto restore = [&](){ restores++; };
    std::string error;
    const vfx::Json scheme = vfxLibpOps(R"([{"op": "apply_color_scheme", "scheme": "blood"}])");
    ASSERT_TRUE(hover.hover("scheme:blood", doc, scheme, ctx, show, restore, error)) << error;
    EXPECT_TRUE(hover.active());
    EXPECT_EQ(shows, 1);
    EXPECT_NE(shownText, before) << "the copy is recoloured";
    EXPECT_EQ(vfx::VfxCodec::write(doc), before) << "a hover never touches the document";

    // the pointer rests: nothing is shown again
    EXPECT_TRUE(hover.hover("scheme:blood", doc, scheme, ctx, show, restore, error));
    EXPECT_EQ(shows, 1);

    // another item: its copy replaces the first, no restore in between
    const vfx::Json style = vfxLibpOps(R"([{"op": "apply_style", "layer": "id:blade", "style": "toon_fire"}])");
    ASSERT_TRUE(hover.hover("style:toon_fire", doc, style, ctx, show, restore, error)) << error;
    EXPECT_EQ(shows, 2);
    EXPECT_EQ(restores, 0);

    // a refused op restores what was shown and shows nothing
    EXPECT_FALSE(hover.hover("scheme:nope", doc, vfxLibpOps(R"([{"op": "apply_color_scheme", "scheme": "nope"}])"), ctx, show, restore, error));
    EXPECT_NE(error.find("nope"), std::string::npos) << error;
    EXPECT_EQ(restores, 1);
    EXPECT_FALSE(hover.active());

    ASSERT_TRUE(hover.hover("scheme:blood", doc, scheme, ctx, show, restore, error));
    hover.end(restore);
    EXPECT_EQ(restores, 2);
    EXPECT_FALSE(hover.active());
    hover.end(restore);
    EXPECT_EQ(restores, 2) << "a second end restores nothing";
    EXPECT_EQ(vfx::VfxCodec::write(doc), before);
}

TEST(VfxLibraryPanel, HoverEqualsApplyAndAClickIsOneCommit){
    ev::VfxLibrary lib;
    vfxLibpLibrary(lib);
    ev::VfxOpContext ctx;
    ctx.library = &lib;
    vfx::VfxDocument doc = vfxLibpDoc();
    const vfx::Json scheme = vfxLibpOps(R"([{"op": "apply_color_scheme", "scheme": "blood", "include_ink": true}])");

    ev::VfxHoverPreview hover;
    std::string shownText, error;
    ASSERT_TRUE(hover.hover("scheme:blood", doc, scheme, ctx, [&](const vfx::VfxDocument& copy){ shownText = vfx::VfxCodec::write(copy); }, {}, error));

    std::vector<std::string> commits;
    std::vector<std::string> steps;
    const ev::VfxCommitFn commit = [&](const vfx::VfxDocument& next, const std::string& step, std::string&){
        commits.push_back(vfx::VfxCodec::write(next));
        steps.push_back(step);
        doc = next;
        return true;
    };
    EXPECT_EQ(ev::vfxApplyLibraryOps(doc, scheme, ctx, "Apply Color Scheme Blood", commit, error), ev::VfxApplyOutcome::Committed);
    ASSERT_EQ(commits.size(), 1u);
    EXPECT_EQ(commits[0], shownText) << "the click commits what the hover showed";
    EXPECT_EQ(steps[0], "Apply Color Scheme Blood");

    // the same scheme again changes nothing (AC31): no step
    EXPECT_EQ(ev::vfxApplyLibraryOps(doc, scheme, ctx, "Apply Color Scheme Blood", commit, error), ev::VfxApplyOutcome::Unchanged);
    EXPECT_EQ(commits.size(), 1u);

    // a refused op: no step, the sentence says why and that nothing was applied
    EXPECT_EQ(ev::vfxApplyLibraryOps(doc, vfxLibpOps(R"([{"op": "apply_style", "layer": "Ring", "style": "toon_fir"}])"), ctx, "Apply", commit, error),
              ev::VfxApplyOutcome::Refused);
    EXPECT_EQ(commits.size(), 1u);
    EXPECT_NE(error.find("toon_fire"), std::string::npos) << error;
    EXPECT_NE(error.find(ev::VFX_NOTHING_APPLIED), std::string::npos) << error;

    // a commit the document refuses is refused
    const ev::VfxCommitFn refuse = [](const vfx::VfxDocument&, const std::string&, std::string& why){
        why = "read_only";
        return false;
    };
    EXPECT_EQ(ev::vfxApplyLibraryOps(doc, vfxLibpOps(R"([{"op": "add_path", "template": "line"}])"), ctx, "Add Path", refuse, error),
              ev::VfxApplyOutcome::Refused);
    EXPECT_EQ(error, "read_only");
}

TEST(VfxLibraryPanel, KitSlotsFillFromTheSelection){
    const vfx::VfxDocument doc = vfxLibpDoc();
    ev::VfxKitSlots slots = ev::vfxKitSlotsFromSelection(doc, {"ring", "blade"}, std::string());
    EXPECT_EQ(slots.marker, "impact") << "the primary layer's marker";
    EXPECT_EQ(slots.path, "swing") << "the primary layer's path";
    EXPECT_EQ(slots.role, "main") << "the primary layer's gradient role";
    EXPECT_FLOAT_EQ(slots.scale, 1.0f);

    // the active path wins; an unknown one does not count
    EXPECT_EQ(ev::vfxKitSlotsFromSelection(doc, {"blade"}, "rise").path, "rise");
    EXPECT_EQ(ev::vfxKitSlotsFromSelection(doc, {"blade"}, "gone").path, "swing");
    // a layer on no marker and with no role leaves those to the kit
    slots = ev::vfxKitSlotsFromSelection(doc, {"ring"}, std::string());
    EXPECT_EQ(slots.marker, "");
    EXPECT_EQ(slots.path, "");
    EXPECT_EQ(slots.role, "");
    EXPECT_EQ(ev::vfxKitSlotsFromSelection(doc, {}, std::string()).marker, "");

    ev::VfxLibrary lib;
    vfxLibpLibrary(lib);
    const ev::VfxLibraryEntry* kit = lib.find(ev::VfxLibraryKind::Kit, "kit/edge");
    ASSERT_NE(kit, nullptr);
    slots = ev::vfxKitSlotsFromSelection(doc, {"blade"}, std::string());
    vfx::Json op = ev::vfxUseOp(*kit, slots, 0.4);
    EXPECT_EQ(op["op"], "use");
    EXPECT_EQ(op["kit"], "kit/edge");
    EXPECT_EQ(op["at"], "impact");
    EXPECT_EQ(op["path"], "swing");
    EXPECT_EQ(op["role"], "main");
    EXPECT_FALSE(op.contains("scale"));
    slots.marker.clear();
    slots.scale = 2.0f;
    op = ev::vfxUseOp(*kit, slots, 0.4);
    EXPECT_DOUBLE_EQ(op["at"].get<double>(), 0.4) << "no marker: the playhead";
    EXPECT_FLOAT_EQ(op["scale"].get<float>(), 2.0f);

    // R81, AC40: the op merges the kit with its slots mapped, the effect's layers as they were
    vfx::VfxDocument merged = doc;
    ev::VfxOpContext ctx;
    ctx.library = &lib;
    ev::VfxOpResult result;
    ASSERT_TRUE(ev::applyOps(merged, vfx::Json::array({ev::vfxUseOp(*kit, ev::vfxKitSlotsFromSelection(doc, {"blade"}, std::string()), 0.0)}), ctx,
                             result))
        << ev::vfxOpErrorText(result.error);
    ASSERT_EQ(result.addedLayers.size(), 1u);
    const vfx::Layer* edge = merged.layers.find(result.addedLayers[0]);
    ASSERT_NE(edge, nullptr);
    EXPECT_EQ(edge->start.marker, "impact");
    EXPECT_EQ(edge->placement.path, "swing");
    EXPECT_EQ(vfx::VfxCodec::layerToJson(*merged.layers.find("blade")).dump(), vfx::VfxCodec::layerToJson(*doc.layers.find("blade")).dump());
}

TEST(VfxLibraryPanel, VariationLocksListTheVariedFields){
    const vfx::VfxDocument doc = vfxLibpDoc();
    const std::vector<ev::VfxVariationGroup> groups = ev::vfxVariationFields(doc);
    ASSERT_EQ(groups.size(), 2u);
    EXPECT_EQ(groups[0].layer, "blade") << "draw order";
    EXPECT_EQ(groups[0].name, "Blade");
    std::vector<std::string> locks;
    for (const ev::VfxVariationGroup& g : groups){
        for (const ev::VfxVariationField& f : g.fields) locks.push_back(f.lock);
    }
    const auto has = [&](const std::string& lock){ return std::find(locks.begin(), locks.end(), lock) != locks.end(); };
    EXPECT_TRUE(has("blade.width"));
    EXPECT_TRUE(has("ring.spin"));
    EXPECT_FALSE(has("blade.gradient")) << "colours never vary";
    // every listed field is one the table varies (or a seed)
    for (const ev::VfxVariationGroup& g : groups){
        const vfx::Layer* layer = doc.layers.find(g.layer);
        ASSERT_NE(layer, nullptr);
        for (const ev::VfxVariationField& f : g.fields){
            const vfx::FieldDesc* field = vfx::findField(layer->type, f.lock.substr(g.layer.size() + 1));
            ASSERT_NE(field, nullptr) << f.lock;
            EXPECT_TRUE(field->variation != 0.0f || field->has(vfx::FieldFlag_Seed)) << f.lock;
        }
    }

    // a locked field keeps its value in the adopted variant; an unlocked one moves
    const vfx::Json op = ev::vfxRandomizeOp(7, 1.0f, {"blade.width"});
    EXPECT_EQ(op["op"], "randomize");
    EXPECT_EQ(op["seed"], 7);
    EXPECT_EQ(op["locked"], vfx::Json::array({"blade.width"}));
    vfx::VfxDocument varied = doc;
    ev::VfxOpContext ctx;
    ev::VfxOpResult result;
    ASSERT_TRUE(ev::applyOps(varied, vfx::Json::array({op}), ctx, result)) << ev::vfxOpErrorText(result.error);
    EXPECT_FLOAT_EQ(vfx::numberOf(*varied.layers.find("blade"), "width"), 1.1f);
    EXPECT_NE(vfx::numberOf(*varied.layers.find("ring"), "spin"), 90.0f);
    EXPECT_FALSE(ev::vfxRandomizeOp(7, 1.0f, {}).contains("locked"));
}

TEST(VfxLibraryPanel, SaveToLibraryWritesWhereTheFormSays){
    EXPECT_EQ(ev::vfxLibrarySlug("Fire Burst 2"), "fire_burst_2");
    EXPECT_EQ(ev::vfxLibrarySlug("  Hot -- Glow!! "), "hot_--_glow");
    EXPECT_EQ(ev::vfxLibrarySlug("!!!"), "");
    EXPECT_EQ(ev::vfxSplitTags("fire, Impact ,,big, fire"), (std::vector<std::string>{"fire", "impact", "big"}));
    EXPECT_TRUE(ev::vfxSplitTags("").empty());

    test::TempDir tmp;
    ev::VfxLibrary lib;
    vfxLibpLibrary(lib);
    lib.setProject(tmp.path() / "project");
    lib.setUserDir(tmp.path() / "user");
    const vfx::VfxDocument doc = vfxLibpDoc();

    ev::VfxSaveForm form;
    form.kind = ev::VfxLibraryKind::LayerPreset;
    form.scope = ev::VfxLibraryScope::User;
    form.name = " Wide Blade ";
    form.tags = "slash, Edge";
    ev::VfxLibrarySaveRequest request = ev::vfxSaveRequest(form, {"blade"});
    EXPECT_EQ(request.slug, "wide_blade");
    EXPECT_EQ(request.nameEn, "Wide Blade");
    EXPECT_EQ(request.tags, (std::vector<std::string>{"slash", "edge"}));
    EXPECT_EQ(request.layers, std::vector<std::string>{"blade"});
    ev::VfxLibraryWriteResult saved = lib.save(doc, request);
    ASSERT_TRUE(saved.ok) << saved.error;
    ASSERT_EQ(saved.writes.size(), 1u);
    EXPECT_EQ(saved.writes[0].path.generic_string(), (tmp.path() / "user" / "layer-presets" / "wide_blade.json").generic_string());
    EXPECT_FALSE(saved.writes[0].remove);

    // a Kit of the selection in the project, under the id given
    form.kind = ev::VfxLibraryKind::Kit;
    form.scope = ev::VfxLibraryScope::Project;
    form.slug = "my_kit";
    saved = lib.save(doc, ev::vfxSaveRequest(form, {"blade", "ring"}));
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_EQ(saved.writes[0].path.generic_string(), (tmp.path() / "project" / "EditorSettings" / "VfxLibrary" / "kits" / "my_kit.vfx").generic_string());

    // a Starter is the whole effect: the selection is not part of it
    form.kind = ev::VfxLibraryKind::Starter;
    request = ev::vfxSaveRequest(form, {"blade"});
    EXPECT_TRUE(request.layers.empty());
    saved = lib.save(doc, request);
    ASSERT_TRUE(saved.ok) << saved.error;
    vfx::VfxDocument back;
    std::vector<vfx::Issue> issues;
    ASSERT_TRUE(vfx::VfxCodec::read(saved.writes[0].content, back, issues));
    EXPECT_EQ(back.layers.size(), doc.layers.size());
    EXPECT_EQ(back.library.id, "project/my_kit");

    // a Layer Preset is one layer: two refuse, naming the fix
    form.kind = ev::VfxLibraryKind::LayerPreset;
    saved = lib.save(doc, ev::vfxSaveRequest(form, {"blade", "ring"}));
    EXPECT_FALSE(saved.ok);
    EXPECT_NE(saved.error.find("exactly one"), std::string::npos) << saved.error;
}

}  // namespace VfxLibraryPanelTest_cpp
