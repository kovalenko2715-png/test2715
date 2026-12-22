// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Lua Audio table, SoundHandle and AudioPlayOn (docs/specs/S37-sound-events.md R13), and
// Microphone (docs/specs/microphone-capture.md R15)

#include "LuaBinding.h"

#include "lua.hpp"

#include "LuaBridge.h"
#include "LuaBridgeAddon.h"

#include "Log.h"
#include "Scene.h"
#include "audio/Ambience.h"
#include "audio/AudioCapture.h"
#include "audio/Microphone.h"
#include "component/AudioSourceComponent.h"
#include "object/GameObject.h"
#include "object/sound/Audio.h"
#include "subsystem/AudioSystem.h"

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace jasperengine;

// a condition of its own: the Lua API description reads the module from this line alone (S34 R5)
#if JASPERENGINE_SOUND_LAYER
#ifndef DISABLE_LUA_BINDINGS
namespace {

    bool audioOptNumber(lua_State* L, int index, const char* field, float& out) {
        lua_getfield(L, index, field);
        const bool has = lua_isnumber(L, -1) != 0;
        if (has) out = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        return has;
    }

    // a field that is there but not a number becomes NaN: Audio.play refuses it with a warning
    void audioOptValue(lua_State* L, int index, const char* field, std::optional<float>& out) {
        lua_getfield(L, index, field);
        if (lua_isnumber(L, -1)) out = (float)lua_tonumber(L, -1);
        else if (!lua_isnil(L, -1)) out = std::nanf("");
        lua_pop(L, 1);
    }

    bool audioOptBool(lua_State* L, int index, const char* field) {
        if (!lua_istable(L, index)) return false;
        lua_getfield(L, index, field);
        const bool value = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return value;
    }

    // Audio.play(eventOrClip [, opts]) -> SoundHandle
    int luaAudioTablePlay(lua_State* L) {
        const std::string name = luaL_checkstring(L, 1);
        PlayOptions options;
        if (lua_istable(L, 2)) {
            lua_getfield(L, 2, "target");
            if (!lua_isnil(L, -1)) {
                auto target = luabridge::get<GameObject*>(L, -1);
                if (!target || !target.value()) return luaL_error(L, "Audio.play: opts.target must be a GameObject");
                options.following(*target.value());
            }
            lua_pop(L, 1);
            lua_getfield(L, 2, "position");
            if (!lua_isnil(L, -1)) {
                auto position = luabridge::get<Vector3>(L, -1);
                if (!position) return luaL_error(L, "Audio.play: opts.position must be a Vector3");
                options.position = position.value();
            }
            lua_pop(L, 1);
            lua_getfield(L, 2, "scene");
            if (!lua_isnil(L, -1)) {
                auto scene = luabridge::get<Scene*>(L, -1);
                if (!scene || !scene.value()) return luaL_error(L, "Audio.play: opts.scene must be a Scene");
                options.scene = scene.value();
            }
            lua_pop(L, 1);
            audioOptNumber(L, 2, "volume", options.volume);
            audioOptNumber(L, 2, "pitch", options.pitch);
            audioOptNumber(L, 2, "delay", options.delay);
            lua_getfield(L, 2, "group");
            if (lua_isstring(L, -1)) options.group = lua_tostring(L, -1);
            lua_pop(L, 1);
            options.unscaled = audioOptBool(L, 2, "unscaled");
            options.loop = audioOptBool(L, 2, "loop");
            audioOptValue(L, 2, "minDistance", options.minDistance);
            audioOptValue(L, 2, "maxDistance", options.maxDistance);
            audioOptValue(L, 2, "rolloff", options.rolloff);
            std::optional<float> attenuation;
            audioOptValue(L, 2, "attenuation", attenuation);
            // an AudioSourceAttenuation value; anything else (-1) is refused by Audio.play
            if (attenuation) {
                const float model = *attenuation;
                const bool known = model >= 0.0f && model <= (float)AudioSourceAttenuation::EXPONENTIAL_DISTANCE && model == std::floor(model);
                options.attenuation = (AudioSourceAttenuation)(known ? (int)model : -1);
            }
            std::optional<float> blend;
            audioOptValue(L, 2, "spatialBlend", blend);
            if (blend) options.spatialBlend = *blend;
        }
        if (!luabridge::push(L, AudioSystem::playFree(name, options, "lua"))) lua_pushnil(L);
        return 1;
    }

    // Audio.stopAll([group]) -> integer
    int luaAudioTableStopAll(lua_State* L) {
        const std::string group = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
        lua_pushinteger(L, AudioSystem::stopFreeAndOneShots(group));
        return 1;
    }

    // a field that is there but not a number is refused as Audio's checks refuse a bad number
    void audioOptTime(lua_State* L, int index, const char* field, float& out) {
        lua_getfield(L, index, field);
        if (lua_isnumber(L, -1)) out = (float)lua_tonumber(L, -1);
        else if (!lua_isnil(L, -1)) out = -1.0f;
        lua_pop(L, 1);
    }

    std::string audioOptString(lua_State* L, int index, const char* field, const std::string& fallback) {
        if (!lua_istable(L, index)) return fallback;
        lua_getfield(L, index, field);
        const std::string value = lua_isstring(L, -1) ? lua_tostring(L, -1) : fallback;
        lua_pop(L, 1);
        return value;
    }

    // Audio.playMusic(eventOrClip [, opts]) -> boolean
    int luaAudioPlayMusic(lua_State* L) {
        const std::string name = luaL_checkstring(L, 1);
        MusicOptions options;
        if (lua_istable(L, 2)) {
            audioOptTime(L, 2, "crossfade", options.crossfade);
            options.sync = audioOptString(L, 2, "sync", options.sync);
            options.snapshot = audioOptString(L, 2, "snapshot", "");
            audioOptTime(L, 2, "snapshotSeconds", options.snapshotSeconds);
            options.group = audioOptString(L, 2, "group", "");
            audioOptTime(L, 2, "volume", options.volume);
            options.ignoreListenerPause = audioOptBool(L, 2, "ignoreListenerPause");
        }
        lua_pushboolean(L, Audio::playMusic(name, options));
        return 1;
    }

    // Audio.stopMusic([fade [, opts]])
    int luaAudioStopMusic(lua_State* L) {
        float fade = 0.0f;
        if (lua_isnumber(L, 1)) fade = (float)lua_tonumber(L, 1);
        else if (!lua_isnoneornil(L, 1)) fade = -1.0f;
        Audio::stopMusic(fade, audioOptString(L, 2, "sync", "now"));
        return 0;
    }

    // Audio.playStinger(eventOrClip [, sync]) -> SoundHandle
    int luaAudioPlayStinger(lua_State* L) {
        const std::string name = luaL_checkstring(L, 1);
        const std::string sync = lua_isstring(L, 2) ? lua_tostring(L, 2) : "beat";
        if (!luabridge::push(L, Audio::playStinger(name, sync))) lua_pushnil(L);
        return 1;
    }

    // a MusicPosition as Lua reads it: {section, bar, beat, beatFraction, bpm, beatsPerBar} | nil
    int luaPushMusicPosition(lua_State* L, const std::optional<MusicPosition>& position) {
        if (!position) {
            lua_pushnil(L);
            return 1;
        }
        lua_createtable(L, 0, 6);
        lua_pushinteger(L, position->section);
        lua_setfield(L, -2, "section");
        lua_pushinteger(L, position->bar);
        lua_setfield(L, -2, "bar");
        lua_pushinteger(L, position->beat);
        lua_setfield(L, -2, "beat");
        lua_pushnumber(L, position->beatFraction);
        lua_setfield(L, -2, "beatFraction");
        lua_pushnumber(L, position->bpm);
        lua_setfield(L, -2, "bpm");
        lua_pushinteger(L, position->beatsPerBar);
        lua_setfield(L, -2, "beatsPerBar");
        return 1;
    }

    // Audio.getMusicPosition() -> MusicPosition | nil
    int luaAudioGetMusicPosition(lua_State* L) {
        return luaPushMusicPosition(L, Audio::getMusicPosition());
    }

    // Audio.getMusicSmoothPosition() -> MusicPosition | nil
    int luaAudioGetMusicSmoothPosition(lua_State* L) {
        return luaPushMusicPosition(L, Audio::getMusicSmoothPosition());
    }

    // Audio.setAmbience(events [, opts]): a script's ambience over the zones; nil hands back to them
    // (docs/specs/ambience-zones.md R14)
    int luaAudioSetAmbience(lua_State* L) {
        float fade = -1.0f;
        const bool timed = lua_istable(L, 2) && audioOptNumber(L, 2, "fade", fade);
        if (timed && !(std::isfinite(fade) && fade >= 0.0f)) {
            Log::warn("Audio.setAmbience: fade is a time in seconds from 0; nothing changes");
            return 0;
        }
        if (lua_isnoneornil(L, 1)) {
            Ambience::clearOverride(timed ? fade : -1.0f);
            return 0;
        }
        std::vector<std::string> events;
        if (lua_type(L, 1) == LUA_TSTRING) {
            events.push_back(lua_tostring(L, 1));
        } else if (lua_istable(L, 1)) {
            const int count = (int)lua_rawlen(L, 1);
            for (int i = 1; i <= count; i++) {
                lua_rawgeti(L, 1, i);
                if (lua_type(L, -1) == LUA_TSTRING) events.push_back(lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            return luaL_error(L, "Audio.setAmbience: expected a Sound Event's path or GUID, a list of them, or nil");
        }
        Ambience::setOverride(events, audioOptString(L, 2, "snapshot", ""), timed ? fade : 1.0f);
        return 0;
    }

    // Audio.getAmbience() -> {zone, events, fading, override, snapshot}
    int luaAudioGetAmbience(lua_State* L) {
        const Ambience::Status status = Ambience::status();
        lua_createtable(L, 0, 5);
        if (status.scene && status.zone != NULL_ENTITY && status.scene->isEntityCreated(status.zone)) {
            if (luabridge::push(L, GameObject(status.scene, status.zone))) lua_setfield(L, -2, "zone");
        }
        lua_newtable(L);
        int index = 1;
        for (const Ambience::EventStatus& event : status.events) {
            if (event.state != Ambience::EventState::In && event.state != Ambience::EventState::Playing) continue;
            lua_pushstring(L, event.event.c_str());
            lua_rawseti(L, -2, index++);
        }
        lua_setfield(L, -2, "events");
        lua_pushboolean(L, status.fading);
        lua_setfield(L, -2, "fading");
        lua_pushboolean(L, status.override);
        lua_setfield(L, -2, "override");
        lua_pushstring(L, status.snapshot.c_str());
        lua_setfield(L, -2, "snapshot");
        return 1;
    }

    SoundHandle* luaHandleSelf(lua_State* L) {
        SoundHandle* self = luabridge::detail::Userdata::get<SoundHandle>(L, 1, false);
        if (!self) luaL_error(L, "SoundHandle: call with ':' on a SoundHandle");
        return self;
    }

    // handle:fadeOut(seconds [, opts])
    int luaHandleFadeOut(lua_State* L) {
        SoundHandle* self = luaHandleSelf(L);
        self->fadeOut((float)luaL_checknumber(L, 2), audioOptBool(L, 3, "pause"), audioOptBool(L, 3, "unscaled"));
        return 0;
    }

    // handle:fadeTo(volume, seconds [, opts])
    int luaHandleFadeTo(lua_State* L) {
        SoundHandle* self = luaHandleSelf(L);
        self->fadeTo((float)luaL_checknumber(L, 2), (float)luaL_checknumber(L, 3), audioOptBool(L, 4, "unscaled"));
        return 0;
    }

}
#endif
#endif

#ifndef DISABLE_LUA_BINDINGS
namespace {

    // the onStopped function the Microphone holds (through its callback): gone with it
    std::weak_ptr<luabridge::LuaRef> microphoneOnStopped;

    // Microphone.requestPermission(function(granted, permission) ... end)
    int luaMicrophoneRequestPermission(lua_State* L) {
        Microphone::PermissionCallback answer;
        if (!lua_isnoneornil(L, 1)) {
            luaL_checktype(L, 1, LUA_TFUNCTION);
            auto callback = std::make_shared<luabridge::LuaRef>(luabridge::LuaRef::fromStack(L, 1));
            answer = [callback](bool granted, MicrophonePermission permission) {
                auto called = (*callback)(granted, std::string(Microphone::permissionName(permission)));
                if (!called) Log::error("Microphone.requestPermission callback: %s", called.errorMessage().c_str());
            };
        }
        Microphone::requestPermission(std::move(answer));
        return 0;
    }

    // Microphone.start([{device, seconds, loop, sampleRate}]) -> true | false, reason
    int luaMicrophoneStart(lua_State* L) {
        Microphone::StartOptions options;
        if (!lua_isnoneornil(L, 1)) {
            luaL_checktype(L, 1, LUA_TTABLE);
            lua_getfield(L, 1, "device");
            if (lua_isstring(L, -1)) options.device = lua_tostring(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, 1, "seconds");
            if (lua_isnumber(L, -1)) options.seconds = lua_tonumber(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, 1, "loop");
            if (!lua_isnil(L, -1)) options.loop = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            lua_getfield(L, 1, "sampleRate");
            if (lua_isnumber(L, -1)) options.sampleRate = (int)lua_tointeger(L, -1);
            lua_pop(L, 1);
        }
        std::string error;
        if (Microphone::start(options, error)) {
            lua_pushboolean(L, 1);
            return 1;
        }
        lua_pushboolean(L, 0);
        lua_pushstring(L, error.c_str());
        return 2;
    }

    // Microphone.createClip(name [, fromSeconds [, lengthSeconds]]) -> "microphone:<name>" | nil, reason
    int luaMicrophoneCreateClip(lua_State* L) {
        const std::string name = luaL_checkstring(L, 1);
        const double from = luaL_optnumber(L, 2, -1.0);
        const double length = luaL_optnumber(L, 3, -1.0);
        std::string error;
        const std::string clip = Microphone::createClip(name, from, length, error);
        if (!clip.empty()) {
            lua_pushstring(L, clip.c_str());
            return 1;
        }
        lua_pushnil(L);
        lua_pushstring(L, error.c_str());
        return 2;
    }

    luabridge::LuaRef luaMicrophoneDevices(lua_State* L) {
        luabridge::LuaRef table = luabridge::newTable(L);
        int index = 1;
        for (const std::string& name : Microphone::getDevices()) table[index++] = name;
        return table;
    }

    luabridge::LuaRef luaMicrophoneGetOnStopped(lua_State* L) {
        std::shared_ptr<luabridge::LuaRef> callback = microphoneOnStopped.lock();
        if (callback && Microphone::hasOnStopped()) return *callback;
        return luabridge::LuaRef(L);
    }

    // Microphone.onStopped = function(reason) ... end (nil removes it)
    void luaMicrophoneSetOnStopped(lua_State* L) {
        const int index = lua_gettop(L);
        if (lua_isnil(L, index)) {
            Microphone::setOnStopped(nullptr);
            return;
        }
        if (!lua_isfunction(L, index)) {
            Log::error("Microphone.onStopped must be a function or nil, got %s", luaL_typename(L, index));
            return;
        }
        auto callback = std::make_shared<luabridge::LuaRef>(luabridge::LuaRef::fromStack(L, index));
        microphoneOnStopped = callback;
        Microphone::setOnStopped([callback](Microphone::StopReason reason) {
            auto called = (*callback)(std::string(Microphone::stopReasonName(reason)));
            if (!called) Log::error("Microphone.onStopped: %s", called.errorMessage().c_str());
        });
    }

}
#endif

void LuaBinding::registerAudioClasses(lua_State* L) {
    (void)L;
#if JASPERENGINE_SOUND_LAYER
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        .beginNamespace("AudioPlayOn")
        .addVariable("UIClick", AudioPlayOn::AudioPlayOn_UIClick)
        .addVariable("UIPress", AudioPlayOn::AudioPlayOn_UIPress)
        .addVariable("UIHover", AudioPlayOn::AudioPlayOn_UIHover)
        .addVariable("Collision2D", AudioPlayOn::AudioPlayOn_Collision2D)
        .addVariable("Collision3D", AudioPlayOn::AudioPlayOn_Collision3D)
        .addVariable("Sensor2D", AudioPlayOn::AudioPlayOn_Sensor2D)
        .addVariable("Sensor3D", AudioPlayOn::AudioPlayOn_Sensor3D)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginClass<SoundHandle>("SoundHandle")
        .addConstructor<void (*)()>()
        .addFunction("isValid", &SoundHandle::isValid)
        .addFunction("isPlaying", &SoundHandle::isPlaying)
        .addFunction("stop", &SoundHandle::stop)
        .addFunction("pause", &SoundHandle::pause)
        .addFunction("resume", &SoundHandle::resume)
        .addFunction("fadeOut", &luaHandleFadeOut)
        .addFunction("fadeTo", &luaHandleFadeTo)
        .addProperty("volume", &SoundHandle::getVolume, &SoundHandle::setVolume)
        .addProperty("pitch", &SoundHandle::getPitch, &SoundHandle::setPitch)
        .addProperty("pan", &SoundHandle::getPan, &SoundHandle::setPan)
        .addProperty("position", &SoundHandle::getPosition, &SoundHandle::setPosition)
        .addProperty("time", &SoundHandle::getTime)
        .addProperty("voiceCount", &SoundHandle::getVoiceCount)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<Audio>("Audio")
        .addStaticFunction("play", &luaAudioTablePlay)
        .addStaticFunction("stopAll", &luaAudioTableStopAll)
        .addStaticFunction("mark", +[](const std::string& label) { AudioCapture::mark(label, true); })
        .addStaticFunction("isCapturing", +[]() { return AudioCapture::isActive(); })
        .addStaticFunction("playMusic", &luaAudioPlayMusic)
        .addStaticFunction("stopMusic", &luaAudioStopMusic)
        .addStaticFunction("advanceMusic", &Audio::advanceMusic)
        .addStaticFunction("playStinger", &luaAudioPlayStinger)
        .addStaticFunction("setMusicVolume", +[](float volume, std::optional<float> seconds) { Audio::setMusicVolume(volume, seconds.value_or(0.0f)); })
        .addStaticFunction("setMusicPitch", +[](float pitch, std::optional<float> seconds) { Audio::setMusicPitch(pitch, seconds.value_or(0.0f)); })
        .addStaticFunction("getMusicVolume", &Audio::getMusicVolume)
        .addStaticFunction("getMusicPitch", &Audio::getMusicPitch)
        .addStaticFunction("getMusic", &Audio::getMusic)
        .addStaticFunction("getMusicTime", &Audio::getMusicTime)
        .addStaticFunction("getMusicPosition", &luaAudioGetMusicPosition)
        .addStaticFunction("getMusicSmoothTime", &Audio::getMusicSmoothTime)
        .addStaticFunction("getMusicSmoothPosition", &luaAudioGetMusicSmoothPosition)
        .addStaticFunction("setAmbience", &luaAudioSetAmbience)
        .addStaticFunction("getAmbience", &luaAudioGetAmbience)
        .addStaticProperty("onMusicBeat", [] () { return &Audio::onMusicBeat; }, [] (lua_State* L) { Audio::onMusicBeat = L; })
        .addStaticProperty("onMusicSection", [] () { return &Audio::onMusicSection; }, [] (lua_State* L) { Audio::onMusicSection = L; })
        .endClass();
#else
    (void)L;
#endif
#elif !defined(DISABLE_LUA_BINDINGS)
    // without the sound layer: a script that marks its moments behaves the same (Audio.play is the layer's)
    lua_newtable(L);
    lua_pushcfunction(L, [](lua_State* state) -> int {
        AudioCapture::mark(luaL_checkstring(state, 1), true);
        return 0;
    });
    lua_setfield(L, -2, "mark");
    lua_pushcfunction(L, [](lua_State* state) -> int {
        lua_pushboolean(state, AudioCapture::isActive());
        return 1;
    });
    lua_setfield(L, -2, "isCapturing");
    lua_setglobal(L, "Audio");
#else
    (void)L;
#endif

#ifndef DISABLE_LUA_BINDINGS
    // Unity's Microphone with a permission of its own. Off unless Project Settings > Player > Microphone
    // Usage Description is set: then permission is not_declared and start fails. One recording at a
    // time, mono; createClip gives a clip AudioSource.loadSound plays (its pitch changes speed and pitch).
    luabridge::getGlobalNamespace(L)
        .beginClass<Microphone>("Microphone")
        // "granted", "denied", "undetermined" (requestPermission asks), "not_declared" or "unavailable"
        .addStaticProperty("permission", +[]() { return std::string(Microphone::permissionName(Microphone::getPermission())); })
        // Shows the OS prompt when undetermined; the function(granted, permission) runs on a later frame
        .addStaticFunction("requestPermission", &luaMicrophoneRequestPermission)
        // The microphones' names, the default first; empty until the permission is granted
        .addStaticProperty("devices", &luaMicrophoneDevices)
        // Records {device = "", seconds = 10, loop = false, sampleRate = 0 (the output's)}; true, or false and the reason
        .addStaticFunction("start", &luaMicrophoneStart)
        // Ends the recording; what it recorded stays for createClip
        .addStaticFunction("stop", &Microphone::stop)
        .addStaticProperty("isRecording", &Microphone::isRecording)
        // Frames recorded since start (in a loop, those recorded over too)
        .addStaticProperty("position", +[]() { return (double)Microphone::getPosition(); })
        // Seconds recorded since start
        .addStaticProperty("seconds", &Microphone::getSeconds)
        .addStaticProperty("sampleRate", &Microphone::getSampleRate)
        // The input's RMS over the last few milliseconds, 0..1: a threshold tells speech from silence
        .addStaticProperty("level", &Microphone::getLevel)
        // The largest magnitude over the last few milliseconds, 0..1
        .addStaticProperty("peak", &Microphone::getPeak)
        // The longest recording, in seconds (60)
        .addStaticProperty("maxSeconds", +[]() { return Microphone::MAX_SECONDS; })
        // Why the last recording ended: "none", "stopped", "paused", "device_lost", "full" or "play_stopped"
        .addStaticProperty("stopReason", +[]() { return std::string(Microphone::stopReasonName(Microphone::getStopReason())); })
        // A function(reason) called on the frame after a recording ended by itself or by a pause (not after stop)
        .addStaticProperty("onStopped", &luaMicrophoneGetOnStopped, &luaMicrophoneSetOnStopped)
        // Copies the last recording (from fromSeconds, lengthSeconds long; default all of it) into a clip; its
        // name for AudioSource:loadSound ("microphone:<name>"), or nil and the reason
        .addStaticFunction("createClip", &luaMicrophoneCreateClip)
        // Frees a clip createClip made; a source playing it keeps it until it lets go
        .addStaticFunction("releaseClip", +[](const std::string& name) { return Microphone::releaseClip(name); })
        .endClass();
#endif
}
