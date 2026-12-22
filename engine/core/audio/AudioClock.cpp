// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AudioClock.h"

#include <algorithm>
#include <chrono>
#include <cmath>

using namespace jasperengine;

void AudioClock::reset(unsigned int rate) {
    sampleRate = rate;
    accumulated = 0.0;
    frames = 0;
}

uint32_t AudioClock::advance(double seconds) {
    if (!(seconds > 0.0)) return 0;
    accumulated += seconds;
    const uint64_t due = (uint64_t)std::llround(accumulated * sampleRate);
    const uint32_t count = due > frames ? (uint32_t)(due - frames) : 0;
    frames += count;
    return count;
}

uint32_t AudioClock::peek(double seconds) const {
    if (!(seconds > 0.0)) return 0;
    const uint64_t due = (uint64_t)std::llround((accumulated + seconds) * sampleRate);
    return due > frames ? (uint32_t)(due - frames) : 0;
}

uint64_t AudioClock::cursor() const {
    return frames;
}

double AudioClock::seconds() const {
    return sampleRate > 0 ? (double)frames / sampleRate : 0.0;
}

double AudioSmoothClock::now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

AudioMixedBlock AudioSmoothClock::mixed(double seenPosition, double seenTime, double position, double streamTime, double speed,
                                        double mixedAt) {
    AudioMixedBlock block;
    block.valid = true;
    block.end = position;
    block.seconds = std::max(0.0, streamTime - seenTime);
    block.mixedAt = mixedAt;
    // a fader moves the speed within the mix that advanced the position, so the span this speed
    // gives is only near the real one: twice it still tells a jump from a block
    const double span = block.seconds * std::max(0.0, speed);
    const bool continues = seenPosition <= position && seenPosition >= position - 2.0 * span;
    block.start = continues ? seenPosition : std::max(0.0, position - span);
    return block;
}

double AudioSmoothClock::estimate(const AudioMixedBlock& block, double now) {
    const double elapsed = now - block.mixedAt;
    if (!(block.seconds > 0.0) || !(block.end > block.start) || !(elapsed < block.seconds)) return block.end;
    if (!(elapsed > 0.0)) return block.start;
    return std::min(block.end, block.start + (block.end - block.start) * (elapsed / block.seconds));
}

double AudioSmoothClock::position(const AudioMixedBlock& block, double cursor, double now) {
    return block.valid && cursor >= block.end ? estimate(block, now) : cursor;
}
