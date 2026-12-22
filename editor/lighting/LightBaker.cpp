// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The light baker (docs/specs/S105-baked-dynamic-lighting.md R19-R26, R28, R37, R46-R48, and
// docs/specs/baked-probes-and-indirect.md R6-R9, R12-R15, R24-R25, R30-R34). Every
// value written is a function of its texel, light and the input alone: samples come from hashes
// seeded by the receiver's entity, submesh, texel and the light's entity, sums are of integers or
// run in a fixed order inside one unit of work, so the bytes do not depend on the worker count.

#include "lighting/LightBaker.h"

#include "lighting/LightBakeInternal.h"

#include "jobs/JobSystem.h"
#include "math/HashRandom.h"
#include "texture/TexturePrepare.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <numeric>
#include <set>

namespace jasperengine::editor {

    const char* lightBakePhaseName(LightBakePhase phase){
        switch (phase){
            case LightBakePhase::COLLECT: return "collect";
            case LightBakePhase::PACK: return "pack";
            case LightBakePhase::DIRECT: return "direct";
            case LightBakePhase::DEPTH_TILES: return "depth tiles";
            case LightBakePhase::BOUNCE: return "bounce";
            case LightBakePhase::WRITE: return "write";
            case LightBakePhase::INDIRECT: return "indirect";
            case LightBakePhase::PROBES: return "probes";
            case LightBakePhase::REFLECTION_PROBES: return "reflection probes";
        }
        return "";
    }

}

namespace jasperengine::editor::lightbake {

    namespace {

        constexpr float BAKER_PI = 3.14159265358979f;
        // texels a bounce sample stands for, per axis (R46)
        constexpr int BOUNCE_STEP = 4;

        uint64_t mixSeed(uint64_t a, uint64_t b){
            uint64_t x = a * 0x9E3779B97F4A7C15ull ^ (b + 0x7F4A7C159E3779B9ull + (a << 6) + (a >> 2));
            x ^= x >> 31;
            x *= 0xBF58476D1CE4E5B9ull;
            x ^= x >> 29;
            return x;
        }

        float unit(uint64_t seed, int64_t index){
            return (float)hashUnit(seed, index);
        }

        float maxAbs(const Vector3& p){
            return std::max({std::fabs(p.x), std::fabs(p.y), std::fabs(p.z)});
        }

        // the ray offset of a surface point: half a texel off the surface, and enough above the
        // float precision of its position (R19)
        float surfaceOffset(float texelSize, const Vector3& p){
            return 0.5f * texelSize + 1e-4f * (1.0f + maxAbs(p));
        }

        // Shirley-Chiu: the unit square to the unit disc, keeping strata
        void concentricDisc(float a, float b, float& x, float& y){
            const float sx = 2.0f * a - 1.0f, sy = 2.0f * b - 1.0f;
            if (sx == 0.0f && sy == 0.0f){
                x = 0.0f;
                y = 0.0f;
                return;
            }
            float r, phi;
            if (std::fabs(sx) > std::fabs(sy)){
                r = sx;
                phi = (BAKER_PI / 4.0f) * (sy / sx);
            }else{
                r = sy;
                phi = (BAKER_PI / 2.0f) - (BAKER_PI / 4.0f) * (sx / sy);
            }
            x = r * std::cos(phi);
            y = r * std::sin(phi);
        }

        // one Mixed light of the run, in BakedLightingData's order (by entity)
        struct RunLight {
            LightBakeLight input;
            float range2 = 0.0f;
            bool trace = false;             // traced by this run
            bool kept = false;              // a dirty bake keeps its previous entry
            int previous = -1;              // its index in the previous data
            int channel = -1;
            int bounceChannel = -1;
            int depthTile = -1;
            bool overflowed = false;
            float bounceScale = 0.0f;
            uint64_t texels = 0;
            uint64_t coverageSum = 0;       // over its texels, 0..255 each
            uint32_t receivers = 0;
        };

        // per receiver: the lights whose range meets its texels' bounds, and what the run traced
        struct ReceiverWork {
            std::vector<uint32_t> lights;           // RunLight indices, ascending
            std::vector<uint8_t> coverage;          // texels x lights
            std::vector<float> bounce;              // texels x lights, when a bounce light is among them
            std::vector<float> bounceColour;        // texels x 3, with it (docs/specs/baked-probes-and-indirect.md R63)
            std::vector<float> indirect;            // texels x 4 (the indirect light's RGB, the sky visibility)
            // the distinct sets of lights over its texels (bit k: lights[k]), with a texel of each
            int words = 0;
            std::vector<uint64_t> sets;             // words a set
            std::vector<uint32_t> setTexel;
        };

        class Run {
        public:
            Run(const LightBakeInput& in, const LightBakeOptions& opts, LightBakeResult& out): input(in), options(opts), result(out){}

            void execute();

        private:
            const LightBakeInput& input;
            const LightBakeOptions& options;
            LightBakeResult& result;

            std::vector<RunLight> lights;
            std::vector<Receiver> receivers;
            std::vector<ReceiverWork> work;
            Occluders occluders;
            std::vector<uint64_t> conflicts;        // lights x conflictWords
            size_t conflictWords = 0;
            std::atomic<uint64_t> rays{0};
            LightBakePhase phase = LightBakePhase::COLLECT;
            std::chrono::steady_clock::time_point phaseStart;
            bool dirty = false;
            int samples = bakedlighting::FINAL_SAMPLES;
            bool bounce = false;
            bool indirect = false;                  // this run writes indirect layers
            bool keepIndirect = false;              // ... the previous bake's, as they are

            bool cancelled() const {
                return options.cancel && options.cancel->load(std::memory_order_relaxed);
            }
            void progress(float fraction) const {
                if (options.progress) options.progress(phase, fraction);
            }
            void beginPhase(LightBakePhase next){
                endPhase();
                phase = next;
                phaseStart = std::chrono::steady_clock::now();
                progress(0.0f);
            }
            void endPhase(){
                if (phaseStart.time_since_epoch().count() == 0) return;
                result.report.seconds[(int)phase] += std::chrono::duration<double>(std::chrono::steady_clock::now() - phaseStart).count();
                progress(1.0f);
            }
            bool fail(LightBakeError error, std::string message){
                endPhase();
                result.error = error;
                result.message = std::move(message);
                result.data = BakedLightingData();
                return false;
            }
            bool failCancelled(){
                return fail(LightBakeError::CANCELLED, "the bake was cancelled; nothing changed");
            }

            // Runs body(unit) over [0, count) on the Background lane; false when cancelled
            template<class Body>
            bool parallel(size_t count, size_t grain, Body&& body){
                if (count == 0) return !cancelled();
                std::atomic<size_t> done{0};
                float reported = 0.0f;
                const std::function<bool()> stop = [&](){
                    if (cancelled()) return true;
                    const float fraction = (float)((double)done.load(std::memory_order_relaxed) / (double)count);
                    if (fraction - reported >= 0.01f){
                        reported = fraction;
                        progress(fraction);
                    }
                    return false;
                };
                jobs::ParallelForOptions parallelOptions;
                parallelOptions.grain = grain;
                parallelOptions.lane = jobs::Lane::Background;
                parallelOptions.stop = &stop;
                if (options.workers > 0) parallelOptions.maxHelpers = (size_t)(options.workers - 1);
                const bool finished = jobs::parallelFor(count, [&](size_t u){
                    if (cancelled()) return false;
                    body(u);
                    done.fetch_add(1, std::memory_order_relaxed);
                    return true;
                }, parallelOptions);
                return finished && !cancelled();
            }

            bool validate();
            bool setUpLights();
            bool collect();
            bool tryDirtyLayout();
            void findCandidates();
            bool computeConflicts();
            bool conflict(size_t a, size_t b) const {
                return (conflicts[a * conflictWords + b / 64] >> (b % 64)) & 1u;
            }
            void assignChannels();
            bool assign(int cap, bool bounceChannels, std::vector<LightBakeChannelOverflow>& overflows);
            Vector3 overlapPosition(size_t light, bool bounceChannels) const;
            bool assignDepthTiles(int& atlasSize);
            bool traceDirect();
            void footprint(const Receiver& receiver, const Texel& texel, float extents[4], uint64_t& rayCount) const;
            bool traceDepthTiles(int atlasSize);
            bool traceBounce();
            bool traceIndirect(int pageCount);
            bool traceProbes();
            bool write(int pageSize, int pageCount);
            bool captureReflectionProbes();
            bool fallBackToFull(const std::string& reason);
            ParallelFn parallelFn(){
                return [this](size_t count, const std::function<void(size_t)>& body){ return parallel(count, 1, body); };
            }
        };

        // ---- what a dirty bake may keep (R25, docs/specs/baked-probes-and-indirect.md R9, R32)

        // the settings the atlas layout, the masks, the bounce and the depth tiles depend on (S105's
        // settings hash, and the bounce's path length, R63): the probes' and the reflection captures'
        // settings leave them as they are
        bool layoutSettingsEqual(const BakedLightingSettings& a, const BakedLightingSettings& b){
            auto bounceDepth = [](const BakedLightingSettings& s){ return s.indirect ? s.indirectBounces : 0; };
            return a.texelsPerMeter == b.texelsPerMeter && a.maxAtlasSize == b.maxAtlasSize && a.maskChannels == b.maskChannels &&
                   a.bounceChannels == b.bounceChannels && a.bounceSamples == b.bounceSamples && a.depthTileSize == b.depthTileSize &&
                   (a.bounceChannels == 0 || bounceDepth(a) == bounceDepth(b));
        }

        // ... and the settings the indirect layers depend on besides those (R6)
        bool indirectSettingsEqual(const BakedLightingSettings& a, const BakedLightingSettings& b){
            return a.indirect == b.indirect && a.indirectBounces == b.indirectBounces && a.skySamples == b.skySamples &&
                   a.indirectResolution == b.indirectResolution;
        }

        bool sameHashes(const std::vector<BakedContributorHash>& a, const std::vector<BakedContributorHash>& b){
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const BakedContributorHash& x, const BakedContributorHash& y){
                       return x.entity == y.entity && x.hash == y.hash;
                   });
        }

        // The previous bake's indirect layers hold what this bake would trace. The caller's
        // keepIndirect also counts the probes' settings, so the layers' own inputs (contributors,
        // materials, ambient) are compared too: a probe setting alone keeps the layers
        bool indirectLayersMatch(const LightBakeInput& input){
            const BakedLightingData& previous = *input.previous;
            if (previous.indirectLayersPerPage != 1 || !indirectSettingsEqual(previous.settings, input.settings)) return false;
            return input.keepIndirect || (sameHashes(previous.contributors, input.contributorHashes) &&
                                          sameHashes(previous.materials, input.materialHashes) && previous.ambientHash == input.ambientHash);
        }

        // ---- set-up

        bool Run::validate(){
            const BakedLightingSettings& s = input.settings;
            auto oneOf = [](int value, std::initializer_list<int> allowed){
                return std::find(allowed.begin(), allowed.end(), value) != allowed.end();
            };
            if (!(s.texelsPerMeter >= bakedlighting::MIN_TEXELS_PER_METER && s.texelsPerMeter <= bakedlighting::MAX_TEXELS_PER_METER))
                return fail(LightBakeError::INVALID_INPUT, "texels_per_meter must be between 1 and 256");
            if (!oneOf(s.maxAtlasSize, {512, 1024, 2048, 4096}))
                return fail(LightBakeError::INVALID_INPUT, "max_atlas_size must be 512, 1024, 2048 or 4096");
            if (!oneOf(s.maskChannels, {4, 8, 12, 16}))
                return fail(LightBakeError::INVALID_INPUT, "mask_channels must be 4, 8, 12 or 16");
            if (!oneOf(s.bounceChannels, {0, 4, 8}))
                return fail(LightBakeError::INVALID_INPUT, "bounce_channels must be 0, 4 or 8");
            if (s.bounceSamples < 16 || s.bounceSamples > 256)
                return fail(LightBakeError::INVALID_INPUT, "bounce_samples must be between 16 and 256");
            if (!oneOf(s.depthTileSize, {32, 64, 128}))
                return fail(LightBakeError::INVALID_INPUT, "depth_tile_size must be 32, 64 or 128");
            // docs/specs/baked-probes-and-indirect.md R1, R10, R23
            for (const char* name : {"indirect_bounces", "sky_samples", "indirect_resolution", "probe_spacing", "max_probes", "reflection_bounces"}){
                const std::string key = name;
                const double value = key == "indirect_bounces" ? s.indirectBounces : key == "sky_samples" ? s.skySamples :
                                     key == "indirect_resolution" ? s.indirectResolution : key == "probe_spacing" ? s.probeSpacing :
                                     key == "max_probes" ? s.maxProbes : s.reflectionBounces;
                const std::string problem = bakedlighting::settingProblem(key, value);
                if (!problem.empty()) return fail(LightBakeError::INVALID_INPUT, key + " must be " + problem);
            }
            for (const LightBakeReflectionProbe& probe : input.reflectionProbes){
                if (probe.resolution < 16 || probe.resolution > 512 || (probe.resolution & (probe.resolution - 1)) != 0)
                    return fail(LightBakeError::INVALID_INPUT, "reflection probe " + std::to_string(probe.entity) + " has a resolution that is not a power of two from 16 to 512");
            }
            std::set<Entity> seen;
            for (const LightBakeLight& light : input.lights){
                if (!(light.range > 0.0f) || !std::isfinite(light.range))
                    return fail(LightBakeError::INVALID_INPUT, "light " + std::to_string(light.entity) + " has no range: a Mixed light needs a range above 0");
                if (!seen.insert(light.entity).second)
                    return fail(LightBakeError::INVALID_INPUT, "light " + std::to_string(light.entity) + " is listed twice");
            }
            seen.clear();
            for (const LightBakeContributor& contributor : input.contributors){
                const std::string name = "contributor " + std::to_string(contributor.entity);
                if (!seen.insert(contributor.entity).second)
                    return fail(LightBakeError::INVALID_INPUT, name + " is listed twice");
                const size_t n = contributor.positions.size();
                if ((!contributor.normals.empty() && contributor.normals.size() != n) ||
                        (!contributor.lightmapUVs.empty() && contributor.lightmapUVs.size() != n) ||
                        (!contributor.uvs.empty() && contributor.uvs.size() != n))
                    return fail(LightBakeError::INVALID_INPUT, name + ": normals and UV sets need one entry per position");
                for (const LightBakeSubmesh& submesh : contributor.submeshes){
                    if (submesh.indices.size() % 3 != 0)
                        return fail(LightBakeError::INVALID_INPUT, name + ": a submesh's index count is not a multiple of 3");
                    for (uint32_t index : submesh.indices){
                        if (index >= n) return fail(LightBakeError::INVALID_INPUT, name + ": an index is past its vertices");
                    }
                }
            }
            return true;
        }

        bool Run::setUpLights(){
            lights.clear();
            for (const LightBakeLight& light : input.lights){
                RunLight run;
                run.input = light;
                run.input.direction = normalizeOr(light.direction, Vector3(0.0f, 0.0f, -1.0f));
                run.range2 = light.range * light.range;
                run.trace = true;
                lights.push_back(run);
            }
            std::sort(lights.begin(), lights.end(), [](const RunLight& a, const RunLight& b){ return a.input.entity < b.input.entity; });
            return true;
        }

        // ---- collect

        bool Run::collect(){
            collectReceivers(input, receivers, result.findings.uvProblems);
            std::vector<uint8_t> overlapping(receivers.size(), 0);
            if (!parallel(receivers.size(), 1, [&](size_t r){
                    overlapping[r] = rasterizeReceiver(input.contributors[receivers[r].contributor], receivers[r]) ? 0 : 1;
                })){
                return failCancelled();
            }
            std::vector<Receiver> valid;
            for (size_t r = 0; r < receivers.size(); r++){
                if (overlapping[r]){
                    result.findings.uvProblems.push_back({receivers[r].entity, receivers[r].submesh, LightBakeUvProblem::OVERLAP});
                }else if (!receivers[r].texels.empty()){
                    valid.push_back(std::move(receivers[r]));
                }
            }
            receivers = std::move(valid);
            std::sort(result.findings.uvProblems.begin(), result.findings.uvProblems.end(), [](const LightBakeUvFinding& a, const LightBakeUvFinding& b){
                return a.entity != b.entity ? a.entity < b.entity : a.submesh < b.submesh;
            });
            occluders.build(input);
            return !cancelled() || failCancelled();
        }

        void Run::findCandidates(){
            work.assign(receivers.size(), ReceiverWork());
            for (size_t r = 0; r < receivers.size(); r++){
                const Receiver& receiver = receivers[r];
                for (uint32_t l = 0; l < (uint32_t)lights.size(); l++){
                    const Vector3& p = lights[l].input.position;
                    const float dx = std::max({receiver.boundsMin.x - p.x, 0.0f, p.x - receiver.boundsMax.x});
                    const float dy = std::max({receiver.boundsMin.y - p.y, 0.0f, p.y - receiver.boundsMax.y});
                    const float dz = std::max({receiver.boundsMin.z - p.z, 0.0f, p.z - receiver.boundsMax.z});
                    if (dx * dx + dy * dy + dz * dz < lights[l].range2) work[r].lights.push_back(l);
                }
            }
        }

        bool Run::computeConflicts(){
            if (!parallel(receivers.size(), 1, [&](size_t r){
                    ReceiverWork& w = work[r];
                    const size_t count = w.lights.size();
                    w.words = (int)((count + 63) / 64);
                    if (count == 0) return;
                    const size_t words = (size_t)w.words;
                    std::vector<uint64_t> sets(receivers[r].texels.size() * words, 0);
                    for (size_t t = 0; t < receivers[r].texels.size(); t++){
                        const Vector3& p = receivers[r].texels[t].position;
                        for (size_t k = 0; k < count; k++){
                            const RunLight& light = lights[w.lights[k]];
                            const Vector3 d = p - light.input.position;
                            if (dot(d, d) < light.range2) sets[t * words + k / 64] |= 1ull << (k % 64);
                        }
                    }
                    std::vector<uint32_t> order(receivers[r].texels.size());
                    std::iota(order.begin(), order.end(), 0u);
                    auto less = [&](uint32_t a, uint32_t b){
                        const int c = std::memcmp(&sets[a * words], &sets[b * words], words * sizeof(uint64_t));
                        return c != 0 ? c < 0 : a < b;
                    };
                    std::sort(order.begin(), order.end(), less);
                    for (size_t k = 0; k < order.size(); k++){
                        const uint32_t t = order[k];
                        if (k > 0 && std::memcmp(&sets[t * words], &sets[order[k - 1] * words], words * sizeof(uint64_t)) == 0) continue;
                        bool empty = true;
                        for (size_t word = 0; word < words; word++) empty = empty && sets[t * words + word] == 0;
                        if (empty) continue;
                        w.sets.insert(w.sets.end(), sets.begin() + (std::ptrdiff_t)(t * words), sets.begin() + (std::ptrdiff_t)((t + 1) * words));
                        w.setTexel.push_back(t);
                    }
                })){
                return failCancelled();
            }
            conflictWords = (lights.size() + 63) / 64;
            conflicts.assign(lights.size() * conflictWords, 0);
            for (const ReceiverWork& w : work){
                const size_t words = (size_t)w.words;
                std::vector<uint32_t> members;
                for (size_t s = 0; s < w.setTexel.size(); s++){
                    members.clear();
                    for (size_t k = 0; k < w.lights.size(); k++){
                        if ((w.sets[s * words + k / 64] >> (k % 64)) & 1u) members.push_back(w.lights[k]);
                    }
                    for (uint32_t a : members){
                        for (uint32_t b : members){
                            if (a != b) conflicts[a * conflictWords + b / 64] |= 1ull << (b % 64);
                        }
                    }
                }
            }
            return true;
        }

        // ---- channels (R22, R47)

        Vector3 Run::overlapPosition(size_t light, bool bounceChannels) const{
            // the texel where the light meets the most lights holding a channel
            int best = -1;
            Vector3 position = lights[light].input.position;
            for (size_t r = 0; r < receivers.size(); r++){
                const ReceiverWork& w = work[r];
                const auto self = std::find(w.lights.begin(), w.lights.end(), (uint32_t)light);
                if (self == w.lights.end()) continue;
                const size_t selfBit = (size_t)(self - w.lights.begin());
                const size_t words = (size_t)w.words;
                for (size_t s = 0; s < w.setTexel.size(); s++){
                    if (!((w.sets[s * words + selfBit / 64] >> (selfBit % 64)) & 1u)) continue;
                    int count = 0;
                    for (size_t k = 0; k < w.lights.size(); k++){
                        const RunLight& other = lights[w.lights[k]];
                        const int channel = bounceChannels ? other.bounceChannel : other.channel;
                        if (w.lights[k] != light && channel >= 0 && ((w.sets[s * words + k / 64] >> (k % 64)) & 1u)) count++;
                    }
                    if (count > best){
                        best = count;
                        position = receivers[r].texels[w.setTexel[s]].position;
                    }
                }
            }
            return position;
        }

        bool Run::assign(int cap, bool bounceChannels, std::vector<LightBakeChannelOverflow>& overflows){
            std::vector<size_t> order(lights.size());
            std::iota(order.begin(), order.end(), (size_t)0);
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b){
                const RunLight& la = lights[a];
                const RunLight& lb = lights[b];
                return la.input.range != lb.input.range ? la.input.range > lb.input.range : la.input.entity < lb.input.entity;
            });
            const std::vector<BakedLight>* previous = dirty ? &input.previous->lights : nullptr;
            for (size_t index : order){
                RunLight& light = lights[index];
                if (!light.trace) continue;
                if (bounceChannels && (light.overflowed || !light.input.bakeBounce)) continue;
                int& channel = bounceChannels ? light.bounceChannel : light.channel;
                uint32_t used = 0;
                for (size_t other = 0; other < lights.size(); other++){
                    const int otherChannel = bounceChannels ? lights[other].bounceChannel : lights[other].channel;
                    if (other != index && otherChannel >= 0 && conflict(index, other)) used |= 1u << otherChannel;
                }
                // a dirty bake keeps a re-traced light's channel when it is still free
                int preferred = -1;
                if (previous && light.previous >= 0){
                    preferred = bounceChannels ? (*previous)[(size_t)light.previous].bounceChannel : (*previous)[(size_t)light.previous].maskChannel;
                }
                if (preferred >= 0 && preferred < cap && !(used & (1u << preferred))){
                    channel = preferred;
                    continue;
                }
                for (int c = 0; c < cap; c++){
                    if (!(used & (1u << c))){
                        channel = c;
                        break;
                    }
                }
                if (channel >= 0) continue;
                if (dirty) return false;
                LightBakeChannelOverflow overflow;
                overflow.light = light.input.entity;
                for (size_t other = 0; other < lights.size(); other++){
                    const int otherChannel = bounceChannels ? lights[other].bounceChannel : lights[other].channel;
                    if (other != index && otherChannel >= 0 && conflict(index, other)) overflow.collidedWith.push_back(lights[other].input.entity);
                }
                overflow.position = overlapPosition(index, bounceChannels);
                overflows.push_back(std::move(overflow));
                if (!bounceChannels) light.overflowed = true;
            }
            return true;
        }

        bool Run::assignDepthTiles(int& atlasSize){
            const int stride = input.settings.depthTileSize + 2;
            std::vector<size_t> order;
            for (size_t l = 0; l < lights.size(); l++){
                if (!lights[l].overflowed) order.push_back(l);
            }
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b){
                const RunLight& la = lights[a];
                const RunLight& lb = lights[b];
                return la.input.range != lb.input.range ? la.input.range > lb.input.range : la.input.entity < lb.input.entity;
            });
            if (dirty){
                atlasSize = input.previous->depthAtlasSize;
                const int perRow = atlasSize > 0 ? atlasSize / stride : 0;
                std::vector<uint8_t> taken((size_t)(perRow * perRow), 0);
                for (const RunLight& light : lights){
                    if (light.depthTile >= 0) taken[(size_t)light.depthTile] = 1;
                }
                for (size_t index : order){
                    RunLight& light = lights[index];
                    if (!light.trace) continue;
                    const int old = light.previous >= 0 ? input.previous->lights[(size_t)light.previous].depthTile : -1;
                    if (old >= 0 && !taken[(size_t)old]){
                        light.depthTile = old;
                        taken[(size_t)old] = 1;
                        continue;
                    }
                    const auto free = std::find(taken.begin(), taken.end(), (uint8_t)0);
                    if (free == taken.end()) return false;
                    light.depthTile = (int)(free - taken.begin());
                    *free = 1;
                }
                return true;
            }
            const int count = (int)order.size();
            atlasSize = 0;
            if (count == 0) return true;
            int size = 1;
            while (size < stride) size *= 2;
            while (size < bakedlighting::MAX_DEPTH_ATLAS_SIZE && (size / stride) * (size / stride) < count) size *= 2;
            atlasSize = size;
            const int capacity = (size / stride) * (size / stride);
            for (int k = 0; k < count; k++){
                RunLight& light = lights[order[(size_t)k]];
                if (k < capacity){
                    light.depthTile = k;
                }else{
                    result.findings.depthTileOverflows.push_back(light.input.entity);
                }
            }
            std::sort(result.findings.depthTileOverflows.begin(), result.findings.depthTileOverflows.end());
            return true;
        }

        // ---- direct (R21)

        // How far the texel's footprint reaches along +s, -s, +t, -t before geometry cuts it
        // (a wall standing on a floor): the samples stay on the texel's own side
        void Run::footprint(const Receiver& receiver, const Texel& texel, float extents[4], uint64_t& rayCount) const{
            const ReceiverTriangle& triangle = receiver.triangles[texel.triangle];
            const Vector3 origin = texel.position + triangle.normal * surfaceOffset(triangle.texelSize, texel.position);
            const Vector3 axes[4] = {triangle.dPds * 0.5f, triangle.dPds * -0.5f, triangle.dPdt * 0.5f, triangle.dPdt * -0.5f};
            for (int a = 0; a < 4; a++){
                extents[a] = 1.0f;
                Occluders::Hit hit;
                rayCount++;
                if (occluders.closest(origin, axes[a], 1.0f, hit)) extents[a] = 0.9f * hit.t;
            }
        }

        bool Run::traceDirect(){
            constexpr size_t CHUNK = 64;
            struct Unit {
                uint32_t receiver;
                uint32_t begin;
            };
            std::vector<Unit> units;
            for (size_t r = 0; r < receivers.size(); r++){
                ReceiverWork& w = work[r];
                w.coverage.assign(receivers[r].texels.size() * w.lights.size(), 0);
                bool any = false;
                for (uint32_t l : w.lights) any = any || (lights[l].trace && lights[l].channel >= 0);
                if (!any) continue;
                for (size_t t = 0; t < receivers[r].texels.size(); t += CHUNK) units.push_back({(uint32_t)r, (uint32_t)t});
            }
            const int count = samples;
            const int grid = count >= 16 ? 4 : 1;
            const bool ok = parallel(units.size(), 1, [&](size_t u){
                const Receiver& receiver = receivers[units[u].receiver];
                ReceiverWork& w = work[units[u].receiver];
                const size_t end = std::min(receiver.texels.size(), (size_t)units[u].begin + CHUNK);
                uint64_t rayCount = 0;
                for (size_t t = units[u].begin; t < end; t++){
                    const Texel& texel = receiver.texels[t];
                    const ReceiverTriangle& triangle = receiver.triangles[texel.triangle];
                    const float offset = surfaceOffset(triangle.texelSize, texel.position);
                    float extents[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    bool haveFootprint = false;
                    const uint64_t texelSeed = mixSeed(mixSeed(receiver.entity, receiver.submesh), ((uint64_t)texel.j << 16) | texel.i);
                    for (size_t k = 0; k < w.lights.size(); k++){
                        const RunLight& light = lights[w.lights[k]];
                        if (!light.trace || light.channel < 0) continue;
                        const Vector3 toTexel = texel.position - light.input.position;
                        if (dot(toTexel, toTexel) >= light.range2) continue;
                        if (count > 1 && !haveFootprint){
                            footprint(receiver, texel, extents, rayCount);
                            haveFootprint = true;
                        }
                        const uint64_t seed = mixSeed(texelSeed, light.input.entity);
                        // the disc of the source facing the texel
                        const bool soft = light.input.softShadows && light.input.sourceRadius > 0.0f;
                        Vector3 b1, b2;
                        if (soft) basis(normalizeOr(toTexel, Vector3(0.0f, 1.0f, 0.0f)), b1, b2);
                        // the disc strata, shuffled against the texel strata
                        int permutation[16];
                        for (int s = 0; s < 16; s++) permutation[s] = s;
                        for (int s = count - 1; s > 0; s--){
                            const int other = std::min(s, (int)(unit(seed, 1000 + s) * (float)(s + 1)));
                            std::swap(permutation[s], permutation[other]);
                        }
                        int visible = 0;
                        for (int s = 0; s < count; s++){
                            Vector3 origin = texel.position;
                            if (count > 1){
                                const float fs = ((float)(s % grid) + unit(seed, 4 * s)) / (float)grid - 0.5f;
                                const float ft = ((float)(s / grid) + unit(seed, 4 * s + 1)) / (float)grid - 0.5f;
                                origin = origin + triangle.dPds * (fs * (fs >= 0.0f ? extents[0] : extents[1])) +
                                         triangle.dPdt * (ft * (ft >= 0.0f ? extents[2] : extents[3]));
                            }
                            origin = origin + triangle.normal * offset;
                            Vector3 target = light.input.position;
                            if (soft){
                                const int d = permutation[s];
                                const float a = count > 1 ? ((float)(d % grid) + unit(seed, 4 * s + 2)) / (float)grid : 0.5f;
                                const float b = count > 1 ? ((float)(d / grid) + unit(seed, 4 * s + 3)) / (float)grid : 0.5f;
                                float dx, dy;
                                concentricDisc(a, b, dx, dy);
                                target = target + (b1 * dx + b2 * dy) * light.input.sourceRadius;
                            }
                            rayCount++;
                            if (!occluders.occluded(origin, target - origin)) visible++;
                        }
                        w.coverage[t * w.lights.size() + k] = (uint8_t)((visible * 255 + count / 2) / count);
                    }
                }
                rays.fetch_add(rayCount, std::memory_order_relaxed);
            });
            if (!ok) return failCancelled();

            // R23: the lists' means and the lights' statistics, in receiver order
            for (size_t r = 0; r < receivers.size(); r++){
                const ReceiverWork& w = work[r];
                for (size_t k = 0; k < w.lights.size(); k++){
                    RunLight& light = lights[w.lights[k]];
                    if (!light.trace) continue;
                    uint64_t inRange = 0, sum = 0;
                    for (size_t t = 0; t < receivers[r].texels.size(); t++){
                        const Vector3 d = receivers[r].texels[t].position - light.input.position;
                        if (dot(d, d) >= light.range2) continue;
                        inRange++;
                        sum += w.coverage[t * w.lights.size() + k];
                    }
                    light.texels += inRange;
                    light.coverageSum += sum;
                }
            }
            return true;
        }

        // ---- depth tiles (R37)

        bool Run::traceDepthTiles(int atlasSize){
            BakedLightingData& data = result.data;
            const int tile = input.settings.depthTileSize;
            const int stride = tile + 2;
            if (atlasSize == 0){
                data.depthAtlasSize = 0;
                data.depthTileSize = 0;
                data.depth.clear();
                return true;
            }
            if (dirty){
                data.depth = input.previous->depth;
            }else{
                data.depth.assign((size_t)atlasSize * (size_t)atlasSize, floatToHalf(1.0f));
            }
            data.depthAtlasSize = atlasSize;
            data.depthTileSize = tile;
            const int perRow = atlasSize / stride;
            std::vector<size_t> traced;
            for (size_t l = 0; l < lights.size(); l++){
                if (lights[l].trace && lights[l].depthTile >= 0) traced.push_back(l);
            }
            const bool ok = parallel(traced.size() * (size_t)tile, 1, [&](size_t u){
                const RunLight& light = lights[traced[u / (size_t)tile]];
                const int j = (int)(u % (size_t)tile);
                const int ox = (light.depthTile % perRow) * stride, oy = (light.depthTile / perRow) * stride;
                for (int i = 0; i < tile; i++){
                    const Vector3 direction = bakedlighting::octDecode(Vector2(((float)i + 0.5f) / (float)tile, ((float)j + 0.5f) / (float)tile));
                    Occluders::Hit hit;
                    float value = 1.0f;
                    if (occluders.closest(light.input.position, direction, light.input.range, hit)) value = std::min(hit.t / light.input.range, 1.0f);
                    data.depth[(size_t)(oy + 1 + j) * (size_t)atlasSize + (size_t)(ox + 1 + i)] = floatToHalf(value);
                }
                rays.fetch_add((uint64_t)tile, std::memory_order_relaxed);
            });
            if (!ok) return failCancelled();
            // the border: the texels octWrap names
            for (size_t index : traced){
                const RunLight& light = lights[index];
                const int ox = (light.depthTile % perRow) * stride, oy = (light.depthTile / perRow) * stride;
                for (int bj = -1; bj <= tile; bj++){
                    for (int bi = -1; bi <= tile; bi++){
                        if (bi >= 0 && bj >= 0 && bi < tile && bj < tile) continue;
                        const Vector2 wrapped = bakedlighting::octWrap(Vector2(((float)bi + 0.5f) / (float)tile, ((float)bj + 0.5f) / (float)tile));
                        const int si = std::clamp((int)std::floor(wrapped.x * (float)tile), 0, tile - 1);
                        const int sj = std::clamp((int)std::floor(wrapped.y * (float)tile), 0, tile - 1);
                        data.depth[(size_t)(oy + 1 + bj) * (size_t)atlasSize + (size_t)(ox + 1 + bi)] =
                            data.depth[(size_t)(oy + 1 + sj) * (size_t)atlasSize + (size_t)(ox + 1 + si)];
                    }
                }
            }
            return true;
        }

        // ---- bounce (R46-R48)

        bool Run::traceBounce(){
            if (!bounce) return true;
            const int raysPerPoint = input.settings.bounceSamples;
            struct ReceiverPoints {
                GatherPoints gather;
                std::vector<float> values;          // points x the receiver's lights
                std::vector<float> colour;          // points x 3: the bounce's colour (R63)
            };
            std::vector<ReceiverPoints> points(receivers.size());
            std::vector<uint8_t> active(receivers.size(), 0);
            for (size_t r = 0; r < receivers.size(); r++){
                for (uint32_t l : work[r].lights){
                    if (lights[l].trace && lights[l].bounceChannel >= 0) active[r] = 1;
                }
            }

            // one sample point per 4x4 block and chart: the chart's texel nearest the block centre
            if (!parallel(receivers.size(), 1, [&](size_t r){
                    if (!active[r]) return;
                    chooseGatherPoints(receivers[r], BOUNCE_STEP, points[r].gather);
                    points[r].values.assign(points[r].gather.points.size() * work[r].lights.size(), 0.0f);
                })){
                return failCancelled();
            }

            // the gather: cosine-weighted paths from each point, each hit sampling every bounce light with
            // a shadow ray (docs/specs/baked-probes-and-indirect.md R63): the light in colour, the surfaces'
            // colours multiplied along the path, through Indirect Bounces more surfaces with Baked
            // Indirect on (one, S105's, without). Per light its largest component goes to its channel;
            // the colour the surfaces gave it, summed over the lights, to the page's bounce colour layer
            const int depth = input.settings.indirect ? std::clamp(input.settings.indirectBounces, 0, bakedlighting::MAX_INDIRECT_BOUNCES) : 0;
            const LightBakeSky noSky;
            constexpr size_t CHUNK = 16;
            struct Unit {
                uint32_t receiver;
                uint32_t begin;
            };
            std::vector<Unit> units;
            for (size_t r = 0; r < receivers.size(); r++){
                points[r].colour.assign(points[r].gather.points.size() * 3, 1.0f);
                for (size_t p = 0; p < points[r].gather.points.size(); p += CHUNK) units.push_back({(uint32_t)r, (uint32_t)p});
            }
            const bool gathered = parallel(units.size(), 1, [&](size_t u){
                const Receiver& receiver = receivers[units[u].receiver];
                const ReceiverWork& w = work[units[u].receiver];
                ReceiverPoints& rp = points[units[u].receiver];
                const size_t end = std::min(rp.gather.points.size(), (size_t)units[u].begin + CHUNK);
                std::vector<TracerLight> tracerLights;
                std::vector<Vector3> channels(w.lights.size());
                uint64_t rayCount = 0;
                for (size_t p = units[u].begin; p < end; p++){
                    const Texel& texel = receiver.texels[rp.gather.points[p].texel];
                    const ReceiverTriangle& triangle = receiver.triangles[texel.triangle];
                    tracerLights.clear();
                    for (size_t k = 0; k < w.lights.size(); k++){
                        const RunLight& light = lights[w.lights[k]];
                        if (!light.trace || light.bounceChannel < 0) continue;
                        const Vector3 d = texel.position - light.input.position;
                        if (dot(d, d) >= light.range2) continue;
                        TracerLight t;
                        t.type = light.input.spot ? LightBakeCaptureLight::Type::SPOT : LightBakeCaptureLight::Type::POINT;
                        t.position = light.input.position;
                        t.direction = light.input.direction;
                        t.range = light.input.range;
                        t.innerConeCos = light.input.outerConeCos;      // S105's bounce: the outer cone, hard
                        t.outerConeCos = light.input.outerConeCos;
                        t.channel = (int)k;
                        tracerLights.push_back(t);
                    }
                    if (tracerLights.empty()) continue;
                    // a tenth of the direct path's offset: the gather is not a visibility test, and half a
                    // texel off a wall moves the point visibly away from a corner's bounce
                    const Vector3 origin = texel.position + triangle.normal * surfaceOffset(0.2f * triangle.texelSize, texel.position);
                    const uint64_t seed = mixSeed(mixSeed(receiver.entity, receiver.submesh ^ 0xB0u), ((uint64_t)texel.j << 16) | texel.i);
                    const PathTracer tracer(noSky, occluders, &tracerLights);
                    Vector3 ignored;
                    float visibility = 0.0f;
                    tracer.gather(origin, triangle.normal, raysPerPoint, depth, seed, ignored, visibility, rayCount, channels.data(), (int)channels.size());
                    Vector3 colourSum(0.0f, 0.0f, 0.0f);
                    float largestSum = 0.0f;
                    for (size_t k = 0; k < w.lights.size(); k++){
                        const Vector3& c = channels[k];
                        const float largest = std::max({c.x, c.y, c.z, 0.0f});
                        rp.values[p * w.lights.size() + k] = largest;
                        colourSum = colourSum + c;
                        largestSum += largest;
                    }
                    if (largestSum > 0.0f){
                        rp.colour[p * 3] = std::clamp(colourSum.x / largestSum, 0.0f, 1.0f);
                        rp.colour[p * 3 + 1] = std::clamp(colourSum.y / largestSum, 0.0f, 1.0f);
                        rp.colour[p * 3 + 2] = std::clamp(colourSum.z / largestSum, 0.0f, 1.0f);
                    }
                }
                rays.fetch_add(rayCount, std::memory_order_relaxed);
            });
            if (!gathered) return failCancelled();

            // upsample with a denoise: a plane fitted by weighted least squares to the neighbouring
            // blocks' points of the same chart and facing (R48: never across charts). A plane, not a
            // mean, so a texel at a chart's edge follows the slope there (a corner's brightening).
            if (!parallel(receivers.size(), 1, [&](size_t r){
                    if (!active[r]) return;
                    const Receiver& receiver = receivers[r];
                    ReceiverWork& w = work[r];
                    upsampleGather(receiver, points[r].gather, points[r].values, w.lights.size(), [&](size_t t, size_t k){
                        const RunLight& light = lights[w.lights[k]];
                        if (!light.trace || light.bounceChannel < 0) return false;
                        const Vector3 d = receiver.texels[t].position - light.input.position;
                        return dot(d, d) < light.range2;
                    }, w.bounce);
                    upsampleGather(receiver, points[r].gather, points[r].colour, 3, [](size_t, size_t){ return true; }, w.bounceColour);
                })){
                return failCancelled();
            }
            // R47: one scale per light, the largest factor of its texels
            for (size_t r = 0; r < receivers.size(); r++){
                const ReceiverWork& w = work[r];
                for (size_t t = 0; t < w.bounce.size(); t++){
                    RunLight& light = lights[w.lights[t % w.lights.size()]];
                    light.bounceScale = std::max(light.bounceScale, w.bounce[t]);
                }
            }
            return true;
        }

        // ---- indirect (docs/specs/baked-probes-and-indirect.md R3-R7)

        bool Run::traceIndirect(int pageCount){
            // R32: a bake whose contributors, materials, ambient and indirect settings are the previous
            // bake's keeps its layers byte for byte (write() copies them) where its receivers sit as
            // before: a dirty bake's kept layout, or a preview that packed every receiver the same way
            // (it fell back from dirty on the quality alone). R9: a preview traces none of its own
            const bool finalQuality = input.quality == LightBakeQuality::FINAL;
            bool keepable = input.previous && pageCount > 0 && (dirty || !finalQuality) && indirectLayersMatch(input);
            if (keepable && !dirty){
                const BakedLightingData& previous = *input.previous;
                keepable = previous.pageCount == pageCount && previous.receivers.size() == receivers.size();
                for (size_t r = 0; keepable && r < receivers.size(); r++){
                    const BakedReceiver& old = previous.receivers[r];
                    keepable = old.entity == receivers[r].entity && old.submesh == receivers[r].submesh && old.page == receivers[r].page &&
                               old.x == receivers[r].x && old.y == receivers[r].y && old.size == receivers[r].size;
                }
            }
            indirect = input.settings.indirect && (finalQuality || keepable) && pageCount > 0 && !receivers.empty();
            if (!indirect) return true;
            if (keepable){
                keepIndirect = true;
                return true;
            }
            const int skySamples = std::clamp(input.settings.skySamples, bakedlighting::MIN_SKY_SAMPLES, bakedlighting::MAX_SKY_SAMPLES);
            const int bounces = std::clamp(input.settings.indirectBounces, 0, bakedlighting::MAX_INDIRECT_BOUNCES);
            std::vector<GatherPoints> points(receivers.size());
            std::vector<std::vector<float>> values(receivers.size());
            // R6: points 1 / Indirect Resolution metres apart, in texels of each receiver's square
            if (!parallel(receivers.size(), 1, [&](size_t r){
                    const Receiver& receiver = receivers[r];
                    const double texel = receiver.size > 0 ? std::sqrt(std::max(receiver.area, 0.0)) / (double)receiver.size : 1.0;
                    const double wanted = 1.0 / (double)std::max(input.settings.indirectResolution, bakedlighting::MIN_INDIRECT_RESOLUTION);
                    const int step = std::clamp((int)std::lround(texel > 0.0 ? wanted / texel : 1.0), 1, 32);
                    chooseGatherPoints(receiver, step, points[r]);
                    values[r].assign(points[r].points.size() * 4, 0.0f);
                })){
                return failCancelled();
            }
            constexpr size_t CHUNK = 8;
            struct Unit {
                uint32_t receiver;
                uint32_t begin;
            };
            std::vector<Unit> units;
            for (size_t r = 0; r < receivers.size(); r++){
                for (size_t p = 0; p < points[r].points.size(); p += CHUNK) units.push_back({(uint32_t)r, (uint32_t)p});
            }
            // R3, R63: the lights' bounce at their bake-time colour, except the bounce lights whose
            // channel carries it (live colour and intensity, S105 R49)
            std::set<Entity> channelLights;
            for (const RunLight& light : lights){
                if (bounce && light.trace && light.bounceChannel >= 0) channelLights.insert(light.input.entity);
            }
            const std::vector<TracerLight> folded = tracerLightsOf(input, [&](Entity entity){ return channelLights.count(entity) > 0; });
            const PathTracer tracer(input.sky, occluders, &folded);
            if (!parallel(units.size(), 1, [&](size_t u){
                    const Receiver& receiver = receivers[units[u].receiver];
                    const GatherPoints& gather = points[units[u].receiver];
                    std::vector<float>& out = values[units[u].receiver];
                    const size_t end = std::min(gather.points.size(), (size_t)units[u].begin + CHUNK);
                    uint64_t rayCount = 0;
                    for (size_t p = units[u].begin; p < end; p++){
                        const Texel& texel = receiver.texels[gather.points[p].texel];
                        const ReceiverTriangle& triangle = receiver.triangles[texel.triangle];
                        const Vector3 origin = texel.position + triangle.normal * surfaceOffset(0.2f * triangle.texelSize, texel.position);
                        const uint64_t seed = mixSeed(mixSeed(receiver.entity, receiver.submesh ^ 0x1D1u), ((uint64_t)texel.j << 16) | texel.i);
                        Vector3 light;
                        float visibility = 0.0f;
                        tracer.gather(origin, triangle.normal, skySamples, bounces, seed, light, visibility, rayCount);
                        out[p * 4] = light.x;
                        out[p * 4 + 1] = light.y;
                        out[p * 4 + 2] = light.z;
                        out[p * 4 + 3] = visibility;
                    }
                    rays.fetch_add(rayCount, std::memory_order_relaxed);
                })){
                return failCancelled();
            }
            if (!parallel(receivers.size(), 1, [&](size_t r){
                    upsampleGather(receivers[r], points[r], values[r], 4, [](size_t, size_t){ return true; }, work[r].indirect);
                })){
                return failCancelled();
            }
            float scale = 0.0f;
            for (const ReceiverWork& w : work){
                for (size_t t = 0; t + 3 < w.indirect.size(); t += 4){
                    scale = std::max({scale, w.indirect[t], w.indirect[t + 1], w.indirect[t + 2]});
                }
            }
            result.data.indirectScale = scale;
            return true;
        }

        // ---- light probes (R12-R15)

        bool Run::traceProbes(){
            BakedLightingData& data = result.data;
            data.probes.clear();
            data.probeSpacing = 0.0f;
            if (input.settings.lightProbes == LightProbeBakeMode::OFF) return true;
            const bool finalQuality = input.quality == LightBakeQuality::FINAL;
            // R9, R32: the probes do not depend on the layout, so a preview keeps them whenever nothing
            // they depend on changed (it traces none of its own); a final bake keeps them when dirty
            if (input.previous && input.keepIndirect && (dirty || !finalQuality) && !input.previous->probes.empty()){
                data.probes = input.previous->probes;
                data.probeSpacing = input.previous->probeSpacing;
                data.probesDropped = input.previous->probesDropped;
                data.probesPruned = input.previous->probesPruned;
                return true;
            }
            if (!finalQuality) return true;
            ProbeBake bake;
            std::vector<Entity> overMax;
            if (!bakeLightProbes(input, occluders, parallelFn(), bake, overMax, rays)) return failCancelled();
            data.probes = std::move(bake.probes);
            data.probeSpacing = data.probes.empty() ? 0.0f : bake.spacing;
            data.probesDropped = bake.dropped;
            data.probesPruned = bake.pruned;
            return true;
        }

        // ---- reflection probes (R24-R26, R31, R32)

        bool Run::captureReflectionProbes(){
            BakedLightingData& data = result.data;
            const BakedLightingData* previous = input.previous.get();
            std::map<Entity, const BakedReflectionProbe*> before;
            if (previous){
                for (const BakedReflectionProbe& probe : previous->reflectionProbes) before[probe.entity] = &probe;
            }
            const std::set<Entity> fresh(input.freshReflectionProbes.begin(), input.freshReflectionProbes.end());
            const int passes = std::clamp(input.settings.reflectionBounces, bakedlighting::MIN_REFLECTION_BOUNCES, bakedlighting::MAX_REFLECTION_BOUNCES);
            std::vector<size_t> capture;
            std::vector<BakedReflectionProbe> entries;
            for (size_t i = 0; i < input.reflectionProbes.size(); i++){
                const LightBakeReflectionProbe& probe = input.reflectionProbes[i];
                const auto old = before.find(probe.entity);
                // a probe keeps its capture when asked to, or when it still matches and no pass reflects another
                const bool keep = !input.captureReflectionProbes || (passes == 1 && fresh.count(probe.entity) > 0);
                if (keep){
                    if (old != before.end()){
                        entries.push_back(*old->second);
                        result.report.reflectionProbesKept++;
                    }
                    continue;
                }
                capture.push_back(i);
            }
            // with bounce passes the probes see each other: one stale probe captures them all again
            if (input.captureReflectionProbes && passes > 1 && !capture.empty()){
                capture.clear();
                entries.clear();
                result.report.reflectionProbesKept = 0;
                for (size_t i = 0; i < input.reflectionProbes.size(); i++) capture.push_back(i);
            }
            if (!captureReflections(input, occluders, data, capture, parallelFn(), result.reflectionCaptures, rays)) return failCancelled();
            for (size_t i : capture){
                const LightBakeReflectionProbe& probe = input.reflectionProbes[i];
                BakedReflectionProbe entry;
                entry.entity = probe.entity;
                entry.position = probe.position;
                entry.inputsHash = probe.inputsHash;
                entry.resolution = probe.resolution;
                entries.push_back(entry);
            }
            std::sort(entries.begin(), entries.end(), [](const BakedReflectionProbe& a, const BakedReflectionProbe& b){ return a.entity < b.entity; });
            data.reflectionProbes = std::move(entries);
            data.captureHash = input.captureHash;
            result.report.reflectionProbesCaptured = (uint32_t)capture.size();
            return true;
        }

        // ---- write

        bool Run::write(int pageSize, int pageCount){
            BakedLightingData& data = result.data;
            data.pageSize = pageSize;
            data.pageCount = pageCount;
            if (dirty){
                data.maskLayersPerPage = input.previous->maskLayersPerPage;
                data.bounceLayersPerPage = input.previous->bounceLayersPerPage;
                data.indirectLayersPerPage = indirect ? input.previous->indirectLayersPerPage : 0;
                // R63: the layout's bounce colour layer stays (a version 1 bake has none: its bounce stays grey)
                data.bounceColourLayersPerPage = data.bounceLayersPerPage > 0 ? input.previous->bounceColourLayersPerPage : 0;
            }else{
                // a preview keeps the previous layers only on pages of their size (traceIndirect
                // compared the receivers' squares, which the page size follows)
                if (keepIndirect && input.previous->pageSize != pageSize) indirect = keepIndirect = false;
                data.indirectLayersPerPage = indirect ? 1 : 0;
                int channelsUsed = 0, bounceUsed = 0;
                for (const RunLight& light : lights){
                    channelsUsed = std::max(channelsUsed, light.channel + 1);
                    bounceUsed = std::max(bounceUsed, light.bounceChannel + 1);
                }
                data.maskLayersPerPage = pageCount > 0 ? (channelsUsed + 3) / 4 : 0;
                data.bounceLayersPerPage = pageCount > 0 ? (bounceUsed + 3) / 4 : 0;
                data.bounceColourLayersPerPage = bounce && data.bounceLayersPerPage > 0 ? 1 : 0;
            }
            const size_t layerBytes = (size_t)pageSize * (size_t)pageSize * 4;
            if (dirty){
                data.layers = input.previous->layers;
                // (a previous bake with indirect layers this one does not keep: they go)
                data.layers.resize((size_t)data.layerCount() * layerBytes, 0);
                // the bounce colour layers follow the indirect ones: where those went, they move up
                const BakedLightingData& previous = *input.previous;
                if (data.bounceColourLayersPerPage > 0 && previous.bounceColourLayersPerPage == data.bounceColourLayersPerPage &&
                        previous.bounceColourLayer(0) != data.bounceColourLayer(0)){
                    const size_t bytes = (size_t)pageCount * (size_t)data.bounceColourLayersPerPage * layerBytes;
                    const size_t from = (size_t)previous.bounceColourLayer(0) * layerBytes, to = (size_t)data.bounceColourLayer(0) * layerBytes;
                    if (from + bytes <= previous.layers.size() && to + bytes <= data.layers.size())
                        std::memcpy(data.layers.data() + to, previous.layers.data() + from, bytes);
                }
            }else{
                data.layers.assign((size_t)data.layerCount() * layerBytes, 0);
                if (keepIndirect){
                    // R9: the indirect layers of both, one a page, side by side
                    const BakedLightingData& previous = *input.previous;
                    const size_t bytes = (size_t)pageCount * layerBytes;
                    const size_t from = (size_t)previous.indirectLayer(0) * layerBytes, to = (size_t)data.indirectLayer(0) * layerBytes;
                    if (from + bytes <= previous.layers.size() && to + bytes <= data.layers.size())
                        std::memcpy(data.layers.data() + to, previous.layers.data() + from, bytes);
                }
            }
            if (keepIndirect) data.indirectScale = input.previous->indirectScale;
            auto byteAt = [&](const Receiver& receiver, int layer, int bx, int by, int channel) -> uint8_t& {
                const size_t X = (size_t)(receiver.x + bx), Y = (size_t)(receiver.y + by);
                return data.layers[(size_t)layer * layerBytes + (Y * (size_t)pageSize + X) * 4 + (size_t)(channel % 4)];
            };

            // a dirty bake first clears what the re-traced and removed lights left in their old channels
            if (dirty){
                std::vector<const BakedLight*> cleared;
                std::vector<uint8_t> stillHere(input.previous->lights.size(), 0);
                for (const RunLight& light : lights){
                    if (light.previous < 0) continue;
                    stillHere[(size_t)light.previous] = 1;
                    if (light.trace) cleared.push_back(&input.previous->lights[(size_t)light.previous]);
                }
                for (size_t p = 0; p < stillHere.size(); p++){
                    if (!stillHere[p]) cleared.push_back(&input.previous->lights[p]);
                }
                if (!parallel(receivers.size(), 1, [&](size_t r){
                        const Receiver& receiver = receivers[r];
                        const int side = receiver.blockSide();
                        for (const BakedLight* old : cleared){
                            if (old->maskChannel < 0 && old->bounceChannel < 0) continue;
                            const float range2 = old->range * old->range;
                            for (int by = 0; by < side; by++){
                                for (int bx = 0; bx < side; bx++){
                                    const int32_t source = receiver.fill[(size_t)by * (size_t)side + (size_t)bx];
                                    if (source < 0) continue;
                                    const Vector3 d = receiver.texels[(size_t)source].position - old->position;
                                    if (dot(d, d) >= range2) continue;
                                    if (old->maskChannel >= 0) byteAt(receiver, data.maskLayer(receiver.page, old->maskChannel), bx, by, old->maskChannel) = 0;
                                    if (old->bounceChannel >= 0 && data.bounceLayersPerPage > 0)
                                        byteAt(receiver, data.bounceLayer(receiver.page, old->bounceChannel), bx, by, old->bounceChannel) = 0;
                                }
                            }
                        }
                    })){
                    return failCancelled();
                }
            }

            if (!parallel(receivers.size(), 1, [&](size_t r){
                    const Receiver& receiver = receivers[r];
                    const ReceiverWork& w = work[r];
                    const int side = receiver.blockSide();
                    const size_t lightCount = w.lights.size();
                    for (int by = 0; by < side; by++){
                        for (int bx = 0; bx < side; bx++){
                            const int32_t source = receiver.fill[(size_t)by * (size_t)side + (size_t)bx];
                            if (source < 0) continue;
                            if (!w.indirect.empty() && data.indirectLayersPerPage > 0){
                                // docs/specs/baked-probes-and-indirect.md R7
                                const float* value = &w.indirect[(size_t)source * 4];
                                const int layer = data.indirectLayer(receiver.page);
                                for (int c = 0; c < 3; c++) byteAt(receiver, layer, bx, by, c) = bakedlighting::encodeIndirect(value[c], data.indirectScale);
                                byteAt(receiver, layer, bx, by, 3) = bakedlighting::encodeVisibility(value[3]);
                            }
                            if (!w.bounceColour.empty() && data.bounceColourLayersPerPage > 0){
                                // R63: the colour the surfaces gave the bounce, square-root encoded
                                const float* colour = &w.bounceColour[(size_t)source * 3];
                                const int layer = data.bounceColourLayer(receiver.page);
                                for (int c = 0; c < 3; c++)
                                    byteAt(receiver, layer, bx, by, c) = (uint8_t)std::lround(std::sqrt(std::clamp(colour[c], 0.0f, 1.0f)) * 255.0f);
                                byteAt(receiver, layer, bx, by, 3) = 255;
                            }
                            const Vector3& p = receiver.texels[(size_t)source].position;
                            for (size_t k = 0; k < lightCount; k++){
                                const RunLight& light = lights[w.lights[k]];
                                if (!light.trace || light.channel < 0) continue;
                                const Vector3 d = p - light.input.position;
                                if (dot(d, d) >= light.range2) continue;
                                byteAt(receiver, data.maskLayer(receiver.page, light.channel), bx, by, light.channel) =
                                    w.coverage[(size_t)source * lightCount + k];
                                if (light.bounceChannel >= 0 && !w.bounce.empty()){
                                    byteAt(receiver, data.bounceLayer(receiver.page, light.bounceChannel), bx, by, light.bounceChannel) =
                                        bakedlighting::encodeBounce(w.bounce[(size_t)source * lightCount + k], light.bounceScale);
                                }
                            }
                        }
                    }
                })){
                return failCancelled();
            }

            // the lights, by entity
            data.lights.clear();
            std::vector<int> newIndex(input.previous ? input.previous->lights.size() : 0, -1);
            for (const RunLight& light : lights){
                BakedLight baked;
                if (light.kept){
                    baked = input.previous->lights[(size_t)light.previous];
                    newIndex[(size_t)light.previous] = (int)data.lights.size();
                }else{
                    baked.entity = light.input.entity;
                    baked.position = light.input.position;
                    baked.range = light.input.range;
                    baked.softShadows = light.input.softShadows;
                    baked.sourceRadius = light.input.softShadows ? light.input.sourceRadius : 0.0f;
                    baked.bounce = light.input.bakeBounce;
                    baked.spot = light.input.spot;
                    baked.direction = light.input.direction;
                    baked.outerConeCos = light.input.outerConeCos;
                    baked.maskChannel = light.channel;
                    baked.bounceChannel = light.bounceChannel;
                    baked.depthTile = light.depthTile;
                    baked.bounceScale = light.bounceScale;
                    baked.state = light.overflowed ? LightBakeState::OVERFLOWED : LightBakeState::BAKED;
                    baked.texels = (uint32_t)std::min<uint64_t>(light.texels, UINT32_MAX);
                    baked.meanCoverage = light.texels > 0 ? (float)((double)light.coverageSum / (255.0 * (double)light.texels)) : 0.0f;
                }
                data.lights.push_back(baked);
            }

            // the receivers and their lists (R23)
            data.receivers.clear();
            std::map<std::pair<Entity, uint32_t>, const BakedReceiver*> previousReceivers;
            if (dirty){
                for (const BakedReceiver& old : input.previous->receivers) previousReceivers[{old.entity, old.submesh}] = &old;
            }
            std::vector<uint32_t> reached(lights.size(), 0);
            for (size_t r = 0; r < receivers.size(); r++){
                const Receiver& receiver = receivers[r];
                const ReceiverWork& w = work[r];
                BakedReceiver baked;
                baked.entity = receiver.entity;
                baked.submesh = receiver.submesh;
                std::memcpy(baked.worldTransform, input.contributors[receiver.contributor].worldTransform, sizeof(baked.worldTransform));
                baked.page = receiver.page;
                baked.x = receiver.x;
                baked.y = receiver.y;
                baked.size = receiver.size;
                if (dirty){
                    const auto old = previousReceivers.find({receiver.entity, receiver.submesh});
                    if (old != previousReceivers.end()){
                        for (const BakedReceiverLight& entry : old->second->lights){
                            if (entry.light < newIndex.size() && newIndex[entry.light] >= 0){
                                baked.lights.push_back({(uint32_t)newIndex[entry.light], entry.meanCoverage});
                            }
                        }
                    }
                }
                const size_t lightCount = w.lights.size();
                for (size_t k = 0; k < lightCount; k++){
                    const RunLight& light = lights[w.lights[k]];
                    if (!light.trace || light.channel < 0) continue;
                    // listed when it reaches the receiver by direct light or by bounce (R32 selects only
                    // listed lights); a mean of 0 means bounce only, else it is kept at 1 or more
                    uint64_t inRange = 0, sum = 0;
                    bool direct = false, bounced = false;
                    const bool hasBounce = light.bounceChannel >= 0 && !w.bounce.empty();
                    for (size_t t = 0; t < receiver.texels.size(); t++){
                        const Vector3 d = receiver.texels[t].position - light.input.position;
                        if (dot(d, d) >= light.range2) continue;
                        inRange++;
                        const uint8_t c = w.coverage[t * lightCount + k];
                        sum += c;
                        direct = direct || c > 0;
                        // as stored: a factor that encodes to 0 adds no light
                        bounced = bounced || (hasBounce && bakedlighting::encodeBounce(w.bounce[t * lightCount + k], light.bounceScale) > 0);
                    }
                    if (!direct && !bounced) continue;
                    const uint64_t mean = direct ? std::clamp<uint64_t>((sum + inRange / 2) / inRange, 1, 255) : 0;
                    baked.lights.push_back({w.lights[k], (uint8_t)mean});
                    reached[w.lights[k]]++;
                }
                std::sort(baked.lights.begin(), baked.lights.end(), [](const BakedReceiverLight& a, const BakedReceiverLight& b){ return a.light < b.light; });
                data.receivers.push_back(std::move(baked));
            }
            for (size_t l = 0; l < lights.size(); l++){
                if (!lights[l].kept) data.lights[l].receivers = reached[l];
            }
            return true;
        }

        // ---- dirty (R25)

        bool Run::tryDirtyLayout(){
            const BakedLightingData& previous = *input.previous;
            // docs/specs/baked-probes-and-indirect.md R32: the probes' and the reflection captures'
            // settings leave the layout and its layers as they are (traceProbes traces the probes again)
            if (!layoutSettingsEqual(previous.settings, input.settings)) return fallBackToFull("the bake settings changed");
            // indirect layers traced again in a kept layout would differ from a full bake's
            if (input.settings.indirect && input.quality == LightBakeQuality::FINAL && !indirectLayersMatch(input))
                return fallBackToFull("the indirect light no longer matches");
            if (previous.quality != input.quality) return fallBackToFull("the quality differs from the previous bake's");
            if (previous.receivers.size() != receivers.size()) return fallBackToFull("the receivers changed");
            for (size_t r = 0; r < receivers.size(); r++){
                const BakedReceiver& old = previous.receivers[r];
                const Receiver& now = receivers[r];
                if (old.entity != now.entity || old.submesh != now.submesh || old.size != now.size ||
                        std::memcmp(old.worldTransform, input.contributors[now.contributor].worldTransform, sizeof(old.worldTransform)) != 0){
                    return fallBackToFull("the receivers changed");
                }
                receivers[r].page = old.page;
                receivers[r].x = old.x;
                receivers[r].y = old.y;
            }
            const std::set<Entity> stale(input.staleLights.begin(), input.staleLights.end());
            std::map<Entity, int> previousIndex;
            for (size_t p = 0; p < previous.lights.size(); p++) previousIndex[previous.lights[p].entity] = (int)p;
            for (RunLight& light : lights){
                const auto found = previousIndex.find(light.input.entity);
                if (found == previousIndex.end()) continue;
                light.previous = found->second;
                if (stale.count(light.input.entity)) continue;
                const BakedLight& old = previous.lights[(size_t)found->second];
                light.trace = false;
                light.kept = true;
                light.channel = old.maskChannel;
                light.bounceChannel = old.bounceChannel;
                light.depthTile = old.depthTile;
                light.overflowed = old.state == LightBakeState::OVERFLOWED;
                light.bounceScale = old.bounceScale;
            }
            return true;
        }

        bool Run::fallBackToFull(const std::string& reason){
            dirty = false;
            result.report.reason = reason;
            for (Receiver& receiver : receivers){
                receiver.page = 0;
                receiver.x = 0;
                receiver.y = 0;
            }
            return false;
        }

        void Run::execute(){
            beginPhase(LightBakePhase::COLLECT);
            if (!validate()) return;
            samples = input.quality == LightBakeQuality::PREVIEW ? bakedlighting::PREVIEW_SAMPLES : bakedlighting::FINAL_SAMPLES;
            setUpLights();
            // docs/specs/baked-probes-and-indirect.md R12: Light Probe Groups past the cap fail before any work
            if (input.settings.lightProbes != LightProbeBakeMode::OFF && input.quality == LightBakeQuality::FINAL){
                std::vector<BakedLightProbe> candidates;
                float spacing = 0.0f;
                if (!placeProbes(input, candidates, spacing, result.findings.probeGroupsOverMax)){
                    fail(LightBakeError::PROBES_OVER_MAX, "probes_over_max: the Light Probe Groups alone place more than max_probes (" +
                         std::to_string(input.settings.maxProbes) + ") probes; raise max_probes or a group's spacing");
                    return;
                }
            }
            // R31: the reflection probes alone, the rest of the previous bake kept as it is
            if (input.reflectionProbesOnly && input.previous){
                occluders.build(input);
                result.data = *input.previous;
                result.data.settings.reflectionBounces = input.settings.reflectionBounces;
                beginPhase(LightBakePhase::REFLECTION_PROBES);
                // (the contributors' and materials' hashes stay the previous bake's: they describe the
                // masks, bounce, indirect layers and probes kept with them, so a change since stays stale)
                if (!captureReflectionProbes()) return;
                result.report.ranDirty = true;
                result.report.reason = "the reflection probes alone";
                result.report.indirectKept = result.data.hasIndirect();
                result.report.indirectLayers = result.data.hasIndirect() ? result.data.pageCount : 0;
                result.report.indirectScale = result.data.indirectScale;
                result.report.probesKept = (uint32_t)result.data.probes.size();
                result.report.probeSpacing = result.data.probeSpacing;
                result.report.pages = result.data.pageCount;
                result.report.pageSize = result.data.pageSize;
                result.report.receivers = (uint32_t)result.data.receivers.size();
                result.report.depthAtlasSize = result.data.depthAtlasSize;
                result.report.raysCast = rays.load();
                endPhase();
                return;
            }
            if (!collect()) return;

            // R20: pack before any ray is cast
            beginPhase(LightBakePhase::PACK);
            dirty = input.previous != nullptr;
            if (dirty) tryDirtyLayout();
            int pageSize = 0, pageCount = 0;
            if (dirty){
                pageSize = input.previous->pageSize;
                pageCount = input.previous->pageCount;
            }else if (!packReceivers(receivers, input.settings.maxAtlasSize, pageSize, pageCount)){
                result.findings.atlasFull = true;
                result.findings.suggestedTexelsPerMeter = largestFittingDensity(input, receivers);
                std::string message = "atlas_full: the receivers do not fit in " + std::to_string(bakedlighting::MAX_PAGES) + " pages of " +
                                      std::to_string(input.settings.maxAtlasSize) + " texels; ";
                if (result.findings.suggestedTexelsPerMeter > 0.0f){
                    char density[32];
                    std::snprintf(density, sizeof(density), "%.1f", result.findings.suggestedTexelsPerMeter);
                    message += std::string("set texels_per_meter to ") + density + " or less, or raise max_atlas_size";
                }else{
                    message += "raise max_atlas_size or lower Scale In Lightmap on the largest meshes";
                }
                fail(LightBakeError::ATLAS_FULL, message);
                return;
            }
            findCandidates();
            if (!computeConflicts()) return;

            // channels: a dirty bake that cannot place its lights in the kept layout runs in full
            const int maskCap = std::min(input.settings.maskChannels, dirty ? input.previous->maskLayersPerPage * 4 : bakedlighting::MAX_MASK_CHANNELS);
            bounce = input.quality == LightBakeQuality::FINAL && input.settings.bounceChannels > 0;
            const int bounceCap = std::min(input.settings.bounceChannels, dirty ? input.previous->bounceLayersPerPage * 4 : bakedlighting::MAX_BOUNCE_CHANNELS);
            int atlasSize = 0;
            bool placed = assign(maskCap, false, result.findings.channelOverflows);
            if (placed && bounce) placed = assign(bounceCap, true, result.findings.bounceChannelOverflows);
            if (placed) placed = assignDepthTiles(atlasSize);
            if (!placed){
                // only a dirty bake gets here: start again as a full bake
                dirty = false;
                for (RunLight& light : lights) light = RunLight{light.input, light.range2, true};
                result.report.reason = "the stale lights do not fit the kept channels or depth tiles";
                result.findings.channelOverflows.clear();
                result.findings.bounceChannelOverflows.clear();
                if (!packReceivers(receivers, input.settings.maxAtlasSize, pageSize, pageCount)){
                    fail(LightBakeError::ATLAS_FULL, "atlas_full: the receivers do not fit; lower texels_per_meter or raise max_atlas_size");
                    return;
                }
                assign(input.settings.maskChannels, false, result.findings.channelOverflows);
                if (bounce) assign(input.settings.bounceChannels, true, result.findings.bounceChannelOverflows);
                assignDepthTiles(atlasSize);
            }
            // no receiver: no page holds a mask or a bounce, so no light takes a channel; each keeps its
            // depth tile, which moving objects take its shadow from (R14, R38), and stays BAKED
            if (pageCount == 0){
                for (RunLight& light : lights){
                    light.channel = -1;
                    light.bounceChannel = -1;
                    light.overflowed = false;
                }
                result.findings.channelOverflows.clear();
                result.findings.bounceChannelOverflows.clear();
            }
            if (bounce){
                bool any = false;
                for (const RunLight& light : lights) any = any || (light.trace && light.bounceChannel >= 0);
                bounce = any;
            }

            beginPhase(LightBakePhase::DIRECT);
            if (!traceDirect()) return;
            beginPhase(LightBakePhase::DEPTH_TILES);
            if (!traceDepthTiles(atlasSize)) return;
            beginPhase(LightBakePhase::BOUNCE);
            if (!traceBounce()) return;
            beginPhase(LightBakePhase::INDIRECT);
            if (!traceIndirect(pageCount)) return;
            beginPhase(LightBakePhase::PROBES);
            if (!traceProbes()) return;
            beginPhase(LightBakePhase::WRITE);
            if (!write(pageSize, pageCount)) return;

            BakedLightingData& data = result.data;
            data.settings = input.settings;
            data.quality = input.quality;
            data.bakedAt = input.bakedAt;
            data.contributors = input.contributorHashes;
            data.settingsHash = input.settingsHash;
            data.materials = input.materialHashes;
            data.ambientHash = input.ambientHash;

            beginPhase(LightBakePhase::REFLECTION_PROBES);
            if (!captureReflectionProbes()) return;

            LightBakeReport& report = result.report;
            report.ranDirty = dirty;
            if (dirty) report.reason = "only lights changed: re-traced the stale and new lights";
            else if (report.reason.empty()) report.reason = "a full bake was asked for";
            for (const RunLight& light : lights){
                if (light.overflowed) report.lightsOverflowed++;
                else report.lightsBaked++;
                if (light.trace) report.lightsRetraced++;
                report.channelsUsed = std::max(report.channelsUsed, light.channel + 1);
                report.bounceChannelsUsed = std::max(report.bounceChannelsUsed, light.bounceChannel + 1);
                if (light.depthTile >= 0) report.depthTiles++;
            }
            report.receivers = (uint32_t)receivers.size();
            for (const Receiver& receiver : receivers) report.texels += receiver.texels.size();
            report.pages = pageCount;
            report.pageSize = pageSize;
            report.channelsMax = input.settings.maskChannels;
            report.bounceChannelsMax = input.quality == LightBakeQuality::FINAL ? input.settings.bounceChannels : 0;
            report.depthAtlasSize = data.depthAtlasSize;
            report.indirectBaked = indirect && !keepIndirect;
            report.indirectKept = keepIndirect;
            report.indirectLayers = data.indirectLayersPerPage * data.pageCount;
            report.indirectScale = data.indirectScale;
            report.probesKept = (uint32_t)data.probes.size();
            report.probesDropped = data.probesDropped;
            report.probesPruned = data.probesPruned;
            report.probeSpacing = data.probeSpacing;
            report.raysCast = rays.load();
            endPhase();
        }

    }

}

namespace jasperengine::editor {

    LightBakeResult LightBaker::bake(const LightBakeInput& input, const LightBakeOptions& options){
        LightBakeResult result;
        lightbake::Run run(input, options, result);
        run.execute();
        return result;
    }

}
