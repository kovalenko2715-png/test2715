// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "audio/AudioClock.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace AudioClockTest_cpp {

using namespace jasperengine;

TEST(AudioClockTest, SixtyFpsAt48kMixes800AFrame) {
    AudioClock clock;
    clock.reset(48000);
    for (int frame = 0; frame < 3600; frame++) {
        ASSERT_EQ(clock.advance(1.0 / 60.0), 800u) << "frame " << frame;
    }
    EXPECT_EQ(clock.cursor(), 2880000u);
    EXPECT_DOUBLE_EQ(clock.seconds(), 60.0);
}

TEST(AudioClockTest, NoDriftAt144FpsAnd44k) {
    AudioClock clock;
    clock.reset(44100);
    uint64_t total = 0;
    for (int frame = 0; frame < 144 * 60; frame++) total += clock.advance(1.0 / 144.0);
    EXPECT_EQ(total, (uint64_t)std::llround(60.0 * 44100.0));
    EXPECT_EQ(clock.cursor(), total);
}

TEST(AudioClockTest, ZeroAndNegativeTimeMixNothing) {
    AudioClock clock;
    clock.reset(48000);
    EXPECT_EQ(clock.advance(0.0), 0u);
    EXPECT_EQ(clock.advance(-1.0), 0u);
    EXPECT_EQ(clock.advance(std::nan("")), 0u);
    EXPECT_EQ(clock.cursor(), 0u);
    EXPECT_EQ(clock.advance(0.5), 24000u);
    EXPECT_EQ(clock.advance(-0.5), 0u);
    EXPECT_EQ(clock.cursor(), 24000u);
}

TEST(AudioClockTest, ResetStartsOverAtTheNewRate) {
    AudioClock clock;
    clock.reset(48000);
    clock.advance(1.0);
    clock.reset(44100);
    EXPECT_EQ(clock.cursor(), 0u);
    EXPECT_EQ(clock.seconds(), 0.0);
    EXPECT_EQ(clock.advance(1.0), 44100u);
}

// ---- the smooth position (#1201): a phone's device mixing 5316 frames a callback at 44.1 kHz, read at 60 Hz

namespace {

    constexpr double SMOOTH_RATE = 44100.0;
    constexpr double SMOOTH_BLOCK = 5316.0 / SMOOTH_RATE;
    constexpr double SMOOTH_READ = 1.0 / 60.0;
    constexpr double SMOOTH_EPS = 1e-9;

    // what Audio.getMusicSmoothPosition shows of the voice at `now`
    double smoothShown(const AudioMixedBlock& block, double cursor, double now) {
        return AudioSmoothClock::position(block, cursor, now);
    }

    // the voice as SoLoud moves it: each callback adds the whole block to its stream time and, at its
    // speed, to its position; the voice stamps the block as MusicSequenceSourceInstance does
    struct SmoothDevice {
        double speed = 1.0;
        double position = 0.0;
        double streamTime = 0.0;
        double seenPosition = 0.0;
        double seenTime = 0.0;
        AudioMixedBlock block;

        void mix(double at) {
            streamTime += SMOOTH_BLOCK;
            position += SMOOTH_BLOCK * speed;
            block = AudioSmoothClock::mixed(seenPosition, seenTime, position, streamTime, speed, at);
            seenPosition = position;
            seenTime = streamTime;
        }
    };

    struct SmoothRead {
        double at = 0.0;
        double cursor = 0.0;
        double shown = 0.0;
    };

    // callbacks at `callbacks` (ascending seconds; `before(device, k)` runs before the k-th), the game reading
    // once a 60 Hz frame until `until`
    std::vector<SmoothRead> smoothRun(SmoothDevice& device, const std::vector<double>& callbacks, double until,
                                      const std::function<void(SmoothDevice&, size_t)>& before = nullptr) {
        std::vector<SmoothRead> reads;
        size_t next = 0;
        for (double at = 0.003; at < until; at += SMOOTH_READ) {
            while (next < callbacks.size() && callbacks[next] <= at) {
                if (before) before(device, next);
                device.mix(callbacks[next]);
                next++;
            }
            reads.push_back({at, device.position, smoothShown(device.block, device.position, at)});
        }
        return reads;
    }

    std::vector<double> evenCallbacks(double until) {
        std::vector<double> out;
        for (double at = 0.0; at < until; at += SMOOTH_BLOCK) out.push_back(at);
        return out;
    }

    // never back, never ahead of the mixed position, never more than `behind` behind it
    void expectTrailsTheCursor(const std::vector<SmoothRead>& reads, double behind) {
        for (size_t i = 0; i < reads.size(); i++) {
            ASSERT_LE(reads[i].shown, reads[i].cursor + SMOOTH_EPS) << "read " << i;
            ASSERT_GE(reads[i].shown, reads[i].cursor - behind - SMOOTH_EPS) << "read " << i;
            if (i > 0) {
                ASSERT_GE(reads[i].shown, reads[i - 1].shown - SMOOTH_EPS) << "went back at read " << i;
            }
        }
    }

    double largestStep(const std::vector<SmoothRead>& reads, size_t from = 1) {
        double out = 0.0;
        for (size_t i = std::max<size_t>(from, 1); i < reads.size(); i++) out = std::max(out, reads[i].shown - reads[i - 1].shown);
        return out;
    }

}

// the issue's phone over its 42 s: the mixed position steps 5316 frames at a time (as it must: scheduling reads
// it), the shown one moves by exactly the 60 Hz frame's time every frame
TEST(AudioSmoothClockTest, IsContinuousWhereTheMixedPositionStepsByTheDeviceBlock) {
    SmoothDevice device;
    const std::vector<SmoothRead> reads = smoothRun(device, evenCallbacks(42.0), 42.0);
    int changes = 0;
    for (size_t i = 1; i < reads.size(); i++) {
        const double step = reads[i].cursor - reads[i - 1].cursor;
        if (step > 0.0) {
            changes++;
            const long frames = std::lround(step * SMOOTH_RATE);
            EXPECT_TRUE(frames == 5316 || frames == 10632) << "the mixed position moves by whole blocks: " << frames;
        }
    }
    EXPECT_GT(changes, 300) << "about 8.3 changes a second";
    expectTrailsTheCursor(reads, SMOOTH_BLOCK);
    for (size_t i = 1; i < reads.size(); i++) {
        ASSERT_NEAR(reads[i].shown - reads[i - 1].shown, SMOOTH_READ, 1e-6) << "read " << i;
    }
    // the long run: as far along as the wall clock since the first callback, no phase piling up
    EXPECT_NEAR(reads.back().shown, reads.back().at, 1e-6);
}

// callbacks that come early (two back to back) or late: forward by what came early, held while one is late,
// never back
TEST(AudioSmoothClockTest, EarlyAndLateCallbacksNeverRunItBack) {
    std::vector<double> callbacks;
    double at = 0.0;
    for (int k = 0; k < 200; k++) {
        callbacks.push_back(at);
        // every 7th twice as early, every 11th half a block late, then back on time
        at += k % 7 == 3 ? SMOOTH_BLOCK * 0.5 : k % 11 == 5 ? SMOOTH_BLOCK * 1.5 : k % 11 == 6 ? SMOOTH_BLOCK * 0.5 : SMOOTH_BLOCK;
    }
    SmoothDevice device;
    const std::vector<SmoothRead> reads = smoothRun(device, callbacks, at);
    expectTrailsTheCursor(reads, SMOOTH_BLOCK);
    EXPECT_LE(largestStep(reads), SMOOTH_READ + SMOOTH_BLOCK * 0.5 + SMOOTH_EPS);
}

// a pause, a starved device or one that stops calling: no callback, so it runs out to the mixed position within
// a block and holds there; when callbacks come again it goes on from there
TEST(AudioSmoothClockTest, HoldsAtTheMixedPositionWithoutCallbacksAndGoesOnAfter) {
    std::vector<double> callbacks = evenCallbacks(5.0);
    const size_t resumed = callbacks.size();
    for (double at = 7.0; at < 10.0; at += SMOOTH_BLOCK) callbacks.push_back(at);
    SmoothDevice device;
    const std::vector<SmoothRead> reads = smoothRun(device, callbacks, 10.0);
    expectTrailsTheCursor(reads, SMOOTH_BLOCK);
    for (const SmoothRead& read : reads) {
        if (read.at >= 5.0 + SMOOTH_BLOCK && read.at < 7.0) {
            ASSERT_EQ(read.shown, read.cursor) << "held at " << read.at;
        }
    }
    size_t first = 0;
    while (reads[first].at < callbacks[resumed]) first++;
    EXPECT_LE(largestStep(reads, first), SMOOTH_READ + SMOOTH_EPS) << "continuous after the resume";
}

// Audio.setMusicPitch: each block runs at its own speed
TEST(AudioSmoothClockTest, FollowsTheVoicesSpeedBlockByBlock) {
    SmoothDevice device;
    const std::vector<SmoothRead> reads = smoothRun(device, evenCallbacks(30.0), 30.0, [](SmoothDevice& d, size_t k) {
        if (k == 80) d.speed = 2.0;
        if (k == 160) d.speed = 0.5;
    });
    expectTrailsTheCursor(reads, SMOOTH_BLOCK * 2.0);
    for (size_t i = 1; i < reads.size(); i++) {
        ASSERT_LE(reads[i].shown - reads[i - 1].shown, SMOOTH_READ * 2.0 + SMOOTH_EPS) << "read " << i;
    }
    EXPECT_NEAR(reads.back().shown - reads[reads.size() - 61].shown, 0.5, 1e-6) << "a second at half speed";
}

// a seek: the block is the last one before the new position, not a slide from the old one
TEST(AudioSmoothClockTest, JumpsWithASeek) {
    const AudioMixedBlock ahead = AudioSmoothClock::mixed(1.0, 1.0, 30.0 + SMOOTH_BLOCK, 1.0 + SMOOTH_BLOCK, 1.0, 5.0);
    EXPECT_NEAR(ahead.start, 30.0, 1e-9);
    EXPECT_EQ(AudioSmoothClock::estimate(ahead, 5.0), ahead.start);
    const AudioMixedBlock back = AudioSmoothClock::mixed(30.0, 1.0, 2.0 + SMOOTH_BLOCK, 1.0 + SMOOTH_BLOCK, 1.0, 5.0);
    EXPECT_NEAR(back.start, 2.0, 1e-9);
    const AudioMixedBlock on = AudioSmoothClock::mixed(30.0, 1.0, 30.0 + SMOOTH_BLOCK, 1.0 + SMOOTH_BLOCK, 1.0, 5.0);
    EXPECT_EQ(on.start, 30.0) << "a block that continues starts where the last one ended";
}

// the mixed position without a block (the first ask, a new voice) or behind one (a seek back); past one (mixes that
// did not read the voice) it holds at the block's end, where the next block starts
TEST(AudioSmoothClockTest, IsTheMixedPositionWithoutABlockAndHoldsPastOne) {
    EXPECT_EQ(AudioSmoothClock::position(AudioMixedBlock(), 3.25, 100.0), 3.25) << "no block yet";
    AudioMixedBlock block = AudioSmoothClock::mixed(1.0, 1.0, 1.0 + SMOOTH_BLOCK, 1.0 + SMOOTH_BLOCK, 1.0, 50.0);
    EXPECT_EQ(AudioSmoothClock::position(block, 0.5, 50.01), 0.5) << "a seek back";
    EXPECT_EQ(AudioSmoothClock::position(block, 9.0, 60.0), block.end) << "mixes that did not read the voice";
    const AudioMixedBlock after = AudioSmoothClock::mixed(block.end, block.seconds + 1.0, block.end + 3.0, block.seconds + 1.0 + 3.0, 1.0, 60.0);
    EXPECT_EQ(after.start, block.end) << "the next block goes on from there: nothing went back";
    EXPECT_NEAR(AudioSmoothClock::position(block, block.end, 50.01), 1.01, 1e-9);
    EXPECT_EQ(AudioSmoothClock::position(block, block.end, 49.0), 1.0) << "a clock before the stamp: the block's start";
    EXPECT_EQ(AudioSmoothClock::position(block, block.end, std::nan("")), block.end);
}

}  // namespace AudioClockTest_cpp
