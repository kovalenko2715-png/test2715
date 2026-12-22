// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "CameraShake.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "camera/ShakePresets.h"
#include "camera/ShakerRuntime.h"
#include "pool/ShakePresetPool.h"
#include "subsystem/CameraControlSystem.h"

#include <set>

using namespace jasperengine;

namespace{

    // the warnings given since the start (or the last resetWarnings: the editor's Play start)
    std::set<std::string>& shakeWarnedKeys(){
        static std::set<std::string>* warned = new std::set<std::string>();
        return *warned;
    }

    // one warning per unknown name (or unreadable file, or a paused game) per Play
    void warnOnce(const std::string& key, const std::string& message){
        if (shakeWarnedKeys().insert(key).second){
            Log::warn("%s", message.c_str());
        }
    }

    bool hasShakeExtension(const std::string& name){
        const size_t length = std::char_traits<char>::length(camera::SHAKE_EXTENSION);
        return name.size() > length && name.compare(name.size() - length, length, camera::SHAKE_EXTENSION) == 0;
    }

    const char* stateName(const camera::ShakeInstance& instance){
        if (instance.isPaused() && instance.getState() != camera::ShakeState::Stopped) return "paused";
        switch (instance.getState()){
            case camera::ShakeState::FadingIn: return "fading_in";
            case camera::ShakeState::Sustained: return "sustained";
            case camera::ShakeState::FadingOut: return "fading_out";
            default: return "stopped";
        }
    }

    // a call that reaches no shaker says so each time (owner decision 2026-12-08, #586): a script calling it
    // every frame repeats one identical line, which the Console's Collapse merges and the log's
    // per-message rate limit bounds
    void warnNoGlobalShaker(const char* call){
        Log::warn("%s: nothing shook: no global Camera Shaker (add a Camera Shaker component to the camera that should "
                  "shake, with Global on)", call);
    }

    ShakeInstanceHandle shakeEveryGlobal(const char* call, const ShakeSource& source, const ShakeOptions& options, bool fromPoint,
                                         const Vector3& point, float radius){
        camera::ShakePreset preset;
        if (!CameraShake::resolveSource(source, preset)) return ShakeInstanceHandle();
        ShakeInstanceHandle handle;
        bool any = false;
        int paused = 0;
        CameraShake::forEachGlobalShaker([&](Scene* scene, Entity entity){
            any = true;
            CameraShakerComponent& shaker = scene->getComponent<CameraShakerComponent>(entity);
            auto system = scene->getSystem<CameraControlSystem>();
            const float scale = fromPoint ? system->distanceScale(entity, shaker, point, radius) : 1.0f;
            const uint64_t id = system->play(entity, shaker, preset, source.name, options, scale);
            if (id != 0) handle.add(shaker.runtime, id);
        }, &paused);
        if (!any && paused > 0){
            // the editor's Play paused (or edit mode): nothing steps, the shake is dropped
            warnOnce("#paused-shakers", "CameraShake: the game is paused, a shake asked now is dropped (it does not wait "
                     "for the resume)");
        }else if (!any){
            warnNoGlobalShaker(call);
        }
        return handle;
    }

}

void CameraShake::resetWarnings(){
    shakeWarnedKeys().clear();
}

// ---------------------------------------------------------------- ShakeInstanceHandle

void ShakeInstanceHandle::add(const std::shared_ptr<camera::ShakerRuntime>& runtime, uint64_t id){
    if (!runtime || id == 0) return;
    members.push_back({runtime, id});
}

void ShakeInstanceHandle::merge(const ShakeInstanceHandle& other){
    members.insert(members.end(), other.members.begin(), other.members.end());
}

template<typename F>
void ShakeInstanceHandle::forEachLive(F&& f) const{
    for (const Member& member : members){
        if (std::shared_ptr<camera::ShakerRuntime> runtime = member.runtime.lock()){
            if (camera::ShakerInstanceEntry* entry = runtime->findInstance(member.id)){
                f(*entry);
            }
        }
    }
}

camera::ShakerInstanceEntry* ShakeInstanceHandle::firstLive() const{
    for (const Member& member : members){
        if (std::shared_ptr<camera::ShakerRuntime> runtime = member.runtime.lock()){
            // the component owns the runtime: the entry stays valid while the caller reads it
            if (camera::ShakerInstanceEntry* entry = runtime->findInstance(member.id)) return entry;
        }
    }
    return nullptr;
}

void ShakeInstanceHandle::stop(){
    stop(-1.0f);
}

void ShakeInstanceHandle::stop(float fade){
    forEachLive([&](camera::ShakerInstanceEntry& entry){ entry.instance.stop(fade); });
}

void ShakeInstanceHandle::pause(){
    pause(0.0f);
}

void ShakeInstanceHandle::pause(float fade){
    forEachLive([&](camera::ShakerInstanceEntry& entry){ entry.instance.pause(fade); });
}

void ShakeInstanceHandle::resume(){
    resume(0.0f);
}

void ShakeInstanceHandle::resume(float fade){
    forEachLive([&](camera::ShakerInstanceEntry& entry){ entry.instance.resume(fade); });
}

bool ShakeInstanceHandle::isPaused() const{
    const camera::ShakerInstanceEntry* entry = firstLive();
    return entry && entry->instance.isPaused();
}

bool ShakeInstanceHandle::isFinished() const{
    return firstLive() == nullptr;
}

bool ShakeInstanceHandle::isValid() const{
    return firstLive() != nullptr;
}

float ShakeInstanceHandle::getStrengthScale() const{
    const camera::ShakerInstanceEntry* entry = firstLive();
    return entry ? entry->instance.strengthScale : 0.0f;
}

void ShakeInstanceHandle::setStrengthScale(float scale){
    if (!std::isfinite(scale)) return;
    forEachLive([&](camera::ShakerInstanceEntry& entry){ entry.instance.strengthScale = std::max(0.0f, scale); });
}

float ShakeInstanceHandle::getRoughnessScale() const{
    const camera::ShakerInstanceEntry* entry = firstLive();
    return entry ? entry->instance.roughnessScale : 0.0f;
}

void ShakeInstanceHandle::setRoughnessScale(float scale){
    if (!std::isfinite(scale)) return;
    forEachLive([&](camera::ShakerInstanceEntry& entry){ entry.instance.roughnessScale = std::max(0.0f, scale); });
}

std::string ShakeInstanceHandle::getState() const{
    const camera::ShakerInstanceEntry* entry = firstLive();
    return entry ? stateName(entry->instance) : "stopped";
}

int ShakeInstanceHandle::getCount() const{
    int count = 0;
    forEachLive([&](camera::ShakerInstanceEntry&){ count++; });
    return count;
}

std::string ShakeInstanceHandle::toString() const{
    const camera::ShakerInstanceEntry* entry = firstLive();
    if (!entry) return "ShakeInstance(stopped)";
    return "ShakeInstance(" + entry->presetName + ", " + stateName(entry->instance) + ", " + std::to_string(getCount()) +
           (getCount() == 1 ? " shaker)" : " shakers)");
}

// ---------------------------------------------------------------- CameraShake

bool CameraShake::resolvePreset(const std::string& nameOrPath, camera::ShakePreset& out, std::string* error){
    if (nameOrPath.empty()){
        if (error) *error = "no preset name";
        return false;
    }
    if (!hasShakeExtension(nameOrPath)){
        if (const camera::ShakePreset* builtin = camera::findBuiltinShakePreset(nameOrPath)){
            out = *builtin;
            return true;
        }
        if (error){
            std::string names;
            for (const std::string& name : camera::builtinShakePresetNames()) names += (names.empty() ? "" : ", ") + name;
            *error = "unknown shake preset '" + nameOrPath + "': a built-in name (" + names + ") or a .shake path";
        }
        return false;
    }
    std::string why;
    std::shared_ptr<const camera::ShakePresetFile> file = ShakePresetPool::get(nameOrPath, &why);
    if (!file){
        if (error) *error = "shake preset " + why;
        return false;
    }
    out = file->preset;
    return true;
}

bool CameraShake::resolveSource(const ShakeSource& source, camera::ShakePreset& out){
    if (source.inlinePreset){
        out = source.preset;
        sanitizeShakePreset(out);
        return true;
    }
    std::string error;
    if (resolvePreset(source.name, out, &error)) return true;
    warnOnce(source.name, "CameraShake: " + error);
    return false;
}

void CameraShake::forEachGlobalShaker(const std::function<void(Scene*, Entity)>& callback, int* pausedSkipped){
    for (Scene* scene : Engine::getSceneLayers()){
        // an editor scene in edit mode (its system paused) takes no shake: it would play on Play
        std::shared_ptr<CameraControlSystem> system = scene ? scene->findSystem<CameraControlSystem>() : nullptr;
        if (!system) continue;
        auto shakers = scene->getComponentArray<CameraShakerComponent>();
        if (system->isPaused()){
            if (pausedSkipped) *pausedSkipped += (int)shakers->size();
            continue;
        }
        // the entities first: a callback may grow a runtime, never the array
        std::vector<Entity> entities;
        for (size_t i = 0; i < shakers->size(); i++){
            const CameraShakerComponent& shaker = shakers->getComponentFromIndex(i);
            const Entity entity = shakers->getEntity(i);
            if (shaker.global && shaker.enabled && scene->isEntityActiveInHierarchy(entity)){
                entities.push_back(entity);
            }
        }
        for (Entity entity : entities){
            if (scene->findComponent<CameraShakerComponent>(entity)) callback(scene, entity);
        }
    }
}

ShakeInstanceHandle CameraShake::shake(const ShakeSource& preset){
    return shake(preset, ShakeOptions());
}

ShakeInstanceHandle CameraShake::shake(const ShakeSource& preset, const ShakeOptions& options){
    return shakeEveryGlobal("CameraShake.shake", preset, options, false, Vector3(0, 0, 0), 0.0f);
}

ShakeInstanceHandle CameraShake::shakeAt(const Vector3& position, float radius, const ShakeSource& preset){
    return shakeAt(position, radius, preset, ShakeOptions());
}

ShakeInstanceHandle CameraShake::shakeAt(const Vector3& position, float radius, const ShakeSource& preset, const ShakeOptions& options){
    return shakeEveryGlobal("CameraShake.shakeAt", preset, options, true, position, radius);
}

ShakeInstanceHandle CameraShake::kick(float amplitudePx, float seconds){
    return shakeEveryGlobal("CameraShake.kick", ShakeSource(camera::makeKickPreset(amplitudePx, seconds)), ShakeOptions(), false,
                            Vector3(0, 0, 0), 0.0f);
}

void CameraShake::addTrauma(float amount){
    bool any = false;
    int paused = 0;
    forEachGlobalShaker([&](Scene* scene, Entity entity){
        any = true;
        CameraControlSystem::addTrauma(scene->getComponent<CameraShakerComponent>(entity), amount);
    }, &paused);
    if (!any && paused == 0) warnNoGlobalShaker("CameraShake.addTrauma");
}

void CameraShake::stopAll(){
    stopAll(-1.0f);
}

void CameraShake::stopAll(float fade){
    forEachGlobalShaker([&](Scene* scene, Entity entity){
        CameraControlSystem::stopAll(scene->getComponent<CameraShakerComponent>(entity), fade);
    });
}

std::vector<std::string> CameraShake::getPresetNames(){
    return camera::builtinShakePresetNames();
}
