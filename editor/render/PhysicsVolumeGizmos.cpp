// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "PhysicsVolumeGizmos.h"

#include "Scene.h"
#include "component/EffectorComponents.h"
#include "component/LaunchPadComponent.h"
#include "physics/LaunchSolver.h"
#include "physics/PhysicsVolumes.h"

#include <cmath>

using namespace jasperengine;

namespace {

    const Vector4 GIZMO_REACH(0.35f, 1.0f, 0.45f, 1.0f);
    const Vector4 GIZMO_OUT_OF_REACH(1.0f, 0.3f, 0.25f, 1.0f);
    const Vector4 GIZMO_PUSH(0.4f, 0.8f, 1.0f, 1.0f);
    const Vector4 GIZMO_DISABLED(0.6f, 0.6f, 0.6f, 1.0f);

    Vector4 gizmoFaded(Vector4 color, bool highlighted){
        color.w = highlighted ? 1.0f : 0.45f;
        return color;
    }

    // an arrow from `from` along `along` (its length), its head across `side`
    void gizmoArrow(const Vector3& from, const Vector3& along, const Vector3& side, const Vector4& color, const editor::PhysicsGizmoLine& line){
        const float length = along.length();
        if (!(length > 0.0f)){
            return;
        }
        const Vector3 tip = from + along;
        const Vector3 back = along * (-0.25f);
        const float sideLength = side.length();
        const Vector3 wing = sideLength > 0.0f ? side * (0.15f * length / sideLength) : Vector3(0.0f, 0.0f, 0.0f);
        line(from, tip, color);
        line(tip, tip + back + wing, color);
        line(tip, tip + back - wing, color);
    }

    // a vector across `direction` (for an arrow head)
    Vector3 gizmoAcross(const Vector3& direction, bool is2D){
        if (is2D){
            return Vector3(-direction.y, direction.x, 0.0f);
        }
        Vector3 up(0.0f, 1.0f, 0.0f);
        if (std::fabs(direction.normalized().dotProduct(up)) > 0.9f){
            up = Vector3(1.0f, 0.0f, 0.0f);
        }
        return direction.crossProduct(up);
    }

    void gizmoPadArc(Scene* scene, Entity entity, bool enabled, bool is2D, bool highlighted, const editor::PhysicsGizmoLine& line){
        LaunchSolution solution;
        Vector3 from;
        Vector3 target;
        if (!PhysicsVolumes::padThrow(scene, entity, is2D, solution, from, target)){
            return;
        }
        Vector3 gravity;
        const LaunchBodyIntegration integration = is2D ? PhysicsVolumes::bodyIntegration2D(scene, NULL_ENTITY, gravity)
                                                       : PhysicsVolumes::bodyIntegration3D(scene, NULL_ENTITY, gravity);
        const Vector4 color = gizmoFaded(!enabled ? GIZMO_DISABLED : (solution.reachable ? GIZMO_REACH : GIZMO_OUT_OF_REACH), highlighted);
        // the analytic arc (no collisions: query_physics mode trajectory has them)
        const int segments = 48;
        const float duration = solution.flightTime > 0.0f ? solution.flightTime : 1.0f;
        Vector3 previous = from;
        for (int i = 1; i <= segments; i++){
            const Vector3 point = LaunchSolver::positionAt(from, solution.velocity, gravity, integration.drag, duration * (float)i / (float)segments);
            line(previous, point, color);
            previous = point;
        }
        // the target: a cross
        const float size = is2D ? 16.0f : 0.3f;
        line(target - Vector3(size, 0.0f, 0.0f), target + Vector3(size, 0.0f, 0.0f), color);
        line(target - Vector3(0.0f, size, 0.0f), target + Vector3(0.0f, size, 0.0f), color);
        if (!is2D){
            line(target - Vector3(0.0f, 0.0f, size), target + Vector3(0.0f, 0.0f, size), color);
        }
    }

}

void editor::physicsVolumeGizmos(Scene* scene, Entity entity, bool highlighted, bool is2D, const PhysicsGizmoLine& line){
    VolumePose pose;
    if (!PhysicsVolumes::worldPose(scene, entity, pose) || !pose.visible){
        return;
    }
    const float length3D = 1.5f * std::max(0.1f, std::max(std::fabs(pose.scale.x), std::fabs(pose.scale.y)));
    const float length = is2D ? 64.0f : length3D;
    if (!is2D){
        if (const LaunchPadComponent* pad = scene->findComponent<LaunchPadComponent>(entity)){
            gizmoPadArc(scene, entity, pad->enabled, false, highlighted, line);
        }
        if (const AreaEffectorComponent* area = scene->findComponent<AreaEffectorComponent>(entity)){
            Vector3 direction = area->useGlobalDirection ? area->forceDirection : pose.rotation * area->forceDirection;
            if (direction.length() > 0.0f){
                direction = direction.normalized() * (length * (area->forceMagnitude < 0.0f ? -1.0f : 1.0f));
                gizmoArrow(pose.position, direction, gizmoAcross(direction, false), gizmoFaded(area->enabled ? GIZMO_PUSH : GIZMO_DISABLED, highlighted), line);
            }
        }
        if (const SurfaceEffectorComponent* surface = scene->findComponent<SurfaceEffectorComponent>(entity)){
            Vector3 direction = pose.rotation * surface->direction;
            if (direction.length() > 0.0f){
                direction = direction.normalized() * (length * (surface->speed < 0.0f ? -1.0f : 1.0f));
                gizmoArrow(pose.position, direction, gizmoAcross(direction, false), gizmoFaded(surface->enabled ? GIZMO_PUSH : GIZMO_DISABLED, highlighted), line);
            }
        }
        return;
    }
    const Vector3 position(pose.position.x, pose.position.y, 0.0f);
    if (const LaunchPad2DComponent* pad = scene->findComponent<LaunchPad2DComponent>(entity)){
        gizmoPadArc(scene, entity, pad->enabled, true, highlighted, line);
    }
    if (const AreaEffector2DComponent* area = scene->findComponent<AreaEffector2DComponent>(entity)){
        const float angle = area->forceAngle * 0.017453292519943295f;
        Vector3 direction(std::cos(angle), std::sin(angle), 0.0f);
        if (!area->useGlobalAngle){
            direction = pose.rotation * direction;
            direction.z = 0.0f;
        }
        if (direction.length() > 0.0f){
            direction = direction.normalized() * (length * (area->forceMagnitude < 0.0f ? -1.0f : 1.0f));
            gizmoArrow(position, direction, gizmoAcross(direction, true), gizmoFaded(area->enabled ? GIZMO_PUSH : GIZMO_DISABLED, highlighted), line);
        }
    }
    if (const SurfaceEffector2DComponent* surface = scene->findComponent<SurfaceEffector2DComponent>(entity)){
        // along a floor: +X of the effector turned clockwise from its up
        Vector3 direction = pose.rotation * Vector3(1.0f, 0.0f, 0.0f);
        direction.z = 0.0f;
        if (direction.length() > 0.0f){
            direction = direction.normalized() * (length * (surface->speed < 0.0f ? -1.0f : 1.0f));
            gizmoArrow(position, direction, gizmoAcross(direction, true), gizmoFaded(surface->enabled ? GIZMO_PUSH : GIZMO_DISABLED, highlighted), line);
        }
    }
}
