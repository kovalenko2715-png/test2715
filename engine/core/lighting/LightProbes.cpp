// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "lighting/LightProbes.h"

#include <algorithm>
#include <cmath>

namespace jasperengine::lightprobes {

int64_t Index::key(int x, int y, int z) const{
    // 21 bits a coordinate: a reach of 0.5 m holds a million metres
    const int64_t mask = (1 << 21) - 1;
    return ((int64_t)(x & mask) << 42) | ((int64_t)(y & mask) << 21) | (int64_t)(z & mask);
}

int Index::cellOf(float value) const{
    return (int)std::floor(value / reach);
}

void Index::clear(){
    cells.clear();
    spacing = 0.0f;
    reach = 0.0f;
}

void Index::build(const std::vector<BakedLightProbe>& probes, float probeSpacing){
    clear();
    if (probes.empty() || !(probeSpacing > 0.0f))
        return;
    spacing = probeSpacing;
    reach = 2.0f * probeSpacing;
    for (uint32_t i = 0; i < (uint32_t)probes.size(); i++){
        const Vector3& p = probes[i].position;
        cells[key(cellOf(p.x), cellOf(p.y), cellOf(p.z))].push_back(i);
    }
}

bool Index::blend(const std::vector<BakedLightProbe>& probes, const Vector3& at, Blend& out,
                  const std::vector<uint8_t>* removed, int64_t exclude) const{
    out = Blend();
    if (cells.empty())
        return false;
    // every probe in reach, weighted so a probe's weight falls to zero at the edge of reach: a point
    // moving through the grid sees each probe enter and leave the blend smoothly (no nearest-N set)
    const float reach2 = reach * reach;
    const double softening = (double)(0.1f * spacing) * (double)(0.1f * spacing);
    const int cx = cellOf(at.x), cy = cellOf(at.y), cz = cellOf(at.z);
    double total = 0.0, windows = 0.0;
    double sh[3][4] = {};
    double sky = 0.0;
    struct Top {
        double weight;
        uint32_t probe;
    };
    Top top[bakedlighting::PROBE_BLEND_COUNT];
    int topCount = 0;
    for (int dz = -1; dz <= 1; dz++){
        for (int dy = -1; dy <= 1; dy++){
            for (int dx = -1; dx <= 1; dx++){
                auto found = cells.find(key(cx + dx, cy + dy, cz + dz));
                if (found == cells.end())
                    continue;
                for (uint32_t index : found->second){
                    if ((int64_t)index == exclude || (removed && index < removed->size() && (*removed)[index]))
                        continue;
                    const Vector3 d = probes[index].position - at;
                    const float distance2 = d.x * d.x + d.y * d.y + d.z * d.z;
                    if (distance2 >= reach2)
                        continue;
                    const double fall = 1.0 - (double)distance2 / (double)reach2;
                    const double window = fall * fall;
                    const double w = window / ((double)distance2 + softening);
                    windows += window;
                    total += w;
                    const BakedLightProbe& probe = probes[index];
                    for (int c = 0; c < 3; c++){
                        sh[c][0] += w * probe.sh[c].x;
                        sh[c][1] += w * probe.sh[c].y;
                        sh[c][2] += w * probe.sh[c].z;
                        sh[c][3] += w * probe.sh[c].w;
                    }
                    sky += w * probe.skyVisibility;
                    // the heaviest few, for the report (ties by index: the same everywhere)
                    const Top candidate{w, index};
                    constexpr int last = bakedlighting::PROBE_BLEND_COUNT - 1;
                    auto heavier = [](const Top& a, const Top& b){ return a.weight != b.weight ? a.weight > b.weight : a.probe < b.probe; };
                    if (topCount > last && !heavier(candidate, top[last]))
                        continue;
                    int slot = topCount > last ? last : topCount++;
                    while (slot > 0 && slot <= last && heavier(candidate, top[slot - 1])){
                        top[slot] = top[slot - 1];
                        slot--;
                    }
                    top[slot] = candidate;
                }
            }
        }
    }
    if (!(total > 0.0))
        return false;
    for (int c = 0; c < 3; c++)
        out.sh[c] = Vector4((float)(sh[c][0] / total), (float)(sh[c][1] / total), (float)(sh[c][2] / total), (float)(sh[c][3] / total));
    out.skyVisibility = (float)(sky / total);
    // the blend fades to the caller's fallback as the last probes leave reach (a group's edge)
    out.coverage = (float)std::min(1.0, windows / COVERAGE_FULL);
    out.count = topCount;
    for (int k = 0; k < topCount; k++){
        out.probes[k] = top[k].probe;
        out.weights[k] = (float)(top[k].weight / total);
    }
    return true;
}

void fade(const Blend& blend, const Vector4 fallback[3], Vector4 out[3]){
    const float a = std::clamp(blend.coverage, 0.0f, 1.0f);
    for (int c = 0; c < 3; c++)
        out[c] = blend.sh[c] * a + fallback[c] * (1.0f - a);
}

}
