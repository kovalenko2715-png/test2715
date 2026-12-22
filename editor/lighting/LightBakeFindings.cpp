// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "lighting/LightBakeFindings.h"

#include "lighting/LightProbes.h"

#include "lighting/LightBakeCollector.h"

#include "Project.h"
#include "Scene.h"
#include "lighting/LightingTransforms.h"
#include "lighting/BakedLightingRuntime.h"
#include "component/AnimationComponent.h"
#include "component/AnimationPlayerComponent.h"
#include "component/AnimatorComponent.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/PositionTweenComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/RotationTweenComponent.h"
#include "component/ScaleTweenComponent.h"
#include "component/SplineAnimateComponent.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <set>
#include <utility>

namespace jasperengine::editor {

    namespace {

        using mcp::Json;

        template<class T>
        T* lbfFind(const Scene& scene, Entity entity){
            return scene.getComponentArray<T>()->findComponent(entity);
        }

        std::string lbfName(const Scene& scene, Entity entity){
            const std::string name = scene.isEntityCreated(entity) ? scene.getEntityName(entity) : std::string();
            return "'" + (name.empty() ? "Entity " + std::to_string(entity) : name) + "'";
        }

        std::string lbfNumber(double value, int decimals){
            char text[32];
            std::snprintf(text, sizeof(text), "%.*f", decimals, value);
            return text;
        }

        Json lbfVector(const Vector3& v){
            return Json::array({v.x, v.y, v.z});
        }

        // what moves a contributor at run time (R52): a non-static Rigidbody, an animation or a
        // tween on it or on one of its parents
        std::string lbfMover(const Scene& scene, Entity entity){
            for (Entity current = entity; current != NULL_ENTITY;){
                const RigidbodyComponent* body = lbfFind<RigidbodyComponent>(scene, current);
                if (body && body->type != BodyType::STATIC) return body->type == BodyType::DYNAMIC ? "a Dynamic Rigidbody" : "a Kinematic Rigidbody";
                if (lbfFind<AnimatorComponent>(scene, current) || lbfFind<AnimationPlayerComponent>(scene, current) ||
                        lbfFind<AnimationComponent>(scene, current) || lbfFind<SplineAnimateComponent>(scene, current)){
                    return current == entity ? "an animation" : "an animation on " + lbfName(scene, current);
                }
                if (lbfFind<PositionTweenComponent>(scene, current) || lbfFind<RotationTweenComponent>(scene, current) ||
                        lbfFind<ScaleTweenComponent>(scene, current)){
                    return current == entity ? "a tween" : "a tween on " + lbfName(scene, current);
                }
                current = lightingtransform::parentOf(scene, current);
            }
            return "";
        }

        // the model file a mesh comes from (its own Model or a parent's), "" for a primitive or a
        // generated mesh
        std::string lbfModelOf(const Scene& scene, Entity entity){
            for (Entity current = entity; current != NULL_ENTITY;){
                const ModelComponent* model = lbfFind<ModelComponent>(scene, current);
                if (model && !model->filename.empty()) return model->filename.path;
                current = lightingtransform::parentOf(scene, current);
            }
            return "";
        }

        int lbfCodeOrder(const std::string& code){
            for (size_t i = 0; i < std::size(LIGHT_BAKE_FINDING_CODES); i++){
                if (code == LIGHT_BAKE_FINDING_CODES[i]) return (int)i;
            }
            return (int)std::size(LIGHT_BAKE_FINDING_CODES);
        }

        LightBakeFix lbfBakeFix(Json arguments = Json::object()){
            return LightBakeFix{"Lighting window > Generate Lighting", "bake_lighting", std::move(arguments)};
        }

        LightBakeFix lbfSetFix(const std::string& control, Entity entity, const char* component, Json values){
            Json arguments = Json::object();
            if (entity != NULL_ENTITY) arguments["entity"] = entity;
            arguments["values"] = Json{{component, std::move(values)}};
            return LightBakeFix{control, "set_properties", std::move(arguments)};
        }

        LightBakeFix lbfSettingFix(const std::string& control, const char* setting, Json value){
            return LightBakeFix{"Lighting window > Settings > " + control + ", then Generate Lighting", "bake_lighting",
                                Json{{"settings", Json{{setting, std::move(value)}}}}};
        }

        // the fix of a receiver whose lightmap UV set cannot be used: a model makes one; another
        // mesh stops receiving and takes the moving-object path (R67)
        LightBakeFix lbfUvFix(const Scene& scene, Entity entity, const Project* project){
            std::string model;
            if (project){
                const std::string asset = LightBakeCollector::modelOf(scene, entity, *project);
                if (!asset.empty()) model = project->normalizeToProjectRelative(project->getAssetsPath() / asset).generic_string();
            }else{
                model = lbfModelOf(scene, entity);
            }
            if (!model.empty()){
                return LightBakeFix{"Model import settings > Generate Lightmap UVs", "set_model_import_settings",
                                    Json{{"paths", Json::array({model})}, {"settings", Json{{"generate_lightmap_uvs", true}}}}};
            }
            return lbfSetFix("Mesh > Receive Shadows (off: it occludes and is lit as a moving object)", entity, "Mesh",
                             Json{{"receiveShadows", false}});
        }

        const char* lbfUvProblemName(LightmapUvState state){
            switch (state){
                case LightmapUvState::MISSING: return "missing";
                case LightmapUvState::OUT_OF_RANGE: return "out_of_range";
                case LightmapUvState::OVERLAP: return "overlap";
                case LightmapUvState::VALID: break;
            }
            return "valid";
        }

        double lbfDistanceToBox(const Vector3& point, const AABB& box){
            const Vector3& lo = box.getMinimum();
            const Vector3& hi = box.getMaximum();
            const double dx = std::max({(double)lo.x - point.x, 0.0, (double)point.x - hi.x});
            const double dy = std::max({(double)lo.y - point.y, 0.0, (double)point.y - hi.y});
            const double dz = std::max({(double)lo.z - point.z, 0.0, (double)point.z - hi.z});
            const double outside = std::sqrt(dx * dx + dy * dy + dz * dz);
            // a light inside the bounds (a room around it) is as far as their centre
            return outside > 0.0 ? outside : (double)(box.getCenter() - point).length();
        }

        const LightBakeChannelOverflow* lbfOverflowOf(const std::vector<LightBakeChannelOverflow>* overflows, Entity light){
            if (!overflows) return nullptr;
            for (const LightBakeChannelOverflow& overflow : *overflows){
                if (overflow.light == light) return &overflow;
            }
            return nullptr;
        }

        LightBakeFindings::FallbacksFn& lbfFallbacksProvider(){
            static LightBakeFindings::FallbacksFn provider;
            return provider;
        }

        void lbfOverflowDetails(Json& details, const LightBakeChannelOverflow* overflow){
            if (!overflow) return;
            Json with = Json::array();
            for (Entity other : overflow->collidedWith) with.push_back(other);
            details["collided_with"] = with;
            details["position"] = lbfVector(overflow->position);
        }

    }

    const char* lightBakeFindingSeverityName(LightBakeFindingSeverity severity){
        switch (severity){
            case LightBakeFindingSeverity::Info: return "info";
            case LightBakeFindingSeverity::Warning: return "warning";
            case LightBakeFindingSeverity::Error: return "error";
        }
        return "";
    }

    uint64_t lightBakeMemoryBytes(const BakedLightingData& data){
        // (docs/specs/baked-probes-and-indirect.md R43: the indirect layers are in `layers`; a probe is
        // 64 bytes in memory)
        return (uint64_t)data.layers.size() + (uint64_t)data.depth.size() * sizeof(uint16_t) + (uint64_t)data.probes.size() * 64u;
    }


    void LightBakeFindings::setFallbacksProvider(FallbacksFn provider){
        lbfFallbacksProvider() = std::move(provider);
    }

    std::vector<LightBakeVariantFallback> LightBakeFindings::fallbacksOf(Scene& scene){
        return lbfFallbacksProvider() ? lbfFallbacksProvider()(scene) : std::vector<LightBakeVariantFallback>();
    }

    std::vector<LightBakeFinding> LightBakeFindings::compute(const LightBakeFindingsInput& input){
        std::vector<LightBakeFinding> out;
        if (!input.scene) return out;
        const Scene& scene = *input.scene;
        const BakedLightingData* data = input.data;
        const LightBakeFindingsData* last = input.lastBake;
        const std::vector<Entity> lights = LightBakeCollector::bakedLights(scene);
        const std::vector<Entity> contributors = LightBakeCollector::contributors(scene);

        auto add = [&](const char* code, LightBakeFindingSeverity severity, Entity entity, std::string message, Json details, LightBakeFix fix){
            LightBakeFinding finding;
            finding.code = code;
            finding.severity = severity;
            finding.entity = entity;
            finding.message = std::move(message);
            finding.details = std::move(details);
            finding.fix = std::move(fix);
            out.push_back(std::move(finding));
        };

        // not_baked, bake_stale
        if (!lights.empty() && !data){
            Json listed = Json::array();
            for (Entity light : lights) listed.push_back(light);
            add("not_baked", LightBakeFindingSeverity::Warning, NULL_ENTITY,
                std::to_string(lights.size()) + " Mixed light" + (lights.size() == 1 ? "" : "s") +
                    " and no bake: they draw as Realtime lights until the scene is baked",
                Json{{"lights", listed}}, lbfBakeFix());
        }
        if (data && input.staleness){
            for (const LightBakeLightStatus& status : input.staleness->lights){
                if (status.state == LightBakeState::NOT_BAKED){
                    add("not_baked", LightBakeFindingSeverity::Warning, status.entity,
                        lbfName(scene, status.entity) + " is not in the bake: it draws as a Realtime light until the next bake",
                        Json::object(), lbfBakeFix());
                }else if (status.state == LightBakeState::STALE){
                    Json reasons = Json::array();
                    for (const char* name : lightStaleReasonNames(status.reasons)) reasons.push_back(name);
                    Json details{{"reasons", reasons}};
                    std::string why;
                    if (status.reasons & LIGHT_STALE_LIGHT_MOVED){
                        details["moved_by"] = status.movedBy;
                        why = "moved " + lbfNumber(status.movedBy, 2) + " m since the bake";
                    }else{
                        why = lightStaleReasonNames(status.reasons).front();
                    }
                    add("bake_stale", LightBakeFindingSeverity::Warning, status.entity,
                        lbfName(scene, status.entity) + " needs a bake (" + why + "): it draws as a Realtime light until then",
                        std::move(details), lbfBakeFix());
                }
            }
        }

        // bake_is_preview
        if (data && data->quality == LightBakeQuality::PREVIEW){
            add("bake_is_preview", LightBakeFindingSeverity::Info, NULL_ENTITY,
                "The scene's bake is a preview: 1 sample a texel and no bounce light", Json::object(), lbfBakeFix(Json{{"quality", "final"}}));
        }

        // no_contributors (not while a mesh with the switch is still loading)
        if (!lights.empty() && contributors.empty() && LightBakeCollector::loadingContributors(scene, input.project).empty()){
            add("no_contributors", LightBakeFindingSeverity::Error, NULL_ENTITY,
                "No mesh contributes to baked lighting, so the Mixed lights have nothing to bake: turn on Contribute Baked "
                "Lighting on the static meshes",
                Json::object(), lbfSetFix("Mesh > Lighting > Contribute Baked Lighting", NULL_ENTITY, "Mesh", Json{{"contributeBakedLighting", true}}));
        }

        // mesh_missing_lightmap_uv, mesh_uv_overlap: receivers only (an occluder needs no lightmap UVs)
        // Each is reported on the entity that holds the switch (a Model's own, for the meshes of its
        // nodes): the one the Inspector shows and a fix writes; `details.mesh` names the mesh
        auto meshes = scene.getComponentArray<MeshComponent>();
        std::set<std::pair<std::string, Entity>> reportedUv;
        for (Entity entity : contributors){
            const MeshComponent& mesh = *meshes->findComponent(entity);
            if (!mesh.receiveShadows) continue;
            const Entity owner = LightBakeCollector::contributionOwner(scene, entity);
            // its lightmap set may still be on its way (R18)
            if (!LightBakeCollector::loadingReason(scene, entity, input.project).empty()) continue;
            LightmapUvState state = LightBakeCollector::uvState(scene, entity);
            Json submeshes = Json::array();
            if (last){
                for (const LightBakeUvFinding& problem : last->uvProblems){
                    if (problem.entity != entity) continue;
                    submeshes.push_back(problem.submesh);
                    if (state == LightmapUvState::VALID){
                        state = problem.problem == LightBakeUvProblem::MISSING ? LightmapUvState::MISSING
                              : problem.problem == LightBakeUvProblem::OUT_OF_RANGE ? LightmapUvState::OUT_OF_RANGE : LightmapUvState::OVERLAP;
                    }
                }
            }
            if (state == LightmapUvState::VALID) continue;
            const char* code = state == LightmapUvState::MISSING ? "mesh_missing_lightmap_uv" : "mesh_uv_overlap";
            if (!reportedUv.insert({code, owner}).second) continue;
            Json details{{"problem", lbfUvProblemName(state)}, {"mesh", entity}};
            if (!submeshes.empty()) details["submeshes"] = submeshes;
            if (state == LightmapUvState::MISSING){
                add(code, LightBakeFindingSeverity::Warning, owner,
                    lbfName(scene, owner) + " has no lightmap UV set (a second UV set): it occludes but is lit as a moving object",
                    std::move(details), lbfUvFix(scene, entity, input.project));
            }else{
                add(code, LightBakeFindingSeverity::Warning, owner,
                    lbfName(scene, owner) + "'s lightmap UV set " +
                        (state == LightmapUvState::OUT_OF_RANGE ? "leaves the unit square" : "overlaps itself") +
                        ": it occludes but is lit as a moving object",
                    std::move(details), lbfUvFix(scene, entity, input.project));
            }
        }

        // contributor_can_move
        std::set<Entity> reportedMovers;
        for (Entity contributor : contributors){
            const std::string mover = lbfMover(scene, contributor);
            const Entity entity = LightBakeCollector::contributionOwner(scene, contributor);
            if (mover.empty() || !reportedMovers.insert(entity).second) continue;
            add("contributor_can_move", LightBakeFindingSeverity::Warning, entity,
                lbfName(scene, entity) + " contributes to baked lighting but has " + mover +
                    ": its baked shadows stay where it was baked when it moves",
                Json{{"mover", mover}},
                lbfSetFix("Mesh > Lighting > Contribute Baked Lighting", entity, "Mesh", Json{{"contributeBakedLighting", false}}));
        }

        // channel_overflow, bounce_channel_overflow, depth_tile_overflow: the bake's lights, with the
        // last bake's partners and places when it ran this session
        if (data){
            const int maskChannels = data->settings.maskChannels;
            for (const BakedLight& light : data->lights){
                if (light.state != LightBakeState::OVERFLOWED) continue;
                Json details = Json::object();
                lbfOverflowDetails(details, lbfOverflowOf(last ? &last->channelOverflows : nullptr, light.entity));
                const LightBakeFix fix = maskChannels < bakedlighting::MAX_MASK_CHANNELS
                    ? lbfSettingFix("Mask Channels", "mask_channels", maskChannels + 4)
                    : lbfSetFix("Light > Range", light.entity, "Light", Json{{"range", std::floor(light.range * 8.0f) / 10.0f}});
                add("channel_overflow", LightBakeFindingSeverity::Error, light.entity,
                    lbfName(scene, light.entity) + " found no free shadow mask channel: more than " + std::to_string(maskChannels) +
                        " Mixed lights overlap where it shines, so it draws as a Realtime light",
                    std::move(details), fix);
            }
            const bool bounceBaked = data->quality == LightBakeQuality::FINAL && data->settings.bounceChannels > 0;
            for (const BakedLight& light : data->lights){
                if (!bounceBaked || !light.bounce || light.bounceChannel >= 0 || light.state != LightBakeState::BAKED) continue;
                Json details = Json::object();
                lbfOverflowDetails(details, lbfOverflowOf(last ? &last->bounceChannelOverflows : nullptr, light.entity));
                const int channels = data->settings.bounceChannels;
                const LightBakeFix fix = channels < bakedlighting::MAX_BOUNCE_CHANNELS
                    ? lbfSettingFix("Bounce Channels", "bounce_channels", channels + 4)
                    : lbfSetFix("Light > Bounce > Bake Bounce", light.entity, "Light", Json{{"bakeBounce", false}});
                add("bounce_channel_overflow", LightBakeFindingSeverity::Warning, light.entity,
                    lbfName(scene, light.entity) + " found no free bounce channel: it keeps its direct light without bounce light",
                    std::move(details), fix);
            }
            if (data->depthAtlasSize > 0){
                for (const BakedLight& light : data->lights){
                    if (light.depthTile >= 0 || light.state != LightBakeState::BAKED) continue;
                    const int size = data->settings.depthTileSize;
                    const LightBakeFix fix = size > 32 ? lbfSettingFix("Depth Tile Size", "depth_tile_size", size / 2)
                                                       : lbfSetFix("Light > Range", light.entity, "Light", Json{{"range", std::floor(light.range * 8.0f) / 10.0f}});
                    add("depth_tile_overflow", LightBakeFindingSeverity::Warning, light.entity,
                        lbfName(scene, light.entity) + " has no depth tile (the depth atlas is full): moving objects take its shadow "
                            "only from a shadow map",
                        Json::object(), fix);
                }
            }
        }

        // atlas_full: a bake refused this session
        if (last && last->atlasFull){
            const BakedLightingSettings settings = LightBakeCollector::settingsOf(scene);
            Json details{{"texels_per_meter", settings.texelsPerMeter}, {"max_atlas_size", settings.maxAtlasSize}};
            LightBakeFix fix;
            if (last->suggestedTexelsPerMeter > 0.0f){
                details["suggested_texels_per_meter"] = last->suggestedTexelsPerMeter;
                fix = lbfSettingFix("Texels Per Meter", "texels_per_meter", last->suggestedTexelsPerMeter);
            }else{
                fix = lbfSettingFix("Max Atlas Size", "max_atlas_size", 4096);
            }
            add("atlas_full", LightBakeFindingSeverity::Error, NULL_ENTITY,
                "The receivers do not fit in " + std::to_string(bakedlighting::MAX_PAGES) + " atlas pages of " +
                    std::to_string(settings.maxAtlasSize) + " texels",
                std::move(details), fix);
        }

        // memory_over_budget
        if (data){
            const uint64_t bytes = lightBakeMemoryBytes(*data);
            Json over = Json::array();
            if (bytes > LIGHT_BAKE_BUDGET_MOBILE) over.push_back("mobile");
            if (bytes > LIGHT_BAKE_BUDGET_WEB) over.push_back("web");
            if (bytes > LIGHT_BAKE_BUDGET_DESKTOP) over.push_back("desktop");
            if (!over.empty()){
                add("memory_over_budget", LightBakeFindingSeverity::Warning, NULL_ENTITY,
                    "The bake takes " + lbfNumber((double)bytes / (1024.0 * 1024.0), 1) + " MB, over the budget of " +
                        over.front().get<std::string>() + " (16 MB on Android and iOS, 32 MB on the web, 96 MB on desktop)",
                    Json{{"bytes", bytes}, {"over", over}},
                    lbfSettingFix("Texels Per Meter", "texels_per_meter", std::max(1.0f, std::floor(data->settings.texelsPerMeter * 5.0f) / 10.0f)));
            }
        }

        // texel_density_low: a receiver's texel wider than an eighth of the distance to a light it gets
        if (data){
            std::set<Entity> reported;
            for (size_t r = 0; r < data->receivers.size(); r++){
                const BakedReceiver& receiver = data->receivers[r];
                if (receiver.size <= 0 || receiver.lights.empty() || reported.count(receiver.entity)) continue;
                const MeshComponent* mesh = meshes->findComponent(receiver.entity);
                AABB bounds;
                if (!mesh || !LightBakeCollector::worldBounds(scene, receiver.entity, *mesh, bounds)) continue;
                const double area = r < input.receiverAreas.size() ? input.receiverAreas[r]
                                                                   : LightBakeCollector::submeshWorldArea(scene, receiver.entity, receiver.submesh);
                if (!(area > 0.0)) continue;
                const double texel = std::sqrt(area) / (double)receiver.size;
                double nearest = -1.0;
                Entity nearestLight = NULL_ENTITY;
                for (const BakedReceiverLight& reach : receiver.lights){
                    // a light that reaches it only by bounce casts no shadow edge on it
                    if (reach.light >= data->lights.size() || reach.meanCoverage == 0) continue;
                    const BakedLight& light = data->lights[reach.light];
                    const double distance = lbfDistanceToBox(light.position, bounds);
                    if (nearest < 0.0 || distance < nearest){
                        nearest = distance;
                        nearestLight = light.entity;
                    }
                }
                if (nearest < 0.0 || texel <= nearest / 8.0) continue;
                reported.insert(receiver.entity);
                const float scale = std::min(16.0f, (float)std::ceil(mesh->lightmapScale * texel / (nearest / 8.0) * 10.0) / 10.0f);
                add("texel_density_low", LightBakeFindingSeverity::Info, receiver.entity,
                    lbfName(scene, receiver.entity) + "'s lightmap texels are " + lbfNumber(texel, 2) + " m wide, coarse for " +
                        lbfName(scene, nearestLight) + " " + lbfNumber(nearest, 2) + " m away: its shadow edges will be blurred",
                    Json{{"texel_size", texel}, {"light", nearestLight}, {"distance", nearest}},
                    lbfSetFix("Mesh > Lighting > Scale In Lightmap, then Generate Lighting", receiver.entity, "Mesh", Json{{"lightmapScale", scale}}));
            }
        }

        // light_demoted: in Play, R35's guards (a baked light or receiver off its baked place): the
        // runtime's when it holds this bake, else the same rule on the data
        const BakedLightingRuntime* runtime = scene.findBakedLightingRuntime();
        if (runtime && runtime->getData() != data) runtime = nullptr;
        if (input.playing && data){
            auto lightArray = scene.getComponentArray<LightComponent>();
            for (const BakedLight& baked : data->lights){
                if (baked.state != LightBakeState::BAKED) continue;
                const LightComponent* light = lightArray->findComponent(baked.entity);
                Vector3 position;
                if (!light || !lightingtransform::worldPosition(scene, baked.entity, position)) continue;
                const float moved = (position - baked.position).length();
                const bool demoted = runtime ? runtime->isLightDemoted(baked.entity)
                                             : moved > bakedlighting::POSITION_TOLERANCE || light->range > baked.range;
                if (!demoted) continue;
                add("light_demoted", LightBakeFindingSeverity::Info, baked.entity,
                    lbfName(scene, baked.entity) + (moved > bakedlighting::POSITION_TOLERANCE ? " moved off its baked place"
                                                                                             : " shines past its baked range") +
                        ": it draws as a Realtime light until it is back",
                    Json{{"moved_by", moved}, {"range", light->range}, {"baked_range", baked.range}}, lbfBakeFix());
            }
            std::set<Entity> moved;
            for (const BakedReceiver& receiver : data->receivers){
                Matrix4 matrix;
                if (!lightingtransform::modelMatrix(scene, receiver.entity, matrix) || moved.count(receiver.entity)) continue;
                const bool offPlace = runtime ? !runtime->isSamplingReceiver(receiver.entity)
                                              : std::memcmp((const float*)matrix, receiver.worldTransform, sizeof(receiver.worldTransform)) != 0;
                if (!offPlace) continue;
                moved.insert(receiver.entity);
                add("light_demoted", LightBakeFindingSeverity::Info, receiver.entity,
                    lbfName(scene, receiver.entity) + " moved off its baked place: it is lit as a moving object until it is back",
                    Json::object(), lbfBakeFix());
            }
        }

        // variant_without_baked_lighting (R55)
        for (const LightBakeVariantFallback& fallback : input.fallbacks){
            add("variant_without_baked_lighting", LightBakeFindingSeverity::Warning, fallback.entity,
                "Material '" + fallback.material + "' on " + lbfName(scene, fallback.entity) +
                    " needs too many textures for baked lighting on this backend: its Mixed lights light it unshadowed",
                Json{{"material", fallback.material}, {"submesh", fallback.submesh}},
                lbfSetFix("Material > Occlusion texture (drop a texture map)", fallback.entity, "Mesh",
                          Json{{"submeshes[" + std::to_string(fallback.submesh) + "].material.occlusionTexture", nullptr}}));
        }

        // effect_flash_rate: Strobe alternates its two levels each step (a flash every two steps),
        // Flicker drops to its Minimum on half its steps (a flash every four, on average)
        auto lightArray = scene.getComponentArray<LightComponent>();
        std::vector<std::pair<Entity, const LightComponent*>> effects;
        for (size_t i = 0; i < lightArray->size(); i++){
            const LightComponent& light = lightArray->getComponentFromIndex(i);
            if (light.effect == LightEffect::STROBE || light.effect == LightEffect::FLICKER) effects.push_back({lightArray->getEntity(i), &light});
        }
        std::sort(effects.begin(), effects.end(), [](const auto& a, const auto& b){ return a.first < b.first; });
        for (const auto& [entity, light] : effects){
            const float stepsPerFlash = light->effect == LightEffect::STROBE ? 2.0f : 4.0f;
            const float flashes = light->effectRate / stepsPerFlash;
            if (light->effectMinimum >= 0.5f || flashes <= 3.0f) continue;
            add("effect_flash_rate", LightBakeFindingSeverity::Info, entity,
                lbfName(scene, entity) + " flashes about " + lbfNumber(flashes, 1) +
                    " times a second below half brightness, which can trouble photosensitive players",
                Json{{"flashes_per_second", flashes}},
                lbfSetFix("Light > Effect > Rate", entity, "Light", Json{{"effectRate", 3.0f * stepsPerFlash}}));
        }

        // docs/specs/baked-probes-and-indirect.md R36: indirect_stale
        const LightBakeStaleness* staleness = input.staleness;
        if (staleness && staleness->indirectWanted && staleness->indirectReasons != 0){
            Json reasons = Json::array();
            for (const char* name : indirectStaleReasonNames(staleness->indirectReasons)) reasons.push_back(name);
            const bool notBaked = (staleness->indirectReasons & INDIRECT_STALE_NOT_BAKED) != 0;
            add("indirect_stale", LightBakeFindingSeverity::Warning, NULL_ENTITY,
                notBaked ? std::string("Baked Indirect or Light Probes are on and the scene's final bake has none: receivers and moving "
                                       "objects keep the scene ambient until the next bake")
                         : std::string("The bake's indirect light and light probes no longer match the scene (") + indirectStaleReasonNames(staleness->indirectReasons).front() +
                               "): they show the lighting of the last bake until the next",
                Json{{"reasons", reasons}}, lbfBakeFix());
        }

        // R37: reflection_probe_stale
        if (staleness){
            for (const LightBakeReflectionStatus& status : staleness->reflectionProbes){
                if (status.reasons == 0) continue;
                Json reasons = Json::array();
                for (const char* name : reflectionStaleReasonNames(status.reasons)) reasons.push_back(name);
                Json details{{"reasons", reasons}};
                std::string why;
                if (status.reasons & REFLECTION_STALE_NOT_BAKED){
                    why = "it has no baked texture: no mesh reflects it";
                }else if (status.reasons & REFLECTION_STALE_PROBE_MOVED){
                    details["moved_by"] = status.movedBy;
                    why = "moved " + lbfNumber(status.movedBy, 2) + " m since its capture";
                }else{
                    why = std::string(reflectionStaleReasonNames(status.reasons).front()) + " since its capture";
                }
                add("reflection_probe_stale", LightBakeFindingSeverity::Warning, status.entity,
                    lbfName(scene, status.entity) + " (a Baked Reflection Probe) needs a bake: " + why, std::move(details),
                    LightBakeFix{"Reflection Probe > Bake, or Lighting window > Generate Lighting", "bake_lighting", Json::object()});
            }
        }

        // R38: probe_coverage_gap, the meshes that take probes with none in reach
        if (data && !data->probes.empty()){
            lightprobes::Index index;
            index.build(data->probes, data->probeSpacing);
            std::set<std::pair<Entity, uint32_t>> receivers;
            if (data->hasIndirect()){
                for (const BakedReceiver& receiver : data->receivers) receivers.insert({receiver.entity, 0});
            }
            Json gaps = Json::array();
            size_t count = 0;
            for (size_t i = 0; i < meshes->size(); i++){
                const MeshComponent& mesh = meshes->getComponentFromIndex(i);
                const Entity entity = meshes->getEntity(i);
                if (!mesh.enabled || !mesh.receiveLights || mesh.lightProbeUsage != LightProbeUsage::BLEND_PROBES || mesh.numSubmeshes == 0) continue;
                if (receivers.count({entity, 0})) continue;
                AABB bounds;
                if (!LightBakeCollector::worldBounds(scene, entity, mesh, bounds)) continue;
                lightprobes::Blend blend;
                if (index.blend(data->probes, bounds.getCenter(), blend)) continue;
                count++;
                if (gaps.size() < 32){
                    const Vector3 c = bounds.getCenter();
                    gaps.push_back(Json{{"entity", entity}, {"name", scene.getEntityName(entity)}, {"position", Json::array({c.x, c.y, c.z})}});
                }
            }
            if (count > 0){
                add("probe_coverage_gap", LightBakeFindingSeverity::Warning, NULL_ENTITY,
                    std::to_string(count) + " mesh" + (count == 1 ? "" : "es") + " that take light probes " + (count == 1 ? "has" : "have") +
                        " none within " + lbfNumber(index.getReach(), 1) + " m: they keep the scene ambient. Add a Light Probe Group over "
                        "them (GameObject > Light > Light Probe Group) or lower Probe Spacing, then bake",
                    Json{{"meshes", gaps}, {"count", count}},
                    LightBakeFix{"GameObject > Light > Light Probe Group over them, then Generate Lighting", "create_entity",
                                 Json{{"components", Json::array({"LightProbeGroup"})}}});
            }
        }

        // R39: probes_over_max, from the last bake
        if (last && !last->probeGroupsOverMax.empty()){
            Json groups = Json::array();
            for (Entity group : last->probeGroupsOverMax) groups.push_back(group);
            add("probes_over_max", LightBakeFindingSeverity::Error, last->probeGroupsOverMax.front(),
                "The Light Probe Groups alone place more probes than Max Light Probes: raise it, or a group's Spacing",
                Json{{"groups", groups}}, lbfSettingFix("Max Light Probes", "max_probes", bakedlighting::MAX_MAX_PROBES));
        }

        std::stable_sort(out.begin(), out.end(), [](const LightBakeFinding& a, const LightBakeFinding& b){
            const int oa = lbfCodeOrder(a.code), ob = lbfCodeOrder(b.code);
            return oa != ob ? oa < ob : a.entity < b.entity;
        });
        return out;
    }

}
