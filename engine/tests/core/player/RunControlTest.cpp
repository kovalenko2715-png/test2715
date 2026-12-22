// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <chrono>

#include "player/RunControl.h"
#include "player/InputScriptRun.h"
#include "input/InputScriptSwitch.h"
#include "debug/ConsoleCommands.h"
#include "io/AtomicFile.h"
#include "object/Camera.h"
#include "object/ParticleSystem.h"
#include "object/Primitive.h"
#include "htmlui/HtmlUIClock.h"
#include "subsystem/ParticleSubsystem.h"
#include "subsystem/RenderSystem.h"
#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "TestRunnerConfig.h"
#include "GpuEnvironment.h"
#include "support/ManualClock.h"
#include "TempDir.h"

#include "stb_image.h"

#include <fstream>
#include <string>
#include <vector>

namespace RunControlTest_cpp {

using namespace jasperengine;
using namespace jasperengine::player;
using jasperengine::test::GpuEnvironment;

namespace {

    struct RunControlFixture : public ::testing::Test {
        void TearDown() override { RunControl::reset(); }
    };

    // no shader is being created: these tests draw no real frames, so the GPU creation an earlier
    // GPU suite left pending would never finish and hold every screenshot (S32)
    bool gpuIdle() { return true; }

    // configure, with the GPU creation reported idle (configure forgets any probe)
    void configureIdle(const LaunchOptions& options) {
        RunControl::configure(options);
        RunControl::setGpuCreationIdleProbe(&gpuIdle);
    }

    // a 2x2 frame: red, green / blue, white
    FrameReader fakeFrame(int* reads) {
        return [reads](std::vector<uint8_t>& rgba, int& width, int& height, std::string&) {
            (*reads)++;
            width = 2;
            height = 2;
            rgba = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 0};
            return true;
        };
    }

}

TEST_F(RunControlFixture, InactiveWithoutFrameOptions) {
    LaunchOptions options;
    options.headless = true;
    configureIdle(options);
    EXPECT_FALSE(RunControl::isActive());
    EXPECT_FALSE(RunControl::wantsOffscreenFrame());
    EXPECT_EQ(RunControl::finish(), EXIT_OK);
}

TEST_F(RunControlFixture, QuitsAfterExactlyNFrames) {
    LaunchOptions options;
    options.quitAfter = 120;
    configureIdle(options);
    for (int frame = 1; frame <= 119; frame++) {
        RunControl::frameDrawn(false, {});
        ASSERT_FALSE(RunControl::quitRequested()) << frame;
    }
    RunControl::frameDrawn(false, {});
    EXPECT_TRUE(RunControl::quitRequested());
    EXPECT_EQ(RunControl::countedFrames(), 120u);
    EXPECT_EQ(RunControl::finish(), EXIT_OK);
}

TEST_F(RunControlFixture, AfterReadyCountsFromTheReadyFrame) {
    LaunchOptions options;
    options.afterReady = true;
    options.quitAfter = 3;
    configureIdle(options);
    EXPECT_TRUE(RunControl::wantsReadySignal());
    for (int i = 0; i < 50; i++) RunControl::frameDrawn(false, {});
    EXPECT_EQ(RunControl::countedFrames(), 0u);
    RunControl::frameDrawn(true, {});
    EXPECT_EQ(RunControl::countedFrames(), 1u);
    RunControl::frameDrawn(true, {});
    EXPECT_FALSE(RunControl::quitRequested());
    RunControl::frameDrawn(true, {});
    EXPECT_TRUE(RunControl::quitRequested());
}

TEST_F(RunControlFixture, ReadyTimeoutExitsSix) {
    test::ManualClock clock;
    LaunchOptions options;
    options.afterReady = true;
    options.readyTimeout = 0.001;
    configureIdle(options);
    RunControl::engineStarted();
    RunControl::frameDrawn(false, {});
    EXPECT_FALSE(RunControl::quitRequested());
    clock.elapsed += std::chrono::milliseconds(5);
    RunControl::frameDrawn(false, {});
    EXPECT_TRUE(RunControl::quitRequested());
    EXPECT_EQ(RunControl::finish(), EXIT_NOT_READY);
}

TEST_F(RunControlFixture, ScreenshotAtItsFrameIsAnOpaquePng) {
    test::TempDir dir;
    LaunchOptions options;
    options.quitAfter = 5;
    options.screenshotFrame = 3;
    options.screenshot = dir.path() / "shot.png";
    configureIdle(options);
    int reads = 0;
    std::vector<bool> offscreen;
    for (int frame = 1; frame <= 5; frame++) {
        const bool wanted = RunControl::wantsOffscreenFrame();
        offscreen.push_back(wanted);
        RunControl::frameDrawn(false, wanted ? fakeFrame(&reads) : FrameReader());
    }
    EXPECT_EQ(offscreen, (std::vector<bool>{false, false, true, false, false}));
    EXPECT_EQ(reads, 1);
    const std::string png = dir.read("shot.png");
    ASSERT_GT(png.size(), 8u);
    EXPECT_EQ(png.substr(1, 3), "PNG");
    EXPECT_EQ(RunControl::finish(), EXIT_OK);
}

TEST_F(RunControlFixture, ScreenshotDefaultsToTheLastFrame) {
    test::TempDir dir;
    LaunchOptions options;
    options.quitAfter = 4;
    options.screenshot = dir.path() / "last.png";
    configureIdle(options);
    int reads = 0;
    for (int frame = 1; frame <= 4; frame++) {
        const bool wanted = RunControl::wantsOffscreenFrame();
        EXPECT_EQ(wanted, frame == 4) << frame;
        RunControl::frameDrawn(false, wanted ? fakeFrame(&reads) : FrameReader());
    }
    EXPECT_EQ(reads, 1);
    EXPECT_TRUE(dir.exists("last.png"));
}

// --screenshot-at (#989): the player's own frames at wall-clock times since launch, whatever the
// window (none headless): every time passed is written from the next offscreen frame, a later one
// waits for its time, and the run draws offscreen while one is pending
TEST_F(RunControlFixture, TimedScreenshotsAreThePlayersFramesAtTheirTimes) {
    test::ManualClock clock;
    test::TempDir dir;
    LaunchOptions options;
    options.headless = true;
    options.screenshotsAt = {0.0, 0.0, 0.05, 1000.0};
    options.screenshotDir = dir.path();
    configureIdle(options);
    EXPECT_TRUE(RunControl::isActive());
    EXPECT_TRUE(RunControl::wantsScreenshot()) << "drawn offscreen from the first frame";
    // a frame drawn on screen (no reader) writes nothing: the next offscreen one does
    RunControl::frameDrawn(false, FrameReader());
    EXPECT_FALSE(dir.exists("at-0.png"));
    int reads = 0;
    ASSERT_TRUE(RunControl::wantsOffscreenFrame());
    RunControl::frameDrawn(false, fakeFrame(&reads));
    EXPECT_EQ(reads, 1) << "one read for every shot due";
    EXPECT_TRUE(dir.exists("at-0.png"));
    EXPECT_TRUE(dir.exists("at-1.png"));
    EXPECT_FALSE(dir.exists("at-2.png"));
    clock.elapsed += std::chrono::milliseconds(80);
    ASSERT_TRUE(RunControl::wantsOffscreenFrame());
    RunControl::frameDrawn(false, fakeFrame(&reads));
    const std::string png = dir.read("at-2.png");
    ASSERT_GT(png.size(), 8u);
    EXPECT_EQ(png.substr(1, 3), "PNG");
    EXPECT_FALSE(RunControl::wantsOffscreenFrame()) << "1000 s is not due";
    EXPECT_TRUE(RunControl::wantsScreenshot()) << "still pending";
    RunControl::frameDrawn(false, fakeFrame(&reads));
    EXPECT_FALSE(dir.exists("at-3.png"));
    EXPECT_EQ(reads, 2) << "no read while nothing is due";
    // a run stopped before a shot is not a failed run: the caller reports the missing shot
    EXPECT_EQ(RunControl::finish(), EXIT_OK);
}

namespace {
    // shaders still being created for the first frames asked (spec S32)
    int pendingProbes = 0;
    bool creationIdleAfterProbes() { return pendingProbes-- <= 0; }
}

// the screenshot's frame comes with shaders still being created off the render thread (S32): the
// game is held, the frames drawn meanwhile are not counted, and the capture (and the quit after
// it) wait until the creation is over, as the editor's screenshots do: the image is the frame's
TEST_F(RunControlFixture, ScreenshotWaitsForPendingGpuCreation) {
    test::TempDir dir;
    LaunchOptions options;
    options.quitAfter = 3;
    options.screenshot = dir.path() / "waited.png";
    RunControl::configure(options);
    pendingProbes = 3;
    RunControl::setGpuCreationIdleProbe(&creationIdleAfterProbes);
    const bool heldBefore = Engine::areGameEventsPaused();
    int reads = 0;
    for (int frame = 1; frame <= 3; frame++) {
        const bool wanted = RunControl::wantsOffscreenFrame();
        RunControl::frameDrawn(false, wanted ? fakeFrame(&reads) : FrameReader());
    }
    EXPECT_FALSE(dir.exists("waited.png")) << "captured while shaders were still being created";
    EXPECT_FALSE(RunControl::quitRequested()) << "quit before the screenshot";
    EXPECT_TRUE(Engine::areGameEventsPaused()) << "the game is held while the capture waits";
    int drawn = 0;
    while (!RunControl::quitRequested() && drawn < 10) {
        ASSERT_TRUE(RunControl::wantsOffscreenFrame()) << "the waiting frames draw offscreen";
        RunControl::frameDrawn(false, fakeFrame(&reads));
        drawn++;
    }
    EXPECT_EQ(drawn, 3) << "two more frames pending, the third idle";
    EXPECT_TRUE(dir.exists("waited.png"));
    EXPECT_EQ(reads, 1);
    EXPECT_EQ(RunControl::countedFrames(), 3u) << "the waiting frames are not counted";
    EXPECT_EQ(Engine::areGameEventsPaused(), heldBefore) << "the game is released after the capture";
    EXPECT_EQ(RunControl::finish(), EXIT_OK);
    RunControl::setGpuCreationIdleProbe(nullptr);
}

TEST_F(RunControlFixture, FailedCaptureExitsFour) {
    test::TempDir dir;
    LaunchOptions options;
    options.quitAfter = 1;
    options.screenshot = dir.path() / "x.png";
    configureIdle(options);
    RunControl::frameDrawn(false, [](std::vector<uint8_t>&, int&, int&, std::string& error) {
        error = "no GPU";
        return false;
    });
    EXPECT_EQ(RunControl::finish(), EXIT_SCREENSHOT_FAILED);
}

// --screenshot over an earlier run's image: a write that fails leaves that image whole
TEST_F(RunControlFixture, ScreenshotThatFailsToWriteKeepsTheEarlierImage) {
    test::TempDir dir;
    const std::filesystem::path shot = dir.write("shot.png", "the earlier image");
    LaunchOptions options;
    options.quitAfter = 1;
    options.screenshot = shot;
    configureIdle(options);
    io::setAtomicFileFaultInjector([](std::string_view step, const std::filesystem::path&) -> std::error_code {
        return step == "rename" ? std::make_error_code(std::errc::no_space_on_device) : std::error_code();
    });
    int reads = 0;
    RunControl::frameDrawn(false, fakeFrame(&reads));
    io::setAtomicFileFaultInjector(nullptr);
    EXPECT_EQ(reads, 1);
    EXPECT_EQ(dir.read("shot.png"), "the earlier image");
    EXPECT_EQ(RunControl::finish(), EXIT_SCREENSHOT_FAILED);
}

TEST_F(RunControlFixture, ScreenshotNeverTakenExitsFour) {
    test::TempDir dir;
    LaunchOptions options;
    options.quitAfter = 10;
    options.screenshot = dir.path() / "x.png";
    configureIdle(options);
    RunControl::frameDrawn(false, {});
    EXPECT_EQ(RunControl::finish(), EXIT_SCREENSHOT_FAILED);
}

TEST_F(RunControlFixture, FailOnErrorExitsThree) {
    LaunchOptions options;
    options.failOnError = true;
    options.quitAfter = 2;
    configureIdle(options);
    RunControl::engineStarted();
    RunControl::frameDrawn(false, {});
    Log::error("a deliberate test error (RunControlFixture.FailOnErrorExitsThree)");
    RunControl::frameDrawn(false, {});
    EXPECT_EQ(RunControl::finish(), EXIT_ERROR_LOGGED);
}

TEST_F(RunControlFixture, FirstQuitCodeWins) {
    LaunchOptions options;
    options.quitAfter = 100;
    configureIdle(options);
    RunControl::requestQuit(7);
    RunControl::requestQuit(0);
    EXPECT_EQ(RunControl::finish(), 7);
}

// --after-ready --fixed-fps: the game's update events wait for the ready frame, so every run's
// frames are the same whatever the frames before ready took (S30 AC1's goldens)
TEST_F(RunControlFixture, FixedFpsAfterReadyHoldsGameEventsUntilReady) {
    LaunchOptions options;
    options.afterReady = true;
    options.fixedFps = 60.0;
    options.quitAfter = 5;
    configureIdle(options);
    RunControl::engineStarted();
    EXPECT_TRUE(Engine::areGameEventsPaused());
    EXPECT_TRUE(HtmlUIClock::getFixedTime().has_value()) << "the UI clock holds with the game";
    RunControl::frameDrawn(false, {});
    EXPECT_TRUE(Engine::areGameEventsPaused());
    RunControl::frameDrawn(true, {});
    EXPECT_FALSE(Engine::areGameEventsPaused());
    EXPECT_FALSE(HtmlUIClock::getFixedTime().has_value()) << "the UI clock runs from the ready frame";
    RunControl::reset();
    Engine::setFixedDeltatime(0.0);

    // without --after-ready nothing is held
    options.afterReady = false;
    configureIdle(options);
    RunControl::engineStarted();
    EXPECT_FALSE(Engine::areGameEventsPaused());
    Engine::setFixedDeltatime(0.0);
}

// --command (dev-console-for-agents R16): nothing before the ready frame, then one line a frame in
// order, each result logged; the frames count from the one after the last command
TEST_F(RunControlFixture, CommandsRunAfterReadyOnePerFrame) {
    console::reset();
    console::setCommandsEnabled(true);
    std::vector<std::string> ran;
    console::CommandSpec give;
    give.name = "give";
    give.maxArgs = 2;
    give.run = [&ran](console::Call& call) { ran.push_back("give " + call.words()[0]); };
    ASSERT_TRUE(console::add(give));
    LaunchOptions options;
    options.commands = {"give gold", "give gem"};
    options.quitAfter = 2;
    configureIdle(options);
    EXPECT_TRUE(RunControl::isActive());
    EXPECT_TRUE(RunControl::wantsReadySignal()) << "the commands wait for the ready line";
    for (int i = 0; i < 10; i++) RunControl::frameDrawn(false, {});
    EXPECT_TRUE(ran.empty()) << "not before ready";
    const uint64_t logged = Log::getLastId();
    RunControl::frameDrawn(true, {});
    EXPECT_EQ(ran, (std::vector<std::string>{"give gold"}));
    RunControl::frameDrawn(true, {});
    EXPECT_EQ(ran, (std::vector<std::string>{"give gold", "give gem"}));
    EXPECT_EQ(RunControl::countedFrames(), 0u) << "the command frames are not counted";
    bool reported = false;
    for (const LogEntry& entry : Log::getEntries(0, LOG_LEVELS_ALL, logged))
        reported = reported || entry.message == "[command] give gem: ok";
    EXPECT_TRUE(reported);
    RunControl::frameDrawn(true, {});
    EXPECT_FALSE(RunControl::quitRequested());
    RunControl::frameDrawn(true, {});
    EXPECT_TRUE(RunControl::quitRequested()) << "--quit-after counts from the last command";
    EXPECT_EQ(RunControl::finish(), EXIT_OK);
    console::reset();
}

// a command that is not ok logs an error (--fail-on-error: exit 3); commands off: exit 2
TEST_F(RunControlFixture, FailedCommandLogsAnError) {
    console::reset();
    console::setCommandsEnabled(true);
    LaunchOptions options;
    options.commands = {"nope"};
    options.failOnError = true;
    options.quitAfter = 1;
    configureIdle(options);
    RunControl::engineStarted();
    const uint64_t logged = Log::getLastId();
    RunControl::frameDrawn(true, {});
    RunControl::frameDrawn(true, {});
    bool reported = false;
    for (const LogEntry& entry : Log::getEntries(0, logLevelBit(LogLevel::Error), logged))
        reported = reported || entry.message.rfind("[command] nope: unknown (unknown command 'nope'", 0) == 0;
    EXPECT_TRUE(reported);
    EXPECT_EQ(RunControl::finish(), EXIT_ERROR_LOGGED);
    RunControl::reset();

    console::setCommandsEnabled(false);
    options.failOnError = false;
    configureIdle(options);
    RunControl::frameDrawn(false, {});
    EXPECT_TRUE(RunControl::quitRequested()) << "refused at the first frame, before ready";
    EXPECT_EQ(RunControl::finish(), EXIT_BAD_ARGUMENTS);
    bool refusal = false;
    for (const LogEntry& entry : Log::getEntries(0, logLevelBit(LogLevel::Error), logged))
        refusal = refusal || entry.message == commandsOffRefusal();
    EXPECT_TRUE(refusal);
    console::reset();
}


#if JASPERENGINE_INPUT_SCRIPTS_ENABLED
namespace {
    std::string inputFile(const std::string& events) {
        return R"({"format": "jasperengine-input", "version": 1, "kind": "script", "events": )" + events + "}";
    }

    // pixels of a colour in an RGBA image: its channel above 170, the other two under 90
    size_t countDominant(const unsigned char* rgba, int width, int height, int channel) {
        size_t count = 0;
        for (int i = 0; i < width * height; i++) {
            const unsigned char* p = rgba + static_cast<size_t>(i) * 4;
            bool others = true;
            for (int c = 0; c < 3; c++) {
                if (c != channel) others = others && p[c] < 90;
            }
            count += (p[channel] > 170 && others) ? 1 : 0;
        }
        return count;
    }
}

// #1091: a shot step and a game test's capture hold the game for their frame, which runs no update,
// so a run that can take one draws offscreen from its first frame (as a --screenshot run does); a
// run that captures nothing draws on the window as before, with no composite
TEST_F(RunControlFixture, RunsThatCaptureDrawOffscreenFromTheFirstFrame) {
    EXPECT_FALSE(RunControl::wantsScreenshot()) << "no run";
    jasperengine::test::TempDir dir;
    LaunchOptions options;
    options.inputScript = dir.write("keys.input.json", inputFile(R"([{"type": "key", "key": "space"}])")).string();
    configureIdle(options);
    LaunchOptions started = options;
    InputScriptRun::engineStarted(started);
    EXPECT_TRUE(RunControl::isActive());
    EXPECT_FALSE(RunControl::wantsScreenshot()) << "a script without a shot step draws on the window";

    options.inputScript = dir.write("shots.input.json", inputFile(R"([{"type": "wait", "frames": 3}, {"type": "shot", "name": "a"}])")).string();
    configureIdle(options);
    started = options;
    InputScriptRun::engineStarted(started);
    EXPECT_TRUE(RunControl::wantsScreenshot()) << "a script with a shot step draws offscreen from the first frame";

#if JASPERENGINE_TEST_RUNNER
    LaunchOptions tests;
    tests.runTests = true;
    tests.afterReady = true;
    configureIdle(tests);
    EXPECT_TRUE(RunControl::wantsScreenshot()) << "a game test's capture holds the game too";
#endif
}
#endif

namespace {

    // a scene seen from above and in front, with an unlit plane (red r, green g) at x
    struct PlaneScene {
        Scene scene;
        Camera camera{&scene};
        Primitive plane{&scene};

        PlaneScene(float x, float r, float g) {
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 3.0f, 5.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            plane.createPlane(2.0f, 2.0f);
            plane.setPosition(x, 0.0f, 0.0f);
            plane.setColor(r, g, 0.0f);
            plane.setReceiveLights(false);
        }

        bool loaded() { return scene.getSystem<RenderSystem>()->isAllLoaded(); }
    };

    // the player as it draws: no engine target (the window), back to the GPU suites' one after
    struct PlayerFrames {
        Framebuffer* target = Engine::getFramebuffer();
        std::vector<Scene*> scenes;
        PlayerFrames() { Engine::setFramebuffer(nullptr); }
        ~PlayerFrames() {
            RunControl::reset();
            Engine::setSimulationHeld(false);
            Engine::setFixedDeltatime(0.0);
            for (Scene* scene : scenes) Engine::removeScene(scene);
            Engine::setFramebuffer(target);
        }
    };

}

#if JASPERENGINE_INPUT_SCRIPTS_ENABLED
// #1091: a shot step with no --screenshot has every object of the frame, a scene layer added at run
// time and a main scene with no offscreen pass of its own among them. Before, its frame was the
// run's first drawn offscreen and held (no update): what had loaded for the window drew nothing in it
TEST(RunControlGpu, AnInputShotHasEveryScene) {
    JASPER_REQUIRE_GPU();
    PlaneScene base(-1.5f, 1.0f, 0.0f);
    PlaneScene layer(1.5f, 0.0f, 1.0f);
    base.scene.setBackgroundColor(0.1f, 0.1f, 0.4f, 1.0f);
    jasperengine::test::TempDir dir;
    PlayerFrames frames;
    frames.scenes = {&layer.scene, &base.scene};
    Engine::setScene(&base.scene);

    LaunchOptions options;
    options.inputScript = dir.write("shots.input.json", inputFile(R"([{"type": "wait", "frames": 60}, {"type": "shot", "name": "layer"}])")).string();
    options.inputShots = dir.str() + "/shots/";
    options.quitAfterInput = true;
    RunControl::configure(options);
    RunControl::engineStarted();
    // the game adds the layer once it runs
    GpuEnvironment::drawFrames(3);
    Engine::addSceneLayer(&layer.scene);

    bool shotSeen = false, loadedAtShot = false;
    // Loading can hold the script. Observe each draw up to the one that ends it.
    for (int frame = 0; frame < 7200 && !RunControl::quitRequested(); ++frame) {
        if (!shotSeen && RunControl::wantsOffscreenFrame()) {
            shotSeen = true;
            loadedAtShot = base.loaded() && layer.loaded();
        }
        Engine::systemDraw();
    }
    ASSERT_TRUE(RunControl::quitRequested()) << "the script never ended";
    EXPECT_TRUE(shotSeen);
    EXPECT_TRUE(loadedAtShot) << "both scenes were loaded when the shot was taken";
    EXPECT_EQ(RunControl::finish(), EXIT_OK) << "the shot failed (see the log)";
    EXPECT_FALSE(RunControl::wantsScreenshot()) << "the script ended: no capture to come";

    const std::string png = dir.read("shots/layer.png");
    ASSERT_FALSE(png.empty()) << "no shot written";
    int width = 0, height = 0, channels = 0;
    unsigned char* pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(png.data()), static_cast<int>(png.size()),
                                                  &width, &height, &channels, 4);
    ASSERT_NE(pixels, nullptr);
    const size_t red = countDominant(pixels, width, height, 0);
    const size_t green = countDominant(pixels, width, height, 1);
    stbi_image_free(pixels);
    EXPECT_GT(red, 500u) << "the main scene's plane is in the shot";
    EXPECT_GT(green, 500u) << "the layer's plane is in the shot";
}
#endif

// #1091: a capture whose frame is the first drawn offscreen and held (it runs no update) cannot draw
// what loaded for the window: it fails saying what is left out, never a picture without it. A
// --screenshot announced while the game is held, after frames drawn on the window, makes that frame
TEST(RunControlGpu, ACaptureMissingObjectsFails) {
    JASPER_REQUIRE_GPU();
    PlaneScene base(0.0f, 1.0f, 0.0f);
    jasperengine::test::TempDir dir;
    PlayerFrames frames;
    frames.scenes = {&base.scene};
    Engine::setScene(&base.scene);
    PlaneScene* current = &base;
    ASSERT_TRUE(GpuEnvironment::runFrames([current]() { return current->loaded(); })) << "the scene never loaded";

    Engine::setSimulationHeld(true);
    LaunchOptions options;
    options.screenshot = dir.path() / "held.png";
    options.screenshotFrame = 1;
    RunControl::configure(options);
    const uint64_t logged = Log::getLastId();
    // Stop at the first result. Extra draws could hide a dropped frame.
    for (int frame = 0; frame < 3600 && !RunControl::quitRequested() && !dir.exists("held.png"); ++frame)
        Engine::systemDraw();
    ASSERT_TRUE(RunControl::quitRequested() || dir.exists("held.png")) << "the capture never came";
    EXPECT_FALSE(dir.exists("held.png")) << "the screenshot was written without the plane";
    EXPECT_EQ(RunControl::finish(), EXIT_SCREENSHOT_FAILED);
    bool named = false;
    for (const LogEntry& entry : Log::getEntries(0, logLevelBit(LogLevel::Error), logged))
        named = named || (entry.message.rfind("Screenshot ", 0) == 0 && entry.message.find("left out") != std::string::npos);
    EXPECT_TRUE(named) << "the screenshot's error says what is left out";
}

namespace {

    // what a run of --after-ready --fixed-fps 60 --quit-after 30 --screenshot shows of its game at
    // the end: `beforeReady` frames held before the ready frame (how long the loads took) and
    // `captureWait` held after the screenshot's frame (GPU creation it waits for)
    struct HeldRunEnd {
        uint64_t particles = 0;
        size_t alive = 0;
        double gameTime = 0.0;   // since the launch
        double uiTime = 0.0;     // since the launch
    };

    HeldRunEnd heldRun(int beforeReady, int captureWait) {
        Scene scene;
        ParticleSystem system(&scene);
        system.setSeed(7);
        // (no camera sees it: always simulated)
        EXPECT_TRUE(system.setInlineEffect(R"({"version": 1, "duration": 5, "looping": false, "maxParticles": 200,
            "cullingMode": "alwaysSimulate",
            "modules": [{"type": "main", "startLifetime": 3, "startSpeed": 4},
                        {"type": "emission", "rateOverTime": 40}]})"));
        Engine::setScene(&scene);
        jasperengine::test::TempDir dir;
        LaunchOptions options;
        options.afterReady = true;
        options.fixedFps = 60.0;
        options.quitAfter = 30;
        options.screenshot = dir.path() / "end.png";
        RunControl::configure(options);
        pendingProbes = 0;
        RunControl::setGpuCreationIdleProbe(&creationIdleAfterProbes);
        const double gameStart = Engine::getGameTime();
        const double uiStart = HtmlUIClock::now();
        RunControl::engineStarted();

        int reads = 0;
        for (int frame = 0; frame < beforeReady; frame++) {
            Engine::systemUpdate();
            RunControl::frameDrawn(false, {});
        }
        for (int frame = 0; frame < 200 && !RunControl::quitRequested(); frame++) {
            if (RunControl::countedFrames() == 29) pendingProbes = captureWait;
            Engine::systemUpdate();
            RunControl::frameDrawn(true, fakeFrame(&reads));
        }
        EXPECT_TRUE(RunControl::quitRequested());
        EXPECT_EQ(reads, 1) << "the frame was captured";

        HeldRunEnd end;
        end.particles = scene.getSystem<ParticleSubsystem>()->getStateHash(system.getEntity());
        end.alive = system.getParticleCount();
        end.gameTime = Engine::getGameTime() - gameStart;
        end.uiTime = HtmlUIClock::now() - uiStart;
        RunControl::finish();
        RunControl::reset();
        RunControl::setGpuCreationIdleProbe(nullptr);
        Engine::setFixedDeltatime(0.0);
        Engine::removeScene(&scene);
        return end;
    }

}

// --after-ready --fixed-fps: the frames held before the ready frame, and those a capture waits,
// load and draw while the game stands still, so a run's frames are the same however many there
// were. The scenes kept updating at the fixed delta while held: the particles of the parity frames
// were 16 % off between two builds of one commit (nightly 50720071994, pixel-art-bad)
TEST(RunControlGpu, HeldFramesLeaveTheGameAsItWas) {
    JASPER_REQUIRE_GPU();
    const HeldRunEnd quick = heldRun(10, 0);
    ASSERT_GT(quick.alive, 0u) << "the system emits";
    // the ready frame is held too: 29 frames of the game ran
    EXPECT_NEAR(quick.gameTime, 29.0 / 60.0, 1e-9);
    EXPECT_NEAR(quick.uiTime, 29.0 / 60.0, 1e-9);

    const HeldRunEnd slow = heldRun(37, 0);
    EXPECT_EQ(slow.particles, quick.particles) << "27 more frames before the ready frame moved the particles";
    EXPECT_NEAR(slow.gameTime, quick.gameTime, 1e-9);
    EXPECT_NEAR(slow.uiTime, quick.uiTime, 1e-9);

    const HeldRunEnd waited = heldRun(10, 5);
    EXPECT_EQ(waited.particles, quick.particles) << "the capture's 5 waiting frames moved the particles";
    EXPECT_NEAR(waited.gameTime, quick.gameTime, 1e-9);
    EXPECT_NEAR(waited.uiTime, quick.uiTime, 1e-9);
}

}  // namespace RunControlTest_cpp
