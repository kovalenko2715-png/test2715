// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "component/AudioSourceComponent.h"

#if JASPERENGINE_SOUND_LAYER

#include "Ambience.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "audio/AudioMixer.h"
#include "audio/SoundEventLibrary.h"
#include "component/AmbienceZoneComponent.h"
#include "component/Transform.h"
#include "manager/SceneManager.h"
#include "object/sound/Audio.h"
#include "object/sound/SoundHandle.h"
#include "subsystem/AudioSystem.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>

using namespace jasperengine;

namespace {

    // how often a zone that needs line of sight casts its ray while it holds the listener (R9)
    constexpr double AMBIENCE_SIGHT_PERIOD = 0.25;
    // a wanted looping or scattered event that did not start, or whose voices ended (stolen, a
    // clip that does not load), is tried again this long after (game time)
    constexpr double AMBIENCE_RETRY_PERIOD = 1.0;
    constexpr size_t AMBIENCE_STATUS_EVENTS = 16;
    constexpr size_t AMBIENCE_STATUS_CANDIDATES = 8;

    // one event the ambience plays
    struct AmbiencePlay {
        const SoundEventAsset* event = nullptr;
        std::string key;
        std::string path;
        SoundHandle handle;
        bool scatter = false;
        bool fadingOut = false;
        // game time left of its fade in
        double fadeInLeft = 0.0;
    };

    // a wanted event that is not playing: its next try
    struct AmbienceRetry {
        const SoundEventAsset* event = nullptr;
        double wait = 0.0;
    };

    // a zone's last line-of-sight answer, while it holds the listener
    struct AmbienceSight {
        Scene* scene = nullptr;
        Entity entity = NULL_ENTITY;
        bool clear = true;
        double wait = 0.0;
        bool held = false;
    };

    // a zone that holds the listener this frame
    struct AmbienceHolder {
        Scene* scene = nullptr;
        Entity entity = NULL_ENTITY;
        const AmbienceZoneComponent* zone = nullptr;
        float distance = 0.0f;
        // 0 the main scene, 1 the persistent one (a total order: no sort buffer)
        int sceneOrder = 0;
    };

    // what plays: nothing, a zone, or the override (its serial moves with each setOverride)
    struct AmbienceChoice {
        int kind = 0;
        Scene* scene = nullptr;
        Entity entity = NULL_ENTITY;
        uint64_t serial = 0;

        bool operator==(const AmbienceChoice& o) const { return kind == o.kind && scene == o.scene && entity == o.entity && serial == o.serial; }
        bool operator!=(const AmbienceChoice& o) const { return !(*this == o); }
    };

    struct AmbienceState {
        // the main scene its plays belong to
        Scene* scene = nullptr;
        bool running = false;
        Scene* zoneScene = nullptr;
        Entity zone = NULL_ENTITY;
        AmbienceChoice chosen;
        float fade = 0.0f;
        std::vector<AmbiencePlay> playing;
        // once-only events (neither looping nor scattered) played since the choice changed: not again
        std::vector<const SoundEventAsset*> playedOnce;
        std::vector<AmbienceRetry> retries;
        // the choice's events, looked up when its list or the library changes
        std::vector<AssetRef> resolvedRefs;
        std::vector<std::string> resolvedNames;
        std::vector<const SoundEventAsset*> events;
        std::vector<std::string> missing;
        uint64_t resolvedGeneration = 0;
        bool resolvedValid = false;
        std::vector<Ambience::Candidate> candidates;
        std::vector<AmbienceSight> sights;
        std::vector<AmbienceHolder> holders;
        std::vector<Entity> ignore;
        // the override (Audio.setAmbience)
        bool overrideOn = false;
        uint64_t overrideSerial = 0;
        std::vector<std::string> overrideEvents;
        std::string overrideSnapshot;
        float overrideFade = 1.0f;
        // a fade asked for by clearOverride for the next change (< 0: none)
        float handBackFade = -1.0f;
        // AudioSystem.stopAll silenced it: nothing starts until the choice changes or a script sets it
        bool suspended = false;
        // the snapshot the ambience moved the mixer to, and the one before its first move
        std::string snapshotSet;
        std::string snapshotBefore;
        bool snapshotOwned = false;
        std::set<std::string> warned;
    };

    AmbienceState& ambienceState() {
        static auto* state = new AmbienceState();
        return *state;
    }

    const std::string& ambienceNoSnapshot() {
        static const std::string none;
        return none;
    }

    size_t ambienceZoneCount(Scene* scene) {
        return scene && scene->isComponentRegistered<AmbienceZoneComponent>() ? scene->getComponentArray<AmbienceZoneComponent>()->size() : 0;
    }

    float ambienceFinite(float value, float fallback) {
        return std::isfinite(value) ? value : fallback;
    }

    // R8: the listener in the zone's shape; flat (a 2D scene) in its XY plane only
    bool ambienceHolds(const Transform& transform, const AmbienceZoneComponent& zone, const Vector3& listener, bool flat, float& distance) {
        Vector3 offset = listener - transform.worldPosition;
        if (flat) offset.z = 0.0f;
        distance = offset.length();
        const Vector3 scale(std::fabs(transform.worldScale.x), std::fabs(transform.worldScale.y), std::fabs(transform.worldScale.z));
        if (zone.shape == AmbienceZoneShape::SPHERE) {
            const float largest = flat ? std::max(scale.x, scale.y) : std::max(scale.x, std::max(scale.y, scale.z));
            return distance <= std::max(0.0f, ambienceFinite(zone.radius, 0.0f)) * largest;
        }
        const Vector3 local = transform.worldRotation.inverse() * offset;
        const Vector3 half(std::fabs(ambienceFinite(zone.size.x, 0.0f)) * scale.x * 0.5f, std::fabs(ambienceFinite(zone.size.y, 0.0f)) * scale.y * 0.5f,
                           std::fabs(ambienceFinite(zone.size.z, 0.0f)) * scale.z * 0.5f);
        return std::fabs(local.x) <= half.x && std::fabs(local.y) <= half.y && (flat || std::fabs(local.z) <= half.z);
    }

    // a GameObject and its parents, which a ray from or to it does not hit
    void ambienceIgnoreChain(Scene* scene, Entity entity, std::vector<Entity>& ignore) {
        for (Entity at = entity; at != NULL_ENTITY && ignore.size() < 128;) {
            ignore.push_back(at);
            const Transform* transform = scene->findComponent<Transform>(at);
            at = transform ? transform->parent : NULL_ENTITY;
        }
    }

    // R9: the zone's line of sight, cast in the listener's world when the zone first holds the
    // listener and every AMBIENCE_SIGHT_PERIOD after (staggered by entity)
    bool ambienceInSight(AmbienceState& state, const AmbienceHolder& holder, const AudioSystem::ListenerStatus& listener,
                         const Transform& transform, double dt) {
        auto found = std::find_if(state.sights.begin(), state.sights.end(),
                                  [&](const AmbienceSight& sight) { return sight.scene == holder.scene && sight.entity == holder.entity; });
        bool first = false;
        if (found == state.sights.end()) {
            state.sights.push_back(AmbienceSight{holder.scene, holder.entity, true, 0.0, true});
            found = state.sights.end() - 1;
            first = true;
        }
        AmbienceSight& sight = *found;
        sight.held = true;
        if (!first) sight.wait -= std::max(0.0, dt);
        if (first || sight.wait <= 0.0) {
            Scene* world = listener.scene ? listener.scene : holder.scene;
            state.ignore.clear();
            if (world == holder.scene) ambienceIgnoreChain(holder.scene, holder.entity, state.ignore);
            if (listener.scene) ambienceIgnoreChain(listener.scene, listener.entity, state.ignore);
            sight.clear = AudioSystem::isLineOfSightClear(world, listener.position, transform.worldPosition, state.ignore);
            sight.wait = first ? AMBIENCE_SIGHT_PERIOD * (double)(holder.entity % 4) / 4.0 + AMBIENCE_SIGHT_PERIOD : AMBIENCE_SIGHT_PERIOD;
        }
        return sight.clear;
    }

    void ambienceWarnOnce(AmbienceState& state, const std::string& key, const std::string& message) {
        if (state.warned.insert(key).second) Log::warn("Ambience: %s", message.c_str());
    }

    // the snapshot of the choice (R11, R12): moved to over the crossfade; given back when the mixer still shows it
    void ambienceApplySnapshot(AmbienceState& state, const std::string& wanted, float fade) {
        if (wanted == state.snapshotSet) return;
        if (!wanted.empty()) {
            if (!state.snapshotOwned) {
                state.snapshotBefore = AudioMixer::getCurrentSnapshot();
                state.snapshotOwned = true;
            }
            if (!AudioMixer::transitionTo(wanted, fade)) {
                ambienceWarnOnce(state, "snapshot:" + wanted, "mixer snapshot '" + wanted + "' is not in the mixer");
            }
            state.snapshotSet = wanted;
            return;
        }
        if (state.snapshotOwned && !state.snapshotBefore.empty() && AudioMixer::getCurrentSnapshot() == state.snapshotSet) {
            AudioMixer::transitionTo(state.snapshotBefore, fade);
        }
        state.snapshotOwned = false;
        state.snapshotSet.clear();
        state.snapshotBefore.clear();
    }

    // every play stops now (no fade) and is forgotten
    void ambienceStopPlays(AmbienceState& state) {
        for (AmbiencePlay& play : state.playing) play.handle.stop();
        state.playing.clear();
        state.retries.clear();
    }

    bool ambienceLoops(const SoundEventAsset& event) {
        return event.def->loop || event.def->scatter.has_value();
    }

    // the choice's events, looked up again only when its list or the library changed
    void ambienceResolve(AmbienceState& state, const std::vector<AssetRef>* refs, const std::vector<std::string>* names) {
        const uint64_t generation = SoundEventLibrary::getGeneration();
        const bool same = state.resolvedValid && state.resolvedGeneration == generation &&
                          (refs ? state.resolvedRefs == *refs && state.resolvedNames.empty()
                                : state.resolvedRefs.empty() && names && state.resolvedNames == *names);
        if (same) return;
        state.resolvedValid = true;
        state.resolvedGeneration = generation;
        state.resolvedRefs = refs ? *refs : std::vector<AssetRef>();
        state.resolvedNames = names ? *names : std::vector<std::string>();
        state.events.clear();
        state.missing.clear();
        auto add = [&state](const std::string& name) {
            if (name.empty()) return;
            const SoundEventAsset* event = SoundEventLibrary::find(name);
            if (!event) {
                ambienceWarnOnce(state, "event:" + name, "Sound Event '" + name + "' does not resolve: it is skipped");
                if (std::find(state.missing.begin(), state.missing.end(), name) == state.missing.end()) state.missing.push_back(name);
                return;
            }
            // a GUID and a path of one event are one
            if (std::find(state.events.begin(), state.events.end(), event) == state.events.end()) state.events.push_back(event);
        };
        if (refs) {
            for (const AssetRef& ref : *refs) add(ref.guid.isNull() ? ref.path : ref.guid.str());
        }
        if (names) {
            for (const std::string& name : *names) add(name);
        }
        // the library moved: the plays' event pointers are looked up again by their keys
        for (AmbiencePlay& play : state.playing) {
            auto match = std::find_if(state.events.begin(), state.events.end(), [&](const SoundEventAsset* event) { return event->key == play.key; });
            play.event = match != state.events.end() ? *match : nullptr;
        }
        state.retries.clear();
        state.playedOnce.clear();
    }

    void ambienceStart(AmbienceState& state, Scene* mainScene, const SoundEventAsset& event, float fade) {
        PlayOptions options;
        options.scene = mainScene;
        options.volume = fade > 0.0f ? 0.0f : 1.0f;
        AmbiencePlay play;
        play.event = &event;
        play.key = event.key;
        play.path = event.path;
        play.scatter = event.def->scatter.has_value();
        play.handle = AudioSystem::playAmbience(event.key, options);
        if (!ambienceLoops(event)) state.playedOnce.push_back(&event);
        if (!play.handle.isValid()) {
            if (ambienceLoops(event)) state.retries.push_back(AmbienceRetry{&event, AMBIENCE_RETRY_PERIOD});
            return;
        }
        if (fade > 0.0f) {
            play.handle.fadeTo(1.0f, fade);
            play.fadeInLeft = fade;
        }
        state.playing.push_back(std::move(play));
    }

}

void Ambience::update(Scene* mainScene, double dt) {
    AmbienceState& state = ambienceState();
    const double step = std::max(0.0, dt);
    // another main scene: the plays went with the old one
    if (state.scene != mainScene) {
        ambienceStopPlays(state);
        state.scene = mainScene;
        state.playedOnce.clear();
        state.sights.clear();
        state.chosen = AmbienceChoice();
        state.resolvedValid = false;
        state.zone = NULL_ENTITY;
        state.zoneScene = nullptr;
    }
    Scene* persistent = SceneManager::getPersistentScene();
    const bool zones = ambienceZoneCount(mainScene) > 0 || (persistent != mainScene && ambienceZoneCount(persistent) > 0);
    // R13: nothing to choose and nothing playing
    if (!zones && !state.overrideOn && state.playing.empty() && !state.snapshotOwned) {
        state.running = false;
        state.zone = NULL_ENTITY;
        state.zoneScene = nullptr;
        state.candidates.clear();
        state.missing.clear();
        state.sights.clear();
        state.retries.clear();
        state.chosen = AmbienceChoice();
        state.resolvedValid = false;
        return;
    }
    state.running = true;
    if (!mainScene) return;

    // the plays that ended (a once-only event, a steal) go; a wanted looping one is tried again later
    for (size_t i = 0; i < state.playing.size();) {
        AmbiencePlay& play = state.playing[i];
        if (play.handle.isValid()) {
            play.fadeInLeft = std::max(0.0, play.fadeInLeft - step);
            i++;
            continue;
        }
        if (!play.fadingOut && play.event && ambienceLoops(*play.event)) state.retries.push_back(AmbienceRetry{play.event, AMBIENCE_RETRY_PERIOD});
        state.playing.erase(state.playing.begin() + (std::ptrdiff_t)i);
    }
    for (AmbienceRetry& retry : state.retries) retry.wait -= step;

    // ---- R8, R9: the zones that hold the listener, best first
    state.holders.clear();
    const AudioSystem::ListenerStatus listener = AudioSystem::getListenerStatus();
    if (zones && listener.valid) {
        Scene* scenes[2] = {mainScene, persistent != mainScene ? persistent : nullptr};
        for (int order = 0; order < 2; order++) {
            Scene* scene = scenes[order];
            if (!scene || ambienceZoneCount(scene) == 0) continue;
            auto array = scene->getComponentArray<AmbienceZoneComponent>();
            for (size_t i = 0; i < array->size(); i++) {
                const AmbienceZoneComponent& zone = array->getComponentFromIndex(i);
                const Entity entity = array->getEntity(i);
                if (!zone.enabled || !scene->isEntityActiveInHierarchy(entity)) continue;
                const Transform* transform = scene->findComponent<Transform>(entity);
                if (!transform) continue;
                float distance = 0.0f;
                if (ambienceHolds(*transform, zone, listener.position, !listener.perspective, distance)) {
                    state.holders.push_back(AmbienceHolder{scene, entity, &zone, distance, order});
                }
            }
        }
        std::sort(state.holders.begin(), state.holders.end(), [](const AmbienceHolder& a, const AmbienceHolder& b) {
            if (a.zone->priority != b.zone->priority) return a.zone->priority > b.zone->priority;
            if (a.distance != b.distance) return a.distance < b.distance;
            if (a.sceneOrder != b.sceneOrder) return a.sceneOrder < b.sceneOrder;
            return a.entity < b.entity;
        });
    }
    for (AmbienceSight& sight : state.sights) sight.held = false;
    const AmbienceHolder* best = nullptr;
    state.candidates.clear();
    for (const AmbienceHolder& holder : state.holders) {
        Ambience::Reason reason = Ambience::Reason::LowerPriority;
        if (state.overrideOn) {
            // no zone plays: no ray is needed to say so
            reason = Ambience::Reason::Overridden;
        } else if (best) {
            // a zone below the one that plays casts no ray
            reason = holder.zone->priority != best->zone->priority ? Ambience::Reason::LowerPriority
                     : holder.distance != best->distance ? Ambience::Reason::Farther : Ambience::Reason::Tied;
        } else if (holder.zone->requireLineOfSight &&
                   !ambienceInSight(state, holder, listener, *holder.scene->findComponent<Transform>(holder.entity), dt)) {
            reason = Ambience::Reason::NoLineOfSight;
        } else {
            best = &holder;
            continue;
        }
        if (state.candidates.size() < AMBIENCE_STATUS_CANDIDATES) state.candidates.push_back(Ambience::Candidate{holder.scene, holder.entity, reason});
    }
    // a zone that left the listener casts again when it holds it again
    state.sights.erase(std::remove_if(state.sights.begin(), state.sights.end(), [](const AmbienceSight& sight) { return !sight.held; }),
                       state.sights.end());

    // ---- what plays: the override's events, the zone's, or none
    AmbienceChoice chosen;
    const std::string* snapshot = &ambienceNoSnapshot();
    float zoneFade = 0.0f;
    if (state.overrideOn) {
        chosen.kind = 2;
        chosen.serial = state.overrideSerial;
        snapshot = &state.overrideSnapshot;
        zoneFade = state.overrideFade;
        state.zone = NULL_ENTITY;
        state.zoneScene = nullptr;
        ambienceResolve(state, nullptr, &state.overrideEvents);
    } else if (best) {
        chosen.kind = 1;
        chosen.scene = best->scene;
        chosen.entity = best->entity;
        snapshot = &best->zone->snapshot;
        zoneFade = std::max(0.0f, ambienceFinite(best->zone->fadeTime, 0.0f));
        state.zone = best->entity;
        state.zoneScene = best->scene;
        ambienceResolve(state, &best->zone->events, nullptr);
    } else {
        state.zone = NULL_ENTITY;
        state.zoneScene = nullptr;
        state.events.clear();
        state.missing.clear();
        state.resolvedValid = false;
    }
    if (chosen != state.chosen) {
        // R11, R12: into a choice over its own fade; into none over the last one's (or the hand back's)
        if (state.handBackFade >= 0.0f) state.fade = state.handBackFade;
        else if (chosen.kind != 0) state.fade = zoneFade;
        state.handBackFade = -1.0f;
        state.chosen = chosen;
        state.playedOnce.clear();
        state.retries.clear();
        state.suspended = false;
    } else if (chosen.kind == 1) {
        // the zone's Fade Time edited while it plays
        state.fade = zoneFade;
    }
    const float fade = state.fade;
    const std::vector<const SoundEventAsset*>& events = state.events;

    // ---- R11: those both hold keep their voice; the rest fade out; the wanted that do not play start
    for (AmbiencePlay& play : state.playing) {
        const bool kept = !state.suspended && std::find(events.begin(), events.end(), play.event) != events.end() && play.event;
        if (kept && play.fadingOut) {
            play.fadingOut = false;
            play.fadeInLeft = fade;
            if (fade > 0.0f) play.handle.fadeTo(1.0f, fade);
            else play.handle.setVolume(1.0f);
        } else if (!kept && !play.fadingOut) {
            play.fadingOut = true;
            play.fadeInLeft = 0.0;
            if (fade > 0.0f) play.handle.fadeOut(fade);
            else play.handle.stop();
        }
    }
    if (!state.suspended) {
        for (const SoundEventAsset* event : events) {
            const bool playing = std::any_of(state.playing.begin(), state.playing.end(), [&](const AmbiencePlay& play) { return play.event == event; });
            if (playing) continue;
            if (std::find(state.playedOnce.begin(), state.playedOnce.end(), event) != state.playedOnce.end()) continue;
            auto retry = std::find_if(state.retries.begin(), state.retries.end(), [&](const AmbienceRetry& entry) { return entry.event == event; });
            if (retry != state.retries.end()) {
                if (retry->wait > 0.0) continue;
                state.retries.erase(retry);
            }
            ambienceStart(state, mainScene, *event, fade);
        }
    }

    ambienceApplySnapshot(state, state.suspended ? ambienceNoSnapshot() : *snapshot, fade);
}

void Ambience::setOverride(const std::vector<std::string>& events, const std::string& snapshot, float fade) {
    AmbienceState& state = ambienceState();
    const float seconds = std::isfinite(fade) ? std::max(0.0f, fade) : 1.0f;
    // a new override is a new choice: the crossfade runs again
    state.overrideOn = true;
    state.overrideSerial++;
    state.overrideEvents = events;
    state.overrideSnapshot = snapshot;
    state.overrideFade = seconds;
    state.handBackFade = seconds;
    state.resolvedValid = false;
}

void Ambience::clearOverride(float fade) {
    AmbienceState& state = ambienceState();
    if (!state.overrideOn) return;
    state.overrideOn = false;
    state.overrideEvents.clear();
    state.overrideSnapshot.clear();
    state.handBackFade = std::isfinite(fade) && fade >= 0.0f ? fade : -1.0f;
    state.resolvedValid = false;
}

void Ambience::suspend() {
    AmbienceState& state = ambienceState();
    ambienceStopPlays(state);
    state.suspended = true;
}

void Ambience::sceneGone(Scene* scene) {
    AmbienceState& state = ambienceState();
    if (!scene || scene != state.scene) return;
    // its plays end with it; a scene built at the same address starts afresh
    state.playing.clear();
    state.retries.clear();
    state.playedOnce.clear();
    state.sights.clear();
    state.holders.clear();
    state.chosen = AmbienceChoice();
    state.resolvedValid = false;
    state.scene = nullptr;
    state.zone = NULL_ENTITY;
    state.zoneScene = nullptr;
}

Ambience::Status Ambience::status() {
    const AmbienceState& state = ambienceState();
    Status status;
    status.running = state.running;
    // an override holds from the call, before the pass next runs
    status.override = state.overrideOn;
    if (!state.running) return status;
    status.scene = state.zoneScene;
    status.zone = state.zone;
    status.snapshot = state.snapshotSet;
    status.fadeTime = state.fade;
    status.candidates = state.candidates;
    for (const AmbiencePlay& play : state.playing) {
        if (status.events.size() >= AMBIENCE_STATUS_EVENTS) break;
        // stopped this frame (a fade of 0): gone already
        if (!play.handle.isValid()) continue;
        EventStatus event;
        event.event = play.path;
        event.state = play.fadingOut ? EventState::Out : play.fadeInLeft > 0.0 ? EventState::In : EventState::Playing;
        event.volume = play.handle.getVolume();
        event.scatter = play.scatter;
        event.voices = play.handle.getVoiceCount();
        status.fading = status.fading || event.state != EventState::Playing;
        status.events.push_back(std::move(event));
    }
    for (const std::string& name : state.missing) {
        if (status.events.size() >= AMBIENCE_STATUS_EVENTS) break;
        EventStatus event;
        event.event = name;
        event.state = EventState::Missing;
        status.events.push_back(std::move(event));
    }
    return status;
}

void Ambience::reset() {
    AmbienceState& state = ambienceState();
    state = AmbienceState();
}

bool Ambience::worldFrame(Scene* scene, Entity entity, Vector3& position, Quaternion& rotation, Vector3& scale) {
    const Transform* transform = scene && scene->isEntityCreated(entity) ? scene->findComponent<Transform>(entity) : nullptr;
    if (!transform) return false;
    position = transform->worldPosition;
    rotation = transform->worldRotation;
    scale = transform->worldScale;
    return true;
}

const char* Ambience::stateName(EventState state) {
    switch (state) {
        case EventState::In: return "in";
        case EventState::Playing: return "playing";
        case EventState::Out: return "out";
        case EventState::Missing: return "missing";
    }
    return "playing";
}

const char* Ambience::reasonName(Reason reason) {
    switch (reason) {
        case Reason::LowerPriority: return "lower_priority";
        case Reason::Farther: return "farther";
        case Reason::NoLineOfSight: return "no_line_of_sight";
        case Reason::Overridden: return "overridden";
        case Reason::Tied: return "tied";
    }
    return "lower_priority";
}

#endif // JASPERENGINE_SOUND_LAYER
