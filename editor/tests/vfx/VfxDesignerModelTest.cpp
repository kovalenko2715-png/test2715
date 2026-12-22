// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R64-R71, R77, AC37, AC56: the Visual Effect Designer's logic without its window. The
// timeline's model is front first with resolved bars, marker links and a Particles tail; its edits
// reach the document through the typed ops (a bar move, an Alt-drag detach, a marker drag that
// moves the bars on it, a row reorder, a rename); Properties rows follow the field table (a field
// that does not apply is hidden, search filters, non-default is marked); warnings name their fix;
// the layers clipboard pastes into an effect that lacks the source's markers and paths.

#include "vfx/VfxOps.h"
#include "vfx/designer/VfxDesignerModel.h"
#include "widget/CurvePresets.h"

#include "vfx/VfxDocument.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace VfxDesignerModelTest_cpp {

namespace vx = jasperengine::vfx;
namespace tb = jasperengine::editor::timelinebars;
using namespace jasperengine::editor::vfxedit;

namespace {

    // a Ribbon on an arc (0.1 to 0.6 s, at the back) and a Mesh on the marker "impact" (0.2 s) + 0.05
    vx::VfxDocument modelDocument(){
        vx::VfxDocument doc;
        doc.duration = 2.0f;
        vx::Marker impact;
        impact.time = 0.2f;
        doc.markers.set("impact", impact);
        doc.paths.set("swing", vx::makeTemplatePath("arc"));

        vx::Layer ribbon;
        ribbon.id = "blade";
        ribbon.name = "Blade";
        ribbon.type = vx::LayerType::Ribbon;
        ribbon.order = 0;
        ribbon.start.seconds = 0.1f;
        ribbon.duration = 0.5f;
        ribbon.hasPlacement = true;
        ribbon.placement.path = "swing";
        doc.layers.set(ribbon.id, ribbon);

        vx::Layer mesh;
        mesh.id = "ring";
        mesh.name = "Ring";
        mesh.type = vx::LayerType::Mesh;
        mesh.order = 1;
        mesh.start.marker = "impact";
        mesh.start.offset = 0.05f;
        mesh.duration = 0.7f;
        doc.layers.set(mesh.id, mesh);
        return doc;
    }

    tb::Model modelOf(const vx::VfxDocument& doc){
        VfxTimelineState state;
        state.selected = {"ring"};
        state.hidden = {"blade"};
        return vfxTimelineModel(doc, VfxTimingTable::compute(doc), state);
    }

    bool hasRow(const std::vector<VfxPropertyRow>& rows, const std::string& key){
        return std::any_of(rows.begin(), rows.end(), [&key](const VfxPropertyRow& r){ return r.key == key; });
    }

}

TEST(VfxDesignerModel, TimelineRowsAreFrontFirstWithMarkerLinks){
    const vx::VfxDocument doc = modelDocument();
    const tb::Model model = modelOf(doc);
    ASSERT_EQ(model.rows.size(), 2u);
    EXPECT_EQ(model.rows[0].id, "ring") << "the front layer is the first row";
    EXPECT_EQ(model.rows[1].id, "blade");
    EXPECT_NEAR(model.rows[0].bar.start, 0.25f, 1e-5f) << "a marker-attached bar starts at the marker plus its offset";
    EXPECT_EQ(model.rows[0].bar.marker, "impact");
    EXPECT_TRUE(model.rows[0].selected);
    EXPECT_FALSE(model.rows[1].visible) << "the eye is preview state, shown on the row";
    EXPECT_NEAR(model.rows[1].bar.duration, 0.5f, 1e-5f);
    EXPECT_NE(model.rows[0].color, model.rows[1].color) << "type colours";
    ASSERT_EQ(model.markers.size(), 1u);
    EXPECT_EQ(model.markers[0].id, "impact");
    EXPECT_FLOAT_EQ(model.duration, 2.0f);
}

TEST(VfxDesignerModel, BarEditsMoveRetimeAndDetach){
    vx::VfxDocument doc = modelDocument();
    const tb::Model shown = modelOf(doc);

    tb::Edit move;
    move.kind = tb::EditKind::Bars;
    move.bars = {{"blade", 0.3f, 0.5f, "", 0.0f}, {"ring", 0.35f, 0.7f, "impact", 0.15f}};
    ASSERT_TRUE(vfxApplyTimelineEdit(doc, move, shown));
    EXPECT_NEAR(vx::resolveStart(doc, *doc.layers.find("blade")), 0.3f, 1e-5f);
    EXPECT_NEAR(doc.layers.find("blade")->duration, 0.5f, 1e-5f);
    EXPECT_EQ(doc.layers.find("ring")->start.marker, "impact") << "a dragged bar keeps its marker: its offset changes";
    EXPECT_NEAR(doc.layers.find("ring")->start.offset, 0.15f, 1e-5f);

    // an edge drag changes the duration only
    const tb::Model after = modelOf(doc);
    tb::Edit retime;
    retime.kind = tb::EditKind::Bars;
    retime.bars = {{"blade", 0.3f, 0.9f, "", 0.0f}};
    ASSERT_TRUE(vfxApplyTimelineEdit(doc, retime, after));
    EXPECT_NEAR(doc.layers.find("blade")->duration, 0.9f, 1e-5f);
    EXPECT_NEAR(vx::resolveStart(doc, *doc.layers.find("blade")), 0.3f, 1e-5f);

    // Alt-drag: the bar no longer follows its marker and keeps its time
    tb::Edit detach;
    detach.kind = tb::EditKind::Bars;
    detach.bars = {{"ring", 0.35f, 0.7f, "", 0.0f}};
    ASSERT_TRUE(vfxApplyTimelineEdit(doc, detach, modelOf(doc)));
    EXPECT_FALSE(doc.layers.find("ring")->start.attached());
    EXPECT_NEAR(vx::resolveStart(doc, *doc.layers.find("ring")), 0.35f, 1e-5f);
}

TEST(VfxDesignerModel, AMarkerDragMovesTheBarsOnIt){
    vx::VfxDocument doc = modelDocument();
    tb::Edit drag;
    drag.kind = tb::EditKind::Markers;
    tb::Marker impact;
    impact.id = "impact";
    impact.name = "impact";
    impact.time = 0.6f;
    drag.markers = {impact};
    ASSERT_TRUE(vfxApplyTimelineEdit(doc, drag, modelOf(doc)));
    EXPECT_NEAR(doc.markers.find("impact")->time, 0.6f, 1e-5f);
    EXPECT_NEAR(vx::resolveStart(doc, *doc.layers.find("ring")), 0.65f, 1e-5f) << "the attached bar moved with its marker";
    EXPECT_NEAR(vx::resolveStart(doc, *doc.layers.find("blade")), 0.1f, 1e-5f) << "the other bar stayed";

    // a deleted marker leaves its bars where they were, in seconds
    tb::Edit remove;
    remove.kind = tb::EditKind::DeleteMarkers;
    remove.ids = {"impact"};
    ASSERT_TRUE(vfxApplyTimelineEdit(doc, remove, modelOf(doc)));
    EXPECT_TRUE(doc.markers.empty());
    EXPECT_FALSE(doc.layers.find("ring")->start.attached());
    EXPECT_NEAR(vx::resolveStart(doc, *doc.layers.find("ring")), 0.65f, 1e-5f);
}

TEST(VfxDesignerModel, RowsReorderAndRename){
    vx::VfxDocument doc = modelDocument();
    tb::Edit order;
    order.kind = tb::EditKind::Order;
    order.order = {"blade", "ring"};
    ASSERT_TRUE(vfxApplyTimelineEdit(doc, order, modelOf(doc)));
    const std::vector<const vx::Layer*> layers = vx::orderedLayers(doc);
    ASSERT_EQ(layers.size(), 2u);
    EXPECT_EQ(layers[0]->id, "ring") << "the last row is drawn first";
    EXPECT_EQ(layers[1]->id, "blade") << "the first row is drawn in front";
    EXPECT_EQ(modelOf(doc).rows[0].id, "blade");

    tb::Edit rename;
    rename.kind = tb::EditKind::RenameRow;
    rename.ids = {"blade"};
    rename.name = "Cut";
    ASSERT_TRUE(vfxApplyTimelineEdit(doc, rename, modelOf(doc)));
    EXPECT_EQ(doc.layers.find("blade")->name, "Cut");

    tb::Edit renameMarker;
    renameMarker.kind = tb::EditKind::RenameMarker;
    tb::Marker hit;
    hit.id = "impact";
    hit.name = "hit";
    renameMarker.markers = {hit};
    ASSERT_TRUE(vfxApplyTimelineEdit(doc, renameMarker, modelOf(doc)));
    EXPECT_TRUE(doc.markers.contains("hit"));
    EXPECT_EQ(doc.layers.find("ring")->start.marker, "hit") << "the layers on a renamed marker follow it";
}

TEST(VfxDesignerModel, PropertyRowsFollowTheFieldTable){
    vx::VfxDocument doc = modelDocument();
    std::vector<VfxPropertyRow> rows = vfxPropertyRows(doc, {"ring"}, "");
    EXPECT_TRUE(hasRow(rows, "name"));
    EXPECT_TRUE(hasRow(rows, "start"));
    EXPECT_TRUE(hasRow(rows, "position")) << "a Mesh has Placement rows";
    EXPECT_TRUE(hasRow(rows, "innerRadius"));
    EXPECT_FALSE(hasRow(rows, "spikeCount")) << "Spike Count does not apply to a Ring";
    for (const VfxPropertyRow& row : rows) {
        if (row.kind == VfxRowKind::Field) {
            EXPECT_TRUE(row.isDefault) << row.key;
        }
    }

    ASSERT_TRUE(vx::setValue(*doc.layers.find("ring"), "shape", vx::tokenValue("spikes")).ok);
    rows = vfxPropertyRows(doc, {"ring"}, "");
    EXPECT_TRUE(hasRow(rows, "spikeCount")) << "it shows once the shape has spikes";
    const auto shape = std::find_if(rows.begin(), rows.end(), [](const VfxPropertyRow& r){ return r.key == "shape"; });
    ASSERT_NE(shape, rows.end());
    EXPECT_FALSE(shape->isDefault) << "a value off its default is marked";

    rows = vfxPropertyRows(doc, {"ring"}, "SPIKE");
    ASSERT_FALSE(rows.empty());
    for (const VfxPropertyRow& row : rows) EXPECT_NE(row.label.find("Spike"), std::string::npos) << row.label;

    // two layers of different kinds share only the structural and placement rows
    rows = vfxPropertyRows(doc, {"blade", "ring"}, "");
    EXPECT_FALSE(hasRow(rows, "name")) << "a name is one layer's";
    EXPECT_TRUE(hasRow(rows, "duration"));
    EXPECT_FALSE(hasRow(rows, "shape"));
}

TEST(VfxDesignerModel, WarningsNameTheirFix){
    vx::VfxDocument doc = modelDocument();
    doc.layers.find("blade")->placement.path.clear();
    const std::vector<std::string> warnings = vfxLayerWarnings(doc, "blade");
    ASSERT_FALSE(warnings.empty());
    EXPECT_NE(warnings[0].find("Draw Path"), std::string::npos) << warnings[0];
    EXPECT_TRUE(vfxLayerWarnings(doc, "ring").empty());
}

TEST(VfxDesignerModel, AGroupCopiesAndPastes){
    vx::VfxDocument doc = modelDocument();
    vx::Layer& ring = *doc.layers.find("ring");
    ASSERT_TRUE(vx::setValue(ring, "spin", vx::numberValue(90.0f)).ok);
    const vx::Json clip = vfxCopyGroup(ring, "Motion");
    ASSERT_TRUE(clip.is_object());
    vx::Layer other;
    other.type = vx::LayerType::Mesh;
    ASSERT_TRUE(vfxPasteGroup(other, clip));
    EXPECT_FLOAT_EQ(vx::numberOf(other, "spin"), 90.0f);
    EXPECT_FALSE(vfxPasteGroup(other, vx::Json::object())) << "not a group clipboard";
}

TEST(VfxDesignerModel, LayersPasteIntoAnEffectWithoutTheirMarkers){
    const vx::VfxDocument source = modelDocument();
    const vx::Json clip = vfxLayersClipboard(source, {"ring", "blade"});
    ASSERT_EQ(clip["ops"].size(), 2u);
    EXPECT_EQ(clip["ops"][0]["name"], "Blade") << "back to front";

    vx::VfxDocument target;
    target.duration = 1.5f;
    vx::Json ops;
    ASSERT_TRUE(vfxPasteOps(target, clip.dump(), ops));
    VfxOpResult result;
    ASSERT_TRUE(applyOps(target, ops, VfxOpContext(), result)) << vfxOpErrorText(result.error);
    EXPECT_EQ(target.layers.size(), 2u);
    for (const auto& entry : target.layers) EXPECT_FALSE(entry.value.start.attached()) << entry.id;
    EXPECT_FALSE(vfxPasteOps(target, "not a clipboard", ops));
}

TEST(VfxDesignerModel, CurveChipsAreTheVisualEffectsGroup){
    const char* names[] = {"Flat", "Rise", "Fall", "Bell", "Fade", "Sustain", "Flash Out", "Expand", "Pop", "Contract", "Pulse"};
    ASSERT_EQ(jasperengine::editor::curvepresets::visualEffects().presets.size(), 11u);
    for (const char* name : names) EXPECT_NE(vfxCurveChip(name), nullptr) << name;
    EXPECT_EQ(vfxCurveChip("Wobble"), nullptr);
    EXPECT_NEAR(vfxCurveChip("Flat")->evaluate(0.5f), 1.0f, 1e-5f);
    EXPECT_NEAR(vfxCurveChip("Rise")->evaluate(1.0f), 1.0f, 1e-5f);
    EXPECT_NEAR(vfxCurveChip("Fall")->evaluate(1.0f), 0.0f, 1e-5f);

    const vx::VfxDocument doc = modelDocument();
    EXPECT_NEAR(vfxLayerU(doc, *doc.layers.find("blade"), 0.35f), 0.5f, 1e-5f);
    EXPECT_FLOAT_EQ(vfxLayerU(doc, *doc.layers.find("blade"), 5.0f), 1.0f);
}

}
