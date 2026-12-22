// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXEVALUATOR_H
#define VFX_VFXEVALUATOR_H

// Contract (docs/specs/VFX-visual-effects.md R2-R4, R7, R8, R15-R20, R23, R25, R33, R52, AC5, AC6,
// AC12, AC47, AC48)
// - Purpose: one frame of a Visual Effect as a pure function of (CompiledEffect, EvalContext):
//   per layer whether it is live, its u, its world matrix and its kind's values (VfxFrame.h).
//   Nothing depends on what was evaluated before (AC5) and nothing allocates once the FrameState
//   is sized (R52, AC12).
// - Time (R2, R4): t wraps at the duration when the effect loops, for every kind; a layer's u is
//   (t - start) / duration and it is live for u in [0, 1]. A Particles layer also gets the
//   unwrapped time (its Looping emitter has no seam, R4), and an Occluder with Always On is live
//   for the whole clip, holding its first and last pose outside its bar.
// - Placement (R7, R25): Fixed at its position; Pinned at `at` on its path; Travelling from `from`
//   to `to` over the layer's life, eased. Align Path turns local +Y along the path (+X along its
//   normal), Align Camera turns local +Y toward the camera (cards and lettering: +Z). Then the
//   placement's rotation, then (Mesh) Spin x layer seconds about local +Y, then the scale. The
//   instance transform is applied last, except to the screen-space kinds (R25).
// - Random values (R23): hashFloat(seed, layer idHash, index, channel) only.
// - Exposed parameters (R8): every float and colour parameter writes its targets' values in the
//   frame: the override when the context sets one, else the parameter's default. Scale
//   multiplies the authored value; Set replaces it. Gradient parameters rewrite ramp rows
//   (VfxRamp.h) instead.
// - Thread-safety: evaluate() reads its inputs and writes only `out`.

#include "Export.h"
#include "math/Matrix4.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "vfx/VfxCompiled.h"
#include "vfx/VfxFrame.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace jasperengine { namespace vfx {

    // a value an instance gives an exposed parameter (index = CompiledEffect::exposed index)
    struct ExposedOverride {
        bool set = false;               // false: the parameter's default
        float value = 0.0f;             // Float
        Vector4 color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);    // Color, sRGB
    };

    struct EvalContext {
        float time = 0.0f;              // the effect's clock, seconds; wrapped here when it loops
        // whether it loops: -1 the effect's own `loop`, 0 off, 1 on (an instance's Loop On or Off, R24)
        int8_t loop = -1;
        uint32_t seed = 1;              // the document's (CompiledEffect::seed) or the instance's (R32)
        // the camera, world space (Facing Camera, Align Camera, lettering jitter, the preview's shake)
        Vector3 cameraPosition = Vector3(0.0f, 0.0f, 10.0f);
        Vector3 cameraForward = Vector3(0.0f, 0.0f, -1.0f);
        Vector3 cameraUp = Vector3(0.0f, 1.0f, 0.0f);
        Vector3 cameraRight = Vector3(1.0f, 0.0f, 0.0f);
        // projection x view, to project a World-anchored overlay's centre
        Matrix4 viewProjection;
        float viewportAspect = 16.0f / 9.0f;
        // the instance's transform (R25)
        Matrix4 transform;
        // per CompiledEffect::exposed index; shorter (or empty): the rest take their defaults
        std::span<const ExposedOverride> overrides;
        // per CompiledEffect::paths index, a path that replaces it for this instance (R29 bindings,
        // built with buildPathTable); null entries and a shorter span keep the document's path
        std::span<const CompiledPath* const> paths;
    };

    // a world-space box; `empty` until something is added
    struct JASPERENGINE_API VfxBounds {
        Vector3 min = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 max = Vector3(0.0f, 0.0f, 0.0f);
        bool empty = true;

        void add(const Vector3& point);
        void add(const VfxBounds& other);
        bool contains(const Vector3& point, float epsilon = 0.0f) const;
    };

    // One layer's frame. Only the members of the layer's kind are written; the rest keep their
    // defaults (as written by the first evaluate).
    struct LayerFrame {
        LayerType type = LayerType::Ribbon;
        bool live = false;              // draws (or requests) this frame
        float u = 0.0f;                 // (t - start) / duration; clamped to [0, 1] when live
        float time = 0.0f;              // t - start, seconds (wrapped clock)
        // the layer's object-to-world matrix (Mesh, Occluder, Media, Lettering, Particles); the
        // instance transform for a Ribbon (whose vertices come out in world space anyway)
        Matrix4 world;
        // world space, conservative: where this layer can draw this frame (empty when it draws
        // nothing in the world: screen-space kinds, not live)
        VfxBounds bounds;

        SurfaceUniforms surface;        // Ribbon, Mesh
        MeshUniforms mesh;
        RibbonUniforms ribbonUniforms;
        // Ribbon: what buildRibbonFrame (VfxGeometry.h) reads
        struct Ribbon {
            bool drawable = false;      // live, has a path and a strip, and the window is not empty
            int32_t pathIndex = -1;
            float head = 0.0f;          // path parameter of the head
            float tail = 0.0f;          // ... of the tail
            float from = 0.0f;          // the stretch (sorted)
            float to = 1.0f;
            float hi = 0.0f;            // the visible window: min(head, to)
            float lo = 0.0f;            // max(tail, from)
            Vector3 offset = Vector3(0.0f, 0.0f, 0.0f);     // the placement's position
            float width = 0.45f;
            float tailErode = 0.5f;
            float visibility = 1.0f;
            float strandVariation = 0.0f;
            float helixRadius = 0.0f;
            float helixTurns = 0.0f;
            float helixPhase = 0.0f;    // Helix Spin x layer seconds
            float jitterAmplitude = 0.0f;
            float jitterFrequency = 7.0f;
            uint32_t jitterStep = 0;    // floor(time x Jitter Rate), 0 when the rate is 0
            float pin = 0.0f;
            RibbonFacing facing = RibbonFacing::Camera;
        } ribbon;
        FlashRequest flash;             // Screen
        ShakeRequest shake;             // Screen
        OverlayUniforms overlay;        // Overlay
        LetteringFrame lettering;       // Lettering
        OccluderFrame occluder;         // Occluder
        MediaFrame media;               // Media
        ParticlesFrame particles;       // Particles
    };

    struct FrameTotals {
        uint32_t liveLayers = 0;
        bool anyFlash = false;          // a live flash with an amount above 0
        bool anyOverlay = false;        // a live overlay with an opacity above 0
        bool anyImpactFrame = false;
        // the flash the screen pass draws for this instance: the largest amount (R34)
        int32_t flashLayer = -1;
        float flashAmount = 0.0f;
        uint32_t lineOverlays = 0;      // Focus Lines, Speed Lines, Sunburst (R18 draws at most 4)
        uint32_t screentones = 0;
        uint32_t impactFrames = 0;
        // every live world layer's bounds (Particles: their placement point and bound path only;
        // the emitter's own bounds are the runtime's)
        VfxBounds bounds;
    };

    struct FrameState {
        float time = 0.0f;              // the context's time
        float wrappedTime = 0.0f;       // the clip time every kind but Particles reads
        std::vector<LayerFrame> layers; // per layer index
        FrameTotals totals;
    };

    // The path an instance reads at a CompiledEffect::paths index: the context's binding when it
    // has one there, else the compiled path; null for -1 or an index out of range
    JASPERENGINE_API const CompiledPath* resolvePath(const CompiledEffect& compiled, const EvalContext& context, int32_t pathIndex);

    // Sizes `out` for `compiled` (the one allocation; evaluate() does it too when the size differs)
    JASPERENGINE_API void prepareFrameState(const CompiledEffect& compiled, FrameState& out);

    // Evaluates the frame at context.time into `out`. Allocates nothing when `out` already has
    // compiled.layers.size() layers.
    JASPERENGINE_API void evaluate(const CompiledEffect& compiled, const EvalContext& context, FrameState& out);

    // A hash of every value of the frame (float bits included): equal frames, equal hashes. What
    // determinism checks compare (AC5, R95's state_hash).
    JASPERENGINE_API uint64_t frameStateHash(const FrameState& frame);

    // The bounds of the whole run, for culling and for framing a preview (R93): the union of the
    // frame bounds (FrameTotals::bounds) of `samples` (>= 2) evaluations evenly spaced over
    // [0, duration]. `base` gives the camera, seed and overrides (default: the document's seed, an
    // identity transform, the default camera); its time is ignored. Allocates.
    JASPERENGINE_API VfxBounds boundsOverRun(const CompiledEffect& compiled, uint32_t samples, const EvalContext* base = nullptr);

    // R33: the markers playback crosses going forward from t0 to t1, both on the instance's
    // running clock (seconds since play, never wrapped): a marker fires when its time (plus a
    // whole number of durations when `loop`) is in [t0, t1). Nothing when t1 <= t0. Writes their
    // indices (CompiledEffect::markers) into `out` in the order they are crossed and returns how
    // many it wrote (at most out.size()). A seek must not call this (R33: a seek fires nothing).
    JASPERENGINE_API size_t markersCrossed(const CompiledEffect& compiled, float t0, float t1, bool loop, std::span<uint32_t> out);

}}

#endif // VFX_VFXEVALUATOR_H
