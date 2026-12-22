// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Pitch Shifter effect (docs/specs/S97-audio-gaps.md REQ-48 to REQ-54, D10). Written from the
// published method of pitch shifting by delay-line modulation, its splices lined up by the
// overlap-add alignment of SOLA (Roucos and Wilgus 1985) and WSOLA (Verhelst and Roelands 1993).
// Built at -O2 apart from AudioEffects.cpp (-Os) and without contraction, so every CPU picks the
// same splice points.

#include "AudioFilters.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

using namespace jasperengine;

namespace {

    // How far the reading tap's delay sweeps before the other one takes over, s
    constexpr double PITCH_SWEEP = 0.025;
    // the crossfade of a splice, s; also the window its correlation compares
    constexpr double PITCH_CROSSFADE = 0.010;
    // how far a splice may move to line up with the waveform, s, either way: a period of 83 Hz
    constexpr double PITCH_SEARCH = 0.006;
    // the shortest delay, frames: the cubic interpolation reads two frames past its point
    constexpr double PITCH_MIN_DELAY = 4.0;
    // the coarse search compares every 4th frame, then the best lag is refined frame by frame
    constexpr unsigned int PITCH_DECIMATION = 4;
    // the delay line, s of the largest rate it was sized for: the longest delay and the window behind it
    constexpr double PITCH_NEEDED = PITCH_SWEEP + 2.0 * PITCH_CROSSFADE + 2.0 * PITCH_SEARCH;
    constexpr unsigned int PITCH_CHANNELS = 2;
    constexpr float PITCH_OFF_TOLERANCE = 0.001f;
    constexpr float PITCH_OFF_WET = 1e-4f;

    float pitchClamp(float pitch) {
        return std::isfinite(pitch) ? std::clamp(pitch, 0.5f, 2.0f) : 1.0f;
    }

    class PitchShiftFilterInstance : public SoLoud::FilterInstance {
        PitchShiftFilter* parent;

        // planar, PITCH_CHANNELS x capacity
        std::vector<float> ring;
        unsigned int capacity = 0;
        unsigned int mask = 0;
        // frames written so far (it wraps; positions are taken with the mask)
        uint32_t head = 0;
        // the coarse search's two windows
        std::vector<float> reference;
        std::vector<float> candidates;

        // the window lengths at the rate of the block, frames
        double sweep = 0.0, crossfade = 1.0, search = 0.0, maxDelay = 0.0;
        float rate = 0.0f;

        // the reading tap, and the one a splice fades to
        double delayA = PITCH_MIN_DELAY;
        double delayB = PITCH_MIN_DELAY;
        bool splicing = false;
        double splicePosition = 0.0;
        // the share of the shifted signal in the output: it ramps over a crossfade when the effect
        // leaves or reaches its off values
        float engage = 0.0f;
        // the taps run (otherwise the input only goes into the ring)
        bool running = false;
        // frames of exact silence in a row: once the ring holds only those, a silent block is skipped
        uint64_t silentRun = 0;
        unsigned int spliceCount = 0;

        void setRate(float samplerate) {
            if (samplerate == rate) return;
            rate = samplerate;
            // a rate above the sized one shortens every window in proportion
            const double needed = PITCH_NEEDED * (double)samplerate;
            const double scale = std::min(1.0, (double)(capacity - 16) / std::max(needed, 1.0));
            sweep = PITCH_SWEEP * samplerate * scale;
            crossfade = std::max(8.0, PITCH_CROSSFADE * samplerate * scale);
            search = PITCH_SEARCH * samplerate * scale;
            maxDelay = PITCH_MIN_DELAY + crossfade + sweep + 2.0 * search + 2.0;
        }

        float at(unsigned int channel, uint32_t position) const {
            return ring[(size_t)channel * capacity + (position & mask)];
        }

        float mono(uint32_t position, unsigned int channels) const {
            return channels > 1 ? at(0, position) + at(1, position) : at(0, position);
        }

        // the delay a tap starts with when the taps start: pitched down it reads the newest frames,
        // pitched up it needs the longest delay to fall from
        double startDelay(float pitch) const {
            if (pitch <= 1.0f) return PITCH_MIN_DELAY;
            return PITCH_MIN_DELAY + crossfade * (pitch - 1.0f) + sweep + search;
        }

        // Catmull-Rom at the delay (the newest frame is head - 1)
        float tap(unsigned int channel, double delay) const {
            const double whole = std::floor(delay);
            const float t = (float)(1.0 - (delay - whole));
            const uint32_t i0 = head - (uint32_t)whole - 1u;
            const float xm1 = at(channel, i0 - 1u);
            const float x0 = at(channel, i0);
            const float x1 = at(channel, i0 + 1u);
            const float x2 = at(channel, i0 + 2u);
            return x0 + 0.5f * t * (x1 - xm1 + t * (2.0f * xm1 - 5.0f * x0 + 4.0f * x1 - x2 + t * (3.0f * (x0 - x1) + x2 - xm1)));
        }

        // The splice's lag in [-search, search] whose window of `length` frames, ending at the frame the
        // new tap reads (nominal delay + lag), looks most like the one ending at the frame tap A reads.
        int bestLag(double nominal, unsigned int channels) {
            const int range = (int)search;
            const unsigned int length = (unsigned int)crossfade;
            const uint32_t endA = head - (uint32_t)std::lround(delayA) - 1u;
            const uint32_t nominalEnd = head - (uint32_t)std::lround(nominal) - 1u;
            if (range < (int)PITCH_DECIMATION) return 0;

            // coarse: every PITCH_DECIMATION-th frame; lag index m runs from +range (the earliest window)
            const unsigned int points = length / PITCH_DECIMATION;
            const unsigned int lags = (unsigned int)(2 * range) / PITCH_DECIMATION + 1;
            float energyA = 0.0f;
            for (unsigned int j = 0; j < points; j++) {
                const float x = mono(endA - (length - 1u) + j * PITCH_DECIMATION, channels);
                reference[j] = x;
                energyA += x * x;
            }
            // silence (or nearly): no waveform to line up with
            if (!(energyA > 1e-12f)) return 0;
            const uint32_t first = nominalEnd - (uint32_t)range - (length - 1u);
            for (unsigned int k = 0; k < points + lags - 1; k++) {
                candidates[k] = mono(first + k * PITCH_DECIMATION, channels);
            }
            float energy = 0.0f;
            for (unsigned int j = 0; j < points; j++) energy += candidates[j] * candidates[j];
            int best = 0;
            float bestScore = -2.0f;
            for (unsigned int m = 0; m < lags; m++) {
                if (m > 0) {
                    const float gone = candidates[m - 1];
                    const float added = candidates[m + points - 1];
                    energy = std::max(0.0f, energy - gone * gone + added * added);
                }
                float dot = 0.0f;
                for (unsigned int j = 0; j < points; j++) dot += reference[j] * candidates[m + j];
                const float score = dot / std::sqrt(energyA * energy + 1e-20f);
                if (score > bestScore) {
                    bestScore = score;
                    best = range - (int)(m * PITCH_DECIMATION);
                }
            }

            // fine: each frame around it, on the whole window; the coarse grid is PITCH_DECIMATION
            // apart, so the best frame is within half of that
            int refined = best;
            float refinedScore = -2.0f;
            const int half = (int)PITCH_DECIMATION / 2;
            for (int lag = best - half; lag <= best + half; lag++) {
                if (lag < -range || lag > range) continue;
                const uint32_t endB = nominalEnd - (uint32_t)lag;
                float dot = 0.0f, eA = 0.0f, eB = 0.0f;
                for (unsigned int j = 0; j < length; j++) {
                    const float a = mono(endA - j, channels);
                    const float b = mono(endB - j, channels);
                    dot += a * b;
                    eA += a * a;
                    eB += b * b;
                }
                const float score = dot / std::sqrt(eA * eB + 1e-20f);
                if (score > refinedScore) {
                    refinedScore = score;
                    refined = lag;
                }
            }
            return refined;
        }

        void beginSplice(float pitch, unsigned int channels) {
            // pitched down the new tap goes back to the newest frames, pitched up back by a sweep
            double nominal = pitch < 1.0f ? PITCH_MIN_DELAY + search : std::min(delayA + sweep + search, maxDelay - search);
            nominal = std::floor(nominal) + (delayA - std::floor(delayA));
            const int lag = bestLag(nominal, channels);
            delayB = std::clamp(nominal + lag, PITCH_MIN_DELAY, maxDelay);
            splicing = true;
            splicePosition = 0.0;
            spliceCount++;
        }

        void restartTaps(float pitch) {
            delayA = startDelay(pitch);
            delayB = delayA;
            splicing = false;
        }

        static bool silent(const float* buffer, unsigned int samples, unsigned int bufferSize, unsigned int channels) {
            for (unsigned int c = 0; c < channels; c++) {
                const float* data = buffer + (size_t)c * bufferSize;
                for (unsigned int i = 0; i < samples; i++) {
                    if (data[i] != 0.0f) return false;
                }
            }
            return true;
        }

        // the block goes into the ring as it is (non-finite samples as 0) and is not changed
        void keep(const float* buffer, unsigned int samples, unsigned int bufferSize, unsigned int channels) {
            for (unsigned int c = 0; c < channels; c++) {
                const float* data = buffer + (size_t)c * bufferSize;
                float* line = ring.data() + (size_t)c * capacity;
                for (unsigned int i = 0; i < samples; i++) {
                    const float x = data[i];
                    line[(head + i) & mask] = std::isfinite(x) ? x : 0.0f;
                }
            }
        }

    public:
        explicit PitchShiftFilterInstance(PitchShiftFilter* parent): parent(parent) {
            initParams(PitchShiftFilter::ATTRIBUTE_COUNT);
            mParam[PitchShiftFilter::PITCH] = pitchClamp(parent->pitch);
            // made on the main thread: everything the mix uses is allocated here
            const double sized = 2.0 * std::max(48000.0, (double)parent->sampleRate);
            capacity = 1024;
            while ((double)capacity < PITCH_NEEDED * sized + 16.0) capacity *= 2;
            mask = capacity - 1;
            ring.assign((size_t)PITCH_CHANNELS * capacity, 0.0f);
            reference.assign(capacity / PITCH_DECIMATION + 1, 0.0f);
            candidates.assign(2 * (capacity / PITCH_DECIMATION) + 2, 0.0f);
            setRate(48000.0f);
            restartTaps(mParam[PitchShiftFilter::PITCH]);
        }

        void filter(float* buffer, unsigned int samples, unsigned int bufferSize, unsigned int channels, float samplerate, SoLoud::time time) override {
            updateParams(time);
            if (samples == 0 || channels == 0 || !(samplerate > 0.0f)) return;
            // channels past the second pass as they are
            const unsigned int active = std::min(channels, PITCH_CHANNELS);
            const float pitch = pitchClamp(mParam[PitchShiftFilter::PITCH]);
            const float wet = std::clamp(mParam[PitchShiftFilter::WET], 0.0f, 1.0f);
            const float target = AudioEffects::pitchShiftOff(pitch, wet) ? 0.0f : 1.0f;
            setRate(samplerate);

            // the ring already holds nothing but silence: a silent block changes nothing
            if (silentRun >= capacity && silent(buffer, samples, bufferSize, active)) {
                head += samples;
                silentRun += samples;
                if (running) {
                    restartTaps(pitch);
                    engage = target;
                    running = target > 0.0f;
                }
                return;
            }

            if (!running && target == 0.0f) {
                // off: untouched, only kept for a start
                keep(buffer, samples, bufferSize, active);
                silentRun = silent(buffer, samples, bufferSize, active) ? silentRun + samples : 0;
                head += samples;
                return;
            }
            if (!running) {
                running = true;
                engage = 0.0f;
                restartTaps(pitch);
            }

            const double step = 1.0 - (double)pitch;
            const float engageStep = (float)(1.0 / crossfade);
            const double downAt = PITCH_MIN_DELAY + search + sweep;
            const double upAt = PITCH_MIN_DELAY + crossfade * std::max(0.0, -step);
            float input[PITCH_CHANNELS];
            for (unsigned int i = 0; i < samples; i++) {
                bool zero = true;
                for (unsigned int c = 0; c < active; c++) {
                    const float x = buffer[i + (size_t)c * bufferSize];
                    input[c] = std::isfinite(x) ? x : 0.0f;
                    ring[(size_t)c * capacity + (head & mask)] = input[c];
                    zero = zero && input[c] == 0.0f;
                }
                head++;
                silentRun = zero ? silentRun + 1 : 0;

                if (engage < target) engage = std::min(target, engage + engageStep);
                else if (engage > target) engage = std::max(target, engage - engageStep);

                if (!splicing && ((step > 0.0 && delayA >= downAt) || (step < 0.0 && delayA <= upAt) ||
                                  delayA > maxDelay || delayA < PITCH_MIN_DELAY)) {
                    delayA = std::clamp(delayA, PITCH_MIN_DELAY, maxDelay);
                    beginSplice(pitch, active);
                }

                const float mix = wet * engage;
                if (splicing) {
                    // smoothstep: the two gains sum to 1, and lined-up taps carry the same waveform
                    const float s = (float)(splicePosition / crossfade);
                    const float gainB = s * s * (3.0f - 2.0f * s);
                    for (unsigned int c = 0; c < active; c++) {
                        const float a = tap(c, delayA);
                        const float b = tap(c, delayB);
                        const float shifted = a + (b - a) * gainB;
                        buffer[i + (size_t)c * bufferSize] = input[c] + (shifted - input[c]) * mix;
                    }
                    delayB = std::clamp(delayB + step, PITCH_MIN_DELAY, maxDelay);
                    splicePosition += 1.0;
                    if (splicePosition >= crossfade) {
                        delayA = delayB;
                        splicing = false;
                    } else {
                        delayA = std::clamp(delayA + step, PITCH_MIN_DELAY, maxDelay);
                    }
                } else {
                    for (unsigned int c = 0; c < active; c++) {
                        buffer[i + (size_t)c * bufferSize] = input[c] + (tap(c, delayA) - input[c]) * mix;
                    }
                    delayA += step;
                }
            }
            parent->shiftedFrames.fetch_add(samples, std::memory_order_relaxed);
            if (spliceCount) {
                parent->splices.fetch_add(spliceCount, std::memory_order_relaxed);
                spliceCount = 0;
            }
            // faded out to the input: from the next block it is untouched
            if (target == 0.0f && engage == 0.0f) running = false;
        }
    };

}

bool AudioEffects::pitchShiftOff(float pitch, float wet) {
    return std::fabs(pitchClamp(pitch) - 1.0f) < PITCH_OFF_TOLERANCE || !(wet > PITCH_OFF_WET);
}

float AudioEffects::pitchShiftLatency(float pitch, float wet) {
    if (pitchShiftOff(pitch, wet)) return 0.0f;
    pitch = pitchClamp(pitch);
    // pitched down a tap's delay climbs from about the search span through a sweep; pitched up it
    // falls through a sweep and a search span to where a crossfade still fits
    if (pitch < 1.0f) return (float)(PITCH_SEARCH + 0.5 * PITCH_SWEEP);
    return (float)(PITCH_CROSSFADE * (pitch - 1.0f) + 0.5 * (PITCH_SWEEP + PITCH_SEARCH));
}

float AudioEffects::pitchShiftTail(float pitch, float wet) {
    if (pitchShiftOff(pitch, wet)) return 0.0f;
    return (float)(PITCH_CROSSFADE + PITCH_SWEEP + 2.0 * PITCH_SEARCH);
}

int PitchShiftFilter::getParamCount() {
    return ATTRIBUTE_COUNT;
}

const char* PitchShiftFilter::getParamName(unsigned int index) {
    switch (index) {
        case WET: return "Wet";
        case PITCH: return "Pitch";
    }
    return nullptr;
}

unsigned int PitchShiftFilter::getParamType(unsigned int) {
    return FLOAT_PARAM;
}

float PitchShiftFilter::getParamMax(unsigned int index) {
    return index == PITCH ? 2.0f : 1.0f;
}

float PitchShiftFilter::getParamMin(unsigned int index) {
    return index == PITCH ? 0.5f : 0.0f;
}

SoLoud::FilterInstance* PitchShiftFilter::createInstance() {
    return new PitchShiftFilterInstance(this);
}
