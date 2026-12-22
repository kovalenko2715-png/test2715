// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TimelineBars.h"

#include "Theme.h"
#include "external/IconsFontAwesome6.h"
#include "util/UIProbe.h"
#include "widget/CanvasNavigation.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::ui {

namespace {

    constexpr ImU32 kTbwPlayhead = IM_COL32(240, 80, 70, 255);
    constexpr ImU32 kTbwLoop = IM_COL32(90, 160, 240, 200);
    constexpr ImU32 kTbwDefaultBar = IM_COL32(80, 150, 230, 255);

    ImU32 tbwAlpha(ImU32 color, float alpha) {
        const ImU32 a = (ImU32)std::clamp((int)(((color >> IM_COL32_A_SHIFT) & 0xFF) * alpha), 0, 255);
        return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
    }

    // the time label of a ruler tick
    void tbwTimeLabel(char* out, size_t size, float t, float major) {
        const int decimals = major >= 1.0f ? 0 : (major >= 0.1f ? 1 : 2);
        std::snprintf(out, size, "%.*fs", decimals, std::fabs(t) < 1e-6f ? 0.0f : t);
    }

    std::vector<bool> tbwSelection(const timelinebars::Model& model) {
        std::vector<bool> out;
        for (const timelinebars::Row& r : model.rows) out.push_back(r.selected);
        return out;
    }

}

void TimelineBars::setView(float t0, float scale) {
    view.t0 = t0;
    view.scale = std::clamp(scale, timelinebars::kMinScale, timelinebars::kMaxScale);
    framed = true;
}

bool TimelineBars::busy() const {
    return drag != Drag::None || renameTarget != RenameTarget::None;
}

bool TimelineBars::canRun(Command command, const timelinebars::Model& model) const {
    if (busy()) return false;
    switch (command) {
        case Command::DeleteSelection:
            return !markerSelection.empty() || std::any_of(model.rows.begin(), model.rows.end(), [](const timelinebars::Row& r) { return r.selected; });
        case Command::SelectAll:
            return !model.rows.empty();
        case Command::StepBack:
        case Command::Home:
            return model.playhead > 0.0f;
        case Command::StepForward:
        case Command::End:
            return model.playhead < model.duration;
        case Command::ZoomToFit:
        case Command::AddMarker:
            return true;
    }
    return false;
}

void TimelineBars::deleteMarker(timelinebars::Model& model, const std::string& id, TimelineBarsResult& result) {
    timelinebars::Edit edit;
    edit.phase = EditPhase::Applied;
    edit.kind = timelinebars::EditKind::DeleteMarkers;
    edit.gesture = nextGesture++;
    edit.label = "Delete Marker";
    edit.ids = {id};
    for (const std::string& row : timelinebars::deleteMarkers(model, edit.ids)) {
        if (const timelinebars::Row* r = model.findRow(row)) edit.bars.push_back(timelinebars::barValue(model, *r));
    }
    if (markerSelection == id) markerSelection.clear();
    result.edits.push_back(std::move(edit));
}

void TimelineBars::runCommand(Command command, timelinebars::Model& model, TimelineBarsResult& result) {
    switch (command) {
        case Command::DeleteSelection: {
            if (!markerSelection.empty() && model.findMarker(markerSelection)) {
                deleteMarker(model, markerSelection, result);
                break;
            }
            timelinebars::Edit edit;
            edit.phase = EditPhase::Applied;
            edit.kind = timelinebars::EditKind::DeleteRows;
            edit.gesture = nextGesture++;
            edit.ids = timelinebars::selectedRows(model);
            edit.label = edit.ids.size() > 1 ? "Delete Rows" : "Delete Row";
            if (!edit.ids.empty()) result.edits.push_back(std::move(edit));
            break;
        }
        case Command::SelectAll:
            timelinebars::selectAll(model);
            break;
        case Command::StepBack:
            model.playhead = timelinebars::stepFrames(model.playhead, -1, model.fps, model.duration);
            break;
        case Command::StepForward:
            model.playhead = timelinebars::stepFrames(model.playhead, 1, model.fps, model.duration);
            break;
        case Command::Home:
            model.playhead = 0.0f;
            break;
        case Command::End:
            model.playhead = model.duration;
            break;
        case Command::ZoomToFit:
            view = timelinebars::zoomToFit(view, model.duration, Theme::dpi(12.0f));
            break;
        case Command::AddMarker: {
            timelinebars::Edit edit;
            edit.phase = EditPhase::Applied;
            edit.kind = timelinebars::EditKind::AddMarker;
            edit.gesture = nextGesture++;
            edit.label = "Add Marker";
            markerSelection = timelinebars::addMarker(model, model.playhead, std::string());
            if (const timelinebars::Marker* m = model.findMarker(markerSelection)) edit.markers.push_back(*m);
            result.edits.push_back(std::move(edit));
            break;
        }
    }
}

void TimelineBars::startRename(RenameTarget target, const std::string& id, const std::string& name, ImVec2 pos, float width) {
    renameTarget = target;
    renameId = id;
    std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", name.c_str());
    renameOpening = true;
    renamePos = pos;
    renameWidth = width;
}

void TimelineBars::finishRename(timelinebars::Model& model, TimelineBarsResult& result) {
    const std::string name = renameBuffer;
    if (!name.empty()) {
        timelinebars::Edit edit;
        edit.phase = EditPhase::Applied;
        edit.gesture = nextGesture++;
        edit.name = name;
        if (renameTarget == RenameTarget::Row) {
            timelinebars::Row* r = model.findRow(renameId);
            if (r && r->name != name) {
                r->name = name;
                edit.kind = timelinebars::EditKind::RenameRow;
                edit.label = "Rename";
                edit.ids = {renameId};
                result.edits.push_back(std::move(edit));
            }
        } else if (renameTarget == RenameTarget::Marker) {
            if (timelinebars::renameMarker(model, renameId, name)) {
                edit.kind = timelinebars::EditKind::RenameMarker;
                edit.label = "Rename Marker";
                edit.markers.push_back(*model.findMarker(renameId));
                result.edits.push_back(std::move(edit));
            }
        }
    }
    renameTarget = RenameTarget::None;
    renameId.clear();
}

void TimelineBars::drawRename(timelinebars::Model& model, TimelineBarsResult& result) {
    if (renameTarget == RenameTarget::None) return;
    if (renameOpening) ImGui::OpenPopup("##tbrename");
    ImGui::SetNextWindowPos(renamePos);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const bool open = ImGui::BeginPopup("##tbrename", ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleVar();
    if (open) {
        if (renameOpening) ImGui::SetKeyboardFocusHere();
        renameOpening = false;
        ImGui::SetNextItemWidth(renameWidth);
        const bool entered = ImGui::InputText("##name", renameBuffer, sizeof(renameBuffer),
                                              ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        if (entered) {
            finishRename(model, result);
            ImGui::CloseCurrentPopup();
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            renameTarget = RenameTarget::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (!renameOpening) {
        // closed by a click elsewhere: the name as typed; by Esc: unchanged
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) renameTarget = RenameTarget::None;
        else finishRename(model, result);
    }
}

void TimelineBars::drawMenus(timelinebars::Model& model, TimelineBarsResult& result) {
    if (ImGui::BeginPopup("##tbmarkermenu")) {
        const timelinebars::Marker* m = model.findMarker(menuMarker);
        if (!m) {
            ImGui::CloseCurrentPopup();
        } else {
            ImGui::TextDisabled("%s  %.3fs", m->name.c_str(), m->time);
            ImGui::Separator();
            if (ImGui::MenuItem("Rename")) {
                const float x = view.toX(m->time);
                startRename(RenameTarget::Marker, m->id, m->name, ImVec2(x, renamePos.y), Theme::dpi(140.0f));
            }
            if (ImGui::MenuItem("Delete")) deleteMarker(model, menuMarker, result);
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##tblanemenu")) {
        if (ImGui::MenuItem("Add Marker Here")) {
            timelinebars::Edit edit;
            edit.phase = EditPhase::Applied;
            edit.kind = timelinebars::EditKind::AddMarker;
            edit.gesture = nextGesture++;
            edit.label = "Add Marker";
            markerSelection = timelinebars::addMarker(model, timelinebars::snapToFrame(menuTime, model.fps), std::string());
            if (const timelinebars::Marker* m = model.findMarker(markerSelection)) edit.markers.push_back(*m);
            result.edits.push_back(std::move(edit));
        }
        ImGui::EndPopup();
    }
}

TimelineBarsResult TimelineBars::draw(const char* id, timelinebars::Model& model, ImVec2 size) {
    TimelineBarsResult result;
    const std::vector<bool> selectionBefore = tbwSelection(model);
    const float playheadBefore = model.playhead;
    ImGui::PushID(id);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (size.x <= 0.0f) size.x = avail.x;
    if (size.y <= 0.0f) size.y = avail.y;
    size.x = std::max(size.x, Theme::dpi(160.0f));
    size.y = std::max(size.y, Theme::dpi(60.0f));
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + size.x, min.y + size.y);

    timelinebars::Layout layout;
    layout.x0 = min.x;
    layout.y0 = min.y;
    layout.x1 = max.x;
    layout.y1 = max.y;
    layout.headerWidth = std::min(Theme::dpi(headerWidth), size.x * 0.5f);
    layout.rulerHeight = ImGui::GetFrameHeight();
    layout.markerHeight = ImGui::GetFontSize() + Theme::dpi(4.0f);
    layout.rowHeight = ImGui::GetFrameHeight() + Theme::dpi(2.0f);
    layout.iconWidth = ImGui::GetFrameHeight();
    const int rowCount = (int)model.rows.size();
    scrollY = std::clamp(scrollY, 0.0f, layout.maxScroll(rowCount));
    layout.scrollY = scrollY;
    view.x0 = layout.trackX0();
    view.x1 = max.x;
    view.majorTickPx = Theme::dpi(70.0f);
    if (!framed) {
        view = timelinebars::zoomToFit(view, model.duration, Theme::dpi(12.0f));
        framed = true;
    }
    const float edgePx = Theme::dpi(5.0f);
    const float markerPx = Theme::dpi(6.0f);
    const float moveThreshold = Theme::dpi(3.0f);

    ImGui::InvisibleButton("##timeline", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    result.hovered = hovered;
    const CanvasNav nav = canvasNavigation(ImGui::GetItemID(), hovered);
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool overTrack = mouse.x >= layout.trackX0();

    // a wheel over the track zooms about the pointer (Shift scrolls the rows), over the header it
    // scrolls the rows; a two-finger drag pans time and rows
    if (hovered && nav.zoomNotches() != 0.0f) {
        if (overTrack && !io.KeyShift) {
            view = timelinebars::zoomAbout(view, mouse.x, std::pow(1.15f, nav.zoomNotches()));
        } else {
            scrollY -= nav.zoomNotches() * layout.rowHeight * 2.0f;
        }
    }
    if (nav.panX != 0.0f) view = timelinebars::pan(view, nav.panX);
    if (nav.panY != 0.0f) scrollY -= nav.panY;
    if (nav.frame) view = timelinebars::zoomToFit(view, model.duration, Theme::dpi(12.0f));
    view = timelinebars::clampView(view, model.duration);
    scrollY = std::clamp(scrollY, 0.0f, layout.maxScroll(rowCount));
    layout.scrollY = scrollY;

    const timelinebars::Hit hit = timelinebars::hitTest(model, view, layout, mouse.x, mouse.y, edgePx, markerPx);
    timelinebars::Modifiers modifiers;
    modifiers.noSnap = io.KeyCtrl;
    modifiers.detach = io.KeyAlt;

    // ---- presses ----
    if (hovered && drag == Drag::None && renameTarget == RenameTarget::None) {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            if (hit.part == timelinebars::Part::Name && hit.row >= 0) {
                const timelinebars::Row& r = model.rows[(size_t)hit.row];
                const float x = layout.x0 + 2.0f * layout.iconWidth;
                startRename(RenameTarget::Row, r.id, r.name, ImVec2(x, layout.rowTop(hit.row)), layout.trackX0() - x);
            } else if (hit.part == timelinebars::Part::Marker && hit.marker >= 0) {
                const timelinebars::Marker& m = model.markers[(size_t)hit.marker];
                startRename(RenameTarget::Marker, m.id, m.name, ImVec2(view.toX(m.time), layout.y0 + layout.rulerHeight), Theme::dpi(140.0f));
            }
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            dragStart = mouse;
            dragMoved = false;
            clickRow = -1;
            const bool shift = io.KeyShift;
            const bool ctrl = io.KeyCtrl;
            switch (hit.part) {
                case timelinebars::Part::Ruler:
                case timelinebars::Part::MarkerLane:
                    drag = Drag::Scrub;
                    markerSelection.clear();
                    break;
                case timelinebars::Part::Marker: {
                    const timelinebars::Marker& m = model.markers[(size_t)hit.marker];
                    markerSelection = m.id;
                    gesture.beginMarker(model, m.id, view.toTime(mouse.x), nextGesture++);
                    drag = Drag::Marker;
                    break;
                }
                case timelinebars::Part::Eye: {
                    timelinebars::Row& r = model.rows[(size_t)hit.row];
                    r.visible = !r.visible;
                    result.eyeToggled = r.id;
                    break;
                }
                case timelinebars::Part::Solo: {
                    timelinebars::Row& r = model.rows[(size_t)hit.row];
                    r.solo = !r.solo;
                    result.soloToggled = r.id;
                    break;
                }
                case timelinebars::Part::Name:
                case timelinebars::Part::BarBody:
                case timelinebars::Part::BarStart:
                case timelinebars::Part::BarEnd: {
                    timelinebars::Row& r = model.rows[(size_t)hit.row];
                    markerSelection.clear();
                    if (r.selected && !shift && !ctrl) clickRow = hit.row;
                    else timelinebars::clickSelect(model, hit.row, shift, ctrl, anchor);
                    if (!r.selected) break;
                    const uint32_t gestureId = nextGesture++;
                    if (hit.part == timelinebars::Part::Name) {
                        gesture.beginReorder(model, r.id, gestureId);
                        reorderGap = -1;
                        drag = Drag::Reorder;
                    } else {
                        const float t = view.toTime(mouse.x);
                        if (hit.part == timelinebars::Part::BarBody) gesture.beginMove(model, r.id, t, gestureId);
                        else gesture.beginRetime(model, r.id, hit.part == timelinebars::Part::BarStart ? timelinebars::Edge::Start : timelinebars::Edge::End, t, gestureId);
                        drag = Drag::Bars;
                    }
                    break;
                }
                case timelinebars::Part::Track:
                    // a drag draws a marquee; a click without a move puts the playhead there
                    marqueeBefore = tbwSelection(model);
                    marqueeMode = ctrl ? timelinebars::MarqueeMode::Toggle : (shift ? timelinebars::MarqueeMode::Add : timelinebars::MarqueeMode::Replace);
                    marqueeRow = hit.row >= 0 ? hit.row : layout.rowAt(std::min(mouse.y, layout.rowTop(rowCount) - 1.0f), rowCount);
                    markerSelection.clear();
                    drag = Drag::Marquee;
                    break;
                case timelinebars::Part::None:
                    break;
            }
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            if (hit.part == timelinebars::Part::Marker) {
                menuMarker = model.markers[(size_t)hit.marker].id;
                markerSelection = menuMarker;
                renamePos.y = layout.y0 + layout.rulerHeight;
                ImGui::OpenPopup("##tbmarkermenu");
            } else if (hit.part == timelinebars::Part::MarkerLane) {
                menuTime = std::clamp(hit.time, 0.0f, model.duration);
                ImGui::OpenPopup("##tblanemenu");
            } else if (hit.row >= 0) {
                timelinebars::Row& r = model.rows[(size_t)hit.row];
                if (!r.selected) timelinebars::clickSelect(model, hit.row, false, false, anchor);
                result.contextRow = r.id;
            }
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
            dragStart = mouse;
            drag = Drag::Pan;
        }
    }

    // ---- the drag in flight ----
    if (drag != Drag::None) {
        if (std::fabs(mouse.x - dragStart.x) > moveThreshold || std::fabs(mouse.y - dragStart.y) > moveThreshold) dragMoved = true;
        const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        const bool held = drag == Drag::Pan ? ImGui::IsMouseDown(ImGuiMouseButton_Middle) : ImGui::IsMouseDown(ImGuiMouseButton_Left);
        switch (drag) {
            case Drag::Bars:
            case Drag::Marker:
            case Drag::Reorder:
                if (escape) {
                    gesture.cancel(model, result.edits);
                    drag = Drag::None;
                } else if (held) {
                    if (!dragMoved) break;
                    if (drag == Drag::Reorder) {
                        reorderGap = layout.gapAt(mouse.y, rowCount);
                        gesture.updateReorder(model, reorderGap, result.edits);
                    } else {
                        gesture.update(model, view, view.toTime(mouse.x), modifiers, result.edits);
                    }
                } else {
                    gesture.commit(model, result.edits);
                    if (!dragMoved && clickRow >= 0) timelinebars::clickSelect(model, clickRow, false, false, anchor);
                    drag = Drag::None;
                }
                break;
            case Drag::Marquee:
                if (escape) {
                    for (size_t i = 0; i < model.rows.size() && i < marqueeBefore.size(); i++) model.rows[i].selected = marqueeBefore[i];
                    drag = Drag::None;
                } else if (held) {
                    if (dragMoved) {
                        const int last = std::max(0, rowCount - 1);
                        const int rowA = marqueeRow >= 0 ? marqueeRow : last;
                        int rowB = layout.rowAt(mouse.y, rowCount);
                        if (rowB < 0) rowB = mouse.y < layout.rowsY0() ? 0 : last;
                        timelinebars::marqueeSelect(model, marqueeBefore, view.toTime(dragStart.x), view.toTime(mouse.x), rowA, rowB, marqueeMode);
                    }
                } else {
                    if (!dragMoved) {
                        model.playhead = timelinebars::scrubTime(model, view, mouse.x);
                        if (marqueeMode == timelinebars::MarqueeMode::Replace) timelinebars::clearSelection(model);
                    }
                    drag = Drag::None;
                }
                break;
            case Drag::Scrub:
                if (held && !escape) {
                    model.playhead = timelinebars::scrubTime(model, view, mouse.x);
                    result.scrubbing = true;
                } else {
                    drag = Drag::None;
                }
                break;
            case Drag::Pan:
                if (held) {
                    view = timelinebars::clampView(timelinebars::pan(view, mouse.x - dragStart.x), model.duration);
                    scrollY = std::clamp(scrollY - (mouse.y - dragStart.y), 0.0f, layout.maxScroll(rowCount));
                    layout.scrollY = scrollY;
                    dragStart = mouse;
                } else {
                    drag = Drag::None;
                }
                break;
            case Drag::None:
                break;
        }
    }

    // ---- the catalogue's commands since the last draw ----
    for (const Command command : requested) {
        if (canRun(command, model)) runCommand(command, model, result);
    }
    requested.clear();

    // ---- drawing ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 textDim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 frame = ImGui::GetColorU32(ImGuiCol_FrameBg);
    const ImU32 selectionColor = ImGui::GetColorU32(Theme::Colors::Selection);
    const ImU32 altRow = ImGui::GetColorU32(Theme::Colors::RowBackgroundAlt);
    const ImU32 markerColor = ImGui::GetColorU32(Theme::Colors::AnimationSnapshot);
    const float trackX = layout.trackX0();
    const float rulerY1 = layout.y0 + layout.rulerHeight;
    const float laneY1 = rulerY1 + layout.markerHeight;
    const float durationX = view.toX(model.duration);
    const timelinebars::TickSpacing spacing = timelinebars::tickSpacing(view.scale, view.majorTickPx);
    const std::string probeName = probe.empty() ? std::string(id) : probe;
    const bool probing = UIProbe::enabled();

    dl->PushClipRect(min, max, true);
    dl->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_ChildBg) | IM_COL32_A_MASK);
    dl->AddRectFilled(ImVec2(trackX, layout.y0), ImVec2(max.x, laneY1), frame);

    // ruler and markers lane, over the track only
    dl->PushClipRect(ImVec2(trackX, layout.y0), max, true);
    for (float t : timelinebars::ticks(view.t0, view.endTime(), spacing.minor)) {
        const float x = view.toX(t);
        const bool major = std::fabs(t / spacing.major - std::round(t / spacing.major)) < 1e-3f;
        dl->AddLine(ImVec2(x, major ? layout.y0 + layout.rulerHeight * 0.45f : rulerY1 - layout.rulerHeight * 0.25f), ImVec2(x, rulerY1), textDim);
        if (major) {
            char label[24];
            tbwTimeLabel(label, sizeof(label), t, spacing.major);
            dl->AddText(ImVec2(x + Theme::dpi(2.0f), layout.y0), textDim, label);
            dl->AddLine(ImVec2(x, laneY1), ImVec2(x, max.y), IM_COL32(255, 255, 255, 14));
        }
    }
    if (probing) UIProbe::rect(probeName + ".ruler", trackX, layout.y0, max.x, rulerY1);
    dl->AddLine(ImVec2(trackX, rulerY1), ImVec2(max.x, rulerY1), IM_COL32(0, 0, 0, 120));
    // past the duration
    if (durationX < max.x) dl->AddRectFilled(ImVec2(std::max(durationX, trackX), layout.y0), max, IM_COL32(0, 0, 0, 70));
    if (model.loop && model.loopEnd > model.loopStart) {
        const float a = view.toX(model.loopStart), b = view.toX(model.loopEnd);
        dl->AddRectFilled(ImVec2(a, rulerY1 - Theme::dpi(3.0f)), ImVec2(b, rulerY1), kTbwLoop);
        dl->AddRectFilled(ImVec2(a, laneY1), ImVec2(b, max.y), tbwAlpha(kTbwLoop, 0.08f));
    }
    for (const timelinebars::Marker& m : model.markers) {
        const float x = view.toX(m.time);
        const bool selected = m.id == markerSelection;
        const ImU32 color = selected ? IM_COL32(255, 255, 255, 255) : markerColor;
        dl->AddLine(ImVec2(x, rulerY1), ImVec2(x, max.y), tbwAlpha(markerColor, 0.35f));
        const float flagH = layout.markerHeight - Theme::dpi(4.0f);
        const ImVec2 nameSize = ImGui::CalcTextSize(m.name.c_str());
        const float flagW = std::min(nameSize.x + Theme::dpi(6.0f), Theme::dpi(120.0f));
        dl->AddRectFilled(ImVec2(x, rulerY1 + Theme::dpi(2.0f)), ImVec2(x + flagW, rulerY1 + Theme::dpi(2.0f) + flagH), tbwAlpha(color, 0.85f));
        dl->AddLine(ImVec2(x, rulerY1), ImVec2(x, laneY1), color, Theme::dpi(2.0f));
        dl->PushClipRect(ImVec2(x, rulerY1), ImVec2(x + flagW, laneY1), true);
        dl->AddText(ImVec2(x + Theme::dpi(3.0f), rulerY1 + Theme::dpi(2.0f) + (flagH - nameSize.y) * 0.5f), IM_COL32(20, 20, 20, 255), m.name.c_str());
        dl->PopClipRect();
        if (probing) UIProbe::rect(probeName + ".marker." + m.id, x - markerPx, rulerY1, x + markerPx, laneY1);
    }
    dl->PopClipRect();

    // rows
    dl->PushClipRect(ImVec2(min.x, laneY1), max, true);
    const bool reordering = drag == Drag::Reorder && gesture.reported();
    for (int i = 0; i < rowCount; i++) {
        const timelinebars::Row& r = model.rows[(size_t)i];
        const float top = layout.rowTop(i);
        const float bottom = top + layout.rowHeight;
        if (bottom < laneY1 || top > max.y) continue;
        if (r.selected) dl->AddRectFilled(ImVec2(min.x, top), ImVec2(max.x, bottom), tbwAlpha(selectionColor, 0.55f));
        else if (i % 2) dl->AddRectFilled(ImVec2(min.x, top), ImVec2(max.x, bottom), altRow);
        const float dim = r.enabled ? 1.0f : 0.4f;
        const float mid = (top + bottom) * 0.5f;
        const float textY = mid - ImGui::GetFontSize() * 0.5f;
        // header: eye, solo, chip, name
        const char* eye = r.visible ? ICON_FA_EYE : ICON_FA_EYE_SLASH;
        dl->AddText(ImVec2(min.x + (layout.iconWidth - ImGui::CalcTextSize(eye).x) * 0.5f, textY), r.visible ? text : textDim, eye);
        const ImVec2 soloSize = ImGui::CalcTextSize("S");
        const float soloX = min.x + layout.iconWidth + (layout.iconWidth - soloSize.x) * 0.5f;
        if (r.solo) dl->AddRectFilled(ImVec2(min.x + layout.iconWidth + 2.0f, top + 2.0f), ImVec2(min.x + 2.0f * layout.iconWidth - 2.0f, bottom - 2.0f), IM_COL32(230, 190, 60, 255), 3.0f);
        dl->AddText(ImVec2(soloX, textY), r.solo ? IM_COL32(30, 30, 30, 255) : textDim, "S");
        const ImU32 color = r.color ? (ImU32)r.color : kTbwDefaultBar;
        const float chipX = min.x + 2.0f * layout.iconWidth;
        dl->AddRectFilled(ImVec2(chipX + 2.0f, top + 4.0f), ImVec2(chipX + Theme::dpi(6.0f), bottom - 4.0f), tbwAlpha(color, dim));
        dl->PushClipRect(ImVec2(chipX, top), ImVec2(trackX - 2.0f, bottom), true);
        dl->AddText(ImVec2(chipX + Theme::dpi(10.0f), textY), r.enabled ? text : textDim, r.name.c_str());
        dl->PopClipRect();
        if (probing) UIProbe::rect(probeName + ".row." + r.id, min.x, top, trackX, bottom);
        if (!r.hasBar) continue;
        // the bar, its tail, its edges and its marker link
        dl->PushClipRect(ImVec2(trackX, laneY1), max, true);
        const float a = view.toX(r.bar.start);
        const float b = std::max(view.toX(r.bar.start + r.bar.duration), a + 2.0f);
        const float barTop = top + Theme::dpi(3.0f), barBottom = bottom - Theme::dpi(3.0f);
        const float barAlpha = dim * (r.visible ? 1.0f : 0.5f);
        if (r.bar.tail > 0.0f) dl->AddLine(ImVec2(b, mid), ImVec2(view.toX(r.bar.start + r.bar.duration + r.bar.tail), mid), tbwAlpha(color, barAlpha * 0.7f), Theme::dpi(2.0f));
        dl->AddRectFilled(ImVec2(a, barTop), ImVec2(b, barBottom), tbwAlpha(color, barAlpha), Theme::dpi(3.0f));
        const bool barHovered = hovered && hit.row == i && (hit.part == timelinebars::Part::BarBody || hit.part == timelinebars::Part::BarStart || hit.part == timelinebars::Part::BarEnd);
        if (r.selected) dl->AddRect(ImVec2(a, barTop), ImVec2(b, barBottom), IM_COL32(255, 255, 255, 220), Theme::dpi(3.0f), Theme::dpi(1.5f));
        if ((r.selected || barHovered) && b - a >= 3.0f * edgePx) {
            // the resize grips
            const ImU32 grip = IM_COL32(255, 255, 255, 170);
            dl->AddLine(ImVec2(a + Theme::dpi(3.0f), barTop + 3.0f), ImVec2(a + Theme::dpi(3.0f), barBottom - 3.0f), grip, Theme::dpi(1.5f));
            dl->AddLine(ImVec2(b - Theme::dpi(3.0f), barTop + 3.0f), ImVec2(b - Theme::dpi(3.0f), barBottom - 3.0f), grip, Theme::dpi(1.5f));
        }
        if (!r.bar.marker.empty()) {
            const ImVec2 glyph = ImGui::CalcTextSize(ICON_FA_LINK);
            dl->AddText(ImVec2(a + Theme::dpi(2.0f), mid - glyph.y * 0.5f), IM_COL32(255, 255, 255, 230), ICON_FA_LINK);
        }
        dl->PopClipRect();
        if (probing) UIProbe::rect(probeName + ".bar." + r.id, std::max(a, trackX), barTop, std::min(b, max.x), barBottom);
    }
    if (reordering && reorderGap >= 0) {
        const float y = layout.rowTop(reorderGap);
        dl->AddLine(ImVec2(min.x, y), ImVec2(max.x, y), ImGui::GetColorU32(ImGuiCol_DragDropTarget), Theme::dpi(2.0f));
    }
    dl->PopClipRect();
    dl->AddLine(ImVec2(trackX, layout.y0), ImVec2(trackX, max.y), IM_COL32(0, 0, 0, 140));

    // the snap guide, the marquee and the playhead, over everything
    dl->PushClipRect(ImVec2(trackX, layout.y0), max, true);
    if ((drag == Drag::Bars || drag == Drag::Marker) && gesture.reported() && gesture.snap().kind != timelinebars::SnapKind::None) {
        const float x = view.toX(gesture.snap().time);
        for (float y = layout.y0; y < max.y; y += Theme::dpi(8.0f)) {
            dl->AddLine(ImVec2(x, y), ImVec2(x, std::min(y + Theme::dpi(4.0f), max.y)), IM_COL32(255, 230, 120, 230));
        }
    }
    if (drag == Drag::Marquee && dragMoved) {
        const ImVec2 a(std::min(dragStart.x, mouse.x), std::min(dragStart.y, mouse.y));
        const ImVec2 b(std::max(dragStart.x, mouse.x), std::max(dragStart.y, mouse.y));
        dl->AddRectFilled(a, b, IM_COL32(120, 160, 255, 40));
        dl->AddRect(a, b, IM_COL32(120, 160, 255, 160));
    }
    const float playX = view.toX(model.playhead);
    dl->AddLine(ImVec2(playX, layout.y0), ImVec2(playX, max.y), kTbwPlayhead, Theme::dpi(1.5f));
    dl->AddTriangleFilled(ImVec2(playX - Theme::dpi(5.0f), layout.y0), ImVec2(playX + Theme::dpi(5.0f), layout.y0),
                          ImVec2(playX, layout.y0 + Theme::dpi(7.0f)), kTbwPlayhead);
    dl->PopClipRect();
    dl->PopClipRect();

    // ---- cursor and tooltips ----
    if (hovered && (drag == Drag::None || drag == Drag::Bars)) {
        const timelinebars::Part part = drag == Drag::Bars ? (gesture.kind() == timelinebars::GestureKind::Retime ? timelinebars::Part::BarEnd : timelinebars::Part::BarBody) : hit.part;
        if (part == timelinebars::Part::BarStart || part == timelinebars::Part::BarEnd || hit.part == timelinebars::Part::Marker) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }
    if (hovered && drag == Drag::None && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        if (hit.part == timelinebars::Part::Marker) {
            const timelinebars::Marker& m = model.markers[(size_t)hit.marker];
            ImGui::SetTooltip("%s  %.3fs", m.name.c_str(), m.time);
        } else if ((hit.part == timelinebars::Part::BarBody || hit.part == timelinebars::Part::BarStart || hit.part == timelinebars::Part::BarEnd) && hit.row >= 0) {
            const timelinebars::Row& r = model.rows[(size_t)hit.row];
            const timelinebars::Marker* m = r.bar.marker.empty() ? nullptr : model.findMarker(r.bar.marker);
            if (m) {
                ImGui::SetTooltip("%s  %.3fs - %.3fs\nFollows %s (%+.3fs); Alt-drag to detach", r.name.c_str(), r.bar.start, r.bar.start + r.bar.duration,
                                  m->name.c_str(), r.bar.start - m->time);
            } else {
                ImGui::SetTooltip("%s  %.3fs - %.3fs", r.name.c_str(), r.bar.start, r.bar.start + r.bar.duration);
            }
        } else if (hit.part == timelinebars::Part::Eye) {
            ImGui::SetTooltip("Show in the preview");
        } else if (hit.part == timelinebars::Part::Solo) {
            ImGui::SetTooltip("Solo in the preview");
        } else if (hit.part == timelinebars::Part::Name && hit.row >= 0 && !model.rows[(size_t)hit.row].tooltip.empty()) {
            ImGui::SetTooltip("%s", model.rows[(size_t)hit.row].tooltip.c_str());
        }
    }

    drawMenus(model, result);
    drawRename(model, result);
    ImGui::PopID();

    result.selectionChanged = tbwSelection(model) != selectionBefore;
    result.playheadChanged = model.playhead != playheadBefore;
    return result;
}

}  // namespace jasperengine::editor::ui
