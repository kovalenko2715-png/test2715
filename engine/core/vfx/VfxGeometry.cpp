// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The shapes (surfGeo, spikesGeo, primGeometry, occGeo) and the ribbon's per-vertex maths (R_VS)
// are ported from VFX.LAB js/engine.js, MIT, (c) 2026 Spellbound Labs (NOTICE.md, "Visual
// Effects"). The spikes and the jitter read hashed values (VfxRandom.h) instead of its streams.

#include "VfxGeometry.h"

#include "VfxCompiled.h"
#include "VfxDocumentOps.h"
#include "VfxEvaluator.h"
#include "VfxRandom.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

using namespace jasperengine;

namespace jasperengine::vfx {

namespace {

    constexpr float kVfxgPi = 3.14159265358979323846f;
    constexpr float kVfxgTau = 6.28318530717958647692f;

    Vector3 vfxgCross(const Vector3& a, const Vector3& b){
        return Vector3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
    }

    float vfxgDot(const Vector3& a, const Vector3& b){
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    Vector3 vfxgNormalized(const Vector3& v, const Vector3& fallback){
        const float len = std::sqrt(vfxgDot(v, v));
        if (!(len > 1e-8f))
            return fallback;
        return v * (1.0f / len);
    }

    float vfxgLerp(float a, float b, float t){
        return a + (b - a) * t;
    }

    void vfxgFinish(MeshGeometry& out){
        if (out.vertices.empty()){
            out.boundsMin = Vector3(0.0f, 0.0f, 0.0f);
            out.boundsMax = Vector3(0.0f, 0.0f, 0.0f);
            return;
        }
        out.boundsMin = out.vertices[0].position;
        out.boundsMax = out.vertices[0].position;
        for (const MeshVertex& v : out.vertices){
            out.boundsMin.makeFloor(v.position);
            out.boundsMax.makeCeil(v.position);
        }
    }

    // VFX.LAB surfGeo: a (su + 1) x (sv + 1) grid of F(u, v), normals from central differences
    template<class F>
    void vfxgSurface(MeshGeometry& out, uint32_t su, uint32_t sv, const F& fn){
        const float e = 1e-3f;
        out.vertices.reserve((size_t)(su + 1) * (sv + 1));
        out.indices.reserve((size_t)su * sv * 6);
        for (uint32_t j = 0; j <= sv; j++){
            for (uint32_t i = 0; i <= su; i++){
                const float u = (float)i / (float)su;
                const float v = (float)j / (float)sv;
                const float v0 = std::max(0.0f, v - e);
                const float v1 = std::min(1.0f, v + e);
                const Vector3 p = fn(u, v);
                const Vector3 du = fn(u + e, v) - fn(u - e, v);
                const Vector3 dv = fn(u, v1) - fn(u, v0);
                Vector3 n = vfxgCross(du, dv);
                if (vfxgDot(n, n) < 1e-14f)
                    n = p;
                MeshVertex vertex;
                vertex.position = p;
                vertex.normal = vfxgNormalized(n, Vector3(0.0f, 1.0f, 0.0f));
                vertex.uv = Vector2(u, v);
                out.vertices.push_back(vertex);
            }
        }
        for (uint32_t j = 0; j < sv; j++){
            for (uint32_t i = 0; i < su; i++){
                const uint32_t k = j * (su + 1) + i;
                const uint16_t a = (uint16_t)k;
                const uint16_t b = (uint16_t)(k + 1);
                const uint16_t c = (uint16_t)(k + su + 1);
                const uint16_t d = (uint16_t)(k + su + 2);
                out.indices.insert(out.indices.end(), {a, b, c, b, d, c});
            }
        }
    }

    // VFX.LAB spikesGeo: two crossed triangles per spike, base at `inner`, tip out to 1
    void vfxgSpikes(MeshGeometry& out, uint32_t count, float inner, uint32_t seed, uint32_t layerHash, bool flat){
        out.vertices.reserve((size_t)count * 6);
        out.indices.reserve((size_t)count * 6);
        for (uint32_t k = 0; k < count; k++){
            Vector3 d;
            if (flat){
                const float a = ((float)k + hashFloat(seed, layerHash, k, 0) * 0.8f) / (float)count * kVfxgTau;
                d = Vector3(std::cos(a), 0.0f, std::sin(a));
            }else{
                const float z = hashFloat(seed, layerHash, k, 0) * 2.0f - 1.0f;
                const float ph = hashFloat(seed, layerHash, k, 1) * kVfxgTau;
                const float s = std::sqrt(std::max(0.0f, 1.0f - z * z));
                d = Vector3(s * std::cos(ph), z, s * std::sin(ph));
            }
            const float len = vfxgLerp(0.45f, 1.0f, hashFloat(seed, layerHash, k, 2));
            const float w = vfxgLerp(0.02f, 0.07f, hashFloat(seed, layerHash, k, 3));
            const float ux = hashFloat(seed, layerHash, k, 4);
            const Vector3 up = std::fabs(d.y) > 0.9f ? Vector3(1.0f, 0.0f, 0.0f) : Vector3(0.0f, 1.0f, 0.0f);
            const Vector3 s1 = vfxgNormalized(vfxgCross(d, up), Vector3(1.0f, 0.0f, 0.0f));
            const Vector3 s2 = flat ? Vector3(0.0f, 1.0f, 0.0f) : vfxgNormalized(vfxgCross(d, s1), Vector3(0.0f, 0.0f, 1.0f));
            const Vector3 base = d * inner;
            const Vector3 tip = d * (inner + len * (1.0f - inner));
            for (const Vector3& side : {s1, s2}){
                const Vector3 points[3] = {base - side * w, base + side * w, tip};
                const float vs[3] = {0.0f, 0.0f, 1.0f};
                for (int q = 0; q < 3; q++){
                    MeshVertex vertex;
                    vertex.position = points[q];
                    vertex.normal = d;
                    vertex.uv = Vector2(ux, vs[q]);
                    out.indices.push_back((uint16_t)out.vertices.size());
                    out.vertices.push_back(vertex);
                }
            }
        }
    }

    // A solid of revolution about +Y from a profile of (radius, height) points, `around` segments;
    // u around, v along the profile. Normals from the profile's direction, pointing out.
    void vfxgLathe(MeshGeometry& out, const std::vector<Vector2>& profile, uint32_t around){
        const uint32_t n = (uint32_t)profile.size();
        out.vertices.reserve((size_t)n * (around + 1));
        out.indices.reserve((size_t)(n - 1) * around * 6);
        for (uint32_t j = 0; j < n; j++){
            const Vector2& prev = profile[j > 0 ? j - 1 : j];
            const Vector2& next = profile[j + 1 < n ? j + 1 : j];
            const float tx = next.x - prev.x;
            const float ty = next.y - prev.y;
            float nx = ty;
            float ny = -tx;
            const float nl = std::sqrt(nx * nx + ny * ny);
            if (nl > 1e-8f){
                nx /= nl;
                ny /= nl;
            }else{
                nx = 1.0f;
                ny = 0.0f;
            }
            for (uint32_t i = 0; i <= around; i++){
                const float u = (float)i / (float)around;
                const float a = u * kVfxgTau;
                const float c = std::cos(a);
                const float s = std::sin(a);
                MeshVertex vertex;
                vertex.position = Vector3(profile[j].x * c, profile[j].y, profile[j].x * s);
                vertex.normal = vfxgNormalized(Vector3(nx * c, ny, nx * s), Vector3(0.0f, 1.0f, 0.0f));
                vertex.uv = Vector2(u, n > 1 ? (float)j / (float)(n - 1) : 0.0f);
                out.vertices.push_back(vertex);
            }
        }
        for (uint32_t j = 0; j + 1 < n; j++){
            for (uint32_t i = 0; i < around; i++){
                const uint32_t k = j * (around + 1) + i;
                const uint16_t a = (uint16_t)k;
                const uint16_t b = (uint16_t)(k + 1);
                const uint16_t c = (uint16_t)(k + around + 1);
                const uint16_t d = (uint16_t)(k + around + 2);
                out.indices.insert(out.indices.end(), {a, c, b, b, c, d});
            }
        }
    }

    // a quad from a corner and two edges, normal `normal`, uv over the edges
    void vfxgQuad(MeshGeometry& out, const Vector3& corner, const Vector3& edgeU, const Vector3& edgeV, const Vector3& normal){
        const uint16_t base = (uint16_t)out.vertices.size();
        const Vector3 points[4] = {corner, corner + edgeU, corner + edgeU + edgeV, corner + edgeV};
        const Vector2 uvs[4] = {Vector2(0.0f, 0.0f), Vector2(1.0f, 0.0f), Vector2(1.0f, 1.0f), Vector2(0.0f, 1.0f)};
        for (int i = 0; i < 4; i++){
            MeshVertex vertex;
            vertex.position = points[i];
            vertex.normal = normal;
            vertex.uv = uvs[i];
            out.vertices.push_back(vertex);
        }
        out.indices.insert(out.indices.end(), {base, (uint16_t)(base + 1), (uint16_t)(base + 2), base, (uint16_t)(base + 2),
                                               (uint16_t)(base + 3)});
    }

    // an empty curve reads 1 (VFX.LAB evalCurve)
    float vfxgCurve(const Curve& curve, float t){
        return curve.empty() ? 1.0f : curve.evaluate(t);
    }

    // a value noise over x whose lattice values hash (seed, layer, lattice index, channel)
    float vfxgValueNoise(uint32_t seed, uint32_t layerHash, uint32_t channel, float x){
        const float fl = std::floor(x);
        float f = x - fl;
        f = f * f * (3.0f - 2.0f * f);
        const int32_t i = (int32_t)fl;
        const float a = hashFloat(seed, layerHash, (uint32_t)i, channel);
        const float b = hashFloat(seed, layerHash, (uint32_t)(i + 1), channel);
        return a + (b - a) * f;
    }

    // R_VS's three octaves (weights 1, 0.5, 0.25 at 1x, 2.3x and 5.1x) normalised to [0, 1]
    float vfxgJitterFbm(uint32_t seed, uint32_t layerHash, uint32_t strand, uint32_t axis, float x){
        const uint32_t channel = 1u + strand * 8u + axis * 3u;
        return (vfxgValueNoise(seed, layerHash, channel, x) + 0.5f * vfxgValueNoise(seed, layerHash, channel + 1u, x * 2.3f + 5.0f) +
                0.25f * vfxgValueNoise(seed, layerHash, channel + 2u, x * 5.1f + 9.0f)) / 1.75f;
    }

    // R_VS rpos: the path point at u plus the helix and the jitter, in the effect's space
    Vector3 vfxgRibbonPoint(const CompiledPath& path, const LayerFrame::Ribbon& r, float u, float un, uint32_t strand, uint32_t strands,
                            uint32_t jitterSeed, uint32_t layerHash, PathSample& sample){
        samplePath(path, u, sample);
        Vector3 p = sample.position;
        const float unc = un < 0.0f ? 0.0f : (un > 1.0f ? 1.0f : un);
        const float env = vfxgLerp(1.0f, std::sin(kVfxgPi * unc), r.pin);
        if (r.helixRadius > 0.0f){
            const float ph = (float)strand / (float)strands * kVfxgTau + un * r.helixTurns * kVfxgTau + r.helixPhase;
            p += (sample.normal * std::cos(ph) + sample.binormal * std::sin(ph)) * (r.helixRadius * env);
        }
        if (r.jitterAmplitude > 0.0f){
            const float x = un * r.jitterFrequency;
            const float jx = vfxgJitterFbm(jitterSeed, layerHash, strand, 0, x) - 0.5f;
            const float jy = vfxgJitterFbm(jitterSeed, layerHash, strand, 1, x) - 0.5f;
            p += (sample.normal * jx + sample.binormal * jy) * (2.0f * r.jitterAmplitude * env * (1.0f + 0.25f * (float)strand));
        }
        return p;
    }

    Vector3 vfxgDirection(const Matrix4& m, const Vector3& v){
        const Vector4 c0 = m.column(0);
        const Vector4 c1 = m.column(1);
        const Vector4 c2 = m.column(2);
        return Vector3(c0.x * v.x + c1.x * v.y + c2.x * v.z, c0.y * v.x + c1.y * v.y + c2.y * v.z, c0.z * v.x + c1.z * v.y + c2.z * v.z);
    }

}

// ---------------------------------------------------------------- shapes

void MeshGeometry::clear(){
    vertices.clear();
    indices.clear();
    boundsMin = Vector3(0.0f, 0.0f, 0.0f);
    boundsMax = Vector3(0.0f, 0.0f, 0.0f);
    wrapped = false;
}

bool isWrappedShape(MeshShape shape){
    switch (shape){
        case MeshShape::Ring:
        case MeshShape::Disc:
        case MeshShape::Cylinder:
        case MeshShape::Sphere:
        case MeshShape::Dome:
        case MeshShape::Torus:
            return true;
        case MeshShape::Plane:
        case MeshShape::Spikes:
        case MeshShape::SpikeBurst:
            return false;
    }
    return false;
}

void meshShapeGrid(MeshShape shape, uint32_t& uSegments, uint32_t& vSegments){
    switch (shape){
        case MeshShape::Ring: uSegments = 128; vSegments = 12; return;
        case MeshShape::Disc: uSegments = 96; vSegments = 24; return;
        case MeshShape::Cylinder: uSegments = 96; vSegments = 40; return;
        case MeshShape::Sphere: uSegments = 72; vSegments = 40; return;
        case MeshShape::Dome: uSegments = 72; vSegments = 28; return;
        case MeshShape::Torus: uSegments = 120; vSegments = 20; return;
        case MeshShape::Plane: uSegments = 24; vSegments = 24; return;
        case MeshShape::Spikes:
        case MeshShape::SpikeBurst:
            break;
    }
    uSegments = 0;
    vSegments = 0;
}

void buildMeshShape(MeshShape shape, float innerRadius, float taper, uint32_t spikeCount, uint32_t spikeSeed, uint32_t layerHash,
                    MeshGeometry& out){
    out.clear();
    const float inner = innerRadius < 0.0f ? 0.0f : (innerRadius > 0.99f ? 0.99f : innerRadius);
    uint32_t su = 0;
    uint32_t sv = 0;
    meshShapeGrid(shape, su, sv);
    switch (shape){
        case MeshShape::Ring:
            vfxgSurface(out, su, sv, [inner](float u, float v){
                const float r = vfxgLerp(inner, 1.0f, v);
                return Vector3(std::cos(u * kVfxgTau) * r, 0.0f, std::sin(u * kVfxgTau) * r);
            });
            break;
        case MeshShape::Disc:
            vfxgSurface(out, su, sv, [](float u, float v){
                return Vector3(std::cos(u * kVfxgTau) * v, 0.0f, std::sin(u * kVfxgTau) * v);
            });
            break;
        case MeshShape::Cylinder:
            vfxgSurface(out, su, sv, [taper](float u, float v){
                const float r = vfxgLerp(1.0f, taper, v);
                return Vector3(std::cos(u * kVfxgTau) * r, v, std::sin(u * kVfxgTau) * r);
            });
            break;
        case MeshShape::Sphere:
            vfxgSurface(out, su, sv, [](float u, float v){
                const float s = std::sin(v * kVfxgPi);
                return Vector3(std::cos(u * kVfxgTau) * s, -std::cos(v * kVfxgPi), std::sin(u * kVfxgTau) * s);
            });
            break;
        case MeshShape::Dome:
            vfxgSurface(out, su, sv, [](float u, float v){
                const float c = std::cos(v * kVfxgPi * 0.5f);
                return Vector3(std::cos(u * kVfxgTau) * c, std::sin(v * kVfxgPi * 0.5f), std::sin(u * kVfxgTau) * c);
            });
            break;
        case MeshShape::Torus: {
            const float tube = std::max(0.01f, inner * 0.5f);
            vfxgSurface(out, su, sv, [tube](float u, float v){
                const float r = 1.0f + tube * std::cos(v * kVfxgTau);
                return Vector3(std::cos(u * kVfxgTau) * r, tube * std::sin(v * kVfxgTau), std::sin(u * kVfxgTau) * r);
            });
            break;
        }
        case MeshShape::Plane:
            vfxgSurface(out, su, sv, [](float u, float v){
                return Vector3(u * 2.0f - 1.0f, 0.0f, v * 2.0f - 1.0f);
            });
            break;
        case MeshShape::Spikes:
        case MeshShape::SpikeBurst: {
            const uint32_t count = std::min(400u, std::max(3u, spikeCount));
            vfxgSpikes(out, count, inner * 0.9f, spikeSeed, layerHash, shape == MeshShape::SpikeBurst);
            break;
        }
    }
    out.wrapped = isWrappedShape(shape);
    vfxgFinish(out);
}

void buildOccluderShape(OccluderShape shape, MeshGeometry& out){
    out.clear();
    // VFX.LAB occGeo's shapes at its high resolution, the turns rounded to a multiple of four so
    // the silhouette reaches the unit box on both axes
    switch (shape){
        case OccluderShape::Sphere: {
            std::vector<Vector2> profile;
            const uint32_t steps = 18;
            for (uint32_t i = 0; i <= steps; i++){
                const float a = (float)i / (float)steps * kVfxgPi;
                profile.push_back(Vector2(std::sin(a) * 0.5f, 0.5f - std::cos(a) * 0.5f));
            }
            vfxgLathe(out, profile, 24);
            break;
        }
        case OccluderShape::Cylinder:
            vfxgLathe(out, {Vector2(0.0f, 0.0f), Vector2(0.5f, 0.0f), Vector2(0.5f, 1.0f), Vector2(0.0f, 1.0f)}, 32);
            break;
        case OccluderShape::Capsule: {
            // two quarter circles, two units tall, scaled to one
            std::vector<Vector2> profile;
            const uint32_t steps = 18;
            for (uint32_t i = 0; i <= steps; i++){
                const float a = (float)i / (float)steps * kVfxgPi * 0.5f;
                profile.push_back(Vector2(std::sin(a) * 0.5f, (0.5f - std::cos(a) * 0.5f) * 0.5f));
            }
            for (uint32_t i = 0; i <= steps; i++){
                const float a = (float)i / (float)steps * kVfxgPi * 0.5f;
                profile.push_back(Vector2(std::cos(a) * 0.5f, (1.5f + std::sin(a) * 0.5f) * 0.5f));
            }
            vfxgLathe(out, profile, 32);
            break;
        }
        case OccluderShape::Wall:
            vfxgQuad(out, Vector3(-0.5f, 0.0f, 0.0f), Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f));
            break;
        case OccluderShape::Floor:
            vfxgQuad(out, Vector3(-0.5f, 0.0f, 0.5f), Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 0.0f, -1.0f), Vector3(0.0f, 1.0f, 0.0f));
            break;
        case OccluderShape::Box: {
            const float h = 0.5f;
            vfxgQuad(out, Vector3(-h, 0.0f, h), Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f));
            vfxgQuad(out, Vector3(h, 0.0f, -h), Vector3(-1.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 0.0f, -1.0f));
            vfxgQuad(out, Vector3(h, 0.0f, h), Vector3(0.0f, 0.0f, -1.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(1.0f, 0.0f, 0.0f));
            vfxgQuad(out, Vector3(-h, 0.0f, -h), Vector3(0.0f, 0.0f, 1.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(-1.0f, 0.0f, 0.0f));
            vfxgQuad(out, Vector3(-h, 1.0f, h), Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 0.0f, -1.0f), Vector3(0.0f, 1.0f, 0.0f));
            vfxgQuad(out, Vector3(-h, 0.0f, -h), Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f), Vector3(0.0f, -1.0f, 0.0f));
            break;
        }
    }
    vfxgFinish(out);
}

void buildCard(MeshGeometry& out){
    out.clear();
    vfxgQuad(out, Vector3(-0.5f, -0.5f, 0.0f), Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f));
    vfxgFinish(out);
}

// ---------------------------------------------------------------- the ribbon

void RibbonStrip::clear(){
    strands = 0;
    segments = 0;
    vertices.clear();
    indices.clear();
}

bool buildRibbonStrip(uint32_t strands, uint32_t segments, RibbonStrip& out){
    out.clear();
    strands = std::min(24u, std::max(1u, strands));
    segments = std::min(512u, std::max(1u, segments));
    if (ribbonStripVertexCount(strands, segments) > kRibbonMaxVertices)
        return false;
    out.strands = strands;
    out.segments = segments;
    const uint32_t points = segments + 1;
    out.vertices.reserve((size_t)ribbonStripVertexCount(strands, segments));
    out.indices.reserve((size_t)strands * segments * 6);
    for (uint32_t strand = 0; strand < strands; strand++){
        const float golden = (float)strand * 0.618f + 0.31f;
        const float strandWidth = golden - std::floor(golden);
        for (uint32_t i = 0; i < points; i++){
            const float s = (float)i / (float)segments;
            for (const float side : {-1.0f, 1.0f}){
                RibbonStripVertex vertex;
                vertex.s = s;
                vertex.side = side;
                vertex.strand = (float)strand;
                vertex.strandWidth = strandWidth;
                out.vertices.push_back(vertex);
            }
        }
        const uint32_t base = strand * points * 2;
        for (uint32_t i = 0; i < segments; i++){
            const uint32_t a = base + i * 2;
            out.indices.insert(out.indices.end(), {(uint16_t)a, (uint16_t)(a + 1), (uint16_t)(a + 2), (uint16_t)(a + 1),
                                                   (uint16_t)(a + 3), (uint16_t)(a + 2)});
        }
    }
    return true;
}

uint32_t buildRibbonFrame(const CompiledEffect& compiled, size_t layerIndex, const LayerFrame& frame, const EvalContext& context,
                          std::span<RibbonVertex> out){
    if (layerIndex >= compiled.layers.size())
        return 0;
    const CompiledLayer& layer = compiled.layers[layerIndex];
    const LayerFrame::Ribbon& r = frame.ribbon;
    if (layer.type != LayerType::Ribbon || !frame.live || !r.drawable || layer.ribbon.stripIndex < 0)
        return 0;
    const RibbonStrip& strip = compiled.strips[(size_t)layer.ribbon.stripIndex];
    if (out.size() < strip.vertices.size())
        return 0;
    const CompiledPath* path = resolvePath(compiled, context, r.pathIndex);
    if (!path)
        return 0;

    const Matrix4& m = context.transform;
    const Vector3 c0 = vfxgDirection(m, Vector3(1.0f, 0.0f, 0.0f));
    const Vector3 c1 = vfxgDirection(m, Vector3(0.0f, 1.0f, 0.0f));
    const Vector3 c2 = vfxgDirection(m, Vector3(0.0f, 0.0f, 1.0f));
    // the width is in the effect's units: scaled by the transform's mean scale
    const float widthScale = std::cbrt(std::fabs(vfxgDot(c0, vfxgCross(c1, c2))));
    const float span = std::max(1e-5f, r.to - r.from);
    const float step = 0.004f;
    const uint32_t points = strip.segments + 1;
    const uint32_t strands = strip.strands;
    const uint32_t jitterSeed = context.seed ^ hashMix32(r.jitterStep * 0x9e3779b9u + 0x7f4a7c15u);

    for (uint32_t strand = 0; strand < strands; strand++){
        for (uint32_t i = 0; i < points; i++){
            const size_t first = ((size_t)strand * points + i) * 2;
            const RibbonStripVertex& sv = strip.vertices[first];
            const float s = sv.s;
            const float u = r.hi + (r.lo - r.hi) * s;
            const float un = (u - r.from) / span;
            PathSample sample;
            PathSample ahead;
            const Vector3 p = vfxgRibbonPoint(*path, r, u, un, strand, strands, jitterSeed, layer.idHash, sample);
            // the tangent of the displaced curve, looking back at the open end
            const float sg = (!path->closed && u + step > 1.0f) ? -1.0f : 1.0f;
            const Vector3 p2 = vfxgRibbonPoint(*path, r, u + sg * step, un + sg * step / span, strand, strands, jitterSeed, layer.idHash, ahead);
            const Vector3 wp = m.transformAffine(p + r.offset);
            const Vector3 wp2 = m.transformAffine(p2 + r.offset);
            const Vector3 tangent = vfxgNormalized((wp2 - wp) * sg, vfxgNormalized(vfxgDirection(m, sample.tangent), Vector3(0.0f, 0.0f, -1.0f)));
            const Vector3 normal = vfxgNormalized(vfxgDirection(m, sample.normal), Vector3(0.0f, 1.0f, 0.0f));
            Vector3 side;
            switch (r.facing){
                case RibbonFacing::Camera: side = vfxgCross(tangent, context.cameraPosition - wp); break;
                case RibbonFacing::Flat: side = vfxgCross(tangent, normal); break;
                case RibbonFacing::Upright: side = normal - tangent * vfxgDot(normal, tangent); break;
            }
            side = vfxgNormalized(side, Vector3(1.0f, 0.0f, 0.0f));
            const float widthFactor = std::max(0.0f, vfxgCurve(layer.ribbon.widthCurve, s));
            const float halfWidth = 0.5f * r.width * widthFactor * (1.0f - r.strandVariation * sv.strandWidth) * widthScale;
            const float dissolve = 1.0f - r.visibility * (1.0f - r.tailErode * s);
            for (size_t k = 0; k < 2; k++){
                const float sideSign = strip.vertices[first + k].side;
                RibbonVertex& vertex = out[first + k];
                vertex.position = wp + side * (sideSign * halfWidth);
                vertex.s = s;
                vertex.v = sideSign * 0.5f + 0.5f;
                vertex.strand = sv.strand;
                vertex.dissolve = dissolve;
                vertex.widthFactor = widthFactor;
            }
        }
    }
    return (uint32_t)strip.vertices.size();
}

}  // namespace jasperengine::vfx
