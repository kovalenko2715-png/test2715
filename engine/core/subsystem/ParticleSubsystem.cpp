// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ParticleSubsystem.h"
#include "particles/PixelParticles.h"

#include "Engine.h"
#include "pixelart/HitStop.h"
#include "Log.h"
#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/MeshComponent.h"
#include "component/SplineComponent.h"
#include "component/TerrainComponent.h"
#include "component/Transform.h"
#include "jobs/JobSystem.h"
#include "math/Ray.h"
#include "particles/AnalyticParticles.h"
#include "particles/ParticleEffectCodec.h"
#include "particles/ParticleEffectLibrary.h"
#include "particles/ParticleMeshes.h"
#include "particles/ParticleModules.h"
#include "manager/ObjectManager.h"
#include "registry/PhysicsLayers.h"
#include "script/ScriptBase.h"
#include "script/ScriptMessages.h"
#include "object/sound/Audio.h"
#include "render/CpuSkin.h"
#include "render/SystemRender.h"
#include "object/TerrainEdit.h"
#include "subsystem/AudioSystem.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"
#ifdef JASPERENGINE_PHYSICS_3D
#include "object/physics/Rigidbody.h"
#endif
#ifdef JASPERENGINE_PHYSICS_2D
#include "object/physics/Rigidbody2D.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

using namespace jasperengine;

namespace {

    constexpr float kTwoPi = 6.28318530718f;

    // an immediate simulation (seek, step, the editor's preview) sees the Transform as it was set,
    // not as the last frame left it: a moved GameObject (or parent) has its matrices worked out
    // now, as the frame's transform pass will; true when they changed
    bool refreshTransform(Scene* scene, Entity entity){
        Transform* transform = scene->findComponent<Transform>(entity);
        if (!transform)
            return false;
        const bool parentChanged = transform->parent != NULL_ENTITY && refreshTransform(scene, transform->parent);
        if (!transform->needUpdate && !parentChanged)
            return false;
        scene->getSystem<RenderSystem>()->updateTransform(*transform, entity);
        return true;
    }

    void copyMatrix(const Matrix4& m, float out[16]){
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 4; r++) out[c * 4 + r] = m[c][r];
    }

    Vector3 point(const float p[3]){ return Vector3(p[0], p[1], p[2]); }

    // a 3x4 (the kernels' column-major affine) as a Matrix4, and back
    Matrix4 matrixOf34(const float m[12]){
        Matrix4 out;
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 3; r++) out[c][r] = m[c * 3 + r];
        return out;
    }

    void to34(const Matrix4& m, float out[12]){
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 3; r++) out[c * 3 + r] = m[c][r];
    }

    // the Skinned Mesh Renderer shape's target (R13): a Mesh with a skinned submesh and a palette
    // (by its bone attributes, as cpuskin reads them: hasSkinning is set only when the mesh is
    // drawn, and a preview's scene that never draws is skinned all the same)
    bool particleSkinTarget(const MeshComponent* mesh){
        if (!mesh || mesh->bonesMatrix.stored() == 0)
            return false;
        MeshComponent& m = const_cast<MeshComponent&>(*mesh);
        bool bones = m.buffer.getAttribute(AttributeType::BONEIDS) != nullptr;
        for (unsigned int b = 0; b < m.numExternalBuffers && !bones; b++)
            bones = m.eBuffers[b].getAttribute(AttributeType::BONEIDS) != nullptr;
        for (unsigned int i = 0; i < mesh->numSubmeshes; i++){
            if (mesh->submeshes[i].hasSkinning || mesh->submeshes[i].attributes.count(AttributeType::BONEIDS) > 0 || bones)
                return true;
        }
        return false;
    }

    // the unit segment turned and scaled onto a -> b (R8): its normal +Y turned the same way
    particles::ParticlePath endpointsPath(const Vector3& a, const Vector3& b){
        Vector3 positions[particles::kPathDefaultSamples];
        Vector3 normals[particles::kPathDefaultSamples];
        const Vector3 span = b - a;
        const float length = span.length();
        Vector3 normal(0.0f, 1.0f, 0.0f);
        if (length > 1.0e-6f){
            // the shortest turn of +X onto the span, applied to +Y (Rodrigues)
            const Vector3 to = span * (1.0f / length);
            const Vector3 from(1.0f, 0.0f, 0.0f);
            const Vector3 axis = from.crossProduct(to);
            const float sine = axis.length(), cosine = from.dotProduct(to);
            if (sine > 1.0e-6f){
                const Vector3 k = axis * (1.0f / sine);
                const Vector3 y(0.0f, 1.0f, 0.0f);
                normal = y * cosine + k.crossProduct(y) * sine + k * (k.dotProduct(y) * (1.0f - cosine));
            }else if (cosine < 0.0f){
                // +X onto -X: half a turn about +Y keeps +Y
                normal = Vector3(0.0f, 1.0f, 0.0f);
            }
        }
        for (uint32_t i = 0; i < particles::kPathDefaultSamples; i++){
            positions[i] = a + span * ((float)i / (float)(particles::kPathDefaultSamples - 1));
            normals[i] = normal;
        }
        return particles::ParticlePath::fromPoints(positions, normals, particles::kPathDefaultSamples, false);
    }

}

uint32_t ParticleSubsystem::nextSeed(){
    seedCounter = seedCounter * 1664525u + 1013904223u;
    return seedCounter | 1u;
}

ParticleSubsystem::ParticleSubsystem(Scene* scene): SubSystem(scene){
    signature.set(scene->getComponentId<ParticleSystemComponent>());
    signature.set(scene->getComponentId<Transform>());
    declareHookType(scene->getComponentId<ParticleSystemComponent>());

    provider3D.terrain = &ParticleSubsystem::sampleTerrain;
    provider3D.ray = &ParticleSubsystem::castWorldRay;
    provider3D.context = this;
    provider2D.terrain = &ParticleSubsystem::sampleTerrain;
    provider2D.ray = &ParticleSubsystem::castWorldRay2D;
    provider2D.context = this;
    tasks.reserve(64);
    taskEntities.reserve(64);
    fields.reserve(particles::kMaxForceFields);
}

void ParticleSubsystem::load(){
}

void ParticleSubsystem::draw(){
}

void ParticleSubsystem::destroy(){
    // the scene's ember emitters go with it: a later scene at the same address makes its own
    particles::PixelParticles::forget(scene);
    auto systems = scene->getComponentArray<ParticleSystemComponent>();
    for (size_t i = 0; i < systems->size(); i++){
        ParticleSystemComponent& particles = systems->getComponentFromIndex(i);
        if (particles.state){
            // the scene stays when only its view went (Android, a lost context): bound again on its
            // next update, playing again if it was
            particles.state->runtime.unbind();
            particles.needReload = true;
        }
    }
}

void ParticleSubsystem::onComponentAdded(Entity entity, ComponentId componentId){
    if (componentId != scene->getComponentId<ParticleSystemComponent>())
        return;
    ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(entity);
    particles.needReload = true;
}

void ParticleSubsystem::onComponentRemoved(Entity entity, ComponentId componentId){
    if (componentId != scene->getComponentId<ParticleSystemComponent>())
        return;
    if (ParticleSystemComponent* particles = scene->findComponent<ParticleSystemComponent>(entity)){
        if (particles->state)
            particles->state->runtime.unbind();
    }
}

// ---------------------------------------------------------------- effects

const particles::ParticleEffectDocument* ParticleSubsystem::getDocument(const ParticleSystemComponent& particles){
    if (particles.effect.empty())
        return &particles.inlineEffect;
    return particles::ParticleEffectLibrary::get(particles.effect.path).document.get();
}

namespace {

    // the sub-emitter files of an effect, down the levels EmitterRuntime binds
    uint64_t subEmitterSignature(const particles::ParticleEffectDocument& document, int depth){
        uint64_t h = 1469598103934665603ull;
        if (depth >= particles::kMaxSubEmitterDepth || !document.subEmittersModule.present || !document.subEmittersModule.enabled)
            return h;
        for (const particles::SubEmitterEntry& entry : document.subEmitters){
            for (unsigned char c : entry.effect) h = (h ^ c) * 1099511628211ull;
            const particles::EffectAsset& asset = particles::ParticleEffectLibrary::get(entry.effect);
            h = (h ^ asset.version) * 1099511628211ull;
            if (asset.document)
                h = (h ^ subEmitterSignature(*asset.document, depth + 1)) * 1099511628211ull;
        }
        return h;
    }

}

particles::CompileEnvironment ParticleSubsystem::compileEnvironment(Entity entity){
    particles::CompileEnvironment environment;
    environment.mesh = [this, entity](const particles::MeshSource& source, particles::MeshGeometry& out){
        particles::ParticleMeshData data;
        switch (source.type){
            case particles::MeshSourceType::Primitive:
                particles::ParticleMeshes::primitive(source.primitive, data);
                break;
            case particles::MeshSourceType::Model:
                if (!particles::ParticleMeshes::model(source.model, source.submesh, data))
                    return false;
                break;
            case particles::MeshSourceType::GameObject: {
                MeshComponent* mesh = scene->findComponent<MeshComponent>(entity);
                if (!mesh || !particles::ParticleMeshes::meshComponent(*mesh, source.submesh, data))
                    return false;
                break;
            }
        }
        particles::ParticleMeshes::geometry(data, out);
        return true;
    };
    return environment;
}

bool ParticleSubsystem::subEmittersOutOfDate(const ParticleSystemComponent& particles) const{
    const particles::ParticleSystemState* state = particles.state.get();
    return state && state->effect && state->effect->program.subEmitters && state->subEmitterGeneration != particles::ParticleEffectLibrary::generation();
}

bool ParticleSubsystem::ensureEffect(Entity entity, ParticleSystemComponent& particles){
    if (!particles.state)
        particles.state = std::make_shared<particles::ParticleSystemState>();
    particles::ParticleSystemState& state = *particles.state;

    // a Fallback Effect stands in for this play only while the component still names the asset
    // it stands in for (docs/specs/particle-limits-paths-skinned-shape.md D2)
    const std::string own = particles.effect.empty() ? std::string() : particles.effect.path;
    if (!state.playingFallback.empty() && state.fallbackFor != own){
        state.playingFallback.clear();
        state.fallbackFor.clear();
    }
    const std::string path = state.playingFallback.empty() ? own : state.playingFallback;
    const particles::ParticleEffectDocument* document = nullptr;
    uint64_t version = 0;
    if (!path.empty()){
        const particles::EffectAsset& asset = particles::ParticleEffectLibrary::get(path);
        document = asset.document.get();
        version = asset.version;
        if (!document){
            if (state.effectPath != path || state.effectVersion != version){
                state.diagnostics = asset.diagnostics;
                state.effectPath = path;
                state.effectVersion = version;
            }
            particles.needReload = false;
            return state.effect != nullptr;
        }
    }else{
        document = &particles.inlineEffect;
    }
    const bool sameEffect = !particles.needReload && state.effect && state.effectPath == path && state.effectVersion == version;
    // a script's exposed values: written into the running effect, else it compiles again
    bool compileAgain = false;
    if (sameEffect && particles.exposedChanged){
        particles.exposedChanged = false;
        compileAgain = !applyExposedValues(particles, state);
    }
    if (sameEffect && !compileAgain && !subEmittersOutOfDate(particles))
        return true;

    particles::CompileEnvironment environment = compileEnvironment(entity);
    const auto resolver = [&environment](const particles::SubEmitterEntry& entry) -> std::shared_ptr<const particles::CompiledEffect> {
        const particles::EffectAsset& asset = particles::ParticleEffectLibrary::get(entry.effect);
        if (!asset.document)
            return nullptr;
        particles::CompileEnvironment childEnvironment = environment;
        childEnvironment.inheritsRotation = entry.inheritRotation;
        childEnvironment.followsParent = entry.followParent;
        childEnvironment.followsRotation = entry.followRotation;
        childEnvironment.followsScale = entry.followScale;
        std::shared_ptr<particles::CompiledEffect> child = particles::ParticleCompiler::compile(*asset.document, childEnvironment);
        return child->valid ? child : nullptr;
    };

    bool bindAgain = false;
    if (sameEffect && !compileAgain){
        // the library moved on: only a change in this tree's files costs anything more
        state.subEmitterGeneration = particles::ParticleEffectLibrary::generation();
        const uint64_t signature = subEmitterSignature(state.effect->document, 1);
        if (signature == state.subEmitterSignature)
            return true;
        state.subEmitterSignature = signature;
        // (a seek's checkpoints hold what the old child spawned)
        if (state.preview)
            state.preview->invalidate();
        if (state.runtime.rebindSubEmitters(resolver))
            return true;
        bindAgain = true;
    }

    // the document with the component's exposed values written into it
    particles::ParticleEffectDocument values = *document;
    for (const ParticleExposedValue& v : particles.exposedValues){
        // (a fallback need not have the parameters of the effect it stands in for, R4)
        if (!particles::ParticleModules::setExposed(values, v.name, v.value) && state.playingFallback.empty())
            Log::warn("[Particles] %s: no exposed parameter '%s'", path.empty() ? "inline effect" : path.c_str(), v.name.c_str());
    }

    std::shared_ptr<particles::CompiledEffect> compiled = particles::ParticleCompiler::compile(values, environment);
    particles.needReload = false;
    particles.exposedChanged = false;
    state.effectPath = path;
    state.effectVersion = version;
    state.diagnostics = compiled->diagnostics;
    if (!compiled->valid){
        Log::error("[Particles] %s: %s", path.empty() ? "inline effect" : path.c_str(), particles::ParticleEffectCodec::format(compiled->diagnostics).c_str());
        return state.effect != nullptr;
    }

    const uint64_t signature = subEmitterSignature(compiled->document, 1);
    const bool sameFiles = signature == state.subEmitterSignature;
    state.subEmitterSignature = signature;
    state.subEmitterGeneration = particles::ParticleEffectLibrary::generation();

    // a parameter edit keeps the live particles; another structure starts over, and so does another
    // seed: the run the stats name is the one that runs
    const uint32_t pinnedSeed = particles.seed != 0 ? particles.seed : compiled->document.seed;
    state.ownEffect.reset();
    state.exposedApplied = particles.exposedValues;
    if (!bindAgain && state.effect && (pinnedSeed == 0 || pinnedSeed == state.seed) && state.runtime.rebind(compiled) &&
            (sameFiles || state.runtime.rebindSubEmitters(resolver))){
        state.effect = compiled;
    }else{
        const bool wasPlaying = state.runtime.isPlaying();
        state.runtime.bind(compiled);
        state.runtime.bindSubEmitters(resolver);
        state.effect = compiled;
        state.seed = particles.seed != 0 ? particles.seed : (compiled->document.seed != 0 ? compiled->document.seed : nextSeed());
        state.runtime.reset(state.seed);
        if (state.preview)
            state.preview->invalidate();
        if (wasPlaying)
            state.runtime.play();
    }
    // the asset the running program came from (a failed compile keeps the last one's, R3)
    state.boundPath = path;
    state.render.needReload = true;
    return true;
}

bool ParticleSubsystem::applyExposedValues(ParticleSystemComponent& particles, particles::ParticleSystemState& state){
    // its own copy of the effect, made once: the first values copy the shared program
    std::shared_ptr<particles::CompiledEffect> own = state.ownEffect && state.ownEffect == state.effect ? state.ownEffect : nullptr;
    const bool copied = !own;
    if (copied){
        if (state.effect->exposedBindings.empty())
            return false;
        own = std::make_shared<particles::CompiledEffect>(*state.effect);
    }
    for (const ParticleExposedValue& value : particles.exposedValues){
        bool same = false;
        for (const ParticleExposedValue& applied : state.exposedApplied)
            same = same || (applied.name == value.name && applied.value == value.value);
        if (same)
            continue;
        size_t parameter = own->document.exposed.size();
        for (size_t i = 0; i < own->document.exposed.size(); i++){
            if (own->document.exposed[i].name == value.name)
                parameter = i;
        }
        if (!particles::ParticleCompiler::applyExposed(*own, parameter, value.value))
            return false;
    }
    if (copied && !state.runtime.rebind(own))
        return false;
    state.ownEffect = own;
    state.effect = own;
    state.exposedApplied = particles.exposedValues;
    return true;
}

particles::ParticleSystemState* ParticleSubsystem::stateOf(Entity entity, bool load){
    ParticleSystemComponent* particles = scene->findComponent<ParticleSystemComponent>(entity);
    if (!particles)
        return nullptr;
    if (load){
        if (!ensureEffect(entity, *particles))
            return nullptr;
    }
    return particles->state && particles->state->effect ? particles->state.get() : nullptr;
}

particles::ParticleSystemState* ParticleSubsystem::getState(Entity entity){
    return stateOf(entity, true);
}

void ParticleSubsystem::reloadEffect(const std::string& path){
    auto systems = scene->getComponentArray<ParticleSystemComponent>();
    for (size_t i = 0; i < systems->size(); i++){
        ParticleSystemComponent& particles = systems->getComponentFromIndex(i);
        // (one playing it as another's Fallback Effect too)
        if ((!particles.effect.empty() && particles.effect.path == path) || (particles.state && particles.state->effectPath == path))
            particles.needReload = true;
    }
}

// ---------------------------------------------------------------- playback

void ParticleSubsystem::play(Entity entity){
    if (particles::ParticleSystemState* state = getState(entity)){
        if (state->runtime.state() == particles::PlayState::Stopped && !state->runtime.isAlive()){
            ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(entity);
            // a start: the effect's Max Instances decides what (and whether) it plays (R3)
            if (!admit(entity, particles)){
                state->started = true;
                return;
            }
            if (particles.seed == 0 && state->effect->document.seed == 0){
                state->seed = nextSeed();
                state->runtime.reset(state->seed);
            }
        }
        state->runtime.play();
        state->started = true;
        state->running = true;
    }
}

void ParticleSubsystem::pause(Entity entity){
    if (particles::ParticleSystemState* state = getState(entity))
        state->runtime.pause();
}

void ParticleSubsystem::stop(Entity entity, bool clear){
    if (particles::ParticleSystemState* state = getState(entity)){
        state->runtime.stop(clear);
        state->started = true;
    }
}

void ParticleSubsystem::clear(Entity entity){
    // the particles (and trails) go; playing or stopped as it was
    if (particles::ParticleSystemState* state = getState(entity))
        state->runtime.clear();
}

void ParticleSubsystem::resetForPlay(){
    auto systems = scene->getComponentArray<ParticleSystemComponent>();
    for (size_t i = 0; i < systems->size(); i++){
        ParticleSystemComponent& particles = systems->getComponentFromIndex(i);
        if (!particles.state)
            continue;
        particles.state->runtime.stop(true);
        particles.state->started = false;
        particles.state->running = false;
        particles.state->hasBounds = false;
        particles.state->cull = particles::CullState();
    }
    stopActions.clear();
    // a Play starts with no refusals, steals or warnings counted (R25)
    resetInstanceCounters();
}

void ParticleSubsystem::restart(Entity entity){
    if (particles::ParticleSystemState* state = getState(entity)){
        if (state->runtime.state() == particles::PlayState::Stopped && !state->runtime.isAlive() &&
                !admit(entity, scene->getComponent<ParticleSystemComponent>(entity))){
            state->started = true;
            return;
        }
        state->runtime.restart();
        state->started = true;
    }
}

void ParticleSubsystem::emit(Entity entity, uint32_t count, const particles::EmitOverrides* overrides){
    if (particles::ParticleSystemState* state = getState(entity)){
        // particles from a system that runs nothing yet start an instance (R3)
        if (state->runtime.state() == particles::PlayState::Stopped && !state->runtime.isAlive() &&
                !admit(entity, scene->getComponent<ParticleSystemComponent>(entity))){
            state->started = true;
            return;
        }
        // a stopped system plays only what is emitted (EmitterRuntime::emit), not its own emission
        state->runtime.emit(count, overrides);
        state->started = true;
    }
}

void ParticleSubsystem::seek(Entity entity, double time){
    particles::ParticleSystemState* state = getState(entity);
    if (!state)
        return;
    ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(entity);
    particles::EmitterInput input;
    refreshTransform(scene, entity);
    prepareInput(entity, particles, scene->getComponent<Transform>(entity), input);
    state->runtime.seek(input, time);
    state->started = true;
}

void ParticleSubsystem::step(Entity entity, uint32_t ticks){
    particles::ParticleSystemState* state = getState(entity);
    if (!state)
        return;
    ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(entity);
    particles::EmitterInput input;
    refreshTransform(scene, entity);
    prepareInput(entity, particles, scene->getComponent<Transform>(entity), input);
    if (state->runtime.state() != particles::PlayState::Playing)
        state->runtime.play();
    for (uint32_t t = 0; t < ticks; t++) state->runtime.step(input);
    state->started = true;
    updateBounds(*state);
}

void ParticleSubsystem::sendTrigger(Entity entity, const std::string& name){
    particles::ParticleSystemState* state = getState(entity);
    if (!state)
        return;
    // a trigger that plays a stopped system plays it as play() does: a seedless effect draws a
    // new seed, and the system counts as started
    bool plays = false;
    for (const particles::EffectTrigger& trigger : state->effect->document.triggers)
        plays = plays || (trigger.action == particles::TriggerAction::Play && trigger.name == name);
    ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(entity);
    if (plays && state->runtime.state() == particles::PlayState::Stopped && !state->runtime.isAlive() && !admit(entity, particles)){
        state->started = true;
        return;
    }
    if (plays && state->runtime.state() == particles::PlayState::Stopped && !state->runtime.isAlive() &&
            particles.seed == 0 && state->effect->document.seed == 0){
        state->seed = nextSeed();
        state->runtime.reset(state->seed);
    }
    state->runtime.sendTrigger(particles::nameHash(name));
    if (state->runtime.state() != particles::PlayState::Stopped){
        state->started = true;
        state->running = true;
    }
}

bool ParticleSubsystem::isPlaying(Entity entity){
    particles::ParticleSystemState* state = getState(entity);
    return state && state->runtime.isPlaying();
}

bool ParticleSubsystem::isPaused(Entity entity){
    particles::ParticleSystemState* state = getState(entity);
    return state && state->runtime.isPaused();
}

bool ParticleSubsystem::isEmitting(Entity entity){
    particles::ParticleSystemState* state = getState(entity);
    return state && state->runtime.isEmitting();
}

uint32_t ParticleSubsystem::getParticleCount(Entity entity){
    particles::ParticleSystemState* state = getState(entity);
    if (!state)
        return 0u;
    // an Analytic system's live particles are counted on demand (O(slots), S49 R19), its children's added
    return state->runtime.isAnalytic() ? state->runtime.analyticAlive() + (state->runtime.totalCount() - state->runtime.count())
                                       : state->runtime.totalCount();
}

double ParticleSubsystem::getTime(Entity entity){
    particles::ParticleSystemState* state = getState(entity);
    return state ? state->runtime.time() : 0.0;
}

// ---------------------------------------------------------------- preview

void ParticleSubsystem::previewSeek(Entity entity, double time){
    particles::ParticleSystemState* state = getState(entity);
    if (!state)
        return;
    if (!state->preview)
        state->preview = std::make_unique<particles::ParticlePreview>();
    ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(entity);
    particles::EmitterInput input;
    refreshTransform(scene, entity);
    prepareInput(entity, particles, scene->getComponent<Transform>(entity), input);
    if (state->runtime.isAnalytic()){
        // exact and immediate, no checkpoints (S49 R28, R34)
        state->runtime.seek(input, std::max(0.0, time));
        state->preview->invalidate();
    }else{
        state->preview->seek(state->runtime, input, std::max(0.0, time));
    }
    state->started = true;
}

bool ParticleSubsystem::previewUpdate(Entity entity, double budgetMs){
    particles::ParticleSystemState* state = getState(entity);
    if (!state || !state->preview)
        return true;
    ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(entity);
    particles::EmitterInput input;
    refreshTransform(scene, entity);
    prepareInput(entity, particles, scene->getComponent<Transform>(entity), input);
    const bool done = state->preview->update(state->runtime, input, budgetMs);
    updateBounds(*state);
    return done;
}

void ParticleSubsystem::previewAdvance(Entity entity, double dt){
    particles::ParticleSystemState* state = getState(entity);
    if (!state)
        return;
    ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(entity);
    if (!state->started && particles.playOnAwake){
        if (admit(entity, particles))
            state->runtime.play();
        state->started = true;
    }
    particles::EmitterInput input;
    refreshTransform(scene, entity);
    prepareInput(entity, particles, scene->getComponent<Transform>(entity), input);
    const auto start = std::chrono::steady_clock::now();
    state->runtime.advance(input, dt);
    state->simulateMicros = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    state->ticks = state->runtime.ticksLastFrame();
    updateBounds(*state);
}

// ---------------------------------------------------------------- stats

ParticleSystemStats ParticleSubsystem::getStats(Entity entity){
    ParticleSystemStats stats;
    particles::ParticleSystemState* state = getState(entity);
    if (!state)
        return stats;
    const particles::EmitterRuntime& r = state->runtime;
    stats.valid = true;
    // an Analytic system's live particles are counted on demand (O(slots), S49 R19)
    stats.live = r.isAnalytic() ? r.analyticAlive() + (r.totalCount() - r.count()) : r.totalCount();
    stats.analytic = r.isAnalytic();
    stats.pixel = r.program() && r.program()->render.pixel.active;
    stats.analyticSlots = r.analytic() ? r.analytic()->slotCount : 0u;
    stats.capacity = r.totalCapacity();
    stats.budget = state->budget;
    stats.emissionScale = state->emissionScale;
    stats.ticks = state->ticks;
    stats.tickCount = r.tickCount();
    stats.time = r.time();
    stats.droppedTime = r.droppedTime();
    stats.simulateMicros = state->simulateMicros;
    stats.renderMicros = state->renderMicros;
    stats.culled = state->culled;
    stats.playing = r.isPlaying();
    stats.paused = r.isPaused();
    stats.emitting = r.isEmitting();
    stats.sortedViews = state->sortedViews;
    stats.drawnViews = state->drawnViews;
    stats.raysLastTick = r.raysLastTick();
    stats.bytesPerParticle = r.program() ? (uint32_t)r.program()->bytesPerParticle() : 0u;
    stats.seed = state->seed;
    stats.effectPlaying = state->boundPath;
    stats.fallback = !state->playingFallback.empty();
    return stats;
}

// ---------------------------------------------------------------- the instance limit

namespace {

    // the instance limit's state (docs/specs/particle-limits-paths-skinned-shape.md R2, R25): counts
    // run over every scene the engine runs, as Sound Events' do, so it is one for the process
    struct InstanceCounters{
        uint32_t skipped = 0;
        uint32_t stolen = 0;
        uint32_t fellBack = 0;
    };
    std::map<std::string, InstanceCounters>& instanceCounters(){
        static std::map<std::string, InstanceCounters> counters;
        return counters;
    }
    std::vector<std::string>& fallbackLogged(){
        static std::vector<std::string> logged;
        return logged;
    }
    uint64_t admissionCounter = 0;

    // the scenes whose systems count: the engine's, and the starting system's own (a private
    // scene, the preview's, counts only itself)
    std::vector<Scene*> countedScenes(Scene* own){
        std::vector<Scene*> scenes = Engine::getSceneLayers();
        if (std::find(scenes.begin(), scenes.end(), own) == scenes.end()) scenes.push_back(own);
        return scenes;
    }

    // every running system of `asset` in the counted scenes, `except` left out
    template<typename F>
    void forEachInstance(Scene* own, const std::string& asset, Entity except, F&& visit){
        for (Scene* scene : countedScenes(own)){
            if (!scene || !scene->isComponentRegistered<ParticleSystemComponent>()) continue;
            auto systems = scene->getComponentArray<ParticleSystemComponent>();
            for (size_t i = 0; i < systems->size(); i++){
                ParticleSystemComponent& other = systems->getComponentFromIndex(i);
                particles::ParticleSystemState* s = other.state.get();
                if ((scene == own && systems->getEntity(i) == except) || !other.enabled || !s || !s->effect || s->boundPath != asset)
                    continue;
                if (s->runtime.state() == particles::PlayState::Stopped && !s->runtime.isAlive())
                    continue;
                visit(*s);
            }
        }
    }

}

void ParticleSubsystem::resetInstanceCounters(){
    instanceCounters().clear();
    fallbackLogged().clear();
    admissionCounter = 0;
}

uint32_t ParticleSubsystem::liveInstances(const std::string& asset, Entity except){
    uint32_t live = 0;
    forEachInstance(scene, asset, except, [&](particles::ParticleSystemState&){ live++; });
    return live;
}

uint32_t ParticleSubsystem::getInstanceCount(const std::string& asset){
    return asset.empty() ? 0u : liveInstances(asset, NULL_ENTITY);
}

bool ParticleSubsystem::admit(Entity entity, ParticleSystemComponent& particles){
    particles::ParticleSystemState& state = *particles.state;
    const std::string own = particles.effect.empty() ? std::string() : particles.effect.path;
    auto logOnce = [](const std::string& key, const std::string& text){
        std::vector<std::string>& logged = fallbackLogged();
        if (std::find(logged.begin(), logged.end(), key) != logged.end())
            return;
        logged.push_back(key);
        Log::warn("[Particles] %s", text.c_str());
    };
    // an inline effect is never counted (R2): it plays
    std::string chosen = own;
    bool plays = true;
    std::vector<std::string> chain;
    std::string current = own;
    while (!current.empty()){
        const particles::EffectAsset& asset = particles::ParticleEffectLibrary::get(current);
        const particles::ParticleEffectDocument* d = asset.document.get();
        if (!d){
            // its own file unreadable: nothing to count (ensureEffect reports it); a fallback: skipped
            if (!chain.empty()){
                logOnce(chain.back() + ">" + current, chain.back() + ": its fallbackEffect " + current +
                        " cannot be read: a start past Max Instances is skipped");
                instanceCounters()[chain.back()].skipped++;
                plays = false;
            }
            break;
        }
        if (d->maxInstances <= 0 || liveInstances(current, entity) < (uint32_t)d->maxInstances){
            chosen = current;
            break;
        }
        if (d->whenLimited == particles::WhenLimited::Skip){
            instanceCounters()[current].skipped++;
            plays = false;
            break;
        }
        if (d->whenLimited == particles::WhenLimited::StealOldest){
            // the live instance admitted first stops and clears (its stop action runs: it ended)
            particles::ParticleSystemState* oldest = nullptr;
            forEachInstance(scene, current, entity, [&](particles::ParticleSystemState& s){
                if (!oldest || s.admittedSerial < oldest->admittedSerial) oldest = &s;
            });
            if (oldest)
                oldest->runtime.stop(true);
            instanceCounters()[current].stolen++;
            chosen = current;
            break;
        }
        // Use Fallback: down the chain until an effect has room (R3)
        chain.push_back(current);
        const std::string next = d->fallbackEffect;
        if (next.empty() || std::find(chain.begin(), chain.end(), next) != chain.end()){
            logOnce(current + ">" + next, current + ": " + (next.empty() ? std::string("When Limited is Use Fallback but fallbackEffect is empty")
                                                                          : "its fallbackEffect " + next + " leads back along the chain") +
                    ": a start past Max Instances is skipped (fix fallbackEffect)");
            instanceCounters()[current].skipped++;
            plays = false;
            break;
        }
        instanceCounters()[current].fellBack++;
        current = next;
    }
    if (!plays)
        return false;
    const std::string fallback = chosen == own ? std::string() : chosen;
    if (fallback != state.playingFallback){
        state.playingFallback = fallback;
        state.fallbackFor = fallback.empty() ? std::string() : own;
        // what this play runs, bound now (its own effect again once it has room)
        ensureEffect(entity, particles);
        // a fallback that does not compile plays nothing: never the effect it stands in for,
        // past that one's cap and counted as the fallback (R3)
        if (!fallback.empty() && state.boundPath != fallback){
            logOnce(fallback + "!", own + ": its fallback " + fallback + " does not compile: a start past Max Instances is skipped");
            instanceCounters()[fallback].skipped++;
            state.playingFallback.clear();
            state.fallbackFor.clear();
            ensureEffect(entity, particles);
            return false;
        }
    }
    state.admittedSerial = ++admissionCounter;
    return state.effect != nullptr;
}

std::vector<ParticleInstanceStats> ParticleSubsystem::getInstanceStats(){
    std::vector<std::string> paths;
    for (Scene* counted : countedScenes(scene)){
        if (!counted || !counted->isComponentRegistered<ParticleSystemComponent>()) continue;
        auto systems = counted->getComponentArray<ParticleSystemComponent>();
        for (size_t i = 0; i < systems->size(); i++){
            const ParticleSystemComponent& c = systems->getComponentFromIndex(i);
            // a limited effect, or a fallback one plays in its place (R25)
            if (c.state && c.state->effect && !c.state->boundPath.empty() &&
                    (c.state->effect->document.maxInstances > 0 || !c.state->playingFallback.empty()))
                paths.push_back(c.state->boundPath);
        }
    }
    for (const auto& entry : instanceCounters()) paths.push_back(entry.first);
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    std::vector<ParticleInstanceStats> out;
    for (const std::string& path : paths){
        ParticleInstanceStats s;
        s.path = path;
        s.live = liveInstances(path, NULL_ENTITY);
        if (const particles::ParticleEffectDocument* d = particles::ParticleEffectLibrary::get(path).document.get()){
            s.maxInstances = d->maxInstances;
            s.whenLimited = d->whenLimited;
        }
        auto found = instanceCounters().find(path);
        if (found != instanceCounters().end()){
            s.skipped = found->second.skipped;
            s.stolen = found->second.stolen;
            s.fellBack = found->second.fellBack;
        }
        out.push_back(std::move(s));
    }
    return out;
}

// ---------------------------------------------------------------- the bindings

bool ParticleSubsystem::hasSkinnedMesh(Scene* scene, Entity entity){
    if (!scene || entity == NULL_ENTITY || !scene->isEntityCreated(entity))
        return false;
    if (particleSkinTarget(scene->findComponent<MeshComponent>(entity)))
        return true;
    auto transforms = scene->getComponentArray<Transform>();
    if (!transforms->hasEntity(entity))
        return false;
    const size_t start = transforms->getIndex(entity);
    const size_t last = scene->findBranchLastIndex(entity);
    for (size_t i = start + 1; i <= last && i < transforms->size(); i++){
        if (particleSkinTarget(scene->findComponent<MeshComponent>(transforms->getEntity(i))))
            return true;
    }
    return false;
}

Entity ParticleSubsystem::resolveSkinnedMesh(Scene* scene, Entity system){
    const ParticleSystemComponent* particles = scene ? scene->findComponent<ParticleSystemComponent>(system) : nullptr;
    if (!particles)
        return NULL_ENTITY;
    const Entity target = particles->skinnedMeshRenderer != NULL_ENTITY ? particles->skinnedMeshRenderer : system;
    if (!scene->isEntityCreated(target))
        return NULL_ENTITY;
    if (particleSkinTarget(scene->findComponent<MeshComponent>(target)))
        return target;
    // the first skinned Mesh of its children, depth first (a model's root)
    auto transforms = scene->getComponentArray<Transform>();
    if (!transforms->hasEntity(target))
        return NULL_ENTITY;
    const size_t start = transforms->getIndex(target);
    const size_t last = scene->findBranchLastIndex(target);
    for (size_t i = start + 1; i <= last && i < transforms->size(); i++){
        const Entity child = transforms->getEntity(i);
        if (particleSkinTarget(scene->findComponent<MeshComponent>(child)))
            return child;
    }
    return NULL_ENTITY;
}

std::vector<particles::Diagnostic> ParticleSubsystem::bindingDiagnostics(Scene* scene, Entity system){
    std::vector<particles::Diagnostic> out;
    const ParticleSystemComponent* particles = scene ? scene->findComponent<ParticleSystemComponent>(system) : nullptr;
    const particles::ParticleEffectDocument* d = particles ? getDocument(*particles) : nullptr;
    if (!d)
        return out;
    const bool shapeOn = d->shape.present && d->shape.enabled;
    const bool readsPath = (shapeOn && d->shape.shape == particles::ShapeType::Path) || (d->followPath.present && d->followPath.enabled) ||
                           particles::ParticleCompiler::usesDriver(*d, particles::CurveDriver::DistanceToPathEnd);
    const VisualEffectPathBinding& path = particles->path;
    const bool splineMissing = path.mode == VisualEffectPathMode::Spline &&
        !(scene->isComponentRegistered<SplineComponent>() && scene->isEntityCreated(path.spline) && scene->findComponent<SplineComponent>(path.spline));
    if (readsPath && (path.mode == VisualEffectPathMode::Authored || splineMissing)){
        particles::Diagnostic unbound{particles::Diagnostic::Severity::Warning, "path",
            splineMissing ? "the Path is Spline but its GameObject has no Spline: the effect runs on the unit segment along +X"
                          : "the effect reads a path (Path shape, Follow Path or Distance to Path End) but the Path is Authored: it runs on "
                            "the unit segment from the origin along +X"};
        unbound.code = "path_unbound";
        unbound.fix = "bind it in Inspector > Particle System > Path (Endpoints or Spline); MCP: edit_particle_effect path_binding";
        out.push_back(std::move(unbound));
    }
    if (shapeOn && d->shape.shape == particles::ShapeType::SkinnedMeshRenderer && resolveSkinnedMesh(scene, system) == NULL_ENTITY){
        particles::Diagnostic unbound{particles::Diagnostic::Severity::Warning, "skinnedMeshRenderer",
            "the Skinned Mesh Renderer shape has no skinned Mesh (on its GameObject or in its children): particles start at the emitter's origin"};
        unbound.code = "skinned_mesh_unbound";
        unbound.fix = "set Inspector > Particle System > Skinned Mesh Renderer to a GameObject with a skinned Mesh; MCP: edit_particle_effect "
                      "skinned_mesh_renderer";
        out.push_back(std::move(unbound));
    }
    if (particles->effect.empty() && d->maxInstances > 0){
        particles::Diagnostic inlineLimit{particles::Diagnostic::Severity::Warning, "maxInstances",
            "Max Instances counts the Particle Systems playing one .particles asset: an inline effect is never counted"};
        inlineLimit.code = "instances_inline";
        inlineLimit.fix = "save the effect as an asset (Inspector > Particle System > Save as Asset) for the limit to apply";
        out.push_back(std::move(inlineLimit));
    }
    return out;
}

bool ParticleSubsystem::bindingPath(Scene* scene, const VisualEffectPathBinding& binding, const Matrix4& emitterWorld, const float shapeTransform[12],
                                    particles::ParticlePath& out){
    // world space into the space the path lives in: the shape's, placed in the emitter
    const Matrix4 toShape = (emitterWorld * matrixOf34(shapeTransform)).inverse();
    if (!scene || !toShape.isValid())
        return false;
    if (binding.mode == VisualEffectPathMode::Endpoints){
        auto endpoint = [&](Entity object, const Vector3& point){
            if (object != NULL_ENTITY && scene->isEntityCreated(object)){
                if (const Transform* t = scene->findComponent<Transform>(object))
                    return t->modelMatrix * point;
            }
            return point;
        };
        out = endpointsPath(toShape * endpoint(binding.fromObject, binding.from), toShape * endpoint(binding.toObject, binding.to));
        return true;
    }
    if (binding.mode != VisualEffectPathMode::Spline)
        return false;
    const SplineComponent* source = scene->isComponentRegistered<SplineComponent>() && scene->isEntityCreated(binding.spline)
                                    ? scene->findComponent<SplineComponent>(binding.spline) : nullptr;
    const Transform* splineTransform = source ? scene->findComponent<Transform>(binding.spline) : nullptr;
    if (!source || !splineTransform || source->spline.knotCount() < spline::SplineData::MIN_KNOTS)
        return false;
    // the knots in the shape's space: positions as points, handles as directions
    const Matrix4 toPath = toShape * splineTransform->modelMatrix;
    const Vector3 origin = toPath * Vector3(0.0f, 0.0f, 0.0f);
    spline::SplineData local;
    std::vector<spline::SplineKnot>& knots = local.editableKnots();
    knots.assign(source->spline.knots().begin(), source->spline.knots().end());
    for (spline::SplineKnot& knot : knots){
        knot.position = toPath * knot.position;
        knot.tangentIn = (toPath * knot.tangentIn) - origin;
        knot.tangentOut = (toPath * knot.tangentOut) - origin;
    }
    local.markDirty();
    local.setType(source->spline.type());
    local.setClosed(source->spline.closed());
    local.setUpAxis(source->spline.upAxis());
    out = particles::ParticlePath::fromSpline(local);
    return true;
}

void ParticleSubsystem::applyPathBinding(ParticleSystemComponent& particles, particles::ParticleSystemState& state){
    const particles::ParticleProgram* prog = state.runtime.program();
    // an effect that reads no path pays nothing for the binding (R19)
    if (!prog || !(prog->pathShape || prog->followPath || prog->usesPathEndDistance))
        return;
    const VisualEffectPathBinding& binding = particles.path;
    const int mode = (int)binding.mode;
    Matrix4 emitter;
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) emitter[c][r] = state.transform[c * 4 + r];
    // what the path is built from; a path that did not move costs no rebuild (R8, R9)
    bool same = state.pathSent && state.pathMode == mode && std::memcmp(state.pathShape, prog->pathEndTransform, sizeof(state.pathShape)) == 0;
    if (same && binding.mode == VisualEffectPathMode::Endpoints){
        auto endpoint = [&](Entity object, const Vector3& point){
            if (object != NULL_ENTITY && scene->isEntityCreated(object)){
                if (const Transform* t = scene->findComponent<Transform>(object))
                    return t->modelMatrix * point;
            }
            return point;
        };
        same = endpoint(binding.fromObject, binding.from) == state.pathFrom && endpoint(binding.toObject, binding.to) == state.pathTo &&
               std::memcmp(state.pathEmitter, state.transform, sizeof(state.pathEmitter)) == 0;
        if (!same){
            state.pathFrom = endpoint(binding.fromObject, binding.from);
            state.pathTo = endpoint(binding.toObject, binding.to);
        }
    }else if (same && binding.mode == VisualEffectPathMode::Spline){
        const SplineComponent* source = scene->isComponentRegistered<SplineComponent>() && scene->isEntityCreated(binding.spline)
                                        ? scene->findComponent<SplineComponent>(binding.spline) : nullptr;
        const Transform* splineTransform = source ? scene->findComponent<Transform>(binding.spline) : nullptr;
        same = source && splineTransform && state.pathSpline == binding.spline && state.pathSplineVersion == source->spline.version() &&
               state.pathSplineMatrix == splineTransform->modelMatrix && std::memcmp(state.pathEmitter, state.transform, sizeof(state.pathEmitter)) == 0;
    }else if (binding.mode == VisualEffectPathMode::Authored && !state.pathSent){
        same = true;
    }
    if (same)
        return;
    particles::ParticlePath path;
    if (binding.mode != VisualEffectPathMode::Authored && bindingPath(scene, binding, emitter, prog->pathEndTransform, path)){
        state.runtime.setPath(path);
        state.pathSent = true;
        if (binding.mode == VisualEffectPathMode::Endpoints){
            auto endpoint = [&](Entity object, const Vector3& point){
                if (object != NULL_ENTITY && scene->isEntityCreated(object)){
                    if (const Transform* t = scene->findComponent<Transform>(object))
                        return t->modelMatrix * point;
                }
                return point;
            };
            state.pathFrom = endpoint(binding.fromObject, binding.from);
            state.pathTo = endpoint(binding.toObject, binding.to);
        }else{
            const SplineComponent* source = scene->findComponent<SplineComponent>(binding.spline);
            state.pathSpline = binding.spline;
            state.pathSplineVersion = source->spline.version();
            state.pathSplineMatrix = scene->getComponent<Transform>(binding.spline).modelMatrix;
        }
        std::memcpy(state.pathEmitter, state.transform, sizeof(state.pathEmitter));
        std::memcpy(state.pathShape, prog->pathEndTransform, sizeof(state.pathShape));
    }else if (state.pathSent){
        // Authored, or a binding that resolves to nothing: back to the effect's own path
        state.runtime.clearPath();
        state.pathSent = false;
    }
    state.pathMode = mode;
}

void ParticleSubsystem::prepareSkin(Entity entity, ParticleSystemComponent& particles, particles::ParticleSystemState& state, particles::EmitterInput& input){
    (void)particles;
    input.skin = nullptr;
    const particles::ParticleProgram* prog = state.runtime.program();
    // another shape allocates nothing (R19)
    if (!prog || !prog->skinnedShape){
        if (state.skinSource){
            state.skinSource.reset();
            state.skinMesh = NULL_ENTITY;
        }
        return;
    }
    const Entity meshEntity = resolveSkinnedMesh(scene, entity);
    MeshComponent* mesh = meshEntity != NULL_ENTITY ? scene->findComponent<MeshComponent>(meshEntity) : nullptr;
    const Transform* meshTransform = meshEntity != NULL_ENTITY ? scene->findComponent<Transform>(meshEntity) : nullptr;
    if (!mesh || !meshTransform){
        state.skinSource.reset();
        state.skinMesh = NULL_ENTITY;
        return;
    }
    // the bind-pose surface, once per mesh (R20)
    const uint64_t key = ((uint64_t)mesh->buffer.getCount() << 32) ^ ((uint64_t)mesh->indices.getCount() << 8) ^ mesh->numSubmeshes ^
                         ((uint64_t)mesh->bonesMatrix.stored() << 20);
    if (state.skinMesh != meshEntity || state.skinKey != key){
        state.skinMesh = meshEntity;
        state.skinKey = key;
        state.skinFailed = false;
        auto surface = std::make_shared<particles::SkinnedEmitSource>();
        cpuskin::CpuSkinSource source;
        std::string error;
        if (cpuskin::buildSource(*mesh, source, &error)){
            const size_t n = source.vertexCount();
            surface->positions.resize(n * 3);
            surface->normals.resize(n * 3);
            surface->boneIds.resize(n * 4);
            surface->boneWeights.resize(n * 4);
            for (size_t v = 0; v < n; v++){
                for (int c = 0; c < 3; c++){
                    surface->positions[v * 3 + c] = source.positions[v][(unsigned)c];
                    surface->normals[v * 3 + c] = source.normals[v][(unsigned)c];
                }
                for (int k = 0; k < 4; k++){
                    surface->boneIds[v * 4 + k] = source.boneIds[v][(size_t)k];
                    surface->boneWeights[v * 4 + k] = source.boneWeights[v][(unsigned)k];
                }
            }
            for (const cpuskin::CpuSkinSubmesh& submesh : source.submeshes){
                if (submesh.primitive != PrimitiveType::TRIANGLES)
                    continue;
                for (size_t t = 0; t + 2 < submesh.indices.size(); t += 3){
                    if (submesh.indices[t] >= n || submesh.indices[t + 1] >= n || submesh.indices[t + 2] >= n)
                        continue;
                    surface->triangles.push_back(submesh.indices[t]);
                    surface->triangles.push_back(submesh.indices[t + 1]);
                    surface->triangles.push_back(submesh.indices[t + 2]);
                }
            }
            surface->computeAreas();
            state.skinSource = surface;
        }else{
            state.skinSource.reset();
            state.skinFailed = true;
            Log::warn("[Particles] %s: its Skinned Mesh Renderer's mesh cannot be read on the CPU: %s", scene->getEntityName(entity).c_str(), error.c_str());
        }
    }
    if (!state.skinSource || state.skinSource->empty())
        return;
    // the joints this frame: the mesh's world matrix times its palette (RenderSystem's formula)
    std::vector<Matrix4> palette;
    if (!cpuskin::computeSkinMatrices(scene, meshEntity, palette))
        return;
    state.skinJoints.resize(palette.size());
    for (size_t j = 0; j < palette.size(); j++) to34(meshTransform->modelMatrix * palette[j], state.skinJoints[j].data());
    state.skinInput.source = state.skinSource.get();
    state.skinInput.joints = reinterpret_cast<const float (*)[12]>(state.skinJoints.data());
    state.skinInput.jointCount = (uint32_t)state.skinJoints.size();
    to34(meshTransform->modelMatrix, state.skinInput.meshWorld);
    input.skin = &state.skinInput;
}

uint64_t ParticleSubsystem::getStateHash(Entity entity){
    particles::ParticleSystemState* state = getState(entity);
    if (!state)
        return 0;
    // the particles alone say nothing while none is alive: the seed and the tick name the run
    uint64_t h = state->runtime.stateHash();
    h = (h * 1099511628211ull) ^ state->seed;
    return (h * 1099511628211ull) ^ state->runtime.tickCount();
}

void ParticleSubsystem::markVisible(Entity entity){
    if (ParticleSystemComponent* particles = scene->findComponent<ParticleSystemComponent>(entity)){
        if (particles->state)
            particles->state->visibleFrame = SystemRender::getFrameCount();
    }
}

// ---------------------------------------------------------------- the frame

// the velocity of the GameObject's Rigidbody (3D, else 2D; one that is made already)
bool ParticleSubsystem::bodyVelocity(Entity entity, Vector3& velocity){
#ifdef JASPERENGINE_PHYSICS_3D
    if (const RigidbodyComponent* body = scene->findComponent<RigidbodyComponent>(entity); body && !body->body.IsInvalid()){
        velocity = Rigidbody(scene, entity).getLinearVelocity();
        return true;
    }
#endif
#ifdef JASPERENGINE_PHYSICS_2D
    if (const Rigidbody2DComponent* body = scene->findComponent<Rigidbody2DComponent>(entity); body && b2Body_IsValid(body->body)){
        const Vector2 v = Rigidbody2D(scene, entity).getLinearVelocity();
        velocity = Vector3(v.x, v.y, 0.0f);
        return true;
    }
#endif
    (void)entity;
    (void)velocity;
    return false;
}

void ParticleSubsystem::prepareInput(Entity entity, ParticleSystemComponent& particles, Transform& transform, particles::EmitterInput& input){
    particles::ParticleSystemState& state = *particles.state;
    copyMatrix(transform.modelMatrix, state.transform);
    input.transform = state.transform;
    input.seed = state.seed;
    input.speed = std::max(0.0f, particles.playbackSpeed);
    input.jobs = &jobs::system();

    const particles::ParticleProgram* prog = state.runtime.program();
    // the scaling mode's factor on start sizes: Hierarchy the world scale, Local the GameObject's own
    float sizeScale = 1.0f;
    if (prog){
        if (prog->scalingMode == particles::ScalingMode::Hierarchy)
            sizeScale = (std::fabs(transform.worldScale.x) + std::fabs(transform.worldScale.y) + std::fabs(transform.worldScale.z)) / 3.0f;
        else if (prog->scalingMode == particles::ScalingMode::Local)
            sizeScale = (std::fabs(transform.scale.x) + std::fabs(transform.scale.y) + std::fabs(transform.scale.z)) / 3.0f;
    }
    input.sizeScale = sizeScale;
    // the gravity the Gravity Modifier scales: the 3D world's, or the 2D world's in the scene's
    // units (its meters times the points per meter)
    Vector3 gravity = scene->getGravity3D();
    if (prog && prog->gravitySource == particles::GravitySource::Physics2D){
        const Vector2 g2 = scene->getGravity2D();
        float pointsPerMeter = 64.0f;
#ifdef JASPERENGINE_PHYSICS_2D
        if (PhysicsSystem* physics = scene->findSystem<PhysicsSystem>().get())
            pointsPerMeter = physics->getPointsToMeterScale2D();
#endif
        gravity = Vector3(g2.x * pointsPerMeter, g2.y * pointsPerMeter, 0.0f);
    }
    input.gravity[0] = gravity.x;
    input.gravity[1] = gravity.y;
    input.gravity[2] = gravity.z;
    // Emitter Velocity Rigidbody: the body's velocity (one that is made already), else the motion
    input.hasVelocity = false;
    if (prog && prog->emitterVelocityMode == particles::EmitterVelocityMode::Rigidbody){
        Vector3 v;
        if (bodyVelocity(entity, v)){
            input.hasVelocity = true;
            input.velocity[0] = v.x; input.velocity[1] = v.y; input.velocity[2] = v.z;
        }
    }

    // the force fields that overlap it (its bounds, or everywhere before it has any)
    state.fields.clear();
    if (prog && !fields.empty() && state.effect->document.externalForces.present && state.effect->document.externalForces.enabled){
        if (state.fields.capacity() < particles::kMaxForceFields)
            state.fields.reserve(particles::kMaxForceFields);
        state.fields.resize(particles::kMaxForceFields);
        const float everywhereMin[3] = {-3.0e38f, -3.0e38f, -3.0e38f}, everywhereMax[3] = {3.0e38f, 3.0e38f, 3.0e38f};
        const uint32_t n = particles::ParticleWorld::cullFields(fields.data(), (uint32_t)fields.size(), state.hasBounds ? state.boundsMin : everywhereMin,
                                                     state.hasBounds ? state.boundsMax : everywhereMax,
                                                     state.effect->document.externalForces.layerMask, state.fields.data(), particles::kMaxForceFields);
        state.fields.resize(n);
    }
    input.fields = state.fields.data();
    input.fieldCount = (uint32_t)state.fields.size();

    // world collisions and the component's plane GameObjects
    input.collision = nullptr;
    if (prog && prog->hasCollision){
        if (prog->collisionKind == particles::CollisionKind::World2D)
            input.collision = &provider2D;
        else if (prog->collisionKind == particles::CollisionKind::World || prog->collisionKind == particles::CollisionKind::Terrain)
            input.collision = &provider3D;
    }
    state.planeCount = 0;
    for (Entity planeEntity : particles.collisionPlanes){
        if (state.planeCount >= particles::kMaxCollisionPlanes)
            break;
        Transform* planeTransform = scene->findComponent<Transform>(planeEntity);
        if (!planeTransform)
            continue;
        Vector3 n = planeTransform->worldRotation * Vector3(0.0f, 1.0f, 0.0f);
        if (n.length() <= 0.0f)
            continue;
        n.normalize();
        const Vector3& p = planeTransform->worldPosition;
        float* plane = state.planes[state.planeCount++];
        plane[0] = n.x; plane[1] = n.y; plane[2] = n.z;
        plane[3] = -(n.x * p.x + n.y * p.y + n.z * p.z);
    }
    input.planes = state.planeCount ? state.planes : nullptr;
    input.planeCount = state.planeCount;

    // the component's bindings (docs/specs/particle-limits-paths-skinned-shape.md R8, R14)
    applyPathBinding(particles, state);
    prepareSkin(entity, particles, state, input);
}

void ParticleSubsystem::gatherFields(){
    fields.clear();
    fieldTime += Engine::getDeltatime();
    auto components = scene->getComponentArray<ForceFieldComponent>();
    for (size_t i = 0; i < components->size() && fields.size() < particles::kMaxForceFields; i++){
        const ForceFieldComponent& f = components->getComponentFromIndex(i);
        const Entity entity = components->getEntity(i);
        if (!f.enabled || !scene->isEntityActiveInHierarchy(entity))
            continue;
        Transform* transform = scene->findComponent<Transform>(entity);
        if (!transform)
            continue;
        particles::ForceFieldSample s;
        s.shape = (particles::ForceFieldShape)f.shape;
        s.type = (particles::ForceFieldType)f.kind;
        s.layers = f.layers;
        Vector3 size(1.0f, 1.0f, 1.0f);
        switch (f.shape){
            case ForceFieldShapeType::Sphere: size = Vector3(f.size.x, f.size.x, f.size.x); break;
            case ForceFieldShapeType::Box: size = f.size; break;
            case ForceFieldShapeType::Cylinder: size = Vector3(f.size.x, f.size.y, f.size.x); break;
            case ForceFieldShapeType::Infinite: break;
        }
        const Matrix4 shapeToWorld = transform->modelMatrix * Matrix4::scaleMatrix(size);
        const Matrix4 worldToShape = shapeToWorld.inverse();
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 3; r++) s.toField[c * 3 + r] = worldToShape[c][r];
        const Vector3& center = transform->worldPosition;
        s.center[0] = center.x; s.center[1] = center.y; s.center[2] = center.z;
        Vector3 axis = transform->worldRotation * f.direction;
        if (axis.length() > 0.0f) axis.normalize();
        s.axis[0] = axis.x; s.axis[1] = axis.y; s.axis[2] = axis.z;
        // a pulsing wind: its strength over the pulse, this frame
        float strength = f.strength;
        if (f.kind == ForceFieldKind::Directional && f.pulseFrequency > 0.0f)
            strength *= 0.5f + 0.5f * std::sin(kTwoPi * f.pulseFrequency * (float)fieldTime);
        s.strength = strength;
        s.turbulence = f.turbulence;
        s.frequency = f.frequency;
        for (int k = 0; k < 17; k++) s.falloff[k] = f.falloff.evaluate((float)k / 16.0f);
        // the shape's world box (Infinite: everywhere)
        if (f.shape == ForceFieldShapeType::Infinite){
            for (int k = 0; k < 3; k++){ s.aabbMin[k] = -3.0e38f; s.aabbMax[k] = 3.0e38f; }
        }else{
            for (int k = 0; k < 3; k++){ s.aabbMin[k] = 3.0e38f; s.aabbMax[k] = -3.0e38f; }
            for (int corner = 0; corner < 8; corner++){
                const Vector3 local((corner & 1) ? 1.0f : -1.0f, (corner & 2) ? 1.0f : -1.0f, (corner & 4) ? 1.0f : -1.0f);
                const Vector3 w = shapeToWorld * local;
                const float wp[3] = {w.x, w.y, w.z};
                for (int k = 0; k < 3; k++){
                    s.aabbMin[k] = std::min(s.aabbMin[k], wp[k]);
                    s.aabbMax[k] = std::max(s.aabbMax[k], wp[k]);
                }
            }
        }
        s.seed = (uint32_t)entity * 0x9e3779b9u + 1u;
        fields.push_back(s);
    }
}

void ParticleSubsystem::gatherTerrains(){
    terrains.clear();
    auto components = scene->getComponentArray<TerrainComponent>();
    for (size_t i = 0; i < components->size(); i++){
        TerrainComponent& terrain = components->getComponentFromIndex(i);
        const Entity entity = components->getEntity(i);
        if (!scene->isEntityActiveInHierarchy(entity))
            continue;
        Transform* transform = scene->findComponent<Transform>(entity);
        if (!transform)
            continue;
        TerrainRef ref;
        ref.terrain = &terrain;
        ref.localToWorld = transform->modelMatrix;
        ref.worldToLocal = transform->modelMatrix.inverse();
        ref.halfSize = terrain.terrainSize * 0.5f;
        terrains.push_back(ref);
    }
}

bool ParticleSubsystem::sampleTerrain(const void* context, const float p[3], float surface[3], float normal[3]){
    const ParticleSubsystem* self = static_cast<const ParticleSubsystem*>(context);
    for (const TerrainRef& t : self->terrains){
        const Vector3 local = t.worldToLocal * point(p);
        if (std::fabs(local.x) > t.halfSize || std::fabs(local.z) > t.halfSize)
            continue;
        const terraincore::SurfaceSample sample = querySurface(*t.terrain, local.x, local.z);
        // T3 R26: no surface over a hole, so the particle passes
        if (sample.hole)
            continue;
        const float height = sample.height;
        const Vector3 n = sample.normal;
        const Vector3 world = t.localToWorld * Vector3(local.x, height, local.z);
        // normals by the inverse transpose
        Vector3 wn(t.worldToLocal[0][0] * n.x + t.worldToLocal[0][1] * n.y + t.worldToLocal[0][2] * n.z,
                   t.worldToLocal[1][0] * n.x + t.worldToLocal[1][1] * n.y + t.worldToLocal[1][2] * n.z,
                   t.worldToLocal[2][0] * n.x + t.worldToLocal[2][1] * n.y + t.worldToLocal[2][2] * n.z);
        if (wn.length() > 0.0f) wn.normalize();
        surface[0] = world.x; surface[1] = world.y; surface[2] = world.z;
        normal[0] = wn.x; normal[1] = wn.y; normal[2] = wn.z;
        return true;
    }
    return false;
}

bool ParticleSubsystem::castWorldRay(const void* context, const float from[3], const float to[3], float radius, uint32_t layers, particles::CollisionHit& hit){
#ifdef JASPERENGINE_PHYSICS_3D
    const ParticleSubsystem* self = static_cast<const ParticleSubsystem*>(context);
    Vector3 direction = point(to) - point(from);
    const float length = direction.length();
    if (length <= 0.0f)
        return false;
    // extended by the radius: the contact is a radius before the surface
    direction = direction * ((length + radius) / length);
    // a particle inside a collider still collides with it (before Physics.raycast took Unity's
    // start-inside rule, S96 REQ-14)
    QueryOptions options;
    options.layerMask = layers;
    options.hitFromInside = true;
    const RayReturn result = Physics::raycast(self->scene, Ray(point(from), direction), options);
    if (!result.hit)
        return false;
    hit.position[0] = result.point.x; hit.position[1] = result.point.y; hit.position[2] = result.point.z;
    hit.normal[0] = result.normal.x; hit.normal[1] = result.normal.y; hit.normal[2] = result.normal.z;
    return true;
#else
    (void)context; (void)from; (void)to; (void)radius; (void)layers; (void)hit;
    return false;
#endif
}

bool ParticleSubsystem::castWorldRay2D(const void* context, const float from[3], const float to[3], float radius, uint32_t layers, particles::CollisionHit& hit){
#ifdef JASPERENGINE_PHYSICS_2D
    const ParticleSubsystem* self = static_cast<const ParticleSubsystem*>(context);
    Vector3 direction = point(to) - point(from);
    direction.z = 0.0f;
    const float length = direction.length();
    if (length <= 0.0f)
        return false;
    direction = direction * ((length + radius) / length);
    const RayReturn result = Physics2D::raycast(self->scene, Ray(Vector3(from[0], from[1], 0.0f), direction), layers);
    if (!result.hit)
        return false;
    hit.position[0] = result.point.x; hit.position[1] = result.point.y; hit.position[2] = from[2];
    hit.normal[0] = result.normal.x; hit.normal[1] = result.normal.y; hit.normal[2] = 0.0f;
    return true;
#else
    (void)context; (void)from; (void)to; (void)radius; (void)layers; (void)hit;
    return false;
#endif
}

namespace {

    // an emitter's particles and its children's, each in its own simulation space, into a world box
    void addEmitterBounds(const particles::EmitterRuntime& emitter, bool withSelf, float lo[3], float hi[3], bool& any){
        if (withSelf && emitter.hasBounds()){
            float simLo[3], simHi[3];
            emitter.bounds(simLo, simHi);
            const float* m = emitter.simToWorld();
            for (int corner = 0; corner < 8; corner++){
                const float p[3] = {(corner & 1) ? simHi[0] : simLo[0], (corner & 2) ? simHi[1] : simLo[1], (corner & 4) ? simHi[2] : simLo[2]};
                for (int k = 0; k < 3; k++){
                    const float w = m[k] * p[0] + m[4 + k] * p[1] + m[8 + k] * p[2] + m[12 + k];
                    lo[k] = std::min(lo[k], w);
                    hi[k] = std::max(hi[k], w);
                }
            }
            any = true;
        }
        for (size_t c = 0; c < emitter.childCount(); c++){
            if (const particles::EmitterRuntime* child = emitter.child(c))
                addEmitterBounds(*child, true, lo, hi, any);
        }
    }

}

void ParticleSubsystem::updateBounds(particles::ParticleSystemState& state){
    const particles::ParticleEffectDocument& d = state.effect->document;
    float lo[3], hi[3];
    for (int k = 0; k < 3; k++){ lo[k] = 3.0e38f; hi[k] = -3.0e38f; }
    bool any = false;
    if (d.boundsMode == particles::BoundsMode::Authored){
        // the authored box, in the emitter's space
        const float c[3] = {d.boundsCenter.x, d.boundsCenter.y, d.boundsCenter.z};
        const float h[3] = {d.boundsSize.x * 0.5f, d.boundsSize.y * 0.5f, d.boundsSize.z * 0.5f};
        const float* e = state.transform;
        for (int corner = 0; corner < 8; corner++){
            const float p[3] = {c[0] + ((corner & 1) ? h[0] : -h[0]), c[1] + ((corner & 2) ? h[1] : -h[1]), c[2] + ((corner & 4) ? h[2] : -h[2])};
            for (int k = 0; k < 3; k++){
                const float w = e[k] * p[0] + e[4 + k] * p[1] + e[8 + k] * p[2] + e[12 + k];
                lo[k] = std::min(lo[k], w);
                hi[k] = std::max(hi[k], w);
            }
        }
        any = true;
    }
    // the authored box answers for this emitter only: its children keep their own particles' box
    addEmitterBounds(state.runtime, d.boundsMode != particles::BoundsMode::Authored, lo, hi, any);
    // a world-space emitter still emitting leaves its particles behind: the box holds where it is
    // now as well, so a camera that sees the emitter sees the system (its culling would pause it
    // at its old particles otherwise)
    if (any && d.boundsMode != particles::BoundsMode::Authored && d.simulationSpace == particles::SimulationSpace::World && state.runtime.isEmitting()){
        for (int k = 0; k < 3; k++){
            lo[k] = std::min(lo[k], state.transform[12 + k]);
            hi[k] = std::max(hi[k], state.transform[12 + k]);
        }
    }
    if (!any){
        state.hasBounds = false;
        return;
    }
    std::memcpy(state.boundsMin, lo, sizeof(lo));
    std::memcpy(state.boundsMax, hi, sizeof(hi));
    state.hasBounds = true;
}

float ParticleSubsystem::significanceOf(const particles::ParticleSystemState& state, float& cameraDistance) const{
    cameraDistance = 0.0f;
    const Entity cameraEntity = scene->getCamera();
    const Transform* cameraTransform = scene->findComponent<Transform>(cameraEntity);
    const CameraComponent* camera = scene->findComponent<CameraComponent>(cameraEntity);
    if (!cameraTransform || !camera)
        return 1.0f;
    const Vector3 center = state.hasBounds ? Vector3((state.boundsMin[0] + state.boundsMax[0]) * 0.5f, (state.boundsMin[1] + state.boundsMax[1]) * 0.5f,
                                                     (state.boundsMin[2] + state.boundsMax[2]) * 0.5f)
                                           : Vector3(state.transform[12], state.transform[13], state.transform[14]);
    cameraDistance = (center - cameraTransform->worldPosition).length();
    if (!state.hasBounds)
        return 1.0f;
    const float radius = 0.5f * Vector3(state.boundsMax[0] - state.boundsMin[0], state.boundsMax[1] - state.boundsMin[1],
                                        state.boundsMax[2] - state.boundsMin[2]).length();
    if (camera->type != CameraType::CAMERA_PERSPECTIVE)
        return 1.0f;
    const float view = std::max(cameraDistance, 0.001f) * 2.0f * std::tan(camera->yfov * 0.5f);
    return std::clamp(2.0f * radius / std::max(view, 0.001f), 0.0f, 1.0f);
}

void ParticleSubsystem::playSounds(particles::EmitterRuntime& runtime, const Vector3& emitterPosition){
    // the tree's: a child's bursts are in its own document, its entries' in its parent's
    for (size_t c = 0; c < runtime.childCount(); c++){
        if (particles::EmitterRuntime* child = runtime.child(c))
            playSounds(*child, emitterPosition);
    }
#if JASPERENGINE_SOUND_LAYER
    // free voices live in the sound layer (S34's soundlayer module): a build without it drops the events
    const particles::CompiledEffect* effect = runtime.effect();
    if (runtime.soundEvents().empty() || !effect)
        return;
    const particles::ParticleEffectDocument& d = effect->document;
    for (const particles::ParticleSoundEvent& event : runtime.soundEvents()){
        const std::string* path = nullptr;
        const std::string* guid = nullptr;
        switch (event.source){
            case particles::ParticleSoundEvent::Source::Burst:
                if (event.index < d.emission.bursts.size()){ path = &d.emission.bursts[event.index].soundEvent; guid = &d.emission.bursts[event.index].soundEventGuid; }
                break;
            case particles::ParticleSoundEvent::Source::SubEmitter:
                if (event.index < d.subEmitters.size()){ path = &d.subEmitters[event.index].soundEvent; guid = &d.subEmitters[event.index].soundEventGuid; }
                break;
            case particles::ParticleSoundEvent::Source::Trigger:
                if (event.index < d.triggers.size()){ path = &d.triggers[event.index].soundEvent; guid = &d.triggers[event.index].soundEventGuid; }
                break;
        }
        if (!path || path->empty())
            continue;
        PlayOptions options;
        options.scene = scene;
        options.position = event.atEmitter ? emitterPosition : Vector3(event.position[0], event.position[1], event.position[2]);
        AudioSystem::playFree(guid->empty() ? *path : *guid, options, "particles");
    }
#endif
    runtime.takeSoundEvents();
}

void ParticleSubsystem::dispatchEvents(ParticleSystemComponent& particles){
    particles::ParticleSystemState& state = *particles.state;
    if (particles.onCollision.hasSubscribers()){
        const auto events = state.runtime.collisionEvents();
        if (!events.empty()){
            collisionBatch.clear();
            for (const particles::CollisionEvent& e : events)
                collisionBatch.push_back({point(e.position), point(e.normal), point(e.velocity), e.particleId, e.killed});
            particles.onCollision.call(collisionBatch);
        }
    }
    if (particles.onParticleDeath.hasSubscribers()){
        const auto events = state.runtime.deathEvents();
        if (!events.empty()){
            deathBatch.clear();
            for (const particles::ParticleDeathEvent& e : events)
                deathBatch.push_back({point(e.position), point(e.velocity), e.particleId});
            particles.onParticleDeath.call(deathBatch);
        }
    }
    if (particles.onSubEmit.hasSubscribers()){
        const auto events = state.runtime.subEmitEvents();
        if (!events.empty()){
            static const char* const triggers[] = {"birth", "death", "collision", "trigger"};
            subEmitBatch.clear();
            for (const particles::SubEmitEvent& e : events)
                subEmitBatch.push_back({point(e.position), (int)e.entry, (int)e.count, triggers[(int)e.trigger]});
            particles.onSubEmit.call(subEmitBatch);
        }
    }
}

namespace {

    // the frame stats (main thread): simulation time and alive particles since the last take
    double frameSimulationSeconds = 0.0;
    size_t frameAlive = 0;

}

double ParticleSubsystem::takeFrameSimulation(size_t* alive){
    const double ms = frameSimulationSeconds * 1000.0;
    if (alive) *alive = frameAlive;
    frameSimulationSeconds = 0.0;
    frameAlive = 0;
    return ms;
}

void ParticleSubsystem::update(double dt){
    auto systems = scene->getComponentArray<ParticleSystemComponent>();
    // a scene without particle systems pays nothing more (R26)
    if (systems->size() == 0)
        return;
    // Edit mode (the editor pauses the system): the effects bind so the views show their
    // state; only the editor's preview simulates
    if (paused){
        for (size_t i = 0; i < systems->size(); i++){
            ParticleSystemComponent& particles = systems->getComponentFromIndex(i);
            if (particles.needReload || particles.exposedChanged || !particles.state || subEmittersOutOfDate(particles))
                ensureEffect(systems->getEntity(i), particles);
        }
        return;
    }

    // the frame's render stats start over (RenderSystem adds its draws to them)
    for (size_t i = 0; i < systems->size(); i++){
        ParticleSystemComponent& particles = systems->getComponentFromIndex(i);
        if (particles.state){
            particles.state->renderMicros = 0.0;
            particles.state->drawnViews = 0;
            particles.state->sortedViews = 0;
        }
    }

    gatherFields();
    gatherTerrains();

    tasks.clear();
    taskEntities.clear();
    const uint64_t frame = SystemRender::getFrameCount();
    const double unscaledDt = Engine::getUnscaledDeltatime();
    for (size_t i = 0; i < systems->size(); i++){
        ParticleSystemComponent& particles = systems->getComponentFromIndex(i);
        const Entity entity = systems->getEntity(i);
        if (!scene->isEntityActiveInHierarchy(entity)){
            // a deactivated GameObject stops and clears its system (Unity); Play On Awake plays it
            // again when it comes back. Its stop action does not run: nothing finished
            if (particles.state && (particles.state->started || particles.state->runtime.isAlive())){
                particles.state->runtime.stop(true);
                particles.state->started = false;
                particles.state->running = false;
            }
            continue;
        }
        if (!particles.enabled)
            continue;
        Transform* transform = scene->findComponent<Transform>(entity);
        if (!transform)
            continue;
        if (!ensureEffect(entity, particles))
            continue;
        particles::ParticleSystemState& state = *particles.state;
        if (!state.started){
            state.started = true;
            // Play On Awake is a start: the effect's Max Instances decides (R3)
            if (particles.playOnAwake && admit(entity, particles)){
                state.runtime.play();
                state.running = true;
            }
        }
        particles::EmitterTask task;
        task.runtime = &state.runtime;

        const particles::ParticleEffectDocument& d = state.effect->document;
        float cameraDistance = 0.0f;
        state.significance = significanceOf(state, cameraDistance);
        task.priority = d.priority;
        task.significance = state.significance;
        // distance LOD: the emission over the camera distance, culled past the far end
        bool inRange = true;
        if (d.lod.enabled){
            const float t = d.lod.maxDistance > 0.0f ? cameraDistance / d.lod.maxDistance : 0.0f;
            inRange = t <= 1.0f;
            task.input.emissionScale = std::max(0.0f, d.lod.emissionScale.evaluate(std::min(t, 1.0f), 0.5f));
        }
        // a camera saw it last frame (a new system counts as seen until it has bounds; so does
        // an empty one: nothing of it is drawn to be seen, and its old bounds would hold it
        // paused for good once stopped and cleared)
        const bool visible = inRange && (!state.hasBounds || (state.runtime.totalCount() == 0 && !state.runtime.isAnalytic()) || frame <= state.visibleFrame + 1);
        uint32_t maxTicks = particles::kMaxTicksPerFrame;
        // Unscaled Time (the effect's or the component's): Time.timeScale does not slow it (UI,
        // pause menus)
        // (a hit-stop freezes the scaled ones, except a Hit Stop Exempt GameObject's, S48)
        const double frameDt = (d.useUnscaledTime || particles.useUnscaledTime) ? unscaledDt : pixelart::HitStop::deltaFor(scene, entity, dt);
        task.dt = particles::cullingStep(d.cullingMode, d.looping, visible, frameDt, d.tickRate, state.cull, maxTicks);
        task.maxTicks = maxTicks;
        state.culled = !visible;
        if (task.dt <= 0.0){
            // paused by its culling (or a time scale of 0): nothing to simulate this frame (R15: a
            // culled emitter is nearly free); what a trigger asked to play plays now. A moved
            // world-space emitter's box follows it, so the cameras test where it is now
            if (d.simulationSpace == particles::SimulationSpace::World && state.hasBounds){
                float now[16];
                copyMatrix(transform->modelMatrix, now);
                if (std::memcmp(now, state.transform, sizeof(now)) != 0){
                    std::memcpy(state.transform, now, sizeof(now));
                    updateBounds(state);
                }
            }
            state.ticks = 0;
            playSounds(state.runtime, transform->worldPosition);
            continue;
        }
        prepareInput(entity, particles, *transform, task.input);
        tasks.push_back(task);
        taskEntities.push_back(entity);
    }
    if (tasks.empty()){
        checkStopActions();
        return;
    }

#ifdef JASPERENGINE_PHYSICS_3D
    // world collisions query Jolt from the workers: never while it steps
    if (scene->getSystem<PhysicsSystem>()->isSteppingWorld3D()){
        Log::error("[Particles] the physics world is stepping: the particle simulation waits for the next frame");
        for (size_t t = 0; t < tasks.size(); t++){
            ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(taskEntities[t]);
            playSounds(particles.state->runtime, scene->getComponent<Transform>(taskEntities[t]).worldPosition);
        }
        return;
    }
#endif
    const auto simulateStart = std::chrono::steady_clock::now();
    world.simulate(tasks, &jobs::system());
    frameSimulationSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - simulateStart).count();

    const double perEmitter = world.stats().simulateMicros / (double)tasks.size();
    for (size_t t = 0; t < tasks.size(); t++){
        const Entity entity = taskEntities[t];
        ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(entity);
        particles::ParticleSystemState& state = *particles.state;
        state.ticks = tasks[t].ticks;
        state.budget = tasks[t].budget;
        state.emissionScale = tasks[t].emissionScale;
        state.simulateMicros = perEmitter;
        frameAlive += state.runtime.totalCount();
        updateBounds(state);
        dispatchEvents(particles);
        playSounds(state.runtime, scene->getComponent<Transform>(entity).worldPosition);
    }
    checkStopActions();
}

// the stop actions of the systems that have finished (this frame, or stopped by a script since
// the last one): after the events, outside the loops over the component arrays
void ParticleSubsystem::checkStopActions(){
    auto systems = scene->getComponentArray<ParticleSystemComponent>();
    for (size_t i = 0; i < systems->size(); i++){
        ParticleSystemComponent& particles = systems->getComponentFromIndex(i);
        if (!particles.state || !particles.state->effect)
            continue;
        particles::ParticleSystemState& state = *particles.state;
        const bool runningNow = state.runtime.state() != particles::PlayState::Stopped || state.runtime.isAlive();
        if (state.running && !runningNow)
            queueStopAction(systems->getEntity(i), state);
        state.running = runningNow;
    }
    runStopActions();
}

void ParticleSubsystem::queueStopAction(Entity entity, particles::ParticleSystemState& state){
    if (state.effect->program.stopAction == particles::StopAction::None)
        return;
    if (std::find(stopActions.begin(), stopActions.end(), entity) == stopActions.end())
        stopActions.push_back(entity);
}

void ParticleSubsystem::runStopActions(){
    if (stopActions.empty())
        return;
    // a callback can play a system again, deactivate or destroy others: a copy, each checked
    std::vector<Entity> entities;
    entities.swap(stopActions);
    for (Entity entity : entities){
        if (!scene->isEntityCreated(entity))
            continue;
        ParticleSystemComponent* particles = scene->findComponent<ParticleSystemComponent>(entity);
        if (!particles || !particles->state || !particles->state->effect)
            continue;
        // played again meanwhile: nothing has stopped any more
        if (particles->state->runtime.state() != particles::PlayState::Stopped)
            continue;
        switch (particles->state->effect->program.stopAction){
            case particles::StopAction::None:
                break;
            case particles::StopAction::Disable:
                scene->setEntityActive(entity, false);
                break;
            case particles::StopAction::Destroy:
                ObjectManager::destroy(scene, entity, 0.0f);
                break;
            case particles::StopAction::Callback:
                ScriptMessages::send(scene, entity, ScriptMessage::ParticleSystemStopped, nullptr,
                                     [](ScriptBase& script){ script.onParticleSystemStopped(); });
                break;
        }
    }
    // (a callback that queued more: they run next frame)
    if (stopActions.capacity() < entities.capacity())
        stopActions.reserve(entities.capacity());
}
