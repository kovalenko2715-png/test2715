// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The Floor plane's height, the stroke's 0.03-unit distance filter and 3,000-sample cap, the
// replay from 0.05 s before the layer's start, the view-plane knot drag with Shift for vertical
// only and the midpoint that inserts a knot are ported from VFX.LAB js/editor.js (drawPlane,
// addDraft, finishStroke, ptDrag, rebuildHandles), MIT, (c) 2026 Spellbound Labs (NOTICE.md,
// "Visual Effects").

#include "VfxViewportMath.h"

#include "vfx/VfxOps.h"

#include "spline/SplineEvaluator.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace jasperengine::editor::vfxedit {

namespace {

    constexpr float kVvmPi = 3.14159265358979f;
    constexpr float kVvmDegrees = 180.0f / kVvmPi;
    // a knot dragged this far off its plane's point is still followed (the stroke tool's 60 is
    // for grazing pointer rays, not for a knot the user holds)
    constexpr float kVvmDragReach = 1.0e4f;

    Vector3 vvmRotateX(const Vector3& v, float radians){
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        return Vector3(v.x, v.y * c - v.z * s, v.y * s + v.z * c);
    }

    Vector3 vvmRotateY(const Vector3& v, float radians){
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        return Vector3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
    }

    Vector3 vvmRotateZ(const Vector3& v, float radians){
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        return Vector3(v.x * c - v.y * s, v.x * s + v.y * c, v.z);
    }

    // v turned `radians` about the unit axis n (Rodrigues)
    Vector3 vvmRotateAbout(const Vector3& v, const Vector3& n, float radians){
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        return v * c + n.crossProduct(v) * s + n * (n.dotProduct(v) * (1.0f - c));
    }

    // `value` moved by whole turns to within half a turn of `toward`
    float vvmUnwrap(float value, float toward){
        return value + 360.0f * std::round((toward - value) / 360.0f);
    }

    float vvmDistanceSquared(ImVec2 a, ImVec2 b){
        const float dx = a.x - b.x;
        const float dy = a.y - b.y;
        return dx * dx + dy * dy;
    }

}

// ---------------------------------------------------------------- Draw Path

VfxStrokePlane vfxToolPlane(VfxStrokePlaneKind kind, const Vector3& pivot, const Vector3& cameraForward, float depth){
    if (kind == VfxStrokePlaneKind::Floor){
        VfxStrokePlane floor;
        floor.point = Vector3(pivot.x, VFX_TOOL_FLOOR_HEIGHT, pivot.z);
        floor.normal = Vector3(0.0f, 1.0f, 0.0f);
        return floor;
    }
    VfxStrokePlane plane = strokePlane(kind, pivot, cameraForward);
    plane.point = plane.point + plane.normal * depth;
    return plane;
}

bool vfxAcceptStrokeSample(const std::vector<Vector3>& samples, const Vector3& point){
    if (samples.size() >= VFX_TOOL_MAX_SAMPLES)
        return false;
    return samples.empty() || (point - samples.back()).length() >= VFX_TOOL_SAMPLE_SPACING;
}

bool vfxClosestOnLine(const Vector3& lineOrigin, const Vector3& lineDirection, const Vector3& rayOrigin, const Vector3& rayDirection,
                      float& s){
    const Vector3 w = lineOrigin - rayOrigin;
    const float a = lineDirection.dotProduct(lineDirection);
    const float b = lineDirection.dotProduct(rayDirection);
    const float c = rayDirection.dotProduct(rayDirection);
    const float d = lineDirection.dotProduct(w);
    const float e = rayDirection.dotProduct(w);
    const float denom = a * c - b * b;
    if (!(std::fabs(denom) > 1e-6f * a * c))
        return false;
    s = (b * e - c * d) / denom;
    return std::isfinite(s);
}

bool vfxLayerTakesDrawnPath(const vfx::Layer& layer){
    if (!layer.known())
        return false;
    switch (layer.type){
        case vfx::LayerType::Particles:
        case vfx::LayerType::Ribbon:
        case vfx::LayerType::Mesh:
        case vfx::LayerType::Lettering:
        case vfx::LayerType::Media:
        case vfx::LayerType::Occluder:
            return true;
        default:
            return false;
    }
}

VfxDrawnPath vfxApplyDrawnPath(vfx::VfxDocument& doc, std::span<const Vector3> points, const std::string& layerId){
    VfxDrawnPath out;
    vfx::Json pts = vfx::Json::array();
    for (const Vector3& p : points)
        pts.push_back(vfx::Json::array({p.x, p.y, p.z}));
    vfx::Json stroke = vfx::Json::object();
    stroke["points"] = std::move(pts);
    vfx::Json op = vfx::Json::object();
    op["op"] = "add_path";
    op["stroke"] = std::move(stroke);

    vfx::VfxDocument next = doc;
    VfxOpResult result;
    if (!applyOps(next, vfx::Json::array({op}), VfxOpContext(), result) || result.addedPaths.empty()){
        out.error = result.error.message.empty() ? vfxOpErrorText(result.error) : result.error.message;
        return out;
    }
    out.path = result.addedPaths.front();
    const vfx::Path* added = next.paths.find(out.path);
    out.knots = added ? added->spline.knotCount() : 0;

    vfx::Layer* layer = layerId.empty() ? nullptr : next.layers.find(layerId);
    if (layer && vfxLayerTakesDrawnPath(*layer)){
        // the one attach rule add_layer uses too (a Particles layer's Emitter Path, and its
        // placement only when that already sits on a path)
        if (!attachLayerToPath(*layer, out.path)){
            out.error = "The layer \"" + layer->name + "\" did not take the path.";
            return out;
        }
        out.layer = layer->id;
        out.layerName = layer->name;
        out.replayFrom = std::max(0.0f, vfx::resolveStart(next, *layer) - VFX_TOOL_REPLAY_LEAD);
    }
    doc = std::move(next);
    out.ok = true;
    return out;
}

std::string vfxDrawnPathMessage(const VfxDrawnPath& drawn){
    if (!drawn.ok)
        return drawn.error;
    if (!drawn.layer.empty())
        return drawn.layerName + " now follows " + drawn.path;
    return "Drew the path " + drawn.path;
}

// ---------------------------------------------------------------- handles in screen space

VfxPathHandleHit vfxHitPathHandles(const std::vector<VfxScreenPoint>& knots, const std::vector<VfxScreenPoint>& midpoints, ImVec2 mouse,
                                   float knotRadius, float midRadius){
    VfxPathHandleHit hit;
    float best = knotRadius * knotRadius;
    for (size_t i = 0; i < knots.size(); i++){
        if (!knots[i].visible)
            continue;
        const float d = vvmDistanceSquared(knots[i].at, mouse);
        if (d <= best){
            best = d;
            hit.kind = VfxPathHandleKind::Knot;
            hit.index = (int)i;
        }
    }
    if (hit.kind != VfxPathHandleKind::None)
        return hit;
    best = midRadius * midRadius;
    for (size_t i = 0; i < midpoints.size(); i++){
        if (!midpoints[i].visible)
            continue;
        const float d = vvmDistanceSquared(midpoints[i].at, mouse);
        if (d <= best){
            best = d;
            hit.kind = VfxPathHandleKind::Midpoint;
            hit.index = (int)i;
        }
    }
    return hit;
}

float vfxNearestPathParameter(const std::vector<VfxScreenPoint>& samples, ImVec2 mouse, float* distance){
    float bestParam = -1.0f;
    float best = std::numeric_limits<float>::max();
    const size_t n = samples.size();
    if (n == 1 && samples[0].visible){
        bestParam = 0.0f;
        best = vvmDistanceSquared(samples[0].at, mouse);
    }
    for (size_t i = 0; i + 1 < n; i++){
        if (!samples[i].visible || !samples[i + 1].visible)
            continue;
        const ImVec2 a = samples[i].at;
        const ImVec2 b = samples[i + 1].at;
        const float ex = b.x - a.x;
        const float ey = b.y - a.y;
        const float len2 = ex * ex + ey * ey;
        float t = len2 > 0.0f ? ((mouse.x - a.x) * ex + (mouse.y - a.y) * ey) / len2 : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        const float d = vvmDistanceSquared(ImVec2(a.x + ex * t, a.y + ey * t), mouse);
        if (d < best){
            best = d;
            bestParam = ((float)i + t) / (float)(n - 1);
        }
    }
    if (distance)
        *distance = bestParam < 0.0f ? std::numeric_limits<float>::max() : std::sqrt(best);
    return bestParam;
}

// ---------------------------------------------------------------- knot dragging

bool vfxKnotDragHit(const Vector3& anchor, const Vector3& cameraForward, bool verticalOnly, const Vector3& rayOrigin,
                    const Vector3& rayDirection, Vector3& hit){
    const VfxStrokePlane plane = strokePlane(verticalOnly ? VfxStrokePlaneKind::Wall : VfxStrokePlaneKind::View, anchor, cameraForward);
    return rayPlanePoint(rayOrigin, rayDirection, plane, hit, kVvmDragReach);
}

Vector3 vfxDraggedPoint(const Vector3& start, const Vector3& pressHit, const Vector3& hit, bool verticalOnly){
    if (verticalOnly)
        return Vector3(start.x, start.y + (hit.y - pressHit.y), start.z);
    return start + (hit - pressHit);
}

// ---------------------------------------------------------------- path edits

std::vector<Vector3> vfxPathKnotPositions(const vfx::Path& path){
    const spline::SplineData spline = vfx::buildSpline(path);
    std::vector<Vector3> out;
    out.reserve(spline.knotCount());
    for (const spline::SplineKnot& knot : spline.knots())
        out.push_back(knot.position);
    return out;
}

std::vector<Vector3> vfxPathMidpoints(const vfx::Path& path){
    const spline::SplineData spline = vfx::buildSpline(path);
    std::vector<Vector3> out;
    if (!spline.isValid())
        return out;
    const uint32_t segments = spline.segmentCount();
    out.reserve(segments);
    for (uint32_t s = 0; s < segments; s++)
        out.push_back(spline::evaluateSegment(spline, s, 0.5f).position);
    return out;
}

std::vector<Vector3> vfxPathSamples(const vfx::Path& path, uint32_t count){
    const spline::SplineData spline = vfx::buildSpline(path);
    std::vector<Vector3> out;
    if (!spline.isValid() || count < 2)
        return out;
    std::vector<spline::SplineFrame> frames;
    spline::sampleUniform(spline, count, frames);
    out.reserve(frames.size());
    for (const spline::SplineFrame& frame : frames)
        out.push_back(frame.position);
    return out;
}

Vector3 vfxPathPointAt(const vfx::Path& path, float u){
    const spline::SplineData spline = vfx::buildSpline(path);
    if (!spline.isValid())
        return spline.knotCount() == 1 ? spline.knot(0).position : Vector3(0.0f, 0.0f, 0.0f);
    const float clamped = std::clamp(std::isfinite(u) ? u : 0.0f, 0.0f, 1.0f);
    return spline::evaluateAtDistance(spline, clamped * spline::length(spline)).position;
}

bool vfxPathToKnots(vfx::Path& path){
    if (!path.isTemplate())
        return false;
    return vfx::bakeTemplate(path);
}

bool vfxMovePathKnot(vfx::Path& path, size_t index, const Vector3& position){
    if (index >= vfxPathKnotPositions(path).size())
        return false;
    vfxPathToKnots(path);
    return path.spline.setKnotPosition(index, position);
}

bool vfxInsertPathKnot(vfx::Path& path, uint32_t segment, size_t& index){
    if (segment >= vfxPathMidpoints(path).size())
        return false;
    vfxPathToKnots(path);
    spline::SplineData& spline = path.spline;
    const spline::SplineFrame middle = spline::evaluateSegment(spline, segment, 0.5f);
    spline::SplineKnot knot = spline.knot(segment);
    knot.position = middle.position;
    knot.tangentIn = Vector3(0.0f, 0.0f, 0.0f);
    knot.tangentOut = Vector3(0.0f, 0.0f, 0.0f);
    if (spline.type() == spline::SplineType::CubicBezier){
        // handles along the curve a sixth of the neighbours' span, as a Catmull-Rom knot would have
        const size_t next = ((size_t)segment + 1) % spline.knotCount();
        const float span = (spline.knot(next).position - spline.knot(segment).position).length();
        knot.tangentOut = middle.forward * (span / 6.0f);
        knot.tangentIn = knot.tangentOut * -1.0f;
    }
    index = (size_t)segment + 1;
    spline.insertKnot(index, knot);
    return true;
}

bool vfxRemovePathKnot(vfx::Path& path, size_t index){
    const size_t count = vfxPathKnotPositions(path).size();
    if (index >= count || count <= spline::SplineData::MIN_KNOTS)
        return false;
    vfxPathToKnots(path);
    return path.spline.removeKnot(index);
}

// ---------------------------------------------------------------- the placement gizmo

VfxPlacementSize vfxPlacementSizeOf(const vfx::Layer& layer){
    VfxPlacementSize size;
    if (!layer.known())
        return size;
    switch (layer.type){
        case vfx::LayerType::Mesh:
        case vfx::LayerType::Occluder:
            size.kind = VfxSizeKind::Vector;
            size.key = "size";
            break;
        case vfx::LayerType::Lettering:
        case vfx::LayerType::Media:
            size.kind = VfxSizeKind::Uniform;
            size.key = "scale";
            break;
        default:
            break;
    }
    return size;
}

bool vfxLayerPlacedInWorld(const vfx::Layer& layer){
    if (!layer.known() || !vfx::layerTakesPlacement(layer.type) || layer.type == vfx::LayerType::Ribbon)
        return false;
    if (layer.type == vfx::LayerType::Overlay)
        return vfx::tokenOf(layer, "anchor") == "world";
    if (layer.type == vfx::LayerType::Lettering)
        return vfx::tokenOf(layer, "space") == "world";
    return true;
}

void vfxEulerAxes(const Vector3& degrees, Vector3 axes[3]){
    const float x = degrees.x / kVvmDegrees;
    const float y = degrees.y / kVvmDegrees;
    const float z = degrees.z / kVvmDegrees;
    const Vector3 units[3] = {Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f)};
    for (int i = 0; i < 3; i++)
        axes[i] = vvmRotateZ(vvmRotateY(vvmRotateX(units[i], x), y), z);
}

Vector3 vfxRotateEuler(const Vector3& degrees, const Vector3& worldAxis, float angleDegrees){
    if (!(worldAxis.length() > 1e-6f))
        return degrees;
    const Vector3 n = worldAxis.normalized();
    Vector3 axes[3];
    vfxEulerAxes(degrees, axes);
    for (Vector3& axis : axes)
        axis = vvmRotateAbout(axis, n, angleDegrees / kVvmDegrees);
    // M = Rz Ry Rx, M[row][column] = axes[column][row]
    const float m00 = axes[0].x, m10 = axes[0].y, m20 = axes[0].z;
    const float m01 = axes[1].x, m11 = axes[1].y, m21 = axes[1].z;
    const float m22 = axes[2].z;
    const float beta = std::asin(std::clamp(-m20, -1.0f, 1.0f));
    if (std::cos(beta) < 1e-4f){
        // gimbal lock: X and Z turn about one axis; Z keeps its value and X takes the rest
        const float gamma = degrees.z / kVvmDegrees;
        const float alpha = m20 < 0.0f ? gamma + std::atan2(m01, m11) : std::atan2(-m01, m11) - gamma;
        return Vector3(vvmUnwrap(alpha * kVvmDegrees, degrees.x), vvmUnwrap(beta * kVvmDegrees, degrees.y), degrees.z);
    }
    const float alpha = std::atan2(m21, m22);
    const float gamma = std::atan2(m10, m00);
    // the two solutions, each unwrapped toward the previous angles; the nearer one wins
    const Vector3 a(vvmUnwrap(alpha * kVvmDegrees, degrees.x), vvmUnwrap(beta * kVvmDegrees, degrees.y),
                    vvmUnwrap(gamma * kVvmDegrees, degrees.z));
    const Vector3 b(vvmUnwrap(alpha * kVvmDegrees + 180.0f, degrees.x), vvmUnwrap(180.0f - beta * kVvmDegrees, degrees.y),
                    vvmUnwrap(gamma * kVvmDegrees + 180.0f, degrees.z));
    return (a - degrees).squaredLength() <= (b - degrees).squaredLength() ? a : b;
}

float vfxRingDegrees(float screenRadians, const Vector3& axis, const Vector3& cameraForward){
    // y points down on screen: a turn the viewer sees counter-clockwise lowers the screen angle,
    // and a positive turn about an axis pointing at the viewer is counter-clockwise
    const float sign = axis.dotProduct(cameraForward) < 0.0f ? -1.0f : 1.0f;
    return sign * screenRadians * kVvmDegrees;
}

}  // namespace jasperengine::editor::vfxedit
