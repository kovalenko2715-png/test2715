// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LightmapUvCheck.h"

#include "component/MeshComponent.h"
#include "subsystem/VertexColorSceneDetail.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    using LmcPoint = std::array<float, 2>;

    struct LmcTriangle {
        LmcPoint p[3];
        float lo[2], hi[2];
        bool degenerate = false;
    };

    // shared edges and corners touch without overlapping: a projection gap of this much or less
    // separates two triangles
    constexpr float kLmcTouch = 1e-7f;
    constexpr float kLmcMinArea = 1e-12f;

    LmcTriangle lmcTriangle(const std::vector<float>& uvs, const uint32_t* corners){
        LmcTriangle t;
        for (int k = 0; k < 3; k++){
            t.p[k] = {uvs[(size_t)corners[k] * 2], uvs[(size_t)corners[k] * 2 + 1]};
        }
        for (int c = 0; c < 2; c++){
            t.lo[c] = std::min({t.p[0][c], t.p[1][c], t.p[2][c]});
            t.hi[c] = std::max({t.p[0][c], t.p[1][c], t.p[2][c]});
        }
        const float area = (t.p[1][0] - t.p[0][0]) * (t.p[2][1] - t.p[0][1]) - (t.p[2][0] - t.p[0][0]) * (t.p[1][1] - t.p[0][1]);
        t.degenerate = std::fabs(area) <= kLmcMinArea;
        return t;
    }

    // separating axis: the two interiors share area
    bool lmcOverlap(const LmcTriangle& a, const LmcTriangle& b){
        const LmcTriangle* both[2] = {&a, &b};
        for (const LmcTriangle* owner : both){
            for (int e = 0; e < 3; e++){
                const LmcPoint& p0 = owner->p[e];
                const LmcPoint& p1 = owner->p[(e + 1) % 3];
                const float nx = p0[1] - p1[1], ny = p1[0] - p0[0];
                float aLo = std::numeric_limits<float>::max(), aHi = -aLo, bLo = aLo, bHi = -aLo;
                for (int k = 0; k < 3; k++){
                    const float pa = a.p[k][0] * nx + a.p[k][1] * ny;
                    const float pb = b.p[k][0] * nx + b.p[k][1] * ny;
                    aLo = std::min(aLo, pa); aHi = std::max(aHi, pa);
                    bLo = std::min(bLo, pb); bHi = std::max(bHi, pb);
                }
                const float scale = std::sqrt(nx * nx + ny * ny);
                if (aHi <= bLo + kLmcTouch * scale || bHi <= aLo + kLmcTouch * scale)
                    return false;
            }
        }
        return true;
    }

    float lmcPointSegment(const LmcPoint& p, const LmcPoint& a, const LmcPoint& b){
        const float dx = b[0] - a[0], dy = b[1] - a[1];
        const float length = dx * dx + dy * dy;
        float t = length > 0.0f ? ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        const float x = a[0] + t * dx - p[0], y = a[1] + t * dy - p[1];
        return std::sqrt(x * x + y * y);
    }

    float lmcDistance(const LmcTriangle& a, const LmcTriangle& b){
        if (!a.degenerate && !b.degenerate && lmcOverlap(a, b))
            return 0.0f;
        float best = std::numeric_limits<float>::max();
        for (int k = 0; k < 3; k++){
            for (int e = 0; e < 3; e++){
                best = std::min(best, lmcPointSegment(a.p[k], b.p[e], b.p[(e + 1) % 3]));
                best = std::min(best, lmcPointSegment(b.p[k], a.p[e], a.p[(e + 1) % 3]));
            }
        }
        return best;
    }

    // a uniform grid over [0,1]²: each triangle in the cells its box (grown by `grow`) covers.
    // `visit` sees each pair once, in the first cell both boxes share
    template<class Visit>
    bool lmcPairs(const std::vector<LmcTriangle>& triangles, float grow, int cells, Visit&& visit){
        cells = std::max(cells, 1);
        auto cellOf = [&](float v){ return std::clamp((int)std::floor(v * (float)cells), 0, cells - 1); };
        std::vector<std::vector<uint32_t>> grid((size_t)cells * (size_t)cells);
        for (uint32_t t = 0; t < triangles.size(); t++){
            const LmcTriangle& tri = triangles[t];
            // A whole UV set can collapse to one point. Those faces can matter
            // to chart distance, but cannot overlap in the zero-growth check.
            if (grow == 0.0f && tri.degenerate) continue;
            for (int y = cellOf(tri.lo[1] - grow); y <= cellOf(tri.hi[1] + grow); y++)
                for (int x = cellOf(tri.lo[0] - grow); x <= cellOf(tri.hi[0] + grow); x++)
                    grid[(size_t)y * (size_t)cells + (size_t)x].push_back(t);
        }
        for (int y = 0; y < cells; y++){
            for (int x = 0; x < cells; x++){
                const std::vector<uint32_t>& members = grid[(size_t)y * (size_t)cells + (size_t)x];
                for (size_t i = 0; i < members.size(); i++){
                    for (size_t j = i + 1; j < members.size(); j++){
                        const LmcTriangle& a = triangles[members[i]];
                        const LmcTriangle& b = triangles[members[j]];
                        if (cellOf(std::max(a.lo[0], b.lo[0]) - grow) != x || cellOf(std::max(a.lo[1], b.lo[1]) - grow) != y)
                            continue;
                        if (!visit(members[i], members[j]))
                            return false;
                    }
                }
            }
        }
        return true;
    }

}

const char* editor::lightmapUvProblemName(LightmapUvProblem problem){
    switch (problem){
        case LightmapUvProblem::Missing: return "missing";
        case LightmapUvProblem::OutsideUnitSquare: return "outside_unit_square";
        case LightmapUvProblem::Overlapping: return "overlapping";
        default: return "none";
    }
}

std::string LightmapUvCheck::reason() const{
    switch (problem){
        case LightmapUvProblem::Missing:
            return "it has no second UV set";
        case LightmapUvProblem::OutsideUnitSquare:
            return "triangle " + std::to_string(triangle) + " of its second UV set lies outside [0,1]";
        case LightmapUvProblem::Overlapping:
            return "triangles " + std::to_string(triangle) + " and " + std::to_string(other) + " of its second UV set overlap";
        default:
            return {};
    }
}

LightmapUvCheck editor::checkLightmapUvs(const std::vector<float>& uvs, const std::vector<uint32_t>& indices){
    LightmapUvCheck out;
    const size_t vertices = uvs.size() / 2;
    if (vertices == 0 || indices.size() < 3){
        out.problem = LightmapUvProblem::Missing;
        return out;
    }
    std::vector<LmcTriangle> triangles;
    triangles.reserve(indices.size() / 3);
    for (size_t t = 0; t + 2 < indices.size(); t += 3){
        if (indices[t] >= vertices || indices[t + 1] >= vertices || indices[t + 2] >= vertices){
            out.problem = LightmapUvProblem::Missing;
            out.triangle = t / 3;
            return out;
        }
        triangles.push_back(lmcTriangle(uvs, &indices[t]));
        const LmcTriangle& tri = triangles.back();
        if (!(tri.lo[0] >= 0.0f && tri.lo[1] >= 0.0f && tri.hi[0] <= 1.0f && tri.hi[1] <= 1.0f)){
            out.problem = LightmapUvProblem::OutsideUnitSquare;
            out.triangle = t / 3;
            return out;
        }
    }
    int cells = std::clamp((int)std::sqrt((double)triangles.size()), 1, 256);
    // UV0 may stack thousands of copies of the unit square. Keep the grid linear in
    // triangle count even for those inputs, before the first overlap can be reported.
    while (cells > 1){
        uint64_t entries = 0;
        for (const LmcTriangle& tri : triangles){
            const int width = 1 + (int)(tri.hi[0] * cells) - (int)(tri.lo[0] * cells);
            const int height = 1 + (int)(tri.hi[1] * cells) - (int)(tri.lo[1] * cells);
            entries += (uint64_t)width * (uint64_t)height;
        }
        if (entries <= 16ull * triangles.size()) break;
        cells /= 2;
    }
    lmcPairs(triangles, 0.0f, cells, [&](uint32_t a, uint32_t b){
        if (!lmcOverlap(triangles[a], triangles[b]))
            return true;
        out.problem = LightmapUvProblem::Overlapping;
        out.triangle = std::min(a, b);
        out.other = std::max(a, b);
        return false;
    });
    return out;
}

bool editor::readLightmapUvs(const MeshComponent& mesh, std::vector<float>& uvs, std::vector<uint32_t>& indices){
    namespace detail = vertexcolor::detail;
    uvs.clear();
    indices.clear();
    bool any = false;
    for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
        const Submesh& submesh = mesh.submeshes[s];
        if (submesh.primitiveType != PrimitiveType::TRIANGLES)
            continue;
        const uint32_t vertexCount = detail::submeshVertexCount(mesh, submesh);
        const detail::AttributeSource uv = detail::findAttribute(mesh, submesh, AttributeType::TEXCOORD2);
        std::vector<uint32_t> list;
        if (!uv || vertexCount == 0 || !detail::readSubmeshIndices(mesh, submesh, vertexCount, list))
            return false;
        const uint32_t base = (uint32_t)(uvs.size() / 2);
        uvs.resize(uvs.size() + (size_t)vertexCount * 2);
        float value[2];
        for (uint32_t v = 0; v < vertexCount; v++){
            if (!detail::readAttribute(uv, v, 2, value))
                return false;
            uvs[(size_t)(base + v) * 2] = value[0];
            uvs[(size_t)(base + v) * 2 + 1] = value[1];
        }
        for (uint32_t index : list)
            indices.push_back(base + index);
        any = true;
    }
    return any;
}

LightmapUvCheck editor::checkLightmapUvs(const MeshComponent& mesh){
    std::vector<float> uvs;
    std::vector<uint32_t> indices;
    if (!readLightmapUvs(mesh, uvs, indices)){
        LightmapUvCheck out;
        out.problem = LightmapUvProblem::Missing;
        return out;
    }
    return checkLightmapUvs(uvs, indices);
}

float editor::lightmapChartGap(const std::vector<float>& uvs, const std::vector<uint32_t>& indices, float limit){
    const size_t vertices = uvs.size() / 2;
    std::vector<LmcTriangle> triangles;
    std::vector<uint32_t> owner;      // each triangle's first index, for the charts
    for (size_t t = 0; t + 2 < indices.size(); t += 3){
        if (indices[t] >= vertices || indices[t + 1] >= vertices || indices[t + 2] >= vertices)
            continue;
        triangles.push_back(lmcTriangle(uvs, &indices[t]));
        owner.push_back((uint32_t)t);
    }
    // charts: triangles joined by a vertex, or by a UV point (an unwelded mesh's corners)
    std::vector<uint32_t> parent(triangles.size());
    for (uint32_t i = 0; i < parent.size(); i++) parent[i] = i;
    auto find = [&](uint32_t i){
        while (parent[i] != i){ parent[i] = parent[parent[i]]; i = parent[i]; }
        return i;
    };
    auto unite = [&](uint32_t a, uint32_t b){
        a = find(a); b = find(b);
        if (a != b) parent[std::max(a, b)] = std::min(a, b);
    };
    std::unordered_map<uint32_t, uint32_t> byVertex;
    std::unordered_map<uint64_t, uint32_t> byPoint;
    for (uint32_t t = 0; t < triangles.size(); t++){
        for (int k = 0; k < 3; k++){
            auto [vertex, newVertex] = byVertex.emplace(indices[owner[t] + (uint32_t)k], t);
            if (!newVertex) unite(t, vertex->second);
            uint32_t bits[2];
            std::memcpy(bits, triangles[t].p[k].data(), sizeof(bits));
            auto [point, newPoint] = byPoint.emplace(((uint64_t)bits[0] << 32) | bits[1], t);
            if (!newPoint) unite(t, point->second);
        }
    }
    float gap = limit;
    const int cells = std::clamp((int)std::floor(1.0f / std::max(limit, 1e-4f)), 1, 256);
    lmcPairs(triangles, limit * 0.5f, cells, [&](uint32_t a, uint32_t b){
        if (find(a) != find(b))
            gap = std::min(gap, lmcDistance(triangles[a], triangles[b]));
        return true;
    });
    return gap;
}
