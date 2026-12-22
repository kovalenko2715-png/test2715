// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R72, AC38)
// - Purpose: a freehand stroke becomes a Visual Effect path, the same for the Designer's Draw Path
//   tool and edit_vfx's `stroke` (both call strokeToPath with the points, so the same points give
//   the same path), plus the drawing planes the tool projects the pointer onto.
// - strokeToPath: refuses a stroke shorter than minLength (0.25 units) with a message; closes it
//   (Auto) when its ends are within 8% of its length, the tail inside that circle dropped so the
//   seam is not doubled; smooths and simplifies it through spline::shapeStroke with a tolerance
//   starting at 1.2% of its length (or the caller's) raised by 1.4x until at most maxKnots (14)
//   knots remain; a closed stroke left with fewer than 4 knots is reopened. The path is a knots
//   path: an open or closed centripetal Catmull-Rom spline, knots at the default radius.
// - Planes (through the stage pivot): Floor (horizontal), Wall (upright, facing the camera: the
//   camera's forward with its height removed; straight down falls back to facing -Z) and View
//   (facing the camera). rayPlanePoint refuses a ray parallel to the plane, a hit behind the ray,
//   and a grazing hit farther than maxDistance from the plane's point.
// - Thread-safety: pure functions.

#pragma once

#include "math/Vector3.h"
#include "vfx/VfxDocument.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace jasperengine::editor::vfxedit {

    enum class VfxStrokeClose : uint8_t {
        Auto,       // closed when the ends meet (8% of the length)
        Open,
        Closed
    };

    struct VfxStrokeOptions {
        float tolerance = 0.0f;         // the first simplification tolerance (units); 0: 1.2% of the length
        uint32_t smooth = 2;            // smoothing iterations on the dense stroke
        VfxStrokeClose close = VfxStrokeClose::Auto;
        size_t maxKnots = 14;
        float minLength = 0.25f;        // units
    };

    struct VfxStrokeResult {
        bool ok = false;
        std::string error;              // why not: one sentence naming the fix
        vfx::Path path;                 // a knots path
        float length = 0.0f;            // of the stroke as drawn
        float tolerance = 0.0f;         // the tolerance that fit
        bool closed = false;
    };

    // auto-close distance as a share of the stroke length, and the first tolerance's share
    inline constexpr float VFX_STROKE_CLOSE_SHARE = 0.08f;
    inline constexpr float VFX_STROKE_TOLERANCE_SHARE = 0.012f;

    VfxStrokeResult strokeToPath(std::span<const Vector3> points, const VfxStrokeOptions& options = {});

    enum class VfxStrokePlaneKind : uint8_t {
        Floor,
        Wall,
        View
    };

    const char* vfxStrokePlaneName(VfxStrokePlaneKind kind);          // "floor" "wall" "view"
    bool vfxStrokePlaneFromName(std::string_view name, VfxStrokePlaneKind& kind);

    struct VfxStrokePlane {
        Vector3 point;
        Vector3 normal = Vector3(0.0f, 1.0f, 0.0f);     // unit length
    };

    // the plane a stroke is drawn on, through `pivot` (the stage pivot, moved by the depth handle)
    VfxStrokePlane strokePlane(VfxStrokePlaneKind kind, const Vector3& pivot, const Vector3& cameraForward);
    // where a pointer ray meets the plane; false when it does not (see the contract)
    bool rayPlanePoint(const Vector3& origin, const Vector3& direction, const VfxStrokePlane& plane, Vector3& out,
                       float maxDistance = 60.0f);

}
