// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Generate Lightmap UVs (docs/specs/S105-baked-dynamic-lighting.md R15): one mesh's triangles
// unwrapped by xatlas into one square of charts, the set the bake writes its texels for. The
// only user of xatlas (libs/xatlas, editor only).
//   - Every triangle lies inside [0,1]² and no two overlap.
//   - Charts are kLightmapChartPadding apart: 2 texels at the smallest square a receiver gets
//     (64 texels; R20 gives each mesh its own square), so a bilinear tap of one chart never
//     reads its neighbour's texels at any bake size.
//   - Values sit on the 16-bit grid (k / 65535): the cook stores them that way in every family.
//   - The same input gives the same bytes: xatlas runs on one thread with fixed options.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {

    // the gap between two charts, as a share of the square's side
    inline constexpr float kLightmapChartPadding = 2.0f / 64.0f;

    // one primitive of the mesh: float positions (3 per vertex) and its triangle list
    struct LightmapUnwrapPrimitive {
        const float* positions = nullptr;
        size_t vertexCount = 0;
        const uint32_t* indices = nullptr;
        size_t indexCount = 0;
    };

    // The primitives of one mesh in one atlas. `cornerUvs[p]` gets two floats per entry of
    // primitive p's index list; a triangle xatlas leaves out (no area) gets one point for its
    // three corners. False with the reason when xatlas refuses the input.
    bool unwrapLightmapUvs(const std::vector<LightmapUnwrapPrimitive>& primitives, std::vector<std::vector<float>>& cornerUvs,
                           std::string& error);

}
