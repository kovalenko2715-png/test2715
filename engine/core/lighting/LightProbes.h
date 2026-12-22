// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHTPROBES_H
#define LIGHTPROBES_H

// Light probes at run time (docs/specs/baked-probes-and-indirect.md R17): a renderer blends every probe
// within reach of a point (twice the bake's spacing), weighted (1 - d^2/R^2)^2 / (d^2 + (0.1 spacing)^2):
// a weight falls to zero at the edge of reach, so the blend is continuous as the point moves, and it
// fades to the caller's fallback (the scene ambient) as the last probes leave reach. The editor's bake
// prunes with the same blend (R15). Pure CPU data: no GPU, uniform or variant.

#include "Export.h"
#include "lighting/BakedLightingData.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace jasperengine::lightprobes {

    struct Blend {
        Vector4 sh[3];                  // the blended SH (BakedLightProbe's convention)
        float skyVisibility = 1.0f;
        // how much of the result is the probes' (1 inside a grid; down to 0 as the last probes leave
        // reach): fade() mixes the rest from the fallback
        float coverage = 0.0f;
        int count = 0;                  // the heaviest probes listed below (up to PROBE_BLEND_COUNT)
        uint32_t probes[bakedlighting::PROBE_BLEND_COUNT] = {};
        float weights[bakedlighting::PROBE_BLEND_COUNT] = {};   // normalised over every probe in reach
    };

    // the summed edge windows at which a blend counts in full (about one probe at half the reach)
    constexpr double COVERAGE_FULL = 0.5;

    // the blend faded to the fallback by its coverage
    JASPERENGINE_API void fade(const Blend& blend, const Vector4 fallback[3], Vector4 out[3]);

    // A uniform grid over the probes' positions, cells of the blend's reach
    class JASPERENGINE_API Index {
    public:
        void build(const std::vector<BakedLightProbe>& probes, float spacing);
        void clear();
        bool empty() const { return cells.empty(); }
        float getReach() const { return reach; }

        // The blend at `at` (out.sh the probes' alone, out.coverage how much of it counts); false (and
        // `out` the zero SH) when no probe is in reach. `removed`
        // (optional, one byte a probe) and `exclude` leave probes out (the bake's pruning)
        bool blend(const std::vector<BakedLightProbe>& probes, const Vector3& at, Blend& out,
                   const std::vector<uint8_t>* removed = nullptr, int64_t exclude = -1) const;

    private:
        float spacing = 0.0f;
        float reach = 0.0f;
        std::unordered_map<int64_t, std::vector<uint32_t>> cells;

        int64_t key(int x, int y, int z) const;
        int cellOf(float value) const;
    };

}

#endif
