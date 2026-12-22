// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R63, R72, R73, AC38)
// - Purpose: the pure half of the Visual Effect Designer's viewport tools (VfxViewportTools in
//   VfxDesignerParts.h): the Draw Path planes and the stroke's sample filter, the drawn stroke
//   turned into one edit of the document (the path added through edit_vfx's `add_path {stroke}`,
//   so the tool and the op give the same path, and attached to the selected layer), hit tests of
//   the knot and midpoint handles in screen space, a knot dragged in the view plane (or vertically
//   only), knot edits that turn a template path into knots on the first one, the path parameter
//   under a screen position, and the placement gizmo's maths (which layers get one, which field is
//   their size, Euler turns about a world axis).
// - Planes: Floor is horizontal just above the grid (VFX_TOOL_FLOOR_HEIGHT); Wall and View go
//   through the pivot moved `depth` along their normal (the depth handle).
// - Thread-safety: pure functions.

#pragma once

#include "vfx/VfxStroke.h"

#include "imgui.h"
#include "math/Vector3.h"
#include "vfx/VfxDocument.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

    // the Floor plane's height, just above the grid (VFX.LAB drawPlane's 0.05)
    inline constexpr float VFX_TOOL_FLOOR_HEIGHT = 0.05f;
    // a stroke sample closer than this to the last one is dropped, and a stroke holds at most so many
    inline constexpr float VFX_TOOL_SAMPLE_SPACING = 0.03f;
    inline constexpr size_t VFX_TOOL_MAX_SAMPLES = 3000;
    // a layer the stroke is attached to replays from this long before its start
    inline constexpr float VFX_TOOL_REPLAY_LEAD = 0.05f;

    // ---- Draw Path

    VfxStrokePlane vfxToolPlane(VfxStrokePlaneKind kind, const Vector3& pivot, const Vector3& cameraForward, float depth);
    // whether `point` joins the stroke (the distance filter and the sample cap)
    bool vfxAcceptStrokeSample(const std::vector<Vector3>& samples, const Vector3& point);

    // the parameter s of the point o + d s of a line nearest a ray; false when they are parallel
    bool vfxClosestOnLine(const Vector3& lineOrigin, const Vector3& lineDirection, const Vector3& rayOrigin, const Vector3& rayDirection,
                          float& s);

    // a layer kind a drawn path is attached to: Ribbon, Mesh, Lettering, Media and Occluder by
    // their placement, Particles by its `path` field
    bool vfxLayerTakesDrawnPath(const vfx::Layer& layer);

    struct VfxDrawnPath {
        bool ok = false;
        std::string error;              // why not (too short, ...): one sentence naming the fix
        std::string path;               // the new path's id
        std::string layer;              // the layer now following it ("" none)
        std::string layerName;
        float replayFrom = 0.0f;        // seconds: just before that layer's start
        size_t knots = 0;
    };
    // The stroke as one edit of `doc`: the path added by the add_path {stroke} op on these points,
    // then attached to `layerId` when that layer takes a drawn path. `doc` is untouched when not ok.
    VfxDrawnPath vfxApplyDrawnPath(vfx::VfxDocument& doc, std::span<const Vector3> points, const std::string& layerId);
    // "Blade now follows stroke1", or "Drew the path stroke1"
    std::string vfxDrawnPathMessage(const VfxDrawnPath& drawn);

    // ---- handles in screen space

    struct VfxScreenPoint {
        ImVec2 at = ImVec2(0.0f, 0.0f);
        bool visible = false;           // false: behind the camera
    };

    enum class VfxPathHandleKind : uint8_t { None, Knot, Midpoint };

    struct VfxPathHandleHit {
        VfxPathHandleKind kind = VfxPathHandleKind::None;
        int index = -1;                 // the knot, or the segment of a midpoint
    };
    // the handle under `mouse`: the nearest knot within knotRadius, else the nearest midpoint
    // within midRadius (knots win where both are near)
    VfxPathHandleHit vfxHitPathHandles(const std::vector<VfxScreenPoint>& knots, const std::vector<VfxScreenPoint>& midpoints, ImVec2 mouse,
                                       float knotRadius, float midRadius);

    // The path parameter (0 start, 1 end, by arc length) of the point of a projected path nearest
    // `mouse`: samples[i] is the path at i / (n - 1), a hidden sample breaks the line. -1 when no
    // segment shows.
    float vfxNearestPathParameter(const std::vector<VfxScreenPoint>& samples, ImVec2 mouse, float* distance = nullptr);

    // ---- knot dragging

    // where a pointer ray meets the plane a knot at `anchor` is dragged in: facing the camera, or
    // upright facing it for a vertical-only drag; false when it misses
    bool vfxKnotDragHit(const Vector3& anchor, const Vector3& cameraForward, bool verticalOnly, const Vector3& rayOrigin,
                        const Vector3& rayDirection, Vector3& hit);
    // the knot's new place: `start` moved by what the pointer moved on that plane (only its height
    // for a vertical-only drag)
    Vector3 vfxDraggedPoint(const Vector3& start, const Vector3& pressHit, const Vector3& hit, bool verticalOnly);

    // ---- path edits (a template path becomes knots on the first one: vfx::bakeTemplate)

    // the knots the path draws through (a template expanded)
    std::vector<Vector3> vfxPathKnotPositions(const vfx::Path& path);
    // the middle of every segment (a closed path's last one wraps to the first knot)
    std::vector<Vector3> vfxPathMidpoints(const vfx::Path& path);
    // `count` points evenly spaced by arc length, the first at 0 and the last at the end
    std::vector<Vector3> vfxPathSamples(const vfx::Path& path, uint32_t count);
    // the point at parameter u (0 to 1 by arc length, as a placement's `at` reads it)
    Vector3 vfxPathPointAt(const vfx::Path& path, float u);

    // true when the path was a template and now holds its knots
    bool vfxPathToKnots(vfx::Path& path);
    bool vfxMovePathKnot(vfx::Path& path, size_t index, const Vector3& position);
    // a knot in the middle of `segment`; `index` is where it went
    bool vfxInsertPathKnot(vfx::Path& path, uint32_t segment, size_t& index);
    // refused (false) below two knots
    bool vfxRemovePathKnot(vfx::Path& path, size_t index);

    // ---- the placement gizmo

    enum class VfxSizeKind : uint8_t { None, Vector, Uniform };
    struct VfxPlacementSize {
        VfxSizeKind kind = VfxSizeKind::None;
        const char* key = "";           // "size" (a Vector3) or "scale" (a number)
    };
    // the field the gizmo's scale writes: Mesh and Occluder `size`, Lettering and Media `scale`
    VfxPlacementSize vfxPlacementSizeOf(const vfx::Layer& layer);
    // a layer placed in the world (an Overlay anchored to World, a Lettering in World space, every
    // other kind that takes a placement but a Ribbon, which is drawn along its path)
    bool vfxLayerPlacedInWorld(const vfx::Layer& layer);

    // the columns of the placement rotation (Euler degrees, X then Y then Z: R = Rz Ry Rx)
    void vfxEulerAxes(const Vector3& degrees, Vector3 axes[3]);
    // the Euler angles of the rotation turned `angleDegrees` about the world axis, the solution
    // nearest `degrees` (no flips)
    Vector3 vfxRotateEuler(const Vector3& degrees, const Vector3& worldAxis, float angleDegrees);
    // a ring drag's screen angle (radians, y down) as degrees about `axis` as the viewer sees it
    float vfxRingDegrees(float screenRadians, const Vector3& axis, const Vector3& cameraForward);

}
