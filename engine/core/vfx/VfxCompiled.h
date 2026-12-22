// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXCOMPILED_H
#define VFX_VFXCOMPILED_H

// Contract (docs/specs/VFX-visual-effects.md R1-R8, R12-R20, R23, R50-R52, D5, D9)
// - Purpose: a VfxDocument turned, once per document revision, into the form a frame is evaluated
//   from (VfxEvaluator.h): every field read once into a typed struct per layer kind, markers
//   sorted, paths expanded into arc-length sample tables, gradient roles resolved, the static
//   geometry built (VfxGeometry.h) and exposed parameters bound to (layer, field slot, mode).
// - compile() is the only place that allocates; evaluating a frame from the result allocates
//   nothing (R52). A document edit means a new compile (an exposed float or colour does not: R8,
//   the evaluator applies it).
// - Layers: only layers of known kinds, in draw order (orderedLayers: `order`, ties in file
//   order). An index into CompiledEffect::layers is "the layer index" everywhere in VfxFrame.h,
//   VfxEvaluator.h and VfxRamp.h.
// - Random values (R23): a layer's are hashes of (seed, idHash, index, channel), idHash being
//   layerIdHash(layer id), so adding a layer or changing a count never moves another layer's.
// - Thread-safety: a CompiledEffect is a plain value; any number of threads may evaluate one
//   const CompiledEffect at once.

#include "Export.h"
#include "math/Curve.h"
#include "math/Matrix4.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "spline/SplineData.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxFrame.h"
#include "vfx/VfxGeometry.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine { namespace vfx {

    // ---------------------------------------------------------------- eases

    // The ease tokens of easeOptions() (VfxLayerFields.h)
    enum class EaseKind : uint8_t {
        Linear,
        In,
        Out,
        InOut,
        CubicIn,
        CubicOut,
        ExpoIn,
        ExpoOut,
        BackOut
    };

    // an unknown token reads Linear
    JASPERENGINE_API EaseKind easeFromToken(std::string_view token);
    // the ease at t clamped to [0, 1] (ported from VFX.LAB js/engine.js EASE, MIT, (c) 2026
    // Spellbound Labs); BackOut overshoots 1 inside the range
    JASPERENGINE_API float applyEase(EaseKind ease, float t);

    // ---------------------------------------------------------------- paths

    // samples per path, evenly spaced by arc length (VFX.LAB's PN)
    inline constexpr uint32_t kPathSamples = 256;

    // a path's point and frame at one parameter
    struct PathSample {
        Vector3 position = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 tangent = Vector3(0.0f, 0.0f, -1.0f);   // unit, along the path
        Vector3 normal = Vector3(0.0f, 1.0f, 0.0f);     // unit, transported (no flip at inflections)
        Vector3 binormal = Vector3(1.0f, 0.0f, 0.0f);   // tangent x normal
    };

    // A path expanded for fast CPU sampling: kPathSamples points evenly spaced by arc length, so
    // the path parameter (0 start, 1 end) moves at constant speed. Normals are transported as
    // VFX.LAB's PathData does: the first is world up (world X when the path starts within about
    // 18 degrees of vertical) made perpendicular to the tangent, each next one the previous one
    // made perpendicular to the next tangent.
    struct JASPERENGINE_API CompiledPath {
        std::string id;
        ::jasperengine::spline::SplineData spline;
        bool closed = false;            // effectively closed: the parameter wraps instead of clamping
        float length = 0.0f;
        std::vector<Vector3> positions;
        std::vector<Vector3> tangents;
        std::vector<Vector3> normals;
        Vector3 boundsMin = Vector3(0.0f, 0.0f, 0.0f);  // every sample
        Vector3 boundsMax = Vector3(0.0f, 0.0f, 0.0f);
    };

    // Fills `out`'s spline and tables from a spline (its id is kept). Also what a path binding
    // (R29) builds for one instance.
    JASPERENGINE_API void buildPathTable(const ::jasperengine::spline::SplineData& spline, CompiledPath& out);
    // The path at parameter u: wrapped on a closed path, clamped on an open one; linear between
    // samples, tangent and normal renormalised. Allocates nothing.
    JASPERENGINE_API void samplePath(const CompiledPath& path, float u, PathSample& out);

    // ---------------------------------------------------------------- per-kind values

    // the Surface group (R14), read once
    struct SurfaceParams {
        PatternKind pattern = PatternKind::None;
        GradientSource gradientSource = GradientSource::Pattern;
        Vector2 tiling = Vector2(1.0f, 1.0f);
        Vector2 scroll = Vector2(0.0f, 0.0f);
        float contrast = 1.4f;
        float skew = 0.0f;
        float distortion = 0.0f;
        Vector2 distortionTiling = Vector2(1.0f, 1.0f);
        Vector2 distortionScroll = Vector2(0.0f, 0.0f);
        float cutoff = 0.1f;
        float fill = 0.3f;
        float softness = 0.03f;
        float edgeBoost = 0.0f;
        float edgeWidth = 0.1f;
        float core = 0.0f;
        float coreThreshold = 0.7f;
        float bands = 0.0f;
        float additive = 1.0f;
        float intensity = 1.0f;
        float softIntersection = 0.0f;
    };

    struct CompiledSurface {
        SurfaceParams params;
        int32_t rampRow = -1;               // this layer's ramp atlas row (VfxRamp.h)
        int32_t roleIndex = -1;             // CompiledEffect::roles, -1 for an inline gradient
        Gradient gradient;                  // resolved: the role's, or the inline one
        int32_t patternTextureIndex = -1;   // CompiledEffect::assets, Pattern Texture
    };

    struct RibbonParams {
        bool fullMode = false;              // Mode Full: the whole stretch at once
        float width = 0.45f;
        float travel = 0.6f;
        float tailDelay = 0.3f;
        float tailErode = 0.5f;
        EaseKind pathEase = EaseKind::InOut;
        RibbonFacing facing = RibbonFacing::Camera;
        float edgePower = 2.0f;
        float edgeBias = 0.0f;
        uint32_t segments = 160;
        uint32_t strands = 1;
        float strandVariation = 0.0f;
        float helixRadius = 0.0f;
        float helixTurns = 3.0f;
        float helixSpin = 0.0f;             // radians per second
        float jitterAmplitude = 0.0f;
        float jitterFrequency = 7.0f;
        float jitterRate = 18.0f;
        float jitterPin = 0.0f;
    };

    struct CompiledRibbon {
        RibbonParams params;
        Curve widthCurve;                   // over the length: 0 head, 1 tail
        Curve visibilityCurve;              // over u
        float widthCurveMax = 1.0f;         // the Width Curve's largest value on [0, 1] (bounds)
        int32_t stripIndex = -1;            // CompiledEffect::strips; -1: never draws (R51 cap)
    };

    struct MeshParams {
        MeshShape shape = MeshShape::Ring;
        Vector3 size = Vector3(1.0f, 1.0f, 1.0f);
        float innerRadius = 0.78f;
        float taper = 1.0f;
        uint32_t spikeCount = 28;
        uint32_t seed = 1;
        float spin = 0.0f;                  // degrees per second about local +Y
        float twist = 0.0f;
        float wobble = 0.0f;
        float wobbleTiling = 3.0f;
        float wobbleSpeed = 1.0f;
        float fresnel = 0.0f;
        float fresnelPower = 2.0f;
        float fadeStart = 0.12f;
        float fadeEnd = 0.3f;
    };

    struct CompiledMesh {
        MeshParams params;
        Curve sizeCurve;
        Curve visibilityCurve;
        int32_t geometryIndex = -1;         // CompiledEffect::geometries
    };

    struct ScreenParams {
        Vector4 flashColor = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        float flashAmount = 0.35f;
        FlashBlend flashBlend = FlashBlend::Add;
        float shakeAmplitude = 0.08f;
        float shakeFrequency = 9.0f;
        float shakeRadius = 0.0f;
    };

    struct CompiledScreen {
        ScreenParams params;
        Curve flashCurve;
        Curve shakeCurve;
        int32_t shakePresetIndex = -1;      // CompiledEffect::assets, a .shake
    };

    struct LetteringParams {
        bool screenSpace = false;
        bool faceCamera = true;
        float scale = 0.9f;
        float jitterAmount = 0.05f;
        float jitterRate = 12.0f;
    };

    struct CompiledLettering {
        LetteringParams params;
        Curve sizeCurve;
        Curve visibilityCurve;
        int32_t titleIndex = -1;            // CompiledEffect::assets, a .titleart
        std::string animation;              // the title's animation, by name ("" its first)
        int32_t geometryIndex = -1;         // the card
    };

    struct OverlayParams {
        OverlayKind kind = OverlayKind::FocusLines;
        Vector4 color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        Vector4 color2 = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        float opacity = 1.0f;
        float density = 150.0f;
        float thickness = 0.5f;
        float innerRadius = 0.5f;
        float innerVariation = 0.35f;
        float skip = 0.25f;
        float boilRate = 12.0f;
        float scrollSpeed = 2.0f;
        float angle = 0.0f;                 // degrees
        float dotSize = 1.0f;
        Vector2 gradientRange = Vector2(0.2f, 0.9f);
        float threshold = 0.35f;
        bool invert = true;
        uint32_t seed = 1;
        bool worldAnchor = false;
    };

    struct CompiledOverlay {
        OverlayParams params;
        Curve visibilityCurve;
    };

    struct OccluderParams {
        OccluderShape shape = OccluderShape::Capsule;
        Vector3 size = Vector3(1.0f, 1.0f, 1.0f);
        bool alwaysOn = true;
    };

    struct CompiledOccluder {
        OccluderParams params;
        Curve sizeCurve;
        int32_t geometryIndex = -1;
    };

    struct MediaParams {
        float scale = 2.5f;
        bool faceCamera = false;
        float opacity = 1.0f;
        float brightness = 1.0f;
        float additive = 0.0f;
        bool hidesEffectsBehindIt = true;
        MediaKey key = MediaKey::None;
        Vector4 keyColor = Vector4(0.0f, 1.0f, 0.0f, 1.0f);
        float keyThreshold = 0.4f;
        float keySoftness = 0.08f;
        bool keyInvert = false;
        float videoOffset = 0.0f;
        float videoRate = 1.0f;
        bool videoLoop = true;
    };

    struct CompiledMedia {
        MediaParams params;
        Curve sizeCurve;
        Curve visibilityCurve;
        int32_t sourceIndex = -1;           // CompiledEffect::assets, a texture or video
        int32_t geometryIndex = -1;         // the card
    };

    struct CompiledParticles {
        int32_t effectIndex = -1;           // CompiledEffect::assets, a .particles (or -1: inline)
        Json inlineEmitter;                 // one emitter in the .particles form, null when referenced
        Json overrides;                     // the merge patch applied at bind, null for none
        int32_t pathIndex = -1;             // the Path field: what the Path shape reads
        int32_t colorRoleIndex = -1;
    };

    // ---------------------------------------------------------------- placement

    struct CompiledPlacement {
        PlacementMode mode = PlacementMode::Fixed;
        Vector3 position = Vector3(0.0f, 0.0f, 0.0f);
        // the placement's Euler rotation (degrees, applied X then Y then Z: the engine's ZYX
        // order, as Quaternion(x, y, z)) as a matrix
        Matrix4 rotation;
        int32_t pathIndex = -1;
        float at = 0.0f;
        float from = 0.0f;
        float to = 1.0f;
        EaseKind ease = EaseKind::Linear;
        Align align = Align::None;
    };

    // ---------------------------------------------------------------- exposed parameters (R8)

    // Every exposable field (FieldFlag_Exposable), the slot an exposed parameter writes
    enum class FieldSlot : uint8_t {
        None,
        // Surface (Ribbon, Mesh)
        Distortion,
        Cutoff,
        Fill,
        EdgeBoost,
        Core,
        Additive,           // also Media's
        Intensity,
        // Ribbon
        Width,
        TailErode,
        HelixRadius,
        HelixSpin,
        JitterAmplitude,
        // Mesh
        Size,               // a Vector3: Set sets each component, Scale multiplies each
        Spin,
        Twist,
        Wobble,
        Fresnel,
        // Screen
        FlashColor,
        FlashAmount,
        ShakeAmplitude,
        // Lettering, Media
        Scale,
        JitterAmount,
        // Overlay, Media
        Color,
        Color2,
        Opacity,
        Brightness,
        KeyColor
    };

    // the slot of a layer kind's field key (FieldSlot::None when it is not exposable there)
    JASPERENGINE_API FieldSlot fieldSlotOf(LayerType type, std::string_view key);
    // whether the slot holds a colour (a Color exposed parameter's target) rather than a number
    JASPERENGINE_API bool fieldSlotIsColor(FieldSlot slot);

    struct ExposedBinding {
        uint32_t layer = 0;                 // the layer index
        FieldSlot slot = FieldSlot::None;
        TargetMode mode = TargetMode::Set;
    };

    struct CompiledExposed {
        std::string name;
        ExposedType type = ExposedType::Float;
        float defaultFloat = 0.0f;
        float min = 0.0f;
        float max = 1.0f;
        Vector4 defaultColor = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        int32_t roleIndex = -1;             // Gradient: the role it replaces
        bool hasDefaultGradient = false;
        Gradient defaultGradient;
        std::vector<ExposedBinding> targets;    // Float and Color; unresolved targets are dropped
    };

    // one exposed parameter's binding as its target layer keeps it
    struct LayerBinding {
        uint32_t exposedIndex = 0;          // CompiledEffect::exposed
        FieldSlot slot = FieldSlot::None;
        TargetMode mode = TargetMode::Set;
    };

    // ---------------------------------------------------------------- layer, effect

    struct CompiledMarker {
        std::string id;
        float time = 0.0f;
        std::string sound;                  // a .soundevent path, "" for none
    };

    struct CompiledRole {
        std::string name;
        Gradient gradient;
    };

    // One layer, read once. Only the member of its kind (and `surface` for Ribbon and Mesh) is
    // filled; the others keep their defaults.
    struct JASPERENGINE_API CompiledLayer {
        std::string id;
        std::string name;
        LayerType type = LayerType::Ribbon;
        uint32_t idHash = 0;                // layerIdHash(id)
        bool enabled = true;
        float start = 0.0f;                 // seconds, markers resolved (R3)
        float duration = 1.0f;              // seconds, > 0 (a Particles layer without one: its kind's default)
        bool hasDuration = true;            // Particles: false when the emitter keeps its own timing
        bool hasPlacement = false;
        CompiledPlacement placement;

        CompiledSurface surface;
        CompiledRibbon ribbon;
        CompiledMesh mesh;
        CompiledScreen screen;
        CompiledLettering lettering;
        CompiledOverlay overlay;
        CompiledOccluder occluder;
        CompiledMedia media;
        CompiledParticles particles;

        // the exposed parameters that write this layer's fields, in CompiledEffect::exposed order
        std::vector<LayerBinding> bindings;

        // a kind drawn in screen space, which the instance transform does not move (R25): Screen,
        // a Screen-anchored Overlay, Screen-space Lettering
        bool screenSpace() const;
        bool hasSurface() const { return type == LayerType::Ribbon || type == LayerType::Mesh; }
    };

    struct JASPERENGINE_API CompiledEffect {
        float duration = 1.0f;
        bool loop = false;
        uint32_t seed = 1;
        std::vector<CompiledMarker> markers;    // by time (ties in file order)
        std::vector<CompiledPath> paths;        // file order
        std::vector<CompiledRole> roles;        // file order
        std::vector<CompiledExposed> exposed;   // file order (known types)
        std::vector<CompiledLayer> layers;      // draw order
        std::vector<MeshGeometry> geometries;   // Mesh shapes, Occluder shapes, the card
        std::vector<RibbonStrip> strips;
        // every asset path the layers reference (pattern textures, titles, shakes, media,
        // .particles), each once, in first-use order
        std::vector<std::string> assets;
        uint32_t rampRows = 0;                  // the ramp atlas' rows: one per Ribbon and Mesh layer
        uint32_t maxRibbonVertices = 0;         // the largest strip: a buffer this big fits any ribbon frame

        void clear();
        // indices by id or name, -1 when missing
        int32_t findLayer(std::string_view id) const;
        int32_t findPath(std::string_view id) const;
        int32_t findRole(std::string_view name) const;
        int32_t findExposed(std::string_view name) const;
        int32_t findMarker(std::string_view id) const;
    };

    // Compiles `doc` into `out` (replaced). Appends validate()'s issues (VfxDocumentOps.h) and
    // compiles what it can whatever they are: a missing path, role or marker reads as none, white
    // or time 0, and a Ribbon over R51's cap gets no strip and never draws. Returns validate()'s
    // verdict: true when no error was found.
    JASPERENGINE_API bool compile(const VfxDocument& doc, CompiledEffect& out, std::vector<Issue>& issues);

}}

#endif // VFX_VFXCOMPILED_H
