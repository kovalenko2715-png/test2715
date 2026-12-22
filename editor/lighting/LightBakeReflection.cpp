// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The light baker's reflection captures (docs/specs/baked-probes-and-indirect.md R24, R25): each
// Baked Reflection Probe's six faces traced on the CPU from its position, seeing the contributors
// with Render In Probes in its culling mask and the sky. A hit shows its emission plus its diffuse
// light (the bake's indirect light at a receiver, else the probes' or the sky's ambient, plus every
// light's direct light with traced shadows) and, from the second pass on, its specular reflection of
// the previous pass's probe around it, box projected and blurred to its roughness.

#include "lighting/LightBakeInternal.h"

#include "lighting/LightProbes.h"

#include <algorithm>
#include <map>

namespace jasperengine::editor::lightbake {

    namespace {

        constexpr float CAPTURE_SHADOW_FAR = 1.0e5f;

        // IBLEnvironment's cube convention, u and v in [-1, 1]
        Vector3 captureFaceDirection(int face, float u, float v){
            switch (face){
                case 0: return normalizeOr(Vector3(1.0f, -v, -u), Vector3(1, 0, 0));
                case 1: return normalizeOr(Vector3(-1.0f, -v, u), Vector3(-1, 0, 0));
                case 2: return normalizeOr(Vector3(u, 1.0f, v), Vector3(0, 1, 0));
                case 3: return normalizeOr(Vector3(u, -1.0f, -v), Vector3(0, -1, 0));
                case 4: return normalizeOr(Vector3(u, -v, 1.0f), Vector3(0, 0, 1));
                default: return normalizeOr(Vector3(-u, -v, -1.0f), Vector3(0, 0, -1));
            }
        }

        void captureFaceOf(const Vector3& d, int& face, float& u, float& v){
            const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
            if (ax >= ay && ax >= az){
                if (d.x > 0.0f){ face = 0; u = -d.z / ax; v = -d.y / ax; }
                else{ face = 1; u = d.z / ax; v = -d.y / ax; }
            }else if (ay >= ax && ay >= az){
                if (d.y > 0.0f){ face = 2; u = d.x / ay; v = d.z / ay; }
                else{ face = 3; u = d.x / ay; v = -d.z / ay; }
            }else{
                if (d.z > 0.0f){ face = 4; u = d.x / az; v = -d.y / az; }
                else{ face = 5; u = -d.x / az; v = -d.y / az; }
            }
        }

        // a captured probe in linear RGB with a box mip chain, for the next pass's reflections
        struct CaptureCube {
            std::vector<int> sizes;
            std::vector<std::vector<float>> levels;     // 6 faces of size^2 texels, 3 floats each

            void build(int size, std::vector<float> base){
                sizes = {size};
                levels = {std::move(base)};
                while (sizes.back() > 1){
                    const int s = sizes.back(), h = s / 2;
                    const std::vector<float>& src = levels.back();
                    std::vector<float> dst((size_t)6 * (size_t)h * (size_t)h * 3);
                    for (int f = 0; f < 6; f++){
                        for (int y = 0; y < h; y++){
                            for (int x = 0; x < h; x++){
                                for (int c = 0; c < 3; c++){
                                    auto at = [&](int xx, int yy){ return src[(((size_t)f * (size_t)s + (size_t)yy) * (size_t)s + (size_t)xx) * 3 + (size_t)c]; };
                                    dst[(((size_t)f * (size_t)h + (size_t)y) * (size_t)h + (size_t)x) * 3 + (size_t)c] =
                                        0.25f * (at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1));
                                }
                            }
                        }
                    }
                    sizes.push_back(h);
                    levels.push_back(std::move(dst));
                }
            }

            Vector3 fetch(size_t level, const Vector3& direction) const{
                int face = 0;
                float u = 0.0f, v = 0.0f;
                captureFaceOf(direction, face, u, v);
                const int s = sizes[level];
                const int x = std::clamp((int)((u * 0.5f + 0.5f) * (float)s), 0, s - 1);
                const int y = std::clamp((int)((v * 0.5f + 0.5f) * (float)s), 0, s - 1);
                const float* p = &levels[level][(((size_t)face * (size_t)s + (size_t)y) * (size_t)s + (size_t)x) * 3];
                return Vector3(p[0], p[1], p[2]);
            }

            // roughness 0 the base, 1 the last level, two levels blended
            Vector3 sample(const Vector3& direction, float roughness) const{
                const float position = std::clamp(roughness, 0.0f, 1.0f) * (float)(levels.size() - 1);
                const size_t a = (size_t)std::floor(position);
                const size_t b = std::min(a + 1, levels.size() - 1);
                const float t = position - (float)a;
                return fetch(a, direction) * (1.0f - t) + fetch(b, direction) * t;
            }
        };

        // includes/ibl.glsl envBRDFApprox: the scale and bias on F0 of a GGX lobe's environment light
        void captureEnvBrdf(float NdotV, float roughness, float& scale, float& bias){
            const float c0[4] = {-1.0f, -0.0275f, -0.572f, 0.022f};
            const float c1[4] = {1.0f, 0.0425f, 1.04f, -0.04f};
            float r[4];
            for (int i = 0; i < 4; i++) r[i] = roughness * c0[i] + c1[i];
            const float a004 = std::min(r[0] * r[0], std::exp2(-9.28f * NdotV)) * r[0] + r[1];
            scale = -1.04f * a004 + r[2];
            bias = 1.04f * a004 + r[3];
        }

        uint8_t captureToSrgb8(float value){
            const float v = std::clamp(value, 0.0f, 1.0f);
            // IBLEnvironment's curve (a 2.2 power), which the cook's prefilter reads back
            return (uint8_t)std::lround(std::pow(v, 1.0f / 2.2f) * 255.0f);
        }

        struct CaptureContext {
            const LightBakeInput& input;
            const Occluders& occluders;
            const BakedLightingData& lighting;
            lightprobes::Index probeIndex;
            Vector4 ambient[3];
            std::map<std::pair<Entity, uint32_t>, size_t> receiverOf;

            CaptureContext(const LightBakeInput& in, const Occluders& occ, const BakedLightingData& data): input(in), occluders(occ), lighting(data){
                probeIndex.build(lighting.probes, lighting.probeSpacing);
                skyAmbientSh(input.sky, ambient);
                for (size_t r = 0; r < lighting.receivers.size(); r++) receiverOf[{lighting.receivers[r].entity, lighting.receivers[r].submesh}] = r;
            }

            // the bake's indirect light at a receiver's lightmap UV (bilinear, decoded)
            bool indirectAt(const Occluders::Hit& hit, Vector3& light) const{
                if (!lighting.hasIndirect()) return false;
                const Occluders::Surface& surface = occluders.surface(hit.group);
                const Entity entity = input.contributors[surface.contributor].entity;
                const auto found = receiverOf.find({entity, surface.submesh});
                Vector2 uv;
                if (found == receiverOf.end() || !occluders.lightmapUv(hit, uv)) return false;
                const BakedReceiver& receiver = lighting.receivers[found->second];
                const int pad = bakedlighting::RECEIVER_PADDING;
                const float px = (float)(receiver.x + pad) + std::clamp(uv.x, 0.0f, 1.0f) * (float)receiver.size - 0.5f;
                const float py = (float)(receiver.y + pad) + std::clamp(uv.y, 0.0f, 1.0f) * (float)receiver.size - 0.5f;
                const int x0 = (int)std::floor(px), y0 = (int)std::floor(py);
                const float fx = px - (float)x0, fy = py - (float)y0;
                const size_t page = (size_t)lighting.pageSize;
                const size_t layer = (size_t)lighting.indirectLayer(receiver.page) * page * page * 4;
                Vector3 sum(0.0f, 0.0f, 0.0f);
                for (int dy = 0; dy < 2; dy++){
                    for (int dx = 0; dx < 2; dx++){
                        const int x = std::clamp(x0 + dx, receiver.x, receiver.x + receiver.size + 2 * pad - 1);
                        const int y = std::clamp(y0 + dy, receiver.y, receiver.y + receiver.size + 2 * pad - 1);
                        const uint8_t* texel = &lighting.layers[layer + ((size_t)y * page + (size_t)x) * 4];
                        const float w = (dx ? fx : 1.0f - fx) * (dy ? fy : 1.0f - fy);
                        sum = sum + Vector3(bakedlighting::decodeIndirect(texel[0], lighting.indirectScale),
                                            bakedlighting::decodeIndirect(texel[1], lighting.indirectScale),
                                            bakedlighting::decodeIndirect(texel[2], lighting.indirectScale)) * w;
                    }
                }
                light = sum;
                return true;
            }

            // the light to multiply by albedo the hit's diffuse takes
            Vector3 diffuseLight(const Occluders::Hit& hit, const Vector3& p, const Vector3& n, uint64_t& rays) const{
                Vector3 light;
                if (!indirectAt(hit, light)){
                    lightprobes::Blend blend;
                    if (probeIndex.blend(lighting.probes, p, blend)) light = bakedlighting::evaluateSh(blend.sh, n);
                    else light = bakedlighting::evaluateSh(ambient, n);
                }
                const Vector3 origin = p + n * pathOffset(p);
                constexpr float INV_PI = 0.31830988618f;
                for (const LightBakeCaptureLight& l : input.captureLights){
                    Vector3 towards;
                    float attenuation = 1.0f;
                    Vector3 shadowDelta;
                    if (l.type == LightBakeCaptureLight::Type::DIRECTIONAL){
                        towards = normalizeOr(l.direction * -1.0f, Vector3(0.0f, 1.0f, 0.0f));
                        shadowDelta = towards * CAPTURE_SHADOW_FAR;
                    }else{
                        const Vector3 toLight = l.position - p;
                        const float d = length(toLight);
                        if (d <= 0.0f || (l.range > 0.0f && d >= l.range)) continue;
                        towards = toLight * (1.0f / d);
                        const float ratio = l.range > 0.0f ? d / l.range : 0.0f;
                        const float window = l.range > 0.0f ? std::clamp(1.0f - ratio * ratio * ratio * ratio, 0.0f, 1.0f) : 1.0f;
                        attenuation = window / std::max(d * d, 1e-4f);
                        if (l.type == LightBakeCaptureLight::Type::SPOT){
                            const float actual = dot(l.direction, towards * -1.0f);
                            if (actual <= l.outerConeCos) continue;
                            if (actual < l.innerConeCos){
                                const float t = std::clamp((actual - l.outerConeCos) / std::max(l.innerConeCos - l.outerConeCos, 1e-6f), 0.0f, 1.0f);
                                attenuation *= t * t * (3.0f - 2.0f * t);
                            }
                        }
                        shadowDelta = l.position - origin;
                    }
                    const float NdotL = dot(n, towards);
                    if (NdotL <= 0.0f) continue;
                    if (l.shadows){
                        rays++;
                        if (occluders.occluded(origin, shadowDelta)) continue;
                    }
                    light = light + l.color * (attenuation * NdotL * INV_PI);
                }
                return light;
            }
        };

        struct CaptureFilter {
            uint32_t cullingMask = 0xFFFFFFFFu;
        };

        bool captureSees(const Occluders::Surface& surface, const void* context){
            const CaptureFilter* filter = static_cast<const CaptureFilter*>(context);
            return surface.renderInProbes && (surface.layerBit & filter->cullingMask) != 0;
        }

    }

    bool captureReflections(const LightBakeInput& input, const Occluders& occluders, const BakedLightingData& lighting,
                            const std::vector<size_t>& probes, const ParallelFn& parallel,
                            std::vector<LightBakeReflectionCapture>& captures, std::atomic<uint64_t>& rays){
        captures.clear();
        if (probes.empty()) return true;
        const CaptureContext context(input, occluders, lighting);
        const int passes = std::clamp(input.settings.reflectionBounces, bakedlighting::MIN_REFLECTION_BOUNCES, bakedlighting::MAX_REFLECTION_BOUNCES);

        std::vector<std::vector<float>> linear(probes.size());
        std::vector<CaptureCube> previous;
        for (int pass = 0; pass < passes; pass++){
            for (size_t k = 0; k < probes.size(); k++){
                const int size = input.reflectionProbes[probes[k]].resolution;
                linear[k].assign((size_t)6 * (size_t)size * (size_t)size * 3, 0.0f);
            }
            // a unit of work is one row of one face of one probe
            std::vector<std::pair<size_t, int>> units;
            for (size_t k = 0; k < probes.size(); k++){
                const int size = input.reflectionProbes[probes[k]].resolution;
                for (int row = 0; row < 6 * size; row++) units.push_back({k, row});
            }
            const bool done = parallel(units.size(), [&](size_t unit){
                const size_t k = units[unit].first;
                const LightBakeReflectionProbe& probe = input.reflectionProbes[probes[k]];
                const int size = probe.resolution;
                const int face = units[unit].second / size;
                const int y = units[unit].second % size;
                CaptureFilter filter;
                filter.cullingMask = probe.cullingMask;
                uint64_t count = 0;
                for (int x = 0; x < size; x++){
                    const Vector3 d = captureFaceDirection(face, 2.0f * ((float)x + 0.5f) / (float)size - 1.0f, 2.0f * ((float)y + 0.5f) / (float)size - 1.0f);
                    const float nearClip = std::max(probe.nearClip, 0.0f);
                    const float farClip = std::max(probe.farClip, nearClip + 1e-3f);
                    const Vector3 start = probe.position + d * nearClip;
                    Occluders::Hit hit;
                    Vector3 color(0.0f, 0.0f, 0.0f);
                    count++;
                    if (!occluders.closestOf(start, d, farClip - nearClip, hit, &captureSees, &filter)){
                        if (probe.includeSky) color = skyRadiance(input.sky, d);
                    }else{
                        const Occluders::Surface& surface = occluders.surface(hit.group);
                        const Vector3 p = start + d * hit.t;
                        const Vector3 n = occluders.shadingNormal(hit);
                        const Vector3 albedo = occluders.albedoAt(hit);
                        const float metallic = std::clamp(surface.metallic, 0.0f, 1.0f);
                        const Vector3 diffuseColor = albedo * (1.0f - metallic);
                        color = occluders.emissionAt(hit) + diffuseColor * context.diffuseLight(hit, p, n, count);
                        if (!previous.empty()){
                            // the previous pass's probe whose box holds the hit (the nearest centre)
                            int source = -1;
                            float best = 0.0f;
                            for (size_t j = 0; j < probes.size(); j++){
                                const LightBakeReflectionProbe& other = input.reflectionProbes[probes[j]];
                                if (p.x < other.boxMin.x || p.y < other.boxMin.y || p.z < other.boxMin.z ||
                                        p.x > other.boxMax.x || p.y > other.boxMax.y || p.z > other.boxMax.z) continue;
                                const Vector3 centre = (other.boxMin + other.boxMax) * 0.5f;
                                const float distance = length(p - centre);
                                if (source < 0 || distance < best){
                                    source = (int)j;
                                    best = distance;
                                }
                            }
                            if (source >= 0){
                                const LightBakeReflectionProbe& other = input.reflectionProbes[probes[(size_t)source]];
                                const Vector3 r = normalizeOr(d - n * (2.0f * dot(d, n)), n);
                                // includes/ibl.glsl boxProjectReflection
                                float tFar = 1.0e30f;
                                const float rd[3] = {r.x, r.y, r.z}, pp[3] = {p.x, p.y, p.z};
                                const float lo[3] = {other.boxMin.x, other.boxMin.y, other.boxMin.z}, hi[3] = {other.boxMax.x, other.boxMax.y, other.boxMax.z};
                                for (int a = 0; a < 3; a++){
                                    const float safe = std::fabs(rd[a]) < 1e-4f ? (rd[a] < 0.0f ? -1e-4f : 1e-4f) : rd[a];
                                    tFar = std::min(tFar, std::max((lo[a] - pp[a]) / safe, (hi[a] - pp[a]) / safe));
                                }
                                const Vector3 local = normalizeOr(p + r * std::max(tFar, 0.0f) - other.position, r);
                                const Vector3 f0 = Vector3(0.04f, 0.04f, 0.04f) * (1.0f - metallic) + albedo * metallic;
                                float scale = 0.0f, bias = 0.0f;
                                captureEnvBrdf(std::max(dot(n, d * -1.0f), 0.0f), std::clamp(surface.roughness, 0.0f, 1.0f), scale, bias);
                                const Vector3 specular = previous[(size_t)source].sample(local, std::clamp(surface.roughness, 0.0f, 1.0f));
                                color = color + specular * (f0 * scale + Vector3(bias, bias, bias));
                            }
                        }
                    }
                    float* texel = &linear[k][(((size_t)face * (size_t)size + (size_t)y) * (size_t)size + (size_t)x) * 3];
                    texel[0] = color.x;
                    texel[1] = color.y;
                    texel[2] = color.z;
                }
                rays.fetch_add(count, std::memory_order_relaxed);
            });
            if (!done) return false;
            previous.assign(probes.size(), CaptureCube());
            for (size_t k = 0; k < probes.size(); k++) previous[k].build(input.reflectionProbes[probes[k]].resolution, linear[k]);
        }

        for (size_t k = 0; k < probes.size(); k++){
            const LightBakeReflectionProbe& probe = input.reflectionProbes[probes[k]];
            LightBakeReflectionCapture capture;
            capture.entity = probe.entity;
            capture.resolution = probe.resolution;
            const size_t faceTexels = (size_t)probe.resolution * (size_t)probe.resolution;
            for (int f = 0; f < 6; f++){
                capture.faces[f].resize(faceTexels * 4);
                for (size_t t = 0; t < faceTexels; t++){
                    const float* texel = &linear[k][((size_t)f * faceTexels + t) * 3];
                    for (int c = 0; c < 3; c++) capture.faces[f][t * 4 + (size_t)c] = captureToSrgb8(texel[c]);
                    capture.faces[f][t * 4 + 3] = 255;
                }
            }
            captures.push_back(std::move(capture));
        }
        return true;
    }

}
