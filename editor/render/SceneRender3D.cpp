// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SceneRender3D.h"
#include "PhysicsVolumeGizmos.h"
#include "component/LaunchPadComponent.h"
#include "component/EffectorComponents.h"
#include "animation/AnimatorDebug.h"
#include "animation/AnimatorInstance.h"
#include "animation/BoneOverlay.h"
#include "component/AnimatorComponent.h"
#include "component/SpringBonesComponent.h"
#include "animation/SpringBones.h"
#include "subsystem/TransformPropagation.h"
#include "component/ModelComponent.h"
#include "component/Transform.h"
#include "component/AudioSourceComponent.h"
#include "component/Transform.h"
#include "component/BoneComponent.h"
#include "component/CharacterControllerComponent.h"
#include "component/FogZoneComponent.h"
#include "component/LightProbeGroupComponent.h"
#include "lighting/BakedLightingRuntime.h"
#include "render/ViewDrawMode.h"
#include "component/PostProcessingVolumeComponent.h"
#include "component/DecalProjectorComponent.h"
#include "component/Joint3DComponent.h"
#include "component/MeshPolygonComponent.h"
#include "component/TranslateTracksComponent.h"
#include "object/Sprite.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"
#include "profiler/Profile.h"
#include "pose/PoseViewport.h"

#include "Project.h"
#include "LineDrawUtils.h"
#include "util/Angle.h"
#include "particles/ParticleCompiler.h"
#include "subsystem/ParticleSubsystem.h"
#include "subsystem/ParticleSystemState.h"
#include "window/ParticleEffectOverlay.h"

#include <algorithm>
#include "util/WaterEditorUtils.h"
#include "util/WaterExclusion.h"
#include "component/WaterExcluderComponent.h"
#include "component/WaterWakeComponent.h"
#include "component/WheelColliderComponent.h"
#include "Engine.h"
#include "subsystem/WaterInteractionSystem.h"
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace jasperengine;

Vector4 editor::lightProbeMarkerColor(const BakedLightProbe& probe, int axis){
    const Vector3 n(axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, axis == 2 ? 1.0f : 0.0f);
    const Vector3 c = bakedlighting::evaluateSh(probe.sh, n);
    return Vector4(c.x / (1.0f + c.x), c.y / (1.0f + c.y), c.z / (1.0f + c.z), 1.0f);
}

editor::SceneRender3D::SceneRender3D(Scene* scene): SceneRender(scene, false, true, 40.0, 0.01){
    ScopedDefaultEntityPool sys(*scene, EntityPool::System);

    lastGridSpacing = 1.0f;

    lines = overlay(new LineRenderer(scene));

    camera->setNearClip(DEFAULT_EDITOR_CAMERA_NEAR);
    camera->setFarClip(DEFAULT_EDITOR_CAMERA_FAR);
    camera->setPosition(10, 4, 10);
    camera->setTarget(0, 0, 0);

    int linesStepChange = std::max(1, (int)(camera->getFarClip() / 2));
    linesOffset = Vector2(
        (int)(camera->getWorldPosition().x / linesStepChange) * linesStepChange,
        (int)(camera->getWorldPosition().z / linesStepChange) * linesStepChange
    );
    lastGridFarClip = camera->getFarClip();
    createLines();

    // Note: scene-appearance defaults (light state, global illumination, background
    // color) are applied when a new scene is created in Project::createScene(), not
    // here. Setting them in the constructor would clobber values loaded from disk,
    // since createSceneRender() runs after the scene has been decoded.

    uilayer.setViewportGizmoTexture(viewgizmo.getFramebuffer());

    poseViewport = std::make_unique<PoseViewport>(scene, toolslayer.getScene());
    animatorOverlay = std::make_unique<anim::AnimatorOverlayPass>();
}

editor::SceneRender3D::~SceneRender3D(){
    // the pose overlays and ghosts first: they live in this scene and the tools layer
    poseViewport.reset();

    // a gizmo the scene destroyed is not deleted through an id that may be another entity's now
    dropGoneGizmos();

    delete lines;
    delete selLines;

    const RenderSystem& render = *scene->getSystem<RenderSystem>();
    deleteGizmos(icons, render);
    for (GizmoLineBatch* batch : lineBatches()) {
        deleteGizmos(*batch, render);
    }
}

std::vector<editor::GizmoLineBatch*> editor::SceneRender3D::lineBatches(){
    return {&lightLines, &cameraLines, &bodyLines, &jointLines, &boneLines, &linePointLines, &polygonPointLines, &trackLines,
            &reflectionProbeLines, &fogVolumeLines, &fogZoneLines, &decalLines, &controllerLines, &waterVolumeLines, &waterExcluderLines, &waterWakeLines,
            &buoyancyLines, &physicsVolumeLines, &wheelLines, &particleLines, &forceFieldLines, &animatorLines, &capsuleShadowLines, &springBoneLines};
}

void editor::SceneRender3D::createLines(){
    float spacing = displaySettings.gridSpacing3D;
    if (spacing <= 0.0f) spacing = 1.0f;

    int gridHeight = 0;
    float gridSize = camera->getFarClip() * 2;

    float xGridStart = -gridSize + linesOffset.x;
    float xGridEnd = gridSize + linesOffset.x;

    float yGridStart = -gridSize + linesOffset.y;
    float yGridEnd = gridSize + linesOffset.y;

    lines->clearLines();

    int majorEvery = 10;

    float startX = std::floor(xGridStart / spacing) * spacing;
    for (float x = startX; x <= xGridEnd; x += spacing){
        int ix = (int)std::round(x / spacing);
        if (ix == 0){
            lines->addLine(Vector3(x, gridHeight, yGridStart), Vector3(x, gridHeight, yGridEnd), Vector4(0.5, 0.5, 1.0, 1.0));
        }else{
            if (ix % majorEvery == 0){
                lines->addLine(Vector3(x, gridHeight, yGridStart), Vector3(x, gridHeight, yGridEnd), Vector4(0.5, 0.5, 0.5, 1.0));
            }else{
                lines->addLine(Vector3(x, gridHeight, yGridStart), Vector3(x, gridHeight, yGridEnd), Vector4(0.5, 0.5, 0.5, 0.5));
            }
        }
    }

    float startZ = std::floor(yGridStart / spacing) * spacing;
    for (float z = startZ; z <= yGridEnd; z += spacing){
        int iz = (int)std::round(z / spacing);
        if (iz == 0){
            lines->addLine(Vector3(xGridStart, gridHeight, z), Vector3(xGridEnd, gridHeight, z), Vector4(1.0, 0.5, 0.5, 1.0));
        }else{
            if (iz % majorEvery == 0){
                lines->addLine(Vector3(xGridStart, gridHeight, z), Vector3(xGridEnd, gridHeight, z), Vector4(0.5, 0.5, 0.5, 1.0));
            }else{
                lines->addLine(Vector3(xGridStart, gridHeight, z), Vector3(xGridEnd, gridHeight, z), Vector4(0.5, 0.5, 0.5, 0.5));
            }
        }
    }
    lines->addLine(Vector3(0, -gridSize, 0), Vector3(0, gridSize, 0), Vector4(0.5, 1.0, 0.5, 1.0));
}

void editor::SceneRender3D::createOrUpdateReflectionProbeLines(Entity entity, const Transform& transform, const ReflectionProbeComponent& probe, bool visible){
    GizmoLineBatch* probeLines = &reflectionProbeLines;
    if (!transform.visible || !visible) return;

    Vector3 center = transform.modelMatrix * probe.boxOffset;
    Vector3 half(
        std::fabs(probe.boxSize.x * transform.worldScale.x) * 0.5f,
        std::fabs(probe.boxSize.y * transform.worldScale.y) * 0.5f,
        std::fabs(probe.boxSize.z * transform.worldScale.z) * 0.5f);
    Vector3 mn = center - half;
    Vector3 mx = center + half;
    Vector3 p[8] = {
        {mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z}, {mn.x, mx.y, mn.z},
        {mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}
    };
    const Vector4 color = probe.mode == ReflectionProbeMode::DYNAMIC
        ? Vector4(0.8f, 0.35f, 1.0f, 1.0f)
        : Vector4(0.2f, 0.8f, 1.0f, 1.0f);
    const int edges[12][2] = {
        {0,1}, {1,2}, {2,3}, {3,0}, {4,5}, {5,6}, {6,7}, {7,4},
        {0,4}, {1,5}, {2,6}, {3,7}
    };
    for (const auto& edge : edges) probeLines->addLine(p[edge[0]], p[edge[1]], color);

    float marker = std::max(0.05f, std::min(half.x, std::min(half.y, half.z)) * 0.08f);
    probeLines->addLine(center - Vector3(marker, 0, 0), center + Vector3(marker, 0, 0), color);
    probeLines->addLine(center - Vector3(0, marker, 0), center + Vector3(0, marker, 0), color);
    probeLines->addLine(center - Vector3(0, 0, marker), center + Vector3(0, 0, marker), color);

    // boxOffset moves only the influence volume. When its center differs from
    // the actual capture point, show the entity origin as a smaller gold marker.
    Vector3 capturePosition = transform.worldPosition;
    if ((capturePosition - center).length() > 0.0001f){
        float captureMarker = marker * 0.65f;
        const Vector4 captureColor(1.0f, 0.72f, 0.15f, 1.0f);
        probeLines->addLine(capturePosition - Vector3(captureMarker, 0, 0), capturePosition + Vector3(captureMarker, 0, 0), captureColor);
        probeLines->addLine(capturePosition - Vector3(0, captureMarker, 0), capturePosition + Vector3(0, captureMarker, 0), captureColor);
        probeLines->addLine(capturePosition - Vector3(0, 0, captureMarker), capturePosition + Vector3(0, 0, captureMarker), captureColor);
    }
}

namespace {

    // the 12 edges of an axis-aligned box
    template<typename Lines>
    void addBoxLines(Lines* lines, const Vector3& lo, const Vector3& hi, const Vector4& color){
        const Vector3 c[8] = {
            Vector3(lo.x, lo.y, lo.z), Vector3(hi.x, lo.y, lo.z), Vector3(hi.x, hi.y, lo.z), Vector3(lo.x, hi.y, lo.z),
            Vector3(lo.x, lo.y, hi.z), Vector3(hi.x, lo.y, hi.z), Vector3(hi.x, hi.y, hi.z), Vector3(lo.x, hi.y, hi.z)
        };
        const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (const auto& e : edges) lines->addLine(c[e[0]], c[e[1]], color);
    }

    // a square of the plane around a point, and its normal
    template<typename Lines>
    void addPlaneLines(Lines* lines, const Vector3& point, const Vector3& normal, float size, const Vector4& color){
        auto [n, right, forward] = editor::LineDrawUtils::makeBasis(normal);
        const Vector3 a = point + (right + forward) * size, b = point + (right - forward) * size;
        const Vector3 c = point - (right + forward) * size, d = point - (right - forward) * size;
        lines->addLine(a, b, color);
        lines->addLine(b, c, color);
        lines->addLine(c, d, color);
        lines->addLine(d, a, color);
        lines->addLine(point, point + n * size, color);
    }

}

void editor::SceneRender3D::createOrUpdateParticleLines(Entity entity, const Transform& transform, const ParticleSystemComponent& particles, bool visible){
    GizmoLineBatch* lines = &particleLines;
    if (!transform.visible || !visible) return;
    const particles::ParticleEffectDocument* document = ParticleSubsystem::getDocument(particles);
    if (!document) return;

    const Matrix4 rotation = transform.worldRotation.getRotationMatrix();
    auto world = [&](const Vector3& local){
        return transform.worldPosition + rotation * Vector3(local.x * transform.worldScale.x, local.y * transform.worldScale.y, local.z * transform.worldScale.z);
    };

    if (document->shape.present && document->shape.enabled){
        std::vector<Vector3> segments;
        particles::ParticleCompiler::shapeOutline(document->shape, segments);
        const Vector4 shapeColor(0.45f, 0.8f, 1.0f, 1.0f);
        for (size_t i = 0; i + 1 < segments.size(); i += 2) lines->addLine(world(segments[i]), world(segments[i + 1]), shapeColor);
    }

    // the bounds the culling and the budget use (the particles' last frame)
    if (ParticleEffectOverlay::gizmos().bounds && particles.state && particles.state->runtime.totalCount() > 0){
        const particles::ParticleSystemState& state = *particles.state;
        addBoxLines(lines, Vector3(state.boundsMin[0], state.boundsMin[1], state.boundsMin[2]),
                    Vector3(state.boundsMax[0], state.boundsMax[1], state.boundsMax[2]), Vector4(1.0f, 0.85f, 0.2f, 1.0f));
    }

    const particles::CollisionModule& collision = document->collision;
    if (ParticleEffectOverlay::gizmos().colliders && collision.present && collision.enabled && collision.type == particles::CollisionType::Planes){
        const Vector4 planeColor(0.4f, 1.0f, 0.5f, 1.0f);
        const bool local = document->simulationSpace == particles::SimulationSpace::Local;
        for (const particles::CollisionPlane& plane : collision.planes){
            const Vector3 point = local ? world(plane.point) : plane.point;
            const Vector3 normal = local ? rotation * plane.normal : plane.normal;
            addPlaneLines(lines, point, normal, 1.0f, planeColor);
        }
        for (Entity planeEntity : particles.collisionPlanes){
            if (!scene->isEntityCreated(planeEntity)) continue;
            if (const Transform* planeTransform = scene->findComponent<Transform>(planeEntity)){
                const Vector3 up = planeTransform->worldRotation.getRotationMatrix() * Vector3(0.0f, 1.0f, 0.0f);
                addPlaneLines(lines, planeTransform->worldPosition, up, 1.0f, planeColor);
            }
        }
    }
}

void editor::SceneRender3D::createOrUpdateForceFieldLines(Entity entity, const Transform& transform, const ForceFieldComponent& field, bool visible){
    GizmoLineBatch* lines = &forceFieldLines;
    if (!transform.visible || !visible) return;

    const Matrix4 rotation = transform.worldRotation.getRotationMatrix();
    auto world = [&](const Vector3& local){
        return transform.worldPosition + rotation * Vector3(local.x * transform.worldScale.x, local.y * transform.worldScale.y, local.z * transform.worldScale.z);
    };
    const Vector4 color(0.55f, 0.95f, 0.95f, 1.0f);
    const int steps = 40;
    auto ring = [&](float radius, float y, int plane){
        for (int i = 0; i < steps; i++){
            const float a0 = 6.2831853f * (float)i / steps, a1 = 6.2831853f * (float)(i + 1) / steps;
            auto at = [&](float a){
                const float c = std::cos(a) * radius, sn = std::sin(a) * radius;
                return plane == 1 ? Vector3(c, sn, 0.0f) : (plane == 2 ? Vector3(0.0f, sn, c) : Vector3(c, y, sn));
            };
            lines->addLine(world(at(a0)), world(at(a1)), color);
        }
    };
    switch (field.shape){
        case ForceFieldShapeType::Sphere:
            ring(field.size.x, 0.0f, 0);
            ring(field.size.x, 0.0f, 1);
            ring(field.size.x, 0.0f, 2);
            break;
        case ForceFieldShapeType::Box: {
            const Vector3 h = field.size;
            const Vector3 c[8] = {
                world(Vector3(-h.x, -h.y, -h.z)), world(Vector3(h.x, -h.y, -h.z)), world(Vector3(h.x, h.y, -h.z)), world(Vector3(-h.x, h.y, -h.z)),
                world(Vector3(-h.x, -h.y, h.z)), world(Vector3(h.x, -h.y, h.z)), world(Vector3(h.x, h.y, h.z)), world(Vector3(-h.x, h.y, h.z))
            };
            const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
            for (const auto& e : edges) lines->addLine(c[e[0]], c[e[1]], color);
            break;
        }
        case ForceFieldShapeType::Cylinder: {
            ring(field.size.x, field.size.y, 0);
            ring(field.size.x, -field.size.y, 0);
            for (int i = 0; i < 4; i++){
                const float a = 1.5707963f * (float)i;
                const Vector3 side(std::cos(a) * field.size.x, 0.0f, std::sin(a) * field.size.x);
                lines->addLine(world(side + Vector3(0.0f, field.size.y, 0.0f)), world(side - Vector3(0.0f, field.size.y, 0.0f)), color);
            }
            break;
        }
        case ForceFieldShapeType::Infinite:
            ring(0.5f, 0.0f, 0);
            break;
    }
    // the wind's direction or the vortex's axis
    if (field.kind == ForceFieldKind::Directional || field.kind == ForceFieldKind::Vortex){
        const float length = field.shape == ForceFieldShapeType::Infinite ? 1.0f : std::max({field.size.x, field.size.y, field.size.z});
        const Vector3 direction = field.direction.length() > 1e-6f ? field.direction.normalized() : Vector3(0.0f, 0.0f, 1.0f);
        const Vector3 from = transform.worldPosition;
        const Vector3 to = world(direction * length);
        lines->addLine(from, to, color);
        auto [n, right, forward] = LineDrawUtils::makeBasis(to - from);
        const float head = length * 0.15f;
        lines->addLine(to, to - n * head + right * head * 0.5f, color);
        lines->addLine(to, to - n * head - right * head * 0.5f, color);
        (void)forward;
    }
}

void editor::SceneRender3D::createOrUpdateFogVolumeLines(Entity entity, const Transform& transform, const LocalVolumetricFogComponent& volume, bool visible){
    GizmoLineBatch* lines = &fogVolumeLines;
    if (!transform.visible || !visible) return;

    // the volume's frame: its Transform's position and rotation, its size times the scale
    const Vector3 half(std::fabs(volume.size.x * transform.worldScale.x) * 0.5f,
                       std::fabs(volume.size.y * transform.worldScale.y) * 0.5f,
                       std::fabs(volume.size.z * transform.worldScale.z) * 0.5f);
    const Matrix4 rotation = transform.worldRotation.getRotationMatrix();
    auto world = [&](const Vector3& local){ return transform.worldPosition + rotation * local; };

    // inside the blend distance the density fades in: the inner shape is where it is full
    const float blend = std::max(volume.blendDistance, 0.0f);
    const Vector3 inner(std::max(half.x - blend, 0.0f), std::max(half.y - blend, 0.0f), std::max(half.z - blend, 0.0f));
    const Vector4 outerColor(0.75f, 0.85f, 1.0f, 1.0f);
    const Vector4 innerColor(0.45f, 0.6f, 0.9f, 1.0f);

    auto drawShape = [&](const Vector3& e, const Vector4& color){
        if (volume.shape == FogVolumeShape::SPHERE){
            // three ellipses through the axes
            const int segments = 48;
            for (int axis = 0; axis < 3; axis++){
                Vector3 previous;
                for (int i = 0; i <= segments; i++){
                    const float a = 2.0f * 3.14159265f * (float)i / (float)segments;
                    const float c = std::cos(a);
                    const float s = std::sin(a);
                    Vector3 local = axis == 0 ? Vector3(0.0f, c * e.y, s * e.z) : (axis == 1 ? Vector3(c * e.x, 0.0f, s * e.z) : Vector3(c * e.x, s * e.y, 0.0f));
                    const Vector3 point = world(local);
                    if (i > 0) lines->addLine(previous, point, color);
                    previous = point;
                }
            }
            return;
        }
        const Vector3 p[8] = {
            world(Vector3(-e.x, -e.y, -e.z)), world(Vector3(e.x, -e.y, -e.z)), world(Vector3(e.x, e.y, -e.z)), world(Vector3(-e.x, e.y, -e.z)),
            world(Vector3(-e.x, -e.y, e.z)), world(Vector3(e.x, -e.y, e.z)), world(Vector3(e.x, e.y, e.z)), world(Vector3(-e.x, e.y, e.z))
        };
        const int edges[12][2] = {
            {0,1}, {1,2}, {2,3}, {3,0}, {4,5}, {5,6}, {6,7}, {7,4},
            {0,4}, {1,5}, {2,6}, {3,7}
        };
        for (const auto& edge : edges) lines->addLine(p[edge[0]], p[edge[1]], color);
    };
    drawShape(half, outerColor);
    if (blend > 0.0f && inner.x > 0.0f && inner.y > 0.0f && inner.z > 0.0f)
        drawShape(inner, innerColor);
}

// A Decal Projector: its box (the Transform's frame, its size times the scale) and an arrow from its
// +Z face along -Z, the way it projects onto what lies in the box
void editor::SceneRender3D::createOrUpdateDecalLines(Entity entity, const Transform& transform, const DecalProjectorComponent& projector, bool visible){
    GizmoLineBatch* lines = &decalLines;
    if (!transform.visible || !visible) return;
    (void)entity;
    const Vector3 e(std::fabs(projector.size.x * transform.worldScale.x) * 0.5f, std::fabs(projector.size.y * transform.worldScale.y) * 0.5f,
                    std::fabs(projector.size.z * transform.worldScale.z) * 0.5f);
    const Matrix4 rotation = transform.worldRotation.getRotationMatrix();
    auto world = [&](const Vector3& local){ return transform.worldPosition + rotation * local; };
    const Vector4 color(1.0f, 0.75f, 0.3f, 1.0f);
    const Vector3 p[8] = {
        world(Vector3(-e.x, -e.y, -e.z)), world(Vector3(e.x, -e.y, -e.z)), world(Vector3(e.x, e.y, -e.z)), world(Vector3(-e.x, e.y, -e.z)),
        world(Vector3(-e.x, -e.y, e.z)), world(Vector3(e.x, -e.y, e.z)), world(Vector3(e.x, e.y, e.z)), world(Vector3(-e.x, e.y, e.z))
    };
    const int edges[12][2] = {{0,1}, {1,2}, {2,3}, {3,0}, {4,5}, {5,6}, {6,7}, {7,4}, {0,4}, {1,5}, {2,6}, {3,7}};
    for (const auto& edge : edges) lines->addLine(p[edge[0]], p[edge[1]], color);
    const Vector3 from = world(Vector3(0.0f, 0.0f, e.z));
    const Vector3 to = world(Vector3(0.0f, 0.0f, -e.z));
    lines->addLine(from, to, color);
    const float head = std::min(e.x, e.y) * 0.3f;
    lines->addLine(to, world(Vector3(head, 0.0f, -e.z + head)), color);
    lines->addLine(to, world(Vector3(-head, 0.0f, -e.z + head)), color);
}

// A Fog Zone: its box or sphere (the Transform's frame, the size times its scale, as the resolve
// measures it: FogResolve's fogZoneDistance) and, fainter, the surface Blend Distance out from it,
// where the zone's weight reaches 0. A box's shell is rounded at its edges and corners.
void editor::SceneRender3D::createOrUpdateFogZoneLines(Entity entity, const Transform& transform, const FogZoneComponent& zone, bool visible){
    GizmoLineBatch* lines = &fogZoneLines;
    if (!transform.visible || !visible) return;

    const Vector3 half(std::fabs(zone.size.x * transform.worldScale.x) * 0.5f,
                       std::fabs(zone.size.y * transform.worldScale.y) * 0.5f,
                       std::fabs(zone.size.z * transform.worldScale.z) * 0.5f);
    const Matrix4 rotation = transform.worldRotation.getRotationMatrix();
    auto world = [&](const Vector3& local){ return transform.worldPosition + rotation * local; };
    const Vector4 shapeColor(0.8f, 0.7f, 1.0f, 1.0f);
    const Vector4 shellColor(0.8f, 0.7f, 1.0f, 0.55f);
    const float blend = std::max(zone.blendDistance, 0.0f);
    const int segments = 48;
    const float pi = 3.14159265f;

    auto ellipses = [&](const Vector3& e, const Vector4& color){
        for (int axis = 0; axis < 3; axis++){
            Vector3 previous;
            for (int i = 0; i <= segments; i++){
                const float a = 2.0f * pi * (float)i / (float)segments;
                const float c = std::cos(a);
                const float s = std::sin(a);
                const Vector3 local = axis == 0 ? Vector3(0.0f, c * e.y, s * e.z) : (axis == 1 ? Vector3(c * e.x, 0.0f, s * e.z) : Vector3(c * e.x, s * e.y, 0.0f));
                const Vector3 point = world(local);
                if (i > 0) lines->addLine(previous, point, color);
                previous = point;
            }
        }
    };

    if (zone.shape == FogZoneShape::SPHERE){
        ellipses(half, shapeColor);
        // the resolve's distance is (|q| - 1) x the smallest semi-axis: the shell scales the shape
        const float smallest = std::min(half.x, std::min(half.y, half.z));
        if (blend > 0.0f && smallest > 1e-6f) ellipses(half * (1.0f + blend / smallest), shellColor);
        return;
    }

    const Vector3& h = half;
    const Vector3 p[8] = {
        world(Vector3(-h.x, -h.y, -h.z)), world(Vector3(h.x, -h.y, -h.z)), world(Vector3(h.x, h.y, -h.z)), world(Vector3(-h.x, h.y, -h.z)),
        world(Vector3(-h.x, -h.y, h.z)), world(Vector3(h.x, -h.y, h.z)), world(Vector3(h.x, h.y, h.z)), world(Vector3(-h.x, h.y, h.z))
    };
    const int edges[12][2] = {{0,1}, {1,2}, {2,3}, {3,0}, {4,5}, {5,6}, {6,7}, {7,4}, {0,4}, {1,5}, {2,6}, {3,7}};
    for (const auto& edge : edges) lines->addLine(p[edge[0]], p[edge[1]], shapeColor);
    if (blend <= 0.0f) return;

    // the points at the blend distance from the box: each face moved out along its normal, joined
    // by quarter circles round the edges (the corners' arcs meet there)
    const int arc = 8;
    for (unsigned axis = 0; axis < 3; axis++){
        const unsigned u = (axis + 1) % 3;
        const unsigned v = (axis + 2) % 3;
        for (int su = -1; su <= 1; su += 2){
            for (int sv = -1; sv <= 1; sv += 2){
                // the box edge parallel to `axis` at (su, sv): its two faces' shifted copies and the arc
                Vector3 normalU(0.0f, 0.0f, 0.0f), normalV(0.0f, 0.0f, 0.0f), corner(0.0f, 0.0f, 0.0f), along(0.0f, 0.0f, 0.0f);
                normalU[u] = (float)su;
                normalV[v] = (float)sv;
                corner[u] = su * h[u];
                corner[v] = sv * h[v];
                along[axis] = h[axis];
                lines->addLine(world(corner - along + normalU * blend), world(corner + along + normalU * blend), shellColor);
                lines->addLine(world(corner - along + normalV * blend), world(corner + along + normalV * blend), shellColor);
                for (int end = -1; end <= 1; end += 2){
                    Vector3 previous;
                    for (int i = 0; i <= arc; i++){
                        const float a = 0.5f * pi * (float)i / (float)arc;
                        const Vector3 point = world(corner + along * (float)end + (normalU * std::cos(a) + normalV * std::sin(a)) * blend);
                        if (i > 0) lines->addLine(previous, point, shellColor);
                        previous = point;
                    }
                }
            }
        }
    }
}

// A Water Volume: the box of water under its surface (in the GameObject's frame, as WaterSystem
// tests it) and the flat surface itself, crossed; an infinite one as a wide surface only
void editor::SceneRender3D::createOrUpdateWaterVolumeLines(Entity entity, const Transform& transform, const WaterVolumeComponent& volume, bool visible, bool highlighted){
    GizmoLineBatch* lines = &waterVolumeLines;
    if (!transform.visible || !visible) return;

    const float alpha = highlighted ? 1.0f : 0.4f;
    const Vector4 boxColor = volume.enabled ? Vector4(0.3f, 0.6f, 1.0f, alpha) : Vector4(0.6f, 0.6f, 0.6f, alpha);
    const Vector4 surfaceColor = volume.enabled ? Vector4(0.5f, 0.85f, 1.0f, alpha) : Vector4(0.7f, 0.7f, 0.7f, alpha);
    auto world = [&](float x, float y, float z){ return transform.modelMatrix * Vector3(x, y, z); };
    const float top = volume.surfaceOffset;
    if (volume.infinite){
        const float extent = 50.0f;
        for (int i = -5; i <= 5; i++){
            const float t = extent * (float)i / 5.0f;
            lines->addLine(transform.worldPosition + Vector3(-extent, top, t), transform.worldPosition + Vector3(extent, top, t), surfaceColor);
            lines->addLine(transform.worldPosition + Vector3(t, top, -extent), transform.worldPosition + Vector3(t, top, extent), surfaceColor);
        }
        return;
    }
    const float hx = std::fabs(volume.size.x) * 0.5f;
    const float hz = std::fabs(volume.size.z) * 0.5f;
    const float bottom = top - std::fabs(volume.size.y);
    const Vector3 p[8] = {
        world(-hx, bottom, -hz), world(hx, bottom, -hz), world(hx, bottom, hz), world(-hx, bottom, hz),
        world(-hx, top, -hz), world(hx, top, -hz), world(hx, top, hz), world(-hx, top, hz)
    };
    const int edges[8][2] = {{0,1}, {1,2}, {2,3}, {3,0}, {0,4}, {1,5}, {2,6}, {3,7}};
    for (const auto& edge : edges) lines->addLine(p[edge[0]], p[edge[1]], boxColor);
    // the surface, with a cross: where the waves rest
    lines->addLine(p[4], p[5], surfaceColor);
    lines->addLine(p[5], p[6], surfaceColor);
    lines->addLine(p[6], p[7], surfaceColor);
    lines->addLine(p[7], p[4], surfaceColor);
    lines->addLine(p[4], p[6], surfaceColor);
    lines->addLine(p[5], p[7], surfaceColor);
}

// A Water Excluder: its box, the three circles of its sphere, or its hull's edges (orange: where
// no water is drawn and nothing floats)
void editor::SceneRender3D::createOrUpdateWaterExcluderLines(Entity entity, const Transform& transform, const WaterExcluderComponent& excluder, bool visible, bool highlighted){
    GizmoLineBatch* lines = &waterExcluderLines;
    if (!transform.visible || !visible) return;

    const float alpha = highlighted ? 1.0f : 0.4f;
    const Vector4 color = excluder.enabled ? Vector4(1.0f, 0.55f, 0.2f, alpha) : Vector4(0.6f, 0.6f, 0.6f, alpha);
    auto world = [&](const Vector3& p){ return transform.modelMatrix * p; };
    std::shared_ptr<WaterInteractionSystem> system = scene->findSystem<WaterInteractionSystem>();
    const WaterHull* hull = system ? system->getHull(entity) : nullptr;
    if (excluder.shape == WaterExcluderShape::CONVEX_HULL){
        if (!hull) return;
        // (a hull without planes: a build without 3D physics, its bounds box drawn below)
        if (!hull->planes.empty()){
            for (const auto& edge : hull->edges)
                lines->addLine(world(hull->points[edge.first]), world(hull->points[edge.second]), color);
            return;
        }
    }
    const AABB box = getWaterExcluderLocalBox(excluder.shape, excluder.center, excluder.size, hull);
    if (box.isNull()) return;
    const Vector3 c = box.getCenter();
    const Vector3 h = box.getHalfSize();
    if (excluder.shape == WaterExcluderShape::SPHERE){
        const int segments = 32;
        for (int axis = 0; axis < 3; axis++){
            for (int i = 0; i < segments; i++){
                const float a0 = 6.28318530718f * (float)i / (float)segments;
                const float a1 = 6.28318530718f * (float)(i + 1) / (float)segments;
                auto point = [&](float a){
                    const float u = std::cos(a), v = std::sin(a);
                    if (axis == 0) return c + Vector3(0.0f, u * h.y, v * h.z);
                    if (axis == 1) return c + Vector3(u * h.x, 0.0f, v * h.z);
                    return c + Vector3(u * h.x, v * h.y, 0.0f);
                };
                lines->addLine(world(point(a0)), world(point(a1)), color);
            }
        }
        return;
    }
    const Vector3 p[8] = {
        world(c + Vector3(-h.x, -h.y, -h.z)), world(c + Vector3(h.x, -h.y, -h.z)), world(c + Vector3(h.x, -h.y, h.z)), world(c + Vector3(-h.x, -h.y, h.z)),
        world(c + Vector3(-h.x, h.y, -h.z)), world(c + Vector3(h.x, h.y, -h.z)), world(c + Vector3(h.x, h.y, h.z)), world(c + Vector3(-h.x, h.y, h.z))
    };
    const int edges[12][2] = {{0,1}, {1,2}, {2,3}, {3,0}, {4,5}, {5,6}, {6,7}, {7,4}, {0,4}, {1,5}, {2,6}, {3,7}};
    for (const auto& edge : edges) lines->addLine(p[edge[0]], p[edge[1]], color);
}

// A selected Water Wake's waterline footprint: the ellipse its wake starts from (cyan), with its
// length axis
void editor::SceneRender3D::createOrUpdateWaterWakeLines(Entity entity, const Transform& transform, const WaterWakeComponent& wake, bool visible){
    GizmoLineBatch* lines = &waterWakeLines;
    std::shared_ptr<WaterInteractionSystem> system = scene->findSystem<WaterInteractionSystem>();
    if (!transform.visible || !visible || !system) return;

    const WaterInteractionSystem::WakeFootprint shape = system->getWakeFootprint(entity, wake, transform);
    const WaterWakeFootprint& footprint = shape.footprint;
    const Vector4 color = wake.enabled ? Vector4(0.3f, 0.85f, 1.0f, 1.0f) : Vector4(0.6f, 0.6f, 0.6f, 1.0f);
    auto point = [&](float a){
        const Vector2 p = footprint.axisX * (std::cos(a) * footprint.radiusX) + footprint.axisZ * (std::sin(a) * footprint.radiusZ);
        return Vector3(shape.center.x + p.x, shape.center.y, shape.center.z + p.y);
    };
    const int segments = 48;
    for (int i = 0; i < segments; i++)
        lines->addLine(point(6.28318530718f * (float)i / (float)segments), point(6.28318530718f * (float)(i + 1) / (float)segments), color);
    lines->addLine(point(-1.57079632679f), point(1.57079632679f), color);
}

// A Buoyancy's columns: each from its bottom up the colliders' height, as WaterSystem samples
void editor::SceneRender3D::createOrUpdateBuoyancyLines(Entity entity, const Transform& transform, const BuoyancyComponent& buoyancy, bool visible, bool highlighted){
    GizmoLineBatch* lines = &buoyancyLines;
    if (!transform.visible || !visible) return;

    Vector3 min, max;
    const std::vector<Vector3> bottoms = WaterEditorUtils::columnBottoms(scene, entity, buoyancy, min, max);
    if (bottoms.empty()) return;
    const float height = max.y > min.y ? max.y - min.y : 1.0f;
    const Vector4 color = buoyancy.enabled ? Vector4(1.0f, 0.75f, 0.25f, highlighted ? 1.0f : 0.4f) : Vector4(0.6f, 0.6f, 0.6f, 0.4f);
    const float tick = std::max(0.02f, height * 0.05f);
    for (const Vector3& bottom : bottoms){
        const Vector3 a = transform.modelMatrix * bottom;
        const Vector3 b = transform.modelMatrix * (bottom + Vector3(0.0f, height, 0.0f));
        lines->addLine(a, b, color);
        lines->addLine(transform.modelMatrix * (bottom - Vector3(tick, 0.0f, 0.0f)), transform.modelMatrix * (bottom + Vector3(tick, 0.0f, 0.0f)), color);
        lines->addLine(transform.modelMatrix * (bottom - Vector3(0.0f, 0.0f, tick)), transform.modelMatrix * (bottom + Vector3(0.0f, 0.0f, tick)), color);
    }
}

// A Wheel Collider as the physics builds it: the wheel's circle at rest (its target position of the
// travel under the body's weight) facing its forward, and the suspension travel down the body's
// down axis; in Play the circle at its pose (getWorldPose), its contact and the force there
void editor::SceneRender3D::createOrUpdateWheelLines(Entity entity, const Transform& transform, const WheelColliderComponent& wheel, bool visible, bool highlighted){
    GizmoLineBatch* lines = &wheelLines;
    if (!transform.visible || !visible) return;

    // the body's up (the nearest Rigidbody above), else the parent's
    Quaternion bodyRotation = transform.worldRotation;
    for (Entity parent = transform.parent; parent != NULL_ENTITY;){
        const Transform* parentTransform = scene->findComponent<Transform>(parent);
        if (!parentTransform) break;
        bodyRotation = parentTransform->worldRotation;
        if (scene->findComponent<RigidbodyComponent>(parent)) break;
        parent = parentTransform->parent;
    }
    const Vector3 up = (bodyRotation * Vector3(0.0f, 1.0f, 0.0f)).normalized();
    Vector3 forward = transform.worldRotation * Vector3(0.0f, 0.0f, 1.0f);
    forward = forward - up * forward.dotProduct(up);
    forward = forward.squaredLength() > 1.0e-8f ? forward.normalized() : bodyRotation * Vector3(0.0f, 0.0f, 1.0f);

    const float alpha = highlighted ? 1.0f : 0.4f;
    const Vector4 color = wheel.enabled ? Vector4(0.45f, 0.95f, 0.35f, alpha) : Vector4(0.6f, 0.6f, 0.6f, alpha);
    const Vector4 travelColor = wheel.enabled ? Vector4(1.0f, 0.75f, 0.25f, alpha) : Vector4(0.6f, 0.6f, 0.6f, alpha);
    const float radius = std::max(0.0f, wheel.radius);
    const float travel = std::max(0.0f, wheel.suspensionDistance);
    // the read-outs are the last step's: after Stop they are left from Play
    const bool running = wheel.wheelIndex >= 0 && Engine::isSceneRunning(scene);

    Vector3 center;
    Vector3 wheelUp = up;
    Vector3 wheelForward = forward;
    Vector3 attach;
    if (running){
        center = wheel.worldPosePosition;
        wheelUp = wheel.worldPoseRotation * Vector3(0.0f, 1.0f, 0.0f);
        wheelForward = wheel.worldPoseRotation * Vector3(0.0f, 0.0f, 1.0f);
        attach = center + up * (travel * (1.0f - wheel.suspensionCompression));
    }else{
        attach = transform.modelMatrix * wheel.center;
        center = attach - up * (travel * (1.0f - std::clamp(wheel.suspensionSpring.targetPosition, 0.0f, 1.0f)));
    }
    const int segments = 32;
    auto point = [&](float a){ return center + (wheelUp * std::cos(a) + wheelForward * std::sin(a)) * radius; };
    for (int i = 0; i < segments; i++)
        lines->addLine(point(6.28318530718f * (float)i / (float)segments), point(6.28318530718f * (float)(i + 1) / (float)segments), color);
    // a spoke shows the spin
    lines->addLine(center, point(0.0f), color);
    lines->addLine(attach, attach - up * travel, travelColor);
    const float tick = std::max(0.02f, radius * 0.2f);
    const Vector3 side = up.crossProduct(forward);
    lines->addLine(attach - side * tick, attach + side * tick, travelColor);
    lines->addLine(attach - up * travel - side * tick, attach - up * travel + side * tick, travelColor);

    if (running && wheel.isGrounded){
        const Vector4 contactColor(1.0f, 0.2f, 0.2f, 1.0f);
        const Vector3 p = wheel.hit.point;
        lines->addLine(p - side * tick, p + side * tick, contactColor);
        lines->addLine(p - wheelForward * tick, p + wheelForward * tick, contactColor);
        // the push, a metre per sprung weight
        const float weight = std::max(1.0f, wheel.sprungMass * 9.81f);
        lines->addLine(p, p + wheel.hit.normal * std::min(3.0f, wheel.hit.force / weight), contactColor);
    }
}

// The upright capsule a CharacterController moves (as CharacterControllerSystem sizes it: radius by
// the larger of the X and Z scales, height by Y, no rotation), the band of the step it climbs over
// its feet, and the cone of the steepest slope it walks
void editor::SceneRender3D::createOrUpdateControllerLines(Entity entity, const Transform& transform, const CharacterControllerComponent& controller, bool visible, bool highlighted){
    GizmoLineBatch* lines = &controllerLines;
    if (!transform.visible || !visible) return;

    const Vector3 scale(std::fabs(transform.worldScale.x), std::fabs(transform.worldScale.y), std::fabs(transform.worldScale.z));
    const float radius = std::max(0.0f, controller.radius) * std::max(scale.x, scale.z);
    const float height = std::max(0.0f, controller.height) * scale.y;
    if (radius <= 0.0f) return;
    const float halfSegment = std::max(0.0f, height * 0.5f - radius);
    const Vector3 center = transform.worldPosition + controller.center * scale;
    const Vector3 top = center + Vector3(0.0f, halfSegment, 0.0f);
    const Vector3 bottom = center - Vector3(0.0f, halfSegment, 0.0f);
    const float alpha = highlighted ? 1.0f : 0.4f;
    const Vector4 color = controller.enabled ? Vector4(0.45f, 0.95f, 0.35f, alpha) : Vector4(0.6f, 0.6f, 0.6f, alpha);
    const int segments = 32;
    const float pi = 3.14159265f;

    auto circle = [&](const Vector3& at, float r, const Vector4& c){
        Vector3 previous;
        for (int i = 0; i <= segments; i++){
            const float a = 2.0f * pi * (float)i / (float)segments;
            const Vector3 point = at + Vector3(std::cos(a) * r, 0.0f, std::sin(a) * r);
            if (i > 0) lines->addLine(previous, point, c);
            previous = point;
        }
    };
    // the two rings, the four sides, and the half circles over and under them
    circle(top, radius, color);
    circle(bottom, radius, color);
    for (int k = 0; k < 4; k++){
        const float a = 0.5f * pi * (float)k;
        const Vector3 side(std::cos(a) * radius, 0.0f, std::sin(a) * radius);
        lines->addLine(top + side, bottom + side, color);
    }
    for (int plane = 0; plane < 2; plane++){
        Vector3 previousTop, previousBottom;
        for (int i = 0; i <= segments / 2; i++){
            const float a = pi * (float)i / (float)(segments / 2);
            const float h = std::cos(a) * radius;
            const float v = std::sin(a) * radius;
            const Vector3 offset = plane == 0 ? Vector3(h, 0.0f, 0.0f) : Vector3(0.0f, 0.0f, h);
            const Vector3 pointTop = top + offset + Vector3(0.0f, v, 0.0f);
            const Vector3 pointBottom = bottom + offset - Vector3(0.0f, v, 0.0f);
            if (i > 0){
                lines->addLine(previousTop, pointTop, color);
                lines->addLine(previousBottom, pointBottom, color);
            }
            previousTop = pointTop;
            previousBottom = pointBottom;
        }
    }

    const Vector3 feet = bottom - Vector3(0.0f, radius, 0.0f);
    const Vector4 bandColor(color.x, color.y, color.z, color.w * 0.6f);
    // the step band: what it climbs is below this ring
    if (controller.stepOffset > 0.0f)
        circle(feet + Vector3(0.0f, controller.stepOffset * scale.y, 0.0f), radius * 1.15f, bandColor);
    // the slope cone: surfaces steeper than slopeLimit (from the horizontal) are walls
    const float slope = std::clamp(controller.slopeLimit, 0.0f, 89.0f) * pi / 180.0f;
    const float reach = radius * 1.5f;
    for (int k = 0; k < 8; k++){
        const float a = 2.0f * pi * (float)k / 8.0f;
        const Vector3 out = feet + Vector3(std::cos(a) * reach, std::tan(slope) * reach, std::sin(a) * reach);
        lines->addLine(feet, out, bandColor);
    }
}

// A Spring Bones' chains (bone to bone, and the leaves' tips), each bone's Angle Limit as a cone
// around its current direction, and the colliders as wire spheres and capsules
void editor::SceneRender3D::createOrUpdateSpringBoneLines(Entity entity, const SpringBonesComponent& springs){
    GizmoLineBatch* lines = &springBoneLines;
    const Vector4 chainColor(0.3f, 0.9f, 1.0f, 1.0f);
    const Vector4 limitColor(0.3f, 0.9f, 1.0f, 0.35f);
    const Vector4 colliderColor(1.0f, 0.55f, 0.2f, 0.9f);
    const float pi = 3.14159265f;
    const int segments = 20;
    auto orthonormal = [](const Vector3& w, Vector3& u, Vector3& v){
        u = w.crossProduct(std::fabs(w.y) < 0.99f ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(1.0f, 0.0f, 0.0f)).normalized();
        v = w.crossProduct(u).normalized();
    };
    auto circle = [&](const Vector3& centre, const Vector3& u, const Vector3& v, float r, const Vector4& color){
        Vector3 previous;
        for (int i = 0; i <= segments; i++){
            const float angle = 2.0f * pi * (float)i / (float)segments;
            const Vector3 point = centre + (u * std::cos(angle) + v * std::sin(angle)) * r;
            if (i > 0) lines->addLine(previous, point, color);
            previous = point;
        }
    };
    std::vector<Entity> bones;
    std::vector<int> parents;
    for (const SpringBoneChain& chain : springs.chains){
        if (!anim::springChainBones(scene, entity, chain, bones, parents)) continue;
        const float limit = std::min(std::max(chain.angleLimit, 0.0f), 180.0f) * pi / 180.0f;
        std::vector<int> children(bones.size(), 0);
        for (size_t b = 1; b < bones.size(); b++) children[(size_t)parents[b]]++;
        for (size_t b = 0; b < bones.size(); b++){
            const TransformPose bone = computeWorldPose(*scene, bones[b]);
            Vector3 head = bone.position;
            Vector3 tip;
            bool hasTip = false;
            if (b > 0){
                const TransformPose parent = computeWorldPose(*scene, bones[(size_t)parents[b]]);
                lines->addLine(parent.position, head, chainColor);
            }
            if (children[b] == 0){
                // the leaf's tip, one parent-to-leaf offset further (the kernel's rule)
                const Transform& transform = scene->getComponent<Transform>(bones[b]);
                const Vector3 offset = transform.rotation.inverse() * transform.position;
                tip = head + bone.rotation * (offset * bone.scale);
                hasTip = (tip - head).length() > 1e-5f;
                if (hasTip) lines->addLine(head, tip, chainColor);
            }
            // the cone of each bone hanging from this one
            if (limit < pi - 1e-3f){
                for (size_t c = b + 1; c < bones.size() + (hasTip ? 1 : 0); c++){
                    Vector3 end;
                    if (c == bones.size()) end = tip;
                    else if (parents[c] == (int)b) end = computeWorldPose(*scene, bones[c]).position;
                    else continue;
                    Vector3 axis = end - head;
                    const float length = axis.length();
                    if (length < 1e-5f) continue;
                    axis = axis / length;
                    Vector3 u, v;
                    orthonormal(axis, u, v);
                    const Vector3 centre = head + axis * (length * std::cos(limit));
                    const float r = length * std::sin(limit);
                    circle(centre, u, v, r, limitColor);
                    for (int k = 0; k < 4; k++){
                        const float angle = 0.5f * pi * (float)k;
                        lines->addLine(head, centre + (u * std::cos(angle) + v * std::sin(angle)) * r, limitColor);
                    }
                }
            }
        }
    }
    for (const SpringBoneCollider& collider : springs.colliders){
        anim::SpringColliderWorld world;
        if (!anim::springColliderWorld(scene, entity, collider, world)) continue;
        Vector3 w = world.b - world.a;
        const bool capsule = w.length() > 1e-6f;
        w = capsule ? w.normalized() : Vector3(0.0f, 1.0f, 0.0f);
        Vector3 u, v;
        orthonormal(w, u, v);
        for (const Vector3& centre : {world.a, world.b}){
            circle(centre, u, v, world.radius, colliderColor);
            circle(centre, u, w, world.radius, colliderColor);
            circle(centre, v, w, world.radius, colliderColor);
            if (!capsule) break;
        }
        if (capsule){
            for (int k = 0; k < 4; k++){
                const float angle = 0.5f * pi * (float)k;
                const Vector3 side = (u * std::cos(angle) + v * std::sin(angle)) * world.radius;
                lines->addLine(world.a + side, world.b + side, colliderColor);
            }
        }
    }
    // the Move tool's handles: each collider's centre and radius point (the selected one orange)
    for (int h = 0; h < (int)springs.colliders.size() * SPRING_HANDLES; h++){
        Vector3 point;
        if (!getSpringHandleWorld(entity, h, point)) continue;
        const float half = getPointHandleHalfSize(point);
        const bool selected = getSelectedSpringHandleEntity() == entity && getSelectedSpringHandleIndex() == h;
        const Vector4 color = selected ? Vector4(1.0f, 0.6f, 0.0f, 1.0f) : Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        lines->addLine(point - Vector3(half, 0, 0), point + Vector3(half, 0, 0), color);
        lines->addLine(point - Vector3(0, half, 0), point + Vector3(0, half, 0), color);
        lines->addLine(point - Vector3(0, 0, half), point + Vector3(0, 0, half), color);
    }
}

// The capsules of a Capsule Shadow Caster on their bones (CapsuleShadows::toWorld, as the renderer
// places them), and with its GameObject selected, the handles the Move tool drags: each capsule's
// two ends and a point on its surface for the radius
void editor::SceneRender3D::createOrUpdateCapsuleShadowLines(Entity entity, const Transform& transform, const CapsuleShadowCasterComponent& caster,
                                                             bool visible, bool selected){
    GizmoLineBatch* lines = &capsuleShadowLines;
    if (!transform.visible || !visible) return;

    const float alpha = selected ? 1.0f : 0.5f;
    const Vector4 color = caster.enabled ? Vector4(0.95f, 0.75f, 0.3f, alpha) : Vector4(0.6f, 0.6f, 0.6f, alpha);
    const Vector4 handleColor(1.0f, 1.0f, 1.0f, 1.0f);
    const Vector4 selectedHandleColor(1.0f, 0.6f, 0.0f, 1.0f);
    const bool hasHandleSelection = getSelectedCapsuleHandleEntity() == entity;
    const int segments = 24;
    const float pi = 3.14159265f;

    const size_t count = std::min(caster.capsules.size(), (size_t)CapsuleShadowCasterComponent::MAX_CAPSULES);
    for (size_t c = 0; c < count; c++){
        CapsuleShadows::World capsule;
        if (!getCapsuleWorld(entity, c, capsule)) continue;

        // a frame across the segment: u and v span the rings, w runs from a to b
        Vector3 w = capsule.b - capsule.a;
        if (w.squaredLength() < 1e-12f) w = Vector3(0.0f, 1.0f, 0.0f);
        w.normalize();
        const Vector3 u = w.crossProduct(std::fabs(w.y) < 0.99f ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(1.0f, 0.0f, 0.0f)).normalized();
        const Vector3 v = w.crossProduct(u).normalized();
        const float r = capsule.radius;

        // the two rings, the four sides, and the half circles over each end in the two planes
        for (const Vector3& center : {capsule.a, capsule.b}){
            Vector3 previous;
            for (int i = 0; i <= segments; i++){
                const float angle = 2.0f * pi * (float)i / (float)segments;
                const Vector3 point = center + (u * std::cos(angle) + v * std::sin(angle)) * r;
                if (i > 0) lines->addLine(previous, point, color);
                previous = point;
            }
        }
        for (int k = 0; k < 4; k++){
            const float angle = 0.5f * pi * (float)k;
            const Vector3 side = (u * std::cos(angle) + v * std::sin(angle)) * r;
            lines->addLine(capsule.a + side, capsule.b + side, color);
        }
        for (const Vector3& plane : {u, v}){
            Vector3 previousA, previousB;
            for (int i = 0; i <= segments / 2; i++){
                const float angle = pi * (float)i / (float)(segments / 2);
                const Vector3 across = plane * (std::cos(angle) * r);
                const Vector3 along = w * (std::sin(angle) * r);
                const Vector3 pointA = capsule.a + across - along;
                const Vector3 pointB = capsule.b + across + along;
                if (i > 0){
                    lines->addLine(previousA, pointA, color);
                    lines->addLine(previousB, pointB, color);
                }
                previousA = pointA;
                previousB = pointB;
            }
        }

        if (!selected) continue;
        for (int h = 0; h < CAPSULE_HANDLES; h++){
            const int index = (int)c * CAPSULE_HANDLES + h;
            Vector3 worldPoint;
            if (!getCapsuleHandleWorld(entity, index, worldPoint)) continue;
            const bool handleSelected = hasHandleSelection && index == getSelectedCapsuleHandleIndex();
            const Vector4& crossColor = handleSelected ? selectedHandleColor : handleColor;
            const float halfSize = getPointHandleHalfSize(worldPoint) * (handleSelected ? 0.75f : 0.5f);
            lines->addLine(worldPoint - Vector3(halfSize, 0, 0), worldPoint + Vector3(halfSize, 0, 0), crossColor);
            lines->addLine(worldPoint - Vector3(0, halfSize, 0), worldPoint + Vector3(0, halfSize, 0), crossColor);
            lines->addLine(worldPoint - Vector3(0, 0, halfSize), worldPoint + Vector3(0, 0, halfSize), crossColor);
        }
    }
}

// endpoint handles for a selected Lines entity, drawn as small 3-axis crosses
// (orientation-independent in 3D); the sub-selected endpoint is drawn bigger
// and in the selection color
void editor::SceneRender3D::createOrUpdateLinePointLines(Entity entity, const Transform& transform, const LineRendererComponent& lines, bool visible){
    GizmoLineBatch* handlesObj = &linePointLines;

    if (!transform.visible || !visible){
        return;
    }

    const Vector4 handleColor(1.0f, 1.0f, 1.0f, 1.0f);
    const Vector4 selectedHandleColor(1.0f, 0.6f, 0.0f, 1.0f);
    bool hasPointSelection = (getSelectedLinePointEntity() == entity);

    // a polyline's points, or each segment's ends
    const std::vector<Vector3> points = getLinePointWorldPositions(lines, transform);
    for (size_t i = 0; i < points.size(); i++){
        const Vector3& worldPoint = points[i];

        bool pointSelected = hasPointSelection && ((int)i == getSelectedLinePointIndex());
        const Vector4& color = pointSelected ? selectedHandleColor : handleColor;
        float halfSize = getPointHandleHalfSize(worldPoint) * (pointSelected ? 0.75f : 0.5f);

        handlesObj->addLine(worldPoint - Vector3(halfSize, 0, 0), worldPoint + Vector3(halfSize, 0, 0), color);
        handlesObj->addLine(worldPoint - Vector3(0, halfSize, 0), worldPoint + Vector3(0, halfSize, 0), color);
        handlesObj->addLine(worldPoint - Vector3(0, 0, halfSize), worldPoint + Vector3(0, 0, halfSize), color);
    }
}

// vertex handles for a selected Polygon / MeshPolygon entity, drawn as small
// 3-axis crosses; the sub-selected vertex is drawn bigger and in the selection color
void editor::SceneRender3D::createOrUpdatePolygonPointLines(Entity entity, const Transform& transform, const std::vector<PolygonPoint>& points, bool isMesh, bool visible){
    GizmoLineBatch* handlesObj = &polygonPointLines;

    if (!transform.visible || !visible){
        return;
    }

    const Vector4 handleColor(1.0f, 1.0f, 1.0f, 1.0f);
    const Vector4 selectedHandleColor(1.0f, 0.6f, 0.0f, 1.0f);
    bool hasPointSelection = (getSelectedPolygonPointEntity() == entity && isSelectedPolygonPointMesh() == isMesh);

    for (size_t i = 0; i < points.size(); i++){
        Vector3 worldPoint = transform.modelMatrix * points[i].position;

        bool pointSelected = hasPointSelection && ((int)i == getSelectedPolygonPointIndex());
        const Vector4& color = pointSelected ? selectedHandleColor : handleColor;
        float halfSize = getPointHandleHalfSize(worldPoint) * (pointSelected ? 0.75f : 0.5f);

        handlesObj->addLine(worldPoint - Vector3(halfSize, 0, 0), worldPoint + Vector3(halfSize, 0, 0), color);
        handlesObj->addLine(worldPoint - Vector3(0, halfSize, 0), worldPoint + Vector3(0, halfSize, 0), color);
        handlesObj->addLine(worldPoint - Vector3(0, 0, halfSize), worldPoint + Vector3(0, 0, halfSize), color);
    }
}

// path of a selected TranslateTracks entity: a polyline through its keyframe
// values (in the action target's parent space) with small 3-axis cross handles;
// the sub-selected point is drawn bigger and in the selection color
void editor::SceneRender3D::createOrUpdateTrackLines(Entity entity, const TranslateTracksComponent& tracks, bool visible){
    GizmoLineBatch* trackObj = &trackLines;

    if (!visible){
        return;
    }

    const Vector4 pathColor(0.4f, 0.75f, 1.0f, 1.0f);
    const Vector4 handleColor(1.0f, 1.0f, 1.0f, 1.0f);
    const Vector4 selectedHandleColor(1.0f, 0.6f, 0.0f, 1.0f);
    bool hasPointSelection = (getSelectedTrackPointEntity() == entity);

    Matrix4 worldMatrix = getTrackPointsWorldMatrix(entity);

    Vector3 prevWorldPoint;
    for (size_t i = 0; i < tracks.values.size(); i++){
        Vector3 worldPoint = worldMatrix * tracks.values[i];

        if (i > 0){
            trackObj->addLine(prevWorldPoint, worldPoint, pathColor);
        }
        prevWorldPoint = worldPoint;

        bool pointSelected = hasPointSelection && ((int)i == getSelectedTrackPointIndex());
        const Vector4& color = pointSelected ? selectedHandleColor : handleColor;
        float halfSize = getPointHandleHalfSize(worldPoint) * (pointSelected ? 0.75f : 0.5f);

        trackObj->addLine(worldPoint - Vector3(halfSize, 0, 0), worldPoint + Vector3(halfSize, 0, 0), color);
        trackObj->addLine(worldPoint - Vector3(0, halfSize, 0), worldPoint + Vector3(0, halfSize, 0), color);
        trackObj->addLine(worldPoint - Vector3(0, 0, halfSize), worldPoint + Vector3(0, 0, halfSize), color);
    }
}

void editor::SceneRender3D::createOrUpdateBoneLines(Entity entity, const ModelComponent& model, bool visible, bool highlighted){
    GizmoLineBatch* boneLinesObj = &boneLines;

    if (!visible){
        return;
    }

    float alpha = highlighted ? 1.0f : 0.5f;
    const Vector4 boneColor(0.9f, 0.9f, 0.2f, alpha);
    const Vector4 tipColor(1.0f, 0.5f, 0.1f, alpha);

    // a bone's position from the Animator's pose where its Transform is not written (Write Bones: Exposed)
    for (const BoneOverlaySegment& segment : boneOverlaySegments(scene, model)) {
        const Vector3& bonePos = segment.bone;

        if (segment.hasParent) {
            const Vector3& parentPos = segment.parent;
            Vector3 dir = bonePos - parentPos;
            float length = dir.length();

            if (length < 1e-6f) continue;

            dir = dir / length;

            // Build perpendicular basis
            Vector3 up = (std::abs(dir.y) < 0.99f) ? Vector3(0, 1, 0) : Vector3(1, 0, 0);
            Vector3 right = dir.crossProduct(up).normalized();
            up = right.crossProduct(dir).normalized();

            // Wireframe pyramid: base near parent, tip at child
            float baseOffset = length * 0.15f;
            float baseSize = length * 0.08f;
            Vector3 baseCenter = parentPos + dir * baseOffset;

            Vector3 b0 = baseCenter + (right + up) * baseSize;
            Vector3 b1 = baseCenter + (right - up) * baseSize;
            Vector3 b2 = baseCenter + (right * -1.0f - up) * baseSize;
            Vector3 b3 = baseCenter + (up - right) * baseSize;

            // Base square
            boneLinesObj->addLine(b0, b1, boneColor);
            boneLinesObj->addLine(b1, b2, boneColor);
            boneLinesObj->addLine(b2, b3, boneColor);
            boneLinesObj->addLine(b3, b0, boneColor);

            // Lines from parent to base
            boneLinesObj->addLine(parentPos, b0, tipColor);
            boneLinesObj->addLine(parentPos, b1, tipColor);
            boneLinesObj->addLine(parentPos, b2, tipColor);
            boneLinesObj->addLine(parentPos, b3, tipColor);

            // Lines from base to child tip
            boneLinesObj->addLine(b0, bonePos, boneColor);
            boneLinesObj->addLine(b1, bonePos, boneColor);
            boneLinesObj->addLine(b2, bonePos, boneColor);
            boneLinesObj->addLine(b3, bonePos, boneColor);
        } else {
            // A root (its parent is no bone, or there is none): a small octahedron marker
            float markSize = 0.03f;
            boneLinesObj->addLine(bonePos + Vector3(0, markSize, 0), bonePos + Vector3(markSize, 0, 0), tipColor);
            boneLinesObj->addLine(bonePos + Vector3(markSize, 0, 0), bonePos + Vector3(0, -markSize, 0), tipColor);
            boneLinesObj->addLine(bonePos + Vector3(0, -markSize, 0), bonePos + Vector3(-markSize, 0, 0), tipColor);
            boneLinesObj->addLine(bonePos + Vector3(-markSize, 0, 0), bonePos + Vector3(0, markSize, 0), tipColor);

            boneLinesObj->addLine(bonePos + Vector3(0, markSize, 0), bonePos + Vector3(0, 0, markSize), tipColor);
            boneLinesObj->addLine(bonePos + Vector3(0, 0, markSize), bonePos + Vector3(0, -markSize, 0), tipColor);
            boneLinesObj->addLine(bonePos + Vector3(0, -markSize, 0), bonePos + Vector3(0, 0, -markSize), tipColor);
            boneLinesObj->addLine(bonePos + Vector3(0, 0, -markSize), bonePos + Vector3(0, markSize, 0), tipColor);
        }
    }
}

void editor::SceneRender3D::createOrUpdateBodyLines(Entity entity, const Transform& transform, const RigidbodyComponent& body, bool visible, bool highlighted) {
    if (!transform.visible || !visible || body.colliders.empty()) {
        return;
    }
    BodyObjects& bo = bodyObjects[entity];

    float alpha = highlighted ? 1.0f : 0.35f;
    const Vector4 bodyColor(0.2f, 0.95f, 0.95f, alpha);
    const Vector4 triggerColor(1.0f, 0.9f, 0.15f, alpha);
    const Vector4 centerColor(1.0f, 0.4f, 0.1f, alpha);

    // the same wireframes as the runtime debug draw (PhysicsDebugLines), at the Transform
    PhysicsDebugLines::Pose pose;
    pose.position = transform.worldPosition;
    pose.rotation = transform.worldRotation;
    pose.scale = transform.worldScale;
    PhysicsDebugLines::bodyEdges(scene, entity, transform, body, pose, bo.shapeEdgeCaches,
        [&](const Vector3& a, const Vector3& b, size_t collider) {
            bodyLines.addLine(a, b, (collider < body.colliders.size() && body.colliders[collider].isTrigger) ? triggerColor : bodyColor);
        });

    // the centre of mass of the selected body: given, or computed from primitive colliders
    // (mesh-sourced ones would be built every frame)
    if (highlighted) {
        bool hasCenter = false;
        Vector3 center = body.centerOfMass;
        if (!body.automaticCenterOfMass) {
            hasCenter = true;
        } else {
            bool primitives = true;
            for (const Collider3D& collider : body.colliders) {
                if (collider.type == Collider3DType::MESH || collider.type == Collider3DType::HEIGHTFIELD ||
                        (collider.type == Collider3DType::CONVEX_HULL && collider.source != Collider3DSource::RAW_VERTICES)) {
                    primitives = false;
                }
            }
            PhysicsSystem::MassInfo3D info;
            if (primitives && scene->getSystem<PhysicsSystem>()->computeMassProperties3D(entity, body, info)) {
                center = info.centerOfMass;
                hasCenter = true;
            }
        }
        if (hasCenter) {
            const Vector3 world = transform.worldPosition + transform.worldRotation * center;
            PhysicsDebugLines::crossMark(world, 0.08f, [&](const Vector3& a, const Vector3& b) { bodyLines.addLine(a, b, centerColor); });
            LineDrawUtils::addRing3D(&bodyLines, world, Vector3(0, 1, 0), 0.06f, centerColor, 12);
            LineDrawUtils::addRing3D(&bodyLines, world, Vector3(1, 0, 0), 0.06f, centerColor, 12);
        }
    }
}

void editor::SceneRender3D::createOrUpdateJointLines(Entity entity, const Joint3DComponent& joint, bool visible, bool highlighted){
    GizmoLineBatch* jointLinesObj = &jointLines;

    if (!visible){
        return;
    }

    float alpha = highlighted ? 1.0f : 0.35f;

    const Vector4 jointColor(0.95f, 0.75f, 0.2f, alpha);
    const Vector4 helperColor(0.85f, 0.85f, 0.85f, 0.8f * alpha);
    const Vector4 axisColor(0.2f, 0.9f, 1.0f, alpha);
    const Vector4 limitColor(1.0f, 0.35f, 0.35f, alpha);

    // the bodies at their Transforms (LOCAL anchors are points of them)
    auto poseOf = [&](Entity bodyEntity, PhysicsDebugLines::Pose& pose) -> bool {
        Transform* transform = scene->findComponent<Transform>(bodyEntity);
        if (!transform) return false;
        pose.position = transform->worldPosition;
        pose.rotation = transform->worldRotation;
        pose.scale = transform->worldScale;
        return true;
    };
    PhysicsDebugLines::jointEdges(scene, joint, poseOf, [&](const Vector3& a, const Vector3& b, int kind) {
        const Vector4& color = kind == 0 ? jointColor : (kind == 1 ? helperColor : (kind == 2 ? axisColor : limitColor));
        jointLinesObj->addLine(a, b, color);
    });
}

namespace {

    // a light's shape is drawn in its own space, then placed at its position and rotation
    Matrix4 lightGizmoMatrix(const Transform& transform){
        return Matrix4::composeTRS(transform.worldPosition, transform.worldRotation, Vector3(1.0f, 1.0f, 1.0f));
    }

}

void editor::SceneRender3D::createDirectionalLightArrow(const Transform& transform, const LightComponent& light) {
    if (light.direction == Vector3::ZERO){
        return;
    }
    GizmoLineList local;
    GizmoLineList* lo = &local;

    Vector3 position = Vector3(0, 0, 0);  // Start position
    float arrowLength = 4.0f;  // Length of the main arrow shaft
    float arrowHeadLength = 3.6f;  // Length of the arrow head
    float arrowHeadWidth = 1.0f;   // Width of the arrow head

    Vector4 arrowColor = Vector4(1.0, 1.0, 0.0, 1.0); // Yellow color for directional light
    Vector3 direction = light.direction.normalized();

    // Main arrow shaft
    Vector3 endPos = position + direction * arrowLength;
    lo->addLine(position, endPos, arrowColor);

    // Use the same local projection frame as runtime lighting and shadows.
    Vector3 up = light.getLocalSpotProjectionUp();
    Vector3 right = direction.crossProduct(up).normalized();

    // Arrow head base position
    Vector3 arrowHeadBase = endPos - direction * arrowHeadLength;

    // Arrow head vertices (4 points forming a diamond shape)
    Vector3 arrowHead1 = arrowHeadBase + right * arrowHeadWidth;
    Vector3 arrowHead2 = arrowHeadBase + up * arrowHeadWidth;
    Vector3 arrowHead3 = arrowHeadBase - right * arrowHeadWidth;
    Vector3 arrowHead4 = arrowHeadBase - up * arrowHeadWidth;

    // Draw arrow head lines
    lo->addLine(endPos, arrowHead1, arrowColor);
    lo->addLine(endPos, arrowHead2, arrowColor);
    lo->addLine(endPos, arrowHead3, arrowColor);
    lo->addLine(endPos, arrowHead4, arrowColor);

    // Connect arrow head base points to form a diamond
    lo->addLine(arrowHead1, arrowHead2, arrowColor);
    lo->addLine(arrowHead2, arrowHead3, arrowColor);
    lo->addLine(arrowHead3, arrowHead4, arrowColor);
    lo->addLine(arrowHead4, arrowHead1, arrowColor);

    // Optional: Add some additional lines for better visualization
    lo->addLine(arrowHead1, arrowHead3, arrowColor * 0.7f); // Cross lines with slightly dimmer color
    lo->addLine(arrowHead2, arrowHead4, arrowColor * 0.7f);
    lightLines.addLines(local, lightGizmoMatrix(transform));
}

void editor::SceneRender3D::createPointLightSphere(const Transform& transform, const LightComponent& light) {
    float range = (light.range > 0.0f) ? light.range : camera->getFarClip();
    GizmoLineList local;
    GizmoLineList* lo = &local;

    Vector3 position = Vector3(0, 0, 0);  // Start position
    Vector4 sphereColor = Vector4(0.0, 1.0, 1.0, 0.8); // Cyan color for point light

    const int numSegments = 16;
    const float angleStep = 2.0f * M_PI / numSegments;

    // Draw three orthogonal circles to represent the sphere

    // XY plane circle
    for (int i = 0; i < numSegments; i++) {
        float angle1 = i * angleStep;
        float angle2 = ((i + 1) % numSegments) * angleStep;

        Vector3 point1 = position + Vector3(std::cos(angle1) * range, std::sin(angle1) * range, 0);
        Vector3 point2 = position + Vector3(std::cos(angle2) * range, std::sin(angle2) * range, 0);

        lo->addLine(point1, point2, sphereColor);
    }

    // XZ plane circle
    for (int i = 0; i < numSegments; i++) {
        float angle1 = i * angleStep;
        float angle2 = ((i + 1) % numSegments) * angleStep;

        Vector3 point1 = position + Vector3(std::cos(angle1) * range, 0, std::sin(angle1) * range);
        Vector3 point2 = position + Vector3(std::cos(angle2) * range, 0, std::sin(angle2) * range);

        lo->addLine(point1, point2, sphereColor);
    }

    // YZ plane circle
    for (int i = 0; i < numSegments; i++) {
        float angle1 = i * angleStep;
        float angle2 = ((i + 1) % numSegments) * angleStep;

        Vector3 point1 = position + Vector3(0, std::cos(angle1) * range, std::sin(angle1) * range);
        Vector3 point2 = position + Vector3(0, std::cos(angle2) * range, std::sin(angle2) * range);

        lo->addLine(point1, point2, sphereColor);
    }
    lightLines.addLines(local, lightGizmoMatrix(transform));
}

void editor::SceneRender3D::createSpotLightCones(const Transform& transform, const LightComponent& light) {
    if (light.direction == Vector3::ZERO){
        return;
    }

    // with light.range 0 the shadow camera's far is the camera's
    float range = (light.range > 0.0f) ? light.range : camera->getFarClip();
    GizmoLineList local;
    GizmoLineList* lo = &local;

    Vector3 position = Vector3(0,0,0);  // Start position
    Vector3 direction = light.direction.normalized();

    // Calculate cone radii at the end of the light range
    float innerRadius = range * std::tan(std::acos(light.innerConeCos));
    float outerRadius = range * std::tan(std::acos(light.outerConeCos));

    // Use the same local projection frame as runtime lighting and shadows.
    Vector3 up = light.getLocalSpotProjectionUp();
    Vector3 right = direction.crossProduct(up).normalized();

    // End position of the cone
    Vector3 endPos = position + direction * range;

    const int numSegments = 12;
    const float angleStep = 2.0f * M_PI / numSegments;

    // Colors for inner and outer cones
    Vector4 innerConeColor = Vector4(1.0, 1.0, 0.0, 0.8); // Yellow for inner cone
    Vector4 outerConeColor = Vector4(1.0, 0.5, 0.0, 0.6); // Orange for outer cone
    // S105 R70: an inner cone wider than the outer one is a mistake the shader hides: both draw red
    if (light.innerConeCos < light.outerConeCos){
        innerConeColor = Vector4(1.0, 0.15, 0.15, 0.9);
        outerConeColor = Vector4(1.0, 0.15, 0.15, 0.9);
    }

    if (light.spotMaskReady){
        float outerHalfWidth = outerRadius * light.spotMaskAspect;
        Vector3 corners[4] = {
            endPos - right * outerHalfWidth - up * outerRadius,
            endPos + right * outerHalfWidth - up * outerRadius,
            endPos + right * outerHalfWidth + up * outerRadius,
            endPos - right * outerHalfWidth + up * outerRadius
        };

        for (int i = 0; i < 4; i++){
            lo->addLine(position, corners[i], outerConeColor);
            lo->addLine(corners[i], corners[(i + 1) % 4], outerConeColor);
        }
        lo->addLine(position, endPos, Vector4(0.8, 0.8, 0.8, 1.0));
        lightLines.addLines(local, lightGizmoMatrix(transform));
        return;
    }

    // Draw outer cone
    for (int i = 0; i < numSegments; i++) {
        float angle1 = i * angleStep;
        float angle2 = ((i + 1) % numSegments) * angleStep;

        // Calculate points on the outer cone circle
        Vector3 point1 = endPos + (right * std::cos(angle1) + up * std::sin(angle1)) * outerRadius;
        Vector3 point2 = endPos + (right * std::cos(angle2) + up * std::sin(angle2)) * outerRadius;

        // Lines from light position to circle points
        lo->addLine(position, point1, outerConeColor);

        // Circle at the end of the cone
        lo->addLine(point1, point2, outerConeColor);
    }

    // Draw inner cone
    for (int i = 0; i < numSegments; i++) {
        float angle1 = i * angleStep;
        float angle2 = ((i + 1) % numSegments) * angleStep;

        // Calculate points on the inner cone circle
        Vector3 point1 = endPos + (right * std::cos(angle1) + up * std::sin(angle1)) * innerRadius;
        Vector3 point2 = endPos + (right * std::cos(angle2) + up * std::sin(angle2)) * innerRadius;

        // Lines from light position to circle points
        lo->addLine(position, point1, innerConeColor);

        // Circle at the end of the cone
        lo->addLine(point1, point2, innerConeColor);
    }

    // Draw central direction line
    lo->addLine(position, endPos, Vector4(0.8, 0.8, 0.8, 1.0));
    lightLines.addLines(local, lightGizmoMatrix(transform));
}

void editor::SceneRender3D::createAreaLightShape(Entity entity, const Transform& transform, const LightComponent& light, bool isSelected) {
    if (light.direction == Vector3::ZERO){
        return;
    }
    GizmoLineList local;
    const float halfWidth = light.getAreaHalfWidth();
    const float halfHeight = light.getAreaHalfHeight();

    // the light's local frame, as the renderer's (RenderSystem: right = forward x up)
    const Vector3 forward = light.direction.normalized();
    const Vector3 up = light.getLocalSpotProjectionUp();
    const Vector3 right = forward.crossProduct(up).normalized();
    const Vector4 color = isSelected ? Vector4(1.0f, 0.85f, 0.2f, 1.0f) : Vector4(1.0f, 0.85f, 0.2f, 0.55f);

    if (light.areaShape == AreaLightShape::DISC){
        const int segments = 32;
        Vector3 previous = right * halfWidth;
        for (int i = 1; i <= segments; i++){
            const float angle = 2.0f * (float)M_PI * (float)i / (float)segments;
            const Vector3 point = right * (std::cos(angle) * halfWidth) + up * (std::sin(angle) * halfHeight);
            local.addLine(previous, point, color);
            previous = point;
        }
    }else{
        const Vector3 corners[4] = {
            right * -halfWidth + up * -halfHeight, right * halfWidth + up * -halfHeight,
            right * halfWidth + up * halfHeight, right * -halfWidth + up * halfHeight};
        for (int i = 0; i < 4; i++){
            local.addLine(corners[i], corners[(i + 1) % 4], color);
        }
        local.addLine(corners[0], corners[2], color * 0.6f);
        local.addLine(corners[1], corners[3], color * 0.6f);
    }
    // the normal: the side it lights
    const float normalLength = std::max(0.25f, std::min(halfWidth, halfHeight));
    local.addLine(Vector3(0.0f, 0.0f, 0.0f), forward * normalLength, Vector4(0.9f, 0.9f, 0.9f, color.w));
    local.addLine(forward * normalLength, forward * (normalLength * 0.8f) + right * (normalLength * 0.1f), Vector4(0.9f, 0.9f, 0.9f, color.w));
    local.addLine(forward * normalLength, forward * (normalLength * 0.8f) - right * (normalLength * 0.1f), Vector4(0.9f, 0.9f, 0.9f, color.w));

    if (isSelected){
        // the size handles (SceneRender::getAreaHandleWorld): crosses in the light's plane
        const Vector4 handleColor(1.0f, 1.0f, 1.0f, 1.0f);
        const Vector4 selectedHandleColor(1.0f, 0.6f, 0.0f, 1.0f);
        const int handles = light.areaShape == AreaLightShape::DISC ? 1 : 2;
        for (int h = 0; h < handles; h++){
            const Vector3 at = (h == 0) ? right * halfWidth : up * halfHeight;
            Vector3 worldPoint;
            if (!getAreaHandleWorld(entity, h, worldPoint)) continue;
            const bool handleSelected = getSelectedAreaHandleEntity() == entity && getSelectedAreaHandleIndex() == h;
            const float halfSize = getPointHandleHalfSize(worldPoint) * (handleSelected ? 0.75f : 0.5f);
            const Vector4& crossColor = handleSelected ? selectedHandleColor : handleColor;
            local.addLine(at - right * halfSize, at + right * halfSize, crossColor);
            local.addLine(at - up * halfSize, at + up * halfSize, crossColor);
            local.addLine(at - forward * halfSize, at + forward * halfSize, crossColor);
        }
    }
    lightLines.addLines(local, lightGizmoMatrix(transform));
}


void editor::SceneRender3D::dropGoneGizmos(){
    SceneRender::dropGoneGizmos();

    const RenderSystem& render = *scene->getSystem<RenderSystem>();
    dropGoneGizmos(icons, render);
    for (GizmoLineBatch* batch : lineBatches()) {
        dropGoneGizmos(*batch, render);
    }
}

void editor::SceneRender3D::hideAllGizmos(){
    SceneRender::hideAllGizmos();

    lines->setVisible(false);
    icons.hide();
    for (GizmoLineBatch* batch : lineBatches()) {
        batch->hide();
    }
}

void editor::SceneRender3D::activate(){
    SceneRender::activate();

    if (!isPreviewCameraActive()){
        Engine::addSceneLayer(viewgizmo.getScene());
    }
}

// the orientation gizmo the overlay layer shows renders into its own framebuffer first
void editor::SceneRender3D::drawOverlayTargets(){
    Scene* gizmoScene = viewgizmo.getScene();
    Framebuffer* gizmoTarget = viewgizmo.getFramebuffer();
    gizmoScene->update(Engine::getDeltatime());
    if (!gizmoTarget->isCreated()){
        JE_GPU_ALLOC_SCOPE(Editor, "Orientation gizmo");
        gizmoTarget->create();
    }
    Engine::drawView(SCENE_VIEW_ID, gizmoTarget, {{gizmoScene, gizmoScene->getCamera(),
        Rect(0, 0, (float)gizmoTarget->getWidth(), (float)gizmoTarget->getHeight()), false, false}});
}

void editor::SceneRender3D::setOverlayScale(float scale){
    float previous = overlayScale;
    SceneRender::setOverlayScale(scale);
    if (overlayScale == previous){
        return;
    }
    viewgizmo.setFramebufferSize(std::max(128, (int)std::lround(100.0f * overlayScale)));
}

void editor::SceneRender3D::zoomCamera(float amount){
    if (amount == 0.0f){
        return;
    }

    float distance = camera->getDistanceFromTarget();
    float newDistance = std::clamp(distance - amount, MIN_EDITOR_CAMERA_DISTANCE, MAX_EDITOR_CAMERA_DISTANCE);

    camera->zoom(distance - newDistance);
}

float editor::SceneRender3D::getWalkSpeedOffset() const{
    return walkSpeedOffset;
}

void editor::SceneRender3D::setWalkSpeedOffset(float offset){
    walkSpeedOffset = std::clamp(
        offset,
        MIN_EDITOR_WALK_SPEED - DEFAULT_EDITOR_WALK_SPEED,
        MAX_EDITOR_WALK_SPEED - DEFAULT_EDITOR_WALK_SPEED);
}

void editor::SceneRender3D::updateSelLines(std::vector<OBB> obbs){
    fillSelectionLines(selLines, obbs, true);
}

void editor::SceneRender3D::update(std::vector<Entity> selEntities, std::vector<Entity> entities, Entity mainCamera, const SceneDisplaySettings& settings){
    SceneRender::update(selEntities, entities, mainCamera, settings);

    // pose animation handles, floor and ghosts (hidden while playing or previewing a camera)
    poseViewport->update(camera, getViewWidth(), getViewHeight(), overlayScale, isPlaying || isPreviewCameraActive());

    if (isPreviewCameraActive()){
        return;
    }

    lines->setVisible(displaySettings.showGrid3D);

    float spacing = displaySettings.gridSpacing3D;
    if (spacing <= 0.0f) spacing = 1.0f;

    int linesStepChange = std::max(1, (int)(camera->getFarClip() / 2));
    int cameraLineStepX = (int)(camera->getWorldPosition().x / linesStepChange) * linesStepChange;
    int cameraLineStepZ = (int)(camera->getWorldPosition().z / linesStepChange) * linesStepChange;
    bool spacingChanged = (lastGridSpacing != spacing);
    bool farClipChanged = (lastGridFarClip != camera->getFarClip());
    if (cameraLineStepX != linesOffset.x || cameraLineStepZ != linesOffset.y || spacingChanged || farClipChanged){
        linesOffset = Vector2(cameraLineStepX, cameraLineStepZ);
        lastGridSpacing = spacing;
        lastGridFarClip = camera->getFarClip();

        createLines();
    }

    viewgizmo.applyRotation(camera);

    uilayer.updateCameraGauge(camera->getDistanceFromTarget(), MIN_EDITOR_CAMERA_DISTANCE, MAX_EDITOR_CAMERA_DISTANCE);

    std::set<Entity> selectedEntities(selEntities.begin(), selEntities.end());

    // Several overlay types ask whether the same entity contains a selected child.
    // Build that answer once per update instead of scanning the Transform array in
    // isParentOf() for every body, line, polygon, joint and model. Keep the array
    // order check used by isParentOf(), including its direct-parent exception.
    std::unordered_set<Entity> selectedAncestors;
    auto transforms = scene->getComponentArray<Transform>();
    for (Entity selected : selectedEntities){
        selectedAncestors.insert(selected);
        Transform* selectedTransform = scene->findComponent<Transform>(selected);
        if (!selectedTransform) continue;

        size_t scanLimit = transforms->getIndex(selected);
        Entity parent = selectedTransform->parent;
        while (parent != NULL_ENTITY){
            Transform* parentTransform = scene->findComponent<Transform>(parent);
            if (!parentTransform) break;

            selectedAncestors.insert(parent);
            size_t parentIndex = transforms->getIndex(parent);
            if (parentIndex >= scanLimit) break;
            scanLimit = parentIndex;
            parent = parentTransform->parent;
        }
    }

    auto isDescendantSelected = [&](Entity ancestor) -> bool {
        return selectedAncestors.find(ancestor) != selectedAncestors.end();
    };

    // force fields show with a selected Particle System (the panel's Show Force Fields)
    bool particleSelected = false;
    for (Entity selected : selectedEntities){
        if (scene->isEntityCreated(selected) && scene->findComponent<ParticleSystemComponent>(selected)) particleSelected = true;
    }

    // every kind's batch is rebuilt from the entities each update; a batch is written to its
    // renderer only when what it draws changed
    icons.begin();
    particleShapeLines.begin();
    for (GizmoLineBatch* batch : lineBatches()) {
        batch->begin();
    }
    // docs/specs/baked-probes-and-indirect.md R52: the Light Probes Draw Mode draws each baked probe
    // as a small sphere of three circles, each in the light its SH gives toward the circle's axis
    const bool lightProbesDrawn = !isPlaying && displaySettings.drawMode == ViewDrawMode::LIGHT_PROBES;
    if (lightProbesDrawn){
        const BakedLightingRuntime* baked = scene->findBakedLightingRuntime();
        const BakedLightingData* data = baked ? baked->getData() : nullptr;
        if (data){
            const float radius = std::clamp(0.08f * data->probeSpacing, 0.04f, 0.25f);
            constexpr int SEGMENTS = 10;
            for (const BakedLightProbe& probe : data->probes){
                for (int axis = 0; axis < 3; axis++){
                    const Vector4 color = editor::lightProbeMarkerColor(probe, axis);
                    for (int k = 0; k < SEGMENTS; k++){
                        const float a0 = 6.2831853f * (float)k / SEGMENTS, a1 = 6.2831853f * (float)(k + 1) / SEGMENTS;
                        auto at = [&](float a){
                            const float x = std::cos(a) * radius, y = std::sin(a) * radius;
                            return probe.position + (axis == 0 ? Vector3(0.0f, x, y) : axis == 1 ? Vector3(x, 0.0f, y) : Vector3(x, y, 0.0f));
                        };
                        reflectionProbeLines.addLine(at(a0), at(a1), color);
                    }
                }
            }
        }
    }
    std::set<Entity> currentBodyObjects;
    const float iconScale = 0.25f;

    for (Entity& entity: entities){
        Signature signature = scene->getSignature(entity);

        // Unity draws no gizmo for a GameObject inactive in hierarchy (the icon picker refuses it too)
        if (!gizmoActive(entity)) {
            if (signature.test(scene->getComponentId<RigidbodyComponent>())) currentBodyObjects.insert(entity);
            continue;
        }

        if (signature.test(scene->getComponentId<LightComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            LightComponent& light = scene->getComponent<LightComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);

            const bool isSelected = selectedEntities.find(entity) != selectedEntities.end();
            const bool knownType = light.type == LightType::DIRECTIONAL || light.type == LightType::POINT || light.type == LightType::SPOT ||
                                   light.type == LightType::AREA;
            if (knownType && transform.visible && !displaySettings.hideLightIcons) {
                const GizmoIcon icon = light.type == LightType::DIRECTIONAL ? GizmoIcon::Sun : (light.type == LightType::POINT ? GizmoIcon::Bulb : GizmoIcon::Spot);
                icons.add(icon, transform.worldPosition, billboardScreenScale(transform.worldPosition, iconScale));
            }
            // an Area Light's shape is the light: drawn selected or not, brighter when selected
            if (light.type == LightType::AREA && transform.visible){
                createAreaLightShape(entity, transform, light, isSelected);
            }
            // a selected light shows its shape
            if (isSelected){
                if (light.type == LightType::DIRECTIONAL){
                    createDirectionalLightArrow(transform, light);
                }else if (light.type == LightType::POINT){
                    createPointLightSphere(transform, light);
                }else if (light.type == LightType::SPOT){
                    createSpotLightCones(transform, light);
                }
            }
        }

        if (signature.test(scene->getComponentId<CameraComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            if (entity != camera->getEntity() && !displaySettings.hideCameraView) {
                Transform& transform = scene->getComponent<Transform>(entity);
                CameraComponent& cameraComp = scene->getComponent<CameraComponent>(entity);
                if (transform.visible) {
                    icons.add(GizmoIcon::Camera, transform.worldPosition, billboardScreenScale(transform.worldPosition, iconScale));
                    // a selected camera shows its whole frustum, near to far (Unity)
                    const bool cameraSelected = selectedEntities.find(entity) != selectedEntities.end();
                    Quaternion rotation;
                    rotation.fromRotationMatrix(cameraComp.viewMatrix.inverse());
                    drawCameraFrustumLines(cameraLines, cameraComp, mainCamera == entity, cameraSelected,
                                           Matrix4::composeTRS(transform.worldPosition, rotation, Vector3(1.0f, 1.0f, 1.0f)));
                }
            }
        }

        if (signature.test(scene->getComponentId<AudioSourceComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            Transform& transform = scene->getComponent<Transform>(entity);
            if (transform.visible && !displaySettings.hideSoundIcons) {
                icons.add(GizmoIcon::Sound, transform.worldPosition, billboardScreenScale(transform.worldPosition, iconScale));
            }
        }

        if (signature.test(scene->getComponentId<RigidbodyComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            Transform& transform = scene->getComponent<Transform>(entity);
            RigidbodyComponent& body = scene->getComponent<RigidbodyComponent>(entity);

            currentBodyObjects.insert(entity);
            bool highlighted = isDescendantSelected(entity);
            bool isVisible = displaySettings.showAllBodies || highlighted;

            createOrUpdateBodyLines(entity, transform, body, isVisible, highlighted);
        }

        if (signature.test(scene->getComponentId<ParticleSystemComponent>())){
            updateParticleShapeLines(entity, selectedEntities.find(entity) != selectedEntities.end());
        }

        if (signature.test(scene->getComponentId<LineRendererComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            LineRendererComponent& linesComp = scene->getComponent<LineRendererComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            createOrUpdateLinePointLines(entity, transform, linesComp, isDescendantSelected(entity));
        }

        if (signature.test(scene->getComponentId<PolygonComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            PolygonComponent& polygon = scene->getComponent<PolygonComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            createOrUpdatePolygonPointLines(entity, transform, polygon.points, false, isDescendantSelected(entity));
        }else if (signature.test(scene->getComponentId<MeshPolygonComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            MeshPolygonComponent& polygon = scene->getComponent<MeshPolygonComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            createOrUpdatePolygonPointLines(entity, transform, polygon.points, true, isDescendantSelected(entity));
        }

        if (signature.test(scene->getComponentId<TranslateTracksComponent>())) {
            TranslateTracksComponent& tracks = scene->getComponent<TranslateTracksComponent>(entity);
            // the tracks entity has no Transform, so gate on direct selection
            createOrUpdateTrackLines(entity, tracks, selectedEntities.find(entity) != selectedEntities.end());
        }

        if (signature.test(scene->getComponentId<LocalVolumetricFogComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            LocalVolumetricFogComponent& volume = scene->getComponent<LocalVolumetricFogComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            createOrUpdateFogVolumeLines(entity, transform, volume, selectedEntities.find(entity) != selectedEntities.end());
        }

        if (scene->isComponentRegistered<FogZoneComponent>() && signature.test(scene->getComponentId<FogZoneComponent>()) &&
            signature.test(scene->getComponentId<Transform>())) {
            const FogZoneComponent& zone = scene->getComponent<FogZoneComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            createOrUpdateFogZoneLines(entity, transform, zone, selectedEntities.find(entity) != selectedEntities.end());
        }

        // a Post-processing Volume's Box or Sphere and blend shell, drawn as a Fog Zone's (the
        // resolve measures them alike, R11); a Global one has no shape
        if (scene->isComponentRegistered<PostProcessingVolumeComponent>() && signature.test(scene->getComponentId<PostProcessingVolumeComponent>()) &&
            signature.test(scene->getComponentId<Transform>())) {
            const PostProcessingVolumeComponent& volume = scene->getComponent<PostProcessingVolumeComponent>(entity);
            if (volume.shape != PostProcessingVolumeShape::GLOBAL) {
                FogZoneComponent shape;
                shape.shape = volume.shape == PostProcessingVolumeShape::SPHERE ? FogZoneShape::SPHERE : FogZoneShape::BOX;
                shape.size = volume.size;
                shape.blendDistance = volume.blendDistance;
                Transform& transform = scene->getComponent<Transform>(entity);
                createOrUpdateFogZoneLines(entity, transform, shape, selectedEntities.find(entity) != selectedEntities.end());
            }
        }

        if (signature.test(scene->getComponentId<DecalProjectorComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const DecalProjectorComponent& projector = scene->getComponent<DecalProjectorComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            createOrUpdateDecalLines(entity, transform, projector, selectedEntities.find(entity) != selectedEntities.end());
        }

        if (signature.test(scene->getComponentId<WaterVolumeComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const WaterVolumeComponent& volume = scene->getComponent<WaterVolumeComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            const bool highlighted = isDescendantSelected(entity);
            createOrUpdateWaterVolumeLines(entity, transform, volume, displaySettings.showAllBodies || highlighted, highlighted);
        }

        if (signature.test(scene->getComponentId<WaterExcluderComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const WaterExcluderComponent& excluder = scene->getComponent<WaterExcluderComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            const bool highlighted = isDescendantSelected(entity);
            createOrUpdateWaterExcluderLines(entity, transform, excluder, displaySettings.showAllBodies || highlighted, highlighted);
        }

        if (signature.test(scene->getComponentId<WaterWakeComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const WaterWakeComponent& wake = scene->getComponent<WaterWakeComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            createOrUpdateWaterWakeLines(entity, transform, wake, isDescendantSelected(entity));
        }

        if (signature.test(scene->getComponentId<BuoyancyComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const BuoyancyComponent& buoyancy = scene->getComponent<BuoyancyComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            const bool highlighted = isDescendantSelected(entity);
            createOrUpdateBuoyancyLines(entity, transform, buoyancy, displaySettings.showAllBodies || highlighted, highlighted);
        }

        if ((signature.test(scene->getComponentId<LaunchPadComponent>()) || signature.test(scene->getComponentId<AreaEffectorComponent>()) ||
                signature.test(scene->getComponentId<SurfaceEffectorComponent>())) && signature.test(scene->getComponentId<Transform>())) {
            const bool highlighted = isDescendantSelected(entity);
            if (displaySettings.showAllBodies || highlighted) {
                physicsVolumeGizmos(scene, entity, highlighted, false,
                                    [this](const Vector3& a, const Vector3& b, const Vector4& color) { physicsVolumeLines.addLine(a, b, color); });
            }
        }

        if (signature.test(scene->getComponentId<WheelColliderComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const WheelColliderComponent& wheel = scene->getComponent<WheelColliderComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            // the wheel, what is under it, or the vehicle above it selected
            bool highlighted = isDescendantSelected(entity);
            for (Entity parent = transform.parent; !highlighted && parent != NULL_ENTITY;){
                highlighted = selectedEntities.find(parent) != selectedEntities.end();
                const Transform* parentTransform = scene->findComponent<Transform>(parent);
                parent = parentTransform ? parentTransform->parent : NULL_ENTITY;
            }
            createOrUpdateWheelLines(entity, transform, wheel, displaySettings.showAllBodies || highlighted, highlighted);
        }

        if (signature.test(scene->getComponentId<CharacterControllerComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const CharacterControllerComponent& controller = scene->getComponent<CharacterControllerComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            const bool highlighted = isDescendantSelected(entity);
            createOrUpdateControllerLines(entity, transform, controller, displaySettings.showAllBodies || highlighted, highlighted);
        }

        if (signature.test(scene->getComponentId<CapsuleShadowCasterComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const CapsuleShadowCasterComponent& caster = scene->getComponent<CapsuleShadowCasterComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            // shown while it or one of its bones is selected; the handles with it selected
            createOrUpdateCapsuleShadowLines(entity, transform, caster, isDescendantSelected(entity),
                                             selectedEntities.find(entity) != selectedEntities.end());
        }

        // Gizmos > Animation > Spring Bones (R35): off draws and keeps nothing
        if (displaySettings.showSpringBones && signature.test(scene->getComponentId<SpringBonesComponent>()) &&
                isDescendantSelected(entity)) {
            createOrUpdateSpringBoneLines(entity, scene->getComponent<SpringBonesComponent>(entity));
        }

        if (signature.test(scene->getComponentId<ParticleSystemComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            createOrUpdateParticleLines(entity, scene->getComponent<Transform>(entity), scene->getComponent<ParticleSystemComponent>(entity),
                                        selectedEntities.find(entity) != selectedEntities.end());
        }

        if (signature.test(scene->getComponentId<ForceFieldComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const bool shown = selectedEntities.find(entity) != selectedEntities.end() || (particleSelected && ParticleEffectOverlay::gizmos().forceFields);
            createOrUpdateForceFieldLines(entity, scene->getComponent<Transform>(entity), scene->getComponent<ForceFieldComponent>(entity), shown);
        }

        if (signature.test(scene->getComponentId<ReflectionProbeComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            ReflectionProbeComponent& probe = scene->getComponent<ReflectionProbeComponent>(entity);
            Transform& transform = scene->getComponent<Transform>(entity);
            createOrUpdateReflectionProbeLines(entity, transform, probe, selectedEntities.find(entity) != selectedEntities.end());
        }

        // docs/specs/baked-probes-and-indirect.md R11, R52: a Light Probe Group's box, when selected or
        // in the Light Probes Draw Mode
        if (signature.test(scene->getComponentId<LightProbeGroupComponent>()) && signature.test(scene->getComponentId<Transform>())) {
            const Transform& transform = scene->getComponent<Transform>(entity);
            if (transform.visible && (selectedEntities.find(entity) != selectedEntities.end() || lightProbesDrawn)) {
                const LightProbeGroupComponent& group = scene->getComponent<LightProbeGroupComponent>(entity);
                const Vector3 half(std::fabs(group.size.x * transform.worldScale.x) * 0.5f, std::fabs(group.size.y * transform.worldScale.y) * 0.5f,
                                   std::fabs(group.size.z * transform.worldScale.z) * 0.5f);
                const Vector3 mn = transform.worldPosition - half;
                const Vector3 mx = transform.worldPosition + half;
                const Vector3 p[8] = {{mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z}, {mn.x, mx.y, mn.z},
                                      {mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}};
                const int edges[12][2] = {{0,1}, {1,2}, {2,3}, {3,0}, {4,5}, {5,6}, {6,7}, {7,4}, {0,4}, {1,5}, {2,6}, {3,7}};
                const Vector4 color(1.0f, 0.85f, 0.3f, 1.0f);
                for (const auto& edge : edges) reflectionProbeLines.addLine(p[edge[0]], p[edge[1]], color);
            }
        }

        if (signature.test(scene->getComponentId<Joint3DComponent>())) {
            Joint3DComponent& joint = scene->getComponent<Joint3DComponent>(entity);

            bool isSelectedJoint = selectedEntities.find(entity) != selectedEntities.end();
            bool isBodyASelected = joint.bodyA != NULL_ENTITY && isDescendantSelected(joint.bodyA);
            bool isBodyBSelected = joint.bodyB != NULL_ENTITY && isDescendantSelected(joint.bodyB);
            bool highlighted = isSelectedJoint || isBodyASelected || isBodyBSelected;
            bool isVisible = displaySettings.showAllJoints || highlighted;

            createOrUpdateJointLines(entity, joint, isVisible, highlighted);
        }

        if (signature.test(scene->getComponentId<ModelComponent>())) {
            ModelComponent& model = scene->getComponent<ModelComponent>(entity);

            if (!model.bonesIdMapping.empty()) {
                bool isSelected = isDescendantSelected(entity);
                bool isVisible = displaySettings.showAllBones || isSelected;

                createOrUpdateBoneLines(entity, model, isVisible, isSelected);
            }
        }
    }

    // Gizmos > Animation (S77 R49): with every toggle off the pass takes no snapshot and draws nothing
    // (Torso Direction: the selected Animators only)
    const anim::AnimatorOverlayFlags animatorFlags{displaySettings.showIK, displaySettings.showRootMotion, displaySettings.showFootTrails,
                                                   displaySettings.showTorsoDirection};
    animatorOverlay->update(scene, entities, animatorFlags, [&](Entity, const std::vector<anim::AnimatorOverlayLine>& drawn){
        for (const anim::AnimatorOverlayLine& line : drawn) animatorLines.addLine(line.a, line.b, line.color);
    }, selEntities);

    // the edge caches of bodies that are gone
    for (auto itBody = bodyObjects.begin(); itBody != bodyObjects.end();) {
        itBody = currentBodyObjects.count(itBody->first) ? std::next(itBody) : bodyObjects.erase(itBody);
    }

    flushGizmos(icons);
    flushGizmos(particleShapeLines);
    for (GizmoLineBatch* batch : lineBatches()) {
        flushGizmos(*batch);
    }
}

editor::ViewportGizmo* editor::SceneRender3D::getViewportGizmo(){
    return &viewgizmo;
}

void editor::SceneRender3D::setGridPlane(int plane){
    plane = std::clamp(plane, 0, 2);
    if (plane == gridPlane){
        return;
    }
    gridPlane = plane;
    // the grid is built in XZ: a quarter turn about X lays it in XY, about Z in YZ
    if (plane == 1){
        lines->setRotation(Quaternion(Angle::degToDefault(90.0f), Vector3(1, 0, 0)));
    }else if (plane == 2){
        lines->setRotation(Quaternion(Angle::degToDefault(90.0f), Vector3(0, 0, 1)));
    }else{
        lines->setRotation(Quaternion());
    }
}

// The skeleton overlay's reading of the pose (animation/BoneOverlay.h). Defined here, in a unit that reads
// Transforms already, so the overlay adds none to Transform.h's fan-out (tools/check_fanout.py)
namespace{

    // The Exposed Animator on `entity` or above it whose rig holds `entity`, with a pose evaluated
    struct ExposedBone{
        const anim::AnimatorInstance* instance = nullptr;
        Entity root = NULL_ENTITY;
        int bone = -1;
    };

    ExposedBone findExposedBone(Scene* scene, Entity entity){
        ExposedBone found;
        for (Entity at = entity; at != NULL_ENTITY;){
            const AnimatorComponent* animator = scene->findComponent<AnimatorComponent>(at);
            if (animator && animator->writeBones == AnimatorWriteBones::Exposed){
                const anim::AnimatorInstance* instance = animator->runtime.get();
                if (instance){
                    const int bone = instance->rig.findBone(entity);
                    if (bone >= 0){
                        found.instance = instance;
                        found.root = at;
                        found.bone = bone;
                        return found;
                    }
                }
            }
            const Transform* transform = scene->findComponent<Transform>(at);
            at = transform ? transform->parent : NULL_ENTITY;
        }
        return found;
    }

}

std::vector<editor::BoneOverlaySegment> editor::boneOverlaySegments(Scene* scene, const ModelComponent& model){
    std::vector<editor::BoneOverlaySegment> segments;
    segments.reserve(model.bonesIdMapping.size());
    // a bone's position once: each bone is usually some other's parent
    std::unordered_map<Entity, Vector3> positions;
    auto positionOf = [&](Entity entity, const Transform& transform) -> Vector3{
        const auto known = positions.find(entity);
        if (known != positions.end()) return known->second;
        Vector3 position = transform.worldPosition;
        const ExposedBone exposed = findExposedBone(scene, entity);
        if (exposed.instance && (size_t)exposed.bone < exposed.instance->rigWorld().size()){
            const Vector3 inRig = exposed.instance->rigWorld()[(size_t)exposed.bone].translation();
            const Transform* root = scene->findComponent<Transform>(exposed.root);
            position = root ? root->modelMatrix * inRig : inRig;
        }
        positions.emplace(entity, position);
        return position;
    };
    for (const auto& [boneId, boneEntity] : model.bonesIdMapping){
        const Transform* transform = scene->findComponent<Transform>(boneEntity);
        if (!transform || !transform->visible) continue;
        editor::BoneOverlaySegment segment;
        segment.bone = positionOf(boneEntity, *transform);
        if (transform->parent != NULL_ENTITY && scene->findComponent<BoneComponent>(transform->parent)){
            if (const Transform* parent = scene->findComponent<Transform>(transform->parent)){
                segment.parent = positionOf(transform->parent, *parent);
                segment.hasParent = true;
            }
        }
        segments.push_back(segment);
    }
    return segments;
}

bool editor::isUnwrittenAnimatorBone(Scene* scene, Entity entity){
    const ExposedBone exposed = findExposedBone(scene, entity);
    if (!exposed.instance || (size_t)exposed.bone >= exposed.instance->writeMask.size()) return false;
    return !exposed.instance->writeMask[(size_t)exposed.bone];
}

anim::AnimatorRoot anim::animatorRoot(const Transform& transform){
    AnimatorRoot root;
    root.position = transform.worldPosition;
    root.rotation = transform.worldRotation;
    root.scale = transform.worldScale;
    root.matrix = transform.modelMatrix;
    return root;
}

bool anim::animatorRootOf(Scene* scene, Entity entity, AnimatorRoot& root){
    const Transform* transform = scene->findComponent<Transform>(entity);
    if (!transform) return false;
    root = animatorRoot(*transform);
    return true;
}
