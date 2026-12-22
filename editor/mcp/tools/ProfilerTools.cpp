// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Profiling and render diagnostics tools (spec S15 §6.6, docs/mcp/guide/profiling.md): the
// render counters and GPU time of a view, the frame-time history with spikes and monitors,
// profiler captures (.jetrace.json) and their CPU scope trees, the frame's pass list with GPU
// pass times, a pass's output as an image, and the VRAM report. All read-only and allowed while
// playing. Measurement caveats are in each description: the first frame after arming is partial,
// armed timings include the profiler's overhead, a frame is one sample, and GPU semantics differ
// per backend.

#include "McpTools.h"
#include "ProfilingHints.h"
#include "shader/ShaderWarmup.h"

#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"

#include "App.h"
#include "Project.h"
#include "render/RenderUtil.h"
#include "reflect/Enums.h"
#include "reflect/Reflect.h"
#include "render/RuntimeDecals.h"
#include "subsystem/CullingSystem.h"
#include "subsystem/RenderSystem.h"
#include "render/DrawBatcher.h"
#include "subsystem/UIDocumentSystem.h"
#include "render/LightingTiers.h"
#include "render/RenderCost.h"
#include "render/SSAOFrameStats.h"
#include "render/SSAOViews.h"
#include "render/SystemRender.h"
#include "render/TextureRender.h"
#include "window/profiler/DrawSourceLookup.h"
#include "manager/SceneManager.h"
#include "profiler/FrameTimes.h"
#include "profiler/LoadTiming.h"
#include "profiler/PerfSampler.h"
#include "profiler/GpuMemory.h"
#include "profiler/Profiler.h"
#include "util/Base64.h"
#include "util/GraphicUtils.h"

#include "stb_image_resize2.h"
#include "stb_image_write.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <memory>
#include <map>
#include <memory>

namespace jasperengine::editor::mcp {

namespace {

using namespace schema;

constexpr uint32_t FRAME_TAG = SystemRender::FRAME_STATS_FRAME;

// ------------------------------------------------------------------ views

const SceneProject* profilerViewHost(Project* project, uint32_t tag){
    if (!project)
        return nullptr;
    if (tag == FRAME_TAG || tag == GAME_VIEW_ID){
        const uint32_t playing = project->getPlaySessionSceneId();
        if (playing != NULL_PROJECT_SCENE)
            return project->getScene(playing);
    }
    return project->getSelectedScene();
}

// Omitted reads the engine frame. In Edit the Game preview owns that frame when
// the Scene tab is hidden. Stats, pass lists and captures must agree on its tag.
bool resolveView(const CallPtr& call, uint32_t& tag, std::string& name){
    const Json& args = call->args();
    const SceneProject* host = profilerViewHost(call->ctx().project(), FRAME_TAG);
    const SSAOViews views = host ? SSAOViews::forScene(call->ctx().app(), *host) : SSAOViews{};
    if (!args.contains("view") || args["view"].is_null()){
        tag = FRAME_TAG;
        name = views.primaryGame ? "game" : "scene";
        return true;
    }
    const Json& view = args["view"];
    if (view.is_number_integer()){
        const long long value = view.get<long long>();
        tag = value < 0 ? FRAME_TAG : (uint32_t)value;
        name = std::to_string(tag == FRAME_TAG ? -1 : (long long)tag);
        return true;
    }
    if (view == "game"){
        tag = views.tag(true);
        name = "game";
        return true;
    }
    if (view == "scene"){
        tag = views.tag(false);
        name = "scene";
        return true;
    }
    call->fail("view must be \"game\", \"scene\" or a view tag (integer; -1 is the engine's frame).");
    return false;
}

Json viewSchema(){
    Json value = {{"type", Json::array({"string", "integer"})},
                  {"description", "game|scene|tag. Omit for the engine's frame."}};
    return value;
}

// ------------------------------------------------------------------ statistics

double percentile(std::vector<double> values, double p){
    if (values.empty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const double position = p * (double)(values.size() - 1);
    const size_t low = (size_t)std::floor(position);
    const size_t high = std::min(low + 1, values.size() - 1);
    const double t = position - (double)low;
    return values[low] * (1.0 - t) + values[high] * t;
}

double round3(double value){
    return std::round(value * 1000.0) / 1000.0;
}

Json summaryOf(const std::vector<double>& values){
    if (values.empty())
        return nullptr;
    return Json{{"median", round3(percentile(values, 0.5))}, {"p95", round3(percentile(values, 0.95))},
                {"p99", round3(percentile(values, 0.99))}, {"max", round3(*std::max_element(values.begin(), values.end()))}};
}

std::string lower(std::string text){
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    return text;
}

bool matches(const std::string& text, const std::string& filter){
    return filter.empty() || lower(text).find(lower(filter)) != std::string::npos;
}

Json gpuStateJson(const GpuTimingState& state){
    Json json = {{"available", state.available}, {"enabled", state.enabled}, {"semantics", state.semantics},
                 {"frame_is_sum", state.frameIsSum}};
    if (!state.available)
        json["reason"] = state.reason;
    if (!state.passReason.empty())
        json["pass_reason"] = state.passReason;
    // the timer's commits resolved and dropped (and why) since startup: a gap in the times shows here
    json["commits"] = {{"resolved", state.resolvedCommits}, {"dropped_overflow", state.droppedOverflow},
                       {"dropped_disjoint", state.droppedDisjoint}, {"dropped_disabled", state.droppedDisabled}};
    return json;
}

const char* semanticsNote(const std::string& semantics){
    if (semantics == "encoder_span")
        return "Metal: encoder spans overlap; do not sum pass times.";
    if (semantics == "elapsed")
        return "GL: one elapsed query per pass; the frame time is their sum.";
    return "Timestamps at pass start and end; the frame time is first begin to last end.";
}

// ------------------------------------------------------------------ get_render_stats

// shaders and pipelines created off the render thread (spec S32 R28) and the warm-up list
Json shaderCreationJson(){
    const GpuCreationStats creation = SystemRender::getGpuCreationStats();
    // the compiled-shader cache (spec S32 deviation 10): the editor's own, under its cache path
    const ShaderCacheInfo cache = SystemRender::getShaderCacheInfo();
    Json cacheJson = {{"enabled", cache.enabled}, {"hits", cache.hits}, {"misses", cache.misses}, {"rejected", cache.rejected},
                      {"entries", cache.entries}, {"bytes", cache.bytes}, {"path", cache.path}};
    if (!cache.enabled)
        cacheJson["reason"] = cache.reason;
    return Json{
        {"mode", gpuCreationModeName(creation.mode)},
        {"pending_shaders", creation.pendingShaders},
        {"pending_pipelines", creation.pendingPipelines},
        {"pending_warm_draws", creation.pendingWarmDraws},
        {"created_shaders", creation.createdShaders},
        {"created_pipelines", creation.createdPipelines},
        {"warm_draws", creation.warmDraws},
        {"interned_pipelines", creation.internedPipelines},
        {"last_frame_main_ms", round3(creation.lastFrameMainMs)},
        {"max_main_ms", round3(creation.maxMainMs)},
        {"max_create_ms", round3(creation.maxCreateMs)},
        {"warmup", {{"recording", ShaderWarmup::isRecording()}, {"active", ShaderWarmup::isActive()},
                    {"shaders", ShaderWarmup::getShaderCount()}, {"pipelines", ShaderWarmup::getPipelineCount()},
                    {"progress", round3(ShaderWarmup::getProgress())}}},
        {"cache", cacheJson},
    };
}

Json renderStatsJson(uint32_t tag, const std::string& viewName){
    const RenderStats stats = SystemRender::getRenderStats(tag);
    const FrameTimeSample frame = FrameTimes::latest();
    const GpuTimingState gpu = SystemRender::getGpuTimingState();
    Json gpuJson = gpuStateJson(gpu);
    gpuJson["frame_ms"] = stats.gpuFrameValid ? Json(round3(stats.gpuFrameMs)) : Json(nullptr);
    // the device the frames render on (GL_RENDERER or the Vulkan device): benches record it
    gpuJson["backend"] = SystemRender::getBackendName();
    gpuJson["device"] = SystemRender::getDeviceName();
    // Vulkan: whether the device reads out-of-range buffers as zeros (null elsewhere)
    const int robust = SystemRender::getVulkanRobustBufferAccess();
    gpuJson["robust_buffer_access"] = robust < 0 ? Json(nullptr) : Json(robust == 1);
    return Json{
        {"view", viewName},
        {"view_tag", tag == FRAME_TAG ? -1 : (long long)tag},
        {"drawn", stats.valid},
        {"frame", stats.frame},
        {"draw_calls", stats.drawCalls},
        {"instances", stats.instances},
        {"triangles", stats.triangles},
        {"vertices", stats.vertices},
        {"passes", stats.passes},
        {"pipelines_applied", stats.pipelinesApplied},
        {"bindings_applied", stats.bindingsApplied},
        {"uniform_bytes", stats.uniformBytes},
        {"image_upload_bytes", stats.imageUploadBytes},
        {"buffer_upload_bytes", stats.bufferUploadBytes},
        // by kind of pass (S55 R7): the cameras' colour passes, the shadow maps, the depth passes
        {"main_triangles", stats.mainTriangles},
        {"shadow_triangles", stats.shadowTriangles},
        {"draw_calls_by_pass", {{"main", stats.mainDraws}, {"shadow", stats.shadowDraws}, {"depth", stats.depthDraws},
                                {"other", stats.otherDraws}}},
        // GPU Instancing: the instanced draws batches made and the draws they replaced, the
        // uniform bytes not applied again (already in their slot)
        {"instanced_draws", stats.instancedDraws},
        {"batched_instances", stats.batchedInstances},
        {"uniform_bytes_kept", stats.uniformBytesKept},
        // the passes' visible lists: mesh draws kept and culled (the game frame)
        {"visible", stats.visible},
        {"culled", stats.culled},
        {"alive", {{"images", stats.aliveImages}, {"buffers", stats.aliveBuffers}, {"pipelines", stats.alivePipelines},
                   {"views", stats.aliveViews}, {"shaders", stats.aliveShaders}, {"samplers", stats.aliveSamplers}}},
        {"pipeline_cache", {{"misses", stats.pipelineCacheMisses}, {"applies", stats.pipelineCacheApplies},
                            {"size", stats.pipelineCacheSize}}},
        {"cpu_ms", round3(frame.cpuMs)},
        {"frame_ms", round3(frame.frameMs)},
        {"fps", round3(frame.fps)},
        {"gpu", gpuJson},
        {"shader_creation", shaderCreationJson()},
    };
}

// Dynamic Batching of the scene's last frame in the view (RenderSystem::getBatchFrame): the
// counters, and with breaks > 0 the first breaks with the entities involved
Json batchingJson(Scene* scene, uint32_t tag, int breaks, uint32_t& savedOut){
    Json batching = {{"enabled", Engine::isDynamicBatching()}};
    std::shared_ptr<RenderSystem> render = scene ? scene->getSystem<RenderSystem>() : nullptr;
    const RenderSystem::BatchFrame* frame = render ? render->getBatchFrame(tag) : nullptr;
    savedOut = 0;
    if (!frame)
        return batching;
    const BatchStats& stats = frame->stats;
    savedOut = stats.savedByBatching();
    batching["batches"] = stats.batches;
    batching["batched_objects"] = stats.batchedObjects;
    batching["saved_by_batching"] = stats.savedByBatching();
    batching["single_draws"] = stats.singleDraws;
    batching["drawn_alone"] = stats.aloneDraws;
    batching["settled"] = stats.settled;
    batching["rebaked"] = stats.rebaked;
    batching["replaced"] = stats.replaced;
    batching["culled"] = stats.culled;
    batching["cull_cache_hits"] = stats.cullCacheHits;
    batching["reordered"] = stats.reordered;
    batching["runs_skipped"] = stats.runsSkipped;
    batching["stream_chunks"] = stats.streamChunks;
    batching["upload_bytes"] = stats.uploadBytes;
    Json reasons = Json::object();
    for (size_t r = 1; r < (size_t)BatchBreak::COUNT; r++){
        if (stats.breaks[r])
            reasons[getBatchBreakName((BatchBreak)r)] = stats.breaks[r];
    }
    batching["breaks"] = reasons;
    if (breaks > 0){
        static const char* passNames[] = {"color", "ui", "depth_prepass", "scene_depth", "shadow"};
        Json list = Json::array();
        for (const BatchBreakEvent& event : frame->breaks){
            if ((int)list.size() >= breaks)
                break;
            Json entry = {{"reason", getBatchBreakName(event.reason)}, {"pass", passNames[std::min<size_t>((size_t)event.pass, 4)]},
                          {"entity", event.entity}, {"entity_name", scene->isEntityCreated(event.entity) ? scene->getEntityName(event.entity) : ""}};
            if (event.previous != NULL_ENTITY){
                entry["previous"] = event.previous;
                entry["previous_name"] = scene->isEntityCreated(event.previous) ? scene->getEntityName(event.previous) : "";
            }
            list.push_back(entry);
        }
        batching["batch_breaks"] = list;
    }
    return batching;
}

// the lighting features and their passes (the pass list's "contact shadows" and "oit accumulation")
Json lightingStatsJson(const RenderSystem::LightingStats& stats, uint32_t tag){
    Json tiles = {{"active", stats.tiledLights}, {"columns", stats.tileColumns}, {"rows", stats.tileRows}};
    if (stats.tileStatsValid){
        tiles["lights"] = stats.tiles.lights;
        tiles["max_per_tile"] = stats.tiles.maxPerTile;
        tiles["average_per_tile"] = round3(stats.tiles.averagePerTile);
        tiles["dropped_from_view"] = stats.tiles.droppedFromView;
        tiles["dropped_from_tiles"] = stats.tiles.droppedFromTiles;
    }
    Json passes = Json::object();
    const PassList list = SystemRender::getPassList(tag, true);
    for (const PassRecord& pass : list.passes){
        const std::string label = pass.label;
        if (label != "contact shadows" && label != "oit accumulation")
            continue;
        std::string key = label;
        std::replace(key.begin(), key.end(), ' ', '_');
        passes[key + "_ms"] = pass.gpuValid ? Json(round3(pass.gpuMs)) : Json(nullptr);
    }
    return Json{
        {"light_mode", LightingTiers::getModeName(stats.lightMode)},
        {"tier", LightingTiers::getTierName(stats.tier)},
        {"tiles", tiles},
        {"capsule_shadows", {{"active", stats.capsuleShadows}, {"casters", stats.capsuleCasters}, {"capsules", stats.capsules}}},
        {"contact_shadows", {{"active", stats.contactShadows}, {"width", stats.contactWidth}, {"height", stats.contactHeight}}},
        {"oit", {{"active", stats.oit}, {"fallback", stats.oitFallback}, {"draws", stats.oitDraws}}},
        {"sky_ibl", stats.skyIbl},
        {"passes", passes},
    };
}

// an Every Frame render-to-texture camera nothing showed for this many frames gets get_render_stats' hint
constexpr uint32_t RENDER_TEXTURE_IDLE_FRAMES = 120;
// decals recycled in each of this many frames in a row get get_render_stats' hint (R44)
constexpr uint32_t DECAL_RECYCLING_FRAMES = 30;

// top_objects (docs/specs/profiler-attribution.md R24): the frame's GameObjects by a metric, the
// draws no GameObject issued, and the totals they add up to
Json topObjectsJson(Project* project, const RenderCostFrame& cost, RenderCostMetric metric, int top, std::string& next){
    std::vector<RenderCostRow> rows = cost.rows;
    RenderCost::sort(rows, metric);
    Json list = Json::array();
    for (const RenderCostRow& row : rows){
        if ((int)list.size() >= top)
            break;
        DrawSourceInfo info;
        const bool known = resolveDrawSource(project, row.scene, row.entity, info);
        // a batch row is the draws that merged objects: named by its first, with how many it drew
        const std::string name = known ? info.name : "entity " + std::to_string(row.entity);
        Json entry = {{"kind", row.batch ? "batch" : "object"}, {"entity", row.entity},
                      {"name", row.batch ? Json("Batch of " + std::to_string(row.objects) + " (" + name + ", ...)") : (known ? Json(info.name) : Json(nullptr))},
                      {"objects", row.objects}, {"scene", known ? Json(info.sceneName) : Json(nullptr)}, {"draws", row.draws + row.depthDraws},
                      {"shadow_draws", row.shadowDraws}, {"triangles", row.triangles}};
        if (known && !info.model.empty())
            entry["model"] = info.model;
        if (list.empty())
            next = renderCostHint(name, row.entity, row.draws + row.depthDraws, row.shadowDraws, row.triangles,
                                  known ? info.model : std::string(), row.batch ? row.objects : 1);
        list.push_back(entry);
    }
    const RenderCostRow& none = cost.unattributed;
    return Json{{"sort", renderCostMetricKey(metric)}, {"objects", cost.rows.size()}, {"rows", list},
                {"unattributed", {{"draws", none.draws + none.depthDraws}, {"shadow_draws", none.shadowDraws}, {"triangles", none.triangles}}},
                {"totals", {{"draws", cost.draws}, {"triangles", cost.triangles}}}, {"frame", cost.frame}};
}

void addSSAOStats(const CallPtr& call, uint32_t tag, Json& data, std::string& text){
    Project* project = call->ctx().project();
    const SceneProject* host = profilerViewHost(project, tag);
    SSAOFrameStats stats{};
    if (host && host->scene){
        const SSAOViews views = SSAOViews::forScene(call->ctx().app(), *host);
        const SceneProject& source = SSAOViews::source(*project, *host);
        if (tag == views.tag(true) || tag == views.tag(false)){
            const bool game = tag == views.tag(true);
            // A tab switch while top_objects waited for draw records can reassign the frame tag.
            if (data["view"] != (game ? "scene" : "game"))
                stats = views.snapshot(*project, source, game);
        }else if (tag != SCENE_VIEW_ID && tag != GAME_VIEW_ID && source.scene){
            // An explicit tag can also identify another pane.
            if (std::shared_ptr<RenderSystem> render = source.scene->getSystem<RenderSystem>())
                stats = render->getViewSSAOStats(tag);
        }
    }
    if (!stats.valid){
        data["ssao"] = {{"valid", false}, {"active", false}, {"bypassed", false}, {"raw_pass", ""}, {"final_pass", ""},
                        {"reason", stats.reason}};
        return;
    }
    Json ssao = {{"valid", true}, {"frame", stats.frame}, {"camera", stats.camera}, {"enabled", stats.enabled},
                 {"requested", stats.requested}, {"effective", stats.effective}, {"active", stats.active}, {"bypassed", stats.bypassed},
                 {"requested_quality", stats.requestedQuality}, {"quality", stats.quality}, {"samples", stats.samples},
                 {"draws", stats.draws}, {"receivers", stats.receivers}, {"width", stats.width}, {"height", stats.height},
                 {"output_width", stats.outputWidth}, {"output_height", stats.outputHeight}, {"normal_source", stats.normalSource},
                 {"bent_normals", stats.bentNormals}, {"temporal", stats.temporal}, {"history_valid", stats.historyValid},
                 {"half_resolution", stats.halfResolution}, {"depth_pyramid", stats.depthPyramid},
                 {"raw_pass", stats.rawPass}, {"final_pass", stats.finalPass}, {"reason", stats.reason}};
    if (ssao["reason"] == "tier_disabled")
        ssao["next"] = "Check get_device_info for the active tier and simulation.";
    else if (ssao["reason"] == "invalid_parameters")
        ssao["next"] = "Set ssao_radius and ssao_intensity to positive values with set_scene_settings.";
    else if (stats.cavityValleys)
        ssao["next"] = "Cavity also darkens creases. Compare with post_processing.cavity_enabled off.";
    if (stats.enabled){
        text += std::string(", SSAO ") + stats.requested;
        if (std::strcmp(stats.requested, stats.effective) != 0)
            text += std::string(" -> ") + stats.effective;
        text += " (" + std::to_string(stats.draws) + " draws, " + std::to_string(stats.receivers) + " Lit receivers)";
        if (stats.reason && *stats.reason)
            text += std::string(" ") + stats.reason;
    }
    data["ssao"] = std::move(ssao);
}

void getRenderStatsTool(const CallPtr& call){
    uint32_t tag = FRAME_TAG;
    std::string name;
    if (!resolveView(call, tag, name))
        return;
    const int topObjects = std::clamp(call->args().value("top_objects", 0), 0, 100);
    RenderCostMetric metric = RenderCostMetric::Draws;
    if (call->args().contains("sort") && !renderCostMetricFromKey(call->args()["sort"].get<std::string>().c_str(), metric)){
        call->fail("sort must be draws, triangles or shadow_draws (top_objects' order).");
        return;
    }
    if (topObjects > 0 && call->args().value("samples", 1) > 1){
        call->fail("top_objects reads one frame: call it without samples.");
        return;
    }
    Json data = renderStatsJson(tag, name);
    // the selected (or playing) scene's HTML UI: HtmlUIRenderStats, as inspect_ui's render_stats (S16 R27)
    Project* project = call->ctx().project();
    const SceneProject* sceneProject = project ? project->getSelectedScene() : nullptr;
    uint32_t savedByBatching = 0;
    data["batching"] = batchingJson(sceneProject ? sceneProject->scene : nullptr, tag, call->args().value("batch_breaks", 0), savedByBatching);
    // its detail levels in that view (S54 R12): the frame's main view (the Scene view in Edit
    // mode, the game while playing), else the editor view the tag names
    if (sceneProject && sceneProject->scene){
        if (std::shared_ptr<RenderSystem> render = sceneProject->scene->getSystem<RenderSystem>()){
            const LodFrameStats lod = tag == FRAME_TAG ? render->getLodStats() : render->getViewLodStats(tag);
            Json histogram = Json::array();
            for (uint32_t count : lod.levels) histogram.push_back(count);
            data["lod"] = {{"lod_histogram", histogram}, {"fading", lod.fading}, {"culled_by_size", lod.culledBySize},
                           {"fade_draws", lod.fadeDraws}};
        }
    }
    if (sceneProject && sceneProject->scene){
        // the water reflection passes and the scene colour copies of the last frame (only when any ran)
        RenderSystem* render = sceneProject->scene->getSystem<RenderSystem>().get();
        const RenderSystem::PlanarReflectionStats planar = render->getPlanarReflectionStats();
        if (planar.planes > 0 || planar.passes > 0)
            data["planar_reflections"] = Json{{"planes", planar.planes}, {"passes", planar.passes}, {"fallbacks", planar.fallbacks},
                                              {"width", planar.width}, {"height", planar.height}};
        // what each render-to-texture camera's Update Mode did last frame (only when any exists)
        const std::vector<RenderSystem::RenderTextureCameraStats>& textureCameras = render->getRenderTextureCameraStats();
        if (!textureCameras.empty()){
            Json rows = Json::array();
            std::string idle;
            for (const RenderSystem::RenderTextureCameraStats& camera : textureCameras){
                const std::string cameraName = sceneProject->scene->getEntityName(camera.entity);
                rows.push_back({{"entity", camera.entity}, {"name", cameraName},
                                {"update_mode", reflect::enumToken(reflect::enums::kCameraUpdateMode, (int)camera.mode)},
                                {"rendered", camera.rendered},
                                {"skip_reason", camera.skipReason ? Json(camera.skipReason) : Json(nullptr)},
                                {"frames_without_consumer", camera.framesWithoutConsumer}});
                if (camera.mode == CameraUpdateMode::EVERY_FRAME && camera.framesWithoutConsumer >= RENDER_TEXTURE_IDLE_FRAMES)
                    idle += (idle.empty() ? "" : ", ") + ("'" + cameraName + "' (" + std::to_string(camera.entity) + ")");
            }
            data["render_texture_cameras"] = rows;
            if (!idle.empty())
                data["next"] = "Nothing drawn showed the texture of camera " + idle + " for " + std::to_string(RENDER_TEXTURE_IDLE_FRAMES) +
                               " frames, yet it renders every frame: set its camera.updateMode to when_visible (set_properties).";
        }
        // the runtime decals' pool (R44; only when the scene has decals)
        RuntimeDecalStats decals;
        if (RuntimeDecals::getStats(sceneProject->scene, decals)){
            Json byMaterial = Json::array();
            for (const RuntimeDecalStats::Material& row : decals.byMaterial)
                byMaterial.push_back({{"material", row.material}, {"count", row.count}, {"vertices", row.vertices}});
            data["decals"] = {{"max", decals.max}, {"used", decals.used}, {"recycled", decals.recycled},
                              {"recycled_last_frame", decals.recycledLastFrame}, {"by_material", byMaterial}};
            if (decals.recyclingFrames >= DECAL_RECYCLING_FRAMES){
                const std::string hint = "Decals were recycled in each of the last " + std::to_string(DECAL_RECYCLING_FRAMES) +
                    " frames (" + std::to_string(decals.used) + " of " + std::to_string(decals.max) + " in use): raise Max Decals "
                    "(set_project_settings decals.max_decals) or give the decals shorter lifetimes.";
                data["next"] = data.contains("next") ? data["next"].get<std::string>() + " " + hint : hint;
            }
        }
        const RenderSystem::SceneInputDetails inputs = render->getSceneInputDetails();
        if (inputs.colorCopies > 0)
            data["scene_color_copies"] = Json{{"copies", inputs.colorCopies}, {"recopies", inputs.colorRecopies}};
        if (std::shared_ptr<UIDocumentSystem> documents = sceneProject->scene->getSystem<UIDocumentSystem>()){
            if (documents->hasDocuments()){
                Json ui = Json::object();
                documents->getRenderStats().forEachField([&ui](const char* field, uint32_t value){ ui[field] = value; });
                data["html_ui"] = ui;
            }
        }
        // S57's lighting: the screen tiles' figures, capsule, contact and OIT, their passes' GPU time
        if (std::shared_ptr<RenderSystem> render = sceneProject->scene->getSystem<RenderSystem>())
            data["lighting"] = lightingStatsJson(render->getLightingStats(), tag);
    }
    // the SSR G-buffer pass's reflection probes and the composite's slots for them (the frame's
    // view, when its last frame ran the pass): a probe without a slot keeps its probe reflection
    // without SSR
    std::string ssrText;
    if (sceneProject && sceneProject->scene){
        if (std::shared_ptr<RenderSystem> render = sceneProject->scene->getSystem<RenderSystem>()){
            const SSRViewStats& stats = render->getSSRStats();
            if (stats.valid){
                Json probes = Json::array();
                for (const SSRViewStats::Probe& probe : stats.probes){
                    probes.push_back({{"entity", probe.entity}, {"name", sceneProject->scene->getEntityName(probe.entity)},
                                      {"slot", probe.slot >= 0 ? Json(probe.slot) : Json(nullptr)},
                                      {"coverage", round3(probe.coverage)}});
                }
                const unsigned int withoutSlot = stats.probesWithoutSlot();
                data["ssr"] = {{"probe_slots", SSR_PROBE_SLOTS}, {"probes_in_view", stats.probes.size()},
                               {"probes_without_slot", withoutSlot}, {"meshes_drawn", stats.meshesDrawn}, {"probes", probes}};
                if (!stats.probes.empty()){
                    ssrText = ", SSR: " + std::to_string(stats.probes.size() - withoutSlot) + "/" + std::to_string(stats.probes.size()) +
                              " probes with slots";
                }
            }
        }
    }
    // Culling Groups and Simulation Culling of the running scenes (absent when none has any)
    {
        CullingSystem::Stats culling;
        bool used = false;
        for (Scene* scene : Engine::getSceneLayers()){
            std::shared_ptr<CullingSystem> system = scene->findSystem<CullingSystem>();
            if (!system) continue;
            const CullingSystem::Stats c = system->getStats();
            if (!c.groups && !c.components) continue;
            used = true;
            culling.groups += c.groups;
            culling.spheres += c.spheres;
            culling.visible += c.visible;
            for (size_t b = 0; b < c.perBand.size(); b++) culling.perBand[b] += c.perBand[b];
            culling.evaluateMs += c.evaluateMs;
            culling.components += c.components;
            culling.full += c.full;
            culling.reduced += c.reduced;
            culling.culled += c.culled;
            culling.groundNotLoaded += c.groundNotLoaded;
            culling.focuses += c.focuses;
            culling.scriptUpdatesSkipped += c.scriptUpdatesSkipped;
            culling.transitionsDeferred += c.transitionsDeferred;
        }
        if (used){
            // the bands up to the farthest one in use
            size_t bands = culling.perBand.size();
            while (bands > 1 && culling.perBand[bands - 1] == 0) bands--;
            Json perBand = Json::array();
            for (size_t b = 0; b < bands; b++) perBand.push_back(culling.perBand[b]);
            data["culling"] = {{"groups", culling.groups}, {"spheres", culling.spheres}, {"visible", culling.visible}, {"per_band", perBand},
                               {"evaluate_ms", round3(culling.evaluateMs)},
                               {"simulation", {{"components", culling.components}, {"full", culling.full}, {"reduced", culling.reduced},
                                               {"culled", culling.culled}, {"ground_not_loaded", culling.groundNotLoaded},
                                               {"focuses", culling.focuses}, {"script_updates_skipped", culling.scriptUpdatesSkipped},
                                               {"transitions_deferred", culling.transitionsDeferred}}}};
        }
    }
    std::string text = "Render stats (" + name + "): " + std::to_string(data["draw_calls"].get<uint32_t>()) + " draws (" +
        std::to_string(data["draw_calls_by_pass"]["main"].get<uint32_t>()) + " main, " +
        std::to_string(data["draw_calls_by_pass"]["shadow"].get<uint32_t>()) + " shadow; " +
        std::to_string(data["instanced_draws"].get<uint32_t>()) + " instanced), " +
        std::to_string(data["passes"].get<uint32_t>()) + " passes, CPU " + std::to_string(data["cpu_ms"].get<double>()).substr(0, 6) + " ms" + ssrText;
    if (data["batching"].contains("batches"))
        text += ", " + std::to_string(data["batching"]["batches"].get<uint32_t>()) + " batches (saved by batching: " +
                std::to_string(savedByBatching) + ")";
    if (!data["drawn"].get<bool>())
        text += " (this view has not drawn in a recorded frame)";
    if (topObjects > 0){
        // a frame drawn with its draw records, which name their GameObjects
        SystemRender::leaseDrawList(30);
        App* app = &call->ctx().app();
        const uint64_t armedAt = FrameTimes::currentFrame();
        app->requestContinuousFrames(1.0);
        call->waitUntil([tag, armedAt, app](){
            app->requestContinuousFrames(1.0);
            SystemRender::leaseDrawList(30);
            const PassList list = SystemRender::getPassList(tag, false);
            return list.frame > armedAt + 1 && !list.draws.empty();
        }, 8000, [call, data, text, tag, metric, topObjects](bool timedOut) mutable {
            const RenderCostFrame cost = RenderCost::build(SystemRender::getPassList(tag, false));
            if (timedOut || !cost.drawList){
                call->fail("No frame of this view drew with draw records within 8 s (is its tab shown? the Game view draws only "
                           "while visible).", data);
                return;
            }
            std::string next;
            data["top_objects"] = topObjectsJson(call->ctx().project(), cost, metric, topObjects, next);
            // the counters of the frame read now, so a frame that is the same one adds up with the rows
            const Json now = renderStatsJson(tag, data["view"].get<std::string>());
            data["frame"] = now["frame"];
            data["draw_calls_by_pass"] = now["draw_calls_by_pass"];
            if (!next.empty())
                data["next"] = next;
            addSSAOStats(call, tag, data, text);
            text += "; " + std::to_string(cost.rows.size()) + " GameObjects drew in frame " + std::to_string(cost.frame);
            call->ok(text + ".", data);
        });
        return;
    }
    addSSAOStats(call, tag, data, text);
    const int samples = std::clamp(call->args().value("samples", 1), 1, 120);
    if (samples <= 1){
        call->ok(text + ".", data);
        return;
    }
    // samples: the view's next frames read one by one (a single frame swings after a camera move, #593)
    struct Series {
        std::vector<double> draws, mainDraws, instanced, triangles, cpuMs;
        uint64_t lastFrame = 0;
    };
    auto series = std::make_shared<Series>();
    auto take = [series, tag](){
        const RenderStats stats = SystemRender::getRenderStats(tag);
        if (!stats.valid || (!series->draws.empty() && stats.frame == series->lastFrame))
            return;
        series->lastFrame = stats.frame;
        series->draws.push_back(stats.drawCalls);
        series->mainDraws.push_back(stats.mainDraws);
        series->instanced.push_back(stats.instancedDraws);
        series->triangles.push_back((double)stats.triangles);
        series->cpuMs.push_back(FrameTimes::latest().cpuMs);
    };
    take();
    App* app = &call->ctx().app();
    call->waitUntil([series, take, samples, app](){
        take();
        if ((int)series->draws.size() >= samples)
            return true;
        app->requestRedraw();
        return false;
    }, 15000, [call, data, text, series](bool timedOut) mutable {
        auto range = [](const std::vector<double>& values){
            if (values.empty())
                return Json(nullptr);
            double sum = 0.0;
            for (double value : values) sum += value;
            return Json{{"min", round3(*std::min_element(values.begin(), values.end()))}, {"avg", round3(sum / (double)values.size())},
                        {"max", round3(*std::max_element(values.begin(), values.end()))}};
        };
        Json sampled = {{"frames", series->draws.size()}, {"draw_calls", range(series->draws)}, {"main_draw_calls", range(series->mainDraws)},
                        {"instanced_draws", range(series->instanced)}, {"triangles", range(series->triangles)}, {"cpu_ms", range(series->cpuMs)}};
        if (timedOut)
            sampled["timed_out"] = true;
        data["samples"] = sampled;
        if (!series->draws.empty()){
            const Json& draws = sampled["draw_calls"];
            text += "; over " + std::to_string(series->draws.size()) + " frames: " + draws["min"].dump() + "-" + draws["max"].dump() +
                    " draws (avg " + draws["avg"].dump() + ")";
        }
        if (timedOut)
            text += " (fewer frames drew in 15 s than asked)";
        call->ok(text + ".", data);
    });
}

// ------------------------------------------------------------------ get_frame_times

Json assetReadJson(const loadtiming::AssetRead& read){
    return Json{{"path", read.path}, {"frame", read.frame}, {"ms", round3(read.ms)}, {"blocked_ms", round3(read.blockedMainMs)},
                {"bytes", read.bytes}, {"thread", read.thread}, {"late", read.late}, {"repeat", read.repeat}};
}

void getFrameTimesTool(const CallPtr& call){
    const Json& args = call->args();
    const int window = std::clamp(args.value("window", 300), 1, (int)FrameTimes::CAPACITY);
    // Late Loads (docs/specs/profiler-attribution.md R12): the reads are recorded from now on too
    const bool assetLoads = args.value("asset_loads", false);
    if (assetLoads)
        loadtiming::leaseRecording(600.0);
    const int newest = std::clamp(args.value("frames", 20), 0, (int)FrameTimes::CAPACITY);
    const std::vector<FrameTimeSample> samples = FrameTimes::snapshot((size_t)window);
    std::vector<double> cpu, gpu, fps, frameMs;
    for (const FrameTimeSample& sample : samples){
        cpu.push_back(sample.cpuMs);
        frameMs.push_back(sample.frameMs);
        fps.push_back(sample.fps);
        if (sample.gpuMs >= 0.0f)
            gpu.push_back(sample.gpuMs);
    }
    Json data = {{"frames_in_window", samples.size()},
                 {"summary", {{"cpu_ms", summaryOf(cpu)}, {"gpu_ms", summaryOf(gpu)}, {"fps", summaryOf(fps)},
                              {"frame_ms", summaryOf(frameMs)}}}};
    if (args.contains("min_frame_ms")){
        const double threshold = args["min_frame_ms"].get<double>();
        Json spikes = Json::array();
        std::vector<uint64_t> spikeFrames;
        for (const FrameTimeSample& sample : samples){
            if (sample.frameMs < threshold)
                continue;
            spikeFrames.push_back(sample.frame);
            if (spikes.size() < 100)
                spikes.push_back({{"frame", sample.frame}, {"frame_ms", round3(sample.frameMs)}, {"cpu_ms", round3(sample.cpuMs)},
                                  {"gpu_ms", sample.gpuMs >= 0.0f ? Json(round3(sample.gpuMs)) : Json(nullptr)},
                                  {"tool", (sample.flags & FrameTimes::FLAG_HOST_WORK) != 0}});
        }
        std::vector<double> intervals;
        for (size_t i = 1; i < spikeFrames.size(); i++)
            intervals.push_back((double)(spikeFrames[i] - spikeFrames[i - 1]));
        data["spikes"] = spikes;
        data["spike_count"] = spikeFrames.size();
        data["spike_interval_frames"] = intervals.empty() ? Json(nullptr) : Json((long long)std::llround(percentile(intervals, 0.5)));
    }
    if (newest > 0){
        Json list = Json::array();
        for (size_t i = samples.size() > (size_t)newest ? samples.size() - (size_t)newest : 0; i < samples.size(); i++){
            const FrameTimeSample& sample = samples[i];
            list.push_back({{"frame", sample.frame}, {"frame_ms", round3(sample.frameMs)}, {"cpu_ms", round3(sample.cpuMs)},
                            {"gpu_ms", sample.gpuMs >= 0.0f ? Json(round3(sample.gpuMs)) : Json(nullptr)},
                            {"draw_calls", sample.drawCalls}, {"tool", (sample.flags & FrameTimes::FLAG_HOST_WORK) != 0}});
        }
        data["newest"] = list;
    }
    if (args.contains("monitors")){
        Json monitors = Json::object();
        for (const Json& item : args["monitors"]){
            const std::string name = item.get<std::string>();
            profiler::MonitorInfo info;
            if (!profiler::monitorInfo(name, info)){
                std::string known;
                for (const profiler::MonitorInfo& monitor : profiler::monitors())
                    known += (known.empty() ? "" : ", ") + monitor.name;
                call->fail("No monitor \"" + name + "\". Monitors: " + known + ".");
                return;
            }
            Json series = Json::array();
            for (double value : profiler::monitorSeries(name, (size_t)window))
                series.push_back(round3(value));
            monitors[name] = {{"unit", profiler::monitorUnitName(info.unit)}, {"latest", round3(info.latest)},
                              {"average", round3(info.average)}, {"min", round3(info.minimum)}, {"max", round3(info.maximum)},
                              {"series", series}};
        }
        data["monitors"] = monitors;
    }
    // the frame thread's CPU (its thread clock, once a second) over the window's seconds (R34)
    double windowSeconds = 0.0;
    for (double ms : frameMs)
        windowSeconds += ms / 1000.0;
    PerfSampler::watchThreadCpu();
    const double threadCpu = PerfSampler::mainThreadCpuMsOver(windowSeconds);
    data["main_thread_cpu_ms"] = threadCpu >= 0.0 ? Json(round3(threadCpu)) : Json(nullptr);
    // the Performance sampler's window while Play samples
    Project* project = call->ctx().project();
    const PerfSummary perf = PerfSampler::summary();
    if (project && project->isAnyScenePlaying() && (PerfSampler::isSampling() || perf.seconds > 0.0))
        data["performance"] = Json::parse(PerfSampler::toJson(perf));
    std::string hint = frameTimesHint(cpu.empty() ? 0.0 : percentile(cpu, 0.5), threadCpu);
    if (assetLoads){
        const uint64_t firstFrame = samples.empty() ? 0 : samples.front().frame;
        const uint64_t lastFrame = samples.empty() ? 0 : samples.back().frame;
        std::map<uint64_t, std::vector<const loadtiming::AssetRead*>> byFrame;
        const std::vector<loadtiming::AssetRead> reads = loadtiming::reads();
        size_t count = 0;
        double blocked = 0.0;
        const loadtiming::AssetRead* worst = nullptr;
        std::vector<const loadtiming::AssetRead*> late;
        for (const loadtiming::AssetRead& read : reads){
            if (read.frame < firstFrame || read.frame > lastFrame)
                continue;
            byFrame[read.frame].push_back(&read);
            count++;
            blocked += read.blockedMainMs;
            if (!read.late)
                continue;
            late.push_back(&read);
            if (!worst || read.blockedMainMs > worst->blockedMainMs || (read.blockedMainMs == worst->blockedMainMs && read.ms > worst->ms))
                worst = &read;
        }
        // each spike's reads: what its frame waited for
        if (data.contains("spikes")){
            for (Json& spike : data["spikes"]){
                Json loads = Json::array();
                auto found = byFrame.find(spike["frame"].get<uint64_t>());
                if (found != byFrame.end()){
                    for (const loadtiming::AssetRead* read : found->second){
                        if (loads.size() >= 10)
                            break;
                        loads.push_back({{"path", read->path}, {"ms", round3(read->ms)}, {"blocked_ms", round3(read->blockedMainMs)},
                                         {"late", read->late}, {"repeat", read->repeat}});
                    }
                }
                spike["loads"] = loads;
            }
        }
        Json lateList = Json::array();
        for (size_t i = late.size() > 50 ? late.size() - 50 : 0; i < late.size(); i++)
            lateList.push_back(assetReadJson(*late[i]));
        data["late_loads"] = {{"count", late.size()}, {"reads", lateList}};
        data["asset_reads"] = {{"count", count}, {"blocked_ms", round3(blocked)}, {"recording", loadtiming::isRecording()}};
        if (worst)
            hint = lateLoadHint(worst->path, worst->frame, worst->ms, worst->blockedMainMs, worst->repeat);
        else if (reads.empty())
            hint = "No asset reads recorded yet: recording is on now for 10 minutes; reproduce the hitch, then call again.";
    }
    if (!hint.empty())
        data["next"] = hint;
    std::string text = std::to_string(samples.size()) + " frames";
    if (!frameMs.empty())
        text += ", median " + std::to_string(round3(percentile(frameMs, 0.5))).substr(0, 6) + " ms";
    if (data.contains("spike_count"))
        text += ", " + std::to_string(data["spike_count"].get<size_t>()) + " spikes";
    call->ok(text + ".", data);
}

// ------------------------------------------------------------------ capture_profile

Json categoriesJson(const std::vector<profiler::Frame>& frames){
    Json categories = Json::object();
    for (size_t c = 0; c < profiler::CATEGORY_COUNT; c++){
        std::vector<double> values;
        for (const profiler::Frame& frame : frames)
            values.push_back(frame.categoryMs[c]);
        const double median = percentile(values, 0.5);
        if (median > 0.0005 || percentile(values, 0.95) > 0.0005)
            categories[profiler::categoryName((profiler::Category)c)] = {{"median_ms", round3(median)}, {"p95_ms", round3(percentile(values, 0.95))}};
    }
    return categories;
}

std::string resolveSavePath(const CallPtr& call, const std::string& path){
    std::filesystem::path out(path);
    if (out.is_relative()){
        Project* project = call->ctx().project();
        if (project)
            out = project->getProjectPath() / out;
    }
    return out.lexically_normal().string();
}

// No frame drawn for this long ends a capture
constexpr double kCaptureStallSeconds = 60.0;

Json loadRecordJson(const loadtiming::LoadRecord& record, std::string& next){
    Json phases = Json::array();
    const loadtiming::Phase* longest = nullptr;
    for (const loadtiming::Phase& phase : record.phases){
        phases.push_back({{"name", phase.name}, {"start_ms", round3(phase.startMs)}, {"ms", round3(phase.ms)}, {"main_thread", phase.mainThread}});
        if (!longest || phase.ms > longest->ms)
            longest = &phase;
    }
    Json assets = Json::array();
    const loadtiming::AssetCost* mainAsset = nullptr;
    for (const loadtiming::AssetCost& asset : record.assets){
        if (assets.size() < 20)
            assets.push_back({{"path", asset.path}, {"main_ms", round3(asset.mainMs)}, {"background_ms", round3(asset.backgroundMs)},
                              {"bytes", asset.bytes}, {"reads", asset.reads}});
        if (asset.mainMs > 0.0 && (!mainAsset || asset.mainMs > mainAsset->mainMs))
            mainAsset = &asset;
    }
    const loadtiming::PendingWork& pending = record.pendingAtFirstFrame;
    if (longest)
        next = loadTimingHint(longest->name, longest->ms, mainAsset ? mainAsset->path : std::string(), mainAsset ? mainAsset->mainMs : 0.0);
    return Json{{"kind", loadtiming::kindName(record.kind)}, {"scene", record.scene},
                {"total_ms", record.totalMs >= 0.0 ? Json(round3(record.totalMs)) : Json(nullptr)},
                {"first_frame_ms", record.firstFrameMs >= 0.0 ? Json(round3(record.firstFrameMs)) : Json(nullptr)},
                {"settled_ms", record.settledMs >= 0.0 ? Json(round3(record.settledMs)) : Json(nullptr)},
                // no first frame when nothing presented the game (a hidden window or Game view): the
                // first frame that ran after the load is given apart
                {"first_simulated_ms", record.firstSimulatedMs >= 0.0 ? Json(round3(record.firstSimulatedMs)) : Json(nullptr)},
                {"not_presented", record.notPresented}, {"abandoned", record.abandoned},
                {"main_stall_ms", round3(record.mainStallMs)},
                {"pending_at_first_frame", {{"uploads", pending.uploads}, {"shaders", pending.shaders}, {"pipelines", pending.pipelines},
                                            {"textures", pending.textures}}},
                {"phases", phases}, {"top_assets", assets}};
}

// capture_profile load (docs/specs/profiler-attribution.md R26): a scene load in Play, or the Play
// session's startup, timed to its first frame and until it settled
void profilerLoadCaptureTool(const CallPtr& call){
    const Json& load = call->args()["load"];
    Project* project = call->ctx().project();
    if (!project || !project->isPlaySessionActive()){
        call->fail("Load timing measures the running game: start Play first (play {action: start}), then call again.");
        return;
    }
    uint32_t id = 0;
    if (load.value("startup", false)){
        for (const loadtiming::LoadRecord& record : loadtiming::loads()){
            if (record.kind == loadtiming::Kind::Startup)
                id = record.id;
        }
        if (!id){
            call->fail("No startup timing in this Play session: restart Play (play {action: restart}), then call again.");
            return;
        }
    }else if (load.contains("scene") && load["scene"].is_string()){
        const std::string scene = load["scene"].get<std::string>();
        if (SceneManager::getSceneId(scene) == 0){
            std::string known;
            for (const std::string& name : SceneManager::getSceneNames())
                known += (known.empty() ? "" : ", ") + name;
            call->fail("No scene \"" + scene + "\" in the running game. Scenes: " + known + ".");
            return;
        }
        SceneManager::loadScene(scene);
        id = loadtiming::currentContext().loadId;
        if (!id){
            call->fail("The load of \"" + scene + "\" did not start.");
            return;
        }
    }else{
        call->fail("load needs scene (a scene name to load in Play) or startup: true.");
        return;
    }
    App* app = &call->ctx().app();
    app->requestContinuousFrames(1.0);
    call->waitUntil([id, app](){
        app->requestContinuousFrames(1.0);
        loadtiming::LoadRecord record;
        return loadtiming::findLoad(id, record) && record.finished;
    }, 90000, [call, id](bool timedOut){
        loadtiming::LoadRecord record;
        if (!loadtiming::findLoad(id, record)){
            call->fail("The load's timing is no longer kept (eight are).");
            return;
        }
        std::string next;
        Json data = loadRecordJson(record, next);
        if (!next.empty())
            data["next"] = next;
        if (timedOut)
            data["timed_out"] = true;
        std::string text = std::string(record.kind == loadtiming::Kind::Startup ? "Startup" : "Load") + " of \"" + record.scene + "\": ";
        text += record.firstFrameMs >= 0.0 ? "first frame after " + std::to_string(round3(record.firstFrameMs)).substr(0, 8) + " ms" :
                record.notPresented ? std::string("no frame of the game was presented (hidden window or Game view)") :
                                      std::string("no frame presented after it yet");
        if (record.settledMs >= 0.0)
            text += ", settled after " + std::to_string(round3(record.settledMs)).substr(0, 8) + " ms";
        call->ok(text + ".", data);
    });
}

void profilerCaptureTool(const CallPtr& call){
    const Json& args = call->args();
    if (args.contains("load")){
        profilerLoadCaptureTool(call);
        return;
    }
    const uint32_t frames = (uint32_t)std::clamp(args.value("frames", 120), 1, 600);
    const bool gpu = args.value("gpu", true);
    const bool deepLua = args.value("deep_lua", false);
    const std::string savePath = args.contains("save_path") ? resolveSavePath(call, args["save_path"].get<std::string>()) : std::string();
    if (profiler::activeCapture()){
        call->fail("A capture is already running (the Profiler window or another call); wait for it.");
        return;
    }
    const bool previousDeep = profiler::isDeepLua();
    profiler::setDeepLua(deepLua);
    if (gpu){
        SystemRender::acquireGpuTiming();
        profiler::setGpuSemantics(SystemRender::getGpuTimingState().semantics);
    }
    const profiler::CaptureId id = profiler::startCapture(frames);
    if (!id){
        profiler::setDeepLua(previousDeep);
        if (gpu)
            SystemRender::releaseGpuTiming();
        call->fail("The capture could not start.");
        return;
    }
    App& app = call->ctx().app();
    app.requestContinuousFrames(1.0);
    // Guarded against an editor that stopped drawing, not by a wall-clock budget: a frame takes
    // any time under software rendering or a recording's 1080p PNG writes, and the frames asked
    // for must all be drawn (as PlayTools' frame waits).
    struct Progress {
        uint64_t frame = FrameTimes::currentFrame();
        std::chrono::steady_clock::time_point at = std::chrono::steady_clock::now();
    };
    auto progress = std::make_shared<Progress>();
    call->waitUntil([id, &app, progress](){
        app.requestContinuousFrames(1.0);
        profiler::CaptureInfo info;
        if (!profiler::captureInfo(id, info) || info.complete)
            return true;
        const auto now = std::chrono::steady_clock::now();
        const uint64_t frame = FrameTimes::currentFrame();
        if (frame != progress->frame){
            progress->frame = frame;
            progress->at = now;
        }
        return std::chrono::duration<double>(now - progress->at).count() >= kCaptureStallSeconds;
    }, 0, [call, id, gpu, previousDeep, savePath, frames](bool){
        profiler::setDeepLua(previousDeep);
        if (gpu)
            SystemRender::releaseGpuTiming();
        profiler::CaptureInfo info;
        if (!profiler::captureInfo(id, info) || !info.complete){
            const uint32_t recorded = profiler::captureInfo(id, info) ? info.framesRecorded : 0;
            profiler::cancelCapture();
            call->fail("Only " + std::to_string(recorded) + " of " + std::to_string(frames) +
                       " frames were drawn in time (a minimized or idle editor draws none).");
            return;
        }
        const std::vector<profiler::Frame>& captured = *profiler::captureFrames(id);
        std::vector<double> frameMs, cpuMs, gpuMs;
        uint64_t events = 0, dropped = 0;
        size_t worst = 0;
        for (size_t i = 0; i < captured.size(); i++){
            frameMs.push_back(captured[i].frameMs());
            cpuMs.push_back(captured[i].cpuMs);
            if (captured[i].gpuMs >= 0.0)
                gpuMs.push_back(captured[i].gpuMs);
            events += captured[i].events;
            dropped += captured[i].dropped;
            if (captured[i].frameMs() > captured[worst].frameMs())
                worst = i;
        }
        const double eventsPerFrame = captured.empty() ? 0.0 : (double)events / (double)captured.size();
        const double overheadMs = eventsPerFrame / 2.0 * profiler::scopePairCostNs() / 1.0e6;
        const double medianFrame = percentile(frameMs, 0.5);
        Json data = {
            {"capture_id", id},
            {"frames", captured.size()},
            {"first_frame", captured.empty() ? 0 : captured.front().index},
            {"frame_ms", summaryOf(frameMs)},
            {"cpu_ms", summaryOf(cpuMs)},
            {"gpu_ms", summaryOf(gpuMs)},
            {"categories", categoriesJson(captured)},
            {"worst_frame", captured.empty() ? 0 : captured[worst].index},
            {"worst_frame_ms", captured.empty() ? 0.0 : round3(captured[worst].frameMs())},
            {"events_per_frame", (long long)std::llround(eventsPerFrame)},
            {"dropped_events", dropped},
            {"overhead_note", "Recording adds about " + std::to_string(round3(overheadMs)).substr(0, 5) + " ms a frame (" +
                std::to_string((long long)std::llround(medianFrame > 0.0 ? overheadMs * 100.0 / medianFrame : 0.0)) + "% estimated)."},
            {"gpu_semantics", SystemRender::getGpuTimingState().semantics},
        };
        std::string text = "Captured " + std::to_string(captured.size()) + " frames (capture " + std::to_string(id) + ")";
        if (!savePath.empty()){
            std::string error;
            if (!profiler::saveCapture(id, savePath, &error)){
                call->fail("Captured, but the file was not written: " + error, data);
                return;
            }
            data["path"] = savePath;
            text += ", written to " + savePath;
        }
        call->ok(text + ".", data);
    });
}

// ------------------------------------------------------------------ get_cpu_profile

const profiler::Frame* pickFrame(const CallPtr& call, const std::vector<const profiler::Frame*>& frames){
    const Json& args = call->args();
    if (frames.empty())
        return nullptr;
    if (!args.contains("frame") || args["frame"] == "latest")
        return frames.back();
    const Json& frame = args["frame"];
    if (frame.is_number_integer()){
        const uint64_t index = frame.get<uint64_t>();
        for (const profiler::Frame* candidate : frames){
            if (candidate->index == index)
                return candidate;
        }
        call->fail("Frame " + std::to_string(index) + " is not kept: frames " + std::to_string(frames.front()->index) + " to " +
                   std::to_string(frames.back()->index) + " are.");
        return nullptr;
    }
    std::vector<const profiler::Frame*> sorted = frames;
    std::sort(sorted.begin(), sorted.end(), [](const profiler::Frame* a, const profiler::Frame* b){ return a->frameMs() < b->frameMs(); });
    if (frame == "worst")
        return sorted.back();
    if (frame == "median")
        return sorted[sorted.size() / 2];
    if (frame == "worst_alloc"){
        // the frame whose main thread made the most GC Alloc (the latest when none allocated)
        const profiler::Frame* worst = frames.back();
        for (const profiler::Frame* candidate : frames){
            if (candidate->gcAllocBytes > worst->gcAllocBytes)
                worst = candidate;
        }
        return worst;
    }
    call->fail("frame must be a frame index, \"latest\", \"worst\", \"median\" or \"worst_alloc\".");
    return nullptr;
}

// the tree with each row's children ordered by total ms or GC Alloc (most first), depth first
std::vector<profiler::TreeRow> sortCpuTree(const std::vector<profiler::TreeRow>& rows, bool byAlloc){
    std::map<std::string, std::vector<size_t>> children;
    for (size_t i = 0; i < rows.size(); i++){
        const size_t slash = rows[i].path.rfind('/');
        children[slash == std::string::npos ? std::string() : rows[i].path.substr(0, slash)].push_back(i);
    }
    for (auto& [parent, list] : children){
        std::stable_sort(list.begin(), list.end(), [&](size_t a, size_t b){
            if (byAlloc && rows[a].allocBytes != rows[b].allocBytes)
                return rows[a].allocBytes > rows[b].allocBytes;
            return rows[a].totalMs > rows[b].totalMs;
        });
    }
    std::vector<profiler::TreeRow> out;
    out.reserve(rows.size());
    std::vector<size_t> pending;
    auto push = [&](const std::string& parent){
        auto it = children.find(parent);
        if (it == children.end())
            return;
        for (auto child = it->second.rbegin(); child != it->second.rend(); ++child)
            pending.push_back(*child);
    };
    push(std::string());
    while (!pending.empty()){
        const size_t index = pending.back();
        pending.pop_back();
        out.push_back(rows[index]);
        push(rows[index].path);
    }
    return out;
}

void getCpuProfileTool(const CallPtr& call){
    const Json& args = call->args();
    const int maxRows = std::clamp(args.value("max_rows", 64), 1, 1000);
    const std::string view = args.value("view", std::string("tree"));
    const std::string filter = args.value("filter", std::string());
    const std::string sort = args.value("sort", std::string());
    if (!sort.empty() && sort != "time" && sort != "alloc"){
        call->fail("sort must be \"time\" or \"alloc\" (GC Alloc bytes).");
        return;
    }
    std::vector<const profiler::Frame*> frames;
    std::vector<profiler::ThreadInfo> threads;
    profiler::NameLookup lookup;
    profiler::CaptureId captureId = 0;
    if (args.contains("capture_id")){
        captureId = args["capture_id"].get<uint32_t>();
        const std::vector<profiler::Frame>* captured = profiler::captureFrames(captureId);
        if (!captured){
            call->fail("No capture " + std::to_string(captureId) + " (capture_profile returns capture_id; 8 are kept).");
            return;
        }
        for (const profiler::Frame& frame : *captured)
            frames.push_back(&frame);
        threads = profiler::captureThreads(captureId);
        lookup = [captureId](uint32_t nameId){ return profiler::captureNameOf(captureId, nameId); };
    }else{
        for (size_t i = 0; i < profiler::frameCount(); i++){
            const profiler::Frame* frame = profiler::frameAt(i);
            if (frame->hasDetail)
                frames.push_back(frame);
        }
        threads = profiler::threads();
    }
    if (frames.empty()){
        call->fail(captureId ? "The capture has no frames yet." :
                   "The profiler has recorded no frames: run capture_profile, or turn on Record in Window > Analysis > Profiler.");
        return;
    }
    const profiler::Frame* frame = pickFrame(call, frames);
    if (!frame)
        return;

    uint32_t thread = 0;
    std::string threadName;
    for (const profiler::ThreadInfo& info : threads){
        if (info.main && !thread){
            thread = info.id;
            threadName = info.name;
        }
    }
    if (args.contains("thread")){
        const Json& wanted = args["thread"];
        thread = 0;
        for (const profiler::ThreadInfo& info : threads){
            if ((wanted.is_number_integer() && info.id == wanted.get<uint32_t>()) ||
                (wanted.is_string() && lower(info.name) == lower(wanted.get<std::string>()))){
                thread = info.id;
                threadName = info.name;
            }
        }
        if (!thread){
            std::string known;
            for (const profiler::ThreadInfo& info : threads)
                known += (known.empty() ? "" : ", ") + info.name;
            call->fail("No thread " + wanted.dump() + ". Threads: " + known + ".");
            return;
        }
    }
    auto threadLabel = [&](uint32_t id){
        for (const profiler::ThreadInfo& info : threads){
            if (info.id == id)
                return info.name;
        }
        return "Thread " + std::to_string(id);
    };

    Json data = {{"frame", frame->index}, {"frame_ms", round3(frame->frameMs())}, {"cpu_ms", round3(frame->cpuMs)},
                 {"gpu_ms", frame->gpuMs >= 0.0 ? Json(round3(frame->gpuMs)) : Json(nullptr)}, {"partial", frame->partial},
                 {"dropped_events", frame->dropped}, {"view", view}, {"gc_alloc_bytes", frame->gcAllocBytes},
                 {"gc_alloc_count", frame->gcAllocCount}};
    // GC Alloc's next: the Deep Profile Lua row that allocated the most itself
    {
        std::string luaRow;
        uint64_t luaBytes = 0;
        uint32_t luaCalls = 0;
        bool deepLua = false;
        for (const profiler::FlatRow& row : profiler::buildFlat(*frame, lookup)){
            deepLua = deepLua || row.name.rfind("Lua ", 0) == 0;
            if (row.name.rfind("Lua ", 0) == 0 && row.selfAllocBytes > luaBytes){
                luaRow = row.name;
                luaBytes = row.selfAllocBytes;
                luaCalls = row.selfAllocCount;
            }
        }
        const std::string next = gcAllocHint(frame->gcAllocBytes, luaRow, luaBytes, luaCalls, deepLua);
        if (!next.empty())
            data["next"] = next;
    }
    if (captureId)
        data["capture_id"] = captureId;
    Json rows = Json::array();
    size_t total = 0;
    if (view == "tree"){
        data["thread"] = threadName;
        std::vector<profiler::TreeRow> tree = profiler::buildTree(*frame, thread, lookup);
        if (!sort.empty())
            tree = sortCpuTree(tree, sort == "alloc");
        for (const profiler::TreeRow& row : tree){
            if (!matches(row.name, filter))
                continue;
            total++;
            if ((int)rows.size() < maxRows)
                rows.push_back({{"name", row.name}, {"path", row.path}, {"depth", row.depth}, {"total_ms", round3(row.totalMs)},
                                {"self_ms", round3(row.selfMs)}, {"calls", row.calls}, {"alloc_bytes", row.allocBytes},
                                {"alloc_count", row.allocCount}});
        }
    }else if (view == "flat"){
        std::vector<profiler::FlatRow> flat = profiler::buildFlat(*frame, lookup);
        if (sort == "alloc"){
            std::stable_sort(flat.begin(), flat.end(), [](const profiler::FlatRow& a, const profiler::FlatRow& b){
                return a.allocBytes != b.allocBytes ? a.allocBytes > b.allocBytes : a.allocCount > b.allocCount;
            });
        }
        for (const profiler::FlatRow& row : flat){
            if (!matches(row.name, filter))
                continue;
            total++;
            if ((int)rows.size() >= maxRows)
                continue;
            Json perThread = Json::object();
            for (const auto& [id, ms] : row.perThread)
                perThread[threadLabel(id)] = round3(ms);
            rows.push_back({{"name", row.name}, {"total_ms", round3(row.totalMs)}, {"self_ms", round3(row.selfMs)},
                            {"calls", row.calls}, {"alloc_bytes", row.allocBytes}, {"alloc_count", row.allocCount}, {"threads", perThread}});
        }
    }else if (view == "threads"){
        for (const profiler::ThreadBusy& busy : profiler::buildThreadBusy(*frame)){
            total++;
            rows.push_back({{"thread", threadLabel(busy.thread)}, {"busy_ms", round3(busy.busyMs)},
                            {"busy_percent", round3(busy.busyPercent)}, {"scopes", busy.scopes}});
        }
    }else{
        call->fail("view must be \"tree\", \"flat\" or \"threads\".");
        return;
    }
    data["rows"] = rows;
    data["rows_total"] = total;
    call->ok("Frame " + std::to_string(frame->index) + " (" + std::to_string(round3(frame->frameMs())).substr(0, 6) + " ms): " +
             std::to_string(rows.size()) + " of " + std::to_string(total) + " rows.", data);
}

// ------------------------------------------------------------------ get_gpu_passes

const char* loadName(PassLoadAction action){
    return action == PassLoadAction::Load ? "load" : (action == PassLoadAction::DontCare ? "dontcare" : "clear");
}

const char* storeName(PassStoreAction action){
    return action == PassStoreAction::Store ? "store" : "dontcare";
}

Json attachmentJson(const char* slot, const PassAttachment& attachment){
    Json json = {{"attachment", slot}, {"label", attachment.label}, {"width", attachment.width}, {"height", attachment.height},
                 {"format", attachment.format}, {"samples", attachment.samples}};
    if (attachment.mip)
        json["mip"] = attachment.mip;
    if (attachment.cube || attachment.array)
        json["slice"] = attachment.slice;
    return json;
}

Json passJson(const PassRecord& pass){
    Json targets = Json::array();
    Json actions = Json::object();
    Json colors = Json::array();
    for (int i = 0; i < pass.numColors; i++){
        if (pass.colors[i].used){
            targets.push_back(attachmentJson(("color" + std::to_string(i)).c_str(), pass.colors[i]));
            colors.push_back(std::string(loadName(pass.colorLoad[i])) + "/" + storeName(pass.colorStore[i]));
        }
        if (pass.resolves[i].used)
            targets.push_back(attachmentJson(("resolve" + std::to_string(i)).c_str(), pass.resolves[i]));
    }
    if (pass.depth.used){
        targets.push_back(attachmentJson("depth", pass.depth));
        actions["depth"] = std::string(loadName(pass.depthLoad)) + "/" + storeName(pass.depthStore);
    }
    if (pass.swapchain){
        targets.push_back({{"attachment", "swapchain"}, {"width", pass.width}, {"height", pass.height}, {"samples", pass.samples}});
        colors.push_back(std::string(loadName(pass.colorLoad[0])) + "/" + storeName(pass.colorStore[0]));
    }
    actions["color"] = colors;
    Json json = {{"index", pass.index}, {"label", pass.label}, {"targets", targets}, {"actions", actions},
                 {"draws", pass.draws}, {"instances", pass.instances}, {"triangles", pass.triangles},
                 {"pipelines", pass.pipelines}, {"bindings", pass.bindings}, {"uniform_bytes", pass.uniformBytes},
                 {"cpu_ms", round3(pass.cpuMs)}, {"gpu_ms", pass.gpuValid ? Json(std::round(pass.gpuMs * 10000.0) / 10000.0) : Json(nullptr)},
                 {"valid", pass.gpuValid}};
    if (!pass.executed)
        json["skipped"] = true;
    if (pass.compute)
        json["compute"] = true;
    return json;
}

// the capture's passes of a view, aggregated by label over its frames
void capturePassesJson(const CallPtr& call, profiler::CaptureId id, uint32_t tag, Json& data, std::string& text){
    const std::vector<profiler::Frame>* frames = profiler::captureFrames(id);
    struct Aggregate {
        std::vector<double> perFrameMs;
        std::vector<double> perFrameCount;
        size_t order = 0;
    };
    std::map<std::string, Aggregate> passes;
    std::vector<double> frameMs;
    size_t framesWithGpu = 0;
    for (const profiler::Frame& frame : *frames){
        std::map<std::string, std::pair<double, double>> sums;
        bool any = false;
        for (const profiler::GpuPassSample& pass : frame.gpu){
            if (pass.viewTag != tag || !pass.valid)
                continue;
            auto& sum = sums[pass.label];
            sum.first += pass.gpuMs;
            sum.second += 1.0;
            if (!passes.count(pass.label))
                passes[pass.label].order = passes.size();
            any = true;
        }
        if (!any)
            continue;
        framesWithGpu++;
        double total = 0.0;
        for (auto& [label, aggregate] : passes){
            auto found = sums.find(label);
            aggregate.perFrameMs.push_back(found != sums.end() ? found->second.first : 0.0);
            aggregate.perFrameCount.push_back(found != sums.end() ? found->second.second : 0.0);
            if (found != sums.end())
                total += found->second.first;
        }
        if (tag == FRAME_TAG && frame.gpuMs >= 0.0)
            frameMs.push_back(frame.gpuMs);
        else
            frameMs.push_back(total);
    }
    std::vector<std::pair<std::string, const Aggregate*>> ordered;
    for (const auto& [label, aggregate] : passes)
        ordered.emplace_back(label, &aggregate);
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b){ return a.second->order < b.second->order; });
    Json list = Json::array();
    for (const auto& [label, aggregate] : ordered){
        list.push_back({{"label", label}, {"per_frame", round3(percentile(aggregate->perFrameCount, 0.5))},
                        {"gpu_ms", summaryOf(aggregate->perFrameMs)}});
    }
    data["capture_id"] = id;
    data["frames_with_gpu"] = framesWithGpu;
    data["frame_gpu_ms"] = summaryOf(frameMs);
    data["passes"] = list;
    text = std::to_string(list.size()) + " pass labels over " + std::to_string(framesWithGpu) + " frames of capture " + std::to_string(id);
}

void replyPasses(const CallPtr& call, uint32_t tag, const std::string& viewName, bool includeDraws, int maxDraws){
    const GpuTimingState state = SystemRender::getGpuTimingState();
    PassList list = SystemRender::getPassList(tag, state.available);
    if (list.passes.empty()){
        call->fail("The " + viewName + " view has not drawn in a recorded frame (is its tab shown? the Game view draws only while visible).");
        return;
    }
    Json passes = Json::array();
    for (const PassRecord& pass : list.passes)
        passes.push_back(passJson(pass));
    Json data = {{"view", viewName}, {"frame", list.frame}, {"commits", list.commits.size()}, {"passes", passes},
                 {"semantics", state.semantics}, {"semantics_note", semanticsNote(state.semantics)},
                 {"availability", {{"state", state.available ? "available" : "unavailable"}}},
                 {"frame_gpu_ms", list.gpuFrameValid ? Json(round3(list.gpuFrameMs)) : Json(nullptr)}};
    if (!state.available)
        data["availability"]["reason"] = state.reason;
    if (!state.passReason.empty())
        data["availability"]["pass_reason"] = state.passReason;
    if (list.droppedPasses)
        data["dropped_passes"] = list.droppedPasses;
    if (includeDraws){
        Json draws = Json::array();
        for (const PassRecord& pass : list.passes){
            for (uint32_t d = 0; d < pass.numDraws && (int)draws.size() < maxDraws; d++){
                const DrawRecord& draw = list.draws[pass.firstDraw + d];
                Json entry = {{"pass", pass.index}, {"pipeline", draw.pipeline}, {"shader", draw.shader},
                              {"elements", draw.elements}, {"instances", draw.instances}, {"base_element", draw.baseElement}};
                // a Dynamic Batching draw: its objects, and why its first did not join the draw before it
                if (draw.batchItems > 0){
                    entry["batch_items"] = draw.batchItems;
                    if (draw.batchBreak != 0)
                        entry["batch_break"] = getBatchBreakName((BatchBreak)draw.batchBreak);
                }
                draws.push_back(entry);
            }
        }
        data["draws"] = draws;
    }
    double sum = 0.0;
    size_t timed = 0;
    for (const PassRecord& pass : list.passes){
        if (pass.gpuValid){
            sum += pass.gpuMs;
            timed++;
        }
    }
    std::string text = std::to_string(list.passes.size()) + " passes in frame " + std::to_string(list.frame) + " of the " + viewName + " view";
    if (timed)
        text += ", " + std::to_string(timed) + " timed (" + std::to_string(round3(sum)).substr(0, 6) + " ms summed)";
    else if (!state.available)
        text += "; GPU timing unavailable: " + state.reason;
    call->ok(text + ".", data);
}

void getGpuPassesTool(const CallPtr& call){
    const Json& args = call->args();
    uint32_t tag = FRAME_TAG;
    std::string name;
    if (!resolveView(call, tag, name))
        return;
    if (args.contains("capture_id")){
        const profiler::CaptureId id = args["capture_id"].get<uint32_t>();
        if (!profiler::captureFrames(id)){
            call->fail("No capture " + std::to_string(id) + " (capture_profile returns capture_id).");
            return;
        }
        Json data = {{"view", name}, {"semantics", SystemRender::getGpuTimingState().semantics}};
        std::string text;
        capturePassesJson(call, id, tag, data, text);
        call->ok(text + ".", data);
        return;
    }
    const bool includeDraws = args.value("include_draws", false);
    const int maxDraws = std::clamp(args.value("max_draws", 200), 1, 5000);
    const GpuTimingState state = SystemRender::getGpuTimingState();
    App& app = call->ctx().app();
    // arm what is off and wait for a frame that has it: GPU times arrive a few frames late
    const uint64_t armedAt = FrameTimes::currentFrame();
    const bool needGpu = state.available;
    if (needGpu)
        SystemRender::leaseGpuTiming(4.0);
    // (a lease, renewed while it waits: an open Frame Debugger's records go on after it)
    if (includeDraws)
        SystemRender::leaseDrawList(30);
    app.requestContinuousFrames(1.0);
    call->waitUntil([tag, armedAt, needGpu, includeDraws, &app](){
        app.requestContinuousFrames(1.0);
        if (includeDraws)
            SystemRender::leaseDrawList(30);
        const PassList list = SystemRender::getPassList(tag, needGpu);
        if (list.frame <= armedAt + 1 || list.passes.empty())
            return false;
        // a frame recorded since the list was asked for: its passes have their attachments
        for (const PassRecord& pass : list.passes){
            if (!pass.detailed)
                return false;
        }
        if (needGpu && list.gpuPending)
            return false;
        if (needGpu){
            bool timed = false;
            for (const PassRecord& pass : list.passes)
                timed = timed || pass.gpuValid || (!pass.executed);
            if (!timed && !SystemRender::getGpuTimingState().passReason.empty())
                return true;
            if (!timed)
                return false;
        }
        return !includeDraws || !list.draws.empty() || list.passes.empty();
    }, 6000, [call, tag, name, includeDraws, maxDraws](bool){
        replyPasses(call, tag, name, includeDraws, maxDraws);
    });
}

// ------------------------------------------------------------------ capture_pass_output

const char* const PREVIEW_MODES[] = {"color", "alpha", "depth", "r", "g", "b", "visibility"};

void capturePassOutputTool(const CallPtr& call){
    const Json& args = call->args();
    uint32_t tag = FRAME_TAG;
    std::string viewName;
    if (!resolveView(call, tag, viewName))
        return;
    const PassList list = SystemRender::getPassList(tag, false);
    if (list.passes.empty()){
        call->fail("The " + viewName + " view has not drawn in a recorded frame (is its tab shown?).");
        return;
    }
    // the pass: an index in the frame, or a label (its first pass, or `occurrence`)
    const PassRecord* pass = nullptr;
    const Json& which = args.contains("pass") ? args["pass"] : Json();
    if (which.is_number_integer()){
        const long long index = which.get<long long>();
        if (index >= 0 && index < (long long)list.passes.size())
            pass = &list.passes[(size_t)index];
    }else if (which.is_string()){
        uint32_t wanted = args.value("occurrence", 0u);
        for (const PassRecord& candidate : list.passes){
            if (candidate.label == which.get<std::string>() && wanted-- == 0){
                pass = &candidate;
                break;
            }
        }
    }
    if (!pass){
        std::string labels;
        for (const PassRecord& candidate : list.passes)
            labels += (labels.empty() ? "" : ", ") + std::to_string(candidate.index) + " " + candidate.label;
        call->fail("No such pass in the " + viewName + " view's frame. Passes: " + labels + ".");
        return;
    }
    uint32_t occurrence = 0;
    for (const PassRecord& candidate : list.passes){
        if (candidate.index < pass->index && std::strcmp(candidate.label, pass->label) == 0)
            occurrence++;
    }
    const std::string attachmentName = args.value("attachment", std::string(pass->numColors == 0 && pass->depth.used ? "depth" : "color0"));
    int attachment = -1;
    if (attachmentName == "depth")
        attachment = 4;
    else if (attachmentName.size() == 6 && attachmentName.rfind("color", 0) == 0 && attachmentName[5] >= '0' && attachmentName[5] <= '3')
        attachment = attachmentName[5] - '0';
    if (attachment < 0){
        call->fail("attachment must be color0..color3 or depth.");
        return;
    }
    const std::string modeName = args.value("mode", std::string(attachment == 4 ? "depth" : "color"));
    int mode = -1;
    for (int m = 0; m <= PassPreviewRequest::VISIBILITY; m++){
        if (modeName == PREVIEW_MODES[m])
            mode = m;
    }
    if (mode < 0){
        call->fail("Use color, alpha, depth, r, g, b or visibility for mode.");
        return;
    }
    const int maxWidth = std::clamp(args.value("max_width", 512), 16, 1024);
    Json header = {{"view", viewName}, {"frame", list.frame}, {"pass", {{"index", pass->index}, {"label", pass->label}, {"occurrence", occurrence}}},
                   {"attachment", attachmentName}, {"mode", modeName}};
    // refused at once where it is known: the window, MSAA depth
    if (pass->swapchain){
        header["preview_unavailable"] = true;
        header["reason"] = "swapchain pass: it draws into the window, which has no image to preview";
        call->ok("Preview unavailable: " + header["reason"].get<std::string>() + ".", header);
        return;
    }

    PassPreviewRequest request;
    request.viewTag = tag;
    request.label = pass->label;
    request.occurrence = occurrence;
    request.attachment = attachment;
    request.mode = mode;
    request.maxSize = 1024;
    request.depthMin = 0.0f;
    request.depthMax = 1.0f;
    // The Frame Debugger refreshes its own selection while this call waits. Other
    // captures can run concurrently too. Only a completion for our exact request
    // can supply the image or the refusal, even if a different one finished first.
    struct Capture {
        PassPreviewRequest request;
        uint64_t before;
        uint64_t firstFrame;
    };
    auto capture = std::make_shared<Capture>(Capture{request, SystemRender::getPassPreview().serial, FrameTimes::currentFrame()});
    SystemRender::requestPassPreview(capture->request);
    App& app = call->ctx().app();
    app.requestContinuousFrames(1.0);
    call->waitUntil([call, capture, viewName, &app](){
        if (call->cancelled()){
            SystemRender::cancelPassPreview(capture->request);
            return false;
        }
        app.requestContinuousFrames(1.0);
        const PassPreviewResult result = SystemRender::getPassPreview();
        // A tab switch can move Game between a second view and the engine frame.
        // Follow a named view, but keep explicit numeric tags fixed.
        if (viewName == "game" || viewName == "scene"){
            const bool game = viewName == "game";
            const SceneProject* host = profilerViewHost(call->ctx().project(), game ? GAME_VIEW_ID : SCENE_VIEW_ID);
            const SSAOViews views = host ? SSAOViews::forScene(app, *host) : SSAOViews{};
            const uint32_t currentTag = views.tag(game);
            if (currentTag != capture->request.viewTag){
                SystemRender::cancelPassPreview(capture->request);
                capture->request.viewTag = currentTag;
                capture->before = result.serial;
                capture->firstFrame = FrameTimes::currentFrame();
            }
            if (game != views.primaryGame && !(game ? views.gameVisible : views.sceneVisible)){
                SystemRender::cancelPassPreview(capture->request);
                capture->before = result.serial;
                return false;
            }
        }
        if (result.matches(capture->request, capture->before, capture->firstFrame))
            return true;
        // Retry on a competing completion or cancellation, within the original timeout.
        // Leave an in-progress request alone while its shader builds.
        if (result.serial != capture->before || !SystemRender::isPassPreviewRequested()){
            capture->before = result.serial;
            SystemRender::requestPassPreview(capture->request);
        }
        return false;
    }, 8000, [call, header, capture, maxWidth](bool timedOut) mutable {
        if (timedOut){
            SystemRender::cancelPassPreview(capture->request);
            call->fail("The pass did not draw again within 8 s (or its preview shader is still building).", header);
            return;
        }
        const PassPreviewResult result = SystemRender::getPassPreview();
        if (!result.matches(capture->request, capture->before, capture->firstFrame)){
            call->fail("The preview could not be read back.", header);
            return;
        }
        if (result.unavailable){
            header["preview_unavailable"] = true;
            header["reason"] = result.reason;
            call->ok("Preview unavailable: " + result.reason + ".", header);
            return;
        }
        std::vector<uint8_t> rgba;
        const TextureRender* texture = SystemRender::getPassPreviewTexture();
        if (!texture || texture->getWidth() != result.width || texture->getHeight() != result.height ||
            !GraphicUtils::readRenderPixels(SystemRender::getPassPreviewTarget(), result.width, result.height, rgba)){
            call->fail("The preview could not be read back.", header);
            return;
        }
        const size_t count = (size_t)result.width * result.height;
        // depth: the exact range of what the pass wrote maps to black..white
        if (capture->request.mode == 2 && count){
            uint8_t low = 255, high = 0;
            for (size_t i = 0; i < count; i++){
                low = std::min(low, rgba[i * 4]);
                high = std::max(high, rgba[i * 4]);
            }
            header["depth_range_8bit"] = {low, high};
            if (high > low){
                for (size_t i = 0; i < count; i++){
                    const uint8_t v = (uint8_t)((rgba[i * 4] - low) * 255 / (high - low));
                    rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = v;
                }
            }
        }
        std::vector<uint8_t> rgb(count * 3);
        for (size_t i = 0; i < count; i++){
            rgb[i * 3] = rgba[i * 4];
            rgb[i * 3 + 1] = rgba[i * 4 + 1];
            rgb[i * 3 + 2] = rgba[i * 4 + 2];
        }
        int width = result.width, height = result.height;
        if (width > maxWidth){
            const int scaledHeight = std::max(1, (int)((long long)height * maxWidth / width));
            std::vector<uint8_t> scaled((size_t)maxWidth * scaledHeight * 3);
            if (stbir_resize_uint8_srgb(rgb.data(), width, height, 0, scaled.data(), maxWidth, scaledHeight, 0, STBIR_RGB)){
                rgb.swap(scaled);
                width = maxWidth;
                height = scaledHeight;
            }
        }
        std::vector<uint8_t> png;
        auto append = [](void* context, void* data, int size){
            auto* bytes = static_cast<std::vector<uint8_t>*>(context);
            bytes->insert(bytes->end(), static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        };
        if (!stbi_write_png_to_func(append, &png, width, height, 3, rgb.data(), width * 3)){
            call->fail("The preview could not be encoded.", header);
            return;
        }
        header["width"] = width;
        header["height"] = height;
        header["source_width"] = result.sourceWidth;
        header["source_height"] = result.sourceHeight;
        header["format"] = result.format;
        header["resolved"] = result.resolved;
        header["preview_frame"] = result.frame;
        ToolResult reply = ToolResult::success("Pass " + std::to_string(header["pass"]["index"].get<uint32_t>()) + " \"" +
            header["pass"]["label"].get<std::string>() + "\" " + header["attachment"].get<std::string>() + " (" + result.format + ", " +
            std::to_string(result.sourceWidth) + "x" + std::to_string(result.sourceHeight) + ") as " + header["mode"].get<std::string>() + ".", header);
        ToolImage image;
        image.data = Base64::encode(png.data(), png.size());
        reply.images.push_back(std::move(image));
        call->reply(std::move(reply));
    });
}

// ------------------------------------------------------------------ get_vram_report

void getVramReportTool(const CallPtr& call){
    const Json& args = call->args();
    const std::string groupBy = args.value("group_by", std::string("category"));
    const int top = std::clamp(args.value("top", 30), 0, 1000);
    const std::string filter = args.value("filter", std::string());
    gpumem::Report report = gpumem::report(true);
    std::vector<const gpumem::Allocation*> kept;
    for (const gpumem::Allocation& allocation : report.allocations){
        if (filter.empty() || matches(allocation.owner, filter) || matches(allocation.label, filter) ||
            matches(gpumem::categoryName(allocation.category), filter) || matches(gpumem::categoryKey(allocation.category), filter))
            kept.push_back(&allocation);
    }
    Json groups = Json::array();
    if (groupBy == "owner"){
        gpumem::Report filtered;
        for (const gpumem::Allocation* allocation : kept)
            filtered.allocations.push_back(*allocation);
        for (const gpumem::Group& group : gpumem::groupByOwner(filtered)){
            if ((int)groups.size() >= std::max(top, 1))
                break;
            groups.push_back({{"name", group.name}, {"bytes", group.bytes}, {"count", group.count}});
        }
    }else if (groupBy == "category"){
        uint64_t bytes[gpumem::CATEGORY_COUNT] = {};
        uint32_t counts[gpumem::CATEGORY_COUNT] = {};
        for (const gpumem::Allocation* allocation : kept){
            bytes[(size_t)allocation->category] += allocation->bytes;
            counts[(size_t)allocation->category]++;
        }
        for (size_t c = 0; c < gpumem::CATEGORY_COUNT; c++){
            if (counts[c])
                groups.push_back({{"name", gpumem::categoryName((gpumem::Category)c)}, {"key", gpumem::categoryKey((gpumem::Category)c)},
                                  {"bytes", bytes[c]}, {"count", counts[c]}});
        }
        std::sort(groups.begin(), groups.end(), [](const Json& a, const Json& b){ return a["bytes"].get<uint64_t>() > b["bytes"].get<uint64_t>(); });
    }else{
        call->fail("group_by must be \"category\" or \"owner\".");
        return;
    }
    Json allocations = Json::array();
    for (const gpumem::Allocation* allocation : kept){
        if ((int)allocations.size() >= top)
            break;
        Json entry = {{"id", allocation->id}, {"kind", gpumem::kindName(allocation->kind)},
                      {"category", gpumem::categoryKey(allocation->category)}, {"owner", allocation->owner},
                      {"label", allocation->label}, {"bytes", allocation->bytes}, {"tagged", allocation->tagged}};
        if (allocation->image){
            entry["size"] = {allocation->width, allocation->height};
            entry["format"] = allocation->format;
            if (allocation->mips > 1) entry["mips"] = allocation->mips;
            if (allocation->slices > 1) entry["slices"] = allocation->slices;
            if (allocation->samples > 1) entry["samples"] = allocation->samples;
        }
        allocations.push_back(entry);
    }
    Json driver = nullptr;
    if (report.driver.known){
        driver = {{"source", report.driver.source}, {"used_bytes", report.driver.usedKnown ? Json(report.driver.usedBytes) : Json(nullptr)},
                  {"budget_bytes", report.driver.budgetBytes ? Json(report.driver.budgetBytes) : Json(nullptr)},
                  {"available_bytes", report.driver.availableBytes ? Json(report.driver.availableBytes) : Json(nullptr)}};
    }
    Json data = {{"estimated", true}, {"total_bytes", report.totalBytes}, {"peak_bytes", report.peakBytes},
                 {"count", report.count}, {"untagged_bytes", report.untaggedBytes}, {"group_by", groupBy},
                 {"groups", groups}, {"allocations", allocations}, {"driver", driver}};
    char text[160];
    std::snprintf(text, sizeof(text), "%.1f MB estimated in %u resources (peak %.1f MB)%s.", report.totalBytes / (1024.0 * 1024.0),
                  report.count, report.peakBytes / (1024.0 * 1024.0), report.driver.known ? "" : "; the driver reports n/a");
    call->ok(text, data);
}

} // namespace

// the shared entry of jasper://stats
Json profilerRenderStatsJson(){
    return renderStatsJson(FRAME_TAG, "frame");
}

void registerProfilerTools(McpRegistry& registry){
    {
        ToolDef tool;
        tool.name = "get_render_stats";
        tool.title = "Get Render Stats";
        tool.description =
            "A view's last drawn frame: draws, instances, triangles, vertices, passes, pipelines/bindings, uniform and upload bytes, "
            "alive resources, pipeline cache, cpu_ms, fps, gpu{available,reason,frame_ms,semantics}, html_ui, shader_creation{mode,"
            "pending_*,max_main_ms,warmup,cache}, lod{lod_histogram,fading,culled_by_size,fade_draws}, batching. samples: min/avg/max over frames. "
            "gpu.frame_ms is null until GPU timing ran (get_gpu_passes arms it). culling: what is culled or frozen. Also jasper://stats.";
        tool.inputSchema = object({{"view", viewSchema()}, {"batch_breaks", integer("Lists the first N draws that did not batch and why.", 0, 100)},
                                   {"samples", integer("", 1, 120)},
                                   {"top_objects", integer("The N costliest GameObjects.", 0, 100)},
                                   {"sort", stringEnum("", {"draws", "triangles", "shadow_draws"})}});
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getRenderStatsTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "get_frame_times";
        tool.title = "Get Frame Times";
        tool.description =
            "Frame-time history (always on, 600 frames; the editor only counts frames it draws): median/p95/p99/max of frame_ms, "
            "cpu_ms, gpu_ms, fps over `window`; min_frame_ms lists spikes and spike_interval_frames; `frames` newest samples "
            "(tool: the frame ran an MCP tool); "
            "`monitors` named series (FPS, Draw calls, VRAM estimated, Animators, Anim Wave ms, Clip memory...).";
        tool.inputSchema = object({
            {"window", withDefault(integer("", 1, 600), 300)},
            {"min_frame_ms", number("Spike threshold.")},
            {"frames", withDefault(integer("", 0, 600), 20)},
            {"monitors", array(string(""), "Monitor names.")},
            {"asset_loads", boolean("Spikes' asset reads, late loads.")}
        });
        tool.annotations.readOnly = true;
        tool.handler = getFrameTimesTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "capture_profile";
        tool.title = "Capture Profile";
        tool.description =
            "Records `frames` frames (views redraw meanwhile), then replies: capture_id, frame/cpu/gpu ms summaries, per-category "
            "ms, worst_frame, overhead_note (recorded times include the profiler's cost), `path` when save_path is given "
            "(.jetrace.json: Perfetto/chrome://tracing). The frame after arming is skipped. gpu: time passes too. load: time a "
            "scene load or Play's startup instead (in Play).";
        tool.inputSchema = object({
            {"frames", withDefault(integer("", 1, 600), 120)},
            {"gpu", withDefault(boolean(""), true)},
            {"deep_lua", withDefault(boolean("A scope per Lua callback."), false)},
            {"save_path", string("Project-relative or absolute.")},
            {"load", object({{"scene", string("")}, {"startup", boolean("")}})}
        });
        // not read-only: its load mode loads a scene in the running game
        tool.annotations.readOnly = false;
        tool.activity = ToolActivity::Control;
        tool.handler = profilerCaptureTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "get_cpu_profile";
        tool.title = "Get CPU Profile";
        tool.description =
            "CPU scopes of one frame of a capture (or of the live recording): a thread's tree (default main), flat rows with "
            "per-thread totals, or per-thread busy %; rows carry Lua GC Alloc. Job workers are 'Job Worker #n'.";
        tool.inputSchema = object({
            {"capture_id", integer("")},
            {"frame", Json{{"type", Json::array({"integer", "string"})}, {"description", "Index, latest, worst, median or worst_alloc."}}},
            {"thread", Json{{"type", Json::array({"integer", "string"})}, {"description", "Name or id."}}},
            {"view", withDefault(stringEnum("", {"tree", "flat", "threads"}), "tree")},
            {"filter", string("Name substring.")},
            {"sort", stringEnum("", {"time", "alloc"})},
            {"max_rows", withDefault(integer("", 1, 1000), 64)}
        });
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getCpuProfileTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "get_gpu_passes";
        tool.title = "Get GPU Passes";
        tool.description =
            "The ordered sokol passes of a view's frame: targets, actions, draws, triangles, cpu_ms, gpu_ms, valid; arms GPU timing "
            "and waits for times (a few frames late). semantics: pipeline_point (Vulkan/D3D11), elapsed (GL: frame = sum), "
            "encoder_span (Metal: overlapping, do not sum). capture_id: per-label gpu_ms over the capture.";
        tool.inputSchema = object({
            {"view", viewSchema()},
            {"capture_id", integer("")},
            {"include_draws", withDefault(boolean(""), false)},
            {"max_draws", withDefault(integer("", 1, 5000), 200)}
        });
        tool.annotations.readOnly = true;
        tool.handler = getGpuPassesTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "get_vram_report";
        tool.title = "Get VRAM Report";
        tool.description =
            "GPU memory of every image and buffer: estimated bytes (padding not modelled), by category or owner, the top "
            "allocations, peak, untagged_bytes and the driver's used/budget bytes (null where it reports none).";
        tool.inputSchema = object({
            {"group_by", withDefault(stringEnum("", {"category", "owner"}), "category")},
            {"top", withDefault(integer("", 0, 1000), 30)},
            {"filter", string("Owner, label or category substring.")}
        });
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getVramReportTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "capture_pass_output";
        tool.title = "Capture Pass Output";
        tool.description =
            "Capture a pass from get_gpu_passes by index or label. Use visibility for grayscale screen AO. Depth is "
            "min-max normalised. MSAA colour uses its resolve image. Swapchain and MSAA depth previews are unavailable.";
        tool.inputSchema = object({
            {"view", viewSchema()},
            {"pass", Json{{"type", Json::array({"integer", "string"})}, {"description", "Index or label."}}},
            {"occurrence", withDefault(integer("With a label: which of its passes.", 0, 4096), 0)},
            {"attachment", stringEnum("Default color0 (depth when none).", {"color0", "color1", "color2", "color3", "depth"})},
            {"mode", stringEnum("Default color (depth for depth).", {"color", "alpha", "depth", "r", "g", "b", "visibility"})},
            {"max_width", withDefault(integer("", 16, 1024), 512)}
        }, {"pass"});
        tool.annotations.readOnly = true;
        tool.handler = capturePassOutputTool;
        registry.addTool(std::move(tool));
    }
    {
        ResourceDef def;
        def.uri = "jasper://stats";
        def.name = "stats";
        def.title = "Render Stats";
        def.description = "get_render_stats of the engine's frame.";
        def.mimeType = "application/json";
        def.read = [](const std::string& uri){
            ResourceResult result;
            result.contents.push_back({uri, "application/json", profilerRenderStatsJson().dump(), ""});
            return result;
        };
        registry.addResource(std::move(def));
    }
    {
        ResourceTemplateDef def;
        def.uriTemplate = "jasper://profiler/capture/{id}";
        def.name = "profiler-capture";
        def.title = "Profiler Capture";
        def.description = "A capture_profile as .jetrace.json (Chrome Trace Event JSON).";
        def.mimeType = "application/json";
        def.read = [](const std::string& uri, const std::map<std::string, std::string>& vars){
            ResourceResult result;
            auto it = vars.find("id");
            const profiler::CaptureId id = it != vars.end() ? (profiler::CaptureId)std::strtoul(it->second.c_str(), nullptr, 10) : 0;
            const std::string text = profiler::captureJson(id);
            if (text.empty()){
                result.ok = false;
                result.error = "No profiler capture " + (it != vars.end() ? it->second : std::string());
                return result;
            }
            result.contents.push_back({uri, "application/json", text, ""});
            return result;
        };
        registry.addResourceTemplate(std::move(def));
    }
}

}
