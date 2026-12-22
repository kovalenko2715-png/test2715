// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The notes under the Launch Pad and effector rows (docs/specs/physics-gameplay-volumes.md R27):
// a missing body, the pad's solved throw with the out-of-reach warning and its Fix, and in Play
// what each one acted on in the last step. The rows themselves are the reflected ones.

#include "InspectorWindow.h"

#include "Theme.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "component/EffectorComponents.h"
#include "component/LaunchPadComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "external/IconsFontAwesome6.h"
#include "physics/LaunchSolver.h"
#include "physics/PhysicsVolumes.h"
#include "subsystem/PhysicsSystem.h"
#include "imgui.h"

#include <cmath>
#include <cstdio>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    bool isPhysicsVolume3D(ComponentType type){
        return type == ComponentType::LaunchPadComponent || type == ComponentType::AreaEffectorComponent ||
               type == ComponentType::SurfaceEffectorComponent;
    }

    bool isPhysicsVolume2D(ComponentType type){
        return type == ComponentType::LaunchPad2DComponent || type == ComponentType::AreaEffector2DComponent ||
               type == ComponentType::SurfaceEffector2DComponent;
    }

    void volumeWarning(const char* text){
        ImGui::TextColored(editor::Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION);
        ImGui::SameLine();
        ImGui::TextWrapped("%s", text);
    }


}

void editor::InspectorWindow::drawPhysicsVolumeNotes(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities){
    const bool is3D = isPhysicsVolume3D(cpType);
    if ((!is3D && !isPhysicsVolume2D(cpType)) || entities.empty()){
        return;
    }
    Scene* scene = sceneProject->scene;
    for (Entity entity : entities){
        // a body with a collider of its own (or attached to a parent's)
        const RigidbodyComponent* body3D = is3D ? scene->findComponent<RigidbodyComponent>(entity) : nullptr;
        const Rigidbody2DComponent* body2D = is3D ? nullptr : scene->findComponent<Rigidbody2DComponent>(entity);
        const bool hasColliders = body3D ? !body3D->colliders.empty() : (body2D && !body2D->colliders.empty());
        if (!hasColliders){
            volumeWarning(is3D ? "It acts through its GameObject's colliders: add a Rigidbody with a trigger or solid collider (edit_colliders)."
                               : "It acts through its GameObject's colliders: add a Rigidbody 2D with a sensor or solid collider (edit_colliders).");
            break;
        }
    }
    if (entities.size() != 1){
        return;
    }
    const Entity entity = entities[0];
    const bool playing = sceneProject->playState != ScenePlayState::STOPPED;

    if (cpType == ComponentType::LaunchPadComponent || cpType == ComponentType::LaunchPad2DComponent){
        LaunchSolution solution;
        Vector3 from, target;
        if (!PhysicsVolumes::padThrow(scene, entity, cpType == ComponentType::LaunchPad2DComponent, solution, from, target)){
            return;
        }
        const char* unit = is3D ? "m/s" : "points/s";
        if (is3D){
            ImGui::TextDisabled("Throw from here: (%.2f, %.2f, %.2f) %s, %.2f s to (%.2f, %.2f, %.2f)", solution.velocity.x, solution.velocity.y,
                                solution.velocity.z, unit, solution.flightTime, target.x, target.y, target.z);
        }else{
            ImGui::TextDisabled("Throw from here: (%.1f, %.1f) %s, %.2f s to (%.1f, %.1f)", solution.velocity.x, solution.velocity.y, unit,
                                solution.flightTime, target.x, target.y);
        }
        if (!solution.reachable){
            // the least speed, rounded up to the next tenth: what Fix sets, one undo step
            const float fixed = std::ceil(solution.minSpeed * 10.0f) / 10.0f;
            char text[160];
            std::snprintf(text, sizeof(text), "Can't reach the target at this speed: needs at least %.1f %s.", fixed, unit);
            volumeWarning(text);
            if (ImGui::Button(ICON_FA_WRENCH " Fix: Speed")){
                auto* cmd = new editor::PropertyCmd<float>(project, sceneProject->id, entity, cpType, "speed", fixed);
                cmd->setNoMerge();
                CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
            }
        }
        if (playing){
            const LaunchPadRuntime& runtime = is3D ? scene->getComponent<LaunchPadComponent>(entity).runtime
                                                   : scene->getComponent<LaunchPad2DComponent>(entity).runtime;
            ImGui::SeparatorText("Runtime");
            ImGui::TextDisabled("Launches: %u   Last: %s", runtime.launches,
                                runtime.lastLaunched != NULL_ENTITY && scene->isEntityCreated(runtime.lastLaunched)
                                    ? scene->getEntityName(runtime.lastLaunched).c_str() : "none");
        }
        return;
    }

    if (!playing){
        return;
    }
    const EffectorRuntime* runtime = nullptr;
    switch (cpType){
        case ComponentType::AreaEffectorComponent: runtime = &scene->getComponent<AreaEffectorComponent>(entity).runtime; break;
        case ComponentType::AreaEffector2DComponent: runtime = &scene->getComponent<AreaEffector2DComponent>(entity).runtime; break;
        case ComponentType::SurfaceEffectorComponent: runtime = &scene->getComponent<SurfaceEffectorComponent>(entity).runtime; break;
        case ComponentType::SurfaceEffector2DComponent: runtime = &scene->getComponent<SurfaceEffector2DComponent>(entity).runtime; break;
        default: break;
    }
    if (!runtime){
        return;
    }
    ImGui::SeparatorText("Runtime");
    if (runtime->bodies.empty()){
        ImGui::TextDisabled("Acting on nothing in the last step");
        return;
    }
    std::string names;
    for (Entity body : runtime->bodies){
        if (!scene->isEntityCreated(body)) continue;
        if (!names.empty()) names += ", ";
        names += scene->getEntityName(body);
    }
    ImGui::TextWrapped("Acting on: %s", names.c_str());
}
