// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT
//
// The Pitch Shifter effect on its own, without a mixer (docs/specs/S97-audio-gaps.md REQ-48 to
// REQ-54): the pitch moves by the ratio and the duration stays, it is untouched at its off values,
// it allocates nothing while it mixes, the block size does not change it, silence costs a scan, and
// its lined-up splices keep the level of a voiced sound steady.

#include <gtest/gtest.h>

#include "audio/AudioFilters.h"
#include "support/AllocationCounter.h"
#include "support/AudioFundamental.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <random>
#include <utility>
#include <vector>

namespace PitchShiftFilterTest_cpp {

using namespace jasperengine;

namespace {

    constexpr double kShiftPi = 3.14159265358979323846;
    constexpr float kShiftRate = 48000.0f;

    // planar blocks of `channels` through an instance, as a bus or a voice runs it
    void runShift(SoLoud::FilterInstance& instance, std::vector<float>& interleaved, unsigned int channels, float rate,
                  unsigned int block = 512) {
        const size_t frames = interleaved.size() / channels;
        std::vector<float> planar((size_t)block * channels);
        double time = 0.0;
        for (size_t position = 0; position < frames; position += block) {
            const unsigned int count = (unsigned int)std::min<size_t>(block, frames - position);
            for (unsigned int c = 0; c < channels; c++) {
                for (unsigned int i = 0; i < count; i++) planar[(size_t)c * block + i] = interleaved[(position + i) * channels + c];
            }
            instance.filter(planar.data(), count, block, channels, rate, time);
            for (unsigned int c = 0; c < channels; c++) {
                for (unsigned int i = 0; i < count; i++) interleaved[(position + i) * channels + c] = planar[(size_t)c * block + i];
            }
            time += (double)count / rate;
        }
    }

    std::unique_ptr<SoLoud::FilterInstance> newShift(PitchShiftFilter& filter, float pitch, float rate = kShiftRate) {
        filter.pitch = pitch;
        filter.sampleRate = rate;
        return std::unique_ptr<SoLoud::FilterInstance>(filter.createInstance());
    }

    std::vector<float> shiftSine(double hz, double seconds, double amplitude = 0.5, float rate = kShiftRate) {
        std::vector<float> out((size_t)(seconds * rate));
        for (size_t i = 0; i < out.size(); i++) out[i] = (float)(amplitude * std::sin(2.0 * kShiftPi * hz * (double)i / rate));
        return out;
    }

    // a voiced sound: ten harmonics of `hz` falling as 1/k
    std::vector<float> shiftVoice(double hz, double seconds, float rate = kShiftRate) {
        std::vector<float> out((size_t)(seconds * rate));
        for (size_t i = 0; i < out.size(); i++) {
            double sum = 0.0;
            for (int k = 1; k <= 10; k++) sum += std::sin(2.0 * kShiftPi * hz * k * (double)i / rate) / k;
            out[i] = (float)(0.25 * sum);
        }
        return out;
    }

    std::vector<float> shiftStereo(const std::vector<float>& mono) {
        std::vector<float> interleaved(mono.size() * 2);
        for (size_t i = 0; i < mono.size(); i++) {
            interleaved[i * 2] = mono[i];
            interleaved[i * 2 + 1] = mono[i];
        }
        return interleaved;
    }

    // the RMS of channel 0 in windows of `window` frames every `hop` frames, dB
    std::vector<double> shiftLevels(const std::vector<float>& interleaved, unsigned int channels, size_t window, size_t hop) {
        std::vector<double> levels;
        const size_t frames = interleaved.size() / channels;
        for (size_t start = 0; start + window <= frames; start += hop) {
            double sum = 0.0;
            for (size_t i = 0; i < window; i++) {
                const double x = interleaved[(start + i) * channels];
                sum += x * x;
            }
            levels.push_back(10.0 * std::log10(sum / (double)window + 1e-30));
        }
        return levels;
    }

}

TEST(PitchShiftFilter, ThePitchMovesByTheRatio) {
    for (const bool voice : {false, true}) {
        const double hz = voice ? 120.0 : 220.0;
        const std::vector<float> input = shiftStereo(voice ? shiftVoice(hz, 1.5) : shiftSine(hz, 1.5));
        for (const float pitch : {0.5f, 0.75f, 1.4f, 1.85f, 2.0f}) {
            PitchShiftFilter filter;
            auto instance = newShift(filter, pitch);
            std::vector<float> signal = input;
            runShift(*instance, signal, 2, kShiftRate);
            const double heard = jasperengine::test::fundamentalHz(signal, 2, (size_t)(0.4 * kShiftRate), (size_t)(0.5 * kShiftRate), kShiftRate);
            EXPECT_NEAR(heard / hz, pitch, 0.01 * pitch) << "pitch " << pitch << (voice ? " voice" : " sine") << ": " << heard << " Hz";
        }
    }
}

TEST(PitchShiftFilter, MonoAndAnotherRateShiftToo) {
    for (const float rate : {22050.0f, 44100.0f}) {
        PitchShiftFilter filter;
        auto instance = newShift(filter, 0.75f, rate);
        std::vector<float> signal = shiftVoice(150.0, 1.5, rate);
        runShift(*instance, signal, 1, rate);
        const double heard = jasperengine::test::fundamentalHz(signal, 1, (size_t)(0.4 * rate), (size_t)(0.5 * rate), rate);
        EXPECT_NEAR(heard / 150.0, 0.75, 0.0075) << "rate " << rate << ": " << heard << " Hz";
    }
}

TEST(PitchShiftFilter, TheDurationStays) {
    // 0.5 s of silence, 0.5 s of tone, 2 s of silence; and 20 s of tone, then silence
    for (const float pitch : {0.5f, 0.75f, 1.85f, 2.0f}) {
        PitchShiftFilter filter;
        auto instance = newShift(filter, pitch);
        std::vector<float> mono(3 * (size_t)kShiftRate, 0.0f);
        const std::vector<float> tone = shiftSine(300.0, 0.5);
        std::copy(tone.begin(), tone.end(), mono.begin() + (size_t)(0.5 * kShiftRate));
        std::vector<float> signal = shiftStereo(mono);
        runShift(*instance, signal, 2, kShiftRate);

        const size_t hop = 48;   // 1 ms
        const std::vector<double> levels = shiftLevels(signal, 2, 240, hop);
        const double steady = 10.0 * std::log10(0.125);
        size_t onset = levels.size(), offset = 0;
        for (size_t i = 0; i < levels.size(); i++) {
            if (levels[i] > steady - 20.0) {
                onset = std::min(onset, i);
                offset = i;
            }
        }
        const double tail = AudioEffects::pitchShiftTail(pitch, 1.0f);
        ASSERT_LE(tail, 0.047f) << "REQ-51 limits the delay to 47 ms at pitch " << pitch;
        const double onsetSeconds = (double)(onset * hop + 240) / kShiftRate;
        const double offsetSeconds = (double)(offset * hop) / kShiftRate;
        EXPECT_GE(onsetSeconds, 0.5) << pitch;
        EXPECT_LE(onsetSeconds, 0.5 + tail + 0.005) << pitch;
        EXPECT_GE(offsetSeconds, 1.0 - 0.005) << pitch;
        EXPECT_LE(offsetSeconds, 1.0 + tail) << pitch;
    }
    for (const float pitch : {0.5f, 2.0f}) {
        PitchShiftFilter filter;
        auto instance = newShift(filter, pitch);
        std::vector<float> mono = shiftSine(300.0, 20.0);
        mono.resize(mono.size() + (size_t)kShiftRate, 0.0f);
        runShift(*instance, mono, 1, kShiftRate);
        // its delay never grows: the end is out within the longest delay, however long it ran
        const size_t quiet = (size_t)((20.0 + AudioEffects::pitchShiftTail(pitch, 1.0f) + 0.001) * kShiftRate);
        float peak = 0.0f;
        for (size_t i = quiet; i < mono.size(); i++) peak = std::max(peak, std::fabs(mono[i]));
        EXPECT_EQ(peak, 0.0f) << pitch;
    }
}

TEST(PitchShiftFilter, AtItsOffValuesTheSignalIsUntouched) {
    std::mt19937 generator(7);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    std::vector<float> input(2 * (size_t)kShiftRate);
    for (float& x : input) x = noise(generator);
    const std::pair<float, float> offValues[] = {{1.0f, 1.0f}, {0.5f, 0.0f}, {1.0005f, 1.0f}};
    for (const auto& [pitch, wet] : offValues) {
        PitchShiftFilter filter;
        auto instance = newShift(filter, pitch);
        instance->setFilterParameter(PitchShiftFilter::WET, wet);
        std::vector<float> signal = input;
        runShift(*instance, signal, 2, kShiftRate);
        EXPECT_EQ(std::memcmp(signal.data(), input.data(), input.size() * sizeof(float)), 0) << pitch << " " << wet;
        EXPECT_EQ(filter.shiftedFrames.load(), 0u) << pitch << " " << wet;
    }
    EXPECT_TRUE(AudioEffects::pitchShiftOff(1.0f, 1.0f));
    EXPECT_TRUE(AudioEffects::pitchShiftOff(0.75f, 0.0f));
    EXPECT_FALSE(AudioEffects::pitchShiftOff(0.75f, 1.0f));
    EXPECT_EQ(AudioEffects::pitchShiftLatency(1.0f, 1.0f), 0.0f);
    EXPECT_EQ(AudioEffects::pitchShiftTail(0.75f, 0.0f), 0.0f);
}

TEST(PitchShiftFilter, BackAtOneItIsUntouchedAgain) {
    PitchShiftFilter filter;
    auto instance = newShift(filter, 0.75f);
    std::vector<float> input = shiftStereo(shiftVoice(140.0, 1.0));
    std::vector<float> first(input.begin(), input.begin() + input.size() / 2);
    std::vector<float> second(input.begin() + input.size() / 2, input.end());
    runShift(*instance, first, 2, kShiftRate);
    instance->setFilterParameter(PitchShiftFilter::PITCH, 1.0f);
    const std::vector<float> expected = second;
    runShift(*instance, second, 2, kShiftRate);
    // it fades back to the input over its 10 ms crossfade, then leaves the blocks untouched
    const size_t from = 1024 * 2;
    EXPECT_NE(std::memcmp(second.data(), expected.data(), 64 * sizeof(float)), 0);
    EXPECT_EQ(std::memcmp(second.data() + from, expected.data() + from, (expected.size() - from) * sizeof(float)), 0);
}

TEST(PitchShiftFilter, NothingIsAllocatedWhileItMixes) {
    if (!testsupport::countsAllocations()) {
        GTEST_SKIP() << "this binary cannot count allocations";
    }
    PitchShiftFilter filter;
    auto instance = newShift(filter, 0.75f);
    const std::vector<float> voice = shiftVoice(130.0, 0.5);
    std::vector<float> planar(4096 * 2);
    const unsigned int blocks[] = {1, 37, 512, 4096, 256};
    const float pitches[] = {0.5f, 0.75f, 1.0f, 1.4f, 2.0f, 1.85f};
    size_t position = 0;
    testsupport::ThreadAllocationCount count;
    for (int round = 0; round < 120; round++) {
        const unsigned int block = blocks[round % 5];
        const unsigned int channels = round % 7 == 3 ? 1u : 2u;
        instance->setFilterParameter(PitchShiftFilter::PITCH, pitches[round % 6]);
        for (unsigned int i = 0; i < block; i++) {
            const float x = voice[(position + i) % voice.size()];
            planar[i] = x;
            planar[4096 + i] = -x;
        }
        position += block;
        instance->filter(planar.data(), block, 4096, channels, round % 11 == 5 ? 44100.0f : kShiftRate, 0.0);
    }
    EXPECT_EQ(count.count(), 0u);
    EXPECT_GT(filter.splices.load(), 0u);
}

TEST(PitchShiftFilter, TheBlockSizeDoesNotChangeTheOutput) {
    const std::vector<float> input = shiftStereo(shiftVoice(110.0, 1.0));
    for (const float pitch : {0.75f, 1.85f}) {
        PitchShiftFilter filter;
        auto reference = newShift(filter, pitch);
        std::vector<float> expected = input;
        runShift(*reference, expected, 2, kShiftRate, 512);
        for (const unsigned int block : {1u, 37u, 4096u}) {
            auto instance = newShift(filter, pitch);
            std::vector<float> signal = input;
            runShift(*instance, signal, 2, kShiftRate, block);
            EXPECT_EQ(std::memcmp(signal.data(), expected.data(), expected.size() * sizeof(float)), 0) << pitch << " block " << block;
        }
    }
}

TEST(PitchShiftFilter, SilenceCostsAScan) {
    PitchShiftFilter filter;
    auto instance = newShift(filter, 0.75f);
    std::vector<float> mono = shiftSine(200.0, 0.5);
    mono.resize(mono.size() + (size_t)kShiftRate, 0.0f);
    runShift(*instance, mono, 1, kShiftRate);
    const unsigned long long shifted = filter.shiftedFrames.load();
    std::vector<float> quiet((size_t)kShiftRate, 0.0f);
    runShift(*instance, quiet, 1, kShiftRate);
    // its delay line holds nothing but silence: the second second went past the taps
    EXPECT_EQ(filter.shiftedFrames.load(), shifted);
    EXPECT_TRUE(std::all_of(quiet.begin(), quiet.end(), [](float x) { return x == 0.0f; }));
    // and a sound after it is shifted again
    std::vector<float> again = shiftSine(200.0, 0.5);
    runShift(*instance, again, 1, kShiftRate);
    EXPECT_GT(filter.shiftedFrames.load(), shifted);
    EXPECT_NEAR(jasperengine::test::fundamentalHz(again, 1, 9600, 9600, kShiftRate) / 200.0, 0.75, 0.0075);
}

TEST(PitchShiftFilter, NonFiniteInputLeavesNoTrace) {
    PitchShiftFilter filter;
    auto instance = newShift(filter, 0.75f);
    std::vector<float> signal = shiftStereo(shiftSine(250.0, 1.0));
    for (size_t i = 20000; i < 20100; i++) signal[i] = (i % 2) ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
    runShift(*instance, signal, 2, kShiftRate);
    EXPECT_TRUE(std::all_of(signal.begin(), signal.end(), [](float x) { return std::isfinite(x); }));
}

TEST(PitchShiftFilter, LinedUpSplicesKeepAVoicesLevel) {
    // a lined-up splice crossfades two copies of the same waveform: the level holds; out of phase
    // they would comb, a dip of several dB at every splice
    for (const float pitch : {0.75f, 1.4f, 1.85f}) {
        PitchShiftFilter filter;
        auto instance = newShift(filter, pitch);
        std::vector<float> signal = shiftVoice(120.0, 2.0);
        runShift(*instance, signal, 1, kShiftRate);
        signal.erase(signal.begin(), signal.begin() + (size_t)(0.5 * kShiftRate));
        const std::vector<double> levels = shiftLevels(signal, 1, 2400, 480);
        const auto [low, high] = std::minmax_element(levels.begin(), levels.end());
        EXPECT_LE(*high - *low, 1.0) << pitch;
        EXPECT_GT(filter.splices.load(), 10u) << pitch;
    }
}

// The same planar runner exercises the other modulated delay in the catalogue.
class ChorusFilter : public testing::Test {
protected:
    const AudioEffectInfo* info = nullptr;
    std::unique_ptr<SoLoud::Filter> filter;
    std::unique_ptr<SoLoud::FilterInstance> instance;

    void SetUp() override {
        info = AudioEffects::findPerSource("chorus");
        ASSERT_NE(info, nullptr);
        filter = EffectFilters::make(info->type, [](const AudioEffectParamInfo& p) { return p.defaultValue; }, kShiftRate);
        ASSERT_NE(filter, nullptr);
        instance.reset(filter->createInstance());
    }

    void set(const char* name, float value) {
        const auto* param = AudioEffects::findParam(info->type, name);
        ASSERT_NE(param, nullptr) << name;
        instance->setFilterParameter(param->attribute, value);
    }

    void voiceSettings() {
        set("wet1", 1.0f);
        set("wet2", 0.708f);
        set("wet3", 1.0f);
        set("delayMs", 54.2f);
        set("rate", 7.4f);
        set("depth", 0.39f);
        set("feedback", 0.09f);
    }
};

TEST_F(ChorusFilter, EachTapReadsItsOwnFractionalDelay) {
    ASSERT_EQ(filter->getParamCount(), 9);
    EXPECT_FLOAT_EQ(instance->getFilterParameter(1), 0.7f);
    // Linear interpolation on a ramp gives its value at the exact fractional read position.
    for (float rate : {22050.0f, 44100.0f, 48000.0f, 96000.0f}) {
        for (int tap = 0; tap < 3; tap++) {
            instance.reset(filter->createInstance());
            voiceSettings();
            set("dry", 0.0f);
            set("feedback", 0.0f);
            set("wet1", tap == 0 ? 1.0f : 0.0f);
            set("wet2", tap == 1 ? 1.0f : 0.0f);
            set("wet3", tap == 2 ? 1.0f : 0.0f);
            std::vector<float> signal(16000);
            for (size_t i = 0; i < signal.size(); i++) signal[i] = (float)(i + 1) / 16000.0f;
            runShift(*instance, signal, 1, rate, 37);
            for (size_t i = 5600; i < signal.size(); i += 97) {
                const double phase = 2.0 * kShiftPi * (7.4 * (double)i / rate + tap / 3.0);
                const double delay = rate * (0.0542 + 0.00195 * std::sin(phase));
                ASSERT_NEAR(signal[i], ((double)i + 1.0 - delay) / 16000.0, 2e-6) << rate << " tap " << tap;
            }
        }
    }
}

TEST_F(ChorusFilter, FeedbackUsesTheWeightedMeanAndWetIsTheOuterMix) {
    voiceSettings();
    set("delayMs", 1.0f);
    set("depth", 0.0f);
    set("feedback", -0.5f);
    set("wet", 0.5f);
    std::vector<float> signal(8192);
    signal[0] = 1.0f;
    runShift(*instance, signal, 1, kShiftRate);
    EXPECT_FLOAT_EQ(signal[0], 0.85f);
    EXPECT_NEAR(signal[48], 1.354f, 1e-6f);
    EXPECT_NEAR(signal[96], -0.677f, 1e-6f);
    EXPECT_NEAR(signal[144], 0.3385f, 1e-6f);
    EXPECT_EQ(signal.back(), 0.0f);
    set("wet", 1.0f);
    set("dry", 1.0f);
    set("wet2", 1.0f);
    set("feedback", 100.0f);
    signal.assign(32000, 1.0f);
    runShift(*instance, signal, 1, kShiftRate);
    EXPECT_NEAR(signal.back(), 61.0f, 0.001f) << "bounded even with all three taps at one";
}

TEST_F(ChorusFilter, OffIsExactAndDiscardsOldFeedback) {
    voiceSettings();
    std::vector<float> impulse(512);
    impulse[0] = 1.0f;
    runShift(*instance, impulse, 1, kShiftRate);
    set("wet", 0.0f);
    const auto voice = shiftVoice(170, 0.1);
    auto data = voice;
    runShift(*instance, data, 1, kShiftRate);
    EXPECT_EQ(data, voice);
    set("wet", 1.0f);
    data.assign(8000, 0.0f);
    runShift(*instance, data, 1, kShiftRate);
    EXPECT_TRUE(std::all_of(data.begin(), data.end(), [](float x) { return x == 0.0f; }));
    set("wet1", 0.0f);
    set("wet2", 0.0f);
    set("wet3", 0.0f);
    set("dry", 1.0f);
    data = voice;
    runShift(*instance, data, 1, kShiftRate);
    EXPECT_EQ(data, voice);
    set("dry", 0.0f);
    runShift(*instance, data, 1, kShiftRate);
    EXPECT_TRUE(std::all_of(data.begin(), data.end(), [](float x) { return x == 0.0f; }));
}

TEST_F(ChorusFilter, ChannelHistoryIsIndependentOfBlockSizeAndStride) {
    const auto mono = shiftVoice(117, 0.5);
    std::vector<float> input(mono.size() * 2);
    for (size_t i = 0; i < mono.size(); i++) input[i * 2] = mono[i];
    auto expected = input;
    voiceSettings();
    runShift(*instance, expected, 2, kShiftRate, 512);
    EXPECT_NE(expected, input);
    for (size_t i = 0; i < mono.size(); i++) {
        ASSERT_EQ(expected[i * 2 + 1], 0.0f);
    }
    for (unsigned int block : {1u, 37u, 4096u}) {
        instance.reset(filter->createInstance());
        voiceSettings();
        auto signal = input;
        runShift(*instance, signal, 2, kShiftRate, block);
        EXPECT_EQ(signal, expected) << block;
    }
}

TEST_F(ChorusFilter, RateAndDelayChangesNeverResizeOrPoisonTheLine) {
    voiceSettings();
    std::vector<float> planar(3 * 4096, 0.125f);
    const float rates[] = {22050.0f, 44100.0f, 48000.0f, 96000.0f, 384000.0f};
    const int delay = AudioEffects::findParam(info->type, "delayMs")->attribute;
    const int feedback = AudioEffects::findParam(info->type, "feedback")->attribute;
    planar[0] = std::numeric_limits<float>::infinity();
    planar[4096] = std::numeric_limits<float>::quiet_NaN();
    testsupport::ThreadAllocationCount count;
    for (int n = 0; n < 20; n++) {
        instance->setFilterParameter(delay, n % 2 ? 1.0f : 100.0f);
        instance->setFilterParameter(feedback, n == 0 ? std::numeric_limits<float>::quiet_NaN() : 0.09f);
        instance->filter(planar.data(), 3001, 4096, 3, rates[n % 5], 0.0);
    }
    if (testsupport::countsAllocations()) {
        EXPECT_EQ(count.count(), 0u);
    }
    EXPECT_TRUE(std::all_of(planar.begin(), planar.end(), [](float x) { return std::isfinite(x); }));
    EXPECT_TRUE(std::all_of(planar.begin() + 8192, planar.end(), [](float x) { return x == 0.125f; }));
    EXPECT_FLOAT_EQ(planar[3001], 0.125f);
}

}  // namespace PitchShiftFilterTest_cpp
