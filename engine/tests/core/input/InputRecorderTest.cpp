// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The input recorder (docs/specs/input-recorder-and-input-scripts.md AC3-AC6, AC9, AC16, AC18):
// the sites at every Engine::system* input entry point, frame stamps, caps, checkpoints and the
// state hash. Frames are driven as Engine::systemDraw runs them: the scripts due, the latch, the
// frame counted, the checkpoints after the update.

#include "Engine.h"
#include "Input.h"
#include "LogCapture.h"
#include "Scene.h"
#include "TestSystem.h"
#include "component/Transform.h"
#include "device/Device.h"
#include "input/InputRecorder.h"
#include "input/InputScriptRunner.h"
#include "input/StateHash.h"
#include "io/FileData.h"
#include "jobs/JobSystem.h"
#include "script/LuaBinding.h"
#include "support/AllocationCounter.h"

#include "input/InputActions.h"
#include "lua.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>
#include <utility>

namespace jasperengine {
    // the frame counter Engine::systemDraw advances after the latch
    struct EngineTestAccess {
        static void countGameFrame() { Engine::gameFrames++; Engine::totalGameFrames++; Engine::gameFrameCounted = true; }
        // a frame's start, before its count (the input latch's callbacks run here)
        static void beginFrame() { Engine::gameFrameCounted = false; }
    };
}

namespace InputRecorderTest_cpp {

using namespace jasperengine;
using namespace jasperengine::input;

namespace {

    class InputRecorderTest : public ::testing::Test {
    protected:
        void SetUp() override{
            test::TestSystem::get().setScreenSize(640, 360);
            Engine::setCanvasSize(640, 360);
            Engine::setScalingMode(Scaling::FITWIDTH);
            Engine::systemViewChanged();
            Input::resetFrameState();
        }

        void TearDown() override{
            Engine::onBack.remove("core-tests-input-recorder");
            InputRecorder::end();
            ScriptRunner::stopAll();
            // The synthetic frames never consume the recorded low-memory notifications.
            Device::resetSession();
            Engine::systemTouchCancel();
            Engine::systemGamepadDisconnect(0);
            // a focus loss (Engine::systemFocus(false), a script's focus_lost) took the window focus
            // too, which systemFocus(true) does not give back: as a platform gives it on return
            Engine::systemFocusChanged(true);
            Engine::systemFocus(true);
            Input::resetFrameState();
        }

        // a running frame: the scripts due, the latch, the count, the checkpoints
        static void runFrame(){
            if (ScriptRunner::isActive()) ScriptRunner::beforeFrame(true);
            Input::beginFrame();
            EngineTestAccess::countGameFrame();
            if (ScriptRunner::isActive()) ScriptRunner::afterUpdate();
            if (InputRecorder::isActive()) InputRecorder::afterUpdate();
        }

        static RecordOptions options(int checkpointFrames = 0){
            RecordOptions o;
            o.header.fromPlayStart = true;
            o.header.platform = platformTag();
            o.checkpointFrames = checkpointFrames;
            return o;
        }

        static std::shared_ptr<ParsedScript> stop(){
            std::shared_ptr<RecordedInput> recorded = InputRecorder::end();
            return recorded ? recorded->toScript() : std::make_shared<ParsedScript>();
        }
    };

    std::string trace(const ParsedScript& script){
        std::string out;
        for (const ScriptAction& a : script.actions) {
            char line[200];
            std::snprintf(line, sizeof(line), "%u %s code=%d dev=%d mods=%d p=%.4f,%.4f v=%.3f,%.3f s=%s\n", a.frame,
                          actionTypeName(a.type), a.code, a.device, a.mods, a.point.x, a.point.y, a.value, a.value2,
                          script.stringAt(a.string).c_str());
            out += line;
        }
        return out;
    }

}

TEST_F(InputRecorderTest, RecordsEveryEntryPointOnce){
    Engine::systemFocus(true);
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    Engine::systemKeyDown(D_KEY_A, false, D_MODIFIER_SHIFT);
    Engine::systemKeyDown(D_KEY_A, true, D_MODIFIER_SHIFT);     // a repeat: dropped
    Engine::systemKeyUp(D_KEY_A, false, 0);
    runFrame();
    Engine::systemCharInput(U'h');
    Engine::systemTextInput("hi");
    Engine::systemImeComposition("ka", 1);
    Engine::systemImeCancel();
    Engine::systemMouseEnter();
    Engine::systemMouseMove(10, 10, 0);
    Engine::systemMouseMove(20, 10, 0);    // the same frame: only the last move stays
    Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, 320, 180, 0);
    Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, 320, 180, 0);
    Engine::systemMouseScroll(0, 2, 0);
    Engine::systemMouseLeave();
    runFrame();
    Engine::systemTouchStart(1, 160, 90);
    Engine::systemTouchMove(1, 170, 90);
    Engine::systemTouchEnd(1, 170, 90);
    Engine::systemTouchStart(2, 10, 10);
    Engine::systemTouchCancel(2);
    Engine::systemGamepadConnect(0, "Pad");
    Engine::systemGamepadButtonDown(0, D_GAMEPAD_BUTTON_A);
    Engine::systemGamepadButtonUp(0, D_GAMEPAD_BUTTON_A);
    Engine::systemGamepadAxisMove(0, D_GAMEPAD_AXIS_LEFT_X, 0.5f);
    Engine::systemGamepadDisconnect(0);
    Engine::systemLowMemory();
    Engine::systemFocus(false);
    Engine::systemFocus(true);
    std::shared_ptr<ParsedScript> script = stop();

    const std::string expected =
        "0 key down code=65 dev=0 mods=1 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "0 key up code=65 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "1 text per unit code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=h\n"
        "1 text code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=hi\n"
        "1 ime code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=ka\n"
        "1 ime cancel code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "1 mouse_enter code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "1 mouse move code=0 dev=0 mods=0 p=0.0313,0.0278 v=0.000,0.000 s=\n"
        "1 mouse down code=0 dev=0 mods=0 p=0.5000,0.5000 v=0.000,0.000 s=\n"
        "1 mouse up code=0 dev=0 mods=0 p=0.5000,0.5000 v=0.000,0.000 s=\n"
        "1 scroll code=0 dev=0 mods=0 p=0.0000,0.0000 v=2.000,0.000 s=\n"
        "1 mouse_leave code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "2 touch start code=0 dev=1 mods=0 p=0.2500,0.2500 v=0.000,0.000 s=\n"
        "2 touch move code=0 dev=1 mods=0 p=0.2656,0.2500 v=0.000,0.000 s=\n"
        "2 touch end code=0 dev=1 mods=0 p=0.2656,0.2500 v=0.000,0.000 s=\n"
        "2 touch start code=0 dev=2 mods=0 p=0.0156,0.0278 v=0.000,0.000 s=\n"
        "2 touch cancel code=0 dev=2 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "2 gamepad connect code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=Pad\n"
        "2 gamepad down code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "2 gamepad up code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "2 gamepad axis code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.500,0.000 s=\n"
        "2 gamepad disconnect code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "2 app low_memory code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "2 app focus_lost code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
        "2 app focus_gained code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n";
    EXPECT_EQ(trace(*script), expected);

    // what the interpreter forces counts only through recordForced
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    ParsedScript forced;
    forced.strings = {"Player/Fire"};
    ScriptAction press;
    press.type = ActionType::InputActionPress;
    press.string = 0;
    press.count = 3;
    InputRecorder::recordForced(press, forced);
    std::shared_ptr<ParsedScript> forcedScript = stop();
    ASSERT_EQ(forcedScript->actions.size(), 1u);
    EXPECT_EQ(forcedScript->actions[0].type, ActionType::InputActionPress);
    EXPECT_EQ(forcedScript->actions[0].count, 3);
    EXPECT_EQ(forcedScript->stringAt(forcedScript->actions[0].string), "Player/Fire");
}

TEST_F(InputRecorderTest, ReplayHitsTheSameFrameEdges){
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    runFrame();
    // a press and its release in one window: the next frame sees both
    Engine::systemKeyDown(D_KEY_SPACE, false, 0);
    Engine::systemKeyUp(D_KEY_SPACE, false, 0);
    runFrame();
    const bool recordedDown = Input::getKeyDown(D_KEY_SPACE), recordedUp = Input::getKeyUp(D_KEY_SPACE);
    // a press during a paused frame (no latch, no count) lands on the next running frame
    Engine::systemKeyDown(D_KEY_P, false, 0);
    runFrame();
    const bool recordedP = Input::getKeyDown(D_KEY_P);
    Engine::systemKeyUp(D_KEY_P, false, 0);
    runFrame();
    std::shared_ptr<ParsedScript> script = stop();
    ASSERT_TRUE(recordedDown && recordedUp && recordedP);

    Input::resetFrameState();
    auto player = std::make_shared<ScriptPlayer>(script, PlayerHost(), PlayOptions());
    ScriptRunner::start(player);
    runFrame();
    EXPECT_FALSE(Input::getKeyDown(D_KEY_SPACE));
    runFrame();
    EXPECT_TRUE(Input::getKeyDown(D_KEY_SPACE));
    EXPECT_TRUE(Input::getKeyUp(D_KEY_SPACE));
    ScriptRunner::beforeFrame(false);    // a paused app's frame: no latch, not counted
    runFrame();
    EXPECT_TRUE(Input::getKeyDown(D_KEY_P));
    runFrame();
    EXPECT_TRUE(Input::getKeyUp(D_KEY_P));
}

// indicators-camera-avoidance-stick-response R25: look acceleration through a recording and its
// replay at the same fixed delta gives the same values, frame for frame, bit for bit
TEST_F(InputRecorderTest, LookAccelerationReplaysBitForBit){
    ASSERT_TRUE(InputActions::loadFromText("replay-look.inputactions", R"({"version":1,"maps":[{"name":"Gameplay","actions":[
        {"name":"Look","type":"VECTOR2","bindings":[{"id":"0000b001","path":"gamepad/right_stick","responseCurve":"quadratic",
         "lookAcceleration":{"threshold":0.8,"rampTime":0.4,"maxMultiplier":3}}]}]}]})"));
    const float dt = 1.0f / 60.0f;
    auto frame = [&](){
        runFrame();
        InputActions::evaluate(dt);
        return InputActions::get("Gameplay/Look")->readVector2();
    };
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    std::vector<Vector2> live;
    Engine::systemGamepadConnect(0, "Pad");
    live.push_back(frame());
    for (int i = 0; i < 30; i++){
        Engine::systemGamepadAxisMove(0, D_GAMEPAD_AXIS_RIGHT_X, i < 20 ? 1.0f : 0.6f);
        Engine::systemGamepadAxisMove(0, D_GAMEPAD_AXIS_RIGHT_Y, i < 10 ? -0.3f : 0.0f);
        live.push_back(frame());
    }
    std::shared_ptr<ParsedScript> script = stop();
    ASSERT_GT(live[20].x, 1.5f) << "the factor grew while held";

    Engine::systemGamepadDisconnect(0);
    Input::resetFrameState();
    InputActions::resetSession();
    auto player = std::make_shared<ScriptPlayer>(script, PlayerHost(), PlayOptions());
    ScriptRunner::start(player);
    std::vector<Vector2> replayed;
    for (size_t i = 0; i < live.size(); i++)
        replayed.push_back(frame());
    for (size_t i = 0; i < live.size(); i++){
        EXPECT_EQ(replayed[i].x, live[i].x) << "frame " << i;
        EXPECT_EQ(replayed[i].y, live[i].y) << "frame " << i;
    }
    InputActions::unload();
}

TEST_F(InputRecorderTest, ReplayLastsToTheStopFrame){
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    runFrame();
    Engine::systemKeyDown(D_KEY_SPACE, false, 0);
    Engine::systemKeyUp(D_KEY_SPACE, false, 0);
    for (int i = 1; i < 10; i++)
        runFrame();
    std::shared_ptr<ParsedScript> recorded = stop();
    EXPECT_EQ(recorded->header.frames, 10u);
    std::string text;
    ASSERT_TRUE(writeScript(*recorded, text, error)) << error;
    auto script = std::make_shared<ParsedScript>();
    ASSERT_TRUE(parseScript(text, *script, error)) << error;
    EXPECT_EQ(script->header.frames, 10u);
    EXPECT_EQ(script->lastFrame(), 10u);
    // a decoded Lua table (InputRecording.play(t)) gives its integers signed
    ScriptJson root = ScriptJson::parse(text);
    root["frames"] = int64_t(10);
    for (ScriptJson& event : root["events"])
        event["frame"] = event["frame"].get<int64_t>();
    ParsedScript fromTable;
    ASSERT_TRUE(parseScriptJson(root, fromTable, error)) << error;
    EXPECT_EQ(fromTable.header.frames, 10u);
    EXPECT_EQ(trace(fromTable), trace(*script));
    root["frames"] = int64_t(-1);
    EXPECT_FALSE(parseScriptJson(root, fromTable, error));

    // its press is on frame 1, yet it runs the ten frames recorded, as long as the recording ran
    Input::resetFrameState();
    auto player = std::make_shared<ScriptPlayer>(script, PlayerHost(), PlayOptions());
    ScriptRunner::start(player);
    for (int i = 0; i < 10; i++)
        runFrame();
    EXPECT_FALSE(player->finished());
    runFrame();
    EXPECT_TRUE(player->finished());
    EXPECT_TRUE(player->report().done);
}

TEST_F(InputRecorderTest, RecordsAnOrientationTurnOnly){
    Engine::systemOrientationChanged();
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    // asked every frame (the editor's Game view does) without a turn: nothing to replay
    for (int i = 0; i < 3; i++) {
        Engine::systemOrientationChanged();
        runFrame();
    }
    test::TestSystem::get().setScreenSize(360, 640);
    Engine::systemOrientationChanged();
    runFrame();
    std::shared_ptr<ParsedScript> script = stop();
    test::TestSystem::get().setScreenSize(640, 360);
    Engine::systemOrientationChanged();
    std::vector<std::string> turns;
    for (const ScriptAction& a : script->actions)
        if (a.type == ActionType::AppOrientation) turns.push_back(std::to_string(a.frame) + " " + script->stringAt(a.string));
    EXPECT_EQ(turns, std::vector<std::string>{"3 portrait"});
}

TEST_F(InputRecorderTest, DropsAMouseMoveThatGoesNowhere){
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    // a hovered Game view sends the same position each frame: one move is kept
    for (int i = 0; i < 3; i++) {
        Engine::systemMouseMove(100.0f, 50.0f, 0);
        runFrame();
    }
    // a press elsewhere moves the pointer: a move onto it adds nothing, one away from it does
    Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, 120.0f, 50.0f, 0);
    runFrame();
    Engine::systemMouseMove(120.0f, 50.0f, 0);
    runFrame();
    Engine::systemMouseMove(130.0f, 50.0f, 0);
    Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, 130.0f, 50.0f, 0);
    runFrame();
    std::shared_ptr<ParsedScript> script = stop();
    std::vector<uint32_t> moves;
    for (const ScriptAction& a : script->actions)
        if (a.type == ActionType::MouseMove) moves.push_back(a.frame);
    EXPECT_EQ(moves, (std::vector<uint32_t>{0, 5})) << trace(*script);
}

// #967: an accelerometer sample is recorded once per frame (the frame's last: the one its latch
// takes), not when it repeats the last value, and a replay gives the game the same value each frame
TEST_F(InputRecorderTest, RecordsTheAccelerometerOncePerFrame){
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    std::vector<Vector3> recorded;
    Engine::systemAcceleration(0.1f, 0.0f, -1.0f);
    Engine::systemAcceleration(0.2f, 0.0f, -1.0f);     // the same frame: only this one stays
    runFrame();
    recorded.push_back(Input::getDeviceAcceleration());
    Engine::systemAcceleration(0.2f, 0.0f, -1.0f);     // unchanged: nothing to replay
    runFrame();
    recorded.push_back(Input::getDeviceAcceleration());
    runFrame();
    recorded.push_back(Input::getDeviceAcceleration());
    Engine::systemAcceleration(0.5f, 0.0f, -0.866f);
    runFrame();
    recorded.push_back(Input::getDeviceAcceleration());
    std::shared_ptr<ParsedScript> script = stop();
    std::vector<std::pair<uint32_t, Vector3>> samples;
    for (const ScriptAction& a : script->actions) {
        if (a.type == ActionType::Accelerometer)
            samples.emplace_back(a.frame, Vector3(a.value, a.value2, a.value3));
    }
    const decltype(samples) expected = {{0, Vector3(0.2f, 0.0f, -1.0f)}, {3, Vector3(0.5f, 0.0f, -0.866f)}};
    EXPECT_EQ(samples, expected) << trace(*script);
    std::string written;
    ASSERT_TRUE(writeScript(*script, written, error)) << error;
    const ScriptJson lastSample = {{"frame", 3}, {"type", "accelerometer"}, {"x", 0.5}, {"y", 0.0}, {"z", -0.866}};
    EXPECT_EQ(ScriptJson::parse(written).at("events").at(1), lastSample) << written;

    Input::reset();
    auto player = std::make_shared<ScriptPlayer>(script, PlayerHost(), PlayOptions());
    ScriptRunner::start(player);
    for (size_t i = 0; i < recorded.size(); i++) {
        runFrame();
        EXPECT_EQ(Input::getDeviceAcceleration(), recorded[i]) << "frame " << i;
    }
    Input::reset();
}

// #1232 review: a frame keeps ONE accelerometer record (spec R14) also when other events come between
// its samples: sample, key, sample -> one record holding the last value, at the first sample's place
// (a sample is a level the latch takes, so its place among the frame's events is not observable), and
// the key record as it was; its replay gives the game that one value
TEST_F(InputRecorderTest, OneAccelerometerRecordPerFrameAroundOtherEvents){
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    Engine::systemAcceleration(0.1f, 0.0f, -1.0f);
    Engine::systemKeyDown(D_KEY_A, false, 0);
    Engine::systemAcceleration(0.3f, 0.0f, -0.9f);
    runFrame();
    Engine::systemKeyUp(D_KEY_A, false, 0);
    runFrame();
    std::shared_ptr<ParsedScript> script = stop();
    std::vector<std::pair<uint32_t, ActionType>> recorded;
    for (const ScriptAction& a : script->actions) {
        recorded.emplace_back(a.frame, a.type);
        if (a.type == ActionType::Accelerometer) {
            EXPECT_EQ(Vector3(a.value, a.value2, a.value3), Vector3(0.3f, 0.0f, -0.9f));
        } else {
            EXPECT_EQ(a.code, D_KEY_A);
        }
    }
    const decltype(recorded) expected = {{0, ActionType::Accelerometer}, {0, ActionType::KeyDown}, {1, ActionType::KeyUp}};
    EXPECT_EQ(recorded, expected) << trace(*script);

    Input::reset();
    auto player = std::make_shared<ScriptPlayer>(script, PlayerHost(), PlayOptions());
    ScriptRunner::start(player);
    runFrame();
    EXPECT_EQ(Input::getDeviceAcceleration(), Vector3(0.3f, 0.0f, -0.9f));
    EXPECT_TRUE(Input::getKeyDown(D_KEY_A));
    runFrame();
    EXPECT_TRUE(Input::getKeyUp(D_KEY_A));
    Input::reset();
}

TEST_F(InputRecorderTest, RecordsEachBackOnce){
    std::vector<std::string> heard;
    Engine::onBack.add("core-tests-input-recorder", std::function<void(const std::string&)>([&](const std::string& source) { heard.push_back(source); }));
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    // the Back button, an Escape and a B, each a Back the game takes
    Engine::systemBack(BackSource::BackButton);
    runFrame();
    Engine::systemKeyDown(D_KEY_ESCAPE, false, 0);
    runFrame();
    Engine::systemKeyUp(D_KEY_ESCAPE, false, 0);
    runFrame();
    Engine::systemGamepadButtonDown(0, D_GAMEPAD_BUTTON_B);
    runFrame();
    Engine::systemGamepadButtonUp(0, D_GAMEPAD_BUTTON_B);
    runFrame();
    std::shared_ptr<ParsedScript> recorded = stop();
    ASSERT_EQ(heard, (std::vector<std::string>{"back_button", "escape", "gamepad"}));
    // the Back button as app back; the Escape and the B as their own events, not as a Back too
    EXPECT_EQ(trace(*recorded),
              "0 app back code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
              "1 key down code=256 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
              "2 key up code=256 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
              "3 gamepad down code=1 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n"
              "4 gamepad up code=1 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n");

    // through the file and back: one Back each, from the same sources
    std::string text;
    ASSERT_TRUE(writeScript(*recorded, text, error)) << error;
    EXPECT_NE(text.find("\"source\":\"back_button\""), std::string::npos) << text;
    auto script = std::make_shared<ParsedScript>();
    ASSERT_TRUE(parseScript(text, *script, error)) << error;
    heard.clear();
    Input::resetFrameState();
    auto player = std::make_shared<ScriptPlayer>(script, PlayerHost(), PlayOptions());
    ScriptRunner::start(player);
    for (int i = 0; i < 6; i++)
        runFrame();
    EXPECT_TRUE(player->report().done);
    EXPECT_EQ(heard, (std::vector<std::string>{"back_button", "escape", "gamepad"}));
}

TEST_F(InputRecorderTest, BackNobodyTakesKeepsItsEscapeOutOfTheRecording){
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    Engine::systemBack(BackSource::BackButton);
    runFrame();
    EXPECT_TRUE(Input::getKeyDown(D_KEY_ESCAPE));   // the engine's Escape reached the game
    std::shared_ptr<ParsedScript> script = stop();
    EXPECT_EQ(trace(*script), "0 app back code=0 dev=0 mods=0 p=0.0000,0.0000 v=0.000,0.000 s=\n");

    // the replay's Back presses it again
    Input::resetFrameState();
    auto player = std::make_shared<ScriptPlayer>(script, PlayerHost(), PlayOptions());
    ScriptRunner::start(player);
    runFrame();
    EXPECT_TRUE(Input::getKeyDown(D_KEY_ESCAPE));
}

TEST_F(InputRecorderTest, IdleCostsNothing){
    ASSERT_FALSE(InputRecorder::isActive());
    // the entry points' own first-call setup, before counting
    Engine::systemGamepadAxisMove(0, D_GAMEPAD_AXIS_LEFT_X, 0.0f);
    Engine::systemKeyUp(D_KEY_Q, false, 0);
    testsupport::AllocationCountScope allocations;
    for (int i = 0; i < 100000; i++) {
        Engine::systemGamepadAxisMove(0, D_GAMEPAD_AXIS_LEFT_X, (i & 1) ? 0.25f : 0.5f);
        Engine::systemKeyUp(D_KEY_Q, false, 0);
    }
    if (testsupport::countsAllocations()) {
        EXPECT_EQ(allocations.count(), 0u);
    }
}

TEST(InputRecorderBench, IdleSite){
    // the site alone: one relaxed load and a branch
    const int calls = 10000000;
    volatile int sink = 0;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < calls; i++) {
        if (InputRecorder::isActive() && !InputRecorder::record(RecordedEvent::of(RecordKind::KeyUp, i))) sink = sink + 1;
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls;
    std::printf("[bench] InputRecorder idle site: %.3f ns a call (budget 2 ns)\n", ns);
    if (testsupport::perfSlack() > 0.0) {
        EXPECT_LE(ns, 2.0 * testsupport::perfSlack());
    }
}

// replay-transport-and-benchmark.md R23: InputRecording.marker's recorder call, 1000 markers (the cap)
TEST(InputRecorderBench, Marker){
    RecordOptions o;
    o.checkpointFrames = 0;
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(o, error)) << error;
    const std::string name = "boss_start";
    const auto start = std::chrono::steady_clock::now();
    for (size_t i = 0; i < SCRIPT_MAX_MARKERS; i++) ASSERT_TRUE(InputRecorder::marker(name, error)) << error;
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / SCRIPT_MAX_MARKERS;
    InputRecorder::end();
    std::printf("[bench] InputRecorder marker: %.3f us a call (budget 2 us)\n", us);
    if (testsupport::perfSlack() > 0.0) {
        EXPECT_LE(us, 2.0 * testsupport::perfSlack());
    }
}

TEST_F(InputRecorderTest, StopsAtTheBufferCap){
    RecordOptions o = options();
    o.maxBytes = 64 * 1024;
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(o, error)) << error;
    test::LogCapture log;
    for (int frame = 0; frame < 100 && InputRecorder::isRecording(); frame++) {
        for (int i = 0; i < 50; i++) Engine::systemKeyUp(D_KEY_Z, false, 0);
        runFrame();
    }
    EXPECT_FALSE(InputRecorder::isRecording());
    EXPECT_TRUE(InputRecorder::truncated());
    EXPECT_EQ(log.count(D_LOG_WARN, "Input recording stopped at frame 40"), 1u);
    std::shared_ptr<RecordedInput> recorded = InputRecorder::end();
    ASSERT_TRUE(recorded);
    EXPECT_TRUE(recorded->header.truncated);
    EXPECT_EQ(recorded->header.frames, 40u);   // its replay ends where the cap stopped it
    EXPECT_EQ(recorded->events(), 64u * 1024u / sizeof(RecordedEvent));
}

TEST_F(InputRecorderTest, CheckpointsCompareOnReplay){
    Scene scene;
    const Entity ball = scene.createEntity();
    scene.setEntityName(ball, "Ball");
    Transform t;
    scene.addComponent<Transform>(ball, t);
    Engine::setScene(&scene);
    RecordOptions o = options(2);
    o.probes = {"Ball"};
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(o, error)) << error;
    for (int i = 0; i < 4; i++) {
        scene.findComponent<Transform>(ball)->worldPosition.x = float(i);
        runFrame();
    }
    std::shared_ptr<ParsedScript> script = stop();
    ASSERT_EQ(script->header.checkpoints.size(), 2u);
    EXPECT_EQ(script->header.checkpoints[0].frame, 2u);
    EXPECT_EQ(script->header.probes, std::vector<std::string>{"Ball"});

    // the same moves compare equal; a different one diverges at its checkpoint, naming the probe
    for (const float moved : {0.0f, 5.0f}) {
        auto player = std::make_shared<ScriptPlayer>(script, PlayerHost(), PlayOptions());
        ScriptRunner::start(player);
        for (int i = 0; i < 4; i++) {
            scene.findComponent<Transform>(ball)->worldPosition.x = float(i) + (i >= 2 ? moved : 0.0f);
            runFrame();
        }
        const ReplayReport& report = player->report();
        EXPECT_TRUE(report.comparable);
        if (moved == 0.0f) {
            EXPECT_EQ(report.compared, 2);
            EXPECT_EQ(report.divergedAtFrame, -1);
        } else {
            EXPECT_EQ(report.divergedAtFrame, 4);
            ASSERT_EQ(report.differences.size(), 1u);
            EXPECT_EQ(report.differences[0]["probe"], "Ball");
            EXPECT_NEAR(report.differences[0]["distance"].get<double>(), 5.0, 1e-3);
        }
        ScriptRunner::stopAll();
    }
    Engine::removeAllScenes();
}

// replay-transport-and-benchmark.md AC2: a marker set during a frame's update has the frames run once
// that frame ends, and reaches the file; refused when nothing records and past the cap
TEST_F(InputRecorderTest, MarkersCarryTheirFrame){
    std::string error;
    EXPECT_FALSE(InputRecorder::marker("idle", error));
    EXPECT_NE(error.find("no recording runs"), std::string::npos) << error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    for (int frame = 0; frame < 10; frame++) {
        EngineTestAccess::beginFrame();
        // the input latch's callbacks (an action's performed, onButtonDown) and a scene load at the
        // frame's start run before the frame counts itself: frame 3's still belongs to frame 3
        if (frame == 3) {
            EXPECT_TRUE(InputRecorder::marker("jump", error)) << error;
        }
        if (ScriptRunner::isActive()) ScriptRunner::beforeFrame(true);
        Input::beginFrame();
        EngineTestAccess::countGameFrame();
        // the scripts' update of frame 3 and of frame 7
        if (frame == 3) {
            EXPECT_TRUE(InputRecorder::marker("boss_start", error)) << error;
        }
        if (frame == 7) {
            EXPECT_TRUE(InputRecorder::marker("boss_dead", error)) << error;
        }
        if (InputRecorder::isActive()) InputRecorder::afterUpdate();
    }
    // frames of the editor's Pause are not the recording's: a marker after them has the same count
    Engine::pauseGameEvents(true);
    for (int frame = 0; frame < 5; frame++) {
        EngineTestAccess::beginFrame();
        EngineTestAccess::countGameFrame();
        if (InputRecorder::isActive()) InputRecorder::afterUpdate();
    }
    Engine::pauseGameEvents(false);
    EXPECT_EQ(InputRecorder::frame(), 10u) << "paused frames do not count";
    EXPECT_TRUE(InputRecorder::marker("after_pause", error)) << error;
    EXPECT_FALSE(InputRecorder::marker("", error));
    EXPECT_FALSE(InputRecorder::marker(std::string(65, 'x'), error));
    EXPECT_FALSE(InputRecorder::marker("2024", error));
    std::shared_ptr<ParsedScript> script = stop();
    const std::vector<Marker> expected = {{4, "jump"}, {4, "boss_start"}, {8, "boss_dead"}, {10, "after_pause"}};
    EXPECT_EQ(script->header.markers, expected);
    EXPECT_EQ(script->header.frames, 10u);
    std::string written;
    ASSERT_TRUE(writeScript(*script, written, error)) << error;
    EXPECT_NE(written.find("{\"frame\":4,\"name\":\"boss_start\"}"), std::string::npos) << written;

    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    for (size_t i = 0; i < SCRIPT_MAX_MARKERS; i++)
        ASSERT_TRUE(InputRecorder::marker("m", error)) << error;
    EXPECT_FALSE(InputRecorder::marker("one more", error));
    EXPECT_NE(error.find("at most 1000 markers"), std::string::npos) << error;
    EXPECT_EQ(stop()->header.markers.size(), SCRIPT_MAX_MARKERS);
    // a new recording starts without the last one's markers
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    EXPECT_TRUE(stop()->header.markers.empty());
}

// AC3: a replay's frameDone sees every frame it runs, once its checkpoint was compared (a divergence
// is known when the frame that found it is reported)
TEST_F(InputRecorderTest, FrameDoneSeesEveryFrameAndDivergence){
    ParsedScript script;
    std::string error;
    ASSERT_TRUE(parseScript(R"({"format": "jasperengine-input", "version": 1, "kind": "recording", "start": "play", "frames": 5,
        "platform": ")" + platformTag() + R"(", "events": [{"frame": 0, "type": "key", "key": "a", "action": "down"}],
        "checkpoints": [{"frame": 3, "hash": "1", "values": {"lives": 3}}]})", script, error)) << error;
    std::vector<uint64_t> frames;
    std::vector<int64_t> divergedSeen;
    std::shared_ptr<ScriptPlayer> player;
    PlayerHost host;
    host.frameDone = [&](uint64_t framesRun) {
        frames.push_back(framesRun);
        divergedSeen.push_back(player->report().divergedAtFrame);
    };
    player = std::make_shared<ScriptPlayer>(std::make_shared<ParsedScript>(script), host, PlayOptions());
    ScriptRunner::start(player);
    for (int i = 0; i < 8; i++) runFrame();
    EXPECT_EQ(frames, std::vector<uint64_t>({1, 2, 3, 4, 5}));
    EXPECT_EQ(divergedSeen, std::vector<int64_t>({-1, -1, 3, 3, 3})) << "frame 3's report already has its divergence";
    EXPECT_TRUE(player->finished());
}

TEST(InputReplay, OtherPlatformIsNotComparable){
    ParsedScript script;
    std::string error;
    ASSERT_TRUE(parseScript(R"({"format": "jasperengine-input", "version": 1, "kind": "recording", "start": "play",
        "platform": "android-arm64", "events": [{"frame": 0, "type": "wait", "frames": 1}],
        "checkpoints": [{"frame": 1, "hash": "0123456789abcdef"}]})", script, error)) << error;
    ScriptPlayer player(std::make_shared<ParsedScript>(script), PlayerHost(), PlayOptions());
    player.beforeFrame(0);
    player.afterUpdate(0);
    EXPECT_FALSE(player.report().comparable);
    EXPECT_EQ(player.report().compared, 0);
    EXPECT_EQ(player.report().divergedAtFrame, -1);
}

TEST(StateHash, QuantizesBelowAThousandth){
    auto hashWith = [](float x) {
        Scene scene;
        const Entity e = scene.createEntity();
        Transform t;
        t.worldPosition = Vector3(x, 2.0f, 3.0f);
        scene.addComponent<Transform>(e, t);
        return hashState({&scene}, ScriptJson::object());
    };
    EXPECT_EQ(hashWith(1.0f), hashWith(1.0001f));
    EXPECT_NE(hashWith(1.0f), hashWith(1.002f));
    EXPECT_NE(hashState({}, ScriptJson{{"score", 10}}), hashState({}, ScriptJson{{"score", 11}}));
    // 1/1024 steps rounded half away from zero, clamped to int32: std::round's results
    auto reference = [](float v) {
        const double scaled = std::round(static_cast<double>(v) * 1024.0);
        if (!(scaled == scaled)) return int32_t(0);
        return static_cast<int32_t>(std::clamp(scaled, -2147483648.0, 2147483647.0));
    };
    const float edges[] = {0.0f, -0.0f, 0.5f / 1024, -0.5f / 1024, 1.5f / 1024, -1.5f / 1024, 0.49999997f / 1024, 1.0f, -3.25f,
        2097151.9f, 2097152.0f, -2097152.0f, -2097152.5f, 3e38f, -3e38f, std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::denorm_min()};
    for (float v : edges) EXPECT_EQ(quantizeState(v), reference(v)) << v;
    uint32_t bits = 12345;
    for (int i = 0; i < 100000; i++) {
        bits = bits * 1664525u + 1013904223u;
        const float v = static_cast<float>(static_cast<int32_t>(bits)) / 65536.0f / static_cast<float>(1 + (bits >> 28));
        ASSERT_EQ(quantizeState(v), reference(v)) << v;
    }
}

TEST(StateHashBench, Hash2000Transforms){
    Scene scene;
    for (int i = 0; i < 2000; i++) {
        const Entity e = scene.createEntity();
        Transform t;
        t.worldPosition = Vector3(float(i), 0.5f, -float(i));
        scene.addComponent<Transform>(e, t);
    }
    const int runs = 50;
    uint64_t hash = 0;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < runs; i++) hash ^= hashState({&scene}, ScriptJson::object());
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / runs;
    std::printf("[bench] StateHash over 2000 transforms: %.4f ms (budget 0.15 ms) %llx\n", ms, (unsigned long long)hash);
    if (testsupport::perfSlack() > 0.0) {
        EXPECT_LE(ms, 0.15 * testsupport::perfSlack());
    }
}

// send_input's live events (the editor's pacing: game frames counted between polls) and the same
// events as a script file run by the engine's frame loop make the same Engine::system* calls on
// the same frames (R9). The recorder at the entry points is the trace.
TEST_F(InputRecorderTest, SendInputParityEventsGiveTheSameSystemCalls){
    const std::string events = R"([
        {"type": "key", "key": "a", "mods": ["shift"]},
        {"type": "key", "key": "b", "action": "down"}, {"type": "key", "key": "b", "action": "up"},
        {"type": "text", "text": "hé"}, {"type": "text", "text": "x", "per_unit": true},
        {"type": "ime", "text": "ka"}, {"type": "ime_commit", "text": "か"}, {"type": "ime_cancel"},
        {"type": "mouse_enter"},
        {"type": "mouse", "action": "click", "x": 100, "y": 50},
        {"type": "mouse", "action": "double_click", "x": 0.5, "y": 0.5, "space": "normalized"},
        {"type": "mouse", "action": "drag", "x": 10, "y": 10, "to": [60, 40], "steps": 3},
        {"type": "mouse", "action": "move", "x": 30, "y": 30}, {"type": "mouse", "action": "move", "dx": 5, "dy": 0},
        {"type": "mouse", "action": "scroll", "dy": -1},
        {"type": "mouse_leave"},
        {"type": "touch", "action": "tap", "x": 200, "y": 100, "hold_frames": 3},
        {"type": "touch", "action": "swipe", "pointer": 1, "x": 0.1, "y": 0.1, "to": [0.3, 0.2], "steps": 2, "space": "safe_area"},
        {"type": "touch", "action": "start", "pointer": 2, "x": 5, "y": 5}, {"type": "touch", "action": "cancel", "pointer": 2},
        {"type": "gamepad", "button": "a"}, {"type": "gamepad", "axis": "left_y", "value": -1},
        {"type": "gamepad", "action": "disconnect"},
        {"type": "wait", "frames": 3},
        {"type": "app", "action": "low_memory"}, {"type": "app", "action": "focus_lost"}, {"type": "app", "action": "focus_gained"},
        {"type": "release_all"}
    ])";
    auto runLive = [&]() {
        auto script = std::make_shared<ParsedScript>();
        EventParseOptions live;
        live.live = true;
        std::string error;
        size_t index = 0;
        EXPECT_TRUE(parseEventList(ScriptJson::parse(events), live, *script, error, index)) << error;
        PlayOptions play;
        play.releaseAtEnd = false;
        ScriptPlayer player(script, PlayerHost(), play);
        // the editor polls between frames: the steps due, then the game frame
        uint64_t frame = 0;
        while (player.beforeFrame(frame) && frame < 500) {
            runFrame();
            frame++;
        }
    };
    auto runFile = [&]() {
        auto script = std::make_shared<ParsedScript>();
        std::string error;
        EXPECT_TRUE(parseScript(R"({"format": "jasperengine-input", "version": 1, "kind": "script", "events": )" + events + "}",
                                *script, error)) << error;
        PlayOptions play;
        play.releaseAtEnd = false;
        auto player = std::make_shared<ScriptPlayer>(script, PlayerHost(), play);
        ScriptRunner::start(player);
        for (int frame = 0; frame < 500 && ScriptRunner::isActive(); frame++) runFrame();
    };
    std::string error;
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    runLive();
    const std::string live = trace(*stop());
    Input::resetFrameState();
    ASSERT_TRUE(InputRecorder::begin(options(), error)) << error;
    runFile();
    const std::string file = trace(*stop());
    EXPECT_GT(live.size(), 1000u);
    EXPECT_EQ(live, file);
}

// InputRecording.stop returns a path a script reads at once: the file is written before stop returns.
// The Background lane is held so that no job could write it in between (main wrote it on a job: the
// read in the same chunk found nothing, and test_lua_input_recording read it 10 frames later)
TEST_F(InputRecorderTest, LuaStopWritesTheFileBeforeItReturns){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    const std::string systemPath = FileData::getSystemPath("data://input-recorder-test-stop.input.json");
    std::error_code ec;
    std::filesystem::remove(systemPath, ec);
    jobs::BackgroundGate& gate = jobs::system().getGate();
    gate.setMaxOverride(1);
    const bool held = gate.tryAcquire(jobs::GateClass::Default);
    const int status = luaL_dostring(L, R"(
        assert(InputRecording.start() == true, "start")
        local path = InputRecording.stop("data://input-recorder-test-stop.input.json")
        assert(path == "data://input-recorder-test-stop.input.json", "stop returns the path: " .. tostring(path))
        local text, err = File.readText(path)
        assert(text and text:find("jasperengine-input", 1, true), "read right after stop: " .. tostring(err))
    )");
    const std::string error = status == LUA_OK ? std::string() : (lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)");
    if (status != LUA_OK) {
        lua_pop(L, 1);
    }
    if (held) {
        gate.release(jobs::GateClass::Default);
    }
    gate.setMaxOverride(0);
    EXPECT_TRUE(held) << "the Background lane was held";
    EXPECT_EQ(error, "");
    std::filesystem::remove(systemPath, ec);
}

}  // namespace InputRecorderTest_cpp
