// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Scene view's script-field gizmos (docs/specs/S106-level-design.md R45, R46, R91, R92, R113,
// D9): what each property's declared `gizmo` hint draws, gathered from the declared attributes and the
// stored values only (no game Lua runs in Edit mode), batched by kind, then projected to the view's
// pixels. FieldGizmoView draws a projected set over the Scene view and drags the selected object's
// point handles; a placement tool or check_level gathers the same set to read what the view shows.

#pragma once

#include "ecs/Entity.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "script/ScriptPropertyAttributes.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
    struct GridComponent;
    struct ScriptEntry;
}

namespace jasperengine::editor {

    class Project;

    // What a script entry declares for one of its properties (the editor's: ScriptFieldInfo, the last
    // read of the script; a test gives its own)
    using FieldAttributesLookup = std::function<ScriptPropertyAttributes(const ScriptEntry&, const ScriptProperty&)>;

    // The property a gizmo shows: scripts[scriptIndex].properties[propertyIndex] of `entity`
    struct FieldGizmoSource {
        Entity entity = NULL_ENTITY;
        uint32_t scriptIndex = 0;
        uint32_t propertyIndex = 0;
    };

    // The plane a GameObject's vec2 values and circles lie in: its nearest Grid's (XY: u = +x, v = +y;
    // XZ: u = +x, v = -z, as tilegrid::planeToLocal), XY without a Grid. Unit vectors in world space
    struct FieldGizmoPlane {
        Vector3 u = Vector3(1.0f, 0.0f, 0.0f);
        Vector3 v = Vector3(0.0f, 1.0f, 0.0f);
    };

    struct FieldGizmoCircle {           // radius
        FieldGizmoSource source;
        Vector3 center;
        FieldGizmoPlane plane;
        float radius = 0.0f;            // world units (cells already applied)
        Vector4 color;
    };

    struct FieldGizmoRect {             // area: centred on the GameObject
        FieldGizmoSource source;
        Vector3 center;
        FieldGizmoPlane plane;
        Vector2 size;                   // world units along u and v
        Vector4 color;
    };

    struct FieldGizmoPolyline {         // points, path, loop: FieldGizmoSet::points[first, first + count)
        FieldGizmoSource source;
        ScriptPropertyGizmo kind = ScriptPropertyGizmo::Path;
        uint32_t first = 0;
        uint32_t count = 0;
        bool vec3 = false;              // the elements are vec3 (offsets in 3D), else vec2 (in the plane)
        Vector3 origin;                 // the GameObject's world position the offsets start from
        FieldGizmoPlane plane;
        Vector4 color;
    };

    struct FieldGizmoArrow {            // link: one per target that exists in the scene
        FieldGizmoSource source;
        int element = -1;               // a list's element, -1 for a single reference
        Vector3 from;
        Vector3 to;
        Entity target = NULL_ENTITY;
        Vector4 color;
    };

    struct FieldGizmoLabel {            // label: the value as text, one line per label of the object
        FieldGizmoSource source;
        Vector3 at;
        int line = 0;
        std::string text;
        Vector4 color;
    };

    struct FieldGizmoError {            // R45's error mark: one per GameObject with any issue
        Entity entity = NULL_ENTITY;
        Vector3 at;
        std::vector<ScriptPropertyIssue> issues;
    };

    struct FieldGizmoFrame {            // tint: the object's frame takes the colour
        Entity entity = NULL_ENTITY;
        Vector3 at;
        Vector4 color;
    };

    // One gather, batched by kind (D9). Kept between frames so its vectors' storage is reused
    struct FieldGizmoSet {
        std::vector<FieldGizmoCircle> circles;
        std::vector<FieldGizmoRect> rects;
        std::vector<FieldGizmoPolyline> polylines;
        std::vector<Vector3> points;    // the polylines' world points
        std::vector<FieldGizmoArrow> arrows;
        std::vector<FieldGizmoLabel> labels;
        std::vector<FieldGizmoError> errors;
        std::vector<FieldGizmoFrame> frames;
        size_t objects = 0;             // GameObjects with a Script component that were read

        void clear();
        bool empty() const;
    };

    // A set in view pixels, batched by kind as FieldGizmoView draws it: strokes (circles,
    // rectangles, paths, loops), arrows, dots (points), texts (labels) and marks (errors)
    struct FieldGizmoScreen {
        struct Stroke {
            uint32_t first = 0;         // points[first, first + count)
            uint32_t count = 0;
            bool closed = false;
            Vector4 color;
        };
        struct Arrow {
            Vector2 from;
            Vector2 to;
            Vector4 color;
        };
        struct Dot {
            Vector2 at;
            Vector4 color;
        };
        struct Text {
            Vector2 at;
            uint32_t label = 0;         // FieldGizmoSet::labels[label]
        };
        struct Mark {
            Vector2 at;
            uint32_t error = 0;         // FieldGizmoSet::errors[error]
        };
        std::vector<Vector2> points;
        std::vector<Stroke> strokes;
        std::vector<Arrow> arrows;
        std::vector<Dot> dots;
        std::vector<Text> texts;
        std::vector<Mark> marks;

        void clear();
    };

    // a world point in view pixels; false when it is behind the camera
    using FieldGizmoProjector = std::function<bool(const Vector3& world, Vector2& screen)>;

    class FieldGizmos {
    public:
        // segments of a projected circle
        static constexpr int CIRCLE_SEGMENTS = 32;

        // The gizmos of every GameObject with a Script component when `all` (Field Gizmos on), else of
        // the `selected` ones; with neither nothing is read (R91). Only declared attributes and stored
        // values are read; an unset `required` value, an enum name the list lacks and a number out of
        // its range give an error mark whatever the hint (R45)
        static void gather(Scene* scene, const std::vector<Entity>& selected, bool all, const FieldAttributesLookup& attributes,
                           FieldGizmoSet& out);
        // the set in view pixels
        static void project(const FieldGizmoSet& set, const FieldGizmoProjector& toScreen, FieldGizmoScreen& out);

        // the editor's lookup: what ScriptFieldInfo recorded for the entry's script
        static FieldAttributesLookup projectAttributes(Project* project);

        // the Grid on the GameObject or its nearest ancestor (null: none); `gridEntity` gets its GameObject
        static const GridComponent* nearestGrid(Scene* scene, Entity entity, Entity* gridEntity = nullptr);
        // the plane of `grid` (XY without one)
        static FieldGizmoPlane planeOf(const GridComponent* grid);
        // R46: an element of a points value (a vec2 in the plane, or a vec3) as a world position, the
        // GameObject's position at `origin`; and a world position back as the element of that kind
        static Vector3 pointToWorld(const Vector3& origin, const FieldGizmoPlane& plane, const ScriptPropertyElement& element);
        static ScriptPropertyElement worldToPoint(const Vector3& origin, const FieldGizmoPlane& plane, bool vec3, const Vector3& world);
        // the centre of the cell of `grid` (on the GameObject `gridEntity`) holding `world`, at the
        // same height above the Grid's plane
        static Vector3 snapToCellCenter(Scene* scene, Entity gridEntity, const GridComponent& grid, const Vector3& world);
    };

}
