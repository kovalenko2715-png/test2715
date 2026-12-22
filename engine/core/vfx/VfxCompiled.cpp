// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The eases and the path tables' normal transport are ported from VFX.LAB js/engine.js (EASE,
// PathData), MIT, (c) 2026 Spellbound Labs (NOTICE.md, "Visual Effects").

#include "VfxCompiled.h"

#include "VfxDocumentOps.h"
#include "VfxLayerFields.h"
#include "VfxPaths.h"
#include "VfxRandom.h"
#include "spline/SplineEvaluator.h"
#include "spline/SplineTypes.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

using namespace jasperengine;

namespace jasperengine::vfx {

namespace {

    constexpr float kVfxcPi = 3.14159265358979323846f;

    Vector3 vfxcNormalized(const Vector3& v, const Vector3& fallback){
        const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        if (!(len > 1e-8f))
            return fallback;
        return v * (1.0f / len);
    }

    Vector3 vfxcCross(const Vector3& a, const Vector3& b){
        return Vector3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
    }

    float vfxcDot(const Vector3& a, const Vector3& b){
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    Vector3 vfxcRotateX(const Vector3& v, float radians){
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        return Vector3(v.x, v.y * c - v.z * s, v.y * s + v.z * c);
    }

    Vector3 vfxcRotateY(const Vector3& v, float radians){
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        return Vector3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
    }

    Vector3 vfxcRotateZ(const Vector3& v, float radians){
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        return Vector3(v.x * c - v.y * s, v.x * s + v.y * c, v.z);
    }

    // Euler degrees, X first, then Y, then Z (R = Rz Ry Rx: Quaternion(x, y, z)'s ZYX order)
    Matrix4 vfxcEulerMatrix(const Vector3& degrees){
        const float d = kVfxcPi / 180.0f;
        auto rotate = [&](const Vector3& v){
            return vfxcRotateZ(vfxcRotateY(vfxcRotateX(v, degrees.x * d), degrees.y * d), degrees.z * d);
        };
        Matrix4 m;
        m.setColumn(0, Vector4(rotate(Vector3(1.0f, 0.0f, 0.0f)), 0.0f));
        m.setColumn(1, Vector4(rotate(Vector3(0.0f, 1.0f, 0.0f)), 0.0f));
        m.setColumn(2, Vector4(rotate(Vector3(0.0f, 0.0f, 1.0f)), 0.0f));
        return m;
    }

    // ---------------------------------------------------------------- tokens

    PatternKind vfxcPattern(const std::string& token){
        if (token == "clouds") return PatternKind::Clouds;
        if (token == "flames") return PatternKind::Flames;
        if (token == "cells") return PatternKind::Cells;
        if (token == "sigil") return PatternKind::Sigil;
        if (token == "streaks") return PatternKind::Streaks;
        if (token == "waves") return PatternKind::Waves;
        if (token == "dots") return PatternKind::Dots;
        if (token == "texture") return PatternKind::Texture;
        return PatternKind::None;
    }

    GradientSource vfxcGradientSource(const std::string& token){
        if (token == "life") return GradientSource::Life;
        if (token == "v") return GradientSource::V;
        return GradientSource::Pattern;
    }

    RibbonFacing vfxcRibbonFacing(const std::string& token){
        if (token == "flat") return RibbonFacing::Flat;
        if (token == "upright") return RibbonFacing::Upright;
        return RibbonFacing::Camera;
    }

    MeshShape vfxcMeshShape(const std::string& token){
        if (token == "disc") return MeshShape::Disc;
        if (token == "cylinder") return MeshShape::Cylinder;
        if (token == "sphere") return MeshShape::Sphere;
        if (token == "dome") return MeshShape::Dome;
        if (token == "torus") return MeshShape::Torus;
        if (token == "plane") return MeshShape::Plane;
        if (token == "spikes") return MeshShape::Spikes;
        if (token == "spikeBurst") return MeshShape::SpikeBurst;
        return MeshShape::Ring;
    }

    OccluderShape vfxcOccluderShape(const std::string& token){
        if (token == "box") return OccluderShape::Box;
        if (token == "sphere") return OccluderShape::Sphere;
        if (token == "cylinder") return OccluderShape::Cylinder;
        if (token == "wall") return OccluderShape::Wall;
        if (token == "floor") return OccluderShape::Floor;
        return OccluderShape::Capsule;
    }

    OverlayKind vfxcOverlayKind(const std::string& token){
        if (token == "speedLines") return OverlayKind::SpeedLines;
        if (token == "sunburst") return OverlayKind::Sunburst;
        if (token == "screentone") return OverlayKind::Screentone;
        if (token == "impactFrame") return OverlayKind::ImpactFrame;
        return OverlayKind::FocusLines;
    }

    MediaKey vfxcMediaKey(const std::string& token){
        if (token == "luma") return MediaKey::Luma;
        if (token == "chroma") return MediaKey::Chroma;
        return MediaKey::None;
    }

    // a whole-number field as a count, clamped to [lo, hi]
    uint32_t vfxcCount(const Layer& layer, const char* key, uint32_t lo, uint32_t hi){
        const float v = numberOf(layer, key);
        if (!(v >= (float)lo))
            return lo;
        if (v >= (float)hi)
            return hi;
        return (uint32_t)std::lround(v);
    }

    int32_t vfxcAsset(CompiledEffect& out, const std::string& path){
        if (path.empty())
            return -1;
        for (size_t i = 0; i < out.assets.size(); i++){
            if (out.assets[i] == path)
                return (int32_t)i;
        }
        out.assets.push_back(path);
        return (int32_t)(out.assets.size() - 1);
    }

    // the largest value a curve takes on [0, 1] (an empty curve reads 1, as the evaluator reads it)
    float vfxcCurveMax(const Curve& curve){
        if (curve.empty())
            return 1.0f;
        float lo = 0.0f;
        float hi = 0.0f;
        curve.valueRange(0.0f, 1.0f, lo, hi);
        return hi;
    }

    // ---------------------------------------------------------------- per kind

    void vfxcSurface(const Layer& layer, CompiledEffect& out, CompiledLayer& c, bool wrapped){
        SurfaceParams& p = c.surface.params;
        p.pattern = vfxcPattern(tokenOf(layer, "pattern"));
        p.gradientSource = vfxcGradientSource(tokenOf(layer, "gradientSource"));
        p.tiling = vector2Of(layer, "tiling");
        p.scroll = vector2Of(layer, "scroll");
        // VFX.LAB applySurf's floors: a contrast or softness of 0 would divide by zero in the shader
        p.contrast = std::max(0.2f, numberOf(layer, "contrast"));
        p.skew = numberOf(layer, "skew");
        p.distortion = numberOf(layer, "distortion");
        p.distortionTiling = vector2Of(layer, "distortionTiling");
        p.distortionScroll = vector2Of(layer, "distortionScroll");
        p.cutoff = numberOf(layer, "cutoff");
        p.fill = numberOf(layer, "fill");
        p.softness = std::max(0.003f, numberOf(layer, "softness"));
        p.edgeBoost = numberOf(layer, "edgeBoost");
        p.edgeWidth = numberOf(layer, "edgeWidth");
        p.core = numberOf(layer, "core");
        p.coreThreshold = numberOf(layer, "coreThreshold");
        p.bands = std::round(numberOf(layer, "bands"));
        p.additive = numberOf(layer, "additive");
        p.intensity = numberOf(layer, "intensity");
        p.softIntersection = numberOf(layer, "softIntersection");
        if (wrapped){
            // a shape closing on itself tiles a whole number of times around u, so the seam matches
            p.tiling.x = std::max(1.0f, std::round(p.tiling.x));
            p.distortionTiling.x = std::max(1.0f, std::round(p.distortionTiling.x));
        }
        if (p.pattern == PatternKind::Texture)
            c.surface.patternTextureIndex = vfxcAsset(out, tokenOf(layer, "patternTexture"));

        c.surface.rampRow = (int32_t)out.rampRows++;
        const Value* g = valueOf(layer, "gradient");
        if (const std::string* role = g ? std::get_if<std::string>(g) : nullptr){
            c.surface.roleIndex = out.findRole(*role);
            if (c.surface.roleIndex >= 0)
                c.surface.gradient = out.roles[(size_t)c.surface.roleIndex].gradient;
        }else if (const Gradient* inlineGradient = g ? std::get_if<Gradient>(g) : nullptr){
            c.surface.gradient = *inlineGradient;
        }
    }

    void vfxcRibbon(const Layer& layer, CompiledEffect& out, CompiledLayer& c){
        RibbonParams& p = c.ribbon.params;
        p.fullMode = tokenOf(layer, "mode") == "full";
        p.width = numberOf(layer, "width");
        p.travel = numberOf(layer, "travel");
        p.tailDelay = numberOf(layer, "tailDelay");
        p.tailErode = numberOf(layer, "tailErode");
        p.pathEase = easeFromToken(tokenOf(layer, "pathEase"));
        p.facing = vfxcRibbonFacing(tokenOf(layer, "facing"));
        p.edgePower = std::max(0.2f, numberOf(layer, "edgePower"));
        p.edgeBias = numberOf(layer, "edgeBias");
        p.segments = vfxcCount(layer, "segments", 1, 512);
        p.strands = vfxcCount(layer, "strands", 1, 24);
        p.strandVariation = numberOf(layer, "strandVariation");
        p.helixRadius = numberOf(layer, "helixRadius");
        p.helixTurns = numberOf(layer, "helixTurns");
        p.helixSpin = numberOf(layer, "helixSpin");
        p.jitterAmplitude = numberOf(layer, "jitterAmplitude");
        p.jitterFrequency = numberOf(layer, "jitterFrequency");
        p.jitterRate = numberOf(layer, "jitterRate");
        p.jitterPin = numberOf(layer, "jitterPin");
        c.ribbon.widthCurve = curveOf(layer, "widthCurve");
        c.ribbon.visibilityCurve = curveOf(layer, "visibilityCurve");
        c.ribbon.widthCurveMax = std::max(0.0f, vfxcCurveMax(c.ribbon.widthCurve));
        vfxcSurface(layer, out, c, false);

        RibbonStrip strip;
        if (buildRibbonStrip(p.strands, p.segments, strip)){
            out.maxRibbonVertices = std::max(out.maxRibbonVertices, strip.vertexCount());
            out.strips.push_back(std::move(strip));
            c.ribbon.stripIndex = (int32_t)(out.strips.size() - 1);
        }
    }

    void vfxcMesh(const Layer& layer, CompiledEffect& out, CompiledLayer& c){
        MeshParams& p = c.mesh.params;
        p.shape = vfxcMeshShape(tokenOf(layer, "shape"));
        p.size = vector3Of(layer, "size");
        p.innerRadius = numberOf(layer, "innerRadius");
        p.taper = numberOf(layer, "taper");
        p.spikeCount = vfxcCount(layer, "spikeCount", 3, 400);
        p.seed = vfxcCount(layer, "seed", 0, 16777215u);
        p.spin = numberOf(layer, "spin");
        p.twist = numberOf(layer, "twist");
        p.wobble = numberOf(layer, "wobble");
        p.wobbleTiling = numberOf(layer, "wobbleTiling");
        p.wobbleSpeed = numberOf(layer, "wobbleSpeed");
        p.fresnel = numberOf(layer, "fresnel");
        p.fresnelPower = numberOf(layer, "fresnelPower");
        p.fadeStart = numberOf(layer, "fadeStart");
        p.fadeEnd = numberOf(layer, "fadeEnd");
        c.mesh.sizeCurve = curveOf(layer, "sizeCurve");
        c.mesh.visibilityCurve = curveOf(layer, "visibilityCurve");
        vfxcSurface(layer, out, c, isWrappedShape(p.shape));

        MeshGeometry geometry;
        buildMeshShape(p.shape, p.innerRadius, p.taper, p.spikeCount, p.seed, c.idHash, geometry);
        out.geometries.push_back(std::move(geometry));
        c.mesh.geometryIndex = (int32_t)(out.geometries.size() - 1);
    }

    void vfxcScreen(const Layer& layer, CompiledEffect& out, CompiledLayer& c){
        ScreenParams& p = c.screen.params;
        p.flashColor = colorOf(layer, "flashColor");
        p.flashAmount = numberOf(layer, "flashAmount");
        p.flashBlend = tokenOf(layer, "flashBlend") == "alpha" ? FlashBlend::Alpha : FlashBlend::Add;
        p.shakeAmplitude = numberOf(layer, "shakeAmplitude");
        p.shakeFrequency = numberOf(layer, "shakeFrequency");
        p.shakeRadius = numberOf(layer, "shakeRadius");
        c.screen.flashCurve = curveOf(layer, "flashCurve");
        c.screen.shakeCurve = curveOf(layer, "shakeCurve");
        c.screen.shakePresetIndex = vfxcAsset(out, tokenOf(layer, "shakePreset"));
    }

    int32_t vfxcCard(CompiledEffect& out, int32_t& card){
        if (card < 0){
            MeshGeometry geometry;
            buildCard(geometry);
            out.geometries.push_back(std::move(geometry));
            card = (int32_t)(out.geometries.size() - 1);
        }
        return card;
    }

    void vfxcLettering(const Layer& layer, CompiledEffect& out, CompiledLayer& c, int32_t& card){
        LetteringParams& p = c.lettering.params;
        p.screenSpace = tokenOf(layer, "space") == "screen";
        p.faceCamera = tokenOf(layer, "facing") == "camera";
        p.scale = numberOf(layer, "scale");
        p.jitterAmount = numberOf(layer, "jitterAmount");
        p.jitterRate = numberOf(layer, "jitterRate");
        c.lettering.sizeCurve = curveOf(layer, "sizeCurve");
        c.lettering.visibilityCurve = curveOf(layer, "visibilityCurve");
        c.lettering.titleIndex = vfxcAsset(out, tokenOf(layer, "title"));
        c.lettering.animation = tokenOf(layer, "animation");
        c.lettering.geometryIndex = vfxcCard(out, card);
    }

    void vfxcOverlay(const Layer& layer, CompiledLayer& c){
        OverlayParams& p = c.overlay.params;
        p.kind = vfxcOverlayKind(tokenOf(layer, "kind"));
        p.color = colorOf(layer, "color");
        p.color2 = colorOf(layer, "color2");
        p.opacity = numberOf(layer, "opacity");
        p.density = numberOf(layer, "density");
        p.thickness = numberOf(layer, "thickness");
        p.innerRadius = numberOf(layer, "innerRadius");
        p.innerVariation = numberOf(layer, "innerVariation");
        p.skip = numberOf(layer, "skip");
        p.boilRate = numberOf(layer, "boilRate");
        p.scrollSpeed = numberOf(layer, "scrollSpeed");
        p.angle = numberOf(layer, "angle");
        p.dotSize = numberOf(layer, "dotSize");
        p.gradientRange = vector2Of(layer, "gradientRange");
        p.threshold = numberOf(layer, "threshold");
        p.invert = boolOf(layer, "invert");
        p.seed = vfxcCount(layer, "seed", 0, 16777215u);
        p.worldAnchor = tokenOf(layer, "anchor") == "world";
        c.overlay.visibilityCurve = curveOf(layer, "visibilityCurve");
    }

    void vfxcOccluder(const Layer& layer, CompiledEffect& out, CompiledLayer& c){
        OccluderParams& p = c.occluder.params;
        p.shape = vfxcOccluderShape(tokenOf(layer, "shape"));
        p.size = vector3Of(layer, "size");
        p.alwaysOn = boolOf(layer, "alwaysOn");
        c.occluder.sizeCurve = curveOf(layer, "sizeCurve");
        MeshGeometry geometry;
        buildOccluderShape(p.shape, geometry);
        out.geometries.push_back(std::move(geometry));
        c.occluder.geometryIndex = (int32_t)(out.geometries.size() - 1);
    }

    void vfxcMedia(const Layer& layer, CompiledEffect& out, CompiledLayer& c, int32_t& card){
        MediaParams& p = c.media.params;
        p.scale = numberOf(layer, "scale");
        p.faceCamera = tokenOf(layer, "facing") == "camera";
        p.opacity = numberOf(layer, "opacity");
        p.brightness = numberOf(layer, "brightness");
        p.additive = numberOf(layer, "additive");
        p.hidesEffectsBehindIt = boolOf(layer, "hidesEffectsBehindIt");
        p.key = vfxcMediaKey(tokenOf(layer, "key"));
        p.keyColor = colorOf(layer, "keyColor");
        p.keyThreshold = numberOf(layer, "keyThreshold");
        p.keySoftness = numberOf(layer, "keySoftness");
        p.keyInvert = boolOf(layer, "keyInvert");
        p.videoOffset = numberOf(layer, "videoOffset");
        p.videoRate = numberOf(layer, "videoRate");
        p.videoLoop = boolOf(layer, "videoLoop");
        c.media.sizeCurve = curveOf(layer, "sizeCurve");
        c.media.visibilityCurve = curveOf(layer, "visibilityCurve");
        c.media.sourceIndex = vfxcAsset(out, tokenOf(layer, "source"));
        c.media.geometryIndex = vfxcCard(out, card);
    }

    void vfxcParticles(const Layer& layer, CompiledEffect& out, CompiledLayer& c){
        c.particles.effectIndex = vfxcAsset(out, layer.effect);
        c.particles.inlineEmitter = layer.inlineEmitter;
        c.particles.overrides = layer.overrides;
        c.particles.pathIndex = out.findPath(tokenOf(layer, "path"));
        c.particles.colorRoleIndex = out.findRole(tokenOf(layer, "colorRole"));
    }

    void vfxcPlacement(const Layer& layer, const CompiledEffect& out, CompiledLayer& c){
        c.hasPlacement = layer.hasPlacement;
        const Placement& p = layer.placement;
        CompiledPlacement& cp = c.placement;
        cp.position = p.position;
        cp.rotation = vfxcEulerMatrix(p.rotation);
        cp.pathIndex = layer.hasPlacement ? out.findPath(p.path) : -1;
        cp.mode = cp.pathIndex < 0 ? PlacementMode::Fixed : placementMode(p);
        cp.at = p.at;
        cp.from = p.from;
        cp.to = p.to;
        cp.ease = easeFromToken(p.ease);
        cp.align = p.align;
        if (!layer.hasPlacement){
            cp.position = Vector3(0.0f, 0.0f, 0.0f);
            cp.rotation = Matrix4();
            cp.mode = PlacementMode::Fixed;
            cp.align = Align::None;
        }
    }

    void vfxcExposed(const VfxDocument& doc, CompiledEffect& out){
        for (const auto& entry : doc.exposed){
            const Exposed& e = entry.value;
            if (!e.unknownType.empty())
                continue;
            CompiledExposed ce;
            ce.name = entry.id;
            ce.type = e.type;
            ce.defaultFloat = e.defaultFloat;
            ce.min = e.min;
            ce.max = e.max;
            ce.defaultColor = e.defaultColor;
            ce.roleIndex = out.findRole(e.role);
            ce.hasDefaultGradient = e.hasDefaultGradient;
            ce.defaultGradient = e.defaultGradient;
            const uint32_t exposedIndex = (uint32_t)out.exposed.size();
            if (e.type != ExposedType::Gradient){
                for (const ExposedTarget& target : e.targets){
                    const int32_t layerIndex = out.findLayer(target.layer);
                    if (layerIndex < 0)
                        continue;
                    CompiledLayer& layer = out.layers[(size_t)layerIndex];
                    const FieldSlot slot = fieldSlotOf(layer.type, target.field);
                    // validate() reports a target that is missing or of the wrong kind; it binds nothing
                    if (slot == FieldSlot::None || fieldSlotIsColor(slot) != (e.type == ExposedType::Color))
                        continue;
                    const TargetMode mode = e.type == ExposedType::Color ? TargetMode::Set : target.mode;
                    ce.targets.push_back(ExposedBinding{(uint32_t)layerIndex, slot, mode});
                    layer.bindings.push_back(LayerBinding{exposedIndex, slot, mode});
                }
            }
            out.exposed.push_back(std::move(ce));
        }
    }

}

// ---------------------------------------------------------------- eases

EaseKind easeFromToken(std::string_view token){
    if (token == "in") return EaseKind::In;
    if (token == "out") return EaseKind::Out;
    if (token == "inOut") return EaseKind::InOut;
    if (token == "cubicIn") return EaseKind::CubicIn;
    if (token == "cubicOut") return EaseKind::CubicOut;
    if (token == "expoIn") return EaseKind::ExpoIn;
    if (token == "expoOut") return EaseKind::ExpoOut;
    if (token == "backOut") return EaseKind::BackOut;
    return EaseKind::Linear;
}

float applyEase(EaseKind ease, float t){
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    if (std::isnan(t))
        t = 0.0f;
    switch (ease){
        case EaseKind::Linear: return t;
        case EaseKind::In: return t * t;
        case EaseKind::Out: return 1.0f - (1.0f - t) * (1.0f - t);
        case EaseKind::InOut: return t < 0.5f ? 2.0f * t * t : 1.0f - (-2.0f * t + 2.0f) * (-2.0f * t + 2.0f) * 0.5f;
        case EaseKind::CubicIn: return t * t * t;
        case EaseKind::CubicOut: return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
        case EaseKind::ExpoIn: return t <= 0.0f ? 0.0f : std::pow(2.0f, 10.0f * t - 10.0f);
        case EaseKind::ExpoOut: return t >= 1.0f ? 1.0f : 1.0f - std::pow(2.0f, -10.0f * t);
        case EaseKind::BackOut: {
            const float c = 1.70158f;
            const float m = t - 1.0f;
            return 1.0f + (c + 1.0f) * m * m * m + c * m * m;
        }
    }
    return t;
}

// ---------------------------------------------------------------- paths

void buildPathTable(const spline::SplineData& source, CompiledPath& out){
    out.spline = source;
    out.closed = source.effectivelyClosed();
    out.length = spline::length(source);
    std::vector<spline::SplineFrame> frames;
    spline::sampleUniform(source, kPathSamples, frames);
    if (frames.size() != kPathSamples){
        // fewer than two knots: one default frame everywhere (validate() reports the path)
        const spline::SplineFrame first = frames.empty() ? spline::SplineFrame() : frames.front();
        frames.assign(kPathSamples, first);
    }
    out.positions.resize(kPathSamples);
    out.tangents.resize(kPathSamples);
    out.normals.resize(kPathSamples);
    for (uint32_t i = 0; i < kPathSamples; i++){
        out.positions[i] = frames[i].position;
        out.tangents[i] = vfxcNormalized(frames[i].forward, Vector3(0.0f, 1.0f, 0.0f));
    }
    // VFX.LAB PathData: world up (X when the path starts near vertical) made perpendicular to the
    // first tangent, then each normal is the previous one made perpendicular to the next tangent
    const Vector3& t0 = out.tangents[0];
    Vector3 n = std::fabs(t0.y) > 0.95f ? Vector3(1.0f, 0.0f, 0.0f) : Vector3(0.0f, 1.0f, 0.0f);
    for (uint32_t i = 0; i < kPathSamples; i++){
        const Vector3& t = out.tangents[i];
        const Vector3 projected = n - t * vfxcDot(n, t);
        // a tangent that turned onto the previous normal: keep any perpendicular
        n = vfxcNormalized(projected, vfxcNormalized(vfxcCross(t, Vector3(0.0f, 0.0f, 1.0f)), Vector3(1.0f, 0.0f, 0.0f)));
        out.normals[i] = n;
    }
    out.boundsMin = out.positions[0];
    out.boundsMax = out.positions[0];
    for (const Vector3& p : out.positions){
        out.boundsMin.makeFloor(p);
        out.boundsMax.makeCeil(p);
    }
}

void samplePath(const CompiledPath& path, float u, PathSample& out){
    if (path.positions.size() < 2){
        out = PathSample();
        return;
    }
    if (!std::isfinite(u))
        u = 0.0f;
    if (path.closed)
        u = u - std::floor(u);
    else
        u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    const uint32_t last = (uint32_t)path.positions.size() - 1;
    const float x = u * (float)last;
    uint32_t i = (uint32_t)x;
    if (i >= last)
        i = last - 1;
    const float f = x - (float)i;
    out.position = path.positions[i] + (path.positions[i + 1] - path.positions[i]) * f;
    const Vector3 t = path.tangents[i] + (path.tangents[i + 1] - path.tangents[i]) * f;
    const Vector3 n = path.normals[i] + (path.normals[i + 1] - path.normals[i]) * f;
    out.tangent = vfxcNormalized(t, path.tangents[i]);
    out.normal = vfxcNormalized(n, path.normals[i]);
    out.binormal = vfxcNormalized(vfxcCross(out.tangent, out.normal), Vector3(1.0f, 0.0f, 0.0f));
}

// ---------------------------------------------------------------- field slots

FieldSlot fieldSlotOf(LayerType type, std::string_view key){
    if (type == LayerType::Ribbon || type == LayerType::Mesh){
        if (key == "distortion") return FieldSlot::Distortion;
        if (key == "cutoff") return FieldSlot::Cutoff;
        if (key == "fill") return FieldSlot::Fill;
        if (key == "edgeBoost") return FieldSlot::EdgeBoost;
        if (key == "core") return FieldSlot::Core;
        if (key == "additive") return FieldSlot::Additive;
        if (key == "intensity") return FieldSlot::Intensity;
    }
    switch (type){
        case LayerType::Ribbon:
            if (key == "width") return FieldSlot::Width;
            if (key == "tailErode") return FieldSlot::TailErode;
            if (key == "helixRadius") return FieldSlot::HelixRadius;
            if (key == "helixSpin") return FieldSlot::HelixSpin;
            if (key == "jitterAmplitude") return FieldSlot::JitterAmplitude;
            break;
        case LayerType::Mesh:
            if (key == "size") return FieldSlot::Size;
            if (key == "spin") return FieldSlot::Spin;
            if (key == "twist") return FieldSlot::Twist;
            if (key == "wobble") return FieldSlot::Wobble;
            if (key == "fresnel") return FieldSlot::Fresnel;
            break;
        case LayerType::Screen:
            if (key == "flashColor") return FieldSlot::FlashColor;
            if (key == "flashAmount") return FieldSlot::FlashAmount;
            if (key == "shakeAmplitude") return FieldSlot::ShakeAmplitude;
            break;
        case LayerType::Lettering:
            if (key == "scale") return FieldSlot::Scale;
            if (key == "jitterAmount") return FieldSlot::JitterAmount;
            break;
        case LayerType::Overlay:
            if (key == "color") return FieldSlot::Color;
            if (key == "color2") return FieldSlot::Color2;
            if (key == "opacity") return FieldSlot::Opacity;
            break;
        case LayerType::Media:
            if (key == "scale") return FieldSlot::Scale;
            if (key == "opacity") return FieldSlot::Opacity;
            if (key == "brightness") return FieldSlot::Brightness;
            if (key == "additive") return FieldSlot::Additive;
            if (key == "keyColor") return FieldSlot::KeyColor;
            break;
        default:
            break;
    }
    return FieldSlot::None;
}

bool fieldSlotIsColor(FieldSlot slot){
    return slot == FieldSlot::FlashColor || slot == FieldSlot::Color || slot == FieldSlot::Color2 || slot == FieldSlot::KeyColor;
}

// ---------------------------------------------------------------- layer, effect

bool CompiledLayer::screenSpace() const{
    switch (type){
        case LayerType::Screen: return true;
        case LayerType::Overlay: return !overlay.params.worldAnchor;
        case LayerType::Lettering: return lettering.params.screenSpace;
        default: return false;
    }
}

void CompiledEffect::clear(){
    duration = 1.0f;
    loop = false;
    seed = 1;
    markers.clear();
    paths.clear();
    roles.clear();
    exposed.clear();
    layers.clear();
    geometries.clear();
    strips.clear();
    assets.clear();
    rampRows = 0;
    maxRibbonVertices = 0;
}

int32_t CompiledEffect::findLayer(std::string_view id) const{
    for (size_t i = 0; i < layers.size(); i++){
        if (layers[i].id == id) return (int32_t)i;
    }
    return -1;
}

int32_t CompiledEffect::findPath(std::string_view id) const{
    if (id.empty())
        return -1;
    for (size_t i = 0; i < paths.size(); i++){
        if (paths[i].id == id) return (int32_t)i;
    }
    return -1;
}

int32_t CompiledEffect::findRole(std::string_view name) const{
    if (name.empty())
        return -1;
    for (size_t i = 0; i < roles.size(); i++){
        if (roles[i].name == name) return (int32_t)i;
    }
    return -1;
}

int32_t CompiledEffect::findExposed(std::string_view name) const{
    for (size_t i = 0; i < exposed.size(); i++){
        if (exposed[i].name == name) return (int32_t)i;
    }
    return -1;
}

int32_t CompiledEffect::findMarker(std::string_view id) const{
    for (size_t i = 0; i < markers.size(); i++){
        if (markers[i].id == id) return (int32_t)i;
    }
    return -1;
}

bool compile(const VfxDocument& doc, CompiledEffect& out, std::vector<Issue>& issues){
    out.clear();
    const bool ok = validate(doc, issues);
    out.duration = doc.duration > 0.0f && std::isfinite(doc.duration) ? doc.duration : 1.0f;
    out.loop = doc.loop;
    out.seed = doc.seed;

    for (const auto& entry : doc.markers)
        out.markers.push_back(CompiledMarker{entry.id, entry.value.time, entry.value.sound});
    std::stable_sort(out.markers.begin(), out.markers.end(),
                     [](const CompiledMarker& a, const CompiledMarker& b){ return a.time < b.time; });

    out.paths.reserve(doc.paths.size());
    for (const auto& entry : doc.paths){
        out.paths.emplace_back();
        CompiledPath& path = out.paths.back();
        path.id = entry.id;
        buildPathTable(buildSpline(entry.value), path);
    }

    for (const auto& entry : doc.gradients)
        out.roles.push_back(CompiledRole{entry.id, entry.value});

    int32_t card = -1;
    for (const Layer* layer : orderedLayers(doc)){
        if (!layer->known())
            continue;
        out.layers.emplace_back();
        CompiledLayer& c = out.layers.back();
        c.id = layer->id;
        c.name = layer->name;
        c.type = layer->type;
        c.idHash = layerIdHash(layer->id);
        c.enabled = layer->enabled;
        c.start = resolveStart(doc, *layer);
        c.hasDuration = layer->hasDuration;
        const float duration = layerDuration(*layer);
        c.duration = duration > 0.0f && std::isfinite(duration) ? duration : layerDefaultDuration(layer->type);
        vfxcPlacement(*layer, out, c);
        switch (layer->type){
            case LayerType::Particles: vfxcParticles(*layer, out, c); break;
            case LayerType::Ribbon: vfxcRibbon(*layer, out, c); break;
            case LayerType::Mesh: vfxcMesh(*layer, out, c); break;
            case LayerType::Screen: vfxcScreen(*layer, out, c); break;
            case LayerType::Lettering: vfxcLettering(*layer, out, c, card); break;
            case LayerType::Overlay: vfxcOverlay(*layer, c); break;
            case LayerType::Occluder: vfxcOccluder(*layer, out, c); break;
            case LayerType::Media: vfxcMedia(*layer, out, c, card); break;
            case LayerType::Count: break;
        }
    }

    vfxcExposed(doc, out);
    return ok;
}

}  // namespace jasperengine::vfx
