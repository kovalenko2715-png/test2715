// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The export's audio cook (editor/audio/AudioCook.h): a clip re-encoded as Ogg Vorbis decodes, with
// the engine's own decoders, to the source's frames (or round(frames x new rate / rate)); Force To
// Mono folds before encoding; the original ships when the Ogg is not smaller; the same input gives
// the same bytes; the cache encodes nothing the second time; a cancel stops it. The converter
// (AudioResampler) and Optimize Sample Rate's rule are measured on synthetic signals. The thresholds
// print their measured values (SCOPED_TRACE and RecordProperty) so a report can give the margins.

#include "audio/AudioAnalysis.h"
#include "audio/AudioCook.h"
#include "audio/AudioCookSettings.h"
#include "audio/AudioImportSettings.h"
#include "audio/AudioResampler.h"
#include "audio/SoundTypes.h"
#include "audio/WavWriter.h"
#include "Project.h"
#include "Stream.h"
#include "Workspace.h"
#include "htmlui/compat/Hash.h"
#include "model/ModelCookCache.h"
#include "settings/SettingsRegistry.h"
#include "support/TestTempDir.h"

#include "soloud_wavstream.h"
#include "yaml-cpp/yaml.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace AudioCookTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

constexpr double testPi = 3.14159265358979323846;

using Planar = std::vector<std::vector<float>>;

// a deterministic noise in [-1, 1)
struct Noise {
    uint32_t state = 0x12345678u;
    float next() {
        state = state * 1664525u + 1013904223u;
        return (float)((double)(state >> 8) / 8388608.0 - 1.0);
    }
};

// something like a sound effect: two partials, a decaying noise burst, a slow swell
Planar effect(unsigned int channels, unsigned int rate, size_t frames, uint32_t seed = 1) {
    Planar out(channels, std::vector<float>(frames));
    Noise noise;
    noise.state += seed;
    for (size_t i = 0; i < frames; i++) {
        const double t = (double)i / rate;
        const double body = 0.3 * std::sin(2.0 * testPi * 220.0 * t) + 0.15 * std::sin(2.0 * testPi * 1330.0 * t + 0.3);
        const double burst = 0.2 * std::exp(-6.0 * std::fmod(t, 0.75)) * noise.next();
        for (unsigned int c = 0; c < channels; c++) out[c][i] = (float)(body * (1.0 - 0.1 * c) + burst);
    }
    return out;
}

Planar sine(double hz, double amplitude, unsigned int rate, size_t frames, unsigned int channels = 1) {
    Planar out(channels, std::vector<float>(frames));
    for (size_t i = 0; i < frames; i++) {
        const float v = (float)(amplitude * std::sin(2.0 * testPi * hz * (double)i / rate));
        for (unsigned int c = 0; c < channels; c++) out[c][i] = v;
    }
    return out;
}

std::string wavOf(const Planar& planar, unsigned int rate) {
    std::vector<float> interleaved;
    interleaved.reserve(planar.size() * planar[0].size());
    for (size_t i = 0; i < planar[0].size(); i++)
        for (const std::vector<float>& channel : planar) interleaved.push_back(channel[i]);
    return WavWriter::float32(interleaved, (unsigned int)planar.size(), rate);
}

AudioCook::Options vorbis(int quality) {
    AudioCook::Options options;
    options.settings.compression = AudioCompression::Vorbis;
    options.settings.quality = quality;
    return options;
}

// an Ogg Vorbis source made by the cook itself (no baseline: always encoded)
std::string oggOf(const Planar& planar, unsigned int rate, int quality) {
    const AudioCook::Result made = AudioCook::cook(wavOf(planar, rate), vorbis(quality));
    EXPECT_TRUE(made.cooked) << made.kept;
    return made.bytes;
}

// decoded as SoLoud::Wav (Decompress On Load) decodes it
AudioAnalysis::Signal decoded(const std::string& bytes) {
    AudioAnalysis::Signal signal;
    std::string error;
    EXPECT_TRUE(AudioAnalysis::decode(bytes, signal, error)) << error;
    return signal;
}

// the frames SoLoud::WavStream (Streaming, Compressed In Memory) plays
uint64_t streamedFrames(const std::string& bytes) {
    SoLoud::WavStream stream;
    if (stream.loadMem(reinterpret_cast<const unsigned char*>(bytes.data()), (unsigned int)bytes.size(), false, false) != SoLoud::SO_NO_ERROR) return 0;
    std::unique_ptr<SoLoud::AudioSourceInstance> instance(stream.createInstance());
    instance->init(stream, 0);
    std::vector<float> block(4096 * stream.mChannels);
    uint64_t total = 0;
    for (;;) {
        const unsigned int got = instance->getAudio(block.data(), 4096, 4096);
        total += got;
        if (got < 4096 || instance->hasEnded()) break;
    }
    return total;
}

// the amplitude of a sine of `hz` in x (a least-squares fit over the middle half, away from the edges)
double amplitudeAt(const std::vector<float>& x, double hz, unsigned int rate) {
    const size_t from = x.size() / 4, to = x.size() * 3 / 4;
    double s = 0.0, c = 0.0;
    for (size_t i = from; i < to; i++) {
        const double phase = 2.0 * testPi * hz * (double)i / rate;
        s += x[i] * std::sin(phase);
        c += x[i] * std::cos(phase);
    }
    const double n = (double)(to - from);
    return 2.0 * std::sqrt(s * s + c * c) / n;
}

double rmsOfMiddle(const std::vector<float>& x) {
    const size_t from = x.size() / 4, to = x.size() * 3 / 4;
    double sum = 0.0;
    for (size_t i = from; i < to; i++) sum += (double)x[i] * x[i];
    return std::sqrt(sum / (double)(to - from));
}

// x through the converter, pushed in uneven blocks
Planar convert(const Planar& in, unsigned int inRate, unsigned int outRate) {
    AudioResampler resampler(inRate, outRate, (unsigned int)in.size());
    Planar out;
    const size_t frames = in[0].size();
    size_t done = 0, step = 1000;
    std::vector<float> block;
    while (done < frames) {
        const size_t count = std::min(step, frames - done);
        block.clear();
        for (const std::vector<float>& channel : in) block.insert(block.end(), channel.begin() + (std::ptrdiff_t)done, channel.begin() + (std::ptrdiff_t)(done + count));
        resampler.push(block.data(), count, count);
        resampler.pull(out, false);
        done += count;
        step = step == 1000 ? 4093 : 1000;
    }
    resampler.pull(out, true);
    return out;
}

double dB(double ratio) {
    return 20.0 * std::log10(std::max(ratio, 1e-30));
}

} // namespace

// ---- the converter (condition A: its numbers)

TEST(AudioResampler, LengthIsExactForEveryRatio) {
    for (const auto& [from, to] : std::vector<std::pair<unsigned int, unsigned int>>{{48000, 22050}, {44100, 22050}, {48000, 44100}, {44100, 8000}, {96000, 11025}}) {
        for (size_t frames : {1u, 2u, 999u, 48001u, 132301u}) {
            const Planar out = convert(effect(2, from, frames), from, to);
            EXPECT_EQ(out[0].size(), (size_t)std::llround((double)frames * to / from)) << from << " -> " << to << ", " << frames << " frames";
            EXPECT_EQ(out[1].size(), out[0].size());
        }
    }
    EXPECT_EQ(AudioResampler::outputFrames(48000, 48000, 22050), 22050u);
    EXPECT_EQ(AudioResampler::outputFrames(3, 44100, 22050), 2u) << "1.5 rounds half up";
}

TEST(AudioResampler, PassbandRippleAndStopbandAttenuation) {
    for (unsigned int from : {48000u, 44100u}) {
        const unsigned int to = 22050;
        const size_t frames = from * 2;
        double worstRipple = 0.0;
        for (double hz : {50.0, 440.0, 1000.0, 4000.0, 8000.0, 9900.0}) {
            const Planar out = convert(sine(hz, 0.5, from, frames), from, to);
            const double ripple = std::fabs(dB(amplitudeAt(out[0], hz, to) / 0.5));
            worstRipple = std::max(worstRipple, ripple);
        }
        double worstStop = -400.0;
        for (double hz : {11100.0, 12000.0, 15000.0, 20000.0}) {
            if (hz >= from / 2.0) continue;
            const Planar out = convert(sine(hz, 0.5, from, frames), from, to);
            worstStop = std::max(worstStop, dB(rmsOfMiddle(out[0]) * std::sqrt(2.0) / 0.5));
        }
        RecordProperty("ripple_db_" + std::to_string(from), std::to_string(worstRipple));
        RecordProperty("stopband_db_" + std::to_string(from), std::to_string(worstStop));
        std::printf("AudioResampler %u -> %u: passband ripple %.6f dB (to 0.45 x %u), stopband %.1f dB\n", from, to, worstRipple, to, worstStop);
        EXPECT_LE(worstRipple, 0.01) << from;
        EXPECT_LE(worstStop, -90.0) << from;
    }
}

TEST(AudioResampler, SameSamplesOnASecondPassAndConstantsPassExactly) {
    const Planar in = effect(2, 48000, 30000, 7);
    const Planar a = convert(in, 48000, 22050), b = convert(in, 48000, 22050);
    ASSERT_EQ(a[0].size(), b[0].size());
    for (size_t c = 0; c < 2; c++) EXPECT_EQ(0, std::memcmp(a[c].data(), b[c].data(), a[c].size() * sizeof(float))) << c;
    // DC gain 1 on every phase, and the edges hold the edge sample: a constant stays that constant
    const Planar flat = convert(Planar(1, std::vector<float>(10000, 0.25f)), 44100, 22050);
    for (float v : flat[0]) ASSERT_NEAR(v, 0.25f, 1e-6f);
}

TEST(AudioResampler, OvershootOfAFullScaleSquareIsKeptNotClipped) {
    // a full-scale square has inter-sample peaks above 1 once band-limited (its true peak): the converter
    // gives them, and a cooked Vorbis file (floats) carries them; nothing clips in the file
    Planar square(1, std::vector<float>(48000));
    for (size_t i = 0; i < square[0].size(); i++) square[0][i] = (i / 24) % 2 == 0 ? 1.0f : -1.0f;
    const Planar out = convert(square, 48000, 22050);
    float peak = 0.0f;
    for (float v : out[0]) peak = std::max(peak, std::fabs(v));
    std::printf("AudioResampler: a 1 kHz full-scale square peaks at %.4f (%.2f dBFS) at 22050 Hz\n", peak, dB(peak));
    EXPECT_GT(peak, 1.0f);
    EXPECT_LT(peak, 1.25f);
    AudioCook::Options options = vorbis(40);
    options.settings.sampleRateSetting = SampleRateSetting::Override;
    options.settings.sampleRate = 22050;
    const AudioCook::Result cooked = AudioCook::cook(wavOf(square, 48000), options);
    ASSERT_TRUE(cooked.cooked) << cooked.kept;
    const AudioAnalysis::Signal signal = decoded(cooked.bytes);
    float decodedPeak = 0.0f;
    for (float v : signal.samples) decodedPeak = std::max(decodedPeak, std::fabs(v));
    std::printf("AudioCook: the cooked square decodes to a peak of %.4f\n", decodedPeak);
    EXPECT_GT(decodedPeak, 1.0f) << "the file holds the overshoot, unclipped";
}

// ---- Optimize Sample Rate (condition B: both sides of the rule)

TEST(AudioCook, OptimizeTakesTheLowestRateWhoseLostContentIs60DbDown) {
    auto pickFor = [](double highHz, double highDb, bool music) {
        const unsigned int rate = 48000;
        const size_t frames = rate * 2;
        Planar signal = sine(1000.0, 0.5, rate, frames);
        const Planar high = sine(highHz, 0.5 * std::pow(10.0, highDb / 20.0), rate, frames);
        for (size_t i = 0; i < frames; i++) signal[0][i] += high[0][i];
        AudioCook::OptimizeMeter meter(rate, 1);
        meter.add(signal[0].data(), frames, frames);
        return meter.pick(music);
    };
    // 15 kHz at -50 dB: above 0.45 x 22050 and only 50 dB down: 44100 (its edge is 19845 Hz)
    EXPECT_EQ(pickFor(15000.0, -50.0, false), 44100u);
    // 6 kHz at -50 dB: 22050 keeps it (edge 9922 Hz), 11025 would lose it 50 dB down
    EXPECT_EQ(pickFor(6000.0, -50.0, false), 22050u);
    // the same 6 kHz at -65 dB: losing it is allowed, down to 8000 (the 1 kHz tone stays under 3600 Hz)
    EXPECT_EQ(pickFor(6000.0, -65.0, false), 8000u);
    // a music clip never goes below 22050
    EXPECT_EQ(pickFor(6000.0, -65.0, true), 22050u);
    // a quiet cymbal-like burst: brief, 40 dB down, at 14 kHz: it counts at its loudest moment, not on average
    {
        const unsigned int rate = 44100;
        const size_t frames = rate * 4;
        Planar signal = sine(500.0, 0.5, rate, frames);
        const Planar hit = sine(14000.0, 0.005, rate, 4096);
        for (size_t i = 0; i < hit[0].size(); i++) signal[0][rate + i] += hit[0][i];
        AudioCook::OptimizeMeter meter(rate, 1);
        meter.add(signal[0].data(), frames, frames);
        EXPECT_EQ(meter.pick(false), rate) << "22050 Hz loses the 14 kHz burst";
    }
    // silence tells nothing: it keeps its rate
    AudioCook::OptimizeMeter silent(48000, 2);
    std::vector<float> zeros(2 * 4800, 0.0f);
    silent.add(zeros.data(), 4800, 4800);
    EXPECT_EQ(silent.pick(false), 48000u);
}

// ---- one clip

TEST(AudioCook, OggReencodedSmallerWithTheSameFramesOnBothDecoders) {
    const unsigned int rate = 44100;
    const size_t frames = 145531;   // an odd length, not a multiple of any block
    const std::string source = oggOf(effect(2, rate, frames), rate, 90);
    const AudioAnalysis::Signal before = decoded(source);
    ASSERT_EQ(before.frames, frames) << "the source decodes to the frames it was made from";
    AudioCook::Options options = vorbis(30);
    options.baselineBytes = source.size();
    const AudioCook::Result cooked = AudioCook::cook(source, options);
    ASSERT_TRUE(cooked.cooked) << cooked.kept;
    std::printf("AudioCook: q90 Ogg %zu bytes -> q30 %zu bytes\n", source.size(), cooked.bytes.size());
    EXPECT_LT(cooked.bytes.size(), source.size());
    EXPECT_EQ(cooked.bytes.compare(0, 4, "OggS"), 0);
    EXPECT_EQ(cooked.rate, rate);
    EXPECT_EQ(cooked.channels, 2u);
    EXPECT_EQ(cooked.frames, (uint64_t)frames);
    const AudioAnalysis::Signal after = decoded(cooked.bytes);
    EXPECT_EQ(after.frames, before.frames) << "Decompress On Load";
    EXPECT_EQ(after.sampleRate, rate);
    EXPECT_EQ(streamedFrames(cooked.bytes), (uint64_t)before.frames) << "Streaming";
}

// The tail check: what the RUNTIME's decoder (stb_vorbis, through SoLoud) delivers for a cooked file, not the
// length its last granule declares. A streaming voice counts the frames stb_vorbis really decodes (WavStream ends
// where the decoder does); a decoded clip (Wav) is sized by the granule and leaves what does not decode silent, so
// its last frames must carry the tone. Mono and stereo, low to high qualities, the file's rate and two lowered ones,
// lengths that end mid-block.
TEST(AudioCook, TheRuntimeDecodesEveryCookedFrameToTheEnd) {
    struct Rate {
        unsigned int in, out;
    };
    int combinations = 0;
    double worstTail = 1e9;
    for (unsigned int channels : {1u, 2u}) {
        for (const Rate rate : {Rate{44100, 44100}, Rate{48000, 22050}, Rate{44100, 22050}}) {
            for (size_t frames : {(size_t)rate.in * 3 + 1237, (size_t)9973}) {
                Planar tone(channels);
                for (unsigned int c = 0; c < channels; c++) tone[c] = sine(440.0 + 110.0 * c, 0.5, rate.in, frames)[0];
                const std::string wav = wavOf(tone, rate.in);
                for (int quality : {0, 10, 20, 40, 70, 100}) {
                    AudioCook::Options options = vorbis(quality);
                    if (rate.out != rate.in) {
                        options.settings.sampleRateSetting = SampleRateSetting::Override;
                        options.settings.sampleRate = rate.out;
                    }
                    const AudioCook::Result cooked = AudioCook::cook(wav, options);
                    const std::string where = std::to_string(channels) + " ch, q" + std::to_string(quality) + ", " + std::to_string(rate.in) + " -> " +
                                              std::to_string(rate.out) + ", " + std::to_string(frames) + " frames";
                    ASSERT_TRUE(cooked.cooked) << where << ": " << cooked.kept;
                    const uint64_t expected = (uint64_t)std::llround((double)frames * rate.out / rate.in);
                    EXPECT_EQ(cooked.frames, expected) << where;
                    EXPECT_EQ(streamedFrames(cooked.bytes), expected) << where << ": frames stb_vorbis decodes";
                    const AudioAnalysis::Signal played = decoded(cooked.bytes);
                    ASSERT_EQ(played.frames, (size_t)expected) << where;
                    // the last 64 frames still carry the 0.5 sine (RMS 0.354), not a silent pad
                    for (unsigned int c = 0; c < channels; c++) {
                        double square = 0.0;
                        for (size_t i = played.frames - 64; i < played.frames; i++) square += (double)played.channel(c)[i] * played.channel(c)[i];
                        const double tail = std::sqrt(square / 64.0) / (0.5 / std::sqrt(2.0));
                        worstTail = std::min(worstTail, tail);
                        EXPECT_GT(tail, 0.5) << where << ", channel " << c << ": the last frames decode to the tone";
                    }
                    combinations++;
                }
            }
        }
    }
    // and long, music-like stereo tracks (two and a half minutes, varied packets), at the low qualities
    const unsigned int rate = 44100;
    const size_t frames = (size_t)rate * 150 + 23;
    const std::string track = wavOf(effect(2, rate, frames, 77), rate);
    for (int quality : {0, 20, 30}) {
        const AudioCook::Result cooked = AudioCook::cook(track, vorbis(quality));
        ASSERT_TRUE(cooked.cooked) << cooked.kept;
        EXPECT_EQ(cooked.frames, (uint64_t)frames) << "q" << quality;
        EXPECT_EQ(streamedFrames(cooked.bytes), (uint64_t)frames) << "q" << quality << ", 150 s stereo: frames stb_vorbis decodes";
        combinations++;
    }
    std::printf("AudioCook: tail check, %d combinations: every frame decoded by stb_vorbis; the weakest last-64-frame level %.3f of the tone's\n",
                combinations, worstTail);
}

TEST(AudioCook, WavFlacAndOggSourcesShipAsOggAtTheirFrames) {
    const unsigned int rate = 48000;
    const size_t frames = 77777;
    const std::string wav = wavOf(effect(1, rate, frames, 3), rate);
    const AudioCook::Result cooked = AudioCook::cook(wav, vorbis(40));
    ASSERT_TRUE(cooked.cooked) << cooked.kept;
    EXPECT_EQ(cooked.bytes.compare(0, 4, "OggS"), 0) << "a WAV ships Ogg bytes at its own path: SoLoud picks the decoder by the bytes";
    EXPECT_EQ(decoded(cooked.bytes).frames, frames);
    EXPECT_EQ(streamedFrames(cooked.bytes), (uint64_t)frames);
}

TEST(AudioCook, ForceToMonoFoldsBeforeEncoding) {
    const unsigned int rate = 44100;
    const size_t frames = rate * 2;
    // L = m + s, R = m - s: the fold is m
    const Planar m = effect(1, rate, frames, 5);
    const Planar s = sine(3000.0, 0.05, rate, frames);
    Planar stereo(2, std::vector<float>(frames));
    for (size_t i = 0; i < frames; i++) {
        stereo[0][i] = m[0][i] + s[0][i];
        stereo[1][i] = m[0][i] - s[0][i];
    }
    AudioCook::Options options = vorbis(40);
    options.forceMono = true;
    const AudioCook::Result cooked = AudioCook::cook(wavOf(stereo, rate), options);
    ASSERT_TRUE(cooked.cooked) << cooked.kept;
    EXPECT_EQ(cooked.channels, 1u);
    const AudioAnalysis::Signal mono = decoded(cooked.bytes);
    ASSERT_EQ(mono.channels, 1u);
    ASSERT_EQ(mono.frames, frames);
    double signalPower = 0.0, errorPower = 0.0;
    for (size_t i = 0; i < frames; i++) {
        signalPower += (double)m[0][i] * m[0][i];
        const double e = (double)mono.samples[i] - m[0][i];
        errorPower += e * e;
    }
    const double snr = 10.0 * std::log10(signalPower / std::max(errorPower, 1e-30));
    RecordProperty("mono_fold_snr_db", std::to_string(snr));
    std::printf("AudioCook: the folded q40 Vorbis against the mean of the channels: SNR %.2f dB\n", snr);
    EXPECT_GE(snr, 15.0) << "the decoded clip is the mean of the channels, within the codec's error";
}

TEST(AudioCook, NeverBiggerThanWhatShipsToday) {
    const unsigned int rate = 44100;
    const std::string source = oggOf(effect(2, rate, rate * 2), rate, 0);
    AudioCook::Options options = vorbis(100);
    options.baselineBytes = source.size();
    const AudioCook::Result result = AudioCook::cook(source, options);
    EXPECT_FALSE(result.cooked);
    EXPECT_TRUE(result.bytes.empty());
    EXPECT_EQ(result.kept.rfind("not smaller", 0), 0u) << result.kept;
}

TEST(AudioCook, MoreThanTwoChannelsShipAsTheyAreUnlessFolded) {
    const std::string quad = wavOf(effect(4, 44100, 20000), 44100);
    const AudioCook::Result kept = AudioCook::cook(quad, vorbis(40));
    EXPECT_FALSE(kept.cooked);
    EXPECT_NE(kept.kept.find("4 channels"), std::string::npos) << kept.kept;
    AudioCook::Options folded = vorbis(40);
    folded.forceMono = true;
    const AudioCook::Result mono = AudioCook::cook(quad, folded);
    ASSERT_TRUE(mono.cooked) << mono.kept;
    EXPECT_EQ(mono.channels, 1u);
}

TEST(AudioCook, OverrideLowersTheRateNeverRaisesItAndTheTimingResolvesAgain) {
    const unsigned int rate = 48000;
    // a seamless 1 s loop: 441 whole periods
    const size_t frames = rate;
    const std::string source = wavOf(sine(441.0, 0.5, rate, frames, 2), rate);
    AudioCook::Options options = vorbis(40);
    options.settings.sampleRateSetting = SampleRateSetting::Override;
    options.settings.sampleRate = 22050;
    const AudioCook::Result cooked = AudioCook::cook(source, options);
    ASSERT_TRUE(cooked.cooked) << cooked.kept;
    EXPECT_EQ(cooked.rate, 22050u);
    const AudioAnalysis::Signal after = decoded(cooked.bytes);
    EXPECT_EQ(after.frames, 22050u);
    EXPECT_EQ(after.sampleRate, 22050u);

    // the loop wraps as cleanly: the seam's step against the steps around it
    const AudioAnalysis::Signal before = decoded(source);
    const double seamBefore = AudioAnalysis::loopSeam(before, 0, before.frames).value("seam_step_db", 0.0);
    const double seamAfter = AudioAnalysis::loopSeam(after, 0, after.frames).value("seam_step_db", 0.0);
    RecordProperty("seam_step_db_source", std::to_string(seamBefore));
    RecordProperty("seam_step_db_cooked", std::to_string(seamAfter));
    std::printf("AudioCook: loop seam step %.2f dB at 48000 Hz, %.2f dB cooked at 22050 Hz (a click from %.1f dB)\n", seamBefore, seamAfter,
                SoundTypes::LOOP_SEAM_STEP_MAX_DB);
    EXPECT_LE(seamAfter, SoundTypes::LOOP_SEAM_STEP_MAX_DB);

    // the milliseconds resolve against the cooked rate
    AudioImportSettings settings;
    settings.loopStartMs = 250.0;
    settings.loopEndMs = 750.0;
    settings.fadeInMs = 10.0;
    ClipImportSettings resolved;
    std::string error;
    ASSERT_TRUE(settings.resolve(after.frames, after.sampleRate, 0.0, 0.0, resolved, error)) << error;
    EXPECT_EQ(resolved.loopStartFrame, 5513) << "round(250 x 22.05)";
    EXPECT_EQ(resolved.loopEndFrame, 16538);
    EXPECT_EQ(resolved.fadeInFrames, 221u);

    // a rate above the file's is never taken
    options.settings.sampleRate = 96000;
    const AudioCook::Result same = AudioCook::cook(source, options);
    ASSERT_TRUE(same.cooked);
    EXPECT_EQ(same.rate, rate);
    EXPECT_EQ(decoded(same.bytes).frames, frames);
}

TEST(AudioCook, ARateTheTimingDoesNotFitKeepsTheSourceRate) {
    const unsigned int rate = 44100;
    const std::string source = wavOf(effect(1, rate, rate), rate);
    AudioCook::Options options = vorbis(40);
    options.settings.sampleRateSetting = SampleRateSetting::Override;
    options.settings.sampleRate = 8000;
    unsigned int asked = 0;
    options.fitsRate = [&asked](unsigned int at, uint64_t) {
        asked = at;
        return false;
    };
    const AudioCook::Result cooked = AudioCook::cook(source, options);
    ASSERT_TRUE(cooked.cooked) << cooked.kept;
    EXPECT_EQ(asked, 8000u);
    EXPECT_EQ(cooked.rate, rate);
    EXPECT_NE(cooked.note.find("kept 44100 Hz"), std::string::npos) << cooked.note;
    EXPECT_EQ(decoded(cooked.bytes).frames, (size_t)rate);
}

TEST(AudioCook, TheSameInputGivesTheSameBytes) {
    const std::string source = wavOf(effect(2, 44100, 66150, 11), 44100);
    AudioCook::Options options = vorbis(40);
    options.settings.sampleRateSetting = SampleRateSetting::Override;
    options.settings.sampleRate = 22050;
    const AudioCook::Result a = AudioCook::cook(source, options), b = AudioCook::cook(source, options);
    ASSERT_TRUE(a.cooked && b.cooked);
    EXPECT_EQ(a.bytes, b.bytes) << "the same host, twice";
    const std::string hash = htmlui::compat::sha256Hex(a.bytes);
    std::printf("AudioCook: golden %s (%zu bytes)\n", hash.c_str(), a.bytes.size());
#if defined(__linux__) && defined(__x86_64__)
    // Pinned on Linux x86-64 only: the export-parity lane compares Linux editors. Other systems' C
    // libraries round libvorbis's sin, cos, log and pow tables their own way, so their bytes may
    // differ: identity across operating systems is not promised, and this must not fail there.
    EXPECT_EQ(hash, "d9bfb05902926dfa5064965b873c4dd1e1b787497bc08401b9f42d7e03afcdc3")
        << "the encoder's output changed: check the bytes decode as before, then pin the new hash and bump kAudioCookVersion";
#endif
}

TEST(AudioCook, ACancelStopsTheClipAndWritesNothing) {
    const std::string source = wavOf(effect(2, 44100, 44100 * 5), 44100);
    int polls = 0;
    const AudioCook::Result result = AudioCook::cook(source, vorbis(40), [&polls]() { return ++polls > 3; });
    EXPECT_TRUE(result.cancelled);
    EXPECT_FALSE(result.cooked);
    EXPECT_TRUE(result.bytes.empty());
}

// ---- the batch and its cache

TEST(AudioCook, TheSecondExportEncodesNothing) {
    jasperengine::test::TestTempDir temp("audio-cook-cache");
    const std::filesystem::path sources = temp.path() / "assets";
    std::filesystem::create_directories(sources);
    std::vector<AudioCookItem> items;
    for (int i = 0; i < 3; i++) {
        const std::filesystem::path file = sources / ("clip" + std::to_string(i) + ".wav");
        const std::string bytes = wavOf(effect(2, 44100, 30000 + i * 1000, (uint32_t)i), 44100);
        std::ofstream(file, std::ios::binary) << bytes;
        AudioCookItem item;
        item.clip = "clip" + std::to_string(i) + ".wav";
        item.source = file;
        item.baseline = bytes;
        item.options = vorbis(40);
        item.options.baselineBytes = bytes.size();
        items.push_back(item);
    }
    ModelCookCache cache;
    cache.open(temp.path() / "cache" / "audio" / "v1", 1ull << 30);
    std::vector<AudioCookItem> first = items;
    const uint64_t encodesBefore = AudioCookBatch::encodeCount();
    int progressed = 0;
    AudioCookBatch::run(cache, first, 2, [&progressed](int, int, const std::string&) { progressed++; }, {});
    EXPECT_EQ(progressed, 3);
    EXPECT_EQ(AudioCookBatch::encodeCount() - encodesBefore, 3u);
    std::vector<AudioCookItem> second = items;
    AudioCookBatch::run(cache, second, 2, {}, {});
    EXPECT_EQ(AudioCookBatch::encodeCount() - encodesBefore, 3u) << "the second batch encodes nothing";
    for (size_t i = 0; i < items.size(); i++) {
        ASSERT_TRUE(first[i].result.cooked) << first[i].result.kept;
        EXPECT_FALSE(first[i].cacheHit);
        EXPECT_TRUE(second[i].cacheHit) << i;
        EXPECT_EQ(second[i].result.bytes, first[i].result.bytes) << i;
        EXPECT_EQ(second[i].result.frames, first[i].result.frames);
    }
    // another quality is another key
    std::vector<AudioCookItem> third = items;
    third[0].options.settings.quality = 20;
    AudioCookBatch::run(cache, third, 1, {}, {});
    EXPECT_FALSE(third[0].cacheHit);
    EXPECT_TRUE(third[1].cacheHit);
    EXPECT_EQ(AudioCookBatch::encodeCount() - encodesBefore, 4u);
    const std::string qualityKey = AudioCookBatch::key("a", third[0]);
    EXPECT_NE(qualityKey, AudioCookBatch::key("a", items[0]));
    third[0].options.forceMono = true;
    EXPECT_NE(AudioCookBatch::key("a", third[0]), qualityKey) << "mono and stereo need separate cache entries";
    EXPECT_NE(AudioCookBatch::key("b", items[0]), AudioCookBatch::key("a", items[0])) << "the source bytes";

    // a cancelled batch leaves the clips it did not reach cancelled, and caches nothing of them
    std::vector<AudioCookItem> cancelled = items;
    for (AudioCookItem& item : cancelled) item.options.settings.quality = 55;
    std::atomic<int> polls{0};
    AudioCookBatch::run(cache, cancelled, 1, {}, [&polls]() { return ++polls > 1; });
    EXPECT_TRUE(cancelled[2].result.cancelled);
    std::vector<AudioCookItem> after = items;
    for (AudioCookItem& item : after) item.options.settings.quality = 55;
    const uint64_t encodesNow = AudioCookBatch::encodeCount();
    AudioCookBatch::run(cache, after, 1, {}, {});
    // The first clip was already encoding when cancelled. Later clips never started.
    for (const AudioCookItem& item : after) EXPECT_FALSE(item.cacheHit) << item.clip;
    EXPECT_GE(AudioCookBatch::encodeCount() - encodesNow, 1u);
}

// ---- settings: the clip's keys, the project's defaults

TEST(AudioCookSettings, ClipKeysRoundTripAndDefaultsWriteNothing) {
    AudioImportSettings settings;
    std::string error;
    ASSERT_TRUE(AudioImportSettings::parse(YAML::Load("version: 1\ngain_db: -3\n"), settings, error)) << error;
    EXPECT_TRUE(settings.cook.empty()) << "an older section reads with no cook value";
    EXPECT_EQ(YAML::Dump(settings.toYaml()).find("compression"), std::string::npos);

    ASSERT_TRUE(settings.apply({{"compression_format", "vorbis"}, {"quality", 25}, {"sample_rate_setting", "override"}, {"sample_rate", 22050},
                                {"platforms", {{"mobile", {{"override", true}, {"quality", 10}}}}}},
                               error))
        << error;
    const std::string yaml = YAML::Dump(settings.toYaml());
    AudioImportSettings back;
    ASSERT_TRUE(AudioImportSettings::parse(YAML::Load(yaml), back, error)) << error << "\n" << yaml;
    EXPECT_TRUE(back == settings) << yaml;
    // A clip or platform override alone keeps the sidecar, even without the gain adjustment.
    const AudioImportSettings defaults;
    for (bool platform : {false, true}) {
        AudioImportSettings isolated;
        if (platform) isolated.platforms = back.platforms;
        else isolated.cook = back.cook;
        EXPECT_TRUE(isolated.sameSound(defaults)) << "the cook keys change no sound in Play";
        EXPECT_FALSE(isolated == defaults);
        EXPECT_FALSE(isolated.isDefault());
    }

    // null resets; a whole platform block goes with null
    ASSERT_TRUE(settings.apply({{"compression_format", nullptr}, {"quality", nullptr}, {"sample_rate_setting", nullptr}, {"sample_rate", nullptr},
                                {"platforms", {{"mobile", nullptr}}}},
                               error))
        << error;
    EXPECT_TRUE(settings.cook.empty());
    EXPECT_TRUE(settings.platforms[(size_t)AudioPlatform::Mobile].empty());
    EXPECT_TRUE(settings.gainDb == -3.0);
}

TEST(AudioCookSettings, BadValuesNameTheirChoices) {
    AudioImportSettings settings;
    std::string error;
    EXPECT_FALSE(settings.apply({{"compression_format", "mp3"}}, error));
    EXPECT_NE(error.find("original or vorbis"), std::string::npos) << error;
    EXPECT_FALSE(settings.apply({{"quality", 101}}, error));
    EXPECT_NE(error.find("0 .. 100"), std::string::npos) << error;
    EXPECT_FALSE(settings.apply({{"sample_rate", 16000}}, error));
    EXPECT_NE(error.find("22050"), std::string::npos) << error;
    EXPECT_FALSE(settings.apply({{"platforms", {{"console", {{"quality", 1}}}}}}, error));
    EXPECT_NE(error.find("desktop, mobile or web"), std::string::npos) << error;
    EXPECT_FALSE(AudioImportSettings::parse(YAML::Load("sample_rate_setting: fastest\n"), settings, error));
    EXPECT_NE(error.find("preserve, optimize or override"), std::string::npos) << error;
}

TEST(AudioCookSettings, ResolvesPlatformBlockThenClipThenProjectThenBuiltIn) {
    AudioImportSettings clip;
    AudioCookValues project;
    EXPECT_EQ(clip.resolveCook(AudioPlatform::Mobile, project), ResolvedAudioCook()) << "nothing set: Original";
    EXPECT_EQ(ResolvedAudioCook().compression, AudioCompression::Original);
    EXPECT_EQ(ResolvedAudioCook().quality, 40);
    project.compression = AudioCompression::Vorbis;
    project.quality = 30;
    EXPECT_EQ(clip.resolveCook(AudioPlatform::Mobile, project).quality, 30);
    clip.cook.quality = 50;
    EXPECT_EQ(clip.resolveCook(AudioPlatform::Mobile, project).quality, 50);
    clip.platforms[(size_t)AudioPlatform::Mobile].values.quality = 10;
    EXPECT_EQ(clip.resolveCook(AudioPlatform::Mobile, project).quality, 50) << "a block without override is not used";
    clip.platforms[(size_t)AudioPlatform::Mobile].override = true;
    EXPECT_EQ(clip.resolveCook(AudioPlatform::Mobile, project).quality, 10);
    EXPECT_EQ(clip.resolveCook(AudioPlatform::Desktop, project).quality, 50);
    EXPECT_EQ(clip.resolveCook(AudioPlatform::Mobile, project).compression, AudioCompression::Vorbis) << "unset in the block: the next level";
}

TEST(AudioCookSettings, ProjectDefaultsRoundTripAndAnOldProjectWritesNone) {
    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\n"), Workspace());
    for (const AudioCookValues& values : old.getAudioSettings().importDefaults) EXPECT_TRUE(values.empty());
    const YAML::Node oldNode = Stream::encodeProject(&old);
    EXPECT_FALSE(oldNode["audio"] && oldNode["audio"]["importDefaults"]) << "defaults write no importDefaults key";

    Project project;
    SettingsContext ctx;
    ctx.projectPtr = &project;
    std::string error;
    const SettingRow* format = SettingsRegistry::get().find("audio.defaults.mobile.compression_format");
    const SettingRow* quality = SettingsRegistry::get().find("audio.defaults.mobile.quality");
    ASSERT_NE(format, nullptr);
    ASSERT_NE(quality, nullptr);
    ASSERT_TRUE(format->set(ctx, mcp::Json("vorbis"), true, error)) << error;
    ASSERT_TRUE(quality->set(ctx, mcp::Json(25), true, error)) << error;
    EXPECT_FALSE(quality->set(ctx, mcp::Json(140), true, error));
    EXPECT_EQ(quality->get(ctx), mcp::Json(25));
    const YAML::Node node = Stream::encodeProject(&project);
    ASSERT_TRUE(node["audio"]["importDefaults"]["mobile"]) << YAML::Dump(node["audio"]);
    EXPECT_EQ(node["audio"]["importDefaults"]["mobile"]["compressionFormat"].as<std::string>(), "vorbis");
    EXPECT_EQ(node["audio"]["importDefaults"]["mobile"]["quality"].as<int>(), 25);
    EXPECT_FALSE(node["audio"]["importDefaults"]["desktop"]);
    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(YAML::Dump(node)), Workspace());
    EXPECT_EQ(loaded.getAudioSettings().importDefaults, project.getAudioSettings().importDefaults);
}


// The cook's speed on about 100 MiB of synthetic Ogg Vorbis (stereo 44.1 kHz clips made here at quality 90),
// at the built-in settings (Vorbis, quality 40, Preserve Sample Rate), on the build's threads, then again from
// the cache. Opt-in (it encodes the corpus twice): --gtest_also_run_disabled_tests
// --gtest_filter=AudioCookBench.*; JASPER_AUDIO_COOK_BENCH_THREADS picks the threads (0: the job system's).
TEST(AudioCookBench, DISABLED_HundredMiBOfSyntheticOgg) {
    jasperengine::test::TestTempDir temp("audio-cook-bench");
    const unsigned int rate = 44100;
    const size_t clipFrames = rate * 45;
    const uint64_t target = 100ull << 20;
    std::vector<AudioCookItem> items;
    uint64_t sourceBytes = 0;
    const auto madeFrom = std::chrono::steady_clock::now();
    while (sourceBytes < target && items.size() < 400) {
        // eight clips at a time, on threads, each its own seed
        std::vector<std::string> made(8);
        std::vector<std::thread> makers;
        for (size_t k = 0; k < made.size(); k++) {
            const uint32_t seed = (uint32_t)(items.size() + k);
            makers.emplace_back([&made, k, seed]() { made[k] = oggOf(effect(2, rate, clipFrames, seed * 7919u + 1u), rate, 90); });
        }
        for (std::thread& maker : makers) maker.join();
        for (std::string& bytes : made) {
            const std::filesystem::path file = temp.path() / "assets" / ("clip" + std::to_string(items.size()) + ".ogg");
            std::filesystem::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary) << bytes;
            AudioCookItem item;
            item.clip = file.filename().string();
            item.source = file;
            item.options = vorbis(AUDIO_QUALITY_DEFAULT);
            item.options.baselineBytes = bytes.size();
            sourceBytes += bytes.size();
            items.push_back(std::move(item));
        }
    }
    const double madeSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - madeFrom).count();
    const char* threadsText = std::getenv("JASPER_AUDIO_COOK_BENCH_THREADS");
    const int threads = threadsText ? std::atoi(threadsText) : 0;
    ModelCookCache cache;
    cache.open(temp.path() / "cache", 4ull << 30);
    std::vector<AudioCookItem> first = items;
    const auto cookFrom = std::chrono::steady_clock::now();
    AudioCookBatch::run(cache, first, threads, {}, {});
    const double cookSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - cookFrom).count();
    std::vector<AudioCookItem> second = items;
    const auto hitFrom = std::chrono::steady_clock::now();
    AudioCookBatch::run(cache, second, threads, {}, {});
    const double hitSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - hitFrom).count();
    uint64_t after = 0;
    size_t cooked = 0, hits = 0;
    double audioSeconds = 0.0;
    for (size_t i = 0; i < first.size(); i++) {
        after += first[i].result.cooked ? first[i].result.bytes.size() : first[i].options.baselineBytes;
        cooked += first[i].result.cooked ? 1 : 0;
        hits += second[i].cacheHit ? 1 : 0;
        audioSeconds += (double)first[i].result.sourceFrames / rate;
    }
    std::printf("[bench] AudioCook: %zu clips, %.1f min of stereo 44.1 kHz audio, %.2f MiB of q90 Ogg (made in %.1f s); cooked at the built-in "
                "settings on %d thread(s) (0: the job system's) in %.2f s: %zu re-encoded, %.2f MiB after (%.1f%%); again from the cache in %.2f s, "
                "%zu hits\n",
                items.size(), audioSeconds / 60.0, (double)sourceBytes / 1048576.0, madeSeconds, threads, cookSeconds, cooked, (double)after / 1048576.0,
                100.0 * (double)after / (double)sourceBytes, hitSeconds, hits);
    EXPECT_EQ(hits, items.size());
    EXPECT_LT(after, sourceBytes);
}

}
