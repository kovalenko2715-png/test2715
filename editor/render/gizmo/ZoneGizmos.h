// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Scene view's zone gizmos (docs/specs/ambience-zones.md R20, D9): the shapes and handles of the
// selected Ambience Zones (a sphere's radius, a box's faces) and Audio Reverb Zones (their min and
// max distance spheres), from the stored values only, and the value a drag of a handle gives.
// ZoneGizmoView draws them over the Scene view and makes a drag one undo step.

#pragma once

#include "Catalog.h"
#include "ecs/Entity.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine {
    class Ray;
    class Scene;
}

namespace jasperengine::editor {

    // what a shape draws and what its handles set
    enum class ZoneGizmoKind : uint8_t {
        AmbienceSphere,     // AmbienceZoneComponent radius
        AmbienceBox,        // AmbienceZoneComponent size (one axis per handle)
        ReverbMin,          // AudioReverbZoneComponent minDistance
        ReverbMax           // AudioReverbZoneComponent maxDistance
    };

    struct ZoneGizmoShape {
        Entity entity = NULL_ENTITY;
        ZoneGizmoKind kind = ZoneGizmoKind::AmbienceSphere;
        Vector3 center;
        Quaternion rotation;
        // world half sizes (a sphere: its radius on every axis)
        Vector3 half;
        // a 2D view: a sphere is its XY circle, as the runtime tests it
        bool flat = false;
        Vector4 color;
    };

    struct ZoneGizmoHandle {
        Entity entity = NULL_ENTITY;
        ZoneGizmoKind kind = ZoneGizmoKind::AmbienceSphere;
        // 0 x, 1 y, 2 z of the shape's frame, and which side
        int axis = 0;
        int sign = 1;
        Vector3 center;
        // world unit vector from the centre through the handle
        Vector3 direction;
        Vector3 position;
        // world units a stored unit of its value is along it (the Transform's scale; 1 for a reverb distance)
        float scale = 1.0f;
        Vector4 color;

        ComponentType component() const;
        // the property it sets ("radius", "size", "minDistance", "maxDistance")
        const char* property() const;
        // a probe and test name: "<kind>.<axis><sign>" ("radius.x+", "size.z-", "minDistance.y+")
        std::string name() const;
    };

    struct ZoneGizmoSet {
        std::vector<ZoneGizmoShape> shapes;
        std::vector<ZoneGizmoHandle> handles;

        void clear();
    };

    class ZoneGizmos {
    public:
        // The shapes and handles of the selected GameObjects' zones (nothing without one). flat: a 2D
        // view, whose handles lie in XY (the Z ones are left out).
        static void gather(Scene* scene, const std::vector<Entity>& selected, bool flat, ZoneGizmoSet& out);
        // A shape's outline as world line segments (pairs): a sphere's three great circles, a box's 12 edges
        static void outline(const ZoneGizmoShape& shape, std::vector<Vector3>& segments);
        // The world distance from a handle's centre, along its direction, of the point of that line
        // nearest the ray (the pointer); 0 past the centre
        static float distanceAlong(const ZoneGizmoHandle& handle, const Ray& ray);
        // the stored value a handle dragged to `distance` gives: a radius or size before the Transform's
        // scale, a reverb distance as is; never below 0
        static float valueFor(const ZoneGizmoHandle& handle, float distance);
    };

}
