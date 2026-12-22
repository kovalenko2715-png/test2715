// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Sound Events playing (docs/specs/S37-sound-events.md R6-R11; AC3, AC4, AC5), on the null audio
// driver with the voice lines an observer sees: the picks, ranges, cooldown on the sample
// boundary, the instance limit and its order against the source's cap and the global budget, the
// event mode of a source, clip-mode variation, missing clips and events. Scattered events and Ambience
// Zones (docs/specs/ambience-zones.md AC2-AC11) at the end.

#include <gtest/gtest.h>

#include "../ScriptDataTestSupport.h"
#include "support/EditorTestSupport.h"

#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/Transform.h"
#include "component/AudioListenerComponent.h"
#include "component/AudioReverbZoneComponent.h"
#include "component/AmbienceZoneComponent.h"
#include "component/RigidbodyComponent.h"
#include "audio/Ambience.h"
#include "audio/AudioMixer.h"
#include "audio/SoundEventIO.h"
#include "audio/SoundEventLibrary.h"
#include "component/ButtonComponent.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/UIComponent.h"
#include "window/InspectorWindow.h"
#include "object/sound/Audio.h"
#include "object/sound/AudioSource.h"
#include "pool/SoundPool.h"
#include "subsystem/AudioSystem.h"
#include "subsystem/PhysicsSystem.h"
#include "Log.h"

#include "json.hpp"
#include "soloud.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace SoundEventRuntimeTest_cpp {

using namespace jasperengine;
namespace fs = std::filesystem;

namespace {

    void writeSoundEventTone(const fs::path& path, double seconds, double frequency = 1000.0, double amplitude = 0.5, int rate = 44100) {
        fs::create_directories(path.parent_path());
        const uint32_t samples = (uint32_t)(seconds * rate);
        std::ofstream out(path, std::ios::binary);
        auto u32 = [&out](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
        auto u16 = [&out](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
        out.write("RIFF", 4);
        u32(36 + samples * 2);
        out.write("WAVEfmt ", 8);
        u32(16);
        u16(1);
        u16(1);
        u32((uint32_t)rate);
        u32((uint32_t)rate * 2);
        u16(2);
        u16(16);
        out.write("data", 4);
        u32(samples * 2);
        for (uint32_t i = 0; i < samples; i++) {
            const double value = amplitude * std::sin(2.0 * M_PI * frequency * i / rate);
            u16((uint16_t)(int16_t)std::lround(value * 32767.0));
        }
    }

    class SoundEventRuntimeTest : public scriptdata::ScriptDataTest {
    protected:
        Scene* scene = nullptr;
        bool wasAsync = false;
        std::vector<AudioVoiceLine> lines;

        void SetUp() override {
            ScriptDataTest::SetUp();
            wasAsync = Engine::isAsyncLoading();
            Engine::setAsyncLoading(false);
            AudioSystem::close();
            AudioSystem::setBackend(AudioBackend::Null);
            AudioConfig config;
            config.seed = 42;
            AudioSystem::configure(config);
            AudioMixer::unload();
            SoundPool::clear();
            SoundEventLibrary::clear();
            AudioSystem::resetSoundEventRuntime();
            for (int i = 0; i < 4; i++) {
                writeSoundEventTone(root / "assets" / ("c" + std::to_string(i) + ".wav"), 0.4, 500.0 + 200.0 * i);
            }
            scene = new Scene();
            Engine::setScene(scene);
            AudioSystem::setVoiceObserver([this](const AudioVoiceLine& line) { lines.push_back(line); });
        }

        void TearDown() override {
            AudioSystem::setVoiceObserver(nullptr);
            Engine::removeScene(scene);
            delete scene;
            scene = nullptr;
            AudioSystem::close();
            AudioMixer::unload();
            AudioSystem::configure(AudioConfig());
            SoundPool::clear();
            SoundEventLibrary::clear();
            AudioSystem::resetSoundEventRuntime();
            Engine::setAsyncLoading(wasAsync);
            ScriptDataTest::TearDown();
        }

        void step(double dt = 0.02) {
            AudioMixer::update(dt, dt);
            scene->getSystem<AudioSystem>()->update(dt);
        }

        void run(double seconds, double dt = 0.02) {
            for (double t = 0.0; t < seconds - 1e-9; t += dt) step(dt);
        }

        SoundEventDef def(SoundEventMode mode, int count) {
            SoundEventDef event;
            event.mode = mode;
            for (int i = 0; i < count; i++) {
                SoundEventClip clip;
                clip.clip.path = "c" + std::to_string(i) + ".wav";
                event.clips.push_back(clip);
            }
            return event;
        }

        std::string install(const SoundEventDef& event, const std::string& name = "e.soundevent") {
            std::ofstream(root / "assets" / name, std::ios::binary) << SoundEventIO::write(event);
            SoundEventLibrary::reload(name);
            return name;
        }

        AudioSource source(const std::string& event = "") {
            AudioSource sound(scene);
            if (!event.empty()) sound.getComponent<AudioSourceComponent>().event = event;
            return sound;
        }

        std::vector<AudioVoiceLine> of(AudioVoiceLine::Kind kind, const std::string& reason = "") const {
            std::vector<AudioVoiceLine> out;
            for (const AudioVoiceLine& line : lines) {
                if (line.kind == kind && (reason.empty() || reason == line.reason)) out.push_back(line);
            }
            return out;
        }
        std::vector<AudioVoiceLine> starts() const { return of(AudioVoiceLine::Kind::Start); }
        size_t rejects(const std::string& reason) const { return of(AudioVoiceLine::Kind::Reject, reason).size(); }
    };

}

// AC3: over a source's one-shots
TEST_F(SoundEventRuntimeTest, ShuffleOverFourClipsEightPlays) {
    const std::string name = install(def(SoundEventMode::Shuffle, 4));
    AudioSource sound = source();
    for (int i = 0; i < 8; i++) {
        sound.playOneShot(name);
        step();
    }
    const auto started = starts();
    ASSERT_EQ(started.size(), 8u);
    std::map<int, int> counts;
    int last = -1;
    for (const AudioVoiceLine& line : started) {
        EXPECT_EQ(line.eventPath, name);
        EXPECT_EQ(line.owner, std::string("one_shot"));
        EXPECT_NE(line.variation, last);
        last = line.variation;
        counts[line.variation]++;
    }
    for (int clip = 0; clip < 4; clip++) EXPECT_EQ(counts[clip], 2) << clip;
}

// AC3: audio.seed gives the Python reference's picks; another seed others
TEST_F(SoundEventRuntimeTest, PicksRepeatUnderTheSeed) {
    const SoundEventDef event = def(SoundEventMode::Random, 4);
    const std::string name = install(event);
    AudioSource sound = source();
    for (int i = 0; i < 16; i++) {
        sound.playOneShot(name);
        step();
    }
    const auto started = starts();
    ASSERT_EQ(started.size(), 16u);
    EXPECT_EQ(AudioSystem::getSoundEventSeed(), 42u);
    const std::vector<SoundEventPick> expected = SoundEventLibrary::preview(event, name, 42, 16);
    for (size_t i = 0; i < 16; i++) EXPECT_EQ(started[i].variation, expected[i].clips[0]) << i;
}

// R7: the values of a voice
TEST_F(SoundEventRuntimeTest, RangesAndClipValuesReachTheVoice) {
    SoundEventDef event = def(SoundEventMode::Sequence, 1);
    event.pitchMin = -2;
    event.pitchMax = 2;
    event.volumeMin = -6;
    event.volumeMax = 0;
    event.clips[0].pitchSemitones = 12;
    event.clips[0].volumeDb = -6;
    const std::string name = install(event);
    AudioSource sound = source();
    sound.setVolume(0.5);
    sound.setSpeed(0.5f);
    for (int i = 0; i < 12; i++) {
        sound.playOneShot(name, 0.5f);
        step();
    }
    const auto started = starts();
    ASSERT_EQ(started.size(), 12u);
    for (const AudioVoiceLine& line : started) {
        // speed = source x 2^((p + clip) / 12): 0.5 x 2^[10/12, 14/12]
        EXPECT_GE(line.pitch, 0.5f * std::pow(2.0f, 10.0f / 12.0f) - 1e-3f);
        EXPECT_LE(line.pitch, 0.5f * std::pow(2.0f, 14.0f / 12.0f) + 1e-3f);
        // gain = source x 10^((v + clip) / 20) x scale: 0.5 x 0.5 x 10^([-12, -6] / 20)
        EXPECT_GE(line.gain, 0.25f * std::pow(10.0f, -12.0f / 20.0f) - 1e-3f);
        EXPECT_LE(line.gain, 0.25f * std::pow(10.0f, -6.0f / 20.0f) + 1e-3f);
    }
}

// R7: a delay in frames of the mix
TEST_F(SoundEventRuntimeTest, DelayIsInFrames) {
    SoundEventDef event = def(SoundEventMode::Sequence, 1);
    event.clips[0].delayMs = 100;
    const std::string name = install(event);
    AudioSource sound = source();
    sound.playOneShot(name);
    step();
    ASSERT_EQ(starts().size(), 1u);
    const unsigned int rate = AudioSystem::getSoloud().getBackendSamplerate();
    EXPECT_EQ(starts()[0].delayFrames, rate / 10);
}

// AC3: cooldown rejections on the sample boundary
TEST_F(SoundEventRuntimeTest, CooldownRejectsThenAcceptsAtTheBoundary) {
    SoundEventDef event = def(SoundEventMode::Sequence, 2);
    event.cooldownMs = 100;
    const std::string name = install(event);
    AudioSource sound = source();
    sound.playOneShot(name);
    step();
    ASSERT_EQ(starts().size(), 1u);
    const uint64_t first = starts()[0].sample;
    const unsigned int rate = AudioSystem::getSoloud().getBackendSamplerate();
    const uint64_t boundary = first + (uint64_t)std::llround(0.1 * rate);

    // up to the frame before the boundary every play is rejected; its pick is not consumed
    while (true) {
        AudioMixer::update(0.01, 0.01);
        // the cursor this frame's play compares
        const size_t before = lines.size();
        sound.playOneShot(name);
        scene->getSystem<AudioSystem>()->update(0.01);
        ASSERT_EQ(lines.size(), before + 1);
        if (lines.back().kind == AudioVoiceLine::Kind::Start) {
            EXPECT_GE(lines.back().sample, boundary);
            EXPECT_EQ(lines.back().variation, 1) << "the rejected plays consumed no pick";
            break;
        }
        EXPECT_STREQ(lines.back().reason, "cooldown");
        EXPECT_LT(lines.back().sample, boundary);
    }
    EXPECT_GE(rejects("cooldown"), 1u);
}

// AC3: the stolen instance stops before the new one starts
TEST_F(SoundEventRuntimeTest, MaxInstancesStealsTheOldestFirst) {
    SoundEventDef event = def(SoundEventMode::Sequence, 3);
    event.maxInstances = 2;
    event.steal = AudioStealPolicy::Oldest;
    const std::string name = install(event);
    AudioSource a = source();
    AudioSource b = source();
    a.playOneShot(name);
    step();
    b.playOneShot(name);
    step();
    a.playOneShot(name);
    step();
    ASSERT_EQ(starts().size(), 3u);
    const auto stolen = of(AudioVoiceLine::Kind::Stop, "stolen_instance");
    ASSERT_EQ(stolen.size(), 1u);
    EXPECT_EQ(stolen[0].handle, starts()[0].handle);
    EXPECT_EQ(stolen[0].byInstance, starts()[2].instance);

    size_t stopAt = 0, startAt = 0;
    for (size_t i = 0; i < lines.size(); i++) {
        if (lines[i].kind == AudioVoiceLine::Kind::Stop && std::string(lines[i].reason) == "stolen_instance") stopAt = i;
        if (lines[i].kind == AudioVoiceLine::Kind::Start && lines[i].instance == starts()[2].instance) startAt = i;
    }
    EXPECT_LT(stopAt, startAt);
}

TEST_F(SoundEventRuntimeTest, MaxInstancesNewestAndNone) {
    SoundEventDef event = def(SoundEventMode::Sequence, 3);
    event.maxInstances = 2;
    event.steal = AudioStealPolicy::Newest;
    const std::string newest = install(event, "newest.soundevent");
    event.steal = AudioStealPolicy::None;
    const std::string none = install(event, "none.soundevent");
    AudioSource sound = source();
    for (int i = 0; i < 3; i++) {
        sound.playOneShot(newest);
        step();
    }
    auto stolen = of(AudioVoiceLine::Kind::Stop, "stolen_instance");
    ASSERT_EQ(stolen.size(), 1u);
    EXPECT_EQ(stolen[0].handle, starts()[1].handle);

    lines.clear();
    for (int i = 0; i < 3; i++) {
        sound.playOneShot(none);
        step();
    }
    EXPECT_EQ(starts().size(), 2u);
    EXPECT_EQ(rejects("instance_limit"), 1u);
    EXPECT_TRUE(of(AudioVoiceLine::Kind::Stop, "stolen_instance").empty());
}

// R6.2: a more important instance is not a candidate
TEST_F(SoundEventRuntimeTest, MaxInstancesLeavesAMoreImportantOne) {
    SoundEventDef event = def(SoundEventMode::Sequence, 3);
    event.maxInstances = 1;
    const std::string name = install(event);
    AudioSource important = source();
    important.setPriority(10);
    AudioSource other = source();
    important.playOneShot(name);
    step();
    other.playOneShot(name);
    step();
    EXPECT_EQ(starts().size(), 1u);
    EXPECT_EQ(rejects("instance_limit"), 1u);
}

// AC4: cooldown -> instance limit -> the source's cap -> the global budget
TEST_F(SoundEventRuntimeTest, LimitsComposeInOrder) {
    AudioConfig config;
    config.maxVoices = 2;
    AudioSystem::configure(config);
    SoundEventDef event = def(SoundEventMode::Sequence, 4);
    event.maxInstances = 4;
    const std::string name = install(event);
    AudioSource sound = source();
    sound.setMaxVoices(3);
    for (int i = 0; i < 6; i++) {
        sound.playOneShot(name);
        step();
    }
    // the global budget of two is hit first: the oldest voice goes (same priority) to the budget
    EXPECT_EQ(starts().size(), 6u);
    EXPECT_EQ(of(AudioVoiceLine::Kind::Stop, "stolen_budget").size(), 4u);
    EXPECT_TRUE(of(AudioVoiceLine::Kind::Stop, "stolen_source").empty());
    EXPECT_LE(AudioSystem::getVoiceCount(), 2u);

    // with room in the budget the source's cap acts, per voice
    lines.clear();
    AudioSystem::configure(AudioConfig());
    sound.stop();
    step();
    lines.clear();
    AudioSource capped = source();
    capped.setMaxVoices(3);
    for (int i = 0; i < 5; i++) {
        capped.playOneShot(name);
        step();
    }
    EXPECT_EQ(of(AudioVoiceLine::Kind::Stop, "stolen_source").size(), 2u);
    EXPECT_TRUE(of(AudioVoiceLine::Kind::Stop, "stolen_instance").empty()) << "max_instances 4 is above the cap of 3";
    EXPECT_EQ(capped.getVoiceCount(), 3);

    // and the instance limit acts before the cap, stopping before the source would have to
    lines.clear();
    event.maxInstances = 2;
    const std::string tight = install(event, "tight.soundevent");
    AudioSource limited = source();
    limited.setMaxVoices(3);
    for (int i = 0; i < 5; i++) {
        limited.playOneShot(tight);
        step();
    }
    EXPECT_EQ(of(AudioVoiceLine::Kind::Stop, "stolen_instance").size(), 3u);
    EXPECT_TRUE(of(AudioVoiceLine::Kind::Stop, "stolen_source").empty());
}

// R10: the main voice of a layered event
TEST_F(SoundEventRuntimeTest, LayerIsOneInstanceOfMainVoices) {
    SoundEventDef event = def(SoundEventMode::Layer, 3);
    const std::string name = install(event);
    AudioSource sound = source(name);
    int started = 0, stopped = 0;
    sound.getComponent<AudioSourceComponent>().onStart.add("test", std::function<void()>([&]() { started++; }));
    sound.getComponent<AudioSourceComponent>().onStop.add("test", std::function<void()>([&]() { stopped++; }));
    sound.play();
    step();
    const auto voices = starts();
    ASSERT_EQ(voices.size(), 3u);
    EXPECT_EQ(voices[0].instance, voices[2].instance);
    EXPECT_EQ(voices[1].layer, 1);
    EXPECT_EQ(voices[0].owner, std::string("main"));
    EXPECT_EQ(sound.getVoiceCount(), 3);
    EXPECT_TRUE(sound.isPlaying());
    EXPECT_EQ(started, 1);

    sound.pause();
    step();
    EXPECT_TRUE(AudioSystem::getSoloud().getPause(voices[0].handle));
    EXPECT_TRUE(AudioSystem::getSoloud().getPause(voices[2].handle));
    sound.play();
    step();
    EXPECT_FALSE(AudioSystem::getSoloud().getPause(voices[2].handle));
    sound.seek(0.1);
    EXPECT_NEAR(AudioSystem::getSoloud().getStreamPosition(voices[2].handle), 0.1, 0.05);

    // the natural end: none of them valid
    run(0.7);
    EXPECT_FALSE(sound.isPlaying());
    EXPECT_EQ(sound.getVoiceCount(), 0);
    EXPECT_EQ(stopped, 1);
    EXPECT_EQ(starts().size(), 3u) << "no second start";
}

// R10: stop() stops every layer
TEST_F(SoundEventRuntimeTest, StopAppliesToAllLayers) {
    const std::string name = install(def(SoundEventMode::Layer, 2));
    AudioSource sound = source(name);
    sound.play();
    step();
    EXPECT_EQ(sound.getVoiceCount(), 2);
    sound.stop();
    step();
    EXPECT_EQ(sound.getVoiceCount(), 0);
    EXPECT_FALSE(sound.isPlaying());
}

// R7: an event's loop, and a source's looping on its main voice
TEST_F(SoundEventRuntimeTest, LoopOfEventAndOfSource) {
    SoundEventDef looped = def(SoundEventMode::Sequence, 1);
    looped.loop = true;
    const std::string name = install(looped, "looped.soundevent");
    AudioSource sound = source(name);
    sound.play();
    run(1.0);
    EXPECT_TRUE(sound.isPlaying()) << "past the clip's 0.4 s";

    const std::string plain = install(def(SoundEventMode::Sequence, 1), "plain.soundevent");
    AudioSource looping = source(plain);
    looping.setLooping(true);
    looping.play();
    run(1.0);
    EXPECT_TRUE(looping.isPlaying());

    AudioSource oneShot = source();
    oneShot.setLooping(true);
    oneShot.playOneShot(plain);
    run(1.0);
    EXPECT_EQ(oneShot.getVoiceCount(), 0) << "the source's looping is its main voice's";
}

// R9: the event is played, its clip ignored; no fallback when it is missing
TEST_F(SoundEventRuntimeTest, EventWinsOverClipWithNoFallback) {
    const std::string name = install(def(SoundEventMode::Sequence, 1));
    AudioSource sound = source();
    sound.loadSound("c3.wav");
    sound.getComponent<AudioSourceComponent>().event = name;
    sound.play();
    step();
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_EQ(starts()[0].clip, "c0.wav");

    lines.clear();
    AudioSource missing = source();
    missing.loadSound("c3.wav");
    missing.getComponent<AudioSourceComponent>().event = "gone.soundevent";
    missing.play();
    step();
    EXPECT_TRUE(starts().empty());
    EXPECT_EQ(rejects("missing_event"), 1u);
    EXPECT_FALSE(missing.isPlaying());
}

// R6.5: a clip that does not load is skipped with the other picks unchanged
TEST_F(SoundEventRuntimeTest, MissingClipSkippedPicksUnchanged) {
    SoundEventDef event = def(SoundEventMode::Sequence, 3);
    event.clips[1].clip.path = "gone.wav";
    const std::string name = install(event);
    AudioSource sound = source();
    for (int i = 0; i < 6; i++) {
        sound.playOneShot(name);
        step();
    }
    const auto started = starts();
    ASSERT_EQ(started.size(), 4u);
    EXPECT_EQ(started[0].variation, 0);
    EXPECT_EQ(started[1].variation, 2);
    EXPECT_EQ(started[2].variation, 0);
    EXPECT_EQ(started[3].variation, 2);
    EXPECT_EQ(rejects("missing_clip"), 2u);
}

// R4: the event's group; absent, the source's
TEST_F(SoundEventRuntimeTest, OutputGroupResolvesAsASourcesDoes) {
    std::string error;
    ASSERT_TRUE(AudioMixer::loadFromText(R"({"format": "jasperengine.mixer", "version": 1, "groups": [
        {"id": "00000001", "name": "Master", "parent": null},
        {"id": "5fx00001", "name": "SFX", "parent": "00000001"},
        {"id": "5fx00002", "name": "UI", "parent": "00000001"}]})", "m.mixer", &error)) << error;
    SoundEventDef event = def(SoundEventMode::Sequence, 1);
    event.outputGroupId = "5fx00001";
    event.outputGroupName = "Old name";
    const std::string byId = install(event, "id.soundevent");
    event.outputGroupId = "ffffffff";
    event.outputGroupName = "UI";
    const std::string byName = install(event, "name.soundevent");
    event.outputGroupId.clear();
    event.outputGroupName = "Nothing";
    const std::string master = install(event, "master.soundevent");
    const std::string own = install(def(SoundEventMode::Sequence, 1), "own.soundevent");

    AudioSource sound = source();
    sound.setOutputGroup("UI");
    step();
    for (const std::string& name : {byId, byName, master, own}) {
        sound.playOneShot(name);
        step();
    }
    const auto started = starts();
    ASSERT_EQ(started.size(), 4u);
    EXPECT_EQ(started[0].group, "5fx00001");
    EXPECT_EQ(started[1].group, "5fx00002");
    EXPECT_EQ(started[2].group, "");
    EXPECT_EQ(started[3].group, "5fx00002");
}

// R7: the priority of an event unless it says 128
TEST_F(SoundEventRuntimeTest, PriorityOfEventElseSource) {
    SoundEventDef event = def(SoundEventMode::Sequence, 1);
    event.priority = 5;
    const std::string set = install(event, "set.soundevent");
    const std::string own = install(def(SoundEventMode::Sequence, 1), "own.soundevent");
    AudioSource sound = source();
    sound.setPriority(200);
    sound.playOneShot(set);
    sound.playOneShot(own);
    step();
    ASSERT_EQ(starts().size(), 2u);
    EXPECT_EQ(starts()[0].priority, 5);
    EXPECT_EQ(starts()[1].priority, 200);
}

// AC5: clip mode varies each start within range, repeats under the seed, and both 0 is as before
TEST_F(SoundEventRuntimeTest, ClipVariationDrawsInRangeAndRepeats) {
    auto playAll = [&](float pitch, float volume) {
        lines.clear();
        AudioSystem::resetSoundEventRuntime();
        AudioSource sound = source();
        sound.loadSound("c0.wav");
        AudioSourceComponent& audio = sound.getComponent<AudioSourceComponent>();
        audio.pitchRandomSemitones = pitch;
        audio.volumeRandomDb = volume;
        step();
        std::vector<std::pair<float, float>> values;
        for (int i = 0; i < 6; i++) {
            sound.playOneShot("c0.wav");
            step();
        }
        sound.play();
        step();
        for (const AudioVoiceLine& line : starts()) values.push_back({line.pitch, line.gain});
        sound.stop();
        step();
        return values;
    };
    const auto first = playAll(2.0f, 6.0f);
    ASSERT_EQ(first.size(), 7u);
    bool varied = false;
    for (const auto& [pitch, gain] : first) {
        EXPECT_GE(pitch, std::pow(2.0f, -2.0f / 12.0f) - 1e-3f);
        EXPECT_LE(pitch, std::pow(2.0f, 2.0f / 12.0f) + 1e-3f);
        EXPECT_GE(gain, std::pow(10.0f, -6.0f / 20.0f) - 1e-3f);
        EXPECT_LE(gain, 1.0f + 1e-3f) << "never louder";
        varied = varied || pitch != first[0].first;
    }
    EXPECT_TRUE(varied);

    for (const auto& [pitch, gain] : playAll(0.0f, 0.0f)) {
        EXPECT_FLOAT_EQ(pitch, 1.0f);
        EXPECT_FLOAT_EQ(gain, 1.0f);
    }
}

TEST_F(SoundEventRuntimeTest, ClipVariationRepeatsUnderTheSeed) {
    auto play = [&]() {
        lines.clear();
        AudioSystem::resetSoundEventRuntime();
        std::vector<float> pitches;
        AudioSource sound = source();
        sound.loadSound("c0.wav");
        sound.getComponent<AudioSourceComponent>().pitchRandomSemitones = 3.0f;
        for (int i = 0; i < 6; i++) {
            sound.playOneShot("c0.wav");
            step();
        }
        for (const AudioVoiceLine& line : starts()) pitches.push_back(line.pitch);
        return std::make_pair(sound.getEntity(), pitches);
    };
    const auto first = play();
    // the same entity id is the same key: a fresh scene gives the same id
    Engine::removeScene(scene);
    delete scene;
    AudioSystem::stopAll();
    scene = new Scene();
    Engine::setScene(scene);
    const auto second = play();
    ASSERT_EQ(first.first, second.first);
    EXPECT_EQ(first.second, second.second);
}

// R5: playing keeps its voices through a reload, the next play uses the new definition
TEST_F(SoundEventRuntimeTest, ReloadKeepsVoicesNextPlayUsesTheNew) {
    SoundEventDef event = def(SoundEventMode::Sequence, 1);
    const std::string name = install(event);
    AudioSource sound = source();
    sound.playOneShot(name);
    step();
    ASSERT_EQ(starts().size(), 1u);
    const unsigned int voice = starts()[0].handle;

    event.clips[0].clip.path = "c2.wav";
    install(event);
    EXPECT_TRUE(AudioSystem::getSoloud().isValidVoiceHandle(voice));
    sound.playOneShot(name);
    step();
    ASSERT_EQ(starts().size(), 2u);
    EXPECT_EQ(starts()[1].clip, "c2.wav");
    EXPECT_TRUE(AudioSystem::getSoloud().isValidVoiceHandle(voice));
}

// the clip of a source without an event is as it was
TEST_F(SoundEventRuntimeTest, PlainSourceUnchanged) {
    AudioSource sound = source();
    sound.loadSound("c1.wav");
    sound.play();
    step();
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_EQ(starts()[0].clip, "c1.wav");
    EXPECT_EQ(starts()[0].event, "");
    EXPECT_FLOAT_EQ(starts()[0].pitch, 1.0f);
    EXPECT_FLOAT_EQ(starts()[0].gain, 1.0f);
}

// ---------------------------------------------------------------- triggers (R12, AC6)

namespace {

    class SoundEventTriggerTest : public SoundEventRuntimeTest {
    protected:
        AudioSource uiSource(uint32_t flags) {
            AudioSource sound = source();
            sound.loadSound("c0.wav");
            scene->addComponent<UIComponent>(sound.getEntity(), UIComponent());
            scene->addComponent<ButtonComponent>(sound.getEntity(), ButtonComponent());
            sound.setPlayOn(flags);
            return sound;
        }
        UIComponent& ui(AudioSource& sound) { return scene->getComponent<UIComponent>(sound.getEntity()); }
        ButtonComponent& button(AudioSource& sound) { return scene->getComponent<ButtonComponent>(sound.getEntity()); }
    };

}

TEST_F(SoundEventTriggerTest, UiClickPressHoverEachStartAVoice) {
    AudioSource sound = uiSource(AudioPlayOn_UIClick | AudioPlayOn_UIPress | AudioPlayOn_UIHover);
    step();
    EXPECT_TRUE(ui(sound).onClick.hasSubscribers());
    ui(sound).onClick.call(1.0f, 2.0f);
    step();
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_STREQ(starts()[0].trigger, "ui_click");
    EXPECT_STREQ(starts()[0].cause, "trigger");
    EXPECT_STREQ(starts()[0].owner, "one_shot");
    button(sound).onPress.call();
    step();
    ASSERT_EQ(starts().size(), 2u);
    EXPECT_STREQ(starts()[1].trigger, "ui_press");
    ui(sound).onPointerEnter.call(1.0f, 2.0f);
    step();
    ASSERT_EQ(starts().size(), 3u);
    EXPECT_STREQ(starts()[2].trigger, "ui_hover");
}

TEST_F(SoundEventTriggerTest, ATriggerPlaysTheEventOfAnEventSource) {
    SoundEventDef event = def(SoundEventMode::Sequence, 2);
    const std::string name = install(event);
    AudioSource sound = uiSource(AudioPlayOn_UIClick);
    sound.getComponent<AudioSourceComponent>().event = name;
    step();
    ui(sound).onClick.call(0.0f, 0.0f);
    step();
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_EQ(starts()[0].eventPath, name);
    EXPECT_STREQ(starts()[0].trigger, "ui_click");
}

TEST_F(SoundEventTriggerTest, NoFlagNoSubscription) {
    AudioSource plain = source();
    plain.loadSound("c0.wav");
    scene->addComponent<UIComponent>(plain.getEntity(), UIComponent());
    run(0.1);
    std::shared_ptr<PhysicsSystem> physics = scene->getSystem<PhysicsSystem>();
    EXPECT_FALSE(ui(plain).onClick.hasSubscribers());
    EXPECT_FALSE(physics->beginContact2D.hasSubscribers());
    EXPECT_FALSE(physics->hitContact2D.hasSubscribers());
    EXPECT_FALSE(physics->beginSensorContact2D.hasSubscribers());
    EXPECT_FALSE(physics->onContactAdded3D.hasSubscribers());
}

TEST_F(SoundEventTriggerTest, SubscribedOnlyForWhatASourceNeedsAndGoneAfter) {
    std::shared_ptr<PhysicsSystem> physics = scene->getSystem<PhysicsSystem>();
    AudioSource sound = source();
    sound.loadSound("c0.wav");
    sound.setPlayOn(AudioPlayOn_Collision3D);
    step();
    EXPECT_TRUE(physics->onContactAdded3D.hasSubscribers());
    EXPECT_FALSE(physics->beginContact2D.hasSubscribers());

    sound.setPlayOn(AudioPlayOn_Sensor2D);
    step();
    EXPECT_FALSE(physics->onContactAdded3D.hasSubscribers());
    EXPECT_TRUE(physics->beginSensorContact2D.hasSubscribers());

    sound.setEnabled(false);
    step();
    EXPECT_FALSE(physics->beginSensorContact2D.hasSubscribers()) << "a disabled source needs nothing";
    sound.setEnabled(true);
    step();
    EXPECT_TRUE(physics->beginSensorContact2D.hasSubscribers());

    scene->getSystem<AudioSystem>()->stopSceneSounds();
    EXPECT_FALSE(physics->beginSensorContact2D.hasSubscribers()) << "Stop and teardown remove them";
}

TEST_F(SoundEventTriggerTest, UiFlagRemovedAndUsersSubscribersKept) {
    AudioSource sound = uiSource(AudioPlayOn_UIClick);
    int mine = 0;
    ui(sound).onClick.add("user", std::function<void(float, float)>([&](float, float) { mine++; }));
    step();
    sound.setPlayOn(0);
    step();
    ui(sound).onClick.call(0.0f, 0.0f);
    step();
    EXPECT_EQ(mine, 1);
    EXPECT_TRUE(starts().empty());
}

// S107 D1a T11: a Text Mesh's renderer gets no pointer events, so a UI trigger hooks nothing on it,
// a hook made before it became one goes, and the Inspector says why; a UI element keeps its hooks
TEST_F(SoundEventTriggerTest, TextMeshGetsNoUiSoundTrigger) {
    const uint32_t flags = AudioPlayOn_UIClick | AudioPlayOn_UIHover;
    AudioSource sign = source();
    sign.loadSound("c0.wav");
    scene->addComponent<UIComponent>(sign.getEntity(), UIComponent());
    scene->addComponent<TextComponent>(sign.getEntity(), TextComponent());
    scene->addComponent<TextMeshComponent>(sign.getEntity(), TextMeshComponent());
    sign.setPlayOn(flags);
    step();
    EXPECT_FALSE(ui(sign).onClick.hasSubscribers());
    EXPECT_FALSE(ui(sign).onPointerEnter.hasSubscribers());
    const std::string warning = editor::InspectorWindow::uiTriggerWarning(scene, sign.getEntity(), flags);
    EXPECT_NE(warning.find("A Text Mesh gets no pointer events"), std::string::npos) << warning;

    AudioSource label = uiSource(flags);
    step();
    ASSERT_TRUE(ui(label).onClick.hasSubscribers());
    ASSERT_TRUE(ui(label).onPointerEnter.hasSubscribers());
    EXPECT_EQ(editor::InspectorWindow::uiTriggerWarning(scene, label.getEntity(), flags), "");
    scene->addComponent<TextMeshComponent>(label.getEntity(), TextMeshComponent());
    step();
    EXPECT_FALSE(ui(label).onClick.hasSubscribers()) << "made a Text Mesh: the hook goes";
    EXPECT_FALSE(ui(label).onPointerEnter.hasSubscribers());
}

TEST_F(SoundEventTriggerTest, DroppedWhileTheScenesAudioIsPaused) {
    AudioSource sound = uiSource(AudioPlayOn_UIClick);
    step();
    scene->getSystem<AudioSystem>()->setPaused(true);
    ui(sound).onClick.call(0.0f, 0.0f);
    step();
    scene->getSystem<AudioSystem>()->setPaused(false);
    step();
    EXPECT_TRUE(starts().empty());
}

TEST_F(SoundEventTriggerTest, FlagsSetThroughTheLuaObject) {
    AudioSource sound = source();
    sound.setPlayOn(AudioPlayOn_All | 1024u);
    EXPECT_EQ(sound.getPlayOn(), (uint32_t)AudioPlayOn_All);
    sound.setMinImpactSpeed(-1.0f);
    EXPECT_FLOAT_EQ(sound.getMinImpactSpeed(), 0.0f);
    sound.setPitchRandomSemitones(30.0f);
    EXPECT_FLOAT_EQ(sound.getPitchRandomSemitones(), 24.0f);
    sound.setVolumeRandomDb(std::nanf(""));
    EXPECT_FLOAT_EQ(sound.getVolumeRandomDb(), 0.0f);
}

// ---------------------------------------------------------------- Audio.play and SoundHandle (R13, AC7)

TEST_F(SoundEventRuntimeTest, AudioPlayStartsAClipAndAHandleGoesInvalidAfterTheEnd) {
    SoundHandle handle = Audio::play("c0.wav");
    ASSERT_TRUE(handle.isValid());
    EXPECT_TRUE(handle.isPlaying());
    EXPECT_EQ(handle.getVoiceCount(), 1);
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_STREQ(starts()[0].owner, "free");
    EXPECT_STREQ(starts()[0].cause, "cpp");
    run(0.7);
    EXPECT_FALSE(handle.isValid());
    EXPECT_FLOAT_EQ(handle.getVolume(), 0.0f);
    EXPECT_EQ(handle.getVoiceCount(), 0);
    // a setter of an invalid handle does nothing
    handle.setVolume(0.5f);
    handle.stop();
}

TEST_F(SoundEventRuntimeTest, AudioPlayUnknownNameIsInvalidWithOneWarning) {
    SoundHandle clip = Audio::play("gone.wav");
    SoundHandle again = Audio::play("gone.wav");
    SoundHandle event = Audio::play("gone.soundevent");
    EXPECT_FALSE(clip.isValid());
    EXPECT_FALSE(again.isValid());
    EXPECT_FALSE(event.isValid());
    EXPECT_EQ(rejects("missing_clip"), 2u);
    EXPECT_EQ(rejects("missing_event"), 1u);
}

TEST_F(SoundEventRuntimeTest, AudioPlayOptionsReachTheVoice) {
    std::string error;
    ASSERT_TRUE(AudioMixer::loadFromText(R"({"format": "jasperengine.mixer", "version": 1, "groups": [
        {"id": "00000001", "name": "Master", "parent": null},
        {"id": "5fx00001", "name": "SFX", "parent": "00000001"}]})", "m.mixer", &error)) << error;
    PlayOptions options;
    options.volume = 0.5f;
    options.pitch = 2.0f;
    options.group = "SFX";
    SoundHandle handle = Audio::play("c1.wav", options);
    ASSERT_TRUE(handle.isValid());
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_FLOAT_EQ(starts()[0].gain, 0.5f);
    EXPECT_FLOAT_EQ(starts()[0].pitch, 2.0f);
    EXPECT_EQ(starts()[0].group, "5fx00001");
    EXPECT_FLOAT_EQ(handle.getVolume(), 0.5f);
    EXPECT_FLOAT_EQ(handle.getPitch(), 2.0f);
}

TEST_F(SoundEventRuntimeTest, AudioPlayGroupOverridesTheEvents) {
    std::string error;
    ASSERT_TRUE(AudioMixer::loadFromText(R"({"format": "jasperengine.mixer", "version": 1, "groups": [
        {"id": "00000001", "name": "Master", "parent": null},
        {"id": "5fx00001", "name": "SFX", "parent": "00000001"},
        {"id": "5fx00002", "name": "UI", "parent": "00000001"}]})", "m.mixer", &error)) << error;
    SoundEventDef event = def(SoundEventMode::Sequence, 1);
    event.outputGroupName = "SFX";
    const std::string name = install(event);
    Audio::play(name);
    PlayOptions options;
    options.group = "UI";
    Audio::play(name, options);
    ASSERT_EQ(starts().size(), 2u);
    EXPECT_EQ(starts()[0].group, "5fx00001");
    EXPECT_EQ(starts()[1].group, "5fx00002");
}

TEST_F(SoundEventRuntimeTest, AudioPlayOfALayeredEventHasItsVoices) {
    const std::string name = install(def(SoundEventMode::Layer, 3));
    SoundHandle handle = Audio::play(name);
    ASSERT_TRUE(handle.isValid());
    EXPECT_EQ(handle.getVoiceCount(), 3);
    handle.stop();
    EXPECT_FALSE(handle.isValid());
    EXPECT_EQ(AudioSystem::getVoiceCount(), 0u);
}

TEST_F(SoundEventRuntimeTest, AudioPlayRejectedByCooldownIsInvalid) {
    SoundEventDef event = def(SoundEventMode::Sequence, 1);
    event.cooldownMs = 1000;
    const std::string name = install(event);
    EXPECT_TRUE(Audio::play(name).isValid());
    EXPECT_FALSE(Audio::play(name).isValid());
    EXPECT_EQ(rejects("cooldown"), 1u);
}

TEST_F(SoundEventRuntimeTest, HandlePauseResume) {
    SoundHandle handle = Audio::play("c0.wav");
    step();
    const unsigned int voice = starts()[0].handle;
    handle.pause();
    step();
    EXPECT_FALSE(handle.isPlaying());
    EXPECT_TRUE(handle.isValid());
    EXPECT_TRUE(AudioSystem::getSoloud().getPause(voice));
    const double held = handle.getTime();
    run(0.1);
    EXPECT_DOUBLE_EQ(handle.getTime(), held);
    handle.resume();
    step();
    EXPECT_TRUE(handle.isPlaying());
    EXPECT_FALSE(AudioSystem::getSoloud().getPause(voice));
}

// Owner decision 2026-12-08: the editor's Pause (the scene's AudioSystem paused) holds Audio.play's
// voices with the scene's other sounds; they kept sounding, unlike the sources' one-shots
TEST_F(SoundEventRuntimeTest, AudioPlayVoicesPauseWithTheScenesAudio) {
    SoundHandle handle = Audio::play("c0.wav");
    step();
    ASSERT_EQ(starts().size(), 1u);
    const unsigned int voice = starts()[0].handle;
    AudioSystem& system = *scene->getSystem<AudioSystem>();
    system.setPaused(true);
    step();
    EXPECT_TRUE(AudioSystem::getSoloud().getPause(voice)) << "a paused scene's free voice holds";
    EXPECT_TRUE(handle.isValid());
    system.setPaused(false);
    step();
    EXPECT_FALSE(AudioSystem::getSoloud().getPause(voice)) << "and plays on when the scene does";
    EXPECT_TRUE(handle.isPlaying());
}

TEST_F(SoundEventRuntimeTest, HandleFadeOutStopsOrPausesAndPutsTheVolumeBack) {
    writeSoundEventTone(root / "assets" / "long.wav", 3.0);
    SoundHandle stopped = Audio::play("long.wav");
    step();
    stopped.fadeOut(0.1f);
    run(0.2);
    EXPECT_FALSE(stopped.isValid());

    SoundHandle paused = Audio::play("long.wav");
    step();
    paused.fadeOut(0.1f, true);
    run(0.05);
    EXPECT_LT(paused.getVolume(), 1.0f);
    run(0.15);
    EXPECT_TRUE(paused.isValid());
    EXPECT_FALSE(paused.isPlaying());
    EXPECT_FLOAT_EQ(paused.getVolume(), 1.0f);
    paused.resume();
    step();
    EXPECT_TRUE(paused.isPlaying());

    paused.fadeTo(0.25f, 0.1f);
    run(0.2);
    EXPECT_FLOAT_EQ(paused.getVolume(), 0.25f);
    EXPECT_TRUE(paused.isPlaying());
}

TEST_F(SoundEventRuntimeTest, HandleFollowsItsTargetStopsWhenDestroyedAndSettingPositionUnfollows) {
    const Entity cameraEntity = scene->createEntity();
    scene->addComponent<Transform>(cameraEntity, Transform());
    CameraComponent camera;
    camera.autoResize = false;
    scene->addComponent<CameraComponent>(cameraEntity, camera);
    scene->setCamera(cameraEntity);
    scene->getComponent<CameraComponent>(cameraEntity).worldTarget = Vector3(0, 0, -1);
    scene->getComponent<CameraComponent>(cameraEntity).steadyWorldUp = Vector3(0, 1, 0);

    writeSoundEventTone(root / "assets" / "long.wav", 3.0);
    AudioSource carrier(scene, true);
    carrier.getComponent<Transform>().worldPosition = Vector3(1, 2, 3);
    PlayOptions options;
    options.following(carrier);
    SoundHandle follows = Audio::play("long.wav", options);
    ASSERT_TRUE(follows.isValid());
    EXPECT_EQ(follows.getPosition(), Vector3(1, 2, 3));
    step();
    carrier.getComponent<Transform>().worldPosition = Vector3(4, 5, 6);
    step();
    EXPECT_EQ(follows.getPosition(), Vector3(4, 5, 6));

    // set: no longer following
    follows.setPosition(Vector3(7, 7, 7));
    carrier.getComponent<Transform>().worldPosition = Vector3(9, 9, 9);
    step();
    EXPECT_EQ(follows.getPosition(), Vector3(7, 7, 7));

    AudioSource other(scene, true);
    PlayOptions second;
    second.following(other);
    SoundHandle stopsWithIt = Audio::play("long.wav", second);
    ASSERT_TRUE(stopsWithIt.isValid());
    scene->destroyEntity(other.getEntity());
    step();
    EXPECT_FALSE(stopsWithIt.isValid());
    EXPECT_TRUE(follows.isValid());
}

// #460, #461: a free voice's distance model and Spatial Blend, as an AudioSource's 3D settings
TEST_F(SoundEventRuntimeTest, AudioPlayDistanceOptionsReachTheVoice) {
    const Entity cameraEntity = scene->createEntity();
    scene->addComponent<Transform>(cameraEntity, Transform());
    CameraComponent camera;
    camera.autoResize = false;
    camera.type = CameraType::CAMERA_PERSPECTIVE;
    scene->addComponent<CameraComponent>(cameraEntity, camera);
    scene->setCamera(cameraEntity);
    scene->getComponent<CameraComponent>(cameraEntity).worldTarget = Vector3(0, 0, -1);
    scene->getComponent<CameraComponent>(cameraEntity).steadyWorldUp = Vector3(0, 1, 0);
    writeSoundEventTone(root / "assets" / "long.wav", 3.0);
    SoLoud::Soloud& soloud = AudioSystem::getSoloud();
    auto data = [&soloud](unsigned int handle) {
        const int voice = soloud.getVoiceFromHandle_internal(handle);
        EXPECT_GE(voice, 0);
        return voice >= 0 ? soloud.m3dData[voice] : SoLoud::AudioSourceInstance3dData();
    };

    // the default: Unity's PlayClipAtPoint (inverse distance from 1 to 1000 units, rolloff 1)
    PlayOptions plain;
    plain.position = Vector3(0, 0, -10);
    ASSERT_TRUE(Audio::play("long.wav", plain).isValid());
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_TRUE(starts()[0].spatial);
    EXPECT_FLOAT_EQ(data(starts()[0].handle).m3dMinDistance, 1.0f);
    EXPECT_FLOAT_EQ(data(starts()[0].handle).m3dMaxDistance, 1000.0f);
    EXPECT_EQ(data(starts()[0].handle).m3dAttenuationModel, (unsigned int)SoLoud::AudioSource::INVERSE_DISTANCE);

    PlayOptions far;
    far.position = Vector3(0, 0, -10);
    far.minDistance = 5.0f;
    far.maxDistance = 50.0f;
    far.rolloff = 0.5f;
    far.attenuation = AudioSourceAttenuation::LINEAR_DISTANCE;
    ASSERT_TRUE(Audio::play("long.wav", far).isValid());
    ASSERT_EQ(starts().size(), 2u);
    const SoLoud::AudioSourceInstance3dData given = data(starts()[1].handle);
    EXPECT_FLOAT_EQ(given.m3dMinDistance, 5.0f);
    EXPECT_FLOAT_EQ(given.m3dMaxDistance, 50.0f);
    EXPECT_FLOAT_EQ(given.m3dAttenuationRolloff, 0.5f);
    EXPECT_EQ(given.m3dAttenuationModel, (unsigned int)SoLoud::AudioSource::LINEAR_DISTANCE);

    // an event's spatial is the base each option replaces
    SoundEventDef event = def(SoundEventMode::Sequence, 1);
    event.clips[0].clip.path = "long.wav";
    SoundEventSpatial spatial;
    spatial.minDistance = 2.0f;
    spatial.maxDistance = 30.0f;
    spatial.attenuation = AudioSourceAttenuation::EXPONENTIAL_DISTANCE;
    event.spatial = spatial;
    const std::string name = install(event);
    PlayOptions wider;
    wider.position = Vector3(0, 0, -10);
    wider.maxDistance = 100.0f;
    ASSERT_TRUE(Audio::play(name, wider).isValid());
    ASSERT_EQ(starts().size(), 3u);
    const SoLoud::AudioSourceInstance3dData merged = data(starts()[2].handle);
    EXPECT_FLOAT_EQ(merged.m3dMinDistance, 2.0f);
    EXPECT_FLOAT_EQ(merged.m3dMaxDistance, 100.0f);
    EXPECT_EQ(merged.m3dAttenuationModel, (unsigned int)SoLoud::AudioSource::EXPONENTIAL_DISTANCE);

    // Spatial Blend: 0 plays 2D at full volume; 0.5 a 2D voice at half its 3D attenuation, 1 / (1 + 9) at 10 units
    PlayOptions flat;
    flat.position = Vector3(0, 0, -10);
    flat.spatialBlend = 0.0f;
    ASSERT_TRUE(Audio::play("long.wav", flat).isValid());
    ASSERT_EQ(starts().size(), 4u);
    EXPECT_FALSE(starts()[3].spatial);
    EXPECT_FLOAT_EQ(starts()[3].gain, 1.0f);
    PlayOptions half;
    half.position = Vector3(0, 0, -10);
    half.spatialBlend = 0.5f;
    SoundHandle blended = Audio::play("long.wav", half);
    ASSERT_TRUE(blended.isValid());
    ASSERT_EQ(starts().size(), 5u);
    EXPECT_FALSE(starts()[4].spatial);
    EXPECT_NEAR(starts()[4].gain, 1.0f + (0.1f - 1.0f) * 0.5f, 1e-4);
    // it follows the listener's distance while it plays
    blended.setPosition(Vector3(0, 0, -1));
    step();
    step();
    EXPECT_NEAR(soloud.getVolume(starts()[4].handle), 1.0f, 1e-3) << "within minDistance: no attenuation";

    PlayOptions wrong;
    wrong.position = Vector3(0, 0, -10);
    wrong.minDistance = 0.0f;
    EXPECT_FALSE(Audio::play("long.wav", wrong).isValid());
    wrong.minDistance = 10.0f;
    wrong.maxDistance = 5.0f;
    EXPECT_FALSE(Audio::play("long.wav", wrong).isValid());
}

// #596: a clip entry that is another Sound Event plays that event's own pick, its draws added to the entry's
TEST_F(SoundEventRuntimeTest, ANestedEventPlaysItsOwnPickUnderTheOuterInstance) {
    SoundEventDef inner = def(SoundEventMode::Sequence, 3);
    inner.clips.erase(inner.clips.begin());
    inner.volumeMin = inner.volumeMax = -6.0f;
    install(inner, "inner.soundevent");
    SoundEventDef outer = def(SoundEventMode::Layer, 1);
    SoundEventClip nested;
    nested.clip.path = "inner.soundevent";
    nested.pitchSemitones = 12.0f;
    outer.clips.push_back(nested);
    const std::string name = install(outer, "outer.soundevent");

    SoundHandle first = Audio::play(name);
    ASSERT_TRUE(first.isValid());
    EXPECT_EQ(first.getVoiceCount(), 2);
    EXPECT_TRUE(Audio::play(name).isValid());
    ASSERT_EQ(starts().size(), 4u);
    EXPECT_EQ(starts()[0].clip, "c0.wav");
    EXPECT_EQ(starts()[1].clip, "c1.wav") << "the inner sequence's first";
    EXPECT_EQ(starts()[3].clip, "c2.wav") << "and its next: the nested event keeps its own sequence";
    EXPECT_EQ(starts()[1].instance, starts()[0].instance) << "one instance of the outer event";
    EXPECT_EQ(starts()[1].variation, 1) << "the outer entry it came from";
    EXPECT_NEAR(starts()[1].gain, std::pow(10.0f, -6.0f / 20.0f), 1e-5) << "the inner draw";
    EXPECT_FLOAT_EQ(starts()[1].pitch, 2.0f) << "the entry's +12 semitones";
    EXPECT_EQ(rejects("missing_clip"), 0u);

    // an event that names itself: that entry is skipped, the others play
    SoundEventDef looped = def(SoundEventMode::Layer, 1);
    SoundEventClip self;
    self.clip.path = "looped.soundevent";
    looped.clips.push_back(self);
    const std::string loopedName = install(looped, "looped.soundevent");
    lines.clear();
    SoundHandle once = Audio::play(loopedName);
    ASSERT_TRUE(once.isValid());
    EXPECT_EQ(once.getVoiceCount(), 1);
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_EQ(starts()[0].clip, "c0.wav");
}

TEST_F(SoundEventRuntimeTest, DelayedPlayStartsLaterHandleValidMeanwhile) {
    PlayOptions options;
    options.delay = 0.1f;
    SoundHandle handle = Audio::play("c0.wav", options);
    EXPECT_TRUE(handle.isValid());
    EXPECT_EQ(handle.getVoiceCount(), 0);
    step(0.05);
    EXPECT_TRUE(starts().empty());
    run(0.1, 0.05);
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_EQ(handle.getVoiceCount(), 1);
}

TEST_F(SoundEventRuntimeTest, NonFiniteOptionsAreRefused) {
    PlayOptions options;
    options.volume = std::nanf("");
    EXPECT_FALSE(Audio::play("c0.wav", options).isValid());
    EXPECT_TRUE(starts().empty());
    SoundHandle handle = Audio::play("c0.wav");
    handle.setVolume(std::nanf(""));
    EXPECT_FLOAT_EQ(handle.getVolume(), 1.0f);
}

TEST_F(SoundEventRuntimeTest, StopAllCountsFreeAndOneShotsNotMainVoices) {
    std::string error;
    ASSERT_TRUE(AudioMixer::loadFromText(R"({"format": "jasperengine.mixer", "version": 1, "groups": [
        {"id": "00000001", "name": "Master", "parent": null},
        {"id": "5fx00001", "name": "SFX", "parent": "00000001"},
        {"id": "5fx00011", "name": "Steps", "parent": "5fx00001"},
        {"id": "5fx00002", "name": "UI", "parent": "00000001"}]})", "m.mixer", &error)) << error;
    AudioSource music = source();
    music.loadSound("c0.wav");
    music.setOutputGroup("SFX");
    music.play();
    step();
    PlayOptions steps;
    steps.group = "Steps";
    SoundHandle step1 = Audio::play("c1.wav", steps);
    PlayOptions sfx;
    sfx.group = "SFX";
    SoundHandle sfx1 = Audio::play("c1.wav", sfx);
    PlayOptions uiGroup;
    uiGroup.group = "UI";
    SoundHandle ui1 = Audio::play("c1.wav", uiGroup);
    music.playOneShot("c2.wav");
    step();
    EXPECT_EQ(AudioSystem::getVoiceCount(), 5u);

    EXPECT_EQ(Audio::stopAll("Nothing"), 0);
    EXPECT_EQ(Audio::stopAll("SFX"), 3) << "free on SFX and below it, and the one-shot on SFX";
    EXPECT_FALSE(step1.isValid());
    EXPECT_FALSE(sfx1.isValid());
    EXPECT_TRUE(ui1.isValid());
    EXPECT_TRUE(music.isPlaying()) << "main voices are not its";
    EXPECT_EQ(Audio::stopAll(), 1);
    EXPECT_TRUE(music.isPlaying());
}

TEST_F(SoundEventRuntimeTest, CallsInsideAPhysicsCallbackDefer) {
    SoundHandle handle;
    SoundHandle before = Audio::play("c0.wav");
    {
        AudioSystem::PhysicsCallbackScope scope;
        EXPECT_TRUE(AudioSystem::isDeferringCalls());
        handle = Audio::play("c1.wav");
        EXPECT_TRUE(handle.isValid()) << "valid at once";
        EXPECT_EQ(handle.getVoiceCount(), 0);
        EXPECT_EQ(starts().size(), 1u) << "nothing started in the callback";
        before.stop();
        EXPECT_TRUE(before.isValid()) << "a stop waits too";
        EXPECT_EQ(Audio::stopAll("x"), 0);
    }
    EXPECT_FALSE(AudioSystem::isDeferringCalls());
    step();
    EXPECT_EQ(starts().size(), 2u);
    EXPECT_EQ(handle.getVoiceCount(), 1);
    EXPECT_FALSE(before.isValid());
}

TEST_F(SoundEventRuntimeTest, ADeferredPlayThatStartsNothingGoesInvalid) {
    SoundHandle handle;
    {
        AudioSystem::PhysicsCallbackScope scope;
        handle = Audio::play("gone.wav");
        EXPECT_TRUE(handle.isValid());
    }
    step();
    EXPECT_FALSE(handle.isValid());
}

TEST_F(SoundEventRuntimeTest, SceneTeardownEndsItsFreeVoices) {
    SoundHandle handle = Audio::play("c0.wav");
    ASSERT_TRUE(handle.isValid());
    scene->getSystem<AudioSystem>()->stopSceneSounds();
    EXPECT_FALSE(handle.isValid());
    EXPECT_EQ(AudioSystem::getVoiceCount(), 0u);
}

// #1071: Audio.stopAll cancels the plays still waiting on their delay by the rule it stops voices by, on the
// deterministic driver at a fixed 1/30 s: play at frame N, stopAll at N+1, then past the delay

namespace {

    class AudioStopPendingTest : public SoundEventRuntimeTest {
    protected:
        void SetUp() override {
            SoundEventRuntimeTest::SetUp();
            AudioSystem::close();
            AudioSystem::setBackend(AudioBackend::Deterministic);
            std::string error;
            ASSERT_TRUE(AudioMixer::loadFromText(R"({"format": "jasperengine.mixer", "version": 1, "groups": [
                {"id": "00000001", "name": "Master", "parent": null},
                {"id": "5fx00001", "name": "SFX", "parent": "00000001"},
                {"id": "5fx00021", "name": "Action", "parent": "5fx00001"},
                {"id": "5fx00002", "name": "UI", "parent": "00000001"}]})", "m.mixer", &error)) << error;
        }

        void TearDown() override {
            SoundEventRuntimeTest::TearDown();
            AudioSystem::setBackend(AudioBackend::Null);
        }

        void frame() {
            const double dt = 1.0 / 30.0;
            AudioMixer::update(dt, dt);
            scene->getSystem<AudioSystem>()->update(dt);
            AudioSystem::pumpDeterministic(dt);
        }

        bool started(const std::string& clip) const {
            for (const AudioVoiceLine& line : starts()) {
                if (line.clip == clip) return true;
            }
            return false;
        }

        // c0 on Action, c1 on UI, c2 on no group (Master), each 0.2 s late; true for each that started
        std::vector<bool> playThenStop(const std::string& group) {
            PlayOptions options;
            options.scene = scene;
            options.delay = 0.2f;
            options.group = "Action";
            SoundHandle action = Audio::play("c0.wav", options);
            options.group = "UI";
            SoundHandle ui = Audio::play("c1.wav", options);
            options.group = "";
            SoundHandle master = Audio::play("c2.wav", options);
            frame();
            Audio::stopAll(group);
            const std::vector<bool> validAfterStop = {action.isValid(), ui.isValid(), master.isValid()};
            for (int i = 0; i < 10; i++) frame();
            const std::vector<bool> out = {started("c0.wav"), started("c1.wav"), started("c2.wav")};
            for (size_t i = 0; i < out.size(); i++) {
                EXPECT_EQ(validAfterStop[i], out[i]) << "the handle of play " << i << " says what happens to it";
            }
            return out;
        }
    };

}

TEST_F(AudioStopPendingTest, StopAllOfTheGroupCancelsItsWaitingPlay) {
    ASSERT_TRUE(AudioSystem::init());
    EXPECT_EQ(playThenStop("Action"), (std::vector<bool>{false, true, true})) << "Action, UI, Master";
}

TEST_F(AudioStopPendingTest, StopAllOfAnAncestorGroupCancelsTheWaitingPlayBelowIt) {
    ASSERT_TRUE(AudioSystem::init());
    EXPECT_EQ(playThenStop("SFX"), (std::vector<bool>{false, true, true})) << "Action, UI, Master";
}

TEST_F(AudioStopPendingTest, StopAllOfMasterOrOfNoGroupCancelsEveryWaitingPlay) {
    ASSERT_TRUE(AudioSystem::init());
    EXPECT_EQ(playThenStop("Master"), (std::vector<bool>{false, false, false})) << "Action, UI, Master";
    lines.clear();
    EXPECT_EQ(playThenStop(""), (std::vector<bool>{false, false, false})) << "Action, UI, Master";
}

TEST_F(AudioStopPendingTest, StopAllCancelsAWaitingPlayBeforeTheOutputOpens) {
    ASSERT_FALSE(AudioSystem::isInited()) << "the waiting plays are the first sounds";
    EXPECT_EQ(playThenStop("Action"), (std::vector<bool>{false, true, true})) << "Action, UI, Master";
}

// a source's one-shot is one of stopAll's voices before it starts too: played this frame before the audio
// update, its clip still loading, or a trigger queued
TEST_F(AudioStopPendingTest, StopAllDropsASourcesOneShotQueuedBeforeTheAudioUpdate) {
    AudioSource action = source();
    action.loadSound("c3.wav");
    action.setOutputGroup("Action");
    AudioSource ui = source();
    ui.loadSound("c3.wav");
    ui.setOutputGroup("UI");
    frame();
    action.playOneShot("c0.wav");
    ui.playOneShot("c1.wav");
    Audio::stopAll("SFX");
    for (int i = 0; i < 3; i++) frame();
    EXPECT_FALSE(started("c0.wav")) << "on Action, below SFX";
    EXPECT_TRUE(started("c1.wav")) << "on UI";
}

TEST_F(AudioStopPendingTest, StopAllDropsAOneShotWhoseClipIsStillLoading) {
    AudioSource action = source();
    action.loadSound("c3.wav");
    action.setOutputGroup("Action");
    frame();
    // what a one-shot holds when an earlier frame found its clip still loading
    AudioPendingOneShot waited;
    waited.filename = "c0.wav";
    waited.waited = 0.05;
    action.getComponent<AudioSourceComponent>().pendingOneShots.push_back(waited);
    Audio::stopAll("Action");
    for (int i = 0; i < 3; i++) frame();
    EXPECT_FALSE(started("c0.wav"));
}

TEST_F(AudioStopPendingTest, StopAllDropsATriggerQueuedBeforeTheAudioUpdate) {
    const auto clicked = [this](const std::string& clip, const std::string& group) {
        AudioSource sound = source();
        sound.loadSound(clip);
        sound.setOutputGroup(group);
        scene->addComponent<UIComponent>(sound.getEntity(), UIComponent());
        sound.setPlayOn(AudioPlayOn_UIClick);
        return sound;
    };
    AudioSource action = clicked("c0.wav", "Action");
    AudioSource ui = clicked("c1.wav", "UI");
    frame();
    scene->getComponent<UIComponent>(action.getEntity()).onClick.call(1.0f, 2.0f);
    scene->getComponent<UIComponent>(ui.getEntity()).onClick.call(1.0f, 2.0f);
    Audio::stopAll("Action");
    for (int i = 0; i < 3; i++) frame();
    EXPECT_FALSE(started("c0.wav")) << "on Action";
    EXPECT_TRUE(started("c1.wav")) << "on UI";
}


// ---- S104 (docs/specs/S104-audio-listener-occlusion-reverb.md): the Audio Listener, Audio Reverb Zones, occlusion

namespace {

    class AudioSpatialTest : public SoundEventRuntimeTest {
    protected:
        Entity camera = NULL_ENTITY;

        void SetUp() override {
            SoundEventRuntimeTest::SetUp();
            camera = at(Vector3(0, 0, 0));
            CameraComponent component;
            component.autoResize = false;
            component.type = CameraType::CAMERA_PERSPECTIVE;
            scene->addComponent<CameraComponent>(camera, component);
            scene->setCamera(camera);
            scene->getComponent<CameraComponent>(camera).worldTarget = Vector3(0, 0, -1);
            scene->getComponent<CameraComponent>(camera).steadyWorldUp = Vector3(0, 1, 0);
            writeSoundEventTone(root / "assets" / "long.wav", 3.0);
        }

        Entity at(const Vector3& position) {
            const Entity entity = scene->createEntity();
            Transform transform;
            transform.position = position;
            transform.worldPosition = position;
            scene->addComponent<Transform>(entity, transform);
            return entity;
        }

        Vector3 soloudListener() const {
            const SoLoud::Soloud& soloud = AudioSystem::getSoloud();
            return Vector3(soloud.m3dPosition[0], soloud.m3dPosition[1], soloud.m3dPosition[2]);
        }
    };

}

// R1: an Audio Listener hears instead of the camera; without it the camera does again
TEST_F(AudioSpatialTest, AnAudioListenerHearsInsteadOfTheCamera) {
    const Entity player = at(Vector3(5, 0, 0));
    scene->addComponent<AudioListenerComponent>(player, AudioListenerComponent());
    PlayOptions options;
    options.position = Vector3(5, 0, -3);
    ASSERT_TRUE(Audio::play("long.wav", options).isValid());
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_TRUE(starts()[0].spatial);
    step();
    EXPECT_EQ(soloudListener(), Vector3(5, 0, 0));
    AudioSystem::ListenerStatus status = AudioSystem::getListenerStatus();
    EXPECT_TRUE(status.component);
    EXPECT_EQ(status.entity, player);

    scene->getComponent<AudioListenerComponent>(player).enabled = false;
    step();
    EXPECT_EQ(soloudListener(), Vector3(0, 0, 0)) << "a disabled listener: the camera hears";
    status = AudioSystem::getListenerStatus();
    EXPECT_FALSE(status.component);
    EXPECT_EQ(status.entity, camera);
}

// R3: the strongest zone sets its group's Reverb by the listener's distance; leaving puts the mixer's values back
TEST_F(AudioSpatialTest, AReverbZoneSetsItsGroupsReverbByTheListenersDistance) {
    std::string error;
    ASSERT_TRUE(AudioMixer::loadFromText(R"({"format": "jasperengine.mixer", "version": 1, "groups": [
        {"id": "00000001", "name": "Master", "parent": null},
        {"id": "5fx00001", "name": "SFX", "parent": "00000001", "effects": [{"id": "e0000001", "type": "reverb", "wet": 0}]}]})",
                                          "m.mixer", &error)) << error;
    ASSERT_TRUE(Audio::play("long.wav").isValid());
    const Entity cave = at(Vector3(0, 0, -12));
    AudioReverbZoneComponent zone;
    zone.minDistance = 10.0f;
    zone.maxDistance = 15.0f;
    zone.outputGroup = "SFX";
    zone.wet = 0.5f;
    zone.roomSize = 0.9f;
    scene->addComponent<AudioReverbZoneComponent>(cave, zone);
    run(0.1);
    float wet = -1.0f;
    float room = -1.0f;
    ASSERT_TRUE(AudioMixer::getTarget("e0000001/wet", wet));
    ASSERT_TRUE(AudioMixer::getTarget("e0000001/roomSize", room));
    EXPECT_NEAR(wet, 0.5f * (1.0f - 2.0f / 5.0f), 1e-4) << "12 units: weight 0.6";
    EXPECT_NEAR(room, 0.9f, 1e-4);
    const AudioSystem::ReverbZoneStatus status = AudioSystem::getReverbZoneStatus();
    EXPECT_EQ(status.entity, cave);
    EXPECT_NEAR(status.weight, 0.6f, 1e-4);
    EXPECT_TRUE(status.hasReverb);

    scene->getComponent<Transform>(cave).worldPosition = Vector3(0, 0, -100);
    run(0.1);
    EXPECT_FALSE(AudioMixer::isTargetOverridden("e0000001/wet")) << "outside every zone the mixer's value is back";
    ASSERT_TRUE(AudioMixer::getTarget("e0000001/wet", wet));
    EXPECT_FLOAT_EQ(wet, 0.0f);
    EXPECT_EQ(AudioSystem::getReverbZoneStatus().entity, NULL_ENTITY);
}

#ifdef JASPERENGINE_PHYSICS_3D
// R4, R5: a collider between the listener and the source lowers its volume and its Low Pass cutoff; gone, they come back
TEST_F(AudioSpatialTest, AColliderBetweenListenerAndSourceOccludesIt) {
    AudioSource source(scene, true);
    source.getComponent<Transform>().worldPosition = Vector3(0, 0, -10);
    AudioSourceComponent& audio = source.getComponent<AudioSourceComponent>();
    audio.occlusion = true;
    audio.occlusionVolume = 0.5f;
    audio.occlusionCutoff = 800.0f;
    AudioSourceEffectDef lowpass;
    lowpass.type = "lowpass";
    lowpass.params["cutoff"] = 22000.0f;
    audio.effects.push_back(lowpass);
    source.loadSound("long.wav");
    source.setLooping(true);
    source.play();
    step();
    const unsigned int handle = source.getComponent<AudioSourceComponent>().handle;
    ASSERT_NE(handle, 0u);
    SoLoud::Soloud& soloud = AudioSystem::getSoloud();
    // open: the Low Pass at its top cutoff (22000 Hz, held below the clip's Nyquist by the filter)
    const float open = soloud.getFilterParameter(handle, 0, 2);
    EXPECT_GT(open, 15000.0f) << "on the effect chain though open";

    const Entity wall = at(Vector3(0, 0, -5));
    RigidbodyComponent body;
    body.type = BodyType::STATIC;
    Collider3D box;
    box.type = Collider3DType::BOX;
    box.width = box.height = box.depth = 2.0f;
    body.colliders = {box};
    scene->addComponent<RigidbodyComponent>(wall, body);
    scene->fixedUpdate(0.02f);
    run(0.5);
    const AudioSourceComponent& occluded = source.getComponent<AudioSourceComponent>();
    EXPECT_FLOAT_EQ(occluded.occlusionAmount, 1.0f);
    EXPECT_NEAR(soloud.getVolume(handle), 0.5f, 1e-3);
    EXPECT_NEAR(soloud.getFilterParameter(handle, 0, 2), 800.0f, 1.0f);

    scene->destroyEntity(wall);
    scene->fixedUpdate(0.02f);
    run(0.5);
    EXPECT_FLOAT_EQ(source.getComponent<AudioSourceComponent>().occlusionAmount, 0.0f);
    EXPECT_NEAR(soloud.getVolume(handle), 1.0f, 1e-3);
    EXPECT_NEAR(soloud.getFilterParameter(handle, 0, 2), open, 1.0f);
}
#endif


// ---- docs/specs/ambience-zones.md: scattered Sound Events (AC2-AC5) and Ambience Zones (AC6-AC11)

namespace {

    class AudioScatterTest : public AudioSpatialTest {
    protected:
        // a scattered event of `clips` clips of c<i>.wav (or `clip`), installed as `name`
        std::string scattered(const std::string& name, SoundEventScatter scatter, SoundEventMode mode = SoundEventMode::Sequence, int clips = 1,
                              const std::string& clip = "") {
            SoundEventDef event = def(mode, clips);
            if (!clip.empty()) event.clips[0].clip.path = clip;
            event.scatter = scatter;
            return install(event, name);
        }

        std::vector<AudioVoiceLine> scatterStarts() const {
            std::vector<AudioVoiceLine> out;
            for (const AudioVoiceLine& line : starts()) {
                if (line.scatter) out.push_back(line);
            }
            return out;
        }
    };

}

// AC2: no voice at the start; each fire after its drawn interval (game time) until stop()
TEST_F(AudioScatterTest, FiresAtDrawnIntervalsUntilStopped) {
    const SoundEventScatter scatter{0.3f, 0.7f, 5.0f, 6.0f, 0.0f, 1.0f};
    const std::string name = scattered("birds.soundevent", scatter);
    SoundHandle handle = Audio::play(name);
    ASSERT_TRUE(handle.isValid());
    EXPECT_TRUE(handle.isPlaying());
    EXPECT_TRUE(starts().empty()) << "the first fire waits its interval";
    const std::string key = SoundEventLibrary::find(name)->key;
    const uint64_t seed = AudioSystem::getSoundEventSeed();
    std::vector<double> fires;
    double at = 0.0;
    for (uint64_t i = 0; i < 16; i++) {
        at += drawScatter(scatter, seed, key, i).interval;
        fires.push_back(at);
    }
    double elapsed = 0.0;
    for (int frame = 0; frame < 150; frame++) {
        step(0.02);
        elapsed += 0.02;
        const size_t due = (size_t)std::count_if(fires.begin(), fires.end(), [&](double t) { return t <= elapsed; });
        ASSERT_EQ(scatterStarts().size(), due) << "at " << elapsed;
        EXPECT_TRUE(handle.isValid()) << "valid between fires";
    }
    ASSERT_GE(scatterStarts().size(), 4u);
    for (const AudioVoiceLine& line : scatterStarts()) {
        EXPECT_STREQ(line.owner, "free");
        EXPECT_EQ(line.eventPath, name);
        EXPECT_TRUE(line.spatial);
    }
    handle.stop();
    EXPECT_FALSE(handle.isValid());
    const size_t before = starts().size();
    run(2.0);
    EXPECT_EQ(starts().size(), before) << "stopped: no more fires";
}

// AC2: the same seed gives the same fires (times, places, picks), and drawScatter gives them
TEST_F(AudioScatterTest, RepeatsUnderTheSeed) {
    const SoundEventScatter scatter{0.2f, 0.4f, 3.0f, 8.0f, -1.0f, 2.0f};
    const std::string name = scattered("drips.soundevent", scatter, SoundEventMode::Random, 4);
    auto record = [&]() {
        lines.clear();
        SoundHandle handle = Audio::play(name);
        std::vector<std::pair<int, Vector3>> fired;
        std::vector<size_t> frames;
        for (int frame = 0; frame < 100; frame++) {
            const size_t count = scatterStarts().size();
            step(0.02);
            for (size_t i = count; i < scatterStarts().size(); i++) frames.push_back((size_t)frame);
        }
        for (const AudioVoiceLine& line : scatterStarts()) fired.push_back({line.variation, line.position});
        handle.stop();
        return std::make_pair(fired, frames);
    };
    const auto first = record();
    ASSERT_GE(first.first.size(), 5u);
    // the first fire's place: draw 0 round the camera at the origin, Y up
    const SoundEventScatterDraw draw = drawScatter(scatter, AudioSystem::getSoundEventSeed(), SoundEventLibrary::find(name)->key, 0);
    const Vector3 expected((float)(draw.radius * std::cos(draw.angle)), (float)draw.height, (float)(draw.radius * std::sin(draw.angle)));
    EXPECT_NEAR((first.first[0].second - expected).length(), 0.0f, 1e-3f);
    AudioSystem::resetSoundEventRuntime();
    const auto second = record();
    EXPECT_EQ(first.second, second.second) << "the same frames";
    ASSERT_EQ(first.first.size(), second.first.size());
    for (size_t i = 0; i < first.first.size(); i++) {
        EXPECT_EQ(first.first[i].first, second.first[i].first) << i;
        EXPECT_NEAR((first.first[i].second - second.first[i].second).length(), 0.0f, 1e-4f) << i;
    }
}

// AC2: scatter composes with the pick modes: a shuffle bag of 4 over 8 fires
TEST_F(AudioScatterTest, ComposesWithShuffle) {
    const std::string name = scattered("shuffled.soundevent", SoundEventScatter{0.1f, 0.1f, 1.0f, 2.0f, 0.0f, 0.0f}, SoundEventMode::Shuffle, 4);
    SoundHandle handle = Audio::play(name);
    run(0.81);
    const auto fired = scatterStarts();
    ASSERT_EQ(fired.size(), 8u);
    std::map<int, int> counts;
    for (const AudioVoiceLine& line : fired) counts[line.variation]++;
    for (int clip = 0; clip < 4; clip++) EXPECT_EQ(counts[clip], 2) << clip;
    handle.stop();
}

// AC3: a fire inside the cooldown or over the instance limit is rejected; the emitter goes on
TEST_F(AudioScatterTest, RespectsCooldownAndInstanceLimit) {
    SoundEventDef cooled = def(SoundEventMode::Sequence, 1);
    cooled.scatter = SoundEventScatter{0.2f, 0.2f, 1.0f, 1.0f, 0.0f, 0.0f};
    cooled.cooldownMs = 500.0f;
    SoundHandle first = Audio::play(install(cooled, "cooled.soundevent"));
    run(1.25);
    EXPECT_GE(rejects("cooldown"), 2u);
    EXPECT_GE(scatterStarts().size(), 2u) << "it fires again after the cooldown";
    EXPECT_TRUE(first.isValid());
    first.stop();

    lines.clear();
    SoundEventDef limited = def(SoundEventMode::Sequence, 1);
    limited.clips[0].clip.path = "long.wav";
    limited.scatter = SoundEventScatter{0.2f, 0.2f, 1.0f, 1.0f, 0.0f, 0.0f};
    limited.maxInstances = 1;
    limited.steal = AudioStealPolicy::None;
    SoundHandle second = Audio::play(install(limited, "limited.soundevent"));
    run(1.05);
    EXPECT_EQ(scatterStarts().size(), 1u) << "the first fire's 3 s clip still plays";
    EXPECT_GE(rejects("instance_limit"), 3u);
    EXPECT_TRUE(second.isValid());
    second.stop();
}

// AC4: round an Audio Listener, in the horizontal plane with Y up
TEST_F(AudioScatterTest, PlacesRoundTheListenerIn3D) {
    const Entity player = at(Vector3(4, 2, -3));
    scene->addComponent<AudioListenerComponent>(player, AudioListenerComponent());
    SoundHandle handle = Audio::play(scattered("round.soundevent", SoundEventScatter{0.1f, 0.2f, 5.0f, 7.0f, 1.0f, 3.0f}));
    run(2.0);
    const auto fired = scatterStarts();
    ASSERT_GE(fired.size(), 8u);
    for (const AudioVoiceLine& line : fired) {
        const Vector3 offset = line.position - Vector3(4, 2, -3);
        const float horizontal = std::sqrt(offset.x * offset.x + offset.z * offset.z);
        EXPECT_GE(horizontal, 5.0f - 1e-3f);
        EXPECT_LE(horizontal, 7.0f + 1e-3f);
        EXPECT_GE(offset.y, 1.0f - 1e-3f);
        EXPECT_LE(offset.y, 3.0f + 1e-3f);
        EXPECT_TRUE(line.spatial);
    }
    handle.stop();
}

// AC4: under an orthographic camera (a 2D scene) in the XY plane, at the listener's z
TEST_F(AudioScatterTest, ScattersInXYUnderAnOrthographicCamera) {
    scene->getComponent<CameraComponent>(camera).type = CameraType::CAMERA_ORTHO;
    SoundHandle handle = Audio::play(scattered("flat.soundevent", SoundEventScatter{0.1f, 0.2f, 50.0f, 60.0f, 5.0f, 9.0f}));
    run(2.0);
    const Vector3 listener = AudioSystem::getListenerStatus().position;
    EXPECT_FALSE(AudioSystem::getListenerStatus().perspective);
    const auto fired = scatterStarts();
    ASSERT_GE(fired.size(), 8u);
    for (const AudioVoiceLine& line : fired) {
        const Vector3 offset = line.position - listener;
        EXPECT_NEAR(offset.z, 0.0f, 1e-3f) << "height is not used in 2D";
        const float planar = std::sqrt(offset.x * offset.x + offset.y * offset.y);
        EXPECT_GE(planar, 50.0f - 1e-2f);
        EXPECT_LE(planar, 60.0f + 1e-2f);
    }
    handle.stop();
}

// AC5: an Audio Source plays one pick of a scattered event, warned once per event
TEST_F(AudioScatterTest, AnAudioSourcePlaysOnePickAndWarnsOnce) {
    const std::string name = scattered("source.soundevent", SoundEventScatter{0.1f, 0.1f, 1.0f, 2.0f, 0.0f, 0.0f});
    const uint64_t logged = Log::getLastId();
    AudioSource sound = source(name);
    sound.play();
    step();
    run(1.0);
    ASSERT_EQ(starts().size(), 1u);
    EXPECT_STREQ(starts()[0].owner, "main");
    EXPECT_FALSE(starts()[0].scatter);
    sound.playOneShot(name);
    step();
    EXPECT_EQ(starts().size(), 2u);
    size_t warned = 0;
    for (const LogEntry& entry : Log::getEntries(0, logLevelBit(LogLevel::Warn), logged)) {
        if (entry.message.find("scatters") != std::string::npos) warned++;
    }
    EXPECT_EQ(warned, 1u);
}

namespace {

    class AmbienceZoneTest : public AudioSpatialTest {
    protected:
        Entity player = NULL_ENTITY;

        void SetUp() override {
            AudioSpatialTest::SetUp();
            player = at(Vector3(0, 0, 0));
            scene->addComponent<AudioListenerComponent>(player, AudioListenerComponent());
        }

        // a looping bed of long.wav, installed as `name`
        std::string bed(const std::string& name) {
            SoundEventDef event = def(SoundEventMode::Sequence, 1);
            event.clips[0].clip.path = "long.wav";
            event.loop = true;
            return install(event, name);
        }

        Entity zone(const Vector3& position, float radius, int priority, const std::vector<std::string>& events, float fade = 0.5f,
                    const std::string& snapshot = "") {
            const Entity entity = at(position);
            AmbienceZoneComponent component;
            component.radius = radius;
            component.priority = priority;
            component.fadeTime = fade;
            component.snapshot = snapshot;
            for (const std::string& name : events) component.events.push_back(AssetRef(name));
            scene->addComponent<AmbienceZoneComponent>(entity, component);
            return entity;
        }

        void moveListener(const Vector3& position) {
            scene->getComponent<Transform>(player).worldPosition = position;
        }

        std::vector<AudioVoiceLine> ambienceStarts(const std::string& event = "") const {
            std::vector<AudioVoiceLine> out;
            for (const AudioVoiceLine& line : starts()) {
                if (std::string(line.owner) == "ambience" && (event.empty() || line.eventPath == event)) out.push_back(line);
            }
            return out;
        }

        const Ambience::EventStatus* eventStatus(const Ambience::Status& status, const std::string& event) const {
            for (const Ambience::EventStatus& entry : status.events) {
                if (entry.event == event) return &entry;
            }
            return nullptr;
        }

        void loadSnapshots() {
            std::string error;
            ASSERT_TRUE(AudioMixer::loadFromText(R"({"format": "jasperengine.mixer", "version": 1, "groups": [
                {"id": "00000001", "name": "Master", "parent": null}],
                "snapshots": [{"name": "Default", "values": {"00000001/volume": 0}}, {"name": "Cave", "values": {"00000001/volume": -6}},
                              {"name": "Combat", "values": {"00000001/volume": -3}}],
                "startSnapshot": "Default"})", "m.mixer", &error)) << error;
        }
    };

}

// AC10 (R13): no Ambience Zone, no override: nothing runs, nothing plays, the mixer is left alone
TEST_F(AmbienceZoneTest, NoZoneNothingRuns) {
    loadSnapshots();
    run(0.3);
    EXPECT_FALSE(Ambience::status().running);
    EXPECT_TRUE(lines.empty());
    EXPECT_EQ(AudioMixer::getCurrentSnapshot(), "Default");
    EXPECT_EQ(AudioSystem::getVoiceCount(), 0u);
}

// AC6 (R8): a sphere by its radius times the largest scale; a box in its turned, scaled frame
TEST_F(AmbienceZoneTest, SphereAndRotatedScaledBoxHoldTheListener) {
    const Entity sphere = zone(Vector3(0, 0, -1.5f), 2.0f, 0, {});
    step();
    EXPECT_EQ(Ambience::status().zone, sphere);
    scene->getComponent<Transform>(sphere).worldScale = Vector3(0.5f, 0.5f, 0.5f);
    step();
    EXPECT_EQ(Ambience::status().zone, NULL_ENTITY) << "radius 1 at 1.5";
    scene->getComponent<Transform>(sphere).worldScale = Vector3(0.5f, 0.8f, 0.5f);
    step();
    EXPECT_EQ(Ambience::status().zone, sphere) << "the largest scale: 1.6";
    scene->removeComponent<AmbienceZoneComponent>(sphere);

    const Entity box = at(Vector3(3, 0, 0));
    AmbienceZoneComponent component;
    component.shape = AmbienceZoneShape::BOX;
    component.size = Vector3(2, 2, 10);
    scene->addComponent<AmbienceZoneComponent>(box, component);
    step();
    EXPECT_EQ(Ambience::status().zone, NULL_ENTITY) << "3 along x, half width 1";
    scene->getComponent<Transform>(box).worldRotation = Quaternion(90.0f, Vector3(0, 1, 0));
    step();
    EXPECT_EQ(Ambience::status().zone, box) << "turned: x runs along its 10 long side";
    scene->getComponent<Transform>(box).worldScale = Vector3(1, 1, 0.5f);
    step();
    EXPECT_EQ(Ambience::status().zone, NULL_ENTITY) << "scaled to 5: half 2.5 < 3";
}

// AC6 (R8): a 2D scene (an orthographic listener) tests in XY: the z of the zone does not count
TEST_F(AmbienceZoneTest, TwoDZonesTestInXY) {
    scene->removeComponent<AudioListenerComponent>(player);
    scene->getComponent<CameraComponent>(camera).type = CameraType::CAMERA_ORTHO;
    step();
    const Vector3 listener = AudioSystem::getListenerStatus().position;
    const Entity flat = zone(listener + Vector3(1.0f, 1.0f, 100.0f), 2.0f, 0, {});
    step();
    EXPECT_EQ(Ambience::status().zone, flat);
    scene->getComponent<Transform>(flat).worldPosition = listener + Vector3(3.0f, 0.0f, 0.0f);
    step();
    EXPECT_EQ(Ambience::status().zone, NULL_ENTITY);
}

// AC7 (R9): the highest priority wins, the nearest on a tie; the others say why
TEST_F(AmbienceZoneTest, HighestPriorityWinsNearestOnATie) {
    const Entity near = zone(Vector3(0, 0, -1), 10.0f, 0, {});
    const Entity far = zone(Vector3(0, 0, -5), 10.0f, 1, {});
    step();
    Ambience::Status status = Ambience::status();
    EXPECT_EQ(status.zone, far);
    ASSERT_EQ(status.candidates.size(), 1u);
    EXPECT_EQ(status.candidates[0].zone, near);
    EXPECT_STREQ(Ambience::reasonName(status.candidates[0].reason), "lower_priority");
    scene->getComponent<AmbienceZoneComponent>(far).priority = 0;
    step();
    status = Ambience::status();
    EXPECT_EQ(status.zone, near);
    ASSERT_EQ(status.candidates.size(), 1u);
    EXPECT_EQ(status.candidates[0].zone, far);
    EXPECT_STREQ(Ambience::reasonName(status.candidates[0].reason), "farther");
    scene->getComponent<AmbienceZoneComponent>(near).enabled = false;
    step();
    EXPECT_EQ(Ambience::status().zone, far) << "a disabled zone does not count";
}

#ifdef JASPERENGINE_PHYSICS_3D
// AC7 (R9): a zone that needs line of sight is passed over while a collider blocks its centre
TEST_F(AmbienceZoneTest, LineOfSightSkipsABlockedZone) {
    const Entity cave = zone(Vector3(0, 0, -10), 20.0f, 5, {});
    scene->getComponent<AmbienceZoneComponent>(cave).requireLineOfSight = true;
    const Entity open = zone(Vector3(0, 0, 0), 20.0f, 0, {});
    const Entity wall = at(Vector3(0, 0, -5));
    RigidbodyComponent body;
    body.type = BodyType::STATIC;
    Collider3D box;
    box.type = Collider3DType::BOX;
    box.width = box.height = box.depth = 2.0f;
    body.colliders = {box};
    scene->addComponent<RigidbodyComponent>(wall, body);
    scene->fixedUpdate(0.02f);
    step();
    Ambience::Status status = Ambience::status();
    EXPECT_EQ(status.zone, open);
    ASSERT_EQ(status.candidates.size(), 1u);
    EXPECT_EQ(status.candidates[0].zone, cave);
    EXPECT_STREQ(Ambience::reasonName(status.candidates[0].reason), "no_line_of_sight");

    scene->destroyEntity(wall);
    scene->fixedUpdate(0.02f);
    run(0.5);
    EXPECT_EQ(Ambience::status().zone, cave) << "the next ray, within 0.5 s, sees it";
}
#endif

// AC8 (R10, R11): A {b1, b2} -> B {b2, b3}: b2 keeps its voice, b1 fades out and stops, b3 fades in;
// the snapshot moves to B's
TEST_F(AmbienceZoneTest, CrossfadeKeepsASharedEventsVoice) {
    loadSnapshots();
    const std::string b1 = bed("b1.soundevent"), b2 = bed("b2.soundevent"), b3 = bed("b3.soundevent");
    zone(Vector3(0, 0, 0), 5.0f, 0, {b1, b2}, 0.5f);
    const Entity b = zone(Vector3(100, 0, 0), 5.0f, 0, {b2, b3}, 0.5f, "Cave");
    run(0.6);
    ASSERT_EQ(ambienceStarts(b1).size(), 1u);
    ASSERT_EQ(ambienceStarts(b2).size(), 1u);
    EXPECT_STREQ(ambienceStarts(b1)[0].cause, "ambience");
    const unsigned int kept = ambienceStarts(b2)[0].handle;
    const Ambience::Status inA = Ambience::status();
    ASSERT_NE(eventStatus(inA, b1), nullptr);
    EXPECT_NEAR(eventStatus(inA, b1)->volume, 1.0f, 1e-3f) << "faded in over 0.5 s";

    moveListener(Vector3(100, 0, 0));
    step();
    const Ambience::Status switching = Ambience::status();
    EXPECT_EQ(switching.zone, b);
    EXPECT_TRUE(switching.fading);
    ASSERT_NE(eventStatus(switching, b1), nullptr);
    EXPECT_STREQ(Ambience::stateName(eventStatus(switching, b1)->state), "out");
    ASSERT_NE(eventStatus(switching, b3), nullptr);
    EXPECT_STREQ(Ambience::stateName(eventStatus(switching, b3)->state), "in");
    ASSERT_NE(eventStatus(switching, b2), nullptr);
    EXPECT_STREQ(Ambience::stateName(eventStatus(switching, b2)->state), "playing");

    run(0.7);
    EXPECT_EQ(ambienceStarts(b2).size(), 1u) << "b2 kept its voice";
    for (const AudioVoiceLine& line : of(AudioVoiceLine::Kind::Stop)) EXPECT_NE(line.handle, kept) << "b2 never stopped";
    const auto stopped = of(AudioVoiceLine::Kind::Stop, "fade_out");
    ASSERT_EQ(stopped.size(), 1u);
    EXPECT_EQ(stopped[0].handle, ambienceStarts(b1)[0].handle);
    ASSERT_EQ(ambienceStarts(b3).size(), 1u);
    const Ambience::Status inB = Ambience::status();
    EXPECT_FALSE(inB.fading);
    EXPECT_EQ(eventStatus(inB, b1), nullptr);
    ASSERT_NE(eventStatus(inB, b3), nullptr);
    EXPECT_NEAR(eventStatus(inB, b3)->volume, 1.0f, 1e-3f);
    EXPECT_EQ(AudioMixer::getCurrentSnapshot(), "Cave");
    EXPECT_EQ(inB.snapshot, "Cave");
}

// AC9 (R12): out of every zone the ambience fades out and the snapshot before it comes back
TEST_F(AmbienceZoneTest, LeavingEveryZoneFadesOutAndRevertsTheSnapshot) {
    loadSnapshots();
    const std::string b1 = bed("b1.soundevent");
    const Entity cave = zone(Vector3(0, 0, 0), 5.0f, 0, {b1}, 0.4f, "Cave");
    run(0.5);
    EXPECT_EQ(AudioMixer::getCurrentSnapshot(), "Cave");
    ASSERT_EQ(ambienceStarts(b1).size(), 1u);
    moveListener(Vector3(50, 0, 0));
    run(0.6);
    EXPECT_EQ(of(AudioVoiceLine::Kind::Stop, "fade_out").size(), 1u);
    EXPECT_EQ(AudioSystem::getVoiceCount(), 0u);
    EXPECT_EQ(AudioMixer::getCurrentSnapshot(), "Default");
    scene->removeComponent<AmbienceZoneComponent>(cave);
    run(0.1);
    EXPECT_FALSE(Ambience::status().running) << "no zone and nothing playing: the pass is idle again";
}

// AC9 (R12): a script's own transition since the zone's is kept
TEST_F(AmbienceZoneTest, AScriptsOwnSnapshotIsKept) {
    loadSnapshots();
    zone(Vector3(0, 0, 0), 5.0f, 0, {}, 0.2f, "Cave");
    run(0.3);
    EXPECT_EQ(AudioMixer::getCurrentSnapshot(), "Cave");
    ASSERT_TRUE(AudioMixer::transitionTo("Combat", 0.0f));
    moveListener(Vector3(50, 0, 0));
    run(0.3);
    EXPECT_EQ(AudioMixer::getCurrentSnapshot(), "Combat");
}

// AC11 (R14): an override replaces the zones' choice, crossfaded, until it is cleared
TEST_F(AmbienceZoneTest, AnOverrideReplacesTheZonesUntilCleared) {
    const std::string b1 = bed("b1.soundevent"), b3 = bed("b3.soundevent");
    const Entity forest = zone(Vector3(0, 0, 0), 5.0f, 0, {b1}, 0.3f);
    run(0.4);
    Ambience::setOverride({b3}, "", 0.2f);
    run(0.4);
    Ambience::Status status = Ambience::status();
    EXPECT_TRUE(status.override);
    EXPECT_EQ(status.zone, NULL_ENTITY);
    ASSERT_EQ(status.candidates.size(), 1u);
    EXPECT_EQ(status.candidates[0].zone, forest);
    EXPECT_STREQ(Ambience::reasonName(status.candidates[0].reason), "overridden");
    EXPECT_EQ(eventStatus(status, b1), nullptr) << "faded out";
    ASSERT_NE(eventStatus(status, b3), nullptr);
    EXPECT_EQ(ambienceStarts(b3).size(), 1u);

    Ambience::clearOverride(-1.0f);
    run(0.5);
    status = Ambience::status();
    EXPECT_FALSE(status.override);
    EXPECT_EQ(status.zone, forest);
    EXPECT_EQ(eventStatus(status, b3), nullptr);
    ASSERT_NE(eventStatus(status, b1), nullptr);
    EXPECT_EQ(ambienceStarts(b1).size(), 2u) << "it starts again when the zone plays again";
}

// R10: a zone's scattered event scatters, owned by the ambience; an event that does not resolve is missing
TEST_F(AmbienceZoneTest, AZonesScatteredEventScattersAndAMissingOneIsReported) {
    SoundEventDef birds = def(SoundEventMode::Sequence, 1);
    birds.scatter = SoundEventScatter{0.1f, 0.2f, 3.0f, 4.0f, 0.0f, 0.0f};
    const std::string name = install(birds, "birds.soundevent");
    zone(Vector3(0, 0, 0), 5.0f, 0, {name, "gone.soundevent"}, 0.0f);
    run(1.0);
    std::vector<AudioVoiceLine> fired;
    for (const AudioVoiceLine& line : ambienceStarts(name)) {
        if (line.scatter) fired.push_back(line);
    }
    EXPECT_GE(fired.size(), 4u);
    const Ambience::Status status = Ambience::status();
    ASSERT_NE(eventStatus(status, name), nullptr);
    EXPECT_TRUE(eventStatus(status, name)->scatter);
    ASSERT_NE(eventStatus(status, "gone.soundevent"), nullptr);
    EXPECT_STREQ(Ambience::stateName(eventStatus(status, "gone.soundevent")->state), "missing");
}


// ---- the review's cases (ambience-zones.md R2-R5, R10-R14): handles, frame rates, restarts, teardown

namespace {

    // what a fire was: started or rejected (and why), its pick, its place
    struct ScatterFire {
        AudioVoiceLine::Kind kind;
        std::string reason;
        int variation;
        Vector3 position;
        bool operator==(const ScatterFire& o) const {
            return kind == o.kind && reason == o.reason && variation == o.variation && (position - o.position).length() < 1e-4f;
        }
    };

}

// R4, AC2: the same seed gives the same fires at 50 fps and at 10 fps, cooldown and instance limit included
TEST_F(AudioScatterTest, SameSeedSameFiresAtAnyFrameRate) {
    SoundEventDef cooled = def(SoundEventMode::Random, 4);
    cooled.scatter = SoundEventScatter{0.05f, 0.07f, 2.0f, 6.0f, 0.0f, 1.0f};
    // a fire closer than this to the one before is rejected: whether it is depends on its own time only
    cooled.cooldownMs = 60.0f;
    const std::string first = install(cooled, "cooled.soundevent");
    SoundEventDef limited = def(SoundEventMode::Shuffle, 4);
    limited.scatter = SoundEventScatter{0.15f, 0.5f, 2.0f, 6.0f, 0.0f, 1.0f};
    limited.maxInstances = 1;
    limited.steal = AudioStealPolicy::None;
    const std::string second = install(limited, "limited.soundevent");
    auto record = [&](double dt) {
        AudioSystem::resetSoundEventRuntime();
        lines.clear();
        SoundHandle a = Audio::play(first);
        SoundHandle b = Audio::play(second);
        run(3.0, dt);
        a.stop();
        b.stop();
        std::map<std::string, std::vector<ScatterFire>> fires;
        for (const AudioVoiceLine& line : lines) {
            if (line.kind == AudioVoiceLine::Kind::Start && line.scatter) fires[line.eventPath].push_back({line.kind, "", line.variation, line.position});
            if (line.kind == AudioVoiceLine::Kind::Reject) fires[line.eventPath].push_back({line.kind, line.reason, -1, Vector3(0, 0, 0)});
        }
        return fires;
    };
    const auto fast = record(0.02);
    const auto slow = record(0.1);
    std::string keys;
    for (const auto& [key, list] : fast) keys += " '" + key + "':" + std::to_string(list.size());
    ASSERT_TRUE(fast.count(first) && fast.count(second) && slow.count(first) && slow.count(second)) << "events seen:" << keys;
    ASSERT_GE(fast.at(first).size(), 30u) << keys;
    ASSERT_GE(fast.at(second).size(), 5u) << keys;
    EXPECT_TRUE(fast.at(first) == slow.at(first)) << "the cooled event's fires: " << fast.at(first).size() << " vs " << slow.at(first).size();
    EXPECT_TRUE(fast.at(second) == slow.at(second)) << "the limited event's fires: " << fast.at(second).size() << " vs " << slow.at(second).size();
    const auto rejected = std::count_if(fast.at(second).begin(), fast.at(second).end(),
                                        [](const ScatterFire& fire) { return fire.reason == "instance_limit"; });
    EXPECT_GE(rejected, 1) << "a fire while the 0.4 s clip of the one before plays is over the limit";
}

// R4, R5: pause() holds the fires, and so does game time standing still (time scale 0)
TEST_F(AudioScatterTest, PauseAndTimeScaleZeroHoldTheFires) {
    SoundHandle handle = Audio::play(scattered("held.soundevent", SoundEventScatter{0.1f, 0.1f, 1.0f, 2.0f, 0.0f, 0.0f}));
    run(0.35);
    const size_t before = scatterStarts().size();
    EXPECT_EQ(before, 3u);
    handle.pause();
    run(1.0);
    EXPECT_EQ(scatterStarts().size(), before) << "paused: no fire";
    EXPECT_TRUE(handle.isValid());
    EXPECT_FALSE(handle.isPlaying());
    handle.resume();
    run(0.2);
    EXPECT_GT(scatterStarts().size(), before);
    const size_t resumed = scatterStarts().size();
    // time scale 0: the frame's game time is 0 while the mix goes on
    for (int i = 0; i < 50; i++) {
        AudioMixer::update(0.0, 0.02);
        scene->getSystem<AudioSystem>()->update(0.0);
    }
    EXPECT_EQ(scatterStarts().size(), resumed) << "no game time, no fire";
    handle.stop();
}

// R5: volume and pitch reach the later fires; fadeOut stops it after the fade, or pauses it
TEST_F(AudioScatterTest, VolumePitchAndFadeOutOfAScatteredHandle) {
    const std::string name = scattered("faded.soundevent", SoundEventScatter{0.1f, 0.1f, 1.0f, 2.0f, 0.0f, 0.0f});
    SoundHandle handle = Audio::play(name);
    handle.setVolume(0.5f);
    handle.setPitch(1.5f);
    run(0.15);
    ASSERT_EQ(scatterStarts().size(), 1u);
    EXPECT_NEAR(scatterStarts()[0].pitch, 1.5f, 1e-5f);
    EXPECT_LT(scatterStarts()[0].gain, 0.51f) << "the play's volume";
    handle.fadeOut(0.2f);
    run(0.3);
    EXPECT_FALSE(handle.isValid()) << "stopped after the fade";
    const size_t stopped = scatterStarts().size();
    run(0.5);
    EXPECT_EQ(scatterStarts().size(), stopped);

    SoundHandle paused = Audio::play(name);
    run(0.15);
    paused.fadeOut(0.1f, true);
    run(0.2);
    EXPECT_TRUE(paused.isValid());
    EXPECT_FALSE(paused.isPlaying()) << "paused at the end of the fade";
    const size_t held = scatterStarts().size();
    run(0.5);
    EXPECT_EQ(scatterStarts().size(), held);
    paused.stop();
}

// R3: a target is not used by a scattered event, even one that is gone
TEST_F(AudioScatterTest, AGoneTargetDoesNotStopAScatteredPlay) {
    const Entity gone = at(Vector3(3, 0, 0));
    PlayOptions options;
    options.targetScene = scene;
    options.target = gone;
    scene->destroyEntity(gone);
    SoundHandle handle = Audio::play(scattered("untargeted.soundevent", SoundEventScatter{0.1f, 0.1f, 1.0f, 2.0f, 0.0f, 0.0f}), options);
    EXPECT_TRUE(handle.isValid());
    run(0.25);
    EXPECT_EQ(scatterStarts().size(), 2u);
    handle.stop();
}

// Play stop and scene unload: the scene's scattered plays and the ambience leave no voice and no timer
TEST_F(AudioScatterTest, SceneTeardownLeavesNoVoiceOrTimer) {
    SoundHandle handle = Audio::play(scattered("torn.soundevent", SoundEventScatter{0.1f, 0.1f, 1.0f, 2.0f, 0.0f, 0.0f}));
    run(0.25);
    ASSERT_GE(scatterStarts().size(), 2u);
    Engine::removeScene(scene);
    delete scene;
    scene = new Scene();
    Engine::setScene(scene);
    EXPECT_FALSE(handle.isValid());
    EXPECT_EQ(AudioSystem::getVoiceCount(), 0u);
    lines.clear();
    run(0.5);
    EXPECT_TRUE(lines.empty()) << "no fire after the scene went";
}

// F1: AudioSystem.stopAll stops the ambience as a whole until the choice changes; Audio.stopAll leaves it
TEST_F(AmbienceZoneTest, StopAllSilencesTheAmbienceUntilTheChoiceChanges) {
    const std::string b1 = bed("b1.soundevent");
    SoundEventDef birds = def(SoundEventMode::Sequence, 1);
    birds.scatter = SoundEventScatter{0.1f, 0.1f, 1.0f, 2.0f, 0.0f, 0.0f};
    const std::string scattered = install(birds, "birds.soundevent");
    zone(Vector3(0, 0, 0), 5.0f, 0, {b1, scattered}, 0.0f);
    zone(Vector3(100, 0, 0), 5.0f, 0, {b1}, 0.0f);
    run(0.35);
    ASSERT_EQ(ambienceStarts(b1).size(), 1u);
    const size_t fires = ambienceStarts(scattered).size();
    ASSERT_GE(fires, 2u);

    Audio::stopAll();
    run(0.35);
    EXPECT_EQ(of(AudioVoiceLine::Kind::Stop, "stop_all").size(), 0u) << "Audio.stopAll is Audio.play's: the ambience plays on";
    EXPECT_GT(ambienceStarts(scattered).size(), fires);

    AudioSystem::stopAll();
    const size_t silenced = starts().size();
    run(1.5);
    EXPECT_EQ(starts().size(), silenced) << "neither the bed nor the scattered event starts again";
    EXPECT_EQ(AudioSystem::getVoiceCount(), 0u);

    moveListener(Vector3(100, 0, 0));
    run(0.1);
    EXPECT_EQ(ambienceStarts(b1).size(), 2u) << "another zone plays";
}

// F2: an event taken out of the playing zone and put back plays again; a bed whose voice was stolen comes back
TEST_F(AmbienceZoneTest, ARemovedEventAndAStolenBedPlayAgain) {
    const std::string b1 = bed("b1.soundevent"), b2 = bed("b2.soundevent");
    const Entity forest = zone(Vector3(0, 0, 0), 5.0f, 0, {b1, b2}, 0.2f);
    run(0.3);
    ASSERT_EQ(ambienceStarts(b2).size(), 1u);
    scene->getComponent<AmbienceZoneComponent>(forest).events = {AssetRef(b1)};
    run(0.4);
    EXPECT_EQ(of(AudioVoiceLine::Kind::Stop, "fade_out").size(), 1u);
    scene->getComponent<AmbienceZoneComponent>(forest).events = {AssetRef(b1), AssetRef(b2)};
    run(0.1);
    EXPECT_EQ(ambienceStarts(b2).size(), 2u) << "put back: it plays again";

    AudioSystem::stopVoice(ambienceStarts(b1)[0].handle);
    run(0.5);
    EXPECT_EQ(ambienceStarts(b1).size(), 1u) << "tried again after a second, not at once";
    run(0.7);
    EXPECT_EQ(ambienceStarts(b1).size(), 2u) << "the stolen bed came back";
}

// F3: the scene's sounds torn down (a reload) and the same scene again: the ambience plays again
TEST_F(AmbienceZoneTest, ASceneReloadedAtTheSameAddressPlaysAgain) {
    const std::string b1 = bed("b1.soundevent");
    zone(Vector3(0, 0, 0), 5.0f, 0, {b1}, 0.0f);
    run(0.1);
    ASSERT_EQ(ambienceStarts(b1).size(), 1u);
    scene->getSystem<AudioSystem>()->stopSceneSounds();
    EXPECT_EQ(AudioSystem::getVoiceCount(), 0u);
    run(0.1);
    EXPECT_EQ(ambienceStarts(b1).size(), 2u);
}

// R11: back across the boundary before the fade ends: the event fading out fades back in on its voice
TEST_F(AmbienceZoneTest, CrossingBackMidFadeKeepsTheVoice) {
    const std::string b1 = bed("b1.soundevent"), b2 = bed("b2.soundevent");
    zone(Vector3(0, 0, 0), 5.0f, 0, {b1}, 1.0f);
    zone(Vector3(100, 0, 0), 5.0f, 0, {b2}, 1.0f);
    run(1.2);
    moveListener(Vector3(100, 0, 0));
    run(0.3);
    Ambience::Status status = Ambience::status();
    ASSERT_NE(eventStatus(status, b1), nullptr);
    EXPECT_STREQ(Ambience::stateName(eventStatus(status, b1)->state), "out");
    moveListener(Vector3(0, 0, 0));
    run(1.2);
    status = Ambience::status();
    ASSERT_NE(eventStatus(status, b1), nullptr);
    EXPECT_NEAR(eventStatus(status, b1)->volume, 1.0f, 1e-3f);
    EXPECT_EQ(ambienceStarts(b1).size(), 1u) << "b1 kept its voice through both crossings";
    EXPECT_EQ(of(AudioVoiceLine::Kind::Stop, "fade_out").size(), 1u) << "only b2 faded out";
    EXPECT_EQ(eventStatus(status, b2), nullptr);
}

// R12: a zone disabled or destroyed while it plays fades out like a zone the listener left
TEST_F(AmbienceZoneTest, AZoneDisabledOrDestroyedWhilePlayingFadesOut) {
    const std::string b1 = bed("b1.soundevent");
    const Entity forest = zone(Vector3(0, 0, 0), 5.0f, 0, {b1}, 0.2f);
    run(0.3);
    scene->getComponent<AmbienceZoneComponent>(forest).enabled = false;
    run(0.3);
    EXPECT_EQ(of(AudioVoiceLine::Kind::Stop, "fade_out").size(), 1u);
    EXPECT_EQ(AudioSystem::getVoiceCount(), 0u);
    scene->getComponent<AmbienceZoneComponent>(forest).enabled = true;
    run(0.3);
    EXPECT_EQ(ambienceStarts(b1).size(), 2u);
    scene->destroyEntity(forest);
    run(0.3);
    EXPECT_EQ(of(AudioVoiceLine::Kind::Stop, "fade_out").size(), 2u);
    EXPECT_EQ(Ambience::status().zone, NULL_ENTITY);
}

// R9: a tie on priority and distance goes to the lower entity id, and says so
TEST_F(AmbienceZoneTest, ATieOnPriorityAndDistanceIsTied) {
    const Entity first = zone(Vector3(0, 0, 2), 10.0f, 0, {});
    const Entity second = zone(Vector3(0, 0, -2), 10.0f, 0, {});
    step();
    const Ambience::Status status = Ambience::status();
    EXPECT_EQ(status.zone, std::min(first, second));
    ASSERT_EQ(status.candidates.size(), 1u);
    EXPECT_STREQ(Ambience::reasonName(status.candidates[0].reason), "tied");
}

// R14: an override's snapshot and a missing event, then a hand back with an explicit fade of 0
TEST_F(AmbienceZoneTest, AnOverridesSnapshotMissingEventAndInstantHandBack) {
    loadSnapshots();
    const std::string b1 = bed("b1.soundevent"), b3 = bed("b3.soundevent");
    zone(Vector3(0, 0, 0), 5.0f, 0, {b1}, 0.3f);
    run(0.4);
    Ambience::setOverride({b3, "gone.soundevent"}, "Cave", 0.2f);
    run(0.3);
    Ambience::Status status = Ambience::status();
    EXPECT_EQ(AudioMixer::getCurrentSnapshot(), "Cave");
    ASSERT_NE(eventStatus(status, "gone.soundevent"), nullptr);
    EXPECT_STREQ(Ambience::stateName(eventStatus(status, "gone.soundevent")->state), "missing");
    ASSERT_NE(eventStatus(status, b3), nullptr);
    Ambience::clearOverride(0.0f);
    step();
    status = Ambience::status();
    EXPECT_EQ(eventStatus(status, b3), nullptr) << "a fade of 0 stops it at once";
    EXPECT_EQ(AudioMixer::getCurrentSnapshot(), "Default") << "the snapshot from before comes back";
}


namespace {

    class AmbienceBench : public AmbienceZoneTest {};

}

// R15, AC12: the pass over 16 zones holding the listener, 4 of them needing line of sight, the best playing
// two looping beds: its cost a frame once they play (enforced under JASPER_TEST_PERF_SLACK, printed otherwise)
TEST_F(AmbienceBench, SixteenZonesPerFrame) {
    const std::string b1 = bed("b1.soundevent"), b2 = bed("b2.soundevent");
    for (int i = 0; i < 16; i++) {
        const Entity entity = zone(Vector3((float)i, 0.0f, 0.0f), 100.0f, i, {b1, b2}, 0.5f);
        scene->getComponent<AmbienceZoneComponent>(entity).requireLineOfSight = i % 4 == 0;
    }
    run(0.6);
    ASSERT_EQ(Ambience::status().events.size(), 2u) << "the best zone's two beds play";
    using Clock = std::chrono::steady_clock;
    const int frames = 2000;
    const auto start = Clock::now();
    for (int i = 0; i < frames; i++) Ambience::update(scene, 0.0001);
    const double perFrame = std::chrono::duration<double>(Clock::now() - start).count() / frames * 1e6;
    std::printf("[bench] Ambience pass, 16 zones: %.2f us a frame\n", perFrame);
    if (const double slack = editor::test::perfSlack(); slack > 0.0) {
        EXPECT_LE(perFrame, 20.0 * slack);
    }
}

}  // namespace SoundEventRuntimeTest_cpp
