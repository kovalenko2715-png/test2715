// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef AUDIO_SOURCE_COMPONENT_H
#define AUDIO_SOURCE_COMPONENT_H

#include "asset/AssetRef.h"
#include "Engine.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

// docs/specs/S37-sound-events.md 6.6: Sound Events, triggers, free voices and clip import settings
#ifndef JASPERENGINE_SOUND_LAYER
    #define JASPERENGINE_SOUND_LAYER 1
#endif

namespace SoLoud{
    class AudioSource;
}

namespace jasperengine{

    struct SoundEventDef;
    struct SourceEffectRuntime;

    // What plays a source by itself (AudioSource.playOn, docs/specs/S37-sound-events.md R12)
    enum AudioPlayOn : uint32_t{
        AudioPlayOn_UIClick = 1,
        AudioPlayOn_UIPress = 2,
        AudioPlayOn_UIHover = 4,
        AudioPlayOn_Collision2D = 8,
        AudioPlayOn_Collision3D = 16,
        AudioPlayOn_Sensor2D = 32,
        AudioPlayOn_Sensor3D = 64,
        AudioPlayOn_All = 127
    };

    enum class AudioSourceState{
        Playing,
        Paused,
        Stopped
    };

    // How the clip is held (Unity AudioClip load types, per source here; audio-mixer spec A8).
    // Auto: files of 1 MiB and more stream, smaller ones are decoded on load.
    enum class AudioLoadType{
        Auto,
        DecompressOnLoad,
        CompressedInMemory,
        Streaming
    };

    // Where a clip is (Unity's AudioDataLoadState; docs/specs/S97-audio-gaps.md REQ-12)
    enum class AudioLoadState{
        Unloaded,
        Loading,
        Loaded,
        Failed
    };

    // One effect of a source's own chain (S97 REQ-1): a mixer effect type (AudioEffects, by its
    // file name, "lowpass"), its wet and the parameters it sets (a missing one is the effect's
    // default). An unknown type or parameter is kept as read and does nothing.
    struct AudioSourceEffectDef{
        std::string type;
        bool bypass = false;
        float wet = 1.0f;
        std::map<std::string, float> params;
    };

    // what a running fade does when it reaches its volume
    enum class AudioFadeEnd{
        None,
        Stop,
        Pause
    };

    // A PlayOneShot voice of a source (same output group, volume x scale, pitch, pan, position)
    struct AudioOneShot{
        unsigned int handle = 0;
        std::shared_ptr<SoLoud::AudioSource> sample;   // held while the voice plays (a scene change may drop the pool's)
        float volumeScale = 1.0f;
        uint64_t serial = 0;          // start order: the oldest is stolen first
        float speedScale = 1.0f;      // over the source's speed (a Sound Event's draws, clip variation)
        uint64_t instance = 0;        // the play it belongs to: a layered event's voices share it
        std::shared_ptr<const SoundEventDef> event;   // the event it plays (its 3D settings, group, loop)
    };

    // A one-shot whose clip is still loading (async loading): started when it is, dropped after 0.25 s
    struct AudioPendingOneShot{
        std::string filename;
        float volumeScale = 1.0f;
        double waited = 0;
        bool isEvent = false;         // `filename` names a Sound Event
        // a trigger's (R12): its name and the contact's speed (< 0: none)
        const char* trigger = "";
        float impactGain = 1.0f;
        float impactSpeed = -1.0f;
    };

    // fadeIn / fadeOut / fadeTo (spec A12): the source's volume animated on the main thread
    struct AudioFade{
        bool active = false;
        double from = 0;
        double to = 0;
        double duration = 0;
        double elapsed = 0;
        bool unscaled = false;
        AudioFadeEnd end = AudioFadeEnd::None;
        // fadeIn / fadeOut put the authored volume back when they end or are cut (stop)
        bool restore = false;
        double restoreVolume = 1;
    };

    enum class AudioSourceAttenuation{
        NO_ATTENUATION,
        INVERSE_DISTANCE,
        LINEAR_DISTANCE,
        EXPONENTIAL_DISTANCE
    };

    struct JASPERENGINE_API AudioSourceComponent{
        // component checkbox: its system skips a disabled component
        bool enabled = true;

        std::shared_ptr<SoLoud::AudioSource> sample = nullptr;   // Wav (decoded) or WavStream
        // SoundPool's generation of the sample's file: a hot-reloaded file is taken on the next play
        uint32_t sampleGeneration = 0;
        unsigned int handle = 0; //Soloud handle

        AudioSourceState state = AudioSourceState::Stopped;

        AssetRef filename;
        bool loaded = false;
        bool loadFailed = false;

        bool enableClocked = false;
        // where a 3D source was last frame (its velocity is the move from there); runtime
        Vector3 lastPosition = Vector3(0, 0, 0);
        bool positionTracked = false;
        // the velocity its voices were last given (SoLoud's, units a second)
        Vector3 lastVelocity = Vector3(0, 0, 0);

        bool startTrigger = false;
        bool stopTrigger = false;
        bool pauseTrigger = false;

        FunctionSubscribe<void()> onStart;
        FunctionSubscribe<void()> onPause;
        FunctionSubscribe<void()> onStop;
        // once per loadSound (and the scene's preload of its clip), in the audio update after the
        // clip is ready (true) or failed (false); never inside loadSound (S97 REQ-13)
        FunctionSubscribe<void(bool)> onLoad;

        // every event, for the clears at Stop and on tag removal (tools/check_event_clears.py)
        template<typename F> void forEachEvent(F&& f) { f(onStart); f(onPause); f(onStop); f(onLoad); }

        double volume = 1;
        float speed = 1;
        float pan = 0; // -1 is left, 0 is middle and 1 is right
        bool looping = false;
        double loopingPoint = 0;
        bool protectVoice = false;
        bool inaudibleBehaviorMustTick = false;
        bool inaudibleBehaviorKill = false;

        // for 3D sound
        float minDistance = 1.0;
        float maxDistance = 1000.0;
        AudioSourceAttenuation attenuationModel = AudioSourceAttenuation::NO_ATTENUATION;
        float attenuationRolloffFactor = 1.0; // means that end of max distance sound will be zero
        float dopplerFactor = 1.0;

        // Mixer group (audio-mixer spec A3): its id, and its name for readability and as the
        // fallback when the id is not in the mixer; both empty = Master
        std::string outputGroup;
        std::string outputGroupName;
        AudioLoadType loadType = AudioLoadType::Auto;
        // 0 = most important .. 256 = least (Unity): the least important voice is stolen first
        int priority = 128;
        // main + one-shot voices of this source; past it the oldest one-shot is stolen
        int maxVoices = 8;
        // keeps playing while AudioListener.pause is set (a pause menu's clicks)
        bool ignoreListenerPause = false;

        // Set: the source plays this Sound Event; its filename is ignored, with no fallback
        AssetRef event;
        // AudioPlayOn flags: plays a one-shot of its clip or event
        uint32_t playOn = 0;
        // contact triggers below it play nothing
        float minImpactSpeed = 0.0f;
        // the impact speed at full volume, a slower one scaled by speed / this; 0 = no scaling
        float fullVolumeImpactSpeed = 0.0f;
        // clip mode: each start +- this many semitones, and -this .. 0 dB (never louder)
        float pitchRandomSemitones = 0.0f;
        float volumeRandomDb = 0.0f;

        // ---- S97 (docs/specs/S97-audio-gaps.md)
        // the source's own effects, in order, before its output group (REQ-1); up to maxEffects
        static constexpr int maxEffects = 4;
        std::vector<AudioSourceEffectDef> effects;
        // 0 = 2D (pan, no attenuation), 1 = 3D (REQ-18); a source without a Transform is 2D
        float spatialBlend = 1.0f;
        // a further Audio Source of its parent GameObject: 1, 2, ...; 0 = not a slot (REQ-24)
        int slot = 0;

        // ---- occlusion (docs/specs/S104-audio-listener-occlusion-reverb.md R4, R5): a ray from the
        // listener blocked by a collider lowers the volume to occlusionVolume (linear) and its first
        // Low Pass effect's cutoff to occlusionCutoff (Hz)
        bool occlusion = false;
        float occlusionVolume = 0.5f;
        float occlusionCutoff = 800.0f;

        // setted by system
        double length = 0;
        double playingTime = 0;

        bool needUpdate = true;

        // ---- runtime (AudioSystem; not serialized)
        std::string sampleKey;                 // the SoundPool entry of `sample` ("<file>#<type>")
        AudioLoadType loadedType = AudioLoadType::Auto;   // what `sample` was loaded as (resolved)
        std::vector<AudioOneShot> oneShots;
        std::vector<AudioPendingOneShot> pendingOneShots;
        AudioFade fade;
        bool voicePaused = false;              // the pause last applied to the voices
        bool listenerPaused = false;           // paused by AudioListener.pause
        std::string resolvedGroup;             // the group id the voices play through ("" = Master)
        bool groupWarned = false;              // the one-time "group not in the mixer" warning
        double lastVolumeApplied = -1;         // the volume last written to the voices

        // the main voice's scales and, in event mode, what it plays: `handle` is its first voice,
        // mainLayers the other voices of the instance (a layered event)
        float mainVolumeScale = 1.0f;
        float mainSpeedScale = 1.0f;
        uint64_t mainInstance = 0;
        std::shared_ptr<SoLoud::AudioSource> mainEventSample;
        std::shared_ptr<const SoundEventDef> mainEvent;
        std::string mainEventName;             // the reference the main voices were started from
        std::vector<AudioOneShot> mainLayers;
        std::string preloadedEvent;            // the event whose clips were asked to load
        uint64_t startCount = 0;               // clip mode's starts: each one's generator index (R11)
        uint32_t boundPlayOn = 0;              // the UI triggers it is subscribed to
        // the next start comes from a timeline (S40 R6, R19): placed this many output frames into the
        // frame, cause "animation", its speed scaled; a resume ignores them
        bool timelineStart = false;
        uint32_t timelineDelayFrames = 0;
        float timelineSpeedScale = 1.0f;
        // the next stop fades its voices out over 10 ms (reason cue_exit)
        bool timelineStopFade = false;
        // AudioSource.playScheduled: the DSP time (AudioSystem::getDspTime) the next start's first
        // sample is mixed at; < 0: none. The main voice's start delay in stream seconds (its position
        // runs through the delay too), which AudioSource.getPlaybackTime takes off.
        double scheduledDspTime = -1.0;
        double mainDelayStream = 0.0;
        // an audio action without a Transform plays at its animation's target (3D settings only)
        Entity timelineTarget = NULL_ENTITY;
        // Spatial Blend between 0 and 1 (S97 REQ-18): its 2D voices' gain and pan this frame
        bool blended = false;
        float blendGain = 1.0f;
        float blendPan = 0.0f;
        // the blend was 1 when its voices last took 3D or 2D: crossing it switches the playing voices
        bool voicesFullBlend = true;
        // S97 REQ-12/13: a load asked by loadSound or the scene's preload, not over yet
        // (loadState Loading), and onLoad(loadEventOk) due in the next audio update
        bool loadRequested = false;
        bool loadEventPending = false;
        bool loadEventOk = false;
        // the effects' filters, wrappers and timed changes while voices play through them (S97,
        // audio/SourceEffects.h); null for a source without effects
        std::shared_ptr<SourceEffectRuntime> effectRuntime;
        // occlusion now: 0 open .. 1 blocked (smoothed toward the last ray's answer), the seconds to
        // the next ray, and what it makes of the voices: a volume factor and its Low Pass's cutoff cap
        float occlusionAmount = 0.0f;
        float occlusionTarget = 0.0f;
        double occlusionWait = -1.0;
        float occlusionGain = 1.0f;
        float occlusionLowpass = 22000.0f;
    };

}

#endif //AUDIO_SOURCE_COMPONENT_H
