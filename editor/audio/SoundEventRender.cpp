// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SoundEventRender.h"

#include "Project.h"
#include "audio/AudioAnalysis.h"
#include "audio/AudioImportRegistry.h"
#include "audio/AudioMeter.h"
#include "audio/ClipSource.h"
#include "audio/SoundEventDocument.h"
#include "pool/SoundPool.h"
#include "util/FileUtils.h"

#include "soloud.h"
#include "soloud_wav.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    constexpr double MATCH_PEAK_LIMIT_DBTP = -1.0;

    // a clip as it plays: its file, with its import settings when it has any (as SoundPool wraps it)
    std::shared_ptr<SoLoud::AudioSource> loadRenderClip(const std::string& clip, const SoundEventRender::Input& input) {
        std::ifstream in((input.assetsRoot / FileUtils::pathFromUtf8(clip)).lexically_normal(), std::ios::binary | std::ios::ate);
        if (!in) return nullptr;
        const std::streamoff size = in.tellg();
        if (size <= 0) return nullptr;
        std::vector<unsigned char> bytes((size_t)size);
        in.seekg(0);
        if (!in.read(reinterpret_cast<char*>(bytes.data()), size)) return nullptr;
        auto wav = std::make_shared<SoLoud::Wav>();
        if (wav->loadMem(bytes.data(), (unsigned int)bytes.size(), true, false) != SoLoud::SO_NO_ERROR) return nullptr;
        const auto settings = input.settings.find(clip);
        if (settings == input.settings.end() || settings->second.isDefault()) return wav;
        return std::make_shared<AudioClipSource>(std::move(wav), settings->second, bytes.data(), bytes.size());
    }

    // The picks of the nested events a rendition takes, in order: a game's next plays of each from a
    // fresh state under the seed (SoundEventLibrary::preview is the same list however long it is asked)
    struct NestedPicks {
        std::map<std::string, std::vector<SoundEventPick>> picks;
        std::map<std::string, size_t> taken;

        SoundEventPick next(const SoundEventDef& def, const std::string& key, uint64_t seed) {
            std::vector<SoundEventPick>& list = picks[key];
            size_t& at = taken[key];
            if (at >= list.size()) list = SoundEventLibrary::preview(def, key, seed, (int)std::max<size_t>(16, list.size() * 2));
            return list[at++];
        }
    };

    // a rendition's voices: a nested event's entry is its own next pick, its draws added (as AudioSystem plays it)
    void expandRender(const SoundEventDef& def, const SoundEventPick& pick, const SoundEventRender::Voice& base, std::vector<std::string>& chain,
                      const SoundEventRender::Input& input, uint64_t seed, NestedPicks& nested, std::vector<SoundEventRender::Voice>& out) {
        for (const int index : pick.clips) {
            if (index < 0 || index >= (int)def.clips.size()) continue;
            const SoundEventClip& clip = def.clips[index];
            SoundEventRender::Voice voice;
            voice.variation = base.variation >= 0 ? base.variation : index;
            voice.clip = clip.clip.path;
            voice.pitchSemitones = base.pitchSemitones + pick.pitchSemitones + (double)clip.pitchSemitones;
            voice.volumeDb = base.volumeDb + pick.volumeDb + (double)clip.volumeDb;
            voice.delayMs = base.delayMs + pick.delayMs + (double)clip.delayMs;
            const std::string name = SoundEventLibrary::nestedName(clip);
            const auto child = name.empty() ? input.nested.end() : input.nested.find(name);
            if (child == input.nested.end()) {
                out.push_back(std::move(voice));
                continue;
            }
            const std::string& key = child->second.first;
            if ((int)chain.size() > SoundEventLibrary::MAX_NESTING || std::find(chain.begin(), chain.end(), key) != chain.end()) continue;
            const SoundEventDef& childDef = child->second.second;
            const SoundEventPick childPick = nested.next(childDef, key, seed);
            chain.push_back(key);
            expandRender(childDef, childPick, voice, chain, input, seed, nested, out);
            chain.pop_back();
        }
    }

    void measureInto(const std::vector<float>& samples, double& lufs, double& peak) {
        if (samples.empty()) return;
        // a momentary block is 400 ms: a shorter clip is measured with silence after it
        std::vector<float> padded = samples;
        const size_t minimum = (size_t)(0.4 * SoundEventRender::SAMPLE_RATE) * SoundEventRender::CHANNELS;
        if (padded.size() < minimum) padded.resize(minimum, 0.0f);
        const LoudnessResult result = AudioMeter::measure(padded.data(), padded.size() / SoundEventRender::CHANNELS,
                                                          SoundEventRender::SAMPLE_RATE, SoundEventRender::CHANNELS, false);
        lufs = result.momentaryMax.value_or(LoudnessResult::SILENCE_DB);
        peak = result.truePeakDb;
    }

}

SoundEventRender::Input SoundEventRender::prepare(const Project& project, const SoundEventDef& event) {
    Input input;
    input.assetsRoot = fs::absolute(project.getAssetsPath());
    input.cacheDirectory = AudioAnalysis::cacheDirectory(project.getProjectPath());
    auto settingsOf = [&project, &input](const SoundEventClip& clip) {
        ClipImportSettings settings;
        std::string error;
        const fs::path asset = project.resolveAssetPath(FileUtils::pathFromUtf8(clip.clip.path));
        if (AudioImportRegistry::resolve(project, asset, settings, error)) input.settings[clip.clip.path] = settings;
        return asset.lexically_normal();
    };
    for (const SoundEventClip& clip : event.clips) input.clipFiles.push_back(settingsOf(clip));
    for (auto& [name, nested] : SoundEventDocument::nested(project, event, nullptr)) {
        for (const SoundEventClip& clip : nested.def.clips) settingsOf(clip);
        input.nested.emplace(name, std::make_pair(nested.key, std::move(nested.def)));
    }
    return input;
}

bool SoundEventRender::render(const SoundEventDef& event, const std::string& key, const Input& input, int count, uint64_t seed,
                              std::vector<Rendition>& out, std::string& error) {
    out.clear();
    count = std::clamp(count, 1, MAX_COUNT);

    SoLoud::Soloud soloud;
    if (soloud.init(0, SoLoud::Soloud::NULLDRIVER, SAMPLE_RATE, BLOCK_FRAMES, CHANNELS) != SoLoud::SO_NO_ERROR) {
        error = "the offline mixer could not start";
        return false;
    }
    soloud.setPostClipScaler(1.0f);
    soloud.setGlobalVolume(1.0f);

    // by clip path, loaded once: the event's and those of the events nested in it
    std::map<std::string, std::shared_ptr<SoLoud::AudioSource>> sources;
    NestedPicks nested;

    const size_t maxFrames = (size_t)std::llround(MAX_SECONDS * SAMPLE_RATE);
    std::vector<float> block((size_t)BLOCK_FRAMES * CHANNELS);
    for (const SoundEventPick& pick : SoundEventLibrary::preview(event, key, seed, count)) {
        Rendition rendition;
        rendition.playIndex = pick.playIndex;
        std::vector<SoLoud::handle> playing;
        size_t passEnd = 0;
        std::vector<Voice> voices;
        std::vector<std::string> chain = {key};
        Voice base;
        base.variation = -1;
        expandRender(event, pick, base, chain, input, seed, nested, voices);
        for (size_t layer = 0; layer < voices.size(); layer++) {
            Voice voice = voices[layer];
            voice.layer = (int)layer;
            voice.delayMs = std::max(voice.delayMs, 0.0);
            auto found = sources.find(voice.clip);
            if (found == sources.end()) found = sources.emplace(voice.clip, loadRenderClip(voice.clip, input)).first;
            const std::shared_ptr<SoLoud::AudioSource>& source = found->second;
            if (!source) {
                voice.error = "the clip did not load";
                rendition.voices.push_back(voice);
                continue;
            }
            const double speed = std::pow(2.0, voice.pitchSemitones / 12.0);
            const unsigned int delay = (unsigned int)std::llround(voice.delayMs * SAMPLE_RATE / 1000.0);
            const SoLoud::handle handle = soloud.play(*source, (float)std::pow(10.0, voice.volumeDb / 20.0), 0.0f, true);
            soloud.setRelativePlaySpeed(handle, (float)speed);
            soloud.setLooping(handle, event.loop);
            soloud.setLoopPoint(handle, SoundPool::getLoopPoint(source.get(), 0.0));
            if (delay > 0) soloud.setDelaySamples(handle, delay);
            soloud.setPause(handle, false);
            voice.played = true;
            passEnd = std::max(passEnd, (size_t)delay + (size_t)std::llround(SoundPool::getLength(source.get()) / speed * SAMPLE_RATE));
            playing.push_back(handle);
            rendition.voices.push_back(voice);
        }

        size_t mixed = 0;
        const size_t limit = event.loop ? std::min(passEnd, maxFrames) : maxFrames;
        while (true) {
            bool any = false;
            for (SoLoud::handle handle : playing) any = any || soloud.isValidVoiceHandle(handle);
            if (!any) break;
            if (mixed >= limit) {
                rendition.truncated = !event.loop;
                break;
            }
            const size_t frames = std::min((size_t)BLOCK_FRAMES, limit - mixed);
            soloud.mix(block.data(), (unsigned int)frames);
            rendition.samples.insert(rendition.samples.end(), block.begin(), block.begin() + (std::ptrdiff_t)(frames * CHANNELS));
            mixed += frames;
        }
        soloud.stopAll();
        measureInto(rendition.samples, rendition.lufs, rendition.peakDbtp);
        out.push_back(std::move(rendition));
    }

    // the sources go before the instance they played in (~AudioSource calls back into it)
    soloud.stopAll();
    sources.clear();
    soloud.deinit();
    return true;
}

SoundEventRender::ClipLevel SoundEventRender::measureClip(const std::string& clip, const Input& input) {
    ClipLevel level;
    std::shared_ptr<SoLoud::AudioSource> wav = loadRenderClip(clip, input);
    if (!wav) return level;
    SoLoud::Soloud soloud;
    if (soloud.init(0, SoLoud::Soloud::NULLDRIVER, SAMPLE_RATE, BLOCK_FRAMES, CHANNELS) != SoLoud::SO_NO_ERROR) return level;
    soloud.setPostClipScaler(1.0f);
    const SoLoud::handle handle = soloud.play(*wav);
    std::vector<float> samples;
    std::vector<float> block((size_t)BLOCK_FRAMES * CHANNELS);
    const size_t maxFrames = (size_t)std::llround(MAX_SECONDS * SAMPLE_RATE);
    while (soloud.isValidVoiceHandle(handle) && samples.size() / CHANNELS < maxFrames) {
        soloud.mix(block.data(), BLOCK_FRAMES);
        samples.insert(samples.end(), block.begin(), block.end());
    }
    soloud.stopAll();
    wav.reset();
    soloud.deinit();
    level.loaded = true;
    measureInto(samples, level.lufs, level.peakDbtp);
    return level;
}

bool SoundEventRender::matchLevels(SoundEventDef& event, const Input& input, std::string& error) {
    if (event.mode == SoundEventMode::Layer) {
        error = "Match Levels is for one clip at a time: a layer event's clips sound together";
        return false;
    }
    std::vector<ClipLevel> levels;
    double sum = 0.0;
    int measured = 0;
    for (const SoundEventClip& clip : event.clips) {
        ClipLevel level = measureClip(clip.clip.path, input);
        levels.push_back(level);
        if (level.loaded && level.lufs > -100.0) {
            sum += level.lufs;
            measured++;
        }
    }
    if (measured == 0) {
        error = "no clip could be measured";
        return false;
    }
    // their average, lowered as a whole when a clip would pass -1 dBTP there: they stay matched
    double target = sum / measured;
    for (const ClipLevel& level : levels) {
        if (level.loaded && level.lufs > -100.0) target = std::min(target, level.lufs + MATCH_PEAK_LIMIT_DBTP - level.peakDbtp);
    }
    for (size_t i = 0; i < event.clips.size(); i++) {
        const ClipLevel& level = levels[i];
        if (!level.loaded || level.lufs <= -100.0) continue;
        event.clips[i].volumeDb = (float)std::clamp(target - level.lufs, -60.0, 12.0);
    }
    return true;
}
