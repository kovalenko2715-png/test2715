// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The viewport tools of the Visual Effect Designer (docs/specs/VFX-visual-effects.md R63, R72,
// R73; the contract is VfxDesignerParts.h): Draw Path, the active path's knot handles and the
// selected layer's placement gizmo, drawn with the window's draw list over the stage image through
// the stage's projections. The maths is VfxViewportMath.h. The tool and hint, the auto-attach
// with its replay, the square first knot and the midpoint dots follow VFX.LAB js/editor.js
// (setTool, finishStroke, rebuildHandles), MIT, (c) 2026 Spellbound Labs (NOTICE.md, "Visual
// Effects"); unlike it, a second pointer or Esc never drops a stroke silently, and the placement
// has a move, rotate and scale gizmo.

#include "vfx/designer/VfxDesignerParts.h"

#include "Theme.h"
#include "external/IconsFontAwesome6.h"
#include "util/UIProbe.h"
#include "vfx/VfxOps.h"
#include "vfx/VfxPreviewStage.h"
#include "vfx/VisualEffectDocument.h"
#include "vfx/designer/VfxViewportMath.h"

#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

namespace {

    constexpr float kVvtPi = 3.14159265358979f;
    // screen sizes before the DPI scale
    constexpr float kVvtKnotRadius = 6.0f;
    constexpr float kVvtKnotGrab = 9.0f;
    constexpr float kVvtMidRadius = 3.5f;
    constexpr float kVvtMidGrab = 7.0f;
    constexpr float kVvtArmPx = 80.0f;
    constexpr float kVvtRingPx = 64.0f;
    constexpr float kVvtGrabPx = 7.0f;
    constexpr float kVvtCentrePx = 7.0f;
    constexpr float kVvtDiamondPx = 7.0f;
    constexpr float kVvtChipWidth = 54.0f;
    constexpr float kVvtChipHeight = 20.0f;
    constexpr uint32_t kVvtPathSamples = 96;
    constexpr int kVvtRingSegments = 48;
    constexpr float kVvtRotateSnap = 15.0f;
    // a uniform scale drag: the factor per screen pixel to the right (exponential)
    constexpr float kVvtScalePerPx = 0.01f;

    const ImU32 kVvtPathColor = IM_COL32(80, 220, 255, 230);
    const ImU32 kVvtPathDim = IM_COL32(80, 220, 255, 110);
    const ImU32 kVvtInk = IM_COL32(18, 20, 26, 255);
    const ImU32 kVvtStroke = IM_COL32(255, 77, 126, 255);
    const ImU32 kVvtPlacement = IM_COL32(255, 77, 126, 255);
    const ImU32 kVvtHover = IM_COL32(255, 230, 120, 255);
    const ImU32 kVvtAxis[3] = {IM_COL32(235, 80, 80, 255), IM_COL32(110, 210, 90, 255), IM_COL32(80, 140, 255, 255)};

    enum class VvtGesture : uint8_t { None, Stroke, Depth, Pan, Knot, Gizmo, Placement };
    enum class VvtGizmoMode : uint8_t { Move, Rotate, Scale };
    enum class VvtGizmoHandle : uint8_t { None, MoveX, MoveY, MoveZ, MovePlane, RotateX, RotateY, RotateZ, ScaleX, ScaleY, ScaleZ, ScaleAll };
    enum class VvtPlacementHandle : uint8_t { None, At, From, To };

    VfxStrokePlaneKind vvtPlaneKind(VfxViewportTools::Plane plane){
        switch (plane){
            case VfxViewportTools::Plane::Floor: return VfxStrokePlaneKind::Floor;
            case VfxViewportTools::Plane::Wall: return VfxStrokePlaneKind::Wall;
            case VfxViewportTools::Plane::View: return VfxStrokePlaneKind::View;
        }
        return VfxStrokePlaneKind::Floor;
    }

    float vvtDistance(ImVec2 a, ImVec2 b){
        return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
    }

    float vvtSegmentDistance(ImVec2 p, ImVec2 a, ImVec2 b){
        const float ex = b.x - a.x;
        const float ey = b.y - a.y;
        const float len2 = ex * ex + ey * ey;
        const float t = len2 > 0.0f ? std::clamp(((p.x - a.x) * ex + (p.y - a.y) * ey) / len2, 0.0f, 1.0f) : 0.0f;
        return vvtDistance(p, ImVec2(a.x + ex * t, a.y + ey * t));
    }

    bool vvtInside(ImVec2 p, ImVec2 min, ImVec2 max){
        return p.x >= min.x && p.y >= min.y && p.x < max.x && p.y < max.y;
    }

    float vvtWrapAngle(float a){
        while (a > kVvtPi) a -= 2.0f * kVvtPi;
        while (a < -kVvtPi) a += 2.0f * kVvtPi;
        return a;
    }

    std::vector<VfxScreenPoint> vvtProject(const VfxPreviewStage& stage, const std::vector<Vector3>& points){
        std::vector<VfxScreenPoint> out(points.size());
        for (size_t i = 0; i < points.size(); i++)
            out[i].visible = stage.worldToScreen(points[i], out[i].at);
        return out;
    }

    void vvtPolyline(ImDrawList* drawList, const std::vector<VfxScreenPoint>& points, ImU32 color, float thickness){
        for (size_t i = 0; i + 1 < points.size(); i++){
            if (points[i].visible && points[i + 1].visible)
                drawList->AddLine(points[i].at, points[i + 1].at, color, thickness);
        }
    }

    void vvtDiamond(ImDrawList* drawList, ImVec2 c, float r, ImU32 fill, ImU32 border){
        drawList->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), fill);
        drawList->AddQuad(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), border, Theme::dpi(1.5f));
    }

    // a layer with no live path on its placement: fixed where it stands
    bool vvtFixedPlacement(const vfx::VfxDocument& doc, const vfx::Layer& layer){
        return !layer.hasPlacement || layer.placement.path.empty() || !doc.paths.contains(layer.placement.path);
    }

    const char* vvtGizmoModeLabel(VvtGizmoMode mode){
        switch (mode){
            case VvtGizmoMode::Move: return "Move";
            case VvtGizmoMode::Rotate: return "Rotate";
            case VvtGizmoMode::Scale: return "Scale";
        }
        return "Move";
    }

    // the active path as drawn: its knots, segment midpoints and an even sampling, on screen
    struct VvtPathView {
        const vfx::Path* path = nullptr;
        std::vector<Vector3> knots;
        std::vector<VfxScreenPoint> knotsOnScreen;
        std::vector<VfxScreenPoint> midsOnScreen;
        std::vector<VfxScreenPoint> samplesOnScreen;
    };

    // the selected layer's placement handles: the gizmo (fixed), or `at` / `from` and `to` on its path
    struct VvtPlacementView {
        std::string layer;
        bool gizmo = false;
        Vector3 pivot;
        Vector3 rotation;
        ImVec2 centre;
        float pxPerUnit = 1.0f;
        Vector3 localAxes[3];
        ImVec2 moveEnds[3];
        ImVec2 scaleEnds[3];
        std::vector<ImVec2> rings[3];
        VfxPlacementSize size;
        ImVec2 chipMin[3];
        ImVec2 chipMax[3];
        // pinned or travelling
        const vfx::Path* path = nullptr;
        vfx::PlacementMode mode = vfx::PlacementMode::Fixed;
        std::vector<VfxScreenPoint> pathOnScreen;
        VfxScreenPoint at, from, to;
    };

}

struct VfxViewportTools::Impl {
    Tool tool = Tool::Orbit;
    Plane plane = Plane::Floor;
    float depth = 0.0f;
    VvtGizmoMode gizmoMode = VvtGizmoMode::Move;
    std::string message;
    uint64_t gestures = 0;

    // ---- the gesture in flight
    VvtGesture gesture = VvtGesture::None;
    std::shared_ptr<VisualEffectDocument> document;
    vfx::VfxDocument startDoc;
    bool committed = false;
    std::string mergeKey;
    std::string stepName;
    ImVec2 pressMouse;
    // Stroke
    std::vector<Vector3> samples;
    Stroke last;
    // Depth
    float depthStart = 0.0f;
    float depthPress = 0.0f;
    // Knot
    std::string pathId;
    size_t knot = 0;
    bool inserted = false;
    uint32_t insertSegment = 0;
    Vector3 knotStart;
    Vector3 pressHit;
    bool vertical = false;
    Vector3 lastPoint;
    bool hasLast = false;
    // Gizmo and Placement
    std::string layerId;
    VvtGizmoHandle handle = VvtGizmoHandle::None;
    VvtPlacementHandle placementHandle = VvtPlacementHandle::None;
    Vector3 pivot;
    Vector3 axis;
    float axisPress = 0.0f;
    float lastAngle = 0.0f;
    float turned = 0.0f;
    Vector3 startPosition;
    Vector3 startRotation;
    Vector3 startSize;
    float startScale = 1.0f;
    Vector3 lastValue;
    bool hasLastValue = false;

    // ---- what the pointer is over (drawn highlighted)
    VfxPathHandleHit hoverPath;
    VvtGizmoHandle hoverGizmo = VvtGizmoHandle::None;
    VvtPlacementHandle hoverPlacement = VvtPlacementHandle::None;
    int hoverChip = -1;
    bool hoverDepth = false;

    void say(std::string text) { message = std::move(text); }

    void endGesture(){
        gesture = VvtGesture::None;
        document.reset();
        samples.clear();
        committed = false;
        hasLast = false;
        hasLastValue = false;
        inserted = false;
    }

    void beginEdit(const VfxDesignerContext& context, VvtGesture kind, const std::string& step){
        gesture = kind;
        document = context.document;
        startDoc = context.document->doc();
        committed = false;
        stepName = step;
        mergeKey = "vfx.viewport." + std::to_string(++gestures);
        pressMouse = ImGui::GetIO().MousePos;
        hasLast = false;
        hasLastValue = false;
    }

    // a live commit of the gesture (one undo step through the merge key); false ends it
    bool commitLive(const vfx::VfxDocument& next){
        const VfxCommitResult r = document->commit(next, stepName, mergeKey);
        if (!r.ok){
            say(r.message);
            endGesture();
            return false;
        }
        committed = committed || r.changed;
        return true;
    }
};

VfxViewportTools::VfxViewportTools() : impl(std::make_unique<Impl>()) {}

VfxViewportTools::~VfxViewportTools() = default;

void VfxViewportTools::setTool(Tool tool){
    if (impl->tool == tool)
        return;
    if (impl->gesture != VvtGesture::None)
        cancel();
    impl->tool = tool;
}

VfxViewportTools::Tool VfxViewportTools::tool() const{
    return impl->tool;
}

void VfxViewportTools::setPlane(Plane plane){
    if (impl->plane == plane)
        return;
    impl->plane = plane;
    impl->depth = 0.0f;
}

VfxViewportTools::Plane VfxViewportTools::plane() const{
    return impl->plane;
}

std::string VfxViewportTools::takeMessage(){
    std::string out = std::move(impl->message);
    impl->message.clear();
    return out;
}

const VfxViewportTools::Stroke& VfxViewportTools::lastStroke() const{
    return impl->last;
}

bool VfxViewportTools::cancel(){
    Impl& m = *impl;
    switch (m.gesture){
        case VvtGesture::None:
            return false;
        case VvtGesture::Stroke:
            m.say("The stroke was cancelled: nothing was drawn.");
            break;
        case VvtGesture::Depth:
            m.depth = m.depthStart;
            break;
        case VvtGesture::Pan:
            break;
        case VvtGesture::Knot:
        case VvtGesture::Gizmo:
        case VvtGesture::Placement:
            // the step's merge key folds the restore into the gesture's step: no change is left
            if (m.committed && m.document){
                const VfxCommitResult r = m.document->commit(m.startDoc, m.stepName, m.mergeKey);
                m.say(r.ok ? m.stepName + " cancelled." : r.message);
            }
            break;
    }
    m.endGesture();
    return true;
}

// ---------------------------------------------------------------- toolbar

void VfxViewportTools::drawToolbar(const VfxDesignerContext& context){
    Impl& m = *impl;
    ImGui::PushID("vfx_viewport_tools");
    auto toolButton = [&](const char* label, Tool which, const char* probe, const char* tip){
        const bool on = m.tool == which;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(label)) setTool(which);
        if (on) ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", tip);
        UIProbe::item(probe);
    };
    toolButton(ICON_FA_ROTATE " Orbit", Tool::Orbit, "vfx.tool.orbit", "Orbit, pan and zoom the view; drag knots and the gizmo");
    ImGui::SameLine();
    toolButton(ICON_FA_PEN " Draw Path", Tool::DrawPath, "vfx.tool.draw_path", "Drag in the view to draw a path");

    if (m.tool == Tool::DrawPath){
        auto planeButton = [&](const char* label, Plane which, const char* probe, const char* tip){
            ImGui::SameLine();
            if (ImGui::RadioButton(label, m.plane == which)) setPlane(which);
            ImGui::SetItemTooltip("%s", tip);
            UIProbe::item(probe);
        };
        planeButton("Floor", Plane::Floor, "vfx.tool.plane_floor", "Draw on the floor, just above the grid");
        planeButton("Wall", Plane::Wall, "vfx.tool.plane_wall", "Draw on an upright wall facing the camera, through the pivot (drag its handle to move it)");
        planeButton("View", Plane::View, "vfx.tool.plane_view", "Draw on a plane facing the view, through the pivot (drag its handle to move it)");
        std::string where = "It becomes a new path.";
        if (context.document && context.selection){
            const vfx::Layer* layer = context.document->doc().layers.find(context.selection->primaryLayer());
            if (layer && vfxLayerTakesDrawnPath(*layer))
                where = "It becomes the path of \"" + layer->name + "\".";
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Drag in the view to draw a stroke. %s", where.c_str());
        UIProbe::item("vfx.tool.hint");
    }

    // the path templates: one click adds one (R73)
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled(ICON_FA_ROUTE);
    for (const vfx::PathTemplateDesc& desc : vfx::pathTemplates()){
        ImGui::SameLine();
        if (!ImGui::SmallButton(desc.label))
            continue;
        if (!context.document)
            break;
        vfx::VfxDocument next = context.document->doc();
        vfx::Json op = vfx::Json::object();
        op["op"] = "add_path";
        op["template"] = desc.key;
        VfxOpContext opContext;
        opContext.activePath = context.activePath;
        opContext.playhead = (float)context.playhead;
        opContext.effectPath = context.document->projectPath();
        opContext.effectAssetPath = context.document->assetPath();
        VfxOpResult result;
        if (!applyOps(next, vfx::Json::array({op}), opContext, result) || result.addedPaths.empty()){
            m.say(vfxOpErrorText(result.error) + " " + VFX_NOTHING_APPLIED);
            break;
        }
        const VfxCommitResult r = context.document->commit(next, std::string("Add Path (") + desc.label + ")");
        if (!r.ok){
            m.say(r.message);
            break;
        }
        if (context.selection)
            context.selection->selectPath(result.addedPaths.front());
        m.say("Added the path " + result.addedPaths.front());
    }
    ImGui::PopID();
}

// ---------------------------------------------------------------- commands

bool VfxViewportTools::canDeleteKnot(const VfxDesignerContext& context) const{
    if (!context.document || !context.selection || context.activePath.empty())
        return false;
    const vfx::Path* path = context.document->doc().paths.find(context.activePath);
    if (!path)
        return false;
    const size_t count = vfxPathKnotPositions(*path).size();
    const int knot = context.selection->knot;
    return knot >= 0 && (size_t)knot < count && count > spline::SplineData::MIN_KNOTS;
}

void VfxViewportTools::deleteKnot(const VfxDesignerContext& context){
    if (!canDeleteKnot(context))
        return;
    vfx::VfxDocument next = context.document->doc();
    vfx::Path* path = next.paths.find(context.activePath);
    if (!path || !vfxRemovePathKnot(*path, (size_t)context.selection->knot))
        return;
    const VfxCommitResult r = context.document->commit(next, "Delete Path Knot");
    if (!r.ok){
        impl->say(r.message);
        return;
    }
    context.selection->knot = -1;
    context.selection->serial++;
}

void VfxViewportTools::frameSelection(const VfxDesignerContext& context){
    VfxPreviewStage* stage = context.stage;
    if (!stage)
        return;
    if (!context.document){
        stage->reframe();
        return;
    }
    const vfx::VfxDocument& doc = context.document->doc();
    std::vector<Vector3> points;
    const vfx::Path* path = context.activePath.empty() ? nullptr : doc.paths.find(context.activePath);
    if (path){
        const std::vector<Vector3> knots = vfxPathKnotPositions(*path);
        const int knot = context.selection ? context.selection->knot : -1;
        if (knot >= 0 && (size_t)knot < knots.size())
            points.push_back(knots[(size_t)knot]);
        else
            points = vfxPathSamples(*path, kVvtPathSamples);
    }
    if (points.empty() && context.selection){
        const vfx::Layer* layer = doc.layers.find(context.selection->primaryLayer());
        if (layer && layer->hasPlacement){
            if (vvtFixedPlacement(doc, *layer))
                points.push_back(layer->placement.position);
            else if (const vfx::Path* placed = doc.paths.find(layer->placement.path))
                points = vfxPathSamples(*placed, kVvtPathSamples);
        }
    }
    if (points.empty()){
        stage->reframe();
        return;
    }
    Vector3 lo = points.front();
    Vector3 hi = points.front();
    for (const Vector3& p : points){
        lo = Vector3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
        hi = Vector3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
    }
    const Vector3 centre = (lo + hi) * 0.5f;
    // a lone point still gets a view of about a unit around it
    const float radius = std::max(0.75f, (hi - lo).length() * 0.5f);
    const VfxCameraSetup camera = stage->camera();
    const float current = (camera.position - camera.target).length();
    const float wanted = radius / std::tan(camera.fovY * 0.5f) * 1.3f;
    stage->setPivot(centre);
    if (current > 1e-4f && wanted > 1e-4f)
        stage->zoom(wanted / current);
}

// ---------------------------------------------------------------- the frame

bool VfxViewportTools::update(const VfxDesignerContext& context){
    Impl& m = *impl;
    VfxPreviewStage* stage = context.stage;
    if (!stage || !context.document){
        m.endGesture();
        return false;
    }
    // the window changed effect under a gesture: it goes, nothing restored in another file
    if (m.gesture != VvtGesture::None && m.document && m.document != context.document)
        m.endGesture();

    const vfx::VfxDocument& doc = context.document->doc();
    stage->setHighlightPath(context.activePath);
    const ImVec2 min = stage->imageMin();
    const ImVec2 size = stage->imageSize();
    if (size.x < 1.0f || size.y < 1.0f)
        return m.gesture != VvtGesture::None;
    const ImVec2 max(min.x + size.x, min.y + size.y);
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool hovered = vvtInside(mouse, min, max) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const VfxCameraSetup camera = stage->camera();
    const Vector3 forward = camera.forward();
    Vector3 rayOrigin;
    Vector3 rayDirection;
    stage->screenToRay(mouse, rayOrigin, rayDirection);
    const std::string primary = context.selection ? context.selection->primaryLayer() : std::string();

    // ---- what is on screen: the active path, the selected layer's placement
    VvtPathView pathView;
    pathView.path = context.activePath.empty() ? nullptr : doc.paths.find(context.activePath);
    if (pathView.path){
        pathView.knots = vfxPathKnotPositions(*pathView.path);
        pathView.knotsOnScreen = vvtProject(*stage, pathView.knots);
        pathView.midsOnScreen = vvtProject(*stage, vfxPathMidpoints(*pathView.path));
        pathView.samplesOnScreen = vvtProject(*stage, vfxPathSamples(*pathView.path, kVvtPathSamples));
    }

    VvtPlacementView place;
    const vfx::Layer* layer = primary.empty() ? nullptr : doc.layers.find(primary);
    if (layer && layer->known() && vfx::layerTakesPlacement(layer->type)){
        place.layer = layer->id;
        if (vvtFixedPlacement(doc, *layer)){
            if (vfxLayerPlacedInWorld(*layer)){
                place.pivot = layer->placement.position;
                place.rotation = layer->placement.rotation;
                place.size = vfxPlacementSizeOf(*layer);
                ImVec2 right;
                if (stage->worldToScreen(place.pivot, place.centre) && stage->worldToScreen(place.pivot + camera.right(), right)){
                    place.pxPerUnit = vvtDistance(place.centre, right);
                    place.gizmo = place.pxPerUnit > 1e-3f;
                }
            }
        }else{
            place.path = doc.paths.find(layer->placement.path);
            place.mode = vfx::placementMode(layer->placement);
        }
    }
    if (place.gizmo){
        const float unit = 1.0f / place.pxPerUnit;
        vfxEulerAxes(place.rotation, place.localAxes);
        const Vector3 world[3] = {Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f)};
        bool shown = true;
        for (int i = 0; i < 3 && shown; i++){
            shown = stage->worldToScreen(place.pivot + world[i] * (Theme::dpi(kVvtArmPx) * unit), place.moveEnds[i]) &&
                    stage->worldToScreen(place.pivot + place.localAxes[i] * (Theme::dpi(kVvtArmPx) * unit), place.scaleEnds[i]);
            // a ring about world axis i, through the other two
            const Vector3 u = world[(i + 1) % 3];
            const Vector3 v = world[(i + 2) % 3];
            const float r = Theme::dpi(kVvtRingPx) * unit;
            place.rings[i].clear();
            for (int s = 0; s <= kVvtRingSegments && shown; s++){
                const float a = 2.0f * kVvtPi * (float)s / (float)kVvtRingSegments;
                ImVec2 p;
                shown = stage->worldToScreen(place.pivot + (u * std::cos(a) + v * std::sin(a)) * r, p);
                place.rings[i].push_back(p);
            }
        }
        place.gizmo = shown;
        // the mode chips, top right of the image (W/E/R stay the Scene view's keys)
        const float w = Theme::dpi(kVvtChipWidth);
        const float h = Theme::dpi(kVvtChipHeight);
        const float pad = Theme::dpi(6.0f);
        for (int i = 0; i < 3; i++){
            place.chipMin[i] = ImVec2(max.x - pad - w * (float)(3 - i), min.y + pad);
            place.chipMax[i] = ImVec2(place.chipMin[i].x + w, min.y + pad + h);
        }
    }else if (place.path){
        place.pathOnScreen = vvtProject(*stage, vfxPathSamples(*place.path, kVvtPathSamples));
        const vfx::Placement& p = layer->placement;
        if (place.mode == vfx::PlacementMode::Pinned){
            place.at.visible = stage->worldToScreen(vfxPathPointAt(*place.path, p.at), place.at.at);
        }else{
            place.from.visible = stage->worldToScreen(vfxPathPointAt(*place.path, p.from), place.from.at);
            place.to.visible = stage->worldToScreen(vfxPathPointAt(*place.path, p.to), place.to.at);
        }
    }

    // ---- hover (only with nothing in flight)
    m.hoverPath = VfxPathHandleHit();
    m.hoverGizmo = VvtGizmoHandle::None;
    m.hoverPlacement = VvtPlacementHandle::None;
    m.hoverChip = -1;
    m.hoverDepth = false;
    const bool drawing = m.tool == Tool::DrawPath;
    const VfxStrokePlaneKind planeKind = vvtPlaneKind(m.plane);
    const VfxStrokePlane drawPlane = vfxToolPlane(planeKind, stage->getPivot(), forward, m.depth);
    ImVec2 pivotOnScreen;
    ImVec2 depthOnScreen;
    const bool depthShown = drawing && planeKind != VfxStrokePlaneKind::Floor && stage->worldToScreen(stage->getPivot(), pivotOnScreen) &&
                            stage->worldToScreen(drawPlane.point, depthOnScreen);
    if (m.gesture == VvtGesture::None && hovered){
        const float grab = Theme::dpi(kVvtGrabPx);
        if (drawing){
            m.hoverDepth = depthShown && vvtDistance(mouse, depthOnScreen) <= Theme::dpi(kVvtKnotGrab);
        }else{
            if (place.gizmo){
                for (int i = 0; i < 3 && m.hoverChip < 0; i++){
                    if (vvtInside(mouse, place.chipMin[i], place.chipMax[i])) m.hoverChip = i;
                }
            }
            if (m.hoverChip < 0 && place.gizmo){
                const ImVec2 c = place.centre;
                const float centre = Theme::dpi(kVvtCentrePx);
                if (m.gizmoMode == VvtGizmoMode::Move){
                    if (std::fabs(mouse.x - c.x) <= centre && std::fabs(mouse.y - c.y) <= centre){
                        m.hoverGizmo = VvtGizmoHandle::MovePlane;
                    }else{
                        float best = grab;
                        for (int i = 0; i < 3; i++){
                            const float d = vvtSegmentDistance(mouse, c, place.moveEnds[i]);
                            if (d <= best && vvtDistance(mouse, c) > centre){
                                best = d;
                                m.hoverGizmo = (VvtGizmoHandle)((int)VvtGizmoHandle::MoveX + i);
                            }
                        }
                    }
                }else if (m.gizmoMode == VvtGizmoMode::Rotate){
                    float best = grab;
                    for (int i = 0; i < 3; i++){
                        for (size_t s = 0; s + 1 < place.rings[i].size(); s++){
                            const float d = vvtSegmentDistance(mouse, place.rings[i][s], place.rings[i][s + 1]);
                            if (d <= best){
                                best = d;
                                m.hoverGizmo = (VvtGizmoHandle)((int)VvtGizmoHandle::RotateX + i);
                            }
                        }
                    }
                }else if (place.size.kind != VfxSizeKind::None){
                    if (std::fabs(mouse.x - c.x) <= centre && std::fabs(mouse.y - c.y) <= centre){
                        m.hoverGizmo = VvtGizmoHandle::ScaleAll;
                    }else if (place.size.kind == VfxSizeKind::Vector){
                        float best = grab;
                        for (int i = 0; i < 3; i++){
                            const float d = vvtSegmentDistance(mouse, c, place.scaleEnds[i]);
                            if (d <= best && vvtDistance(mouse, c) > centre){
                                best = d;
                                m.hoverGizmo = (VvtGizmoHandle)((int)VvtGizmoHandle::ScaleX + i);
                            }
                        }
                    }
                }
            }
            if (m.hoverChip < 0 && m.hoverGizmo == VvtGizmoHandle::None && place.path){
                const float r = Theme::dpi(kVvtKnotGrab);
                if (place.at.visible && vvtDistance(mouse, place.at.at) <= r) m.hoverPlacement = VvtPlacementHandle::At;
                else if (place.to.visible && vvtDistance(mouse, place.to.at) <= r) m.hoverPlacement = VvtPlacementHandle::To;
                else if (place.from.visible && vvtDistance(mouse, place.from.at) <= r) m.hoverPlacement = VvtPlacementHandle::From;
            }
            if (m.hoverChip < 0 && m.hoverGizmo == VvtGizmoHandle::None && m.hoverPlacement == VvtPlacementHandle::None && pathView.path)
                m.hoverPath = vfxHitPathHandles(pathView.knotsOnScreen, pathView.midsOnScreen, mouse, Theme::dpi(kVvtKnotGrab), Theme::dpi(kVvtMidGrab));
        }
    }

    // ---- presses
    const bool pressed = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (m.gesture == VvtGesture::None && drawing && hovered){
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) || (pressed && io.KeyShift)){
            m.gesture = VvtGesture::Pan;
        }else if (pressed && m.hoverDepth){
            m.gesture = VvtGesture::Depth;
            m.depthStart = m.depth;
            m.depthPress = 0.0f;
            vfxClosestOnLine(stage->getPivot(), drawPlane.normal, rayOrigin, rayDirection, m.depthPress);
        }else if (pressed){
            m.beginEdit(context, VvtGesture::Stroke, "Draw Path");
            m.samples.clear();
        }
        if (io.MouseWheel != 0.0f)
            stage->zoom(io.MouseWheel > 0.0f ? 0.9f : 1.1f);
    }else if (m.gesture == VvtGesture::None && pressed){
        if (m.hoverChip >= 0){
            const VvtGizmoMode chosen = (VvtGizmoMode)m.hoverChip;
            if (chosen != VvtGizmoMode::Scale || place.size.kind != VfxSizeKind::None) m.gizmoMode = chosen;
        }else if (m.hoverGizmo != VvtGizmoHandle::None){
            const int h = (int)m.hoverGizmo;
            const char* step = h <= (int)VvtGizmoHandle::MovePlane ? "Move Layer" : h <= (int)VvtGizmoHandle::RotateZ ? "Rotate Layer" : "Scale Layer";
            m.beginEdit(context, VvtGesture::Gizmo, step);
            m.handle = m.hoverGizmo;
            m.layerId = place.layer;
            m.pivot = place.pivot;
            m.startPosition = layer->placement.position;
            m.startRotation = layer->placement.rotation;
            m.startSize = place.size.kind == VfxSizeKind::Vector ? vfx::vector3Of(*layer, place.size.key) : Vector3(1.0f, 1.0f, 1.0f);
            m.startScale = place.size.kind == VfxSizeKind::Uniform ? vfx::numberOf(*layer, place.size.key) : 1.0f;
            const Vector3 worldAxes[3] = {Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f)};
            if (m.handle >= VvtGizmoHandle::MoveX && m.handle <= VvtGizmoHandle::MoveZ)
                m.axis = worldAxes[(int)m.handle - (int)VvtGizmoHandle::MoveX];
            else if (m.handle >= VvtGizmoHandle::RotateX && m.handle <= VvtGizmoHandle::RotateZ)
                m.axis = worldAxes[(int)m.handle - (int)VvtGizmoHandle::RotateX];
            else if (m.handle >= VvtGizmoHandle::ScaleX && m.handle <= VvtGizmoHandle::ScaleZ)
                m.axis = place.localAxes[(int)m.handle - (int)VvtGizmoHandle::ScaleX];
            m.axisPress = 0.0f;
            vfxClosestOnLine(m.pivot, m.axis, rayOrigin, rayDirection, m.axisPress);
            m.pressHit = m.pivot;
            vfxKnotDragHit(m.pivot, forward, io.KeyShift, rayOrigin, rayDirection, m.pressHit);
            m.vertical = io.KeyShift;
            m.lastAngle = std::atan2(mouse.y - place.centre.y, mouse.x - place.centre.x);
            m.turned = 0.0f;
        }else if (m.hoverPlacement != VvtPlacementHandle::None){
            m.beginEdit(context, VvtGesture::Placement, "Move Layer Along Path");
            m.placementHandle = m.hoverPlacement;
            m.layerId = place.layer;
        }else if (m.hoverPath.kind == VfxPathHandleKind::Knot && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)){
            // double-click removes the knot (two stay at least)
            vfx::VfxDocument next = doc;
            vfx::Path* path = next.paths.find(context.activePath);
            if (path && vfxRemovePathKnot(*path, (size_t)m.hoverPath.index)){
                const VfxCommitResult r = context.document->commit(next, "Delete Path Knot");
                if (!r.ok) m.say(r.message);
                if (context.selection){
                    context.selection->knot = -1;
                    context.selection->serial++;
                }
            }else{
                m.say("A path keeps two knots at least.");
            }
        }else if (m.hoverPath.kind != VfxPathHandleKind::None){
            const bool insert = m.hoverPath.kind == VfxPathHandleKind::Midpoint;
            m.beginEdit(context, VvtGesture::Knot, insert ? "Insert Path Knot" : "Move Path Knot");
            m.pathId = context.activePath;
            m.inserted = insert;
            if (insert){
                m.insertSegment = (uint32_t)m.hoverPath.index;
                vfx::Path probe = *pathView.path;
                size_t index = 0;
                if (!vfxInsertPathKnot(probe, m.insertSegment, index)){
                    m.endGesture();
                }else{
                    m.knot = index;
                    m.knotStart = probe.spline.knot(index).position;
                    // the knot exists from the press on, even when the pointer does not move
                    vfx::VfxDocument next = m.startDoc;
                    next.paths.set(m.pathId, probe);
                    m.commitLive(next);
                }
            }else{
                m.knot = (size_t)m.hoverPath.index;
                m.knotStart = pathView.knots[m.knot];
            }
            if (m.gesture == VvtGesture::Knot){
                m.vertical = io.KeyShift;
                m.pressHit = m.knotStart;
                vfxKnotDragHit(m.knotStart, forward, m.vertical, rayOrigin, rayDirection, m.pressHit);
                if (context.selection){
                    context.selection->knot = (int)m.knot;
                    context.selection->serial++;
                }
            }
        }
    }

    // ---- the gesture in flight
    switch (m.gesture){
        case VvtGesture::None:
            break;
        case VvtGesture::Pan:
            if (ImGui::IsMouseDown(ImGuiMouseButton_Middle) || ImGui::IsMouseDown(ImGuiMouseButton_Left)){
                if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) stage->pan(io.MouseDelta.x, io.MouseDelta.y);
            }else{
                m.endGesture();
            }
            break;
        case VvtGesture::Depth: {
            float s = 0.0f;
            if (vfxClosestOnLine(stage->getPivot(), drawPlane.normal, rayOrigin, rayDirection, s))
                m.depth = m.depthStart + (s - m.depthPress);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m.endGesture();
            break;
        }
        case VvtGesture::Stroke: {
            // a second pointer (another button) ends the stroke, and says so
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)){
                m.say("The stroke was cancelled: a second button was pressed. Draw it again with the left button alone.");
                m.endGesture();
                break;
            }
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)){
                Vector3 hit;
                if (rayPlanePoint(rayOrigin, rayDirection, drawPlane, hit) && vfxAcceptStrokeSample(m.samples, hit))
                    m.samples.push_back(hit);
                break;
            }
            vfx::VfxDocument next = m.document->doc();
            const VfxDrawnPath drawn = vfxApplyDrawnPath(next, m.samples, primary);
            if (!drawn.ok){
                m.say(drawn.error);
                m.endGesture();
                break;
            }
            const VfxCommitResult r = m.document->commit(next, "Draw Path");
            if (r.ok){
                m.last.path = drawn.path;
                m.last.points = m.samples;
            }
            m.endGesture();
            if (!r.ok){
                m.say(r.message);
                break;
            }
            m.say(vfxDrawnPathMessage(drawn));
            m.tool = Tool::Orbit;
            if (!drawn.layer.empty()){
                stage->seek(drawn.replayFrom);
                stage->play();
            }else if (context.selection){
                context.selection->selectPath(drawn.path);
            }
            break;
        }
        case VvtGesture::Knot: {
            const bool vertical = io.KeyShift;
            vfx::VfxDocument next = m.startDoc;
            vfx::Path* path = next.paths.find(m.pathId);
            if (!path){
                m.endGesture();
                break;
            }
            if (m.inserted){
                size_t index = 0;
                vfxInsertPathKnot(*path, m.insertSegment, index);
            }
            if (vertical != m.vertical){
                // the lock changed: the drag goes on from where the knot is
                if (m.hasLast) m.knotStart = m.lastPoint;
                m.vertical = vertical;
                m.pressHit = m.knotStart;
                vfxKnotDragHit(m.knotStart, forward, vertical, rayOrigin, rayDirection, m.pressHit);
            }
            Vector3 hit;
            if (vfxKnotDragHit(m.knotStart, forward, vertical, rayOrigin, rayDirection, hit)){
                const Vector3 point = vfxDraggedPoint(m.knotStart, m.pressHit, hit, vertical);
                if ((!m.hasLast || !(point == m.lastPoint)) && vfxMovePathKnot(*path, m.knot, point)){
                    m.lastPoint = point;
                    m.hasLast = true;
                    if (!m.commitLive(next)) break;
                }
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m.endGesture();
            break;
        }
        case VvtGesture::Gizmo: {
            vfx::VfxDocument next = m.startDoc;
            const VvtGizmoHandle h = m.handle;
            std::string key;
            vfx::Value value;
            Vector3 compare;
            if (h >= VvtGizmoHandle::MoveX && h <= VvtGizmoHandle::MovePlane){
                Vector3 position = m.startPosition;
                if (h == VvtGizmoHandle::MovePlane){
                    if (io.KeyShift != m.vertical){
                        m.vertical = io.KeyShift;
                        m.startPosition = m.hasLastValue ? m.lastValue : m.startPosition;
                        m.pivot = m.startPosition;
                        m.pressHit = m.pivot;
                        vfxKnotDragHit(m.pivot, forward, m.vertical, rayOrigin, rayDirection, m.pressHit);
                        position = m.startPosition;
                    }
                    Vector3 hit;
                    if (vfxKnotDragHit(m.pivot, forward, m.vertical, rayOrigin, rayDirection, hit))
                        position = vfxDraggedPoint(m.startPosition, m.pressHit, hit, m.vertical);
                }else{
                    float s = 0.0f;
                    if (vfxClosestOnLine(m.pivot, m.axis, rayOrigin, rayDirection, s))
                        position = m.startPosition + m.axis * (s - m.axisPress);
                }
                key = "position";
                value = vfx::vector3Value(position);
                compare = position;
            }else if (h >= VvtGizmoHandle::RotateX && h <= VvtGizmoHandle::RotateZ){
                const float angle = std::atan2(mouse.y - place.centre.y, mouse.x - place.centre.x);
                m.turned += vvtWrapAngle(angle - m.lastAngle);
                m.lastAngle = angle;
                float degrees = vfxRingDegrees(m.turned, m.axis, forward);
                if (io.KeyShift) degrees = std::round(degrees / kVvtRotateSnap) * kVvtRotateSnap;
                const Vector3 rotation = vfxRotateEuler(m.startRotation, m.axis, degrees);
                key = "rotation";
                value = vfx::vector3Value(rotation);
                compare = rotation;
            }else{
                const VfxPlacementSize sizeKind = [&]{
                    const vfx::Layer* l = next.layers.find(m.layerId);
                    return l ? vfxPlacementSizeOf(*l) : VfxPlacementSize();
                }();
                if (sizeKind.kind == VfxSizeKind::None){
                    m.endGesture();
                    break;
                }
                float factor = 1.0f;
                Vector3 perAxis(1.0f, 1.0f, 1.0f);
                if (h == VvtGizmoHandle::ScaleAll){
                    factor = std::exp((mouse.x - m.pressMouse.x) * kVvtScalePerPx);
                    perAxis = Vector3(factor, factor, factor);
                }else{
                    float s = 0.0f;
                    if (std::fabs(m.axisPress) > 1e-4f && vfxClosestOnLine(m.pivot, m.axis, rayOrigin, rayDirection, s))
                        factor = std::max(0.01f, s / m.axisPress);
                    perAxis[(unsigned)((int)h - (int)VvtGizmoHandle::ScaleX)] = factor;
                }
                key = sizeKind.key;
                if (sizeKind.kind == VfxSizeKind::Vector){
                    const Vector3 size(m.startSize.x * perAxis.x, m.startSize.y * perAxis.y, m.startSize.z * perAxis.z);
                    value = vfx::vector3Value(size);
                    compare = size;
                }else{
                    const float scale = m.startScale * factor;
                    value = vfx::numberValue(scale);
                    compare = Vector3(scale, 0.0f, 0.0f);
                }
            }
            if (!m.hasLastValue || !(compare == m.lastValue)){
                m.lastValue = compare;
                m.hasLastValue = true;
                const vfx::FieldSetResult set = setLayerValue(next, m.layerId, key, value);
                if (set.ok && !m.commitLive(next)) break;
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m.endGesture();
            break;
        }
        case VvtGesture::Placement: {
            const float u = vfxNearestPathParameter(place.pathOnScreen, mouse);
            if (u >= 0.0f && (!m.hasLastValue || m.lastValue.x != u)){
                m.lastValue = Vector3(u, 0.0f, 0.0f);
                m.hasLastValue = true;
                vfx::VfxDocument next = m.startDoc;
                const char* key = m.placementHandle == VvtPlacementHandle::At ? "at" : m.placementHandle == VvtPlacementHandle::From ? "from" : "to";
                if (setLayerValue(next, m.layerId, key, vfx::numberValue(u)).ok && !m.commitLive(next)) break;
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m.endGesture();
            break;
        }
    }

    // ---- drawing
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->PushClipRect(min, max, true);
    const float line = Theme::dpi(2.0f);
    if (pathView.path){
        // the active path and its handles; dimmed while Draw Path has the pointer
        vvtPolyline(drawList, pathView.samplesOnScreen, drawing ? kVvtPathDim : kVvtPathColor, line);
        if (!drawing){
            for (size_t i = 0; i < pathView.midsOnScreen.size(); i++){
                if (!pathView.midsOnScreen[i].visible) continue;
                const bool hot = m.hoverPath.kind == VfxPathHandleKind::Midpoint && m.hoverPath.index == (int)i;
                drawList->AddCircleFilled(pathView.midsOnScreen[i].at, Theme::dpi(kVvtMidRadius), hot ? kVvtHover : kVvtPathDim);
            }
        }
        const int selectedKnot = context.selection ? context.selection->knot : -1;
        for (size_t i = 0; i < pathView.knotsOnScreen.size(); i++){
            if (!pathView.knotsOnScreen[i].visible) continue;
            const ImVec2 c = pathView.knotsOnScreen[i].at;
            const float r = Theme::dpi(kVvtKnotRadius);
            const bool hot = !drawing && m.hoverPath.kind == VfxPathHandleKind::Knot && m.hoverPath.index == (int)i;
            const ImU32 fill = (int)i == selectedKnot ? kVvtPathColor : kVvtInk;
            const ImU32 ring = hot ? kVvtHover : (drawing ? kVvtPathDim : kVvtPathColor);
            // the first knot is square, so the direction reads at a glance
            if (i == 0){
                drawList->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), fill, Theme::dpi(2.0f));
                drawList->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ring, Theme::dpi(2.0f), line);
            }else{
                drawList->AddCircleFilled(c, r, fill);
                drawList->AddCircle(c, r, ring, 0, line);
            }
        }
    }
    if (!drawing && place.path && !place.pathOnScreen.empty()){
        auto handle = [&](const VfxScreenPoint& p, VvtPlacementHandle which, const char* label){
            if (!p.visible) return;
            const bool hot = m.hoverPlacement == which || (m.gesture == VvtGesture::Placement && m.placementHandle == which);
            vvtDiamond(drawList, p.at, Theme::dpi(kVvtDiamondPx), hot ? kVvtHover : kVvtPlacement, IM_COL32(255, 255, 255, 255));
            if (label) drawList->AddText(ImVec2(p.at.x + Theme::dpi(9.0f), p.at.y - Theme::dpi(7.0f)), IM_COL32(255, 255, 255, 230), label);
        };
        if (place.mode == vfx::PlacementMode::Pinned){
            handle(place.at, VvtPlacementHandle::At, nullptr);
        }else{
            handle(place.from, VvtPlacementHandle::From, "From");
            handle(place.to, VvtPlacementHandle::To, "To");
        }
    }
    if (!drawing && place.gizmo){
        const ImVec2 c = place.centre;
        const float centre = Theme::dpi(kVvtCentrePx);
        auto colorOf = [&](VvtGizmoHandle h, int axis){
            const bool hot = m.hoverGizmo == h || (m.gesture == VvtGesture::Gizmo && m.handle == h);
            return hot ? kVvtHover : kVvtAxis[axis];
        };
        if (m.gizmoMode == VvtGizmoMode::Move){
            for (int i = 0; i < 3; i++){
                const ImU32 col = colorOf((VvtGizmoHandle)((int)VvtGizmoHandle::MoveX + i), i);
                drawList->AddLine(c, place.moveEnds[i], col, line * 1.25f);
                drawList->AddCircleFilled(place.moveEnds[i], Theme::dpi(4.5f), col);
            }
            const bool hot = m.hoverGizmo == VvtGizmoHandle::MovePlane || (m.gesture == VvtGesture::Gizmo && m.handle == VvtGizmoHandle::MovePlane);
            drawList->AddRectFilled(ImVec2(c.x - centre, c.y - centre), ImVec2(c.x + centre, c.y + centre), hot ? kVvtHover : IM_COL32(255, 255, 255, 140));
        }else if (m.gizmoMode == VvtGizmoMode::Rotate){
            for (int i = 0; i < 3; i++){
                const ImU32 col = colorOf((VvtGizmoHandle)((int)VvtGizmoHandle::RotateX + i), i);
                if (place.rings[i].size() > 1)
                    drawList->AddPolyline(place.rings[i].data(), (int)place.rings[i].size(), col, line);
            }
        }else{
            if (place.size.kind == VfxSizeKind::Vector){
                for (int i = 0; i < 3; i++){
                    const ImU32 col = colorOf((VvtGizmoHandle)((int)VvtGizmoHandle::ScaleX + i), i);
                    const ImVec2 e = place.scaleEnds[i];
                    const float b = Theme::dpi(4.5f);
                    drawList->AddLine(c, e, col, line * 1.25f);
                    drawList->AddRectFilled(ImVec2(e.x - b, e.y - b), ImVec2(e.x + b, e.y + b), col);
                }
            }
            if (place.size.kind != VfxSizeKind::None){
                const bool hot = m.hoverGizmo == VvtGizmoHandle::ScaleAll || (m.gesture == VvtGesture::Gizmo && m.handle == VvtGizmoHandle::ScaleAll);
                drawList->AddRectFilled(ImVec2(c.x - centre, c.y - centre), ImVec2(c.x + centre, c.y + centre), hot ? kVvtHover : IM_COL32(255, 255, 255, 170));
            }
        }
        for (int i = 0; i < 3; i++){
            const VvtGizmoMode mode = (VvtGizmoMode)i;
            const bool usable = mode != VvtGizmoMode::Scale || place.size.kind != VfxSizeKind::None;
            const bool on = m.gizmoMode == mode;
            const ImU32 fill = on ? IM_COL32(70, 120, 200, 230) : (m.hoverChip == i && usable ? IM_COL32(70, 70, 80, 230) : IM_COL32(30, 32, 38, 210));
            drawList->AddRectFilled(place.chipMin[i], place.chipMax[i], fill, Theme::dpi(3.0f));
            const char* label = vvtGizmoModeLabel(mode);
            const ImVec2 text = ImGui::CalcTextSize(label);
            const ImVec2 at((place.chipMin[i].x + place.chipMax[i].x - text.x) * 0.5f, (place.chipMin[i].y + place.chipMax[i].y - text.y) * 0.5f);
            drawList->AddText(at, usable ? IM_COL32(235, 235, 235, 255) : IM_COL32(130, 130, 130, 255), label);
        }
    }
    if (drawing){
        if (depthShown){
            const bool hot = m.hoverDepth || m.gesture == VvtGesture::Depth;
            drawList->AddLine(pivotOnScreen, depthOnScreen, IM_COL32(255, 255, 255, 120), line * 0.75f);
            drawList->AddCircleFilled(depthOnScreen, Theme::dpi(kVvtKnotRadius), hot ? kVvtHover : kVvtStroke);
            drawList->AddCircle(depthOnScreen, Theme::dpi(kVvtKnotRadius), IM_COL32(255, 255, 255, 230), 0, line * 0.75f);
        }
        if (m.gesture == VvtGesture::Stroke)
            vvtPolyline(drawList, vvtProject(*stage, m.samples), kVvtStroke, Theme::dpi(2.5f));
    }
    drawList->PopClipRect();

    if (hovered && !drawing && (m.hoverPath.kind != VfxPathHandleKind::None || m.hoverGizmo != VvtGizmoHandle::None ||
                                m.hoverPlacement != VvtPlacementHandle::None || m.hoverChip >= 0))
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    // Draw Path owns the pointer (it pans and zooms itself); Orbit only over a handle or in a drag
    if (drawing)
        return true;
    return m.gesture != VvtGesture::None || m.hoverPath.kind != VfxPathHandleKind::None || m.hoverGizmo != VvtGizmoHandle::None ||
           m.hoverPlacement != VvtPlacementHandle::None || m.hoverChip >= 0;
}

}  // namespace jasperengine::editor::vfxedit
