// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef MICROPHONEBUFFER_H
#define MICROPHONEBUFFER_H

#include "Export.h"

#include <atomic>
#include <cstdint>
#include <memory>

namespace jasperengine {

    // What a microphone recorded (docs/specs/microphone-capture.md R4-R7): mono frames, written by
    // one thread (a device's audio thread, or the main thread for the test source) and read by the
    // main thread, with no lock and no allocation once allocated. A buffer that loops keeps the
    // last `capacity` frames; one that does not stops at `capacity` (full). The level and the peak
    // are those of the last block written.
    class JASPERENGINE_API MicrophoneBuffer {
    public:
        // frames a reader keeps clear of the writer in a loop: a device writes at most a period
        // (a few thousand frames) while a copy runs
        static constexpr uint32_t LOOP_MARGIN = 8192;

        // main thread, with no writer: frames of room (0 releases it)
        void allocate(uint32_t capacity, bool loop);
        void release();
        uint32_t getCapacity() const { return capacity; }
        bool isLooping() const { return loop; }

        // the writer: appends `count` frames (a buffer that does not loop drops what does not fit)
        void write(const float* frames, uint32_t count);

        // frames written since the allocation (in a loop, also those written over)
        uint64_t getWritten() const;
        bool isFull() const;
        // RMS and the largest magnitude of the last block written, 0..1 (0 before any)
        float getLevel() const;
        float getPeak() const;

        // the frames a copy can still read: [first, end) of the frames written
        void getReadable(uint64_t& first, uint64_t& end) const;
        // copies the written frames [first, first + count) to out; false when some of them are not
        // written yet or were written over
        bool copy(uint64_t first, uint32_t count, float* out) const;

    private:
        std::unique_ptr<float[]> data;
        uint32_t capacity = 0;
        bool loop = false;
        std::atomic<uint64_t> written{0};
        std::atomic<float> level{0.0f};
        std::atomic<float> peak{0.0f};
    };

}

#endif //MICROPHONEBUFFER_H
