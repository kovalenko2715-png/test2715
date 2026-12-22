// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxSystem.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "camera/CameraShake.h"
#include "camera/ShakePreset.h"
#include "component/CameraComponent.h"
#include "component/SimulationCullingComponent.h"
#include "component/SplineComponent.h"
#include "component/Transform.h"
#include "component/VisualEffectComponent.h"
#include "manager/ObjectManager.h"
#include "math/AABB.h"
#include "pixelart/HitStop.h"
#include "spline/SplineData.h"
#include "subsystem/RenderSystem.h"
#if defined(JASPERENGINE_SOUND_LAYER) && JASPERENGINE_SOUND_LAYER
#include "object/sound/Audio.h"
#include "subsystem/AudioSystem.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

using namespace jasperengine;

namespace {

    float vfxReduceFlashing = 1.0f;

    void vfxDefaultShake(Scene*, const vfx::VfxShakeStart& shake){
        // reused (main thread): a shake's start copies no name or preset once their storage fits
        static ShakeSource source;
        if (shake.preset.empty()){
            source.name = "(table)";
            source.inlinePreset = true;
            source.preset = camera::makeEnvelopeShakePreset(shake.amplitude, shake.frequency, shake.duration, shake.envelope);
        }else{
            source.name = shake.preset;
            source.inlinePreset = false;
        }
        // R34: Radius scales the shake by the shaker camera's distance to the instance
        if (shake.radius > 0.0f) CameraShake::shakeAt(shake.position, shake.radius, source);
        else CameraShake::shake(source);
    }

    void vfxDefaultSound(Scene* scene, const std::string& sound, const Vector3& position){
#if defined(JASPERENGINE_SOUND_LAYER) && JASPERENGINE_SOUND_LAYER
        PlayOptions options;
        options.scene = scene;
        options.position = position;
        AudioSystem::playFree(sound, options, "vfx");
#else
        // R38: free voices live in the sound layer; a player without it skips the sound
        (void)scene;
        (void)position;
        static bool said = false;
        if (!said){
            said = true;
            Log::warn("Visual Effect marker sound '%s' (and every later one) skipped: this player has no soundlayer module", sound.c_str());
        }
#endif
    }

    VfxSystem::Services& vfxServices(){
        static VfxSystem::Services services = VfxSystem::defaultServices();
        return services;
    }

    // splitmix64: a well-spread seed per play from a running state
    uint32_t vfxSplitMix(uint64_t& state){
        uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        const uint32_t seed = (uint32_t)((z ^ (z >> 31)) & 0xffffffffu);
        return seed == 0 ? 1u : seed;
    }

    Vector3 vfxOrigin(const Matrix4& world){
        return world * Vector3(0.0f, 0.0f, 0.0f);
    }

    // the system's playback of a VisualEffectComponent's enums
    vfx::LoopMode vfxLoopOf(VisualEffectLoop loop){
        switch (loop){
            case VisualEffectLoop::On: return vfx::LoopMode::On;
            case VisualEffectLoop::Off: return vfx::LoopMode::Off;
            case VisualEffectLoop::Asset: break;
        }
        return vfx::LoopMode::Asset;
    }

    vfx::RenderMode vfxRenderModeOf(VisualEffectRenderMode mode){
        switch (mode){
            case VisualEffectRenderMode::Baked: return vfx::RenderMode::Baked;
            case VisualEffectRenderMode::Auto: return vfx::RenderMode::Auto;
            case VisualEffectRenderMode::Live: break;
        }
        return vfx::RenderMode::Live;
    }

    // the effect's first path id (a spawn's from/to without a path name)
    const std::string* vfxFirstPath(const vfx::VfxInstance& instance){
        const std::shared_ptr<vfx::VfxEffectAsset>& effect = instance.effect();
        if (!effect || effect->document().paths.empty()) return nullptr;
        return &effect->document().paths.entries().front().id;
    }

}

// ==================================================================== services

VfxSystem::Services VfxSystem::defaultServices(){
    Services services;
    services.createInstance = &vfx::VfxInstance::create;
    services.loadEffect = [](const std::string& path, std::string* error){ return vfx::VfxEffectAsset::acquire(path, error); };
    services.warmUp = &vfx::requestWarmUp;
    services.startShake = &vfxDefaultShake;
    services.playSound = &vfxDefaultSound;
    return services;
}

void VfxSystem::setServices(const Services& services){
    vfxServices() = services;
}

const VfxSystem::Services& VfxSystem::getServices(){
    return vfxServices();
}

void VfxSystem::setReduceFlashing(float scale){
    vfxReduceFlashing = std::isfinite(scale) ? std::clamp(scale, 0.0f, 1.0f) : 1.0f;
}

float VfxSystem::getReduceFlashing(){
    return vfxReduceFlashing;
}

// ==================================================================== handles

bool VfxSpawnHandle::isValid() const{
    return generation != 0 && scene && !sceneLifetime.expired();
}

bool VfxSpawnHandle::isPlaying() const{
    if (!isValid()) return false;
    std::shared_ptr<VfxSystem> system = scene->findSystem<VfxSystem>();
    return system && system->isSpawnPlaying(slot, generation);
}

double VfxSpawnHandle::getTime() const{
    if (!isValid()) return 0.0;
    std::shared_ptr<VfxSystem> system = scene->findSystem<VfxSystem>();
    return system ? system->getSpawnTime(slot, generation) : 0.0;
}

void VfxSpawnHandle::stop(){
    if (!isValid()) return;
    if (std::shared_ptr<VfxSystem> system = scene->findSystem<VfxSystem>()) system->stopSpawn(slot, generation);
}

// ==================================================================== lifetime

VfxSystem::VfxSystem(Scene* scene): SubSystem(scene){
    // the same stream of seeds on every run: two runs of a scene play the same "random" seeds
    seedState = 0x5EED5EEDull;
    // only a Visual Effect's removal reaches onComponentRemoved (registered in every build)
    declareHookType(scene->getComponentId<VisualEffectComponent>());
}

VfxSystem::~VfxSystem() = default;

void VfxSystem::load(){
}

void VfxSystem::draw(){
}

void VfxSystem::destroy(){
    // the scene's end or a view loss: RenderSystem must not read our items any more; they come
    // back with the next update
    setRegistered(false);
    items.clear();
}

void VfxSystem::onComponentRemoved(Entity entity, ComponentId componentId){
    if (componentId != scene->getComponentId<VisualEffectComponent>())
        return;
    // its queue item points at the instance freed below; RenderSystem may still draw this frame
    items.erase(std::remove_if(items.begin(), items.end(), [entity](const vfx::VfxQueueItem& item) { return item.owner == entity; }), items.end());
    components.erase(entity);
}

void VfxSystem::setRegistered(bool on){
    if (on == registered) return;
    std::shared_ptr<RenderSystem> render = scene->findSystem<RenderSystem>();
    if (!render) return;
    if (on){
        render->setVfxQueueSource(this);
    }else if (render->getVfxQueueSource() == this){
        render->setVfxQueueSource(nullptr);
    }
    registered = on;
}

const std::vector<vfx::VfxQueueItem>& VfxSystem::vfxQueueItems() const{
    return items;
}

bool VfxSystem::mayDrawImpactFrames() const{
    return impactFrames;
}

void VfxSystem::clearSubscriptions(){
    for (auto& entry : components) entry.second.forEachEvent([](auto& event) { event.clear(); });
}

void VfxSystem::removeSubscriptionsByTag(const std::string& substring){
    for (auto& entry : components) entry.second.forEachEvent([&substring](auto& event) { event.removeByTagSubstring(substring); });
}

// ==================================================================== binding

VfxSystem::VfxComponentState* VfxSystem::stateOf(Entity entity){
    auto it = components.find(entity);
    return it != components.end() ? &it->second : nullptr;
}

const VfxSystem::VfxComponentState* VfxSystem::stateOf(Entity entity) const{
    auto it = components.find(entity);
    return it != components.end() ? &it->second : nullptr;
}

std::shared_ptr<vfx::VfxEffectAsset> VfxSystem::loadEffect(const std::string& path){
    std::string error;
    std::shared_ptr<vfx::VfxEffectAsset> effect = vfxServices().loadEffect ? vfxServices().loadEffect(path, &error) : nullptr;
    if (!effect){
        Log::error("Visual Effect '%s' does not load: %s", path.c_str(), error.empty() ? "no such file" : error.c_str());
        return nullptr;
    }
    // R56: its first load requests its shader variants, so its first play does not wait on them
    auto known = knownEffects.find(path);
    if (known == knownEffects.end()) known = knownEffects.emplace(path, KnownEffect()).first;
    if (known->second.effect.lock() != effect || known->second.revision != effect->revision()) noteEffect(path, effect, known->second);
    return effect;
}

void VfxSystem::noteEffect(const std::string& path, const std::shared_ptr<vfx::VfxEffectAsset>& effect, KnownEffect& known){
    known.effect = effect;
    known.revision = effect->revision();
    PendingWarmUp pending;
    vfx::collectShaderKeys(effect->document(), false, pending.keys, effect->hasCurrentBake());
    vfx::collectShaderKeys(effect->document(), true, pending.keys, effect->hasCurrentBake());
    if (!pending.keys.empty()) warmUps[path] = std::move(pending);
    known.impactFrames = (vfx::documentScreenFeatures(effect->document()) & vfx::ScreenFeature_Impact) != 0;
    impactFrames = false;
    for (const auto& entry : knownEffects) impactFrames = impactFrames || entry.second.impactFrames;
}

void VfxSystem::refreshKnownEffects(){
    // a revision compare per effect a frame; the work only when one changed (a hot reload)
    for (auto& entry : knownEffects){
        std::shared_ptr<vfx::VfxEffectAsset> effect = entry.second.effect.lock();
        if (effect && effect->revision() != entry.second.revision) noteEffect(entry.first, effect, entry.second);
    }
}

void VfxSystem::runWarmUps(){
    if (warmUps.empty() || !vfxServices().warmUp) return;
    for (auto it = warmUps.begin(); it != warmUps.end();){
        if (vfxServices().warmUp(it->second.keys) == 0) it = warmUps.erase(it);
        else ++it;
    }
}

uint32_t VfxSystem::nextSeed(){
    return vfxSplitMix(seedState);
}

void VfxSystem::startPlay(vfx::VfxInstance& instance, uint32_t fixedSeed, bool autoSeed){
    // R32: Auto Random Seed gives each play a new seed; a fixed one repeats; 0 is the document's
    if (autoSeed){
        instance.setSeed(nextSeed());
    }else if (fixedSeed != 0){
        instance.setSeed(fixedSeed);
    }else if (instance.effect()){
        instance.setSeed(instance.effect()->document().seed);
    }
    instance.restart();
}

void VfxSystem::applyOverride(vfx::VfxInstance& instance, const VisualEffectOverride& entry){
    if (entry.type == "color") instance.setColor(entry.name, entry.color);
    else if (entry.type == "gradient") instance.setGradient(entry.name, entry.gradient);
    else instance.setFloat(entry.name, entry.value);
}

bool VfxSystem::splineToWorld(Entity splineEntity, spline::SplineData& out, uint64_t* version, Matrix4* matrix){
    if (splineEntity == NULL_ENTITY || !scene->isEntityCreated(splineEntity) || !scene->isComponentRegistered<SplineComponent>())
        return false;
    const SplineComponent* source = scene->findComponent<SplineComponent>(splineEntity);
    const Transform* transform = scene->findComponent<Transform>(splineEntity);
    if (!source || !transform || source->spline.knotCount() < spline::SplineData::MIN_KNOTS) return false;
    if (version) *version = source->spline.version();
    if (matrix) *matrix = transform->modelMatrix;
    // the knots in world space: positions as points, handles as directions (no translation),
    // written in place so `out` keeps its storage (the source's radii are already clamped)
    const Matrix4& world = transform->modelMatrix;
    const Vector3 origin = world * Vector3(0.0f, 0.0f, 0.0f);
    std::vector<spline::SplineKnot>& knots = out.editableKnots();
    knots.assign(source->spline.knots().begin(), source->spline.knots().end());
    for (spline::SplineKnot& knot : knots){
        knot.position = world * knot.position;
        knot.tangentIn = (world * knot.tangentIn) - origin;
        knot.tangentOut = (world * knot.tangentOut) - origin;
    }
    out.markDirty();
    out.setType(source->spline.type());
    out.setClosed(source->spline.closed());
    out.setUpAxis(source->spline.upAxis());
    return true;
}

void VfxSystem::applyBindings(const std::vector<VisualEffectPathBinding>& paths, vfx::VfxInstance& instance, Bound& bound, bool force){
    // an Endpoints binding's points: world points, or its From / To Objects' transforms applied to
    // them (docs/specs/particle-limits-paths-skinned-shape.md R7)
    auto endpoint = [this](Entity object, const Vector3& point){
        if (object != NULL_ENTITY && scene->isEntityCreated(object)){
            if (const Transform* t = scene->findComponent<Transform>(object))
                return t->modelMatrix * point;
        }
        return point;
    };
    bool changed = force || paths != bound.paths;
    // one that follows a GameObject is sent again when the GameObject moved
    for (size_t i = 0; i < paths.size() && !changed; i++){
        if (paths[i].mode != VisualEffectPathMode::Endpoints || i >= bound.endpointFrom.size()) continue;
        if (paths[i].fromObject == NULL_ENTITY && paths[i].toObject == NULL_ENTITY) continue;
        changed = !(endpoint(paths[i].fromObject, paths[i].from) == bound.endpointFrom[i]) || !(endpoint(paths[i].toObject, paths[i].to) == bound.endpointTo[i]);
    }
    // a Spline binding follows its spline: sent again when the spline or its GameObject moved
    if (!changed){
        for (size_t i = 0; i < paths.size() && !changed; i++){
            if (paths[i].mode != VisualEffectPathMode::Spline || i >= bound.splineVersions.size()) continue;
            const SplineComponent* source = scene->isComponentRegistered<SplineComponent>() && scene->isEntityCreated(paths[i].spline)
                                            ? scene->findComponent<SplineComponent>(paths[i].spline) : nullptr;
            const Transform* transform = source ? scene->findComponent<Transform>(paths[i].spline) : nullptr;
            if (source && transform && (source->spline.version() != bound.splineVersions[i] || !(transform->modelMatrix == bound.splineMatrices[i])))
                changed = true;
        }
    }
    if (!changed) return;
    for (const VisualEffectPathBinding& old : bound.paths){
        instance.clearPath(old.path);
    }
    bound.paths = paths;
    bound.splineVersions.assign(paths.size(), 0);
    bound.splineMatrices.assign(paths.size(), Matrix4());
    bound.endpointFrom.assign(paths.size(), Vector3(0.0f, 0.0f, 0.0f));
    bound.endpointTo.assign(paths.size(), Vector3(0.0f, 0.0f, 0.0f));
    for (size_t i = 0; i < paths.size(); i++){
        const VisualEffectPathBinding& binding = paths[i];
        switch (binding.mode){
            case VisualEffectPathMode::Authored:
                break;
            case VisualEffectPathMode::Endpoints:
                bound.endpointFrom[i] = endpoint(binding.fromObject, binding.from);
                bound.endpointTo[i] = endpoint(binding.toObject, binding.to);
                instance.setPathEndpoints(binding.path, bound.endpointFrom[i], bound.endpointTo[i]);
                break;
            case VisualEffectPathMode::Spline:
                if (splineToWorld(binding.spline, splineScratch, &bound.splineVersions[i], &bound.splineMatrices[i]))
                    instance.setPathSpline(binding.path, splineScratch);
                break;
        }
    }
}

vfx::VfxInstance* VfxSystem::ensureInstance(Entity entity, VisualEffectComponent& component, VfxComponentState& state){
    if (!state.instance){
        if (!vfxServices().createInstance) return nullptr;
        state.instance = vfxServices().createInstance();
        if (!state.instance) return nullptr;
    }
    bindComponent(entity, component, state);
    return state.instance && state.instance->effect() ? state.instance.get() : nullptr;
}

void VfxSystem::bindComponent(Entity entity, VisualEffectComponent& component, VfxComponentState& state){
    vfx::VfxInstance& instance = *state.instance;
    Bound& bound = state.bound;
    bool rebound = false;
    if (component.effect.path != bound.effectPath){
        bound.effectPath = component.effect.path;
        instance.setEffect(bound.effectPath.empty() ? nullptr : loadEffect(bound.effectPath));
        // a new effect knows none of the old one's values
        bound.overrides.clear();
        bound.paths.clear();
        bound.loop = -1;
        bound.renderMode = -1;
        rebound = true;
        if (state.playing && instance.effect()) startPlay(instance, component.seed, component.autoRandomSeed);
    }
    if (!instance.effect()) return;
    if (bound.loop != (int)component.loop){
        bound.loop = (int)component.loop;
        instance.setLoop(vfxLoopOf(component.loop));
    }
    if (bound.renderMode != (int)component.renderMode){
        bound.renderMode = (int)component.renderMode;
        instance.setRenderMode(vfxRenderModeOf(component.renderMode));
    }
    // R30, AC49: an override reaches the instance as a value, never a new effect
    if (rebound || component.overrides != bound.overrides){
        instance.clearOverrides();
        for (const VisualEffectOverride& entry : component.overrides) applyOverride(instance, entry);
        bound.overrides = component.overrides;
    }
    applyBindings(component.paths, instance, bound, rebound);
    component.needUpdate = false;
    (void)entity;
}

// ==================================================================== a component's playback

void VfxSystem::play(Entity entity){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    if (!component) return;
    VfxComponentState& state = components[entity];
    // bound before it counts as playing, so binding the effect does not start a play of its own
    vfx::VfxInstance* instance = ensureInstance(entity, *component, state);
    state.started = true;
    state.playing = true;
    state.paused = false;
    state.finishedSent = false;
    if (instance) startPlay(*instance, component->seed, component->autoRandomSeed);
}

void VfxSystem::pause(Entity entity){
    if (VfxComponentState* state = stateOf(entity)) state->paused = true;
}

void VfxSystem::stop(Entity entity){
    VfxComponentState* state = stateOf(entity);
    if (!state) return;
    state->playing = false;
    state->paused = false;
    state->started = true;
}

void VfxSystem::seek(Entity entity, double seconds){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    if (!component) return;
    VfxComponentState& state = components[entity];
    // R26, R33: a seek fires no marker
    if (vfx::VfxInstance* instance = ensureInstance(entity, *component, state)) instance->setTime(std::max(0.0, seconds));
    if (paused) state.editShown = true;
}

bool VfxSystem::isPlaying(Entity entity) const{
    const VfxComponentState* state = stateOf(entity);
    return state && state->playing && !state->paused;
}

bool VfxSystem::isPaused(Entity entity) const{
    const VfxComponentState* state = stateOf(entity);
    return state && state->paused;
}

double VfxSystem::getTime(Entity entity) const{
    const VfxComponentState* state = stateOf(entity);
    return state && state->instance ? state->instance->time() : 0.0;
}

double VfxSystem::getDuration(Entity entity){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    if (!component) return 0.0;
    vfx::VfxInstance* instance = ensureInstance(entity, *component, components[entity]);
    return instance ? instance->duration() : 0.0;
}

bool VfxSystem::setFloat(Entity entity, const std::string& name, float value){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    vfx::VfxInstance* instance = component ? ensureInstance(entity, *component, components[entity]) : nullptr;
    return instance && instance->setFloat(name, value);
}

bool VfxSystem::setColor(Entity entity, const std::string& name, const Vector4& rgba){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    vfx::VfxInstance* instance = component ? ensureInstance(entity, *component, components[entity]) : nullptr;
    return instance && instance->setColor(name, rgba);
}

bool VfxSystem::setGradient(Entity entity, const std::string& name, const Gradient& gradient){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    vfx::VfxInstance* instance = component ? ensureInstance(entity, *component, components[entity]) : nullptr;
    return instance && instance->setGradient(name, gradient);
}

bool VfxSystem::setPathEndpoints(Entity entity, const std::string& path, const Vector3& from, const Vector3& to){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    vfx::VfxInstance* instance = component ? ensureInstance(entity, *component, components[entity]) : nullptr;
    return instance && instance->setPathEndpoints(path, from, to);
}

bool VfxSystem::setPathSpline(Entity entity, const std::string& path, Entity splineEntity){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    vfx::VfxInstance* instance = component ? ensureInstance(entity, *component, components[entity]) : nullptr;
    return instance && splineToWorld(splineEntity, splineScratch, nullptr, nullptr) && instance->setPathSpline(path, splineScratch);
}

bool VfxSystem::clearPath(Entity entity, const std::string& path){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    vfx::VfxInstance* instance = component ? ensureInstance(entity, *component, components[entity]) : nullptr;
    return instance && instance->clearPath(path);
}

FunctionSubscribe<void()>* VfxSystem::getOnFinished(Entity entity){
    if (!scene->findComponent<VisualEffectComponent>(entity)) return nullptr;
    return &components[entity].onFinished;
}

FunctionSubscribe<void(const std::string&)>* VfxSystem::getOnMarker(Entity entity, const std::string& marker){
    if (!scene->findComponent<VisualEffectComponent>(entity)) return nullptr;
    return &components[entity].onMarker[marker];
}

vfx::VfxInstance* VfxSystem::getInstance(Entity entity){
    VfxComponentState* state = stateOf(entity);
    return state ? state->instance.get() : nullptr;
}

// ==================================================================== the editor's preview

void VfxSystem::previewPlay(Entity entity){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    if (!component) return;
    VfxComponentState& state = components[entity];
    state.previewing = true;
    state.editShown = true;
    if (vfx::VfxInstance* instance = ensureInstance(entity, *component, state)) startPlay(*instance, component->seed, component->autoRandomSeed);
}

void VfxSystem::previewSeek(Entity entity, double seconds){
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    if (!component) return;
    VfxComponentState& state = components[entity];
    // a scrub holds the instance at that time: it stops advancing
    state.previewing = false;
    state.editShown = true;
    if (vfx::VfxInstance* instance = ensureInstance(entity, *component, state)) instance->setTime(std::max(0.0, seconds));
}

void VfxSystem::previewStop(Entity entity){
    VfxComponentState* state = stateOf(entity);
    if (!state) return;
    state->previewing = false;
    state->editShown = false;
}

bool VfxSystem::isPreviewing(Entity entity) const{
    const VfxComponentState* state = stateOf(entity);
    return state && state->previewing;
}

// ==================================================================== spawns

VfxSpawnHandle VfxSystem::spawn(const std::string& asset, const VfxSpawnOptions& options){
    VfxSpawnHandle handle;
    if (asset.empty()) return handle;
    uint32_t index = UINT32_MAX;
    // R31: an instance that played this effect before is reused as it is (no allocation, no load)
    auto free = freeByAsset.find(asset);
    if (free != freeByAsset.end() && !free->second.empty()){
        index = free->second.back();
        free->second.pop_back();
    }
    if (index == UINT32_MAX){
        std::shared_ptr<vfx::VfxEffectAsset> effect = loadEffect(asset);
        if (!effect || !vfxServices().createInstance) return handle;
        index = (uint32_t)spawns.size();
        spawns.emplace_back();
        SpawnSlot& slot = spawns[index];
        slot.instance = vfxServices().createInstance();
        if (!slot.instance){
            spawns.pop_back();
            return handle;
        }
        madeSpawnInstances++;
        slot.asset = asset;
        slot.instance->setEffect(effect);
    }
    SpawnSlot& slot = spawns[index];
    vfx::VfxInstance& instance = *slot.instance;
    slot.alive = true;
    slot.generation = slot.generation + 1 == 0 ? 1 : slot.generation + 1;
    slot.parent = options.parent != NULL_ENTITY && scene->isEntityCreated(options.parent) ? options.parent : NULL_ENTITY;
    slot.exempt = options.exemptFromHitStop;
    slot.local = Matrix4::composeTRS(options.position, options.rotation, options.scale);
    liveSpawns++;

    instance.setLoop(vfx::LoopMode::Asset);
    instance.clearOverrides();
    for (const VisualEffectOverride& entry : options.overrides) applyOverride(instance, entry);
    if (const std::string* first = vfxFirstPath(instance)){
        // the previous play's binding goes with it
        for (const auto& path : instance.effect()->document().paths.entries()) instance.clearPath(path.id);
        if (options.hasEndpoints) instance.setPathEndpoints(options.path.empty() ? *first : options.path, options.from, options.to);
    }
    Matrix4 world = slot.local;
    if (slot.parent != NULL_ENTITY){
        if (const Transform* parent = scene->findComponent<Transform>(slot.parent)) world = parent->modelMatrix * slot.local;
    }
    instance.setTransform(world);
    startPlay(instance, options.seed, options.seed == 0);

    handle.sceneLifetime = scene->getLifetime();
    handle.scene = scene;
    handle.slot = index;
    handle.generation = slot.generation;
    setRegistered(true);
    return handle;
}

bool VfxSystem::isSpawnPlaying(uint32_t slot, uint32_t generation) const{
    return slot < spawns.size() && spawns[slot].alive && spawns[slot].generation == generation;
}

double VfxSystem::getSpawnTime(uint32_t slot, uint32_t generation) const{
    return isSpawnPlaying(slot, generation) ? spawns[slot].instance->time() : 0.0;
}

void VfxSystem::stopSpawn(uint32_t slot, uint32_t generation){
    if (isSpawnPlaying(slot, generation)) endSpawn(slot, spawns[slot]);
}

void VfxSystem::endSpawn(uint32_t index, SpawnSlot& slot){
    if (!slot.alive) return;
    slot.alive = false;
    slot.parent = NULL_ENTITY;
    liveSpawns--;
    freeByAsset[slot.asset].push_back(index);
}

size_t VfxSystem::getSpawnCount() const{
    return liveSpawns;
}

size_t VfxSystem::getSpawnInstanceCount() const{
    return madeSpawnInstances;
}

// ==================================================================== per frame

bool VfxSystem::frameCamera(vfx::VfxUpdate& frame){
    const Entity cameraEntity = scene->getCamera();
    if (cameraEntity == NULL_ENTITY || !scene->isEntityCreated(cameraEntity)) return false;
    const CameraComponent* camera = scene->findComponent<CameraComponent>(cameraEntity);
    const Transform* transform = scene->findComponent<Transform>(cameraEntity);
    if (!camera || !transform) return false;
    frame.cameraPosition = transform->worldPosition;
    if (camera->worldDirection.squaredLength() > 0.0f) frame.cameraForward = camera->worldDirection.normalized();
    if (camera->worldUp.squaredLength() > 0.0f) frame.cameraUp = camera->worldUp.normalized();
    if (camera->worldRight.squaredLength() > 0.0f) frame.cameraRight = camera->worldRight.normalized();
    frame.viewProjection = camera->viewProjectionMatrix;
    if (camera->aspect > 0.0f && std::isfinite(camera->aspect)) frame.viewportAspect = camera->aspect;
    return true;
}

bool VfxSystem::anyCameraSees(const vfx::VfxInstance& instance){
    const vfx::VfxBounds bounds = instance.bounds();
    // nothing prepared yet (a first frame, a screen-only effect): it cannot be judged, so it runs
    if (bounds.empty || !scene->isComponentRegistered<CameraComponent>()) return true;
    auto cameras = scene->getComponentArray<CameraComponent>();
    if (cameras->size() == 0) return true;
    std::shared_ptr<RenderSystem> render = scene->findSystem<RenderSystem>();
    if (!render) return true;
    const AABB box(bounds.min, bounds.max);
    for (size_t i = 0; i < cameras->size(); i++){
        if (render->isInsideCamera(cameras->getComponentFromIndex(i), box)) return true;
    }
    return false;
}

bool VfxSystem::simulationFrozen(Entity entity) const{
    // R36: the nearest Simulation Culling above (or on) the GameObject. Culled freezes it as it
    // freezes an Animator (Cull Completely: no time, markers or shakes advance, the frozen frame
    // still draws where a camera sees it); Reduced only thins scripts (culling spec R15), so it
    // plays at the full rate as an Animator and a Particle System do
    if (!scene->isComponentRegistered<SimulationCullingComponent>()) return false;
    Entity current = entity;
    for (int depth = 0; current != NULL_ENTITY && depth < 256; depth++){
        if (const SimulationCullingComponent* culling = scene->findComponent<SimulationCullingComponent>(current)){
            return culling->enabled && culling->state == SimulationState::Culled;
        }
        const Transform* transform = scene->findComponent<Transform>(current);
        current = transform ? transform->parent : NULL_ENTITY;
    }
    return false;
}

bool VfxSystem::routeEvents(vfx::VfxInstance& instance, const Vector3& origin, bool screenEffects, Entity owner, VfxComponentState* state){
    // R33: crossed going forward this update (the instance never reports a seek's); the sound
    // plays where the instance is. By index: a handler that plays or seeks this instance again
    // refills the list
    for (size_t m = 0; m < instance.markers().size(); m++){
        const vfx::VfxMarkerEvent& marker = instance.markers()[m];
        if (!marker.sound.empty() && vfxServices().playSound) vfxServices().playSound(scene, marker.sound, origin);
        if (state){
            auto handler = state->onMarker.find(marker.name);
            if (handler != state->onMarker.end()){
                handler->second.call(marker.name);
                // the handler may have destroyed the GameObject or removed its Visual Effect
                const VfxComponentState* now = stateOf(owner);
                if (now != state || now->instance.get() != &instance) return false;
            }
        }
    }
    // R34, R35: Screen Effects off drops the shakes with the screen layers
    if (screenEffects && vfxServices().startShake){
        for (const vfx::VfxShakeStart& shake : instance.shakes()) vfxServices().startShake(scene, shake);
    }
    return true;
}

void VfxSystem::pushItem(vfx::VfxInstance& instance, Entity owner){
    if (!instance.hasDraws()) return;
    items.emplace_back();
    vfx::VfxQueueItem& item = items.back();
    instance.fillQueueItem(item);
    item.owner = owner;
}

void VfxSystem::updateComponent(Entity entity, VisualEffectComponent& component, VfxComponentState& state, double dt, const vfx::VfxUpdate& frame){
    const bool active = component.enabled && scene->isEntityActiveInHierarchy(entity);
    if (!active){
        // a disabled Visual Effect stops; Play On Awake plays it again when it comes back
        if (state.wasActive){
            state.playing = false;
            state.paused = false;
            state.started = false;
        }
        state.wasActive = false;
        component.timeKeyed = false;
        return;
    }
    state.wasActive = true;
    vfx::VfxInstance* instance = ensureInstance(entity, component, state);
    if (!instance){
        component.timeKeyed = false;
        return;
    }
    const Transform* transform = scene->findComponent<Transform>(entity);
    // R25: the GameObject's transform applies to every world layer and path
    const Matrix4 world = transform ? transform->modelMatrix : Matrix4();
    instance->setTransform(world);

    const bool editMode = paused;
    if (!editMode && !state.started){
        state.started = true;
        if (component.playOnAwake){
            state.playing = true;
            state.paused = false;
            state.finishedSent = false;
            startPlay(*instance, component.seed, component.autoRandomSeed);
        }
    }

    // R27: a keyed Time seeks there (in Edit mode too); Drive Time follows Time
    if (component.timeKeyed || (component.driveTime && component.time != state.lastTime)){
        instance->setTime(std::max(0.0, (double)component.time));
        state.lastTime = component.time;
        if (editMode) state.editShown = true;
    }
    component.timeKeyed = false;

    double step = 0.0;
    bool runs = false;
    if (editMode){
        // Edit mode: only the test strip plays (on real time); a keyed Time or a scrub shows a still
        runs = state.previewing || state.editShown;
        // the frame time is 0 while the editor pauses game events: the strip runs on the wall clock,
        // as a Title Art's Edit-mode animation preview does
        if (state.previewing){
            const auto now = std::chrono::steady_clock::now();
            const double wall = state.previewLast.time_since_epoch().count() ? std::chrono::duration<double>(now - state.previewLast).count() : 0.0;
            state.previewLast = now;
            step = std::min(wall, 0.25) * (double)std::max(0.0f, component.speed);
        }else{
            state.previewLast = {};
        }
    }else{
        runs = state.playing || component.driveTime;
        if (state.playing && !state.paused && !component.driveTime){
            // R28: the GameObject's hit-stop (Hit Stop Exempt honoured), or real time
            const double base = component.useUnscaledTime ? (double)Engine::getUnscaledDeltatime() : pixelart::HitStop::deltaFor(scene, entity, dt);
            step = base * (double)std::max(0.0f, component.speed);
        }
    }
    if (!runs) return;
    const bool frozen = !editMode && simulationFrozen(entity);
    if (frozen) step = 0.0;
    if (!std::isfinite(step) || step < 0.0) step = 0.0;

    vfx::VfxUpdate u = frame;
    u.dt = step;
    // R36: outside every camera it advances and fires markers, but prepares nothing; the
    // editor's Scene view is no scene camera, so Edit mode never culls
    u.visible = editMode || anyCameraSees(*instance);
    u.screenEffects = component.screenEffects;
    instance->update(u);

    if (!editMode){
        if (!routeEvents(*instance, vfxOrigin(world), component.screenEffects, entity, &state)) return;
        // a handler may have added a Visual Effect elsewhere: the array, and this component, moved
        VisualEffectComponent* again = scene->findComponent<VisualEffectComponent>(entity);
        if (!again) return;
        // the component shows the time it plays at (not while a clip drives it)
        if (!again->driveTime) again->time = (float)instance->time();
    }
    if (u.visible) pushItem(*instance, entity);

    if (!editMode && state.playing && !state.finishedSent && instance->finished()){
        state.finishedSent = true;
        state.playing = false;
        state.onFinished.call();
        // the handler may have destroyed the GameObject, removed or moved its component
        if (!scene->isEntityCreated(entity)) return;
        const VisualEffectComponent* after = scene->findComponent<VisualEffectComponent>(entity);
        if (!after) return;
        switch (after->stopAction){
            case VisualEffectStopAction::None:
            case VisualEffectStopAction::Callback:
                break;
            case VisualEffectStopAction::Disable:
                scene->setEntityActive(entity, false);
                break;
            case VisualEffectStopAction::Destroy:
                ObjectManager::destroy(scene, entity, 0.0f);
                break;
        }
    }
}

void VfxSystem::updateSpawn(uint32_t index, SpawnSlot& slot, double dt, const vfx::VfxUpdate& frame){
    vfx::VfxInstance& instance = *slot.instance;
    Matrix4 world = slot.local;
    if (slot.parent != NULL_ENTITY){
        // R31: it follows its parent and ends with it
        if (!scene->isEntityCreated(slot.parent)){
            endSpawn(index, slot);
            return;
        }
        if (const Transform* parent = scene->findComponent<Transform>(slot.parent)) world = parent->modelMatrix * slot.local;
    }
    instance.setTransform(world);
    double step = paused ? 0.0 : pixelart::HitStop::deltaForScene(scene, dt, slot.exempt);
    if (!std::isfinite(step) || step < 0.0) step = 0.0;
    vfx::VfxUpdate u = frame;
    u.dt = step;
    u.visible = anyCameraSees(instance);
    instance.update(u);
    routeEvents(instance, vfxOrigin(world), true, NULL_ENTITY, nullptr);
    if (u.visible) pushItem(instance, NULL_ENTITY);
    if (instance.finished()) endSpawn(index, slot);
}

void VfxSystem::update(double dt){
    items.clear();
    const bool hasComponents = scene->isComponentRegistered<VisualEffectComponent>() && scene->getComponentArray<VisualEffectComponent>()->size() > 0;
    // R57: a scene with no Visual Effect does no work and RenderSystem reads no items
    if (!hasComponents && liveSpawns == 0){
        components.clear();
        setRegistered(false);
        return;
    }
    refreshKnownEffects();
    runWarmUps();

    vfx::VfxUpdate frame;
    frameCamera(frame);
    // R35: Reduce Flashing scales every Flash and Impact Frame
    frame.flashScale = vfxReduceFlashing;

    if (hasComponents){
        auto effects = scene->getComponentArray<VisualEffectComponent>();
        for (size_t i = 0; i < effects->size(); i++){
            const Entity entity = effects->getEntity(i);
            VisualEffectComponent& component = effects->getComponentFromIndex(i);
            updateComponent(entity, component, components[entity], dt, frame);
            // a handler may add or remove components: the array moves
            effects = scene->getComponentArray<VisualEffectComponent>();
            if (i >= effects->size()) break;
        }
    }
    for (uint32_t i = 0; i < spawns.size(); i++){
        if (spawns[i].alive) updateSpawn(i, spawns[i], dt, frame);
    }
    setRegistered(true);
}
