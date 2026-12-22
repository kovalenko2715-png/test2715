// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AudioSource.h"
#include "component/Transform.h"
#include "subsystem/AudioSystem.h"
#include "asset/AssetMap.h"
#include "audio/AudioMixer.h"
#include "pool/SoundPool.h"
#include "Scene.h"

#include "soloud.h"

#include "Log.h"

#include <algorithm>
#include <cmath>


using namespace jasperengine;

AudioSource::AudioSource(Scene* scene): AudioSource(scene, false){
}

// a GameObject either way, so it can be parented and made persistent; 2D is Spatial Blend 0, not a
// missing Transform (S97 REQ-19, D8)
AudioSource::AudioSource(Scene* scene, bool is3D): EntityHandle(scene){
    AudioSourceComponent audio;
    audio.spatialBlend = is3D ? 1.0f : 0.0f;
    addComponent<AudioSourceComponent>(audio);
    addComponent<Transform>();
}

AudioSource::AudioSource(Scene* scene, Entity entity): EntityHandle(scene, entity){
}


AudioSource::~AudioSource(){

}

AudioSource::AudioSource(const AudioSource& rhs) = default;
AudioSource& AudioSource::operator=(const AudioSource& rhs) = default;
AudioSource::AudioSource(AudioSource&& rhs) noexcept = default;
AudioSource& AudioSource::operator=(AudioSource&& rhs) noexcept = default;

GameObject AudioSource::getGameObject() const{
    // an older AudioSource(scene) made a bare entity: it becomes a GameObject that still plays 2D
    if (!scene->findComponent<Transform>(entity)){
        scene->addComponent<Transform>(entity, Transform());
        AudioSourceComponent& audio = getComponent<AudioSourceComponent>();
        audio.spatialBlend = 0.0f;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }

    return GameObject(scene, entity);
}

int AudioSource::loadSound(const std::string& filename){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    // the loaded sample would keep playing the old file; the old clip stays cached, unused
    // (S97 REQ-9), so switching back decodes nothing
    if (!audio.filename.empty() && audio.filename != filename) {
        scene->getSystem<AudioSystem>()->destroySound(audio);
    }

    audio.filename = filename;
    SoundPool::retry(filename);
    // each call gets its onLoad, a clip already loaded or failed before included
    audio.loadFailed = false;
    audio.loadRequested = true;

    if (Engine::isViewLoaded())
        return scene->getSystem<AudioSystem>()->loadSound(audio);
    else
        return false;
}

void AudioSource::destroySound(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    // the way to free a clip's memory now: dropped when nothing else holds it
    const std::string key = audio.sampleKey;
    scene->getSystem<AudioSystem>()->destroySound(audio);
    if (!key.empty()) SoundPool::remove(key);
}

AudioLoadState AudioSource::getLoadState() const{
    return AudioSystem::getLoadState(getComponent<AudioSourceComponent>());
}

void AudioSource::play(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    audio.startTrigger = true;
    audio.pauseTrigger = false;
    audio.stopTrigger = false;
    audio.scheduledDspTime = -1.0;
}

void AudioSource::playScheduled(double dspTime){
    if (!std::isfinite(dspTime)) {
        Log::warn("AudioSource.playScheduled: the DSP time is not a number; nothing plays");
        return;
    }
    play();
    getComponent<AudioSourceComponent>().scheduledDspTime = std::max(0.0, dspTime);
}

void AudioSource::pause(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    audio.startTrigger = false;
    audio.pauseTrigger = true;
    audio.stopTrigger = false;
}

void AudioSource::stop(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    audio.startTrigger = false;
    audio.pauseTrigger = false;
    audio.stopTrigger = true;
    audio.scheduledDspTime = -1.0;
}

void AudioSource::seek(double time){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    // the position is the sought one from now: no start delay left in it
    if (scene->getSystem<AudioSystem>()->seekSound(audio, time)) audio.mainDelayStream = 0.0;
}

double AudioSource::getLength(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.length;
}

int AudioSource::getChannels() const{
    const AudioSourceComponent& audio = getComponent<AudioSourceComponent>();
    return audio.sample ? (int)audio.sample->mChannels : 0;
}

double AudioSource::getPlayingTime(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.playingTime;
}

double AudioSource::getPlaybackTime(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();
    if (audio.handle == 0 || !AudioSystem::isInited()) return 0.0;
    SoLoud::Soloud& soloud = AudioSystem::getSoloud();
    if (!soloud.isValidVoiceHandle(audio.handle)) return audio.playingTime;
    // the mixed position now, less its start delay and what the output still holds of it
    const double speed = (double)soloud.getRelativePlaySpeed(audio.handle);
    double heard = soloud.getStreamPosition(audio.handle) - audio.mainDelayStream - AudioSystem::getOutputLatency() * speed;
    // just past a loop's wrap the speaker still plays the end of the loop
    const double loopPoint = soloud.getLoopPoint(audio.handle);
    if (heard < loopPoint && soloud.getLoopCount(audio.handle) > 0 && audio.length > loopPoint) heard += audio.length - loopPoint;
    return std::max(0.0, heard);
}

bool AudioSource::isPlaying(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    // a play() not started yet counts (Unity: true right after Play())
    if (audio.startTrigger && !audio.stopTrigger) {
        return true;
    }
    if (audio.stopTrigger) {
        return false;
    }
    // the voices: a looping sound plays on past its length, whatever its pitch (spec A15)
    if (audio.state == AudioSourceState::Playing && audio.handle != 0 && AudioSystem::isInited() &&
        AudioSystem::getSoloud().isValidVoiceHandle(audio.handle)) {
        return true;
    }
    return scene->getSystem<AudioSystem>()->getPlayingVoiceCount(audio) > 0 && audio.state != AudioSourceState::Paused;
}

bool AudioSource::isPaused(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return (audio.state == AudioSourceState::Paused);
}

bool AudioSource::isStopped(){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return (audio.state == AudioSourceState::Stopped);
}

void AudioSource::setSound3D(bool sound3D){
    // the Transform stays when it goes 2D: it is the GameObject's (its children, its persistence)
    if (sound3D && !scene->findComponent<Transform>(entity)){
        addComponent<Transform>();
    }
    setSpatialBlend(sound3D ? 1.0f : 0.0f);
}

bool AudioSource::isSound3D() const{
    return scene->findComponent<Transform>(entity) != nullptr && getComponent<AudioSourceComponent>().spatialBlend > 0.0f;
}

void AudioSource::setSpatialBlend(float spatialBlend){
    if (!std::isfinite(spatialBlend)) {
        Log::warn("AudioSource.spatialBlend: not a number, ignored");
        return;
    }
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();
    spatialBlend = std::clamp(spatialBlend, 0.0f, 1.0f);
    if (audio.spatialBlend != spatialBlend){
        audio.spatialBlend = spatialBlend;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

float AudioSource::getSpatialBlend() const{
    return getComponent<AudioSourceComponent>().spatialBlend;
}

void AudioSource::setClockedSound(bool enableClocked){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    audio.enableClocked = enableClocked;
}

bool AudioSource::isClockedSound() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.enableClocked;
}

void AudioSource::setVolume(double volume){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.volume != volume){
        audio.volume = volume;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

double AudioSource::getVolume() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.volume;
}

void AudioSource::setSpeed(float speed){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.speed != speed){
        audio.speed = speed;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

float AudioSource::getSpeed() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.speed;
}

void AudioSource::setPan(float pan){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.pan != pan){
        audio.pan = pan;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

float AudioSource::getPan() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.pan;
}

void AudioSource::setLooping(bool looping){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.looping != looping){
        audio.looping = looping;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

bool AudioSource::isLooping() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.looping;
}

void AudioSource::setLoopingPoint(double loopingPoint){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.loopingPoint != loopingPoint){
        audio.loopingPoint = loopingPoint;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

double AudioSource::getLoopingPoint() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.loopingPoint;
}

void AudioSource::setProtectVoice(bool protectVoice){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.protectVoice != protectVoice){
        audio.protectVoice = protectVoice;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

bool AudioSource::isProtectVoice() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.protectVoice;
}

void AudioSource::setInaudibleBehavior(bool mustTick, bool kill){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.inaudibleBehaviorMustTick != mustTick || audio.inaudibleBehaviorKill != kill){
        audio.inaudibleBehaviorMustTick = mustTick;
        audio.inaudibleBehaviorKill = kill;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

void AudioSource::setMinMaxDistance(float minDistance, float maxDistance){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.minDistance != minDistance || audio.maxDistance != maxDistance){
        audio.minDistance = minDistance;
        audio.maxDistance = maxDistance;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

void AudioSource::setMinDistance(float minDistance){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.minDistance != minDistance){
        audio.minDistance = minDistance;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

float AudioSource::getMinDistance() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.minDistance;
}

void AudioSource::setMaxDistance(float maxDistance){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.maxDistance != maxDistance){
        audio.maxDistance = maxDistance;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

float AudioSource::getMaxDistance() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.maxDistance;
}

void AudioSource::setAttenuationModel(AudioSourceAttenuation attenuationModel){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.attenuationModel != attenuationModel){
        audio.attenuationModel = attenuationModel;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

AudioSourceAttenuation AudioSource::getAttenuationModel() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.attenuationModel;
}

void AudioSource::setAttenuationRolloffFactor(float attenuationRolloffFactor){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.attenuationRolloffFactor != attenuationRolloffFactor){
        audio.attenuationRolloffFactor = attenuationRolloffFactor;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

float AudioSource::getAttenuationRolloffFactor() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.attenuationRolloffFactor;
}

void AudioSource::setDopplerFactor(float dopplerFactor){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (audio.dopplerFactor != dopplerFactor){
        audio.dopplerFactor = dopplerFactor;
        audio.needUpdate = true;
        markChanged<AudioSourceComponent>();
    }
}

float AudioSource::getDopplerFactor() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    return audio.dopplerFactor;
}

void AudioSource::setEnabled(bool enabled){
    getComponent<AudioSourceComponent>().enabled = enabled;
}

bool AudioSource::isEnabled() const{
    return getComponent<AudioSourceComponent>().enabled;
}

void AudioSource::setOutputGroup(const std::string& groupName){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    audio.outputGroupName = groupName;
    audio.outputGroup = AudioMixer::findGroupId(groupName);
    audio.groupWarned = false;
}

std::string AudioSource::getOutputGroup() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    if (!audio.outputGroup.empty()) {
        const std::string name = AudioMixer::getGroupName(audio.outputGroup);
        if (!name.empty()) return name;
    }
    return audio.outputGroupName;
}

void AudioSource::setLoadType(AudioLoadType loadType){
    getComponent<AudioSourceComponent>().loadType = loadType;
}

AudioLoadType AudioSource::getLoadType() const{
    return getComponent<AudioSourceComponent>().loadType;
}

AudioLoadType AudioSource::getResolvedLoadType() const{
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();
    if (audio.filename.empty()) return audio.loadType;
    return SoundPool::resolveLoadType(audio.filename, audio.loadType);
}

void AudioSource::setPriority(int priority){
    getComponent<AudioSourceComponent>().priority = std::clamp(priority, 0, 256);
}

int AudioSource::getPriority() const{
    return getComponent<AudioSourceComponent>().priority;
}

void AudioSource::setMaxVoices(int maxVoices){
    getComponent<AudioSourceComponent>().maxVoices = std::clamp(maxVoices, 1, 64);
}

int AudioSource::getMaxVoices() const{
    return getComponent<AudioSourceComponent>().maxVoices;
}

void AudioSource::setIgnoreListenerPause(bool ignore){
    getComponent<AudioSourceComponent>().ignoreListenerPause = ignore;
}

bool AudioSource::isIgnoreListenerPause() const{
    return getComponent<AudioSourceComponent>().ignoreListenerPause;
}

void AudioSource::setPitch(float pitch){
    setSpeed(pitch);
}

float AudioSource::getPitch() const{
    return getSpeed();
}

#if JASPERENGINE_SOUND_LAYER
void AudioSource::setEvent(const std::string& pathOrGuid){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();
    AssetRef ref;
    if (Guid::isValidText(pathOrGuid)) {
        ref.guid = Guid::parse(pathOrGuid);
        AssetMap::findPath(ref.guid, ref.path);
    } else {
        ref.path = pathOrGuid;
        ref.guid = AssetMap::findGuid(pathOrGuid);
    }
    audio.event = ref;
    audio.needUpdate = true;
}

std::string AudioSource::getEvent() const{
    return getComponent<AudioSourceComponent>().event.path;
}

void AudioSource::setPlayOn(uint32_t flags){
    getComponent<AudioSourceComponent>().playOn = flags & AudioPlayOn_All;
}

uint32_t AudioSource::getPlayOn() const{
    return getComponent<AudioSourceComponent>().playOn;
}

void AudioSource::setMinImpactSpeed(float speed){
    if (!std::isfinite(speed)) {
        Log::warn("AudioSource.minImpactSpeed: not a number, ignored");
        return;
    }
    getComponent<AudioSourceComponent>().minImpactSpeed = std::max(0.0f, speed);
}

float AudioSource::getMinImpactSpeed() const{
    return getComponent<AudioSourceComponent>().minImpactSpeed;
}

void AudioSource::setFullVolumeImpactSpeed(float speed){
    if (!std::isfinite(speed)) {
        Log::warn("AudioSource.fullVolumeImpactSpeed: not a number, ignored");
        return;
    }
    getComponent<AudioSourceComponent>().fullVolumeImpactSpeed = std::max(0.0f, speed);
}

float AudioSource::getFullVolumeImpactSpeed() const{
    return getComponent<AudioSourceComponent>().fullVolumeImpactSpeed;
}

void AudioSource::setPitchRandomSemitones(float semitones){
    if (!std::isfinite(semitones)) {
        Log::warn("AudioSource.pitchRandomSemitones: not a number, ignored");
        return;
    }
    getComponent<AudioSourceComponent>().pitchRandomSemitones = std::clamp(semitones, 0.0f, 24.0f);
}

float AudioSource::getPitchRandomSemitones() const{
    return getComponent<AudioSourceComponent>().pitchRandomSemitones;
}

void AudioSource::setVolumeRandomDb(float db){
    if (!std::isfinite(db)) {
        Log::warn("AudioSource.volumeRandomDb: not a number, ignored");
        return;
    }
    getComponent<AudioSourceComponent>().volumeRandomDb = std::clamp(db, 0.0f, 60.0f);
}

float AudioSource::getVolumeRandomDb() const{
    return getComponent<AudioSourceComponent>().volumeRandomDb;
}

#endif // JASPERENGINE_SOUND_LAYER

void AudioSource::playOneShot(const std::string& filename, float volumeScale){
    AudioSourceComponent& audio = getComponent<AudioSourceComponent>();

    scene->getSystem<AudioSystem>()->playOneShot(audio, filename, volumeScale);
}

void AudioSource::fadeIn(double seconds, bool unscaled){
    scene->getSystem<AudioSystem>()->fadeIn(getComponent<AudioSourceComponent>(), seconds, unscaled);
}

void AudioSource::fadeOut(double seconds, bool pause, bool unscaled){
    scene->getSystem<AudioSystem>()->fadeOut(getComponent<AudioSourceComponent>(), seconds, pause, unscaled);
}

void AudioSource::fadeTo(double volume, double seconds, bool unscaled){
    scene->getSystem<AudioSystem>()->fadeTo(getComponent<AudioSourceComponent>(), volume, seconds, unscaled);
}

bool AudioSource::isFading() const{
    return getComponent<AudioSourceComponent>().fade.active;
}

int AudioSource::getVoiceCount() const{
    return scene->getSystem<AudioSystem>()->getPlayingVoiceCount(getComponent<AudioSourceComponent>());
}

void AudioSource::playClipAtPoint(Scene* scene, const std::string& filename, Vector3 position, float volume, const std::string& group){
    if (!scene) {
        Log::error("AudioSource.playClipAtPoint: no scene");
        return;
    }
    scene->getSystem<AudioSystem>()->playClipAtPoint(filename, position, volume, group);
}
