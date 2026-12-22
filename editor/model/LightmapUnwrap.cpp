// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LightmapUnwrap.h"

#include "xatlas.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // xatlas packs in texels: the square it packs into, and the padding that is
    // kLightmapChartPadding of it, one texel more for its conservative rasterisation
    constexpr uint32_t kUnwrapPackResolution = 512;
    constexpr uint32_t kUnwrapPackPadding = (uint32_t)(kLightmapChartPadding * (float)kUnwrapPackResolution) + 1;
    // each retry shrinks the charts this much when they do not fit one square
    constexpr float kUnwrapShrink = 0.85f;
    constexpr int kUnwrapPackAttempts = 40;

    struct UnwrapAtlasDeleter {
        void operator()(xatlas::Atlas* atlas) const { xatlas::Destroy(atlas); }
    };

    float unwrapOnSixteenBits(float value){
        return (float)std::lround(std::clamp(value, 0.0f, 1.0f) * 65535.0f) / 65535.0f;
    }

}

bool editor::unwrapLightmapUvs(const std::vector<LightmapUnwrapPrimitive>& primitives, std::vector<std::vector<float>>& cornerUvs,
                               std::string& error){
    cornerUvs.assign(primitives.size(), {});
    // its warnings would go to stdout; set once, before any cook reads it
    static std::once_flag quiet;
    std::call_once(quiet, [](){ xatlas::SetPrint(nullptr, false); });

    std::unique_ptr<xatlas::Atlas, UnwrapAtlasDeleter> atlas(xatlas::Create());
    bool anyTriangle = false;
    for (const LightmapUnwrapPrimitive& primitive : primitives){
        xatlas::MeshDecl decl;
        decl.vertexPositionData = primitive.positions;
        decl.vertexCount = (uint32_t)primitive.vertexCount;
        decl.vertexPositionStride = sizeof(float) * 3;
        decl.indexData = primitive.indices;
        decl.indexCount = (uint32_t)primitive.indexCount;
        decl.indexFormat = xatlas::IndexFormat::UInt32;
        const xatlas::AddMeshError added = xatlas::AddMesh(atlas.get(), decl, (uint32_t)primitives.size());
        if (added != xatlas::AddMeshError::Success){
            error = std::string("xatlas refused the triangles: ") + xatlas::StringForEnum(added);
            return false;
        }
        anyTriangle = anyTriangle || primitive.indexCount >= 3;
    }
    if (!anyTriangle)
        return true;

    xatlas::ComputeCharts(atlas.get(), xatlas::ChartOptions());
    xatlas::PackOptions pack;
    pack.resolution = kUnwrapPackResolution;
    pack.padding = kUnwrapPackPadding;
    xatlas::PackCharts(atlas.get(), pack);
    // one square: shrink the charts until they fit it
    for (int attempt = 0; atlas->atlasCount > 1 && attempt < kUnwrapPackAttempts; attempt++){
        pack.texelsPerUnit = atlas->texelsPerUnit * kUnwrapShrink;
        xatlas::PackCharts(atlas.get(), pack);
    }
    if (atlas->atlasCount > 1 || atlas->meshCount != primitives.size()){
        error = "xatlas could not pack the charts into one square";
        return false;
    }
    // square texels: both axes over the larger side
    const float side = (float)std::max(atlas->width, atlas->height);
    if (side <= 0.0f){
        error = "xatlas made an empty atlas";
        return false;
    }

    for (size_t p = 0; p < primitives.size(); p++){
        const xatlas::Mesh& mesh = atlas->meshes[p];
        if (mesh.indexCount != primitives[p].indexCount){
            error = "xatlas changed a primitive's triangle count";
            return false;
        }
        std::vector<float>& out = cornerUvs[p];
        out.resize((size_t)mesh.indexCount * 2);
        for (uint32_t t = 0; t + 2 < mesh.indexCount; t += 3){
            const xatlas::Vertex* corners[3] = {&mesh.vertexArray[mesh.indexArray[t]], &mesh.vertexArray[mesh.indexArray[t + 1]],
                                                &mesh.vertexArray[mesh.indexArray[t + 2]]};
            // a triangle with a corner in no chart (no area) collapses onto one that is, so it
            // covers no texel another triangle owns
            const xatlas::Vertex* anchor = nullptr;
            bool whole = true;
            for (const xatlas::Vertex* corner : corners){
                if (corner->chartIndex >= 0 && !anchor) anchor = corner;
                whole = whole && corner->chartIndex >= 0;
            }
            for (int k = 0; k < 3; k++){
                const xatlas::Vertex* corner = whole ? corners[k] : anchor;
                const float u = corner ? corner->uv[0] / side : 0.0f;
                const float v = corner ? corner->uv[1] / side : 0.0f;
                out[(size_t)(t + (uint32_t)k) * 2] = unwrapOnSixteenBits(u);
                out[(size_t)(t + (uint32_t)k) * 2 + 1] = unwrapOnSixteenBits(v);
            }
        }
    }
    return true;
}
