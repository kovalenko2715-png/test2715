// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "FieldGizmoView.h"

#include "FieldGizmos.h"
#include "Project.h"
#include "Theme.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "component/GridComponent.h"
#include "component/ScriptComponent.h"
#include "math/AABB.h"
#include "math/Plane.h"
#include "math/Ray.h"
#include "render/SceneRender.h"
#include "scenetool/SceneTool.h"
#include "util/UIProbe.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>
#include <string>
#include <unordered_set>
#include <variant>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // a handle of the selected objects' points: where it was drawn last frame (screen pixels)
    struct FieldGizmoHandle {
        FieldGizmoSource source;
        uint32_t element = 0;
        Vector2 screen;
        Vector3 origin;
        FieldGizmoPlane plane;
        bool vec3 = false;
    };

    struct FieldGizmoDrag {
        bool active = false;
        bool moved = false;
        FieldGizmoHandle handle;
        ScriptPropertyList original;
        Vector3 planePoint;
        Entity gridEntity = NULL_ENTITY;
    };

    struct FieldGizmoViewState {
        FieldGizmoSet set;
        FieldGizmoScreen screen;
        std::vector<FieldGizmoHandle> handles;
        ImVec2 canvasMin = ImVec2(0.0f, 0.0f);
        ImVec2 engineScale = ImVec2(1.0f, 1.0f);
        FieldGizmoDrag drag;
    };

    std::map<uint32_t, FieldGizmoViewState>& fieldGizmoViews() {
        static std::map<uint32_t, FieldGizmoViewState> views;
        return views;
    }

    ImU32 fieldGizmoImColor(const Vector4& c, float alpha = 1.0f) {
        return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * alpha));
    }

    ImVec2 fieldGizmoVec(const Vector2& v) {
        return ImVec2(v.x, v.y);
    }

    // the stored property a gizmo shows, when it is still that property
    ScriptProperty* fieldGizmoProperty(Scene* scene, const FieldGizmoSource& source) {
        ScriptComponent* component = scene ? scene->findComponent<ScriptComponent>(source.entity) : nullptr;
        if (!component || source.scriptIndex >= component->scripts.size()) return nullptr;
        ScriptEntry& entry = component->scripts[source.scriptIndex];
        if (source.propertyIndex >= entry.properties.size()) return nullptr;
        return &entry.properties[source.propertyIndex];
    }

    // what the Inspector's script rows do after an edit: the value reaches a C++ script's member
    void fieldGizmoSyncMember(Project* project, uint32_t sceneId, Entity entity, uint32_t scriptIndex, const std::string& name) {
        SceneProject* sceneProject = project->getScene(sceneId);
        ScriptComponent* component = sceneProject && sceneProject->scene ? sceneProject->scene->findComponent<ScriptComponent>(entity) : nullptr;
        if (!component || scriptIndex >= component->scripts.size()) return;
        for (ScriptProperty& property : component->scripts[scriptIndex].properties) {
            if (property.name == name) {
                property.syncToMember();
                return;
            }
        }
    }

    void fieldGizmoArrow(ImDrawList* list, const FieldGizmoScreen::Arrow& arrow, float thickness) {
        const ImU32 color = fieldGizmoImColor(arrow.color);
        const ImVec2 from = fieldGizmoVec(arrow.from), to = fieldGizmoVec(arrow.to);
        const float dx = to.x - from.x, dy = to.y - from.y;
        const float length = std::sqrt(dx * dx + dy * dy);
        if (length < 1.0f) return;
        list->AddLine(from, to, color, thickness);
        const float head = std::min(Theme::dpi(10.0f), length * 0.5f);
        const float ux = dx / length, uy = dy / length;
        const ImVec2 base(to.x - ux * head, to.y - uy * head);
        const float wing = head * 0.5f;
        list->AddTriangleFilled(to, ImVec2(base.x - uy * wing, base.y + ux * wing), ImVec2(base.x + uy * wing, base.y - ux * wing), color);
    }

    // the object's frame in its tint: its bounds on screen, or a square at its position without any
    void fieldGizmoFrame(ImDrawList* list, SceneProject& sceneProject, const FieldGizmoFrame& frame, const FieldGizmoProjector& toScreen) {
        const ImU32 color = fieldGizmoImColor(frame.color);
        const AABB box = sceneProject.sceneRender->getEntitiesAABB({frame.entity});
        if (!box.isNull() && box.isFinite()) {
            ImVec2 lo(FLT_MAX, FLT_MAX), hi(-FLT_MAX, -FLT_MAX);
            const Vector3* corners = box.getCorners();
            bool all = true;
            for (int i = 0; i < 8 && all; i++) {
                Vector2 screen;
                all = toScreen(corners[i], screen);
                lo = ImVec2(std::min(lo.x, screen.x), std::min(lo.y, screen.y));
                hi = ImVec2(std::max(hi.x, screen.x), std::max(hi.y, screen.y));
            }
            if (all && hi.x - lo.x >= 2.0f && hi.y - lo.y >= 2.0f) {
                list->AddRect(lo, hi, color, 0.0f, 0, Theme::dpi(1.5f));
                return;
            }
        }
        Vector2 at;
        if (!toScreen(frame.at, at)) return;
        const float half = Theme::dpi(9.0f);
        list->AddRect(ImVec2(at.x - half, at.y - half), ImVec2(at.x + half, at.y + half), color, 0.0f, 0, Theme::dpi(1.5f));
    }

    void fieldGizmoLabel(ImDrawList* list, const FieldGizmoSet& set, const FieldGizmoScreen::Text& text) {
        const FieldGizmoLabel& label = set.labels[text.label];
        const ImVec2 size = ImGui::CalcTextSize(label.text.c_str());
        const float pad = Theme::dpi(3.0f);
        const ImVec2 min(text.at.x - size.x * 0.5f - pad, text.at.y + Theme::dpi(12.0f) + label.line * (size.y + pad * 2.0f + Theme::dpi(1.0f)));
        const ImVec2 max(min.x + size.x + pad * 2.0f, min.y + size.y + pad * 2.0f);
        list->AddRectFilled(min, max, IM_COL32(20, 22, 26, 200), Theme::dpi(3.0f));
        list->AddText(ImVec2(min.x + pad, min.y + pad), fieldGizmoImColor(label.color), label.text.c_str());
    }

}

void FieldGizmoView::draw(Project* project, SceneProject& sceneProject, ImVec2 canvasMin, ImVec2 engineScale) {
    auto& views = fieldGizmoViews();
    const uint32_t sceneId = sceneProject.id;
    const bool dragging = isDragging(sceneId);
    if (!sceneProject.scene || !sceneProject.sceneRender || sceneProject.playState != ScenePlayState::STOPPED) {
        if (!dragging) views.erase(sceneId);
        return;
    }
    const bool all = sceneProject.displaySettings.fieldGizmos;
    const std::vector<Entity> selected = project->getSelectedEntities(sceneId);
    // R91: with Field Gizmos off and nothing selected nothing is read
    if (!all && selected.empty() && !dragging) {
        views.erase(sceneId);
        return;
    }

    FieldGizmoViewState& state = views[sceneId];
    state.canvasMin = canvasMin;
    state.engineScale = engineScale;
    FieldGizmos::gather(sceneProject.scene, selected, all, FieldGizmos::projectAttributes(project), state.set);
    SceneRender* render = sceneProject.sceneRender;
    const FieldGizmoProjector toScreen = [render, canvasMin, engineScale](const Vector3& world, Vector2& screen) {
        Vector2 engine;
        if (!render->worldToScreen(world, engine)) return false;
        screen = Vector2(canvasMin.x + engine.x / engineScale.x, canvasMin.y + engine.y / engineScale.y);
        return true;
    };
    FieldGizmos::project(state.set, toScreen, state.screen);

    ImDrawList* list = ImGui::GetWindowDrawList();
    const float thickness = Theme::dpi(1.5f);
    const FieldGizmoScreen& screen = state.screen;

    // by kind: strokes (circles, rectangles, paths), arrows, the points, frames, labels, then the
    // handles and the error marks over everything
    static std::vector<ImVec2> fieldGizmoStrokeBuffer;
    for (const FieldGizmoScreen::Stroke& stroke : screen.strokes) {
        fieldGizmoStrokeBuffer.resize(stroke.count);
        for (uint32_t i = 0; i < stroke.count; i++) fieldGizmoStrokeBuffer[i] = fieldGizmoVec(screen.points[stroke.first + i]);
        list->AddPolyline(fieldGizmoStrokeBuffer.data(), static_cast<int>(stroke.count), fieldGizmoImColor(stroke.color), thickness,
                          stroke.closed ? ImDrawFlags_Closed : ImDrawFlags_None);
    }
    for (const FieldGizmoScreen::Arrow& arrow : screen.arrows) fieldGizmoArrow(list, arrow, thickness);
    const float dot = Theme::dpi(3.0f);
    for (const FieldGizmoScreen::Dot& point : screen.dots) list->AddCircleFilled(fieldGizmoVec(point.at), dot, fieldGizmoImColor(point.color));
    for (const FieldGizmoFrame& frame : state.set.frames) fieldGizmoFrame(list, sceneProject, frame, toScreen);
    for (const FieldGizmoScreen::Text& text : screen.texts) fieldGizmoLabel(list, state.set, text);

    // R46: the selected objects' points take handles (not while a Scene-view tool owns the view)
    state.handles.clear();
    if (!selected.empty() && !SceneTools::active(sceneId)) {
        const std::unordered_set<Entity> selectedSet(selected.begin(), selected.end());
        const float half = Theme::dpi(4.5f);
        for (const FieldGizmoPolyline& line : state.set.polylines) {
            if (!selectedSet.count(line.source.entity)) continue;
            const ScriptProperty* property = fieldGizmoProperty(sceneProject.scene, line.source);
            for (uint32_t i = 0; i < line.count; i++) {
                Vector2 at;
                if (!toScreen(state.set.points[line.first + i], at)) continue;
                const bool held = state.drag.active && state.drag.handle.source.entity == line.source.entity &&
                                  state.drag.handle.source.scriptIndex == line.source.scriptIndex &&
                                  state.drag.handle.source.propertyIndex == line.source.propertyIndex && state.drag.handle.element == i;
                const ImVec2 min(at.x - half, at.y - half), max(at.x + half, at.y + half);
                list->AddRectFilled(min, max, held ? fieldGizmoImColor(line.color) : IM_COL32(245, 245, 245, 240));
                list->AddRect(min, max, fieldGizmoImColor(line.color), 0.0f, 0, Theme::dpi(1.5f));
                state.handles.push_back(FieldGizmoHandle{line.source, i, at, line.origin, line.plane, line.vec3});
                if (property && UIProbe::enabled()) {
                    UIProbe::rect("scene.fieldHandle." + property->name + "." + std::to_string(i), min.x, min.y, max.x, max.y);
                }
            }
        }
    }

    // R45: the error marks, which no setting hides; hovering one lists its issues
    const float mark = Theme::dpi(7.0f);
    const ImVec2 mouse = ImGui::GetMousePos();
    for (const FieldGizmoScreen::Mark& found : screen.marks) {
        const FieldGizmoError& error = state.set.errors[found.error];
        const ImVec2 centre(found.at.x + mark * 1.4f, found.at.y - mark * 1.4f);
        list->AddCircleFilled(centre, mark, IM_COL32(230, 60, 60, 245));
        list->AddCircle(centre, mark, IM_COL32(255, 255, 255, 230), 0, Theme::dpi(1.0f));
        const ImVec2 bang = ImGui::CalcTextSize("!");
        list->AddText(ImVec2(centre.x - bang.x * 0.5f, centre.y - bang.y * 0.5f), IM_COL32(255, 255, 255, 255), "!");
        if (UIProbe::enabled()) {
            UIProbe::rect("scene.fieldError." + sceneProject.scene->getEntityName(error.entity), centre.x - mark, centre.y - mark,
                          centre.x + mark, centre.y + mark);
        }
        const float mx = mouse.x - centre.x, my = mouse.y - centre.y;
        if (ImGui::IsWindowHovered() && mx * mx + my * my <= mark * mark) {
            std::string text = sceneProject.scene->getEntityName(error.entity);
            for (const ScriptPropertyIssue& issue : error.issues) text += "\n" + issue.message + ": " + issue.fix;
            ImGui::SetTooltip("%s", text.c_str());
        }
    }
}

bool FieldGizmoView::mousePress(Project* project, SceneProject* sceneProject, float x, float y) {
    (void)project;
    auto& views = fieldGizmoViews();
    auto it = views.find(sceneProject->id);
    if (it == views.end() || it->second.handles.empty() || SceneTools::active(sceneProject->id)) return false;
    FieldGizmoViewState& state = it->second;
    const Vector2 at(state.canvasMin.x + x / state.engineScale.x, state.canvasMin.y + y / state.engineScale.y);
    const float grab = Theme::dpi(7.0f);
    const FieldGizmoHandle* best = nullptr;
    float bestDistance = grab * grab;
    for (const FieldGizmoHandle& handle : state.handles) {
        const float dx = handle.screen.x - at.x, dy = handle.screen.y - at.y;
        const float distance = dx * dx + dy * dy;
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = &handle;
        }
    }
    if (!best) return false;
    const ScriptProperty* property = fieldGizmoProperty(sceneProject->scene, best->source);
    const ScriptPropertyList* list = property ? std::get_if<ScriptPropertyList>(&property->value) : nullptr;
    if (!list || best->element >= list->items.size()) return false;

    FieldGizmoDrag& drag = state.drag;
    drag = FieldGizmoDrag();
    drag.active = true;
    drag.handle = *best;
    drag.original = *list;
    drag.planePoint = FieldGizmos::pointToWorld(best->origin, best->plane, list->items[best->element]);
    FieldGizmos::nearestGrid(sceneProject->scene, best->source.entity, &drag.gridEntity);
    return true;
}

void FieldGizmoView::mouseDrag(Project* project, SceneProject* sceneProject, float x, float y, bool freeMove) {
    (void)project;
    auto& views = fieldGizmoViews();
    auto it = views.find(sceneProject->id);
    if (it == views.end() || !it->second.drag.active || !sceneProject->sceneRender) return;
    FieldGizmoDrag& drag = it->second.drag;
    ScriptProperty* property = fieldGizmoProperty(sceneProject->scene, drag.handle.source);
    ScriptPropertyList* list = property ? std::get_if<ScriptPropertyList>(&property->value) : nullptr;
    if (!list || drag.handle.element >= list->items.size()) return;

    // the pointer on the plane through the point (the Grid's plane, at the point's height)
    const Vector3 normal = drag.handle.plane.u.crossProduct(drag.handle.plane.v);
    const Ray ray = sceneProject->sceneRender->screenToRay(x, y);
    const RayReturn hit = ray.intersects(Plane(normal, drag.planePoint));
    if (!hit) return;
    Vector3 world = hit.point;
    const GridComponent* grid = drag.gridEntity != NULL_ENTITY ? sceneProject->scene->findComponent<GridComponent>(drag.gridEntity) : nullptr;
    if (!freeMove && grid) world = FieldGizmos::snapToCellCenter(sceneProject->scene, drag.gridEntity, *grid, world);
    const ScriptPropertyElement element = FieldGizmos::worldToPoint(drag.handle.origin, drag.handle.plane, drag.handle.vec3, world);
    if (list->items[drag.handle.element] == element) return;
    // live in the stored value until the release, which makes the one undo step
    list->items[drag.handle.element] = element;
    drag.moved = true;
}

void FieldGizmoView::mouseRelease(Project* project, SceneProject* sceneProject) {
    auto& views = fieldGizmoViews();
    auto it = views.find(sceneProject->id);
    if (it == views.end() || !it->second.drag.active) return;
    FieldGizmoDrag drag = std::move(it->second.drag);
    it->second.drag = FieldGizmoDrag();
    ScriptProperty* property = fieldGizmoProperty(sceneProject->scene, drag.handle.source);
    ScriptPropertyList* list = property ? std::get_if<ScriptPropertyList>(&property->value) : nullptr;
    if (!drag.moved || !list) return;
    const ScriptPropertyList moved = *list;
    *list = drag.original;
    if (moved == drag.original) return;
    const uint32_t sceneId = sceneProject->id;
    const Entity entity = drag.handle.source.entity;
    const uint32_t scriptIndex = drag.handle.source.scriptIndex;
    const std::string name = property->name;
    auto* cmd = new PropertyCmd<ScriptPropertyList>(project, sceneId, entity, ComponentType::ScriptComponent,
        "scripts[" + std::to_string(scriptIndex) + "]." + name, moved,
        [project, sceneId, entity, scriptIndex, name]() { fieldGizmoSyncMember(project, sceneId, entity, scriptIndex, name); });
    CommandHandle::get(sceneId)->addCommandNoMerge(cmd);
}

bool FieldGizmoView::cancelDrag(Project* project, SceneProject* sceneProject) {
    (void)project;
    auto& views = fieldGizmoViews();
    auto it = views.find(sceneProject->id);
    if (it == views.end() || !it->second.drag.active) return false;
    FieldGizmoDrag drag = std::move(it->second.drag);
    it->second.drag = FieldGizmoDrag();
    if (ScriptProperty* property = fieldGizmoProperty(sceneProject->scene, drag.handle.source)) {
        if (std::holds_alternative<ScriptPropertyList>(property->value)) property->value = drag.original;
    }
    return true;
}

bool FieldGizmoView::isDragging(uint32_t sceneId) {
    auto& views = fieldGizmoViews();
    auto it = views.find(sceneId);
    return it != views.end() && it->second.drag.active;
}
