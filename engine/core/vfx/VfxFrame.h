// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXFRAME_H
#define VFX_VFXFRAME_H

// Contract (docs/specs/VFX-visual-effects.md R12-R20, R34, D5, D9)
// - Purpose: the plain data one evaluated frame of a Visual Effect hands to the GPU: the vertex
//   layouts (MeshVertex, RibbonVertex), the uniforms of the surface shader (SurfaceUniforms plus
//   MeshUniforms or RibbonUniforms), of the screen pass (OverlayUniforms, FlashRequest) and the
//   per-kind requests (shake, lettering, occluder, media card, particles). Nothing here points at
//   engine state: the evaluator (VfxEvaluator.h) fills these from a CompiledEffect
//   (VfxCompiled.h) and a time, and a renderer maps them to its uniform blocks one to one.
// - Names follow the layer fields (VfxLayerFields.cpp keys), so `cutoff` here is the field Cutoff.
//   Values are final: exposed overrides applied, curves over the layer's u evaluated, times already
//   multiplied in (`scrollOffset` is Scroll x layer seconds), so a shader adds no clock of its own.
// - Colours are sRGB-encoded, as Gradient keys and colour fields store them (the 8-bit targets
//   hold sRGB-encoded values, D6).
// - Thread-safety: plain values.

#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <cstdint>

namespace jasperengine { namespace vfx {

    // ---------------------------------------------------------------- enums (field tokens)

    // Surface Pattern (R14): a shader variant each; Texture samples the layer's patternTexture
    enum class PatternKind : uint8_t {
        None,
        Clouds,
        Flames,
        Cells,
        Sigil,
        Streaks,
        Waves,
        Dots,
        Texture
    };

    // Surface Gradient Source (R14): which coordinate reads the ramp's colour
    enum class GradientSource : uint8_t {
        Life,       // the life coordinate: a mesh's u (over time), a ribbon's s (head 0 to tail 1)
        Pattern,    // the eroded pattern density above the threshold (dense = the ramp's end)
        V           // the geometry's v
    };

    enum class RibbonFacing : uint8_t {
        Camera,     // the strip turns its face to the camera
        Flat,       // the strip lies across the path's binormal (flat on a floor-level path)
        Upright     // the strip stands along the path's normal (a wall on a floor-level path)
    };

    enum class MeshShape : uint8_t {
        Ring,
        Disc,
        Cylinder,
        Sphere,
        Dome,
        Torus,
        Plane,
        Spikes,
        SpikeBurst
    };

    enum class OccluderShape : uint8_t {
        Box,
        Sphere,
        Capsule,
        Cylinder,
        Wall,
        Floor
    };

    enum class OverlayKind : uint8_t {
        FocusLines,
        SpeedLines,
        Sunburst,
        Screentone,
        ImpactFrame
    };

    enum class FlashBlend : uint8_t {
        Add,        // colour x amount added to the frame
        Alpha       // the frame mixed toward the colour by amount
    };

    enum class MediaKey : uint8_t {
        None,
        Luma,       // keeps what is brighter than the threshold
        Chroma      // keeps what is further than the threshold from Key Color (RGB distance)
    };

    // ---------------------------------------------------------------- vertices

    // A Mesh, Occluder or card vertex, in the shape's local space (the layer's world matrix places
    // it). 32 bytes. uv: u runs around a shape that closes on itself (0 to 1 once around, the seam
    // duplicated), v along it (Ring: inner to outer edge; Disc: centre to rim; Cylinder: bottom to
    // top; Sphere: bottom pole to top; Dome: equator to top; Torus: around the tube; Plane: -Z to
    // +Z; Spikes: base 0 to tip 1, u constant per spike). Occluders carry uv 0.
    struct MeshVertex {
        Vector3 position;
        Vector3 normal;     // unit length
        Vector2 uv;         // [0, 1] each
    };

    // One vertex of a Ribbon as the CPU builds it each frame (buildRibbonFrame, VfxGeometry.h), in
    // world space. 32 bytes, in the order of the layer's static strip (RibbonStrip: two vertices,
    // side -1 then +1, per segment point, segments + 1 points per strand, strand after strand) so
    // the strip's index buffer draws it. The fragment stage of `vfx_ribbon` reads:
    //   y        = pow(v, exp2(edgeBias * 1.6))
    //   across   = 1 - pow(abs(2y - 1), edgePower)                    (the mask)
    //   uv       = (s + strand * 0.37, v)                             (the pattern coordinate)
    //   stylize(uv, across, dissolve, lifeCoord = s)                  (SurfaceUniforms' model)
    struct RibbonVertex {
        Vector3 position;   // world space, instance transform applied
        float s = 0.0f;         // along the visible window: 0 at the head, 1 at the tail
        float v = 0.0f;         // across: 0 on side -1, 1 on side +1
        float strand = 0.0f;    // the strand index (0 to strands - 1), a whole number
        // the surface dissolve at this vertex, 0 (whole) to 1 (gone): 1 - visibility(u) x
        // (1 - Tail Erode x s), so the tail erodes first
        float dissolve = 0.0f;
        // the Width Curve at s (>= 0): what the width was scaled by here, for a fade at thin ends
        float widthFactor = 0.0f;
    };

    static_assert(sizeof(MeshVertex) == 32, "MeshVertex is the 32-byte layout the vfx shaders read");
    static_assert(sizeof(RibbonVertex) == 32, "RibbonVertex is the 32-byte layout vfx_ribbon reads");

    // ---------------------------------------------------------------- the surface (R14)

    // The surface shader's uniforms, shared by Ribbon and Mesh. The fragment model (ported from
    // VFX.LAB js/engine.js G_SURF stylize, MIT, (c) 2026 Spellbound Labs):
    //   uv.x    += uv.y * skew
    //   q        = uv * tiling - scrollOffset
    //   q       += (pattern(uv * distortionTiling - distortionScrollOffset) - 0.5) * distortion
    //   n        = pattern(q)                      (contrast shapes the built-in patterns)
    //   value    = mix(n, 1, fill) * mask          (mask: the ribbon's across, the mesh's fades x fresnel)
    //   thr      = mix(max(cutoff, softness + 0.002), 1 + softness, clamp(dissolve, 0, 1))
    //   a        = smoothstep(thr - softness, thr + softness, value)
    //   dense    = clamp((value - thr) / max(0.001, 1 - thr), 0, 1), posterised into `bands` when >= 1
    //   colour   = ramp(gradientSource: lifeCoord | dense | uv.y).rgb
    //   colour  *= 1 + edgeBoost * (1 - smoothstep(thr + softness, thr + softness + edgeWidth, value))
    //   colour   = mix(colour, white, smoothstep(coreThreshold, coreThreshold + max(softness, 0.015), dense) * core)
    //   a       *= ramp(lifeCoord).a
    //   out      = (colour * intensity * a, a * (1 - additive))   blend ONE, ONE_MINUS_SRC_ALPHA
    // The ramp: atlas row `rampRow` (VfxRamp.h) sampled at x = (t * 63 + 0.5) / 64, y = rampV.
    struct SurfaceUniforms {
        PatternKind pattern = PatternKind::None;
        GradientSource gradientSource = GradientSource::Pattern;
        // a shape whose u closes on itself (VfxGeometry.h isWrappedShape): tiling.x and
        // distortionTiling.x are whole numbers >= 1, so a tileable pattern has no seam at u = 0/1
        bool wrapped = false;
        Vector2 tiling = Vector2(1.0f, 1.0f);
        Vector2 scrollOffset = Vector2(0.0f, 0.0f);         // Scroll x layer seconds (pattern units)
        float contrast = 1.4f;                              // >= 0.2
        float skew = 0.0f;
        float distortion = 0.0f;                            // 0: the distortion fetch is skipped
        Vector2 distortionTiling = Vector2(1.0f, 1.0f);
        Vector2 distortionScrollOffset = Vector2(0.0f, 0.0f);   // Distortion Scroll x layer seconds
        float cutoff = 0.1f;                                // [0, 1]
        float fill = 0.3f;                                  // [0, 1]
        float softness = 0.03f;                             // >= 0.003
        float edgeBoost = 0.0f;
        float edgeWidth = 0.1f;
        float core = 0.0f;                                  // [0, 1]
        float coreThreshold = 0.7f;                         // [0, 1]
        float bands = 0.0f;                                 // 0: smooth; else a whole number of steps
        float additive = 1.0f;                              // [0, 1]: 0 alpha-over, 1 additive
        float intensity = 1.0f;                             // >= 0; above 1 whitens toward the core (R48)
        float softIntersection = 0.0f;                      // world units; 0: off (no depth fetch)
        int32_t rampRow = -1;                               // the ramp atlas row, -1 for none (white)
        float rampV = 0.0f;                                 // (rampRow + 0.5) / atlas rows
        float time = 0.0f;                                  // layer seconds (t - start)
        float u = 0.0f;                                     // layer life, [0, 1]
        // the life coordinate a Mesh reads the ramp with (its u); a Ribbon's is per vertex (s)
        float lifeCoord = 0.0f;
        // 1 - Visibility Curve(u): the threshold sweep. A Ribbon's per-vertex value is
        // RibbonVertex::dissolve; this is its head's.
        float dissolve = 0.0f;
        // thr above at `dissolve`: the final threshold of a Mesh (a Ribbon's head)
        float threshold = 0.1f;
    };

    // A Mesh layer's own uniforms (R13), beside SurfaceUniforms. The vertex stage:
    //   p += normal * (pattern(uv.x * wobblePeriod, uv.y * wobbleTiling - wobblePhase) - 0.5) * 2 * wobble
    //   p.xz, n.xz rotated by twist * uv.y (radians)
    // and the fragment mask: smoothstep(0, fadeStart, v) * smoothstep(0, fadeEnd, 1 - v) (a fade of 0
    // is off), times the fresnel term f = (1 - |N.V|)^fresnelPower: mix(1, f, fresnel) when
    // fresnel > 0, mix(1, 1 - f, -fresnel) when below.
    struct MeshUniforms {
        float twist = 0.0f;             // radians over v
        float wobble = 0.0f;            // world units along the normal (0: no wobble fetch)
        float wobbleTiling = 3.0f;
        float wobblePeriod = 3.0f;      // round(wobbleTiling), >= 1: the pattern's whole-number tiling around u
        float wobblePhase = 0.0f;       // Wobble Speed x layer seconds
        float fresnel = 0.0f;           // [-1, 1]; 0: no fresnel term
        float fresnelPower = 2.0f;
        float fadeStart = 0.12f;        // [0, 1] of v
        float fadeEnd = 0.3f;           // [0, 1] of v
    };

    // A Ribbon layer's own uniforms (R12), beside SurfaceUniforms; the geometry is the frame's
    // RibbonVertex buffer
    struct RibbonUniforms {
        float edgePower = 2.0f;         // >= 0.2: the cross profile's hardness
        float edgeBias = 0.0f;          // [-1, 1]
        float tailErode = 0.5f;         // [0, 1]
        float visibility = 1.0f;        // Visibility Curve(u), [0, 1]
        uint32_t strands = 1;
    };

    // ---------------------------------------------------------------- the screen pass (R15, R18, R34)

    // A Screen layer's flash (R15). The screen pass applies the largest amount of all instances
    // (R34), scaled by Reduce Flashing (R35, the runtime's).
    struct FlashRequest {
        bool active = false;            // live and amount > 0
        Vector3 color = Vector3(1.0f, 1.0f, 1.0f);    // sRGB
        float amount = 0.0f;            // Flash Amount x clamp(Flash Curve(u), 0, 1), [0, 2]
        FlashBlend blend = FlashBlend::Add;
    };

    // A Screen layer's shake (R15). The runtime starts one shake per layer run on the cameras with
    // a Camera Shaker (makeEnvelopeShakePreset(amplitude, frequency, duration, the layer's Shake
    // Curve), or the .shake preset at `presetIndex`), when `started` first reads true; a preview
    // adds `previewOffset` to its own camera (right, up), the shake the evaluator itself computes.
    struct ShakeRequest {
        bool active = false;            // live and amplitude > 0 (or a preset)
        float amplitude = 0.0f;         // world units, before the envelope
        float frequency = 9.0f;         // Hz
        float radius = 0.0f;            // world units; 0: the same everywhere
        float envelope = 0.0f;          // clamp(Shake Curve(u), 0, 1)
        float duration = 0.0f;          // the layer's duration, seconds
        float layerTime = 0.0f;         // seconds since the layer started
        // the layer's .shake preset in CompiledEffect::assets, -1 for none
        int32_t presetIndex = -1;
        // camera-local (right, up) offset of the preview's shake at this time: amplitude x envelope
        // x two incommensurate sines per axis (VFX.LAB ScreenFX)
        Vector2 previewOffset = Vector2(0.0f, 0.0f);
    };

    // An Overlay layer's uniforms (R18). The screen pass draws every live overlay of every instance
    // in one full-screen draw. Coordinates: p = (screenUv - centre) * (aspect, 1) * 2, so the
    // viewport's height spans [-1, 1] (ported from VFX.LAB js/engine.js MANGA_FS, MIT, (c) 2026
    // Spellbound Labs). The per-line random values are hashes of (lineSeed, line index, channel)
    // with VfxRandom.h's integer mix, so a GPU twin computes the same bits.
    struct OverlayUniforms {
        OverlayKind kind = OverlayKind::FocusLines;
        Vector4 color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);    // sRGB; Impact Frame: the ink
        Vector4 color2 = Vector4(1.0f, 1.0f, 1.0f, 1.0f);   // sRGB; Impact Frame: the paper
        float opacity = 0.0f;           // Opacity x clamp(Visibility Curve(u), 0, 1); 0: not drawn
        Vector2 centre = Vector2(0.5f, 0.5f);   // screen uv (0, 0 bottom left); World anchor: projected
        bool centreOnScreen = true;     // World anchor: false when the point is behind the camera
        float aspect = 1.0f;            // viewport width / height
        float density = 150.0f;         // lines around the circle (focus, sunburst) or lanes (speed)
        float thickness = 0.5f;         // line width, a share of the cell
        float innerRadius = 0.5f;       // the clear zone (p units)
        float innerVariation = 0.35f;   // focus: jagged inner tips
        float skip = 0.25f;             // the share of lines dropped
        // the boiled seed: hashBits(seed, layer, floor(time x Boil Rate), the layer's Seed field)
        // (focus and speed lines; sunburst and the rest: step 0)
        uint32_t lineSeed = 0;
        float scrollOffset = 0.0f;      // Scroll x layer seconds (speed: dash travel; sunburst: turns in cells)
        float angle = 0.0f;             // radians (speed lines' direction, screentone's gradient)
        float dotSize = 1.0f;           // screentone cell, in 1/95 of the viewport height
        Vector2 gradientRange = Vector2(0.2f, 0.9f);    // screentone: from, to across the screen
        float threshold = 0.35f;        // Impact Frame: the black/white luminance split
        bool invert = true;             // Impact Frame
        float time = 0.0f;              // layer seconds
    };

    // ---------------------------------------------------------------- the other kinds

    // A Lettering layer's quad (R16). The runtime samples the title at `animationTime` and draws
    // its output on a 1 x 1 quad (centred, facing +Z) through `world`, scaled in x by the title's
    // width / height. Space World: `world` is in world space. Space Screen: in screen space, origin
    // at the viewport's centre, x right, y up, 1 unit = half the viewport height.
    struct LetteringFrame {
        bool screenSpace = false;
        float animationTime = 0.0f;     // seconds since the layer started: the title's animationTime
        float scale = 1.0f;             // Scale x Size Curve(u) x the jitter's scale step (letter height)
        float opacity = 0.0f;           // clamp(Visibility Curve(u), 0, 1)
        // the jitter step this frame (floor(time x max(1, Jitter Rate))), whose offsets are folded into `world`
        uint32_t jitterStep = 0;
    };

    // An Occluder (R19): depth only, drawn before the instance's other layers with
    // CompiledEffect::geometries[geometry] through the layer's world matrix
    struct OccluderFrame {
        float sizeScale = 1.0f;         // Size Curve(u clamped), >= 1e-4 (already in the matrix)
    };

    // A Media card (R20): a 1 x 1 quad (centred, facing +Z) through the layer's world matrix,
    // scaled in x by the source's width / height (the runtime knows it). Fragment, ported from
    // VFX.LAB CARD_FS/G_KEY: a = key(texel) * opacity; out = (rgb * brightness * a, a * (1 - additive));
    // with hidesEffectsBehindIt it is alpha-tested at 0.5 and writes depth.
    struct MediaFrame {
        float opacity = 0.0f;           // Opacity x clamp(Visibility Curve(u), 0, 1)
        float brightness = 1.0f;
        float additive = 0.0f;
        float scale = 1.0f;             // Scale x Size Curve(u): the card's height
        bool hidesEffectsBehindIt = true;
        MediaKey key = MediaKey::None;
        Vector4 keyColor = Vector4(0.0f, 1.0f, 0.0f, 1.0f);     // sRGB
        float keyThreshold = 0.4f;
        float keySoftness = 0.08f;
        bool keyInvert = false;
        // a video's time: Offset + Rate x layer seconds, not wrapped (the player wraps it by the
        // video's length when videoLoop is on, and holds the last frame otherwise)
        float videoTime = 0.0f;
        bool videoLoop = true;
    };

    // A Particles layer (R10, R11): the emitter the runtime owns runs on `emitterTime`; this frame
    // only says where and when
    struct ParticlesFrame {
        // seconds since the layer started, on the effect's unwrapped clock (R4: a Looping emitter
        // runs on it, so its stream has no seam), and on the wrapped one (a one-shot emitter in a
        // looping effect restarts with it)
        float emitterTime = 0.0f;
        float emitterTimeWrapped = 0.0f;
        // R10: emission stops at this emitter time; negative: the emitter's own timing
        float stopTime = -1.0f;
        // the path the Path shape and Follow Path read (CompiledEffect::paths), -1 for none. It is
        // in the effect's space; the emitter sits at the layer's world matrix, so the runtime
        // binds the path moved into that space (EmitterRuntime::setPath takes shape space)
        int32_t pathIndex = -1;
        // the role that replaces the emitter's Color over Lifetime (CompiledEffect::roles), -1 for none
        int32_t colorRoleIndex = -1;
    };

}}

#endif // VFX_VFXFRAME_H
