// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxDesignerModel.h"

#include "vfx/VfxOps.h"
#include "widget/CurvePresets.h"

#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    constexpr const char* VFX_LAYERS_CLIPBOARD = "jasperengine.vfx.layers";
    constexpr const char* VFX_GROUP_CLIPBOARD = "jasperengine.vfx.group";
    constexpr float VFX_MODEL_EPSILON = 1.0e-5f;

    std::string vfxModelLower(std::string text) {
        for (char& c : text) c = (char)std::tolower((unsigned char)c);
        return text;
    }

    bool vfxModelHas(const std::string& haystack, const std::string& needle) {
        return needle.empty() || vfxModelLower(haystack).find(needle) != std::string::npos;
    }

    const vfx::Layer* vfxModelLayer(const vfx::VfxDocument& doc, const std::string& id) {
        return doc.layers.find(id);
    }

    // a placement member's or a field's value as JSON
    vfx::Json vfxModelFieldJson(const vfx::FieldDesc& field, const vfx::Value& value) {
        return vfx::VfxCodec::valueToJson(field, value);
    }

}

uint32_t vfxedit::vfxLayerTypeColor(vfx::LayerType type) {
    switch (type) {
        case vfx::LayerType::Particles: return IM_COL32(236, 160, 62, 255);
        case vfx::LayerType::Ribbon: return IM_COL32(86, 156, 236, 255);
        case vfx::LayerType::Mesh: return IM_COL32(170, 110, 230, 255);
        case vfx::LayerType::Screen: return IM_COL32(230, 86, 86, 255);
        case vfx::LayerType::Lettering: return IM_COL32(236, 210, 80, 255);
        case vfx::LayerType::Overlay: return IM_COL32(230, 110, 180, 255);
        case vfx::LayerType::Occluder: return IM_COL32(130, 130, 130, 255);
        case vfx::LayerType::Media: return IM_COL32(80, 196, 150, 255);
        case vfx::LayerType::Count: break;
    }
    return IM_COL32(160, 160, 160, 255);
}

// ---------------------------------------------------------------- the timeline

timelinebars::Model vfxedit::vfxTimelineModel(const vfx::VfxDocument& doc, const VfxTiming& timing, const VfxTimelineState& state) {
    timelinebars::Model model;
    model.duration = std::max(doc.duration, VFX_MODEL_EPSILON);
    model.playhead = std::clamp(state.playhead, 0.0f, model.duration);
    model.fps = state.fps;
    model.minDuration = state.fps > 0.0f ? 1.0f / state.fps : 1.0f / 60.0f;
    for (auto it = timing.rows.rbegin(); it != timing.rows.rend(); ++it) {
        const VfxTimingRow& r = *it;
        timelinebars::Row row;
        row.id = r.id;
        row.name = r.name;
        row.color = vfxLayerTypeColor(r.type);
        row.enabled = r.enabled;
        row.visible = std::find(state.hidden.begin(), state.hidden.end(), r.id) == state.hidden.end();
        row.solo = !state.solo.empty() && state.solo == r.id;
        row.selected = std::find(state.selected.begin(), state.selected.end(), r.id) != state.selected.end();
        row.bar.start = r.start;
        float end = r.end;
        // an emitter that never stops: the bar runs to the end of the clip
        if (r.particles && !std::isfinite(r.activeEnd)) end = std::max(end, model.duration);
        row.bar.duration = std::max(end - r.start, model.minDuration);
        if (r.particles && std::isfinite(r.emitEnd)) {
            // R64: how long the particles outlive the bar
            const float lastParticle = r.emitEnd + r.tail;
            row.bar.tail = std::max(0.0f, lastParticle - (row.bar.start + row.bar.duration));
        }
        if (!r.marker.empty() && !r.markerMissing) row.bar.marker = r.marker;
        char tip[160];
        std::snprintf(tip, sizeof(tip), "%s, %.2f to %.2f s%s", vfx::layerTypeLabel(r.type), r.start, r.start + row.bar.duration,
                      row.bar.marker.empty() ? "" : " (follows a marker)");
        row.tooltip = tip;
        model.rows.push_back(std::move(row));
    }
    for (const auto& marker : doc.markers) {
        timelinebars::Marker m;
        m.id = marker.id;
        m.name = marker.id;
        m.time = marker.value.time;
        model.markers.push_back(std::move(m));
    }
    return model;
}

bool vfxedit::vfxApplyTimelineEdit(vfx::VfxDocument& doc, const timelinebars::Edit& edit, const timelinebars::Model& shown, std::string* error) {
    auto fail = [error](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    switch (edit.kind) {
        case timelinebars::EditKind::Bars:
        case timelinebars::EditKind::ClampBars:
        case timelinebars::EditKind::DeleteMarkers: {
            if (edit.kind == timelinebars::EditKind::DeleteMarkers) {
                for (const std::string& id : edit.ids) {
                    // the layers on it keep their place in time (seconds), then it goes
                    for (auto& entry : doc.layers) {
                        if (entry.value.start.marker == id) detachFromMarker(doc, entry.id);
                    }
                    doc.markers.erase(id);
                }
            }
            std::vector<VfxLayerTiming> timings;
            for (const timelinebars::BarValue& value : edit.bars) {
                const vfx::Layer* layer = vfxModelLayer(doc, value.row);
                if (!layer) continue;
                // Alt-drag: the bar stops following its marker and keeps its time
                if (layer->start.attached() && value.marker.empty()) detachFromMarker(doc, value.row);
                const timelinebars::Row* before = shown.findRow(value.row);
                VfxLayerTiming timing;
                timing.layer = value.row;
                if (!before || std::fabs(before->bar.start - value.start) > VFX_MODEL_EPSILON) timing.start = value.start;
                if (!before || std::fabs(before->bar.duration - value.duration) > VFX_MODEL_EPSILON) timing.duration = value.duration;
                if (timing.start || timing.duration) timings.push_back(std::move(timing));
            }
            std::string why;
            if (!timings.empty() && !retimeLayers(doc, timings, &why)) return fail(why.empty() ? "the bars could not move there" : why);
            return true;
        }
        case timelinebars::EditKind::Markers: {
            if (edit.markers.empty()) return true;
            const timelinebars::Marker& marker = edit.markers.front();
            if (!doc.markers.contains(marker.id)) return fail("there is no marker \"" + marker.id + "\"");
            setMarkerTime(doc, marker.id, marker.time);
            return true;
        }
        case timelinebars::EditKind::Order: {
            // front first -> the draw order, back first
            std::vector<std::string> drawOrder(edit.order.rbegin(), edit.order.rend());
            size_t index = 0;
            for (const std::string& id : drawOrder) {
                if (!doc.layers.contains(id)) continue;
                moveLayer(doc, id, index++);
            }
            return true;
        }
        case timelinebars::EditKind::RenameRow: {
            if (edit.ids.empty()) return true;
            vfx::Layer* layer = doc.layers.find(edit.ids.front());
            if (!layer) return fail("there is no layer \"" + edit.ids.front() + "\"");
            if (edit.name.empty()) return fail("a layer's name is not empty");
            layer->name = edit.name;
            return true;
        }
        case timelinebars::EditKind::AddMarker: {
            if (edit.markers.empty()) return true;
            const timelinebars::Marker& added = edit.markers.front();
            // the marker's name is its id in the document
            const std::string id = !added.name.empty() && !doc.markers.contains(added.name) ? added.name : added.id;
            if (doc.markers.contains(id)) return fail("there is a marker \"" + id + "\" already");
            vfx::Marker marker;
            marker.time = std::clamp(added.time, 0.0f, doc.duration);
            doc.markers.set(id, marker);
            return true;
        }
        case timelinebars::EditKind::RenameMarker: {
            if (edit.markers.empty()) return true;
            const timelinebars::Marker& renamed = edit.markers.front();
            if (renamed.name.empty() || renamed.name == renamed.id) return true;
            if (!doc.markers.rename(renamed.id, renamed.name)) return fail("there is a marker \"" + renamed.name + "\" already");
            for (auto& entry : doc.layers) {
                if (entry.value.start.marker == renamed.id) entry.value.start.marker = renamed.name;
            }
            return true;
        }
        case timelinebars::EditKind::DeleteRows: {
            vfx::Json ops = vfx::Json::array();
            for (const std::string& id : edit.ids) {
                if (doc.layers.contains(id)) ops.push_back({{"op", "remove_layer"}, {"layer", "id:" + id}});
            }
            if (ops.empty()) return true;
            VfxOpResult result;
            if (!applyOps(doc, ops, VfxOpContext(), result)) return fail(vfxOpErrorText(result.error));
            return true;
        }
    }
    return true;
}

// ---------------------------------------------------------------- Properties

std::vector<vfxedit::VfxPropertyRow> vfxedit::vfxPropertyRows(const vfx::VfxDocument& doc, const std::vector<std::string>& layers, const std::string& search) {
    std::vector<VfxPropertyRow> rows;
    std::vector<const vfx::Layer*> targets;
    for (const std::string& id : layers) {
        if (const vfx::Layer* layer = doc.layers.find(id)) {
            if (layer->known()) targets.push_back(layer);
        }
    }
    if (targets.empty()) return rows;
    const vfx::Layer& primary = *targets.back();
    const std::string query = vfxModelLower(search);

    auto finish = [&](VfxPropertyRow row) {
        const vfx::Json first = vfxRowValue(doc, *targets.front(), row);
        const vfx::Json defaultValue = vfxRowDefault(row);
        for (const vfx::Layer* layer : targets) {
            const vfx::Json value = vfxRowValue(doc, *layer, row);
            if (value != first) row.mixed = true;
            if (row.kind == VfxRowKind::Field) {
                if (layer->values.count(row.key)) row.isDefault = false;
            } else if (row.kind == VfxRowKind::Placement) {
                if (value != defaultValue) row.isDefault = false;
            }
        }
        rows.push_back(std::move(row));
    };

    // structural rows
    const VfxRowKind structural[] = {VfxRowKind::Name, VfxRowKind::Enabled, VfxRowKind::Start, VfxRowKind::Duration};
    const char* const structuralKeys[] = {"name", "enabled", "start", "duration"};
    const char* const structuralLabels[] = {"Name", "Enabled", "Start", "Duration"};
    for (size_t i = 0; i < 4; i++) {
        VfxPropertyRow row;
        row.kind = structural[i];
        row.group = "Layer";
        row.key = structuralKeys[i];
        row.label = structuralLabels[i];
        // a name is one layer's
        if (row.kind == VfxRowKind::Name && targets.size() > 1) continue;
        if (!query.empty() && !vfxModelHas(row.group, query) && !vfxModelHas(row.label, query) && !vfxModelHas(row.key, query)) continue;
        finish(std::move(row));
    }

    // Placement: every kind but Screen (each layer must take one)
    const bool placed = std::all_of(targets.begin(), targets.end(), [](const vfx::Layer* l) { return vfx::layerTakesPlacement(l->type); });
    if (placed) {
        for (const vfx::FieldDesc& field : vfx::placementFields()) {
            VfxPropertyRow row;
            row.kind = VfxRowKind::Placement;
            row.group = "Placement";
            row.key = field.key;
            row.label = field.label;
            row.field = &field;
            if (!query.empty() && !vfxModelHas(row.group, query) && !vfxModelHas(row.label, query) && !vfxModelHas(row.key, query)) continue;
            finish(std::move(row));
        }
    }

    // the kind's groups, in table order
    for (const vfx::FieldDesc& field : vfx::fieldsOf(primary.type)) {
        const bool shared = std::all_of(targets.begin(), targets.end(), [&field](const vfx::Layer* l) { return vfx::findField(l->type, field.key) != nullptr; });
        if (!shared || !vfx::isVisible(primary, field)) continue;
        VfxPropertyRow row;
        row.kind = VfxRowKind::Field;
        row.group = field.group;
        row.key = field.key;
        row.label = field.label;
        row.field = &field;
        if (!query.empty() && !vfxModelHas(row.group, query) && !vfxModelHas(row.label, query) && !vfxModelHas(row.key, query)) continue;
        finish(std::move(row));
    }
    return rows;
}

vfx::Json vfxedit::vfxRowValue(const vfx::VfxDocument& doc, const vfx::Layer& layer, const VfxPropertyRow& row) {
    switch (row.kind) {
        case VfxRowKind::Name: return vfx::Json(layer.name);
        case VfxRowKind::Enabled: return vfx::Json(layer.enabled);
        case VfxRowKind::Start: {
            if (layer.start.attached()) return vfx::Json{{"at", layer.start.marker}, {"offset", layer.start.offset}};
            return vfx::Json(vfx::resolveStart(doc, layer));
        }
        case VfxRowKind::Duration: return layer.hasDuration ? vfx::Json(layer.duration) : vfx::Json();
        case VfxRowKind::Placement: {
            vfx::Value value;
            if (!row.field || !vfx::placementValue(layer.placement, row.key, value)) return vfx::Json();
            return vfxModelFieldJson(*row.field, value);
        }
        case VfxRowKind::Field: {
            const vfx::FieldDesc* field = vfx::findField(layer.type, row.key);
            const vfx::Value* value = vfx::valueOf(layer, row.key);
            if (!field || !value) return vfx::Json();
            return vfxModelFieldJson(*field, *value);
        }
    }
    return vfx::Json();
}

vfx::Json vfxedit::vfxRowDefault(const VfxPropertyRow& row) {
    if ((row.kind != VfxRowKind::Placement && row.kind != VfxRowKind::Field) || !row.field) return vfx::Json();
    return vfxModelFieldJson(*row.field, row.field->defaultValue);
}

std::vector<std::string> vfxedit::vfxLayerWarnings(const vfx::VfxDocument& doc, const std::string& layerId) {
    std::vector<std::string> out;
    const vfx::Layer* layer = doc.layers.find(layerId);
    if (!layer) return out;
    std::vector<vfx::Issue> issues;
    vfx::validate(doc, issues);
    for (const vfx::Issue& issue : issues) {
        if (issue.layer != layerId) continue;
        std::string fix;
        if (issue.code == "ribbon_needs_path") {
            fix = "A Ribbon needs a path. Pick one under Placement, or use Draw Path.";
        } else if (issue.code == "missing_marker") {
            fix = "Its Start follows the marker \"" + layer->start.marker + "\", which the effect lacks. Add that marker, or Detach the Start.";
        } else if (issue.code == "layer_out_of_range") {
            fix = "It never plays inside the effect's Duration. Move its bar into the clip, or lengthen the effect.";
        } else if (issue.code == "missing_path") {
            fix = "It follows a path the effect lacks. Pick another path under Placement, or use Draw Path.";
        } else if (issue.code == "missing_role") {
            fix = "Its gradient names a role the effect lacks. Pick a role or Custom under Gradient, or add the role (nothing selected).";
        } else if (issue.code == "particles_emitter") {
            fix = "A Particles layer needs one emitter: pick a .particles file under Effect, or keep its inline emitter.";
        } else if (issue.code == "particles_travelling") {
            fix = "A Particles layer cannot travel along a path: pin it (set At under Placement); its Path shape moves the particles.";
        } else if (issue.code == "ribbon_vertex_cap") {
            fix = issue.message + " Lower Strands or the segments.";
        } else if (issue.code == "screen_placement") {
            fix = "It draws in screen space, so its placement does nothing. Clear the placement, or anchor it to World.";
        } else {
            fix = issue.message;
        }
        if (std::find(out.begin(), out.end(), fix) == out.end()) out.push_back(fix);
    }
    return out;
}

vfx::Json vfxedit::vfxCopyGroup(const vfx::Layer& layer, const std::string& group) {
    vfx::Json values = vfx::Json::object();
    if (group == "Placement") {
        for (const vfx::FieldDesc& field : vfx::placementFields()) {
            vfx::Value value;
            if (vfx::placementValue(layer.placement, field.key, value)) values[field.key] = vfxModelFieldJson(field, value);
        }
    } else {
        for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.type)) {
            if (group != field.group) continue;
            if (const vfx::Value* value = vfx::valueOf(layer, field.key)) values[field.key] = vfxModelFieldJson(field, *value);
        }
    }
    if (values.empty()) return vfx::Json();
    return vfx::Json{{"format", VFX_GROUP_CLIPBOARD}, {"type", vfx::layerTypeKey(layer.type)}, {"group", group}, {"values", values}};
}

bool vfxedit::vfxPasteGroup(vfx::Layer& layer, const vfx::Json& clip) {
    if (!clip.is_object() || clip.value("format", std::string()) != VFX_GROUP_CLIPBOARD || !clip.contains("values") || !clip["values"].is_object()) return false;
    const bool placement = clip.value("group", std::string()) == "Placement";
    bool any = false;
    for (auto it = clip["values"].begin(); it != clip["values"].end(); ++it) {
        const vfx::FieldDesc* field = placement ? vfx::findPlacementField(it.key()) : vfx::findField(layer.type, it.key());
        if (!field) continue;
        vfx::Value value;
        std::vector<vfx::Issue> issues;
        if (!vfx::VfxCodec::valueFromJson(*field, *it, value, issues, it.key())) continue;
        if (placement) {
            if (!vfx::setPlacementValue(layer.placement, it.key(), value)) continue;
            layer.hasPlacement = true;
        } else if (!vfx::setValue(layer, it.key(), value).ok) {
            continue;
        }
        any = true;
    }
    return any;
}

// ---------------------------------------------------------------- the layers clipboard

vfx::Json vfxedit::vfxLayersClipboard(const vfx::VfxDocument& doc, const std::vector<std::string>& ids) {
    vfx::Json ops = vfx::Json::array();
    for (const vfx::Layer* layer : vfx::orderedLayers(doc)) {
        if (!layer->known() || std::find(ids.begin(), ids.end(), layer->id) == ids.end()) continue;
        vfx::Json values = vfx::VfxCodec::layerToJson(*layer);
        const std::string name = values.value("name", layer->name);
        values.erase("type");
        values.erase("order");
        values.erase("name");
        ops.push_back({{"op", "add_layer"}, {"type", vfx::layerTypeKey(layer->type)}, {"name", name}, {"values", values}});
    }
    return vfx::Json{{"format", VFX_LAYERS_CLIPBOARD}, {"ops", ops}};
}

bool vfxedit::vfxPasteOps(const vfx::VfxDocument& doc, const std::string& clipboardText, vfx::Json& ops) {
    const vfx::Json clip = vfx::Json::parse(clipboardText, nullptr, false);
    if (clip.is_discarded() || !clip.is_object() || clip.value("format", std::string()) != VFX_LAYERS_CLIPBOARD || !clip.contains("ops") ||
        !clip["ops"].is_array()) {
        return false;
    }
    ops = vfx::Json::array();
    for (const vfx::Json& source : clip["ops"]) {
        if (!source.is_object() || source.value("op", std::string()) != "add_layer" || !source.contains("type")) continue;
        vfx::Json op = source;
        if (op.contains("values") && op["values"].is_object()) {
            vfx::Json& values = op["values"];
            // a start on a marker this effect lacks: its time there, in seconds
            if (values.contains("start") && values["start"].is_object()) {
                const vfx::Json& start = values["start"];
                const std::string marker = start.value("at", std::string());
                if (!doc.markers.contains(marker)) values["start"] = start.value("offset", 0.0f);
            }
            // a path this effect lacks: the layer is placed without it (add_layer attaches the active one)
            if (values.contains("placement") && values["placement"].is_object()) {
                vfx::Json& placement = values["placement"];
                if (placement.contains("path") && placement["path"].is_string() && !doc.paths.contains(placement["path"].get<std::string>())) {
                    placement.erase("path");
                    placement.erase("at");
                    placement.erase("from");
                    placement.erase("to");
                    placement.erase("ease");
                    // nothing else placed it: add_layer attaches the active path (a Ribbon an Arc)
                    if (placement.empty()) values.erase("placement");
                }
            }
            // a field naming a path or a role this effect lacks takes its default
            vfx::LayerType type = vfx::LayerType::Ribbon;
            if (vfx::layerTypeFromKey(op.value("type", std::string()), type)) {
                for (const vfx::FieldDesc& field : vfx::fieldsOf(type)) {
                    if (!values.contains(field.key) || !values[field.key].is_string()) continue;
                    const std::string token = values[field.key].get<std::string>();
                    const bool missingPath = field.type == vfx::FieldType::PathRef && !doc.paths.contains(token);
                    const bool missingRole = (field.type == vfx::FieldType::RoleRef || field.type == vfx::FieldType::Gradient) && !doc.gradients.contains(token);
                    if (missingPath || missingRole) values.erase(field.key);
                }
            }
        }
        ops.push_back(std::move(op));
    }
    return !ops.empty();
}

// ---------------------------------------------------------------- curves

const Curve* vfxedit::vfxCurveChip(const std::string& name) {
    for (const CurvePreset& preset : curvepresets::visualEffects().presets) {
        if (preset.name == name) return &preset.curve;
    }
    return nullptr;
}

float vfxedit::vfxLayerU(const vfx::VfxDocument& doc, const vfx::Layer& layer, float time) {
    const float duration = vfx::layerDuration(layer);
    if (!(duration > 0.0f)) return 0.0f;
    return std::clamp((time - vfx::resolveStart(doc, layer)) / duration, 0.0f, 1.0f);
}
