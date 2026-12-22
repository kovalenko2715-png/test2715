// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The shader clock (docs/specs/S22-gameplay.md R29, AC13): latched once a frame at the top of
// Engine::systemDraw (latchShaderTime), so every fixed step of a frame, its draw and the CPU's
// waves agree; with a fixed frame delta it advances exactly that much for each game frame run
// (Engine::systemUpdate), and a latch without one (a held or paused frame) does not move it (#45).
// Pinned (Engine::setPinnedShaderTime, the golden image tests) it stays put.

#include "Engine.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace ShaderTimeTest_cpp {

using namespace jasperengine;

namespace {

    class ShaderTimeTest : public ::testing::Test {
    protected:
        // one game frame: the latch at its start, then the frame counted
        static void gameFrame(){
            const uint64_t before = Engine::getGameFrames();
            Engine::systemUpdate();
            ASSERT_EQ(Engine::getGameFrames(), before + 1) << "the frame ran as a game frame";
        }

        static void expectSystemLatch(){
            const double before = Engine::getSystemTime();
            Engine::latchShaderTime();
            const double latched = Engine::getShaderTimeSeconds();
            EXPECT_GE(latched, before);
            EXPECT_LE(latched, Engine::getSystemTime());
            EXPECT_EQ(Engine::getShaderTime(), static_cast<float>(latched));
        }

        void TearDown() override{
            Engine::setPinnedShaderTime(-1.0);
            Engine::setFixedDeltatime(0.0);
            Engine::latchShaderTime();
        }
    };

}

TEST_F(ShaderTimeTest, LatchedOncePerFrame){
    Engine::setFixedDeltatime(0.0);
    // Put the latch a day ahead. Unpinning leaves it alone until the next frame.
    const double pinned = Engine::getSystemTime() + 86400.0;
    Engine::setPinnedShaderTime(pinned);
    Engine::setPinnedShaderTime(-1.0);
    EXPECT_EQ(Engine::getShaderTime(), static_cast<float>(pinned));
    expectSystemLatch();
    const double first = Engine::getShaderTimeSeconds();
    gameFrame();
    EXPECT_GE(Engine::getShaderTimeSeconds(), first);
    expectSystemLatch();
}

TEST_F(ShaderTimeTest, FixedDeltaAdvancesExactly){
    Engine::setFixedDeltatime(0.0);
    Engine::latchShaderTime();
    // fixed mode starts from where the clock is
    Engine::setFixedDeltatime(1.0 / 60.0);
    Engine::latchShaderTime();
    const double start = Engine::getShaderTimeSeconds();
    // latches without a game frame between them (a held or paused frame) hold it
    for (int frame = 0; frame < 5; frame++){
        Engine::latchShaderTime();
    }
    EXPECT_EQ(Engine::getShaderTimeSeconds(), start);
    for (int frame = 0; frame < 60; frame++){
        gameFrame();
    }
    Engine::latchShaderTime();
    EXPECT_NEAR(Engine::getShaderTimeSeconds() - start, 1.0, 1e-9);

    // whole frames of the delta from where fixed mode began: no rounding piles up (reproducible captures)
    std::vector<double> first;
    Engine::setFixedDeltatime(0.0);
    Engine::latchShaderTime();
    Engine::setFixedDeltatime(0.5);
    Engine::latchShaderTime();
    const double base = Engine::getShaderTimeSeconds();
    for (int frame = 0; frame < 4; frame++){
        gameFrame();
        Engine::latchShaderTime();
        first.push_back(Engine::getShaderTimeSeconds() - base);
    }
    ASSERT_EQ(first.size(), 4u);
    for (size_t i = 0; i < first.size(); i++){
        EXPECT_NEAR(first[i], 0.5 * (double)(i + 1), 1e-12);
    }

    // back to the wall clock
    Engine::setFixedDeltatime(0.0);
    expectSystemLatch();
}

TEST_F(ShaderTimeTest, PinnedHoldsUntilUnpinned){
    Engine::setFixedDeltatime(1.0 / 60.0);
    Engine::setPinnedShaderTime(12.5);
    EXPECT_EQ(Engine::getShaderTimeSeconds(), 12.5);
    for (int frame = 0; frame < 10; frame++){
        Engine::latchShaderTime();
        EXPECT_EQ(Engine::getShaderTimeSeconds(), 12.5);
    }

    // unpinned, a fixed delta goes on from the pinned time
    Engine::setPinnedShaderTime(-1.0);
    Engine::latchShaderTime();
    EXPECT_EQ(Engine::getShaderTimeSeconds(), 12.5);
    gameFrame();
    Engine::latchShaderTime();
    EXPECT_NEAR(Engine::getShaderTimeSeconds(), 12.5 + 1.0 / 60.0, 1e-12);

    // and the wall clock without one
    Engine::setFixedDeltatime(0.0);
    expectSystemLatch();
}

}  // namespace ShaderTimeTest_cpp
