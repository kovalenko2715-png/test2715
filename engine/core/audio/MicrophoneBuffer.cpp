// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "MicrophoneBuffer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace jasperengine;

void MicrophoneBuffer::allocate(uint32_t newCapacity, bool newLoop){
    release();
    if (newCapacity == 0) return;
    data.reset(new float[newCapacity]);
    capacity = newCapacity;
    loop = newLoop;
}

void MicrophoneBuffer::release(){
    data.reset();
    capacity = 0;
    loop = false;
    written.store(0, std::memory_order_relaxed);
    level.store(0.0f, std::memory_order_relaxed);
    peak.store(0.0f, std::memory_order_relaxed);
}

void MicrophoneBuffer::write(const float* frames, uint32_t count){
    if (!data || count == 0) return;
    const uint64_t at = written.load(std::memory_order_relaxed);
    uint32_t kept = count;
    if (!loop) {
        if (at >= capacity) return;
        kept = (uint32_t)std::min<uint64_t>(count, capacity - at);
    }
    double sum = 0.0;
    float largest = 0.0f;
    for (uint32_t i = 0; i < count; i++) {
        const float value = std::isfinite(frames[i]) ? frames[i] : 0.0f;
        sum += (double)value * value;
        largest = std::max(largest, std::fabs(value));
    }
    uint32_t done = 0;
    while (done < kept) {
        const uint32_t slot = (uint32_t)((at + done) % capacity);
        const uint32_t run = std::min(kept - done, capacity - slot);
        std::memcpy(&data[slot], frames + done, run * sizeof(float));
        done += run;
    }
    level.store((float)std::sqrt(sum / count), std::memory_order_relaxed);
    peak.store(std::min(largest, 1.0f), std::memory_order_relaxed);
    // the frames first, then the count that makes them readable
    written.store(at + kept, std::memory_order_release);
}

uint64_t MicrophoneBuffer::getWritten() const{
    return written.load(std::memory_order_acquire);
}

bool MicrophoneBuffer::isFull() const{
    return data && !loop && getWritten() >= capacity;
}

float MicrophoneBuffer::getLevel() const{
    return std::min(level.load(std::memory_order_relaxed), 1.0f);
}

float MicrophoneBuffer::getPeak() const{
    return peak.load(std::memory_order_relaxed);
}

void MicrophoneBuffer::getReadable(uint64_t& first, uint64_t& end) const{
    end = getWritten();
    first = 0;
    if (!data) {
        end = 0;
        return;
    }
    if (loop) {
        const uint64_t span = capacity > LOOP_MARGIN ? capacity - LOOP_MARGIN : 0;
        if (end > span) first = end - span;
    }
}

bool MicrophoneBuffer::copy(uint64_t first, uint32_t count, float* out) const{
    if (!data) return count == 0;
    uint64_t readableFirst = 0, readableEnd = 0;
    getReadable(readableFirst, readableEnd);
    if (first < readableFirst || first + count > readableEnd) return false;
    uint32_t done = 0;
    while (done < count) {
        const uint32_t slot = (uint32_t)((first + done) % capacity);
        const uint32_t run = std::min(count - done, capacity - slot);
        std::memcpy(out + done, &data[slot], run * sizeof(float));
        done += run;
    }
    // a writer that went round the buffer while this copied wrote over its first frames
    return !loop || getWritten() <= first + capacity;
}
