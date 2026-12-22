// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The frame after the app comes back (S95 REQ-17): its measured delta holds the time spent in the
// background, which no game clock may jump by. It is clamped to the fixed step, as after a hold.
// And a loading thread's commits after the view came back: each batch still runs.

#include "Engine.h"
#include "EngineTime.h"
#include "GpuEnvironment.h"
#include "Scene.h"
#include "jobs/Primitives.h"
#include "manager/SceneManager.h"
#include "render/SystemRender.h"
#include "sokol/SokolCmdQueue.h"

#include "sokol_time.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace jasperengine {

    struct FrameQueueTestAccess {
        static bool canCommitBeforeDraw(){
            auto& permit = SokolCmdQueue::m_render_semaphore;
            std::lock_guard<std::mutex> lock(permit.m_mutex);
            return permit.m_count != 0;
        }
    };

    struct EngineTestAccess {
        // the last frame started `seconds` earlier (not before the clock's start: 1 tick at least)
        static void rewindFrameClock(double seconds){
            const uint64_t ticks = (uint64_t)(seconds / stm_sec(1));
            Engine::lastTime = Engine::lastTime > ticks ? Engine::lastTime - ticks : 1;
        }
    };

}

namespace EngineFrameGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const char* callbackTag = "core-tests-engine-frame";

}

TEST(EngineFrameGpu, ResumeClampsDelta){
    JASPER_REQUIRE_GPU();
    const float updateTime = Engine::getUpdateTime();
    GpuEnvironment::drawFrames(2);

    Engine::systemPause();
    GpuEnvironment::drawFrames(1);
    // five seconds in the background, then the first frame back
    EngineTestAccess::rewindFrameClock(5.0);
    Engine::systemResume();

    double delta = -1.0;
    Engine::onUpdate.add(callbackTag, std::function<void()>([&delta](){
        if (delta < 0.0) delta = Engine::getDeltatime();
    }));
    GpuEnvironment::drawFrames(1);
    Engine::onUpdate.remove(callbackTag);
    // the pause took the focus: back, as a platform gives it on return (an unfocused Engine dropped the
    // next test's focus_lost: InputRecorderTest.SendInputParityEventsGiveTheSameSystemCalls)
    Engine::systemFocusChanged(true);
    Engine::systemFocus(true);

    ASSERT_GE(delta, 0.0);
    EXPECT_LE(delta, updateTime + 1e-9);
}

TEST(EngineFrameGpu, ViewRestoreClampsDelta){
    JASPER_REQUIRE_GPU();
    const float updateTime = Engine::getUpdateTime();
    GpuEnvironment::drawFrames(2);

    // an Android return after the context went (LOW_MEMORY without a window): the frame that
    // brings the view back measured the whole absence
    Engine::systemViewDestroyed();
    EngineTestAccess::rewindFrameClock(5.0);
    Engine::systemViewLoaded();
    Engine::systemViewChanged();

    double delta = -1.0;
    Engine::onUpdate.add(callbackTag, std::function<void()>([&delta](){
        if (delta < 0.0) delta = Engine::getDeltatime();
    }));
    GpuEnvironment::drawFrames(1);
    Engine::onUpdate.remove(callbackTag);

    ASSERT_GE(delta, 0.0);
    EXPECT_LE(delta, updateTime + 1e-9);
}

// #574: a scene load that blocks the main thread (a big level built, a phone making its shaders)
// is not game time either. The load runs inside a frame (SceneManager::applyPendingLoad), so the
// frame after it measured the load: without the clamp a 0.3 s load gave it Time.maximumDeltaTime
// (0.25 s) with 15 catch-up fixed steps, and everything driven by deltaTime jumped by it.
TEST(EngineFrameGpu, SceneLoadClampsDelta){
    JASPER_REQUIRE_GPU();
    const float updateTime = Engine::getUpdateTime();
    std::vector<std::unique_ptr<Scene>> made;
    auto factory = [&made](uint32_t id, double loadSeconds){
        return [&made, id, loadSeconds](){
            made.push_back(std::make_unique<Scene>());
            SceneManager::setScenePtr(id, made.back().get());
            Engine::setScene(made.back().get());
            if (loadSeconds > 0.0) EngineTestAccess::rewindFrameClock(loadSeconds);
        };
    };
    SceneManager::registerScene(57401, "SmoothStartFirst", factory(57401, 0.0));
    SceneManager::registerScene(57402, "SmoothStartSlow", factory(57402, 0.3));
    ASSERT_TRUE(SceneManager::loadScene(57401));
    GpuEnvironment::drawFrames(2);

    std::vector<double> deltas;
    std::vector<double> unscaled;
    std::vector<double> periods;
    std::vector<int> steps;
    int stepsThisFrame = 0;
    Engine::onFixedUpdate.add(callbackTag, std::function<void()>([&stepsThisFrame](){ stepsThisFrame++; }));
    Engine::onUpdate.add(callbackTag, std::function<void()>([&](){
        deltas.push_back(Engine::getDeltatime());
        unscaled.push_back(Time::getUnscaledDeltaTime());
        periods.push_back(Engine::getFramePeriod());
        steps.push_back(stepsThisFrame);
        stepsThisFrame = 0;
    }));
    // a load asked for by a running game applies at the next frame's start
    ASSERT_TRUE(SceneManager::loadScene(57402));
    GpuEnvironment::drawFrames(3);
    Engine::onUpdate.remove(callbackTag);
    Engine::onFixedUpdate.remove(callbackTag);
    Engine::removeAllScenes();
    SceneManager::clearAll();

    ASSERT_EQ(deltas.size(), 3u);
    // frame 0 loaded the scene; frame 1 measured the load
    ASSERT_GT(periods[1], updateTime) << "the load must cross the clamp threshold";
    EXPECT_LE(deltas[1], updateTime + 1e-9) << "the frame after the load got its duration: " << deltas[1] << " s";
    EXPECT_LE(unscaled[1], updateTime + 1e-9) << unscaled[1];
    EXPECT_LE(steps[1], 1) << "catch-up fixed steps after the load";
    EXPECT_LE(deltas[2], 0.25) << "the frames after it are measured again";
}

// #574: Time.smoothStartFrames (Project Settings > Time > Smooth Start Frames). The slow frames that
// follow a load (a phone making shaders, first draws) are real time: with N > 0 the N frames after
// a load are capped at the fixed step, so motion is slow for them instead of jumping; 0 (default)
// keeps the measured deltas; a load inside the window starts it again; a fixed frame delta wins.
TEST(EngineFrameGpu, SmoothStartCapsTheFramesAfterALoad){
    JASPER_REQUIRE_GPU();
    const double step = Engine::getUpdateTime();
    const double hold = 0.2;
    std::vector<std::unique_ptr<Scene>> made;
    SceneManager::registerScene(57403, "SmoothStartLevel", [&made](){
        made.push_back(std::make_unique<Scene>());
        SceneManager::setScenePtr(57403, made.back().get());
        Engine::setScene(made.back().get());
    });
    ASSERT_TRUE(SceneManager::loadScene(57403));
    GpuEnvironment::drawFrames(2);
    std::vector<double> deltas;
    Engine::onUpdate.add(callbackTag, std::function<void()>([&deltas](){ deltas.push_back(Engine::getDeltatime()); }));
    // Rewind the frame clock before each draw to supply a slow frame, even on a fast GPU.
    std::vector<double> periods;
    auto loadThenSlowFrames = [&](int frames, int loadAgainAfter = -1){
        periods.clear();
        deltas.clear();
        EXPECT_TRUE(SceneManager::loadScene(57403));
        GpuEnvironment::drawFrames(1);
        for (int i = 0; i < frames; i++){
            if (i == loadAgainAfter){
                EXPECT_TRUE(SceneManager::loadScene(57403));
            }
            EngineTestAccess::rewindFrameClock(hold);
            GpuEnvironment::drawFrames(1);
            const double period = Engine::getFramePeriod();
            EXPECT_GT(period, step);
            periods.push_back(std::min(period, static_cast<double>(Engine::getMaxDeltatime())));
        }
        // the load frame's own delta is before the load
        return std::vector<double>(deltas.begin() + 1, deltas.end());
    };

    ASSERT_EQ(Time::getSmoothStartFrames(), 0) << "off by default";
    std::vector<double> off = loadThenSlowFrames(3);
    const auto measuredOff = periods;
    Time::setSmoothStartFrames(3);
    std::vector<double> on = loadThenSlowFrames(4);
    const auto measuredOn = periods;
    // the second load runs in the frame after the second slow frame: three capped frames from it
    std::vector<double> again = loadThenSlowFrames(6, 2);
    Engine::setFixedDeltatime(1.0 / 30.0);
    std::vector<double> fixed = loadThenSlowFrames(2);
    Engine::setFixedDeltatime(0.0);
    Time::setSmoothStartFrames(-5);
    const int clamped = Time::getSmoothStartFrames();
    Time::setSmoothStartFrames(0);
    Engine::onUpdate.remove(callbackTag);
    Engine::removeAllScenes();
    SceneManager::clearAll();

    ASSERT_EQ(off.size(), 3u);
    EXPECT_LE(off[0], step + 1e-9) << "the load's own frame (a hold) is clamped whatever the setting";
    EXPECT_NEAR(off[1], measuredOff[1], 1e-6);
    EXPECT_NEAR(off[2], measuredOff[2], 1e-6);
    ASSERT_EQ(on.size(), 4u);
    for (int i = 0; i < 3; i++)
        EXPECT_LE(on[i], step + 1e-9) << "frame " << i << " of the smooth start: " << on[i];
    EXPECT_NEAR(on[3], measuredOn[3], 1e-6) << "the fourth frame is measured again";
    EXPECT_LE(on[3], Engine::getMaxDeltatime() + 1e-6);
    ASSERT_EQ(again.size(), 6u);
    for (int i = 0; i < 6; i++)
        EXPECT_LE(again[i], step + 1e-9) << "frame " << i << ": a load inside the window starts it again";
    ASSERT_EQ(fixed.size(), 2u);
    // (the fixed frame delta is a float's 1/30)
    EXPECT_NEAR(fixed[0], 1.0 / 30.0, 1e-6) << "a fixed frame delta (fixed_fps) is not changed by it";
    EXPECT_NEAR(fixed[1], 1.0 / 30.0, 1e-6);
    EXPECT_EQ(clamped, 0);
}

// A loading thread commits twice in a row after the view came back: the second commit waits for
// the frame that runs the first batch, as before the view went. A permit the restore added let it
// commit at once, and the commit dropped the batch no frame had run yet (a preview's shaders, never
// made: TextureDataPoolThreadsGpu waited forever for a model whose variants a batch had lost).
TEST(EngineFrameGpu, AfterAViewRestoreEveryCommittedBatchRuns){
    JASPER_REQUIRE_GPU();
    GpuEnvironment::drawFrames(2);
    Engine::systemViewDestroyed();
    Engine::systemViewLoaded();
    Engine::systemViewChanged();
    GpuEnvironment::drawFrames(2);

    std::atomic<int> ran{0};
    jobs::Event firstCommitted, startSecond, secondCommitted;
    std::thread loader([&](){
        auto commit = [&](){
            Engine::AsyncThreadScope scope;
            SystemRender::addQueueCommand([](void* counter){ static_cast<std::atomic<int>*>(counter)->fetch_add(1); }, &ran);
        };
        commit();
        firstCommitted.set();
        startSecond.wait();
        commit();
        secondCommitted.set();
    });
    firstCommitted.wait();
    // If a restore left a spare permit, force the second commit to overtake the
    // first draw. Otherwise that draw must release the waiting producer.
    const bool mayOvertake = FrameQueueTestAccess::canCommitBeforeDraw();
    startSecond.set();
    if (mayOvertake) secondCommitted.wait();
    GpuEnvironment::drawFrames(1);
    loader.join();
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(ran.load(), 2) << "a committed batch never ran";
}

}  // namespace EngineFrameGpuTest_cpp
