// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Baked lighting, light presets and light effect checks (docs/specs/S105-baked-dynamic-lighting.md
// R73-R76): apply_light_preset (LightPresetCmd, shared with GameObject > Light > Presets) and
// get_lighting_info. The Light's fields themselves are set_properties' (reflection). The Baked
// Indirect, light probe and Baked Reflection Probe parts are docs/specs/baked-probes-and-indirect.md
// R54, R55.
#include "McpTools.h"

#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpRefs.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"
#include "mcp/McpValues.h"

#include "Catalog.h"
#include "command/CommandGroup.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/LightPresetCmd.h"
#include "command/type/ScenePropertyCmd.h"
#include "component/LightComponent.h"
#include "EditorHost.h"
#include "lighting/BakedLightingRuntime.h"
#include "lighting/LightBakeCollector.h"
#include "lighting/LightBakeEditor.h"
#include "lighting/LightBakeFindings.h"
#include "lighting/LightBakeStaleness.h"
#include "lighting/LightEffectChecks.h"
#include "lighting/LightModeRules.h"
#include "lighting/LightPresets.h"
#include "lighting/LightProbes.h"
#include "lighting/LightingTransforms.h"
#include "component/MeshComponent.h"
#include "mcp/McpJobs.h"
#include "Project.h"
#include "util/Scheduler.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor::mcp {

namespace {

using namespace schema;

double roundLighting(double value) {
    return std::round(value * 1000.0) / 1000.0;
}

// an enum read as its name, for the text summary
std::string lightingWord(const Json& value) {
    return value.is_string() ? value.get<std::string>() : value.dump();
}

std::string lightPresetIds() {
    std::string ids;
    for (const LightPreset* preset : LightPresetCmd::listed())
        ids += (ids.empty() ? "" : ", ") + std::string(preset->id);
    return ids;
}

// The Light's reflected fields `names` as set_properties writes them ({"effect": "candle", "effectMinimum": 0.25})
Json lightFieldsJson(Project* project, Scene* scene, Entity entity, const std::vector<std::string>& names) {
    const std::map<std::string, PropertyData> properties = Catalog::findEntityProperties(scene, entity, ComponentType::LightComponent);
    Json fields = Json::object();
    for (const std::string& name : names) {
        auto property = properties.find(name);
        if (property != properties.end() && property->second.ref)
            fields[name] = McpValues::toJson(project, ComponentType::LightComponent, name, property->second);
    }
    return fields;
}

std::vector<std::string> effectFieldNames(LightEffect effect) {
    static const std::pair<uint32_t, const char*> names[] = {
        {lightmode::EFFECT_SPEED, "effectSpeed"}, {lightmode::EFFECT_MINIMUM, "effectMinimum"}, {lightmode::EFFECT_PHASE, "effectPhase"},
        {lightmode::EFFECT_RATE, "effectRate"}, {lightmode::EFFECT_SEED, "effectSeed"}};
    std::vector<std::string> fields;
    const uint32_t inputs = lightmode::effectInputs(effect);
    for (const auto& entry : names) {
        if (inputs & entry.first) fields.push_back(entry.second);
    }
    return fields;
}

std::vector<std::string> patternFieldNames(LightPattern pattern) {
    static const std::pair<uint32_t, const char*> names[] = {
        {lightmode::PATTERN_SPEED, "patternSpeed"}, {lightmode::PATTERN_FREQUENCY, "patternFrequency"},
        {lightmode::PATTERN_PHASE, "patternPhase"}, {lightmode::PATTERN_ROTOR_CENTER, "rotorCenter"},
        {lightmode::PATTERN_DISCO_VERTICAL_SPEED, "discoVerticalSpeed"}, {lightmode::PATTERN_CONE, "innerConeCos"},
        {lightmode::PATTERN_CONE, "outerConeCos"}, {lightmode::PATTERN_SHIMMER_SCALE, "shimmerScale"},
        {lightmode::PATTERN_SHIMMER_MINIMUM, "shimmerMinimum"}};
    std::vector<std::string> fields;
    const uint32_t inputs = lightmode::patternInputs(pattern);
    for (const auto& entry : names) {
        if (inputs & entry.first) fields.push_back(entry.second);
    }
    return fields;
}

SceneProject* lightingScene(const CallPtr& call) {
    Project* project = call->ctx().project();
    const Json& args = call->args();
    std::string error;
    SceneProject* scene = McpRefs::resolveScene(project, args.contains("scene") ? args["scene"] : Json(), error);
    if (!scene) {
        call->fail(error);
        return nullptr;
    }
    if (!scene->scene) {
        call->fail(McpRefs::notOpenError(project, *scene));
        return nullptr;
    }
    return scene;
}

// ------------------------------------------------------------------ apply_light_preset

void listLightPresets(const CallPtr& call) {
    Json presets = Json::array();
    for (const LightPreset* preset : LightPresetCmd::listed()) {
        presets.push_back({{"id", preset->id}, {"name", preset->name}, {"description", preset->description},
                           {"fields", LightPresets::fieldNames(*preset)}});
    }
    call->ok(std::to_string(presets.size()) + " light presets: " + lightPresetIds() + ".",
             {{"presets", presets},
              {"next", "apply_light_preset {preset, entity} sets a preset's fields on a Light; {preset} alone creates its light."}});
}

void applyLightPresetTool(const CallPtr& call) {
    const Json& args = call->args();
    if (!args.contains("preset") || args["preset"].is_null()) {
        if (args.contains("entity") || args.contains("position") || args.contains("parent")) {
            call->fail("Pass preset with entity, position or parent: " + lightPresetIds() + ".");
            return;
        }
        listLightPresets(call);
        return;
    }
    Project* project = call->ctx().project();
    SceneProject* scene = lightingScene(call);
    if (!scene) return;
    const uint32_t sceneId = scene->id;
    const std::string id = args["preset"].is_string() ? args["preset"].get<std::string>() : std::string();
    const LightPreset* preset = LightPresetCmd::findListed(id);
    if (!preset) {
        call->fail(LightPresetCmd::unknownIdError(id) + ".");
        return;
    }
    std::string error;
    Entity entity = NULL_ENTITY;
    bool created = false;
    LightPresetPlacement placement;
    if (args.contains("entity") && !args["entity"].is_null()) {
        if (args.contains("position") || args.contains("parent")) {
            call->fail("position and parent are for a light the preset creates: leave them out with entity.");
            return;
        }
        entity = McpRefs::resolveEntity(scene, args["entity"], error);
        if (entity == NULL_ENTITY) {
            call->fail(error);
            return;
        }
        Command* cmd = LightPresetCmd::apply(project, sceneId, entity, *preset, error);
        if (!cmd && !error.empty()) {
            call->fail(error + ".");
            return;
        }
        if (cmd && !runSceneCommand(sceneId, cmd, error)) {
            call->fail(error);
            return;
        }
        if (!cmd) {
            call->ok("\"" + scene->scene->getEntityName(entity) + "\" already has every field of " + preset->id + ": nothing changed.",
                     {{"changed", false}, {"entity", McpRefs::entityJson(scene, entity)}, {"preset", preset->id},
                      {"fields", lightFieldsJson(project, scene->scene, entity, LightPresets::fieldNames(*preset))}});
            return;
        }
    } else {
        // a parent or a surface made or moved by the previous calls is where it is now
        McpValues::refreshTransforms(scene);
        Entity parent = NULL_ENTITY;
        if (args.contains("parent") && !args["parent"].is_null()) {
            parent = McpRefs::resolveEntity(scene, args["parent"], error);
            if (parent == NULL_ENTITY) {
                call->fail("parent: " + error);
                return;
            }
            if (!McpRefs::hasComponent(scene, parent, ComponentType::Transform)) {
                call->fail("parent \"" + scene->scene->getEntityName(parent) + "\" has no Transform: it cannot hold children.");
                return;
            }
        }
        if (args.contains("position") && !args["position"].is_null()) {
            if (!McpValues::parseVector3(args["position"], placement.position) || !placement.position.isValid()) {
                call->fail("position must be [x, y, z] in world units.");
                return;
            }
        } else {
            placement = LightPresetCmd::placeAtSceneView(scene);
        }
        CreateEntityCmd* cmd = LightPresetCmd::create(project, sceneId, *preset, parent, placement);
        if (!runSceneCommand(sceneId, cmd, error, "The light could not be created.")) {
            call->fail(error);
            return;
        }
        entity = cmd->getEntity();
        created = true;
    }

    std::vector<std::string> names = LightPresets::fieldNames(*preset);
    if (created) {
        names.insert(names.begin(), {"type", "range", "intensity"});
    }
    const LightComponent& light = scene->scene->getComponent<LightComponent>(entity);
    const std::string entityName = scene->scene->getEntityName(entity);
    Json data = {{"changed", true}, {"created", created}, {"entity", McpRefs::entityJson(scene, entity)}, {"preset", preset->id},
                 {"fields", lightFieldsJson(project, scene->scene, entity, names)}};
    std::string text;
    if (created) {
        data["position"] = McpValues::toJson(placement.position);
        data["on_surface"] = placement.onSurface;
        text = "Created \"" + entityName + "\" [" + std::to_string(entity) + "], a Point light with the " + preset->id + " preset" +
               (placement.onSurface ? ", 0.25 m off the surface under the Scene view's centre" : "") + " (one undo step).";
    } else {
        text = "Applied the " + std::string(preset->id) + " preset to \"" + entityName + "\" (one undo step).";
    }
    // a Mixed light's static shadows come from the scene's bake (R76); the preset's own fields need none
    if (lightmode::isMixed(light)) {
        data["next"] = "\"" + entityName + "\" is Mixed: its shadows from static geometry need a bake (bake_lighting); the preset's "
                       "fields themselves need none.";
    }
    call->ok(text, data);
}

// ------------------------------------------------------------------ the bake's state

const char* bakeStateName(LightBakeState state) {
    switch (state) {
        case LightBakeState::NONE: return "none";
        case LightBakeState::NOT_BAKED: return "not_baked";
        case LightBakeState::BAKED: return "baked";
        case LightBakeState::STALE: return "stale";
        case LightBakeState::OVERFLOWED: return "overflow";
    }
    return "none";
}

// R50: a finding as every tool lists it, its fix the control and the call
Json bakeFindingJson(SceneProject* scene, const LightBakeFinding& finding) {
    const bool exists = finding.entity != NULL_ENTITY && scene->scene->isEntityCreated(finding.entity);
    return {{"code", finding.code},
            {"severity", lightBakeFindingSeverityName(finding.severity)},
            {"entity", exists ? McpRefs::entityJson(scene, finding.entity) : Json(nullptr)},
            {"message", finding.message},
            {"details", finding.details},
            {"fix", {{"control", finding.fix.control}, {"tool", finding.fix.tool}, {"arguments", finding.fix.arguments}}}};
}

Json bakeFindingsJson(Project* project, SceneProject* scene, bool refresh) {
    Json list = Json::array();
    if (const std::vector<LightBakeFinding>* findings = LightBakeEditor::get().findings(project, scene->id, refresh)) {
        for (const LightBakeFinding& finding : *findings) list.push_back(bakeFindingJson(scene, finding));
    }
    return list;
}

std::string findingsText(const Json& findings) {
    std::string text;
    for (const Json& finding : findings) {
        text += "\nFinding " + finding["code"].get<std::string>() + ": " + finding["message"].get<std::string>() + ". Fix: " +
                finding["fix"]["tool"].get<std::string>() + " " + finding["fix"]["arguments"].dump() + " (" +
                finding["fix"]["control"].get<std::string>() + ")";
    }
    return text;
}

Json bakeSettingsJson(const BakedLightingSettings& settings) {
    return {{"texels_per_meter", settings.texelsPerMeter}, {"max_atlas_size", settings.maxAtlasSize},
            {"mask_channels", settings.maskChannels}, {"bounce_channels", settings.bounceChannels},
            {"bounce_samples", settings.bounceSamples}, {"depth_tile_size", settings.depthTileSize},
            {"indirect", settings.indirect}, {"indirect_bounces", settings.indirectBounces}, {"sky_samples", settings.skySamples},
            {"indirect_resolution", settings.indirectResolution}, {"light_probes", bakedlighting::lightProbeBakeModeName(settings.lightProbes)},
            {"probe_spacing", settings.probeSpacing}, {"max_probes", settings.maxProbes}, {"reflection_bounces", settings.reflectionBounces}};
}

Json shJson(const Vector4 sh[3]) {
    Json out = Json::array();
    for (int c = 0; c < 3; c++) out.push_back(Json::array({roundLighting(sh[c].x), roundLighting(sh[c].y), roundLighting(sh[c].z), roundLighting(sh[c].w)}));
    return out;
}

// the light an SH gives the six axis normals (light to multiply by albedo)
Json shAxesJson(const Vector4 sh[3]) {
    static const std::pair<const char*, Vector3> axes[] = {{"up", Vector3(0, 1, 0)}, {"down", Vector3(0, -1, 0)}, {"x+", Vector3(1, 0, 0)},
                                                           {"x-", Vector3(-1, 0, 0)}, {"z+", Vector3(0, 0, 1)}, {"z-", Vector3(0, 0, -1)}};
    Json out = Json::object();
    for (const auto& [name, normal] : axes) {
        const Vector3 light = bakedlighting::evaluateSh(sh, normal);
        out[name] = Json::array({roundLighting(light.x), roundLighting(light.y), roundLighting(light.z)});
    }
    return out;
}

Json bakeMemoryJson(uint64_t desktop, uint64_t mobile, uint64_t web) {
    return {{"desktop", desktop}, {"mobile", mobile}, {"web", web}};
}

std::string bakeTimeText(int64_t seconds) {
    const std::time_t time = (std::time_t)seconds;
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &time);
#else
    gmtime_r(&time, &utc);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return text;
}

// R75's scene block: the bake as the scene holds it, and its lights by state now
Json bakeSceneJson(Project* project, SceneProject* scene, const LightBakeStaleness* staleness) {
    const std::shared_ptr<const BakedLightingData> data = LightBakeEditor::get().bakedData(project, scene->id);
    Json counts = {{"not_baked", 0}, {"baked", 0}, {"stale", 0}, {"overflow", 0}};
    if (staleness) {
        for (const LightBakeLightStatus& status : staleness->lights) counts[bakeStateName(status.state)] = counts[bakeStateName(status.state)].get<int>() + 1;
    }
    Json block = {{"baked", data != nullptr}, {"lights", counts}};
    if (!data) {
        block["settings"] = bakeSettingsJson(LightBakeCollector::settingsOf(*scene->scene));
        return block;
    }
    int maskUsed = 0;
    for (const BakedLight& light : data->lights) maskUsed = std::max(maskUsed, light.maskChannel + 1);
    const uint64_t memory = lightBakeMemoryBytes(*data);
    block["file"] = scene->scene->getBakedLighting().path;
    block["baked_at"] = bakeTimeText(data->bakedAt);
    block["quality"] = data->quality == LightBakeQuality::FINAL ? "final" : "preview";
    block["settings"] = bakeSettingsJson(data->settings);
    block["pages"] = data->pageCount;
    block["page_size"] = data->pageSize;
    block["channels"] = {{"used", maskUsed}, {"max", data->settings.maskChannels}};
    block["memory"] = bakeMemoryJson(memory, memory, memory);
    block["settings_changed"] = staleness && staleness->settingsChanged;
    // docs/specs/baked-probes-and-indirect.md R55: the indirect light, the probes, the reflection
    // probes, the bake's time and its memory against S105's budgets
    const uint64_t indirectBytes = data->hasIndirect() ? (uint64_t)data->pageSize * (uint64_t)data->pageSize * 4u * (uint64_t)data->pageCount : 0;
    block["indirect"] = {{"baked", data->hasIndirect()}, {"layers", data->hasIndirect() ? data->pageCount : 0}, {"bytes", indirectBytes},
                         {"scale", roundLighting(data->indirectScale)}};
    if (staleness && staleness->indirectWanted) {
        Json reasons = Json::array();
        for (const char* name : indirectStaleReasonNames(staleness->indirectReasons)) reasons.push_back(name);
        block["indirect"]["stale_reasons"] = reasons;
    }
    block["probes"] = {{"count", data->probes.size()}, {"dropped_inside", data->probesDropped}, {"pruned", data->probesPruned},
                       {"spacing", roundLighting(data->probeSpacing)}, {"bytes", data->probes.size() * 64u}};
    Json reflections = Json::array();
    if (staleness) {
        for (const LightBakeReflectionStatus& status : staleness->reflectionProbes) {
            Json item = {{"entity", McpRefs::entityJson(scene, status.entity)}, {"baked", status.reasons == 0}};
            Json reasons = Json::array();
            for (const char* name : reflectionStaleReasonNames(status.reasons)) reasons.push_back(name);
            item["stale_reasons"] = reasons;
            if (status.baked >= 0 && status.baked < (int)data->reflectionProbes.size()) {
                const BakedReflectionProbe& baked = data->reflectionProbes[(size_t)status.baked];
                item["texture"] = baked.texture;
                item["resolution"] = baked.resolution;
            }
            reflections.push_back(std::move(item));
        }
    }
    block["reflection_probes"] = reflections;
    block["bake_seconds"] = roundLighting(data->bakeSeconds);
    block["memory_budget"] = {{"mobile", LIGHT_BAKE_BUDGET_MOBILE}, {"web", LIGHT_BAKE_BUDGET_WEB}, {"desktop", LIGHT_BAKE_BUDGET_DESKTOP},
                              {"over", Json::array()}};
    if (memory > LIGHT_BAKE_BUDGET_MOBILE) block["memory_budget"]["over"].push_back("mobile");
    if (memory > LIGHT_BAKE_BUDGET_WEB) block["memory_budget"]["over"].push_back("web");
    if (memory > LIGHT_BAKE_BUDGET_DESKTOP) block["memory_budget"]["over"].push_back("desktop");
    return block;
}

// R55: sample_probe {position | entity}: the probes' blend there, as a moving mesh there takes it
bool sampleProbeJson(SceneProject* scene, const BakedLightingData* data, const Json& args, Json& out, std::string& error) {
    Vector3 at;
    if (args.contains("position") && !args["position"].is_null()) {
        if (!McpValues::parseVector3(args["position"], at)) {
            error = "sample_probe.position must be [x, y, z].";
            return false;
        }
    } else if (args.contains("entity") && !args["entity"].is_null()) {
        const Entity entity = McpRefs::resolveEntity(scene, args["entity"], error);
        if (entity == NULL_ENTITY) {
            error = "sample_probe.entity: " + error;
            return false;
        }
        const MeshComponent* mesh = scene->scene->findComponent<MeshComponent>(entity);
        AABB bounds;
        if (mesh && LightBakeCollector::worldBounds(*scene->scene, entity, *mesh, bounds)) {
            at = bounds.getCenter();
        } else if (!lightingtransform::worldPosition(*scene->scene, entity, at)) {
            error = "sample_probe.entity has no Transform.";
            return false;
        }
    } else {
        error = "sample_probe needs position [x, y, z] or entity.";
        return false;
    }
    out = {{"position", McpValues::toJson(at)}};
    if (!data || data->probes.empty()) {
        out["in_reach"] = false;
        out["note"] = "The scene's bake has no light probes: bake_lighting {settings: {\"light_probes\": \"auto\"}}.";
        return true;
    }
    lightprobes::Index index;
    index.build(data->probes, data->probeSpacing);
    lightprobes::Blend blend;
    if (!index.blend(data->probes, at, blend)) {
        out["in_reach"] = false;
        out["reach"] = roundLighting(index.getReach());
        return true;
    }
    out["in_reach"] = true;
    out["sh"] = shJson(blend.sh);
    out["light"] = shAxesJson(blend.sh);
    out["sky_visibility"] = roundLighting(blend.skyVisibility);
    out["coverage"] = roundLighting(blend.coverage);
    Json probes = Json::array();
    for (int k = 0; k < blend.count; k++) {
        const BakedLightProbe& probe = data->probes[blend.probes[k]];
        probes.push_back({{"index", blend.probes[k]}, {"position", McpValues::toJson(probe.position)}, {"weight", roundLighting(blend.weights[k])}});
    }
    out["probes"] = probes;
    return true;
}

// R55: sample_lightmap {entity, position | uv, submesh?}: the receiver's texel as the bake stored it
bool sampleLightmapJson(SceneProject* scene, const BakedLightingData* data, const Json& args, Json& out, std::string& error) {
    const Entity entity = args.contains("entity") ? McpRefs::resolveEntity(scene, args["entity"], error) : NULL_ENTITY;
    if (entity == NULL_ENTITY) {
        error = "sample_lightmap.entity: " + (error.empty() ? std::string("give the receiver mesh") : error);
        return false;
    }
    if (!data) {
        error = "The scene has no bake: bake_lighting first.";
        return false;
    }
    uint32_t submesh = args.value("submesh", 0u);
    Vector2 uv;
    if (args.contains("uv") && !args["uv"].is_null()) {
        if (!McpValues::parseVector2(args["uv"], uv)) {
            error = "sample_lightmap.uv must be [u, v] in 0..1.";
            return false;
        }
    } else if (args.contains("position") && !args["position"].is_null()) {
        Vector3 at;
        if (!McpValues::parseVector3(args["position"], at)) {
            error = "sample_lightmap.position must be [x, y, z].";
            return false;
        }
        float distance = 0.0f;
        if (!LightBakeCollector::lightmapUvAt(*scene->scene, entity, at, submesh, uv, &distance)) {
            error = "\"" + scene->scene->getEntityName(entity) + "\" has no lightmap UV set to sample.";
            return false;
        }
        out["distance"] = roundLighting(distance);
    } else {
        error = "sample_lightmap needs position [x, y, z] or uv [u, v].";
        return false;
    }
    const BakedReceiver* receiver = nullptr;
    for (const BakedReceiver& candidate : data->receivers) {
        if (candidate.entity == entity && candidate.submesh == submesh) receiver = &candidate;
    }
    if (!receiver) {
        error = "\"" + scene->scene->getEntityName(entity) + "\" submesh " + std::to_string(submesh) +
                " is not a receiver of the bake (Contribute Baked Lighting, Receive Shadows and a lightmap UV set, then bake_lighting).";
        return false;
    }
    const int pad = bakedlighting::RECEIVER_PADDING;
    const int x = std::clamp(receiver->x + pad + (int)std::floor(std::clamp(uv.x, 0.0f, 1.0f) * (float)receiver->size), receiver->x, receiver->x + receiver->size + 2 * pad - 1);
    const int y = std::clamp(receiver->y + pad + (int)std::floor(std::clamp(uv.y, 0.0f, 1.0f) * (float)receiver->size), receiver->y, receiver->y + receiver->size + 2 * pad - 1);
    const size_t page = (size_t)data->pageSize;
    auto texel = [&](int layer) { return &data->layers[((size_t)layer * page * page + (size_t)y * page + (size_t)x) * 4]; };
    out["submesh"] = submesh;
    out["uv"] = Json::array({roundLighting(uv.x), roundLighting(uv.y)});
    out["texel"] = Json::array({x, y});
    out["page"] = receiver->page;
    if (data->hasIndirect()) {
        const uint8_t* value = texel(data->indirectLayer(receiver->page));
        out["indirect"] = Json::array({roundLighting(bakedlighting::decodeIndirect(value[0], data->indirectScale)),
                                       roundLighting(bakedlighting::decodeIndirect(value[1], data->indirectScale)),
                                       roundLighting(bakedlighting::decodeIndirect(value[2], data->indirectScale))});
        out["sky_visibility"] = roundLighting((double)value[3] / 255.0);
    } else {
        out["indirect"] = nullptr;
    }
    Json lights = Json::array();
    for (const BakedReceiverLight& entry : receiver->lights) {
        const BakedLight& light = data->lights[entry.light];
        Json item = {{"entity", McpRefs::entityJson(scene, light.entity)}};
        if (light.maskChannel >= 0 && data->maskLayersPerPage > 0)
            item["coverage"] = roundLighting((double)texel(data->maskLayer(receiver->page, light.maskChannel))[light.maskChannel % 4] / 255.0);
        if (light.bounceChannel >= 0 && data->bounceLayersPerPage > 0)
            item["bounce"] = roundLighting(bakedlighting::decodeBounce(texel(data->bounceLayer(receiver->page, light.bounceChannel))[light.bounceChannel % 4],
                                                                       light.bounceScale));
        lights.push_back(std::move(item));
    }
    out["lights"] = lights;
    return true;
}

// R75's per light: its state against the bake and what the bake gave it
void addBakeState(Json& item, const LightBakeStaleness* staleness, const BakedLightingData* data, Entity entity) {
    const LightBakeLightStatus* status = staleness ? staleness->find(entity) : nullptr;
    item["bake_state"] = status ? bakeStateName(status->state) : "none";
    if (!status) return;
    if (status->state == LightBakeState::STALE) {
        Json reasons = Json::array();
        for (const char* name : lightStaleReasonNames(status->reasons)) reasons.push_back(name);
        item["stale_reasons"] = reasons;
        if (status->reasons & LIGHT_STALE_LIGHT_MOVED) item["moved_by"] = roundLighting(status->movedBy);
    }
    if (!data || status->baked < 0 || status->baked >= (int)data->lights.size()) return;
    const BakedLight& baked = data->lights[(size_t)status->baked];
    item["channel"] = baked.maskChannel >= 0 ? Json(baked.maskChannel) : Json(nullptr);
    item["bounce_channel"] = baked.bounceChannel >= 0 ? Json(baked.bounceChannel) : Json(nullptr);
    item["texels"] = baked.texels;
    item["mean_coverage"] = roundLighting(baked.meanCoverage);
    item["receivers"] = baked.receivers;
}

// ------------------------------------------------------------------ get_lighting_info

void getLightingInfoTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* edited = lightingScene(call);
    if (!edited) return;
    // in Play the running copy: its lights carry the frame's effect value
    SceneProject* scene = McpRefs::runtimeScene(project, edited);
    const bool playing = scene->playState != ScenePlayState::STOPPED;
    Scene* registry = scene->scene;
    std::string error;

    std::vector<Entity> lights;
    if (args.contains("lights") && !args["lights"].is_null()) {
        if (!McpRefs::resolveEntities(scene, args["lights"], lights, error)) {
            call->fail("lights: " + error);
            return;
        }
        for (Entity entity : lights) {
            if (!registry->findComponent<LightComponent>(entity)) {
                call->fail("lights: \"" + registry->getEntityName(entity) + "\" has no Light component.");
                return;
            }
        }
    } else {
        auto array = registry->getComponentArray<LightComponent>();
        for (size_t i = 0; i < array->size(); i++) {
            const LightComponent& light = array->getComponentFromIndex(i);
            if (light.bakeMode == LightBakeMode::MIXED || light.effect != LightEffect::NONE || light.pattern != LightPattern::NONE)
                lights.push_back(array->getEntity(i));
        }
        std::sort(lights.begin(), lights.end());
    }
    double seconds = 0.0;
    if (args.contains("sample_effect") && !args["sample_effect"].is_null()) {
        const Json& sample = args["sample_effect"];
        seconds = sample.is_object() ? sample.value("seconds", 0.0) : 0.0;
        if (!(seconds > 0.0) || seconds > MAX_LIGHT_EFFECT_SAMPLE_SECONDS) {
            call->fail("sample_effect.seconds must be more than 0 and at most 60.");
            return;
        }
    }

    // the bake is the edited scene's; staleness and findings are checked now (an edit just made counts)
    const LightBakeStaleness* staleness = LightBakeEditor::get().staleness(project, edited->id, true);
    const std::shared_ptr<const BakedLightingData> data = LightBakeEditor::get().bakedData(project, edited->id);
    Json lightList = Json::array();
    std::string text;
    for (Entity entity : lights) {
        const LightComponent& light = registry->getComponent<LightComponent>(entity);
        const std::map<std::string, PropertyData> properties = Catalog::findEntityProperties(registry, entity, ComponentType::LightComponent);
        const auto field = [&](const char* name) {
            auto property = properties.find(name);
            return property != properties.end() && property->second.ref
                ? McpValues::toJson(project, ComponentType::LightComponent, name, property->second) : Json(nullptr);
        };
        Json item = {{"entity", McpRefs::entityJson(scene, entity)}, {"type", field("type")}, {"bake_mode", field("bakeMode")},
                     {"effect", field("effect")}, {"pattern", field("pattern")}};
        addBakeState(item, staleness, data.get(), entity);
        // R35, in Play: what the running scene draws, a BAKED light off its baked place drawing as a Realtime one
        if (playing) {
            if (const BakedLightingRuntime* runtime = registry->findBakedLightingRuntime(); runtime && runtime->hasData()) {
                item["runtime_state"] = bakeStateName(runtime->getLightState(entity));
                item["demoted"] = runtime->isLightDemoted(entity);
            }
        }
        if (light.effect != LightEffect::NONE)
            item["effect_fields"] = lightFieldsJson(project, registry, entity, effectFieldNames(light.effect));
        if (light.pattern != LightPattern::NONE)
            item["pattern_fields"] = lightFieldsJson(project, registry, entity, patternFieldNames(light.pattern));
        if (playing)
            item["effect_value"] = roundLighting(light.effectValue);
        std::string line = registry->getEntityName(entity) + " [" + std::to_string(entity) + "] " + lightingWord(item["type"]) + ", " +
                           lightingWord(item["bake_mode"]) + " (" + item["bake_state"].get<std::string>() + "), effect " +
                           lightingWord(item["effect"]) + ", pattern " + lightingWord(item["pattern"]);
        if (item.contains("stale_reasons")) line += ", stale: " + item["stale_reasons"].dump();
        if (seconds > 0.0) {
            const LightEffectSample sampled = sampleLightEffect(light, entity, seconds);
            item["sample"] = {{"seconds", seconds}, {"min", roundLighting(sampled.min)}, {"max", roundLighting(sampled.max)},
                              {"mean", roundLighting(sampled.mean)}, {"changes_per_second", roundLighting(sampled.changesPerSecond)}};
            char numbers[128];
            std::snprintf(numbers, sizeof(numbers), " (min %.3f, max %.3f, mean %.3f, %.1f changes/s)", sampled.min, sampled.max,
                          sampled.mean, sampled.changesPerSecond);
            line += numbers;
        }
        if (playing) {
            char value[48];
            std::snprintf(value, sizeof(value), "; now %.3f", light.effectValue);
            line += value;
        }
        text += "\n- " + line;
        lightList.push_back(std::move(item));
    }

    const Json findings = bakeFindingsJson(project, edited, true);
    const Json sceneBlock = bakeSceneJson(project, edited, staleness);
    Json probeSample, lightmapSample;
    if (args.contains("sample_probe") && !args["sample_probe"].is_null()) {
        if (!sampleProbeJson(edited, data.get(), args["sample_probe"], probeSample, error)) {
            call->fail(error);
            return;
        }
    }
    if (args.contains("sample_lightmap") && !args["sample_lightmap"].is_null()) {
        if (!sampleLightmapJson(edited, data.get(), args["sample_lightmap"], lightmapSample, error)) {
            call->fail(error);
            return;
        }
    }
    std::string head = sceneBlock["baked"].get<bool>()
        ? "Baked " + sceneBlock["baked_at"].get<std::string>() + " (" + sceneBlock["quality"].get<std::string>() + ", " +
              std::to_string(sceneBlock["pages"].get<int>()) + " page(s) of " + std::to_string(sceneBlock["page_size"].get<int>()) + "). "
        : std::string("Not baked. ");
    head += lights.empty() ? std::string("No light has a Mixed mode, an effect or a pattern (pass lights to read others).")
                           : std::to_string(lights.size()) + " light(s):";
    Json result = {{"scene_id", edited->id}, {"playing", playing}, {"scene", sceneBlock}, {"lights", lightList}, {"findings", findings}};
    if (!probeSample.is_null()) {
        result["probe_sample"] = probeSample;
        text += "\nProbe sample: " + probeSample.dump();
    }
    if (!lightmapSample.is_null()) {
        result["lightmap_sample"] = lightmapSample;
        text += "\nLightmap sample: " + lightmapSample.dump();
    }
    // the next step of a stale indirect bake or reflection probe is the bake (R36, R37)
    for (const Json& finding : findings) {
        const std::string code = finding["code"].get<std::string>();
        if (code == "indirect_stale" || code == "reflection_probe_stale" || code == "not_baked" || code == "bake_stale") {
            result["next"] = "bake_lighting: " + finding["message"].get<std::string>() + ".";
            break;
        }
        if (code == "probe_coverage_gap") {
            result["next"] = "Add a Light Probe Group over the meshes it names (create_entity with a LightProbeGroup component, its size "
                             "covering them) or lower probe_spacing, then bake_lighting.";
            break;
        }
    }
    call->ok(head + text + findingsText(findings), result);
}

// ------------------------------------------------------------------ bake_lighting

const char* const BAKE_SETTING_KEYS[] = {"texels_per_meter", "max_atlas_size", "mask_channels", "bounce_channels", "bounce_samples",
                                         "depth_tile_size", "indirect", "indirect_bounces", "sky_samples", "indirect_resolution",
                                         "light_probes", "probe_spacing", "max_probes", "reflection_bounces"};
const char* const BAKE_SETTING_LIST = "texels_per_meter, max_atlas_size, mask_channels, bounce_channels, bounce_samples, depth_tile_size, "
                                      "indirect, indirect_bounces, sky_samples, indirect_resolution, light_probes, probe_spacing, max_probes, "
                                      "reflection_bounces";

// R74's settings as one undoable step before the bake: the scene properties bake_<key>; null when
// none changes (`error` set when one is refused)
Command* bakeSettingsCommand(Project* project, SceneProject* scene, const Json& settings, std::string& error) {
    if (!settings.is_object()) {
        error = "settings must be an object of " + std::string(BAKE_SETTING_LIST);
        return nullptr;
    }
    const BakedLightingSettings current = LightBakeCollector::settingsOf(*scene->scene);
    std::vector<std::unique_ptr<Command>> commands;
    for (const auto& [key, value] : settings.items()) {
        if (std::find(std::begin(BAKE_SETTING_KEYS), std::end(BAKE_SETTING_KEYS), key) == std::end(BAKE_SETTING_KEYS)) {
            error = "settings: unknown key \"" + key + "\"; the keys are " + BAKE_SETTING_LIST;
            return nullptr;
        }
        const std::string property = "bake_" + key;
        // docs/specs/baked-probes-and-indirect.md R54: a switch, and the probes' mode by name
        if (key == "indirect") {
            if (!value.is_boolean()) {
                error = "settings.indirect must be true or false";
                return nullptr;
            }
            if (value.get<bool>() != current.indirect)
                commands.push_back(std::make_unique<ScenePropertyCmd<bool>>(project, scene->id, property, value.get<bool>()));
            continue;
        }
        if (key == "light_probes") {
            LightProbeBakeMode mode = LightProbeBakeMode::OFF;
            if (!value.is_string() || !bakedlighting::lightProbeBakeModeFromName(value.get<std::string>(), mode)) {
                error = "settings.light_probes must be \"off\", \"groups\" (the Light Probe Groups only) or \"auto\"";
                return nullptr;
            }
            if (mode != current.lightProbes)
                commands.push_back(std::make_unique<ScenePropertyCmd<int>>(project, scene->id, property, (int)mode));
            continue;
        }
        if (!value.is_number()) {
            error = "settings." + key + " must be a number";
            return nullptr;
        }
        const double number = value.get<double>();
        const std::string problem = bakedlighting::settingProblem(key, number);
        if (!problem.empty()) {
            error = "settings." + key + ": " + problem;
            return nullptr;
        }
        if (key == "texels_per_meter" || key == "indirect_resolution" || key == "probe_spacing") {
            const float now = key == "texels_per_meter" ? current.texelsPerMeter : key == "indirect_resolution" ? current.indirectResolution
                            : current.probeSpacing;
            if ((float)number != now)
                commands.push_back(std::make_unique<ScenePropertyCmd<float>>(project, scene->id, property, (float)number));
            continue;
        }
        const int integer = (int)number;
        const int now = key == "max_atlas_size" ? current.maxAtlasSize : key == "mask_channels" ? current.maskChannels
                      : key == "bounce_channels" ? current.bounceChannels : key == "bounce_samples" ? current.bounceSamples
                      : key == "indirect_bounces" ? current.indirectBounces : key == "sky_samples" ? current.skySamples
                      : key == "max_probes" ? current.maxProbes : key == "reflection_bounces" ? current.reflectionBounces
                      : current.depthTileSize;
        if (integer != now) commands.push_back(std::make_unique<ScenePropertyCmd<int>>(project, scene->id, property, integer));
    }
    if (commands.empty()) return nullptr;
    return new CommandGroup(std::move(commands), "Set Bake Settings (" + scene->name + ")", false);
}

// R28's report, as bake_lighting and get_job give it
Json bakeOutcomeJson(const LightBakeOutcome& outcome) {
    const LightBakeReport& report = outcome.report;
    Json phases = Json::object();
    for (int p = 0; p < LIGHT_BAKE_PHASE_COUNT; p++) phases[lightBakePhaseName((LightBakePhase)p)] = roundLighting(report.seconds[p]);
    Json data = {{"ran", outcome.ran}, {"reason", outcome.reason}, {"mode", lightBakeRunModeName(outcome.mode)},
                 {"quality", outcome.quality == LightBakeQuality::FINAL ? "final" : "preview"}};
    if (outcome.ran == "clear") return data;
    data["lights"] = {{"baked", report.lightsBaked}, {"retraced", report.lightsRetraced}, {"overflowed", report.lightsOverflowed}};
    data["receivers"] = report.receivers;
    data["texels"] = report.texels;
    data["pages"] = report.pages;
    data["page_size"] = report.pageSize;
    data["channels"] = {{"used", report.channelsUsed}, {"max", report.channelsMax}};
    data["bounce_channels"] = {{"used", report.bounceChannelsUsed}, {"max", report.bounceChannelsMax}};
    data["depth_tiles"] = report.depthTiles;
    data["rays"] = report.raysCast;
    data["phase_seconds"] = phases;
    data["seconds"] = roundLighting(outcome.seconds);
    data["memory"] = bakeMemoryJson(outcome.memory.desktop, outcome.memory.mobile, outcome.memory.web);
    data["disk_bytes"] = outcome.diskBytes;
    data["file"] = outcome.file;
    // docs/specs/baked-probes-and-indirect.md R54
    data["indirect"] = {{"baked", report.indirectBaked}, {"kept", report.indirectKept}, {"layers", report.indirectLayers},
                        {"bytes", (uint64_t)report.indirectLayers * (uint64_t)report.pageSize * (uint64_t)report.pageSize * 4u},
                        {"scale", roundLighting(report.indirectScale)}};
    data["probes"] = {{"kept", report.probesKept}, {"dropped_inside", report.probesDropped}, {"pruned", report.probesPruned},
                      {"spacing", roundLighting(report.probeSpacing)}};
    Json reflections = Json::array();
    for (const LightBakeOutcome::ReflectionFile& file : outcome.reflectionFiles)
        reflections.push_back({{"entity", file.entity}, {"resolution", file.resolution}, {"file", file.file}, {"bytes", file.bytes}});
    data["reflection_probes"] = {{"captured", report.reflectionProbesCaptured}, {"kept", report.reflectionProbesKept}, {"files", reflections}};
    return data;
}

struct LightBakeCall {
    JobPtr job;
    Project* project = nullptr;
    uint32_t sceneId = 0;
};

// the bake's phase and share into its job while it runs (get_job, progress notifications)
void pumpBakeProgress(std::shared_ptr<LightBakeCall> state) {
    scheduler().afterFrames(1, [state]() {
        if (state->job->finished()) return;
        LightBakeProgress progress;
        if (LightBakeEditor::get().progress(state->sceneId, progress))
            state->job->setProgress(progress.fraction, std::string("baking: ") + lightBakePhaseName(progress.phase));
        pumpBakeProgress(state);
    }, TimerOpts{.debugName = "bake-lighting-progress"});
}

void bakeLightingTool(const CallPtr& call) {
    const Json& args = call->args();
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    SceneProject* scene = lightingScene(call);
    if (!scene) return;
    const uint32_t sceneId = scene->id;
    std::string error;
    const std::string modeName = args.value("mode", std::string("dirty"));
    const std::string qualityName = args.value("quality", std::string("final"));
    if (modeName != "dirty" && modeName != "full" && modeName != "clear" && modeName != "reflection_probes") {
        call->fail("mode must be dirty, full, clear or reflection_probes.");
        return;
    }
    if (qualityName != "final" && qualityName != "preview") {
        call->fail("quality must be final or preview.");
        return;
    }
    if (args.contains("settings") && !args["settings"].is_null()) {
        if (modeName == "clear") {
            call->fail("settings are for a bake: leave them out with mode clear.");
            return;
        }
        Command* cmd = bakeSettingsCommand(project, scene, args["settings"], error);
        if (!cmd && !error.empty()) {
            call->fail(error + ".");
            return;
        }
        if (cmd && !runSceneCommand(sceneId, cmd, error)) {
            call->fail(error);
            return;
        }
    }

    LightBakeEditor::StartOptions options;
    options.mode = modeName == "full" ? LightBakeRunMode::FULL : modeName == "clear" ? LightBakeRunMode::CLEAR : LightBakeRunMode::DIRTY;
    options.quality = qualityName == "preview" ? LightBakeQuality::PREVIEW : LightBakeQuality::FINAL;
    // docs/specs/baked-probes-and-indirect.md R31: the Baked Reflection Probes too (false keeps theirs),
    // or them alone
    options.reflectionProbes = args.value("reflection_probes", true);
    options.reflectionProbesOnly = modeName == "reflection_probes";
    auto state = std::make_shared<LightBakeCall>();
    state->project = project;
    state->sceneId = sceneId;
    state->job = ctx.jobs().create("bake_lighting", "Bake lighting of " + scene->name + " (" + modeName + ")");
    state->job->setProgress(0.0, "baking");
    std::weak_ptr<LightBakeCall> weak = state;
    state->job->setCancelHandler([weak]() {
        if (auto s = weak.lock()) LightBakeEditor::get().cancel(s->sceneId);
    });
    // the bake holds the call's state until it ends, whether or not the agent still waits
    options.onDone = [state](const LightBakeOutcome& outcome) {
        const std::shared_ptr<LightBakeCall>& s = state;
        Json data = bakeOutcomeJson(outcome);
        if (outcome.cancelled) {
            s->job->markCancelled("Bake cancelled: " + outcome.error + ".");
            return;
        }
        if (!outcome.ok) {
            data["error_code"] = outcome.errorCode;
            s->job->fail(outcome.error + ".", data);
            return;
        }
        SceneProject* sp = s->project->getScene(s->sceneId);
        std::string text;
        if (outcome.ran == "clear") {
            text = "Cleared the scene's bake: its Mixed lights draw as Realtime lights until the next bake.";
        } else {
            const LightBakeReport& report = outcome.report;
            const std::string why = outcome.reason.empty() ? outcome.ran : outcome.ran + ": " + outcome.reason;
            char summary[320];
            std::snprintf(summary, sizeof(summary), "Baked (%s): %u light(s) baked, %u overflowed, %llu texels on %d page(s) of %d, "
                          "%d of %d channels, %.2f s.", why.c_str(), report.lightsBaked,
                          report.lightsOverflowed, (unsigned long long)report.texels, report.pages, report.pageSize, report.channelsUsed,
                          report.channelsMax, outcome.seconds);
            text = summary;
            if (report.indirectBaked || report.indirectKept || report.probesKept > 0 || report.reflectionProbesCaptured > 0) {
                char more[200];
                std::snprintf(more, sizeof(more), " Indirect: %d layer(s)%s; probes: %u kept, %u inside geometry, %u pruned; reflection probes: "
                              "%u captured, %u kept.", report.indirectLayers, report.indirectKept ? " (kept)" : "", report.probesKept,
                              report.probesDropped, report.probesPruned, report.reflectionProbesCaptured, report.reflectionProbesKept);
                text += more;
            }
            data["next"] = "Look: set_scene_camera {display: {draw_mode: \"baked_shadow_mask\"}} (\"light_probes\" for the probes) and "
                           "screenshot {view: \"scene\"}; check: get_lighting_info (sample_probe, sample_lightmap).";
        }
        if (sp && sp->scene) {
            data["findings"] = bakeFindingsJson(s->project, sp, true);
            text += findingsText(data["findings"]);
        }
        s->job->succeed(text, data);
    };

    LightBakeOutcome refused;
    JobEstimate estimate;
    if (!LightBakeEditor::get().start(project, sceneId, std::move(options), &refused, &estimate)) {
        Json data = {{"error_code", refused.errorCode}, {"mode", modeName}};
        if (refused.errorCode == "no_contributors" || refused.errorCode == "atlas_full")
            data["findings"] = bakeFindingsJson(project, scene, true);
        state->job->fail(refused.error + ".", data);
    } else if (!state->job->finished()) {
        state->job->setEstimate(estimate);
        pumpBakeProgress(state);
    }
    call->detach();
    replyWhenJobDone(call, state->job, args.value("wait", true), args.value("timeout_seconds", 120.0), [state](const McpJob& finished) {
        Json result = finished.result();
        result["job_id"] = finished.id();
        result["status"] = jobStatusName(finished.status());
        if (finished.status() != JobStatus::Succeeded) return ToolResult::error(finished.message(), result);
        return ToolResult::success(finished.message(), result);
    });
}

} // namespace

// ------------------------------------------------------------------ set_properties' next (R77)

lightingtools::BakeBaseline lightingtools::bakeBaseline(Project* project, uint32_t sceneId) {
    BakeBaseline baseline;
    SceneProject* scene = project ? project->getScene(sceneId) : nullptr;
    // a scene without a bake pays nothing
    if (!scene || !scene->scene || scene->playState != ScenePlayState::STOPPED || scene->scene->getBakedLighting().path.empty())
        return baseline;
    const LightBakeStaleness* staleness = LightBakeEditor::get().staleness(project, sceneId, true);
    if (!staleness || !staleness->hasData) return baseline;
    baseline.active = true;
    for (const LightBakeLightStatus& status : staleness->lights)
        baseline.lights[status.entity] = {(int)status.state, status.reasons};
    return baseline;
}

std::string lightingtools::bakeNext(Project* project, uint32_t sceneId, const BakeBaseline& before) {
    if (!before.active) return {};
    SceneProject* scene = project->getScene(sceneId);
    const LightBakeStaleness* staleness = scene && scene->scene ? LightBakeEditor::get().staleness(project, sceneId, true) : nullptr;
    if (!staleness) return {};
    std::string lights;
    size_t count = 0;
    for (const LightBakeLightStatus& status : staleness->lights) {
        if (status.state != LightBakeState::STALE) continue;
        auto was = before.lights.find(status.entity);
        const uint32_t old = was != before.lights.end() && was->second.first == (int)LightBakeState::STALE ? was->second.second : 0;
        if (was == before.lights.end() || (was->second.first != (int)LightBakeState::BAKED && was->second.first != (int)LightBakeState::STALE) ||
                (status.reasons & ~old) == 0)
            continue;
        std::string reasons;
        for (const char* name : lightStaleReasonNames(status.reasons & ~old)) reasons += (reasons.empty() ? "" : ", ") + std::string(name);
        if (count < 4) lights += (lights.empty() ? "" : "; ") + ("'" + scene->scene->getEntityName(status.entity) + "' (" + reasons + ")");
        count++;
    }
    if (count == 0) return {};
    if (count > 4) lights += "; " + std::to_string(count - 4) + " more";
    return "bake_lighting: this edit made " + std::to_string(count) + " baked light(s) stale: " + lights +
           ". They draw as Realtime lights until bake_lighting bakes them again.";
}

void registerLightingTools(McpRegistry& registry) {
    {
        ToolDef tool;
        tool.name = "bake_lighting";
        tool.title = "Bake Lighting";
        tool.description = "Bake Mixed shadows, Baked Indirect and probes (Edit only). dirty updates stale data, full rebuilds, "
                           "reflection_probes captures only, clear deletes. Settings undo as one. wait:false gives job_id for "
                           "get_job. Colour, intensity and effects need no bake. Vertex AO uses edit_mesh_colors with bake_ao. "
                           "AO maps use bake_mesh_colors. jasper://docs/lighting.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"mode", withDefault(stringEnum("", {"dirty", "full", "clear", "reflection_probes"}), "dirty")},
            {"quality", withDefault(stringEnum("preview: 1 sample a texel, no bounce.", {"final", "preview"}), "final")},
            {"settings", object({
                {"texels_per_meter", number("", 1, 256)},
                {"max_atlas_size", integer("512, 1024, 2048 or 4096.")},
                {"mask_channels", integer("4, 8, 12 or 16.")},
                {"bounce_channels", integer("0, 4 or 8.")},
                {"bounce_samples", integer("", 16, 256)},
                {"depth_tile_size", integer("32, 64 or 128.")},
                {"indirect", boolean("")},
                {"indirect_bounces", integer("")},
                {"sky_samples", integer("")},
                {"indirect_resolution", number("")},
                {"light_probes", stringEnum("", {"off", "groups", "auto"})},
                {"probe_spacing", number("")},
                {"max_probes", integer("")},
                {"reflection_bounces", integer("")}
            })},
            {"reflection_probes", withDefault(boolean(""), true)},
            {"wait", withDefault(boolean(""), true)},
            {"timeout_seconds", withDefault(number("", 0.0, 3600.0), 120)}
        });
        // clear deletes the .lightbake
        tool.annotations.destructive = true;
        tool.activity = ToolActivity::Edit;
        tool.allowedWhilePlaying = false;
        tool.handler = bakeLightingTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "apply_light_preset";
        tool.title = "Apply Light Preset";
        tool.description = "A built-in light look (candle, fire, strobe, fluorescent, rotor, disco...): an animated effect or pattern, "
                           "with no bake and no script. Without preset: lists them. With entity: sets the preset's fields on that Light; "
                           "else creates its Point light at position (default: on the surface under the Scene view's centre). One "
                           "undo step.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"preset", string("Preset id; omit to list them.")},
            {"entity", entityRef("The Light to apply it to; omit to create one.")},
            {"position", vec3("World position of the light it creates.")},
            {"parent", entityRef()}
        });
        tool.allowedWhilePlaying = false;
        tool.handler = applyLightPresetTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "get_lighting_info";
        tool.title = "Get Lighting Info";
        tool.description = "The scene's bake (when, quality, settings, memory against budgets, indirect, probes, reflection probes) and "
                           "each light with a Mixed mode, an effect or a pattern (or those given): bake_state and why it is stale; in Play "
                           "the effect's value now. sample_effect samples effects without Play; sample_probe the light probes at a point; "
                           "sample_lightmap a receiver's baked texel. findings: each problem with its fix.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"lights", entities()},
            {"sample_effect", object({{"seconds", number("Span from time 0, at most 60.", 0.01, 60)}}, {"seconds"})},
            {"sample_probe", object({{"position", vec3("")}, {"entity", entityRef()}})},
            {"sample_lightmap", object({{"entity", entityRef()}, {"position", vec3("")}, {"uv", array(number(""), "")},
                                        {"submesh", integer("")}}, {"entity"})}
        });
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getLightingInfoTool;
        registry.addTool(std::move(tool));
    }
}

}
