// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R92, R98, R70, R65, R66: edit_vfx's op batch on a small effect (a Ribbon on an arc attached
// to a marker, a Mesh ring and a Screen hit): each op's happy path and its main refusal, the
// refusal's valid names and nearest name, all-or-nothing on a failing op, and the typed calls the
// Designer makes for a gesture.

#include "vfx/VfxOps.h"

#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace VfxOpsTest_cpp {

using namespace jasperengine;
namespace ev = jasperengine::editor::vfxedit;

namespace {

    const char* const kVfxOpsBase = R"({
        "format": "jasperengine.vfx", "version": 1, "duration": 1.5, "seed": 1,
        "markers": {"impact": 0.12},
        "paths": {"swing": {"template": "arc", "radius": 2}},
        "gradients": {"main": {"colorKeys": [[0, 0.1, 0.1, 0.5], [0.6, 0.4, 0.6, 1], [1, 1, 1, 1]], "alphaKeys": []}},
        "layers": {
            "blade": {"name": "Blade", "type": "ribbon", "order": 0, "start": {"at": "impact"}, "duration": 0.8,
                      "placement": {"path": "swing"}, "width": 1.1, "gradient": "main"},
            "ring": {"name": "Ring", "type": "mesh", "order": 1, "start": 0.1, "duration": 0.7, "spin": 90},
            "hit": {"name": "Hit", "type": "screen", "order": 2, "start": {"at": "impact"}, "duration": 0.25, "flashAmount": 0.15}
        }
    })";

    vfx::VfxDocument vfxOpsDoc(const char* text = kVfxOpsBase){
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        EXPECT_TRUE(vfx::VfxCodec::read(text, doc, issues));
        return doc;
    }

    bool vfxOpsRun(vfx::VfxDocument& doc, const char* ops, ev::VfxOpResult& result, const ev::VfxOpContext& context = {}){
        return ev::applyOps(doc, vfx::Json::parse(ops), context, result);
    }

    const vfx::Layer& vfxOpsLayer(const vfx::VfxDocument& doc, const std::string& id){
        static const vfx::Layer none;
        const vfx::Layer* layer = doc.layers.find(id);
        EXPECT_NE(layer, nullptr) << id;
        return layer ? *layer : none;
    }

}

TEST(VfxOps, SetChangesLayerFieldsAndDocumentMembers){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpResult r;
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "set", "layer": "Blade", "values": {"width": 2, "pattern": "clouds", "at": 0.5}},
                                   {"op": "set", "values": {"duration": 2, "loop": true}}])", r))
        << ev::vfxOpErrorText(r.error);
    EXPECT_TRUE(r.changed);
    const vfx::Layer& blade = vfxOpsLayer(doc, "blade");
    EXPECT_FLOAT_EQ(vfx::numberOf(blade, "width"), 2.0f);
    EXPECT_EQ(vfx::tokenOf(blade, "pattern"), "clouds");
    EXPECT_TRUE(blade.placement.pinned);
    EXPECT_FLOAT_EQ(blade.placement.at, 0.5f);
    EXPECT_FLOAT_EQ(doc.duration, 2.0f);
    EXPECT_TRUE(doc.loop);
}

TEST(VfxOps, UnknownFieldIsRefusedWithTheNearestName){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpResult r;
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "set", "layer": "Blade", "values": {"widht": 1}}])", r));
    EXPECT_EQ(r.error.code, "unknown_field");
    EXPECT_EQ(r.error.opIndex, 0);
    EXPECT_EQ(r.error.field, "values.widht");
    EXPECT_EQ(r.error.nearest, "width");
    EXPECT_NE(std::find(r.error.validHere.begin(), r.error.validHere.end(), "width"), r.error.validHere.end());
    const std::string text = ev::vfxOpErrorText(r.error);
    EXPECT_NE(text.find("Did you mean \"width\"?"), std::string::npos) << text;
    EXPECT_NE(text.find("Valid here:"), std::string::npos) << text;
}

TEST(VfxOps, OutOfRangeClampsAndBadTypesAreRefused){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpResult r;
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "set", "layer": "blade", "values": {"width": 500}}])", r));
    EXPECT_FLOAT_EQ(vfx::numberOf(vfxOpsLayer(doc, "blade"), "width"), 100.0f);
    EXPECT_FALSE(r.notes.empty());

    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "set", "layer": "blade", "values": {"width": "wide"}}])", r));
    EXPECT_EQ(r.error.code, "bad_value");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "set", "layer": "blade", "values": {"pattern": "flame"}}])", r));
    EXPECT_EQ(r.error.code, "bad_value");
    EXPECT_EQ(r.error.nearest, "flames");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "set", "layer": "blade", "values": {"gradient": "mian"}}])", r));
    EXPECT_EQ(r.error.code, "unknown_role");
    EXPECT_EQ(r.error.nearest, "main");
}

TEST(VfxOps, LayersAreNamedByIdOrNameAndAmbiguityIsRefused){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpResult r;
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "remove_layer", "layer": "Blaed"}])", r));
    EXPECT_EQ(r.error.code, "unknown_layer");
    EXPECT_EQ(r.error.nearest, "Blade");

    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "set", "layer": "id:ring", "values": {"name": "Blade"}}])", r));
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "remove_layer", "layer": "Blade"}])", r));
    EXPECT_EQ(r.error.code, "ambiguous_layer");
    EXPECT_EQ(r.error.validHere, (std::vector<std::string>{"id:blade", "id:ring"}));
    // a bare id is not ambiguous
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "remove_layer", "layer": "ring"}])", r));
    EXPECT_FALSE(doc.layers.contains("ring"));
    EXPECT_EQ(ev::findLayerRef(doc, "Blade"), doc.layers.find("blade"));
}

TEST(VfxOps, AFailingOpLeavesTheDocumentByteIdentical){
    vfx::VfxDocument doc = vfxOpsDoc();
    const std::string before = vfx::VfxCodec::write(doc);
    ev::VfxOpResult r;
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "set", "layer": "Blade", "values": {"width": 2}},
                                    {"op": "add_layer", "type": "mesh"},
                                    {"op": "set", "layer": "Nope", "values": {"width": 1}}])", r));
    EXPECT_EQ(r.error.opIndex, 2);
    EXPECT_EQ(r.error.code, "unknown_layer");
    EXPECT_TRUE(r.addedLayers.empty());
    EXPECT_EQ(vfx::VfxCodec::write(doc), before);

    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "sett"}])", r));
    EXPECT_EQ(r.error.code, "unknown_op");
    EXPECT_EQ(r.error.nearest, "set");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "remove_layer", "layer": "Hit", "colour": 1}])", r));
    EXPECT_EQ(r.error.code, "unknown_member");
    // an op that leaves a new validation error is refused (R51's vertex cap)
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "set", "layer": "Blade", "values": {"strands": 24, "segments": 512}}])", r));
    EXPECT_EQ(r.error.code, "invalid");
    EXPECT_EQ(vfx::VfxCodec::write(doc), before);
}

TEST(VfxOps, AddLayerTakesTheSmartDefaults){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpResult r;
    ev::VfxOpContext ctx;
    ctx.playhead = 0.5f;
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "add_layer", "type": "ribbon"}, {"op": "add_layer", "type": "ribbon"},
                                   {"op": "add_layer", "type": "overlay"}, {"op": "add_layer", "type": "particles"}])", r, ctx))
        << ev::vfxOpErrorText(r.error);
    ASSERT_EQ(r.addedLayers.size(), 4u);
    const vfx::Layer& ribbon = vfxOpsLayer(doc, r.addedLayers[0]);
    EXPECT_EQ(ribbon.name, "Ribbon");
    EXPECT_EQ(ribbon.placement.path, "swing");
    EXPECT_EQ(ribbon.order, 3);
    EXPECT_FLOAT_EQ(ribbon.duration, 1.0f);
    EXPECT_EQ(vfxOpsLayer(doc, r.addedLayers[1]).name, "Ribbon 2");
    EXPECT_EQ(vfxOpsLayer(doc, r.addedLayers[1]).order, 4);
    const vfx::Layer& overlay = vfxOpsLayer(doc, r.addedLayers[2]);
    EXPECT_FLOAT_EQ(overlay.start.seconds, 0.5f);
    // 1 s from the playhead ends with the effect
    EXPECT_FLOAT_EQ(overlay.duration, 1.0f);
    EXPECT_EQ(vfx::tokenOf(vfxOpsLayer(doc, r.addedLayers[3]), "path"), "swing");
    EXPECT_TRUE(r.addedPaths.empty());

    // near the end an Overlay starts at 0, and the playhead moves to show it
    ctx.playhead = 1.4f;
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "add_layer", "type": "overlay", "name": "Lines"}])", r, ctx));
    EXPECT_FLOAT_EQ(vfxOpsLayer(doc, r.addedLayers[0]).start.seconds, 0.0f);
    EXPECT_EQ(vfxOpsLayer(doc, r.addedLayers[0]).name, "Lines");
    ASSERT_TRUE(r.playhead.has_value());
    EXPECT_FLOAT_EQ(*r.playhead, 0.0f);

    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "add_layer", "type": "ribon"}])", r));
    EXPECT_EQ(r.error.code, "unknown_type");
    EXPECT_EQ(r.error.nearest, "ribbon");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "add_layer", "preset": "shockwave"}])", r));
    EXPECT_EQ(r.error.code, "no_library");
}

// R70, R74: the one attach rule add_layer and Draw Path share. A Particles layer's Emitter Path
// (the `path` field) takes the path; its placement moves onto it only when it already sits on a
// path (a preset that pins the emitter), keeping where along it; a fixed emitter stays put. Other
// kinds follow it by their placement; Screen and Overlay take none.
TEST(VfxOps, AttachingAPathFollowsOneRule){
    const auto layerOf = [](vfx::LayerType type){
        vfx::Layer layer;
        layer.id = "l";
        layer.name = "L";
        layer.type = type;
        layer.duration = vfx::layerDefaultDuration(type);
        return layer;
    };

    vfx::Layer pinned = layerOf(vfx::LayerType::Particles);
    pinned.hasPlacement = true;
    pinned.placement.path = "old";
    pinned.placement.pinned = true;
    pinned.placement.at = 0.25f;
    ASSERT_TRUE(ev::attachLayerToPath(pinned, "swing"));
    EXPECT_EQ(vfx::tokenOf(pinned, "path"), "swing") << "the Emitter Path";
    EXPECT_EQ(pinned.placement.path, "swing") << "a pinned emitter moves onto the path";
    EXPECT_TRUE(pinned.placement.pinned);
    EXPECT_FLOAT_EQ(pinned.placement.at, 0.25f) << "where along it is kept";

    vfx::Layer fixed = layerOf(vfx::LayerType::Particles);
    fixed.hasPlacement = true;
    fixed.placement.position = Vector3(1.0f, 2.0f, 3.0f);
    ASSERT_TRUE(ev::attachLayerToPath(fixed, "swing"));
    EXPECT_EQ(vfx::tokenOf(fixed, "path"), "swing");
    EXPECT_TRUE(fixed.placement.path.empty()) << "an emitter placed without a path stays where it is";

    vfx::Layer mesh = layerOf(vfx::LayerType::Mesh);
    ASSERT_TRUE(ev::attachLayerToPath(mesh, "swing"));
    EXPECT_TRUE(mesh.hasPlacement);
    EXPECT_EQ(mesh.placement.path, "swing");

    for (vfx::LayerType type : {vfx::LayerType::Screen, vfx::LayerType::Overlay}){
        vfx::Layer none = layerOf(type);
        EXPECT_FALSE(ev::attachLayerToPath(none, "swing")) << vfx::layerTypeKey(type);
        EXPECT_FALSE(none.hasPlacement);
    }
}

TEST(VfxOps, ARibbonWithNoPathGetsAnArcInTheSameBatch){
    vfx::VfxDocument doc = vfxOpsDoc(R"({"format": "jasperengine.vfx", "version": 1, "duration": 1, "layers": {}})");
    ev::VfxOpResult r;
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "add_layer", "type": "ribbon", "values": {"width": 0.6}},
                                   {"op": "add_layer", "type": "mesh", "after": "Ribbon"}])", r)) << ev::vfxOpErrorText(r.error);
    ASSERT_EQ(r.addedPaths.size(), 1u);
    const vfx::Path* arc = doc.paths.find(r.addedPaths[0]);
    ASSERT_NE(arc, nullptr);
    EXPECT_EQ(arc->templateKey, "arc");
    const vfx::Layer& ribbon = vfxOpsLayer(doc, r.addedLayers[0]);
    EXPECT_EQ(ribbon.placement.path, r.addedPaths[0]);
    EXPECT_FLOAT_EQ(vfx::numberOf(ribbon, "width"), 0.6f);
    // Mesh is 0.7 s by default and goes just in front of the Ribbon
    EXPECT_FLOAT_EQ(vfxOpsLayer(doc, r.addedLayers[1]).duration, 0.7f);
    EXPECT_EQ(vfxOpsLayer(doc, r.addedLayers[1]).order, ribbon.order + 1);
}

TEST(VfxOps, LetteringFromTextAsksForATitleNextToTheEffect){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpResult r;
    ev::VfxOpContext ctx;
    // the file is written under the project, and the layer names it as the runtime resolves asset
    // paths: from the assets folder, which need not be the project's root
    ctx.effectPath = "assets/Effects/slash.vfx";
    ctx.effectAssetPath = "Effects/slash.vfx";
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "add_layer", "type": "lettering", "text": "Zan!", "template": "impact"}])", r, ctx))
        << ev::vfxOpErrorText(r.error);
    ASSERT_EQ(r.titleRequests.size(), 1u);
    const ev::VfxTitleRequest& request = r.titleRequests[0];
    EXPECT_EQ(request.path, "assets/Effects/slash.zan.titleart");
    EXPECT_EQ(request.title, "Effects/slash.zan.titleart");
    EXPECT_EQ(request.templateRef, "sfx/impact");
    EXPECT_EQ(request.text, "Zan!");
    // (by id: the second run below adds a layer, which moves the document's layers)
    const std::string layerId = request.layer;
    EXPECT_EQ(vfx::tokenOf(vfxOpsLayer(doc, layerId), "title"), request.title);
    // a second title from the same text takes the next free name
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "add_layer", "type": "lettering", "text": "Zan!", "template": "impact"}])", r, ctx))
        << ev::vfxOpErrorText(r.error);
    ASSERT_EQ(r.titleRequests.size(), 1u);
    EXPECT_EQ(r.titleRequests[0].path, "assets/Effects/slash.zan_2.titleart");
    EXPECT_EQ(r.titleRequests[0].title, "Effects/slash.zan_2.titleart");
    EXPECT_EQ(vfx::tokenOf(vfxOpsLayer(doc, layerId), "animation"), "SFX");

    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "add_layer", "type": "lettering", "text": "Zan!"}])", r, ctx));
    EXPECT_EQ(r.error.field, "template");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "add_layer", "type": "mesh", "text": "Zan!", "template": "impact"}])", r, ctx));
    EXPECT_EQ(r.error.code, "not_applicable");
}

TEST(VfxOps, DuplicateMoveAndRemoveKeepTheDrawOrder){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpResult r;
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "duplicate_layer", "layer": "Ring"}])", r));
    ASSERT_EQ(r.addedLayers.size(), 1u);
    const std::string copy = r.addedLayers[0];
    EXPECT_EQ(vfxOpsLayer(doc, copy).name, "Ring copy");
    EXPECT_EQ(vfxOpsLayer(doc, copy).order, 2);
    EXPECT_EQ(vfxOpsLayer(doc, "hit").order, 3);
    EXPECT_FLOAT_EQ(vfx::numberOf(vfxOpsLayer(doc, copy), "spin"), 90.0f);

    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "move_layer", "layer": "Hit", "to": 0}])", r));
    EXPECT_EQ(vfxOpsLayer(doc, "hit").order, 0);
    EXPECT_EQ(vfxOpsLayer(doc, "blade").order, 1);
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "move_layer", "layer": "Hit", "after": "Ring copy"}])", r));
    EXPECT_EQ(vfx::orderedLayers(doc).back()->id, "hit");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "move_layer", "layer": "Hit", "to": 0, "before": "Ring"}])", r));

    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "remove_layer", "layer": "Ring"}])", r));
    EXPECT_FALSE(doc.layers.contains("ring"));
    EXPECT_EQ(r.removedLayers, std::vector<std::string>{"ring"});
}

TEST(VfxOps, RetimeKeepsMarkersAndRemovingAMarkerKeepsTimes){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpResult r;
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "retime", "layer": "Blade", "start": 0.5, "scale": 2}])", r));
    const vfx::Layer& blade = vfxOpsLayer(doc, "blade");
    EXPECT_EQ(blade.start.marker, "impact");
    EXPECT_NEAR(blade.start.offset, 0.38f, 1e-6f);
    EXPECT_NEAR(vfx::resolveStart(doc, blade), 0.5f, 1e-6f);
    EXPECT_FLOAT_EQ(blade.duration, 1.6f);

    // moving the marker moves what is attached to it
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "set_marker", "id": "impact", "time": 0.3}])", r));
    EXPECT_NEAR(vfx::resolveStart(doc, vfxOpsLayer(doc, "hit")), 0.3f, 1e-6f);
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "set_marker", "id": "late", "time": 9}])", r));
    EXPECT_EQ(r.error.field, "time");

    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "remove_marker", "id": "impact"}])", r));
    EXPECT_FALSE(doc.markers.contains("impact"));
    EXPECT_FALSE(vfxOpsLayer(doc, "hit").start.attached());
    EXPECT_NEAR(vfxOpsLayer(doc, "hit").start.seconds, 0.3f, 1e-6f);
    EXPECT_NEAR(vfxOpsLayer(doc, "blade").start.seconds, 0.68f, 1e-6f);
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "remove_marker", "id": "impact"}])", r));
    EXPECT_EQ(r.error.code, "unknown_marker");
}

TEST(VfxOps, PathsAreAddedChangedAndRemoved){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpResult r;
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "add_path", "id": "beam", "template": "line", "params": {"length": 3}},
                                   {"op": "add_path", "knots": [[0, 0, 0], [1, 0, 0], [2, 1, 0]]},
                                   {"op": "set_path", "id": "swing", "params": {"radius": 3}}])", r))
        << ev::vfxOpErrorText(r.error);
    EXPECT_FLOAT_EQ(vfx::pathParam(*doc.paths.find("beam"), "length"), 3.0f);
    ASSERT_EQ(r.addedPaths.size(), 2u);
    EXPECT_EQ(doc.paths.find(r.addedPaths[1])->spline.knotCount(), 3u);
    EXPECT_FLOAT_EQ(vfx::pathParam(*doc.paths.find("swing"), "radius"), 3.0f);

    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "add_path", "template": "line", "params": {"lenght": 3}}])", r));
    EXPECT_EQ(r.error.code, "unknown_field");
    EXPECT_EQ(r.error.nearest, "length");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "add_path", "template": "spiraal"}])", r));
    EXPECT_EQ(r.error.code, "unknown_template");
    EXPECT_EQ(r.error.nearest, "spiral");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "add_path", "id": "beam", "template": "line"}])", r));
    EXPECT_EQ(r.error.code, "exists");

    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "remove_path", "id": "swing"}])", r));
    EXPECT_TRUE(vfxOpsLayer(doc, "blade").placement.path.empty());
    EXPECT_FALSE(r.notes.empty());
}

TEST(VfxOps, GradientsExposedAndPreview){
    vfx::VfxDocument doc = vfxOpsDoc();
    const Gradient main = *doc.gradients.find("main");
    ev::VfxOpResult r;
    ASSERT_TRUE(vfxOpsRun(doc, R"([
        {"op": "set_gradient", "id": "accent", "gradient": {"colorKeys": [[0, 1, 0, 0], [1, 1, 1, 1]], "alphaKeys": []}},
        {"op": "set_exposed", "id": "power", "value": {"type": "float", "default": 1, "min": 0, "max": 2,
                                                       "targets": [{"layer": "blade", "field": "width", "mode": "scale"}]}},
        {"op": "set_preview", "values": {"background": "light", "figure": true}},
        {"op": "remove_gradient", "id": "main"}])", r))
        << ev::vfxOpErrorText(r.error);
    EXPECT_EQ(r.addedGradients, std::vector<std::string>{"accent"});
    EXPECT_TRUE(doc.exposed.contains("power"));
    EXPECT_EQ(doc.preview.background, "light");
    EXPECT_TRUE(doc.preview.figure);
    // the Ribbon keeps the look of the role it named
    const vfx::Value* gradient = vfx::valueOf(vfxOpsLayer(doc, "blade"), "gradient");
    ASSERT_NE(gradient, nullptr);
    ASSERT_NE(std::get_if<Gradient>(gradient), nullptr);
    EXPECT_EQ(*std::get_if<Gradient>(gradient), main);

    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "set_exposed", "id": "x", "value": {"type": "float", "targets": [{"layer": "blade", "field": "widht"}]}}])", r));
    EXPECT_EQ(r.error.code, "unknown_field");
    EXPECT_EQ(r.error.nearest, "width");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "set_preview", "values": {"background": "lite"}}])", r));
    EXPECT_EQ(r.error.code, "bad_value");
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "remove_exposed", "id": "pwr"}])", r));
    EXPECT_EQ(r.error.nearest, "power");
}

TEST(VfxOps, UseMergesFromTheResolverAndRandomizeIsSeeded){
    vfx::VfxDocument doc = vfxOpsDoc();
    ev::VfxOpContext ctx;
    ctx.resolveDocument = [](ev::VfxUseSource source, const std::string& id, vfx::VfxDocument& out, ev::VfxLookupError& error){
        if (source != ev::VfxUseSource::Kit || id != "kit/pop"){
            error.message = "Unknown Kit \"" + id + "\".";
            error.valid = {"kit/pop"};
            return false;
        }
        out = vfxOpsDoc(R"({"format": "jasperengine.vfx", "version": 1, "duration": 0.5,
                            "layers": {"pop": {"name": "Pop", "type": "mesh", "order": 0, "start": 0.1, "duration": 0.3}}})");
        return true;
    };
    ev::VfxOpResult r;
    ASSERT_TRUE(vfxOpsRun(doc, R"([{"op": "use", "kit": "kit/pop", "at": 1.0}])", r, ctx)) << ev::vfxOpErrorText(r.error);
    ASSERT_EQ(r.addedLayers.size(), 1u);
    EXPECT_NEAR(vfx::resolveStart(doc, vfxOpsLayer(doc, r.addedLayers[0])), 1.1f, 1e-6f);
    EXPECT_FALSE(vfxOpsRun(doc, R"([{"op": "use", "kit": "kit/pob"}])", r, ctx));
    EXPECT_EQ(r.error.code, "unknown_kit");
    EXPECT_EQ(r.error.nearest, "kit/pop");

    vfx::VfxDocument a = vfxOpsDoc(), b = vfxOpsDoc();
    ASSERT_TRUE(vfxOpsRun(a, R"([{"op": "randomize", "seed": 7}])", r));
    ASSERT_TRUE(vfxOpsRun(b, R"([{"op": "randomize", "seed": 7}])", r));
    EXPECT_EQ(vfx::VfxCodec::write(a), vfx::VfxCodec::write(b));
    EXPECT_FALSE(vfxOpsRun(a, R"([{"op": "randomize", "seed": 7, "locked": ["widht"]}])", r));
    EXPECT_EQ(r.error.nearest, "width");
}

TEST(VfxOps, TypedCallsForTheDesigner){
    vfx::VfxDocument doc = vfxOpsDoc();
    // a drag of two bars, one attached to a marker
    ASSERT_TRUE(ev::retimeLayers(doc, {{"blade", 0.2f, std::nullopt}, {"ring", 0.3f, 0.5f}}));
    EXPECT_EQ(vfxOpsLayer(doc, "blade").start.marker, "impact");
    EXPECT_NEAR(vfx::resolveStart(doc, vfxOpsLayer(doc, "blade")), 0.2f, 1e-6f);
    EXPECT_FLOAT_EQ(vfxOpsLayer(doc, "ring").duration, 0.5f);
    EXPECT_FALSE(ev::retimeLayers(doc, {{"nope", 0.1f, std::nullopt}}));

    EXPECT_TRUE(ev::setMarkerTime(doc, "impact", 0.4f));
    EXPECT_NEAR(vfx::resolveStart(doc, vfxOpsLayer(doc, "hit")), 0.4f, 1e-6f);
    EXPECT_TRUE(ev::detachFromMarker(doc, "hit"));
    EXPECT_FALSE(vfxOpsLayer(doc, "hit").start.attached());
    EXPECT_FLOAT_EQ(vfxOpsLayer(doc, "hit").start.seconds, 0.4f);

    EXPECT_TRUE(ev::moveLayer(doc, "blade", 2));
    EXPECT_EQ(vfx::orderedLayers(doc).back()->id, "blade");

    const vfx::FieldSetResult set = ev::setLayerValue(doc, "ring", "position", vfx::vector3Value(Vector3(0.0f, 1.0f, 0.0f)));
    EXPECT_TRUE(set.ok);
    EXPECT_TRUE(vfxOpsLayer(doc, "ring").hasPlacement);
    EXPECT_FALSE(ev::setLayerValue(doc, "ring", "widht", vfx::numberValue(1.0f)).ok);

    // R65: shrinking the effect pulls every bar inside
    EXPECT_TRUE(ev::clampToDuration(doc, 0.5f));
    for (const auto& e : doc.layers)
        EXPECT_LE(vfx::layerEnd(doc, e.value), 0.5f + 1e-5f) << e.id;
}

}  // namespace VfxOpsTest_cpp
