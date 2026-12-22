// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Contract (docs/specs/VFX-visual-effects.md D11, R43, R62, R93)
// - Purpose: the pure half of the Visual Effect preview renderer (VfxPreviewRender.h,
//   VfxPreviewScene.h): the camera framed once from the bounds of a whole run or orbiting a pivot,
//   its projections both ways (the stage's picking), the cell sizes and the filmstrip's cell plan,
//   the labels, what a frame drawn on black and on white measures (coverage, luma, clipped pixels,
//   bounds), the cell over a background, the pixel hash, the busiest time and the capture's times.
// - Engine headers only (no editor type): the GPU suite of the preview (engine/tests/core) compiles
//   it with VfxPreviewScene.cpp, as S90's evaluator is compiled there.
// - Thread-safety: pure functions.

#include "math/Matrix4.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "vfx/VfxCompiled.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxEvaluator.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

    // the previews' vertical field of view, radians (45 degrees, as the particle preview's)
    constexpr float kVfxPreviewFov = 0.7853982f;

    // RGBA8 pixels, rows top first (what a read-back gives)
    struct VfxPixels {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> rgba;

        bool empty() const { return width <= 0 || height <= 0 || rgba.size() < (size_t)width * (size_t)height * 4u; }
        const uint8_t* at(int x, int y) const { return &rgba[((size_t)y * (size_t)width + (size_t)x) * 4u]; }
    };

    // where a preview camera is and how it sees
    struct VfxCameraSetup {
        Vector3 position = Vector3(0.0f, 0.0f, 10.0f);
        Vector3 target = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 up = Vector3(0.0f, 1.0f, 0.0f);     // a hint: made perpendicular to the view
        float fovY = kVfxPreviewFov;
        float aspect = 1.0f;                        // width / height
        float nearClip = 0.05f;
        float farClip = 100.0f;

        // the camera's basis: forward (to the target), right and up, unit and perpendicular
        Vector3 forward() const;
        Vector3 right() const;
        Vector3 trueUp() const;
        Matrix4 view() const;
        Matrix4 projection() const;
        Matrix4 viewProjection() const;
    };

    // front, side, top or three_quarter
    bool vfxPreviewViewKnown(const std::string& view);

    // The camera that sees the whole box from `view`, at the preview's field of view and `aspect`
    // (both directions fit); an empty box frames one unit around the origin
    VfxCameraSetup vfxFrameBounds(const vfx::VfxBounds& bounds, const std::string& view, float aspect);
    // An orbit around `pivot`: yaw about +Y and pitch above the horizon in degrees (the document's
    // PreviewCamera convention: yaw 0 looks down -Z from +Z)
    VfxCameraSetup vfxOrbitCamera(const Vector3& pivot, float yawDegrees, float pitchDegrees, float distance, float aspect);
    VfxCameraSetup vfxOrbitCamera(const vfx::PreviewCamera& camera, float aspect);
    // the same camera moved by a camera-local (right, up) offset: the preview's shake
    VfxCameraSetup vfxShakenCamera(const VfxCameraSetup& camera, const Vector2& offset);

    // A world point in the pixels of a width x height view (x right and y down from the top left);
    // false behind the camera
    bool vfxWorldToPixel(const VfxCameraSetup& camera, const Vector3& world, float width, float height, Vector2& out);
    // the ray through pixel (x, y) of a width x height view: from the camera, unit direction
    void vfxPixelRay(const VfxCameraSetup& camera, float x, float y, float width, float height, Vector3& origin, Vector3& direction);
    // the world width the view spans at the depth of `point`
    float vfxViewWidthAt(const VfxCameraSetup& camera, const Vector3& point);

    // ---- cells

    // the effect has a layer drawn in screen space (Screen, Screen-anchored Overlay, Screen-space
    // Lettering) or any Overlay: its cells are 16:9
    bool vfxHasScreenLayers(const vfx::CompiledEffect& compiled);
    // a cell `cellSize` high: square, or 16:9 (even width) for an effect with screen layers
    void vfxCellSize(int cellSize, bool screenLayers, int& width, int& height);

    // one cell of a filmstrip: a time (column) of a row; `layer` the compiled layer index of a
    // per-layer row, -1 for the composite row (the last)
    struct VfxCellPlan {
        double time = 0.0;
        int row = 0;
        int col = 0;
        int32_t layer = -1;
    };
    // the rows of a filmstrip: one per layer in `layers` (in that order) above the composite row,
    // one column per time
    std::vector<VfxCellPlan> vfxPlanCells(const std::vector<double>& times, const std::vector<int32_t>& layers);

    // "t=0.30s  3 layers  412 p" (particles < 0 leaves the count out)
    std::string vfxCellLabel(double time, uint32_t liveLayers, int64_t particles);

    // ---- pixels

    // what of a pixel is covered: 255 minus what of the white shows through (the particle
    // preview's and the bake's rule, VfxBakeAlpha.h)
    int vfxCoverageAlpha(const uint8_t* onBlack, const uint8_t* onWhite);
    // drawn: covered, or visible light an additive layer added with no coverage
    bool vfxPixelDrawn(const uint8_t* onBlack, const uint8_t* onWhite);

    // what one frame drew, from its draws on black and on white (same size)
    struct VfxPixelMeasure {
        uint64_t coveragePixels = 0;
        float maxLuma = 0.0f;               // of the covered pixels drawn on black, 0..1
        uint64_t clippedPixels = 0;         // covered pixels at display white (all of r, g, b >= 250)
        bool empty = true;
        float minX = 0.0f, minY = 0.0f;     // the covered pixels' box, x right and y down
        float maxX = 0.0f, maxY = 0.0f;
    };
    VfxPixelMeasure vfxMeasurePixels(const VfxPixels& onBlack, const VfxPixels& onWhite);

    enum class VfxBackdrop : uint8_t { Dark, Light, Checker };
    // the background a cell is composed over (sRGB)
    void vfxBackdropPixel(VfxBackdrop backdrop, int x, int y, uint8_t out[3]);
    // The frame over a background: the colour drawn on black is premultiplied, its coverage comes
    // from black against white (additive light adds over the background). Opaque.
    void vfxComposeOver(const VfxPixels& onBlack, const VfxPixels& onWhite, VfxBackdrop backdrop, VfxPixels& out);

    // FNV-1a 64 of the size and bytes, continued from `seed`
    uint64_t vfxPixelHash(const VfxPixels& pixels, uint64_t seed = 1469598103934665603ull);
    uint64_t vfxHashMix(uint64_t hash, uint64_t value);
    // 16 lower-case hex digits
    std::string vfxHashText(uint64_t hash);

    // ---- times

    struct VfxBusySample {
        double time = 0.0;
        uint32_t liveLayers = 0;
        double particles = 0.0;
    };
    // the busiest sample's time: the most live layers, then the most particles, the middle of
    // equals (the earlier of the two middles); 0 without samples
    double vfxBusiestTime(const std::vector<VfxBusySample>& samples);

    // A capture's frame times: start, start + 1/fps, ... before `end` (at least one frame when
    // end > start), at most maxFrames
    std::vector<double> vfxCaptureTimes(double fps, double start, double end, int maxFrames);

}
