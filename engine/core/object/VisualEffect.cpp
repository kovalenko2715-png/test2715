// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VisualEffect.h"

#include "Engine.h"
#include "Log.h"
#include "object/GameObject.h"
#include "vfx/VfxSwitch.h"
#if JASPERENGINE_VFX_ENABLED
#include "subsystem/VfxSystem.h"
#endif

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

#if JASPERENGINE_VFX_ENABLED
    VfxSystem* vfxSystemOf(Scene* scene){
        if (!scene) return nullptr;
        std::shared_ptr<VfxSystem> system = scene->findSystem<VfxSystem>();
        return system.get();
    }
#else
    // R38: a player without the module plays no Visual Effect; one line says so
    void vfxModuleOff(){
        static bool said = false;
        if (!said){
            said = true;
            Log::warn("VisualEffect: this player was built without the vfx module; Visual Effects do not play");
        }
    }
#endif

}

// ==================================================================== VisualEffectHandle

VisualEffectHandle::VisualEffectHandle(Scene* scene, uint32_t slot, uint32_t generation):
    sceneLifetime(scene ? scene->getLifetime() : std::weak_ptr<char>()), scene(scene), slot(slot), generation(generation){
}

bool VisualEffectHandle::isPlaying() const{
#if JASPERENGINE_VFX_ENABLED
    if (generation == 0 || sceneLifetime.expired()) return false;
    VfxSystem* system = vfxSystemOf(scene);
    return system && system->isSpawnPlaying(slot, generation);
#else
    return false;
#endif
}

float VisualEffectHandle::getTime() const{
#if JASPERENGINE_VFX_ENABLED
    if (generation == 0 || sceneLifetime.expired()) return 0.0f;
    VfxSystem* system = vfxSystemOf(scene);
    return system ? (float)system->getSpawnTime(slot, generation) : 0.0f;
#else
    return 0.0f;
#endif
}

void VisualEffectHandle::stop(){
#if JASPERENGINE_VFX_ENABLED
    if (generation == 0 || sceneLifetime.expired()) return;
    if (VfxSystem* system = vfxSystemOf(scene)) system->stopSpawn(slot, generation);
#endif
}

// ==================================================================== VisualEffect

VisualEffect::VisualEffect(Scene* scene, Entity entity): EntityHandle(scene, entity){
    if (!scene->findComponent<VisualEffectComponent>(entity)){
        scene->addComponent<VisualEffectComponent>(entity, {});
    }
}

VisualEffect::~VisualEffect(){
}

VisualEffect::VisualEffect(const VisualEffect& rhs) = default;
VisualEffect& VisualEffect::operator=(const VisualEffect& rhs) = default;

void VisualEffect::setEffect(const std::string& path){
    VisualEffectComponent& component = getComponent<VisualEffectComponent>();
    component.effect = path;
    component.needUpdate = true;
    markChanged<VisualEffectComponent>();
}

std::string VisualEffect::getEffect() const{
    return getComponent<VisualEffectComponent>().effect.path;
}

void VisualEffect::setSpeed(float speed){
    getComponent<VisualEffectComponent>().speed = std::isfinite(speed) ? std::clamp(speed, 0.0f, 10.0f) : 1.0f;
    markChanged<VisualEffectComponent>();
}

float VisualEffect::getSpeed() const{
    return getComponent<VisualEffectComponent>().speed;
}

void VisualEffect::setLoop(VisualEffectLoop loop){
    getComponent<VisualEffectComponent>().loop = loop;
    markChanged<VisualEffectComponent>();
}

VisualEffectLoop VisualEffect::getLoop() const{
    return getComponent<VisualEffectComponent>().loop;
}

#if JASPERENGINE_VFX_ENABLED

void VisualEffect::play(){
    if (VfxSystem* system = vfxSystemOf(scene)) system->play(entity);
}

void VisualEffect::pause(){
    if (VfxSystem* system = vfxSystemOf(scene)) system->pause(entity);
}

void VisualEffect::stop(){
    if (VfxSystem* system = vfxSystemOf(scene)) system->stop(entity);
}

void VisualEffect::seek(float seconds){
    if (!std::isfinite(seconds)) return;
    if (VfxSystem* system = vfxSystemOf(scene)) system->seek(entity, std::max(0.0f, seconds));
}

float VisualEffect::getTime() const{
    VfxSystem* system = vfxSystemOf(scene);
    return system ? (float)system->getTime(entity) : 0.0f;
}

float VisualEffect::getDuration() const{
    VfxSystem* system = vfxSystemOf(scene);
    return system ? (float)system->getDuration(entity) : 0.0f;
}

bool VisualEffect::isPlaying() const{
    VfxSystem* system = vfxSystemOf(scene);
    return system && system->isPlaying(entity);
}

bool VisualEffect::setFloat(const std::string& name, float value){
    VfxSystem* system = vfxSystemOf(scene);
    if (system && system->setFloat(entity, name, value)) return true;
    Log::warn("VisualEffect '%s': its effect has no float parameter '%s'", scene->getEntityName(entity).c_str(), name.c_str());
    return false;
}

bool VisualEffect::setColor(const std::string& name, const Vector4& color){
    VfxSystem* system = vfxSystemOf(scene);
    if (system && system->setColor(entity, name, color)) return true;
    Log::warn("VisualEffect '%s': its effect has no color parameter '%s'", scene->getEntityName(entity).c_str(), name.c_str());
    return false;
}

bool VisualEffect::setGradient(const std::string& name, const Gradient& gradient){
    VfxSystem* system = vfxSystemOf(scene);
    if (system && system->setGradient(entity, name, gradient)) return true;
    Log::warn("VisualEffect '%s': its effect has no gradient parameter '%s'", scene->getEntityName(entity).c_str(), name.c_str());
    return false;
}

bool VisualEffect::setPathEndpoints(const std::string& path, const Vector3& from, const Vector3& to){
    VfxSystem* system = vfxSystemOf(scene);
    if (system && system->setPathEndpoints(entity, path, from, to)) return true;
    Log::warn("VisualEffect '%s': its effect has no path '%s'", scene->getEntityName(entity).c_str(), path.c_str());
    return false;
}

bool VisualEffect::setPathEndpoints(const std::string& path, const Vector3& from, Entity fromObject, const Vector3& to, Entity toObject){
    // checked as a plain bind is: the effect has the path
    if (!setPathEndpoints(path, from, to)) return false;
    VisualEffectComponent* component = scene->findComponent<VisualEffectComponent>(entity);
    if (!component) return false;
    VisualEffectPathBinding binding;
    binding.path = path;
    binding.mode = VisualEffectPathMode::Endpoints;
    binding.from = from;
    binding.to = to;
    binding.fromObject = fromObject;
    binding.toObject = toObject;
    auto it = std::find_if(component->paths.begin(), component->paths.end(), [&](const VisualEffectPathBinding& b){ return b.path == path; });
    if (it != component->paths.end()) *it = binding;
    else component->paths.push_back(binding);
    component->needUpdate = true;
    return true;
}

bool VisualEffect::setPath(const std::string& path, GameObject* spline){
    VfxSystem* system = vfxSystemOf(scene);
    if (spline && spline->getScene() == scene && system && system->setPathSpline(entity, path, spline->getEntity())) return true;
    Log::warn("VisualEffect '%s': setPath('%s') needs a path of its effect and a GameObject of its scene with a Spline",
              scene->getEntityName(entity).c_str(), path.c_str());
    return false;
}

bool VisualEffect::clearPath(const std::string& path){
    VfxSystem* system = vfxSystemOf(scene);
    return system && system->clearPath(entity, path);
}

void VisualEffect::onFinished(lua_State* L){
    VfxSystem* system = vfxSystemOf(scene);
    if (FunctionSubscribe<void()>* event = system ? system->getOnFinished(entity) : nullptr) *event = L;
}

void VisualEffect::onMarker(const std::string& marker, lua_State* L){
    VfxSystem* system = vfxSystemOf(scene);
    if (FunctionSubscribe<void(const std::string&)>* event = system ? system->getOnMarker(entity, marker) : nullptr) *event = L;
}

VisualEffectHandle VisualEffect::spawn(const VisualEffectSpawn& spawn){
    Scene* target = spawn.scene ? spawn.scene : Engine::getScene();
    VfxSystem* system = vfxSystemOf(target);
    if (!system){
        Log::warn("VisualEffect.spawn('%s'): no running scene to play it in", spawn.asset.c_str());
        return VisualEffectHandle();
    }
    VfxSpawnOptions options;
    options.position = spawn.position;
    options.rotation = spawn.rotation;
    options.scale = spawn.scale;
    options.parent = spawn.parent;
    options.hasEndpoints = spawn.hasEndpoints;
    options.from = spawn.from;
    options.to = spawn.to;
    options.path = spawn.path;
    options.seed = spawn.seed;
    options.overrides = spawn.overrides;
    options.exemptFromHitStop = spawn.exemptFromHitStop;
    const VfxSpawnHandle handle = system->spawn(spawn.asset, options);
    if (handle.generation == 0) return VisualEffectHandle();
    return VisualEffectHandle(target, handle.slot, handle.generation);
}

void VisualEffect::setReduceFlashing(float scale){
    VfxSystem::setReduceFlashing(scale);
}

float VisualEffect::getReduceFlashing(){
    return VfxSystem::getReduceFlashing();
}

#else

void VisualEffect::play(){ vfxModuleOff(); }
void VisualEffect::pause(){ vfxModuleOff(); }
void VisualEffect::stop(){ vfxModuleOff(); }
void VisualEffect::seek(float){ vfxModuleOff(); }
float VisualEffect::getTime() const{ return 0.0f; }
float VisualEffect::getDuration() const{ return 0.0f; }
bool VisualEffect::isPlaying() const{ return false; }
bool VisualEffect::setFloat(const std::string&, float){ vfxModuleOff(); return false; }
bool VisualEffect::setColor(const std::string&, const Vector4&){ vfxModuleOff(); return false; }
bool VisualEffect::setGradient(const std::string&, const Gradient&){ vfxModuleOff(); return false; }
bool VisualEffect::setPathEndpoints(const std::string&, const Vector3&, const Vector3&){ vfxModuleOff(); return false; }
bool VisualEffect::setPathEndpoints(const std::string&, const Vector3&, Entity, const Vector3&, Entity){ vfxModuleOff(); return false; }
bool VisualEffect::setPath(const std::string&, GameObject*){ vfxModuleOff(); return false; }
bool VisualEffect::clearPath(const std::string&){ vfxModuleOff(); return false; }
void VisualEffect::onFinished(lua_State*){ vfxModuleOff(); }
void VisualEffect::onMarker(const std::string&, lua_State*){ vfxModuleOff(); }
VisualEffectHandle VisualEffect::spawn(const VisualEffectSpawn&){ vfxModuleOff(); return VisualEffectHandle(); }

namespace { float vfxReduceFlashingOff = 1.0f; }
void VisualEffect::setReduceFlashing(float scale){ vfxReduceFlashingOff = std::isfinite(scale) ? std::clamp(scale, 0.0f, 1.0f) : 1.0f; }
float VisualEffect::getReduceFlashing(){ return vfxReduceFlashingOff; }

#endif
