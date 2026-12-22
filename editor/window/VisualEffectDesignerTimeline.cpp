// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Visual Effect Designer's Timeline (docs/specs/VFX-visual-effects.md R64-R67, AC37): the
// TimelineBars widget on a model built each frame from the document, its edits applied through the
// typed ops with one undo step per gesture, the markers lane, the Duration field and the transport
// on the stage's clock.

#include "VisualEffectDesignerWindow.h"

#include "Theme.h"
#include "external/IconsFontAwesome6.h"
#include "util/UIProbe.h"
#include "vfx/VfxOps.h"
#include "vfx/VfxPreviewStage.h"
#include "vfx/VfxTiming.h"
#include "vfx/VisualEffectDocument.h"
#include "vfx/designer/VfxDesignerModel.h"

#include "vfx/VfxDocumentOps.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace jasperengine;
using namespace jasperengine::editor;

const vfxedit::VfxTiming& VisualEffectDesignerWindow::timing() const {
    if (!timingCache || timingDocument != document.get() || (document && timingRev != document->rev())) {
        timingCache = std::make_shared<vfxedit::VfxTiming>(document ? vfxedit::VfxTimingTable::compute(document->doc()) : vfxedit::VfxTiming());
        timingDocument = document.get();
        timingRev = document ? document->rev() : 0;
    }
    return *timingCache;
}

timelinebars::Model VisualEffectDesignerWindow::timelineModel() const {
    if (!document) return timelinebars::Model();
    const vfx::VfxDocument& doc = document->doc();
    vfxedit::VfxTimelineState state;
    state.selected = selection.layers;
    state.playhead = (float)getTime();
    state.fps = (float)vfxedit::VfxPreviewStage::STEP_FPS;
    if (stage) {
        for (const auto& entry : doc.layers) {
            if (stage->isLayerHidden(entry.id)) state.hidden.push_back(entry.id);
        }
        state.solo = stage->getSoloLayer();
    }
    timelinebars::Model model = vfxedit::vfxTimelineModel(doc, timing(), state);
    if (stage && stage->hasLoopRange()) {
        model.loop = true;
        model.loopStart = (float)stage->getLoopStart();
        model.loopEnd = (float)stage->getLoopEnd();
    }
    return model;
}

void VisualEffectDesignerWindow::handleTimelineEdit(const timelinebars::Edit& edit) {
    if (!document) return;
    const std::string step = edit.label.empty() ? std::string("Edit Visual Effect Timeline") : edit.label;
    if (edit.phase == ui::EditPhase::None) return;
    if (edit.phase == ui::EditPhase::Begin) {
        timelineStart = std::make_unique<vfx::VfxDocument>(document->doc());
        return;
    }
    if (edit.phase == ui::EditPhase::Cancelled) {
        // Esc: the document as the gesture found it, merged into the gesture's step, which then
        // changes nothing and goes
        if (timelineStart) commit(*timelineStart, step, edit.mergeKey());
        timelineStart.reset();
        return;
    }
    // the bars as shown before this edit: a duration is written only when the edit changes it
    const timelinebars::Model shown = timelineModel();
    vfx::VfxDocument next = document->doc();
    std::string error;
    if (!vfxedit::vfxApplyTimelineEdit(next, edit, shown, &error)) {
        statusMessage = error;
        return;
    }
    const bool gesture = edit.phase == ui::EditPhase::Changing || edit.phase == ui::EditPhase::Committed;
    commit(next, step, gesture ? edit.mergeKey() : std::string());
    if (edit.phase == ui::EditPhase::Committed) timelineStart.reset();
}

void VisualEffectDesignerWindow::flushGesture(std::vector<timelinebars::Edit>& edits) {
    for (const timelinebars::Edit& edit : edits) handleTimelineEdit(edit);
    edits.clear();
}

void VisualEffectDesignerWindow::drawTimeline(float width, float height) {
    ImGui::BeginChild("##vfx_timeline", ImVec2(width, height), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (ImGui::SmallButton(timelineCollapsed ? ICON_FA_CHEVRON_UP "##vfx_timeline_fold" : ICON_FA_CHEVRON_DOWN "##vfx_timeline_fold")) {
        timelineCollapsed = !timelineCollapsed;
        savePrefs();
    }
    ImGui::SetItemTooltip("%s", timelineCollapsed ? "Show the Timeline" : "Fold the Timeline to its transport");
    ImGui::SameLine();
    drawTransport();
    if (!timelineCollapsed && document) {
        // (a read-only effect still scrubs: its commits are refused and say why)
        timelinebars::Model model = timelineModel();
        const ui::TimelineBarsResult result = timeline.draw("##vfx_timeline_bars", model, ImVec2(0.0f, 0.0f));
        if (result.playheadChanged && stage) stage->seek(model.playhead);
        // a scrub holds the clock where the pointer is
        if (result.scrubbing && stage && stage->isPlaying()) stage->pause();
        for (const timelinebars::Edit& edit : result.edits) handleTimelineEdit(edit);
        if (result.selectionChanged) {
            const std::string primary = selection.primaryLayer();
            std::vector<std::string> picked = timelinebars::selectedRows(model);
            // the primary layer stays primary while it stays selected
            selection.clear();
            for (const std::string& id : picked) {
                if (id != primary) selection.selectLayer(id, true);
            }
            if (std::find(picked.begin(), picked.end(), primary) != picked.end()) selection.selectLayer(primary, true);
        }
        if (!result.eyeToggled.empty() && stage) {
            const timelinebars::Row* row = model.findRow(result.eyeToggled);
            stage->setLayerHidden(result.eyeToggled, row ? !row->visible : !stage->isLayerHidden(result.eyeToggled));
        }
        if (!result.soloToggled.empty() && stage) stage->setSoloLayer(stage->getSoloLayer() == result.soloToggled ? std::string() : result.soloToggled);
        if (!result.contextRow.empty()) {
            menuRow = result.contextRow;
            if (!selection.hasLayer(menuRow)) selection.selectLayer(menuRow);
            ImGui::OpenPopup("##vfx_row_menu");
        }
        drawRowMenu();
    }
    ImGui::EndChild();
}

void VisualEffectDesignerWindow::drawRowMenu() {
    if (!ImGui::BeginPopup("##vfx_row_menu")) return;
    const bool editable = document && document->editable();
    std::string error;
    if (ImGui::MenuItem("Duplicate", nullptr, false, editable) && !duplicateSelection(&error)) statusMessage = error;
    if (ImGui::MenuItem("Delete", nullptr, false, editable) && !deleteSelection(&error)) statusMessage = error;
    ImGui::Separator();
    if (ImGui::MenuItem("Copy")) copySelection();
    if (ImGui::MenuItem("Paste", nullptr, false, editable) && !paste(&error)) statusMessage = error;
    ImGui::Separator();
    if (stage && ImGui::MenuItem("Solo", nullptr, stage->getSoloLayer() == menuRow)) setSolo(stage->getSoloLayer() == menuRow ? std::string() : menuRow);
    if (document) {
        const vfx::Layer* layer = document->doc().layers.find(menuRow);
        if (layer && layer->type == vfx::LayerType::Particles && ImGui::MenuItem("Open in Particle Effect") && !openInParticleEffect(menuRow, &error))
            statusMessage = error;
    }
    ImGui::EndPopup();
}

void VisualEffectDesignerWindow::drawTransport() {
    if (!stage || !document) return;
    const vfx::VfxDocument& doc = document->doc();
    if (ImGui::Button(ICON_FA_BACKWARD_FAST "##vfx_home")) runCommand("vfxDesigner.home");
    ImGui::SetItemTooltip("Go to the start (Home)");
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_BACKWARD_STEP "##vfx_step_back")) runCommand("vfxDesigner.stepBack");
    ImGui::SetItemTooltip("One frame back (,)");
    UIProbe::item("vfx_designer.step_back");
    ImGui::SameLine();
    if (ImGui::Button(stage->isPlaying() ? ICON_FA_PAUSE "##vfx_play" : ICON_FA_PLAY "##vfx_play")) runCommand("vfxDesigner.playPause");
    ImGui::SetItemTooltip("Play or pause (Space)");
    UIProbe::item("vfx_designer.play");
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_FORWARD_STEP "##vfx_step_forward")) runCommand("vfxDesigner.stepForward");
    ImGui::SetItemTooltip("One frame on (.)");
    UIProbe::item("vfx_designer.step_forward");
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_FORWARD_FAST "##vfx_end")) runCommand("vfxDesigner.end");
    ImGui::SetItemTooltip("Go to the end (End)");
    ImGui::SameLine();
    bool loop = stage->getLoop();
    if (ImGui::Checkbox(ICON_FA_REPEAT "##vfx_loop", &loop)) stage->setLoop(loop);
    ImGui::SetItemTooltip("Play again from the start (the preview only; the effect's own Loop is a document field)");
    ImGui::SameLine();
    static const float speeds[] = {0.1f, 0.25f, 0.5f, 1.0f, 1.5f, 2.0f};
    char speedLabel[16];
    std::snprintf(speedLabel, sizeof(speedLabel), "%gx", stage->getSpeed());
    ImGui::SetNextItemWidth(Theme::dpi(64.0f));
    if (ImGui::BeginCombo("##vfx_speed", speedLabel)) {
        for (float speed : speeds) {
            char label[16];
            std::snprintf(label, sizeof(label), "%gx", speed);
            if (ImGui::Selectable(label, stage->getSpeed() == speed)) stage->setSpeed(speed);
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Speed");
    ImGui::SameLine();
    bool range = stage->hasLoopRange();
    if (ImGui::Checkbox("Range##vfx_loop_range", &range)) {
        if (range) {
            // the primary layer's bar, else the whole clip
            const vfx::Layer* layer = doc.layers.find(selection.primaryLayer());
            const double start = layer ? vfx::resolveStart(doc, *layer) : 0.0;
            const double end = layer ? vfx::layerEnd(doc, *layer) : doc.duration;
            stage->setLoopRange(start, std::max(end, start + 1.0 / vfxedit::VfxPreviewStage::STEP_FPS));
        } else {
            stage->setLoopRange(0.0, 0.0);
        }
    }
    ImGui::SetItemTooltip("Loop over a range of the clip (the selected layer's bar)");
    if (stage->hasLoopRange()) {
        ImGui::SameLine();
        float from = (float)stage->getLoopStart(), to = (float)stage->getLoopEnd();
        ImGui::SetNextItemWidth(Theme::dpi(120.0f));
        if (ImGui::DragFloatRange2("##vfx_range", &from, &to, 0.01f, 0.0f, doc.duration, "%.2f", "%.2f s", ImGuiSliderFlags_AlwaysClamp)) {
            stage->setLoopRange(from, std::max(to, from + 0.01f));
        }
    }
    ImGui::SameLine();
    double time = getTime();
    ImGui::SetNextItemWidth(Theme::dpi(80.0f));
    if (ImGui::InputDouble("##vfx_time", &time, 0.0, 0.0, "%.3f s", ImGuiInputTextFlags_EnterReturnsTrue)) setTime(std::clamp(time, 0.0, (double)doc.duration));
    ImGui::SetItemTooltip("The playhead, in seconds");
    UIProbe::item("vfx_designer.time");
    ImGui::SameLine();
    ImGui::TextDisabled("Duration");
    ImGui::SameLine();
    if (!durationActive) durationValue = doc.duration;
    ImGui::SetNextItemWidth(Theme::dpi(80.0f));
    ImGui::BeginDisabled(!document->editable());
    const bool changed = ImGui::DragFloat("##vfx_duration", &durationValue, 0.01f, 0.05f, 600.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemActivated()) durationDrag++;
    durationActive = ImGui::IsItemActive();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("The clip's length; bars past it are pulled inside, in the same undo step");
    UIProbe::item("vfx_designer.duration");
    if (changed && durationValue != doc.duration) {
        vfx::VfxDocument next = doc;
        if (vfxedit::clampToDuration(next, durationValue)) commit(next, "Set Visual Effect Duration", "duration." + std::to_string(durationDrag));
    }
}

// ---------------------------------------------------------------- the scripted gestures

bool VisualEffectDesignerWindow::dragBar(const std::string& ref, const std::string& edge, float by, bool cancel, bool detach, std::string* error) {
    const std::string id = layerId(ref);
    if (id.empty()) {
        if (error) *error = "There is no layer \"" + ref + "\" in the open effect.";
        return false;
    }
    if (!document->editable()) {
        if (error) *error = "The effect is read-only: " + document->readOnlyReason();
        return false;
    }
    timelinebars::Model model = timelineModel();
    const timelinebars::Row* row = model.findRow(id);
    if (!row) {
        if (error) *error = "The layer \"" + ref + "\" has no bar.";
        return false;
    }
    timelinebars::Gesture gesture;
    const uint32_t gestureId = scriptGesture++;
    float anchor = row->bar.start;
    if (edge == "body" || edge.empty()) {
        gesture.beginMove(model, id, anchor, gestureId);
    } else if (edge == "start") {
        gesture.beginRetime(model, id, timelinebars::Edge::Start, anchor, gestureId);
    } else if (edge == "end") {
        anchor = row->bar.start + row->bar.duration;
        gesture.beginRetime(model, id, timelinebars::Edge::End, anchor, gestureId);
    } else {
        if (error) *error = "edge is body, start or end.";
        return false;
    }
    timelinebars::View view;
    view.x1 = 1000.0f;
    timelinebars::Modifiers modifiers;
    modifiers.noSnap = true;
    modifiers.detach = detach;
    std::vector<timelinebars::Edit> edits;
    // three moves, as a pointer makes them: the commits merge into the gesture's one step
    for (int i = 1; i <= 3; i++) {
        gesture.update(model, view, anchor + by * (float)i / 3.0f, modifiers, edits);
        flushGesture(edits);
    }
    if (cancel) gesture.cancel(model, edits);
    else gesture.commit(model, edits);
    flushGesture(edits);
    return true;
}

bool VisualEffectDesignerWindow::dragMarker(const std::string& marker, float by, bool cancel, std::string* error) {
    if (!document || !document->doc().markers.contains(marker)) {
        if (error) *error = "There is no marker \"" + marker + "\" in the open effect.";
        return false;
    }
    timelinebars::Model model = timelineModel();
    const timelinebars::Marker* shown = model.findMarker(marker);
    if (!shown) return false;
    timelinebars::Gesture gesture;
    const float anchor = shown->time;
    gesture.beginMarker(model, marker, anchor, scriptGesture++);
    timelinebars::View view;
    view.x1 = 1000.0f;
    timelinebars::Modifiers modifiers;
    modifiers.noSnap = true;
    std::vector<timelinebars::Edit> edits;
    for (int i = 1; i <= 3; i++) {
        gesture.update(model, view, anchor + by * (float)i / 3.0f, modifiers, edits);
        flushGesture(edits);
    }
    if (cancel) gesture.cancel(model, edits);
    else gesture.commit(model, edits);
    flushGesture(edits);
    return true;
}

bool VisualEffectDesignerWindow::reorderLayers(const std::vector<std::string>& refsFrontFirst, std::string* error) {
    if (!document) {
        if (error) *error = "No Visual Effect is open.";
        return false;
    }
    std::vector<std::string> ids;
    for (const std::string& ref : refsFrontFirst) {
        const std::string id = layerId(ref);
        if (id.empty()) {
            if (error) *error = "There is no layer \"" + ref + "\" in the open effect.";
            return false;
        }
        ids.push_back(id);
    }
    // the layers not named keep their order after the named ones
    timelinebars::Model model = timelineModel();
    timelinebars::applyOrder(model, ids);
    timelinebars::Edit edit;
    edit.phase = ui::EditPhase::Applied;
    edit.kind = timelinebars::EditKind::Order;
    edit.label = "Reorder Layers";
    edit.order = timelinebars::rowOrder(model);
    handleTimelineEdit(edit);
    return true;
}

bool VisualEffectDesignerWindow::setDuration(float seconds, std::string* error) {
    if (!document || !(seconds > 0.0f)) {
        if (error) *error = document ? "duration is a number of seconds above 0." : "No Visual Effect is open.";
        return false;
    }
    vfx::VfxDocument next = document->doc();
    if (!vfxedit::clampToDuration(next, seconds)) return true;
    return commit(next, "Set Visual Effect Duration", std::string(), error);
}
