// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AudioResampler.h"

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <numeric>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

constexpr double resamplerPi = 3.14159265358979323846;
// the design: stopband attenuation (dB), passband edge and stopband edge as shares of the new rate
constexpr double RESAMPLER_ATTENUATION_DB = 100.0;
constexpr double RESAMPLER_PASS_EDGE = 0.45;
constexpr double RESAMPLER_STOP_EDGE = 0.5;

// the modified Bessel function of order 0 (Kaiser's window), by its power series
double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    const double quarter = x * x / 4.0;
    for (int k = 1; k < 500; k++) {
        term *= quarter / ((double)k * (double)k);
        sum += term;
        if (term < sum * 1e-21) break;
    }
    return sum;
}

} // namespace

uint64_t AudioResampler::outputFrames(uint64_t inFrames, unsigned int inRate, unsigned int outRate) {
    if (inRate == 0 || inRate == outRate) return inFrames;
    const uint64_t g = std::gcd((uint64_t)inRate, (uint64_t)outRate);
    const uint64_t up = outRate / g, down = inRate / g;
    return (inFrames * up + down / 2) / down;
}

AudioResampler::AudioResampler(unsigned int inRate, unsigned int outRate, unsigned int channelCount)
    : channels(std::max(1u, channelCount)), input(std::max(1u, channelCount)), first(std::max(1u, channelCount), 0.0f) {
    copying = inRate == 0 || outRate == 0 || outRate >= inRate;
    if (copying) return;
    const uint64_t g = std::gcd((uint64_t)inRate, (uint64_t)outRate);
    up = outRate / g;
    down = inRate / g;
    // in cycles per input frame: the cutoff halfway through the transition band, Kaiser's length
    // and beta for the attenuation over that band
    const double ratio = (double)outRate / (double)inRate;
    const double cutoff = 0.5 * (RESAMPLER_PASS_EDGE + RESAMPLER_STOP_EDGE) * ratio;
    const double transition = (RESAMPLER_STOP_EDGE - RESAMPLER_PASS_EDGE) * ratio;
    const double length = (RESAMPLER_ATTENUATION_DB - 7.95) / (2.285 * 2.0 * resamplerPi * transition);
    half = std::max(2, (int)std::ceil(length / 2.0));
    const double beta = 0.1102 * (RESAMPLER_ATTENUATION_DB - 8.7);
    const double norm = besselI0(beta);
    const int taps = 2 * half;
    table.assign((size_t)up * (size_t)taps, 0.0);
    for (uint64_t p = 0; p < up; p++) {
        const double frac = (double)p / (double)up;
        double* row = &table[(size_t)p * (size_t)taps];
        double sum = 0.0;
        for (int k = -(half - 1); k <= half; k++) {
            const double d = (double)k - frac;
            const double x = d / (double)half;
            if (std::fabs(x) > 1.0) continue;
            const double arg = 2.0 * cutoff * d;
            const double sinc = arg == 0.0 ? 1.0 : std::sin(resamplerPi * arg) / (resamplerPi * arg);
            const double window = besselI0(beta * std::sqrt(1.0 - x * x)) / norm;
            const double h = 2.0 * cutoff * sinc * window;
            row[k + half - 1] = h;
            sum += h;
        }
        // each phase sums to 1: a constant passes exactly
        for (int t = 0; t < taps; t++) row[t] /= sum;
    }
}

void AudioResampler::push(const float* planar, size_t frames, size_t stride) {
    for (unsigned int c = 0; c < channels; c++) {
        if (pushed == 0 && frames > 0) first[c] = planar[(size_t)c * stride];
        input[c].insert(input[c].end(), planar + (size_t)c * stride, planar + (size_t)c * stride + frames);
    }
    pushed += frames;
}

float AudioResampler::at(unsigned int channel, int64_t frame, uint64_t total) const {
    if (frame < 0) return first[channel];
    if ((uint64_t)frame >= total) frame = (int64_t)total - 1;
    return input[channel][(size_t)((uint64_t)frame - base)];
}

void AudioResampler::pull(std::vector<std::vector<float>>& out, bool last) {
    out.resize(channels);
    if (copying) {
        for (unsigned int c = 0; c < channels; c++) {
            out[c].insert(out[c].end(), input[c].begin(), input[c].end());
            input[c].clear();
        }
        base = pushed;
        produced = pushed;
        return;
    }
    const uint64_t total = last ? outputFrames(pushed, (unsigned int)down, (unsigned int)up) : UINT64_MAX;
    const int taps = 2 * half;
    while (produced < total) {
        const uint64_t position = produced * down;
        const uint64_t frame = position / up;
        const uint64_t phase = position % up;
        if (!last && frame + (uint64_t)half >= pushed) break;
        if (pushed == 0) break;
        const double* row = &table[(size_t)phase * (size_t)taps];
        for (unsigned int c = 0; c < channels; c++) {
            double sum = 0.0;
            const int64_t from = (int64_t)frame - (half - 1);
            // the frames the filter reads, all inside the input: no edge to hold
            if (from >= (int64_t)base && frame + (uint64_t)half < pushed) {
                const float* x = &input[c][(size_t)((uint64_t)from - base)];
                for (int t = 0; t < taps; t++) sum += row[t] * (double)x[t];
            } else {
                for (int t = 0; t < taps; t++) sum += row[t] * (double)at(c, from + t, pushed);
            }
            out[c].push_back((float)sum);
        }
        produced++;
    }
    // drop what no later output frame reads, keeping the last frame (held past the end)
    const uint64_t next = produced * down / up;
    uint64_t keepFrom = next >= (uint64_t)(half - 1) ? next - (uint64_t)(half - 1) : 0;
    if (pushed > 0) keepFrom = std::min(keepFrom, pushed - 1);
    if (keepFrom > base) {
        for (unsigned int c = 0; c < channels; c++) input[c].erase(input[c].begin(), input[c].begin() + (std::ptrdiff_t)(keepFrom - base));
        base = keepFrom;
    }
}
