// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "ZoneGizmoView.h"

#include "ZoneGizmos.h"
#include "Project.h"
#include "Theme.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "component/AmbienceZoneComponent.h"
#include "component/AudioReverbZoneComponent.h"
#include "math/Ray.h"
#include "render/SceneRender.h"
#include "scenetool/SceneTool.h"
#include "util/UIProbe.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // a handle as drawn last frame (screen pixels)
    struct ZoneGizmoScreenHandle {
        ZoneGizmoHandle handle;
        Vector2 screen;
    };

    struct ZoneGizmoDrag {
        bool active = false;
        bool moved = false;
        ZoneGizmoHandle handle;
        // the stored value before the drag: a radius or a distance, or a box's size
        float original = 0.0f;
        Vector3 originalSize;
    };

    struct ZoneGizmoViewState {
        ZoneGizmoSet set;
        std::vector<ZoneGizmoScreenHandle> handles;
        std::vector<Vector3> segments;
        ImVec2 canvasMin = ImVec2(0.0f, 0.0f);
        ImVec2 engineScale = ImVec2(1.0f, 1.0f);
        ZoneGizmoDrag drag;
    };

    std::map<uint32_t, ZoneGizmoViewState>& zoneGizmoViews() {
        static std::map<uint32_t, ZoneGizmoViewState> views;
        return views;
    }

    ImU32 zoneGizmoColor(const Vector4& c) {
        return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w));
    }

    // the stored value a handle sets, read (size: the box's whole size)
    bool zoneGizmoRead(Scene* scene, const ZoneGizmoHandle& handle, float& value, Vector3& size) {
        if (!scene || !scene->isEntityCreated(handle.entity)) return false;
        if (handle.component() == ComponentType::AmbienceZoneComponent) {
            const AmbienceZoneComponent* zone = scene->findComponent<AmbienceZoneComponent>(handle.entity);
            if (!zone) return false;
            value = zone->radius;
            size = zone->size;
            return true;
        }
        const AudioReverbZoneComponent* reverb = scene->findComponent<AudioReverbZoneComponent>(handle.entity);
        if (!reverb) return false;
        value = handle.kind == ZoneGizmoKind::ReverbMin ? reverb->minDistance : reverb->maxDistance;
        return true;
    }

    // live in the component until the release, which makes the one undo step
    void zoneGizmoWrite(Scene* scene, const ZoneGizmoHandle& handle, float value, const Vector3& size) {
        if (!scene || !scene->isEntityCreated(handle.entity)) return;
        if (AmbienceZoneComponent* zone = scene->findComponent<AmbienceZoneComponent>(handle.entity);
                zone && handle.component() == ComponentType::AmbienceZoneComponent) {
            if (handle.kind == ZoneGizmoKind::AmbienceSphere) zone->radius = value;
            else zone->size = size;
            return;
        }
        if (AudioReverbZoneComponent* reverb = scene->findComponent<AudioReverbZoneComponent>(handle.entity)) {
            if (handle.kind == ZoneGizmoKind::ReverbMin) reverb->minDistance = value;
            else reverb->maxDistance = value;
        }
    }

    bool zoneGizmoSameHandle(const ZoneGizmoHandle& a, const ZoneGizmoHandle& b) {
        return a.entity == b.entity && a.kind == b.kind && a.axis == b.axis && a.sign == b.sign;
    }

}

void ZoneGizmoView::draw(Project* project, SceneProject& sceneProject, ImVec2 canvasMin, ImVec2 engineScale) {
    auto& views = zoneGizmoViews();
    const uint32_t sceneId = sceneProject.id;
    const bool dragging = isDragging(sceneId);
    if (!sceneProject.scene || !sceneProject.sceneRender || sceneProject.playState != ScenePlayState::STOPPED) {
        if (!dragging) views.erase(sceneId);
        return;
    }
    const std::vector<Entity> selected = project->getSelectedEntities(sceneId);
    if (selected.empty() && !dragging) {
        views.erase(sceneId);
        return;
    }
    ZoneGizmoViewState& state = views[sceneId];
    state.canvasMin = canvasMin;
    state.engineScale = engineScale;
    ZoneGizmos::gather(sceneProject.scene, selected, sceneProject.sceneType == SceneType::SCENE_2D, state.set);
    state.handles.clear();
    if (state.set.shapes.empty()) return;

    SceneRender* render = sceneProject.sceneRender;
    auto toScreen = [render, canvasMin, engineScale](const Vector3& world, ImVec2& screen) {
        Vector2 engine;
        if (!render->worldToScreen(world, engine)) return false;
        screen = ImVec2(canvasMin.x + engine.x / engineScale.x, canvasMin.y + engine.y / engineScale.y);
        return true;
    };

    ImDrawList* list = ImGui::GetWindowDrawList();
    const float thickness = Theme::dpi(1.5f);
    for (const ZoneGizmoShape& shape : state.set.shapes) {
        state.segments.clear();
        ZoneGizmos::outline(shape, state.segments);
        const ImU32 color = zoneGizmoColor(shape.color);
        for (size_t i = 0; i + 1 < state.segments.size(); i += 2) {
            ImVec2 a, b;
            if (toScreen(state.segments[i], a) && toScreen(state.segments[i + 1], b)) list->AddLine(a, b, color, thickness);
        }
    }

    // the handles, over the shapes (not while a Scene-view tool owns the view)
    if (SceneTools::active(sceneId)) return;
    const float half = Theme::dpi(4.5f);
    for (const ZoneGizmoHandle& handle : state.set.handles) {
        ImVec2 at;
        if (!toScreen(handle.position, at)) continue;
        const bool held = state.drag.active && zoneGizmoSameHandle(state.drag.handle, handle);
        const ImVec2 min(at.x - half, at.y - half), max(at.x + half, at.y + half);
        list->AddRectFilled(min, max, held ? zoneGizmoColor(handle.color) : IM_COL32(245, 245, 245, 240));
        list->AddRect(min, max, zoneGizmoColor(handle.color), 0.0f, 0, thickness);
        state.handles.push_back(ZoneGizmoScreenHandle{handle, Vector2(at.x, at.y)});
        if (UIProbe::enabled()) {
            UIProbe::rect("scene.zoneHandle." + sceneProject.scene->getEntityName(handle.entity) + "." + handle.name(), min.x, min.y, max.x, max.y);
        }
    }
}

bool ZoneGizmoView::mousePress(Project* project, SceneProject* sceneProject, float x, float y) {
    (void)project;
    auto& views = zoneGizmoViews();
    auto it = views.find(sceneProject->id);
    if (it == views.end() || it->second.handles.empty() || SceneTools::active(sceneProject->id)) return false;
    ZoneGizmoViewState& state = it->second;
    const Vector2 at(state.canvasMin.x + x / state.engineScale.x, state.canvasMin.y + y / state.engineScale.y);
    const float grab = Theme::dpi(7.0f);
    const ZoneGizmoScreenHandle* best = nullptr;
    float bestDistance = grab * grab;
    for (const ZoneGizmoScreenHandle& handle : state.handles) {
        const float dx = handle.screen.x - at.x, dy = handle.screen.y - at.y;
        const float distance = dx * dx + dy * dy;
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = &handle;
        }
    }
    if (!best) return false;
    ZoneGizmoDrag drag;
    if (!zoneGizmoRead(sceneProject->scene, best->handle, drag.original, drag.originalSize)) return false;
    drag.active = true;
    drag.handle = best->handle;
    state.drag = drag;
    return true;
}

void ZoneGizmoView::mouseDrag(Project* project, SceneProject* sceneProject, float x, float y) {
    (void)project;
    auto& views = zoneGizmoViews();
    auto it = views.find(sceneProject->id);
    if (it == views.end() || !it->second.drag.active || !sceneProject->sceneRender) return;
    ZoneGizmoDrag& drag = it->second.drag;
    const Ray ray = sceneProject->sceneRender->screenToRay(x, y);
    float value = ZoneGizmos::valueFor(drag.handle, ZoneGizmos::distanceAlong(drag.handle, ray));
    // a Reverb Zone's distances stay ordered: min up to max, max down to min
    if (const AudioReverbZoneComponent* reverb = sceneProject->scene->findComponent<AudioReverbZoneComponent>(drag.handle.entity);
            reverb && drag.handle.component() == ComponentType::AudioReverbZoneComponent) {
        if (drag.handle.kind == ZoneGizmoKind::ReverbMin) value = std::min(value, reverb->maxDistance);
        else value = std::max(value, reverb->minDistance);
    }
    float current = 0.0f;
    Vector3 size;
    if (!zoneGizmoRead(sceneProject->scene, drag.handle, current, size)) return;
    if (drag.handle.kind == ZoneGizmoKind::AmbienceBox) {
        if (size[(unsigned)drag.handle.axis] == value) return;
        size[(unsigned)drag.handle.axis] = value;
    } else if (current == value) {
        return;
    }
    zoneGizmoWrite(sceneProject->scene, drag.handle, value, size);
    drag.moved = true;
}

void ZoneGizmoView::mouseRelease(Project* project, SceneProject* sceneProject) {
    auto& views = zoneGizmoViews();
    auto it = views.find(sceneProject->id);
    if (it == views.end() || !it->second.drag.active) return;
    const ZoneGizmoDrag drag = it->second.drag;
    it->second.drag = ZoneGizmoDrag();
    float value = 0.0f;
    Vector3 size;
    if (!drag.moved || !zoneGizmoRead(sceneProject->scene, drag.handle, value, size)) return;
    // back to where it was: the command applies the new value, and its undo this one
    zoneGizmoWrite(sceneProject->scene, drag.handle, drag.original, drag.originalSize);
    const uint32_t sceneId = sceneProject->id;
    Command* cmd = nullptr;
    if (drag.handle.kind == ZoneGizmoKind::AmbienceBox) {
        if (size == drag.originalSize) return;
        cmd = new PropertyCmd<Vector3>(project, sceneId, drag.handle.entity, drag.handle.component(), drag.handle.property(), size);
    } else {
        if (value == drag.original) return;
        cmd = new PropertyCmd<float>(project, sceneId, drag.handle.entity, drag.handle.component(), drag.handle.property(), value);
    }
    CommandHandle::get(sceneId)->addCommandNoMerge(cmd);
}

bool ZoneGizmoView::cancelDrag(Project* project, SceneProject* sceneProject) {
    (void)project;
    auto& views = zoneGizmoViews();
    auto it = views.find(sceneProject->id);
    if (it == views.end() || !it->second.drag.active) return false;
    const ZoneGizmoDrag drag = it->second.drag;
    it->second.drag = ZoneGizmoDrag();
    zoneGizmoWrite(sceneProject->scene, drag.handle, drag.original, drag.originalSize);
    return true;
}

bool ZoneGizmoView::isDragging(uint32_t sceneId) {
    auto& views = zoneGizmoViews();
    auto it = views.find(sceneId);
    return it != views.end() && it->second.drag.active;
}
