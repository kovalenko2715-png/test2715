// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "SourceEffects.h"
#include "AudioFilters.h"
#include "AudioMixerIO.h"

#include "subsystem/AudioSystem.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

    // the effects a chain holds: the known per-source types of the list, in order (the extra ones
    // of a file with more than maxEffects are left out, as an unknown type is)
    struct SourceEffectSlot {
        AudioEffectType type;
        const AudioSourceEffectDef* def;
        size_t index;
        // the occlusion's cap on this Low Pass's cutoff (S104 R5); 0: none
        float cutoffCap = 0.0f;
    };

    std::vector<SourceEffectSlot> sourceEffectSlots(const AudioSourceComponent& audio) {
        std::vector<SourceEffectSlot> slots;
        const size_t count = std::min(audio.effects.size(), (size_t)AudioSourceComponent::maxEffects);
        bool capped = false;
        for (size_t i = 0; i < count; i++) {
            if (const AudioEffectInfo* info = AudioEffects::findPerSource(audio.effects[i].type)) {
                SourceEffectSlot slot{info->type, &audio.effects[i], i};
                // occlusion lowers the first Low Pass that is on
                if (audio.occlusion && !capped && info->type == AudioEffectType::LowPass && !audio.effects[i].bypass) {
                    slot.cutoffCap = audio.occlusionLowpass;
                    capped = true;
                }
                slots.push_back(slot);
            }
        }
        return slots;
    }

    std::vector<AudioEffectType> sourceEffectTypes(const std::vector<SourceEffectSlot>& slots) {
        std::vector<AudioEffectType> types;
        for (const SourceEffectSlot& slot : slots) types.push_back(slot.type);
        return types;
    }

    EffectFilters::ParamValue sourceEffectValues(const SourceEffectSlot& slot) {
        return [slot](const AudioEffectParamInfo& param) {
            const float value = SourceEffects::paramValue(*slot.def, slot.type, param);
            return slot.cutoffCap > 0.0f && std::string(param.name) == "cutoff" ? std::min(value, slot.cutoffCap) : value;
        };
    }

    std::vector<float> sourceEffectAttributes(const SourceEffectSlot& slot, float sampleRate) {
        return EffectFilters::attributes(slot.type, sourceEffectValues(slot), slot.def->bypass ? 0.0f : slot.def->wet, sampleRate);
    }

    // a biquad's type (attribute 1) is fixed by its setParams
    bool sourceEffectWritable(AudioEffectType type, size_t attribute) {
        const bool biquad = type == AudioEffectType::LowPass || type == AudioEffectType::HighPass || type == AudioEffectType::BandPass;
        return !(biquad && attribute == 1);
    }

    float sourceSampleRate(const SoLoud::AudioSource& sample) {
        return sample.mBaseSamplerate > 0.0f ? sample.mBaseSamplerate : 44100.0f;
    }

    // where an effect stores a value: wet, or its parameter under the parameter's own name (a key
    // that names it another way, "roomsize", is folded into it)
    float& sourceEffectStored(AudioSourceEffectDef& def, AudioEffectType type, const AudioEffectParamInfo& param) {
        if (std::string(param.name) == "wet") return def.wet;
        const float current = SourceEffects::paramValue(def, type, param);
        for (auto it = def.params.begin(); it != def.params.end();) {
            if (it->first != param.name && AudioEffects::findParam(type, it->first) == &param) it = def.params.erase(it);
            else ++it;
        }
        auto [it, inserted] = def.params.emplace(param.name, current);
        return it->second;
    }

    // REQ-47: how long one effect rings out after the sound it filters ends, at the values its voices get
    double sourceEffectTailOf(const SourceEffectSlot& slot, float sampleRate) {
        const std::vector<float> attrs = sourceEffectAttributes(slot, sampleRate);
        // bypassed, wet 0, a filter at its off value
        if (attrs.empty() || !(attrs[0] > 0.0f)) return 0.0;
        auto attr = [&](const char* name) {
            const AudioEffectParamInfo* param = AudioEffects::findParam(slot.type, name);
            return param && (size_t)param->attribute < attrs.size() ? attrs[(size_t)param->attribute] : 0.0f;
        };
        const double cap = SourceEffects::maxTailSeconds;
        switch (slot.type) {
            case AudioEffectType::Echo: {
                // each repeat is decay x the one before: -60 dB after 3 / -log10(decay) delays
                const double decay = attr("decay");
                if (!(decay > 0.0)) return 0.0;
                if (decay >= 1.0) return cap;
                return (double)std::max(0.01f, attr("delay")) * std::ceil(3.0 / -std::log10(decay));
            }
            case AudioEffectType::Reverb: {
                // Freeze holds it for good. Otherwise Freeverb's combs (the longest 1617 + 23 frames at
                // any rate, a gain of 0.7 + 0.28 x room size a pass) to -60 dB, then its four allpasses
                // (a gain of 0.5 a pass, ten passes each)
                if (attr("freeze") >= 0.5f) return cap;
                const double gain = 0.7 + 0.28 * std::clamp((double)attr("roomSize"), 0.0, 1.0);
                const double frames = 3.0 * (1617 + 23) / -std::log10(gain) + 10.0 * (556 + 441 + 341 + 225 + 4 * 23);
                return frames / sampleRate;
            }
            case AudioEffectType::Flanger:
                return attr("delay");
            case AudioEffectType::Chorus: {
                if (!(attr("wet1") + attr("wet2") + attr("wet3") > 0.0f)) return 0.0;
                const double feedback = std::abs(attr("feedback"));
                const double repeats = feedback > 0.0 ? std::ceil(3.0 / -std::log10(feedback)) : 0.0;
                const double frames = std::ceil(EffectFilters::chorusDelay(attr("delayMs"), attr("depth")) * sampleRate);
                // SoLoud applies the final tenth's fade using the end of each block. Keep the
                // entire first copy ahead of it even when there are no repeats to fade.
                const double endOfCopy = std::ceil(frames / SAMPLE_GRANULARITY) * SAMPLE_GRANULARITY;
                return std::max((1.0 + repeats) * frames, endOfCopy / 0.9) / sampleRate;
            }
            case AudioEffectType::PitchShift:
                // no decay: what its delay line still holds when the sound ends (REQ-51)
                return (double)AudioEffects::pitchShiftTail(attr("pitch"), attrs[0]);
            default:
                return 0.0;
        }
    }

    // effects in series ring out one after the other
    float sourceEffectTail(const std::vector<const SourceEffectSlot*>& slots, float sampleRate) {
        double total = 0.0;
        for (const SourceEffectSlot* slot : slots) {
            if (slot) total += sourceEffectTailOf(*slot, sampleRate);
        }
        return (float)std::min(total, (double)SourceEffects::maxTailSeconds);
    }

    std::vector<const SourceEffectSlot*> sourceEffectSlotPointers(const std::vector<SourceEffectSlot>& slots) {
        std::vector<const SourceEffectSlot*> pointers;
        for (const SourceEffectSlot& slot : slots) pointers.push_back(&slot);
        return pointers;
    }

    // A chain's voices that ended are let go: one with a tail is followed under the handle SoLoud
    // gave its tail (REQ-47), until that ends. Its wrappers without voices or tails go.
    void pruneSourceEffectChain(SourceEffectChain& chain, float sourceVolume) {
        const bool inited = AudioSystem::isInited();
        for (auto& sound : chain.sounds) {
            auto& handles = sound->handles;
            for (auto it = handles.begin(); it != handles.end();) {
                if (inited && AudioSystem::getSoloud().isValidVoiceHandle(*it)) {
                    ++it;
                    continue;
                }
                if (inited && sound->tailSeconds > 0.0f) {
                    SoLoud::Soloud& soloud = AudioSystem::getSoloud();
                    if (const unsigned int handle = soloud.getVoiceTail(*it)) {
                        SourceEffectTail tail;
                        tail.handle = handle;
                        tail.scale = sourceVolume > 0.0f ? soloud.getVolume(handle) / sourceVolume : 1.0f;
                        tail.volume = sourceVolume;
                        sound->tails.push_back(tail);
                    }
                }
                it = handles.erase(it);
            }
            auto& tails = sound->tails;
            tails.erase(std::remove_if(tails.begin(), tails.end(), [inited](const SourceEffectTail& tail) {
                return !inited || !AudioSystem::getSoloud().isValidVoiceHandle(tail.handle);
            }), tails.end());
        }
        chain.sounds.erase(std::remove_if(chain.sounds.begin(), chain.sounds.end(),
                                          [](const std::unique_ptr<SourceEffectSound>& sound) {
                                              return sound->handles.empty() && sound->tails.empty();
                                          }),
                           chain.sounds.end());
    }

    // The list's effect each slot of a chain follows: the n-th of its type in the list now, so a
    // voice that kept an earlier structure still hears the values of its effects (REQ-2); -1: gone
    std::vector<int> sourceEffectMapping(const SourceEffectChain& chain, const std::vector<SourceEffectSlot>& slots) {
        std::vector<int> mapping(chain.types.size(), -1);
        for (size_t slot = 0; slot < chain.types.size(); slot++) {
            size_t nth = 0;
            for (size_t before = 0; before < slot; before++) nth += chain.types[before] == chain.types[slot] ? 1 : 0;
            for (size_t now = 0; now < slots.size(); now++) {
                if (slots[now].type != chain.types[slot]) continue;
                if (nth == 0) {
                    mapping[slot] = (int)now;
                    break;
                }
                nth--;
            }
        }
        return mapping;
    }

    // values that changed since its voices were last given them reach them; a moving value fades
    // over the frame so a timed change does not step
    void applySourceEffectValues(SourceEffectChain& chain, const std::vector<SourceEffectSlot>& slots, const std::vector<bool>& moving,
                                 double unscaledDt) {
        if (!AudioSystem::isInited()) return;
        SoLoud::Soloud& soloud = AudioSystem::getSoloud();
        const std::vector<int> mapping = sourceEffectMapping(chain, slots);
        std::vector<const SourceEffectSlot*> mapped(chain.types.size(), nullptr);
        for (size_t slot = 0; slot < chain.types.size(); slot++) {
            if (mapping[slot] >= 0) mapped[slot] = &slots[(size_t)mapping[slot]];
        }
        for (const auto& sound : chain.sounds) {
            const float rate = sourceSampleRate(*sound->getSample());
            sound->applied.resize(chain.types.size());
            bool changed = false;
            for (size_t slot = 0; slot < chain.types.size(); slot++) {
                if (mapping[slot] < 0) continue;
                const SourceEffectSlot& effect = slots[(size_t)mapping[slot]];
                const std::vector<float> attrs = sourceEffectAttributes(effect, rate);
                std::vector<float>& applied = sound->applied[slot];
                if (applied.size() != attrs.size()) applied.assign(attrs.size(), NAN);
                const bool fade = moving[effect.index] && unscaledDt > 0.0;
                for (size_t attr = 0; attr < attrs.size(); attr++) {
                    if (applied[attr] == attrs[attr] || !sourceEffectWritable(effect.type, attr)) continue;
                    auto write = [&](unsigned int handle) {
                        if (fade && !std::isnan(applied[attr])) {
                            soloud.fadeFilterParameter(handle, (unsigned int)slot, (unsigned int)attr, attrs[attr], unscaledDt);
                        } else {
                            soloud.setFilterParameter(handle, (unsigned int)slot, (unsigned int)attr, attrs[attr]);
                        }
                    };
                    for (unsigned int handle : sound->handles) write(handle);
                    // a ringing tail hears the change too
                    for (const SourceEffectTail& tail : sound->tails) write(tail.handle);
                    applied[attr] = attrs[attr];
                    changed = true;
                }
            }
            // the tail follows the values (REQ-47); a tail already ringing lasts the new length from its start
            if (changed) {
                sound->tailSeconds = sourceEffectTail(mapped, rate);
                for (unsigned int handle : sound->handles) soloud.setVoiceTail(handle, sound->tailSeconds);
                for (const SourceEffectTail& tail : sound->tails) soloud.setVoiceTail(tail.handle, sound->tailSeconds);
            }
        }
    }

    // the list's structure changed: the chain's voices keep it until they end, the next start
    // makes a new one (REQ-2)
    void retireSourceEffectChain(SourceEffectRuntime& runtime, const std::vector<AudioEffectType>& types, float sourceVolume) {
        if (!runtime.chain || runtime.chain->types == types) return;
        pruneSourceEffectChain(*runtime.chain, sourceVolume);
        if (runtime.chain->hasVoices()) runtime.retired.push_back(runtime.chain);
        runtime.chain.reset();
    }

}

// ---------------------------------------------------------------- SourceEffectSound

SourceEffectSound::SourceEffectSound(std::shared_ptr<SoLoud::AudioSource> sample, SourceEffectChain& chain): sample(std::move(sample)){
    copySampleState();
    for (size_t slot = 0; slot < chain.filters.size() && slot < FILTERS_PER_STREAM; slot++) {
        mFilter[slot] = chain.filters[slot].get();
    }
}

SourceEffectSound::~SourceEffectSound(){
    // its voices read the sample and the chain's filters: they stop before either can go
    stop();
    for (SoLoud::Filter*& filter : mFilter) filter = nullptr;
}

void SourceEffectSound::copySampleState(){
    mFlags = sample->mFlags;
    mBaseSamplerate = sample->mBaseSamplerate;
    mVolume = sample->mVolume;
    mChannels = sample->mChannels;
    mLoopPoint = sample->mLoopPoint;
    m3dMinDistance = sample->m3dMinDistance;
    m3dMaxDistance = sample->m3dMaxDistance;
    m3dAttenuationRolloff = sample->m3dAttenuationRolloff;
    m3dAttenuationModel = sample->m3dAttenuationModel;
    m3dDopplerFactor = sample->m3dDopplerFactor;
    mCollider = sample->mCollider;
    mAttenuator = sample->mAttenuator;
    mColliderData = sample->mColliderData;
}

SoLoud::AudioSourceInstance* SourceEffectSound::createInstance(){
    // Soloud::play reads this source's channels, rate and flags right after (AudioSourceInstance::init)
    copySampleState();
    sample->mSoloud = mSoloud;
    return sample->createInstance();
}

bool SourceEffectChain::hasVoices() const{
    for (const auto& sound : sounds) {
        if (!sound->handles.empty() || !sound->tails.empty()) return true;
    }
    return false;
}

// ---------------------------------------------------------------- SourceEffects

float SourceEffects::paramValue(const AudioSourceEffectDef& effect, AudioEffectType type, const AudioEffectParamInfo& param){
    if (std::string(param.name) == "wet") return effect.wet;
    auto it = effect.params.find(param.name);
    if (it != effect.params.end()) return it->second;
    for (const auto& [name, value] : effect.params) {
        if (AudioEffects::findParam(type, name) == &param) return value;
    }
    return param.defaultValue;
}

bool SourceEffects::isActive(const AudioSourceComponent& audio, float sampleRate){
    for (const SourceEffectSlot& slot : sourceEffectSlots(audio)) {
        // a Low Pass occlusion drives stays on the voices, open or not, so its cutoff can fall while they play
        if (slot.cutoffCap > 0.0f) return true;
        if (!slot.def->bypass && !EffectFilters::atOffValue(slot.type, sourceEffectValues(slot), sampleRate)) return true;
    }
    return false;
}

SoLoud::AudioSource* SourceEffects::wrap(AudioSourceComponent& audio, const std::shared_ptr<SoLoud::AudioSource>& sample){
    if (!sample || audio.effects.empty()) return nullptr;
    const float rate = sourceSampleRate(*sample);
    if (!isActive(audio, rate)) return nullptr;

    if (!audio.effectRuntime) audio.effectRuntime = std::make_shared<SourceEffectRuntime>();
    SourceEffectRuntime& runtime = *audio.effectRuntime;
    const std::vector<SourceEffectSlot> slots = sourceEffectSlots(audio);
    const std::vector<AudioEffectType> types = sourceEffectTypes(slots);
    retireSourceEffectChain(runtime, types, (float)audio.volume);
    if (!runtime.chain) {
        auto chain = std::make_shared<SourceEffectChain>();
        chain->types = types;
        for (const SourceEffectSlot& slot : slots) {
            EffectFilters::countBuild();
            chain->filters.push_back(EffectFilters::make(slot.type, sourceEffectValues(slot), rate));
        }
        runtime.chain = std::move(chain);
    }
    SourceEffectChain& chain = *runtime.chain;
    for (const auto& sound : chain.sounds) {
        if (sound->getSample() == sample) return sound.get();
    }
    chain.sounds.push_back(std::make_unique<SourceEffectSound>(sample, chain));
    return chain.sounds.back().get();
}

void SourceEffects::started(AudioSourceComponent& audio, SoLoud::AudioSource& sound, unsigned int handle){
    if (!audio.effectRuntime || !audio.effectRuntime->chain || handle == 0) return;
    SourceEffectChain& chain = *audio.effectRuntime->chain;
    for (const auto& own : chain.sounds) {
        if (own.get() != &sound) continue;
        own->handles.push_back(handle);
        const float rate = sourceSampleRate(*own->getSample());
        const std::vector<SourceEffectSlot> slots = sourceEffectSlots(audio);
        std::vector<std::vector<float>> attrs;
        SoLoud::Soloud& soloud = AudioSystem::getSoloud();
        for (size_t slot = 0; slot < slots.size(); slot++) {
            attrs.push_back(sourceEffectAttributes(slots[slot], rate));
            for (size_t attr = 0; attr < attrs.back().size(); attr++) {
                if (sourceEffectWritable(slots[slot].type, attr)) {
                    soloud.setFilterParameter(handle, (unsigned int)slot, (unsigned int)attr, attrs.back()[attr]);
                }
            }
        }
        if (own->applied.empty()) own->applied = std::move(attrs);
        // its effects ring out after its sound ends (REQ-47); a voice without a tail is left as it was
        own->tailSeconds = sourceEffectTail(sourceEffectSlotPointers(slots), rate);
        if (own->tailSeconds > 0.0f) soloud.setVoiceTail(handle, own->tailSeconds);
        return;
    }
}

void SourceEffects::update(AudioSourceComponent& audio, double scaledDt, double unscaledDt){
    if (!audio.effectRuntime) return;
    SourceEffectRuntime& runtime = *audio.effectRuntime;

    // timed changes: the component holds the value heard now (REQ-3)
    std::vector<bool> moving(audio.effects.size(), false);
    for (auto it = runtime.moves.begin(); it != runtime.moves.end();) {
        SourceEffectMove& move = *it;
        const AudioEffectInfo* info = move.index < audio.effects.size() && audio.effects[move.index].type == move.type ?
                                      AudioEffects::findPerSource(move.type) : nullptr;
        const AudioEffectParamInfo* param = info ? AudioEffects::findParam(info->type, move.param) : nullptr;
        float* stored = param ? &sourceEffectStored(audio.effects[move.index], info->type, *param) : nullptr;
        // the effect went, or something else set the value: the change is over
        if (!stored || *stored != move.written) {
            it = runtime.moves.erase(it);
            continue;
        }
        move.elapsed += move.unscaled ? unscaledDt : scaledDt;
        const double t = move.duration > 0.0 ? std::min(1.0, move.elapsed / move.duration) : 1.0;
        *stored = t >= 1.0 ? move.to : AudioMath::interpolate(move.curve, move.from, move.to, (float)t);
        move.written = *stored;
        moving[move.index] = true;
        if (t >= 1.0) it = runtime.moves.erase(it);
        else ++it;
    }

    const std::vector<SourceEffectSlot> slots = sourceEffectSlots(audio);
    // the occlusion's cutoff glides over the frame
    for (const SourceEffectSlot& slot : slots) {
        if (slot.cutoffCap > 0.0f && slot.index < moving.size()) moving[slot.index] = true;
    }
    retireSourceEffectChain(runtime, sourceEffectTypes(slots), (float)audio.volume);
    for (auto it = runtime.retired.begin(); it != runtime.retired.end();) {
        pruneSourceEffectChain(**it, (float)audio.volume);
        if ((*it)->sounds.empty()) it = runtime.retired.erase(it);
        else ++it;
    }

    // values reach every live voice in this frame, those of an earlier structure too (REQ-2)
    for (const auto& chain : runtime.retired) applySourceEffectValues(*chain, slots, moving, unscaledDt);
    if (runtime.chain) {
        pruneSourceEffectChain(*runtime.chain, (float)audio.volume);
        applySourceEffectValues(*runtime.chain, slots, moving, unscaledDt);
        if (runtime.chain->sounds.empty()) runtime.chain.reset();
    }

    // nothing left to follow: the source costs nothing again
    if (!runtime.chain && runtime.retired.empty() && runtime.moves.empty()) audio.effectRuntime.reset();
}

bool SourceEffects::setParameter(AudioSourceComponent& audio, size_t index, const std::string& name, float value, float seconds, bool unscaled){
    if (index >= audio.effects.size()) return false;
    AudioSourceEffectDef& def = audio.effects[index];
    const AudioEffectInfo* info = AudioEffects::findPerSource(def.type);
    const AudioEffectParamInfo* param = info ? AudioEffects::findParam(info->type, name) : nullptr;
    if (!param || !std::isfinite(value)) return false;
    value = std::clamp(value, param->minValue, param->maxValue);
    float& stored = sourceEffectStored(def, info->type, *param);

    if (audio.effectRuntime) {
        auto& moves = audio.effectRuntime->moves;
        moves.erase(std::remove_if(moves.begin(), moves.end(), [&](const SourceEffectMove& move) {
            return move.index == index && move.param == param->name;
        }), moves.end());
    }
    if (!(seconds > 0.0f)) {
        // the frame's update gives it to the voices
        stored = value;
        return true;
    }
    if (!audio.effectRuntime) audio.effectRuntime = std::make_shared<SourceEffectRuntime>();
    SourceEffectMove move;
    move.index = index;
    move.type = def.type;
    move.param = param->name;
    move.curve = param->curve;
    move.from = stored;
    move.to = value;
    move.written = stored;
    move.duration = seconds;
    move.unscaled = unscaled;
    audio.effectRuntime->moves.push_back(move);
    return true;
}

bool SourceEffects::getParameter(const AudioSourceComponent& audio, size_t index, const std::string& name, float& value){
    if (index >= audio.effects.size()) return false;
    const AudioSourceEffectDef& def = audio.effects[index];
    const AudioEffectInfo* info = AudioEffects::findPerSource(def.type);
    const AudioEffectParamInfo* param = info ? AudioEffects::findParam(info->type, name) : nullptr;
    if (!param) return false;
    value = paramValue(def, info->type, *param);
    return true;
}

float SourceEffects::tailSeconds(const AudioSourceComponent& audio, float sampleRate){
    const std::vector<SourceEffectSlot> slots = sourceEffectSlots(audio);
    return sourceEffectTail(sourceEffectSlotPointers(slots), sampleRate);
}

namespace {

    template <typename Visit>
    void eachSourceEffectTail(SourceEffectRuntime& runtime, const Visit& visit) {
        auto chain = [&](SourceEffectChain& each) {
            for (auto& sound : each.sounds) {
                for (SourceEffectTail& tail : sound->tails) visit(*sound, tail);
            }
        };
        if (runtime.chain) chain(*runtime.chain);
        for (const auto& retired : runtime.retired) chain(*retired);
    }

}

void SourceEffects::followTails(AudioSourceComponent& audio, float volume, bool paused){
    if (!audio.effectRuntime || !AudioSystem::isInited()) return;
    SoLoud::Soloud& soloud = AudioSystem::getSoloud();
    eachSourceEffectTail(*audio.effectRuntime, [&](SourceEffectSound&, SourceEffectTail& tail) {
        if (tail.volume != volume) {
            soloud.setVolume(tail.handle, volume * tail.scale);
            tail.volume = volume;
        }
        if (tail.paused != paused) {
            soloud.setPause(tail.handle, paused);
            tail.paused = paused;
        }
    });
}

bool SourceEffects::hasTails(const AudioSourceComponent& audio){
    if (!audio.effectRuntime) return false;
    bool any = false;
    eachSourceEffectTail(*audio.effectRuntime, [&](SourceEffectSound&, SourceEffectTail&) { any = true; });
    return any;
}

void SourceEffects::stopTails(AudioSourceComponent& audio){
    if (!audio.effectRuntime) return;
    const bool inited = AudioSystem::isInited();
    eachSourceEffectTail(*audio.effectRuntime, [&](SourceEffectSound&, SourceEffectTail& tail) {
        if (inited) AudioSystem::getSoloud().stop(tail.handle);
    });
    auto clear = [](SourceEffectChain& chain) {
        for (auto& sound : chain.sounds) sound->tails.clear();
    };
    if (audio.effectRuntime->chain) clear(*audio.effectRuntime->chain);
    for (const auto& retired : audio.effectRuntime->retired) clear(*retired);
}

SoLoud::AudioSource* SourceEffects::sampleOf(SoLoud::AudioSource* sound){
    auto* wrapper = dynamic_cast<SourceEffectSound*>(sound);
    return wrapper ? wrapper->getSample().get() : nullptr;
}
