// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "scenetool/ReferencePickTool.h"

#include "Project.h"
#include "Theme.h"
#include "command/CommandHandle.h"
#include "command/type/MultiPropertyCmd.h"
#include "component/ScriptComponent.h"
#include "level/LevelQueries.h"
#include "external/IconsFontAwesome6.h"
#include "math/AABB.h"
#include "render/SceneRender.h"
#include "util/ScriptReferences.h"
#include "util/UIProbe.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <functional>
#include <memory>
#include <variant>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    ScriptProperty* referencePickProperty(Scene* scene, Entity entity, uint32_t scriptIndex, const std::string& name) {
        ScriptComponent* component = scene ? scene->findComponent<ScriptComponent>(entity) : nullptr;
        if (!component || scriptIndex >= component->scripts.size()) return nullptr;
        for (ScriptProperty& property : component->scripts[scriptIndex].properties) {
            if (property.name == name) return &property;
        }
        return nullptr;
    }

    // a C++ script's member gets the new value, as after the Inspector's edits
    void referencePickSync(Project* project, uint32_t sceneId, Entity entity, uint32_t scriptIndex, const std::string& name) {
        SceneProject* sceneProject = project->getScene(sceneId);
        if (ScriptProperty* property = referencePickProperty(sceneProject ? sceneProject->scene : nullptr, entity, scriptIndex, name)) {
            property->syncToMember();
        }
    }

}

ReferencePickTool::ReferencePickTool(Project* project, uint32_t sceneId, std::vector<Entity> referrers, uint32_t scriptIndex,
                                     std::string property, int element)
    : project(project), sceneId(sceneId), referrers(std::move(referrers)), scriptIndex(scriptIndex), property(std::move(property)),
      element(element) {}

bool ReferencePickTool::available(const SceneProject& sceneProject) const {
    // assigned, cancelled, Play (no edit would be saved), or the referrer gone (deleted, undone)
    return !finished && sceneProject.playState == ScenePlayState::STOPPED && sceneProject.scene && !referrers.empty() &&
           referencePickProperty(sceneProject.scene, referrers.front(), scriptIndex, property) != nullptr;
}

std::vector<Entity> ReferencePickTool::targets() const {
    std::vector<Entity> out;
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject || !sceneProject->scene || referrers.empty()) return out;
    const ScriptProperty* declared = referencePickProperty(sceneProject->scene, referrers.front(), scriptIndex, property);
    if (!declared) return out;
    for (Entity entity : sceneProject->entities) {
        if (std::find(referrers.begin(), referrers.end(), entity) != referrers.end()) continue;
        if (ScriptReferences::isValidTarget(sceneProject->scene, entity, declared->ptrTypeName)) out.push_back(entity);
    }
    return out;
}

Entity ReferencePickTool::ringAt(float x, float y) const {
    const ImVec2 at = SceneTools::canvasToScreen(sceneId, x, y);
    Entity best = NULL_ENTITY;
    float bestRadius = FLT_MAX;
    for (const Ring& ring : rings) {
        const float dx = at.x - ring.centre.x, dy = at.y - ring.centre.y;
        // the innermost ring under the pointer: a small object over a big one stays pickable
        if (dx * dx + dy * dy <= ring.radius * ring.radius && ring.radius < bestRadius) {
            bestRadius = ring.radius;
            best = ring.entity;
        }
    }
    return best;
}

SceneToolPress ReferencePickTool::press(const SceneToolEvent& event) {
    // the press is the pick's either way: nothing gets selected while it is up
    pressed = finished ? NULL_ENTITY : ringAt(event.x, event.y);
    return SceneToolPress::Captured;
}

void ReferencePickTool::release(const SceneToolEvent& event) {
    if (pressed == NULL_ENTITY || finished) return;
    const Entity target = ringAt(event.x, event.y);
    if (target != pressed) {
        pressed = NULL_ENTITY;
        return;
    }
    assign(target);
    pressed = NULL_ENTITY;
    // the view deactivates the tool next frame (available): it is still in use this frame
    finished = true;
}

void ReferencePickTool::hover(const SceneToolEvent& event) {
    hovered = finished ? NULL_ENTITY : ringAt(event.x, event.y);
}

bool ReferencePickTool::key(ImGuiKey key, const SceneToolEvent&) {
    if (key != ImGuiKey_Escape) return false;
    finished = true;
    return true;
}

void ReferencePickTool::assign(Entity target) {
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject || !sceneProject->scene) return;
    auto multi = std::make_unique<MultiPropertyCmd>();
    const std::string id = "scripts[" + std::to_string(scriptIndex) + "]." + property;
    for (Entity referrer : referrers) {
        const ScriptProperty* current = referencePickProperty(sceneProject->scene, referrer, scriptIndex, property);
        if (!current) continue;
        Project* owner = project;
        const uint32_t scene = sceneId;
        const uint32_t script = scriptIndex;
        const std::string name = property;
        const std::function<void()> sync = [owner, scene, referrer, script, name]() { referencePickSync(owner, scene, referrer, script, name); };
        const EntityReference reference{target, 0};
        if (element < 0 && current->type == ScriptPropertyType::EntityReference) {
            multi->addPropertyCmd<EntityReference>(project, sceneId, referrer, ComponentType::ScriptComponent, id, reference, sync);
        } else if (const ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&current->value);
                   list && element >= 0 && static_cast<size_t>(element) < list->items.size() &&
                   current->elementType == ScriptPropertyType::EntityReference) {
            ScriptPropertyList edited = *list;
            edited.items[static_cast<size_t>(element)] = reference;
            multi->addPropertyCmd<ScriptPropertyList>(project, sceneId, referrer, ComponentType::ScriptComponent, id, edited, sync);
        }
    }
    if (!multi->empty()) CommandHandle::get(sceneId)->addCommandNoMerge(multi.release());
}

void ReferencePickTool::drawOverlay(SceneRender& render, ImDrawList& list) {
    rings.clear();
    SceneProject* sceneProject = project->getScene(sceneId);
    if (finished || !sceneProject || !sceneProject->scene) return;
    const float minimum = Theme::dpi(12.0f);
    const float margin = Theme::dpi(4.0f);
    for (Entity entity : targets()) {
        // around what the object draws, or its position when it draws nothing
        ImVec2 lo(FLT_MAX, FLT_MAX), hi(-FLT_MAX, -FLT_MAX);
        bool placed = false;
        const AABB box = render.getEntitiesAABB({entity});
        if (!box.isNull() && box.isFinite()) {
            const Vector3* corners = box.getCorners();
            placed = true;
            for (int i = 0; i < 8 && placed; i++) {
                ImVec2 screen;
                placed = SceneTools::worldToScreen(sceneId, render, corners[i], screen);
                lo = ImVec2(std::min(lo.x, screen.x), std::min(lo.y, screen.y));
                hi = ImVec2(std::max(hi.x, screen.x), std::max(hi.y, screen.y));
            }
        }
        if (!placed) {
            ImVec2 screen;
            if (!levels::hasTransform(sceneProject->scene, entity) ||
                !SceneTools::worldToScreen(sceneId, render, levels::worldPositionOf(sceneProject->scene, entity), screen)) continue;
            lo = hi = screen;
        }
        Ring ring;
        ring.entity = entity;
        ring.centre = ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f);
        const float halfX = (hi.x - lo.x) * 0.5f, halfY = (hi.y - lo.y) * 0.5f;
        ring.radius = std::max(minimum, std::sqrt(halfX * halfX + halfY * halfY)) + margin;
        rings.push_back(ring);
    }
    for (const Ring& ring : rings) {
        const bool hot = ring.entity == hovered;
        const ImU32 color = hot ? IM_COL32(255, 220, 80, 255) : IM_COL32(120, 200, 255, 220);
        list.AddCircle(ring.centre, ring.radius, color, 0, Theme::dpi(hot ? 3.0f : 2.0f));
        if (hot) {
            const std::string name = sceneProject->scene->getEntityName(ring.entity);
            list.AddText(ImVec2(ring.centre.x + ring.radius + Theme::dpi(4.0f), ring.centre.y - ImGui::GetTextLineHeight() * 0.5f),
                         IM_COL32(255, 255, 255, 255), name.c_str());
        }
        if (UIProbe::enabled()) {
            UIProbe::rect("scene.pickTarget." + sceneProject->scene->getEntityName(ring.entity), ring.centre.x - ring.radius,
                          ring.centre.y - ring.radius, ring.centre.x + ring.radius, ring.centre.y + ring.radius);
        }
    }
}

std::string ReferencePickTool::status() const {
    if (finished) return {};
    const std::string target = element >= 0 ? property + "[" + std::to_string(element) + "]" : property;
    if (rings.empty()) return "Pick in Scene: no GameObject in view fits " + target + " (Esc cancels)";
    return "Pick in Scene: click a ringed GameObject to set " + target + " (Esc cancels)";
}

bool ReferencePickTool::picking(uint32_t sceneId, Entity referrer, uint32_t scriptIndex, const std::string& property, int element) {
    const ReferencePickTool* tool = dynamic_cast<const ReferencePickTool*>(SceneTools::active(sceneId));
    return tool && !tool->finished && tool->scriptIndex == scriptIndex && tool->property == property && tool->element == element &&
           std::find(tool->referrers.begin(), tool->referrers.end(), referrer) != tool->referrers.end();
}

void jasperengine::editor::drawPickInSceneButton(Project* project, SceneProject* sceneProject, const std::vector<Entity>& referrers,
                                                 uint32_t scriptIndex, const std::string& property, int element) {
    if (!project || !sceneProject || referrers.empty()) return;
    const bool active = ReferencePickTool::picking(sceneProject->id, referrers.front(), scriptIndex, property, element);
    const bool playing = sceneProject->playState != ScenePlayState::STOPPED;
    // one id per property and element: several reference rows share the Inspector's table
    ImGui::PushID(property.c_str());
    ImGui::PushID(element);
    ImGui::BeginDisabled(playing);
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, Theme::Colors::ButtonActivated);
    const bool clicked = ImGui::Button(ICON_FA_CROSSHAIRS "##pick_in_scene", ImVec2(ImGui::GetFrameHeight(), 0));
    if (active) ImGui::PopStyleColor();
    ImGui::EndDisabled();
    UIProbe::item("inspector.pickInScene." + property + (element >= 0 ? "." + std::to_string(element) : std::string()));
    ImGui::SetItemTooltip("Pick in Scene: the Scene view rings the GameObjects this reference takes; click one to set it (Esc cancels)");
    ImGui::PopID();
    ImGui::PopID();
    if (!clicked) return;
    if (active) {
        SceneTools::deactivate(sceneProject->id);
    } else {
        SceneTools::activate(sceneProject->id, std::make_unique<ReferencePickTool>(project, sceneProject->id, referrers, scriptIndex, property, element));
    }
    sceneProject->needUpdateRender = true;
}
