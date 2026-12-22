// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Input's windows in the engine's real frame loop (Engine::systemDraw): a frame that runs its
// update latches the events, a paused frame or a held simulation keeps them pending, and the
// fixed steps see each edge exactly once (docs/specs/S22-gameplay.md R1, R3, D4).

#include "Engine.h"
#include "GpuEnvironment.h"
#include "Input.h"
#include "input/InputRecorder.h"
#include "input/InputScript.h"
#include "input/InputScriptRunner.h"

#include <gtest/gtest.h>

#include <functional>
#include <vector>

namespace InputFrameLoopGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const char* inputFrameLoopCallbackTag = "core-tests-input-frame-loop";

    class InputFrameLoopGpu : public ::testing::Test {
    protected:
        float updateTime = 0.0f;

        void SetUp() override{
            updateTime = Engine::getUpdateTime();
            Input::resetFrameState();
        }

        void TearDown() override{
            Engine::onUpdate.remove(inputFrameLoopCallbackTag);
            Engine::onFixedUpdate.remove(inputFrameLoopCallbackTag);
            Engine::setFixedDeltatime(0.0);
            Engine::setUpdateTime(updateTime);
            Engine::setSimulationHeld(false);
            Engine::pauseGameEvents(false);
            Engine::onPostUpdate.remove(inputFrameLoopCallbackTag);
            input::InputRecorder::end();
            input::ScriptRunner::stopAll();
            // a failed expectation may have left the game paused; the pause took the focus: back,
            // as a platform gives it on return
            Engine::systemResume();
            Engine::systemFocusChanged(true);
            Engine::systemFocus(true);
            Input::resetFrameState();
        }
    };

}

TEST_F(InputFrameLoopGpu, PausedFramesKeepPending){
    JASPER_REQUIRE_GPU();
    std::vector<bool> downs;
    Engine::onUpdate.add(inputFrameLoopCallbackTag, std::function<void()>([&](){ downs.push_back(Input::getKeyDown(D_KEY_P)); }));
    GpuEnvironment::drawFrames(1);

    Engine::systemPause();
    Engine::systemKeyDown(D_KEY_P, false, 0);
    Engine::systemKeyUp(D_KEY_P, false, 0);
    GpuEnvironment::drawFrames(3);
    EXPECT_FALSE(Input::getKeyDown(D_KEY_P));
    Engine::systemResume();

    Engine::setSimulationHeld(true);
    GpuEnvironment::drawFrames(3);
    EXPECT_FALSE(Input::getKeyDown(D_KEY_P));
    Engine::setSimulationHeld(false);

    downs.clear();
    GpuEnvironment::drawFrames(2);
    // the first running frame has the tap, the next one not
    EXPECT_EQ(downs, std::vector<bool>({true, false}));
}

// replay-transport-and-benchmark.md R8, AC3: while the game's events are paused (the editor's Play
// pause) a replay applies nothing and counts no frame, so a paused replay resumes in step
TEST_F(InputFrameLoopGpu, ReplayHoldsWhileGameEventsArePaused){
    JASPER_REQUIRE_GPU();
    auto script = std::make_shared<input::ParsedScript>();
    std::string error;
    ASSERT_TRUE(input::parseScript(R"({"format": "jasperengine-input", "version": 1, "kind": "recording", "frames": 6,
        "events": [{"frame": 0, "type": "key", "key": "q", "action": "down"}, {"frame": 3, "type": "key", "key": "q", "action": "up"}]})",
        *script, error)) << error;
    GpuEnvironment::drawFrames(1);
    auto player = std::make_shared<input::ScriptPlayer>(script, input::PlayerHost(), input::PlayOptions());
    input::ScriptRunner::start(player);
    Engine::pauseGameEvents(true);
    GpuEnvironment::drawFrames(5);
    EXPECT_EQ(input::ScriptRunner::frameOf(player.get()), 0) << "paused frames are not replay frames";
    EXPECT_FALSE(Input::isKeyPressed(D_KEY_Q)) << "nothing was applied while paused";
    Engine::pauseGameEvents(false);
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(input::ScriptRunner::frameOf(player.get()), 1);
    EXPECT_TRUE(Input::isKeyPressed(D_KEY_Q)) << "frame 0's event lands on the first running frame";
    input::ScriptRunner::stopAll();
}

// replay-transport-and-benchmark.md R3, AC2 in the real frame loop: a marker set before the frame
// counts itself (here a script's wait-until condition, evaluated before the input latch, where the
// actions' and buttons' callbacks run) and one set after the update (onPostUpdate) of the same frame
// carry the same frame; and the frames of a replay or recording paused by pauseGameEvents (the
// editor's Pause; a player's capture wait) are neither a replay's frames nor a recording's
TEST_F(InputFrameLoopGpu, MarkersBelongToTheFrameThatSetsThem){
    JASPER_REQUIRE_GPU();
    GpuEnvironment::drawFrames(1);
    input::RecordOptions options;
    options.checkpointFrames = 0;
    std::string error;
    ASSERT_TRUE(input::InputRecorder::begin(options, error)) << error;
    GpuEnvironment::drawFrames(2);
    auto script = std::make_shared<input::ParsedScript>();
    ASSERT_TRUE(input::parseScript(R"({"format": "jasperengine-input", "version": 1, "kind": "script",
        "events": [{"type": "wait", "until": "x", "frames": 5}]})", *script, error)) << error;
    input::PlayerHost host;
    bool latched = false;
    host.evalCondition = [&](const std::string&, bool& truthy, std::string& markerError) {
        if (!latched) latched = input::InputRecorder::marker("latch", markerError);
        truthy = true;
        return true;
    };
    bool posted = false;
    Engine::onPostUpdate.add(inputFrameLoopCallbackTag, std::function<void()>([&]() {
        if (latched && !posted) posted = input::InputRecorder::marker("update", error);
    }));
    input::ScriptRunner::start(std::make_shared<input::ScriptPlayer>(script, host, input::PlayOptions()));
    GpuEnvironment::drawFrames(2);
    Engine::pauseGameEvents(true);
    GpuEnvironment::drawFrames(4);
    Engine::pauseGameEvents(false);
    const uint32_t before = input::InputRecorder::frame();
    GpuEnvironment::drawFrames(1);
    std::shared_ptr<input::RecordedInput> recorded = input::InputRecorder::end();
    Engine::onPostUpdate.remove(inputFrameLoopCallbackTag);
    ASSERT_TRUE(recorded);
    ASSERT_EQ(recorded->header.markers.size(), 2u);
    EXPECT_EQ(recorded->header.markers[0].frame, recorded->header.markers[1].frame) << "both belong to the frame that set them";
    EXPECT_EQ(recorded->header.markers[0].frame, 3u) << "the third recorded frame: 3 frames run once it ends";
    EXPECT_EQ(before, 4u) << "the four paused frames are not the recording's";
    EXPECT_EQ(recorded->header.frames, 5u);
}

TEST_F(InputFrameLoopGpu, FixedStepsSeeEachEdgeOnce){
    JASPER_REQUIRE_GPU();
    // two frames per step: frames alternate between 0 and 1 fixed steps
    Engine::setUpdateTime(1.0f / 30.0f);
    Engine::setFixedDeltatime(1.0 / 60.0);
    int stepsThisFrame = 0;
    int seenInSteps = 0;
    Engine::onFixedUpdate.add(inputFrameLoopCallbackTag, std::function<void()>([&](){
        stepsThisFrame++;
        if (Input::getKeyDown(D_KEY_SPACE)) seenInSteps++;
    }));
    // settle the accumulator so the next frame runs no step
    for (int i = 0; i < 4; i++){
        stepsThisFrame = 0;
        GpuEnvironment::drawFrames(1);
        if (stepsThisFrame > 0)
            break;
    }

    Engine::systemKeyDown(D_KEY_SPACE, false, 0);
    Engine::systemKeyUp(D_KEY_SPACE, false, 0);
    stepsThisFrame = 0;
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(stepsThisFrame, 0);
    EXPECT_EQ(seenInSteps, 0);
    EXPECT_TRUE(Input::getKeyDown(D_KEY_SPACE));

    // the step of the next frame sees it, and no later step
    for (int i = 0; i < 6; i++)
        GpuEnvironment::drawFrames(1);
    EXPECT_EQ(seenInSteps, 1);

    // three steps a frame: only the first sees a tap
    Engine::setFixedDeltatime(0.11);
    seenInSteps = 0;
    Engine::systemKeyDown(D_KEY_SPACE, false, 0);
    Engine::systemKeyUp(D_KEY_SPACE, false, 0);
    stepsThisFrame = 0;
    GpuEnvironment::drawFrames(1);
    EXPECT_GE(stepsThisFrame, 3);
    EXPECT_EQ(seenInSteps, 1);
}

}  // namespace InputFrameLoopGpuTest_cpp
