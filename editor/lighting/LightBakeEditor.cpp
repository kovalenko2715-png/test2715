// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "lighting/LightBakeEditor.h"

#include "lighting/LightBakeCollector.h"
#include "lighting/LightBakeInternal.h"

#include "App.h"
#include "Backend.h"
#include "Out.h"
#include "Project.h"
#include "Scene.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "cook/LightBakeCook.h"
#include "command/type/SetAssetMetaCmd.h"
#include "component/ReflectionProbeComponent.h"
#include "texture/TextureImportSettings.h"
#include "io/AtomicFile.h"
#include "util/FileUtils.h"
#include "util/PngWriter.h"
#include "jobs/JobSystem.h"
#include "lighting/BakedLightingRuntime.h"
#include "subsystem/RenderSystem.h"
#include "lighting/LightingTransforms.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <thread>

namespace jasperengine::editor {

    namespace fs = std::filesystem;

    namespace {

        // What the Background job shares with the main thread: the job writes `result` and the
        // progress; the main thread reads `result` only once the task is ready. (Apart from the
        // Run, which holds the task: the job holding the task's owner would be a cycle.)
        struct LightBakeJob {
            std::shared_ptr<const LightBakeInput> input;
            std::atomic<bool> cancel{false};
            std::atomic<int> phase{0};
            std::atomic<float> phaseFraction{0.0f};
            LightBakeResult result;
        };

    }

    struct LightBakeEditor::Run {
        const Scene* scene = nullptr;   // the scene it bakes (an id can be reused by another)
        std::shared_ptr<LightBakeJob> job;
        jobs::TaskRef task;

        bool cancelRequested = false;
        // waiting for its contributors to load (R18): no job yet, `options` says what to start
        bool waiting = false;
        StartOptions options;
        LightBakeOutcome outcome;       // mode, quality, ran, reason, estimate: known at start
        std::vector<DoneFn> callbacks;
        std::string sceneName;
        std::chrono::steady_clock::time_point started;
        std::string historyKind;
        double modelSeconds = 0.0;
        std::unordered_map<Entity, AABB> inputBounds;   // the contributors' world bounds as baked
    };

    namespace {

        constexpr double kLightBakeCheckSeconds = 1.0;

        double lbeSeconds(std::chrono::steady_clock::time_point since){
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
        }

        bool lbeInside(const fs::path& file, const fs::path& folder){
            const fs::path relative = file.lexically_normal().lexically_relative(folder.lexically_normal());
            return !relative.empty() && *relative.begin() != "..";
        }

        // the share of the whole bake each phase takes (R28's fraction); preview bakes no bounce,
        // indirect light or probes
        float lbePhaseWeight(LightBakePhase phase, LightBakeQuality quality){
            switch (phase){
                case LightBakePhase::COLLECT: return 0.05f;
                case LightBakePhase::PACK: return 0.02f;
                case LightBakePhase::DIRECT: return 0.55f;
                case LightBakePhase::DEPTH_TILES: return 0.08f;
                case LightBakePhase::BOUNCE: return quality == LightBakeQuality::FINAL ? 0.25f : 0.0f;
                case LightBakePhase::WRITE: return 0.05f;
                case LightBakePhase::INDIRECT: return quality == LightBakeQuality::FINAL ? 0.25f : 0.0f;
                case LightBakePhase::PROBES: return quality == LightBakeQuality::FINAL ? 0.05f : 0.0f;
                case LightBakePhase::REFLECTION_PROBES: return 0.1f;
            }
            return 0.0f;
        }

        // the phases in the order a bake runs them (docs/specs/baked-probes-and-indirect.md R30)
        constexpr LightBakePhase kLbePhaseOrder[LIGHT_BAKE_PHASE_COUNT] = {
            LightBakePhase::COLLECT, LightBakePhase::PACK, LightBakePhase::DIRECT, LightBakePhase::DEPTH_TILES, LightBakePhase::BOUNCE,
            LightBakePhase::INDIRECT, LightBakePhase::PROBES, LightBakePhase::WRITE, LightBakePhase::REFLECTION_PROBES};

        std::string lbeMegabytes(uint64_t bytes){
            char text[32];
            std::snprintf(text, sizeof(text), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
            return text;
        }

        // R30's old bounds of every contributor: the world box of its baked triangles
        std::unordered_map<Entity, AABB> lbeInputBounds(const LightBakeInput& input){
            std::unordered_map<Entity, AABB> out;
            for (const LightBakeContributor& contributor : input.contributors){
                if (contributor.positions.empty()) continue;
                AABB box;
                for (const Vector3& p : contributor.positions) box.merge(lightbake::transformPoint(contributor.worldTransform, p));
                out[contributor.entity] = box;
            }
            return out;
        }

    }

    const char* lightBakeRunModeName(LightBakeRunMode mode){
        switch (mode){
            case LightBakeRunMode::DIRTY: return "dirty";
            case LightBakeRunMode::FULL: return "full";
            case LightBakeRunMode::CLEAR: return "clear";
        }
        return "";
    }

    void LightBakeEditor::installRenderHooks(){
        // R55: the materials the renderer drew without baked lighting
        LightBakeFindings::setFallbacksProvider([](Scene& scene){
            std::vector<LightBakeVariantFallback> out;
            if (std::shared_ptr<RenderSystem> render = scene.findSystem<RenderSystem>()){
                for (const RenderSystem::BakedLightingFallback& fallback : render->getBakedLightingFallbacks())
                    out.push_back({fallback.entity, fallback.submesh, fallback.material});
            }
            return out;
        });
    }

    void LightBakeEditor::installBuildHook(){
        // R86: a light the editor does not hold BAKED as a build runs ships without baked data
        cook::setUnbakedLightsProvider([](const Scene& scene){ return LightBakeEditor::get().unbakedLights(scene); });
    }

    LightBakeEditor& LightBakeEditor::get(){
        static LightBakeEditor instance;
        return instance;
    }

    double LightBakeEditor::modelSeconds(uint64_t texels, size_t lights, size_t bounceLights, int samples, int bounceSamples, uint64_t triangles){
        // a texel reaches a few lights (R22 caps the overlap); rays of a typical 8-core machine
        const double traced = (double)texels * (double)std::min<size_t>(lights, 8) * (double)samples;
        const double gathered = (double)texels / 16.0 * (double)bounceLights * (double)bounceSamples;
        return 0.05 + (double)triangles * 2.0e-6 + traced / 2.0e7 + gathered / 1.0e7;
    }

    fs::path LightBakeEditor::bakeFileOf(Project* project, const SceneProject& sceneProject){
        if (sceneProject.scene){
            const AssetRef& ref = sceneProject.scene->getBakedLighting();
            if (!ref.path.empty()){
                const fs::path file = (project->getAssetsPath() / ref.path).lexically_normal();
                if (lbeInside(file, project->getAssetsPath())) return file;
            }
        }
        // the NavMesh bake's folder, assets/<scene dir>/<SceneName>/ (a scene inside the assets folder
        // keeps its own folder), named after the scene
        fs::path sceneDir;
        std::string sceneName = sceneProject.name;
        if (!sceneProject.filepath.empty()){
            fs::path scenePath = sceneProject.filepath;
            if (scenePath.is_absolute()){
                std::error_code ec;
                scenePath = fs::relative(scenePath, project->getProjectPath(), ec);
            }
            sceneDir = scenePath.parent_path();
            sceneName = scenePath.stem().string();
            const fs::path assetsRelative = project->getAssetsPath().lexically_normal().lexically_relative(project->getProjectPath().lexically_normal());
            if (!assetsRelative.empty() && lbeInside(project->getProjectPath() / sceneDir, project->getAssetsPath())){
                sceneDir = sceneDir.lexically_relative(assetsRelative);
                if (sceneDir == ".") sceneDir.clear();
            }
        }
        std::string safe;
        for (char c : sceneName) safe += (std::isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.') ? c : '_';
        if (safe.empty() || safe == "." || safe == "..") safe = "Scene";
        return (project->getAssetsPath() / sceneDir / safe / ("LightBake-" + safe + bakedlighting::FILE_EXTENSION)).lexically_normal();
    }

    LightBakeEditor::SceneState* LightBakeEditor::stateOf(Project* project, uint32_t sceneId){
        SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
        if (!sceneProject || !sceneProject->scene) return nullptr;
        SceneState& state = scenes[sceneId];
        if (state.scene != sceneProject->scene){
            // another scene under this id: nothing of the old one applies (a running bake lands as closed)
            std::shared_ptr<Run> run = std::move(state.run);
            state = SceneState();
            state.run = std::move(run);
            state.sceneId = sceneId;
            state.scene = sceneProject->scene;
        }
        state.project = project;
        return &state;
    }

    void LightBakeEditor::publish(SceneState& state){
        SceneProject* sceneProject = state.project ? state.project->getScene(state.sceneId) : nullptr;
        if (!sceneProject || sceneProject->scene != state.scene) return;
        Scene& scene = *sceneProject->scene;
        // the editor owns the data of a scene it has open: the runtime gets the editor's copy, once
        if (state.data){
            BakedLightingRuntime& runtime = scene.getBakedLightingRuntime();
            if (runtime.getSharedData() != state.data) runtime.setData(state.data);
        }else if (BakedLightingRuntime* runtime = scene.findBakedLightingRuntime()){
            if (runtime->hasData()) runtime->clear();
        }
    }

    void LightBakeEditor::setData(SceneState& state, std::shared_ptr<const BakedLightingData> data, const std::string& path){
        state.data = std::move(data);
        state.dataPath = path;
        state.dataRead = true;
        state.bakedBounds.clear();
        state.receiverAreas.clear();
        state.checked = false;
        state.findingsValid = false;
        publish(state);
    }

    void LightBakeEditor::readData(Project* project, SceneProject& sceneProject, SceneState& state){
        const AssetRef& ref = sceneProject.scene->getBakedLighting();
        if (state.dataRead && ref.path == state.dataPath) return;
        if (ref.path.empty()){
            setData(state, nullptr, "");
            return;
        }
        // the engine's own load of the scene got there first (Scene::load): that data is this file
        if (!state.dataRead){
            const BakedLightingRuntime* runtime = sceneProject.scene->findBakedLightingRuntime();
            if (runtime && runtime->hasData()){
                setData(state, runtime->getSharedData(), ref.path);
                return;
            }
        }
        auto data = std::make_shared<BakedLightingData>();
        std::string error;
        const fs::path file = (project->getAssetsPath() / ref.path).lexically_normal();
        if (!bakedlighting::loadFile(file.generic_string(), *data, error)){
            // R85: the scene draws as if it had no bake (logged once per reference)
            Out::error("Baked lighting of '%s': %s", sceneProject.name.c_str(), error.c_str());
            setData(state, nullptr, ref.path);
            return;
        }
        setData(state, std::move(data), ref.path);
    }

    void LightBakeEditor::refreshStaleness(SceneProject& sceneProject, SceneState& state){
        // world values a frame has not propagated yet (an edit made this tick, a headless editor)
        lightingtransform::updateWorldValues(*sceneProject.scene);
        state.staleness = computeLightBakeStaleness(*sceneProject.scene, state.data.get(), state.bakedBounds, state.project);
        // R13, R86: a stale light draws as a Realtime light here, as the build ships it
        if (BakedLightingRuntime* runtime = sceneProject.scene->findBakedLightingRuntime()){
            if (runtime->hasData()){
                for (const LightBakeLightStatus& light : state.staleness.lights) runtime->setLightStale(light.entity, light.state == LightBakeState::STALE);
            }
        }
        state.checkedAt = std::chrono::steady_clock::now();
        state.checked = true;
        state.findingsValid = false;
    }

    std::shared_ptr<const BakedLightingData> LightBakeEditor::bakedData(Project* project, uint32_t sceneId){
        SceneState* state = stateOf(project, sceneId);
        if (!state) return nullptr;
        readData(project, *project->getScene(sceneId), *state);
        return state->data;
    }

    const LightBakeStaleness* LightBakeEditor::staleness(Project* project, uint32_t sceneId, bool refresh){
        SceneState* state = stateOf(project, sceneId);
        if (!state) return nullptr;
        SceneProject& sceneProject = *project->getScene(sceneId);
        readData(project, sceneProject, *state);
        if (refresh || !state->checked || lbeSeconds(state->checkedAt) >= kLightBakeCheckSeconds) refreshStaleness(sceneProject, *state);
        return &state->staleness;
    }

    const std::vector<LightBakeFinding>* LightBakeEditor::findings(Project* project, uint32_t sceneId, bool refresh){
        const LightBakeStaleness* stale = staleness(project, sceneId, refresh);
        if (!stale) return nullptr;
        SceneState& state = scenes[sceneId];
        if (!refresh && state.findingsValid && lbeSeconds(state.findingsAt) < kLightBakeCheckSeconds) return &state.findings;
        SceneProject& sceneProject = *project->getScene(sceneId);
        if (state.data && state.receiverAreas.size() != state.data->receivers.size()){
            state.receiverAreas.clear();
            for (const BakedReceiver& receiver : state.data->receivers)
                state.receiverAreas.push_back(LightBakeCollector::submeshWorldArea(*sceneProject.scene, receiver.entity, receiver.submesh));
        }
        LightBakeFindingsInput input;
        input.scene = sceneProject.scene;
        input.project = project;
        input.playing = sceneProject.playState != ScenePlayState::STOPPED;
        input.data = state.data.get();
        input.staleness = stale;
        input.lastBake = state.last ? &state.last->findings : nullptr;
        input.fallbacks = LightBakeFindings::fallbacksOf(*sceneProject.scene);
        input.receiverAreas = state.receiverAreas;
        state.findings = LightBakeFindings::compute(input);
        state.findingsAt = std::chrono::steady_clock::now();
        state.findingsValid = true;
        return &state.findings;
    }

    std::set<Entity> LightBakeEditor::unbakedLights(const Scene& scene){
        for (auto& [id, state] : scenes){
            SceneProject* sceneProject = state.project && state.scene == &scene ? state.project->getScene(id) : nullptr;
            if (!sceneProject || sceneProject->scene != &scene) continue;
            readData(state.project, *sceneProject, state);
            refreshStaleness(*sceneProject, state);
            return state.staleness.unbaked();
        }
        // a scene the editor has not seen yet (a build loads the closed ones): its bake through the
        // engine's files, which read the project's assets in the editor
        const AssetRef& ref = scene.getBakedLighting();
        if (ref.path.empty()) return {};
        BakedLightingData data;
        std::string error;
        if (!bakedlighting::loadFile(ref.path, data, error)) return {};
        std::unordered_map<Entity, AABB> bounds;
        return computeLightBakeStaleness(scene, &data, bounds).unbaked();
    }

    bool LightBakeEditor::isRunning(uint32_t sceneId) const {
        const auto it = scenes.find(sceneId);
        return it != scenes.end() && it->second.run != nullptr;
    }

    bool LightBakeEditor::isBusy() const {
        for (const auto& [id, state] : scenes){
            (void)id;
            if (state.run) return true;
        }
        return false;
    }

    std::vector<uint32_t> LightBakeEditor::runningScenes() const {
        std::vector<uint32_t> out;
        for (const auto& [id, state] : scenes){
            if (state.run) out.push_back(id);
        }
        return out;
    }

    bool LightBakeEditor::progress(uint32_t sceneId, LightBakeProgress& out) const {
        const auto it = scenes.find(sceneId);
        if (it == scenes.end() || !it->second.run) return false;
        const Run& run = *it->second.run;
        const LightBakeQuality quality = run.outcome.quality;
        out.title = "Bake lighting of '" + run.sceneName + "'";
        // (waiting for its contributors: the start of the collect phase)
        out.phase = run.job ? (LightBakePhase)run.job->phase.load(std::memory_order_relaxed) : LightBakePhase::COLLECT;
        out.phaseFraction = run.job ? std::clamp(run.job->phaseFraction.load(std::memory_order_relaxed), 0.0f, 1.0f) : 0.0f;
        float total = 0.0f, done = 0.0f;
        int current = 0;
        for (int k = 0; k < LIGHT_BAKE_PHASE_COUNT; k++){
            if (kLbePhaseOrder[k] == out.phase) current = k;
        }
        for (int k = 0; k < LIGHT_BAKE_PHASE_COUNT; k++){
            const float weight = lbePhaseWeight(kLbePhaseOrder[k], quality);
            total += weight;
            if (k < current) done += weight;
            else if (k == current) done += weight * out.phaseFraction;
        }
        out.fraction = total > 0.0f ? std::clamp(done / total, 0.0f, 1.0f) : 0.0f;
        out.elapsed = lbeSeconds(run.started);
        out.estimate = run.outcome.estimate;
        out.remaining = mcp::jobRemainingSeconds(out.estimate.seconds, out.elapsed, out.fraction);
        return true;
    }

    const LightBakeOutcome* LightBakeEditor::lastResult(uint32_t sceneId) const {
        const auto it = scenes.find(sceneId);
        return it != scenes.end() ? it->second.last.get() : nullptr;
    }

    void LightBakeEditor::keep(SceneState& state, const std::string& sceneName, const LightBakeOutcome& outcome){
        if (outcome.ok){
            state.last = std::make_unique<LightBakeOutcome>(outcome);
        }else if (outcome.cancelled){
            Out::info("Baked lighting of '%s': the bake was cancelled; nothing changed", sceneName.c_str());
            // a cancel leaves a failure standing: it shows until a bake succeeds
            if (!state.last || state.last->ok || state.last->cancelled) state.last = std::make_unique<LightBakeOutcome>(outcome);
        }else{
            Out::error("Baked lighting of '%s': %s", sceneName.c_str(), outcome.error.c_str());
            state.last = std::make_unique<LightBakeOutcome>(outcome);
        }
        state.findingsValid = false;
    }

    bool LightBakeEditor::start(Project* project, uint32_t sceneId, StartOptions options, LightBakeOutcome* refused, mcp::JobEstimate* estimate){
        LightBakeOutcome outcome;
        outcome.mode = options.mode;
        outcome.quality = options.quality;
        SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
        SceneState* state = stateOf(project, sceneId);
        auto refuse = [&](const std::string& code, const std::string& error){
            outcome.errorCode = code;
            outcome.error = error;
            if (state) keep(*state, sceneProject->name, outcome);
            else Out::error("Bake lighting: %s", error.c_str());
            if (refused) *refused = outcome;
            return false;
        };
        if (!state) return refuse("no_scene", "no scene " + std::to_string(sceneId) + " is open");
        Scene& scene = *sceneProject->scene;
        if (sceneProject->playState != ScenePlayState::STOPPED)
            return refuse("playing", "scene '" + sceneProject->name + "' is in Play mode: stop Play mode, then bake (a bake runs only in edit mode)");
        if (options.mode == LightBakeRunMode::CLEAR){
            // a running bake would bring the data back: it stops and lands as cancelled
            cancel(sceneId);
            if (!clear(project, *sceneProject, *state, outcome)){
                if (refused) *refused = outcome;
                return false;
            }
            if (options.onDone) options.onDone(outcome);
            return true;
        }
        // a second request for a running bake waits for it
        if (state->run){
            if (options.onDone) state->run->callbacks.push_back(std::move(options.onDone));
            if (estimate) *estimate = state->run->outcome.estimate;
            return true;
        }

        // R18: a snapshot only of contributors that finished loading (a mesh asset read, a model
        // loaded and cooked, a primitive's lightmap set built): until then the bake waits in update()
        const std::vector<std::pair<Entity, std::string>> loading = LightBakeCollector::loadingContributors(scene, project);
        if (!loading.empty()){
            auto run = std::make_shared<Run>();
            run->waiting = true;
            run->options = options;
            run->options.onDone = nullptr;
            run->outcome = outcome;
            run->sceneName = sceneProject->name;
            run->scene = sceneProject->scene;
            run->started = std::chrono::steady_clock::now();
            if (options.onDone) run->callbacks.push_back(std::move(options.onDone));
            state->run = std::move(run);
            Backend::getApp().requestFrame();
            return true;
        }
        std::vector<DoneFn> callbacks;
        if (options.onDone) callbacks.push_back(std::move(options.onDone));
        return begin(project, sceneProject, state, options, std::move(callbacks), false, refused, estimate);
    }

    bool LightBakeEditor::begin(Project* project, SceneProject* sceneProject, SceneState* state, const StartOptions& options,
                                std::vector<DoneFn> callbacks, bool deferred, LightBakeOutcome* refused, mcp::JobEstimate* estimate){
        LightBakeOutcome outcome;
        outcome.mode = options.mode;
        outcome.quality = options.quality;
        Scene& scene = *sceneProject->scene;
        auto refuse = [&](const std::string& code, const std::string& error){
            outcome.errorCode = code;
            outcome.error = error;
            keep(*state, sceneProject->name, outcome);
            if (refused) *refused = outcome;
            // a start that waited for its contributors already said yes: its callers hear the refusal
            if (deferred){
                for (DoneFn& callback : callbacks) callback(outcome);
            }
            return false;
        };
        lightingtransform::updateWorldValues(scene);
        readData(project, *sceneProject, *state);
        const std::vector<Entity> lights = LightBakeCollector::bakedLights(scene);
        // (Baked Reflection Probes capture without contributors: they see the sky)
        if (LightBakeCollector::contributors(scene).empty() && LightBakeCollector::bakedReflectionProbes(scene).empty()){
            return refuse("no_contributors",
                          "no_contributors: no mesh has Contribute Baked Lighting on, so there is nothing to bake. Turn it on for the "
                          "static meshes (Mesh > Lighting > Contribute Baked Lighting; set_properties {entity, values: {\"Mesh\": "
                          "{\"contributeBakedLighting\": true}}}), then bake again");
        }
        auto lightArray = scene.getComponentArray<LightComponent>();
        for (Entity entity : lights){
            const LightComponent* light = lightArray->findComponent(entity);
            if (light->range > 0.0f && std::isfinite(light->range)) continue;
            const std::string name = scene.getEntityName(entity);
            return refuse("invalid_input", "invalid_input: Mixed light '" + name + "' has no range, and a Mixed light needs one: set its Range "
                          "(Light > Range; set_properties {entity: " + std::to_string(entity) + ", values: {\"Light\": {\"range\": 10}}})");
        }

        // R25: dirty keeps the atlas only when lights alone changed since the bake
        refreshStaleness(*sceneProject, *state);
        const LightBakeStaleness& stale = state->staleness;
        bool dirty = false;
        if (options.reflectionProbesOnly && state->data){
            outcome.reason = "the reflection probes alone";
            dirty = true;
        }else if (options.mode == LightBakeRunMode::FULL){
            outcome.reason = "a full bake was asked for";
        }else if (!state->data){
            outcome.reason = "the scene has no bake yet";
        }else if (stale.settingsChanged){
            outcome.reason = "the bake settings changed";
        }else if (!stale.contributors.empty()){
            const LightBakeContributorChange& first = stale.contributors.front();
            const std::string name = scene.isEntityCreated(first.entity) ? scene.getEntityName(first.entity) : std::string();
            outcome.reason = std::string("a contributor changed: '") + (name.empty() ? "Entity " + std::to_string(first.entity) : name) + "' (" +
                             lightStaleReasonNames(first.reasons).front() + ")";
            if (stale.contributors.size() > 1) outcome.reason += " and " + std::to_string(stale.contributors.size() - 1) + " more";
        }else{
            dirty = true;
        }

        LightBakeCollector::Options collectOptions;
        collectOptions.quality = options.quality;
        collectOptions.bakedAt = (int64_t)std::time(nullptr);
        collectOptions.project = project;
        std::shared_ptr<LightBakeInput> input = LightBakeCollector::collect(scene, collectOptions);
        // docs/specs/baked-probes-and-indirect.md R31, R32: what a dirty bake may keep of the indirect
        // light, the probes and the reflection captures
        input->captureReflectionProbes = options.reflectionProbes;
        input->keepIndirect = stale.indirectReasons == 0;
        input->freshReflectionProbes = stale.freshReflectionProbes();
        if (dirty){
            input->previous = state->data;
            input->staleLights = stale.retrace();
            input->reflectionProbesOnly = options.reflectionProbesOnly;
        }

        // R20: the receivers' squares, packed before any work (a dirty bake keeps the baked layout)
        std::vector<lightbake::Receiver> receivers;
        std::vector<LightBakeUvFinding> uvProblems;
        lightbake::collectReceivers(*input, receivers, uvProblems);
        if (!dirty){
            int pageSize = 0, pageCount = 0;
            if (!lightbake::packReceivers(receivers, input->settings.maxAtlasSize, pageSize, pageCount)){
                outcome.findings.atlasFull = true;
                outcome.findings.suggestedTexelsPerMeter = lightbake::largestFittingDensity(*input, receivers);
                outcome.findings.uvProblems = uvProblems;
                std::string message = "atlas_full: the receivers do not fit in " + std::to_string(bakedlighting::MAX_PAGES) + " pages of " +
                                      std::to_string(input->settings.maxAtlasSize) + " texels; ";
                if (outcome.findings.suggestedTexelsPerMeter > 0.0f){
                    char density[32];
                    std::snprintf(density, sizeof(density), "%.1f", outcome.findings.suggestedTexelsPerMeter);
                    message += std::string("set Texels Per Meter to ") + density + " or less (bake_lighting {settings: {\"texels_per_meter\": " +
                               density + "}}), or raise Max Atlas Size";
                }else{
                    message += "raise Max Atlas Size (bake_lighting {settings: {\"max_atlas_size\": 4096}}) or lower Scale In Lightmap on the largest meshes";
                }
                return refuse("atlas_full", message);
            }
        }

        // S99 R13: the estimate at submit
        uint64_t texels = 0, triangles = 0;
        for (const lightbake::Receiver& receiver : receivers) texels += (uint64_t)receiver.size * (uint64_t)receiver.size;
        for (const LightBakeContributor& contributor : input->contributors){
            for (const LightBakeSubmesh& submesh : contributor.submeshes) triangles += submesh.indices.size() / 3;
        }
        size_t bounceLights = 0;
        for (const LightBakeLight& light : input->lights) bounceLights += light.bakeBounce ? 1 : 0;
        const bool finalQuality = options.quality == LightBakeQuality::FINAL;
        const size_t traced = dirty ? input->staleLights.size() : input->lights.size();
        auto run = std::make_shared<Run>();
        run->modelSeconds = modelSeconds(texels, traced, finalQuality && input->settings.bounceChannels > 0 ? std::min(bounceLights, traced) : 0,
                                         finalQuality ? bakedlighting::FINAL_SAMPLES : bakedlighting::PREVIEW_SAMPLES, input->settings.bounceSamples,
                                         triangles);
        // docs/specs/baked-probes-and-indirect.md R30: the paths of the indirect light, the probes and
        // the captures (a typical machine traces about 4 million rays a second a core)
        {
            double extra = 0.0;
            const bool indirect = finalQuality && input->settings.indirect && !(dirty && input->keepIndirect);
            const double paths = (double)input->settings.skySamples * (double)(1 + input->settings.indirectBounces);
            if (indirect){
                const double points = (double)texels / std::max(1.0, std::pow((double)input->settings.texelsPerMeter / (double)input->settings.indirectResolution, 2.0));
                extra += points * paths / 4.0e6;
            }
            if (finalQuality && input->settings.lightProbes != LightProbeBakeMode::OFF && !(dirty && input->keepIndirect))
                extra += (double)input->settings.maxProbes * 0.25 * paths * 2.0 / 4.0e6;
            for (const LightBakeReflectionProbe& probe : input->reflectionProbes)
                extra += 6.0 * (double)probe.resolution * (double)probe.resolution * (1.0 + (double)input->captureLights.size()) *
                         (double)input->settings.reflectionBounces / 4.0e6;
            run->modelSeconds += extra / (double)std::max(1u, std::thread::hardware_concurrency());
        }
        run->historyKind = std::string("bake_lighting:") + (options.reflectionProbesOnly ? "reflection" : dirty ? "dirty" : finalQuality ? "final" : "preview");
        outcome.estimate = mcp::JobHistory::load(mcp::JobHistory::fileFor(project->getProjectPath())).estimate(run->historyKind, run->modelSeconds, 0);
        outcome.ran = options.reflectionProbesOnly && dirty ? "reflection_probes" : (dirty ? "dirty" : "full");
        if (estimate) *estimate = outcome.estimate;

        run->inputBounds = lbeInputBounds(*input);
        run->job = std::make_shared<LightBakeJob>();
        run->job->input = std::move(input);
        run->outcome = outcome;
        run->sceneName = sceneProject->name;
        run->scene = sceneProject->scene;
        run->started = std::chrono::steady_clock::now();
        run->callbacks = std::move(callbacks);

        jobs::SubmitOptions submitOptions;
        submitOptions.lane = jobs::Lane::Background;
        submitOptions.gate = jobs::GateClass::Heavy;
        submitOptions.name = "bake-lighting";
        run->task = jobs::submit([job = run->job](){
            LightBakeJob* r = job.get();
            LightBakeOptions bakeOptions;
            bakeOptions.cancel = &r->cancel;
            bakeOptions.progress = [r](LightBakePhase phase, float fraction){
                r->phase.store((int)phase, std::memory_order_relaxed);
                r->phaseFraction.store(fraction, std::memory_order_relaxed);
            };
            r->result = LightBaker::bake(*r->input, bakeOptions);
        }, submitOptions);
        state->run = std::move(run);
        Backend::getApp().requestFrame();
        return true;
    }

    bool LightBakeEditor::cancel(uint32_t sceneId){
        const auto it = scenes.find(sceneId);
        if (it == scenes.end() || !it->second.run) return false;
        it->second.run->cancelRequested = true;
        if (it->second.run->job) it->second.run->job->cancel.store(true, std::memory_order_relaxed);
        return true;
    }

    bool LightBakeEditor::clear(Project* project, SceneProject& sceneProject, SceneState& state, LightBakeOutcome& outcome){
        outcome.ran = "clear";
        outcome.reason = "clear was asked for";
        Scene& scene = *sceneProject.scene;
        const AssetRef ref = scene.getBakedLighting();
        if (!ref.path.empty()){
            const fs::path file = (project->getAssetsPath() / ref.path).lexically_normal();
            std::error_code ec;
            if (lbeInside(file, project->getAssetsPath()) && fs::is_regular_file(file, ec)){
                if (!fs::remove(file, ec) || ec){
                    outcome.errorCode = "save_failed";
                    outcome.error = "the .lightbake '" + ref.path + "' could not be removed: " + ec.message() + "; nothing changed";
                    keep(state, sceneProject.name, outcome);
                    return false;
                }
                fs::path meta = file;
                meta += ".meta";
                fs::remove(meta, ec);
                project->onAssetFilesChanged(project->getAssetDatabase().removeAssets(file));
            }
        }
        if (ref.isSet()){
            scene.setBakedLighting(AssetRef());
            sceneProject.isModified = true;
        }
        setData(state, nullptr, "");
        refreshStaleness(sceneProject, state);
        // nothing baked any more: no last bake to show
        state.last.reset();
        outcome.ok = true;
        return true;
    }

    fs::path LightBakeEditor::reflectionFileOf(Project* project, const SceneProject& sceneProject, Entity probe){
        // beside the .lightbake: assets/<scene dir>/<SceneName>/ReflectionProbe-<entity>.png
        return bakeFileOf(project, sceneProject).parent_path() / ("ReflectionProbe-" + std::to_string(probe) + ".png");
    }

    std::vector<uint8_t> LightBakeEditor::reflectionCross(const LightBakeReflectionCapture& capture, int& width, int& height){
        // TextureData::splitCubeMapCross's horizontal cross: +X at (2, 1), -X (0, 1), +Y (1, 0), -Y (1, 2),
        // +Z (1, 1), -Z (3, 1), each face's rows as they are
        const int size = capture.resolution;
        width = 4 * size;
        height = 3 * size;
        std::vector<uint8_t> pixels((size_t)width * (size_t)height * 4, 0);
        const int tiles[6][2] = {{2, 1}, {0, 1}, {1, 0}, {1, 2}, {1, 1}, {3, 1}};
        for (int f = 0; f < 6; f++){
            if (capture.faces[f].size() != (size_t)size * (size_t)size * 4) continue;
            for (int y = 0; y < size; y++){
                std::memcpy(&pixels[((size_t)(tiles[f][1] * size + y) * (size_t)width + (size_t)(tiles[f][0] * size)) * 4],
                            &capture.faces[f][(size_t)y * (size_t)size * 4], (size_t)size * 4);
            }
        }
        return pixels;
    }

    namespace {

        void lbeRemoveTemporaries(std::vector<fs::path>& temporaries){
            for (const fs::path& temporary : temporaries){
                std::error_code ec;
                if (!temporary.empty()) fs::remove(temporary, ec);
            }
            temporaries.clear();
        }

    }

    bool LightBakeEditor::stageReflectionCaptures(Project* project, SceneProject& sceneProject, LightBakeResult& result, LightBakeOutcome& outcome,
                                                  std::vector<fs::path>& temporaries, std::string& error){
        temporaries.clear();
        for (const LightBakeReflectionCapture& capture : result.reflectionCaptures){
            const fs::path file = reflectionFileOf(project, sceneProject, capture.entity);
            if (!lbeInside(file, project->getAssetsPath())){
                error = "'" + file.generic_string() + "' is outside the assets folder";
                lbeRemoveTemporaries(temporaries);
                return false;
            }
            int width = 0, height = 0;
            const std::vector<uint8_t> pixels = reflectionCross(capture, width, height);
            // a hidden sibling (the asset database and the watchers skip it): the previous texture
            // stays until the .lightbake is written (R26: a failed bake leaves every file as it was)
            const fs::path temporary = io::makeTemporarySiblingPath(file);
            if (!writePng(temporary, width, height, 4, pixels.data(), width * 4)){
                error = "cannot write '" + file.generic_string() + "'";
                lbeRemoveTemporaries(temporaries);
                return false;
            }
            temporaries.push_back(temporary);
            const std::string assetPath = file.lexically_normal().lexically_relative(project->getAssetsPath().lexically_normal()).generic_string();
            for (BakedReflectionProbe& entry : result.data.reflectionProbes){
                if (entry.entity == capture.entity) entry.texture = assetPath;
            }
            std::error_code ec;
            const uintmax_t bytes = fs::file_size(temporary, ec);
            outcome.reflectionFiles.push_back({capture.entity, capture.resolution, assetPath, ec ? 0 : (uint64_t)bytes});
        }
        return true;
    }

    bool LightBakeEditor::publishReflectionCaptures(Project* project, SceneProject& sceneProject, const LightBakeResult& result,
                                                    std::vector<fs::path>& temporaries, std::string& error){
        AssetDatabase& database = project->getAssetDatabase();
        for (size_t i = 0; i < result.reflectionCaptures.size() && i < temporaries.size(); i++){
            const LightBakeReflectionCapture& capture = result.reflectionCaptures[i];
            const fs::path file = reflectionFileOf(project, sceneProject, capture.entity);
            const io::WriteResult moved = io::publishFile(temporaries[i], file);
            // (publishFile removes the temporary when it fails)
            temporaries[i].clear();
            if (!moved.ok()){
                error = "cannot write '" + file.generic_string() + "': " + io::describeWriteError(moved);
                lbeRemoveTemporaries(temporaries);
                return false;
            }
            // imported first: its meta gets the GUID the import settings are written beside
            if (database.getAssetGuid(file).isNull()) project->onAssetFilesChanged(database.importAssets(file));
            // its import settings: a cube prefiltered by the cook, its size, half of it off desktop.
            // Settings a user changed since stay (only the shape and the convolution are required)
            const fs::path relative = project->normalizeToProjectRelative(file);
            TextureImportSettings settings;
            const bool had = TextureImportSettings::load(file.string(), settings);
            bool write = !had;
            if (!had){
                // (the importer's Max Size starts at 32; a smaller capture stays its own size)
                settings.maxSize = std::max(32, capture.resolution);
                for (TextureFamily family : {TextureFamily::Mobile, TextureFamily::AndroidEtc2, TextureFamily::Web}){
                    TexturePlatformSettings& platform = settings.platforms[(size_t)family];
                    platform.override = true;
                    platform.maxSize = std::max(32, capture.resolution / 2);
                }
            }
            if (settings.shape != TextureShape::Cube || settings.convolution != TextureConvolution::Specular){
                settings.shape = TextureShape::Cube;
                settings.convolution = TextureConvolution::Specular;
                write = true;
            }
            if (write){
                SetAssetMetaCmd meta(project, relative, TextureImportSettings::metaKey, settings.serialize());
                if (!meta.execute()){
                    error = "cannot write the import settings of '" + file.generic_string() + "'";
                    lbeRemoveTemporaries(temporaries);
                    return false;
                }
            }
        }
        lbeRemoveTemporaries(temporaries);
        return true;
    }

    void LightBakeEditor::removeOrphanedReflectionCaptures(Project* project, SceneProject& sceneProject, const BakedLightingData& data){
        const fs::path folder = bakeFileOf(project, sceneProject).parent_path();
        std::error_code ec;
        if (!lbeInside(folder, project->getAssetsPath()) || !fs::is_directory(folder, ec)) return;
        std::set<Entity> baked;
        for (const BakedReflectionProbe& probe : data.reflectionProbes) baked.insert(probe.entity);
        // a texture a probe still names stays (a probe switched from Baked keeps showing it)
        std::set<std::string> referenced;
        auto probes = sceneProject.scene->getComponentArray<ReflectionProbeComponent>();
        for (size_t i = 0; i < probes->size(); i++){
            const ReflectionProbeComponent& probe = probes->getComponentFromIndex(i);
            if (!probe.bakedTexture.empty()) referenced.insert(probe.bakedTexture.getPath(0));
        }
        const std::string prefix = "ReflectionProbe-", suffix = ".png";
        std::vector<fs::path> orphans;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)){
            const fs::directory_entry& entry = *it;
            const std::string name = entry.path().filename().string();
            if (name.size() <= prefix.size() + suffix.size() || name.compare(0, prefix.size(), prefix) != 0 ||
                    name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0){
                continue;
            }
            const std::string digits = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
            if (digits.size() > 10 || !std::all_of(digits.begin(), digits.end(), [](char c){ return std::isdigit((unsigned char)c) != 0; })) continue;
            const Entity entity = (Entity)std::stoull(digits);
            const fs::path file = entry.path();
            std::error_code typeError;
            if (baked.count(entity) || !entry.is_regular_file(typeError)) continue;
            const std::string assetPath = file.lexically_normal().lexically_relative(project->getAssetsPath().lexically_normal()).generic_string();
            if (!referenced.count(assetPath)) orphans.push_back(file);
        }
        for (const fs::path& file : orphans){
            ec.clear();
            if (!fs::remove(file, ec) || ec) continue;
            fs::path meta = file;
            meta += ".meta";
            fs::remove(meta, ec);
            project->onAssetFilesChanged(project->getAssetDatabase().removeAssets(file));
        }
    }

    void LightBakeEditor::land(Project* project, SceneState& state){
        std::shared_ptr<Run> run = std::move(state.run);
        LightBakeOutcome outcome = run->outcome;
        LightBakeResult& result = run->job->result;
        outcome.report = result.report;
        outcome.findings = result.findings;
        // a dirty attempt: the baker says whether it kept the layout, or why it ran in full
        if (outcome.ran == "dirty" && !result.report.reason.empty()) outcome.reason = result.report.reason;
        if (result.ok() && outcome.ran != "reflection_probes") outcome.ran = result.report.ranDirty ? "dirty" : "full";
        SceneProject* sceneProject = project->getScene(state.sceneId);
        const bool open = sceneProject && sceneProject->scene == run->scene && state.scene == run->scene;

        if (run->cancelRequested || result.error == LightBakeError::CANCELLED){
            outcome.cancelled = true;
            outcome.errorCode = "cancelled";
            outcome.error = "the bake was cancelled; nothing changed";
        }else if (!result.ok()){
            outcome.errorCode = result.error == LightBakeError::ATLAS_FULL ? "atlas_full"
                              : result.error == LightBakeError::INVALID_INPUT ? "invalid_input"
                              : result.error == LightBakeError::PROBES_OVER_MAX ? "probes_over_max" : "bake_failed";
            outcome.error = result.message;
        }else if (!open){
            outcome.errorCode = "scene_closed";
            outcome.error = "the scene closed during the bake: nothing was written";
        }else if (sceneProject->playState != ScenePlayState::STOPPED){
            outcome.errorCode = "playing";
            outcome.error = "the scene entered Play mode during the bake: nothing was written; bake again in edit mode";
        }else{
            // docs/specs/baked-probes-and-indirect.md R26: each capture as a cube texture, beside its
            // file until the .lightbake that names it is written
            std::string error;
            std::vector<fs::path> temporaries;
            if (!stageReflectionCaptures(project, *sceneProject, result, outcome, temporaries, error)){
                outcome.errorCode = "save_failed";
                outcome.error = "the lighting was baked but a reflection probe's texture was not saved: " + error +
                                "; the scene keeps its previous bake";
                outcome.seconds = lbeSeconds(run->started);
                keep(state, run->sceneName, outcome);
                for (DoneFn& callback : run->callbacks) callback(outcome);
                return;
            }
            result.data.bakeSeconds = lbeSeconds(run->started);
            // R29: write, import for the GUID, point the scene at it
            const fs::path file = bakeFileOf(project, *sceneProject);
            AssetRef ref;
            if (!lbeInside(file, project->getAssetsPath())){
                error = "'" + file.generic_string() + "' is outside the assets folder";
            }else if (cook::writeLightBake(file, result.data, error)){
                AssetDatabase& database = project->getAssetDatabase();
                Guid guid = database.getAssetGuid(file);
                if (guid.isNull()){
                    project->onAssetFilesChanged(database.importAssets(file));
                    guid = database.getAssetGuid(file);
                }
                ref.set(file.lexically_normal().lexically_relative(project->getAssetsPath().lexically_normal()).generic_string(), guid);
                error.clear();
            }
            if (ref.path.empty()){
                lbeRemoveTemporaries(temporaries);
                outcome.errorCode = "save_failed";
                outcome.error = "the lighting was baked but not saved: " + error + "; the scene keeps its previous bake";
            }else{
                // the .lightbake names them now, so the bake lands either way: a texture that cannot
                // take its place keeps its previous file (or none) until a bake again
                std::string captureError;
                if (!publishReflectionCaptures(project, *sceneProject, result, temporaries, captureError))
                    Out::error("Baked lighting of '%s': a reflection probe's texture was not saved: %s; bake again", run->sceneName.c_str(),
                               captureError.c_str());
                Scene& scene = *sceneProject->scene;
                if (scene.getBakedLighting() != ref){
                    scene.setBakedLighting(ref);
                    sceneProject->isModified = true;
                }
                std::error_code ec;
                const uintmax_t size = fs::file_size(file, ec);
                outcome.diskBytes = ec ? 0 : (uint64_t)size;
                const uint64_t memory = lightBakeMemoryBytes(result.data);
                outcome.memory = LightBakeMemory{memory, memory, memory};
                outcome.file = ref.path;
                outcome.ok = true;
                // R26: the probes take their cubes (not an undo step, as the .lightbake reference)
                for (const BakedReflectionProbe& baked : result.data.reflectionProbes){
                    ReflectionProbeComponent* probe = scene.findComponent<ReflectionProbeComponent>(baked.entity);
                    if (!probe || baked.texture.empty()) continue;
                    const Guid guid = project->getAssetDatabase().getAssetGuid(project->getAssetsPath() / FileUtils::pathFromUtf8(baked.texture));
                    if (probe->bakedTexture.getPath(0) == baked.texture && probe->bakedTexture.getPathGuid(0) == guid){
                        // the same file with new pixels: its maps are made again
                        probe->bakedTexture.invalidateRender();
                    }else{
                        Texture texture;
                        texture.setCubeMap(baked.texture);
                        texture.setPathGuid(0, guid);
                        probe->bakedTexture = texture;
                        sceneProject->isModified = true;
                    }
                    probe->needUpdate = true;
                    probe->captureRevision++;
                }
                // a full bake lists every Baked probe: a capture it does not name belongs to none
                if (outcome.ran == "full") removeOrphanedReflectionCaptures(project, *sceneProject, result.data);
                setData(state, std::make_shared<const BakedLightingData>(std::move(result.data)), ref.path);
                state.bakedBounds = std::move(run->inputBounds);
                refreshStaleness(*sceneProject, state);
                sceneProject->needUpdateRender = true;
            }
        }
        outcome.seconds = lbeSeconds(run->started);
        if (outcome.ok){
            mcp::JobHistory::record(mcp::JobHistory::fileFor(project->getProjectPath()), run->historyKind, outcome.seconds, run->modelSeconds);
            // R72: one line on success
            Out::info("Baked lighting of '%s' (%s, %s): %u lights, %llu texels, %s in memory, %.1f s", run->sceneName.c_str(),
                      outcome.ran.c_str(), outcome.quality == LightBakeQuality::PREVIEW ? "preview" : "final", outcome.report.lightsBaked,
                      (unsigned long long)outcome.report.texels, lbeMegabytes(outcome.memory.desktop).c_str(), outcome.seconds);
        }
        if (open) keep(state, run->sceneName, outcome);
        else if (!outcome.cancelled) Out::error("Baked lighting of '%s': %s", run->sceneName.c_str(), outcome.error.c_str());
        for (DoneFn& callback : run->callbacks) callback(outcome);
    }

    void LightBakeEditor::update(Project* project){
        if (!project) return;
        if (!buildHookInstalled){
            installBuildHook();
            installRenderHooks();
            buildHookInstalled = true;
        }
        for (auto it = scenes.begin(); it != scenes.end();){
            SceneState& state = it->second;
            if (state.run && state.run->waiting) pollWaiting(project, state);
            if (state.run && !state.run->waiting && state.run->task.isReady()) land(project, state);
            SceneProject* sceneProject = project->getScene(it->first);
            const bool open = sceneProject && sceneProject->scene && sceneProject->scene == state.scene;
            if (!open){
                // a closed scene's bake stops; it lands (as closed) once its job ends
                if (!state.run){
                    it = scenes.erase(it);
                    continue;
                }
                cancel(it->first);
            }
            ++it;
        }
        // R30: at most once a second. A scene without the feature costs a scan of its lights
        if (!scanned || lbeSeconds(scannedAt) >= kLightBakeCheckSeconds){
            scanned = true;
            scannedAt = std::chrono::steady_clock::now();
            for (SceneProject& sceneProject : project->getScenes()){
                if (!sceneProject.scene || sceneProject.playState != ScenePlayState::STOPPED) continue;
                const bool known = scenes.count(sceneProject.id) > 0;
                const Scene& scene = *sceneProject.scene;
                const bool wanted = !scene.getBakedLighting().empty() || !LightBakeCollector::bakedLights(scene).empty() || scene.getBakeIndirect() ||
                                    scene.getBakeLightProbes() != 0 || !LightBakeCollector::bakedReflectionProbes(scene).empty();
                if (!known && !wanted) continue;
                SceneState* state = stateOf(project, sceneProject.id);
                readData(project, sceneProject, *state);
                if (!state->checked || lbeSeconds(state->checkedAt) >= kLightBakeCheckSeconds) refreshStaleness(sceneProject, *state);
            }
        }
        if (isBusy()) Backend::getApp().requestFrame();
    }

    void LightBakeEditor::pollWaiting(Project* project, SceneState& state){
        std::shared_ptr<Run> run = state.run;
        SceneProject* sceneProject = project->getScene(state.sceneId);
        const bool open = sceneProject && sceneProject->scene == run->scene && state.scene == run->scene;
        LightBakeOutcome outcome = run->outcome;
        if (open && !run->cancelRequested && sceneProject->playState == ScenePlayState::STOPPED){
            const std::vector<std::pair<Entity, std::string>> loading = LightBakeCollector::loadingContributors(*sceneProject->scene, project);
            if (loading.empty()){
                state.run.reset();
                std::vector<DoneFn> callbacks = std::move(run->callbacks);
                begin(project, sceneProject, &state, run->options, std::move(callbacks), true, nullptr, nullptr);
                if (state.run) state.run->started = run->started;
                return;
            }
            if (lbeSeconds(run->started) < run->options.readyTimeoutSeconds) return;
            outcome.errorCode = "not_ready";
            outcome.error = "the contributors did not finish loading in " + std::to_string((int)run->options.readyTimeoutSeconds) +
                            " s, so nothing was baked:";
            for (size_t i = 0; i < loading.size() && i < 8; i++){
                const Entity entity = loading[i].first;
                const std::string name = sceneProject->scene->isEntityCreated(entity) ? sceneProject->scene->getEntityName(entity) : std::string();
                outcome.error += std::string(i ? "," : "") + " '" + (name.empty() ? "Entity " + std::to_string(entity) : name) + "' (" + loading[i].second + ")";
            }
            if (loading.size() > 8) outcome.error += " and " + std::to_string(loading.size() - 8) + " more";
        }else if (run->cancelRequested){
            outcome.cancelled = true;
            outcome.errorCode = "cancelled";
            outcome.error = "the bake was cancelled; nothing changed";
        }else if (!open){
            outcome.errorCode = "scene_closed";
            outcome.error = "the scene closed before the bake began: nothing was written";
        }else{
            outcome.errorCode = "playing";
            outcome.error = "the scene entered Play mode before the bake began: bake again in edit mode";
        }
        state.run.reset();
        outcome.seconds = lbeSeconds(run->started);
        if (open) keep(state, run->sceneName, outcome);
        else Out::error("Baked lighting of '%s': %s", run->sceneName.c_str(), outcome.error.c_str());
        for (DoneFn& callback : run->callbacks) callback(outcome);
    }

    void LightBakeEditor::wait(Project* project, uint32_t sceneId){
        const auto it = scenes.find(sceneId);
        // (a start still waiting for its contributors needs the editor's frames: update() begins it)
        if (it == scenes.end() || !it->second.run || it->second.run->waiting) return;
        it->second.run->task.wait();
        update(project);
    }

}
