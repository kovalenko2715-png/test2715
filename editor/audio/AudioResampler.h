// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The audio cook's sample rate converter (Sample Rate Setting Optimize and Override): a polyphase
// Kaiser-windowed sinc that lowers a rate by any ratio of whole rates. Passband to 0.45 of the new
// rate, stopband from its Nyquist at 100 dB by design (AudioCookTest measures both), the gain at DC
// exactly 1. Before the first and after the last input frame the input holds its edge sample, so
// a clip neither fades in from silence nor rings into its start. The output has exactly
// outputFrames(...) frames, and the same input gives the same samples (double arithmetic, compiled
// without contraction).

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace jasperengine::editor {

    class AudioResampler {
    public:
        // inRate down to outRate (outRate <= inRate; equal rates copy)
        AudioResampler(unsigned int inRate, unsigned int outRate, unsigned int channels);

        // round(frames x outRate / inRate), halves up: the length of the converted clip
        static uint64_t outputFrames(uint64_t inFrames, unsigned int inRate, unsigned int outRate);

        // Appends input: channel c's frame i at planar[c * stride + i], i < frames
        void push(const float* planar, size_t frames, size_t stride);
        // Moves the output frames the input so far decides into out (one vector per channel, appended);
        // with last, every remaining frame of the clip (no push after it)
        void pull(std::vector<std::vector<float>>& out, bool last);

        // taps per output frame (the cost)
        size_t taps() const { return (size_t)half * 2; }

    private:
        unsigned int channels = 1;
        uint64_t up = 1;            // out / gcd
        uint64_t down = 1;          // in / gcd
        int half = 0;               // the filter reaches half - 1 frames before, half after
        std::vector<double> table;  // up phases x 2 * half coefficients
        std::vector<std::vector<float>> input;  // per channel, from frame `base`
        uint64_t base = 0;
        uint64_t pushed = 0;
        uint64_t produced = 0;
        std::vector<float> first;   // each channel's frame 0, held before it
        bool copying = false;

        float at(unsigned int channel, int64_t frame, uint64_t total) const;
    };

}
