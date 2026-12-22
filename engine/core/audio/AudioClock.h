// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef AUDIOCLOCK_H
#define AUDIOCLOCK_H

#include "Export.h"

#include <cstdint>

namespace jasperengine {

    // Turns game time into sample frames with no rounding piling up: each advance gives what
    // brings the cursor to round(all the time so far x rate) (144 fps at 44.1 kHz is 306.25 frames
    // a frame: rounded each time, 48 ms a minute behind the game).
    class JASPERENGINE_API AudioClock {
    public:
        void reset(unsigned int rate);
        // the frames to mix now; a zero or negative time mixes none
        uint32_t advance(double seconds);
        // what advance(seconds) would give now, the clock unchanged
        uint32_t peek(double seconds) const;
        uint64_t cursor() const;
        double seconds() const;

    private:
        unsigned int sampleRate = 0;
        double accumulated = 0.0;
        uint64_t frames = 0;
    };

    // One mix of a voice as the audio thread saw it: its stream position (seconds of the voice, at its
    // speed) before and after the mix, the output seconds the mix covered, and the steady clock then
    struct AudioMixedBlock {
        bool valid = false;
        double start = 0.0;
        double end = 0.0;
        double seconds = 0.0;
        double mixedAt = 0.0;
    };

    // A voice's position between two device callbacks, for visuals (Audio.getMusicSmoothPosition).
    // SoLoud moves a voice's position once a callback by the whole block (120 ms on some Android
    // devices), so an animation read from it steps. The estimate runs from the last block's start at
    // that block's own rate and stops at its end: it trails the mixed position by up to one block,
    // never passes it, and holds there when callbacks stop (a pause, a starved or closed device).
    class JASPERENGINE_API AudioSmoothClock {
    public:
        // the steady clock, seconds
        static double now();
        // the block a mix made, from the position and stream time the voice had at the previous mix
        // it read and at this one, at the voice's speed. It starts where the previous one ended, so the
        // estimate is continuous, unless the position jumped (a seek): then one block before its end.
        static AudioMixedBlock mixed(double seenPosition, double seenTime, double position, double streamTime, double speed,
                                     double mixedAt);
        static double estimate(const AudioMixedBlock& block, double now);
        // the position to show of a voice whose mixed position is `cursor`: the cursor itself without a
        // block (the first ask, a new voice) or behind one (a seek back), else the estimate through the
        // block. A mix that did not read the voice (a small device block its resampler had buffered) moved
        // the cursor past the block: the next block starts at this one's end, so the estimate holds there.
        static double position(const AudioMixedBlock& block, double cursor, double now);
    };

}

#endif //AUDIOCLOCK_H
