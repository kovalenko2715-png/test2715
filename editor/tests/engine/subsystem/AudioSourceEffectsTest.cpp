// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// An Audio Source's own effects (docs/specs/S97-audio-gaps.md REQ-1 to REQ-4, REQ-36, REQ-47; AC1 to AC6, AC30):
// the voices of one source go through its effects and no other source's do, a structure change
// waits for the next start while values reach the live voices at once, timed changes follow the
// mixer's curves, and a source with no effect on plays the pool's sample itself. On SoLoud's null
// backend, mixed by the test, so the meters are exact.

#include <gtest/gtest.h>

#include "ScriptDataTestSupport.h"
#include "support/AudioFundamental.h"
#include "support/EditorTestSupport.h"

#include "Scene.h"
#include "audio/AudioMixer.h"
#include "audio/SourceEffects.h"
#include "component/AudioSourceComponent.h"
#include "object/sound/AudioSource.h"
#include "object/sound/AudioSourceEffect.h"
#include "pool/SoundPool.h"
#include "subsystem/AudioSystem.h"

#include "soloud.h"
#include "soloud_biquadresonantfilter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace AudioSourceEffectsTest_cpp {

using namespace jasperengine;

namespace {

    namespace fs = std::filesystem;

    // a 16-bit PCM WAV of a sine, the same on each of its channels
    void writeSourceEffectTone(const fs::path& path, double seconds, double frequency, int rate, uint16_t channels = 1) {
        fs::create_directories(path.parent_path());
        const uint32_t samples = (uint32_t)(seconds * rate);
        std::ofstream out(path, std::ios::binary);
        auto u32 = [&out](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
        auto u16 = [&out](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
        out.write("RIFF", 4);
        u32(36 + samples * 2 * channels);
        out.write("WAVEfmt ", 8);
        u32(16);
        u16(1);
        u16(channels);
        u32((uint32_t)rate);
        u32((uint32_t)rate * 2 * channels);
        u16((uint16_t)(2 * channels));
        u16(16);
        out.write("data", 4);
        u32(samples * 2 * channels);
        for (uint32_t i = 0; i < samples; i++) {
            const double value = 0.5 * std::sin(2.0 * M_PI * frequency * i / rate);
            for (uint16_t c = 0; c < channels; c++) u16((uint16_t)(int16_t)std::lround(value * 32767.0));
        }
    }

    // Master with groups A and B, so two sources are metered apart
    const char* sourceEffectsMixer = R"({
  "format": "jasperengine.mixer", "version": 1,
  "groups": [
    {"id": "00000001", "name": "Master", "parent": null},
    {"id": "0000000a", "name": "A", "parent": "00000001"},
    {"id": "0000000b", "name": "B", "parent": "00000001"}
  ]
})";

    class SourceEffectsFixture : public scriptdata::ScriptDataTest {
    protected:
        Scene* scene = nullptr;
        bool wasAsync = false;

        void SetUp() override {
            ScriptDataTest::SetUp();
            wasAsync = Engine::isAsyncLoading();
            Engine::setAsyncLoading(false);
            AudioSystem::close();
            AudioSystem::setBackend(AudioBackend::Null);
            AudioSystem::configure(AudioConfig());
            AudioMixer::unload();
            SoundPool::clear();
            // 5 kHz at 48 kHz: far above a 500 Hz low-pass
            writeSourceEffectTone(root / "assets" / "tone5k.wav", 1.0, 5000.0, 48000);
            std::string error;
            ASSERT_TRUE(AudioMixer::loadFromText(sourceEffectsMixer, "test.mixer", &error)) << error;
            scene = new Scene();
            Engine::setScene(scene);
        }

        void TearDown() override {
            Engine::removeScene(scene);
            delete scene;
            scene = nullptr;
            AudioSystem::close();
            AudioMixer::unload();
            SoundPool::clear();
            Engine::setAsyncLoading(wasAsync);
            ScriptDataTest::TearDown();
        }

        // one frame as the null backend runs it: the mix, then the scene's audio update
        void step(double dt, double scaled = -1.0) {
            AudioMixer::update(scaled < 0.0 ? dt : scaled, dt);
            scene->getSystem<AudioSystem>()->update(scaled < 0.0 ? dt : scaled);
        }

        void run(double seconds, double dt = 0.02) {
            for (double t = 0.0; t < seconds - 1e-9; t += dt) step(dt);
        }

        AudioSource source(const std::string& group, bool looping = true) {
            AudioSource sound(scene);
            sound.loadSound("tone5k.wav");
            sound.setOutputGroup(group);
            sound.setLooping(looping);
            return sound;
        }

        SoLoud::Soloud& soloud() { return AudioSystem::getSoloud(); }

        unsigned int filterBuilds() {
            unsigned int limits = 0, builds = 0;
            AudioMixer::getDebugCounters(limits, builds);
            return builds;
        }
    };

    class AudioSourceEffects : public SourceEffectsFixture {};

    // Effect tails (REQ-47): what the output carries after a short sound's natural end, read from
    // the mix itself (the meters' release would blur the repeats). Each 20 ms frame is the scene's
    // audio update, then the mix; `heard` keeps the output's first channel.
    class AudioSourceEffectTails : public SourceEffectsFixture {
    protected:
        std::vector<float> heard;
        unsigned int rate = 0;
        unsigned int buses = 0;

        void SetUp() override {
            SourceEffectsFixture::SetUp();
            // 0.1 s of 5 kHz, mono and stereo (the reverb is a stereo filter)
            writeSourceEffectTone(root / "assets" / "shot.wav", 0.1, 5000.0, 48000);
            writeSourceEffectTone(root / "assets" / "shot2.wav", 0.1, 5000.0, 48000, 2);
            ASSERT_TRUE(AudioSystem::init());
            rate = soloud().getBackendSamplerate();
            buses = soloud().getActiveVoiceCount();
        }

        // `seconds` of frames; `during` runs before each frame's update, at the time heard so far
        template <typename During>
        void listen(double seconds, const During& during) {
            const unsigned int channels = std::max(1u, soloud().getBackendChannels());
            const unsigned int frames = rate / 50;
            std::vector<float> buffer((size_t)frames * channels);
            for (double t = 0.0; t < seconds - 1e-9; t += 0.02) {
                during(now());
                scene->getSystem<AudioSystem>()->update(0.02);
                soloud().mix(buffer.data(), frames);
                for (unsigned int f = 0; f < frames; f++) heard.push_back(buffer[(size_t)f * channels]);
            }
        }
        void listen(double seconds) {
            listen(seconds, [](double) {});
        }

        double now() const { return rate ? (double)heard.size() / rate : 0.0; }

        // the mean level over [from, to) seconds, and the loudest sample from `from` on
        float level(double from, double to) const {
            const size_t a = (size_t)(from * rate), b = std::min(heard.size(), (size_t)(to * rate));
            double sum = 0.0;
            for (size_t i = a; i < b; i++) sum += std::fabs(heard[i]);
            return b > a ? (float)(sum / (double)(b - a)) : 0.0f;
        }
        float loudestFrom(double from) const {
            float loudest = 0.0f;
            for (size_t i = (size_t)(from * rate); i < heard.size(); i++) loudest = std::max(loudest, std::fabs(heard[i]));
            return loudest;
        }

        // a 0.1 s shot through an echo of 0.1 s and decay 0.5 (repeats every 0.1 s, 6 dB quieter)
        AudioSource echoShot() {
            AudioSource sound(scene);
            sound.loadSound("shot.wav");
            sound.setOutputGroup("A");
            sound.addEffect("echo").setParameter("delay", 0.1f);
            return sound;
        }
    };
    class AudioSourceEffectsBench : public SourceEffectsFixture {};

}

TEST_F(AudioSourceEffects, LowPassFiltersEveryVoiceOfTheSource) {
    AudioSource filtered = source("A");
    AudioSource twin = source("B");
    AudioSourceEffect lowpass = filtered.addEffect("lowpass");
    ASSERT_TRUE(lowpass.isValid());
    ASSERT_TRUE(lowpass.setParameter("cutoff", 500.0f));
    EXPECT_EQ(filtered.getComponent<AudioSourceComponent>().effects.size(), 1u);

    filtered.play();
    twin.play();
    run(0.3);
    const float open = AudioMixer::getMeterDb("B");
    EXPECT_GT(open, -20.0f) << "the unfiltered twin is heard";
    EXPECT_LT(AudioMixer::getMeterDb("A"), open - 20.0f) << "the main voice goes through the low-pass";

    filtered.stop();
    twin.stop();
    run(0.3);
    EXPECT_LT(AudioMixer::getMeterDb("A"), -79.0f);
    filtered.playOneShot("tone5k.wav");
    twin.playOneShot("tone5k.wav");
    run(0.3);
    const float openShot = AudioMixer::getMeterDb("B");
    EXPECT_GT(openShot, -20.0f);
    EXPECT_LT(AudioMixer::getMeterDb("A"), openShot - 20.0f) << "a one-shot of the source goes through it too";
}

TEST_F(AudioSourceEffects, TwoSourcesOfOneClipFilterApart) {
    AudioSource twin = source("B");
    twin.play();
    run(0.3);
    const float lone = AudioMixer::getMeterDb("B");
    twin.stop();
    run(0.3);

    AudioSource filtered = source("A");
    filtered.addEffect("lowpass").setParameter("cutoff", 500.0f);
    filtered.play();
    twin.play();
    run(0.3);
    EXPECT_NEAR(AudioMixer::getMeterDb("B"), lone, 0.1f) << "the other source of the file is not filtered";
    EXPECT_LT(AudioMixer::getMeterDb("A"), lone - 20.0f);

    // the pool's sample is shared and carries no filter: the filtered voice plays a wrapper of it
    const AudioSourceComponent& audio = twin.getComponent<AudioSourceComponent>();
    ASSERT_TRUE(audio.sample);
    EXPECT_EQ(audio.sample.get(), filtered.getComponent<AudioSourceComponent>().sample.get()) << "one pool entry";
    for (unsigned int slot = 0; slot < FILTERS_PER_STREAM; slot++) EXPECT_EQ(audio.sample->mFilter[slot], nullptr) << "slot " << slot;
    EXPECT_EQ(soloud().countAudioSource(*audio.sample), 1) << "only the twin's voice plays the sample itself";
}

TEST_F(AudioSourceEffects, StructureChangesTakeTheNextStart) {
    AudioSource sound = source("A");
    AudioSourceEffect lowpass = sound.addEffect("lowpass");
    lowpass.setParameter("cutoff", 15000.0f);
    sound.play();
    run(0.3);
    const float before = AudioMixer::getMeterDb("A");
    EXPECT_GT(before, -20.0f) << "a 15 kHz low-pass leaves a 5 kHz tone";

    // a second effect while it plays: the voice keeps the chain it started with
    AudioSourceEffect highpass = sound.addEffect("highpass");
    ASSERT_TRUE(highpass.setParameter("cutoff", 20000.0f));
    run(0.3);
    EXPECT_NEAR(AudioMixer::getMeterDb("A"), before, 0.5f) << "the added high-pass waits for the next start";

    // a value change reaches the live voice in the mix after the frame's update
    ASSERT_TRUE(lowpass.isValid());
    lowpass.setParameter("cutoff", 500.0f);
    scene->getSystem<AudioSystem>()->update(0.0);
    AudioSystem::mixManually(0.15);
    EXPECT_LT(AudioMixer::getMeterDb("A"), before - 20.0f) << "the cutoff is heard at once";

    // the next start takes the new structure: the high-pass at 20 kHz cuts the tone
    lowpass.setParameter("cutoff", 22000.0f);
    sound.play();
    run(0.3);
    EXPECT_LT(AudioMixer::getMeterDb("A"), before - 12.0f) << "play() again starts with both effects";
}

TEST_F(AudioSourceEffects, TimedCutoffMovesAlongLogFrequency) {
    AudioSource sound = source("A");
    AudioSourceEffect lowpass = sound.addEffect("lowpass");
    lowpass.setParameter("cutoff", 20000.0f);
    sound.play();
    run(0.1);

    ASSERT_TRUE(lowpass.setParameter("cutoff", 500.0f, 1.0f));
    for (int i = 0; i < 25; i++) step(0.02);
    float cutoff = 0.0f;
    ASSERT_TRUE(lowpass.getParameter("cutoff", cutoff));
    EXPECT_NEAR(cutoff, 3162.3f, 3162.3f * 0.01f) << "half way along log2(Hz)";
    EXPECT_NEAR(sound.getComponent<AudioSourceComponent>().effects[0].params.at("cutoff"), cutoff, 1e-3f) << "the component holds it";
    for (int i = 0; i < 30; i++) step(0.02);
    ASSERT_TRUE(lowpass.getParameter("cutoff", cutoff));
    EXPECT_FLOAT_EQ(cutoff, 500.0f);

    // scaled time stands still at time scale 0; unscaled time goes on
    lowpass.setParameter("cutoff", 20000.0f);
    lowpass.setParameter("cutoff", 500.0f, 1.0f);
    for (int i = 0; i < 25; i++) step(0.02, 0.0);
    ASSERT_TRUE(lowpass.getParameter("cutoff", cutoff));
    EXPECT_FLOAT_EQ(cutoff, 20000.0f);
    lowpass.setParameter("cutoff", 500.0f, 1.0f, true);
    for (int i = 0; i < 25; i++) step(0.02, 0.0);
    ASSERT_TRUE(lowpass.getParameter("cutoff", cutoff));
    EXPECT_NEAR(cutoff, 3162.3f, 3162.3f * 0.01f) << "{unscaled = true} moves at time scale 0";
}

TEST_F(AudioSourceEffects, EmptyOrBypassedPlaysTheSampleDirectly) {
    const unsigned int builds = filterBuilds();
    AudioSource plain = source("A");
    AudioSource off = source("A");
    off.addEffect("lowpass").setParameter("cutoff", 22000.0f);
    AudioSource bypassed = source("A");
    bypassed.addEffect("lowpass").setParameter("cutoff", 500.0f);
    bypassed.getEffect(1).setBypass(true);
    // a Pitch Shifter at pitch 1 (its default) is off too (REQ-50)
    AudioSource unshifted = source("A");
    ASSERT_TRUE(unshifted.addEffect("pitchshift").isValid());

    plain.play();
    off.play();
    bypassed.play();
    unshifted.play();
    off.playOneShot("tone5k.wav");
    run(0.1);
    const AudioSourceComponent& audio = plain.getComponent<AudioSourceComponent>();
    ASSERT_TRUE(audio.sample);
    EXPECT_EQ(soloud().countAudioSource(*audio.sample), 5) << "every voice plays the pool's sample: no wrapper";
    EXPECT_EQ(filterBuilds(), builds) << "no filter made";
    EXPECT_FALSE(off.getComponent<AudioSourceComponent>().effectRuntime);
    EXPECT_FALSE(bypassed.getComponent<AudioSourceComponent>().effectRuntime);
    EXPECT_FALSE(unshifted.getComponent<AudioSourceComponent>().effectRuntime);
}

// REQ-48, REQ-49: one source's voice through its own Pitch Shifter (the #968 voice repeater's case:
// a clip on an Audio Source, no mixer group)
TEST_F(AudioSourceEffects, APitchShifterMovesTheSourcesPitchAndKeepsItsSpeed) {
    writeSourceEffectTone(root / "assets" / "voice240.wav", 1.5, 240.0, 48000);
    AudioSource sound(scene);
    sound.loadSound("voice240.wav");
    sound.setOutputGroup("A");
    AudioSourceEffect shifter = sound.addEffect("pitchshift");
    ASSERT_TRUE(shifter.isValid());
    ASSERT_TRUE(shifter.setParameter("pitch", 0.75f));
    sound.play();
    scene->getSystem<AudioSystem>()->update(0.0);
    const double rate = soloud().getBackendSamplerate();
    const size_t frames = (size_t)rate;
    std::vector<float> out(frames * 2);
    std::vector<float> block(512 * 2);
    for (size_t done = 0; done < frames; done += 512) {
        const unsigned int count = (unsigned int)std::min<size_t>(512, frames - done);
        soloud().mix(block.data(), count);
        std::copy(block.begin(), block.begin() + count * 2, out.begin() + (std::ptrdiff_t)(done * 2));
    }
    EXPECT_NEAR(jasperengine::test::fundamentalHz(out, 2, (size_t)(0.3 * rate), (size_t)(0.4 * rate), rate), 180.0, 1.8) << "240 Hz x 0.75";
    EXPECT_TRUE(sound.isPlaying());
    // Slowing the voice instead would still be playing, but only 0.75 s into the clip.
    scene->getSystem<AudioSystem>()->update(0.0);
    EXPECT_NEAR(sound.getPlayingTime(), 1.0, 1.0 / rate);
    EXPECT_TRUE(sound.getComponent<AudioSourceComponent>().effectRuntime) << "its voice plays through the effect";
}

// REQ-36 (revised, spec Deviations): 32 voices of one clip, each with a 500 Hz low-pass, mixed one
// 1024-frame block at a time on the null driver. The source's wrapper costs at most 15 % over SoLoud
// filtering each voice natively (the same BiquadResonantFilter in the sound's own filter slot, which
// the engine cannot use on a shared sample: D2), a source without effects plays the sample itself
// (no wrapper, AC5), and a block stays under an absolute ceiling. Medians of interleaved rounds;
// enforced through perfSlack() (docs/testing.md), printed always.
TEST_F(AudioSourceEffectsBench, LowPassCostOn32Voices) {
    constexpr int voices = 32;
    constexpr unsigned int frames = 1024;
    // the ceiling of one block: about 3x the box's measured median (docs/specs/S97-audio-gaps.md
    // Deviations, REQ-36)
    constexpr double ceilingMicros = 600.0;

    std::vector<AudioSource> sources;
    for (int i = 0; i < voices; i++) sources.push_back(source("A"));
    SoLoud::BiquadResonantFilter native;
    native.setParams(SoLoud::BiquadResonantFilter::LOWPASS, 500.0f, 1.0f);
    std::vector<float> buffer(frames * 2);

    enum class Mode { Plain, Native, Wrapper };
    auto start = [&](Mode mode) {
        for (AudioSource& sound : sources) sound.stop();
        run(0.04);
        SoLoud::AudioSource& sample = *sources[0].getComponent<AudioSourceComponent>().sample;
        sample.setFilter(0, mode == Mode::Native ? &native : nullptr);
        for (AudioSource& sound : sources) {
            while (sound.getEffectCount() > 0) sound.removeEffect(1);
            if (mode == Mode::Wrapper) sound.addEffect("lowpass").setParameter("cutoff", 500.0f);
            sound.play();
        }
        run(0.04);
    };
    // the median of 31 blocks, microseconds
    auto blocks = [&]() {
        std::vector<double> times;
        for (int i = 0; i < 31; i++) {
            const auto begin = std::chrono::steady_clock::now();
            soloud().mix(buffer.data(), frames);
            times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count());
        }
        std::sort(times.begin(), times.end());
        return times[times.size() / 2];
    };
    std::vector<double> plain, nativeTimes, wrapper;
    for (int round = 0; round < 5; round++) {
        start(Mode::Plain);
        plain.push_back(blocks());
        start(Mode::Native);
        nativeTimes.push_back(blocks());
        EXPECT_EQ(soloud().countAudioSource(*sources[0].getComponent<AudioSourceComponent>().sample), voices) << "native: the sample itself";
        start(Mode::Wrapper);
        wrapper.push_back(blocks());
        EXPECT_EQ(soloud().countAudioSource(*sources[0].getComponent<AudioSourceComponent>().sample), 0) << "wrapped: no voice plays the sample itself";
    }
    start(Mode::Plain);
    auto median = [](std::vector<double> values) {
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    const double plainMicros = median(plain);
    const double nativeMicros = median(nativeTimes);
    const double wrapperMicros = median(wrapper);
    const double ratio = wrapperMicros / nativeMicros;
    std::printf("[bench] 32 voices, one 1024-frame block on the null driver: %.1f us without effects, %.1f us with SoLoud's own "
                "low-pass on each voice, %.1f us through the sources' effects (x%.3f of native; ceiling %.0f us)\n",
                plainMicros, nativeMicros, wrapperMicros, ratio, ceilingMicros);
    const double slack = editor::test::perfSlack();
    if (slack > 0.0) {
        EXPECT_LE(ratio, 1.15 * slack) << "REQ-36: the wrapper over SoLoud's native per-voice filter";
        EXPECT_LE(wrapperMicros, ceilingMicros * slack) << "REQ-36: the block's ceiling";
    }
}


// ---- effect tails (REQ-47, owner decision 2026-12-11) ---------------------------------------------

// A short shot's echo repeats after the shot ends, each repeat 6 dB under the one before, until -60 dB
// (1 s); the sound itself has ended (isPlaying false, no voice counted). Red before REQ-47: silence
// from the shot's end (its voice and its echo were freed together)
TEST_F(AudioSourceEffectTails, AnEchoRingsOutAfterTheSoundEnds) {
    AudioSource sound = echoShot();
    sound.play();
    bool playing = true;
    unsigned int voices = 99;
    listen(1.5, [&](double t) {
        if (t > 0.19 && t < 0.21) {
            playing = sound.isPlaying();
            voices = AudioSystem::getVoiceCount();
        }
    });
    const float dry = level(0.02, 0.08);
    ASSERT_GT(dry, 0.05f);
    for (int k = 1; k <= 5; k++) {
        const float expected = dry * std::pow(0.5f, (float)k);
        EXPECT_NEAR(level(0.1 * k + 0.02, 0.1 * k + 0.08), expected, expected * 0.1f) << "repeat " << k << " at " << 0.1 * k << " s";
    }
    EXPECT_FALSE(playing) << "the sound ended at 0.1 s: the echo is not the source playing";
    EXPECT_EQ(voices, 0u) << "nor a voice of the budget";
    EXPECT_EQ(loudestFrom(1.25), 0.0f) << "the tail is over 1 s after the end (and a block)";
    EXPECT_EQ(soloud().getActiveVoiceCount(), buses) << "and its voice is gone";
}

// A reverb decays after the sound ends, to -60 dB of its combs and allpasses (room size 0.5: 1.7 s)
TEST_F(AudioSourceEffectTails, AReverbRingsOutAfterTheSoundEnds) {
    AudioSource sound(scene);
    sound.loadSound("shot2.wav");
    sound.setOutputGroup("A");
    sound.addEffect("reverb");
    sound.play();
    listen(2.2);
    const float during = level(0.0, 0.1);
    ASSERT_GT(during, 0.0f);
    EXPECT_GT(level(0.3, 0.5), during * 0.01f) << "0.2 s after the end the room still sounds";
    EXPECT_GT(level(1.0, 1.2), 0.0f) << "and at 1 s";
    EXPECT_EQ(loudestFrom(1.95), 0.0f) << "over after its 1.7 s";
    EXPECT_EQ(soloud().getActiveVoiceCount(), buses);
}

// stop(), as Unity's Stop, and destroying the GameObject cut a ringing tail at once and leave no voice
TEST_F(AudioSourceEffectTails, StopAndDestroyCutATail) {
    AudioSource sound = echoShot();
    sound.play();
    listen(0.3);
    const float dry = level(0.02, 0.08);
    ASSERT_GT(level(0.22, 0.28), dry * 0.1f) << "the second repeat rings";
    sound.stop();
    const double stoppedAt = now();
    listen(0.1);
    EXPECT_EQ(loudestFrom(stoppedAt + 0.02), 0.0f) << "stop() cuts it";
    EXPECT_EQ(soloud().getActiveVoiceCount(), buses);

    {
        AudioSource other = echoShot();
        other.play();
        const double from = now();
        listen(0.3);
        ASSERT_GT(level(from + 0.22, from + 0.28), dry * 0.1f) << "the second repeat rings";
        scene->destroyEntity(other.getEntity());
    }
    const double destroyedAt = now();
    listen(0.1);
    EXPECT_EQ(loudestFrom(destroyedAt + 0.02), 0.0f) << "destroying the GameObject cuts it";
    EXPECT_EQ(soloud().getActiveVoiceCount(), buses) << "no voice left behind";
}

// A ringing tail takes the source's volume and the game's pause (AudioListener.pause) when they change
TEST_F(AudioSourceEffectTails, ATailFollowsTheSourcesVolumeAndPause) {
    AudioSource sound = echoShot();
    sound.play();
    listen(0.22);
    const float dry = level(0.02, 0.08);
    ASSERT_GT(level(0.12, 0.18), dry * 0.25f) << "the first repeat rang";
    sound.setVolume(0.0);
    double from = now();
    listen(0.08);
    EXPECT_EQ(loudestFrom(from + 0.04), 0.0f) << "volume 0 silences the tail";
    sound.setVolume(1.0);
    listen(0.04);
    from = now();
    listen(0.04);
    EXPECT_GT(level(from, now()), 0.0f) << "and it comes back with the volume";
    AudioSystem::setListenerPaused(true);
    from = now();
    listen(0.4);
    EXPECT_EQ(loudestFrom(from + 0.04), 0.0f) << "the game's pause holds it";
    EXPECT_GT(soloud().getVoiceCount(), buses) << "held (paused voices are not active), not ended";
    AudioSystem::setListenerPaused(false);
    from = now();
    listen(0.1);
    EXPECT_GT(level(from + 0.02, now()), 0.0f) << "and it goes on after the pause";
}

// A ringing tail plays on its group's bus: the group's mute and volume reach it, and the Master bus's
// pause (AudioSystem.pauseAll; a group has no pause of its own) holds it and lets it go on
TEST_F(AudioSourceEffectTails, ATailFollowsItsGroupsMuteVolumeAndPause) {
    AudioSource sound = echoShot();
    sound.play();
    // the mixer's frame too: group values reach their buses there (the test mixes by itself)
    auto mixerFrame = [](double) { AudioMixer::update(0.02, 0.0); };
    listen(0.22, mixerFrame);
    const float dry = level(0.02, 0.08);
    ASSERT_GT(level(0.12, 0.18), dry * 0.25f) << "the first repeat rang";

    ASSERT_TRUE(AudioMixer::setGroupMute("A", true));
    double from = now();
    listen(0.08, mixerFrame);
    EXPECT_EQ(loudestFrom(from + 0.04), 0.0f) << "group A muted: its tail is silent";
    ASSERT_TRUE(AudioMixer::setGroupMute("A", false));

    // -6.02 dB: half; repeat 3 (0.3 to 0.4 s) is dry / 8, so dry / 16 heard
    ASSERT_TRUE(AudioMixer::setTarget(AudioMixer::findGroupId("A") + "/volume", -6.0206f));
    listen(0.10, mixerFrame);
    const float expected = dry / 16.0f;
    EXPECT_NEAR(level(0.34, 0.38), expected, expected * 0.1f) << "group A at half: the tail at half";
    ASSERT_TRUE(AudioMixer::setTarget(AudioMixer::findGroupId("A") + "/volume", 0.0f));

    AudioMixer::setMasterPaused(true);
    from = now();
    listen(0.3, mixerFrame);
    EXPECT_EQ(loudestFrom(from + 0.04), 0.0f) << "the Master bus paused: the tail holds";
    EXPECT_GT(soloud().getVoiceCount(), buses) << "held, not ended";
    AudioMixer::setMasterPaused(false);
    from = now();
    listen(0.1, mixerFrame);
    EXPECT_GT(level(from + 0.02, now()), 0.0f) << "and it goes on after the pause";
}

// A Pitch Shifter has no decay but a delay: when the sound ends, what its delay line still holds plays
// out (REQ-47, REQ-51), up to its longest delay, then nothing. Red without its tail: the voice ends with
// the clip's last 512-frame block (0.1067 s), cutting the delayed end of the shot
TEST_F(AudioSourceEffectTails, APitchShifterPlaysOutWhatItHolds) {
    AudioSource sound(scene);
    sound.loadSound("shot.wav");
    sound.setOutputGroup("A");
    ASSERT_TRUE(sound.addEffect("pitchshift").setParameter("pitch", 0.75f));
    sound.play();
    listen(0.4);
    const float dry = level(0.04, 0.08);
    ASSERT_GT(dry, 0.05f);
    // pitched down, its delay grows a quarter of a frame a frame: about 25 ms at the shot's end
    EXPECT_GT(level(0.11, 0.12), dry * 0.3f) << "the delayed end of the shot is heard after the sound ended";
    // its longest delay is 47 ms (AudioEffects::pitchShiftTail; a literal, so that the red run of REQ-47's
    // case builds without the effect)
    EXPECT_EQ(loudestFrom(0.1 + 0.047 + 0.04), 0.0f) << "and nothing after its longest delay";
    EXPECT_FALSE(sound.isPlaying());
    EXPECT_EQ(soloud().getActiveVoiceCount(), buses) << "its voice is gone";
}

// A source without a tail effect (none, a low-pass, a bypassed echo with a low-pass) ends as before:
// the same voice count frame by frame. Printed too, for the run without REQ-47 to compare.
TEST_F(AudioSourceEffectTails, AFilterOnlySourceEndsAsWithoutEffects) {
    auto trace = [&](int effects) {
        AudioSource sound(scene);
        sound.loadSound("shot.wav");
        sound.setOutputGroup("A");
        if (effects >= 1) sound.addEffect("lowpass").setParameter("cutoff", 2000.0f);
        if (effects >= 2) {
            AudioSourceEffect echo = sound.addEffect("echo");
            echo.setParameter("delay", 0.1f);
            echo.setBypass(true);
        }
        sound.play();
        std::string counts;
        listen(0.3, [&](double) { counts += std::to_string(soloud().getActiveVoiceCount() - buses); });
        return counts;
    };
    const std::string none = trace(0);
    const std::string lowpass = trace(1);
    const std::string bypassed = trace(2);
    std::printf("[tails] voices by frame: none %s, low-pass %s, low-pass + bypassed echo %s\n", none.c_str(), lowpass.c_str(), bypassed.c_str());
    std::fflush(stdout);
    EXPECT_EQ(lowpass, none);
    EXPECT_EQ(bypassed, none);
}

TEST_F(AudioSourceEffects, ChorusOffUsesTheSampleAndLiveControlsKeepTheirFilter) {
    AudioSource sound = source("A");
    AudioSourceEffect fx = sound.addEffect("chorus");
    ASSERT_TRUE(fx.isValid());
    AudioSourceComponent& audio = sound.getComponent<AudioSourceComponent>();
    const unsigned int builds = filterBuilds();
    fx.setWet(0.0f);
    sound.play();
    run(0.08);
    EXPECT_FALSE(audio.effectRuntime);
    EXPECT_EQ(filterBuilds(), builds);
    sound.stop();
    fx.setWet(1.0f);
    ASSERT_TRUE(fx.setParameter("dry", 1));
    for (const char* tap : {"wet1", "wet2", "wet3"}) {
        ASSERT_TRUE(fx.setParameter(tap, 0));
    }
    EXPECT_FALSE(SourceEffects::isActive(audio, 48000));
    ASSERT_TRUE(fx.setParameter("dry", 0));
    EXPECT_TRUE(SourceEffects::isActive(audio, 48000)) << "deliberately muted";
    EXPECT_EQ(SourceEffects::tailSeconds(audio, 48000), 0.0f);
    AudioSource twin = source("B");
    sound.play();
    twin.play();
    run(0.3);
    const float other = AudioMixer::getMeterDb("B");
    EXPECT_LT(AudioMixer::getMeterDb("A"), other - 40.0f);
    ASSERT_EQ(filterBuilds(), builds + 1);
    ASSERT_TRUE(fx.setParameter("wet1", 1));
    ASSERT_TRUE(fx.setParameter("delayMs", 100));
    run(0.35);
    EXPECT_NEAR(AudioMixer::getMeterDb("B"), other, 0.1f);
    EXPECT_GT(AudioMixer::getMeterDb("A"), other - 6.0f);
    EXPECT_EQ(filterBuilds(), builds + 1) << "a longer delay needs no rebuild";
}

TEST_F(AudioSourceEffectTails, ChorusTailUsesTheLongestTapAndAbsoluteFeedback) {
    AudioSource sound = source("A");
    AudioSourceEffect fx = sound.addEffect("chorus");
    ASSERT_TRUE(fx.isValid());
    const AudioSourceComponent& audio = sound.getComponent<AudioSourceComponent>();
    ASSERT_TRUE(fx.setParameter("delayMs", 54.2f));
    ASSERT_TRUE(fx.setParameter("depth", 0.39f));
    ASSERT_TRUE(fx.setParameter("feedback", -0.09f));
    EXPECT_NEAR(SourceEffects::tailSeconds(audio, 48000), 0.2246f, 4.0f / 48000);
    fx.setBypass(true);
    EXPECT_EQ(SourceEffects::tailSeconds(audio, 48000), 0.0f);
    fx.setBypass(false);
    ASSERT_TRUE(fx.setParameter("delayMs", 100));
    ASSERT_TRUE(fx.setParameter("feedback", 0.95f));
    EXPECT_EQ(SourceEffects::tailSeconds(audio, 48000), SourceEffects::maxTailSeconds);
}

TEST_F(AudioSourceEffectTails, ChorusPlaysTheLastBlockAndStopsWithItsSource) {
    // The last input sample falls at the end of a 512-frame block.
    writeSourceEffectTone(root / "assets" / "short.wav", 4096.0 / 48000, 300.0, 48000);
    AudioSource sound(scene);
    sound.loadSound("short.wav");
    sound.setOutputGroup("A");
    AudioSourceEffect fx = sound.addEffect("chorus");
    ASSERT_TRUE(fx.isValid());
    ASSERT_TRUE(fx.setParameter("dry", 0));
    ASSERT_TRUE(fx.setParameter("delayMs", 54));
    ASSERT_TRUE(fx.setParameter("depth", 0));
    sound.play();
    listen(0.22);
    EXPECT_EQ(level(0.0, 0.04), 0.0f);
    EXPECT_GT(level(0.13, 0.138), 0.01f);
    EXPECT_EQ(loudestFrom(0.16), 0.0f);
    EXPECT_EQ(soloud().getActiveVoiceCount(), buses);

    ASSERT_TRUE(fx.setParameter("feedback", -0.8f));
    sound.play();
    listen(0.18);
    ASSERT_GT(level(0.37, 0.39), 0.005f);
    sound.stop();
    listen(0.12);
    EXPECT_EQ(loudestFrom(0.43), 0.0f);
    EXPECT_EQ(soloud().getActiveVoiceCount(), buses);
}

}  // namespace AudioSourceEffectsTest_cpp
