// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "ZoneGizmos.h"

#include "Scene.h"
#include "component/AmbienceZoneComponent.h"
#include "component/AudioReverbZoneComponent.h"
#include "audio/Ambience.h"
#include "math/Ray.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    const Vector4 ZONE_AMBIENCE_COLOR(0.45f, 0.9f, 0.6f, 1.0f);
    const Vector4 ZONE_REVERB_MIN_COLOR(0.55f, 0.65f, 1.0f, 1.0f);
    const Vector4 ZONE_REVERB_MAX_COLOR(0.55f, 0.65f, 1.0f, 0.55f);

    Vector3 zoneAxis(int axis) {
        return axis == 0 ? Vector3(1.0f, 0.0f, 0.0f) : axis == 1 ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(0.0f, 0.0f, 1.0f);
    }

    float zoneFinite(float value) {
        return std::isfinite(value) ? value : 0.0f;
    }

    // a sphere's handles on the world axes (a 2D view: x and y only), each `scale` world units a stored unit
    void zoneSphere(ZoneGizmoSet& out, Entity entity, ZoneGizmoKind kind, const Vector3& center, float radius, float scale, bool flat,
                    const Vector4& color) {
        ZoneGizmoShape shape;
        shape.entity = entity;
        shape.kind = kind;
        shape.center = center;
        shape.half = Vector3(radius, radius, radius);
        shape.flat = flat;
        shape.color = color;
        out.shapes.push_back(shape);
        for (int axis = 0; axis < (flat ? 2 : 3); axis++) {
            for (int sign = 1; sign >= -1; sign -= 2) {
                ZoneGizmoHandle handle;
                handle.entity = entity;
                handle.kind = kind;
                handle.axis = axis;
                handle.sign = sign;
                handle.center = center;
                handle.direction = zoneAxis(axis) * (float)sign;
                handle.position = center + handle.direction * radius;
                handle.scale = scale;
                handle.color = color;
                out.handles.push_back(handle);
            }
        }
    }

}

ComponentType ZoneGizmoHandle::component() const {
    return kind == ZoneGizmoKind::AmbienceSphere || kind == ZoneGizmoKind::AmbienceBox ? ComponentType::AmbienceZoneComponent
                                                                                        : ComponentType::AudioReverbZoneComponent;
}

const char* ZoneGizmoHandle::property() const {
    switch (kind) {
        case ZoneGizmoKind::AmbienceSphere: return "radius";
        case ZoneGizmoKind::AmbienceBox: return "size";
        case ZoneGizmoKind::ReverbMin: return "minDistance";
        case ZoneGizmoKind::ReverbMax: return "maxDistance";
    }
    return "radius";
}

std::string ZoneGizmoHandle::name() const {
    static const char* const axes[] = {"x", "y", "z"};
    return std::string(property()) + "." + axes[std::clamp(axis, 0, 2)] + (sign > 0 ? "+" : "-");
}

void ZoneGizmoSet::clear() {
    shapes.clear();
    handles.clear();
}

void ZoneGizmos::gather(Scene* scene, const std::vector<Entity>& selected, bool flat, ZoneGizmoSet& out) {
    out.clear();
    if (!scene) return;
    for (Entity entity : selected) {
        // the frame the runtime tests the listener in (Ambience::worldFrame)
        Vector3 worldPosition, worldScale;
        Quaternion worldRotation;
        if (!Ambience::worldFrame(scene, entity, worldPosition, worldRotation, worldScale)) continue;
        const Vector3 scale(std::fabs(worldScale.x), std::fabs(worldScale.y), std::fabs(worldScale.z));
        if (const AmbienceZoneComponent* zone = scene->findComponent<AmbienceZoneComponent>(entity)) {
            if (zone->shape == AmbienceZoneShape::SPHERE) {
                // the runtime's test: the radius times the largest scale (in XY in a 2D scene)
                const float largest = flat ? std::max(scale.x, scale.y) : std::max(scale.x, std::max(scale.y, scale.z));
                const float radius = std::max(0.0f, zoneFinite(zone->radius)) * largest;
                zoneSphere(out, entity, ZoneGizmoKind::AmbienceSphere, worldPosition, radius, largest, flat, ZONE_AMBIENCE_COLOR);
            } else {
                ZoneGizmoShape shape;
                shape.entity = entity;
                shape.kind = ZoneGizmoKind::AmbienceBox;
                shape.center = worldPosition;
                shape.rotation = worldRotation;
                shape.half = Vector3(std::fabs(zoneFinite(zone->size.x)) * scale.x, std::fabs(zoneFinite(zone->size.y)) * scale.y,
                                     std::fabs(zoneFinite(zone->size.z)) * scale.z) * 0.5f;
                shape.color = ZONE_AMBIENCE_COLOR;
                out.shapes.push_back(shape);
                for (int axis = 0; axis < (flat ? 2 : 3); axis++) {
                    for (int sign = 1; sign >= -1; sign -= 2) {
                        ZoneGizmoHandle handle;
                        handle.entity = entity;
                        handle.kind = ZoneGizmoKind::AmbienceBox;
                        handle.axis = axis;
                        handle.sign = sign;
                        handle.center = shape.center;
                        handle.direction = (shape.rotation * zoneAxis(axis)).normalized() * (float)sign;
                        handle.position = shape.center + handle.direction * shape.half[(unsigned)axis];
                        handle.scale = scale[(unsigned)axis];
                        handle.color = ZONE_AMBIENCE_COLOR;
                        out.handles.push_back(handle);
                    }
                }
            }
        }
        if (const AudioReverbZoneComponent* reverb = scene->findComponent<AudioReverbZoneComponent>(entity)) {
            // world distances from the GameObject, as S104 measures them (no scale)
            const float inner = std::max(0.0f, zoneFinite(reverb->minDistance));
            const float outer = std::max(inner, zoneFinite(reverb->maxDistance));
            zoneSphere(out, entity, ZoneGizmoKind::ReverbMin, worldPosition, inner, 1.0f, flat, ZONE_REVERB_MIN_COLOR);
            zoneSphere(out, entity, ZoneGizmoKind::ReverbMax, worldPosition, outer, 1.0f, flat, ZONE_REVERB_MAX_COLOR);
        }
    }
}

void ZoneGizmos::outline(const ZoneGizmoShape& shape, std::vector<Vector3>& segments) {
    const Vector3& h = shape.half;
    if (shape.kind != ZoneGizmoKind::AmbienceBox) {
        // three great circles through the world axes (a 2D view: the XY one)
        constexpr int segmentsPerCircle = 48;
        const float pi = 3.14159265f;
        for (int axis = shape.flat ? 2 : 0; axis < 3; axis++) {
            Vector3 previous;
            for (int i = 0; i <= segmentsPerCircle; i++) {
                const float a = 2.0f * pi * (float)i / (float)segmentsPerCircle;
                const float c = std::cos(a) * h.x;
                const float s = std::sin(a) * h.x;
                const Vector3 local = axis == 0 ? Vector3(0.0f, c, s) : axis == 1 ? Vector3(c, 0.0f, s) : Vector3(c, s, 0.0f);
                const Vector3 point = shape.center + local;
                if (i > 0) {
                    segments.push_back(previous);
                    segments.push_back(point);
                }
                previous = point;
            }
        }
        return;
    }
    auto world = [&](float x, float y, float z) { return shape.center + shape.rotation * Vector3(x, y, z); };
    const Vector3 p[8] = {world(-h.x, -h.y, -h.z), world(h.x, -h.y, -h.z), world(h.x, h.y, -h.z), world(-h.x, h.y, -h.z),
                          world(-h.x, -h.y, h.z), world(h.x, -h.y, h.z), world(h.x, h.y, h.z), world(-h.x, h.y, h.z)};
    static constexpr int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& edge : edges) {
        segments.push_back(p[edge[0]]);
        segments.push_back(p[edge[1]]);
    }
}

float ZoneGizmos::distanceAlong(const ZoneGizmoHandle& handle, const Ray& ray) {
    // the point of the handle's line nearest the pointer's ray
    const Vector3 d = handle.direction;
    Vector3 r = ray.getDirection();
    if (r.squaredLength() < 1e-12f) return 0.0f;
    r = r.normalized();
    const Vector3 w = handle.center - ray.getOrigin();
    const float b = d.dotProduct(r);
    const float dw = d.dotProduct(w);
    const float rw = r.dotProduct(w);
    const float denominator = 1.0f - b * b;
    // looking along the line: the ray's origin projected on it
    const float t = std::fabs(denominator) < 1e-6f ? -dw : (b * rw - dw) / denominator;
    return std::max(0.0f, t);
}

float ZoneGizmos::valueFor(const ZoneGizmoHandle& handle, float distance) {
    const float scale = handle.scale > 1e-6f ? handle.scale : 1.0f;
    const float along = std::max(0.0f, std::isfinite(distance) ? distance : 0.0f);
    // a box's size spans both faces, centred on the GameObject
    return handle.kind == ZoneGizmoKind::AmbienceBox ? 2.0f * along / scale : along / scale;
}
