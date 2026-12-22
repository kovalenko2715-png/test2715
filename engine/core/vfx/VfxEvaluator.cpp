// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The per-kind frame maths (RibbonFX.update, MeshFX.update, placeObj, ScreenFX, MangaFX, TextFX,
// OccluderFX, MediaFX) is ported from VFX.LAB js/engine.js, MIT, (c) 2026 Spellbound Labs
// (NOTICE.md, "Visual Effects"). Its random streams are replaced by VfxRandom.h's hashes.

#include "VfxEvaluator.h"

#include "VfxGeometry.h"
#include "VfxRandom.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace jasperengine;

namespace jasperengine::vfx {

namespace {

    constexpr float kVfxePi = 3.14159265358979323846f;
    constexpr float kVfxeTau = 6.28318530717958647692f;
    constexpr float kVfxeDegrees = kVfxePi / 180.0f;

    float vfxeClamp01(float v){
        return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
    }

    float vfxeLerp(float a, float b, float t){
        return a + (b - a) * t;
    }

    // an empty curve reads 1 (VFX.LAB evalCurve)
    float vfxeCurve(const Curve& curve, float t){
        return curve.empty() ? 1.0f : curve.evaluate(t);
    }

    Vector3 vfxeCross(const Vector3& a, const Vector3& b){
        return Vector3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
    }

    float vfxeDot(const Vector3& a, const Vector3& b){
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    float vfxeLength(const Vector3& v){
        return std::sqrt(vfxeDot(v, v));
    }

    Vector3 vfxeColumn(const Matrix4& m, unsigned int i){
        const Vector4 c = m.column(i);
        return Vector3(c.x, c.y, c.z);
    }

    // a rotation as its three columns (the images of +X, +Y, +Z)
    struct VfxeRotation {
        Vector3 x = Vector3(1.0f, 0.0f, 0.0f);
        Vector3 y = Vector3(0.0f, 1.0f, 0.0f);
        Vector3 z = Vector3(0.0f, 0.0f, 1.0f);
    };

    Vector3 vfxeRotate(const VfxeRotation& r, const Vector3& v){
        return r.x * v.x + r.y * v.y + r.z * v.z;
    }

    VfxeRotation vfxeCompose(const VfxeRotation& a, const VfxeRotation& b){
        VfxeRotation r;
        r.x = vfxeRotate(a, b.x);
        r.y = vfxeRotate(a, b.y);
        r.z = vfxeRotate(a, b.z);
        return r;
    }

    VfxeRotation vfxeFromMatrix(const Matrix4& m){
        VfxeRotation r;
        r.x = vfxeColumn(m, 0);
        r.y = vfxeColumn(m, 1);
        r.z = vfxeColumn(m, 2);
        return r;
    }

    VfxeRotation vfxeRotationY(float radians){
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        VfxeRotation r;
        r.x = Vector3(c, 0.0f, -s);
        r.z = Vector3(s, 0.0f, c);
        return r;
    }

    VfxeRotation vfxeRotationZ(float radians){
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        VfxeRotation r;
        r.x = Vector3(c, s, 0.0f);
        r.y = Vector3(-s, c, 0.0f);
        return r;
    }

    Matrix4 vfxeCompose(const Vector3& translation, const VfxeRotation& r, const Vector3& scale){
        Matrix4 m;
        m.setColumn(0, Vector4(r.x * scale.x, 0.0f));
        m.setColumn(1, Vector4(r.y * scale.y, 0.0f));
        m.setColumn(2, Vector4(r.z * scale.z, 0.0f));
        m.setColumn(3, Vector4(translation, 1.0f));
        return m;
    }

    // the transform's mean scale (the cube root of its volume change)
    float vfxeMeanScale(const Matrix4& m){
        return std::cbrt(std::fabs(vfxeDot(vfxeColumn(m, 0), vfxeCross(vfxeColumn(m, 1), vfxeColumn(m, 2)))));
    }

    float vfxeMaxAxisScale(const Matrix4& m){
        return std::max(vfxeLength(vfxeColumn(m, 0)), std::max(vfxeLength(vfxeColumn(m, 1)), vfxeLength(vfxeColumn(m, 2))));
    }

    void vfxeAddBox(VfxBounds& bounds, const Matrix4& m, const Vector3& lo, const Vector3& hi){
        for (int i = 0; i < 8; i++){
            const Vector3 corner((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z);
            bounds.add(m.transformAffine(corner));
        }
    }

    void vfxeAddCube(VfxBounds& bounds, const Vector3& centre, float halfExtent){
        const Vector3 h(halfExtent, halfExtent, halfExtent);
        bounds.add(centre - h);
        bounds.add(centre + h);
    }

    void vfxeInflate(VfxBounds& bounds, float by){
        if (bounds.empty)
            return;
        const Vector3 h(by, by, by);
        bounds.min -= h;
        bounds.max += h;
    }

    // ---------------------------------------------------------------- exposed parameters

    // every value an exposed parameter can write, copied from the layer before the bindings apply
    struct VfxeParams {
        SurfaceParams surface;
        RibbonParams ribbon;
        MeshParams mesh;
        ScreenParams screen;
        LetteringParams lettering;
        OverlayParams overlay;
        MediaParams media;
    };

    void vfxeWrite(float& field, TargetMode mode, float value){
        field = mode == TargetMode::Scale ? field * value : value;
    }

    void vfxeApplyFloat(VfxeParams& p, LayerType type, FieldSlot slot, TargetMode mode, float value){
        switch (slot){
            case FieldSlot::Distortion: vfxeWrite(p.surface.distortion, mode, value); break;
            case FieldSlot::Cutoff: vfxeWrite(p.surface.cutoff, mode, value); break;
            case FieldSlot::Fill: vfxeWrite(p.surface.fill, mode, value); break;
            case FieldSlot::EdgeBoost: vfxeWrite(p.surface.edgeBoost, mode, value); break;
            case FieldSlot::Core: vfxeWrite(p.surface.core, mode, value); break;
            case FieldSlot::Additive:
                vfxeWrite(type == LayerType::Media ? p.media.additive : p.surface.additive, mode, value);
                break;
            case FieldSlot::Intensity: vfxeWrite(p.surface.intensity, mode, value); break;
            case FieldSlot::Width: vfxeWrite(p.ribbon.width, mode, value); break;
            case FieldSlot::TailErode: vfxeWrite(p.ribbon.tailErode, mode, value); break;
            case FieldSlot::HelixRadius: vfxeWrite(p.ribbon.helixRadius, mode, value); break;
            case FieldSlot::HelixSpin: vfxeWrite(p.ribbon.helixSpin, mode, value); break;
            case FieldSlot::JitterAmplitude: vfxeWrite(p.ribbon.jitterAmplitude, mode, value); break;
            case FieldSlot::Size:
                vfxeWrite(p.mesh.size.x, mode, value);
                vfxeWrite(p.mesh.size.y, mode, value);
                vfxeWrite(p.mesh.size.z, mode, value);
                break;
            case FieldSlot::Spin: vfxeWrite(p.mesh.spin, mode, value); break;
            case FieldSlot::Twist: vfxeWrite(p.mesh.twist, mode, value); break;
            case FieldSlot::Wobble: vfxeWrite(p.mesh.wobble, mode, value); break;
            case FieldSlot::Fresnel: vfxeWrite(p.mesh.fresnel, mode, value); break;
            case FieldSlot::FlashAmount: vfxeWrite(p.screen.flashAmount, mode, value); break;
            case FieldSlot::ShakeAmplitude: vfxeWrite(p.screen.shakeAmplitude, mode, value); break;
            case FieldSlot::Scale:
                vfxeWrite(type == LayerType::Media ? p.media.scale : p.lettering.scale, mode, value);
                break;
            case FieldSlot::JitterAmount: vfxeWrite(p.lettering.jitterAmount, mode, value); break;
            case FieldSlot::Opacity:
                vfxeWrite(type == LayerType::Media ? p.media.opacity : p.overlay.opacity, mode, value);
                break;
            case FieldSlot::Brightness: vfxeWrite(p.media.brightness, mode, value); break;
            case FieldSlot::None:
            case FieldSlot::FlashColor:
            case FieldSlot::Color:
            case FieldSlot::Color2:
            case FieldSlot::KeyColor:
                break;
        }
    }

    void vfxeApplyColor(VfxeParams& p, FieldSlot slot, const Vector4& color){
        switch (slot){
            case FieldSlot::FlashColor: p.screen.flashColor = color; break;
            case FieldSlot::Color: p.overlay.color = color; break;
            case FieldSlot::Color2: p.overlay.color2 = color; break;
            case FieldSlot::KeyColor: p.media.keyColor = color; break;
            default: break;
        }
    }

    void vfxeParams(const CompiledEffect& compiled, const EvalContext& context, const CompiledLayer& layer, VfxeParams& p){
        p.surface = layer.surface.params;
        p.ribbon = layer.ribbon.params;
        p.mesh = layer.mesh.params;
        p.screen = layer.screen.params;
        p.lettering = layer.lettering.params;
        p.overlay = layer.overlay.params;
        p.media = layer.media.params;
        for (const LayerBinding& binding : layer.bindings){
            if (binding.exposedIndex >= compiled.exposed.size())
                continue;
            const CompiledExposed& exposed = compiled.exposed[binding.exposedIndex];
            const ExposedOverride* given =
                binding.exposedIndex < context.overrides.size() && context.overrides[binding.exposedIndex].set ? &context.overrides[binding.exposedIndex]
                                                                                                                 : nullptr;
            if (exposed.type == ExposedType::Color){
                vfxeApplyColor(p, binding.slot, given ? given->color : exposed.defaultColor);
            }else if (exposed.type == ExposedType::Float){
                float value = given ? given->value : exposed.defaultFloat;
                if (exposed.min <= exposed.max)
                    value = std::min(std::max(value, exposed.min), exposed.max);
                vfxeApplyFloat(p, layer.type, binding.slot, binding.mode, value);
            }
        }
    }

    // ---------------------------------------------------------------- placement

    struct VfxePlaced {
        Vector3 position;               // the effect's space (screen space for screen kinds)
        VfxeRotation rotation;          // the effect's space, before the instance transform
        bool faceCamera = false;
    };

    // VFX.LAB placeObj: the path point (pinned or travelled), Align, then the placement's Euler
    // rotation and `extra` (Spin, a roll)
    void vfxePlace(const CompiledEffect& compiled, const EvalContext& context, const CompiledLayer& layer, float u, bool faceCamera,
                   const VfxeRotation& extra, VfxePlaced& out){
        const CompiledPlacement& p = layer.placement;
        out.position = p.position;
        VfxeRotation base;
        if (p.mode != PlacementMode::Fixed){
            if (const CompiledPath* path = resolvePath(compiled, context, p.pathIndex)){
                // a Particles layer never travels (validate() refuses it): it sits at `from`
                const float along = p.mode == PlacementMode::Pinned ? p.at
                                    : layer.type == LayerType::Particles ? p.from
                                    : vfxeLerp(p.from, p.to, applyEase(p.ease, u));
                PathSample sample;
                samplePath(*path, along, sample);
                out.position += sample.position;
                if (p.align == Align::Path){
                    base.x = sample.normal;
                    base.y = sample.tangent;
                    base.z = vfxeCross(sample.normal, sample.tangent);
                }
            }
        }
        out.faceCamera = faceCamera || p.align == Align::Camera;
        out.rotation = vfxeCompose(vfxeCompose(base, vfxeFromMatrix(p.rotation)), extra);
    }

    // The layer's object-to-world matrix. A camera-facing layer takes the camera's turn in world
    // space (cards: +Z toward the camera; other shapes: +Y, VFX.LAB's QX90) and the instance's
    // position and mean scale; screen-space kinds take no instance transform (R25).
    Matrix4 vfxeWorld(const EvalContext& context, const VfxePlaced& placed, const Vector3& scale, bool card, bool screenSpace){
        if (screenSpace)
            return vfxeCompose(placed.position, placed.rotation, scale);
        if (placed.faceCamera){
            VfxeRotation camera;
            camera.x = context.cameraRight;
            if (card){
                camera.y = context.cameraUp;
                camera.z = -context.cameraForward;
            }else{
                camera.y = -context.cameraForward;
                camera.z = -context.cameraUp;
            }
            const float s = vfxeMeanScale(context.transform);
            return vfxeCompose(context.transform.transformAffine(placed.position), vfxeCompose(camera, placed.rotation), scale * s);
        }
        return context.transform * vfxeCompose(placed.position, placed.rotation, scale);
    }

    // ---------------------------------------------------------------- the surface

    void vfxeSurface(const CompiledEffect& compiled, const CompiledLayer& layer, const SurfaceParams& p, float time, float u, float lifeCoord,
                     float dissolve, bool wrapped, SurfaceUniforms& s){
        s.pattern = p.pattern;
        s.gradientSource = p.gradientSource;
        s.wrapped = wrapped;
        s.tiling = p.tiling;
        s.scrollOffset = Vector2(p.scroll.x * time, p.scroll.y * time);
        s.contrast = p.contrast;
        s.skew = p.skew;
        s.distortion = p.distortion;
        s.distortionTiling = p.distortionTiling;
        s.distortionScrollOffset = Vector2(p.distortionScroll.x * time, p.distortionScroll.y * time);
        s.cutoff = p.cutoff;
        s.fill = p.fill;
        s.softness = p.softness;
        s.edgeBoost = p.edgeBoost;
        s.edgeWidth = p.edgeWidth;
        s.core = p.core;
        s.coreThreshold = p.coreThreshold;
        s.bands = p.bands;
        s.additive = p.additive;
        s.intensity = p.intensity;
        s.softIntersection = p.softIntersection;
        s.rampRow = layer.surface.rampRow;
        s.rampV = compiled.rampRows > 0 && layer.surface.rampRow >= 0 ? ((float)layer.surface.rampRow + 0.5f) / (float)compiled.rampRows : 0.5f;
        s.time = time;
        s.u = u;
        s.lifeCoord = lifeCoord;
        s.dissolve = dissolve;
        // VFX.LAB stylize: the dissolve sweeps the threshold from the cutoff to past every value
        s.threshold = vfxeLerp(std::max(p.cutoff, p.softness + 0.002f), 1.0f + p.softness, vfxeClamp01(dissolve));
    }

    // ---------------------------------------------------------------- per kind

    struct VfxeLayerTime {
        float time = 0.0f;      // seconds since the layer started (wrapped clock)
        float u = 0.0f;         // unclamped
        float uc = 0.0f;        // clamped to [0, 1]
        bool inRange = false;
    };

    void vfxeRibbon(const CompiledEffect& compiled, const EvalContext& context, const CompiledLayer& layer, const VfxeParams& params,
                    const VfxeLayerTime& lt, LayerFrame& f){
        const RibbonParams& rp = params.ribbon;
        f.world = context.transform;
        const float visibility = vfxeClamp01(vfxeCurve(layer.ribbon.visibilityCurve, lt.uc));
        vfxeSurface(compiled, layer, params.surface, lt.time, lt.uc, 0.0f, 1.0f - visibility, false, f.surface);
        f.ribbonUniforms.edgePower = rp.edgePower;
        f.ribbonUniforms.edgeBias = rp.edgeBias;
        f.ribbonUniforms.tailErode = rp.tailErode;
        f.ribbonUniforms.visibility = visibility;
        f.ribbonUniforms.strands = rp.strands;

        LayerFrame::Ribbon& r = f.ribbon;
        const CompiledPlacement& placement = layer.placement;
        r.from = std::min(placement.from, placement.to);
        r.to = std::max(placement.from, placement.to);
        if (rp.fullMode){
            r.head = r.to;
            r.tail = r.from;
        }else{
            // RibbonFX.update: the head reaches the end after Travel of the life; the tail follows
            // from Tail Delay on (ease clamps, so it waits at `from`)
            const float travel = std::max(0.01f, rp.travel);
            r.head = vfxeLerp(r.from, r.to, applyEase(rp.pathEase, lt.uc / travel));
            r.tail = rp.tailDelay >= 1.0f ? r.from : vfxeLerp(r.from, r.to, applyEase(rp.pathEase, (lt.uc - rp.tailDelay) / travel));
        }
        r.hi = std::min(r.head, r.to);
        r.lo = std::max(r.tail, r.from);
        r.pathIndex = placement.pathIndex;
        r.offset = placement.position;
        r.width = rp.width;
        r.tailErode = rp.tailErode;
        r.visibility = visibility;
        r.strandVariation = rp.strandVariation;
        r.helixRadius = rp.helixRadius;
        r.helixTurns = rp.helixTurns;
        r.helixPhase = rp.helixSpin * lt.time;
        r.jitterAmplitude = rp.jitterAmplitude;
        r.jitterFrequency = rp.jitterFrequency;
        r.jitterStep = rp.jitterRate > 0.0f && lt.time > 0.0f ? (uint32_t)std::floor(lt.time * rp.jitterRate) : 0u;
        r.pin = rp.jitterPin;
        r.facing = rp.facing;
        const CompiledPath* path = resolvePath(compiled, context, r.pathIndex);
        r.drawable = f.live && path && layer.ribbon.stripIndex >= 0 && r.hi > r.lo + 1e-5f;
        if (!r.drawable)
            return;

        // the whole path's samples, pushed out by the helix and the jitter, in the effect's space;
        // then the half width in world space
        float reach = 0.0f;
        if (r.helixRadius > 0.0f)
            reach += r.helixRadius;
        if (r.jitterAmplitude > 0.0f)
            reach += 1.5f * r.jitterAmplitude * (1.0f + 0.25f * (float)(rp.strands - 1));
        const Vector3 grow(reach, reach, reach);
        vfxeAddBox(f.bounds, context.transform, path->boundsMin + r.offset - grow, path->boundsMax + r.offset + grow);
        const float strandWidest = std::max(1.0f, 1.0f - std::min(0.0f, r.strandVariation));
        vfxeInflate(f.bounds, 0.5f * std::fabs(r.width) * layer.ribbon.widthCurveMax * strandWidest * vfxeMeanScale(context.transform));
    }

    void vfxeMesh(const CompiledEffect& compiled, const EvalContext& context, const CompiledLayer& layer, const VfxeParams& params,
                  const VfxeLayerTime& lt, LayerFrame& f){
        const MeshParams& mp = params.mesh;
        const float visibility = vfxeClamp01(vfxeCurve(layer.mesh.visibilityCurve, lt.uc));
        const float sizeScale = std::max(1e-4f, vfxeCurve(layer.mesh.sizeCurve, lt.uc));
        VfxePlaced placed;
        vfxePlace(compiled, context, layer, lt.uc, false, vfxeRotationY(mp.spin * kVfxeDegrees * lt.time), placed);
        f.world = vfxeWorld(context, placed, mp.size * sizeScale, false, false);

        const bool wrapped = isWrappedShape(mp.shape);
        vfxeSurface(compiled, layer, params.surface, lt.time, lt.uc, lt.uc, 1.0f - visibility, wrapped, f.surface);
        MeshUniforms& m = f.mesh;
        m.twist = mp.twist;
        m.wobble = mp.wobble;
        m.wobbleTiling = mp.wobbleTiling;
        m.wobblePeriod = std::max(1.0f, std::round(mp.wobbleTiling));
        m.wobblePhase = mp.wobbleSpeed * lt.time;
        m.fresnel = mp.fresnel;
        m.fresnelPower = mp.fresnelPower;
        m.fadeStart = mp.fadeStart;
        m.fadeEnd = mp.fadeEnd;

        if (!f.live || layer.mesh.geometryIndex < 0)
            return;
        const MeshGeometry& geometry = compiled.geometries[(size_t)layer.mesh.geometryIndex];
        // the vertex stage moves vertices along their normal (wobble), then turns them about +Y (twist)
        const float wobble = std::fabs(mp.wobble);
        Vector3 lo = geometry.boundsMin - Vector3(wobble, wobble, wobble);
        Vector3 hi = geometry.boundsMax + Vector3(wobble, wobble, wobble);
        if (mp.twist != 0.0f){
            const float rx = std::max(std::fabs(lo.x), std::fabs(hi.x));
            const float rz = std::max(std::fabs(lo.z), std::fabs(hi.z));
            const float radius = std::sqrt(rx * rx + rz * rz);
            lo.x = -radius;
            lo.z = -radius;
            hi.x = radius;
            hi.z = radius;
        }
        if (placed.faceCamera){
            // turned with the camera: a sphere around the pivot holds every turn
            const float radius = std::max(vfxeLength(lo), vfxeLength(hi));
            vfxeAddCube(f.bounds, vfxeColumn(f.world, 3), radius * vfxeMaxAxisScale(f.world));
        }else{
            vfxeAddBox(f.bounds, f.world, lo, hi);
        }
    }

    void vfxeScreen(const CompiledLayer& layer, const VfxeParams& params, const VfxeLayerTime& lt, LayerFrame& f){
        const ScreenParams& sp = params.screen;
        FlashRequest& flash = f.flash;
        flash.color = Vector3(sp.flashColor.x, sp.flashColor.y, sp.flashColor.z);
        flash.amount = sp.flashAmount * vfxeClamp01(vfxeCurve(layer.screen.flashCurve, lt.uc));
        flash.blend = sp.flashBlend;
        flash.active = f.live && flash.amount > 0.0f;

        ShakeRequest& shake = f.shake;
        shake.amplitude = sp.shakeAmplitude;
        shake.frequency = sp.shakeFrequency;
        shake.radius = sp.shakeRadius;
        shake.envelope = vfxeClamp01(vfxeCurve(layer.screen.shakeCurve, lt.uc));
        shake.duration = layer.duration;
        shake.layerTime = lt.time;
        shake.presetIndex = layer.screen.shakePresetIndex;
        shake.active = f.live && (shake.amplitude > 0.0f || shake.presetIndex >= 0);
        if (shake.active){
            // ScreenFX: two incommensurate sines per axis
            const float a = shake.amplitude * shake.envelope;
            const float t = lt.time;
            const float fr = shake.frequency;
            shake.previewOffset = Vector2(a * (std::sin(t * fr * kVfxeTau) * 0.6f + std::sin(t * fr * 15.7f + 1.3f) * 0.4f),
                                          a * (std::cos(t * fr * 5.1f + 0.7f) * 0.6f + std::sin(t * fr * 13.1f + 2.1f) * 0.4f));
        }
    }

    void vfxeLettering(const CompiledEffect& compiled, const EvalContext& context, const CompiledLayer& layer, const VfxeParams& params,
                       const VfxeLayerTime& lt, LayerFrame& f){
        const LetteringParams& lp = params.lettering;
        LetteringFrame& out = f.lettering;
        out.screenSpace = lp.screenSpace;
        out.animationTime = lt.time;
        out.opacity = vfxeClamp01(vfxeCurve(layer.lettering.visibilityCurve, lt.uc));
        float scale = std::max(1e-4f, vfxeCurve(layer.lettering.sizeCurve, lt.uc)) * lp.scale;

        // TextFX: a stepped shake, held between steps: offsets along the view's right and up, a
        // roll and a scale step, re-rolled floor(time x rate) times
        float offRight = 0.0f;
        float offUp = 0.0f;
        float roll = 0.0f;
        if (lp.jitterAmount > 0.0f){
            const float rate = std::max(1.0f, lp.jitterRate);
            out.jitterStep = lt.time > 0.0f ? (uint32_t)std::floor(lt.time * rate) : 0u;
            const uint32_t seed = context.seed;
            offRight = (hashFloat(seed, layer.idHash, out.jitterStep, 0) - 0.5f) * lp.jitterAmount * lp.scale * 1.4f;
            offUp = (hashFloat(seed, layer.idHash, out.jitterStep, 1) - 0.5f) * lp.jitterAmount * lp.scale * 1.4f;
            roll = (hashFloat(seed, layer.idHash, out.jitterStep, 2) - 0.5f) * lp.jitterAmount * 1.6f;
            scale *= 1.0f + (hashFloat(seed, layer.idHash, out.jitterStep, 3) - 0.5f) * lp.jitterAmount * 0.8f;
        }
        out.scale = scale;
        const Vector3 cardScale(scale, scale, 1.0f);
        if (lp.screenSpace){
            VfxePlaced placed;
            placed.position = Vector3(offRight, offUp, 0.0f);
            placed.rotation = vfxeRotationZ(roll);
            f.world = vfxeWorld(context, placed, cardScale, true, true);
            return;
        }
        VfxePlaced placed;
        vfxePlace(compiled, context, layer, lt.uc, lp.faceCamera, vfxeRotationZ(roll), placed);
        f.world = vfxeWorld(context, placed, cardScale, true, false);
        const Vector3 shift = context.cameraRight * offRight + context.cameraUp * offUp;
        f.world.setColumn(3, Vector4(vfxeColumn(f.world, 3) + shift, 1.0f));
        if (f.live){
            // a title is at most four times as wide as it is tall
            vfxeAddCube(f.bounds, vfxeColumn(f.world, 3), 2.0f * std::max(vfxeLength(vfxeColumn(f.world, 0)), vfxeLength(vfxeColumn(f.world, 1))));
        }
    }

    void vfxeOverlay(const CompiledEffect& compiled, const EvalContext& context, const CompiledLayer& layer, const VfxeParams& params,
                     const VfxeLayerTime& lt, LayerFrame& f){
        const OverlayParams& op = params.overlay;
        OverlayUniforms& o = f.overlay;
        o.kind = op.kind;
        o.color = op.color;
        o.color2 = op.color2;
        o.opacity = f.live ? vfxeClamp01(vfxeCurve(layer.overlay.visibilityCurve, lt.uc)) * op.opacity : 0.0f;
        o.aspect = context.viewportAspect;
        o.density = op.density;
        o.thickness = op.thickness;
        o.innerRadius = op.innerRadius;
        o.innerVariation = op.innerVariation;
        o.skip = op.skip;
        // MangaFX: the lines re-roll Boil Rate times a second ("boiling"); a sunburst does not
        const bool boils = op.kind == OverlayKind::FocusLines || op.kind == OverlayKind::SpeedLines;
        const uint32_t boilStep = boils && op.boilRate > 0.0f && lt.time > 0.0f ? (uint32_t)std::floor(lt.time * op.boilRate) : 0u;
        o.lineSeed = hashBits(context.seed, layer.idHash, boilStep, op.seed);
        o.scrollOffset = op.scrollSpeed * lt.time;
        o.angle = op.angle * kVfxeDegrees;
        o.dotSize = op.dotSize;
        o.gradientRange = op.gradientRange;
        o.threshold = op.threshold;
        o.invert = op.invert;
        o.time = lt.time;
        o.centre = Vector2(0.5f, 0.5f);
        o.centreOnScreen = true;
        if (op.worldAnchor){
            VfxePlaced placed;
            vfxePlace(compiled, context, layer, lt.uc, false, VfxeRotation(), placed);
            const Vector3 world = context.transform.transformAffine(placed.position);
            f.world = vfxeCompose(world, VfxeRotation(), Vector3(1.0f, 1.0f, 1.0f));
            const Vector4 clip = context.viewProjection * Vector4(world, 1.0f);
            if (clip.w > 1e-6f){
                o.centre = Vector2(clip.x / clip.w * 0.5f + 0.5f, clip.y / clip.w * 0.5f + 0.5f);
            }else{
                o.centreOnScreen = false;
            }
        }
        if (o.opacity <= 0.0f)
            f.live = false;
    }

    void vfxeOccluder(const CompiledEffect& compiled, const EvalContext& context, const CompiledLayer& layer, const VfxeLayerTime& lt,
                      LayerFrame& f){
        const OccluderParams& p = layer.occluder.params;
        // Always On holds the first and last pose outside the bar (u clamped)
        f.live = layer.enabled && (p.alwaysOn || lt.inRange);
        f.occluder.sizeScale = std::max(1e-4f, vfxeCurve(layer.occluder.sizeCurve, lt.uc));
        VfxePlaced placed;
        vfxePlace(compiled, context, layer, lt.uc, false, VfxeRotation(), placed);
        f.world = vfxeWorld(context, placed, p.size * f.occluder.sizeScale, false, false);
        if (f.live && layer.occluder.geometryIndex >= 0){
            const MeshGeometry& geometry = compiled.geometries[(size_t)layer.occluder.geometryIndex];
            if (placed.faceCamera){
                const float radius = std::max(vfxeLength(geometry.boundsMin), vfxeLength(geometry.boundsMax));
                vfxeAddCube(f.bounds, vfxeColumn(f.world, 3), radius * vfxeMaxAxisScale(f.world));
            }else{
                vfxeAddBox(f.bounds, f.world, geometry.boundsMin, geometry.boundsMax);
            }
        }
    }

    void vfxeMedia(const CompiledEffect& compiled, const EvalContext& context, const CompiledLayer& layer, const VfxeParams& params,
                   const VfxeLayerTime& lt, LayerFrame& f){
        const MediaParams& mp = params.media;
        MediaFrame& m = f.media;
        m.opacity = mp.opacity * vfxeClamp01(vfxeCurve(layer.media.visibilityCurve, lt.uc));
        m.brightness = mp.brightness;
        m.additive = mp.additive;
        m.scale = std::max(1e-4f, vfxeCurve(layer.media.sizeCurve, lt.uc)) * mp.scale;
        m.hidesEffectsBehindIt = mp.hidesEffectsBehindIt;
        m.key = mp.key;
        m.keyColor = mp.keyColor;
        m.keyThreshold = mp.keyThreshold;
        m.keySoftness = mp.keySoftness;
        m.keyInvert = mp.keyInvert;
        m.videoTime = mp.videoOffset + mp.videoRate * lt.time;
        m.videoLoop = mp.videoLoop;
        VfxePlaced placed;
        vfxePlace(compiled, context, layer, lt.uc, mp.faceCamera, VfxeRotation(), placed);
        f.world = vfxeWorld(context, placed, Vector3(m.scale, m.scale, 1.0f), true, false);
        if (f.live){
            // the card's width is the source's aspect times its height: at most four
            vfxeAddCube(f.bounds, vfxeColumn(f.world, 3), 2.0f * std::max(vfxeLength(vfxeColumn(f.world, 0)), vfxeLength(vfxeColumn(f.world, 1))));
        }
    }

    void vfxeParticles(const CompiledEffect& compiled, const EvalContext& context, const CompiledLayer& layer, const VfxeLayerTime& lt,
                       LayerFrame& f){
        ParticlesFrame& p = f.particles;
        // R4: a Looping emitter runs on the unwrapped clock
        p.emitterTime = context.time - layer.start;
        p.emitterTimeWrapped = lt.time;
        p.stopTime = layer.hasDuration ? layer.duration : -1.0f;
        p.pathIndex = layer.particles.pathIndex;
        p.colorRoleIndex = layer.particles.colorRoleIndex;
        // live from its start; when it ends is its emitter's business (its last particle's death)
        f.live = layer.enabled && p.emitterTime >= 0.0f;
        VfxePlaced placed;
        vfxePlace(compiled, context, layer, 0.0f, false, VfxeRotation(), placed);
        f.world = vfxeWorld(context, placed, Vector3(1.0f, 1.0f, 1.0f), false, false);
        if (!f.live)
            return;
        f.bounds.add(vfxeColumn(f.world, 3));
        if (const CompiledPath* path = resolvePath(compiled, context, p.pathIndex))
            vfxeAddBox(f.bounds, f.world, path->boundsMin, path->boundsMax);
    }

    // ---------------------------------------------------------------- the frame hash

    struct VfxeHasher {
        uint64_t value = 1469598103934665603ull;

        void addBytes(const void* data, size_t n){
            const unsigned char* p = (const unsigned char*)data;
            for (size_t k = 0; k < n; k++){
                value ^= (uint64_t)p[k];
                value *= 1099511628211ull;
            }
        }
        void f(float v){
            uint32_t bits = 0;
            std::memcpy(&bits, &v, sizeof(bits));
            addBytes(&bits, sizeof(bits));
        }
        void u32(uint32_t v){ addBytes(&v, sizeof(v)); }
        void i32(int32_t v){ addBytes(&v, sizeof(v)); }
        void flag(bool v){ u32(v ? 1u : 0u); }
        void v2(const Vector2& v){ f(v.x); f(v.y); }
        void v3(const Vector3& v){ f(v.x); f(v.y); f(v.z); }
        void v4(const Vector4& v){ f(v.x); f(v.y); f(v.z); f(v.w); }
        void matrix(const Matrix4& m){
            const float* values = m;
            for (int k = 0; k < 16; k++)
                f(values[k]);
        }
        void box(const VfxBounds& bounds){
            flag(bounds.empty);
            if (!bounds.empty){
                v3(bounds.min);
                v3(bounds.max);
            }
        }
    };

    void vfxeHashLayer(VfxeHasher& h, const LayerFrame& l){
        h.u32((uint32_t)l.type);
        h.flag(l.live);
        h.f(l.u);
        h.f(l.time);
        h.matrix(l.world);
        h.box(l.bounds);

        const SurfaceUniforms& s = l.surface;
        h.u32((uint32_t)s.pattern); h.u32((uint32_t)s.gradientSource); h.flag(s.wrapped);
        h.v2(s.tiling); h.v2(s.scrollOffset); h.f(s.contrast); h.f(s.skew); h.f(s.distortion);
        h.v2(s.distortionTiling); h.v2(s.distortionScrollOffset); h.f(s.cutoff); h.f(s.fill); h.f(s.softness);
        h.f(s.edgeBoost); h.f(s.edgeWidth); h.f(s.core); h.f(s.coreThreshold); h.f(s.bands); h.f(s.additive);
        h.f(s.intensity); h.f(s.softIntersection); h.i32(s.rampRow); h.f(s.rampV); h.f(s.time); h.f(s.u);
        h.f(s.lifeCoord); h.f(s.dissolve); h.f(s.threshold);

        const MeshUniforms& mu = l.mesh;
        h.f(mu.twist); h.f(mu.wobble); h.f(mu.wobbleTiling); h.f(mu.wobblePeriod); h.f(mu.wobblePhase);
        h.f(mu.fresnel); h.f(mu.fresnelPower); h.f(mu.fadeStart); h.f(mu.fadeEnd);

        const RibbonUniforms& ru = l.ribbonUniforms;
        h.f(ru.edgePower); h.f(ru.edgeBias); h.f(ru.tailErode); h.f(ru.visibility); h.u32(ru.strands);

        const LayerFrame::Ribbon& r = l.ribbon;
        h.flag(r.drawable); h.i32(r.pathIndex); h.f(r.head); h.f(r.tail); h.f(r.from); h.f(r.to); h.f(r.hi); h.f(r.lo);
        h.v3(r.offset); h.f(r.width); h.f(r.tailErode); h.f(r.visibility); h.f(r.strandVariation); h.f(r.helixRadius);
        h.f(r.helixTurns); h.f(r.helixPhase); h.f(r.jitterAmplitude); h.f(r.jitterFrequency); h.u32(r.jitterStep);
        h.f(r.pin); h.u32((uint32_t)r.facing);

        h.flag(l.flash.active); h.v3(l.flash.color); h.f(l.flash.amount); h.u32((uint32_t)l.flash.blend);

        const ShakeRequest& sh = l.shake;
        h.flag(sh.active); h.f(sh.amplitude); h.f(sh.frequency); h.f(sh.radius); h.f(sh.envelope); h.f(sh.duration);
        h.f(sh.layerTime); h.i32(sh.presetIndex); h.v2(sh.previewOffset);

        const OverlayUniforms& o = l.overlay;
        h.u32((uint32_t)o.kind); h.v4(o.color); h.v4(o.color2); h.f(o.opacity); h.v2(o.centre); h.flag(o.centreOnScreen);
        h.f(o.aspect); h.f(o.density); h.f(o.thickness); h.f(o.innerRadius); h.f(o.innerVariation); h.f(o.skip);
        h.u32(o.lineSeed); h.f(o.scrollOffset); h.f(o.angle); h.f(o.dotSize); h.v2(o.gradientRange); h.f(o.threshold);
        h.flag(o.invert); h.f(o.time);

        const LetteringFrame& le = l.lettering;
        h.flag(le.screenSpace); h.f(le.animationTime); h.f(le.scale); h.f(le.opacity); h.u32(le.jitterStep);

        h.f(l.occluder.sizeScale);

        const MediaFrame& me = l.media;
        h.f(me.opacity); h.f(me.brightness); h.f(me.additive); h.f(me.scale); h.flag(me.hidesEffectsBehindIt);
        h.u32((uint32_t)me.key); h.v4(me.keyColor); h.f(me.keyThreshold); h.f(me.keySoftness); h.flag(me.keyInvert);
        h.f(me.videoTime); h.flag(me.videoLoop);

        const ParticlesFrame& pa = l.particles;
        h.f(pa.emitterTime); h.f(pa.emitterTimeWrapped); h.f(pa.stopTime); h.i32(pa.pathIndex); h.i32(pa.colorRoleIndex);
    }

}

// ---------------------------------------------------------------- bounds

void VfxBounds::add(const Vector3& point){
    if (empty){
        min = point;
        max = point;
        empty = false;
        return;
    }
    min.makeFloor(point);
    max.makeCeil(point);
}

void VfxBounds::add(const VfxBounds& other){
    if (other.empty)
        return;
    add(other.min);
    add(other.max);
}

bool VfxBounds::contains(const Vector3& point, float epsilon) const{
    if (empty)
        return false;
    return point.x >= min.x - epsilon && point.y >= min.y - epsilon && point.z >= min.z - epsilon && point.x <= max.x + epsilon &&
           point.y <= max.y + epsilon && point.z <= max.z + epsilon;
}

// ---------------------------------------------------------------- evaluate

const CompiledPath* resolvePath(const CompiledEffect& compiled, const EvalContext& context, int32_t pathIndex){
    if (pathIndex < 0 || (size_t)pathIndex >= compiled.paths.size())
        return nullptr;
    if ((size_t)pathIndex < context.paths.size() && context.paths[(size_t)pathIndex])
        return context.paths[(size_t)pathIndex];
    return &compiled.paths[(size_t)pathIndex];
}

void prepareFrameState(const CompiledEffect& compiled, FrameState& out){
    if (out.layers.size() != compiled.layers.size())
        out.layers.assign(compiled.layers.size(), LayerFrame());
}

void evaluate(const CompiledEffect& compiled, const EvalContext& context, FrameState& out){
    prepareFrameState(compiled, out);
    const float duration = compiled.duration > 0.0f ? compiled.duration : 1.0f;
    float t = std::isfinite(context.time) ? context.time : 0.0f;
    out.time = t;
    if (context.loop < 0 ? compiled.loop : context.loop != 0){
        // R4: every kind but a Looping emitter reads the clip time
        t = std::fmod(t, duration);
        if (t < 0.0f)
            t += duration;
    }
    out.wrappedTime = t;
    out.totals = FrameTotals();
    FrameTotals& totals = out.totals;

    VfxeParams params;
    for (size_t i = 0; i < compiled.layers.size(); i++){
        const CompiledLayer& layer = compiled.layers[i];
        LayerFrame& f = out.layers[i];
        // a frame never reads what an earlier evaluation left (AC5)
        f = LayerFrame();
        f.type = layer.type;

        VfxeLayerTime lt;
        lt.time = t - layer.start;
        lt.u = lt.time / std::max(1e-4f, layer.duration);
        lt.inRange = lt.u >= 0.0f && lt.u <= 1.0f;
        lt.uc = vfxeClamp01(lt.u);
        f.time = lt.time;
        f.u = lt.uc;
        f.live = layer.enabled && lt.inRange;
        f.world = context.transform;

        vfxeParams(compiled, context, layer, params);
        switch (layer.type){
            case LayerType::Ribbon: vfxeRibbon(compiled, context, layer, params, lt, f); break;
            case LayerType::Mesh: vfxeMesh(compiled, context, layer, params, lt, f); break;
            case LayerType::Screen: vfxeScreen(layer, params, lt, f); break;
            case LayerType::Lettering: vfxeLettering(compiled, context, layer, params, lt, f); break;
            case LayerType::Overlay: vfxeOverlay(compiled, context, layer, params, lt, f); break;
            case LayerType::Occluder: vfxeOccluder(compiled, context, layer, lt, f); break;
            case LayerType::Media: vfxeMedia(compiled, context, layer, params, lt, f); break;
            case LayerType::Particles: vfxeParticles(compiled, context, layer, lt, f); break;
            case LayerType::Count: f.live = false; break;
        }
        if (!f.live){
            f.bounds = VfxBounds();
            continue;
        }

        totals.liveLayers++;
        totals.bounds.add(f.bounds);
        if (layer.type == LayerType::Screen && f.flash.active){
            totals.anyFlash = true;
            if (totals.flashLayer < 0 || f.flash.amount > totals.flashAmount){
                totals.flashLayer = (int32_t)i;
                totals.flashAmount = f.flash.amount;
            }
        }else if (layer.type == LayerType::Overlay){
            totals.anyOverlay = true;
            switch (f.overlay.kind){
                case OverlayKind::FocusLines:
                case OverlayKind::SpeedLines:
                case OverlayKind::Sunburst:
                    totals.lineOverlays++;
                    break;
                case OverlayKind::Screentone:
                    totals.screentones++;
                    break;
                case OverlayKind::ImpactFrame:
                    totals.impactFrames++;
                    totals.anyImpactFrame = true;
                    break;
            }
        }
    }
}

uint64_t frameStateHash(const FrameState& frame){
    VfxeHasher h;
    h.f(frame.time);
    h.f(frame.wrappedTime);
    h.u32((uint32_t)frame.layers.size());
    for (const LayerFrame& layer : frame.layers)
        vfxeHashLayer(h, layer);
    const FrameTotals& t = frame.totals;
    h.u32(t.liveLayers); h.flag(t.anyFlash); h.flag(t.anyOverlay); h.flag(t.anyImpactFrame); h.i32(t.flashLayer); h.f(t.flashAmount);
    h.u32(t.lineOverlays); h.u32(t.screentones); h.u32(t.impactFrames);
    h.box(t.bounds);
    return h.value;
}

VfxBounds boundsOverRun(const CompiledEffect& compiled, uint32_t samples, const EvalContext* base){
    EvalContext context;
    if (base){
        context = *base;
    }else{
        context.seed = compiled.seed;
    }
    const uint32_t n = std::max(2u, samples);
    FrameState frame;
    prepareFrameState(compiled, frame);
    VfxBounds bounds;
    for (uint32_t i = 0; i < n; i++){
        context.time = compiled.duration * (float)i / (float)(n - 1);
        evaluate(compiled, context, frame);
        bounds.add(frame.totals.bounds);
    }
    return bounds;
}

size_t markersCrossed(const CompiledEffect& compiled, float t0, float t1, bool loop, std::span<uint32_t> out){
    if (!(t1 > t0) || compiled.markers.empty() || out.empty())
        return 0;
    size_t n = 0;
    if (!loop || !(compiled.duration > 0.0f)){
        for (size_t i = 0; i < compiled.markers.size() && n < out.size(); i++){
            const float m = compiled.markers[i].time;
            if (m >= t0 && m < t1)
                out[n++] = (uint32_t)i;
        }
        return n;
    }
    const double d = compiled.duration;
    const double first = std::floor((double)t0 / d);
    const double last = std::floor((double)t1 / d);
    for (double k = first; k <= last && n < out.size(); k += 1.0){
        for (size_t i = 0; i < compiled.markers.size() && n < out.size(); i++){
            const double m = k * d + (double)compiled.markers[i].time;
            if (m >= (double)t0 && m < (double)t1)
                out[n++] = (uint32_t)i;
        }
    }
    return n;
}

}  // namespace jasperengine::vfx
