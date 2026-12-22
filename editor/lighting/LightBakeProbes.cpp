// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The light baker's probe phase (docs/specs/baked-probes-and-indirect.md R12-R15): candidates on a
// sparse grid over the contributors and in the Light Probe Groups, those inside geometry dropped,
// each traced over the sphere into an L1 SH, then pruned where the remaining neighbours' blend
// (lightprobes::Index, the run time's) gives the same light, there and at every place pruned before. Deterministic: grid order, hashes of
// the probe's index, and a pruning order that is the candidates'.

#include "lighting/LightBakeInternal.h"

#include "lighting/LightProbes.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace jasperengine::editor::lightbake {

    namespace {

        // rays a candidate casts to tell whether it is inside geometry (R13)
        constexpr int PROBE_INSIDE_RAYS = 64;
        constexpr float PROBE_INSIDE_FRACTION = 0.25f;
        // R15: the light a pruned probe's place keeps, relative and absolute
        constexpr float PROBE_PRUNE_RELATIVE = 0.05f;
        constexpr float PROBE_PRUNE_ABSOLUTE = 0.002f;
        // the automatic grid's top: this far above the contributors' bounds
        constexpr float PROBE_GRID_LIFT = 0.5f;

        int probeAxisCount(float size, float spacing){
            return std::max(1, (int)std::ceil(std::max(size, 0.0f) / spacing - 1e-4f));
        }

        // nodes at the centres of n cells over [lo, hi] on each axis
        void probeGrid(const Vector3& lo, const Vector3& hi, float spacing, bool group, std::vector<BakedLightProbe>& out){
            const int nx = probeAxisCount(hi.x - lo.x, spacing);
            const int ny = probeAxisCount(hi.y - lo.y, spacing);
            const int nz = probeAxisCount(hi.z - lo.z, spacing);
            const Vector3 cell((hi.x - lo.x) / (float)nx, (hi.y - lo.y) / (float)ny, (hi.z - lo.z) / (float)nz);
            for (int k = 0; k < nz; k++){
                for (int j = 0; j < ny; j++){
                    for (int i = 0; i < nx; i++){
                        BakedLightProbe probe;
                        probe.position = Vector3(lo.x + ((float)i + 0.5f) * cell.x, lo.y + ((float)j + 0.5f) * cell.y, lo.z + ((float)k + 0.5f) * cell.z);
                        probe.group = group;
                        out.push_back(probe);
                    }
                }
            }
        }

        uint64_t probeGridCount(const Vector3& lo, const Vector3& hi, float spacing){
            return (uint64_t)probeAxisCount(hi.x - lo.x, spacing) * (uint64_t)probeAxisCount(hi.y - lo.y, spacing) *
                   (uint64_t)probeAxisCount(hi.z - lo.z, spacing);
        }

        bool probeLightClose(const Vector3& a, const Vector3& b){
            const float x[3] = {a.x, a.y, a.z}, y[3] = {b.x, b.y, b.z};
            for (int c = 0; c < 3; c++){
                const float tolerance = std::max(PROBE_PRUNE_RELATIVE * std::max(std::fabs(x[c]), std::fabs(y[c])), PROBE_PRUNE_ABSOLUTE);
                if (std::fabs(x[c] - y[c]) > tolerance) return false;
            }
            return true;
        }

    }

    bool contributorBounds(const LightBakeInput& input, Vector3& boxMin, Vector3& boxMax){
        bool any = false;
        for (const LightBakeContributor& contributor : input.contributors){
            for (const LightBakeSubmesh& submesh : contributor.submeshes){
                for (uint32_t index : submesh.indices){
                    if (index >= contributor.positions.size()) continue;
                    const Vector3 p = transformPoint(contributor.worldTransform, contributor.positions[index]);
                    if (!any){
                        boxMin = p;
                        boxMax = p;
                        any = true;
                    }else{
                        boxMin = Vector3(std::min(boxMin.x, p.x), std::min(boxMin.y, p.y), std::min(boxMin.z, p.z));
                        boxMax = Vector3(std::max(boxMax.x, p.x), std::max(boxMax.y, p.y), std::max(boxMax.z, p.z));
                    }
                }
            }
        }
        return any;
    }

    bool placeProbes(const LightBakeInput& input, std::vector<BakedLightProbe>& candidates, float& spacing, std::vector<Entity>& overMax){
        candidates.clear();
        overMax.clear();
        const BakedLightingSettings& settings = input.settings;
        spacing = 0.0f;
        if (settings.lightProbes == LightProbeBakeMode::OFF) return true;

        // the groups first (never thinned), then the automatic grid in what the cap leaves
        uint64_t groupCount = 0;
        for (const LightBakeProbeGroup& group : input.probeGroups){
            const float g = std::max(group.spacing, 0.25f);
            groupCount += probeGridCount(group.boxMin, group.boxMax, g);
            spacing = std::max(spacing, g);
        }
        const uint64_t cap = (uint64_t)std::max(settings.maxProbes, 1);
        if (groupCount > cap){
            for (const LightBakeProbeGroup& group : input.probeGroups) overMax.push_back(group.entity);
            std::sort(overMax.begin(), overMax.end());
            return false;
        }
        std::vector<BakedLightProbe> automatic;
        if (settings.lightProbes == LightProbeBakeMode::AUTO){
            Vector3 lo, hi;
            if (contributorBounds(input, lo, hi)){
                hi.y += PROBE_GRID_LIFT;
                float s = std::max(settings.probeSpacing, bakedlighting::MIN_PROBE_SPACING);
                while (groupCount + probeGridCount(lo, hi, s) > cap && s < 1.0e6f) s *= 2.0f;
                if (groupCount + probeGridCount(lo, hi, s) <= cap){
                    probeGrid(lo, hi, s, false, automatic);
                    spacing = s;
                }
            }
        }
        candidates = std::move(automatic);
        for (const LightBakeProbeGroup& group : input.probeGroups){
            probeGrid(group.boxMin, group.boxMax, std::max(group.spacing, 0.25f), true, candidates);
        }
        if (spacing <= 0.0f && !candidates.empty()) spacing = std::max(settings.probeSpacing, bakedlighting::MIN_PROBE_SPACING);
        return true;
    }

    bool bakeLightProbes(const LightBakeInput& input, const Occluders& occluders, const ParallelFn& parallel, ProbeBake& out,
                         std::vector<Entity>& overMax, std::atomic<uint64_t>& rays){
        out = ProbeBake();
        std::vector<BakedLightProbe> candidates;
        float spacing = 0.0f;
        if (!placeProbes(input, candidates, spacing, overMax) || candidates.empty()){
            out.spacing = candidates.empty() ? 0.0f : spacing;
            return true;
        }

        // R13: a candidate whose rays meet mostly back faces is inside a solid
        std::vector<uint8_t> inside(candidates.size(), 0);
        if (!parallel(candidates.size(), [&](size_t c){
                const uint64_t seed = mixBakeSeed(0x50524F42ull, (uint64_t)c);
                const float turn = hashUnit01(seed, 0);
                int back = 0;
                uint64_t count = 0;
                for (int k = 0; k < PROBE_INSIDE_RAYS; k++){
                    Occluders::Hit hit;
                    count++;
                    if (occluders.closest(candidates[c].position, sphereDirection(k, PROBE_INSIDE_RAYS, turn), 1.0e30f, hit) && hit.backFace) back++;
                }
                rays.fetch_add(count, std::memory_order_relaxed);
                inside[c] = (float)back > PROBE_INSIDE_FRACTION * (float)PROBE_INSIDE_RAYS ? 1 : 0;
            })){
            return false;
        }
        std::vector<BakedLightProbe> kept;
        for (size_t c = 0; c < candidates.size(); c++){
            if (inside[c]) out.dropped++;
            else kept.push_back(candidates[c]);
        }

        // R14: the light over the sphere, projected to the SH every lit shader takes
        const int count = std::max(input.settings.skySamples, bakedlighting::MIN_SKY_SAMPLES) * 2;
        const int bounces = std::clamp(input.settings.indirectBounces, 0, bakedlighting::MAX_INDIRECT_BOUNCES);
        // every light's bounce too (R14, R63), at its bake-time colour and intensity: a probe has no
        // per-light channel. Not its direct light: a mesh the probes light is lit by the lights itself
        const std::vector<TracerLight> lights = tracerLightsOf(input, nullptr);
        const PathTracer tracer(input.sky, occluders, &lights);
        if (!parallel(kept.size(), [&](size_t p){
                BakedLightProbe& probe = kept[p];
                const uint64_t seed = mixBakeSeed(0x53484C31ull, (uint64_t)p);
                const float turn = hashUnit01(seed, 0);
                std::vector<Vector3> directions((size_t)count), radiance((size_t)count);
                int open = 0;
                uint64_t count64 = 0;
                for (int i = 0; i < count; i++){
                    directions[(size_t)i] = sphereDirection(i, count, turn);
                    bool escaped = false;
                    radiance[(size_t)i] = tracer.radiance(probe.position, directions[(size_t)i], bounces, mixBakeSeed(seed, (uint64_t)i + 3u), &escaped, count64);
                    if (escaped) open++;
                }
                projectSh(radiance, directions, probe.sh);
                probe.skyVisibility = (float)open / (float)count;
                rays.fetch_add(count64, std::memory_order_relaxed);
            })){
            return false;
        }

        // R15: in order, an automatic probe goes when its remaining neighbours' blend gives its light at
        // the six axis normals, and every place pruned before it near it still gets its own light
        lightprobes::Index index;
        index.build(kept, spacing);
        const float reach = index.getReach();
        std::vector<uint8_t> removed(kept.size(), 0);
        std::unordered_map<int64_t, std::vector<uint32_t>> prunedCells;
        auto cellKey = [](int x, int y, int z){
            const int64_t mask = (1 << 21) - 1;
            return ((int64_t)(x & mask) << 42) | ((int64_t)(y & mask) << 21) | (int64_t)(z & mask);
        };
        auto cellOf = [reach](float value){ return (int)std::floor(value / reach); };
        const Vector3 axes[6] = {Vector3(1, 0, 0), Vector3(-1, 0, 0), Vector3(0, 1, 0), Vector3(0, -1, 0), Vector3(0, 0, 1), Vector3(0, 0, -1)};
        auto keepsItsLight = [&](size_t q){
            lightprobes::Blend blend;
            // (in full: a place the blend fades out at would take the scene ambient)
            if (!index.blend(kept, kept[q].position, blend, &removed) || blend.coverage < 1.0f) return false;
            for (const Vector3& n : axes){
                if (!probeLightClose(bakedlighting::evaluateSh(blend.sh, n), bakedlighting::evaluateSh(kept[q].sh, n))) return false;
            }
            return true;
        };
        for (size_t p = 0; p < kept.size() && reach > 0.0f; p++){
            if (kept[p].group) continue;
            removed[p] = 1;
            bool keeps = keepsItsLight(p);
            const Vector3& at = kept[p].position;
            const int cx = cellOf(at.x), cy = cellOf(at.y), cz = cellOf(at.z);
            for (int dz = -1; dz <= 1 && keeps; dz++){
                for (int dy = -1; dy <= 1 && keeps; dy++){
                    for (int dx = -1; dx <= 1 && keeps; dx++){
                        const auto found = prunedCells.find(cellKey(cx + dx, cy + dy, cz + dz));
                        if (found == prunedCells.end()) continue;
                        for (uint32_t q : found->second){
                            const Vector3 d = kept[q].position - at;
                            if (d.x * d.x + d.y * d.y + d.z * d.z >= reach * reach) continue;
                            if (!keepsItsLight(q)){
                                keeps = false;
                                break;
                            }
                        }
                    }
                }
            }
            if (!keeps){
                removed[p] = 0;
                continue;
            }
            prunedCells[cellKey(cx, cy, cz)].push_back((uint32_t)p);
            out.pruned++;
        }
        for (size_t p = 0; p < kept.size(); p++){
            if (!removed[p]) out.probes.push_back(kept[p]);
        }
        out.spacing = spacing;
        return true;
    }

}
