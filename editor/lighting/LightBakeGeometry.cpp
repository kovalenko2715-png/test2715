// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The light baker's geometry (docs/specs/S105-baked-dynamic-lighting.md R15, R17, R19-R21): the
// occluder tree with its alpha test, the receivers' squares, their texels and charts, and the
// atlas packing. Everything here is deterministic: input order, row order and fixed tie rules.

#include "lighting/LightBakeInternal.h"

#include "picking/PickGeometry.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <numeric>

namespace jasperengine::editor {

    std::function<bool(const Vector3&, const Vector3&, float)> LightBaker::occlusionTest(const LightBakeInput& input){
        auto occluders = std::make_shared<lightbake::Occluders>();
        occluders->build(input, true);
        return [occluders](const Vector3& origin, const Vector3& direction, float distance){
            return occluders->occluded(origin, direction * distance);
        };
    }

}

namespace jasperengine::editor::lightbake {

    void basis(const Vector3& n, Vector3& b1, Vector3& b2){
        const Vector3 helper = std::fabs(n.x) < 0.9f ? Vector3(1.0f, 0.0f, 0.0f) : Vector3(0.0f, 1.0f, 0.0f);
        b1 = normalizeOr(cross(helper, n), Vector3(0.0f, 0.0f, 1.0f));
        b2 = cross(n, b1);
    }

    // ---- occluders

    namespace {

        // the inverse transpose of a column-major matrix's upper 3x3 (a normal's transform), as rows
        void normalMatrix(const float* m, float out[9]){
            const float a = m[0], b = m[4], c = m[8];
            const float d = m[1], e = m[5], f = m[9];
            const float g = m[2], h = m[6], i = m[10];
            const float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
            const float D = -(b * i - c * h), E = a * i - c * g, F = -(a * h - b * g);
            const float G = b * f - c * e, H = -(a * f - c * d), I = a * e - b * d;
            const float det = a * A + b * B + c * C;
            const float inv = std::fabs(det) > 1e-20f ? 1.0f / det : 0.0f;
            // inverse = adjugate / det; its transpose's rows are the cofactor rows
            out[0] = A * inv; out[1] = B * inv; out[2] = C * inv;
            out[3] = D * inv; out[4] = E * inv; out[5] = F * inv;
            out[6] = G * inv; out[7] = H * inv; out[8] = I * inv;
        }

        Vector3 applyNormalMatrix(const float n[9], const Vector3& v){
            return Vector3(n[0] * v.x + n[1] * v.y + n[2] * v.z, n[3] * v.x + n[4] * v.y + n[5] * v.z, n[6] * v.x + n[7] * v.y + n[8] * v.z);
        }

    }

    void Occluders::build(const LightBakeInput& input, bool occlusionOnly){
        PickGeometry geometry;
        groupAlbedo.clear();
        surfaces.clear();
        anyEmission = false;
        vertexNormals.clear();
        vertexUvs.clear();
        vertexLightmapUvs.clear();
        vertexHasLightmapUv.clear();
        triangleCorners.clear();
        alphaGroups.clear();
        alphaTriangles.clear();
        textures.clear();
        colorTextures.clear();

        // two passes: the solid submeshes, then the alpha-tested ones (their triangles last)
        for (int pass = 0; pass < 2; pass++){
            const LightBakeAlphaMode wanted = pass == 0 ? LightBakeAlphaMode::SOLID : LightBakeAlphaMode::MASK;
            if (pass == 1){
                firstAlphaTriangle = geometry.getTriangleCount();
            }
            for (uint32_t ci = 0; ci < (uint32_t)input.contributors.size(); ci++){
                const LightBakeContributor& contributor = input.contributors[ci];
                bool any = false;
                for (const LightBakeSubmesh& submesh : contributor.submeshes){
                    any = any || (submesh.occludes && submesh.alphaMode == wanted && !submesh.indices.empty());
                }
                if (!any) continue;
                auto append = [&](const LightBakeAOInstance* instance){
                    const float* world = instance ? instance->worldTransform : contributor.worldTransform;
                    const uint32_t base = (uint32_t)geometry.positions.size();
                    float normals[9] = {};
                    if (!occlusionOnly) normalMatrix(world, normals);
                    for (size_t k = 0; k < contributor.positions.size(); k++){
                        geometry.positions.push_back(transformPoint(world, contributor.positions[k]));
                        if (occlusionOnly) continue;
                        vertexNormals.push_back(k < contributor.normals.size() ? normalizeOr(applyNormalMatrix(normals, contributor.normals[k]), Vector3(0.0f, 0.0f, 0.0f))
                                                                               : Vector3(0.0f, 0.0f, 0.0f));
                        vertexUvs.push_back(k < contributor.uvs.size() ? contributor.uvs[k] : Vector2(0.0f, 0.0f));
                        vertexLightmapUvs.push_back(k < contributor.lightmapUVs.size() ? contributor.lightmapUVs[k] : Vector2(0.0f, 0.0f));
                        vertexHasLightmapUv.push_back(k < contributor.lightmapUVs.size() ? 1 : 0);
                    }
                    for (uint32_t si = 0; si < (uint32_t)contributor.submeshes.size(); si++){
                        const LightBakeSubmesh& submesh = contributor.submeshes[si];
                        if (!submesh.occludes || submesh.alphaMode != wanted || submesh.indices.empty()) continue;
                        geometry.submeshFirstTriangle.push_back(geometry.getTriangleCount());
                        if (!occlusionOnly){
                            groupAlbedo.push_back(submesh.albedoLuminance);
                            Surface surface;
                            surface.contributor = ci;
                            surface.submesh = si;
                            surface.firstTriangle = geometry.getTriangleCount();
                            surface.albedo = submesh.albedo;
                            surface.emission = submesh.emission;
                            surface.metallic = submesh.metallic;
                            surface.roughness = submesh.roughness;
                            surface.colorTexture = submesh.colorTexture.get();
                            if (submesh.colorTexture) colorTextures.push_back(submesh.colorTexture);
                            surface.emissionTexture = submesh.emissionTexture.get();
                            if (submesh.emissionTexture) colorTextures.push_back(submesh.emissionTexture);
                            surface.emitsFromBack = submesh.emitsFromBack;
                            surface.uvScale[0] = submesh.uvScale.x;
                            surface.uvScale[1] = submesh.uvScale.y;
                            surface.uvOffset[0] = submesh.uvOffset.x;
                            surface.uvOffset[1] = submesh.uvOffset.y;
                            surface.renderInProbes = contributor.renderInProbes;
                            surface.layerBit = contributor.layerBit;
                            anyEmission = anyEmission || submesh.emission.x > 0.0f || submesh.emission.y > 0.0f || submesh.emission.z > 0.0f;
                            surfaces.push_back(surface);
                        }
                        if (pass == 1){
                            AlphaGroup group;
                            group.cutoff = submesh.alphaCutoff;
                            group.baseAlpha = submesh.baseAlpha;
                            group.texture = submesh.alphaTexture.get();
                            if (submesh.opacity && submesh.opacity->channels > 0 && submesh.opacity->channels <= 4 &&
                                    submesh.opacity->values.size() == submesh.indices.size() * submesh.opacity->channels){
                                group.opacity = submesh.opacity;
                                group.firstTriangle = geometry.getTriangleCount();
                            }
                            group.wrapU = submesh.alphaWrapU;
                            group.wrapV = submesh.alphaWrapV;
                            if (submesh.alphaTexture) textures.push_back(submesh.alphaTexture);
                            group.uvScale[0] = submesh.uvScale.x;
                            group.uvScale[1] = submesh.uvScale.y;
                            group.uvOffset[0] = submesh.uvOffset.x;
                            group.uvOffset[1] = submesh.uvOffset.y;
                            if (instance){
                                // The instance frame follows the material transform on
                                // UV0, and applies directly to the untouched UV1.
                                for (int c = 0; c < 2; ++c){
                                    group.uvScale[c] *= instance->uvScale[c];
                                    group.uvOffset[c] = group.uvOffset[c] * instance->uvScale[c] + instance->uvOffset[c];
                                }
                                for (int c = 0; c < 4; ++c){
                                    if (submesh.opacityChannels & (1u << c)) group.baseAlpha *= instance->color[c];
                                }
                            }
                            alphaGroups.push_back(group);
                        }
                        const auto& alphaUVs = submesh.alphaUsesUV1 ? contributor.lightmapUVs : contributor.uvs;
                        for (size_t k = 0; k + 2 < submesh.indices.size(); k += 3){
                            for (int c = 0; c < 3; c++){
                                geometry.indices.push_back(base + submesh.indices[k + c]);
                                if (!occlusionOnly) triangleCorners.push_back(base + submesh.indices[k + c]);
                            }
                            if (pass == 1){
                                AlphaTriangle triangle;
                                triangle.group = (uint32_t)alphaGroups.size() - 1;
                                for (int c = 0; c < 3; c++){
                                    const uint32_t index = submesh.indices[k + c];
                                    if (index < alphaUVs.size()){
                                        triangle.uv[c][0] = alphaUVs[index].x;
                                        triangle.uv[c][1] = alphaUVs[index].y;
                                    }
                                }
                                alphaTriangles.push_back(triangle);
                            }
                        }
                    }
                };
                if (contributor.aoInstances.empty()){
                    append(nullptr);
                }else{
                    for (const auto& instance : contributor.aoInstances) append(&instance);
                }
            }
        }
        if (geometry.submeshFirstTriangle.empty()){
            bvh = MeshBvh();
            firstAlphaTriangle = 0;
            return;
        }
        geometry.submeshFirstTriangle.push_back(geometry.getTriangleCount());
        bvh = MeshBvh::build(geometry);
    }

    bool Occluders::accepts(uint32_t triangle, float u, float v) const{
        if (triangle < firstAlphaTriangle) return true;
        const AlphaTriangle& t = alphaTriangles[triangle - firstAlphaTriangle];
        const AlphaGroup& group = alphaGroups[t.group];
        float alpha = group.baseAlpha;
        const float w = 1.0f - u - v;
        if (group.opacity){
            // Lit interpolates the channels before multiplying them. The
            // difference form keeps a constant exactly on the cutoff.
            const size_t stride = group.opacity->channels;
            const float* values = group.opacity->values.data() + (size_t)(triangle - group.firstTriangle) * 3 * stride;
            for (size_t c = 0; c < stride; ++c){
                alpha *= values[c] + u * (values[stride + c] - values[c]) + v * (values[2 * stride + c] - values[c]);
            }
        }
        if (group.texture && group.texture->width > 0 && group.texture->height > 0 &&
                group.texture->alpha.size() >= (size_t)group.texture->width * (size_t)group.texture->height){
            float s = w * t.uv[0][0] + u * t.uv[1][0] + v * t.uv[2][0];
            float r = w * t.uv[0][1] + u * t.uv[1][1] + v * t.uv[2][1];
            s = s * group.uvScale[0] + group.uvOffset[0];
            r = r * group.uvScale[1] + group.uvOffset[1];
            auto wrap = [](float uv, TextureWrap mode){
                if (!std::isfinite(uv)) return 0.0f;
                if (mode == TextureWrap::REPEAT) return uv - std::floor(uv);
                if (mode == TextureWrap::MIRRORED_REPEAT) return 1.0f - std::fabs(1.0f - std::fmod(std::fabs(uv), 2.0f));
                return std::clamp(uv, 0.0f, 1.0f);
            };
            s = wrap(s, group.wrapU);
            r = wrap(r, group.wrapV);
            const int x = std::min((int)(s * (float)group.texture->width), group.texture->width - 1);
            const int y = std::min((int)(r * (float)group.texture->height), group.texture->height - 1);
            alpha *= (float)group.texture->alpha[(size_t)y * (size_t)group.texture->width + (size_t)x] / 255.0f;
        }
        return alpha >= group.cutoff;
    }

    bool Occluders::acceptHit(const void* context, uint32_t triangle, float u, float v){
        return static_cast<const Occluders*>(context)->accepts(triangle, u, v);
    }

    bool Occluders::occluded(const Vector3& origin, const Vector3& delta) const{
        if (bvh.empty()) return false;
        MeshBvhRay ray;
        ray.origin = origin;
        ray.direction = delta;
        ray.tMax = 1.0f;
        if (!hasAlphaTested()) return bvh.raycastAny(ray);
        const MeshBvhAnyHitFilter filter{&Occluders::acceptHit, this};
        return bvh.raycastAny(ray, &filter);
    }

    bool Occluders::closest(const Vector3& origin, const Vector3& direction, float tMax, Hit& hit) const{
        if (bvh.empty()) return false;
        MeshBvhRay ray;
        ray.origin = origin;
        ray.direction = direction;
        ray.tMax = tMax;
        MeshBvhHit found;
        bool any = false;
        if (!hasAlphaTested()){
            any = bvh.raycast(ray, found);
        }else{
            // the nearest hits in order until one passes its alpha test
            thread_local std::vector<MeshBvhHit> hits;
            bvh.raycastAll(ray, hits);
            for (const MeshBvhHit& candidate : hits){
                if (accepts(candidate.triangle, candidate.u, candidate.v)){
                    found = candidate;
                    any = true;
                    break;
                }
            }
        }
        if (!any) return false;
        fillHit(found, direction, hit);
        return true;
    }

    void Occluders::fillHit(const MeshBvhHit& found, const Vector3& direction, Hit& hit) const{
        hit.t = found.t;
        Vector3 normal = normalizeOr(cross(found.v1 - found.v0, found.v2 - found.v0), Vector3(0.0f, 1.0f, 0.0f));
        hit.backFace = dot(normal, direction) > 0.0f;
        if (hit.backFace) normal = -normal;
        hit.normal = normal;
        hit.albedo = found.submesh < groupAlbedo.size() ? groupAlbedo[found.submesh] : 0.0f;
        hit.group = found.submesh;
        hit.triangle = found.triangle;
        hit.u = found.u;
        hit.v = found.v;
    }

    bool Occluders::closestOf(const Vector3& origin, const Vector3& direction, float tMax, Hit& hit,
                              bool (*accept)(const Surface& surface, const void* context), const void* context) const{
        if (bvh.empty()) return false;
        bool filtered = false;
        for (const Surface& surface : surfaces) filtered = filtered || !accept(surface, context);
        if (!filtered) return closest(origin, direction, tMax, hit);
        MeshBvhRay ray;
        ray.origin = origin;
        ray.direction = direction;
        ray.tMax = tMax;
        // the nearest hits in order until one is of a surface the capture sees and passes its alpha test;
        // a ray past the hits raycastAll keeps starts again behind the last
        thread_local std::vector<MeshBvhHit> hits;
        float start = 0.0f;
        for (int round = 0; round < 8; round++){
            ray.origin = origin + direction * start;
            ray.tMax = tMax - start;
            if (ray.tMax <= 0.0f) return false;
            bvh.raycastAll(ray, hits);
            for (MeshBvhHit candidate : hits){
                if (candidate.submesh < surfaces.size() && accept(surfaces[candidate.submesh], context) && accepts(candidate.triangle, candidate.u, candidate.v)){
                    candidate.t += start;
                    fillHit(candidate, direction, hit);
                    return true;
                }
            }
            if (hits.size() < MeshBvh::MAX_ALL_HITS) return false;
            start += hits.back().t + 1e-4f;
        }
        return false;
    }

    Vector3 Occluders::shadingNormal(const Hit& hit) const{
        const size_t corner = (size_t)hit.triangle * 3;
        if (corner + 2 >= triangleCorners.size()) return hit.normal;
        const Vector3& n0 = vertexNormals[triangleCorners[corner]];
        const Vector3& n1 = vertexNormals[triangleCorners[corner + 1]];
        const Vector3& n2 = vertexNormals[triangleCorners[corner + 2]];
        const float w = 1.0f - hit.u - hit.v;
        const Vector3 n = n0 * w + n1 * hit.u + n2 * hit.v;
        if (dot(n, n) < 1e-12f) return hit.normal;
        Vector3 unit = normalizeOr(n, hit.normal);
        // the side the geometric normal says the ray came from
        if (dot(unit, hit.normal) < 0.0f) unit = -unit;
        return unit;
    }

    Vector3 Occluders::textureAt(const Hit& hit, const LightBakeColorTexture* texture, const Vector3& fallback) const{
        const Surface& s = surfaces[hit.group];
        const size_t corner = (size_t)hit.triangle * 3;
        if (!texture || texture->width <= 0 || texture->height <= 0 || texture->rgb.size() < (size_t)texture->width * (size_t)texture->height ||
                corner + 2 >= triangleCorners.size()){
            return fallback;
        }
        const Vector2& a = vertexUvs[triangleCorners[corner]];
        const Vector2& b = vertexUvs[triangleCorners[corner + 1]];
        const Vector2& c = vertexUvs[triangleCorners[corner + 2]];
        const float w = 1.0f - hit.u - hit.v;
        float x = (a.x * w + b.x * hit.u + c.x * hit.v) * s.uvScale[0] + s.uvOffset[0];
        float y = (a.y * w + b.y * hit.u + c.y * hit.v) * s.uvScale[1] + s.uvOffset[1];
        x -= std::floor(x);
        y -= std::floor(y);
        const int px = std::min((int)(x * (float)texture->width), texture->width - 1);
        const int py = std::min((int)(y * (float)texture->height), texture->height - 1);
        return texture->rgb[(size_t)py * (size_t)texture->width + (size_t)px];
    }

    Vector3 Occluders::albedoAt(const Hit& hit) const{
        const Surface& s = surfaces[hit.group];
        return textureAt(hit, s.colorTexture, s.albedo);
    }

    Vector3 Occluders::diffuseAt(const Hit& hit) const{
        const Surface& s = surfaces[hit.group];
        return albedoAt(hit) * (1.0f - std::clamp(s.metallic, 0.0f, 1.0f));
    }

    Vector3 Occluders::emissionAt(const Hit& hit) const{
        const Surface& s = surfaces[hit.group];
        // (docs/specs/baked-probes-and-indirect.md R5: one side, as the GPU culls the other)
        if (hit.backFace != s.emitsFromBack) return Vector3(0.0f, 0.0f, 0.0f);
        return textureAt(hit, s.emissionTexture, s.emission);
    }

    bool Occluders::lightmapUv(const Hit& hit, Vector2& uv) const{
        const size_t corner = (size_t)hit.triangle * 3;
        if (corner + 2 >= triangleCorners.size()) return false;
        const uint32_t i0 = triangleCorners[corner], i1 = triangleCorners[corner + 1], i2 = triangleCorners[corner + 2];
        if (!vertexHasLightmapUv[i0]) return false;
        const float w = 1.0f - hit.u - hit.v;
        uv = vertexLightmapUvs[i0] * w + vertexLightmapUvs[i1] * hit.u + vertexLightmapUvs[i2] * hit.v;
        return true;
    }

    // ---- receivers

    int receiverSize(double area, float texelsPerMeter, float lightmapScale, uint32_t uvLevels, int maxAtlasSize){
        double side = std::ceil((double)texelsPerMeter * std::sqrt(std::max(area, 0.0)) * (double)lightmapScale);
        if (!std::isfinite(side)) side = (double)maxAtlasSize;
        // R17: one quantisation step stays under a quarter of a texel
        if (uvLevels > 0) side = std::min(side, (double)(uvLevels / 4u));
        side = std::clamp(side, (double)bakedlighting::MIN_RECEIVER_SIZE, (double)(maxAtlasSize - 2 * bakedlighting::RECEIVER_PADDING));
        return (int)side;
    }

    void collectReceivers(const LightBakeInput& input, std::vector<Receiver>& receivers, std::vector<LightBakeUvFinding>& uvProblems){
        constexpr float UV_TOLERANCE = 1e-5f;
        for (uint32_t c = 0; c < (uint32_t)input.contributors.size(); c++){
            const LightBakeContributor& contributor = input.contributors[c];
            for (uint32_t s = 0; s < (uint32_t)contributor.submeshes.size(); s++){
                const LightBakeSubmesh& submesh = contributor.submeshes[s];
                if (!submesh.receives || submesh.indices.size() < 3) continue;
                if (contributor.lightmapUVs.empty()){
                    uvProblems.push_back({contributor.entity, s, LightBakeUvProblem::MISSING});
                    continue;
                }
                bool inside = true;
                double area = 0.0;
                for (size_t k = 0; k + 2 < submesh.indices.size(); k += 3){
                    Vector3 p[3];
                    for (int corner = 0; corner < 3; corner++){
                        const uint32_t index = submesh.indices[k + corner];
                        const Vector2& uv = contributor.lightmapUVs[index];
                        if (!(uv.x >= -UV_TOLERANCE && uv.x <= 1.0f + UV_TOLERANCE && uv.y >= -UV_TOLERANCE && uv.y <= 1.0f + UV_TOLERANCE)){
                            inside = false;
                        }
                        p[corner] = transformPoint(contributor.worldTransform, contributor.positions[index]);
                    }
                    area += 0.5 * (double)length(cross(p[1] - p[0], p[2] - p[0]));
                }
                if (!inside){
                    uvProblems.push_back({contributor.entity, s, LightBakeUvProblem::OUT_OF_RANGE});
                    continue;
                }
                if (!(area > 0.0)) continue;
                Receiver receiver;
                receiver.contributor = c;
                receiver.submesh = s;
                receiver.entity = contributor.entity;
                receiver.area = area;
                receiver.size = receiverSize(area, input.settings.texelsPerMeter, contributor.lightmapScale,
                                             contributor.lightmapUvLevels, input.settings.maxAtlasSize);
                receivers.push_back(std::move(receiver));
            }
        }
        std::sort(receivers.begin(), receivers.end(), [](const Receiver& a, const Receiver& b){
            return a.entity != b.entity ? a.entity < b.entity : a.submesh < b.submesh;
        });
        std::sort(uvProblems.begin(), uvProblems.end(), [](const LightBakeUvFinding& a, const LightBakeUvFinding& b){
            return a.entity != b.entity ? a.entity < b.entity : a.submesh < b.submesh;
        });
    }

    namespace {

        uint32_t chartRoot(std::vector<uint32_t>& parent, uint32_t t){
            while (parent[t] != t){
                parent[t] = parent[parent[t]];
                t = parent[t];
            }
            return t;
        }

        uint32_t floatBits(float f){
            uint32_t bits;
            std::memcpy(&bits, &f, sizeof(bits));
            return bits;
        }

        // the dilation's search, nearest first (ties: row, then column)
        const std::vector<std::array<int, 2>>& fillOffsets(){
            static const std::vector<std::array<int, 2>> offsets = []{
                std::vector<std::array<int, 2>> list;
                const int r = bakedlighting::RECEIVER_PADDING;
                for (int dy = -r; dy <= r; dy++){
                    for (int dx = -r; dx <= r; dx++){
                        if (dx != 0 || dy != 0) list.push_back({dx, dy});
                    }
                }
                std::stable_sort(list.begin(), list.end(), [](const std::array<int, 2>& a, const std::array<int, 2>& b){
                    return a[0] * a[0] + a[1] * a[1] < b[0] * b[0] + b[1] * b[1];
                });
                return list;
            }();
            return offsets;
        }

    }

    bool rasterizeReceiver(const LightBakeContributor& contributor, Receiver& receiver){
        const LightBakeSubmesh& submesh = contributor.submeshes[receiver.submesh];
        const float* m = contributor.worldTransform;
        const int size = receiver.size;
        const uint32_t triangleCount = (uint32_t)(submesh.indices.size() / 3);

        // the normal matrix up to scale: the cofactors of the upper 3x3, signed by its determinant
        const float det = m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
        const float sign = det < 0.0f ? -1.0f : 1.0f;
        auto transformNormal = [&](const Vector3& n){
            const Vector3 c0(m[0], m[1], m[2]), c1(m[4], m[5], m[6]), c2(m[8], m[9], m[10]);
            return (cross(c1, c2) * n.x + cross(c2, c0) * n.y + cross(c0, c1) * n.z) * sign;
        };

        receiver.triangles.assign(triangleCount, ReceiverTriangle());
        std::vector<int32_t> owner((size_t)size * (size_t)size, -1);
        std::vector<float> ownerMin((size_t)size * (size_t)size, 0.0f);
        std::vector<float> weight1((size_t)size * (size_t)size, 0.0f);
        std::vector<float> weight2((size_t)size * (size_t)size, 0.0f);
        std::vector<std::array<Vector3, 3>> corners(triangleCount);
        constexpr double STRICT = 1e-4;

        for (uint32_t t = 0; t < triangleCount; t++){
            const uint32_t i0 = submesh.indices[t * 3], i1 = submesh.indices[t * 3 + 1], i2 = submesh.indices[t * 3 + 2];
            const Vector3 p0 = transformPoint(m, contributor.positions[i0]);
            const Vector3 p1 = transformPoint(m, contributor.positions[i1]);
            const Vector3 p2 = transformPoint(m, contributor.positions[i2]);
            corners[t] = {p0, p1, p2};
            ReceiverTriangle& triangle = receiver.triangles[t];
            triangle.chart = t;

            Vector3 normal = cross(p1 - p0, p2 - p0);
            if (!contributor.normals.empty()){
                const Vector3 smooth = transformNormal(contributor.normals[i0] + contributor.normals[i1] + contributor.normals[i2]);
                if (dot(normal, smooth) < 0.0f) normal = -normal;
            }else if (det < 0.0f){
                normal = -normal;
            }
            triangle.normal = normalizeOr(normal, Vector3(0.0f, 1.0f, 0.0f));

            const double ax = (double)contributor.lightmapUVs[i0].x * size, ay = (double)contributor.lightmapUVs[i0].y * size;
            const double bx = (double)contributor.lightmapUVs[i1].x * size, by = (double)contributor.lightmapUVs[i1].y * size;
            const double cx = (double)contributor.lightmapUVs[i2].x * size, cy = (double)contributor.lightmapUVs[i2].y * size;
            const double e1x = bx - ax, e1y = by - ay, e2x = cx - ax, e2y = cy - ay;
            const double d = e1x * e2y - e2x * e1y;
            if (std::fabs(d) < 1e-12) continue;   // no area in UV space: no texel

            const Vector3 E1 = p1 - p0, E2 = p2 - p0;
            triangle.dPds = (E1 * (float)e2y - E2 * (float)e1y) * (float)(1.0 / d);
            triangle.dPdt = (E2 * (float)e1x - E1 * (float)e2x) * (float)(1.0 / d);
            triangle.texelSize = std::sqrt(length(cross(triangle.dPds, triangle.dPdt)));

            const int iMin = std::max(0, (int)std::floor(std::min({ax, bx, cx}) - 0.5));
            const int iMax = std::min(size - 1, (int)std::ceil(std::max({ax, bx, cx}) - 0.5));
            const int jMin = std::max(0, (int)std::floor(std::min({ay, by, cy}) - 0.5));
            const int jMax = std::min(size - 1, (int)std::ceil(std::max({ay, by, cy}) - 0.5));
            for (int j = jMin; j <= jMax; j++){
                for (int i = iMin; i <= iMax; i++){
                    const double px = i + 0.5 - ax, py = j + 0.5 - ay;
                    const double w1 = (px * e2y - e2x * py) / d;
                    const double w2 = (e1x * py - px * e1y) / d;
                    const double w0 = 1.0 - w1 - w2;
                    const double lowest = std::min({w0, w1, w2});
                    if (lowest < -1e-9) continue;
                    const size_t cell = (size_t)j * (size_t)size + (size_t)i;
                    if (owner[cell] >= 0){
                        if (lowest > STRICT && ownerMin[cell] > STRICT) return false;
                        continue;
                    }
                    owner[cell] = (int32_t)t;
                    ownerMin[cell] = (float)lowest;
                    weight1[cell] = (float)w1;
                    weight2[cell] = (float)w2;
                }
            }
        }

        // charts: triangles joined by an edge with the same lightmap UVs at both ends
        {
            struct EdgeKey {
                std::array<uint32_t, 4> key;
                uint32_t triangle;
            };
            std::vector<EdgeKey> edges;
            edges.reserve((size_t)triangleCount * 3);
            for (uint32_t t = 0; t < triangleCount; t++){
                for (int e = 0; e < 3; e++){
                    const Vector2& a = contributor.lightmapUVs[submesh.indices[t * 3 + e]];
                    const Vector2& b = contributor.lightmapUVs[submesh.indices[t * 3 + (e + 1) % 3]];
                    std::array<uint32_t, 4> ka = {floatBits(a.x), floatBits(a.y), floatBits(b.x), floatBits(b.y)};
                    std::array<uint32_t, 4> kb = {floatBits(b.x), floatBits(b.y), floatBits(a.x), floatBits(a.y)};
                    edges.push_back({std::min(ka, kb), t});
                }
            }
            std::sort(edges.begin(), edges.end(), [](const EdgeKey& a, const EdgeKey& b){
                return a.key != b.key ? a.key < b.key : a.triangle < b.triangle;
            });
            std::vector<uint32_t> parent(triangleCount);
            std::iota(parent.begin(), parent.end(), 0u);
            for (size_t k = 1; k < edges.size(); k++){
                if (edges[k].key == edges[k - 1].key){
                    const uint32_t a = chartRoot(parent, edges[k].triangle), b = chartRoot(parent, edges[k - 1].triangle);
                    if (a != b) parent[std::max(a, b)] = std::min(a, b);
                }
            }
            for (uint32_t t = 0; t < triangleCount; t++){
                receiver.triangles[t].chart = chartRoot(parent, t);
            }
        }

        // the texels, row after row
        receiver.texels.clear();
        std::vector<int32_t> texelAt((size_t)size * (size_t)size, -1);
        bool first = true;
        for (int j = 0; j < size; j++){
            for (int i = 0; i < size; i++){
                const size_t cell = (size_t)j * (size_t)size + (size_t)i;
                const int32_t t = owner[cell];
                if (t < 0) continue;
                const float w1 = weight1[cell], w2 = weight2[cell];
                const std::array<Vector3, 3>& p = corners[(size_t)t];
                Texel texel;
                texel.position = p[0] * (1.0f - w1 - w2) + p[1] * w1 + p[2] * w2;
                texel.triangle = (uint32_t)t;
                texel.i = (uint16_t)i;
                texel.j = (uint16_t)j;
                texelAt[cell] = (int32_t)receiver.texels.size();
                receiver.texels.push_back(texel);
                const Vector3& q = texel.position;
                if (first){
                    receiver.boundsMin = q;
                    receiver.boundsMax = q;
                    first = false;
                }else{
                    receiver.boundsMin = Vector3(std::min(receiver.boundsMin.x, q.x), std::min(receiver.boundsMin.y, q.y), std::min(receiver.boundsMin.z, q.z));
                    receiver.boundsMax = Vector3(std::max(receiver.boundsMax.x, q.x), std::max(receiver.boundsMax.y, q.y), std::max(receiver.boundsMax.z, q.z));
                }
            }
        }

        // R21: a cell no triangle covers takes the nearest covered texel out to the padding
        const int pad = bakedlighting::RECEIVER_PADDING;
        const int side = receiver.blockSide();
        receiver.fill.assign((size_t)side * (size_t)side, -1);
        const std::vector<std::array<int, 2>>& offsets = fillOffsets();
        for (int by = 0; by < side; by++){
            for (int bx = 0; bx < side; bx++){
                const int i = bx - pad, j = by - pad;
                int32_t source = -1;
                if (i >= 0 && j >= 0 && i < size && j < size){
                    source = texelAt[(size_t)j * (size_t)size + (size_t)i];
                }
                for (size_t k = 0; source < 0 && k < offsets.size(); k++){
                    const int si = i + offsets[k][0], sj = j + offsets[k][1];
                    if (si >= 0 && sj >= 0 && si < size && sj < size){
                        source = texelAt[(size_t)sj * (size_t)size + (size_t)si];
                    }
                }
                receiver.fill[(size_t)by * (size_t)side + (size_t)bx] = source;
            }
        }
        return true;
    }

    // ---- packing

    int packBlocks(const std::vector<int>& blockSides, int pageSize, std::vector<int>& page, std::vector<int>& x, std::vector<int>& y){
        const size_t n = blockSides.size();
        page.assign(n, 0);
        x.assign(n, 0);
        y.assign(n, 0);
        std::vector<size_t> order(n);
        std::iota(order.begin(), order.end(), (size_t)0);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b){ return blockSides[a] > blockSides[b]; });

        // first fit on shelves: a shelf is as tall as its first (largest) block
        struct Shelf {
            int page, y, height, end;
        };
        std::vector<Shelf> shelves;
        std::vector<int> pageHeight;
        for (size_t index : order){
            const int side = blockSides[index];
            if (side > pageSize) return 0;
            bool placed = false;
            for (Shelf& shelf : shelves){
                if (shelf.height >= side && shelf.end + side <= pageSize){
                    page[index] = shelf.page;
                    x[index] = shelf.end;
                    y[index] = shelf.y;
                    shelf.end += side;
                    placed = true;
                    break;
                }
            }
            for (int p = 0; !placed && p < (int)pageHeight.size(); p++){
                if (pageHeight[p] + side <= pageSize){
                    shelves.push_back({p, pageHeight[p], side, side});
                    page[index] = p;
                    x[index] = 0;
                    y[index] = pageHeight[p];
                    pageHeight[p] += side;
                    placed = true;
                }
            }
            if (!placed){
                if ((int)pageHeight.size() >= bakedlighting::MAX_PAGES) return 0;
                const int p = (int)pageHeight.size();
                pageHeight.push_back(side);
                shelves.push_back({p, 0, side, side});
                page[index] = p;
                x[index] = 0;
                y[index] = 0;
            }
        }
        return std::max(1, (int)pageHeight.size());
    }

    bool packReceivers(std::vector<Receiver>& receivers, int maxAtlasSize, int& pageSize, int& pageCount){
        pageSize = 0;
        pageCount = 0;
        if (receivers.empty()) return true;
        std::vector<int> sides;
        int largest = 0;
        for (const Receiver& receiver : receivers){
            sides.push_back(receiver.blockSide());
            largest = std::max(largest, receiver.blockSide());
        }
        std::vector<int> page, x, y;
        int size = 16;
        while (size < largest) size *= 2;
        int pages = 0;
        for (; size < maxAtlasSize; size *= 2){
            pages = packBlocks(sides, size, page, x, y);
            if (pages == 1) break;
        }
        if (size >= maxAtlasSize){
            size = maxAtlasSize;
            pages = packBlocks(sides, size, page, x, y);
        }
        if (pages == 0) return false;
        for (size_t r = 0; r < receivers.size(); r++){
            receivers[r].page = page[r];
            receivers[r].x = x[r];
            receivers[r].y = y[r];
        }
        pageSize = size;
        pageCount = pages;
        return true;
    }

    float largestFittingDensity(const LightBakeInput& input, const std::vector<Receiver>& receivers){
        auto fits = [&](float density){
            std::vector<int> sides;
            for (const Receiver& receiver : receivers){
                const LightBakeContributor& contributor = input.contributors[receiver.contributor];
                sides.push_back(receiverSize(receiver.area, density, contributor.lightmapScale, contributor.lightmapUvLevels,
                                             input.settings.maxAtlasSize) + 2 * bakedlighting::RECEIVER_PADDING);
            }
            std::vector<int> page, x, y;
            return packBlocks(sides, input.settings.maxAtlasSize, page, x, y) > 0;
        };
        if (!fits(bakedlighting::MIN_TEXELS_PER_METER)) return 0.0f;
        float lo = bakedlighting::MIN_TEXELS_PER_METER, hi = input.settings.texelsPerMeter;
        for (int iteration = 0; iteration < 24; iteration++){
            const float mid = 0.5f * (lo + hi);
            (fits(mid) ? lo : hi) = mid;
        }
        // to a tenth, down until it fits (the ceil of R20 makes the fit step, not slope)
        float suggestion = std::floor(lo * 10.0f) / 10.0f;
        while (suggestion > bakedlighting::MIN_TEXELS_PER_METER && !fits(suggestion)) suggestion -= 0.1f;
        return std::max(suggestion, bakedlighting::MIN_TEXELS_PER_METER);
    }

}
