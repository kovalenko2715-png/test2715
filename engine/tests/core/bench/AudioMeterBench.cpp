// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// je-bench-audio: the loudness budgets (docs/specs/S38-loudness.md R16, R17, AC8), in CPU time, so that
// a loaded machine's waiting does not count (its shared core's slowness still does: judge the budgets
// on an otherwise idle machine).
//
//   je-bench-audio [--json <file>]
//
// AudioMeterBench: AudioMeter on a 3-minute stereo 48 kHz signal, as a file and as a stream, with the
// bands and without. LimiterBench: one stereo bus through the limiter at its defaults and with the
// true-peak detector and 1.5 ms of lookahead, in the 1024-frame blocks of a mix. PitchShiftBench: one stereo
// bus through the Pitch Shifter (S97 REQ-52) at a demon's, a high voice's and the extreme pitches, at its off
// value and on silence, beside the Reverb effect, in 512-frame blocks (SoLoud's granularity), per block. Each
// is the least of 5 runs, the one a loaded machine disturbed the least. tools/perf/check_bench.py gates the
// JSON with tools/perf/bench-thresholds.json.

#include "BenchUtil.h"

#include "audio/AudioFilters.h"
#include "audio/AudioMeter.h"

#include "soloud_freeverbfilter.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <cstring>
#include <memory>
#include <random>
#include <utility>
#include <vector>

using namespace jasperengine;

namespace {

    constexpr unsigned int kBenchRate = 48000;
    constexpr int kBenchRuns = 5;

    double cpuSeconds() {
        return (double)std::clock() / (double)CLOCKS_PER_SEC;
    }

    template <typename Work>
    double leastCpuSeconds(Work work) {
        double least = 1e30;
        for (int run = 0; run < kBenchRuns; run++) {
            const double start = cpuSeconds();
            work();
            least = std::min(least, cpuSeconds() - start);
        }
        return least;
    }

    // music-like: a tone and noise under a slow swell
    std::vector<float> benchSignal(double seconds, double level) {
        const size_t frames = (size_t)(seconds * kBenchRate);
        std::vector<float> samples(frames * 2);
        std::mt19937 generator(3);
        std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
        const double twoPi = 2.0 * 3.14159265358979323846;
        for (size_t i = 0; i < frames; i++) {
            const double t = (double)i / kBenchRate;
            const double swell = 0.2 + 0.8 * std::fabs(std::sin(twoPi * 0.3 * t));
            const double tone = 0.3 * std::sin(twoPi * 440.0 * t);
            samples[i * 2] = (float)(level * swell * (tone + 0.1 * noise(generator)));
            samples[i * 2 + 1] = (float)(level * swell * (tone + 0.1 * noise(generator)));
        }
        return samples;
    }

    double limiterCorePercent(LimiterFilter& filter, const std::vector<float>& signal, double seconds) {
        const unsigned int block = 1024;
        const size_t frames = signal.size() / 2;
        std::vector<float> planar(block * 2);
        const double cpu = leastCpuSeconds([&]() {
            std::unique_ptr<SoLoud::FilterInstance> instance(filter.createInstance());
            for (size_t position = 0; position + block <= frames; position += block) {
                for (unsigned int i = 0; i < block; i++) {
                    planar[i] = signal[(position + i) * 2];
                    planar[block + i] = signal[(position + i) * 2 + 1];
                }
                instance->filter(planar.data(), block, block, 2, (float)kBenchRate, 0.0);
            }
        });
        return cpu / seconds * 100.0;
    }

    // a voiced sound and a little breath: ten harmonics of 120 Hz under a slow swell, and noise
    std::vector<float> benchVoice(double seconds) {
        const size_t frames = (size_t)(seconds * kBenchRate);
        std::vector<float> samples(frames * 2);
        std::mt19937 generator(5);
        std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
        const double twoPi = 2.0 * 3.14159265358979323846;
        for (size_t i = 0; i < frames; i++) {
            const double t = (double)i / kBenchRate;
            double voiced = 0.0;
            for (int k = 1; k <= 10; k++) voiced += std::sin(twoPi * 120.0 * k * t) / k;
            const double swell = 0.3 + 0.7 * std::fabs(std::sin(twoPi * 0.5 * t));
            samples[i * 2] = (float)(0.2 * swell * voiced + 0.01 * noise(generator));
            samples[i * 2 + 1] = (float)(0.2 * swell * voiced + 0.01 * noise(generator));
        }
        return samples;
    }

    // CPU microseconds per 512-frame stereo block of a filter, the least of the runs
    double filterBlockMicroseconds(SoLoud::Filter& filter, const std::vector<float>& signal) {
        const unsigned int block = 512;
        const size_t frames = signal.size() / 2;
        const size_t blocks = frames / block;
        std::vector<float> planar(block * 2);
        const double cpu = leastCpuSeconds([&]() {
            std::unique_ptr<SoLoud::FilterInstance> instance(filter.createInstance());
            for (size_t position = 0; position + block <= frames; position += block) {
                for (unsigned int i = 0; i < block; i++) {
                    planar[i] = signal[(position + i) * 2];
                    planar[block + i] = signal[(position + i) * 2 + 1];
                }
                instance->filter(planar.data(), block, block, 2, (float)kBenchRate, 0.0);
            }
        });
        return cpu / (double)blocks * 1e6;
    }

    double pitchShiftBlockMicroseconds(float pitch, const std::vector<float>& signal) {
        PitchShiftFilter filter;
        filter.pitch = pitch;
        filter.sampleRate = (float)kBenchRate;
        return filterBlockMicroseconds(filter, signal);
    }

}

int main(int argc, char** argv) {
    bench::Results results("je-bench-audio");

    const double fileSeconds = 180.0;
    const std::vector<float> file = benchSignal(fileSeconds, 1.0);
    const size_t frames = file.size() / 2;
    double sink = 0.0;
    results.add("meter_file_3min_ms", leastCpuSeconds([&]() {
        sink += AudioMeter::measure(file.data(), frames, kBenchRate, 2).truePeakDb;
    }) * 1000.0, "ms");
    results.add("meter_file_3min_no_bands_ms", leastCpuSeconds([&]() {
        sink += AudioMeter::measure(file.data(), frames, kBenchRate, 2, false).truePeakDb;
    }) * 1000.0, "ms");
    results.add("meter_stream_core_pct", leastCpuSeconds([&]() {
        AudioMeter meter(kBenchRate, 2);
        for (size_t position = 0; position + 1024 <= frames; position += 1024) {
            meter.process(file.data() + position * 2, 1024);
        }
        meter.finish();
        sink += meter.result().truePeakDb;
    }) / fileSeconds * 100.0, "%");

    const double busSeconds = 30.0;
    const std::vector<float> hot = benchSignal(busSeconds, 4.0);
    LimiterFilter defaults;
    results.add("limiter_defaults_core_pct", limiterCorePercent(defaults, hot, busSeconds), "%");
    LimiterFilter truePeak;
    truePeak.lookahead = 1.5f;
    truePeak.truePeak = true;
    truePeak.sampleRate = (float)kBenchRate;
    results.add("limiter_true_peak_core_pct", limiterCorePercent(truePeak, hot, busSeconds), "%");

    const std::vector<float> voice = benchVoice(30.0);
    SoLoud::FreeverbFilter reverb;
    reverb.setParams(0.0f, 0.5f, 0.5f, 1.0f);
    const double reverbUs = filterBlockMicroseconds(reverb, voice);
    results.add("reverb_block_us", reverbUs, "us");
    double worst = 0.0;
    const std::pair<float, const char*> pitches[] = {{0.75f, "pitchshift_075_block_us"}, {1.85f, "pitchshift_185_block_us"},
                                                     {0.5f, "pitchshift_050_block_us"}, {2.0f, "pitchshift_200_block_us"}};
    for (const auto& [pitch, name] : pitches) {
        const double us = pitchShiftBlockMicroseconds(pitch, voice);
        worst = std::max(worst, us);
        results.add(name, us, "us");
    }
    results.add("pitchshift_worst_over_reverb", worst / reverbUs, "x");
    results.add("pitchshift_off_block_us", pitchShiftBlockMicroseconds(1.0f, voice), "us");
    const std::vector<float> silence(voice.size(), 0.0f);
    results.add("pitchshift_silence_block_us", pitchShiftBlockMicroseconds(0.75f, silence), "us");

    auto chorus = [&](float feedback, bool off, const std::vector<float>& input) {
        auto filter = EffectFilters::make(AudioEffectType::Chorus, [&](const AudioEffectParamInfo& p) {
            if (std::strcmp(p.name, "delayMs") == 0) return 54.2f;
            if (std::strcmp(p.name, "rate") == 0) return 7.4f;
            if (std::strcmp(p.name, "depth") == 0) return 0.39f;
            if (std::strcmp(p.name, "feedback") == 0) return feedback;
            if (std::strcmp(p.name, "dry") == 0) return off ? 1.0f : 0.7f;
            if (off) return 0.0f;
            return std::strcmp(p.name, "wet2") == 0 ? 0.708f : 1.0f;
        }, (float)kBenchRate);
        return filterBlockMicroseconds(*filter, input);
    };
    results.add("chorus_voice_block_us", chorus(0.09f, false, voice), "us");
    results.add("chorus_feedback_block_us", chorus(0.95f, false, voice), "us");
    results.add("chorus_off_block_us", chorus(0.0f, true, voice), "us");
    results.add("chorus_silence_block_us", chorus(0.09f, false, silence), "us");

    std::printf("(checksum %g)\n", sink);
    const char* path = bench::jsonPath(argc, argv, "je-bench-audio.json");
    return results.write(path) ? 0 : 1;
}
