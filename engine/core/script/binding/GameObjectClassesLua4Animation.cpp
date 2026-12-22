// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Lua classes of animation, camera shake and follow, video and audio sources:
// LuaBinding::registerGameObjectAnimationClasses, a part of registerGameObjectClasses (GameObjectClassesLua.cpp)

#include "GameObjectClassesLua.h"

using namespace jasperengine;

namespace {

    // upstream's state info (Animator:getCurrentStateInfo, upstream's name) from S21's
    jasperengine::ControllerStateInfo toControllerStateInfo(const jasperengine::AnimatorStateInfo& info){
        jasperengine::ControllerStateInfo out;
        out.isValid = info.valid;
        out.name = info.name;
        out.fullName = info.fullPath;
        out.normalizedTime = info.normalizedTime;
        out.length = info.length;
        out.speed = info.speed;
        out.loop = info.loop;
        return out;
    }

}

// AudioSource (audio-mixer spec 8): the calls with option tables read the Lua stack themselves
namespace {

    AudioSource* luaAudioSelf(lua_State* L){
        AudioSource* self = luabridge::detail::Userdata::get<AudioSource>(L, 1, false);
        if (!self) luaL_error(L, "AudioSource: call with ':' on an AudioSource");
        return self;
    }

    bool luaAudioOpt(lua_State* L, int index, const char* field){
        if (!lua_istable(L, index)) return false;
        lua_getfield(L, index, field);
        const bool value = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return value;
    }

    // sound:playOneShot(path [, volumeScale])
    int luaAudioPlayOneShot(lua_State* L){
        AudioSource* self = luaAudioSelf(L);
        self->playOneShot(luaL_checkstring(L, 2), (float)luaL_optnumber(L, 3, 1.0));
        return 0;
    }

    // sound:fadeIn(seconds [, opts])
    int luaAudioFadeIn(lua_State* L){
        AudioSource* self = luaAudioSelf(L);
        self->fadeIn(luaL_checknumber(L, 2), luaAudioOpt(L, 3, "unscaled"));
        return 0;
    }

    // sound:fadeOut(seconds [, opts]): opts.pause pauses instead of stopping
    int luaAudioFadeOut(lua_State* L){
        AudioSource* self = luaAudioSelf(L);
        self->fadeOut(luaL_checknumber(L, 2), luaAudioOpt(L, 3, "pause"), luaAudioOpt(L, 3, "unscaled"));
        return 0;
    }

    // sound:fadeTo(volume, seconds [, opts])
    int luaAudioFadeTo(lua_State* L){
        AudioSource* self = luaAudioSelf(L);
        self->fadeTo(luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaAudioOpt(L, 4, "unscaled"));
        return 0;
    }

    // AudioSource.playClipAtPoint(scene, path, position [, volume [, group]])
    int luaAudioPlayClipAtPoint(lua_State* L){
        Scene* scene = nullptr;
        if (luabridge::isInstance<Scene*>(L, 1)){
            auto result = luabridge::get<Scene*>(L, 1);
            if (result) scene = result.value();
        }
        if (!scene) return luaL_error(L, "AudioSource.playClipAtPoint: argument 1 must be a Scene");
        // (a const char*: the checks below raise, and luaL_error longjmps over a std::string)
        const char* path = luaL_checkstring(L, 2);
        auto position = luabridge::get<Vector3>(L, 3);
        if (!position) return luaL_error(L, "AudioSource.playClipAtPoint: argument 3 must be a Vector3");
        const float volume = (float)luaL_optnumber(L, 4, 1.0);
        const std::string group = lua_isstring(L, 5) ? lua_tostring(L, 5) : "";
        AudioSource::playClipAtPoint(scene, path, position.value(), volume, group);
        return 0;
    }

    // ---- S97 WP-B: a source's own effects (docs/specs/S97-audio-gaps.md REQ-41)

    int luaPushSourceEffect(lua_State* L, const AudioSourceEffect& effect){
        if (!effect.isValid() || !luabridge::push(L, effect)) lua_pushnil(L);
        return 1;
    }

    // sound:addEffect(type) -> AudioSourceEffect | nil (not a source's effect, or 4 already)
    int luaAudioAddEffect(lua_State* L){
        AudioSource* self = luaAudioSelf(L);
        return luaPushSourceEffect(L, self->addEffect(luaL_checkstring(L, 2)));
    }

    // sound:getEffect(indexOrType) -> AudioSourceEffect | nil (index 1-based; a type: the first of it)
    int luaAudioGetEffect(lua_State* L){
        AudioSource* self = luaAudioSelf(L);
        if (lua_type(L, 2) == LUA_TNUMBER) return luaPushSourceEffect(L, self->getEffect((int)lua_tointeger(L, 2)));
        return luaPushSourceEffect(L, self->getEffect(std::string(luaL_checkstring(L, 2))));
    }

    // sound:removeEffect(indexOrType) -> boolean
    int luaAudioRemoveEffect(lua_State* L){
        AudioSource* self = luaAudioSelf(L);
        if (lua_type(L, 2) == LUA_TNUMBER) lua_pushboolean(L, self->removeEffect((int)lua_tointeger(L, 2)));
        else lua_pushboolean(L, self->removeEffect(std::string(luaL_checkstring(L, 2))));
        return 1;
    }

    // AudioSourceEffect:setParameter(name, value [, seconds [, opts]]) -> boolean
    int luaSourceEffectSetParameter(lua_State* L){
        AudioSourceEffect* self = luabridge::detail::Userdata::get<AudioSourceEffect>(L, 1, false);
        // (a const char*: the checks below raise, and luaL_error longjmps over a std::string)
        const char* name = luaL_checkstring(L, 2);
        const float value = (float)luaL_checknumber(L, 3);
        const float seconds = (float)luaL_optnumber(L, 4, 0.0);
        lua_pushboolean(L, self && self->setParameter(name, value, seconds, luaAudioOpt(L, 5, "unscaled")));
        return 1;
    }

    // AudioSourceEffect:getParameter(name) -> number | nil
    int luaSourceEffectGetParameter(lua_State* L){
        AudioSourceEffect* self = luabridge::detail::Userdata::get<AudioSourceEffect>(L, 1, true);
        float value = 0.0f;
        if (self && self->getParameter(luaL_checkstring(L, 2), value)) lua_pushnumber(L, value);
        else lua_pushnil(L);
        return 1;
    }

}

// ---- Camera Shake (camera shake spec 8): preset and options arguments ----
namespace {

// The error of a camera shake argument, formatted for luaL_error once the C++ objects are gone
struct ShakeArgError{
    char text[320] = {0};

    bool set(const char* function, const char* format, const char* detail = ""){
        char what[256];
        std::snprintf(what, sizeof(what), format, detail);
        std::snprintf(text, sizeof(text), "%s: %s", function, what);
        return false;
    }
};

// a number field of the table at `index`: absent (nil) leaves `out` and returns true; another
// type is an error
bool luaShakeNumberField(lua_State* L, int index, const char* key, float& out, const char* function, ShakeArgError& error){
    lua_getfield(L, index, key);
    const int type = lua_type(L, -1);
    bool ok = true;
    if (type == LUA_TNUMBER){
        out = (float)lua_tonumber(L, -1);
    }else if (type != LUA_TNIL){
        ok = error.set(function, "%s must be a number", key);
    }
    lua_pop(L, 1);
    return ok;
}

bool luaShakeVectorField(lua_State* L, int index, const char* key, Vector3& out, const char* function, ShakeArgError& error){
    lua_getfield(L, index, key);
    bool ok = true;
    if (!lua_isnil(L, -1) && !gameobjectlua::luaValueArg<Vector3>(L, -1, out)){
        ok = error.set(function, "%s must be a Vector3", key);
    }
    lua_pop(L, 1);
    return ok;
}

// preset: a built-in name or a .shake path, or a table {type = "one_shot"|"sustained"|"kick",
// strength, roughness, fadeIn, fadeOut, positionInfluence = Vector3, rotationInfluence = Vector3,
// units = "view"|"pixels", tick, envelope = AnimationCurve} whose missing keys take the .shake defaults
bool luaShakeSourceArg(lua_State* L, int index, ShakeSource& out, const char* function, ShakeArgError& error){
    index = lua_absindex(L, index);
    if (lua_type(L, index) == LUA_TSTRING){
        out = ShakeSource(std::string(lua_tostring(L, index)));
        return true;
    }
    if (!lua_istable(L, index)){
        return error.set(function, "the preset must be a built-in name, a .shake path or a table, got %s", luaL_typename(L, index));
    }
    camera::ShakePreset preset;
    lua_getfield(L, index, "type");
    if (lua_type(L, -1) == LUA_TSTRING){
        if (!camera::shakeTypeFromName(lua_tostring(L, -1), preset.type)){
            lua_pop(L, 1);
            return error.set(function, "preset type must be \"one_shot\", \"sustained\" or \"kick\"");
        }
    }else if (!lua_isnil(L, -1)){
        lua_pop(L, 1);
        return error.set(function, "preset type must be \"one_shot\", \"sustained\" or \"kick\"");
    }
    lua_pop(L, 1);
    lua_getfield(L, index, "units");
    if (lua_type(L, -1) == LUA_TSTRING){
        if (!camera::shakeUnitsFromName(lua_tostring(L, -1), preset.units)){
            lua_pop(L, 1);
            return error.set(function, "preset units must be \"view\" or \"pixels\"");
        }
    }else if (!lua_isnil(L, -1)){
        lua_pop(L, 1);
        return error.set(function, "preset units must be \"view\" or \"pixels\"");
    }
    lua_pop(L, 1);
    if (!luaShakeNumberField(L, index, "tick", preset.tick, function, error)) return false;
    if (!luaShakeNumberField(L, index, "strength", preset.strength, function, error) ||
        !luaShakeNumberField(L, index, "roughness", preset.roughness, function, error) ||
        !luaShakeNumberField(L, index, "fadeIn", preset.fadeIn, function, error) ||
        !luaShakeNumberField(L, index, "fadeOut", preset.fadeOut, function, error) ||
        !luaShakeVectorField(L, index, "positionInfluence", preset.positionInfluence, function, error) ||
        !luaShakeVectorField(L, index, "rotationInfluence", preset.rotationInfluence, function, error)){
        return false;
    }
    lua_getfield(L, index, "envelope");
    if (!lua_isnil(L, -1) && !gameobjectlua::luaValueArg<Curve>(L, -1, preset.envelope)){
        lua_pop(L, 1);
        return error.set(function, "preset envelope must be an AnimationCurve");
    }
    lua_pop(L, 1);
    out = ShakeSource(preset);
    return true;
}

// options: nil or {strength, roughness, seed, unscaled, fadeIn, fadeOut}
bool luaShakeOptionsArg(lua_State* L, int index, ShakeOptions& out, const char* function, ShakeArgError& error){
    index = lua_absindex(L, index);
    if (lua_isnoneornil(L, index)) return true;
    if (!lua_istable(L, index)){
        return error.set(function, "options must be a table, got %s", luaL_typename(L, index));
    }
    if (!luaShakeNumberField(L, index, "strength", out.strength, function, error) ||
        !luaShakeNumberField(L, index, "roughness", out.roughness, function, error) ||
        !luaShakeNumberField(L, index, "fadeIn", out.fadeIn, function, error) ||
        !luaShakeNumberField(L, index, "fadeOut", out.fadeOut, function, error)){
        return false;
    }
    lua_getfield(L, index, "seed");
    if (lua_isinteger(L, -1)){
        out.hasSeed = true;
        out.seed = (int)lua_tointeger(L, -1);
    }else if (!lua_isnil(L, -1)){
        lua_pop(L, 1);
        return error.set(function, "seed must be an integer");
    }
    lua_pop(L, 1);
    lua_getfield(L, index, "unscaled");
    if (lua_isboolean(L, -1)){
        out.unscaled = lua_toboolean(L, -1) ? 1 : 0;
    }else if (!lua_isnil(L, -1)){
        lua_pop(L, 1);
        return error.set(function, "unscaled must be a boolean");
    }
    lua_pop(L, 1);
    return true;
}

void luaPushShakeInstance(lua_State* L, const ShakeInstanceHandle& handle){
    if (!luabridge::push(L, handle)){
        lua_pushnil(L);
    }
}

// shake(preset [, options]) / shakeAt(position, radius, preset [, options]), on every global
// shaker (`shaker` null) or on one; `first` is the stack index of the first argument
int luaShakeCall(lua_State* L, CameraShaker* shaker, int first, bool fromPoint, const char* function){
    ShakeArgError error;
    const bool ok = [&]() -> bool {
        Vector3 position;
        float radius = 0.0f;
        int next = first;
        if (fromPoint){
            if (!gameobjectlua::luaValueArg<Vector3>(L, next, position)){
                return error.set(function, "position must be a Vector3");
            }
            if (lua_type(L, next + 1) != LUA_TNUMBER){
                return error.set(function, "radius must be a number");
            }
            radius = (float)lua_tonumber(L, next + 1);
            next += 2;
        }
        ShakeSource source;
        ShakeOptions options;
        if (!luaShakeSourceArg(L, next, source, function, error) || !luaShakeOptionsArg(L, next + 1, options, function, error)){
            return false;
        }
        ShakeInstanceHandle handle;
        if (shaker){
            handle = fromPoint ? shaker->shakeAt(position, radius, source, options) : shaker->shake(source, options);
        }else{
            handle = fromPoint ? CameraShake::shakeAt(position, radius, source, options) : CameraShake::shake(source, options);
        }
        luaPushShakeInstance(L, handle);
        return true;
    }();
    if (!ok){
        return luaL_error(L, "%s", error.text);
    }
    return 1;
}

// the CameraShaker of a method call (argument 1), null when it is not one
CameraShaker* luaShakerSelf(lua_State* L){
    if (!luabridge::isInstance<CameraShaker>(L, 1)) return nullptr;
    auto self = luabridge::get<CameraShaker*>(L, 1);
    return self ? self.value() : nullptr;
}

int luaCameraShakeShake(lua_State* L){
    return luaShakeCall(L, nullptr, 1, false, "CameraShake.shake");
}

int luaCameraShakeShakeAt(lua_State* L){
    return luaShakeCall(L, nullptr, 1, true, "CameraShake.shakeAt");
}

int luaCameraShakerShake(lua_State* L){
    CameraShaker* self = luaShakerSelf(L);
    if (!self) return luaL_error(L, "CameraShaker.shake: call it with a colon on a CameraShaker (shaker:shake(preset))");
    return luaShakeCall(L, self, 2, false, "CameraShaker.shake");
}

int luaCameraShakerShakeAt(lua_State* L){
    CameraShaker* self = luaShakerSelf(L);
    if (!self) return luaL_error(L, "CameraShaker.shakeAt: call it with a colon on a CameraShaker (shaker:shakeAt(position, radius, preset))");
    return luaShakeCall(L, self, 2, true, "CameraShaker.shakeAt");
}
}

void LuaBinding::registerGameObjectAnimationClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        .deriveClass<PoseAnimator, EntityHandle>("PoseAnimator")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addFunction("setAnimation", &PoseAnimator::setAnimation)
        .addFunction("getAnimation", &PoseAnimator::getAnimation)
        .addFunction("play", &PoseAnimator::play)
        .addFunction("pause", &PoseAnimator::pause)
        .addFunction("stop", &PoseAnimator::stop)
        .addFunction("isPlaying", &PoseAnimator::isPlaying)
        .addFunction("setTime", &PoseAnimator::setTime)
        .addFunction("getTime", &PoseAnimator::getTime)
        .addFunction("getLength", &PoseAnimator::getLength)
        .addFunction("setSpeed", &PoseAnimator::setSpeed)
        .addFunction("getSpeed", &PoseAnimator::getSpeed)
        // fps (0 = smooth): the pose holds on whole steps counted from each key (held drawings)
        .addProperty("poseFrameRate", &PoseAnimator::getPoseFrameRate, &PoseAnimator::setPoseFrameRate)
        .addFunction("setWeight", &PoseAnimator::setWeight)
        .addFunction("getWeight", &PoseAnimator::getWeight)
        .addProperty("autoplay", &PoseAnimator::isAutoplay, &PoseAnimator::setAutoplay)
        .addFunction("getPoseCount", &PoseAnimator::getPoseCount)
        .addFunction("getPoseName", &PoseAnimator::getPoseName)
        .addFunction("findPose", &PoseAnimator::findPose)
        .addFunction("goToPose",
            luabridge::overload<int>(&PoseAnimator::goToPose),
            luabridge::overload<int, float>(&PoseAnimator::goToPose),
            luabridge::overload<int, float, float>(&PoseAnimator::goToPose),
            luabridge::overload<int, float, float, float>(&PoseAnimator::goToPose),
            luabridge::overload<const std::string&>(&PoseAnimator::goToPose),
            luabridge::overload<const std::string&, float>(&PoseAnimator::goToPose),
            luabridge::overload<const std::string&, float, float>(&PoseAnimator::goToPose),
            luabridge::overload<const std::string&, float, float, float>(&PoseAnimator::goToPose))
        .addFunction("isLoaded", &PoseAnimator::isLoaded)
        // a function called when a one-shot animation ends
        .addProperty("onFinish", [] (PoseAnimator* self, lua_State* L) { return &self->getOnFinish(); }, [] (PoseAnimator* self, lua_State* L) { self->getOnFinish() = L; })
        .addFunction("getPoseAnimatorComponent", &PoseAnimator::getComponent<PoseAnimatorComponent>)
        .endClass();

    // a clip event as onEvent subscribers receive it (a copy)
    luabridge::getGlobalNamespace(L)
        .beginClass<AnimationEvent>("AnimationEvent")
        .addProperty("functionName", &AnimationEvent::functionName)
        .addProperty("state", &AnimationEvent::state)
        .addProperty("time", &AnimationEvent::time)
        // the event's args: a 1-based table of numbers, strings and booleans
        .addProperty("args", +[](const AnimationEvent* self, lua_State* L) -> luabridge::LuaRef {
            luabridge::LuaRef table = luabridge::newTable(L);
            for (size_t i = 0; i < self->args.size(); i++){
                const AnimationEventArg& arg = self->args[i];
                if (const double* number = std::get_if<double>(&arg)){
                    table[(int)i + 1] = *number;
                }else if (const std::string* text = std::get_if<std::string>(&arg)){
                    table[(int)i + 1] = *text;
                }else{
                    table[(int)i + 1] = std::get<bool>(arg);
                }
            }
            return table;
        })
        .addFunction("getArgCount", &AnimationEvent::getArgCount)
        .addFunction("getArgType", &AnimationEvent::getArgType)
        .addFunction("getNumberArg", &AnimationEvent::getNumberArg)
        .addFunction("getStringArg", &AnimationEvent::getStringArg)
        .addFunction("getBoolArg", &AnimationEvent::getBoolArg)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<AnimationState>("AnimationState")
        .addFunction("isValid", &AnimationState::isValid)
        .addProperty("name", &AnimationState::getName)
        .addProperty("clip", &AnimationState::getClip)
        .addProperty("time", &AnimationState::getTime, &AnimationState::setTime)
        .addProperty("normalizedTime", &AnimationState::getNormalizedTime, &AnimationState::setNormalizedTime)
        .addProperty("speed", &AnimationState::getSpeed, &AnimationState::setSpeed)
        .addProperty("weight", &AnimationState::getWeight, &AnimationState::setWeight)
        .addProperty("length", &AnimationState::getLength)
        .addProperty("wrap", &AnimationState::getWrap, &AnimationState::setWrap)
        .addProperty("enabled", &AnimationState::isEnabled, &AnimationState::setEnabled)
        // the layer the state plays on (a runtime move: it keeps its time and weight)
        .addProperty("layer", &AnimationState::getLayer, &AnimationState::setLayer)
        // Unity AddMixingTransform: the state then animates only these paths (recursive: and below)
        .addFunction("addMixingTransform",
            luabridge::overload<const std::string&>(&AnimationState::addMixingTransform),
            luabridge::overload<const std::string&, bool>(&AnimationState::addMixingTransform))
        .addFunction("removeMixingTransform", &AnimationState::removeMixingTransform)
        .addFunction("clearMixingTransforms", &AnimationState::clearMixingTransforms)
        // humanoid clips: plays left and right swapped (overrides the entry's Mirror; resetMirror() goes back)
        .addProperty("mirror", &AnimationState::getMirror, &AnimationState::setMirror)
        // humanoid clips: the legs reach the clip's foot goals (overrides the entry's Foot IK; resetFootIK() goes back)
        .addProperty("footIK", &AnimationState::getFootIK, &AnimationState::setFootIK)
        // mirror back to the entry's (or the controller state's) Mirror
        .addFunction("resetMirror", &AnimationState::resetMirror)
        // footIK back to the entry's (or the controller state's) Foot IK
        .addFunction("resetFootIK", &AnimationState::resetFootIK)
        // a humanoid clip, or a generic clip being retargeted
        .addProperty("isHumanoid", &AnimationState::isHumanoid)
        // the clip's tracks (humanoid tracks aside), and how many found their GameObject: 0 of
        // several plays and moves nothing (the clip's paths name another hierarchy)
        .addProperty("trackCount", &AnimationState::getTrackCount)
        .addProperty("boundTracks", &AnimationState::getBoundTracks)
        .endClass();

    // upstream's AnimatorStateInfo of the Animation Player (AnimationPlayer:getCurrentStateInfo):
    // ControllerStateInfo here, AnimatorStateInfo is the Animator's (registered below)
    luabridge::getGlobalNamespace(L)
        .beginClass<ControllerStateInfo>("ControllerStateInfo")
        .addProperty("isValid", &ControllerStateInfo::isValid)
        .addProperty("name", &ControllerStateInfo::name)
        .addProperty("fullName", &ControllerStateInfo::fullName)
        .addProperty("normalizedTime", &ControllerStateInfo::normalizedTime)
        .addProperty("length", &ControllerStateInfo::length)
        .addProperty("speed", &ControllerStateInfo::speed)
        .addProperty("loop", &ControllerStateInfo::loop)
        .endClass();

    // Unity's PlayMode: what play / crossFade stop
    luabridge::getGlobalNamespace(L)
        .beginNamespace("PlayMode")
        .addVariable("STOP_SAME_LAYER", PlayMode::StopSameLayer)
        .addVariable("STOP_ALL", PlayMode::StopAll)
        .endNamespace();

    // Unity's legacy Animation component: clips played with fades, blends and queues
    luabridge::getGlobalNamespace(L)
        .deriveClass<AnimationPlayer, EntityHandle>("AnimationPlayer")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addFunction("play",
            luabridge::overload<const std::string&>(&AnimationPlayer::play),
            luabridge::overload<const std::string&, float>(&AnimationPlayer::play),
            luabridge::overload<const std::string&, float, PlayMode>(&AnimationPlayer::play))
        .addFunction("crossFade",
            luabridge::overload<const std::string&>(&AnimationPlayer::crossFade),
            luabridge::overload<const std::string&, float>(&AnimationPlayer::crossFade),
            luabridge::overload<const std::string&, float, PlayMode>(&AnimationPlayer::crossFade))
        // Unity's Animator.Play(name, layer, normalizedTime) / CrossFadeInFixedTime(name, seconds, layer)
        .addFunction("playInLayer",
            luabridge::overload<const std::string&, int>(&AnimationPlayer::playInLayer),
            luabridge::overload<const std::string&, int, float>(&AnimationPlayer::playInLayer))
        .addFunction("crossFadeInLayer", &AnimationPlayer::crossFadeInLayer)
        .addFunction("blend",
            luabridge::overload<const std::string&, float>(&AnimationPlayer::blend),
            luabridge::overload<const std::string&, float, float>(&AnimationPlayer::blend))
        .addFunction("queue",
            luabridge::overload<const std::string&>(&AnimationPlayer::queue),
            luabridge::overload<const std::string&, float>(&AnimationPlayer::queue))
        .addFunction("stop",
            luabridge::overload<>(&AnimationPlayer::stop),
            luabridge::overload<const std::string&>(&AnimationPlayer::stop))
        .addFunction("rewind",
            luabridge::overload<>(&AnimationPlayer::rewind),
            luabridge::overload<const std::string&>(&AnimationPlayer::rewind))
        .addFunction("sample", &AnimationPlayer::sample)
        .addFunction("isPlaying",
            luabridge::constOverload<>(&AnimationPlayer::isPlaying),
            luabridge::constOverload<const std::string&>(&AnimationPlayer::isPlaying))
        .addFunction("getState", &AnimationPlayer::getState)
        .addFunction("getAnimatedProperties", &AnimationPlayer::getAnimatedProperties)
        .addFunction("addClip",
            luabridge::overload<const std::string&>(&AnimationPlayer::addClip),
            luabridge::overload<const std::string&, const std::string&>(&AnimationPlayer::addClip),
            // addClip(path, name | nil, {retarget, mirror, footIK, layer})
            luabridge::overload<AnimationPlayer*, const std::string&, const luabridge::LuaRef&, const luabridge::LuaRef&>(
                +[](AnimationPlayer* self, const std::string& path, const luabridge::LuaRef& name, const luabridge::LuaRef& options){
                    AnimationClipOptions values;
                    if (!name.isNil() && !name.isString()){
                        throw std::runtime_error("AnimationPlayer:addClip: the name is a string, or nil for the clip's own");
                    }
                    if (!options.isNil() && !options.isTable()){
                        throw std::runtime_error("AnimationPlayer:addClip: the options are a table {retarget, mirror, footIK, layer}");
                    }
                    if (options.isTable()){
                        for (luabridge::Iterator it(options); !it.isNil(); ++it){
                            const luabridge::LuaRef key = it.key();
                            const std::string field = key.isString() ? key.unsafe_cast<std::string>() : std::string();
                            if (field != "retarget" && field != "mirror" && field != "footIK" && field != "layer"){
                                throw std::runtime_error("AnimationPlayer:addClip: unknown option '" + (field.empty() ? key.tostring() : field) +
                                                         "' (options are retarget, mirror, footIK, layer)");
                            }
                        }
                        auto flag = [&](const char* field, bool& out){
                            const luabridge::LuaRef value = options[field];
                            if (value.isNil()) return;
                            if (!value.isBool()) throw std::runtime_error(std::string("AnimationPlayer:addClip: ") + field + " is true or false");
                            out = value.unsafe_cast<bool>();
                        };
                        flag("retarget", values.retarget);
                        flag("mirror", values.mirror);
                        flag("footIK", values.footIK);
                        const luabridge::LuaRef layer = options["layer"];
                        if (!layer.isNil()){
                            const double index = layer.isNumber() ? layer.unsafe_cast<double>() : -1.0;
                            if (!layer.isNumber() || index != std::floor(index) || index < 0.0 || index > 1e6){
                                throw std::runtime_error("AnimationPlayer:addClip: layer is a layer index, a whole number (0 is the base layer)");
                            }
                            values.layer = (int)index;
                        }
                    }
                    return self->addClip(path, name.isString() ? name.unsafe_cast<std::string>() : std::string(), values);
                }))
        .addFunction("removeClip", &AnimationPlayer::removeClip)
        .addFunction("getClipCount", &AnimationPlayer::getClipCount)
        .addFunction("getClipName", &AnimationPlayer::getClipName)
        .addProperty("speed", &AnimationPlayer::getSpeed, &AnimationPlayer::setSpeed)
        // fps (0 = smooth): every track holds on whole steps from its previous key, fades step too
        .addProperty("poseFrameRate", &AnimationPlayer::getPoseFrameRate, &AnimationPlayer::setPoseFrameRate)
        // Unity's Apply Root Motion: the base layer's clip root motion moves the GameObject
        .addProperty("applyRootMotion", &AnimationPlayer::getApplyRootMotion, &AnimationPlayer::setApplyRootMotion)
        .addProperty("legacyRootDrift", &AnimationPlayer::getLegacyRootDrift, &AnimationPlayer::setLegacyRootDrift)
        .addProperty("defaultClip", &AnimationPlayer::getDefaultClip, &AnimationPlayer::setDefaultClip)
        .addProperty("defaultFadeTime", &AnimationPlayer::getDefaultFadeTime, &AnimationPlayer::setDefaultFadeTime)
        .addProperty("playAutomatically", &AnimationPlayer::isPlayAutomatically, &AnimationPlayer::setPlayAutomatically)
        .addProperty("enabled", &AnimationPlayer::isEnabled, &AnimationPlayer::setEnabled)
        .addFunction("isLoaded", &AnimationPlayer::isLoaded)
        // layers (index 0 is the base layer; a layer is an index or a name)
        .addFunction("getLayerCount", &AnimationPlayer::getLayerCount)
        .addFunction("getLayerName", &AnimationPlayer::getLayerName)
        .addFunction("getLayerIndex", &AnimationPlayer::getLayerIndex)
        .addFunction("addLayer",
            luabridge::overload<const std::string&>(&AnimationPlayer::addLayer),
            luabridge::overload<const std::string&, float>(&AnimationPlayer::addLayer),
            luabridge::overload<const std::string&, float, const std::string&>(&AnimationPlayer::addLayer),
            luabridge::overload<const std::string&, float, const std::string&, const std::string&>(&AnimationPlayer::addLayer))
        // a layer by index or by name, dispatched by hand (LuaBridge's overload sets leak a failed
        // attempt's error text: LeakSanitizer)
        .addFunction("removeLayer", +[](AnimationPlayer* self, lua_State* L) -> bool {
            if (lua_type(L, 2) == LUA_TSTRING) return self->removeLayer(std::string(lua_tostring(L, 2)));
            return self->removeLayer((int)luaL_checkinteger(L, 2));
        })
        .addFunction("setLayerWeight", +[](AnimationPlayer* self, lua_State* L) {
            const float weight = (float)luaL_checknumber(L, 3);
            const bool faded = lua_isnumber(L, 4);
            const float fade = faded ? (float)lua_tonumber(L, 4) : 0.0f;
            if (lua_type(L, 2) == LUA_TSTRING){
                const std::string layer = lua_tostring(L, 2);
                if (faded) self->setLayerWeight(layer, weight, fade);
                else self->setLayerWeight(layer, weight);
                return;
            }
            const int layer = (int)luaL_checkinteger(L, 2);
            if (faded) self->setLayerWeight(layer, weight, fade);
            else self->setLayerWeight(layer, weight);
        })
        .addFunction("getLayerWeight", +[](const AnimationPlayer* self, lua_State* L) -> float {
            if (lua_type(L, 2) == LUA_TSTRING) return self->getLayerWeight(std::string(lua_tostring(L, 2)));
            return self->getLayerWeight((int)luaL_checkinteger(L, 2));
        })
        .addFunction("setLayerMask", +[](AnimationPlayer* self, lua_State* L) {
            const std::string mask = luaL_checkstring(L, 3);
            if (lua_type(L, 2) == LUA_TSTRING) self->setLayerMask(std::string(lua_tostring(L, 2)), mask);
            else self->setLayerMask((int)lua_tointeger(L, 2), mask);
        })
        .addFunction("getLayerMask", +[](const AnimationPlayer* self, lua_State* L) -> std::string {
            if (lua_type(L, 2) == LUA_TSTRING) return self->getLayerMask(std::string(lua_tostring(L, 2)));
            return self->getLayerMask((int)luaL_checkinteger(L, 2));
        })
        .addFunction("setLayerBlendMode", +[](AnimationPlayer* self, lua_State* L) {
            const std::string mode = luaL_checkstring(L, 3);
            if (lua_type(L, 2) == LUA_TSTRING) self->setLayerBlendMode(std::string(lua_tostring(L, 2)), mode);
            else self->setLayerBlendMode((int)lua_tointeger(L, 2), mode);
        })
        .addFunction("getLayerBlendMode", +[](const AnimationPlayer* self, lua_State* L) -> std::string {
            if (lua_type(L, 2) == LUA_TSTRING) return self->getLayerBlendMode(std::string(lua_tostring(L, 2)));
            return self->getLayerBlendMode((int)luaL_checkinteger(L, 2));
        })
        // Mesh Space Rotation of a layer (index or name): authored like the Inspector's checkbox,
        // unlike the runtime setters above (docs/specs/mesh-space-rotation.md R17)
        .addFunction("setLayerMeshSpaceRotation", +[](AnimationPlayer* self, lua_State* L) {
            luaL_checktype(L, 3, LUA_TBOOLEAN);
            const bool enabled = lua_toboolean(L, 3) != 0;
            if (lua_type(L, 2) == LUA_TSTRING) self->setLayerMeshSpaceRotation(std::string(lua_tostring(L, 2)), enabled);
            else self->setLayerMeshSpaceRotation((int)luaL_checkinteger(L, 2), enabled);
        })
        .addFunction("getLayerMeshSpaceRotation", +[](const AnimationPlayer* self, lua_State* L) -> bool {
            if (lua_type(L, 2) == LUA_TSTRING) return self->getLayerMeshSpaceRotation(std::string(lua_tostring(L, 2)));
            return self->getLayerMeshSpaceRotation((int)luaL_checkinteger(L, 2));
        })
        .addFunction("stopLayer", +[](AnimationPlayer* self, lua_State* L) {
            const bool faded = lua_isnumber(L, 3);
            const float fade = faded ? (float)lua_tonumber(L, 3) : 0.0f;
            if (lua_type(L, 2) == LUA_TSTRING){
                const std::string layer = lua_tostring(L, 2);
                if (faded) self->stopLayer(layer, fade);
                else self->stopLayer(layer);
                return;
            }
            const int layer = (int)luaL_checkinteger(L, 2);
            if (faded) self->stopLayer(layer, fade);
            else self->stopLayer(layer);
        })
        // upstream's Animator Controller calls: the GameObject's Animator (object/AnimationPlayer.h)
        .addProperty("controller", &AnimationPlayer::getController, &AnimationPlayer::setController)
        .addFunction("hasController", &AnimationPlayer::hasController)
        .addFunction("setFloat",
            luabridge::overload<const std::string&, float>(&AnimationPlayer::setFloat),
            luabridge::overload<const std::string&, float, float>(&AnimationPlayer::setFloat))
        .addFunction("getFloat", &AnimationPlayer::getFloat)
        .addFunction("setInteger", &AnimationPlayer::setInteger)
        .addFunction("getInteger", &AnimationPlayer::getInteger)
        .addFunction("setBool", &AnimationPlayer::setBool)
        .addFunction("getBool", &AnimationPlayer::getBool)
        .addFunction("setTrigger", &AnimationPlayer::setTrigger)
        .addFunction("resetTrigger", &AnimationPlayer::resetTrigger)
        .addFunction("hasParameter", &AnimationPlayer::hasParameter)
        .addFunction("getParameterType", &AnimationPlayer::getParameterType)
        // an optional layer read by hand (LuaBridge's overload resolution of () / (int) leaks the
        // failed attempt's error text: LeakSanitizer)
        .addFunction("getCurrentStateName", +[](const AnimationPlayer* self, lua_State* L) -> std::string {
            return lua_isnumber(L, 2) ? self->getCurrentStateName((int)lua_tointeger(L, 2)) : self->getCurrentStateName();
        })
        .addFunction("getCurrentStateInfo", +[](const AnimationPlayer* self, lua_State* L) -> ControllerStateInfo {
            return lua_isnumber(L, 2) ? self->getCurrentStateInfo((int)lua_tointeger(L, 2)) : self->getCurrentStateInfo();
        })
        .addFunction("getNextStateInfo", +[](const AnimationPlayer* self, lua_State* L) -> ControllerStateInfo {
            return lua_isnumber(L, 2) ? self->getNextStateInfo((int)lua_tointeger(L, 2)) : self->getNextStateInfo();
        })
        .addFunction("isInTransition", +[](const AnimationPlayer* self, lua_State* L) -> bool {
            return lua_isnumber(L, 2) ? self->isInTransition((int)lua_tointeger(L, 2)) : self->isInTransition();
        })
        // functions called with (layer, state name) when a controller state is entered / exited
        .addProperty("onStateEnter", [] (AnimationPlayer* self, lua_State*) { return &self->getOnStateEnter(); }, [] (AnimationPlayer* self, lua_State* L) { self->getOnStateEnter() = L; })
        .addProperty("onStateExit", [] (AnimationPlayer* self, lua_State*) { return &self->getOnStateExit(); }, [] (AnimationPlayer* self, lua_State* L) { self->getOnStateExit() = L; })
        // a function called with an AnimationEvent when a clip event fires
        .addProperty("onEvent", [] (AnimationPlayer* self, lua_State*) { return &self->getOnEvent(); }, [] (AnimationPlayer* self, lua_State* L) { self->getOnEvent() = L; })
        // a function called with the state name when a once state ends (or a clamp_forever one first reaches its end)
        .addProperty("onFinish", [] (AnimationPlayer* self, lua_State*) { return &self->getOnFinish(); }, [] (AnimationPlayer* self, lua_State* L) { self->getOnFinish() = L; })
        .addFunction("getAnimationPlayerComponent", &AnimationPlayer::getComponent<AnimationPlayerComponent>)
        .endClass();

    // A baked socket's pose in the GameObject's space (VertexAnimator:getSocketPose)
    luabridge::getGlobalNamespace(L)
        .beginClass<VertexAnimatorSocketPose>("VertexAnimatorSocketPose")
        .addProperty("position", &VertexAnimatorSocketPose::position)
        .addProperty("rotation", &VertexAnimatorSocketPose::rotation)
        // false when the socket or the asset is not there
        .addProperty("valid", &VertexAnimatorSocketPose::valid)
        .endClass();

    // Plays a baked Vertex Animation (.vat) on the GPU: the GameObject and every instance of its
    // Instanced Mesh, each with its own clip, time, speed and crossfade. Instances count from 0
    luabridge::getGlobalNamespace(L)
        .deriveClass<VertexAnimator, EntityHandle>("VertexAnimator")
        .addConstructor <void (*) (Scene*, Entity)> ()
        // plays a clip now; with a fade > 0, crossFade
        .addFunction("play",
            luabridge::overload<const std::string&>(&VertexAnimator::play),
            luabridge::overload<const std::string&, float>(&VertexAnimator::play))
        // fades to a clip over `fade` seconds (defaultFadeTime without it)
        .addFunction("crossFade",
            luabridge::overload<const std::string&>(&VertexAnimator::crossFade),
            luabridge::overload<const std::string&, float>(&VertexAnimator::crossFade))
        // holds clips a and b at a fixed weight of b (0..1), b's phase following a's (walk/run by speed)
        .addFunction("blend", &VertexAnimator::blend)
        // plays a clip when the current one ends (or ends its cycle)
        .addFunction("queue", &VertexAnimator::queue)
        // holds the current pose
        .addFunction("stop", &VertexAnimator::stop)
        .addFunction("isPlaying",
            luabridge::constOverload<>(&VertexAnimator::isPlaying),
            luabridge::constOverload<const std::string&>(&VertexAnimator::isPlaying))
        // seconds in the current clip
        .addProperty("time", &VertexAnimator::getTime, &VertexAnimator::setTime)
        // 0..1 in the current clip
        .addProperty("normalizedTime", &VertexAnimator::getNormalizedTime)
        // multiplies every clip's speed (phases are kept)
        .addProperty("speed", &VertexAnimator::getSpeed, &VertexAnimator::setSpeed)
        // the clip playing (the one faded to during a crossfade)
        .addProperty("currentClip", &VertexAnimator::getCurrentClip)
        .addFunction("getClipNames", &VertexAnimator::getClipNames)
        // seconds, 0 for an unknown clip
        .addFunction("getClipLength", &VertexAnimator::getClipLength)
        // a baked socket now: position and rotation in the GameObject's space (of an instance with its index)
        .addFunction("getSocketPose",
            luabridge::constOverload<const std::string&>(&VertexAnimator::getSocketPose),
            luabridge::constOverload<const std::string&, int>(&VertexAnimator::getSocketPose))
        .addFunction("playInstance",
            luabridge::overload<int, const std::string&>(&VertexAnimator::playInstance),
            luabridge::overload<int, const std::string&, float>(&VertexAnimator::playInstance))
        .addFunction("crossFadeInstance", &VertexAnimator::crossFadeInstance)
        .addFunction("setInstanceSpeed", &VertexAnimator::setInstanceSpeed)
        .addFunction("setInstanceTime", &VertexAnimator::setInstanceTime)
        .addFunction("getInstanceClip", &VertexAnimator::getInstanceClip)
        .addFunction("getInstanceNormalizedTime", &VertexAnimator::getInstanceNormalizedTime)
        .addFunction("getInstanceCount", &VertexAnimator::getInstanceCount)
        // the GameObject and every instance
        .addFunction("playAll",
            luabridge::overload<const std::string&>(&VertexAnimator::playAll),
            luabridge::overload<const std::string&, float>(&VertexAnimator::playAll))
        // every instance at a seeded time of its clip (the same seed, the same times)
        .addFunction("randomizeTimes", &VertexAnimator::randomizeTimes)
        // the .vat, relative to the assets folder
        .addProperty("animation", &VertexAnimator::getAnimation, &VertexAnimator::setAnimation)
        .addProperty("defaultClip", &VertexAnimator::getDefaultClip, &VertexAnimator::setDefaultClip)
        .addProperty("playAutomatically", &VertexAnimator::isPlayAutomatically, &VertexAnimator::setPlayAutomatically)
        .addProperty("randomStart", &VertexAnimator::isRandomStart, &VertexAnimator::setRandomStart)
        .addProperty("defaultFadeTime", &VertexAnimator::getDefaultFadeTime, &VertexAnimator::setDefaultFadeTime)
        .addProperty("instanceEvents", &VertexAnimator::isInstanceEvents, &VertexAnimator::setInstanceEvents)
        // editor: animate in edit mode
        .addProperty("preview", &VertexAnimator::isPreview, &VertexAnimator::setPreview)
        .addProperty("enabled", &VertexAnimator::isEnabled, &VertexAnimator::setEnabled)
        .addFunction("isLoaded", &VertexAnimator::isLoaded)
        // why it does not play ("" when it does)
        .addFunction("getLoadError", &VertexAnimator::getLoadError)
        // a function called with an AnimationEvent when a clip event fires (GameObjects without instances)
        .addProperty("onEvent", [] (VertexAnimator* self, lua_State*) { return &self->getOnEvent(); }, [] (VertexAnimator* self, lua_State* L) { self->getOnEvent() = L; })
        // a function called with the clip name when a once clip ends
        .addProperty("onFinish", [] (VertexAnimator* self, lua_State*) { return &self->getOnFinish(); }, [] (VertexAnimator* self, lua_State* L) { self->getOnFinish() = L; })
        // a function called with (instance, AnimationEvent) when instanceEvents is on
        .addProperty("onInstanceEvent", [] (VertexAnimator* self, lua_State*) { return &self->getOnInstanceEvent(); }, [] (VertexAnimator* self, lua_State* L) { self->getOnInstanceEvent() = L; })
        // a function called with (instance, clip name) when instanceEvents is on
        .addProperty("onInstanceFinish", [] (VertexAnimator* self, lua_State*) { return &self->getOnInstanceFinish(); }, [] (VertexAnimator* self, lua_State* L) { self->getOnInstanceFinish() = L; })
        .addFunction("getVertexAnimatorComponent", &VertexAnimator::getComponent<VertexAnimatorComponent>)
        .endClass();

    // a layer's current or next state (Animator:getCurrentState / getNextState)
    luabridge::getGlobalNamespace(L)
        .beginClass<AnimatorStateInfo>("AnimatorStateInfo")
        .addProperty("valid", &AnimatorStateInfo::valid)
        .addProperty("name", &AnimatorStateInfo::name)
        .addProperty("fullPath", &AnimatorStateInfo::fullPath)
        .addProperty("tag", &AnimatorStateInfo::tag)
        .addProperty("normalizedTime", &AnimatorStateInfo::normalizedTime)
        .addProperty("length", &AnimatorStateInfo::length)
        .addProperty("loop", &AnimatorStateInfo::loop)
        .addProperty("speed", &AnimatorStateInfo::speed)
        // the state's humanoid playback: left and right swapped / the legs reach the foot goals
        .addProperty("mirror", &AnimatorStateInfo::mirror)
        .addProperty("footIK", &AnimatorStateInfo::footIK)
        // the state's Variations: the clip in play (0-based, -1 when none) and its path
        .addProperty("variation", &AnimatorStateInfo::variation)
        .addProperty("variationClip", &AnimatorStateInfo::variationClip)
        .endClass();

    // Unity's Animator: an Animator Controller's parameters, states, layers, montages, IK and root motion
    luabridge::getGlobalNamespace(L)
        .deriveClass<Animator, EntityHandle>("Animator")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addProperty("controller", &Animator::getController, &Animator::setController)
        .addFunction("isLoaded", &Animator::isLoaded)
        .addFunction("setFloat",
            luabridge::overload<const std::string&, float>(&Animator::setFloat),
            luabridge::overload<const std::string&, float, float, float>(&Animator::setFloat))
        .addFunction("getFloat", &Animator::getFloat)
        .addFunction("setInteger", &Animator::setInteger)
        .addFunction("getInteger", &Animator::getInteger)
        .addFunction("setBool", &Animator::setBool)
        .addFunction("getBool", &Animator::getBool)
        // no maxAge (or < 0): waits for a transition however late (Unity's latch); maxAge > 0: reset
        // when no transition took it within maxAge seconds of the Animator's time; maxAge 0: the next
        // Animator update's transitions take it or it is dropped then (a one-frame intent)
        .addFunction("setTrigger",
            luabridge::overload<const std::string&>(&Animator::setTrigger),
            luabridge::overload<const std::string&, float>(&Animator::setTrigger))
        .addFunction("resetTrigger", &Animator::resetTrigger)
        .addFunction("getParameterIndex", &Animator::getParameterIndex)
        .addFunction("getParameterCount", &Animator::getParameterCount)
        .addFunction("getParameterName", &Animator::getParameterName)
        .addFunction("play",
            luabridge::overload<const std::string&>(&Animator::play),
            luabridge::overload<const std::string&, int>(&Animator::play),
            luabridge::overload<const std::string&, int, float>(&Animator::play))
        .addFunction("crossFade",
            luabridge::overload<const std::string&, float>(&Animator::crossFade),
            luabridge::overload<const std::string&, float, int>(&Animator::crossFade),
            luabridge::overload<const std::string&, float, int, float>(&Animator::crossFade))
        .addFunction("crossFadeInFixedTime",
            luabridge::overload<const std::string&, float>(&Animator::crossFadeInFixedTime),
            luabridge::overload<const std::string&, float, int>(&Animator::crossFadeInFixedTime),
            luabridge::overload<const std::string&, float, int, float>(&Animator::crossFadeInFixedTime))
        .addFunction("getCurrentState", &Animator::getCurrentState)
        .addFunction("getNextState", &Animator::getNextState)
        // the layer is optional (0: the base layer), as upstream's controller calls had it
        .addFunction("isInTransition", +[](const Animator* self, lua_State* L) -> bool {
            return self->isInTransition(lua_isnumber(L, 2) ? (int)lua_tointeger(L, 2) : 0);
        })
        // upstream's controller calls (its getAnimator returned the Animation Player that played
        // the controller; getAnimator now returns this Animator): kept so its scripts run as
        // they were written (docs/specs/S21-animation.md "Upstream absorption")
        .addFunction("getCurrentStateName", +[](const Animator* self, lua_State* L) -> std::string {
            return self->getCurrentState(lua_isnumber(L, 2) ? (int)lua_tointeger(L, 2) : 0).name;
        })
        .addFunction("getCurrentStateInfo", +[](const Animator* self, lua_State* L) -> ControllerStateInfo {
            return toControllerStateInfo(self->getCurrentState(lua_isnumber(L, 2) ? (int)lua_tointeger(L, 2) : 0));
        })
        .addFunction("getNextStateInfo", +[](const Animator* self, lua_State* L) -> ControllerStateInfo {
            return toControllerStateInfo(self->getNextState(lua_isnumber(L, 2) ? (int)lua_tointeger(L, 2) : 0));
        })
        .addFunction("playInLayer", +[](Animator* self, const std::string& name, int layer, lua_State* L) {
            if (lua_isnumber(L, 4)) self->play(name, layer, (float)lua_tonumber(L, 4));
            else self->play(name, layer);
        })
        .addFunction("crossFadeInLayer", +[](Animator* self, const std::string& name, float seconds, int layer) { self->crossFade(name, seconds, layer); })
        .addFunction("hasController", +[](const Animator* self) -> bool { return !self->getController().empty(); })
        .addFunction("hasParameter", +[](const Animator* self, const std::string& name) -> bool { return self->getParameterIndex(name) >= 0; })
        // a state name or "Layer.Machine.State", in any layer or in `layer`
        .addFunction("hasState",
            luabridge::constOverload<const std::string&>(&Animator::hasState),
            luabridge::constOverload<const std::string&, int>(&Animator::hasState))
        .addFunction("setRandomSeed", &Animator::setRandomSeed)
        .addFunction("getLayerCount", &Animator::getLayerCount)
        .addFunction("getLayerName", &Animator::getLayerName)
        .addFunction("getLayerIndex", &Animator::getLayerIndex)
        // a layer by index or by name (upstream's player-controller scripts name it), an optional
        // fade in seconds. Before the controller loaded the weight waits for it (by index only)
        .addFunction("setLayerWeight", +[](Animator* self, lua_State* L) {
            const float weight = (float)luaL_checknumber(L, 3);
            const float fade = lua_isnumber(L, 4) ? (float)lua_tonumber(L, 4) : 0.0f;
            if (lua_type(L, 2) == LUA_TSTRING) self->setLayerWeight(std::string(lua_tostring(L, 2)), weight, fade);
            else self->setLayerWeight((int)luaL_checkinteger(L, 2), weight, fade);
        })
        .addFunction("getLayerWeight", +[](const Animator* self, lua_State* L) -> float {
            const int layer = lua_type(L, 2) == LUA_TSTRING ? self->getLayerIndex(lua_tostring(L, 2)) : (int)luaL_checkinteger(L, 2);
            return self->getLayerWeight(layer);
        })
        // Mesh Space Rotation (docs/specs/mesh-space-rotation.md R14): a runtime override of this
        // Animator, a layer by index or by name (an unknown one warned once, as on the Animation
        // Player); `enabled` is required (nil is not false), as the Animation Player's
        .addFunction("setLayerMeshSpaceRotation", +[](Animator* self, lua_State* L) {
            luaL_checktype(L, 3, LUA_TBOOLEAN);
            const bool enabled = lua_toboolean(L, 3) != 0;
            if (lua_type(L, 2) == LUA_TSTRING) self->setLayerMeshSpaceRotation(std::string(lua_tostring(L, 2)), enabled);
            else self->setLayerMeshSpaceRotation((int)luaL_checkinteger(L, 2), enabled);
        })
        .addFunction("getLayerMeshSpaceRotation", +[](const Animator* self, lua_State* L) -> bool {
            if (lua_type(L, 2) == LUA_TSTRING) return self->getLayerMeshSpaceRotation(std::string(lua_tostring(L, 2)));
            return self->getLayerMeshSpaceRotation((int)luaL_checkinteger(L, 2));
        })
        .addFunction("playMontage",
            luabridge::overload<const std::string&>(&Animator::playMontage),
            luabridge::overload<const std::string&, float>(&Animator::playMontage),
            luabridge::overload<const std::string&, float, const std::string&>(&Animator::playMontage))
        .addFunction("stopMontage",
            luabridge::overload<>(&Animator::stopMontage),
            luabridge::overload<float>(&Animator::stopMontage))
        .addFunction("isMontagePlaying", &Animator::isMontagePlaying)
        .addFunction("getMontage", &Animator::getMontage)
        .addFunction("getMontageSection", &Animator::getMontageSection)
        .addFunction("montageJumpToSection", &Animator::montageJumpToSection)
        .addFunction("montageSetNextSection", &Animator::montageSetNextSection)
        .addFunction("setIKTarget",
            luabridge::overload<const std::string&, const Vector3&>(&Animator::setIKTarget),
            luabridge::overload<const std::string&, const Vector3&, float>(&Animator::setIKTarget))
        .addFunction("clearIKTarget", &Animator::clearIKTarget)
        .addFunction("setIKWeight", &Animator::setIKWeight)
        .addFunction("isIKReached", &Animator::isIKReached)
        .addFunction("setIKSoften", &Animator::setIKSoften)
        .addFunction("setIKHingeAxis", &Animator::setIKHingeAxis)
        .addFunction("setIKTwist", &Animator::setIKTwist)
        .addFunction("setIKAimOffset", &Animator::setIKAimOffset)
        .addFunction("setLookAt",
            luabridge::overload<const Vector3&>(&Animator::setLookAt),
            luabridge::overload<const Vector3&, float>(&Animator::setLookAt))
        // true when getBonePosition / getBoneRotation give this bone now; false (no warning) for a
        // bone the rig does not have and until the Animator's rig is bound
        .addFunction("hasBone", &Animator::hasBone)
        // world position of the bone's last evaluated pose, or nil: nil until the Animator's rig is
        // bound, i.e. while its model loads, and for a bone the rig does not have (warned once, with
        // the nearest names); test with hasBone or `if p then`
        .addFunction("getBonePosition", &Animator::getBonePosition)
        // world rotation of the bone's last evaluated pose, or nil: nil until the Animator's rig is
        // bound, i.e. while its model loads, and for a bone the rig does not have (warned once, with
        // the nearest names); test with hasBone or `if r then`
        .addFunction("getBoneRotation", &Animator::getBoneRotation)
        .addProperty("speed", &Animator::getSpeed, &Animator::setSpeed)
        // fps (0 = smooth): every track holds on whole steps from its previous key, transitions
        // step too; root motion and events stay at the true time
        .addProperty("poseFrameRate", &Animator::getPoseFrameRate, &Animator::setPoseFrameRate)
        .addProperty("applyRootMotion", &Animator::isApplyRootMotion, &Animator::setApplyRootMotion)
        .addProperty("legacyRootDrift", &Animator::isLegacyRootDrift, &Animator::setLegacyRootDrift)
        .addFunction("getDeltaPosition", &Animator::getDeltaPosition)
        .addFunction("getDeltaRotation", &Animator::getDeltaRotation)
        .addFunction("isHumanoid", &Animator::isHumanoid)
        // a function called with an AnimationEvent when an event fires
        .addProperty("onEvent", [] (Animator* self, lua_State*) { return &self->getOnEvent(); }, [] (Animator* self, lua_State* L) { self->getOnEvent() = L; })
        // functions called with (layer name, state full path)
        .addProperty("onStateEnter", [] (Animator* self, lua_State*) { return &self->getOnStateEnter(); }, [] (Animator* self, lua_State* L) { self->getOnStateEnter() = L; })
        .addProperty("onStateExit", [] (Animator* self, lua_State*) { return &self->getOnStateExit(); }, [] (Animator* self, lua_State* L) { self->getOnStateExit() = L; })
        // a function called with (montage path, interrupted) when a montage ends
        .addProperty("onMontageEnded", [] (Animator* self, lua_State*) { return &self->getOnMontageEnded(); }, [] (Animator* self, lua_State* L) { self->getOnMontageEnded() = L; })
        // a function called with (delta position, delta rotation) in world space: root motion is then not applied
        .addProperty("onAnimatorMove", [] (Animator* self, lua_State*) { return &self->getOnAnimatorMove(); }, [] (Animator* self, lua_State* L) { self->getOnAnimatorMove() = L; })
        .addFunction("getAnimatorComponent", &Animator::getComponent<AnimatorComponent>)
        .endClass();

    // The instances one shake call started (MilkShake's ShakeInstance): one per shaker it reached.
    // Gone instances drop out; with none left it is invalid and its calls do nothing
    luabridge::getGlobalNamespace(L)
        .beginClass<ShakeInstanceHandle>("ShakeInstance")
        // Fades out over `fade` seconds (default: the preset's fade_out; 0: now)
        .addFunction("stop",
            luabridge::overload<>(&ShakeInstanceHandle::stop),
            luabridge::overload<float>(&ShakeInstanceHandle::stop))
        // The noise slows to a stop over `fade` seconds (default 0: at once)
        .addFunction("pause",
            luabridge::overload<>(&ShakeInstanceHandle::pause),
            luabridge::overload<float>(&ShakeInstanceHandle::pause))
        .addFunction("resume",
            luabridge::overload<>(&ShakeInstanceHandle::resume),
            luabridge::overload<float>(&ShakeInstanceHandle::resume))
        .addFunction("isPaused", &ShakeInstanceHandle::isPaused)
        // Nothing of it plays any more (finished, or its shakers are gone)
        .addFunction("isFinished", &ShakeInstanceHandle::isFinished)
        .addFunction("isValid", &ShakeInstanceHandle::isValid)
        // Multiplies the strength (on every shaker it reached)
        .addProperty("strengthScale", &ShakeInstanceHandle::getStrengthScale, &ShakeInstanceHandle::setStrengthScale)
        // Multiplies the noise speed
        .addProperty("roughnessScale", &ShakeInstanceHandle::getRoughnessScale, &ShakeInstanceHandle::setRoughnessScale)
        // "fading_in", "sustained", "fading_out", "paused" or "stopped"
        .addProperty("state", &ShakeInstanceHandle::getState)
        // The live instances (one per shaker)
        .addProperty("count", &ShakeInstanceHandle::getCount)
        .addFunction("__tostring", &ShakeInstanceHandle::toString)
        .endClass();

    // Shakes every global Camera Shaker (MilkShake's Shaker.ShakeAll): enabled, active, Global on,
    // in every running scene. Presets: CameraShake.getPresetNames(), a .shake path or a table
    luabridge::getGlobalNamespace(L)
        .beginClass<CameraShake>("CameraShake")
        .addStaticFunction("shake", &luaCameraShakeShake)
        .addStaticFunction("shakeAt", &luaCameraShakeShakeAt)
        // Adds trauma (0..1, clamped) to every global shaker: shake = trauma^power, decaying linearly
        .addStaticFunction("addTrauma", &CameraShake::addTrauma)
        // A pixel kick of amplitudePx art pixels decaying over seconds on every global shaker
        // (pixelfx's hit shake; whole pixels with the shaker's Pixel Snap)
        .addStaticFunction("kick", &CameraShake::kick)
        .addStaticFunction("stopAll",
            luabridge::overload<>(&CameraShake::stopAll),
            luabridge::overload<float>(&CameraShake::stopAll))
        // The built-in preset names
        .addStaticFunction("getPresetNames", &CameraShake::getPresetNames)
        .endClass();

    // Shakes its GameObject (MilkShake's Shaker): a camera through a view offset (its Transform is
    // never written), any other GameObject additively through its Transform
    luabridge::getGlobalNamespace(L)
        .deriveClass<CameraShaker, EntityHandle>("CameraShaker")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addFunction("shake", &luaCameraShakerShake)
        .addFunction("shakeAt", &luaCameraShakerShakeAt)
        // Adds trauma (0..1, clamped): shake = trauma^power, decaying traumaDecay per second
        .addFunction("addTrauma", &CameraShaker::addTrauma)
        .addFunction("stopAll",
            luabridge::overload<>(&CameraShaker::stopAll),
            luabridge::overload<float>(&CameraShaker::stopAll))
        .addFunction("getInstanceCount", &CameraShaker::getInstanceCount)
        // 0..1
        .addProperty("trauma", &CameraShaker::getTrauma, &CameraShaker::setTrauma)
        .addProperty("enabled", &CameraShaker::isEnabled, &CameraShaker::setEnabled)
        // Receives the CameraShake.* calls
        .addProperty("global", &CameraShaker::isGlobal, &CameraShaker::setGlobal)
        .addProperty("unscaledTime", &CameraShaker::isUnscaledTime, &CameraShaker::setUnscaledTime)
        .addProperty("mode", &CameraShaker::getMode, &CameraShaker::setMode)
        .addProperty("positionScale", &CameraShaker::getPositionScale, &CameraShaker::setPositionScale)
        .addProperty("rotationScale", &CameraShaker::getRotationScale, &CameraShaker::setRotationScale)
        // A built-in name or a .shake path played on each enable ("" = none)
        .addProperty("startPreset", &CameraShaker::getStartPreset, &CameraShaker::setStartPreset)
        .addProperty("traumaDecay", &CameraShaker::getTraumaDecay, &CameraShaker::setTraumaDecay)
        .addProperty("traumaPower", &CameraShaker::getTraumaPower, &CameraShaker::setTraumaPower)
        .addProperty("traumaMaxOffset", &CameraShaker::getTraumaMaxOffset, &CameraShaker::setTraumaMaxOffset)
        // degrees
        .addProperty("traumaMaxAngle", &CameraShaker::getTraumaMaxAngle, &CameraShaker::setTraumaMaxAngle)
        .addProperty("traumaFrequency", &CameraShaker::getTraumaFrequency, &CameraShaker::setTraumaFrequency)
        // Rounds the applied offset to whole art pixels and drops the roll (2D)
        .addProperty("pixelSnap", &CameraShaker::isPixelSnap, &CameraShaker::setPixelSnap)
        // Hz: the offset changes only on ticks of 1 / tickRate s (0: every frame)
        .addProperty("tickRate", &CameraShaker::getTickRate, &CameraShaker::setTickRate)
        // The position offset applied this frame
        .addProperty("offsetPosition", &CameraShaker::getOffsetPosition)
        // The rotation offset applied this frame (Euler degrees)
        .addProperty("offsetRotation", &CameraShaker::getOffsetRotation)
        .endClass();

    // Keeps its GameObject at an offset from a target with Unity's SmoothDamp, aiming at it; owns
    // the Transform while enabled
    luabridge::getGlobalNamespace(L)
        .deriveClass<CameraFollow, EntityHandle>("CameraFollow")
        .addConstructor <void (*) (Scene*, Entity)> ()
        // Places it on the next update without damping
        .addFunction("snap", &CameraFollow::snap)
        // The GameObject followed (this scene's, or a persistent DontDestroyOnLoad one), or nil
        .addProperty("target",
            +[](const CameraFollow* self, lua_State* L) -> luabridge::LuaRef {
                Scene* scene = self->getTargetScene();
                const Entity target = self->getTarget();
                if (!scene || target == NULL_ENTITY || !scene->isEntityCreated(target)){
                    return luabridge::LuaRef(L);
                }
                return luabridge::LuaRef(L, GameObject(scene, target));
            },
            +[](CameraFollow* self, lua_State* L){
                // the assigned value is on the top of the stack
                const int index = lua_gettop(L);
                if (lua_isnil(L, index)){
                    self->setTarget(NULL_ENTITY);
                    return;
                }
                Scene* scene = nullptr;
                Entity entity = NULL_ENTITY;
                if (!gameobjectlua::luaObjectArg(L, index, scene, entity)){
                    Log::warn("CameraFollow.target: a GameObject (of this scene or the persistent one), or nil");
                    return;
                }
                self->setTarget(scene, entity);
            })
        .addProperty("offset", &CameraFollow::getOffset, &CameraFollow::setOffset)
        .addProperty("offsetSpace", &CameraFollow::getOffsetSpace, &CameraFollow::setOffsetSpace)
        // SmoothDamp smooth time per world axis, seconds (0 = rigid)
        .addProperty("damping", &CameraFollow::getDamping, &CameraFollow::setDamping)
        // Units per second (0 = unlimited)
        .addProperty("maxSpeed", &CameraFollow::getMaxSpeed, &CameraFollow::setMaxSpeed)
        .addProperty("lookAt", &CameraFollow::isLookAt, &CameraFollow::setLookAt)
        .addProperty("lookAtOffset", &CameraFollow::getLookAtOffset, &CameraFollow::setLookAtOffset)
        // Seconds to cover 99% of a turn (0 = rigid)
        .addProperty("rotationDamping", &CameraFollow::getRotationDamping, &CameraFollow::setRotationDamping)
        // Width and height (world x / y) where target moves don't move an orthographic camera
        .addProperty("deadZone", &CameraFollow::getDeadZone, &CameraFollow::setDeadZone)
        .addProperty("useBounds", &CameraFollow::isUseBounds, &CameraFollow::setUseBounds)
        .addProperty("boundsMin", &CameraFollow::getBoundsMin, &CameraFollow::setBoundsMin)
        .addProperty("boundsMax", &CameraFollow::getBoundsMax, &CameraFollow::setBoundsMax)
        .addProperty("unscaledTime", &CameraFollow::isUnscaledTime, &CameraFollow::setUnscaledTime)
        .addProperty("enabled", &CameraFollow::isEnabled, &CameraFollow::setEnabled)
        // Obstacle Avoidance (3D): a sphere cast pulls the camera in front of what blocks the view
        // on with no layer to hit is an error (as set_properties): nothing could block the camera
        .addProperty("avoidObstacles", &CameraFollow::isAvoidObstacles,
            +[](CameraFollow* self, lua_State* L){
                const bool avoid = lua_toboolean(L, lua_gettop(L)) != 0;
                if (avoid && self->getObstacleLayers() == 0)
                    luaL_error(L, "CameraFollow.avoidObstacles: obstacleLayers is 0 (Nothing): set the layers walls are on first "
                                  "(LayerMask.getMask(\"Default\"))");
                self->setAvoidObstacles(avoid);
            })
        .addProperty("obstacleRadius", &CameraFollow::getObstacleRadius, &CameraFollow::setObstacleRadius)
        // A layer mask (LayerMask.getMask); 0 while avoidObstacles is on is an error
        .addProperty("obstacleLayers", &CameraFollow::getObstacleLayers,
            +[](CameraFollow* self, lua_State* L){
                const int index = lua_gettop(L);
                if (!lua_isinteger(L, index))
                    luaL_error(L, "CameraFollow.obstacleLayers: a layer mask (an integer, LayerMask.getMask)");
                const uint32_t layers = (uint32_t)lua_tointeger(L, index);
                if (layers == 0 && self->isAvoidObstacles())
                    luaL_error(L, "CameraFollow.obstacleLayers: 0 (Nothing) leaves Avoid Obstacles nothing to hit: set the layers walls "
                                  "are on, or turn avoidObstacles off first");
                self->setObstacleLayers(layers);
            })
        // Never closer to the target than this; below the offset's length (else an error)
        .addProperty("obstacleMinDistance", &CameraFollow::getObstacleMinDistance,
            +[](CameraFollow* self, lua_State* L){
                // the assigned value is on the top of the stack
                const int index = lua_gettop(L);
                if (lua_type(L, index) != LUA_TNUMBER)
                    luaL_error(L, "CameraFollow.obstacleMinDistance: a number (world units)");
                const float distance = (float)lua_tonumber(L, index);
                // the message leaves its std::string before the raise: luaL_error longjmps over
                // this frame (Lua is built as C), and a live string's buffer would be lost
                char problem[256] = {};
                {
                    const std::string text = self->obstacleMinDistanceProblem(distance);
                    std::snprintf(problem, sizeof(problem), "%s", text.c_str());
                }
                if (problem[0] != '\0')
                    luaL_error(L, "CameraFollow.obstacleMinDistance: %s", problem);
                self->setObstacleMinDistance(distance);
            })
        // Seconds to go back out (99%) once clear
        .addProperty("obstacleRecoverTime", &CameraFollow::getObstacleRecoverTime, &CameraFollow::setObstacleRecoverTime)
        .addProperty("isObstructed", &CameraFollow::isObstructed)
        // The GameObject blocking the view this frame, nil when clear
        .addProperty("obstructedBy",
            +[](const CameraFollow* self, lua_State* L) -> luabridge::LuaRef {
                const Entity by = self->getObstructedBy();
                Scene* scene = self->getScene();
                if (by == NULL_ENTITY || !scene || !scene->isEntityCreated(by))
                    return luabridge::LuaRef(L);
                return luabridge::LuaRef(L, GameObject(scene, by));
            })
        .addProperty("currentDistance", &CameraFollow::getCurrentDistance)
        .addProperty("desiredDistance", &CameraFollow::getDesiredDistance)
        .endClass();

    // Unity's VideoPlayer enums (docs/mcp/guide/video.md)
    luabridge::getGlobalNamespace(L)
        .beginNamespace("VideoPlayerSource")
        .addVariable("CLIP", VideoPlayerSource::CLIP)
        .addVariable("URL", VideoPlayerSource::URL)
        .endNamespace()
        .beginNamespace("VideoTimeUpdateMode")
        .addVariable("GAME_TIME", VideoTimeUpdateMode::GAME_TIME)
        .addVariable("UNSCALED_GAME_TIME", VideoTimeUpdateMode::UNSCALED_GAME_TIME)
        .endNamespace()
        .beginNamespace("VideoRenderMode")
        .addVariable("CAMERA_FAR_PLANE", VideoRenderMode::CAMERA_FAR_PLANE)
        .addVariable("CAMERA_NEAR_PLANE", VideoRenderMode::CAMERA_NEAR_PLANE)
        .addVariable("RENDER_TEXTURE", VideoRenderMode::RENDER_TEXTURE)
        .addVariable("MATERIAL_OVERRIDE", VideoRenderMode::MATERIAL_OVERRIDE)
        .addVariable("API_ONLY", VideoRenderMode::API_ONLY)
        .endNamespace()
        .beginNamespace("VideoAspectRatio")
        .addVariable("NO_SCALING", VideoAspectRatio::NO_SCALING)
        .addVariable("FIT_VERTICALLY", VideoAspectRatio::FIT_VERTICALLY)
        .addVariable("FIT_HORIZONTALLY", VideoAspectRatio::FIT_HORIZONTALLY)
        .addVariable("FIT_INSIDE", VideoAspectRatio::FIT_INSIDE)
        .addVariable("FIT_OUTSIDE", VideoAspectRatio::FIT_OUTSIDE)
        .addVariable("STRETCH", VideoAspectRatio::STRETCH)
        .endNamespace()
        .beginNamespace("VideoAudioOutputMode")
        .addVariable("NONE", VideoAudioOutputMode::NONE)
        .addVariable("AUDIO_SOURCE", VideoAudioOutputMode::AUDIO_SOURCE)
        .addVariable("DIRECT", VideoAudioOutputMode::DIRECT)
        .endNamespace();

    // Unity's VideoPlayer: plays a clip or a URL into its render texture, a material, a camera
    // plane or nowhere (API only); its sound directly or through an AudioSource
    luabridge::getGlobalNamespace(L)
        .deriveClass<VideoPlayer, EntityHandle>("VideoPlayer")
        .addConstructor(sceneconstructors::ofScene<VideoPlayer>(), sceneconstructors::ofEntity<VideoPlayer>())
        .addProperty("enabled", &VideoPlayer::isEnabled, &VideoPlayer::setEnabled)
        .addProperty("source", &VideoPlayer::getSource, &VideoPlayer::setSource)
        .addProperty("clip", &VideoPlayer::getClip, &VideoPlayer::setClip)
        .addProperty("url", &VideoPlayer::getUrl, &VideoPlayer::setUrl)
        .addProperty("playOnAwake", &VideoPlayer::isPlayOnAwake, &VideoPlayer::setPlayOnAwake)
        .addProperty("waitForFirstFrame", &VideoPlayer::isWaitForFirstFrame, &VideoPlayer::setWaitForFirstFrame)
        .addProperty("isLooping", &VideoPlayer::isLooping, &VideoPlayer::setLooping)
        .addProperty("skipOnDrop", &VideoPlayer::isSkipOnDrop, &VideoPlayer::setSkipOnDrop)
        .addProperty("playbackSpeed", &VideoPlayer::getPlaybackSpeed, &VideoPlayer::setPlaybackSpeed)
        .addProperty("timeUpdateMode", &VideoPlayer::getTimeUpdateMode, &VideoPlayer::setTimeUpdateMode)
        .addProperty("renderMode", &VideoPlayer::getRenderMode, &VideoPlayer::setRenderMode)
        // a GameObject with a Camera, nil: the main camera
        .addProperty("targetCamera",
            [](const VideoPlayer* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->getTargetCamera()); },
            [](VideoPlayer* self, luabridge::LuaRef value) { self->setTargetCamera(gameobjectlua::entityOf(value, "VideoPlayer.targetCamera")); })
        .addProperty("targetCameraAlpha", &VideoPlayer::getTargetCameraAlpha, &VideoPlayer::setTargetCameraAlpha)
        .addProperty("aspectRatio", &VideoPlayer::getAspectRatio, &VideoPlayer::setAspectRatio)
        // a GameObject with a Mesh, Sprite or Image, nil: this one
        .addProperty("targetMaterialRenderer",
            [](const VideoPlayer* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->getTargetMaterialRenderer()); },
            [](VideoPlayer* self, luabridge::LuaRef value) { self->setTargetMaterialRenderer(gameobjectlua::entityOf(value, "VideoPlayer.targetMaterialRenderer")); })
        // "baseColorTexture" (default), "emissiveTexture", ... or a shader @texture uniform
        .addProperty("targetMaterialProperty", &VideoPlayer::getTargetMaterialProperty, &VideoPlayer::setTargetMaterialProperty)
        // -1: every submesh
        .addProperty("targetSubmesh", &VideoPlayer::getTargetSubmesh, &VideoPlayer::setTargetSubmesh)
        .addProperty("renderTextureWidth", &VideoPlayer::getRenderTextureWidth, &VideoPlayer::setRenderTextureWidth)
        .addProperty("renderTextureHeight", &VideoPlayer::getRenderTextureHeight, &VideoPlayer::setRenderTextureHeight)
        .addProperty("audioOutputMode", &VideoPlayer::getAudioOutputMode, &VideoPlayer::setAudioOutputMode)
        .addProperty("directVolume", &VideoPlayer::getDirectVolume, &VideoPlayer::setDirectVolume)
        .addProperty("directMute", &VideoPlayer::isDirectMute, &VideoPlayer::setDirectMute)
        // a GameObject with an AudioSource, nil: this one
        .addProperty("targetAudioSource",
            [](const VideoPlayer* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->getTargetAudioSource()); },
            [](VideoPlayer* self, luabridge::LuaRef value) { self->setTargetAudioSource(gameobjectlua::entityOf(value, "VideoPlayer.targetAudioSource")); })
        .addProperty("time", &VideoPlayer::getTime, &VideoPlayer::setTime)
        .addProperty("canSetTime", &VideoPlayer::canSetTime)
        .addProperty("frame", &VideoPlayer::getFrame, &VideoPlayer::setFrame)
        .addProperty("frameCount", &VideoPlayer::getFrameCount)
        .addProperty("frameRate", &VideoPlayer::getFrameRate)
        // seconds
        .addProperty("length", &VideoPlayer::getLength)
        .addProperty("width", &VideoPlayer::getWidth)
        .addProperty("height", &VideoPlayer::getHeight)
        .addProperty("isPrepared", &VideoPlayer::isPrepared)
        .addProperty("isPlaying", &VideoPlayer::isPlaying)
        .addProperty("isPaused", &VideoPlayer::isPaused)
        // 0..1: the download of a URL, then the opening
        .addProperty("prepareProgress", &VideoPlayer::getPrepareProgress)
        .addProperty("texture", &VideoPlayer::getTexture)
        .addProperty("backend", &VideoPlayer::getBackend)
        .addProperty("videoCodec", &VideoPlayer::getVideoCodec)
        .addProperty("audioCodec", &VideoPlayer::getAudioCodec)
        // the last error ("" when none)
        .addProperty("error", &VideoPlayer::getError)
        .addFunction("prepare", &VideoPlayer::prepare)
        .addFunction("play", &VideoPlayer::play)
        .addFunction("pause", &VideoPlayer::pause)
        .addFunction("stop", &VideoPlayer::stop)
        // paused: the next frame
        .addFunction("stepForward", &VideoPlayer::stepForward)
        .addFunction("getFramebuffer", &VideoPlayer::getFramebuffer)
        .addStaticFunction("canPlay", &VideoPlayer::canPlay)
        // deletes the media cache's files (of one URL, or all); the number removed
        .addStaticFunction("clearCache",
            luabridge::overload<>(+[]() -> int { return VideoPlayer::clearCache(); }),
            luabridge::overload<const std::string&>(+[](const std::string& url) -> int { return VideoPlayer::clearCache(url); }))
        // function(player) when it can play
        .addProperty("onPrepareCompleted", [] (VideoPlayer* self, lua_State*) { return &self->getOnPrepareCompleted(); }, [] (VideoPlayer* self, lua_State* L) { self->getOnPrepareCompleted() = L; })
        // function(player) when the first frame of a play shows
        .addProperty("onStarted", [] (VideoPlayer* self, lua_State*) { return &self->getOnStarted(); }, [] (VideoPlayer* self, lua_State* L) { self->getOnStarted() = L; })
        // function(player) at each loop and at the end of a play that does not loop
        .addProperty("onLoopPointReached", [] (VideoPlayer* self, lua_State*) { return &self->getOnLoopPointReached(); }, [] (VideoPlayer* self, lua_State* L) { self->getOnLoopPointReached() = L; })
        // function(player, message)
        .addProperty("onErrorReceived", [] (VideoPlayer* self, lua_State*) { return &self->getOnErrorReceived(); }, [] (VideoPlayer* self, lua_State* L) { self->getOnErrorReceived() = L; })
        // function(player) when a seek's frame shows
        .addProperty("onSeekCompleted", [] (VideoPlayer* self, lua_State*) { return &self->getOnSeekCompleted(); }, [] (VideoPlayer* self, lua_State* L) { self->getOnSeekCompleted() = L; })
        // function(player, frameIndex) each frame shown (a call per frame: set it only when needed)
        .addProperty("onFrameReady", [] (VideoPlayer* self, lua_State*) { return &self->getOnFrameReady(); }, [] (VideoPlayer* self, lua_State* L) { self->getOnFrameReady() = L; })
        .addFunction("getVideoPlayerComponent", (VideoPlayerComponent&(VideoPlayer::*)() const)&VideoPlayer::getComponent)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<AudioSource, EntityHandle>("AudioSource")
        .addProperty("enabled", &AudioSource::isEnabled, &AudioSource::setEnabled)
        // Entity before bool: a number must bind the entity overload, not is3D
        .addConstructor(sceneconstructors::ofScene<AudioSource>(), sceneconstructors::ofEntity<AudioSource>(), sceneconstructors::ofSceneWith<AudioSource, bool>())
        .addFunction("loadSound", &AudioSource::loadSound)
        .addFunction("destroySound", &AudioSource::destroySound)
        // read-only: Unloaded, Loading (from loadSound until ready), Loaded or Failed
        .addProperty("loadState", &AudioSource::getLoadState)
        .addFunction("getGameObject", &AudioSource::getGameObject)
        .addFunction("play", &AudioSource::play)
        .addFunction("pause", &AudioSource::pause)
        .addFunction("stop", &AudioSource::stop)
        .addFunction("seek", &AudioSource::seek)
        .addFunction("getLength", &AudioSource::getLength)
        .addFunction("getPlayingTime", &AudioSource::getPlayingTime)
        .addFunction("getPlaybackTime", &AudioSource::getPlaybackTime)
        .addFunction("playScheduled", &AudioSource::playScheduled)
        // read-only: the loaded clip's channels as it plays (1 under Force To Mono), 0 with no clip
        .addProperty("channels", &AudioSource::getChannels)
        .addFunction("isPlaying", &AudioSource::isPlaying)
        .addFunction("isPaused", &AudioSource::isPaused)
        .addFunction("isStopped", &AudioSource::isStopped)
        .addProperty("sound3D", &AudioSource::isSound3D, &AudioSource::setSound3D)
        // 0 = 2D .. 1 = 3D (Unity's spatialBlend); a source without a Transform is 2D
        .addProperty("spatialBlend", &AudioSource::getSpatialBlend, &AudioSource::setSpatialBlend)
        .addProperty("clockedSound", &AudioSource::isClockedSound, &AudioSource::setClockedSound)
        .addProperty("volume", &AudioSource::getVolume, &AudioSource::setVolume)
        .addProperty("speed", &AudioSource::getSpeed, &AudioSource::setSpeed)
        .addProperty("pan", &AudioSource::getPan, &AudioSource::setPan)
        .addProperty("looping", &AudioSource::isLooping, &AudioSource::setLooping)
        .addProperty("loopingPoint", &AudioSource::getLoopingPoint, &AudioSource::setLoopingPoint)
        .addProperty("protectVoice", &AudioSource::isProtectVoice, &AudioSource::setProtectVoice)
        .addFunction("setInaudibleBehavior", &AudioSource::setInaudibleBehavior)
        .addFunction("setMinMaxDistance", &AudioSource::setMinMaxDistance)
        .addProperty("minDistance", &AudioSource::getMinDistance, &AudioSource::setMinDistance)
        .addProperty("maxDistance", &AudioSource::getMaxDistance, &AudioSource::setMaxDistance)
        .addProperty("attenuationModel", &AudioSource::getAttenuationModel, &AudioSource::setAttenuationModel)
        .addProperty("attenuationRolloffFactor", &AudioSource::getAttenuationRolloffFactor, &AudioSource::setAttenuationRolloffFactor)
        .addProperty("dopplerFactor", &AudioSource::getDopplerFactor, &AudioSource::setDopplerFactor)
        .addProperty("outputGroup", &AudioSource::getOutputGroup, &AudioSource::setOutputGroup)
        .addProperty("loadType", &AudioSource::getLoadType, &AudioSource::setLoadType)
        .addFunction("getResolvedLoadType", &AudioSource::getResolvedLoadType)
        .addProperty("priority", &AudioSource::getPriority, &AudioSource::setPriority)
        .addProperty("maxVoices", &AudioSource::getMaxVoices, &AudioSource::setMaxVoices)
        .addProperty("ignoreListenerPause", &AudioSource::isIgnoreListenerPause, &AudioSource::setIgnoreListenerPause)
        .addProperty("pitch", &AudioSource::getPitch, &AudioSource::setPitch)
#if JASPERENGINE_SOUND_LAYER
        .addProperty("event", &AudioSource::getEvent, &AudioSource::setEvent)
        .addProperty("playOn", &AudioSource::getPlayOn, &AudioSource::setPlayOn)
        .addProperty("minImpactSpeed", &AudioSource::getMinImpactSpeed, &AudioSource::setMinImpactSpeed)
        .addProperty("fullVolumeImpactSpeed", &AudioSource::getFullVolumeImpactSpeed, &AudioSource::setFullVolumeImpactSpeed)
        .addProperty("pitchRandomSemitones", &AudioSource::getPitchRandomSemitones, &AudioSource::setPitchRandomSemitones)
        .addProperty("volumeRandomDb", &AudioSource::getVolumeRandomDb, &AudioSource::setVolumeRandomDb)
#endif
        .addFunction("playOneShot", &luaAudioPlayOneShot)
        .addFunction("fadeIn", &luaAudioFadeIn)
        .addFunction("fadeOut", &luaAudioFadeOut)
        .addFunction("fadeTo", &luaAudioFadeTo)
        .addFunction("isFading", &AudioSource::isFading)
        .addFunction("getVoiceCount", &AudioSource::getVoiceCount)
        .addStaticFunction("playClipAtPoint", &luaAudioPlayClipAtPoint)
        .addStaticFunction("getAll", &AudioSourceSlots::getAll)
        .addStaticFunction("add", &AudioSourceSlots::add)
        .addStaticFunction("remove", &AudioSourceSlots::remove)
        .addFunction("getAudioSourceComponent", &AudioSource::getComponent<AudioSourceComponent>)
        // S97 WP-B: its own effects
        .addFunction("addEffect", &luaAudioAddEffect)
        .addFunction("getEffect", &luaAudioGetEffect)
        .addFunction("removeEffect", &luaAudioRemoveEffect)
        .addFunction("getEffectCount", &AudioSource::getEffectCount)
        .endClass();

    // an effect of an Audio Source's own list (S97 REQ-41), as AudioMixerEffect is a group's
    luabridge::getGlobalNamespace(L)
        .beginClass<AudioSourceEffect>("AudioSourceEffect")
        .addProperty("type", &AudioSourceEffect::getType)
        .addProperty("index", &AudioSourceEffect::getIndex)
        .addProperty("bypass", &AudioSourceEffect::getBypass, &AudioSourceEffect::setBypass)
        .addProperty("wet", &AudioSourceEffect::getWet, &AudioSourceEffect::setWet)
        .addFunction("isValid", &AudioSourceEffect::isValid)
        .addFunction("hasParameter", &AudioSourceEffect::hasParameter)
        .addFunction("setParameter", &luaSourceEffectSetParameter)
        .addFunction("getParameter", &luaSourceEffectGetParameter)
        .endClass();

    // CharacterController(2D).move's result, Unity's CollisionFlags
    luabridge::getGlobalNamespace(L)
        .beginNamespace("CollisionFlags")
        .addVariable("NONE", CharacterCollisionFlags::CharacterCollision_None)
        .addVariable("SIDES", CharacterCollisionFlags::CharacterCollision_Sides)
        .addVariable("ABOVE", CharacterCollisionFlags::CharacterCollision_Above)
        .addVariable("BELOW", CharacterCollisionFlags::CharacterCollision_Below)
        .endNamespace();
#endif //DISABLE_LUA_BINDINGS
}
