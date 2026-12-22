// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Whether a mesh's second UV set can hold baked lighting (docs/specs/S105-baked-dynamic-lighting.md
// R15): it is valid when every triangle lies inside [0,1]² and no two triangles overlap. The bake
// gives each receiver its own square, so the set is checked as one square per mesh, over every
// triangle submesh. Triangles with no area in UV space cover no texel and are left out.
// What the baker, the Mesh Inspector's help box and the findings call; pure, any thread.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine {
    struct MeshComponent;
}

namespace jasperengine::editor {

    enum class LightmapUvProblem : uint8_t {
        None,
        Missing,            // no second UV set (or a submesh without one)
        OutsideUnitSquare,  // a coordinate below 0 or above 1
        Overlapping,        // two triangles cover the same texels
    };

    // "none", "missing", "outside_unit_square", "overlapping"
    const char* lightmapUvProblemName(LightmapUvProblem problem);

    struct LightmapUvCheck {
        LightmapUvProblem problem = LightmapUvProblem::None;
        // the first triangle at fault, as an index into the triangle list, and for Overlapping the
        // triangle it overlaps
        size_t triangle = 0;
        size_t other = 0;

        bool valid() const { return problem == LightmapUvProblem::None; }
        // why it is not valid, as a sentence ("" when it is)
        std::string reason() const;
    };

    // R15's rule over a triangle list (`uvs`: two floats per vertex). An index past the
    // vertices is Missing.
    LightmapUvCheck checkLightmapUvs(const std::vector<float>& uvs, const std::vector<uint32_t>& indices);

    // A mesh's second UV set (TEXCOORD_1, the engine's TEXCOORD2) and the triangles of its
    // triangle-list submeshes, each submesh's vertices after the previous one's. False when a
    // triangle submesh has no second set or its geometry cannot be read on the CPU.
    bool readLightmapUvs(const MeshComponent& mesh, std::vector<float>& uvs, std::vector<uint32_t>& indices);
    // readLightmapUvs, then checkLightmapUvs (Missing when it cannot be read)
    LightmapUvCheck checkLightmapUvs(const MeshComponent& mesh);

    // The smallest gap between two charts (sets of triangles joined by a shared vertex or UV
    // point), as a share of the square's side; `limit` when none is closer than that. 2 texels
    // at a 64-texel square is 2/64.
    float lightmapChartGap(const std::vector<float>& uvs, const std::vector<uint32_t>& indices, float limit);

}
