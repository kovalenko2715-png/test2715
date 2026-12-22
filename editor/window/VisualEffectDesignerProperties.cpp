// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Visual Effect Designer's Properties (docs/specs/VFX-visual-effects.md R68, R69, R71, AC56):
// the selected layers' rows from the layer field table (DocRow rows: scrub labels, non-default
// marked, reset per field and per group, copy and paste of a group, live search, multi-selection on
// shared fields), the warnings that name their fix, curve fields with the shared Curve window and
// the "Visual Effects" shape chips, gradient fields offering the roles, Custom and the element
// gradients; the document's rows when nothing is selected, and a selected path's rows.

#include "VisualEffectDesignerWindow.h"

#include "Theme.h"
#include "external/IconsFontAwesome6.h"
#include "util/UIProbe.h"
#include "vfx/VfxLibrary.h"
#include "vfx/VfxOps.h"
#include "vfx/VfxPreviewStage.h"
#include "vfx/VisualEffectDocument.h"
#include "vfx/designer/VfxDesignerModel.h"
#include "widget/ColorField.h"
#include "widget/CurveField.h"
#include "widget/CurvePresets.h"
#include "widget/DocRow.h"
#include "widget/GradientField.h"

#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxPaths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    using vfxedit::VfxPropertyRow;
    using vfxedit::VfxRowKind;

    // the typed value of a Placement or Field row on a layer
    bool vfxPropsTyped(const vfx::Layer& layer, const VfxPropertyRow& row, vfx::Value& out) {
        if (row.kind == VfxRowKind::Placement) return vfx::placementValue(layer.placement, row.key, out);
        if (row.kind != VfxRowKind::Field) return false;
        const vfx::Value* value = vfx::valueOf(layer, row.key);
        if (!value) return false;
        out = *value;
        return true;
    }

    double vfxPropsNumber(const vfx::Json& value) {
        return value.is_number() ? value.get<double>() : 0.0;
    }

    // one row's value set on one layer (null resets it); false when the value does not fit
    bool vfxPropsSet(vfx::VfxDocument& doc, const std::string& id, const VfxPropertyRow& row, const vfx::Json& value) {
        vfx::Layer* layer = doc.layers.find(id);
        if (!layer) return false;
        switch (row.kind) {
            case VfxRowKind::Name:
                if (!value.is_string() || value.get<std::string>().empty()) return false;
                layer->name = value.get<std::string>();
                return true;
            case VfxRowKind::Enabled:
                layer->enabled = value.is_boolean() ? value.get<bool>() : true;
                return true;
            case VfxRowKind::Start: {
                vfxedit::VfxLayerTiming timing;
                timing.layer = id;
                timing.start = value.is_number() ? value.get<float>() : 0.0f;
                return vfxedit::retimeLayers(doc, {timing});
            }
            case VfxRowKind::Duration: {
                if (value.is_null()) {
                    // a Particles layer goes back to its emitter's own timing; others to their default
                    layer->hasDuration = layer->type != vfx::LayerType::Particles;
                    layer->duration = vfx::layerDefaultDuration(layer->type);
                    return true;
                }
                vfxedit::VfxLayerTiming timing;
                timing.layer = id;
                timing.duration = value.get<float>();
                return value.is_number() && vfxedit::retimeLayers(doc, {timing});
            }
            case VfxRowKind::Placement:
            case VfxRowKind::Field: {
                if (!row.field) return false;
                if (value.is_null()) {
                    if (row.kind == VfxRowKind::Field) {
                        vfx::resetValue(*layer, row.key);
                    } else if (row.key == "at") {
                        layer->placement.pinned = false;
                        layer->placement.at = 0.0f;
                    } else {
                        vfx::setPlacementValue(layer->placement, row.key, row.field->defaultValue);
                    }
                    return true;
                }
                vfx::Value typed;
                std::vector<vfx::Issue> issues;
                if (!vfx::VfxCodec::valueFromJson(*row.field, value, typed, issues, row.key)) return false;
                return vfxedit::setLayerValue(doc, id, row.key, typed).ok;
            }
        }
        return false;
    }

    // a template chip, pressed while the path is that template
    bool vfxDesignerTemplateButton(const char* label, bool on) {
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, Theme::Colors::ButtonActivated);
        const bool clicked = ImGui::SmallButton(label);
        if (on) ImGui::PopStyleColor();
        return clicked;
    }

    // the Asset row's drop target: the Project window's payload (newline-separated paths), the first one
    bool vfxPropsDroppedPath(std::string& out) {
        bool dropped = false;
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")) {
                const std::string text((const char*)payload->Data, (size_t)payload->DataSize);
                out = text.substr(0, text.find('\n'));
                while (!out.empty() && out.back() == '\0') out.pop_back();
                dropped = true;
            }
            ImGui::EndDragDropTarget();
        }
        return dropped;
    }

}

// ---------------------------------------------------------------- the row gesture

void VisualEffectDesignerWindow::applyRowResult(const VfxPropertyRow& row, ui::EditPhase phase, const std::vector<vfx::Json>& values) {
    if (!document) return;
    const std::vector<std::string> targets = row.kind == VfxRowKind::Name ? std::vector<std::string>{selection.primaryLayer()} : selection.layers;
    const bool resetting = phase == ui::EditPhase::Applied && !values.empty() && std::all_of(values.begin(), values.end(), [](const vfx::Json& v) { return v.is_null(); });
    std::string step = std::string(resetting ? "Reset " : "Change ") + row.label;
    if (targets.size() > 1) step += " of " + std::to_string(targets.size()) + " Layers";
    if (phase == ui::EditPhase::Begin) {
        propertyStart = std::make_unique<vfx::VfxDocument>(document->doc());
        propertyKey = "properties." + std::to_string(++propertySerial);
        if (values.empty()) return;
    }
    if (phase == ui::EditPhase::Cancelled) {
        // the start of the gesture again, merged into its step: no step is left
        if (propertyStart) commit(*propertyStart, step, propertyKey);
        propertyStart.reset();
        return;
    }
    if (values.empty()) {
        if (phase == ui::EditPhase::Committed) propertyStart.reset();
        return;
    }
    vfx::VfxDocument next = document->doc();
    for (size_t i = 0; i < targets.size(); i++) {
        if (!vfxPropsSet(next, targets[i], row, values[std::min(i, values.size() - 1)])) {
            statusMessage = row.label + ": that value does not fit the field.";
            return;
        }
    }
    const bool gesture = phase != ui::EditPhase::Applied && propertyStart != nullptr;
    commit(next, step, gesture ? propertyKey : std::string());
    if (phase == ui::EditPhase::Committed || phase == ui::EditPhase::Applied) propertyStart.reset();
}

bool VisualEffectDesignerWindow::setField(const std::string& field, const Json& value, std::string* error) {
    if (!document || selection.layers.empty()) {
        if (error) *error = "Select a layer first (select).";
        return false;
    }
    const std::vector<VfxPropertyRow> rows = vfxedit::vfxPropertyRows(document->doc(), selection.layers, std::string());
    const auto row = std::find_if(rows.begin(), rows.end(), [&field](const VfxPropertyRow& r) { return r.key == field; });
    if (row == rows.end()) {
        if (error) *error = "The selected layers show no row \"" + field + "\" (it does not apply, or they do not share it).";
        return false;
    }
    statusMessage.clear();
    applyRowResult(*row, ui::EditPhase::Applied, {vfx::Json::parse(value.dump())});
    // a refusal (the value does not fit, a read-only effect) says why there
    if (!statusMessage.empty()) {
        if (error) *error = statusMessage;
        return false;
    }
    return true;
}

bool VisualEffectDesignerWindow::applyCurveChip(const std::string& field, const std::string& chip, std::string* error) {
    const Curve* curve = vfxedit::vfxCurveChip(chip);
    if (!curve) {
        std::string names;
        for (const CurvePreset& preset : curvepresets::visualEffects().presets) names += (names.empty() ? "" : ", ") + preset.name;
        if (error) *error = "There is no curve chip \"" + chip + "\": " + names + ".";
        return false;
    }
    if (!document || selection.layers.empty()) {
        if (error) *error = "Select a layer first (select).";
        return false;
    }
    const vfx::Layer* primary = document->doc().layers.find(selection.primaryLayer());
    const vfx::FieldDesc* desc = primary ? vfx::findField(primary->type, field) : nullptr;
    if (!desc || desc->type != vfx::FieldType::Curve) {
        if (error) *error = "\"" + field + "\" is not a curve field of the selected layer.";
        return false;
    }
    Json value = Json::parse(vfx::VfxCodec::valueToJson(*desc, vfx::curveValue(*curve)).dump());
    return setField(field, value, error);
}

bool VisualEffectDesignerWindow::resetGroup(const std::string& group, std::string* error) {
    if (!document || selection.layers.empty()) {
        if (error) *error = "Select a layer first (select).";
        return false;
    }
    vfx::VfxDocument next = document->doc();
    bool any = false;
    for (const std::string& id : selection.layers) {
        vfx::Layer* layer = next.layers.find(id);
        if (!layer || !layer->known()) continue;
        if (group == "Placement") {
            layer->placement = vfx::Placement();
            layer->hasPlacement = false;
            any = true;
            continue;
        }
        for (const vfx::FieldDesc& field : vfx::fieldsOf(layer->type)) {
            if (group != field.group) continue;
            vfx::resetValue(*layer, field.key);
            any = true;
        }
    }
    if (!any) {
        if (error) *error = "The selected layers have no group \"" + group + "\".";
        return false;
    }
    return commit(next, "Reset " + group, std::string(), error);
}

// ---------------------------------------------------------------- drawing

void VisualEffectDesignerWindow::drawProperties() {
    if (!document) return;
    char buffer[256];
    std::snprintf(buffer, sizeof(buffer), "%s", search.c_str());
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##vfx_properties_search", ICON_FA_MAGNIFYING_GLASS " Search properties", buffer, sizeof(buffer))) search = buffer;
    UIProbe::item("vfx_designer.properties.search");
    ImGui::BeginDisabled(!document->editable());
    if (!selection.layers.empty()) drawLayerProperties();
    else if (!selection.path.empty()) drawPathProperties();
    else drawDocumentProperties();
    ImGui::EndDisabled();
}

void VisualEffectDesignerWindow::drawGroupMenu(const std::string& group) {
    if (!ImGui::BeginPopupContextItem(("##vfx_group_menu_" + group).c_str())) return;
    std::string error;
    if (ImGui::MenuItem(("Reset " + group).c_str()) && !resetGroup(group, &error)) statusMessage = error;
    const vfx::Layer* primary = document->doc().layers.find(selection.primaryLayer());
    if (ImGui::MenuItem(("Copy " + group).c_str(), nullptr, false, primary != nullptr)) {
        const vfx::Json clip = vfxedit::vfxCopyGroup(*primary, group);
        if (!clip.is_null()) ImGui::SetClipboardText(clip.dump().c_str());
    }
    if (ImGui::MenuItem(("Paste " + group).c_str())) {
        const char* text = ImGui::GetClipboardText();
        const vfx::Json clip = vfx::Json::parse(text ? text : "", nullptr, false);
        vfx::VfxDocument next = document->doc();
        bool any = false;
        for (const std::string& id : selection.layers) {
            if (vfx::Layer* layer = next.layers.find(id)) any = vfxedit::vfxPasteGroup(*layer, clip) || any;
        }
        if (any) commit(next, "Paste " + group);
        else statusMessage = "The clipboard holds no group of these layers' fields.";
    }
    ImGui::EndPopup();
}

void VisualEffectDesignerWindow::drawLayerProperties() {
    const vfx::VfxDocument& doc = document->doc();
    const vfx::Layer* primary = doc.layers.find(selection.primaryLayer());
    if (!primary) return;
    if (!primary->known()) {
        ImGui::TextWrapped("A layer of type \"%s\" this build does not know: it is kept as it is.", primary->unknownType.c_str());
        return;
    }
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(vfxedit::vfxLayerTypeColor(primary->type)), "%s", vfx::layerTypeLabel(primary->type));
    if (selection.layers.size() > 1) {
        ImGui::SameLine();
        ImGui::TextDisabled("%zu layers: their shared fields", selection.layers.size());
    }
    // R68: warnings that name their fix
    for (const std::string& warning : vfxedit::vfxLayerWarnings(doc, primary->id)) {
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::WarningText);
        ImGui::TextWrapped(ICON_FA_TRIANGLE_EXCLAMATION " %s", warning.c_str());
        ImGui::PopStyleColor();
        UIProbe::item("vfx_designer.properties.warning");
    }
    const std::string primaryId = primary->id;
    if (primary->type == vfx::LayerType::Particles && selection.layers.size() == 1) drawParticlesSection(primaryId);

    const std::vector<VfxPropertyRow> rows = vfxedit::vfxPropertyRows(doc, selection.layers, search);
    if (rows.empty()) ImGui::TextDisabled("No field matches \"%s\".", search.c_str());
    std::string group;
    bool open = true;
    for (const VfxPropertyRow& row : rows) {
        if (row.group != group) {
            group = row.group;
            open = ImGui::CollapsingHeader((group + "###vfx_group_" + group).c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            UIProbe::item("vfx_designer.properties.group." + group);
            drawGroupMenu(group);
        }
        if (!open) continue;
        ImGui::PushID(row.key.c_str());
        drawPropertyRow(row);
        ImGui::PopID();
        // a commit reloads the document: the rows after it are drawn next frame
        if (!document->doc().layers.contains(primaryId)) break;
    }
}

void VisualEffectDesignerWindow::drawPropertyRow(const VfxPropertyRow& row) {
    const vfx::VfxDocument& doc = document->doc();
    std::vector<const vfx::Layer*> targets;
    for (const std::string& id : selection.layers) {
        if (const vfx::Layer* layer = doc.layers.find(id)) targets.push_back(layer);
    }
    if (targets.empty()) return;
    const vfx::Layer& primary = *targets.back();
    // (a commit below reloads the document: after it, only ids are used)
    const std::string primaryId = primary.id;
    const vfx::Json shown = vfxedit::vfxRowValue(doc, primary, row);

    ui::DocRowOptions options;
    options.label = row.label.c_str();
    options.fieldPath = "layers." + primary.id + "." + row.key;
    options.mixed = row.mixed;
    options.isDefault = row.isDefault;
    options.canReset = row.kind == VfxRowKind::Placement || row.kind == VfxRowKind::Field;
    options.canExpose = false;
    if (row.field && row.field->tooltip) options.tooltip = row.field->tooltip;
    const std::string id = "##vfx_row_" + row.key;
    const std::string probe = "vfx_designer.properties.row." + row.key;

    // each target's start value of a scrub (Shift), from the document as the gesture began
    auto startNumber = [&](size_t i) {
        const vfx::VfxDocument& from = propertyStart ? *propertyStart : doc;
        const vfx::Layer* layer = from.layers.find(targets[i]->id);
        return layer ? vfxPropsNumber(vfxedit::vfxRowValue(from, *layer, row)) : 0.0;
    };
    auto numbers = [&](const ui::DocRowResult& r) {
        std::vector<vfx::Json> values;
        for (size_t i = 0; i < targets.size(); i++) {
            double v = r.kind == ui::DocRowResult::Kind::Shift ? ui::shiftEach(startNumber(i), r.delta, options) : r.value;
            if (options.integer) v = std::round(v);
            values.push_back(vfx::Json(v));
        }
        return values;
    };
    auto finish = [&](const ui::DocRowResult& r, const std::vector<vfx::Json>& values) {
        if (r.reset) {
            applyRowResult(row, ui::EditPhase::Applied, std::vector<vfx::Json>(targets.size(), vfx::Json()));
            return;
        }
        if (r.phase == ui::EditPhase::None) return;
        const bool carries = r.kind != ui::DocRowResult::Kind::None || r.phase == ui::EditPhase::Applied;
        applyRowResult(row, r.phase, carries ? values : std::vector<vfx::Json>());
    };

    switch (row.kind) {
        case VfxRowKind::Name: {
            const ui::DocRowResult r = ui::docRowText(id.c_str(), shown.is_string() ? shown.get<std::string>() : std::string(), options);
            UIProbe::item(probe);
            finish(r, {vfx::Json(r.text)});
            return;
        }
        case VfxRowKind::Enabled: {
            const ui::DocRowResult r = ui::docRowBool(id.c_str(), shown.is_boolean() && shown.get<bool>(), options);
            UIProbe::item(probe);
            finish(r, {vfx::Json(r.value != 0.0)});
            return;
        }
        case VfxRowKind::Start:
        case VfxRowKind::Duration: {
            const bool start = row.kind == VfxRowKind::Start;
            options.uiMin = start ? 0.0 : 1.0 / vfxedit::VfxPreviewStage::STEP_FPS;
            options.uiMax = std::max(1.0, (double)doc.duration);
            options.hardMin = start ? -3600.0 : 0.001;
            options.hardMax = 3600.0;
            options.step = 1.0 / vfxedit::VfxPreviewStage::STEP_FPS;
            options.unit = "s";
            options.decimals = 3;
            options.canReset = !start && primary.type == vfx::LayerType::Particles;
            options.isDefault = start || primary.hasDuration == false;
            const double value = start ? (double)vfx::resolveStart(doc, primary) : (double)vfx::layerDuration(primary);
            if (!start && !primary.hasDuration) options.tooltip = "Unset: the emitter's own timing decides when it stops emitting";
            const ui::DocRowResult r = ui::docRowNumber(id.c_str(), value, options);
            UIProbe::item(probe);
            finish(r, numbers(r));
            if (start && document && document->doc().layers.contains(primaryId)) {
                // R66: the marker the start follows, attach and detach
                const vfx::Layer& now = *document->doc().layers.find(primaryId);
                if (now.start.attached()) {
                    ImGui::TextDisabled(ICON_FA_LINK " on %s %+.3f s", now.start.marker.c_str(), now.start.offset);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Detach##vfx_detach")) {
                        vfx::VfxDocument next = document->doc();
                        for (const std::string& layer : selection.layers) vfxedit::detachFromMarker(next, layer);
                        commit(next, "Detach From Marker");
                    }
                    UIProbe::item("vfx_designer.properties.detach");
                } else if (!document->doc().markers.empty()) {
                    if (ImGui::SmallButton(ICON_FA_LINK " Attach to Marker##vfx_attach")) ImGui::OpenPopup("##vfx_attach_menu");
                    if (ImGui::BeginPopup("##vfx_attach_menu")) {
                        for (const auto& marker : document->doc().markers) {
                            if (!ImGui::MenuItem(marker.id.c_str())) continue;
                            vfx::VfxDocument next = document->doc();
                            for (const std::string& layerId : selection.layers) {
                                vfx::Layer* layer = next.layers.find(layerId);
                                if (!layer) continue;
                                const float seconds = vfx::resolveStart(next, *layer);
                                layer->start = vfx::LayerStart();
                                layer->start.marker = marker.id;
                                layer->start.offset = seconds - marker.value.time;
                            }
                            commit(next, "Attach To Marker " + marker.id);
                            // the document reloaded: its markers are read again next frame
                            break;
                        }
                        ImGui::EndPopup();
                    }
                }
            }
            return;
        }
        case VfxRowKind::Placement:
        case VfxRowKind::Field:
            break;
    }
    if (!row.field) return;
    const vfx::FieldDesc& field = *row.field;
    vfx::Value typed;
    if (!vfxPropsTyped(primary, row, typed)) return;
    auto json = [&field](const vfx::Value& value) { return vfx::VfxCodec::valueToJson(field, value); };

    switch (field.type) {
        case vfx::FieldType::Bool: {
            const ui::DocRowResult r = ui::docRowBool(id.c_str(), shown.is_boolean() && shown.get<bool>(), options);
            UIProbe::item(probe);
            finish(r, {vfx::Json(r.value != 0.0)});
            return;
        }
        case vfx::FieldType::Number:
        case vfx::FieldType::Int: {
            options.uiMin = field.softMin;
            options.uiMax = field.softMax;
            options.hardMin = field.minValue;
            options.hardMax = field.maxValue;
            options.integer = field.type == vfx::FieldType::Int;
            options.slider = ui::SliderMap::Linear;
            options.unit = field.has(vfx::FieldFlag_Degrees) ? "\xC2\xB0" : "";
            if (const float* d = std::get_if<float>(&field.defaultValue)) options.defaultValue = *d;
            const ui::DocRowResult r = ui::docRowNumber(id.c_str(), vfxPropsNumber(shown), options);
            UIProbe::item(probe);
            finish(r, numbers(r));
            return;
        }
        case vfx::FieldType::Enum:
        case vfx::FieldType::PathRef:
        case vfx::FieldType::RoleRef: {
            // tokens and their labels: the options, or None and the document's paths or roles
            std::vector<std::string> tokens, labels;
            if (field.type == vfx::FieldType::Enum) {
                for (const vfx::EnumOption& option : field.options) {
                    tokens.push_back(option.token);
                    labels.push_back(option.label);
                }
            } else {
                tokens.push_back(std::string());
                labels.push_back("None");
                if (field.type == vfx::FieldType::PathRef) {
                    for (const auto& path : doc.paths) tokens.push_back(path.id);
                } else {
                    for (const auto& role : doc.gradients) tokens.push_back(role.id);
                }
                for (size_t i = 1; i < tokens.size(); i++) labels.push_back(tokens[i]);
            }
            const std::string current = shown.is_string() ? shown.get<std::string>() : std::string();
            const auto found = std::find(tokens.begin(), tokens.end(), current);
            const int index = found == tokens.end() ? -1 : (int)(found - tokens.begin());
            const ui::DocRowResult r = ui::docRowEnum(id.c_str(), index, labels, options);
            UIProbe::item(probe);
            const size_t picked = r.value >= 0.0 && (size_t)r.value < tokens.size() ? (size_t)r.value : 0;
            finish(r, {vfx::Json(tokens.empty() ? std::string() : tokens[picked])});
            return;
        }
        case vfx::FieldType::Text: {
            const ui::DocRowResult r = ui::docRowText(id.c_str(), shown.is_string() ? shown.get<std::string>() : std::string(), options);
            UIProbe::item(probe);
            finish(r, {vfx::Json(r.text)});
            return;
        }
        case vfx::FieldType::Vector2:
        case vfx::FieldType::Vector3: {
            const bool three = field.type == vfx::FieldType::Vector3;
            float v[3] = {0.0f, 0.0f, 0.0f};
            if (const Vector3* v3 = std::get_if<Vector3>(&typed)) {
                v[0] = v3->x;
                v[1] = v3->y;
                v[2] = v3->z;
            } else if (const Vector2* v2 = std::get_if<Vector2>(&typed)) {
                v[0] = v2->x;
                v[1] = v2->y;
            }
            vfx::Json next;
            const ui::DocRowResult r = ui::docRowCustom(id.c_str(), options, [&](float width) {
                ui::DocRowResult out;
                ImGui::SetNextItemWidth(width);
                const float speed = std::max(0.001f, (field.softMax - field.softMin) / 200.0f);
                const bool changed = three ? ImGui::DragFloat3("##v", v, speed, field.minValue, field.maxValue, "%.3f")
                                           : ImGui::DragFloat2("##v", v, speed, field.minValue, field.maxValue, "%.3f");
                if (ImGui::IsItemActivated()) out.phase = ui::EditPhase::Begin;
                if (changed) {
                    out.phase = out.phase == ui::EditPhase::Begin ? ui::EditPhase::Begin : ui::EditPhase::Changing;
                    out.kind = ui::DocRowResult::Kind::Set;
                    next = three ? json(vfx::vector3Value(Vector3(v[0], v[1], v[2]))) : json(vfx::vector2Value(Vector2(v[0], v[1])));
                }
                if (ImGui::IsItemDeactivated()) {
                    out.phase = ui::EditPhase::Committed;
                    if (!changed) out.kind = ui::DocRowResult::Kind::None;
                }
                return out;
            });
            UIProbe::item(probe);
            finish(r, {next});
            return;
        }
        case vfx::FieldType::Color: {
            Vector4 color(1.0f, 1.0f, 1.0f, 1.0f);
            if (const Vector4* c = std::get_if<Vector4>(&typed)) color = *c;
            const ui::DocRowResult r = ui::docRowCustom(id.c_str(), options, [&](float width) {
                ui::DocRowResult out;
                ui::ColorFieldOptions colorOptions;
                colorOptions.linearStorage = false;
                colorOptions.label = row.label.c_str();
                colorOptions.mixed = row.mixed;
                colorOptions.width = width;
                out.phase = ui::colorField("##color", color, colorOptions);
                if (out.phase == ui::EditPhase::Begin) ui::beginFieldEdit(nullptr, row.label.c_str());
                else if (out.phase != ui::EditPhase::None) out.kind = ui::DocRowResult::Kind::Set;
                return out;
            });
            UIProbe::item(probe);
            finish(r, {json(vfx::colorValue(color))});
            return;
        }
        case vfx::FieldType::Asset: {
            std::string path = shown.is_string() ? shown.get<std::string>() : std::string();
            const ui::DocRowResult r = ui::docRowCustom(id.c_str(), options, [&](float width) {
                ui::DocRowResult out;
                ImGui::Button(((path.empty() ? std::string("None") : path) + "##asset").c_str(), ImVec2(width, 0.0f));
                ImGui::SetItemTooltip("Drop a file from the Project window here; right-click to clear");
                if (vfxPropsDroppedPath(path)) {
                    out.phase = ui::EditPhase::Applied;
                    out.kind = ui::DocRowResult::Kind::Set;
                }
                if (ImGui::BeginPopupContextItem("##assetmenu")) {
                    if (ImGui::MenuItem("Clear", nullptr, false, !path.empty())) {
                        path.clear();
                        out.phase = ui::EditPhase::Applied;
                        out.kind = ui::DocRowResult::Kind::Set;
                    }
                    ImGui::EndPopup();
                }
                return out;
            });
            UIProbe::item(probe);
            finish(r, {vfx::Json(path)});
            return;
        }
        case vfx::FieldType::Curve: {
            Curve curve;
            if (const Curve* c = std::get_if<Curve>(&typed)) curve = *c;
            float top = 1.0f;
            for (const CurveKey& key : curve.keys) top = std::max(top, key.value);
            const ui::DocRowResult r = ui::docRowCustom(id.c_str(), options, [&](float width) {
                ui::DocRowResult out;
                ui::CurveFieldOptions curveOptions;
                curveOptions.range = {0.0f, 0.0f, 1.0f, top > 1.0f ? std::ceil(top * 4.0f) / 4.0f : 1.0f, false};
                curveOptions.label = row.label.c_str();
                curveOptions.mixed = row.mixed;
                curveOptions.height = ImGui::GetFrameHeight() * 1.6f;
                ImGui::SetNextItemWidth(width);
                out.phase = ui::curveField("##curve", curve, curveOptions);
                // the Curve window's gestures are commits of this document: no scene session
                if (out.phase == ui::EditPhase::Begin) ui::beginFieldEdit(nullptr, row.label.c_str());
                else if (out.phase != ui::EditPhase::None) out.kind = ui::DocRowResult::Kind::Set;
                return out;
            });
            UIProbe::item(probe);
            finish(r, {json(vfx::curveValue(curve))});
            // R69: the shape chips, each one undo step
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            bool first = true;
            for (const CurvePreset& preset : curvepresets::visualEffects().presets) {
                if (!first) {
                    const float next = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + ImGui::CalcTextSize(preset.name.c_str()).x +
                                       2.0f * ImGui::GetStyle().FramePadding.x;
                    if (next < right) ImGui::SameLine();
                }
                first = false;
                if (ImGui::SmallButton((preset.name + "##chip").c_str())) {
                    applyRowResult(row, ui::EditPhase::Applied, std::vector<vfx::Json>(targets.size(), json(vfx::curveValue(preset.curve))));
                }
                UIProbe::item("vfx_designer.chip." + row.key + "." + preset.name);
            }
            return;
        }
        case vfx::FieldType::Gradient: {
            // R69: the roles first, then Custom, then the element gradients
            const std::string role = shown.is_string() ? shown.get<std::string>() : std::string();
            Gradient gradient;
            if (const Gradient* g = std::get_if<Gradient>(&typed)) gradient = *g;
            else if (const Gradient* fromRole = doc.gradients.find(role)) gradient = *fromRole;
            std::vector<vfx::Json> picked;
            const ui::DocRowResult r = ui::docRowCustom(id.c_str(), options, [&](float width) {
                ui::DocRowResult out;
                ImGui::SetNextItemWidth(width);
                const std::string preview = !role.empty() ? "Role: " + role : std::string("Custom");
                if (ImGui::BeginCombo("##source", preview.c_str())) {
                    for (const auto& entry : doc.gradients) {
                        if (ImGui::Selectable(("Role: " + entry.id).c_str(), entry.id == role)) {
                            out.phase = ui::EditPhase::Applied;
                            out.kind = ui::DocRowResult::Kind::Set;
                            picked = {vfx::Json(entry.id)};
                        }
                    }
                    if (ImGui::Selectable("Custom", role.empty())) {
                        out.phase = ui::EditPhase::Applied;
                        out.kind = ui::DocRowResult::Kind::Set;
                        picked = {json(vfx::gradientValue(gradient))};
                    }
                    ImGui::Separator();
                    vfxedit::VfxLibrary& lib = vfxedit::VfxLibrary::get();
                    for (const vfxedit::VfxLibraryEntry& entry : lib.entries(vfxedit::VfxLibraryKind::Gradient)) {
                        Gradient element;
                        if (!vfxedit::VfxLibrary::gradient(entry, element)) continue;
                        if (ImGui::Selectable((entry.name() + "##" + entry.id).c_str())) {
                            out.phase = ui::EditPhase::Applied;
                            out.kind = ui::DocRowResult::Kind::Set;
                            picked = {json(vfx::gradientValue(element))};
                        }
                    }
                    ImGui::EndCombo();
                }
                if (role.empty()) {
                    ui::GradientFieldOptions gradientOptions;
                    gradientOptions.label = row.label.c_str();
                    gradientOptions.mixed = row.mixed;
                    ImGui::SetNextItemWidth(width);
                    const ui::EditPhase phase = ui::gradientField("##gradient", gradient, gradientOptions);
                    if (phase == ui::EditPhase::Begin) {
                        ui::beginFieldEdit(nullptr, row.label.c_str());
                        out.phase = phase;
                    } else if (phase != ui::EditPhase::None && out.phase == ui::EditPhase::None) {
                        out.phase = phase;
                        out.kind = ui::DocRowResult::Kind::Set;
                        picked = {json(vfx::gradientValue(gradient))};
                    }
                }
                return out;
            });
            UIProbe::item(probe);
            finish(r, picked);
            return;
        }
    }
}

void VisualEffectDesignerWindow::drawParticlesSection(const std::string& layerId) {
    const vfx::Layer* layer = document->doc().layers.find(layerId);
    if (!layer) return;
    ImGui::SeparatorText("Emitter");
    if (!layer->effect.empty()) ImGui::TextDisabled("%s", layer->effect.c_str());
    else if (layer->inlineEmitter.is_object()) ImGui::TextDisabled("Inline emitter (saved in this effect)");
    else ImGui::TextColored(Theme::Colors::WarningText, "No emitter");
    if (ImGui::Button(ICON_FA_FIRE " Open in Particle Effect")) {
        std::string error;
        if (!openInParticleEffect(layerId, &error)) statusMessage = error;
    }
    UIProbe::item("vfx_designer.open_particles");
    ImGui::SetItemTooltip("Its modules are edited in the Particle Effect window; an inline emitter's edits are undo steps of this effect");
}

void VisualEffectDesignerWindow::drawDocumentProperties() {
    const vfx::VfxDocument& doc = document->doc();
    // ---- the effect
    if (ImGui::CollapsingHeader("Effect###vfx_doc_effect", ImGuiTreeNodeFlags_DefaultOpen)) {
        ui::DocRowOptions options;
        options.label = "Duration";
        options.uiMin = 0.1;
        options.uiMax = 10.0;
        options.hardMin = 0.05;
        options.hardMax = 600.0;
        options.unit = "s";
        options.decimals = 3;
        options.canReset = false;
        options.canExpose = false;
        options.tooltip = "The clip's length; bars past it are pulled inside, in the same undo step";
        const ui::DocRowResult duration = ui::docRowNumber("##vfx_doc_duration", doc.duration, options);
        UIProbe::item("vfx_designer.properties.row.duration");
        if (duration.phase == ui::EditPhase::Begin) {
            propertyStart = std::make_unique<vfx::VfxDocument>(doc);
            propertyKey = "properties." + std::to_string(++propertySerial);
        } else if (duration.phase == ui::EditPhase::Cancelled) {
            if (propertyStart) commit(*propertyStart, "Set Visual Effect Duration", propertyKey);
            propertyStart.reset();
        } else if (duration.phase != ui::EditPhase::None && duration.kind != ui::DocRowResult::Kind::None) {
            const double from = propertyStart ? propertyStart->duration : doc.duration;
            const double value = duration.kind == ui::DocRowResult::Kind::Shift ? ui::shiftEach(from, duration.delta, options) : duration.value;
            vfx::VfxDocument next = propertyStart ? *propertyStart : doc;
            if (vfxedit::clampToDuration(next, (float)value)) {
                commit(next, "Set Visual Effect Duration", duration.phase == ui::EditPhase::Applied ? std::string() : propertyKey);
            }
            if (duration.phase == ui::EditPhase::Committed || duration.phase == ui::EditPhase::Applied) propertyStart.reset();
        }
        bool loop = document->doc().loop;
        if (ImGui::Checkbox("Loop##vfx_doc_loop", &loop)) {
            vfx::VfxDocument next = document->doc();
            next.loop = loop;
            commit(next, loop ? "Turn On Visual Effect Loop" : "Turn Off Visual Effect Loop");
        }
        UIProbe::item("vfx_designer.properties.row.loop");
        int seed = (int)document->doc().seed;
        ImGui::SetNextItemWidth(Theme::dpi(120.0f));
        if (ImGui::InputInt("Seed##vfx_doc_seed", &seed, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue) && seed >= 0) {
            vfx::VfxDocument next = document->doc();
            next.seed = (uint32_t)seed;
            commit(next, "Set Visual Effect Seed");
        }
        ImGui::SetItemTooltip("Every layer's random values come from it (Reroll changes the preview's seed only)");
    }

    // the edits below are made while the document's maps are walked: each is committed after
    // the walk (one per frame is all a person makes)
    std::optional<vfx::VfxDocument> pending;
    std::string pendingStep, pendingKey;
    std::optional<timelinebars::Edit> pendingEdit;
    auto edit = [&](const std::string& step, const std::string& key) -> vfx::VfxDocument& {
        if (!pending) pending = document->doc();
        pendingStep = step;
        pendingKey = key;
        return *pending;
    };

    // ---- markers (R3, R66)
    if (ImGui::CollapsingHeader("Markers###vfx_doc_markers", ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const auto& marker : document->doc().markers) {
            ImGui::PushID(marker.id.c_str());
            char name[64];
            std::snprintf(name, sizeof(name), "%s", marker.id.c_str());
            ImGui::SetNextItemWidth(Theme::dpi(110.0f));
            if (ImGui::InputText("##name", name, sizeof(name), ImGuiInputTextFlags_EnterReturnsTrue) && name[0] && marker.id != name) {
                timelinebars::Edit rename;
                rename.phase = ui::EditPhase::Applied;
                rename.kind = timelinebars::EditKind::RenameMarker;
                rename.label = "Rename Marker";
                timelinebars::Marker renamed;
                renamed.id = marker.id;
                renamed.name = name;
                rename.markers = {renamed};
                pendingEdit = rename;
            }
            ImGui::SameLine();
            float time = marker.value.time;
            ImGui::SetNextItemWidth(Theme::dpi(90.0f));
            if (ImGui::DragFloat("##time", &time, 0.005f, 0.0f, document->doc().duration, "%.3f s")) {
                vfxedit::setMarkerTime(edit("Move Marker " + marker.id, "marker." + marker.id), marker.id, time);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(ICON_FA_TRASH_CAN)) {
                timelinebars::Edit remove;
                remove.phase = ui::EditPhase::Applied;
                remove.kind = timelinebars::EditKind::DeleteMarkers;
                remove.label = "Delete Marker";
                remove.ids = {marker.id};
                pendingEdit = remove;
            }
            ImGui::PopID();
        }
        if (ImGui::SmallButton(ICON_FA_PLUS " Add Marker")) runCommand("vfxDesigner.addMarker");
    }

    // ---- gradient roles (R6)
    if (ImGui::CollapsingHeader("Gradient Roles###vfx_doc_roles", ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const auto& role : document->doc().gradients) {
            ImGui::PushID(role.id.c_str());
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(role.id.c_str());
            ImGui::SameLine(Theme::dpi(90.0f));
            Gradient gradient = role.value;
            ui::GradientFieldOptions options;
            options.label = role.id.c_str();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - Theme::dpi(28.0f));
            const ui::EditPhase phase = ui::gradientField("##ramp", gradient, options);
            if (phase == ui::EditPhase::Begin) {
                ui::beginFieldEdit(nullptr, role.id.c_str());
                propertyKey = "properties." + std::to_string(++propertySerial);
            } else if (phase != ui::EditPhase::None) {
                edit("Change Gradient " + role.id, phase == ui::EditPhase::Applied ? std::string() : propertyKey).gradients.set(role.id, gradient);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(ICON_FA_TRASH_CAN)) edit("Delete Gradient Role " + role.id, std::string()).gradients.erase(role.id);
            ImGui::PopID();
        }
        if (ImGui::SmallButton(ICON_FA_PLUS " Add Role")) {
            std::string id = "role";
            for (int n = 2; document->doc().gradients.contains(id); n++) id = "role" + std::to_string(n);
            Gradient first;
            if (!document->doc().gradients.empty()) first = document->doc().gradients.entries().front().value;
            edit("Add Gradient Role " + id, std::string()).gradients.set(id, first);
        }
    }

    // ---- exposed parameters (R8)
    if (ImGui::CollapsingHeader("Exposed Parameters###vfx_doc_exposed")) {
        for (const auto& entry : document->doc().exposed) {
            ImGui::PushID(entry.id.c_str());
            const vfx::Exposed& exposed = entry.value;
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s (%s)", entry.id.c_str(), exposed.unknownType.empty() ? vfx::exposedTypeKey(exposed.type) : exposed.unknownType.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(ICON_FA_TRASH_CAN)) edit("Remove Exposed Parameter " + entry.id, std::string()).exposed.erase(entry.id);
            if (exposed.type == vfx::ExposedType::Float && exposed.unknownType.empty()) {
                float range[3] = {exposed.defaultFloat, exposed.min, exposed.max};
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##range", range, 0.01f, 0.0f, 0.0f, "%.3f")) {
                    vfx::VfxDocument& next = edit("Change Exposed " + entry.id, "exposed." + entry.id);
                    if (vfx::Exposed* edited = next.exposed.find(entry.id)) {
                        edited->min = std::min(range[1], range[2]);
                        edited->max = std::max(range[1], range[2]);
                        edited->defaultFloat = std::clamp(range[0], edited->min, edited->max);
                    }
                }
                ImGui::SetItemTooltip("Default, minimum, maximum");
            }
            // its targets: fields flagged Exposable
            for (size_t t = 0; t < exposed.targets.size(); t++) {
                const vfx::ExposedTarget& target = exposed.targets[t];
                ImGui::PushID((int)t);
                ImGui::BulletText("%s.%s%s", target.layer.c_str(), target.field.c_str(), target.mode == vfx::TargetMode::Scale ? " (scale)" : "");
                ImGui::SameLine();
                if (ImGui::SmallButton(ICON_FA_XMARK)) {
                    if (vfx::Exposed* edited = edit("Remove Exposed Target", std::string()).exposed.find(entry.id)) {
                        if (t < edited->targets.size()) edited->targets.erase(edited->targets.begin() + (std::ptrdiff_t)t);
                    }
                }
                ImGui::PopID();
            }
            if (exposed.type != vfx::ExposedType::Gradient && ImGui::BeginCombo("##add_target", "Add Target...")) {
                for (const auto& layer : document->doc().layers) {
                    if (!layer.value.known()) continue;
                    for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.value.type)) {
                        if (!field.has(vfx::FieldFlag_Exposable)) continue;
                        const bool fits = exposed.type == vfx::ExposedType::Color ? field.type == vfx::FieldType::Color
                                                                                    : (field.type == vfx::FieldType::Number || field.type == vfx::FieldType::Int);
                        if (!fits || !ImGui::Selectable((layer.value.name + " / " + field.label + "##" + layer.id + field.key).c_str())) continue;
                        vfx::ExposedTarget added;
                        added.layer = layer.id;
                        added.field = field.key;
                        if (vfx::Exposed* edited = edit("Add Exposed Target", std::string()).exposed.find(entry.id)) edited->targets.push_back(added);
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
        static const char* const types[] = {"Float", "Color", "Gradient"};
        if (ImGui::BeginCombo("##vfx_add_exposed", ICON_FA_PLUS " Add Parameter")) {
            for (int i = 0; i < 3; i++) {
                if (!ImGui::Selectable(types[i])) continue;
                std::string id = "param";
                for (int n = 2; document->doc().exposed.contains(id); n++) id = "param" + std::to_string(n);
                vfx::Exposed added;
                added.type = (vfx::ExposedType)i;
                if (added.type == vfx::ExposedType::Float) {
                    added.defaultFloat = 1.0f;
                    added.min = 0.0f;
                    added.max = 2.0f;
                }
                if (added.type == vfx::ExposedType::Gradient && !document->doc().gradients.empty()) added.role = document->doc().gradients.entries().front().id;
                edit("Add Exposed Parameter " + id, std::string()).exposed.set(id, added);
            }
            ImGui::EndCombo();
        }
    }

    // ---- paths: a click shows a path's rows
    if (ImGui::CollapsingHeader("Paths###vfx_doc_paths", ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const auto& path : document->doc().paths) {
            if (ImGui::Selectable((path.id + "##vfx_path").c_str(), false)) selection.selectPath(path.id);
            UIProbe::item("vfx_designer.properties.path." + path.id);
        }
        if (document->doc().paths.empty()) ImGui::TextDisabled("No path yet: Draw Path in the viewport, or pick a template.");
    }

    if (pending) commit(*pending, pendingStep, pendingKey);
    else if (pendingEdit) handleTimelineEdit(*pendingEdit);
}

void VisualEffectDesignerWindow::drawPathProperties() {
    const vfx::VfxDocument& doc = document->doc();
    const vfx::Path* path = doc.paths.find(selection.path);
    if (!path) return;
    const std::string id = selection.path;
    if (ImGui::SmallButton(ICON_FA_CHEVRON_LEFT " Effect")) {
        selection.clear();
        return;
    }
    ImGui::SameLine();
    ImGui::Text("Path %s", id.c_str());
    // R73: templates are one click
    ImGui::TextDisabled("Template:");
    for (const vfx::PathTemplateDesc& desc : vfx::pathTemplates()) {
        ImGui::SameLine();
        if (vfxDesignerTemplateButton(desc.label, path->templateKey == desc.key)) {
            const nlohmann::ordered_json ops = nlohmann::ordered_json::array({{{"op", "set_path"}, {"id", id}, {"template", desc.key}}});
            std::string error;
            if (!runOps(ops, std::string("Set Path ") + id + " to " + desc.label, &error)) statusMessage = error;
            return;
        }
    }
    if (const vfx::PathTemplateDesc* desc = path->isTemplate() ? vfx::findPathTemplate(path->templateKey) : nullptr) {
        for (const vfx::PathParamDesc& param : desc->params) {
            float value = vfx::pathParam(*path, param.key);
            ImGui::SetNextItemWidth(-Theme::dpi(110.0f));
            const float speed = std::max(0.001f, (param.maxValue - param.minValue) / 200.0f);
            if (ImGui::DragFloat(param.label, &value, speed, param.minValue, param.maxValue, param.whole ? "%.0f" : "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
                vfx::VfxDocument next = doc;
                vfx::setPathParam(*next.paths.find(id), param.key, value);
                commit(next, std::string("Change Path ") + param.label, "path." + id + "." + param.key);
                return;
            }
        }
    } else {
        ImGui::TextDisabled("%zu knots", path->spline.knotCount());
        bool closed = path->spline.closed();
        if (ImGui::Checkbox("Closed##vfx_path_closed", &closed)) {
            vfx::VfxDocument next = doc;
            next.paths.find(id)->spline.setClosed(closed);
            commit(next, closed ? "Close Path " + id : "Open Path " + id);
            return;
        }
    }
    // R73: the layers it drives, and attach one
    ImGui::SeparatorText("Drives");
    std::vector<std::string> driven;
    for (const auto& layer : doc.layers) {
        const bool onPath = (layer.value.hasPlacement && layer.value.placement.path == id) || vfx::tokenOf(layer.value, "path") == id;
        if (onPath) driven.push_back(layer.id);
    }
    if (driven.empty()) ImGui::TextDisabled("No layer follows it.");
    for (const std::string& layerId : driven) {
        if (ImGui::Selectable((doc.layers.find(layerId)->name + "##vfx_driven_" + layerId).c_str())) {
            selection.selectLayer(layerId);
            return;
        }
    }
    if (ImGui::BeginCombo("##vfx_attach_layer", "Attach a layer...")) {
        for (const auto& layer : doc.layers) {
            if (!layer.value.known() || !vfx::layerTakesPlacement(layer.value.type)) continue;
            if (std::find(driven.begin(), driven.end(), layer.id) != driven.end()) continue;
            if (!ImGui::Selectable((layer.value.name + "##vfx_attach_" + layer.id).c_str())) continue;
            vfx::VfxDocument next = doc;
            // a Particles layer's path feeds its Path shape; the others ride it
            if (layer.value.type == vfx::LayerType::Particles) vfx::setValue(*next.layers.find(layer.id), "path", vfx::tokenValue(id));
            else vfxedit::setLayerValue(next, layer.id, "path", vfx::tokenValue(id));
            commit(next, "Attach " + layer.value.name + " to Path " + id);
            break;
        }
        ImGui::EndCombo();
    }
}
