// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The stroke rules (0.25 units at least, auto-close within 8% of the length dropping the doubled
// tail, a tolerance from 1.2% of the length raised by 1.4x until at most 14 points remain, a
// closed path under 4 points reopened) and the Floor, Wall and View planes are ported from
// VFX.LAB js/editor.js finishStroke() and drawPlane(), MIT, (c) 2026 Spellbound Labs (NOTICE.md,
// "Visual Effects"). The smoothing and simplification are the engine's spline::shapeStroke.

#include "VfxStroke.h"

#include "spline/SplineStroke.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <utility>
#include <vector>

namespace jasperengine::editor::vfxedit {

namespace {

    // the tolerance grows this much per try, and gives up after this many (it reaches 2 points
    // long before)
    constexpr float VFX_STROKE_TOLERANCE_GROWTH = 1.4f;
    constexpr int VFX_STROKE_MAX_TRIES = 64;
    // a closed stroke needs this many knots to stay closed
    constexpr size_t VFX_STROKE_MIN_CLOSED = 4;

    std::string vfxStrokeNumber(float value){
        char text[32];
        std::snprintf(text, sizeof(text), "%.3g", (double)value);
        return text;
    }

}

VfxStrokeResult strokeToPath(std::span<const Vector3> points, const VfxStrokeOptions& options){
    VfxStrokeResult r;
    for (size_t i = 1; i < points.size(); i++)
        r.length += (points[i] - points[i - 1]).length();
    if (points.size() < 2 || !(r.length >= options.minLength)){
        r.error = "The stroke is too short (" + vfxStrokeNumber(r.length) + " units): draw a line of at least " +
                  vfxStrokeNumber(options.minLength) + " units.";
        return r;
    }

    spline::SplineStrokeOptions so;
    so.smoothIterations = options.smooth;
    so.closeRadius = options.close == VfxStrokeClose::Auto ? VFX_STROKE_CLOSE_SHARE * r.length : 0.0f;
    so.knotRadius = spline::SplineKnot().radius;
    const size_t maxKnots = std::max<size_t>(options.maxKnots, spline::SplineData::MIN_KNOTS);
    float tolerance = options.tolerance > 0.0f ? options.tolerance : VFX_STROKE_TOLERANCE_SHARE * r.length;

    spline::SplineStrokeShape shape;
    bool fits = false;
    for (int i = 0; i < VFX_STROKE_MAX_TRIES && !fits; i++){
        so.simplifyTolerance = tolerance;
        if (!spline::shapeStroke(points, so, nullptr, shape)){
            r.error = "The stroke has fewer than 2 distinct points: draw a longer line.";
            return r;
        }
        fits = shape.points.size() <= maxKnots;
        if (!fits)
            tolerance *= VFX_STROKE_TOLERANCE_GROWTH;
    }
    if (!fits){
        r.error = "The stroke does not simplify to " + std::to_string(maxKnots) + " knots: draw a simpler line.";
        return r;
    }

    bool closed = shape.closed;
    if (options.close == VfxStrokeClose::Closed)
        closed = shape.points.size() >= spline::SplineData::MIN_CLOSED_KNOTS;
    if (options.close == VfxStrokeClose::Auto && closed && shape.points.size() < VFX_STROKE_MIN_CLOSED){
        // too few knots for a loop: the stroke as an open line, its tail kept
        so.closeRadius = 0.0f;
        if (!spline::shapeStroke(points, so, nullptr, shape)){
            r.error = "The stroke has fewer than 2 distinct points: draw a longer line.";
            return r;
        }
        closed = false;
    }

    std::vector<spline::SplineKnot> knots(shape.points.size());
    for (size_t i = 0; i < knots.size(); i++)
        knots[i].position = shape.points[i];
    r.path.spline.setType(spline::SplineType::CatmullRom);
    r.path.spline.setClosed(closed);
    r.path.spline.setKnots(std::move(knots));
    r.tolerance = tolerance;
    r.closed = closed;
    r.ok = true;
    return r;
}

const char* vfxStrokePlaneName(VfxStrokePlaneKind kind){
    switch (kind){
        case VfxStrokePlaneKind::Floor: return "floor";
        case VfxStrokePlaneKind::Wall: return "wall";
        case VfxStrokePlaneKind::View: return "view";
    }
    return "floor";
}

bool vfxStrokePlaneFromName(std::string_view name, VfxStrokePlaneKind& kind){
    for (const VfxStrokePlaneKind k : {VfxStrokePlaneKind::Floor, VfxStrokePlaneKind::Wall, VfxStrokePlaneKind::View}){
        if (name == vfxStrokePlaneName(k)){
            kind = k;
            return true;
        }
    }
    return false;
}

VfxStrokePlane strokePlane(VfxStrokePlaneKind kind, const Vector3& pivot, const Vector3& cameraForward){
    VfxStrokePlane plane;
    plane.point = pivot;
    const Vector3 facing(0.0f, 0.0f, -1.0f);
    switch (kind){
        case VfxStrokePlaneKind::Floor:
            plane.normal = Vector3(0.0f, 1.0f, 0.0f);
            break;
        case VfxStrokePlaneKind::Wall: {
            const Vector3 flat(cameraForward.x, 0.0f, cameraForward.z);
            plane.normal = flat.length() > 1e-4f ? flat.normalized() : facing;
            break;
        }
        case VfxStrokePlaneKind::View:
            plane.normal = cameraForward.length() > 1e-6f ? cameraForward.normalized() : facing;
            break;
    }
    return plane;
}

bool rayPlanePoint(const Vector3& origin, const Vector3& direction, const VfxStrokePlane& plane, Vector3& out, float maxDistance){
    const float denom = direction.dotProduct(plane.normal);
    if (std::fabs(denom) < 1e-6f)
        return false;
    const float t = (plane.point - origin).dotProduct(plane.normal) / denom;
    if (!(t >= 0.0f))
        return false;
    const Vector3 hit = origin + direction * t;
    if ((hit - plane.point).length() > maxDistance)
        return false;
    out = hit;
    return true;
}

}  // namespace jasperengine::editor::vfxedit
